import { useEffect, useRef, useState } from 'react';
import { DISK_BYTES, type DiskOffer } from '../hooks/yuxingLocalModem';
import type { FloppyDriveState } from '../types/ember';

interface Props {
  item: DiskOffer;
  drive?: FloppyDriveState;
  close: () => void;
  createBlank: () => boolean;
  writeDisk: (item: DiskOffer, progress: (percent: number) => void) => Promise<void>;
  save: () => Uint8Array | null;
  releaseInput: () => void;
}

export function SoftwareDiskDialog({ item, drive, close, createBlank, writeDisk, save, releaseInput }: Props) {
  const dialog = useRef<HTMLDialogElement>(null);
  const [error, setError] = useState('');
  const [percent, setPercent] = useState<number | null>(null);
  const [done, setDone] = useState(false);
  const busy = percent !== null && !done;
  const ready = drive?.inserted && drive.source === 'blank' && !drive.modified &&
    !drive.writeProtected && drive.size === DISK_BYTES;
  useEffect(() => {
    const node = dialog.current!;
    if (document.pointerLockElement) document.exitPointerLock();
    releaseInput();
    node.showModal();
    return () => node.close();
  }, [releaseInput]);

  async function write() {
    setError('');
    setPercent(0);
    try {
      await writeDisk(item, setPercent);
      setDone(true);
    } catch (reason) {
      setError(reason instanceof Error ? reason.message : '写盘失败');
      setPercent(null);
    }
  }

  function exportDisk() {
    const data = save();
    if (!data) { setError('请从软驱面板重新保存'); return; }
    const url = URL.createObjectURL(new Blob([data.slice().buffer], { type: 'application/octet-stream' }));
    const link = document.createElement('a');
    link.href = url;
    link.download = item.filename;
    link.click();
    window.setTimeout(() => URL.revokeObjectURL(url), 1000);
  }

  return <dialog className="software-disk" ref={dialog} aria-labelledby="software-disk-title"
    onCancel={event => { event.preventDefault(); close(); }}>
    <div className="software-disk-header">裕兴世界 · 软件下载</div>
    <h2 id="software-disk-title">{item.title}</h2>
    <p>{item.category} · {item.machine} · 1.44 MB</p>
    {item.description && <p>{item.description}</p>}
    <details><summary>镜像与校验值</summary><p>{item.filename}</p><code>SHA-256 {item.sha256}</code></details>
    <div className="software-disk-drive" role="status">
      <strong>A 驱 · {drive?.inserted ? drive.name : '未插盘'}</strong>
      {done ? <p>写入完成，逐字节校验通过。请保存镜像，或直接使用这张盘。</p> :
        busy ? <><progress max="100" value={percent ?? 0} />{percent === 100 ? '校验镜像并写盘…' : `正在下载 ${percent}%`}</> :
        ready ? <p>目标是新建的空白盘。确认后将写入全部 2880 个扇区。</p> :
        drive?.modified || drive?.writeProtected ? <p>请先取消，保存当前改动并弹出盘片，再换入空白盘。</p> :
        <p>请先新建空白盘，无需格式化。新建会换下 A 驱当前盘片，原镜像保持不变。</p>}
      {error && <p role="alert">{error}</p>}
    </div>
    <div className="software-disk-actions">
      <button type="button" className="btn" onClick={close}>{done ? '关闭' : '取消'}</button>
      {done ? <button type="button" className="btn" onClick={exportDisk}>保存镜像</button> :
        ready ? <button type="button" className="btn" disabled={busy} onClick={write}>确认下载并写盘</button> :
        <button type="button" className="btn" disabled={busy || drive?.modified || drive?.writeProtected}
          onClick={() => setError(createBlank() ? '' : '软驱忙或盘片有改动，不能换盘。')}>新建空白盘</button>}
    </div>
  </dialog>;
}
