import { createPrinterPdf, downloadPrint, drawPrinterPage } from './printerExport';
import { useRef, useState, useEffect } from 'react';
import type { BuiltinFloppy, FloppyDriveState, PrinterPageInfo } from '../types/ember';
import { FloppyDrive } from './FloppyDrive';
import { uiSfx } from '../audio/uiSfx';
import './PeripheralHardware.css';

/**
 * 走纸动效的几何换算。
 *
 * 针式打印机的走纸是行驱动的：打印头每往下一行，纸就往前送一行。所以纸走过的距离
 * = 打印头在当前纸上已走的像素。核心给的是 180 dpi 的像素（默认页长 7920 = 11 英寸），
 * 屏幕上 1 个核心像素大约折 0.07 个 CSS 像素，这个比例只是视觉参考，不追求物理精确。
 *
 * 位移只增不减（取绝对值），CSS 用负的 translateY 让它往上走；超过一个孔位周期后
 * 取模回绕，避免数值无限增长，孔位图案在视觉上是连续的。
 */
const PAPER_PX_PER_CORE_PX = 0.07;
/** 纸面高度（CSS 像素），跟 .printer-sheet 的高度一致。 */
const PAPER_SHEET_PX = 35;

function paperTravelCss(headOffset: number): number {
  const travel = headOffset * PAPER_PX_PER_CORE_PX;
  if (!Number.isFinite(travel) || travel <= 0) return 0;
  // 回绕到两个纸面高度以内：孔位图案按 6 像素周期重复，35*2 是它的整数倍附近值。
  return travel % (PAPER_SHEET_PX * 2);
}

/** 转一圈所对应的走带时间（毫秒）。 */
const TAPE_MS_PER_TURN = 1800;

/** 两侧带卷的直径比例：带子从左卷跑到右卷，左卷变小、右卷变大。 */
function reelSizes(positionMs: number, durationMs: number): [number, number] {
  if (durationMs <= 0) return [1, 1];
  const ratio = Math.min(1, Math.max(0, positionMs / durationMs));
  // 直径按面积等价：带量 sqrt 才是半径，视觉上比线性更自然。
  const leftVolume = Math.sqrt(1 - ratio * 0.8);
  const rightVolume = Math.sqrt(0.2 + ratio * 0.8);
  return [leftVolume, rightVolume];
}

interface PeripheralPanelProps {
  // 软驱
  floppyDriveCount: number;
  floppyStates: FloppyDriveState[];
  /**
   * 各软驱马达的实时状态。指示灯要跟着读盘闪，所以读 ref 而不读 state：
   * 每帧改动 state 会触发整棵树重渲染，把模拟器拖慢。
   */
  floppyMotorRef: React.MutableRefObject<boolean[]>;
  builtinFloppies: BuiltinFloppy[];
  onFloppyInsertBuiltin: (index: number, file: string, size: number) => Promise<boolean>;
  onFloppyInsert: (index: number, file: File, writeProtected?: boolean) => Promise<boolean>;
  /** 新建空白软盘插进驱动器：sizeBytes 决定格式（737280=720K，1474560=1440K）。 */
  onFloppyInsertBlank: (index: number, sizeBytes: number, name: string) => boolean;
  onFloppyEject: (index: number) => boolean;
  onFloppySave: (index: number) => Uint8Array | null;
  /** 设置或取消写保护。核心的 FDC 会在写数据、格式化命令时拦截。 */
  onFloppyWriteProtect: (index: number, protect: boolean) => boolean;
  // 打印机
  hasPrinter: boolean;
  printerPages: number;
  printerPageRevision: number;
  onGetPrinterPage: (index: number) => PrinterPageInfo | null;
  /** 打印机型号：0 不接、1 九针、2 二十四针 */
  printerModel: number;
  /** 纸张：0 窄行、1 宽行 */
  printerPaper: number;
  /** 当前页上是否已经有点（决定「退纸」能不能点） */
  printerPageHasContent: boolean;
  /** 当前页已输出、纸停在撕纸位置 */
  printerPageSaved: boolean;
  /** 打印头在当前这张纸上已走的距离（核心像素，驱动走纸动效；不传则纸不动） */
  paperHeadOffset?: number;
  onPrinterFlush: () => void;
  onPrinterSetModel: (model: number) => void;
  onPrinterSetPaper: (paper: number) => void;
  // 磁带机
  hasTape: boolean;
  tape: { loaded: boolean; playing: boolean; recording: boolean; saved: boolean; positionMs: number; durationMs: number };
  tapeReady: boolean;
  tapeExporting: boolean;
  tapeError: string;
  onTapeLoad: (file: File) => Promise<boolean>;
  onTapePlay: () => void;
  onTapeRecord: () => void;
  onTapeStop: () => void;
  onTapeRewind: () => void;
  getTapePositionMs: () => number;
  onTapeExport: () => Promise<void>;
  visibleSection?: 'all' | 'floppy' | 'tape' | 'printer';
}

/**
 * 新建空白盘用的格式。
 *
 * 固定 1.44MB —— 学习机自己会按它支持的格式重新格式化，界面上选大小没有意义，
 * 选错了反而让人以为结果会不一样。
 *
 * 1474560 字节对应上游 formatFor 的 80 磁道 / 双面 / 每道 18 扇区 / 500kbps。
 * 这个字节数必须与上游 case 完全对上，否则核心按 1.44MB 兜底，格式与标称不符。
 */
const BLANK_FLOPPY_BYTES = 1474560;
const BLANK_FLOPPY_NAME = 'blank-disk.img';

/**
 * 外设控制面板：软驱、打印机、磁带机。
 * 仅在对应外设可用时显示对应区块。
 */
export function PeripheralPanel({
  floppyDriveCount,
  floppyStates,
  floppyMotorRef,
  onFloppyInsert,
  builtinFloppies,
  onFloppyInsertBuiltin,
  onFloppyInsertBlank,
  onFloppyEject,
  onFloppySave,
  onFloppyWriteProtect,
  hasPrinter,
  printerPages,
  printerPageRevision,
  onGetPrinterPage,
  printerModel,
  printerPaper,
  printerPageHasContent,
  printerPageSaved,
  onPrinterFlush,
  onPrinterSetModel,
  onPrinterSetPaper,
  hasTape,
  tape,
  tapeReady,
  tapeExporting,
  tapeError,
  onTapeLoad,
  onTapePlay,
  onTapeRecord,
  onTapeStop,
  onTapeRewind,
  getTapePositionMs,
  onTapeExport,
  paperHeadOffset = 0,
  visibleSection = 'all',
}: PeripheralPanelProps) {
  const tapeInputRef = useRef<HTMLInputElement>(null);
  const tapeMachineRef = useRef<HTMLDivElement>(null);

  useEffect(() => {
    const machine = tapeMachineRef.current;
    if (!hasTape || !tape.loaded || !machine) return;
    let previous = getTapePositionMs();
    let angle = 0;
    let frame = 0;
    const updateReels = () => {
      const position = getTapePositionMs();
      const advance = position - previous;
      if (advance !== 0) {
        // A rewind seeks instantly. Show a short reverse turn regardless of tape length.
        angle += Math.max(-360, Math.min(360, advance * 360 / TAPE_MS_PER_TURN));
        machine.style.setProperty('--tape-turn-time', advance < 0 ? '220ms' : '36ms');
        machine.style.setProperty('--tape-turn', `${angle}deg`);
        previous = position;
      }
      frame = requestAnimationFrame(updateReels);
    };
    frame = requestAnimationFrame(updateReels);
    return () => cancelAnimationFrame(frame);
  }, [getTapePositionMs, hasTape, tape.loaded]);

  const [tapeLoading, setTapeLoading] = useState(false);
  const tapeBusy = tapeLoading || tape.recording || tapeExporting;
  const showFloppy = visibleSection === 'all' || visibleSection === 'floppy';
  const showTape = visibleSection === 'all' || visibleSection === 'tape';
  const showPrinter = visibleSection === 'all' || visibleSection === 'printer';
  const tapeMoving = tape.playing || tape.recording;
  const [leftReel, rightReel] = reelSizes(tape.positionMs, tape.durationMs);
  const [showPrinterView, setShowPrinterView] = useState(false);
  const printerCanvasRef = useRef<HTMLCanvasElement>(null);

  const [selectedPrintPage, setSelectedPrintPage] = useState<number | null>(null);
  const [printError, setPrintError] = useState('');
  const printIndex = Math.min(selectedPrintPage ?? printerPages - 1, printerPages - 1);
  useEffect(() => {
    if (printerPages === 0) {
      setShowPrinterView(false);
      setSelectedPrintPage(null);
      setPrintError('');
    }
  }, [printerPages]);
  useEffect(() => {
    const canvas = printerCanvasRef.current;
    if (!hasPrinter || !showPrinterView || !canvas || printIndex < 0) return;
    try {
      const page = onGetPrinterPage(printIndex);
      if (!page) throw new Error('无法读取打印页');
      drawPrinterPage(canvas, page);
      setPrintError('');
    } catch (error) {
      canvas.width = 0;
      canvas.height = 0;
      setPrintError((error as Error).message);
    }
  }, [hasPrinter, showPrinterView, printIndex, onGetPrinterPage, printerPageRevision]);

  const savePrintPng = () => {
    const canvas = printerCanvasRef.current;
    if (!canvas?.width) return;
    const number = printIndex + 1;
    canvas.toBlob(blob => {
      if (blob) downloadPrint(blob, `-p${number}.png`);
      else setPrintError('保存 PNG 失败');
    }, 'image/png');
  };
  const savePrintPdf = () => {
    try {
      const pages = Array.from({ length: printerPages }, (_, index) => {
        const page = onGetPrinterPage(index);
        if (!page) throw new Error(`无法读取第 ${index + 1} 页`);
        return page;
      });
      downloadPrint(createPrinterPdf(pages), '.pdf');
      setPrintError('');
    } catch (error) {
      setPrintError((error as Error).message);
    }
  };

  // 没有任何外设就不显示
  if ((visibleSection === 'floppy' && floppyDriveCount === 0) || (visibleSection === 'printer' && !hasPrinter) || (visibleSection === 'tape' && !hasTape) || (visibleSection === 'all' && floppyDriveCount === 0 && !hasPrinter && !hasTape)) {
    return null;
  }

  // ------------------------------------------------------------------
  // 软驱
  // ------------------------------------------------------------------

  const handleSaveFloppy = (index: number) => {
    const data = onFloppySave(index);
    if (!data) { uiSfx.deny(); return; }
    const state = floppyStates[index];
    const name = state?.name || `disk_${index}.img`;
    // TS 5.7 起 Uint8Array<ArrayBufferLike> 不能直接当 BlobPart（可能是 SharedArrayBuffer），
    // 切一片独立的 ArrayBuffer 再包，语义不变（Blob 本来就要复制一份）。
    const buf = new Uint8Array(data.byteLength);
    buf.set(data);
    const blob = new Blob([buf.buffer as ArrayBuffer], { type: 'application/octet-stream' });
    const url = URL.createObjectURL(blob);
    const a = document.createElement('a');
    a.href = url;
    a.download = name;
    a.click();
    URL.revokeObjectURL(url);
  };

  /**
   * 新建空白软盘：固定 1.44MB 的全零镜像。
   *
   * 格式不写死在镜像里，由核心按字节数反推（上游 formatFor）：
   *   1474560 → 80 磁道 / 双面 / 每道 18 扇区 / 500kbps
   * 空盘没有文件系统，学习机会自己格式化 —— 它按自己支持的格式来，
   * 所以界面上不需要选大小。
   */
  // ------------------------------------------------------------------
  // 打印机渲染
  // ------------------------------------------------------------------

  return (
    <div className="periph-panel">
      {/* 软驱 —— 每个驱动器一块独立的拟物面板（米白塑料 + 金属滑门） */}
      {showFloppy && floppyDriveCount > 0 && (
        <div className="periph-group">
          <div className="periph-head">
            <h3 className="panel-title">软驱（{floppyDriveCount} 个）</h3>
            {/* 只有单驱动器时在标题后显示盘名 —— 多个驱动器分不清是哪个的 */}
            {floppyDriveCount === 1 && floppyStates[0]?.inserted ? (
              <span className="periph-label-file" title={floppyStates[0].name}>
                {floppyStates[0].name}
                {floppyStates[0].modified ? ' *' : ''}
              </span>
            ) : null}
          </div>
          {Array.from({ length: floppyDriveCount }).map((_, i) => (
            <FloppyDrive
              key={i}
              index={i}
              state={floppyStates[i]}
              motorRef={floppyMotorRef}
              onInsert={async (index, file, writeProtected) => {
                const ok = await onFloppyInsert(index, file, writeProtected);
                if (!ok) uiSfx.deny();
                return ok;
              }}
              builtinFloppies={builtinFloppies}
              onInsertBuiltin={async (index, file, size) => {
                const ok = await onFloppyInsertBuiltin(index, file, size);
                if (!ok) uiSfx.deny();
                return ok;
              }}
              onInsertBlank={(index, size, name) => {
                const ok = onFloppyInsertBlank(index, size, name);
                if (!ok) uiSfx.deny();
                return ok;
              }}
              onEject={(index) => {
                const ok = onFloppyEject(index);
                if (!ok) uiSfx.deny();
                return ok;
              }}
              onSave={(idx) => handleSaveFloppy(idx)}
              onWriteProtect={onFloppyWriteProtect}
              blankBytes={BLANK_FLOPPY_BYTES}
              blankName={BLANK_FLOPPY_NAME}
            />
          ))}
        </div>
      )}

      {(hasPrinter || hasTape) && <div className="peripheral-hardware">
        {showPrinter && hasPrinter && (
          <section className="periph-group printer-device" aria-label="打印机">
            <div className="periph-head">
              <h3 className="panel-title">打印机</h3>
              <span className="periph-meta">已输出 {printerPages} 页</span>
            </div>
            <div className="printer-machine">
              <div className="printer-feed" data-connected={printerModel !== 0} aria-hidden="true">
                {/* 纸面自身不动，内部这张「纸纹」按打印头行进距离上移：
                    孔位图案连续滚动，看起来就是纸在往里走。 */}
                <div className="printer-sheet" data-printed={printerPageHasContent || printerPageSaved}
                  data-feeding={paperHeadOffset > 0}>
                  <span className="printer-tractors" style={{ ['--paper-travel' as string]: `${paperTravelCss(paperHeadOffset)}px` }} />
                  {printerPageHasContent && <span className="printer-ink" style={{ top: `${paperTravelCss(paperHeadOffset)}px` }} />}
                </div>
                <div className="printer-slot" />
              </div>
              <div className="printer-deck">
                <div className="printer-settings">
                  <label>型号<select className="periph-select" value={printerModel}
                    onChange={e => onPrinterSetModel(Number(e.target.value))}>
                    <option value={0}>不接</option>
                    <option value={1}>9 针</option>
                    <option value={2}>24 针</option>
                  </select></label>
                  <label>纸张<select className="periph-select" value={printerModel === 2 ? printerPaper : 0}
                    onChange={e => onPrinterSetPaper(Number(e.target.value))} disabled={printerModel !== 2}
                    title={printerModel !== 2 ? '宽行仅适用于 24 针打印机' : undefined}>
                    <option value={0}>窄行 80 列</option>
                    <option value={1}>宽行 136 列</option>
                  </select></label>
                </div>
                <div className="hardware-keys">
                  <button type="button" className="hardware-key" onClick={() => {
                    if (!showPrinterView) setSelectedPrintPage(null);
                    setShowPrinterView(!showPrinterView);
                  }}
                    disabled={printerPages === 0} aria-pressed={showPrinterView}>
                    {showPrinterView ? '隐藏打印预览' : '查看打印记录'}
                  </button>
                  <button type="button" className="hardware-key hardware-key-accent" onClick={onPrinterFlush}
                    disabled={!printerPageHasContent} title={printerPageHasContent ? '输出当前纸张' : '当前纸上还没有内容'}>
                    退纸
                  </button>
                </div>
              </div>
            </div>
            {printerPageSaved && <div className="periph-note">纸已停在撕纸位置，继续打印会接在同一张纸上</div>}
            {showPrinterView && printerPages > 0 && (
              <>
                <div className="printer-page-nav">
                  <button type="button" className="hardware-key" disabled={printIndex <= 0}
                    onClick={() => setSelectedPrintPage(printIndex - 1)}>上一页</button>
                  <span className="periph-note">第 {printIndex + 1} / {printerPages} 页</span>
                  <button type="button" className="hardware-key" disabled={printIndex + 1 >= printerPages}
                    onClick={() => setSelectedPrintPage(printIndex + 1)}>下一页</button>
                </div>
                <div className="periph-printview">
                  <canvas ref={printerCanvasRef} aria-label="打印纸预览" />
                </div>
                <div className="printer-save-actions">
                  <button type="button" className="hardware-key" disabled={!!printError} onClick={savePrintPng}>保存本页 PNG</button>
                  <button type="button" className="hardware-key" onClick={savePrintPdf}>保存全部为 PDF</button>
                </div>
                {printError && <div className="periph-note" role="alert">{printError}</div>}
              </>
            )}
          </section>
        )}
        {showTape && hasTape && (
          <section className="periph-group tape-device" aria-label="磁带机">
            <div className="periph-head">
              <h3 className="panel-title">磁带机</h3>
              <span className="periph-meta">
                {tapeLoading ? '载入中' : tapeExporting ? '导出中' : tape.recording ? '录音中' :
                  tape.playing ? '播放中' : tape.loaded ? '已载入' : '未载入'}
              </span>
            </div>
            <div className="tape-machine" ref={tapeMachineRef} data-recording={tape.recording}>
              <button type="button" className="tape-door" data-loaded={tape.loaded} disabled={tapeBusy}
                onClick={() => tapeInputRef.current?.click()} aria-label="点击带仓载入磁带音频" title="点击带仓载入磁带音频">
                <span className="tape-reel" aria-hidden="true"
                  style={{ ['--reel-size' as string]: leftReel }} />
                <span className="tape-window" aria-hidden="true">
                  {tape.loaded && <span className="tape-ribbon" data-playing={tapeMoving} />}
                </span>
                <span className="tape-reel" aria-hidden="true"
                  style={{ ['--reel-size' as string]: rightReel }} />
              </button>
              <input ref={tapeInputRef} type="file" accept=".wav,.mp3,.ogg,.flac" className="hidden-input"
                onChange={async event => {
                  const file = event.currentTarget.files?.[0];
                  event.currentTarget.value = '';
                  if (!file) return;
                  setTapeLoading(true);
                  try { await onTapeLoad(file); }
                  finally { setTapeLoading(false); }
                }} />
              <div className="hardware-keys tape-controls">
                <button type="button" className="hardware-key" onClick={() => tapeInputRef.current?.click()}
                  disabled={tapeBusy} title="载入 WAV、MP3、OGG 或 FLAC 音频">
                  <span className="tape-key-icon" aria-hidden="true">⏏︎</span>载入
                </button>
                <button type="button" className="hardware-key" onClick={onTapeRewind}
                  disabled={tapeBusy || !tape.loaded}>
                  <span className="tape-key-icon tape-rewind-icon" aria-hidden="true">◀◀</span>倒带
                </button>
                {tape.recording ? (
                  <button type="button" className="hardware-key tape-record tape-stop-export" onClick={onTapeStop}>
                    <span className="tape-key-icon" aria-hidden="true">■</span>停止并导出
                  </button>
                ) : (
                  <>
                    <button type="button" className="hardware-key" onClick={tape.playing ? onTapeStop : onTapePlay}
                      disabled={tapeBusy || !tape.loaded || !tapeReady}>
                      <span className="tape-key-icon" aria-hidden="true">{tape.playing ? '■' : '▶︎'}</span>
                      {tape.playing ? '停止' : '播放'}
                    </button>
                    <button type="button" className="hardware-key tape-record" onClick={onTapeRecord}
                      disabled={tapeBusy || !tapeReady} title="自动装入一盘新磁带并开始录音">
                      <span className="tape-key-icon" aria-hidden="true">●</span>录音
                    </button>
                  </>
                )}
              </div>
            </div>
            {tape.recording ? <p className="periph-hint">在 BASIC 执行 SAVE，完成后停止并导出。</p>
              : tape.saved ? <button type="button" className="tape-export" onClick={() => void onTapeExport()}
                disabled={tapeExporting}>重新导出 MP3</button>
              : <p className="periph-hint">支持 WAV/MP3/OGG/FLAC 格式。</p>}
            {tapeError && <p className="periph-hint" role="alert">{tapeError}</p>}
          </section>
        )}
      </div>}
    </div>
  );
}
