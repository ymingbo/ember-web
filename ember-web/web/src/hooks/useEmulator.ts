import { PeripheralSound } from '../audio/peripheralSound';
import { withYuxingBoard } from './yuxingBoard';
import { ModemSound } from '../audio/modemSound';
import builtinFloppyCatalog from '../builtin-floppies.json';
import { useCallback, useEffect, useRef, useState } from 'react';
import type {
  EmberWasmInstance,
  EmberWasmModule,
  EmulatorState,
  FloppyDriveState,
  PadButton,
  PrinterPageInfo,
} from '../types/ember';
import { PadButtons } from '../types/ember';
import { AudioRing } from '../audio/AudioRing';
import { parseModemEndpoint, YuxingLocalModem, DISK_BYTES, type DiskOffer, type ModemSignals } from './yuxingLocalModem';

/* 磁带位置的量化粒度（毫秒）。界面只拿它画卷轴转角与带卷直径，
   100 毫秒对应的视觉变化不到一个像素，却能把每帧一次渲染降到每秒约 10 次。 */
const TAPE_POSITION_STEP_MS = 100;

/* 打印头位移的量化粒度（像素）。见主循环里 printerHeadOffset 的用法。 */
const PRINT_HEAD_STEP_PX = 10;
/* 写盘快进的单次 rAF 时间预算（毫秒）：留出渲染余量，预算内能跑几帧跑几帧。 */
const TURBO_BUDGET_MS = 12;

function quantizeTapeMs(value: number): number {
  if (!Number.isFinite(value) || value <= 0) return 0;
  return Math.round(value / TAPE_POSITION_STEP_MS) * TAPE_POSITION_STEP_MS;
}

// 动态导入 WASM 模块
let wasmModulePromise: Promise<EmberWasmModule> | null = null;

async function loadWasmModule(): Promise<EmberWasmModule> {
  if (wasmModulePromise) return wasmModulePromise;

  /* .wasm 和 .data 放在 public/wasm/，不是胶水代码所在的 /assets/。
     Vite 会把胶水代码打成 /assets/ember-wasm-<hash>.js，emscripten 默认按
     import.meta.url 找同目录下的 ember_wasm.wasm / .data —— 那里没有这两个文件，
     于是 preload 的 .data 下载静默失败，工厂 promise 永远不 resolve，
     表现就是界面一直停在「加载中」、没有任何报错。

     所以必须显式给 locateFile，把两个文件名都映射到 /wasm/ 下。 */
  /* 相对路径：胶水代码打成 assets/ember-wasm-<hash>.js 后，
     './wasm/' 相对的是页面所在目录而不是脚本目录，所以要用 document.baseURI
     拼出完整地址。这样根路径和任意子目录部署都能找到文件。 */
  const wasmDir = new URL('wasm/', document.baseURI).href;

  /*
   * 缓存键用「插件包内容哈希」，不是构建时间。
   *
   * 内容哈希的好处：插件没变时，多个版本共用同一份缓存，不用重复下载 380 KB；
   * 插件一变，URL 立刻不同，旧缓存不可能被用到。构建时间做不到这一点，
   * 每次构建都让所有用户重新下一遍。
   */
  const buildTag = __EMBER_DATA_HASH__;
  wasmModulePromise = (async () => {
    const mod = await import('../ember/ember_wasm.js');

    /*
     * ---- 加载前的一致性校验 ----
     *
     * ember_wasm.js 里内嵌了 data 包的字节数（remote_package_size）和每个插件
     * 在包里的偏移表。.wasm / .data 文件名固定，静态服务器普遍长缓存；只要
     * 浏览器缓存了旧的 .data 而 .js 是新的（或反过来），偏移表就和实际内容
     * 错位，取插件时读到别的插件的数据，表现为
     *   「CoreError: 缺少 mapper 号 167 的插件（mappers.noMatch）」
     * 或者插件内容张冠李戴、模拟器行为莫名其妙。不同浏览器缓存不同，
     * 于是一台机器上三个浏览器三种表现 —— 全是这个错配造成的。
     *
     * 所以加载前先用 HEAD 拿实际字节数，和 .js 里声明的比对：
     *   相等       -> 版本配套，正常加载
     *   不等       -> 缓存里有旧文件，用一次性随机参数强制穿透缓存再取
     *   穿透后仍不等 -> 服务器上的文件本身就是错配的，给明确中文错误，不硬跑
     *
     * 这一步把「奇奇怪怪的错误」挡在初始化之前。
     */
    const declaredSize = __EMBER_DATA_SIZE__;
    const dataUrl = `${wasmDir}ember_wasm.data`;
    let cacheBust = `?v=${buildTag}`;

    if (declaredSize > 0) {
      let actual = await probeSize(`${dataUrl}${cacheBust}`);
      if (actual > 0 && actual !== declaredSize) {
        // 缓存里的旧文件：换一个一次性参数重取，绕过所有中间缓存。
        cacheBust = `?v=${buildTag}&r=${Math.random().toString(36).slice(2)}`;
        actual = await probeSize(`${dataUrl}${cacheBust}`);
        if (actual > 0 && actual !== declaredSize) {
          throw new Error(
            `模拟器资源版本不一致：插件包 ember_wasm.data 实际 ${actual} 字节，` +
              `程序期望 ${declaredSize} 字节。请确认部署目录里的 wasm/ember_wasm.js、` +
              `wasm/ember_wasm.data、wasm/ember_wasm.wasm 是同一次构建的产物（整包覆盖，不要混放）。`,
          );
        }
      }
    }

    return mod.default({
      locateFile: (path: string) => {
        if (path.endsWith('.wasm')) return `${wasmDir}${path}?v=${__EMBER_WASM_HASH__}`;
        if (path.endsWith('.data')) return `${wasmDir}${path}${cacheBust}`;
        return path;
      },
    });
  })();
  return wasmModulePromise;
}

/** HEAD 请求拿字节数；拿不到（无 Content-Length 等）返回 0 表示无法判断。 */
async function probeSize(url: string): Promise<number> {
  try {
    const res = await fetch(url, { method: 'HEAD', cache: 'no-store' });
    if (!res.ok) return 0;
    const len = Number(res.headers.get('content-length') ?? '0');
    return Number.isFinite(len) && len > 0 ? len : 0;
  } catch {
    return 0;
  }
}

/**
 * 获取全局 Module 对象（用于访问 WASM 内存视图）。
 */
function getModule(): EmberWasmModule | null {
  return (window as any).EmberWasmModule as EmberWasmModule | null;
}

/**
 * 模拟器 Hook：管理 WASM 实例、运行循环、音频和全部外设输入。
 * v3：完整外设支持（键盘、鼠标、软驱、打印机、磁带机）
 */
export function useEmulator() {
  const instanceRef = useRef<EmberWasmInstance | null>(null);
  const animationFrameRef = useRef<number | null>(null);
  const backgroundClockRef = useRef<Worker | null>(null);
  const backgroundTimerRef = useRef<number | null>(null);
  const audioContextRef = useRef<AudioContext | null>(null);
  /* 音频环形缓冲：核心产多少灌多少，ScriptProcessor 从环里取。
     见 AudioRing.ts —— 参数照抄 fceux waveout.c 的 1800×32。 */
  const audioRingRef = useRef<AudioRing | null>(null);
  const audioBufferRef = useRef<Float32Array | null>(null);
  const audioBufferAddrRef = useRef<number>(0);
  const scriptProcessorRef = useRef<ScriptProcessorNode | null>(null);
  const gainNodeRef = useRef<GainNode | null>(null);
  const mechanical = useRef<PeripheralSound | null>(null);
  const volumeRef = useRef(0.5);
  const mutedRef = useRef(false);

  const [state, setState] = useState<EmulatorState>({
    status: 'idle',
    error: null,
    fps: 0,
    frameCount: 0,
    romName: null,
    isLearningMachine: false,
    hasMouse: false,
    floppyDriveCount: 0,
    hasPrinter: false,
    printerModel: 1,
    printerPaper: 0,
    printerPageHasContent: false,
    printerPageSaved: false,
    paperHeadOffset: 0,
    hasTape: false,
  });

  const controller1Ref = useRef<number>(0);
  const controller2Ref = useRef<number>(0);
  const fpsCounterRef = useRef({ frames: 0, lastTime: performance.now(), currentFps: 0 });
  /** 机型场频（Hz）。loadRom 后从核心读，主循环按它节流。 */
  /* 机型原生场频（ROM 真实跑多快），由 loadRom 读 instance.getFps() 写入。
     裕兴/步步高/小霸王都是 PAL 50.0070Hz。 */
  const nativeFpsRef = useRef(0);
  /* 帧率模式：'native' 按机型原生场频节流（PAL 机型 50Hz）；
     '60' 强制锁 60Hz —— 用于适配 60Hz 显示器，代价是 PAL ROM 会快 20%。 */
  const [frameRateMode, setFrameRateMode] = useState<'native' | '60'>('native');
  const frameRateModeRef = useRef<'native' | '60'>('native');
  /* 主循环实际使用的目标帧率 */
  const frameRateRef = useRef(0);
  /** 上次出帧的时间戳，用于按场频对齐。 */
  const lastTickRef = useRef(0);

  const localModemRef = useRef<YuxingLocalModem | null>(null);
  const modemSignalsRef = useRef<ModemSignals | null>(null);
  const [hasLocalModem, setHasLocalModem] = useState(false);
  const [localModemEnabled, setLocalModemEnabled] = useState(false);
  const [localModemStatus, setLocalModemStatus] = useState('');
  const [diskOffer, setDiskOffer] = useState<DiskOffer | null>(null);
  const diskOfferRef = useRef<DiskOffer | null>(null);
  const [modemCanRecover, setModemCanRecover] = useState(false);
  /* 拨号地址：默认官方复活站（可改，改动持久化）。进裕兴 98/F 型机时
     网络模块自动加载 Modem 电源（见下方 hasLocalModem 联动），无需手动开电。 */
  const DEFAULT_MODEM_ENDPOINT = 'wss://ms.ymingbo.cn:8764/ws';
  const [modemEndpoint, setModemEndpoint] = useState(() => {
    try { return localStorage.getItem('ember-web.modemEndpoint') || DEFAULT_MODEM_ENDPOINT; }
    catch { return DEFAULT_MODEM_ENDPOINT; }
  });
  const updateModemEndpoint = useCallback((value: string) => {
    setModemEndpoint(value);
    try { localStorage.setItem('ember-web.modemEndpoint', value); } catch { /* 私有模式忽略 */ }
  }, []);
  const closeLocalModem = useCallback(() => {
    localModemRef.current?.close();
    localModemRef.current = null;
    modemSignalsRef.current = null;
    setLocalModemEnabled(false);
  }, []);
  const toggleLocalModem = useCallback(() => {
    if (localModemRef.current) { closeLocalModem(); return; }
    const instance = instanceRef.current;
    if (!hasLocalModem || !instance?.isPoweredOn()) return;
    try {
      const endpoint = parseModemEndpoint(modemEndpoint);
      const context = audioContextRef.current;
      const output = gainNodeRef.current;
      if (context?.state === 'suspended') void context.resume().catch(() => {});
      const sound = context && output ? new ModemSound(context, output) : undefined;
      localModemRef.current = new YuxingLocalModem(instance, (text, canRecover = false) => {
        setLocalModemStatus(text);
        setModemCanRecover(canRecover);
      }, endpoint, sound, offer => {
        diskOfferRef.current = offer;
        setDiskOffer(offer);
      }, first => {
        const drive = floppyStatesRef.current[0];
        const module = getModule();
        if (!module || drive?.source !== 'blank' || drive.size !== DISK_BYTES || !instance.floppyInserted(0) ||
            instance.floppyWriteProtected(0) || instance.floppyMotorRunning(0) || (first && instance.floppyModified(0))) return null;
        const ptr = instance.floppyGetImage(0);
        if (!ptr || instance.lastImageSize !== DISK_BYTES) return null;
        const data = module.HEAPU8.slice(ptr, ptr + DISK_BYTES);
        return first && data.some(v => v !== 0) ? null : data;
      }, () => {
        /*
         * 原版只会弹「文件传送错误!」，看不出缺什么。这里按 A 驱真实状态说一句短话，
         * 只讲"哪里不行 + 怎么改"，不解释原理。
         */
        const drive = floppyStatesRef.current[0];
        if (!globalThis.crypto?.subtle) return '需 HTTPS 才能写盘。';
        if (!getModule()) return '学习机还没启动。';
        if (!instance.floppyInserted(0) || !drive || drive.size === 0) return 'A 驱缺空白盘。';
        if (drive.size !== DISK_BYTES) return `盘片是 ${Math.round(drive.size / 1024)}K，需 1.44M。`;
        if (drive.source === 'builtin') return `请取出内置盘「${drive.name}」。`;
        if (drive.source !== 'blank') return `请取出导入盘「${drive.name}」。`;
        if (instance.floppyWriteProtected(0) || drive.writeProtected) return '盘片写保护，请关闭。';
        if (instance.floppyMotorRunning(0) || drive.motor) return '马达旋转中，请稍候。';
        if (instance.floppyModified(0)) return '盘片已有内容，请换新盘。';
        return '';
      });
      modemSignalsRef.current = localModemRef.current.signals;
      setLocalModemEnabled(true);
    } catch (error) {
      setLocalModemStatus(error instanceof Error ? error.message : '无法启用 Modem');
    }
  }, [closeLocalModem, hasLocalModem, modemEndpoint]);

  // 软驱状态缓存
  const floppyStatesRef = useRef<FloppyDriveState[]>([]);
  const floppyMachineRevision = useRef(0);
  const [builtinFloppies, setBuiltinFloppies] = useState<typeof builtinFloppyCatalog>([]);
  const [floppyStates, setFloppyStates] = useState<FloppyDriveState[]>([]);
  /**
   * 各软驱马达当前是否在转。指示灯要跟着读盘闪，走 rAF 直读这里，
   * 不经过 setState —— 否则每帧一次 React 重渲染，整机都会被拖慢。
   */
  const floppyMotorRef = useRef<boolean[]>([]);

  const lastPrinterRevisionRef = useRef(0);
  const [{ pages: printerPages, revision: printerPageRevision }, setPrinterOutput] = useState({ pages: 0, revision: 0 });
  const refreshPrinterOutput = useCallback((instance: EmberWasmInstance) => {
    const revision = instance.printerPageRevision();
    if (revision === lastPrinterRevisionRef.current) return;
    lastPrinterRevisionRef.current = revision;
    setPrinterOutput({ pages: instance.printerPagesOutput(), revision });
  }, []);

  /* 手柄口数量：1 = 单口机型，2 = 双口（裕兴、FC、金字塔、SB-2000）。
     触屏手柄一次只显示当前选中的那一个（照安卓版），双口时才给切换按钮。 */
  const [padPortCount, setPadPortCount] = useState(1);

  const [tape, setTape] = useState({ loaded: false, playing: false, recording: false, saved: false,
    positionMs: 0, durationMs: 0 });
  const [tapeExporting, setTapeExporting] = useState(false);
  const tapeExportingRef = useRef(false);
  const [tapeError, setTapeError] = useState('');
  const tapeRevision = useRef(0);

  const refreshTape = useCallback((instance: EmberWasmInstance) => {
    const loaded = instance.tapeIsLoaded();
    const playing = instance.tapeIsPlaying();
    const recording = instance.tapeIsRecording();
    const saved = !recording && instance.tapeGetRecording() !== 0;
    const positionMs = loaded ? quantizeTapeMs(instance.tapePosition()) : 0;
    const durationMs = loaded ? quantizeTapeMs(instance.tapeDuration()) : 0;
    setTape(previous => previous.loaded === loaded && previous.playing === playing &&
      previous.recording === recording && previous.saved === saved &&
      previous.positionMs === positionMs && previous.durationMs === durationMs
      ? previous : { loaded, playing, recording, saved, positionMs, durationMs });
  }, []);

  // ------------------------------------------------------------------
  // 刷新外设状态（ROM 加载后调用）
  // ------------------------------------------------------------------
  const refreshPeripheralStatus = useCallback(() => {
    const instance = instanceRef.current;
    if (!instance) return;

    const isLearningMachine = instance.hasKeyboard();
    const hasMouse = instance.hasMouse();
    const driveCount = instance.floppyDriveCount();
    const hasPrinter = instance.hasPrinter();
    const hasTape = instance.hasTape();

    setState((s) => ({
      ...s,
      isLearningMachine,
      hasMouse,
      floppyDriveCount: driveCount,
      hasPrinter,
      /* 型号与纸张存在核心的 printerOutput 里，换 ROM 后要保持用户的选择，
         所以这里只读、不重置。pageHasContent 决定「退纸」能不能点。 */
      printerModel: hasPrinter ? instance.printerGetModel() : s.printerModel,
      printerPaper: hasPrinter ? instance.printerGetPaper() : s.printerPaper,
      printerPageHasContent: hasPrinter ? instance.printerPageHasContent() : false,
      printerPageSaved: hasPrinter ? instance.printerPageSaved() : false,
      paperHeadOffset: hasPrinter && instance.printerPageHasContent() ? instance.printerHeadOffset() : 0,
      hasTape,
    }));

    /* 软驱状态：**必须问核心**，不能凭空造空盘。
       核心的机器对象里才有真实的 inserted / modified / motor / writeProtected，
       旧实现每次都写成 inserted:false、name:'',
       于是「换 ROM 后盘还在、但名字没了」—— 界面和核心对不上。

       注意：换 ROM 时核心**不会**丢掉盘片（machine 重建，软驱里的镜像跟着机器走），
       2026-12-16 策略更新（先生指示）：切机型时清空软驱并提醒未保存修改
       （见 ejectAllForMachineSwitch），本函数仍只从核心读真实值。

       名字与大小只在前端留着（核心不存名字），按下标从旧状态带过来；
       大小拿不到时问核心的 lastImageSize（floppyGetImage 会写它），
       避免页面刷新后 size 变成 0。 */
    const previous = floppyStatesRef.current;
    const drives: FloppyDriveState[] = [];
    for (let i = 0; i < driveCount; i++) {
      const prev = previous[i];
      const inserted = instance.floppyInserted(i);
      let size = prev?.size ?? 0;
      if (inserted && !size) {
        const addr = instance.floppyGetImage(i);
        if (addr) size = instance.lastImageSize;
      }
      drives.push({
        index: i,
        inserted,
        modified: instance.floppyModified(i),
        name: inserted ? prev?.name ?? '' : '',
        source: inserted ? prev?.source : undefined,
        builtinFile: inserted ? prev?.builtinFile : undefined,
        motor: instance.floppyMotorRunning(i),
        writeProtected: instance.floppyWriteProtected(i),
        size,
      });
    }
    floppyStatesRef.current = drives;
    setFloppyStates(drives);
  }, []);

  // ------------------------------------------------------------------
  // 音频初始化
  // ------------------------------------------------------------------
  const initAudio = useCallback((sampleRate: number) => {
    if (audioContextRef.current) return;

    const ctx = new AudioContext({ sampleRate, latencyHint: 'interactive' });
    audioContextRef.current = ctx;
    /* 环形缓冲在这里建一次，之后所有回调都从它取数 */
    audioRingRef.current = new AudioRing();

    // 2048 样本缓冲，单声道输入输出
    const processor = ctx.createScriptProcessor(2048, 0, 1);
    scriptProcessorRef.current = processor;

    const gain = ctx.createGain();
    gain.gain.value = mutedRef.current ? 0 : volumeRef.current;
    gainNodeRef.current = gain;
    mechanical.current = new PeripheralSound(ctx, gain);

    /* 回调只从环形缓冲取数，**不再直接问核心要**。
       原来这里每次硬要 2048 个，核心给不够就 output.fill(0) 补静音 ——
       少一个采样补一个零，就是断续的来源（见 AudioRing.ts 顶部的说明）。
       现在供给与消费解耦：主循环往环里灌，回调从环里取。 */
    processor.onaudioprocess = (e) => {
      const output = e.outputBuffer.getChannelData(0);
      const ring = audioRingRef.current;
      if (!ring) {
        output.fill(0);
        return;
      }
      ring.read(output);
    };

    processor.connect(gain);
    gain.connect(ctx.destination);
  }, []);

  // ------------------------------------------------------------------
  // 主循环
  // ------------------------------------------------------------------
  /* 按帧率模式算出主循环的目标帧率。'native' 用机型场频（PAL 50Hz），
     '60' 忽略机型差异强制 60Hz。切换时重置计时基准，避免残留的
     lastTick 让第一帧被误判成"还没到时间"而卡一下。 */
  const applyFrameRateMode = useCallback((mode: 'native' | '60') => {
    frameRateModeRef.current = mode;
    const native = nativeFpsRef.current;
    frameRateRef.current = mode === '60' ? 60 : native > 1 ? native : 60;
    lastTickRef.current = performance.now();
  }, []);

  /* 用户切换帧率模式：改 state 触发重渲染（按钮文案要跟着变），
     同时立刻改主循环的目标帧率，不用等下一次 loadRom。 */
  const changeFrameRateMode = useCallback(
    (mode: 'native' | '60') => {
      setFrameRateMode(mode);
      applyFrameRateMode(mode);
    },
    [applyFrameRateMode],
  );

  const stopClock = useCallback(() => {
    mechanical.current?.stop();
    if (animationFrameRef.current !== null) cancelAnimationFrame(animationFrameRef.current);
    animationFrameRef.current = null;
    backgroundClockRef.current?.terminate();
    backgroundClockRef.current = null;
    if (backgroundTimerRef.current !== null) window.clearInterval(backgroundTimerRef.current);
    backgroundTimerRef.current = null;
  }, []);

  const runLoop = useCallback(() => {
    const instance = instanceRef.current;
    if (!instance || !instance.isRunning()) {
      stopClock();
      return;
    }

    /* 按目标帧率节流。requestAnimationFrame 是 60Hz 固定节拍，
       而裕兴/步步高/小霸王都是 PAL 50.0070Hz —— 不节流就会比真机快 20%，
       表现为整体节奏偏快、音乐音调偏高。这里按帧周期累加决定本帧跑不跑，
       不足一帧的时间留到下一个 rAF。

       目标帧率由 frameRateRef 决定：'native' 模式 = 机型场频（PAL 50Hz），
       '60' 模式 = 强制 60Hz（PAL ROM 会快 20%，见 applyFrameRateMode）。 */
    // 邦谷在软盘游戏启动后会切换主机制式，原生模式须跟随核心场频。
    const nativeFps = instance.getFps();
    if (nativeFps > 1 && nativeFps !== nativeFpsRef.current) {
      nativeFpsRef.current = nativeFps;
      if (frameRateModeRef.current === 'native') frameRateRef.current = nativeFps;
    }
    const targetFps = frameRateRef.current > 1 ? frameRateRef.current : 60;
    const frameMs = 1000 / targetFps;
    const nowTick = performance.now();
    const elapsed = nowTick - lastTickRef.current;
    if (elapsed < frameMs) {
      // 还没到下一帧的时间，跳过本次，不做任何计算
      if (!document.hidden) animationFrameRef.current = requestAnimationFrame(runLoop);
      return;
    }
    // 把实际间隔按帧周期对齐，避免误差累积导致越跑越偏
    lastTickRef.current = nowTick - (elapsed % frameMs);

    /* 写盘传输期间自动快进：原版客户端逐字节接收约 1 KB/s，1.44MB 全盘要几十分钟。
       串口协议在原版 ROM 里，改不了客户机；但模拟器按帧确定性演进，一次 rAF 连跑
       多帧就是整机等比加速，FDC/串口都按周期计时，写盘正确性不受影响。
       逐帧 runFrame+pump 的驱动模式与全盘校验测试完全一致，这里只是密集执行。
       快进只在原生写盘传输进行中生效，结束后自动恢复 1x；快进期间丢弃音频
       采样（否则变速音调刺耳），音频环保持原状，结束后无缝接续。 */
    const modem = localModemRef.current;
    const turbo = modem?.writingDisk === true;
    let frameNum: number;
    if (turbo && modem) {
      // 与全盘校验测试的驱动时序严格一致：每帧 runFrame → pump，不多不少。
      const deadline = performance.now() + TURBO_BUDGET_MS;
      do {
        frameNum = instance.runFrame();
        modem.pump();
      } while (performance.now() < deadline);
    } else {
      frameNum = instance.runFrame();
      modem?.pump();
    }

    /* 每帧把核心产出的音频灌进环形缓冲。
       核心按机型场频产音频（裕兴 50.007Hz），一帧约 960 个采样（48000/50）。
       以前没有这一步——音频只在 ScriptProcessor 回调里现问现取，取不齐就补零。
       现在灌与取解耦：这里算多少灌多少，回调那边从环里平滑取。 */
    {
      const ring = audioRingRef.current;
      const addr = audioBufferAddrRef.current;
      const Module = getModule();
      if (ring && addr && Module) {
        /* 一次性把核心积压全取走（核心侧 takeAudio 就是全量交换），
           先取到 wasm 外的临时数组再灌进环。缓冲按 1 秒采样分配，够用。
           快进期间照常取走采样（防止核心积压）但不灌环——变速音调刺耳，
           直接丢弃，音频环保持原状，传输结束无缝接续。 */
        const tmp = audioBufferRef.current;
        if (tmp) {
          const got = instance.getAudioSamples(addr, tmp.length);
          if (got > 0 && !turbo) {
            const heapF32 = Module.HEAPF32;
            const floatOffset = addr / 4;
            ring.write(heapF32.subarray(floatOffset, floatOffset + got), got);
            /* 积压超过环容量时丢最旧的，防止延迟越滚越大 */
            ring.trim();
          }
        }
      }
    }

    /* 每帧采样软驱马达状态：指示灯要随读盘闪，必须跟帧同粒度。
       只写 ref 不碰 state —— 每帧 setState 会让整棵树重渲染，模拟器直接被拖慢。 */
    {
      const count = instance.floppyDriveCount();
      if (floppyMotorRef.current.length !== count) {
        floppyMotorRef.current = new Array<boolean>(count).fill(false);
      }
      const motors = floppyMotorRef.current;
      for (let i = 0; i < count; i++) {
        motors[i] = instance.floppyMotorRunning(i);
        mechanical.current?.drive(i, motors[i], instance.floppyWrites(i));
      }
      if (instance.hasPrinter()) mechanical.current?.printer(instance.printerActivity(), instance.printerGetModel());
    }

    // FPS 计算
    const fps = fpsCounterRef.current;
    fps.frames++;
    const now = performance.now();
    if (now - fps.lastTime >= 500) {
      fps.currentFps = (fps.frames * 1000) / (now - fps.lastTime);
      fps.frames = 0;
      fps.lastTime = now;

      // 检查软驱状态变化
      const driveCount = instance.floppyDriveCount();
      let floppyChanged = false;
      const newStates = [...floppyStatesRef.current];
      for (let i = 0; i < driveCount; i++) {
        const inserted = instance.floppyInserted(i);
        const modified = instance.floppyModified(i);
        // 写保护可能在界面之外被改（故障注入清全部故障时会取消写保护），
        // 所以每轮都读一次，不能只在插入时记下来。
        const writeProtected = inserted ? instance.floppyWriteProtected(i) : false;
        if (
          newStates[i]?.inserted !== inserted ||
          newStates[i]?.modified !== modified ||
          newStates[i]?.writeProtected !== writeProtected
        ) {
          newStates[i] = { ...newStates[i], index: i, inserted, modified, writeProtected };
          floppyChanged = true;
        }
      }
      if (floppyChanged) {
        floppyStatesRef.current = newStates;
        setFloppyStates(newStates);
      }

      refreshPrinterOutput(instance);
      /* 当前页状态也每帧同步：「退纸」按钮的可用态、撕纸位置提示都跟着它，
         只在换 ROM 时读一次会让界面停在旧状态。变化时才写 state，避免每帧重渲染。 */
      if (instance.hasPrinter()) {
        const hasContent = instance.printerPageHasContent();
        const saved = instance.printerPageSaved();
        /* 走纸距离量化到 10 像素（约一行）：纸上的孔位周期是 6 像素，
           10 像素的跳变肉眼看不出来，却能把每帧一次渲染降到每秒几次。 */
        const headOffset = hasContent
          ? Math.round(instance.printerHeadOffset() / PRINT_HEAD_STEP_PX) * PRINT_HEAD_STEP_PX
          : 0;
        setState((s) => (
          s.printerPageHasContent === hasContent &&
          s.printerPageSaved === saved &&
          s.paperHeadOffset === headOffset
            ? s
            : { ...s, printerPageHasContent: hasContent, printerPageSaved: saved, paperHeadOffset: headOffset }
        ));
      }

      if (instance.hasTape()) refreshTape(instance);

      setState((s) => ({ ...s, fps: fps.currentFps, frameCount: Number(frameNum) }));
    }

    if (!document.hidden) animationFrameRef.current = requestAnimationFrame(runLoop);
  }, [refreshPrinterOutput, stopClock, refreshTape]);

  const startClock = useCallback(() => {
    if (animationFrameRef.current !== null || backgroundClockRef.current || backgroundTimerRef.current !== null) return;
    if (!document.hidden) {
      animationFrameRef.current = requestAnimationFrame(runLoop);
      return;
    }
    try {
      const clock = new Worker(new URL('./backgroundClock.worker.ts', import.meta.url), { type: 'module' });
      backgroundClockRef.current = clock;
      clock.onmessage = () => {
        if (backgroundClockRef.current !== clock) return;
        runLoop();
        if (backgroundClockRef.current === clock) clock.postMessage(null);
      };
      clock.onerror = () => {
        if (backgroundClockRef.current !== clock) return;
        clock.terminate();
        backgroundClockRef.current = null;
        backgroundTimerRef.current = window.setInterval(runLoop, 8);
      };
    } catch {
      backgroundTimerRef.current = window.setInterval(runLoop, 8);
    }
  }, [runLoop]);

  useEffect(() => {
    const changeClock = () => {
      const running = instanceRef.current?.isRunning();
      stopClock();
      if (running) {
        lastTickRef.current = performance.now();
        startClock();
      }
    };
    document.addEventListener('visibilitychange', changeClock);
    return () => document.removeEventListener('visibilitychange', changeClock);
  }, [startClock, stopClock]);

  // ------------------------------------------------------------------
  // 加载 ROM
  // ------------------------------------------------------------------
  /* machine 非空时按机型名直接装载裸 ROM（.rom 学习机固件，无 iNES 头）；
     为空时走原来的 iNES 解析路径（.nes 卡带 / 学习机 ROM）。 */
  const loadRom = useCallback(async (romData: Uint8Array, romName: string, machine?: string) => {
    closeLocalModem();
    ++floppyMachineRevision.current;
    setBuiltinFloppies([]);
    setHasLocalModem(false);
    setState((s) => ({ ...s, status: 'loading', error: null }));

    try {
      // 确保 WASM 模块已加载
      const Module = await loadWasmModule();
      // 挂到全局供帧缓冲读取等使用
      (window as any).EmberWasmModule = Module;

      // 创建实例（如果还没有）
      if (!instanceRef.current) {
        instanceRef.current = new Module.EmberWasm();
      }

      const instance = instanceRef.current;

      // 把 ROM 数据拷贝到 wasm 内存
      const romAddr = instance.allocBuffer(romData.length);
      if (romAddr === 0) {
        setState((s) => ({ ...s, status: 'error', error: 'Failed to allocate ROM buffer' }));
        return false;
      }
      Module.HEAPU8.set(romData, romAddr);

      // 加载 ROM：有 machine 字段说明是裸 ROM，跳过 iNES 解析
      const result = machine
        ? instance.loadRomAsMachine(romAddr, romData.length, machine)
        : instance.loadRom(romAddr, romData.length);
      instance.freeBuffer(romAddr);

      if (result !== 0) {
        const err = instance.getError() || 'Unknown ROM load error';
        setState((s) => ({ ...s, status: 'error', error: err }));
        return false;
      }

      // 初始化音频
      const sampleRate = instance.getAudioSampleRate();
      if (sampleRate > 0) {
        initAudio(sampleRate);
        // 分配 wasm 音频缓冲（1 秒采样）
        if (audioBufferAddrRef.current === 0) {
          audioBufferAddrRef.current = instance.allocBuffer(sampleRate * 4); // float = 4 bytes
        }
        audioBufferRef.current = new Float32Array(sampleRate);
      }

      setBuiltinFloppies(machine ? builtinFloppyCatalog.filter(disk => disk.machines.includes(machine)) : []);
      // 只有支持拨号的裕兴整机型号显示网络面板。
      setHasLocalModem((machine === 'yuxing98' || machine === 'yuxingf') && instance.hasYuxingModem());
      // 刷新外设状态
      refreshPeripheralStatus();

      ++tapeRevision.current;
      setTapeError('');
      refreshTape(instance);
      lastPrinterRevisionRef.current = instance.printerPageRevision();
      setPrinterOutput({ pages: 0, revision: lastPrinterRevisionRef.current });
      mechanical.current?.resetPrinter(instance.printerActivity());
      setPadPortCount(Math.max(1, instance.padPortCount()));

      setState((s) => ({
        ...s,
        status: 'ready',
        romName,
        fps: 0,
        frameCount: 0,
      }));
      // 读机型场频（PAL 50 / NTSC 60），主循环按它节流
      const hz = instance.getFps();
      nativeFpsRef.current = hz > 1 ? hz : 60;
      applyFrameRateMode(frameRateModeRef.current);
      lastTickRef.current = performance.now();
      return true;
    } catch (err) {
      const message = err instanceof Error ? err.message : String(err);
      setState((s) => ({ ...s, status: 'error', error: message }));
      return false;
    }
  }, [closeLocalModem, initAudio, refreshPeripheralStatus, refreshTape]);

  // ------------------------------------------------------------------
  // 电源控制
  // ------------------------------------------------------------------
  const powerOn = useCallback(() => {
    const instance = instanceRef.current;
    if (!instance) return;

    instance.powerOn();
    setState((s) => ({ ...s, status: 'running' }));

    // 启动音频上下文（需要用户交互后才能启动）
    if (audioContextRef.current?.state === 'suspended') {
      audioContextRef.current.resume();
    }

    // 启动主循环
    if (animationFrameRef.current === null && !backgroundClockRef.current && backgroundTimerRef.current === null) {
      fpsCounterRef.current = { frames: 0, lastTime: performance.now(), currentFps: 0 };
      lastTickRef.current = performance.now();
      startClock();
    }
  }, [startClock]);

  const powerOff = useCallback(() => {
    closeLocalModem();
    const instance = instanceRef.current;
    if (!instance) return;

    // 停止主循环
    stopClock();

    instance.powerOff();
    /* 照 fceux 的 wo_reset()：断电时清空音频环，不让旧采样接在新画面后面 */
    audioRingRef.current?.reset();
    setState((s) => ({ ...s, status: 'ready', fps: 0, frameCount: 0 }));
  }, [closeLocalModem, stopClock]);

  const releaseInput = useCallback(() => {
    controller1Ref.current = 0;
    controller2Ref.current = 0;
    instanceRef.current?.releaseInput();
  }, []);

  const reset = useCallback(() => {
    closeLocalModem();
    controller1Ref.current = 0;
    controller2Ref.current = 0;
    instanceRef.current?.reset();
    /* 同上：复位后旧采样不能残留 */
    audioRingRef.current?.reset();
  }, [closeLocalModem]);

  const pause = useCallback(() => {
    const instance = instanceRef.current;
    if (!instance || !instance.isRunning()) return;

    instance.pause();
    setState((s) => ({ ...s, status: 'paused' }));

    stopClock();
  }, [stopClock]);

  const resume = useCallback(() => {
    const instance = instanceRef.current;
    if (!instance) return;

    instance.resume();
    setState((s) => ({ ...s, status: 'running' }));

    if (animationFrameRef.current === null && !backgroundClockRef.current && backgroundTimerRef.current === null) {
      fpsCounterRef.current = { frames: 0, lastTime: performance.now(), currentFps: 0 };
      lastTickRef.current = performance.now();
      startClock();
    }
  }, [startClock]);

  // ------------------------------------------------------------------
  // 手柄输入
  // ------------------------------------------------------------------
  const setButton = useCallback((port: 1 | 2, button: PadButton, pressed: boolean) => {
    const ref = port === 1 ? controller1Ref : controller2Ref;
    const mask = PadButtons[button];

    if (pressed) {
      ref.current |= mask;
    } else {
      ref.current &= ~mask;
    }

    const instance = instanceRef.current;
    if (instance) {
      if (port === 1) {
        instance.setController1(ref.current);
      } else {
        instance.setController2(ref.current);
      }
    }
  }, []);

  const pressButton = useCallback(
    (port: 1 | 2, button: PadButton) => setButton(port, button, true),
    [setButton],
  );

  const releaseButton = useCallback(
    (port: 1 | 2, button: PadButton) => setButton(port, button, false),
    [setButton],
  );

  // ------------------------------------------------------------------
  // 键盘输入（学习机模式：转发所有按键）
  // ------------------------------------------------------------------
  const sendKey = useCallback((code: string, down: boolean): boolean => {
    const instance = instanceRef.current;
    if (!instance) return false;
    /*
     * 不在这里判断有没有键盘。
     * 模拟器里按当前接的键盘分派：接了 Family BASIC 就给 Family BASIC，
     * 接了小霸王矩阵键盘就给它，两种都没接时事件交给卡带。
     * 前端先拦一道会误伤：小霸王键盘是按卡带首次写 $4016=$05 才接上的，
     * 在那之前前端就把按键丢了，接上之后用户按的那些键等于没按过。
     */
    return instance.sendKey(code, down) === 0;
  }, []);

  // ------------------------------------------------------------------
  // 金手指
  // ------------------------------------------------------------------
  const addGameGenie = useCallback((code: string): boolean => {
    const instance = instanceRef.current;
    if (!instance) return false;
    return instance.addGameGenie(code) === 0;
  }, []);

  const clearCheats = useCallback(() => {
    const instance = instanceRef.current;
    if (!instance) return;
    instance.clearCheats();
  }, []);

  const cheatCount = useCallback((): number => {
    const instance = instanceRef.current;
    return instance ? instance.cheatCount() : 0;
  }, []);

  // ------------------------------------------------------------------
  // 扩展槽
  // ------------------------------------------------------------------
  const hasSlots = useCallback((): boolean => {
    const instance = instanceRef.current;
    return instance ? instance.hasSlots() : false;
  }, []);

  const listSlots = useCallback((): string => {
    const instance = instanceRef.current;
    return instance ? instance.listSlots() : '[]';
  }, []);

  const insertCard = useCallback((slot: number, card: string): boolean => {
    const instance = instanceRef.current;
    if (!instance) return false;
    return instance.insertCard(slot, card) === 0;
  }, []);

  const insertCardFile = useCallback((slot: number, file: string): boolean => {
    const instance = instanceRef.current;
    if (!instance) return false;
    return instance.insertCardFile(slot, file) === 0;
  }, []);

  const removeCard = useCallback((slot: number): boolean => {
    const instance = instanceRef.current;
    if (!instance) return false;
    return instance.removeCard(slot) === 0;
  }, []);

  const reassembleMachine = useCallback((): boolean => {
    const instance = instanceRef.current;
    if (!instance) return false;
    return instance.reassembleMachine() === 0;
  }, []);

  const listCardRoms = useCallback((): string => {
    const instance = instanceRef.current;
    return instance ? instance.listCardRoms() : '[]';
  }, []);

  const importCardRom = useCallback((fileName: string, bytes: Uint8Array): boolean => {
    const instance = instanceRef.current;
    const Module = getModule();
    if (!instance || !Module) return false;
    const address = instance.allocBuffer(bytes.length);
    if (address === 0) return false;
    Module.HEAPU8.set(bytes, address);
    const result = instance.importCardRom(fileName, address, bytes.length);
    instance.freeBuffer(address);
    return result === 0;
  }, []);

  // ------------------------------------------------------------------
  // 鼠标输入
  // ------------------------------------------------------------------
  const sendMouse = useCallback((
    kind: number,
    x: number,
    y: number,
    dx: number,
    dy: number,
    buttons: number,
    wheel: number,
  ): boolean => {
    const instance = instanceRef.current;
    if (!instance || !instance.hasMouse()) return false;
    const rc = instance.sendMouse(kind, x, y, dx, dy, buttons, wheel);
    return rc === 0;
  }, []);

  // ------------------------------------------------------------------
  // 软驱操作
  // ------------------------------------------------------------------

  /** 把一段镜像字节插进软驱（文件导入和新建空白盘共用这条路径）。 */
  const insertFloppyData = useCallback(
    (index: number, data: Uint8Array, name: string, writeProtected: boolean,
     source: NonNullable<FloppyDriveState['source']>, builtinFile?: string): boolean => {
      if (index === 0 && localModemRef.current?.writingDisk) return false;
    const instance = instanceRef.current;
      const Module = getModule();
      if (!instance || !Module) return false;

      const addr = instance.allocBuffer(data.length);
      if (addr === 0) return false;

      Module.HEAPU8.set(data, addr);
      const result = instance.floppyInsert(index, addr, data.length, writeProtected, name);
      instance.freeBuffer(addr);

      if (result !== 0) return false;

      mechanical.current?.play('insert');
      const newStates = [...floppyStatesRef.current];
      newStates[index] = {
        index,
        inserted: true,
        modified: false,
        name,
        source,
        builtinFile,
        motor: floppyMotorRef.current[index] === true,
        writeProtected,
        size: data.length,
      };
      floppyStatesRef.current = newStates;
      setFloppyStates(newStates);
      return true;
    },
    [],
  );

  const floppyInsert = useCallback(
    async (index: number, file: File, writeProtected = false): Promise<boolean> => {
      try {
        const arrayBuffer = await file.arrayBuffer();
        return insertFloppyData(index, new Uint8Array(arrayBuffer), file.name, writeProtected, 'file');
      } catch {
        return false;
      }
    },
    [insertFloppyData],
  );

  const floppyInsertBuiltin = useCallback(async (index: number, file: string, size: number) => {
    const machineRevision = floppyMachineRevision.current;
    const instance = instanceRef.current;
    if (!instance) throw new Error('软驱尚未就绪');

    const assetPath = file.split('/').map(encodeURIComponent).join('/');
    const response = await fetch(new URL(`floppies/${assetPath}`, document.baseURI));
    if (!response.ok) throw new Error(`读取内置软盘失败（HTTP ${response.status}）`);
    const original = new Uint8Array(await response.arrayBuffer());
    const data = file === 'YuXing.img' ? await withYuxingBoard(original) : original;
    if (data.length !== size) throw new Error('内置软盘镜像大小不符');
    if (floppyMachineRevision.current !== machineRevision || instanceRef.current !== instance) return false;

    if (instance.floppyModified(index) && !window.confirm('当前软盘有未保存的改动。确定换盘？')) return false;
    if (!insertFloppyData(index, data, file.slice(file.lastIndexOf('/') + 1), false, 'builtin', file)) throw new Error(instance.getError() || '装入内置软盘失败');
    return true;
  }, [insertFloppyData]);

  /**
   * 新建一张空白软盘插进驱动器。
   *
   * 镜像就是全零字节 —— 格式由核心按镜像大小反推（见上游 formatFor）：
   * 737280 字节 → 80 磁道 / 双面 / 每道 9 扇区 / 250kbps（720K）
   * 1474560 字节 → 80 磁道 / 双面 / 每道 18 扇区 / 500kbps（1440K）
   * 空白盘不含文件系统，需要在学习机里执行格式化命令后才能存文件。
   */
  const floppyInsertBlank = useCallback(
    (index: number, sizeBytes: number, name: string, writeProtected = false): boolean =>
      insertFloppyData(index, new Uint8Array(sizeBytes), name, writeProtected, 'blank'),
    [insertFloppyData],
  );

  /** 设置或取消盘片写保护；核心的 FDC 会在写数据、格式化时拦截。 */
  const floppySetWriteProtected = useCallback((index: number, protect: boolean): boolean => {
    if (index === 0 && localModemRef.current?.writingDisk) return false;
    const instance = instanceRef.current;
    if (!instance) return false;
    const result = instance.floppySetWriteProtected(index, protect);
    if (result === 0) {
      const newStates = [...floppyStatesRef.current];
      if (newStates[index]) {
        newStates[index] = { ...newStates[index], writeProtected: protect };
        floppyStatesRef.current = newStates;
        setFloppyStates(newStates);
      }
      return true;
    }
    return false;
  }, []);

  const floppyEject = useCallback((index: number): boolean => {
    if (index === 0 && localModemRef.current?.writingDisk) return false;
    const instance = instanceRef.current;
    if (!instance) return false;
    /* 软驱马达在转（读盘/写盘/寻道中）时不能退盘 —— 先生指示：
       读盘和写盘的时候都不能弹，磁头还在盘片上，弹出等于运行中拔盘。 */
    if (instance.floppyMotorRunning(index)) return false;

    const result = instance.floppyEject(index);
    if (result === 0) {
      mechanical.current?.play('eject');
      const newStates = [...floppyStatesRef.current];
      newStates[index] = {
        index,
        inserted: false,
        modified: false,
        name: '',
        motor: false,
        writeProtected: false,
        size: 0,
      };
      floppyStatesRef.current = newStates;
      setFloppyStates(newStates);
      return true;
    }
    return false;
  }, []);

  const createDownloadBlank = useCallback(() => {
    const instance = instanceRef.current;
    if (!instance || instance.floppyMotorRunning(0) || instance.floppyModified(0) ||
        (instance.floppyInserted(0) && instance.floppyWriteProtected(0))) return false;
    return floppyInsertBlank(0, DISK_BYTES, 'blank-disk.img');
  }, [floppyInsertBlank]);

  /* 换机型时清空软驱（先生指示，替代旧的「切 ROM 不影响软盘状态」策略）。
     返回 false = 用户取消或写盘中止，调用方应中止换机型。
     有未保存修改（modified）的盘先弹确认，提示可先导出保存；确认后全部退盘。 */
  const ejectAllForMachineSwitch = useCallback((): boolean => {
    if (floppyStatesRef.current.some(d => d?.inserted) && localModemRef.current?.writingDisk) {
      return false;   // 正在写盘（联网下载镜像），不允许换机型
    }
    const inst = instanceRef.current;
    if (inst && floppyStatesRef.current.some((d, i) => d?.inserted && inst.floppyMotorRunning(i))) {
      return false;   // 软驱马达在转（读盘/写盘/寻道），不允许换机型
    }
    const drives = floppyStatesRef.current;
    let warned = false;
    for (let i = 0; i < drives.length; i++) {
      const d = drives[i];
      if (!d?.inserted) continue;
      if (d.modified && !warned) {
        const label = d.name || '未命名盘';
        const driveLabel = i === 0 ? 'A' : i === 1 ? 'B' : String(i + 1);
        const ok = window.confirm(
          `软驱 ${driveLabel} 里的「${label}」有未保存的修改，切换机型后会丢失。\n\n` +
          `可先到软驱面板导出保存，再切换。\n确定不保存并切换机型吗？`,
        );
        if (!ok) return false;
        warned = true;   // 提醒一次即可，逐盘问太啰嗦
      }
    }
    for (let i = 0; i < drives.length; i++) {
      if (drives[i]?.inserted) floppyEject(i);
    }
    return true;
  }, [floppyEject]);

  const cancelDiskOffer = useCallback(() => {
    localModemRef.current?.cancelDisk();
    diskOfferRef.current = null;
    setDiskOffer(null);
  }, []);

  const writeSoftwareDisk = useCallback(async (item: DiskOffer, progress: (percent: number) => void) => {
    const instance = instanceRef.current;
    const module = getModule();
    const modem = localModemRef.current;
    const target = floppyStatesRef.current[0];
    if (!instance || !module || !modem || !target) throw new Error('软驱或调制解调器尚未就绪');
    if (!globalThis.crypto?.subtle) throw new Error('请通过 HTTPS 或本机地址打开模拟器以校验镜像。');
    const checkTarget = () => {
      if (instanceRef.current !== instance || localModemRef.current !== modem || diskOfferRef.current !== item ||
          !modem.signals.carrier || floppyStatesRef.current[0] !== target) throw new Error('连接或盘片已变化，未写盘。');
      if (!instance.floppyInserted(0) || target.source !== 'blank' || target.size !== DISK_BYTES ||
          instance.floppyWriteProtected(0) || instance.floppyModified(0) || instance.floppyMotorRunning(0)) {
        throw new Error('请在 A 驱使用可写、空闲的新建空白盘。');
      }
    };
    checkTarget();
    const data = await modem.downloadDisk(item, progress);
    const digest = new Uint8Array(await crypto.subtle.digest('SHA-256', data));
    const sha = Array.from(digest, v => v.toString(16).padStart(2, '0')).join('');
    if (sha !== item.sha256) throw new Error('SHA-256 校验失败，未写盘。');
    checkTarget();
    const ptr = instance.allocBuffer(data.length);
    if (!ptr) throw new Error('内存不足，未写盘。');
    try {
      module.HEAPU8.set(data, ptr);
      const code = instance.floppyWriteBlank(0, ptr, data.length);
      if (code !== 0) throw new Error(code < 0 ? '目标盘不是可用的空白盘，未写入。' : '写盘校验失败，请勿使用该盘。');
    } finally { instance.freeBuffer(ptr); }
    const updated = [...floppyStatesRef.current];
    updated[0] = { ...target, name: item.filename, source: 'file', modified: true };
    floppyStatesRef.current = updated;
    setFloppyStates(updated);
    setLocalModemStatus(`${item.title} 写盘校验通过，请点软驱「存」保存。`);
  }, []);

  const floppySaveImage = useCallback((index: number): Uint8Array | null => {
    const instance = instanceRef.current;
    const Module = getModule();
    if (!instance || !Module) return null;

    // Embind 不支持引用出参，尺寸从 lastImageSize 属性读
    const addr = instance.floppyGetImage(index);
    const size = instance.lastImageSize;
    if (addr === 0 || size === 0) return null;

    // 从 wasm 内存拷贝出来
    mechanical.current?.play('write');
    const data = new Uint8Array(size);
    data.set(Module.HEAPU8.subarray(addr, addr + size));
    return data;
  }, []);

  // ------------------------------------------------------------------
  // 存档与读档
  // ------------------------------------------------------------------
  const saveState = useCallback((): Uint8Array => {
    const instance = instanceRef.current;
    const Module = getModule();
    if (!instance || !Module) throw new Error('模拟器尚未就绪');
    if (instance.tapeIsRecording()) throw new Error('请先停止磁带录音再存档');
    const save = () => {
      const addr = instance.saveState();
      try {
        const size = instance.lastStateSize;
        if (!addr || !size) throw new Error(instance.getError() || '此机型不支持存档');
        return Module.HEAPU8.slice(addr, addr + size);
      } finally {
        if (addr) instance.freeState(addr);
      }
    };
    return localModemRef.current ? localModemRef.current.withOfflineState(save) : save();
  }, []);

  const loadState = useCallback((data: Uint8Array): void => {
    const instance = instanceRef.current;
    const Module = getModule();
    if (!instance || !Module || data.length === 0) throw new Error('存档数据不可用');
    if (instance.tapeIsRecording()) throw new Error('请先停止磁带录音再读档');
    const load = () => {
      const ptr = Module._malloc(data.length);
      if (!ptr) throw new Error('没有足够的内存载入存档');
      try {
        Module.HEAPU8.set(data, ptr);
        if (!instance.loadState(ptr, data.length)) throw new Error(instance.getError() || '无法恢复存档');
      } finally {
        Module._free(ptr);
      }
    };
    if (localModemRef.current) localModemRef.current.withOfflineState(load);
    else load();
    refreshPeripheralStatus();
    refreshTape(instance);
  }, [refreshPeripheralStatus, refreshTape]);

  // ------------------------------------------------------------------
  // 打印机
  // ------------------------------------------------------------------
  const getPrinterPage = useCallback((index: number): PrinterPageInfo | null => {
    const instance = instanceRef.current;
    const Module = getModule();
    if (!instance || !Module) return null;

    // 尺寸从三个属性读，不走出参
    const addr = instance.printerGetPage(index);
    const size = instance.lastPageSize;
    if (addr === 0 || size === 0) return null;

    const data = new Uint8Array(size);
    data.set(Module.HEAPU8.subarray(addr, addr + size));

    return {
      width: instance.lastPageW,
      height: instance.lastPageH,
      data,
    };
  }, []);

  const hasPrinterOutput = useCallback(() => {
    const instance = instanceRef.current;
    return !!instance && (instance.printerPagesOutput() > 0 || instance.printerPageHasContent());
  }, []);

  const getPrinterPagesForSwitch = useCallback(() => {
    const instance = instanceRef.current;
    if (!instance) return [];
    if (instance.printerPageHasContent()) instance.printerFlushPage();
    refreshPrinterOutput(instance);
    return Array.from({ length: instance.printerPagesOutput() }, (_, index) => {
      const page = getPrinterPage(index);
      if (!page) throw new Error(`无法读取第 ${index + 1} 页`);
      return page;
    });
  }, [getPrinterPage, refreshPrinterOutput]);

  /* 退纸：把纸上全部内容输出（含越过撕纸孔落在下一张上的部分），
     之后从新一张纸的页首打印。核心内部会递增页数，所以退完立刻把页数同步过来，
     不要等下一帧 —— 用户可能马上就点「查看最后一页」。
     退完 lastPage_ 一定是刚输出的那一张，视图里的 previewed_ 也被清掉。 */
  const printerFlushPage = useCallback(() => {
    const instance = instanceRef.current;
    if (!instance || !instance.hasPrinter()) return;
    if (instance.printerGetModel() && instance.printerPageHasContent()) mechanical.current?.play('paper');
    instance.printerFlushPage();
    refreshPrinterOutput(instance);
    setState((s) => ({ ...s, printerPageHasContent: false, printerPageSaved: false, paperHeadOffset: 0 }));
  }, [refreshPrinterOutput]);

  /* 打印机型号：0 不接、1 九针、2 二十四针。
     选「不接」时核心的 attached() 变 false，ROM 会读到没纸 —— 这是真实行为，不是 bug。 */
  const printerSetModel = useCallback((model: number) => {
    const instance = instanceRef.current;
    if (!instance || !instance.hasPrinter()) return;
    instance.printerSetModel(model);
    setState((s) => ({ ...s, printerModel: model }));
  }, []);

  /* 纸张：0 窄行、1 宽行。核心在开始一张新纸时读取，所以改纸型要等下一张纸生效。 */
  const printerSetPaper = useCallback((paper: number) => {
    const instance = instanceRef.current;
    if (!instance || !instance.hasPrinter()) return;
    instance.printerSetPaper(paper);
    setState((s) => ({ ...s, printerPaper: paper }));
  }, []);

  // ------------------------------------------------------------------
  // 磁带机
  // ------------------------------------------------------------------
  const tapeLoad = useCallback(async (file: File): Promise<boolean> => {
    const instance = instanceRef.current;
    const Module = getModule();
    if (!instance || !Module || !instance.hasTape() || instance.tapeIsRecording()) return false;
    const revision = ++tapeRevision.current;
    setTapeError('');
    let context: AudioContext | undefined;
    try {
      context = new AudioContext({ sampleRate: 96000 });
      const audio = await context.decodeAudioData(await file.arrayBuffer());
      if (revision !== tapeRevision.current || instance !== instanceRef.current || instance.tapeIsRecording()) return false;
      const channel = audio.getChannelData(0);
      const pcm = new Int16Array(channel.length);
      for (let i = 0; i < channel.length; i++) {
        const sample = Math.max(-1, Math.min(1, channel[i]));
        pcm[i] = sample < 0 ? sample * 0x8000 : sample * 0x7fff;
      }
      const addr = instance.allocBuffer(pcm.byteLength);
      if (!addr) throw new Error('磁带音频太大，无法载入');
      try {
        Module.HEAPU8.set(new Uint8Array(pcm.buffer), addr);
        if (instance.tapeLoad(addr, pcm.byteLength) !== 0) throw new Error(instance.getError() || '无法载入磁带');
      } finally {
        instance.freeBuffer(addr);
      }
      refreshTape(instance);
      return true;
    } catch (error) {
      if (revision === tapeRevision.current) {
        setTapeError(error instanceof Error ? error.message : '无法读取磁带音频');
      }
      return false;
    } finally {
      await context?.close().catch(() => {});
    }
  }, [refreshTape]);

  const tapeExport = useCallback(async () => {
    const instance = instanceRef.current;
    const Module = getModule();
    if (!instance || !Module || tapeExportingRef.current) return;
    const addr = instance.tapeGetRecording();
    if (!addr) {
      setTapeError('这次没有录到音频');
      return;
    }
    const samples = new Int16Array(Module.HEAPU8.buffer, addr, instance.lastTapeRecordingSamples).slice();
    const sampleRate = instance.tapeRecordingSampleRate();
    tapeExportingRef.current = true;
    setTapeExporting(true);
    setTapeError('');
    try {
      const { encodeTapeMp3 } = await import('../audio/tapeMp3');
      const audio = await encodeTapeMp3(samples, sampleRate);
      const url = URL.createObjectURL(audio);
      const link = document.createElement('a');
      link.href = url;
      link.download = `ember-tape-${new Date().toISOString().replace(/[:.]/g, '-')}.mp3`;
      link.click();
      window.setTimeout(() => URL.revokeObjectURL(url), 1000);
    } catch {
      setTapeError('导出 MP3 失败，录音仍在，可以重试');
    } finally {
      tapeExportingRef.current = false;
      setTapeExporting(false);
    }
  }, []);

  const tapePlay = useCallback(() => {
    const instance = instanceRef.current;
    if (!instance) return;
    const result = instance.tapePlay();
    if (result === 0) mechanical.current?.play('play');
    setTapeError(result === 0 ? '' : instance.getError() || '无法播放磁带');
    refreshTape(instance);
  }, [refreshTape]);

  const tapeRecord = useCallback(() => {
    const instance = instanceRef.current;
    if (!instance || tapeExportingRef.current) return;
    ++tapeRevision.current;
    const result = instance.tapeRecord();
    if (result === 0) mechanical.current?.play('record');
    setTapeError(result === 0 ? '' : instance.getError() || '无法开始磁带录音');
    refreshTape(instance);
  }, [refreshTape]);

  const tapeStop = useCallback(() => {
    const instance = instanceRef.current;
    if (!instance) return;
    const recording = instance.tapeIsRecording();
    const result = instance.tapeStop();
    if (result === 0) mechanical.current?.play('stop');
    setTapeError(result === 0 ? '' : instance.getError() || '无法停止磁带机');
    refreshTape(instance);
    if (recording && result === 0) void tapeExport();
  }, [refreshTape, tapeExport]);

  const getTapePositionMs = useCallback(() => instanceRef.current?.tapePosition() ?? 0, []);

  const tapeRewind = useCallback(() => {
    const instance = instanceRef.current;
    if (!instance) return;
    instance.tapeRewind();
    mechanical.current?.play('rewind');
    refreshTape(instance);
  }, [refreshTape]);

  // ------------------------------------------------------------------
  // 帧缓冲访问（供 Canvas 渲染）
  // ------------------------------------------------------------------
  const getFramebuffer = useCallback((): {
    data: Uint8ClampedArray | null;
    width: number;
    height: number;
  } => {
    const instance = instanceRef.current;
    if (!instance) return { data: null, width: 0, height: 0 };

    const ptr = instance.getFramebufferPtr();
    const width = instance.getFrameWidth();
    const height = instance.getFrameHeight();

    if (!ptr || width === 0 || height === 0) {
      return { data: null, width: 0, height: 0 };
    }

    const Module = getModule();
    if (!Module?.HEAPU8) return { data: null, width: 0, height: 0 };

    const data = new Uint8ClampedArray(
      Module.HEAPU8.buffer,
      ptr,
      width * height * 4,
    );

    return { data, width, height };
  }, []);

  // ------------------------------------------------------------------
  // 音量控制
  // ------------------------------------------------------------------
  const setVolume = useCallback((volume: number) => {
    const v = Math.max(0, Math.min(1, volume));
    // 记下当前音量：取消静音时要恢复到用户设过的值，不是写死的 0.5
    volumeRef.current = v;
    if (gainNodeRef.current) {
      gainNodeRef.current.gain.value = mutedRef.current ? 0 : v;
    }
  }, []);

  /* 一键静音：保留原来的音量值，取消静音时恢复。
     实现上直接把 GainNode 压到 0 —— 核心那边的 sound.startMuted / setAudioMode
     是桌面版的输出模式开关，Web 走的是一整条 ScriptProcessor → GainNode → 扬声器
     的链路，压 GainNode 就够了，不用改核心。 */
  const [muted, setMutedState] = useState(false);
  const toggleMute = useCallback(() => {
    const next = !mutedRef.current;
    mutedRef.current = next;
    if (gainNodeRef.current) gainNodeRef.current.gain.value = next ? 0 : volumeRef.current;
    setMutedState(next);
  }, []);

  /* ---- 截图 ----
   * 用核心的帧缓冲（getFramebuffer 返回的 RGBA）直接生成 PNG，
   * 不截 canvas —— canvas 上还有 3D 电视外壳和扫描线等渲染效果，
   * 用户想要的是**机器画面本身**，和上游 output.screenshot 的语义一致。
   *
   * 上游的 output.screenshot 是核心侧写的，Web 这边核心没有文件系统，
   * 所以在浏览器里用 Canvas 转 PNG 再触发下载。 */
  const captureScreenshot = useCallback((): boolean => {
    const fb = getFramebuffer();
    if (!fb.data || !fb.width || !fb.height) return false;

    const canvas = document.createElement('canvas');
    canvas.width = fb.width;
    canvas.height = fb.height;
    const ctx = canvas.getContext('2d');
    if (!ctx) return false;

    /* 核心输出是 RGBA8888，但 alpha 通道不参与显示（很多像素 alpha 为 0）。
       直接 putImageData 会把 alpha 一起画上去，半透明区域看起来发灰、发透。
       所以先复制一份并把 alpha 全置 255，得到不透明画面。 */
    const copy = new Uint8ClampedArray(fb.data.length);
    copy.set(fb.data);
    for (let i = 3; i < copy.length; i += 4) copy[i] = 255;
    ctx.putImageData(new ImageData(copy, fb.width, fb.height), 0, 0);

    // 触发下载
    try {
      const url = canvas.toDataURL('image/png');
      const a = document.createElement('a');
      const ts = new Date().toISOString().replace(/[:.]/g, '-').slice(0, 19);
      a.href = url;
      a.download = `ember-${ts}.png`;
      document.body.appendChild(a);
      a.click();
      document.body.removeChild(a);
      return true;
    } catch {
      return false;
    }
  }, [getFramebuffer]);

  // ------------------------------------------------------------------
  // 清理
  // ------------------------------------------------------------------
  useEffect(() => {
    return () => {
      localModemRef.current?.close();
      localModemRef.current = null;
      stopClock();
      if (scriptProcessorRef.current) {
        scriptProcessorRef.current.disconnect();
      }
      mechanical.current = null;
      if (gainNodeRef.current) {
        gainNodeRef.current.disconnect();
      }
      if (audioContextRef.current) {
        audioContextRef.current.close();
        audioRingRef.current = null;
      }
      if (instanceRef.current) {
        if (audioBufferAddrRef.current) {
          instanceRef.current.freeBuffer(audioBufferAddrRef.current);
        }
        instanceRef.current = null;
      }
    };
  }, [stopClock]);

  return {
    diskOffer, cancelDiskOffer, writeSoftwareDisk, createDownloadBlank,
    hasLocalModem, localModemEnabled, localModemStatus, modemCanRecover, toggleLocalModem, modemEndpoint, setModemEndpoint: updateModemEndpoint, modemSignalsRef,
    state,
    loadRom,
    powerOn,
    powerOff,
    reset,
    releaseInput,
    pause,
    resume,
    pressButton,
    releaseButton,
    padPortCount,
    getFramebuffer,
    setVolume,
    // ---- 外设 ----
    // 键盘
    sendKey,
    addGameGenie,
    clearCheats,
    cheatCount,
    // 扩展槽
    hasSlots,
    listSlots,
    insertCard,
    insertCardFile,
    removeCard,
    reassembleMachine,
    listCardRoms,
    importCardRom,
    // 鼠标
    sendMouse,
    // 软驱
    floppyStates,
    floppyMotorRef,
    floppyInsert,
    builtinFloppies,
    floppyInsertBuiltin,
    floppyInsertBlank,
    floppySetWriteProtected,
    floppyEject,
    ejectAllForMachineSwitch,
    modemWritingDisk: () => localModemRef.current?.writingDisk === true,
    floppySaveImage,
    saveState,
    loadState,
    // 打印机
    printerPages,
    printerPageRevision,
    getPrinterPage,
    hasPrinterOutput,
    getPrinterPagesForSwitch,
    printerFlushPage,
    printerSetModel,
    printerSetPaper,
    // 磁带机
    tape,
    tapeLoad,
    tapePlay,
    tapeRecord,
    tapeStop,
    tapeRewind,
    getTapePositionMs,
    tapeExport,
    tapeExporting,
    tapeError,
    // 帧率模式（'native' 原生场频 / '60' 锁 60Hz）
    frameRateMode,
    setFrameRateMode: changeFrameRateMode,
    // 静音
    muted,
    toggleMute,
    // 截图
    captureScreenshot,
    // 实例引用（高级用法）
    instance: instanceRef.current,
  };
}
