import { SoftwareDiskDialog } from './components/SoftwareDiskDialog';
import { NetworkModem } from './components/NetworkModem';
import { useCallback, useEffect, useMemo, useRef, useState } from 'react';
import { useEmulator } from './hooks/useEmulator';
import { EmulatorCanvas } from './components/EmulatorCanvas';
import { renderModeLabels, screenColors, type RenderMode, type ScreenColor } from './render/displayEffects';
import { KeyboardController } from './components/KeyboardController';
import { OnScreenController } from './components/OnScreenController';
import { PeripheralPanel } from './components/PeripheralPanel';
import { VirtualKeyboard, type VirtualKeyboardHandle } from './components/VirtualKeyboard';
import { AboutDialog } from './components/AboutDialog';
import { uiSfx, setUiSfxMuted } from './audio/uiSfx';
import { Fader, Lever, Seg } from './components/RetroControls';

/**
 * 把页面高度钉在「可视区」上，而不是 CSS 的 100dvh。
 *
 * 为什么必须用 JS：手机软键盘弹出时，减小的是 **visualViewport**，
 * 而 dvh / 100% 算的是布局视口，各浏览器对 dvh 是否随键盘变化行为不一致
 * （Android Chrome 实测 dvh 不变）。所以纯 CSS 方案在真机上解决不了
 * 「键盘一弹出来模拟器画面被顶出屏幕」。
 *
 * 这里读取 visualViewport.height 写进 --app-h，CSS 里各层高度都用它。
 * 键盘弹出 → visualViewport 变矮 → --app-h 变小 → 整页跟着收缩，
 * 画面始终留在可见区内。
 */
function useViewportHeight() {
  useEffect(() => {
    const vv = window.visualViewport;

    /* 记录「没有软键盘时」的视口高度，作为基准。 */
    let baseHeight = vv ? vv.height : window.innerHeight;
    /* 同步记录基准宽度。键盘弹出只改高度、不改宽度；
       横竖屏旋转两个方向都变。靠这个区分「键盘」和「旋转」。 */
    let baseWidth = vv ? vv.width : window.innerWidth;

    const apply = () => {
      const root = document.documentElement;
      if (!vv) {
        root.style.setProperty('--app-h', window.innerHeight + 'px');
        root.style.setProperty('--app-shift', '0px');
        return;
      }

      const h = vv.height;
      const w = vv.width;

      /* 视口变高（键盘收起/横竖屏切换）时刷新基准；
         键盘弹出时 vv.height 变小，基准不动，只算差值。

         横竖屏旋转会让视口**变矮**（844 → 390），旧写法只看 h >= baseHeight
         就把它当成键盘弹出，baseHeight 卡在竖屏的 844 不更新，--app-h 一直
         写 844px —— body 比视口高一倍，画面下半截溢出屏幕。

         宽度变化是旋转的可靠信号（键盘不改宽度），所以宽度变了就直接重设基准。 */
      const widthChanged = Math.abs(w - baseWidth) > 1;
      if (h >= baseHeight - 1 || widthChanged) {
        baseHeight = h;
        baseWidth = w;
      }

      /* --app-h 保持**基准高度**，页面高度不变 —— 画面不会被压缩，
         用户的画面尺寸也不会因为弹键盘而抖一下。 */
      root.style.setProperty('--app-h', baseHeight + 'px');

      /* --app-shift = 键盘占掉的高度差。
         软键盘弹出时，可见区从底部被吃掉一截，而 body 仍按基准高度排版，
         结果是下半部分藏到键盘后面、顶栏反而被推出视野。
         把整个内容上移这个差值，顶栏就重新回到可见区顶部。
         vv.offsetTop 是浏览器自己滚动的量，一并计入以免重复平移。 */
      const shift = Math.max(0, baseHeight - h - (vv.offsetTop || 0));
      root.style.setProperty('--app-shift', shift + 'px');
    };

    apply();
    vv?.addEventListener('resize', apply);
    /* 键盘弹出/收起在部分 Android 上只触发 scroll 不触发 resize */
    vv?.addEventListener('scroll', apply);
    window.addEventListener('resize', apply);
    window.addEventListener('orientationchange', apply);
    return () => {
      vv?.removeEventListener('resize', apply);
      vv?.removeEventListener('scroll', apply);
      window.removeEventListener('resize', apply);
      window.removeEventListener('orientationchange', apply);
    };
  }, []);
}

/* ------------------------------------------------------------------ 版本号

   两套版本号，用途不同，不要混用：

     RELEASE_VERSION  对外发布版本号。**只在正式推送到仓库 / 发 Release 时 +1**，
                      跟着 git tag 走，也是界面上显示的那个。
     WORK_VERSION     工作区迭代号。每打包一次给用户的内部测试版就 +1，
                      只在本地和给用户的测试包说明里用，不上界面、不推仓库。

   推送仓库时只改 RELEASE_VERSION 一处；WORK_VERSION 继续往上累加，
   用来区分「给用户测的第几版」，与仓库 tag 互不干扰。 */

/** 对外发布版本号 —— 跟 git tag 一致，界面显示的就是这个。只在推仓库时改。 */
const RELEASE_VERSION: string = '1.5.0';

/** 工作区迭代号 —— 每次打包给用户测就 +1。不显示在界面上。
    导出是为了让打包脚本（package.py）能读出来写进使用说明，
    界面上不引用它，用户看到的永远是发布号。

    沿用原开发工作区那条线（2.53.x → 2.59.0）的编号格式，不从 1.0.x 重起，
    这样内部迭代的历史是连续的，不会出现两套号对不上。 */
export const WORK_VERSION: string = '3.17.2';

/**
 * 内置机型 ROM —— 点一下直接加载开机。
 *
 * 文件放在 public/roms/，构建时原样复制到 dist/roms/，运行时按相对路径取，
 * 所以部署到任意子目录都能用（不能写绝对路径 /roms/，那样子目录会 404）。
 *
 * 机型不是按钮上写死的，而是由核心按 mapper 号 + PRG 大小自动分流
 * （见 ember_web_api.cpp 的 detectMachineType）：
 *   mapper 169 + PRG ≥1MB   → yuxing    裕兴
 *   mapper 168 + PRG ≥1MB   → sb97      小霸王 SB-97
 *   mapper 171 + PRG ≤128K  → bbg1      步步高 软驱一号
 *   mapper 171 + PRG ≤512K  → sb2000    小霸王 SB-2000
 *   mapper 171 + PRG >512K  → bbg98     步步高 98 型
 *   mapper 179 + PRG ≤512K  → pec9588   金字塔
 *   其余                    → fc        普通 FC 卡带
 *
 * 金字塔 PEC-586 与 PEC-686F 两个 ROM 共用 pec9588 这一个机型（上游也是这么分的），
 * 所以这里只摆一份。想换 ROM 直接选自定义 ROM 加载即可。
 */
/** 把相对路径解析成绝对 URL —— base 是 './' 时也能正确取到文件。 */
function resolveAsset(rel: string): string {
  return new URL(rel, document.baseURI).href;
}

/**
 * 机型清单类型。每一条对应 roms/ 目录里的一个 ROM 文件。
 *
 * 机型由核心按 mapper 号 + PRG 大小自动分流（见 ember_web_api.cpp 的
 * detectMachineType），所以这里不需要写机型名，只写给人看的标签和文件名。
 */
export interface MachineEntry {
  /** ROM 文件名，位于 roms/ 目录下 */
  file: string;
  /** 下拉框里显示的名字 */
  label: string;
  /** 分组名，例如「学习机」。同组会归到一个 optgroup 里 */
  group: string;
  /**
   * 机型名（yuxing / bbg98 / bbg1 / sb97 / sb2000 / pec9588 / cec1）。
   * 填了表示这是**裸 ROM**（上游 ember/roms/*.rom，无 iNES 头），
   * 直接交给该机型，跳过 iNES 解析；不填则按 .nes 卡带正常解析。
   */
  machine?: string;
  /** 鼠标悬停提示，可省略 */
  desc?: string;
}

/**
 * 落底清单 —— roms/machines.json 取不到时用它，保证下拉框不会是空的。
 *
 * 正常情况下机型由 machines.json 决定：以后要加内置机型，把 ROM 放进 roms/
 * 再往 machines.json 里加一行就行，不用改这里、也不用重新构建前端。
 */
const FALLBACK_ROMS: MachineEntry[] = [
  { file: 'yuxing_new1.nes', label: '裕兴 超级学习机 1 号', group: '学习机', desc: '裕兴 超级学习机 1 号' },
  { file: 'yuxing_v9.2-f.rom', machine: 'yuxingf', label: '裕兴 V9.2 · F型卡', group: '学习机', desc: '裕兴学习机' },
  { file: 'yuxing_v9.0-98.rom', machine: 'yuxing98', label: '裕兴 V9.0 · 98型卡', group: '学习机', desc: '裕兴学习机' },
  { file: 'bbg98_bios.rom', label: '步步高 98 型', group: '学习机', desc: '步步高 98 型' },
  { file: 'bbg1_bios.rom', label: '步步高 软驱一号', group: '学习机', desc: '步步高 软驱一号（128K 版）' },
  { file: 'suporv40.nes', label: '小霸王 电脑学习卡 V4.0', group: '学习机', desc: '小霸王 电脑学习卡 V4.0' },
  { file: 'sb97.rom', label: '小霸王 SB-97', group: '学习机', desc: '小霸王 SB-97' },
  { file: 'sb2000_bios.rom', label: '小霸王 SB-2000', group: '学习机', desc: '小霸王 SB-2000（512K 版）' },
  { file: 'pec9588.rom', label: '金字塔 PEC-9588', group: '学习机', desc: '金字塔 PEC-9588（PEC-586 / 686F 同机型）' },
  { file: 'cec1_v1.21.rom', label: '中华学习机 CEC-I v1.21', group: '学习机', desc: '中华学习机 CEC-I（苹果 II 兼容）' },
  { file: 'bung_v1.5a.rom', label: '邦谷 Dr.PC Jr. V1.5a', group: '学习机', desc: '邦谷 Dr.PC Jr.（Dendy 制式）' },
  { file: 'apple2plus.rom', label: '苹果 II+', group: '学习机', desc: '苹果 II+（Applesoft ROM，16 扇区引导）' },
  { file: 'apple2.rom', label: '苹果 II', group: '学习机', desc: '苹果 II 原版（Integer BASIC ROM，13 扇区引导）' },
];

/** 内置 ROM 所在目录（相对 dist 根，子目录部署也能取到）。 */
const ROM_DIR = 'roms';
/** 机型清单文件的相对位置（跟 roms/ 同目录，方便一起拷贝）。 */
const MACHINE_MANIFEST = 'roms/machines.json';

/**
 * 读机型清单。文件不存在、格式不对、字段缺失都退回 FALLBACK_ROMS，
 * 不让一个坏 JSON 把整个界面卡死。
 */
async function loadMachineManifest(): Promise<MachineEntry[]> {
  try {
    const res = await fetch(resolveAsset(MACHINE_MANIFEST), { cache: 'no-cache' });
    if (!res.ok) return FALLBACK_ROMS;
    const raw: unknown = await res.json();
    if (!Array.isArray(raw)) return FALLBACK_ROMS;
    const cleaned = raw
      .filter((it): it is Record<string, unknown> => !!it && typeof it === 'object')
      .filter((it) => typeof it.file === 'string' && it.file.length > 0 && typeof it.label === 'string')
      .map((it) => ({
        file: it.file as string,
        label: it.label as string,
        group: typeof it.group === 'string' && it.group ? (it.group as string) : '学习机',
        desc: typeof it.desc === 'string' ? (it.desc as string) : undefined,
        machine: typeof it.machine === 'string' && it.machine ? (it.machine as string) : undefined,
      }));
    return cleaned.length > 0 ? cleaned : FALLBACK_ROMS;
  } catch {
    // 离线打开、子目录部署取不到、JSON 坏了 —— 都走兜底
    return FALLBACK_ROMS;
  }
}


/** 下拉框里代表「当前运行的是本地 ROM 文件」的选项值 —— 和内置机型 id 区分开。
    选中它不会重新加载任何东西，只是让下拉框能显示当前正在跑的文件名。 */
const OPTION_LOCAL_ROM = '__local_rom__';

/** 状态机的中文说明。 */
const STATUS_TEXT: Record<string, string> = {
  idle: '待机',
  loading: '加载中',
  ready: '就绪',
  running: '运行中',
  paused: '已暂停',
  error: '出错',
};

function readDisplayPreference(key: string): string | null {
  try {
    return localStorage.getItem(key);
  } catch {
    return null;
  }
}

function storeDisplayPreference(key: string, value: string) {
  try {
    localStorage.setItem(key, value);
  } catch {
    // Storage may be unavailable. The controls still work for this page.
  }
}

export default function App() {
  /* 页面高度跟随可视区（软键盘弹出时收缩），必须最先执行 */
  useViewportHeight();

  const {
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
    getFramebuffer,
    frameRateMode,
    setFrameRateMode,
    setVolume,
    muted,
    toggleMute,
    captureScreenshot,
    sendKey,
    sendMouse,
    floppyStates,
    floppyMotorRef,
    floppyInsert,
    builtinFloppies,
    floppyInsertBuiltin,
    floppyInsertBlank,
    floppySetWriteProtected,
    floppyEject,
    floppySaveImage, diskOffer, cancelDiskOffer, writeSoftwareDisk, createDownloadBlank,
    hasLocalModem, localModemEnabled, localModemStatus, modemCanRecover, toggleLocalModem, modemEndpoint, setModemEndpoint, modemSignalsRef,
    printerPages,
    printerPageRevision,
    getPrinterLastPage,
    printerFlushPage,
    printerSetModel,
    printerSetPaper,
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
    saveState,
    loadState,
  } = useEmulator();

  /* 即时存档放在内存里：存档字节块通常几百 KB，刷新页面即失效。
     用 ref 不用 state —— 它只被读档按钮的 disabled 判断用到一次，
     塞进 state 会让整个界面在每次存档后重渲染一遍。 */
  const savedStateRef = useRef<Uint8Array | null>(null);
  const [hasSavedState, setHasSavedState] = useState(false);
  /* 作废旧存档。只在**换机型 / 换卡带**时调 —— 存档里记着机型和卡带指纹，
     换过之后对不上，loadState 必抛 stateCorrupt，界面会死机。
     复位不清：复位没有换机型/卡带，存档依然有效，读完能回到存的那一刻。
     ref 和 state 必须一起清：只清 ref 的话「读档」按钮还是可点的，
     点下去拿到 null 直接 return，看着像按钮坏了；只清 state 更糟，
     ref 里还留着旧数据，读进去照样崩。 */
  const clearSavedState = useCallback(() => {
    savedStateRef.current = null;
    setHasSavedState(false);
  }, []);

  /* ---- 界面音效 ----
     一次事件委托搞定全站：所有 <button> 按下时自动发声，不用在每个
     onClick 里手动加。用 pointerdown 而不是 click —— click 要等抬起，
     手感会慢半拍；实体按键本来就是按下即响。

     只挂 button，不挂 .lever 这类自定义控件（它们各自的 handler 里会
     调 uiSfx.toggle，因为拨杆要看「拨到开还是关」，音高不同）。

     静音跟随面板的静音开关：用户按静音是让整个程序闭嘴。 */
  useEffect(() => {
    setUiSfxMuted(muted);
  }, [muted]);

  useEffect(() => {
    const onDown = (e: PointerEvent) => {
      const el = e.target as HTMLElement | null;
      const btn = el?.closest('button');
      if (!btn || btn.disabled) return;
      /* 拨杆自己会响，跳过避免双响 */
      if (btn.closest('.lever')) return;
      uiSfx.key();
    };
    document.addEventListener('pointerdown', onDown, true);
    return () => document.removeEventListener('pointerdown', onDown, true);
  }, []);

  /* 主题：默认跟随系统，用户点顶栏图标后记住选择 */

  const [renderMode, setRenderMode] = useState<RenderMode>(() => {
    const preferred = readDisplayPreference('ember-web.renderMode');
    return preferred && Object.prototype.hasOwnProperty.call(renderModeLabels, preferred)
      ? preferred as RenderMode
      : 'webgl';
  });
  const [screenColor, setScreenColor] = useState<ScreenColor>(() => {
    const saved = readDisplayPreference('ember-web.screenColor');
    if (saved === 'color' || saved === 'green' || saved === 'gray') return saved;
    return readDisplayPreference('ember-web.greenScreen') === 'on' ? 'green' : 'color';
  });
  const modeInfo = renderModeLabels[renderMode];
  /* 画面平滑：默认开启双线性插值。
     照 ember win32 的 display.filter 设置（screen-window.cpp:326），
     但那边默认是 pixel。这里默认 smooth —— 关掉锐化和玻璃反光后
     画面偏硬，双线性能补一点柔和感，观感更接近 CRT。
     这一项只作用于 3D 电视模式，Canvas2D 走 putImageData 不经过着色器。 */
  const smooth = true;
  const [renderError, setRenderError] = useState<string | null>(null);
  /* 提示是「警告」还是「错误」。存档不支持这类只是说明限制，不是故障，配色不同。
     两者都允许手动关闭，并且 5 秒后自动消失 —— 之前复用同一个 state 又没人清，
     一条「这台机型还不支持存档」会一直挂在页面上直到刷新。 */
  const [noticeLevel, setNoticeLevel] = useState<'ok' | 'warn' | 'error'>('error');
  const noticeTimerRef = useRef<number | null>(null);
  const showNotice = useCallback((msg: string, level: 'ok' | 'warn' | 'error') => {
    setRenderError(msg);
    setNoticeLevel(level);
    if (noticeTimerRef.current !== null) window.clearTimeout(noticeTimerRef.current);
    noticeTimerRef.current = window.setTimeout(() => {
      setRenderError(null);
      noticeTimerRef.current = null;
    }, 5000);
  }, []);
  const [volume, setVolumeState] = useState(0.5);
  /* 截图后的提示文字，几秒后自动消失 */
  const [shotMsg, setShotMsg] = useState('');
  /* 触屏手柄：**默认关闭**，手机端也一样，由用户在侧栏开关里自己打开。
     曾按 pointer:coarse 在手机上默认打开，用户明确要求改回默认关。 */
  const [showTouchControls, setShowTouchControls] = useState(false);
  /* 虚拟键盘开关：学习机从启动起随时可能要打字，等系统自动弹键盘
     不可能（画布不是可输入元素），所以做成和手柄一样的显式开关。 */
  const [showVirtualKeyboard, setShowVirtualKeyboard] = useState(false);

  /* 系统输入法（软键盘）当前是否唤起。
     为什么要和 showVirtualKeyboard 分开：后者管的是**这条按键栏要不要显示**，
     前者管的是**系统输入法弹没弹**。两者本该独立 ——
     用户嫌系统键盘挡住按键栏时会手动把它收起来，但按键栏还要留着用
     （Esc、方向键、Ctrl 都在上面）。若合成一个状态，收起系统键盘就等于收起整条栏。
     现在的规则：
       · 开栏（顶栏 ⌨ 或侧栏复选框）→ 同时唤起系统输入法，用户此刻多半要打字
       · 点栏上的功能键 → 收起系统输入法，但栏留着（用户在用功能键，不想被挡）
       · 栏最右边那个 ⌨ 键 → 专门切换系统输入法，栏不动
     分工的理由：顶栏/侧栏管「整条栏的开关」，栏内那个键管「系统键盘的弹出」。
     两者混在一起会出「关不掉」—— 详见顶栏按钮 onClick 的注释。 */
  const [imeOpen, setImeOpen] = useState(false);
  const [showAbout, setShowAbout] = useState(false);

  /* 功能键（Esc/Tab/Ctrl/Alt）的发送节奏 —— 和 VirtualKeyboard 里 tapCode 一致：
     按下 → 120ms → 松开。系统输入法根本不会派发这几个键，只能靠可点的按钮
     直接调 sendKey，所以必须自己补「按下 + 松开」这一对。
     按住不放的连发这里不做：学习机系统的这几个键没有连发语义，
     真需要长按（如 Ctrl 配合别的键）后续再单独加。 */
  const tapFuncKey = useCallback(
    (code: string) => {
      sendKey(code, true);
      window.setTimeout(() => sendKey(code, false), 120);
    },
    [sendKey],
  );

  /* 修饰键（Ctrl/Alt）的「按住」状态。
     为什么要单独处理：Ctrl+C 中断程序、Alt+键 输入特殊字符，这类组合键
     必须**先按住修饰键、再按普通键**，点一下 Ctrl 就立刻松开的话组合永远
     凑不成。手机上又没有「按住不放」的手感（软键盘的修饰键通常也不发），
     所以做成开关：点一下锁定按住，再点一下松开，按钮高亮表示当前按住。

     状态用 ref 而不是 state 也够，但界面要高亮反馈，还是走 state。
     Esc/Tab/方向键不适用 —— 它们是瞬时动作键，保持按住只会让系统连续收键。 */
  const [heldModifiers, setHeldModifiers] = useState<Record<string, boolean>>({});

  /* 鼠标是否被模拟器捕获。
     捕获后整个页面进入「游戏输入独占」：键盘控制器会吞掉浏览器自己的快捷键，
     否则按 Tab 会跳走焦点、按空格会滚页面、按 F5 直接刷新 —— 游戏里根本没法操作。
     失焦时一并解除，避免切回来还停在独占态。 */
  const [mouseCaptured, setMouseCaptured] = useState(false);
  /* 捕获时锁定 Esc（捕获即全屏）。默认关闭 —— 行为与历史版本一致（Esc 退出捕获），
     开启后捕获会自动进入全屏并锁住 Esc，双击右键退出。触屏设备上 Pointer Lock
     不可用，开关只在桌面（非触屏）显示。 */
  const [escLockOn, setEscLockOn] = useState(
    () => readDisplayPreference('ember-web.escLock') === 'true',
  );
  const toggleEscLock = useCallback((next: boolean) => {
    setEscLockOn(next);
    storeDisplayPreference('ember-web.escLock', next ? 'true' : 'false');
  }, []);


  useEffect(() => {
    const handleBlur = () => {
      releaseInput();
      setHeldModifiers(current => Object.keys(current).length ? {} : current);
      setMouseCaptured(false);
    };
    window.addEventListener('blur', handleBlur);
    return () => window.removeEventListener('blur', handleBlur);
  }, [releaseInput]);

  const toggleModifier = useCallback(
    (code: string) => {
      setHeldModifiers((prev) => {
        const next = { ...prev };
        if (next[code]) {
          sendKey(code, false);
          delete next[code];
        } else {
          sendKey(code, true);
          next[code] = true;
        }
        return next;
      });
    },
    [sendKey],
  );

  /* 是否需要虚拟键盘 —— 只看**真实的触屏能力**。
     桌面浏览器有实体键盘，顶栏那个「键盘」按钮纯属多余；
     窗口宽度不能作为判据（PC 上把窗口拖窄并不是触屏设备）。

     为什么不用 matchMedia('(pointer: coarse)')：
     这个媒体特性在不少 Windows 机器上会误报为 coarse —— 装了触摸屏驱动、
     某些触摸板、甚至显卡/外设驱动注册的 HID 设备都会让它变成 coarse，
     结果就是普通 PC 上也冒出这个按钮。实测就踩到了这个坑。

     改用两个更硬的信号：
       · navigator.maxTouchPoints > 0  → 有几点触控能力
       · 'ontouchstart' in window      → 浏览器支持触摸事件
     两者取或。这两个都由浏览器内核直接给出，不会被外设驱动误报。 */
  const [kbCapable, setKbCapable] = useState(false);
  useEffect(() => {
    const compute = () => {
      /* 判据只认 maxTouchPoints —— 浏览器内核实测报告当前有几个触点。
         · 桌面台式机：0
         · 带触摸板的笔记本：0（触摸板不是触屏，不计入）
         · 真触屏设备（手机/平板/触屏本）：1 或更多
       */
      const touch = (navigator.maxTouchPoints ?? 0) > 0;
      setKbCapable(touch);
      /* 同步给 CSS，用来隐藏按钮 —— 首帧渲染前就能生效，避免闪一下 */
      document.documentElement.dataset.kbCapable = touch ? '1' : '0';
    };
    compute();

    /* 真收到触摸事件 → 确认是触屏设备，显示按钮。
       只做加法不做减法：触屏用户如果一直没碰屏幕，按钮不该因此消失。 */
    const onFirstTouch = () => {
      document.documentElement.dataset.kbCapable = '1';
      setKbCapable(true);
      window.removeEventListener('touchstart', onFirstTouch, true);
    };
    window.addEventListener('touchstart', onFirstTouch, true);

    /* 不监听 resize / orientationchange：判据里没有窗口尺寸。 */
    return () => {
      window.removeEventListener('touchstart', onFirstTouch, true);
    };
  }, []);

  /* 虚拟键盘锚点。栏内那个 ⌨ 键之外的唤起/收起都走这里。 */
  const vkbRef = useRef<VirtualKeyboardHandle | null>(null);

  /* 把底部栏栈的实测高度写进根节点 --stack-h。
     .drawer 是 position:fixed 的独立层，继承不到 .stage 上的变量，
     只能写在根节点。用 ResizeObserver 而不是 effect 里读一次：
     开/关手柄、开/关键盘栏都会改变栈高，必须跟着更新。

     以前的写法是把每条栏的高度硬编码再 calc 相加，多一条栏就错。
     实测高度对任意组合都成立。 */
  const stackRef = useRef<HTMLDivElement | null>(null);
  useEffect(() => {
    const el = stackRef.current;
    if (!el) return;
    const apply = () => {
      const h = el.getBoundingClientRect().height;
      document.documentElement.style.setProperty('--stack-h', h + 'px');
    };
    apply();
    const ro = new ResizeObserver(apply);
    ro.observe(el);
    return () => ro.disconnect();
  }, []);

  /* 面板展开高度的自适应上限。

     量出「电视机下沿 → 抽屉容器底边」之间的空隙：
       · 空隙宽裕 → 面板只长到空隙里，不遮住电视机
       · 空隙紧张（宽屏横屏、画面很高）→ 不设限，按老逻辑向上覆盖画面

     判断必须在布局完成、面板内容渲染之后做 —— 面板高度取决于机型外设项数，
     所以用 ResizeObserver 跟画面区和内容区，窗口尺寸/方向变了也重算。 */
  const panelBodyRef = useRef<HTMLDivElement | null>(null);
  const screenAreaRef = useRef<HTMLElement | null>(null);
  useEffect(() => {
    const area = screenAreaRef.current;
    const body = panelBodyRef.current;
    if (!area || !body) return;

    /* 一行约 44px（面板里最小的按钮/开关行）。不到 3 行说明空隙太小，
       硬塞进去只会挤成一坨，不如让它盖住画面。 */
    const MIN_USEFUL = 44 * 3;

    const apply = () => {
      const canvas = area.querySelector('canvas');
      /* 下边界取抽屉容器的底边 —— 它已经让开了底栏栈 + 8px 缝，
         就是面板展开后能到的最低位。
         以前这里量的是 .drawer-handle（独立把手条）的 top；
         把手删掉、入口挪进底栏之后，那个元素不存在了，
         再按它取几何会拿到 null 直接 return，导致 panelMode 一次都没被设置过 ——
         表现就是「面板明明盖住画面却不自动收起」。 */
      const drawerEl = document.querySelector('.drawer');
      if (!canvas || !drawerEl) return;

      const cRect = canvas.getBoundingClientRect();
      const dRect = drawerEl.getBoundingClientRect();

      /* 画面下沿 → 抽屉容器底边，就是可以安全占用的空隙 */
      const gap = dRect.bottom - cRect.bottom;
      /* 面板内容自然高度，上限仍是 62vh */
      const need = Math.min(body.scrollHeight, Math.round(window.innerHeight * 0.62));

      if (gap >= MIN_USEFUL) {
        /* 空隙宽裕：面板最多长到空隙那么高，不碰画面 */
        const limit = Math.min(gap, need);
        document.documentElement.style.setProperty('--panel-max-h', Math.floor(limit) + 'px');
        document.documentElement.dataset.panelMode = 'gap';
      } else {
        /* 空隙紧张：撤掉限制，CSS 退回 62vh，允许向上覆盖画面 */
        document.documentElement.style.removeProperty('--panel-max-h');
        document.documentElement.dataset.panelMode = 'overlay';
      }

      /* 上面那套「空隙 vs 需求」只决定**面板能长多高**，不等于面板真的没盖住画面。
         面板实际的底边不是抽屉容器底边（容器高 0，底边在底栏上方），
         面板自身 bottom:0 相对容器，再加 max-height 从底往上长 ——
         最终顶边 = 容器底边 - 面板实际高度。
         所以这里直接量「面板展开后会到哪」，跟画面下沿比一次：
         只要顶边会高过画面底边，就是真遮挡，标记 overlay 让自动开机把它收掉。 */
      const panelEl = document.querySelector('.sidebar');
      if (panelEl && panelEl.classList.contains('open')) {
        const pRect = panelEl.getBoundingClientRect();
        if (pRect.top < cRect.bottom) {
          document.documentElement.dataset.panelMode = 'overlay';
        }
      }
    };

    apply();
    const ro = new ResizeObserver(apply);
    ro.observe(area);
    ro.observe(body);
    window.addEventListener('resize', apply);
    window.addEventListener('orientationchange', apply);
    return () => {
      ro.disconnect();
      window.removeEventListener('resize', apply);
      window.removeEventListener('orientationchange', apply);
    };
  }, []);

  /* 窄屏时侧栏是抽屉，默认**展开**——否则用户看不到「选择 ROM」按钮，
     会以为界面缺东西。桌面端这个状态无影响（侧栏本来常驻）。
     手柄默认关闭，所以面板不需要为它让位。 */
  const [drawerOpen, setDrawerOpen] = useState(true);
  /* 正在加载的机型 id，用来在下拉框旁边转「加载中…」 */
  const [bootingId, setBootingId] = useState<string | null>(null);
  /* 下拉框当前选中的值。选完内置机型后保持选中。
     初值留空：空值不匹配任何 option，浏览器会显示第一个可选机型当占位，
     这样不需要额外造一个「请选择」的空选项。 */
  const [selectedMachine, setSelectedMachine] = useState<string>('');
  /* 当前运行的 ROM 是不是从「浏览」按钮选的本地文件。
     是 → 下拉框额外插入一项显示实际文件名（选它的值 OPTION_LOCAL_ROM），
     否则下拉框只列内置机型。用它而不是直接看 state.romName 判断，
     是因为内置机型加载后的 romName 是机型标签，两者要靠来源区分。 */
  const [loadedFromLocal, setLoadedFromLocal] = useState(false);
  /* 「浏览」按钮需要一个能由代码点开的 input，用 ref 直接触发 */
  const romFileRef = useRef<HTMLInputElement | null>(null);
  /* 机型清单。先放兜底值保证首屏就有菜单，再异步换成 roms/machines.json 的内容。 */
  const [machines, setMachines] = useState<MachineEntry[]>(FALLBACK_ROMS);
  useEffect(() => {
    let alive = true;
    void loadMachineManifest().then((list) => {
      if (alive) setMachines(list);
    });
    return () => {
      alive = false;
    };
  }, []);
  /* 下拉框的分组列表，按清单里首次出现的顺序排（不排序，让 machines.json 决定顺序）。 */
  const machineGroups = useMemo(() => {
    const seen: string[] = [];
    for (const m of machines) if (!seen.includes(m.group)) seen.push(m.group);
    return seen;
  }, [machines]);

  /* 面板**实际盖住画面**时把它收起来。
     开机 / 关机 / 复位都调一次 —— 按下这三个键说明要操作机器了，面板挡着就该让开。

     判据直接复用上面那段布局实测的结论 dataset.panelMode，不另算一套：

       'gap'      面板只长到画面下方的空隙里，**不遮挡** → 什么都不做
       'overlay'  空隙不够，面板向上覆盖画面，**遮挡** → 收起

     为什么不自量矩形：那段实测已经把 --panel-max-h（面板真实高度上限）、
     触屏手柄、虚拟键盘占位都算进去了，是「布局最终效果」的唯一真相。
     再写一套量法，迟早会和它对不上（同一个界面出现两种判断）。

     为什么不用设备类型 / 宽度阈值：同一档宽度下布局还会变 ——
     平板横屏、窄窗口笔记本、开着触屏手柄或虚拟键盘（会把面板顶高盖住画面），
     靠「是不是手机」猜必然有猜错的情况。量出来的遮挡才是真遮挡。

     桌面端天然不触发：侧栏是并排的常驻列，不盖画面，panelMode 那套只在窄屏生效，
     桌面下为 'gap'（或不设），所以这里不会误收。 */
  const collapseDrawerIfCoveringScreen = useCallback(() => {
    /* 桌面端直接跳过。它的侧栏是并排的常驻列，根本不存在「盖住画面」。

       桌面端 .drawer 是 display:contents，没有自己的盒子，
       getBoundingClientRect() 全 0，那段会算出 gap = 0 - 画面下沿 = 负数，
       于是落入「空隙紧张」分支、panelMode 变成 'overlay'。
       那个 'overlay' 对桌面毫无意义（桌面没有抽屉层），是测量方式的副产品。

       所以先排除「没有抽屉」的情形：只要 .drawer 不是 fixed 浮层就不管。 */
    const drawer = document.querySelector('.drawer');
    if (!drawer || getComputedStyle(drawer).position !== 'fixed') return;
    if (document.documentElement.dataset.panelMode === 'overlay') {
      setDrawerOpen(false);
    }
  }, []);


  /* 浏览本地文件：加载后直接开机，和选内置机型一样一气呵成。
     loadRom 只把状态置成 ready，这里补一次 powerOn。

     不传 machine 参数 —— 走 iNES 头解析，也就是 FC 卡带模式。
     学习机固件是裸 ROM、没有 iNES 头，只能从机型下拉框里选，不走这里。 */
  const handleLoadRom = useCallback(
    async (file: File) => {
      setBootingId(file.name);
      try {
        const arrayBuffer = await file.arrayBuffer();
        const ok = await loadRom(new Uint8Array(arrayBuffer), file.name);
        if (ok) {
          /* 下拉框切到「本地文件」项 —— 否则它仍停在上次选的内置机型名上，
             和实际在跑的东西对不上，看着像在跑学习机。 */
          setLoadedFromLocal(true);
          setSelectedMachine(OPTION_LOCAL_ROM);
          /* 换了卡带，旧存档同样作废 —— 之前这条路径漏了清，
             换 ROM 后按钮还亮着，一点读档就把上一张卡带的状态灌进来，直接死机。 */
          clearSavedState();
          powerOn();
          // 开机后若面板盖住画面才收起
          collapseDrawerIfCoveringScreen();
        }
      } catch (e) {
        showNotice(`加载失败：${(e as Error).message}`, 'error');
      } finally {
        setBootingId(null);
      }
    },
    [loadRom, powerOn, collapseDrawerIfCoveringScreen, showNotice, clearSavedState],
  );

  /* 点内置机型：取 ROM → 加载 → 自动开机。三步一气呵成，
     用户不需要再单独点「开机」。 */
  const handleBuiltin = useCallback(
    async (item: MachineEntry) => {
      try {
        setBootingId(item.file);
        const res = await fetch(resolveAsset(`${ROM_DIR}/${item.file}`));
        if (!res.ok) throw new Error(`取 ROM 失败 HTTP ${res.status}`);
        const buf = new Uint8Array(await res.arrayBuffer());
        const ok = await loadRom(buf, item.label, item.machine);
        // powerOn 是同步的，loadRom 成功就直接开机
        if (ok) {
          // 换成内置机型了，下拉框回到「内置机型」语义
          setLoadedFromLocal(false);
          /* 换了机型，旧存档的机型与卡带都对不上，读回去必然抛 stateCorrupt —— 直接作废。 */
          clearSavedState();
          powerOn();
          /* 开机了就把面板让开 —— 面板盖着画面没法操作机器。
             只在真的盖住画面时才收，没盖住就保持原样（用户可能还在面板里调设置）。 */
          collapseDrawerIfCoveringScreen();
        }
      } catch (e) {
        // 错误对象不能直接拼字符串，取 message
        showNotice(`加载失败：${(e as Error).message}`, 'error');
      } finally {
        setBootingId(null);
      }
    },
    [loadRom, powerOn, collapseDrawerIfCoveringScreen, showNotice, clearSavedState],
  );

  /* 即时存档与读档。
     存档字节块放内存里，不落盘 —— 刷新页面即失效，要长期留着得另外做下载功能。
     读档要求主机与卡带和存档时是同一种，换过机型就得重新存。 */
  const handleSaveState = useCallback(() => {
    try {
      savedStateRef.current = saveState();
      setHasSavedState(true);
      uiSfx.relay();
      showNotice('已存档', 'ok');
    } catch (error) {
      showNotice(error instanceof Error ? error.message : '存档失败', 'warn');
    }
  }, [saveState, showNotice]);

  const handleLoadState = useCallback(() => {
    const data = savedStateRef.current;
    if (!data) return;
    try {
      loadState(data);
      uiSfx.relay();
      showNotice('已恢复存档', 'ok');
    } catch (error) {
      showNotice(error instanceof Error ? error.message : '读档失败', 'warn');
    }
  }, [loadState, showNotice]);

  /* 下拉框选择：选中内置机型就加载并开机。
     浏览本地 ROM 由下拉框旁边的按钮负责，不占选项；
     没有「经典 FC 卡带」这种模式选项 —— 浏览时按 iNES 头解析就是卡带模式。 */
  const handleMachinePick = useCallback(
    (value: string) => {
      setSelectedMachine(value);
      /* 选中「本地文件」那一项不重新加载 —— 文件对象已经不在了（没留住 File 句柄），
         重复选它只会什么都没发生。当前画面不动就是正确行为。 */
      if (value === OPTION_LOCAL_ROM) return;
      const item = machines.find((m) => m.file === value);
      if (item) void handleBuiltin(item);
    },
    // machines 是异步换进来的，必须进依赖数组，否则闭包一直用兜底清单
    [handleBuiltin, machines],
  );

  const handleVolumeChange = useCallback(
    (v: number) => {
      setVolumeState(v);
      setVolume(v);
    },
    [setVolume],
  );

  /* 3D 电视底部控制面板（真实渲染出来的物理键）被点击。
     电源键按当前状态切换开/关机；旋钮用 hits 的 u 参数直接换算音量。 */
  const handlePanelControl = useCallback(
    (id: 'power' | 'volume', u: number) => {
      switch (id) {
        case 'power':
          if (state.status === 'running') powerOff();
          else if (state.status === 'ready' || state.status === 'paused') powerOn();
          break;
        case 'volume':
          /* u 是旋钮横向命中位置的 0~1。旋钮是圆的、点击左右半边表示加减，
             所以用「以中点为界」的二值判断比连续映射更好用 —— 连续映射会让
             点中心附近音量乱跳。左半 = 减 10%，右半 = 加 10%。 */
          {
            const delta = u < 0.5 ? -0.1 : 0.1;
            handleVolumeChange(Math.max(0, Math.min(1, volume + delta)));
          }
          break;
      }
    },
    [state.status, powerOn, powerOff, volume, handleVolumeChange],
  );

  const handleRenderFallback = useCallback(() => setRenderMode('canvas2d'), []);

  /* 渲染器的报错信息来自底层，长度不可控（WebGL 编译失败的日志能上千字）。
     截断到 60 字，保证提示条不撑开成一大片。 */
  const handleModeError = useCallback(
    (msg: string) => showNotice(msg.length > 60 ? `${msg.slice(0, 60)}…` : msg, 'error'),
    [showNotice],
  );

  const hasAnyPeripheral = useMemo(
    () => state.floppyDriveCount > 0 || state.hasPrinter || state.hasTape || state.hasMouse,
    [state.floppyDriveCount, state.hasPrinter, state.hasTape, state.hasMouse],
  );

  const running = state.status === 'running' || state.status === 'paused';

  /* 键盘栏一收起来（或关机），把还按着的修饰键全部松开。
     否则 Ctrl/Alt 锁住的状态会留在核心那边：之后用触屏手柄、实体键盘
     或方向键操作时，核心仍认为修饰键是按着的，所有输入都被当成组合键 ——
     表现就是「突然所有键都不灵」或「按 A 出来别的字符」。
     同理适用于切机型、复位、断电等任何让键盘栏消失的路径，
     所以判据用「键盘栏是否还在」，而不是只在开关的 onClick 里补一次。 */
  useEffect(() => {
    if (showVirtualKeyboard && running) return;
    setHeldModifiers((prev) => {
      const held = Object.keys(prev);
      if (held.length === 0) return prev;
      held.forEach((code) => sendKey(code, false));
      return {};
    });
    /* 顺带把系统输入法状态归零：关机/切机型之后，下次开栏必须重新唤起，
       不能因为残留 true 而以为键盘已经弹着（实际系统早就收掉了）。 */
    setImeOpen(false);
  }, [showVirtualKeyboard, running, sendKey]);

  /* 开机按钮的颜色类，对应整台机器的四态：
       is-off     没加载 ROM / 加载中 —— 灰蓝，按不了
       is-ready   已加载未开机         —— 蓝，可以开机
       is-on      运行中               —— 绿
       is-paused  已开机但暂停         —— 暗绿
     用状态机直接映射，不引入额外 state，避免两处状态不同步。 */
  const powerBtnStateClass =
    state.status === 'running' ? 'is-on'
    : state.status === 'paused' ? 'is-paused'
    : state.status === 'ready' ? 'is-ready'
    : 'is-off';

  return (
    <div className="app">
      <header className="topbar">
        <div className="brand">
          <img className="brand-mark" src="./brand-mark.png" alt="" />
          {/* 8 位点阵标题：用 Press Start 2P 开源点阵字体渲染 */}
          <span className="brand-name">Ember FC</span>
          <span className="brand-ver">v{RELEASE_VERSION}</span>
          {/* 学习机标记：宽屏显示文字，窄屏只留图标（CSS 切换）。
              手机上顶栏空间不够，文字会把它挤到换行。 */}
          {state.isLearningMachine && (
            <span className="tag-learn" title="学习机">
              <span className="lbl-full">学习机</span>
              <svg
                className="lbl-icon topbar-glyph"
                width="12" height="12" viewBox="0 0 16 16"
                aria-hidden="true"
              >
                <rect
                  x="1.3" y="3.8" width="13.4" height="8.4" rx="1.4"
                  fill="none" stroke="currentColor" strokeWidth="1.5"
                />
                <path
                  d="M4 6.3h1M6.7 6.3h1M9.4 6.3h1M12 6.3h.1M4 8.5h1M6.7 8.5h1M9.4 8.5h1M12 8.5h.1M5.4 10.5h5.2"
                  stroke="currentColor" strokeWidth="1.3" strokeLinecap="round"
                />
              </svg>
            </span>
          )}
        </div>
        <div className="topbar-right">
          <span className={`status status-${state.status}`} title={STATUS_TEXT[state.status] ?? state.status}>
            <span className="lbl-full">{STATUS_TEXT[state.status] ?? state.status}</span>
            {/* 窄屏用圆点表示状态，颜色已由 status-* 的配色区分 */}
            <span className="lbl-icon status-dot" aria-hidden="true" />
          </span>
          {/* 帧率：七段数码管 + 蚀刻说明字。
              用绿色变体（green → .seg.green .on 走 --sem-run）：
              帧率是「运行指标」，绿色在仪表上就是正常运转的意思，
              也和旁边琥珀色的状态读数区分开。 */}
          {running && (
            <span className="fps">
              {/* 同样补零定长：9.9→09.9、14.1→14.1、60.0→60.0。
                  否则帧率读数一变，顶栏里其他元素就左右跳。 */}
              <Seg
                value={state.fps.toFixed(1).padStart(4, '0')}
                dimLeadingZero
                green
                className="seg-sm"
              />
              <span className="fps-lbl">帧率</span>
            </span>
          )}
          <span className="mode-badge" title={modeInfo}>
            <span className="lbl-full">{modeInfo}</span>
            <span className="lbl-icon" aria-hidden="true">{renderMode === 'webgl' ? '▣' : '▢'}</span>
          </span>
          {/* 虚拟键盘开关：只在学习机机型出现（FC 卡带没有键盘）。
              放在顶栏而不是底部——底部会占掉画面高度，正是「键盘把画面
              顶出屏幕」的来源。

              只在需要软键盘的设备上显示：桌面浏览器有实体键盘，这个按钮
              纯属多余。判断用「触点数 or 窄窗口」——纯 CSS 的 pointer 特性
              在部分环境（无头浏览器、某些安卓 WebView）两个值都不匹配，
              靠它隐藏会失效。 */}
          {/* 触屏手柄开关：任何机型都能用（FC 卡带也能用手柄玩）。
              和侧栏那个复选框是同一个状态，顶栏这个是快捷入口 ——
              手机上侧栏是抽屉，要先展开再勾选，多两步。 */}
          <button
            type="button"
            className={`topbar-pad ${showTouchControls ? 'on' : ''}`}
            title={showTouchControls ? '收起触屏手柄' : '显示触屏手柄'}
            aria-pressed={showTouchControls}
            onClick={() => {
              setShowTouchControls((v) => !v);
              // 打开手柄时收起抽屉 —— 抽屉展开会盖住底部手柄（同侧栏复选框的处理）
              if (!showTouchControls) setDrawerOpen(false);
            }}
          >
            <span className="lbl-full">
              <svg className="lbl-glyph" width="13" height="13" viewBox="0 0 16 16" aria-hidden="true">
                <path
                  d="M4.6 3.4h6.8c1.5 0 2.1 1 2.3 2.4l.7 4.2c.2 1.4-.5 2.2-1.5 2.2-.8 0-1.2-.4-1.7-1.1l-.7-1c-.3-.4-.6-.5-1-.5H6.5c-.4 0-.7.1-1 .5l-.7 1c-.5.7-.9 1.1-1.7 1.1-1 0-1.7-.8-1.5-2.2l.7-4.2C2.5 4.4 3.1 3.4 4.6 3.4Z"
                  fill="none" stroke="currentColor" strokeWidth="1.4" strokeLinejoin="round"
                />
                <path d="M5.5 6.2h1.5M9 6.2h1.5" stroke="currentColor" strokeWidth="1.2" strokeLinecap="round" />
                <circle cx="6" cy="8.5" r="0.8" fill="currentColor" />
                <circle cx="10" cy="8.5" r="0.8" fill="currentColor" />
              </svg>
              {showTouchControls ? '收起' : '手柄'}
            </span>
              <svg
                className="lbl-icon topbar-glyph"
                width="14" height="14" viewBox="0 0 16 16"
                aria-hidden="true"
              >
                <path
                  d="M4.6 3.4h6.8c1.5 0 2.1 1 2.3 2.4l.7 4.2c.2 1.4-.5 2.2-1.5 2.2-.8 0-1.2-.4-1.7-1.1l-.7-1c-.3-.4-.6-.5-1-.5H6.5c-.4 0-.7.1-1 .5l-.7 1c-.5.7-.9 1.1-1.7 1.1-1 0-1.7-.8-1.5-2.2l.7-4.2C2.5 4.4 3.1 3.4 4.6 3.4Z"
                  fill="none" stroke="currentColor" strokeWidth="1.4" strokeLinejoin="round"
                />
                <path d="M5.5 6.2h1.5M9 6.2h1.5" stroke="currentColor" strokeWidth="1.2" strokeLinecap="round" />
                <circle cx="6" cy="8.5" r="0.8" fill="currentColor" />
                <circle cx="10" cy="8.5" r="0.8" fill="currentColor" />
              </svg>
          </button>
          {/* 虚拟键盘开关：只在学习机机型出现（FC 卡带没有键盘）。 */}
          {state.isLearningMachine && kbCapable && (
            <button
              type="button"
              className={`topbar-kb ${showVirtualKeyboard ? 'on' : ''}`}
              title={showVirtualKeyboard ? '收起键盘' : '展开键盘'}
              onClick={() => {
                /* 顶栏这个按钮只管**整条按键栏的开关**，纯取反。
                   不要在这里兼职切换系统输入法 —— 那样会出现「关不掉」：
                   栏开着且输入法弹着时点一下只收了输入法，栏还在；再点又把输入法叫回来，
                   用户就永远关不掉这条栏。
                   系统输入法的调出/收起交给按键栏最右边那个 ⌨ 键，
                   那里离手指近、且不承担「整栏开关」的职责，两者各管一件事。 */
                const next = !showVirtualKeyboard;
                setShowVirtualKeyboard(next);
                /* 开栏时顺手唤起输入法（用户此刻多半要打字）；
                   关栏时一并归零，避免下次开栏残留「以为已经唤起」的错状态。 */
                setImeOpen(next);
              }}
            >
              <span className="lbl-full">
                <svg className="lbl-glyph" width="13" height="13" viewBox="0 0 16 16" aria-hidden="true">
                  <rect
                    x="1.3" y="3.8" width="13.4" height="8.4" rx="1.4"
                    fill="none" stroke="currentColor" strokeWidth="1.5"
                  />
                  <path
                    d="M4 6.3h1M6.7 6.3h1M9.4 6.3h1M12 6.3h.1M4 8.5h1M6.7 8.5h1M9.4 8.5h1M12 8.5h.1M5.4 10.5h5.2"
                    stroke="currentColor" strokeWidth="1.3" strokeLinecap="round"
                  />
                </svg>
                {showVirtualKeyboard ? '收起' : '键盘'}
              </span>
              <svg
                className="lbl-icon topbar-glyph"
                width="14" height="14" viewBox="0 0 16 16"
                aria-hidden="true"
              >
                <rect
                  x="1.3" y="3.8" width="13.4" height="8.4" rx="1.4"
                  fill="none" stroke="currentColor" strokeWidth="1.4"
                />
                <path
                  d="M4 6.3h1M6.7 6.3h1M9.4 6.3h1M12 6.3h.1M4 8.5h1M6.7 8.5h1M9.4 8.5h1M12 8.5h.1M5.4 10.5h5.2"
                  stroke="currentColor" strokeWidth="1.2" strokeLinecap="round"
                />
              </svg>
            </button>
          )}
          <button
            type="button"
            className="topbar-about"
            title="关于本软件"
            onClick={() => setShowAbout(true)}
          >
            关于
          </button>
        </div>
      </header>

      {/* 提示条悬浮在画面上方，不占布局位 —— 出现/消失都不会把下面的画面和面板顶来顶去 */}
      {state.error && (
        <div className="toast toast-error" role="alert">
          <span>{state.error}</span>
        </div>
      )}
      {renderError && (
        <div className={`toast toast-${noticeLevel}`} role="alert">
          <span>{renderError}</span>
          <button
            type="button"
            className="toast-close"
            aria-label="关闭提示"
            onClick={() => setRenderError(null)}
          >
            ×
          </button>
        </div>
      )}

      <main className="stage">
        <section id="screen-area" className="screen-area" ref={screenAreaRef}>
          <EmulatorCanvas
            getFramebuffer={getFramebuffer}
            width={256}
            height={240}
            mouseEnabled={state.hasMouse}
            lockEscapeOnCapture={escLockOn}
            onMouseEvent={sendMouse}
            onMouseCapturedChange={setMouseCaptured}
            mode={renderMode}
            screenColor={screenColor}
            onFallback={handleRenderFallback}
            onModeError={handleModeError}
            powered={running}
            smooth={smooth}
            onPanelControl={handlePanelControl}
              panelVolume={volume}
          />
        </section>

        {/* 窄屏下栏：面板贴底悬浮。展开/收起入口在底栏右侧的「面板」按钮，
            和呼出键盘同一个交互位置 —— 不再有单独的把手条。 */}
        <div className={drawerOpen ? 'drawer open' : 'drawer'}>
        <aside
          className={drawerOpen ? 'sidebar open' : 'sidebar'}
        >
          <div className="sidebar-body" ref={panelBodyRef}>
          {/* 渲染：两个下拉共用一行；场频按钮与 Esc 锁定开关共用第二行。
              开关完整说明放悬浮提示（title），面板内只留最短文案。 */}
          <div className="panel">
            <h3 className="panel-title">渲染</h3>
            <div className="panel-row">
              <select
                className="periph-select"
                aria-label="画面渲染模式"
                value={renderMode}
                onChange={(event) => {
                  const next = event.currentTarget.value as RenderMode;
                  setRenderMode(next);
                  storeDisplayPreference('ember-web.renderMode', next);
                }}
              >
                {Object.entries(renderModeLabels).map(([key, label]) => (
                  <option key={key} value={key}>{label}</option>
                ))}
              </select>
              <select
                className="periph-select"
                aria-label="画面色彩"
                title="画面色彩"
                value={screenColor}
                onChange={(event) => {
                  const next = event.currentTarget.value as ScreenColor;
                  setScreenColor(next);
                  storeDisplayPreference('ember-web.screenColor', next);
                }}
              >
                {Object.entries(screenColors).map(([key, label]) => (
                  <option key={key} value={key}>{label}</option>
                ))}
              </select>
            </div>
            <div className="panel-row">
              <button
                type="button"
                className="btn btn-compact"
                onClick={() => setFrameRateMode(frameRateMode === '60' ? 'native' : '60')}
                title={
                  frameRateMode === '60'
                    ? '当前强制 60 Hz，原生 50 Hz 的机型会加速运行。点击恢复原生场频。'
                    : '当前按机型原生场频运行。点击强制 60 Hz。'
                }
              >
                {frameRateMode === '60' ? '强制 60 Hz' : '原生场频'}
              </button>
              {state.hasMouse && !kbCapable && (
                <label
                  className="switch"
                  title={escLockOn
                    ? '已开启：捕获鼠标会自动进入全屏，按 Esc 不退出，双击右键退出捕获并回到页面。点击关闭。'
                    : '已关闭：按 Esc 退出捕获。开启后捕获鼠标会自动进入全屏并锁住 Esc，双击右键退出。'}
                >
                  <input
                    type="checkbox"
                    checked={escLockOn}
                    onChange={(event) => toggleEscLock(event.currentTarget.checked)}
                  />
                  锁定 Esc
                </label>
              )}
            </div>
          </div>

          <div className="panel machine-controls">
            <h3 className="panel-title">控制</h3>
            <div className="panel-row machine-control-row">
              <button
                className={`btn power-btn ${powerBtnStateClass}`}
                onClick={() => {
                  uiSfx.relay();
                  if (running) powerOff();
                  else powerOn();
                  collapseDrawerIfCoveringScreen();
                }}
                disabled={!running && state.status !== 'ready'}
              >
                {running ? '关机' : '开机'}
              </button>
              <button
                className="btn"
                onClick={state.status === 'paused' ? resume : pause}
                disabled={!running}
              >
                {state.status === 'paused' ? '继续' : '暂停'}
              </button>
              <button
                className="btn"
                onClick={() => {
                  uiSfx.relay();
                  reset();
                  setHeldModifiers({});
                  collapseDrawerIfCoveringScreen();
                }}
                disabled={!running}
              >
                复位
              </button>
            </div>
            <div className="panel-row machine-state-row">
              <button className="btn" onClick={handleSaveState} disabled={!running}>
                存档
              </button>
              <button className="btn" onClick={handleLoadState} disabled={!running || !hasSavedState}>
                读档
              </button>
            </div>
          </div>

          <div className="panel">
            <h3 className="panel-title">机型/卡带</h3>
            <div className="machine-select-row">
              <select
                className="machine-select"
                value={selectedMachine}
                onChange={(e) => handleMachinePick(e.target.value)}
                disabled={bootingId !== null}
                aria-label="选择机型"
              >
                {/* 占位提示项。没有它，value 为空串时不匹配任何 option，
                    浏览器会把 selectedIndex 归 0，初始状态看着像「已经选中了裕兴」。
                    disabled 让用户展开列表后不能选回这一项 —— 它只是提示，不是选项。
                    加载 ROM 后也留着，列表结构保持稳定，不会因为选了东西就少一行。 */}
                <option value="" disabled>
                  请选择机型或卡带
                </option>
                {/* 正在跑本地文件时，把实际文件名作为当前项放在分隔线上面。
                    没有它，下拉框会一直显示上次选的内置机型名，与实际运行的
                    ROM 完全对不上。用 optgroup 当分隔线：它本身就是一条带标题的
                    分隔，标题写「本地 ROM」，下面挂的就是本机加载过的那张卡。
                    没加载本地文件时这一组整个不渲染，分隔线也就不出现。 */}
                {loadedFromLocal && state.romName && (
                  <optgroup label="本地 ROM">
                    <option value={OPTION_LOCAL_ROM}>{state.romName}</option>
                  </optgroup>
                )}
                {/* 内置机型各品牌分组。标题加「内置 ·」前缀，和上面「本地 ROM」组
                    形成明确对照 —— 否则两组标题看起来是平级的，读不出归属。
                    optgroup 不能嵌套，所以没法再套一层「内置机型」总标题，
                    只能靠每个分组标题都带前缀来表达。 */}
                {machineGroups.map((g) => (
                  <optgroup key={g} label={`内置 · ${g}`}>
                    {machines
                      .filter((m) => m.group === g)
                      .map((m) => (
                        <option key={m.file} value={m.file} title={m.desc}>
                          {m.label}
                        </option>
                      ))}
                  </optgroup>
                ))}
              </select>
              {/* 浏览本地 ROM 做成下拉框旁边的按钮：原先藏在选项列表底部，
                  用户要先展开、再滚到底才能找到，而且选中后还得退回原选项。 */}
              <button
                type="button"
                className="btn machine-browse"
                onClick={() => romFileRef.current?.click()}
                disabled={bootingId !== null}
                title="选择一个本地 .nes / .rom 文件加载"
              >
                浏览
              </button>
              {bootingId !== null && <span className="spin" aria-hidden="true" />}
            </div>
            {/* 选择本地文件用的隐藏 input —— 由旁边的「浏览」按钮点开 */}
            <input
              ref={romFileRef}
              className="hidden-input"
              type="file"
              accept=".nes,.NES,.rom,.ROM,.bin,.BIN"
              onChange={(e) => {
                const f = e.target.files?.[0];
                if (f) handleLoadRom(f);
                /* 清空 value：否则连续选同一个文件不会再触发 change */
                e.target.value = '';
              }}
            />
            {/* 加载中的提示由「浏览」按钮旁的 spinner 表示，这里不再另起一行文字 */}
            {/* 当前运行的 ROM。下拉框已经显示名字了，这里只补一行说明来源。
                来源做成独立的小标签（badge），和文件名分开放：
                本地文件用强调色，内置机型用中性色，一眼能分出是在跑自己导入的卡
                还是在跑自带的固件。文件名本身保持常规颜色，不被标签的着色带偏。
                文件名用 ellipsis 截断，完整名字放 title 里。 */}
            {state.romName && (
              <div className="rom-line" title={state.romName}>
                <span className={`rom-badge ${loadedFromLocal ? 'is-local' : 'is-builtin'}`}>
                  {loadedFromLocal ? '本地' : '内置'}
                </span>
                <span className="rom-file">{state.romName}</span>
              </div>
            )}
          </div>

          <div className="panel">
            <h3 className="panel-title">声音</h3>
            {/* 推子 + 七段数码管：照搬复古模板的控件形态，
                读数接真实音量（0~100），不是模板里的假数据。 */}
            <div className="panel-row">
              <Fader
                value={Math.round(volume * 100)}
                onChange={(v) => handleVolumeChange(v / 100)}
                label="音量"
                onTick={() => uiSfx.pick()}
              />
              {/* 补前导零显示成定长：5→005、50→050、100→100。
                  不补零的话位数一变，数码管宽度就变，旁边的推子跟着伸缩。
                  前导零位用灭段色（不发光），只有有效数字才点亮 —— 真仪表就是这样。 */}
              <Seg
                value={String(Math.round(volume * 100)).padStart(3, '0')}
                dimLeadingZero
                className="seg-sm"
              />
            </div>
            {/* 一键静音：不动音量条的值，只把输出压 0，取消时恢复原音量。
                拨杆的两种状态各有自己的音高，跟真机拨杆「咔」一声对应。 */}
            <Lever
              checked={muted}
              onChange={(next) => {
                toggleMute();
                uiSfx.toggle(next);
              }}
              label="静音"
            />
          </div>

          {/* ---- 截图：截的是机器画面本身，不含 3D 电视外壳和渲染效果 ---- */}
          <div className="panel">
            <h3 className="panel-title">截图</h3>
            <div className="panel-row">
              <button
                type="button"
                className="mini-btn wide"
                onClick={() => {
                  const ok = captureScreenshot();
                  setShotMsg(ok ? '已保存到下载目录' : '当前没有画面可截');
                  window.setTimeout(() => setShotMsg(''), 3000);
                }}
                disabled={state.status !== 'running'}
                title="把当前画面存成 PNG"
              >
                保存当前画面
              </button>
              {shotMsg && <span className="vol-val">{shotMsg}</span>}
            </div>
          </div>

          {hasLocalModem && (
            <NetworkModem powered={localModemEnabled} running={running} onPower={toggleLocalModem}
              endpoint={modemEndpoint} onEndpoint={setModemEndpoint} status={localModemStatus}
              signals={modemSignalsRef} onRecover={running && modemCanRecover ? () => {
                if (!window.confirm('复位会清除裕兴当前运行状态。确定退出等待？')) return;
                reset();
                setHeldModifiers({});
                collapseDrawerIfCoveringScreen();
              } : undefined} />
          )}

          {hasAnyPeripheral && (
            <PeripheralPanel
              floppyDriveCount={state.floppyDriveCount}
              floppyStates={floppyStates}
              floppyMotorRef={floppyMotorRef}
              onFloppyInsert={floppyInsert}
              builtinFloppies={builtinFloppies}
              onFloppyInsertBuiltin={floppyInsertBuiltin}
              onFloppyInsertBlank={floppyInsertBlank}
              onFloppyEject={floppyEject}
              onFloppySave={floppySaveImage}
              onFloppyWriteProtect={floppySetWriteProtected}
              hasPrinter={state.hasPrinter}
              printerPages={printerPages}
              printerPageRevision={printerPageRevision}
              onGetPrinterPage={getPrinterLastPage}
              printerModel={state.printerModel}
              printerPaper={state.printerPaper}
              printerPageHasContent={state.printerPageHasContent}
              printerPageSaved={state.printerPageSaved}
              paperHeadOffset={state.paperHeadOffset}
              onPrinterFlush={printerFlushPage}
              onPrinterSetModel={printerSetModel}
              onPrinterSetPaper={printerSetPaper}
              hasTape={state.hasTape}
              tape={tape}
              tapeReady={running}
              tapeExporting={tapeExporting}
              tapeError={tapeError}
              onTapeLoad={tapeLoad}
              onTapePlay={tapePlay}
              onTapeRecord={tapeRecord}
              onTapeStop={tapeStop}
              onTapeRewind={tapeRewind}
              getTapePositionMs={getTapePositionMs}
              onTapeExport={tapeExport}
            />
          )}

          <div className="panel">
            <Lever
              checked={showTouchControls}
              onChange={(next) => {
                setShowTouchControls(next);
                /* 打开手柄时顺手收起侧栏面板 —— 窄屏上侧栏是抽屉，
                   它展开时正好盖住底部的触屏手柄，用户会以为手柄
                   没出来（实测：390px 视口下手柄在 y=699，面板覆盖
                   同区域）。收起后手柄直接可见、也能立刻按。
                   关闭手柄时不主动改面板，交给用户自己控制。 */
                if (next) setDrawerOpen(false);
              }}
              label="触屏手柄"
            />

            {/* 虚拟键盘开关：学习机机型 + 触屏设备才出现。
                两个条件都要 ——
                  · 学习机：FC 卡带没有键盘，显示出来只会让人困惑
                  · 触屏：桌面有实体键盘，这个开关纯属多余
                触点判据用 maxTouchPoints（与顶栏按钮同一套），
                不用 pointer: coarse —— 触摸板会被报成 coarse，PC 上会误显示。 */}
            {state.isLearningMachine && kbCapable && (
              <Lever
                checked={showVirtualKeyboard}
                onChange={(next) => {
                  setShowVirtualKeyboard(next);
                  /* 打开就唤起系统输入法（用户此刻是要打字）；关闭时栏都没了，
                     输入法状态一并归零，避免下次开栏时残留「以为已经唤起」的错状态。 */
                  setImeOpen(next);
                  /* 和手柄一致：打开时收起面板，否则键盘被抽屉挡住 */
                  if (next) setDrawerOpen(false);
                }}
                label="虚拟键盘"
              />
            )}
          </div>
          </div>
        </aside>
        </div>
      </main>

      {/* ---- 底部栏栈 ----
          触屏手柄、虚拟键盘栏、底栏全部放进同一个文档流容器。
          这样它们自然上下堆叠、互不重叠，而 main 是 flex:1，
          画面区会自动收缩到剩下的高度，永远不会被顶出屏幕。

          为什么不再用 fixed 定位：fixed 元素脱离文档流、不占高度，
          main 不知道它存在，于是画面按全屏高度排版，被底部栏盖住/顶出。
          之前靠 calc 手算让位，只要多一条栏就必然算错。 */}
      <div className="bottom-stack" ref={stackRef}>
        {/* 手柄常驻挂载，用 CSS class 控制显隐 —— 条件渲染会直接增删 DOM，
            没有任何过渡，视觉上就是「啪」一下冒出来。改成常驻后由
            .touch-bar 的 max-height + .pad-wrap 的 translateY 做上滑动效。
            关闭时外面套 aria-hidden 并禁用内部 pointer-events，
            避免透明状态下还能误点到看不见的按键。 */}
        <div
          className={`touch-bar ${showTouchControls ? 'open' : ''}`}
          aria-hidden={!showTouchControls}
        >
          <div className="touch-bar-inner">
            <OnScreenController port={1} enabled={showTouchControls && running}
              onButtonDown={pressButton} onButtonUp={releaseButton} />
            <OnScreenController port={2} enabled={showTouchControls && running}
              onButtonDown={pressButton} onButtonUp={releaseButton} />
          </div>
        </div>


        {/* 功能键栏：Esc / Tab / Ctrl / Alt。
            为什么必须单独做一排按钮：虚拟键盘是「隐藏 textarea + 系统输入法」，
            系统输入法只派发它认识的键（Enter/Backspace/方向键），
            Escape、Tab、Ctrl、Alt 这些**根本不发 keydown**，所以软键盘里
            永远按不到 —— 学习机系统里退出、取消、Ctrl+C 中断程序全要用。
            这里直接调 sendKey 走核心的真实键位表，绕开输入法。

            只在虚拟键盘开关打开时出现：Esc 主要服务于打字场景，
            那时开关本来就是开的；关着的时候不占画面高度。 */}
        {showVirtualKeyboard && running && (
          <div className="func-keybar">
            {[
              ['Escape', 'Esc', false],
              ['Tab', 'Tab', false],
              ['ControlLeft', 'Ctrl', true],
              ['AltLeft', 'Alt', true],
              ['ArrowLeft', '←', false],
              ['ArrowUp', '↑', false],
              ['ArrowDown', '↓', false],
              ['ArrowRight', '→', false],
              ['Enter', '⏎', false],
            ].map(([code, label, isModifier]) => {
              /* 修饰键走「按住/松开」开关，其余是瞬时按键 */
              const held = isModifier && heldModifiers[code as string];
              return (
                <button
                  key={code as string}
                  type="button"
                  aria-pressed={isModifier ? !!held : undefined}
                  className={
                    'func-key' +
                    /* 方向键和回车都是符号型标签（←⏎），字号要放大一档才看得清 */
                    (/^(Arrow|Enter)/.test(String(code)) ? ' func-key-arrow' : '') +
                    (held ? ' func-key-held' : '')
                  }
                  /* 阻止按下时页面被拖动/选中，真机上 pointer 事件更可靠 */
                  onPointerDown={(e) => e.preventDefault()}
                  onClick={() => {
                    /* 点功能键 = 「我现在要用功能键，别让系统键盘挡着」。
                       所以先收起系统输入法（imeOpen=false 触发 VirtualKeyboard 里的 blur），
                       按键栏本身留着不动。
                       不这么做的话：用户手动收起系统键盘后 textarea 仍是 activeElement，
                       点这里浏览器会把点击算成对输入框的继续交互，系统键盘又弹回来盖住这排键。 */
                    setImeOpen(false);
                    isModifier ? toggleModifier(code as string) : tapFuncKey(code as string);
                  }}
                >
                  {label}
                </button>
              );
            })}
            {/* 键盘展开开关：放在方向键之后，作为这一排的最后一个键。
                为什么在这一排而不只在顶栏：用户手指已经在这一排上了，
                要打字时往上跑到顶栏找 ⌨ 不顺；就地放一个能直接调出/收起系统键盘。
                它不发送任何按键，只切换 imeOpen —— 所以不放进上面的键位表里，
                免得那张表混进「不是按键」的项。 */}
            <button
              type="button"
              aria-label={imeOpen ? '收起系统键盘' : '调出系统键盘'}
              title={imeOpen ? '收起系统键盘' : '调出系统键盘'}
              /* 不随状态换色：系统键盘一弹出来就把它自己盖住了，
                 变色用户根本看不到，还平白多一种视觉状态。
                 开/关只体现在 aria 与 title 上。 */
              className="func-key func-key-ime"
              onPointerDown={(e) => e.preventDefault()}
              onClick={() => setImeOpen((v) => !v)}
            >
              {/* 键盘 + 向上的箭头 = 「把键盘顶上来」。
                  箭头用 SVG 而不是文字符号：⌨ 之类的 emoji 在各家系统上
                  渲染差异极大（有的彩色有的单色、大小不一），
                  叠一个箭头更没法保证对齐。 */}
              <svg width="14" height="14" viewBox="0 0 16 16" aria-hidden="true">
                <path
                  d="M8 1.2 L11.4 4.6 M8 1.2 L4.6 4.6 M8 1.2 V7.4"
                  fill="none"
                  stroke="currentColor"
                  strokeWidth="1.6"
                  strokeLinecap="round"
                  strokeLinejoin="round"
                />
                <rect
                  x="1.4" y="8.6" width="13.2" height="6.2" rx="1.3"
                  fill="none" stroke="currentColor" strokeWidth="1.4"
                />
                <path
                  d="M4 11.2 H5.2 M7.4 11.2 H8.6 M10.8 11.2 H12"
                  stroke="currentColor" strokeWidth="1.1" strokeLinecap="round"
                />
              </svg>
            </button>
          </div>
        )}

        <footer className="bottombar">
          {state.isLearningMachine ? (
            <span>学习机键盘直通 · 方向键/Z/X/Enter 同时映射手柄</span>
          ) : (
            <span>方向键 移动 · Z = A · X = B · Shift = Select · Enter = Start</span>
          )}
          {showTouchControls && <span>2 号手柄 · WASD 移动 · J = A · K = B · U = Select · I = Start</span>}
          {state.hasMouse && <span className="hint-mouse">鼠标直接在画面上操作</span>}
          {/* 面板展开入口：原来是一条独立的把手条贴在底栏上方，
              面板从它下面滑出来时会穿过底栏和把手，视觉上很乱。
              改成放在底栏最右侧，和「呼出键盘」同一个交互位置 ——
              用户已经习惯在底栏这一行控制上下弹出的东西。
              桌面端侧栏常驻，没有抽屉，这个按钮由 CSS 的 .is-drawer-only 隐藏。 */}
          <button
            className={`bottombar-panel${drawerOpen ? ' on' : ''}`}
            onClick={() => setDrawerOpen((v) => !v)}
            aria-label={drawerOpen ? '收起面板' : '展开面板'}
            aria-expanded={drawerOpen}
            type="button"
            title={drawerOpen ? '收起面板' : '展开面板'}
          >
            <span className="bottombar-panel-icon">{drawerOpen ? '▾' : '▴'}</span>
            <span className="bottombar-panel-text">面板</span>
          </button>
        </footer>
      </div>

      <KeyboardController
        port={1}
        onButtonDown={pressButton}
        onButtonUp={releaseButton}
        enabled={running && !diskOffer}
        learningMachineMode={state.isLearningMachine}
        onSendKey={sendKey}
        exclusive={mouseCaptured}
      />
      <KeyboardController
        port={2}
        onButtonDown={pressButton}
        onButtonUp={releaseButton}
        enabled={running && !diskOffer}
        exclusive={mouseCaptured}
      />

      {/* 手机虚拟键盘：隐藏 textarea 锚住系统输入法，
          打出来的字符翻译成 KeyboardEvent.code 送进模拟器。 */}
      <VirtualKeyboard
        ref={vkbRef}
        enabled={imeOpen && showVirtualKeyboard && running && !diskOffer}
        onSendKey={sendKey}
        hasKeyboard={state.isLearningMachine}
      />

      {diskOffer && <SoftwareDiskDialog key={diskOffer.sha256} item={diskOffer} drive={floppyStates[0]}
        close={cancelDiskOffer} createBlank={createDownloadBlank} writeDisk={writeSoftwareDisk}
        save={() => floppySaveImage(0)} releaseInput={releaseInput} />}

      <AboutDialog
        open={showAbout}
        onClose={() => setShowAbout(false)}
        version={RELEASE_VERSION}
      />
    </div>
  );
}
