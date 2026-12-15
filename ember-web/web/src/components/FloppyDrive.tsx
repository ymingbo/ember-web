/**
 * 3.5 英寸软驱面板（拟物）
 *
 * 照真实软驱前面板做，不再是「一条黑槽 + 两个文字按钮」：
 *   · 面板本体：米白塑料，顶部一道斜向高光，四角沉头螺丝
 *   · 槽口：黑色凹槽 + 金属滑门（插入时滑门被顶开，能看见里面的黑口）
 *   · 左下角：绿色活动灯（读盘时闪）
 *   · 右下角：弹出按钮（真机是斜推式，这里做成可按的方形键）
 *
 * 功能与原来一致，只是把「插入磁盘 / 弹出」换成真机的动作：
 *   · 点槽口 = 插入磁盘（弹文件选择框）
 *   · 点弹出键 = 弹出磁盘
 *   · 写保护滑块保留在槽口上方（真机磁盘壳上也有）
 */
import React, { useEffect, useRef, useState } from 'react';
import type { BuiltinFloppy, FloppyDriveState } from '../types/ember';

interface FloppyDriveProps {
  index: number;
  state?: FloppyDriveState;
  /** 软驱马达实时状态，指示灯跟着读盘闪 */
  motorRef: React.MutableRefObject<boolean[]>;
  builtinFloppies: BuiltinFloppy[];
  onInsertBuiltin: (index: number, file: string, size: number) => Promise<boolean>;
  onInsert: (index: number, file: File, writeProtected?: boolean) => Promise<boolean>;
  onInsertBlank: (index: number, sizeBytes: number, name: string) => boolean;
  onEject: (index: number) => boolean;
  /** 保存当前磁盘到镜像文件（由外层负责下载动作） */
  onSave: (index: number) => void;
  onWriteProtect: (index: number, protect: boolean) => boolean;
  blankBytes: number;
  blankName: string;
}

/**
 * 软驱读写指示灯。
 *
 * 走 rAF 直改 DOM 的 className，不走 React 状态：
 * 马达状态是 ref，rAF 轮询比 state 推送省得多，而且马达一开一关
 * 频率很高，用 state 会把整棵组件树拖下水。
 */
function FloppyLed({ motorRef, index }: { motorRef: React.MutableRefObject<boolean[]>; index: number }) {
  const ledRef = useRef<HTMLSpanElement>(null);

  useEffect(() => {
    let raf = 0;
    const tick = () => {
      ledRef.current?.classList.toggle('is-on', !!motorRef.current?.[index]);
      raf = requestAnimationFrame(tick);
    };
    raf = requestAnimationFrame(tick);
    return () => cancelAnimationFrame(raf);
  }, [motorRef, index]);

  return <span ref={ledRef} className="fd-led" title="活动灯：读盘时闪" />;
}

export function FloppyDrive({
  index,
  state,
  motorRef,
  onInsert,
  builtinFloppies,
  onInsertBuiltin,
  onInsertBlank,
  onEject,
  onSave,
  onWriteProtect,
  blankBytes,
  blankName,
}: FloppyDriveProps) {
  const inserted = !!state?.inserted;
  const [loadingBuiltin, setLoadingBuiltin] = useState(false);
  const [builtinError, setBuiltinError] = useState('');

  const builtinFile = inserted && state?.source === 'builtin' ? state.builtinFile ?? '' : '';

  async function chooseBuiltin(file: string) {
    const disk = builtinFloppies.find(item => item.file === file);
    if (!disk || loadingBuiltin) return;
    setLoadingBuiltin(true);
    setBuiltinError('');
    try {
      await onInsertBuiltin(index, disk.file, disk.size);
    } catch (error) {
      setBuiltinError(error instanceof Error ? error.message : '装入内置软盘失败');
    } finally {
      setLoadingBuiltin(false);
    }
  }

  return (
    <>
    <div className={`fd${inserted ? ' is-loaded' : ''}`}>
      {/* 槽口：真机是一条横贯面板的黑槽。点空槽 = 插入磁盘。 */}
      <button
        type="button"
        className="fd-slot"
        disabled={loadingBuiltin}
        onClick={() => {
          if (!inserted) document.getElementById(`fd-file-${index}`)?.click();
        }}
        title={inserted ? state?.name : '点击插入磁盘'}
        aria-label={inserted ? `驱动器 ${index + 1}，已插入 ${state?.name}` : `驱动器 ${index + 1}，点击插入磁盘`}
      >
        {/* 滑门：插入后被顶开，露出盘腔 */}
        <span className="fd-shutter" />
        {/* 盘腔：滑门后面的深黑 */}
        <span className="fd-cavity" />
      </button>

      {/* 中间三分之一：上下各高出两侧的一段（真机压盘/磁头开口）。
          插盘后这里必须露出盘壳 —— 软盘是贯通整条槽口的，
          所以中段只做「上下多出的那两块」边缘，不遮蔽中间。
          做法：中段本身透明，只用上下两个小梯形画出高出的部分。 */}
      <span className="fd-slot-mid" aria-hidden="true" />

      {/* 盘壳：插盘后露出的一条金属面，横贯整条槽口（含中间三分之一），
          所以放在 .fd 这一层、不放进槽口，避免被分段遮断 */}
      {inserted ? <span className="fd-disc" data-source={state?.source ?? 'file'} aria-hidden="true" /> : null}

      {/* 隐藏的文件输入框 */}
      <input
        id={`fd-file-${index}`}
        type="file"
        accept=".img,.dsk,.fdi,.td0,.86f"
        className="hidden-input"
        disabled={loadingBuiltin}
        onChange={(e) => {
          const f = e.target.files?.[0];
          if (f) void onInsert(index, f, false);
          e.target.value = '';
        }}
      />

      {/* 左下：写保护开关在左，指示灯在右（中间有空间） */}
      <label
        className="fd-wp"
        title={
          state?.writeProtected
            ? '写保护已开启：磁盘只能读，写操作会被拦截。点一下解除'
            : '可读可写。点一下开启写保护（等同真机磁盘角上的滑块拨到保护位）'
        }
      >
        <input
          type="checkbox"
          checked={state?.writeProtected ?? false}
          onChange={(e) => onWriteProtect(index, e.target.checked)}
          disabled={!inserted}
        />
        <span className="fd-wp-knob" />
      </label>

      <FloppyLed motorRef={motorRef} index={index} />

      {/* 右下：两个按钮 —— 插入/弹出合一、新建空白盘 */}
      <button
        type="button"
        className="fd-insert"
        disabled={loadingBuiltin}
        onClick={() => {
          if (inserted) onEject(index);
          else document.getElementById(`fd-file-${index}`)?.click();
        }}
        title={inserted ? '弹出当前磁盘' : '插入磁盘镜像'}
      >
        {inserted ? '弹出' : '插入'}
      </button>

      <button
        type="button"
        className="fd-blank"
        onClick={() => onInsertBlank(index, blankBytes, blankName)}
        disabled={inserted || loadingBuiltin}
        title="新建一张 1.44MB 空白盘；学习机会自己格式化，之后就能存文件"
      >
        新盘
      </button>

      {/* 保存键：只盘被改过才出现，压在状态行右侧 */}
      {inserted && state?.modified ? (
        <button
          type="button"
          className="fd-save"
          onClick={() => onSave(index)}
          title="把当前磁盘内容保存成镜像文件"
        >
          存
        </button>
      ) : null}
    </div>
    {builtinFloppies.length > 0 && (
      <div className="fd-builtin">
        <label htmlFor={`fd-builtin-${index}`}>内置软盘</label>
        {/* 选中值跟着盘里的实际镜像走：装好后显示镜像名字，弹出后回到提示语。
            onChange 之后不再手动复位，让浏览器自己保持选中项。 */}
        <select id={`fd-builtin-${index}`} className="periph-select"
          value={builtinFile || ''}
          aria-label={`驱动器 ${index + 1} 内置软盘`} disabled={loadingBuiltin}
          onChange={event => void chooseBuiltin(event.target.value)}>
          <option value="" disabled>
            {loadingBuiltin ? '正在装盘…' : inserted ? (state?.name || '已插入其他镜像') : '选择镜像'}
          </option>
          {[...new Set(builtinFloppies.map(disk => disk.category))].map(category => (
            <optgroup key={category} label={category}>
              {builtinFloppies.filter(disk => disk.category === category).map(disk => (
                <option key={disk.file} value={disk.file}>{disk.label}</option>
              ))}
            </optgroup>
          ))}
        </select>
        {builtinError && <div role="status">{builtinError}</div>}
      </div>
    )}
    </>
  );

}
