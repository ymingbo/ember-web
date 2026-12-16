import { useCallback, useEffect, useRef, useState } from 'react';
import { MouseEventKind, MouseButtons } from '../types/ember';
import { createTvRenderer, getLastTvError, type TvRenderer } from '../render/tvRenderer';
import { renderModeLabels, tintPixels, type RenderMode, type ScreenColor } from '../render/displayEffects';
import { createScanlineRenderer } from '../render/scanlineRenderer';

interface EmulatorCanvasProps {
  getFramebuffer: () => { data: Uint8ClampedArray | null; width: number; height: number };
  width?: number;
  height?: number;
  /** 是否启用鼠标输入（学习机/支持鼠标的机型） */
  mouseEnabled?: boolean;
  /** 捕获时锁定 Esc：开启 = 捕获即全屏 + keyboard.lock('Escape')，
      双击右键退出；关闭 = 仅捕获指针，按 Esc 由浏览器退出（传统行为）。
      移动端不支持 Pointer Lock，此开关不生效（上层在触屏设备上隐藏）。 */
  lockEscapeOnCapture?: boolean;
  /**
   * 鼠标捕获状态变化。捕获期间整个页面进入「游戏输入独占」，
   * 上层据此让键盘控制器吞掉浏览器快捷键 —— 见 KeyboardController 的 exclusive。
   */
  onMouseCapturedChange?: (captured: boolean) => void;
  /** 鼠标事件回调：坐标已转换为 256x240 帧坐标 */
  onMouseEvent?: (
    kind: number,
    x: number,
    y: number,
    dx: number,
    dy: number,
    buttons: number,
    wheel: number,
  ) => boolean;
  mode?: RenderMode;
  screenColor?: ScreenColor;
  onFallback?: () => void;
  /** 渲染路径出错时回报 */
  onModeError?: (message: string) => void;
  /**
   * 机器是否处于通电运行状态。
   *
   * 关机后帧缓冲**还在**（getFramebuffer 仍返回最后一帧的数据），
   * 所以不能用「有没有帧」判断该不该熄屏 —— 必须由外部告诉这里。
   * 为 false 时屏幕贴图全黑，电视机边框照常渲染。
   */
  powered?: boolean;
  /** 画面平滑：true 双线性，false 硬像素（默认） */
  smooth?: boolean;
  /** 3D 电视底部控制面板被点击。
   *  u/v 是控件内的局部参数 0~1（旋钮用 u 换算音量）。 */
  onPanelControl?: (id: 'power' | 'volume', u: number, v: number) => void;
  /* 当前音量 0..1，用来转动面板上的音量旋钮（刻度槽跟着转） */
  panelVolume?: number;
  /** 3D 电视底部控制面板的整体状态，用于驱动指示灯等显示 */
  onPanelState?: (state: { powered: boolean }) => void;
}

/**
 * 模拟器画面与鼠标输入转发。3D 电视和平面电视效果各使用一条 WebGL 渲染路径，
 * 平面电视效果共享画布与着色器，Canvas2D 负责原始像素输出和 WebGL 降级。
 *
 * 尺寸
 *   canvas 的 width/height 属性固定等于帧缓冲（256x240），那是绘图缓冲。
 *   显示尺寸完全交给 CSS 的 aspect-ratio: 4/3 + max-* 决定 —— 这里绝不写死
 *   像素宽高，否则容器一变就拉伸变形（早先画面看着像正方形就是这个原因）。
 *
 * 鼠标
 *   坐标按 canvas 的实际显示尺寸换算回 256x240 帧空间，缩放不影响精度。
 */

/* Keyboard Lock API（Chromium 68+）：全屏时锁定指定键，锁住后 keydown 直接
   到页面、UA 不再处理 —— 这是「Esc 不退出 Pointer Lock」的唯一标准手段。
   Firefox/Safari 没有：特性检测为空函数，行为退化为浏览器默认（Esc 可退出）。 */
interface LockableKeyboard { lock?: (keys?: string[]) => void; unlock?: () => void }
const keyboardApi = (): LockableKeyboard | undefined =>
  (navigator as Navigator & { keyboard?: LockableKeyboard }).keyboard;

export function EmulatorCanvas({
  getFramebuffer,
  width = 256,
  height = 240,
  mouseEnabled = false,
  lockEscapeOnCapture = false,
  onMouseCapturedChange,
  onMouseEvent,
  mode = 'webgl',
  screenColor = 'color',
  onFallback,
  onModeError,
  powered = false,
  smooth = false,
  onPanelControl,
  panelVolume,
}: EmulatorCanvasProps) {
  const renderPath = mode === 'webgl' || mode === 'canvas2d' ? mode : 'scanlines';
  const displayRef = useRef({ mode, screenColor });
  displayRef.current = { mode, screenColor };
  const canvasRef = useRef<HTMLCanvasElement>(null);
  const animationRef = useRef<number | null>(null);

  /* ------------------------------------------------------------------
     鼠标捕获（对齐上游 Ember 的做法）
     ------------------------------------------------------------------
     上游 win32 层的 raw-input.cpp::setMouseCapture 是：
       SetCursorPos + ClipCursor(1x1) + ShowCursor(FALSE)
     把系统光标钉死在一个点上并隐藏，之后只收硬件级相对位移 lLastX/lLastY。
     画面上就只剩学习机自己的指针 —— 真机就一支笔，不存在「两支指针对不齐」。

     浏览器对应的是 Pointer Lock：锁定后指针隐藏、系统只给 movementX/movementY，
     是同一套语义。用法见上游 help/manual/input.md：
       1. 点画面第一次点击只用来捕获，不送给机器
       2. 捕获后指针隐藏，移动和按键送给机器；同时进入全屏并锁住 Esc
       3. 双击右键释放（退出捕获并退出全屏）；Esc 被锁定不会退出
       4. 画面右下角提示「已捕获并全屏 · 双击右键退出」，4 秒后消失
     ------------------------------------------------------------------ */
  const [mouseCaptured, setMouseCaptured] = useState(false);
  /* 双击右键释放的判定窗口，取 400ms —— 和上游 kDoubleRightClick 一致。 */
  const DOUBLE_RIGHT_MS = 400;
  const lastRightDownRef = useRef(0);
  const rightArmedRef = useRef(false);
  /* 主动释放标记：releaseMouse 置位，pointerlockchange 消费后清零。
     区分「双击右键主动退出」和「Esc 被浏览器强制退出」——后者要连全屏兜底退出。 */
  const releasingRef = useRef(false);
  /* 捕获提示：上游是画面右下角一个提示框，4 秒后自动消失，复位后再显示。
     文本照抄上游 help/manual/input.md。 */
  const [captureHint, setCaptureHint] = useState(false);
  const hintTimerRef = useRef<number | null>(null);
  const imageDataRef = useRef<ImageData | null>(null);
  /* 2D 模式最近一次的帧比例，用于检测变化后重算画布 */
  const lastFbRatioRef = useRef<number>(0);
  const lastMousePosRef = useRef<{ x: number; y: number } | null>(null);
  /* 触控板模式：手指下指时的物理坐标基准点。手指位移 = 当前 - 基准，
     累加到最后一次指针位置 —— 指针不会被拽到手指处。 */
  const touchBaseRef = useRef<{ x: number; y: number } | null>(null);
  /* 触摸序列进行中：浏览器会在 touch 之后合成 mousemove/mousedown，
     坐标是**手指位置**。不屏蔽的话指针先按相对位移走一次、又被拽到手指处，
     触控板就失效了。 */
  const touchSequenceRef = useRef(false);
  /* 上一次的**屏幕**坐标（物理像素），用来算真实位移 */
  const lastScreenPosRef = useRef<{ x: number; y: number } | null>(null);

  /* 本次触摸是否发生过拖动（>10px），用来区分「点击」和「拖拽」 */
  const touchMovedRef = useRef(false);
  /* 本次触摸的累计位移，用于判定是否算拖动 */
  const touchAccumRef = useRef(0);
  /* canvas 绘制缓冲尺寸变化标记，渲染循环里据此重建投影矩阵 */
  const sizeChangedRef = useRef(false);
  /* 2D 路径的离屏 canvas，用于把原生帧放大铺满绘制缓冲 */
  const offscreenRef = useRef<HTMLCanvasElement | null>(null);
  /* 鼠标目标位置（帧坐标），鼠标事件更新它，渲染循环按 ±127 追过去 */
  /* 最后一次指针的 CSS 物理坐标（clientX/clientY），touchEnd 写 goal 时要用，
     保证 goal 永远是物理像素量纲。 */
  /* 画面在画布内的归一化矩形（0~1），由渲染器每帧提供。
     canvas 是 4:3 的整块，3D 电视机只占中间一块 ——
     鼠标必须按**画面矩形**换算，不能按整块 canvas，否则外框外面的黑边也会触发移动。 */
  const screenRectRef = useRef({ x0: 0, y0: 0, x1: 1, y1: 1 });
  /* 渲染器的长效引用：面板点击需要在 effect 之外拿到它做拾取。
     glRenderer 本身是 effect 里的局部变量，生命周期跟着 effect 走，
     这里只存一个引用副本，effect 重建时同步更新。 */
  const glRendererRef = useRef<TvRenderer | null>(null);
  /* 关机/未开机时喂给渲染器的全黑帧，让电视机边框照常出来、屏幕是灭的 */
  const blackFrameRef = useRef<Uint8Array | null>(null);
  /* 最后一帧的副本。CRT 关机动画要在断电之后继续拿它做压缩，
     但主机断电后 getFramebuffer 仍是上一帧的缓冲，随时可能被清零 ——
     拷一份存着，动画期间不受主机状态影响。 */
  const lastFrameRef = useRef<{ data: Uint8Array; w: number; h: number } | null>(null);
  /* 上一帧的通电状态。用来在 render 循环内部捕捉刚断电的那一瞬间。 */
  const wasPoweredRef = useRef(false);
  /* 待机画面是否已经画过。待机会停止 rAF，靠这个标记避免重复绘制，
     并在状态变化时把它复位以便重画。 */
  const idleDrawnRef = useRef(false);
  /* 重新拉起渲染循环的回调。effect 里挂上，powered 变化时调用。 */
  const kickRenderRef = useRef<(() => void) | null>(null);
  /* 通电状态用 ref 给渲染循环读，不放进 effect 依赖。
     放到依赖里的话，一关机整个 effect 就被销毁重建 —— dispose() 要拆掉
     并重建整条后处理链，实测顿 290ms，200ms 的关机动画会被整个吃掉。 */
  const poweredRef = useRef(powered);
  poweredRef.current = powered;
  /* 指针回到画面时要用第一帧重新定位，不能让机器把绝对坐标当位移。 */

  /* ------------------------------------------------------------------
     显示尺寸：按父容器的实际像素算「能塞下的最大 4:3 盒子」。
     CSS 里所有纯声明式写法都试过，都不行：
       width/height:auto  → 停在属性尺寸 256x240，只占容器几个百分点
       100%/100%          → 容器不是 4:3 时拉伸变形
       aspect-ratio + 100% → 两个方向抢高度，比例约束被忽略
     这里的算法最直接：宽取 min(容器宽, 容器高×4/3)，高由宽反推。
     ------------------------------------------------------------------ */
  /* 按可用宽高适配画布显示尺寸与绘制缓冲 —— fitSize（随容器）与全屏适配共用。 */
  const fitViewport = useCallback((availW: number, availH: number) => {
    const canvas = canvasRef.current;
    if (!canvas) return;
    /* 画布比例完全照 fceux-web：292:240，不再坚持 4:3。

       来源（em-fceux video.cpp:50-62 注释原文）：
         学习机版不能裁 —— 裕兴主菜单最底部那行「使用鼠标和键盘选择」
         正好落在被裁掉的下 8 行里，文字下半部分被切掉。
         所以把 IDX_H 改成 240（全幅输出），宽高比同步改成 292:240。
         292 是含左右 overscan 的幅面（IDX_W = 256 + 2*12 = 280，加上补边到 292）。

       es2Init 里还会 aspect *= 1.04 再进 mat4Persp，这里 buildMvp 是同一条链路，
       所以最终投影比例是 292/240 * 1.04 = 1.2653，和 fceux-web 一模一样。

       之前用 4:3（1.3333）比电视机外框（1.2492）宽 6.7%，
       外框无论怎么缩都得在左右各留一截黑边 —— 这就是「电视两边有黑边」。 */
    /* 画布比例必须跟「网格含底部面板」的实际比例一致，否则电视要么撑不满、
       要么超出画布被裁。

       网格（rim + 面板）实测：宽 2.0722（X ±1.0361）、高 1.8434（Y +0.8294 ~ -1.014）
       → 比例 1.1241。

       之前沿用的 292/240 = 1.2167 是「只有机身」时代的比例，画布比网格宽，
       电视横向怎么都撑不满（实测只占 83%，四周一圈空）。 */
    /* 2D 模式没有电视机模型：画布比例直接取帧缓冲的实际宽高比，
       画面铺满画布、既不留黑边也不变形。
       3D 模式用含面板的机身比例 TV_ASPECT。 */
    const TV_ASPECT = 2.0722 / 1.8434;
    const fb = getFramebuffer();
    const fbRatio = (fb.width > 0 && fb.height > 0) ? fb.width / fb.height : (292 / 240);
    const ratio = renderPath === 'webgl' ? TV_ASPECT : fbRatio;
    // 先按宽度撑满，若超出高度则改为按高度撑满
    let w = availW;
    let h = w / ratio;
    if (h > availH) {
      h = availH;
      w = h * ratio;
    }
    // 取整避免半像素导致的模糊
    const cssW = Math.floor(w);
    const cssH = Math.floor(h);
    canvas.style.width = `${cssW}px`;
    canvas.style.height = `${cssH}px`;

    /* 关键：canvas 的**绘制缓冲**必须跟着显示尺寸走。
       之前一直停在 256x240（等于帧缓冲原生尺寸），CSS 再把它拉到 1000px，
       等于 256x240 的图被拉伸 4 倍显示 —— 这就是「渲染分辨率非常低」的原因。
       3D 模型的投影视口也是按 canvas.width/height 算的，缓冲不改模型就占不满。

       乘 devicePixelRatio 是为了高分屏不发虚；上限 2 倍，避免 4K 屏上
       片元着色器（Phong + 噪声采样）把帧率拖垮。 */
    const dpr = Math.min(window.devicePixelRatio || 1, 2);
    const bufW = Math.max(1, Math.round(cssW * dpr));
    const bufH = Math.max(1, Math.round(cssH * dpr));

    if (canvas.width !== bufW || canvas.height !== bufH) {
      canvas.width = bufW;
      canvas.height = bufH;
      // 改缓冲尺寸会重置 WebGL 状态，渲染器要重建投影矩阵
      sizeChangedRef.current = true;
      if (idleDrawnRef.current) kickRenderRef.current?.();
    }
  }, [getFramebuffer, renderPath]);

  /* 按容器实际可用区域适配（减去 .screen-area 的内边距，避免贴边）。 */
  const fitSize = useCallback(() => {
    const canvas = canvasRef.current;
    const box = canvas?.parentElement;
    if (!canvas || !box) return;
    const cs = getComputedStyle(box);
    const padX = parseFloat(cs.paddingLeft) + parseFloat(cs.paddingRight);
    const padY = parseFloat(cs.paddingTop) + parseFloat(cs.paddingBottom);
    fitViewport(Math.max(1, box.clientWidth - padX), Math.max(1, box.clientHeight - padY));
  }, [fitViewport]);

  // ------------------------------------------------------------------
  // 鼠标坐标：屏幕像素 → 256x240 帧像素
  // ------------------------------------------------------------------
  const screenToFrame = useCallback(
    (clientX: number, clientY: number): { x: number; y: number } => {
      const canvas = canvasRef.current;
      if (!canvas) return { x: 0, y: 0 };
      const rect = canvas.getBoundingClientRect();
      const sr = screenRectRef.current;

      /* 按**画面矩形**换算，不是整块 canvas。

         画布 520x390，画面只占 x 53~466 / y 30~359（414x330）。
         之前用整块 canvas 换算，外框外面那圈黑边也被当成画面，
         鼠标在那里动也会触发 —— 就是「触发面积比移动面积大」。

         先归一化到 canvas 的 0~1，再映射到画面矩形的 0~1，最后乘帧尺寸。 */
      const nx = (clientX - rect.left) / Math.max(1, rect.width);
      const ny = (clientY - rect.top) / Math.max(1, rect.height);
      const u = (nx - sr.x0) / Math.max(1e-6, sr.x1 - sr.x0);
      const v = (ny - sr.y0) / Math.max(1e-6, sr.y1 - sr.y0);

      return {
        x: Math.max(0, Math.min(width - 1, u * width)),
        y: Math.max(0, Math.min(height - 1, v * height)),
      };
    },
    [width, height],
  );

  /* 一个 CSS 像素等于多少个帧像素（x/y 分别给）。
     捕获状态下拿不到真实坐标，只能靠这个比例把 movementX/Y 换算成帧单位。
     口径必须和 screenToFrame 一致：先除以 canvas CSS 宽度，再除以画面矩形占比，
     最后乘帧尺寸 —— 少一步，指针走的距离就和手差一个系数。 */
  const frameUnitsPerPixel = useCallback((): { x: number; y: number } => {
    const canvas = canvasRef.current;
    if (!canvas) return { x: 1, y: 1 };
    const rect = canvas.getBoundingClientRect();
    const sr = screenRectRef.current;
    return {
      x: (width / Math.max(1, rect.width)) / Math.max(1e-6, sr.x1 - sr.x0),
      y: (height / Math.max(1, rect.height)) / Math.max(1e-6, sr.y1 - sr.y0),
    };
  }, [width, height]);

  /* 判断指针是否落在画面矩形内。在画面外就不发位移。 */
  const isInsideScreen = useCallback((clientX: number, clientY: number): boolean => {
    const canvas = canvasRef.current;
    if (!canvas) return false;
    const rect = canvas.getBoundingClientRect();
    const sr = screenRectRef.current;
    const nx = (clientX - rect.left) / Math.max(1, rect.width);
    const ny = (clientY - rect.top) / Math.max(1, rect.height);
    return nx >= sr.x0 && nx <= sr.x1 && ny >= sr.y0 && ny <= sr.y1;
  }, []);

  const mapButtons = useCallback((e: React.MouseEvent): number => {
    let bits = 0;
    if (e.button === 0) bits |= MouseButtons.LEFT;
    if (e.button === 2) bits |= MouseButtons.RIGHT;
    if (e.button === 1) bits |= MouseButtons.MIDDLE;
    return bits;
  }, []);

  /* 鼠标移动：攒增量，每帧提交一次（见下方 render 里的 flushMouse）。

     这里有两个坑，都踩过了：
       1. 增量必须用**屏幕像素差**，不能用换算到 256x240 帧坐标后的差。
          按帧坐标算的话，画布放大到 1077px 宽时物理位移被压缩 4 倍，
          指针自然跟不上手 —— 这就是「鼠标移动太慢」的直接原因。
       2. 机器侧 syncFrame() 每帧把累积量钳到 ±127（8 位有符号），
          一次提交超过 127 的部分会被削掉。所以提交时按 100 一档拆分。
     绝对坐标 x/y 仍按帧坐标给（用于按下判定），位移用物理像素。 */
  /** 进入捕获：把系统光标锁进画面并隐藏，之后只收相对位移。

     同时锁 Esc。浏览器硬规则：非全屏下按 Esc 退出 Pointer Lock 是 UA 强制
     行为，JS 的 preventDefault 拦不住；唯一标准手段
     navigator.keyboard.lock(['Escape']) 只在整个页面处于全屏时生效。
     所以「Esc 不退出、只能双击右键退出」必须以全屏为前提。

     顺序敏感（实测踩坑）：必须**先 requestPointerLock 再 requestFullscreen**。
     Chromium 的 requestFullscreen 会消耗 transient activation，全屏先发起的话
     同一手势里紧接着的 requestPointerLock 会报「A user gesture is required」，
     结果全屏了却没捕获。反过来指针锁先拿手势，全屏紧随其后就能双双成功。 */
  const captureMouse = useCallback(() => {
    const canvas = canvasRef.current;
    if (!canvas || !mouseEnabled) return;
    /* 开关关闭：只捕获指针，不进全屏 —— Esc 由浏览器退出（传统行为）。 */
    if (!lockEscapeOnCapture) {
      try {
        const r = (canvas.requestPointerLock as (opts?: { unadjustedMovement?: boolean }) => Promise<void> | void)({ unadjustedMovement: true });
        if (r && typeof (r as Promise<void>).catch === 'function') {
          (r as Promise<void>).catch(() => {
            try { (canvas.requestPointerLock as () => Promise<void> | void)(); } catch { /* 忽略 */ }
          });
        }
      } catch {
        try { (canvas.requestPointerLock as () => Promise<void> | void)(); } catch { /* 忽略 */ }
      }
      return;
    }
    /* 开关开启：指针锁先请求；全屏必须等指针锁 Promise 成功后再发起。
       unadjustedMovement 用来关掉系统鼠标加速 —— 加速会让指针和手的位移不成比例，
       正好是「指针追不上」的另一半原因。不支持就当没有，不能让它抛异常。 */
    type LockWithOptions = (opts?: { unadjustedMovement?: boolean }) => Promise<void> | void;
    /* 全屏：只在指针锁建立后调用（见上方时序说明）。 */
    const startFullscreen = () => {
      try {
        if (!document.fullscreenElement && typeof canvas.requestFullscreen === 'function') {
          const fs = canvas.requestFullscreen() as unknown as Promise<void> | undefined;
          if (fs && typeof fs.catch === 'function') fs.catch((err) => {
            if (import.meta.env.DEV) console.warn('[capture] fullscreen 被拒：', err?.message ?? err);
          });
        }
      } catch { /* 全屏失败就退化：Esc 仍按浏览器默认行为 */
      }
    };
    const fn = canvas.requestPointerLock as unknown as LockWithOptions;
    try {
      /* 指针锁先请求；全屏必须等指针锁 Promise 成功后再发起 ——
         requestFullscreen 会消耗 transient activation，若 lock 还在挂起就同步
         发起全屏，全屏把手势吃掉，指针锁随即报「A user gesture is required」
         （实测踩坑）。等 lock 建立后再进全屏，两个都能成。 */
      const r = fn.call(canvas, { unadjustedMovement: true });
      if (r && typeof (r as Promise<void>).then === 'function') {
        (r as Promise<void>).then(startFullscreen, () => {
          /* 不支持 unadjustedMovement：退回普通指针锁，成功后同样进全屏。 */
          try {
            const r2 = (canvas.requestPointerLock as () => Promise<void> | void)();
            if (r2 && typeof (r2 as Promise<void>).then === 'function') {
              (r2 as Promise<void>).then(startFullscreen, () => {});
            } else {
              startFullscreen();
            }
          } catch { /* lock 失败就不进全屏，行为保持未捕获态 */ }
        });
      } else {
        startFullscreen();   // 老浏览器同步锁定
      }
    } catch {
      /* lock 调用本身抛异常：不进全屏，保持未捕获态 */
    }
  }, [mouseEnabled, lockEscapeOnCapture]);

  /** 退出捕获（双击右键走这里）：解除 Esc 锁定、退出指针捕获、退出全屏。
     releasingRef 标记「主动退出」，pointerlockchange 里据此区分
     主动退出与 Esc 强制退出（后者要连全屏一起兜底退出）。 */
  const releaseMouse = useCallback(() => {
    releasingRef.current = true;
    try { keyboardApi()?.unlock?.(); } catch { /* 不支持 keyboard API 就跳过 */ }
    if (document.pointerLockElement) document.exitPointerLock();
    if (document.fullscreenElement) void document.exitFullscreen();
  }, []);

  const handleMouseMove = useCallback(
    (e: React.MouseEvent<HTMLCanvasElement>) => {
      if (touchSequenceRef.current) return;   // 触摸序列中的合成事件，忽略
      if (!mouseEnabled || !onMouseEvent) return;
      const canvas = canvasRef.current;
      if (!canvas) return;

      /* ---- 捕获状态：只认相对位移，和上游 raw-input.cpp 一致 ----
         上游 RawInputCapture 在捕获时给的是 lLastX/lLastY（硬件级相对位移），
         x/y 一律传 0（screen-host-adapter.cpp:160）。
         这里 movementX/movementY 是浏览器给的同一类数据。 */
      if (mouseCaptured) {
        const dxRaw = e.movementX ?? 0;
        const dyRaw = e.movementY ?? 0;
        if (dxRaw === 0 && dyRaw === 0) return;
        /* 换算到标准帧单位：和 screen-host-adapter 的 frameUnitsPerPixel 同一个思路，
           用画面矩形的宽高。捕获时拿不到真实坐标，只能靠换算比例。 */
        const units = frameUnitsPerPixel();
        const dx = dxRaw * units.x;
        const dy = dyRaw * units.y;
        /* x/y 送 -1 表示「本轮没有绝对坐标」，核心侧据此走纯位移路径。
           关键点：**绝不能再 clamp 到画面边界**。

           之前把虚拟坐标钳在 0..width/height，到达边沿就停住，
           核心侧 setPointer 收到的目标也停在 255，指针就推不动了 ——
           表现是「画面有些地方滑不到」。而 Pointer Lock 下电脑光标
           其实无限可动、根本不存在边界，两边就此脱节。

           现在坐标解耦：前端只报位移，光标走到哪由 ROM 自己决定。 */
        onMouseEvent(MouseEventKind.MOVE, -1, -1, dx, dy, e.buttons, 0);
        return;
      }

      /* 先取上一次的物理坐标（用来算物理差值），**算完差之后再更新**。
         写成先更新会让差值永远为 0，指针完全不动。 */
      lastScreenPosRef.current = { x: e.clientX, y: e.clientY };
      // 指针位置换算成画面内的标准帧坐标（0~255），和 fceux 的 0..255 同一量纲
      const { x, y } = screenToFrame(e.clientX, e.clientY);

      /* MouseInput 契约里 x/y（绝对坐标）与 dx/dy（相对位移）是**并列的两套**：
           裕兴（mapper 169）用绝对坐标，自己维护上一帧位置算增量；
           步步高（mapper 171）用 dx/dy 当本帧位移。
         两个都必须给，缺一个就有机型动不了。 */
      const prev = lastMousePosRef.current;
      const dx = prev ? x - prev.x : 0;
      const dy = prev ? y - prev.y : 0;
      lastMousePosRef.current = { x, y };

      /* 指针在画面矩形外（外框外面那圈黑边）就不发位移。 */
      if (!isInsideScreen(e.clientX, e.clientY)) {
        if (onMouseEvent) {
          onMouseEvent(MouseEventKind.LEAVE, x, y, 0, 0, 0, 0);
        }
        return;
      }

      onMouseEvent(MouseEventKind.MOVE, x, y, dx, dy, e.buttons, 0);
    },
    [mouseEnabled, onMouseEvent, screenToFrame, isInsideScreen, mouseCaptured,
     frameUnitsPerPixel, width, height],
  );

  /* PC 鼠标点击 —— 必须和触摸路径一样，UP 延后到下一帧再发。

     裕兴读鼠标包要走 $4016 的时钟位（MouseYuxing::write 移位），
     而按键状态由 MouseYuxing::syncFrame 每帧锁存到 frameButtons_，
     loadPacket 才把锁存值打进包里。

     PC 鼠标按下抬起几乎是同一时刻（同一次事件循环里），
     DOWN 之后紧接着 UP，buttons_ 在 syncFrame 之前就被 0 覆盖了，
     程序采到的永远是「没按下」—— 表现就是点不动、开机动画跳不过去。
     触摸板之所以没事，是因为 handleTouchEnd 里用了 setTimeout(120) 延后发 UP。

     这里照抄同样的做法：DOWN 立刻发，UP 由定时器跨帧发。 */
  /* 面板命中优先于一切鼠标逻辑：先判断点的是不是电视机底部那些物理键。
     命中就吃掉这次事件，不再往下走捕获/转发 —— 面板是遥控器，不属于画面。

     必须放在 mouseEnabled 的 return **之前**：学习机没启用鼠标转发时
     mouseEnabled=false，若在后面判，面板就永远点不动了。 */
  /* 面板音量（0..1），渲染循环每帧读 —— 用 ref 避免闭包旧值 */
  const panelVolumeRef = useRef(0);
  useEffect(() => {
    panelVolumeRef.current = typeof panelVolume === 'number' ? panelVolume : 0;
  }, [panelVolume]);

  /* 当前被按下的面板控件 id，抬起时用它触发动作 */
  const panelPressedIdRef = useRef<'power' | 'volume' | null>(null);

  const handlePanelHit = useCallback(
    (clientX: number, clientY: number): boolean => {
      if (!onPanelControl) return false;
      const canvas = canvasRef.current;
      const renderer = glRendererRef.current;
      if (!canvas || !renderer) return false;
      const rect = canvas.getBoundingClientRect();
      const nx = (clientX - rect.left) / Math.max(1, rect.width);
      const ny = (clientY - rect.top) / Math.max(1, rect.height);
      if (nx < 0 || nx > 1 || ny < 0 || ny > 1) return false;
      const hit = renderer.hitTestPanel(nx, ny);
      if (!hit) return false;

      const id = hit.id as 'power' | 'volume';

      /* 按下：键帽先陷进面板（几何位移，见 renderer.setPanelPressed）。
         抬起时才真正触发动作 —— 跟真机按钮一样，按下有行程反馈，
         动作在松开瞬间发生。之前是按下即触发，没有任何视觉反馈。 */
      panelPressedIdRef.current = id;
      renderer.setPanelPressed(id);

      /* 音量旋钮例外：按住期间连续响应（拖动调音量），
         按下时立即按左右半区调整一次。 */
      if (id === 'volume') {
        onPanelControl(id, hit.u, hit.v);
      }
      return true;
    },
    [onPanelControl],
  );

  const handleMouseDown = useCallback(
    (e: React.MouseEvent<HTMLCanvasElement>) => {
      if (touchSequenceRef.current) return;   // 触摸序列中的合成事件，忽略
      /* 点中面板上的键：不捕获鼠标、不转发给机器 */
      if (handlePanelHit(e.clientX, e.clientY)) {
        e.preventDefault();
        return;
      }
      if (!mouseEnabled || !onMouseEvent) return;
      e.preventDefault();

      /* 还没捕获：这次点击**只用来捕获**，不送给机器。
         上游 screen-widget.cpp:246 的注释写得很清楚：
         「第一次点击只用来捕获，不把这次按下送给机器」。 */
      if (!mouseCaptured) {
        captureMouse();
        lastMousePosRef.current = screenToFrame(e.clientX, e.clientY);
        return;
      }

      /* 已捕获：双击右键释放（上游 kDoubleRightClick = 400ms）。
         判据是「上一次右键按下到现在不超过 400ms」，和上游一致。 */
      if (e.button === 2) {
        const now = performance.now();
        if (rightArmedRef.current && now - lastRightDownRef.current <= DOUBLE_RIGHT_MS) {
          rightArmedRef.current = false;
          releaseMouse();
          return;
        }
        rightArmedRef.current = true;
        lastRightDownRef.current = now;
      }

      /* 捕获状态下没有绝对坐标：送 -1 让核心走纯位移路径。
         clientX/Y 此时是锁顶点，本来也不能用来判定。 */
      const { x, y } = mouseCaptured
        ? { x: -1, y: -1 }
        : screenToFrame(e.clientX, e.clientY);
      /* 只在未捕获时记位置。捕获态 x/y 是 -1 哨兵，
         写进 lastMousePosRef 会污染触摸路径的坐标基准
         （两个模式共用这个 ref 做累加起点）。 */
      if (!mouseCaptured) lastMousePosRef.current = { x, y };
      onMouseEvent(MouseEventKind.DOWN, x, y, 0, 0, mapButtons(e), 0);
      /* 左键按下时要补一次跨帧抬起（触摸板靠 touchEnd 补，鼠标没有这一步）。
         只对左键补，右键/中键的语义是长按不放。 */
      if ((e.buttons & 1) !== 0) {
        window.setTimeout(() => {
          onMouseEvent(MouseEventKind.UP, x, y, 0, 0, 0, 0);
        }, 120);
      }
    },
    /* handlePanelHit 必须进依赖：它内部引用 onPanelControl，
       而 onPanelControl 每次 state.status 变化都会换新函数。
       漏掉它 → 一直用首次渲染的旧闭包 → 读到的 status 永远是初始值，
       表现就是「关机后点电视机电源键开不了机」。 */
    [mouseEnabled, onMouseEvent, screenToFrame, mapButtons, mouseCaptured,
     captureMouse, releaseMouse, DOUBLE_RIGHT_MS, handlePanelHit],
  );

  const handleMouseUp = useCallback(
    (e: React.MouseEvent<HTMLCanvasElement>) => {
      if (touchSequenceRef.current) return;   // 触摸序列中的合成事件，忽略

      /* 面板键抬起：恢复键帽位置，并在这里触发动作（按下只做视觉行程）。
         必须放在 mouseEnabled 判断之前 —— 学习机不转发鼠标时
         mouseEnabled=false，放后面就会卡在按下态永远不弹回。 */
      const pressedId = panelPressedIdRef.current;
      if (pressedId) {
        panelPressedIdRef.current = null;
        glRendererRef.current?.setPanelPressed(null);
        if (pressedId !== 'volume' && onPanelControl) {
          onPanelControl(pressedId, 0.5, 0.5);
        }
        return;
      }

      if (!mouseEnabled || !onMouseEvent) return;
      /* 捕获态没有绝对坐标，送 -1（见 applyMouse 的分流）。 */
      const { x, y } = mouseCaptured
        ? { x: -1, y: -1 }
        : screenToFrame(e.clientX, e.clientY);
      if (!mouseCaptured) lastMousePosRef.current = { x, y };
      /* 真实的抬起事件：如果 120ms 内已经由定时器补过 UP，这里再发一次也不会
         造成问题（buttons_ 置 0 是幂等的）。长按场景靠它。 */
      onMouseEvent(MouseEventKind.UP, x, y, 0, 0, 0, 0);
    },
    [mouseEnabled, onMouseEvent, screenToFrame, mouseCaptured, width, height, onPanelControl],
  );

  const handleMouseLeave = useCallback(
    (e: React.MouseEvent<HTMLCanvasElement>) => {
      if (touchSequenceRef.current) return;   // 触摸序列中的合成事件，忽略
      /* 捕获状态下指针被锁在画布里，浏览器的 leave 是噪声，忽略 ——
         真正的释放只认双击右键或 Esc（pointerlockchange 兜底）。 */
      if (mouseCaptured) return;
      /* 指针离开画布时把面板键弹回，避免卡在按下态 */
      if (panelPressedIdRef.current) {
        panelPressedIdRef.current = null;
        glRendererRef.current?.setPanelPressed(null);
      }
      if (!mouseEnabled || !onMouseEvent) return;
      const { x, y } = screenToFrame(e.clientX, e.clientY);
      lastMousePosRef.current = null;
      onMouseEvent(MouseEventKind.LEAVE, x, y, 0, 0, 0, 0);
    },
    [mouseEnabled, onMouseEvent, screenToFrame, mouseCaptured],
  );

  const handleWheel = useCallback(
    (e: React.WheelEvent<HTMLCanvasElement>) => {
      if (!mouseEnabled || !onMouseEvent) return;
      e.preventDefault();
      const { x, y } = screenToFrame(e.clientX, e.clientY);
      onMouseEvent(MouseEventKind.WHEEL, x, y, 0, 0, e.buttons, e.deltaY);
    },
    [mouseEnabled, onMouseEvent, screenToFrame],
  );

  /* ------------------------------------------------------------------
     触摸板
     ------------------------------------------------------------------
     手机没有鼠标，但裕兴/步步高的菜单要靠指针点。做法和 fceux-web 一致：
     维护一个「虚拟指针」坐标，手指在画面上拖动时按位移移动它，然后走
     和鼠标完全相同的通路（onMouseEvent），保证行为和 PC 一致。

     必须 setPointerCapture：手指滑出 canvas 边界（比如拖到面板上）时
     仍要继续收事件，否则拖动会中途断掉。
     触摸期间同时屏蔽浏览器派发的模拟鼠标事件，否则两套都送会让
     位移翻倍、指针跑得比手指快一倍。
     ------------------------------------------------------------------ */
  const handleTouchStart = useCallback(
    (e: React.TouchEvent<HTMLCanvasElement>) => {
      if (!mouseEnabled || !onMouseEvent || e.touches.length !== 1) return;
      e.preventDefault();
      const canvas = canvasRef.current;
      if (!canvas) return;
      canvas.setPointerCapture?.(e.touches[0].identifier);

      const touch = e.touches[0];
      // 手指落在画面外（外框黑边）不算操作
      if (!isInsideScreen(touch.clientX, touch.clientY)) return;
      touchMovedRef.current = false;
      touchAccumRef.current = 0;
      /* 触控板模式：下指只是"把手放上触摸板"，指针不动。
         这里只记下手指的物理坐标当基准，不往机器发任何东西。 */
      touchBaseRef.current = { x: touch.clientX, y: touch.clientY };
      touchSequenceRef.current = true;
      /* 位移累加的起点。lastMousePosRef 初始是 null（鼠标或拖动过才有值），
         给个画面中心当兜底，和 handleTouchMove 里的取值保持一致。 */
      if (!lastMousePosRef.current) {
        lastMousePosRef.current = { x: width / 2, y: height / 2 };
      }
    },
    [mouseEnabled, isInsideScreen, width, height],
  );

  const handleTouchMove = useCallback(
    (e: React.TouchEvent<HTMLCanvasElement>) => {
      if (!mouseEnabled || !onMouseEvent || e.touches.length !== 1) return;
      e.preventDefault();

      const touch = e.touches[0];
      /* 手指滑出画面（进到外框黑边、甚至拖到面板上）**不能 return**。
         已经 setPointerCapture 了，事件照常送达；这里拦掉的话，
         手指到了画面边沿位移就断了 —— 表现就是圆圈推不到最边上，
         和 PC 端那个"撞墙"是同一个病。

         只有还没经过 handleTouchStart 建立基准点时才需要丢弃。 */
      const base = touchBaseRef.current;
      if (!base) return;

      /* 触控板模式：手指位移换算成画面位移，**累加到指针当前位置**。
         指针不会跳到手指底下，只按手指挪了多少走多少。 */
      const dx = touch.clientX - base.x;
      const dy = touch.clientY - base.y;
      // 基准点随手指一起走，每帧只需增量
      touchBaseRef.current = { x: touch.clientX, y: touch.clientY };

      // 累计位移超过 10px 就认为是在拖动，抬起时不再补点击
      touchAccumRef.current += Math.abs(dx) + Math.abs(dy);
      if (touchAccumRef.current > 10) touchMovedRef.current = true;

      /* 物理像素 → 画面坐标的缩放比。
         必须按**画面矩形的实际像素宽高**算，不是整块 canvas：
         画面只占 canvas 中间一块，用 canvas 宽度当分母会让每像素对应更少的
         帧像素，指针走得比手指慢 —— 手指滑到头了指针还没到，看着像"撞墙"。 */
      const rect = canvasRef.current?.getBoundingClientRect();
      const sr = screenRectRef.current;
      const screenPxW = rect ? Math.max(1, (sr.x1 - sr.x0) * rect.width) : width;
      const screenPxH = rect ? Math.max(1, (sr.y1 - sr.y0) * rect.height) : height;
      const scaleX = width / screenPxW;
      const scaleY = height / screenPxH;

      const prev = lastMousePosRef.current ?? { x: width / 2, y: height / 2 };
      /* 原始累加位置 —— **不钳位**。
         钳了就回到"圆圈推到边上再也走不动"的老毛病：
         手指继续滑、位移却全被扔掉，学习机指针也就停住。
         PC 端靠解耦（只送位移、坐标送 -1）修掉撞墙，移动端同理。 */
      const rawX = prev.x + dx * scaleX;
      const rawY = prev.y + dy * scaleY;

      /* 本帧位移用**未钳位**的量，这是送给核心的真实位移。 */
      const moveX = dx * scaleX;
      const moveY = dy * scaleY;

      /* 内部记账保留未钳位值：下一次从这里继续累加，
         否则一旦撞边，钳位把超出部分吃掉，往回拉就有死区。 */
      lastMousePosRef.current = { x: rawX, y: rawY };

      /* 和 PC 端捕获模式一致：坐标送 -1 表示"本轮没有绝对坐标"，
         核心走 move() 纯位移路径，不维护坐标副本、不 clamp。
         ROM 光标走到哪由它自己决定 —— 画面上那支指针就是 ROM 画的。 */
      onMouseEvent(MouseEventKind.MOVE, -1, -1, moveX, moveY, 0, 0);
    },
    [mouseEnabled, onMouseEvent, width, height],
  );

  const handleTouchEnd = useCallback(
    (e: React.TouchEvent<HTMLCanvasElement>) => {
      if (!mouseEnabled || !onMouseEvent) return;
      e.preventDefault();
      if (e.touches.length > 0) return;

      /* 坐标送 -1：触摸拖动全程走位移路径（见 handleTouchMove），
         点击也必须在同一条路上 —— 否则 DOWN 一进来就是正值，
         核心 applyMouse 判定为"有绝对坐标"、调 setPointer，
         pointerActive_ 变 true，光标的内部位置被瞬间拉到那个绝对值上，
         点下去的位置就偏了。

         位置本来就不该由界面决定：圆圈显示的是"送出去多少位移"，
         ROM 光标在哪边由 ROM 自己算。 */
      const pos = { x: -1, y: -1 };

      /* 判别「点一下」还是「拖动」：
         手指几乎没动（< 10px）就当作点击 —— 补一对 DOWN/UP，
         菜单按钮才点得动。拖动过就不补，避免误触发。 */
      const moved = touchMovedRef.current;
      if (!moved) {
        /* DOWN 和 UP 不能在同一时刻连发。

           裕兴读鼠标包要走 $4016 的时钟位（MouseYuxing::write 移位），
           需要跨帧才能读到完整一包。DOWN/UP 同步发出时，
           机器还没读到「按下」就已经收到「抬起」，
           表现就是点不动 —— 开机动画跳不过去就是这个原因。

           所以这里只发 DOWN，UP 交给下一帧的定时器发。 */
        onMouseEvent(MouseEventKind.DOWN, pos.x, pos.y, 0, 0, MouseButtons.LEFT, 0);
        window.setTimeout(() => {
          onMouseEvent(MouseEventKind.UP, pos.x, pos.y, 0, 0, 0, 0);
        }, 120);
      } else {
        onMouseEvent(MouseEventKind.UP, pos.x, pos.y, 0, 0, 0, 0);
      }

      lastScreenPosRef.current = null;
      touchBaseRef.current = null;
      touchMovedRef.current = false;
      /* 合成 mouse 事件在 touchend 之后才派发，延后一拍才解除屏蔽。 */
      window.setTimeout(() => {
        touchSequenceRef.current = false;
      }, 400);
    },
    [mouseEnabled, onMouseEvent],
  );

  // ------------------------------------------------------------------
  // 渲染循环
  // ------------------------------------------------------------------
  useEffect(() => {
    const canvas = canvasRef.current;
    if (!canvas) return;

    let glRenderer: TvRenderer | null = null;
    let scanlineRenderer: ReturnType<typeof createScanlineRenderer> | null = null;
    let ctx2d: CanvasRenderingContext2D | null = null;

    const fallbackToCanvas = (detail: string) => {
      onFallback?.();
      onModeError?.(`${renderModeLabels[displayRef.current.mode]}渲染失败，已退回 Canvas2D：${detail}`);
    };

    if (renderPath !== 'canvas2d') {
      try {
        if (renderPath === 'webgl') {
          glRenderer = createTvRenderer(canvas);
          if (!glRenderer) throw new Error(getLastTvError() || '浏览器不支持 WebGL');
          glRendererRef.current = glRenderer;
          glRenderer.setSmooth(smooth);
        } else {
          scanlineRenderer = createScanlineRenderer(canvas);
        }
      } catch (error) {
        fallbackToCanvas(error instanceof Error ? error.message : String(error));
        return;
      }
    } else {
      ctx2d = canvas.getContext('2d', { alpha: false });
      if (!ctx2d) {
        onModeError?.('Canvas2D 上下文创建失败');
        return;
      }
      ctx2d.imageSmoothingEnabled = false;
      imageDataRef.current = ctx2d.createImageData(width, height);
    }

    let alive = true;
    screenRectRef.current = glRenderer?.getScreenRect() ?? { x0: 0, y0: 0, x1: 1, y1: 1 };
    const onContextLost = () => fallbackToCanvas('WebGL 上下文丢失');
    if (renderPath !== 'canvas2d') canvas.addEventListener('webglcontextlost', onContextLost);

    // 首次算一次，之后容器尺寸一变就重算
    fitSize();
    const box = canvas.parentElement;
    let ro: ResizeObserver | null = null;
    if (box && typeof ResizeObserver !== 'undefined') {
      ro = new ResizeObserver(() => fitSize());
      ro.observe(box);
    }
    // 窗口尺寸/旋转变化也要跟着重算（ResizeObserver 覆盖不到的情况）
    window.addEventListener('resize', fitSize);

    const render = () => {
      if (!alive) return;
      const { mode: selectedMode, screenColor: color } = displayRef.current;

      /* 画面矩形：3D 模式下电视机只占画布中间一块，2D 模式铺满整块。
         每帧同步，窗口缩放/换机型都自动跟着变。 */
      if (glRenderer) {
        screenRectRef.current = glRenderer.getScreenRect();
        glRenderer.setScreenColor(color);
        /* 指示灯跟着通电状态走：开机绿亮、关机暗。
           每帧设一次，开销只是一个 uniform 写入。 */
        glRenderer.setPanelLed(poweredRef.current);
        /* 旋钮刻度槽跟着音量转 —— 音量变了才重算，内部有阈值判断 */
        glRenderer.setKnobAngle(panelVolumeRef.current);
      }
      /* 2D 模式的画面矩形在下面 drawImage 时按实际内接矩形计算并写入 */

      /* 鼠标不在 render 里 flush。

         mousemove 事件里直接把绝对画面坐标交给 onMouseEvent，
         位移由 YuxingMachine::applyMouse 用相邻两次坐标的差值算出来
         —— 就是 fceux-web Port_SetMousePos_JS 的做法。
         指针走多远完全等于鼠标走多远。

         追赶/限速逻辑在**核心侧**（MouseYuxing::setPointer + syncFrame +
         loadPacket 的 pointerOld 结算），不放前端 —— 那是基线版定过的方案，
         前端不要再加一层。 */

      /* ---- CRT 关机动画：必须在取帧缓冲**之前**拦住 ----

         关机后 getFramebuffer() 每次都要走一遍主机侧状态查询，实测阻塞约 290ms。
         动画只有 200ms，被这一下就整个吃掉了 —— 首帧之后再也画不出第二帧。

         所以动画期间完全不碰帧缓冲，直接用缓存的最后一帧重绘。
         这段放在这里（而不是下面 live 判断之后）就是为了跳过 getFramebuffer。 */
      if (glRenderer) {
        /* 重新开机：立刻取消，否则上一轮余辉会残留在新画面后面。 */
        if (poweredRef.current) glRenderer.cancelCrtOff();
      }
      if (glRenderer && !poweredRef.current) {
        if (wasPoweredRef.current && lastFrameRef.current && !glRenderer.isCrtOffPlaying()) {
          /* 起点设在下一帧：点按到这一帧之间要跑 React 重渲染 + wasm 断电，
             若从点按时刻算，动画头一段会被直接跳过。 */
          glRenderer.startCrtOff(performance.now() + 1000 / 15);
        }
        if (glRenderer.isCrtOffPlaying() && lastFrameRef.current) {
          const lf = lastFrameRef.current;
          glRenderer.draw(lf.data, lf.w, lf.h);
          wasPoweredRef.current = false;
          animationRef.current = requestAnimationFrame(render);
          return;
        }
      }

      const { data, width: fbW, height: fbH } = getFramebuffer();

      /* 2D 模式下画布比例要跟着帧缓冲实际比例走。
         挂载时 fitSize 可能还没拿到 fb 尺寸（用了默认 292/240），
         首帧拿到真实尺寸后比例一变，画布必须重算，否则会差一点变形。 */
      if (renderPath !== 'webgl' && fbW > 0 && fbH > 0) {
        const want = fbW / fbH;
        if (lastFbRatioRef.current !== want) {
          lastFbRatioRef.current = want;
          fitSize();
        }
      }

      /* 没有画面（未开机 / 已关机）时**照样渲染**，只是屏幕贴图全黑。
         之前 data 为 null 就整段跳过，canvas 停在上一帧 —— 表现就是
         「点了关机，画面定在那里不灭」。电视机边框也必须一直画，
         否则没开机时画布是空的。 */
      /* 判据是**机器是否通电**，不是「有没有帧」——
         关机后 getFramebuffer 仍返回最后一帧的缓冲，按帧判断会一直画那帧，
         表现就是「关机了画面定住不灭」。 */
      const live = poweredRef.current && data && fbW > 0 && fbH > 0;

      /* CRT 关机动画期间：主机已经断电，但屏幕上要**继续画最后那一帧**，
         让着色器按动画参数把它压缩、收敛、熄灭。否则一断电就只剩黑帧，
         动画没有内容可播（画面会瞬间定死）。 */
      const crtAnimating = glRenderer ? glRenderer.isCrtOffPlaying() : false;
      if (!live && crtAnimating && glRenderer && lastFrameRef.current) {
        if (sizeChangedRef.current) {
          glRenderer.resize(canvas.width, canvas.height);
          sizeChangedRef.current = false;
        }
        const lf = lastFrameRef.current;
        glRenderer.draw(lf.data, lf.w, lf.h);
        wasPoweredRef.current = poweredRef.current;
        animationRef.current = requestAnimationFrame(render);
        return;
      }

      if (!live) {
        /* 开机过渡期：powered 已经是 true，但核心还没产出第一帧
           （getFramebufferPtr 短暂返回 0，fbW/fbH 都是 0）。
           **这里绝对不能停** —— 停了就没有人再去读帧缓冲，
           等核心出帧后画面也没人画，表现就是「关机后再开机有声音没画面」，
           画面是一片空（不是黑屏，是 canvas 被清空后的透明）。
           所以通电状态下继续等下一帧，核心一出帧 live 就会变 true。 */
        if (poweredRef.current) {
          animationRef.current = requestAnimationFrame(render);
          return;
        }
        // 用固定尺寸的黑帧喂渲染器：边框照常出来，屏幕是灭的
        const bw = 256;
        const bh = 240;
        if (!blackFrameRef.current || blackFrameRef.current.length !== bw * bh * 4) {
          blackFrameRef.current = new Uint8Array(bw * bh * 4);
          // alpha 也要置 255，否则渲染出来是透明
          for (let i = 3; i < blackFrameRef.current.length; i += 4) blackFrameRef.current[i] = 255;
        }
        if (glRenderer) {
          if (sizeChangedRef.current) {
            glRenderer.resize(canvas.width, canvas.height);
            sizeChangedRef.current = false;
            /* 尺寸变了要重画，否则黑帧还是旧尺寸的那张 */
            idleDrawnRef.current = false;
          }
          glRenderer.draw(blackFrameRef.current, bw, bh);
        } else if (scanlineRenderer) {
          scanlineRenderer.clear();
        } else if (ctx2d) {
          ctx2d.fillStyle = '#000000';
          ctx2d.fillRect(0, 0, canvas.width, canvas.height);
        }
        wasPoweredRef.current = poweredRef.current;
        /* 待机画面是静止的：这一帧之后如果没有尺寸变化，就没有任何东西会变。
           原来这里无条件续 rAF，等于空转着重复上传同一张黑帧、重跑整条
           后处理链（3D 电视外壳 + 4 级降采样 + 锐化 + 拉伸），实测把整页
           拖到 13fps —— 拖动侧栏音量推子时正是和它抢帧，手感发黏。
           现在画完就停，等 powered/尺寸/模式变化时由下面的 effect 重新拉起。

           **必须把 animationRef 置回 null**：它记的是「当前排队的 rAF」。
           停在 return 这里时，那个 rAF 已经执行完了、队列里是空的，
           但 animationRef 还留着旧 id。不清空的话，kick 里的
           「animationRef.current === null 才重启」判断永远不成立，
           开机后渲染循环拉不起来 —— 表现就是「关机后再开机有声音没画面」。 */
        animationRef.current = null;
        idleDrawnRef.current = true;
        return;
      }

      if (live) {
        if (glRenderer) {
          // 绘制缓冲尺寸变了（窗口缩放 / 换机型），投影矩阵要跟着重建
          if (sizeChangedRef.current) {
            glRenderer.resize(canvas.width, canvas.height);
            sizeChangedRef.current = false;
          }
          /* 存一份当帧，供关机动画压缩用。只在尺寸变化时重新分配。 */
          const lf = lastFrameRef.current;
          if (!lf || lf.w !== fbW || lf.h !== fbH) {
            lastFrameRef.current = { data: new Uint8Array(data.length), w: fbW, h: fbH };
          }
          lastFrameRef.current!.data.set(data as unknown as Uint8Array);
          glRenderer.draw(data as unknown as Uint8Array, fbW, fbH);
        } else if (scanlineRenderer && selectedMode !== 'webgl' && selectedMode !== 'canvas2d') {
          scanlineRenderer.draw(data, fbW, fbH, selectedMode, color);
        } else if (ctx2d) {
          let img = imageDataRef.current;
          if (!img || img.width !== fbW || img.height !== fbH) {
            // 帧缓冲尺寸变了（换机型），重新分配
            img = ctx2d.createImageData(fbW, fbH);
            imageDataRef.current = img;
          }
          img.data.set(data);
          tintPixels(img.data, color);
          /* 2D 路径：先把 256x240 画到离屏 canvas，再放大铺满绘制缓冲。
             ���接 putImageData 会忽略 CSS 缩放，在高分屏上又糊又小。 */
          const off = offscreenRef.current ?? document.createElement('canvas');
          offscreenRef.current = off;
          if (off.width !== fbW || off.height !== fbH) {
            off.width = fbW;
            off.height = fbH;
          }
          const octx = off.getContext('2d');
          if (octx) {
            octx.putImageData(img, 0, 0);
            ctx2d.imageSmoothingEnabled = false; // 像素风要保持硬边
            /* 画布比例已由 fitSize 取成帧缓冲的实际宽高比，
               这里直接铺满画布：画面既不变形，也不留黑边。 */
            ctx2d.imageSmoothingEnabled = false;
            ctx2d.drawImage(off, 0, 0, canvas.width, canvas.height);
            screenRectRef.current = { x0: 0, y0: 0, x1: 1, y1: 1 };
          } else {
            ctx2d.putImageData(img, 0, 0);
          }
        }
      }

      wasPoweredRef.current = poweredRef.current;
      animationRef.current = requestAnimationFrame(render);
    };

    /* 待机静止后循环会停掉。这个函数把它重新拉起来，
       同时清掉 idle 标记 —— 下次进待机分支必须真的重画一帧。 */
    kickRenderRef.current = () => {
      idleDrawnRef.current = false;
      /* 无条件重启：先 cancel 掉可能还挂着的那个，再排一个新的。
         不做「animationRef.current === null 才重启」的判断 ——
         animationRef 记的是「最后排队的 rAF id」，循环停下来后它仍是旧值，
         拿它当判空条件会漏掉「循环其实已经停了」的情况，
         开机后渲染就再也拉不起来（有声音没画面）。 */
      if (animationRef.current !== null) {
        cancelAnimationFrame(animationRef.current);
      }
      animationRef.current = requestAnimationFrame(render);
    };

    animationRef.current = requestAnimationFrame(render);

    return () => {
      alive = false;
      kickRenderRef.current = null;
      canvas.removeEventListener('webglcontextlost', onContextLost);
      window.removeEventListener('resize', fitSize);
      ro?.disconnect();
      if (animationRef.current) cancelAnimationFrame(animationRef.current);
      animationRef.current = null;
      glRendererRef.current = null;
      panelPressedIdRef.current = null;
      glRenderer?.dispose();
      scanlineRenderer?.dispose();
    };
  }, [getFramebuffer, width, height, renderPath, onFallback, onModeError, fitSize, smooth]);

  /* 待机静止后渲染循环会停。开机/关机这类状态变化必须把它重新拉起来，
     否则画面会停在旧的那个状态上（开机了但屏幕还是灭的）。
     powered 不在上面那个 effect 的依赖数组里 —— 放进去会让整条后处理链
     在每次开关机时被 dispose 重建，一次要顿 290ms（CRT 关机动画就是被这个吃掉的）。
     所以这里只做「叫醒」，不重建任何资源。 */
  useEffect(() => {
    kickRenderRef.current?.();
  }, [powered, mode, screenColor]);


  /* ---- 关机提示：未开机时在屏幕正中显示的电源图标与文字 ----
     canvas 的显示尺寸由 fitSize 算出来写进 style.width/height，
     覆盖层必须跟着同一个尺寸走，否则会偏出电视机屏幕。
     用 absolute + inset:0 撑满 canvas 所在的定位父元素是不够的 ——
     父元素 .screen-area 比画面大（含黑边），所以要按 canvas 的实际矩形定位。 */
  const [screenBox, setScreenBox] = useState<{ left: number; top: number; width: number; height: number; radius: number } | null>(null);

  /* 同步 Pointer Lock 的真实状态。
     用户按 Esc 时浏览器会自己解除锁定，这一步必须接住 ——
     否则前端以为还在捕获、继续按位移处理，实际系统已经在给真实坐标了。 */
  useEffect(() => {
    const onChange = () => {
      const locked = document.pointerLockElement === canvasRef.current;
      setMouseCaptured(locked);
      /* 把捕获状态报给上层：捕获期间键盘要独占，不能让浏览器拿走快捷键。 */
      onMouseCapturedChange?.(locked);
      if (locked) {
        /* 上游：捕获后画面右下角提示 4 秒自动消失。 */
        setCaptureHint(true);
        if (hintTimerRef.current) window.clearTimeout(hintTimerRef.current);
        hintTimerRef.current = window.setTimeout(() => setCaptureHint(false), 4000);
        /* 全屏下锁住 Esc：锁住后 UA 不再强制退出 Pointer Lock，Esc 的 keydown
           直接到达页面，由 exclusive 键盘拦截吞掉。非全屏/不支持时调用无效果，
           行为退化为浏览器默认。开关关闭时不锁，Esc 走浏览器退出。 */
        if (lockEscapeOnCapture) {
          try { keyboardApi()?.lock?.(['Escape']); } catch { /* 忽略 */ }
        }
      }
      if (!locked) {
        const wasReleasing = releasingRef.current;
        releasingRef.current = false;
        /* 解锁时清掉上一次的位置，下次点击重新按真实坐标算。 */
        lastMousePosRef.current = null;
        rightArmedRef.current = false;
        if (mouseEnabled && onMouseEvent) {
          /* 指针离开画面：停止核心侧虚拟指针推进（对齐上游 releasePointer）。
             坐标给画面中心，只是占位，LEAVE 不带位移。 */
          onMouseEvent(MouseEventKind.LEAVE, width / 2, height / 2, 0, 0, 0, 0);
        }
        /* Esc 强制退出（非主动释放）时浏览器只解 Pointer Lock、全屏还在 ——
           把全屏也一并退掉，让页面完整回到正常态，不留「无指针捕获的全屏」。 */
        if (!wasReleasing && document.fullscreenElement) void document.exitFullscreen();
      }
    };
    document.addEventListener('pointerlockchange', onChange);
    return () => {
      document.removeEventListener('pointerlockchange', onChange);
      if (hintTimerRef.current) window.clearTimeout(hintTimerRef.current);
    };
  }, [mouseEnabled, lockEscapeOnCapture, onMouseEvent, width, height, onMouseCapturedChange]);

  /* 全屏联动：进入全屏按整屏重新适配画布；退出全屏恢复容器适配。
     用户若用浏览器 UI（如 F11 之外的途径）直接退全屏而指针仍捕获，
     一并释放捕获，保证「全屏 ⇔ 捕获」状态一致。 */
  useEffect(() => {
    const onFsChange = () => {
      const canvas = canvasRef.current;
      if (!canvas) return;
      if (document.fullscreenElement) {
        fitViewport(window.innerWidth, window.innerHeight);
      } else {
        fitSize();
        if (document.pointerLockElement) releaseMouse();
      }
    };
    document.addEventListener('fullscreenchange', onFsChange);
    return () => document.removeEventListener('fullscreenchange', onFsChange);
  }, [fitViewport, fitSize, releaseMouse]);

  useEffect(() => {
    const sync = () => {
      const canvas = canvasRef.current;
      const box = canvas?.parentElement;
      if (!canvas || !box) { setScreenBox(null); return; }
      const r = canvas.getBoundingClientRect();
      const b = box.getBoundingClientRect();

      /* 覆盖层只能盖住【屏幕内腔】，不能盖整个 canvas ——
         3D 模式的电视机外框画在外壳网格上，盖到 canvas 全幅就把外框一起糊黑了。
         关机后外框要一直看得见（外壳走环境光）。

         screenRectRef 是渲染循环每帧从 glRenderer.getScreenRect() 同步的
         归一化矩形（按屏幕网格顶点投影算出）。2D 模式没有 3D 模型，
         该 ref 是 {0,0,1,1}，正好铺满整块画布。 */
      const sr = screenRectRef.current;
      if (!sr) { setScreenBox(null); return; }

      const x = r.left - b.left + r.width * sr.x0;
      const y = r.top - b.top + r.height * sr.y0;
      const w = r.width * (sr.x1 - sr.x0);
      const h = r.height * (sr.y1 - sr.y0);

      /* 内腔四角有圆弧倒角，覆盖层按矩形盖会露出一点角。
         用 border-radius 跟屏幕网格的圆角对齐（半径按宽度比例给）。 */
      setScreenBox({
        left: x,
        top: y,
        width: w,
        height: h,
        radius: Math.max(2, Math.round(w * 0.012)),
      });
    };
    sync();
    window.addEventListener('resize', sync);
    /* fitSize 改的是 canvas.style，不是窗口大小，resize 事件收不到；
       用一个轻量 rAF 轮询跟着它变（只在关机时才有覆盖层，开销可忽略）。 */
    let raf = 0;
    const tick = () => { sync(); raf = requestAnimationFrame(tick); };
    if (!powered) raf = requestAnimationFrame(tick);
    return () => {
      window.removeEventListener('resize', sync);
      if (raf) cancelAnimationFrame(raf);
    };
  }, [powered, renderPath]);

  return (
    <>
      <canvas
        // key 让切换模式时整块重建，否则拿不到新上下文
        key={renderPath}
        ref={canvasRef}
        className={renderPath === 'webgl' ? 'gl' : 'c2d'}
        width={width}
        height={height}
        onMouseMove={handleMouseMove}
        onMouseDown={handleMouseDown}
        onMouseUp={handleMouseUp}
        onMouseLeave={handleMouseLeave}
        onWheel={handleWheel}
        onTouchStart={handleTouchStart}
        onTouchMove={handleTouchMove}
        onTouchEnd={handleTouchEnd}
        onTouchCancel={handleTouchEnd}
        onContextMenu={(e) => mouseEnabled && e.preventDefault()}
        /* 捕获后光标由浏览器 Pointer Lock 自动隐藏；这里再显式给 none，
           防止个别浏览器锁定时仍残留箭头。未捕获时 crosshair 表示可点击捕获。 */
        style={{ cursor: mouseEnabled ? (mouseCaptured ? 'none' : 'crosshair') : 'default' }}
      />

      {/* 鼠标捕获提示：画面右下角，4 秒后自动消失（对齐上游）。
          捕获期间指针被隐藏，用户需要知道怎么退出来。 */}
      {captureHint && screenBox && (
        <div
          className="capture-hint"
          style={{
            left: `${screenBox.left}px`,
            top: `${screenBox.top}px`,
            width: `${screenBox.width}px`,
            height: `${screenBox.height}px`,
            borderRadius: `${screenBox.radius}px`,
          }}
        >
          <div className="capture-hint-box">{lockEscapeOnCapture ? '已捕获并全屏 · 双击右键退出' : '双击右键或 Esc 退出'}</div>
        </div>
      )}

      {/* 关机提示：电视机屏幕正中一个电源图标，下面两行字。
          只在未开机（powered=false）时出现，盖在黑色画面上。 */}
      {!powered && screenBox && (
        <div
          className="power-off-hint"
          style={{
            left: `${screenBox.left}px`,
            top: `${screenBox.top}px`,
            width: `${screenBox.width}px`,
            height: `${screenBox.height}px`,
            borderRadius: `${screenBox.radius}px`,
          }}
        >
          <svg
            className="power-off-icon"
            viewBox="0 0 24 24"
            fill="none"
            stroke="currentColor"
            strokeWidth="1.6"
            strokeLinecap="round"
            aria-hidden="true"
          >
            {/* 电源符号：圆弧留出上方缺口 + 一根竖线 */}
            <path d="M12 3.5 L12 11" />
            <path d="M7.2 6.4 A7.2 7.2 0 1 0 16.8 6.4" />
          </svg>
          <div className="power-off-title">已关机</div>
          <div className="power-off-sub">请加载镜像并开机</div>
        </div>
      )}
    </>
  );
}
