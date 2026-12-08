/*
 * ------------------------------------------------------------------------
 * 名称：uiSfx.ts
 * 说明：界面音效。按钮、开关、档位切换时发出的机械声。
 *
 *   为什么单独一个文件：audio/AudioRing.ts 是模拟器**声音输出**的通路，
 *   它写进的是核心产生的采样数据，任何多余的声音都会被当成 ROM 的音频。
 *   界面音效必须走另一条路 —— 自己开一个 AudioContext，直接连 destination，
 *   和模拟器音频完全隔离，互不干扰。
 *
 *   为什么全部合成而不是放音频文件：
 *     1. 部署包不带额外资源，单文件更干净
 *     2. 每个音效只有一两行代码，比管理 6 个 wav 简单
 *     3. 参数（频率、时长、衰减）可直接调，不需要重新导出音频
 *
 *   什么时候响：只在用户主动操作控件时。**不要挂在 hover 上** ——
 *   鼠标划过一排按钮连续响几十声，比不响更烦。
 * ------------------------------------------------------------------------
 */

/** 单例上下文。浏览器要求必须在用户手势里才能创建/恢复，所以懒创建。 */
let ctx: AudioContext | null = null;

/** 当前音量（0~1）。跟着面板音量的静音状态走，见 setUiMuted。 */
let muted = false;

/**
 * 取音频上下文。首次调用必须在用户手势（click / pointerdown）里，
 * 否则 Safari 会把它挂在 suspended 状态永远不出声。
 */
function ac(): AudioContext | null {
  try {
    if (!ctx) {
      const C = window.AudioContext || (window as unknown as { webkitAudioContext?: typeof AudioContext }).webkitAudioContext;
      if (!C) return null;
      ctx = new C();
    }
    if (ctx.state === 'suspended') void ctx.resume().catch(() => {});
    return ctx;
  } catch {
    return null;
  }
}

/** 短促的方波音，用于按键「哒」的一声。 */
function tone(freq: number, dur: number, type: OscillatorType, gain: number, slideTo?: number): void {
  if (muted) return;
  const c = ac();
  if (!c) return;
  const osc = c.createOscillator();
  const g = c.createGain();
  osc.type = type;
  osc.frequency.setValueAtTime(freq, c.currentTime);
  if (slideTo) osc.frequency.exponentialRampToValueAtTime(Math.max(20, slideTo), c.currentTime + dur);
  g.gain.setValueAtTime(gain, c.currentTime);
  g.gain.exponentialRampToValueAtTime(0.0001, c.currentTime + dur);
  osc.connect(g).connect(c.destination);
  osc.start();
  osc.stop(c.currentTime + dur + 0.02);
}

/** 滤波噪声，用于继电器「咔」、纸张「沙」这类非乐音。 */
function noise(dur: number, gain: number, lowpass: number): void {
  if (muted) return;
  const c = ac();
  if (!c) return;
  const len = Math.max(1, Math.floor(c.sampleRate * dur));
  const buf = c.createBuffer(1, len, c.sampleRate);
  const data = buf.getChannelData(0);
  for (let i = 0; i < len; i++) data[i] = Math.random() * 2 - 1;
  const src = c.createBufferSource();
  src.buffer = buf;
  const f = c.createBiquadFilter();
  f.type = 'lowpass';
  f.frequency.value = lowpass;
  const g = c.createGain();
  g.gain.setValueAtTime(gain, c.currentTime);
  g.gain.exponentialRampToValueAtTime(0.0001, c.currentTime + dur);
  src.connect(f).connect(g).connect(c.destination);
  src.start();
}

/**
 * 界面音效集合。
 *
 * 音色设计原则：**短、闷、低音**。复古机箱上的按键是塑料外壳里的机械触点，
 * 不是电子合成器的清脆声 —— 频率高了反而像现代 App，破坏年代感。
 */
export const uiSfx = {
  /** 普通按键：短促方波，像键帽触底 */
  key(): void {
    tone(220, 0.035, 'square', 0.05);
  },

  /** 开关拨动：加一点噪声，像拨杆滑过卡位 */
  toggle(on: boolean): void {
    tone(on ? 330 : 240, 0.045, 'square', 0.05);
    noise(0.018, 0.03, 4000);
  },

  /** 档位切换 / 下拉选择：比 key 高一档，区分「选了」和「按了」 */
  pick(): void {
    tone(420, 0.04, 'triangle', 0.05);
  },

  /** 继电器吸合：模拟器开机第一步的声音，也用于截图这类重动作 */
  relay(): void {
    noise(0.045, 0.14, 900);
    tone(140, 0.045, 'square', 0.06);
  },

  /** 纸张：连响四下，用于打印、软盘弹出 */
  paper(): void {
    for (let i = 0; i < 4; i++) {
      window.setTimeout(() => noise(0.055, 0.05, 3200), i * 105);
    }
  },

  /** 拒绝：操作不可用时的一声低哑提示 */
  deny(): void {
    tone(180, 0.16, 'sawtooth', 0.06, 90);
  },
};

/**
 * 静音界面音效。
 *
 * 由面板的音量静音开关驱动 —— 用户按下静音是想让整个程序闭嘴，
 * 这时界面还在「哒哒」响会很怪。
 */
export function setUiSfxMuted(value: boolean): void {
  muted = value;
}
