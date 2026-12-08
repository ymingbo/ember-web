/**
 * 复古控件：七段数码管 / 推子 / 拨杆开关
 *
 * 视觉与交互照搬 EMBER-FC 复古改造版模板：
 *   · 七段数码管用纯 SVG 画（不依赖字体，任何环境渲染一致）
 *   · 推子是凹槽 + 刻度 + 金属滑块，拖动改变值
 *   · 拨杆是两步式（steps(2,end)），开态滑块转琥珀色
 *
 * 与模板不同的是数据来源：模板的读数是假数据（随机帧率、写死磁盘扇区），
 * 这里全部接真实状态。
 */
import React, { useCallback, useRef, useState } from 'react';

/* ---------- 七段数码管 ---------- */

// 每段的几何：[x, y, w, h]，viewBox 0 0 20 34
const SEGP: Record<string, [number, number, number, number]> = {
  a: [3, 2, 14, 3],
  b: [16, 5, 3, 11],
  c: [16, 18, 3, 11],
  d: [3, 29, 14, 3],
  e: [1, 18, 3, 11],
  f: [1, 5, 3, 11],
  g: [3, 15, 14, 3],
};

// 每个数字点亮的段
const DIG: Record<string, string> = {
  '0': 'abcdef',
  '1': 'bc',
  '2': 'abged',
  '3': 'abgcd',
  '4': 'fgbc',
  '5': 'afgcd',
  '6': 'afgedc',
  '7': 'abc',
  '8': 'abcdefg',
  '9': 'abfgcd',
  '-': 'g',
  ' ': '',
};

interface SegProps {
  /** 要显示的字符串，逐字符渲染成数码管 */
  value: string | number;
  /** 数值后缀，例如「页」 */
  unit?: string;
  /** 绿色变体 */
  green?: boolean;
  /**
   * 前导零置灰：值为 0 的位不点亮（用灭段色画），只点亮有效数字。
   * 真仪表就是这样 —— 高位不显示的 0 是暗的，不是亮的。
   * 位置照旧占着，所以数码管总宽度不变。
   */
  dimLeadingZero?: boolean;
  className?: string;
}

export function Seg({ value, unit, green, dimLeadingZero, className }: SegProps) {
  const chars = [...String(value)];

  /* 找出第一个非零字符的位置，它前面的都是前导零。
     注意不能全为 0 时把所有位都置灰 —— 那样读数会整个消失，
     保留最后一位（0 的个位）是合理的。 */
  let firstSignificant = chars.findIndex((c) => c !== '0' && c !== '.');
  if (firstSignificant === -1) firstSignificant = chars.length - 1;

  return (
    <span className={`seg${green ? ' green' : ''}${className ? ` ${className}` : ''}`}>
      {chars.map((ch, i) => {
        if (ch === '.') {
          return (
            <svg key={i} viewBox="0 0 20 34" aria-hidden="true">
              <rect className="on" x="16" y="29" width="3" height="4" />
            </svg>
          );
        }
        const on = DIG[ch] ?? '';
        /* 前导零位：不点亮。画成「灭」色（#2b1d08），位置留着不塌。 */
        const isDim = !!dimLeadingZero && i < firstSignificant && ch === '0';
        return (
          <svg key={i} viewBox="0 0 20 34" aria-hidden="true">
            {Object.entries(SEGP).map(([k, [x, y, w, h]]) => (
              <rect
                key={k}
                className={isDim ? 'off' : on.includes(k) ? 'on' : 'off'}
                x={x}
                y={y}
                width={w}
                height={h}
              />
            ))}
          </svg>
        );
      })}
      {unit ? <span className="unit">{unit}</span> : null}
    </span>
  );
}

/* ---------- 推子 ---------- */

interface FaderProps {
  /** 0 ~ 100 */
  value: number;
  onChange: (v: number) => void;
  label?: string;
  /** 拖动时的回调，用于播 tick 音 */
  onTick?: () => void;
}

/**
 * 音量推子。左右两端各留 10px 内边距（跟模板一致），
 * 滑块位置 = 10px + (宽度 - 20px) × 百分比。
 */
export function Fader({ value, onChange, label = '音量', onTick }: FaderProps) {
  const ref = useRef<HTMLDivElement>(null);
  const dragging = useRef(false);

  const fromClientX = useCallback(
    (clientX: number) => {
      const el = ref.current;
      if (!el) return;
      const r = el.getBoundingClientRect();
      const p = ((clientX - r.left - 10) / (r.width - 20)) * 100;
      onChange(Math.max(0, Math.min(100, Math.round(p))));
    },
    [onChange],
  );

  const onPointerDown = useCallback(
    (e: React.PointerEvent<HTMLDivElement>) => {
      dragging.current = true;
      e.currentTarget.setPointerCapture(e.pointerId);
      fromClientX(e.clientX);
      onTick?.();
    },
    [fromClientX, onTick],
  );

  const onPointerMove = useCallback(
    (e: React.PointerEvent<HTMLDivElement>) => {
      if (dragging.current) fromClientX(e.clientX);
    },
    [fromClientX],
  );

  const onPointerUp = useCallback((e: React.PointerEvent<HTMLDivElement>) => {
    dragging.current = false;
    if (e.currentTarget.hasPointerCapture(e.pointerId)) {
      e.currentTarget.releasePointerCapture(e.pointerId);
    }
  }, []);

  const onKeyDown = useCallback(
    (e: React.KeyboardEvent<HTMLDivElement>) => {
      if (e.key === 'ArrowLeft') {
        onChange(Math.max(0, value - 5));
        e.preventDefault();
      } else if (e.key === 'ArrowRight') {
        onChange(Math.min(100, value + 5));
        e.preventDefault();
      }
    },
    [onChange, value],
  );

  return (
    <div
      ref={ref}
      className="fader"
      role="slider"
      tabIndex={0}
      aria-valuemin={0}
      aria-valuemax={100}
      aria-valuenow={value}
      aria-label={label}
      style={{ ['--p' as string]: (value / 100).toFixed(4) }}
      onPointerDown={onPointerDown}
      onPointerMove={onPointerMove}
      onPointerUp={onPointerUp}
      onPointerCancel={onPointerUp}
      onKeyDown={onKeyDown}
    >
      <div className="slot" />
      <div className="ticks" />
      <div className="thumb" />
    </div>
  );
}

/* ---------- 拨杆开关 ---------- */

interface LeverProps {
  checked: boolean;
  onChange: (v: boolean) => void;
  label: string;
  /** 右侧状态字，默认「开」/「关」 */
  stateText?: string;
  className?: string;
}

/**
 * 拨杆开关。滑块用 steps(2,end) 做两步位移（不是弹性滑动），
 * 模拟真机拨杆「咔」一下到位的手感。
 */
export function Lever({ checked, onChange, label, stateText, className }: LeverProps) {
  const [fire] = useState(0); // 保留 state 以便未来加动画，当前行为由 aria-checked 驱动
  void fire;

  const toggle = useCallback(() => {
    onChange(!checked);
  }, [checked, onChange]);

  const onKeyDown = useCallback(
    (e: React.KeyboardEvent<HTMLDivElement>) => {
      if (e.key === ' ' || e.key === 'Enter') {
        e.preventDefault();
        toggle();
      }
    },
    [toggle],
  );

  return (
    <div
      className={`lever${className ? ` ${className}` : ''}`}
      role="switch"
      tabIndex={0}
      aria-checked={checked}
      aria-label={label}
      onClick={toggle}
      onKeyDown={onKeyDown}
    >
      <div className="track">
        <div className="nub" />
      </div>
      <span className="lbl">{label}</span>
      <span className="st">{stateText ?? (checked ? '开' : '关')}</span>
    </div>
  );
}
