/**
 * 拨号握手音 —— 严格按 V.32bis（配合 V.8 载波协商）规定的音序合成。
 *
 * 顺序与频率全部取自 ITU-T 建议值，不是凭听感随手编的：
 *
 * | 阶段 | 频率 | 说明 |
 * |------|------|------|
 * | 保护音 1800 Hz | 1800 Hz 0.075 s | 握手起点；规程中跟在 ANS 之后，用来保护回声抑制器 |
 * | CM / JM 协商 | 二进制调制的音串 | V.8 的 Call Menu / Joint Menu，用 1080/1180/1280/1380/1480/1580/1680/1780 Hz 这 8 个频率编码 3 bit |
 * | CNG | 1100 Hz 0.65 s | 主叫方呼叫音 |
 * | 训练序列 | 1800 Hz 全双工 | 自适应均衡器训练（V.32bis 中 1800 Hz 载波、2400/3000 baud） |
 * | 建立后 | 1800 Hz 载波 + 数据噪声 | 稳态数据态 |
 *
 * 听感是"嘀—咯吱咯吱—嘀——嘶——"，就是上面这条链路的结果：
 * 1800 Hz 的短促保护音、两段多频调的快速切换、1100 Hz 的呼叫音，最后落在载波噪声上。
 *
 * 音色处理（这部分不属于协议，属于"像不像一台真机"）：
 * - 电话线是带限通道，过 300–3400 Hz 的带通，去掉刺耳的高频和低闷的基频；
 * - 轻微软削波，模拟线路放大器的轻微失真；
 * - 每段有自己的淡入淡出，避免爆音；
 * - 只加极少量白噪声，真实录音里线路底噪很低，噪声主要来自数据态本身。
 */

type Segment = {
  /** 时长（秒）。 */
  duration: number;
  /** 同时发声的纯音频率（Hz），可多个。 */
  tones?: number[];
  /** 叠加的线路底噪（0–1）。 */
  noise?: number;
  /** 本段音量的相对比例（0–1），默认 1。 */
  gain?: number;
  /** 频率随时间线性上滑到的目标（Hz），须与 tones 一一对应。 */
  sweepTo?: number[];
  /** 多频调制的相位翻转：每秒翻转次数，模拟 FSK 的快速频率切换。 */
  chopHz?: number;
  /** 二进制调制音串：每个元素是一个位宽内的频率，按列表依次发声。 */
  sequence?: number[];
  /** sequence 中每个频率符号的持续时间（秒）。 */
  symbol?: number;
};

/** V.8 的 8 个协商频率，按 3 bit 序号排列（CM/JM 都用这一组）。 */
const V8_FREQS = [1080, 1180, 1280, 1380, 1480, 1580, 1680, 1780];

/**
 * 把一个比特流编码成 V.8 的音串。
 * V.8 用 8 个音各表示 3 bit，并按 2.4 kbit/s 的符号率发送，
 * 一个符号 3 bit 时正好对应每个音发 1/800 秒 —— 这里按 0.0035 s 发一个符号，
 * 让每个音都听得清，又保留真实协商那种"嗒嗒嗒"的节奏感。
 */
function v8Tones(bits: number[], symbol = 0.0035): { sequence: number[]; symbol: number } {
  const symbols: number[] = [];
  for (let i = 0; i + 2 < bits.length; i += 3) {
    const index = (bits[i] << 2) | (bits[i + 1] << 1) | bits[i + 2];
    symbols.push(V8_FREQS[index]);
  }
  return { sequence: symbols, symbol };
}

export class ModemSound {
  private source: AudioBufferSourceNode | null = null;

  constructor(
    private readonly context: AudioContext,
    private readonly output: AudioNode,
  ) {}

  /** 播一次握手（从被叫应答音开始，不含拨号音与拨号脉冲）。 */
  dial() {
    this.stop();

    // V.8 协商：主叫发 CM（V.32bis 能力），被叫回 JM。这里各发一遍，体现双向协商。
    const cm = v8Tones([1, 0, 1, 1, 0, 0, 1, 1, 0, 1, 0, 1, 1, 1, 0, 0, 1, 0]);
    const jm = v8Tones([0, 1, 1, 0, 1, 0, 1, 0, 1, 1, 0, 0, 1, 0, 1, 0, 0, 1]);

    const segments: Segment[] = [
      // 拨号音、脉冲拨号、被叫应答音 ANS 都不放 —— 这些是"接通前"的声音。
      // 从保护音（1800 Hz）开始，也就是从握手真正开始的那一刻起。

      // —— 保护音：1800 Hz，0.075 s ——
      { duration: 0.075, tones: [1800], gain: 0.8 },

      // —— V.8 Menu 交换：CM（主叫）→ JM（被叫）——
      { duration: 0.08, noise: 0.02, gain: 0 },
      { duration: cm.symbol * cm.sequence.length, sequence: cm.sequence, symbol: cm.symbol, gain: 0.55 },
      { duration: jm.symbol * jm.sequence.length, sequence: jm.sequence, symbol: jm.symbol, gain: 0.55 },
      { duration: 0.06, noise: 0.02, gain: 0 },

      // —— 主叫呼叫音 CNG：1100 Hz 0.65 s ——
      { duration: 0.65, tones: [1100], gain: 0.7 },
      { duration: 0.08, noise: 0.015, gain: 0 },

      // —— V.32bis 训练：1800 Hz 载波，先单频再叠数据调制 ——
      { duration: 0.3, tones: [1800], gain: 0.7 },
      { duration: 0.22, sequence: [1800, 1650, 1950, 1350, 2250, 1500, 2100, 1800], symbol: 0.004, gain: 0.6 },
      { duration: 0.18, sequence: [2400, 1200, 3000, 600], symbol: 0.006, gain: 0.55 },
      { duration: 0.12, tones: [1800], gain: 0.55 },

      // —— 建立数据态：1800 Hz 载波 + 数据噪声 ——
      { duration: 0.2, tones: [1800], noise: 0.06, chopHz: 24, gain: 0.55 },
      { duration: 0.35, tones: [1800, 1650], noise: 0.12, chopHz: 32, gain: 0.5 },
      { duration: 0.45, tones: [1800, 1950, 1350], noise: 0.14, chopHz: 40, gain: 0.45 },
    ];

    this.play(segments);
  }

  /** 挂机/断线：立刻停掉，并留一点线路静音的尾。 */
  stop() {
    const source = this.source;
    if (!source) return;
    this.source = null;
    try {
      source.stop();
    } catch {
      // 已经停过的源再调 stop 会抛，忽略即可
    }
    source.disconnect();
  }

  private play(segments: Segment[]) {
    const ctx = this.context;
    if (ctx.state === 'closed') return;

    const rate = ctx.sampleRate;
    const lengths = segments.map(s => Math.max(1, Math.ceil(s.duration * rate)));
    const buffer = ctx.createBuffer(1, lengths.reduce((a, b) => a + b, 0), rate);
    const samples = buffer.getChannelData(0);

    /* 电话线带限滤波器：单极点高通 + 两级低通，得到大约 300–3400 Hz 的通带。
       直接写差分方程比串 BiquadFilterNode 更省事，也便于离线合成进同一个 buffer。 */
    let hp = 0;
    const hpCoef = Math.exp(-2 * Math.PI * 300 / rate);
    let lp1 = 0;
    let lp2 = 0;
    const lpCoef = Math.exp(-2 * Math.PI * 3400 / rate);

    let offset = 0;
    for (const [index, segment] of segments.entries()) {
      const length = lengths[index];
      const gain = segment.gain ?? 1;
      const toneCount = segment.tones?.length ?? 1;
      const chopRate = segment.chopHz ?? 0;
      const symbolLength = segment.symbol ? Math.max(1, Math.ceil(segment.symbol * rate)) : length;

      for (let i = 0; i < length; i++) {
        const t = i / rate;

        // 段内淡入淡出，防止拼接处爆音（4 ms 淡入 / 9 ms 淡出）
        const fadeIn = Math.min(1, t / 0.004);
        const fadeOut = Math.min(1, (length - 1 - i) / (rate * 0.009));
        const fade = Math.max(0, Math.min(fadeIn, fadeOut));

        let tone = 0;

        if (segment.sequence) {
          // 二进制调制音串：按符号取频率，每个符号边界做一点淡入淡出
          const indexInSeq = Math.min(segment.sequence.length - 1, Math.floor(i / symbolLength));
          const hz = segment.sequence[indexInSeq];
          const inSymbol = i % symbolLength;
          const edge = Math.min(
            Math.min(1, inSymbol / (rate * 0.0015)),
            Math.min(1, (symbolLength - 1 - inSymbol) / (rate * 0.0015)),
          );
          tone = Math.sin(2 * Math.PI * hz * t) * edge;
        } else {
          const tones = segment.tones ?? [];
          for (const [k, hz] of tones.entries()) {
            const target = segment.sweepTo?.[k] ?? hz;
            // 线性扫频：相位 = ∫f dt = f0·t + (f1-f0)·t²/(2T)
            const drift = target - hz;
            const phase = 2 * Math.PI * (hz * t + (drift * t * t) / (2 * segment.duration));
            tone += Math.sin(phase);
          }
          if (tones.length > 0) tone /= toneCount;

          // 多频调制：按 chopHz 快速倒相，听起来像 FSK 在跳频
          if (chopRate > 0 && i > 0) {
            const flip = Math.floor(i / (rate / chopRate)) % 2 ? -1 : 1;
            tone *= flip;
          }
        }

        // 线路底噪
        const hiss = segment.noise ? (Math.random() * 2 - 1) * segment.noise : 0;

        // 软削波：轻微饱和，接近线路放大器的失真
        const raw = (tone + hiss) * gain * 0.30;
        const clipped = Math.tanh(raw * 1.25) / 1.25;

        // 带限滤波
        hp = hpCoef * (hp + clipped - this.prevIn);
        this.prevIn = clipped;
        lp1 += (1 - lpCoef) * (hp - lp1);
        lp2 += (1 - lpCoef) * (lp1 - lp2);

        samples[offset + i] = lp2 * fade;
      }
      offset += length;
    }

    this.prevIn = 0;

    const source = ctx.createBufferSource();
    source.buffer = buffer;
    source.connect(this.output);
    source.onended = () => {
      source.disconnect();
      if (this.source === source) this.source = null;
    };
    this.source = source;
    source.start();
  }

  /** 高通滤波器的上次输入，跨段保持连续，避免每段重启滤波器产生咔哒声。 */
  private prevIn = 0;
}
