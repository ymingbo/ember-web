import type { ModemSound } from '../audio/modemSound';
import type { EmberWasmInstance } from '../types/ember';

const encoded = (text: string) => Array.from(new TextEncoder().encode(text));
const MAX_LINE = 128;
const DIAL_TIMEOUT_MS = 4000;
const REPLY_TIMEOUT_MS = 15000;

const BROWSER_KEYS = new Set([0x32, 0x38, 0x34, 0x36, 0x20, 0x62, 0x67, 0x6d]);

const CHAT_PROTOCOL = 'ihw-chat-v1';
const COMPOSE_PROTOCOL = 'ihw-compose-v1';
const MANAGEMENT_PROTOCOL = 'ihw-management-v1';
const TRANSFER_PROTOCOL = 'ihw-transfer-v1';
const NATIVE = 'ihw-native-v3';
interface NativePart { part: number; total: number; stop: number; token: string; sha: string }
const DISK_PROTOCOL = 'ihw-disk-v2';
export const DISK_BYTES = 1474560;
export interface DiskOffer { title: string; machine: string; category: string; description: string; filename: string; size: number; sha256: string }
const COMPOSE_READY = encoded('Text>~\x08');
const MAX_COMPOSE_BYTES = 2048;
const REMOTE_GREETING = [0x7e, 0x08];

export function parseModemEndpoint(value: string): URL {
  if (!value.trim()) throw new Error('请输入裕兴瀛海威时空复活站的 WebSocket 地址');
  const url = new URL(value.trim());
  if (!['ws:', 'wss:'].includes(url.protocol) || url.username || url.password || url.hash) {
    throw new Error('请输入不含凭据或片段的 ws:// 或 wss:// 地址');
  }
  if (location.protocol === 'https:' && url.protocol !== 'wss:') {
    throw new Error('HTTPS 下请使用 wss:// 服务地址');
  }
  return url;
}

export type ModemSignals = { dialing: boolean; carrier: boolean; txUntil: number; rxUntil: number };

/** Bridges the serial port to the remote iHW WebSocket endpoint. */
export class YuxingLocalModem {
  private socket: WebSocket | undefined;
  private connected = false;
  private guestHasCarrier = false;
  private dialTimer: number | undefined;
  private replyTimer: number | undefined;
  private awaitingReplies = 0;
  private line: number[] = [];
  private transferring = false;
  private diskHandshake = false;
  private queue: Uint8Array[] = [];
  private cursor = 0;
  private nativeCommand = '';
  private part?: NativePart;
  private settling = 0;
  private checking = false;
  private repeat = 0;
  private nextToken = '';
  private nextPart = 1;
  get writingDisk() { return !!this.nativeCommand; }
  private diskTransfer?: {
    item: DiskOffer;
    data: Uint8Array<ArrayBuffer>;
    offset: number;
    timer: number;
    resolve: (image: Uint8Array<ArrayBuffer>) => void;
    reject: (error: Error) => void;
    progress: (percent: number) => void;
  };
  private compose: { body: number[]; line: number[]; tooLong: boolean; acked: number; cancelFrames: number } | undefined;
  private browserInput: 'off' | 'starting' | 'keys' | 'address' | 'confirm' = 'off';
  readonly signals: ModemSignals = { dialing: false, carrier: false, txUntil: 0, rxUntil: 0 };

  constructor(private readonly instance: EmberWasmInstance, private readonly status: (text: string, canRecover?: boolean) => void,
              private readonly endpoint: URL, private readonly sound?: ModemSound,
              private readonly onDisk?: (offer: DiskOffer | null) => void,
              private readonly readDisk?: (first: boolean) => Uint8Array | null,
              /** 说明 A 驱为什么不满足写盘条件；满足时返回空串。 */
              private readonly diskProblem?: () => string) {
    instance.modemEnable(true);
    status('电源已打开，请在裕兴客户端拨号');
  }

  private clearNative() {
    if (this.repeat < 0) this.instance.sendKey('KeyD', false);
    this.nativeCommand = this.nextToken = '';
    this.part = undefined;
    this.nextPart = 1;
    this.settling = this.repeat = 0;
    this.checking = false;
  }

  /**
   * 原版客户端只认「裕兴磁盘映像」那一套整盘写盘流程，写盘前必须有一张干净空白盘。
   * 不满足时原版自己的窗口只会弹「文件传送错误!」——所以在这里先把真原因说出来。
   * 返回 true 表示已经接管这次下载（含错误提示），调用方不要再往下送命令。
   */
  private refuseDisk(): void {
    const problem = this.diskProblem?.() ?? '';
    this.clearNative();
    this.status(problem || '盘片不符合写盘条件，请换新盘。', false);
    this.diskHandshake = true;
    this.feed([0x7e, 8]);
  }

  private async checkDisk(part: NativePart) {
    this.checking = true;
    const data = this.readDisk?.(false);
    try {
      if (!data || data.length !== DISK_BYTES) throw Error();
      const hash = await crypto.subtle.digest('SHA-256', data.slice(0, part.stop * 512));
      if (this.part !== part) return;
      const actual = Array.from(new Uint8Array(hash), n => n.toString(16).padStart(2, '0')).join('');
      if (actual !== part.sha) {
        if (this.settling < 18000) return;
        throw Error();
      }
      // The guest reads 29 bytes followed by the ordinary end marker after writing.
      this.feed(encoded('\r\n***  DOWNLOAD COMPLETE  ***~\x08'));
      this.part = undefined;
      this.settling = 0;
      if (part.token) {
        this.nextToken = part.token;
        this.nextPart++;
        this.repeat = 75;
        this.status(`第 ${part.part}/${part.total} 段校验通过，继续写盘`);
      } else {
        this.clearNative();
        this.status('A 驱整盘 SHA-256 校验通过，请保存软盘。');
      }
    } catch {
      if (this.part === part) this.disconnect('A 驱写盘校验失败，请勿使用未完成的磁盘。', true);
    } finally { this.checking = false; }
  }

  private drain() {
    while (this.queue.length) {
      const block = this.queue[0];
      while (this.cursor < block.length) {
        if (!this.instance.modemReceive(block[this.cursor])) return;
        this.cursor++;
        this.signals.rxUntil = performance.now() + 180;
      }
      this.queue.shift();
      this.cursor = 0;
    }
  }

  pump() {
    if (this.queue.length) this.drain();
    if (this.settling && this.part && ++this.settling % 75 === 0 && !this.checking && !this.instance.floppyMotorRunning(0)) {
      void this.checkDisk(this.part);
    }
    if (this.repeat > 0 && --this.repeat === 0) {
      this.instance.sendKey('KeyD', true);
      this.repeat = -8;
    } else if (this.repeat < 0 && ++this.repeat === 0) {
      this.instance.sendKey('KeyD', false);
    }

    for (let byte = this.instance.modemTakeSent(); byte >= 0; byte = this.instance.modemTakeSent()) {
      this.signals.txUntil = performance.now() + 180;
      // 裕兴按固定长度发送号码，ATD 回车后的尾部可能包含已保存用户名的首字节。
      // 在收到载波之前丢弃这些尾部字节，避免拼入登录命令。
      if (this.signals.dialing) continue;
      if (this.diskHandshake && byte === 0x5a) { this.feed([byte]); continue; }
      if (this.diskHandshake && byte === 13) {
        this.diskHandshake = false;
        this.feed(encoded('rz\r**\x18B070000000067D4\r\n\x11~\x08'));
        continue;
      }
      this.diskHandshake = false;
      if (this.transferring) {
        this.sendRequest(Uint8Array.of(byte));
        continue;
      }
      if (this.compose) {
        this.collectComposeByte(byte);
        continue;
      }
      if (byte === 10 && this.line.length === 0) continue;
      if (this.line.length === 0 && this.sendBrowserKey(byte)) continue;
      if (byte === 13) {
        const line = this.line;
        this.line = [];
        this.sendLine(line);
      } else if (this.line.length < MAX_LINE) {
        this.line.push(byte);
        // The guest waits for one receive event after each data character.
        if (this.connected) this.feed([0x06]);
      } else {
        this.disconnect('收到过长的串行命令。可复位后重新拨号。', this.guestHasCarrier);
        this.line = [];
      }
    }
    const draft = this.compose;
    if (draft?.line[0] === 47 && (draft.line.length === 1 ||
        (draft.line.length === 2 && (draft.line[1] & 0xdf) === 83)) && draft.acked < draft.line.length) {
      // The body is sent in a burst. The separate /S command waits for a byte ACK.
      draft.acked = draft.line.length;
      this.feed([0x06]);
    }
    if (draft && draft.body.length === 0 && draft.line.length === 1 && draft.line[0] === 88 &&
        draft.acked === 0 && ++draft.cancelFrames === 3) {
      // A standalone X waits for an ACK. A literal X in the body is sent in a burst.
      draft.acked = 1;
      this.feed([0x06]);
    }
  }

  withOfflineState<T>(operation: () => T): T {
    if (this.guestHasCarrier || this.socket || this.signals.dialing) {
      throw new Error('拨号或联网期间无法存取档，请先在裕兴客户端挂机');
    }
    if (this.line.length || performance.now() < Math.max(this.signals.txUntil, this.signals.rxUntil)) {
      throw new Error('调制解调器正在处理串口数据，请稍后重试');
    }
    // The WebSocket and serial queues are outside the emulator snapshot. When
    // idle, detach the port for this synchronous operation and restore power.
    this.instance.modemEnable(false);
    try {
      return operation();
    } finally {
      this.instance.modemEnable(true);
    }
  }

  close() {
    this.disconnect('调制解调器电源已关闭');
    this.instance.modemEnable(false);
  }

  private collectComposeByte(byte: number) {
    const draft = this.compose;
    if (!draft) return;
    if (byte !== 13) {
      if (draft.line.length <= MAX_COMPOSE_BYTES) draft.line.push(byte);
      else draft.tooLong = true;
      return;
    }
    if (draft.cancelFrames >= 3 && draft.line.length === 1 && draft.line[0] === 88) {
      this.compose = undefined;
      this.sendRequest(Uint8Array.of(0, 88));
    } else if (draft.line.length === 2 && draft.line[0] === 47 && (draft.line[1] & 0xdf) === 83) {
      this.compose = undefined;
      this.sendRequest(draft.tooLong ? Uint8Array.of(0) : Uint8Array.from(draft.body));
    } else {
      if (draft.body.length + draft.line.length + 1 > MAX_COMPOSE_BYTES) draft.tooLong = true;
      if (!draft.tooLong) draft.body.push(...draft.line, 13);
      draft.line = [];
      draft.acked = 0;
      draft.cancelFrames = 0;
    }
  }

  private sendRequest(bytes: Uint8Array) {
    if (this.socket?.readyState !== WebSocket.OPEN) return;
    this.socket.send(bytes);
    if (++this.awaitingReplies === 1) this.startReplyTimer();
  }

  private startReplyTimer() {
    this.replyTimer = window.setTimeout(() => {
      this.disconnect('远程操作超过 15 秒未应答。可复位后重新拨号。', true);
    }, REPLY_TIMEOUT_MS);
  }

  private receivedReply() {
    if (!this.awaitingReplies) return;
    window.clearTimeout(this.replyTimer);
    this.replyTimer = undefined;
    if (--this.awaitingReplies > 0) this.startReplyTimer();
  }

  private sendBrowserKey(byte: number): boolean {
    if (this.socket?.readyState !== WebSocket.OPEN) return false;
    if (byte === 0x03 && this.browserInput !== 'off') {
      this.browserInput = 'keys';
    } else if (this.browserInput === 'confirm' && (byte === 0x79 || byte === 0x6e)) {
      this.browserInput = 'keys';
    } else if (this.browserInput === 'keys' && BROWSER_KEYS.has(byte)) {
      if (byte === 0x67) this.browserInput = 'address';
      if (byte === 0x6d) this.browserInput = 'confirm';
    } else return false;
    this.sendRequest(Uint8Array.of(byte));
    return true;
  }

  private sendLine(bytes: number[]) {
    const command = String.fromCharCode(...bytes).toUpperCase();
    if (command === '+++ATH' || command === 'ATH') {
      this.guestHasCarrier = false;
      this.disconnect('已挂机');
      // 清掉串口中残留的确认字节和待处理的接收中断，保持设备开机。
      this.instance.modemEnable(false);
      this.instance.modemEnable(true);
      return;
    }
    if (this.connected) {
      if (this.socket?.readyState === WebSocket.OPEN) {
        if (command.startsWith('LYNX ')) this.browserInput = 'starting';
        else if (this.browserInput === 'address') this.browserInput = 'keys';
        else if (command === 'EXIT') this.browserInput = 'off';
        if (this.socket.protocol === NATIVE && /^D I[0-9A-F]{7}\.IMG(?:Z)?$/i.test(command)) {
          const first = !this.nativeCommand;
          if (!first && (command !== this.nativeCommand || !this.nextToken)) {
            this.clearNative();
            this.status('续传中断，请重新下载。', true);
            this.diskHandshake = true;
            this.feed([0x7e, 8]);
            return;
          }
          // 写盘前先自查 A 驱，比让原版弹「文件传送错误!」有用得多。
          if (this.diskProblem?.() || !globalThis.crypto?.subtle || !this.readDisk?.(first)) {
            this.refuseDisk();
            return;
          }
          this.nativeCommand = command;
          if (this.nextToken) this.socket.send('next:' + this.nextToken);
          this.nextToken = '';
        }
        this.sendRequest(new Uint8Array(bytes));
      }
      return;
    }
    if (/^ATD[PT]?\s*\d+$/.test(command)) {
      if (this.dialTimer !== undefined) return;
      this.signals.dialing = true;
      this.status('正在拨号…');
      /* 握手音只放握手段，不再包含拨号音与拨号脉冲，所以不需要号码。 */
      this.sound?.dial();
      this.dialTimer = window.setTimeout(() => this.remoteFailure('未收到服务应答'), DIAL_TIMEOUT_MS);
      this.dialRemote(this.endpoint);
    } else if (command === 'AT' || /^AT[&XS]/.test(command)) {
      this.feed(encoded('\r\nOK\r\n'));
    }
  }

  private dialRemote(endpoint: URL) {
    let socket: WebSocket;
    try {
      socket = new WebSocket(endpoint, [NATIVE, DISK_PROTOCOL, TRANSFER_PROTOCOL, MANAGEMENT_PROTOCOL, COMPOSE_PROTOCOL, CHAT_PROTOCOL]);
    } catch {
      this.remoteFailure('无法打开远程 WebSocket');
      return;
    }
    this.socket = socket;
    const supportsTransfer = () => socket.protocol === NATIVE || socket.protocol === TRANSFER_PROTOCOL || socket.protocol === DISK_PROTOCOL;
    socket.binaryType = 'arraybuffer';
    socket.onmessage = ({ data }) => {
      if (socket !== this.socket) return;
      if (this.connected && (socket.protocol === MANAGEMENT_PROTOCOL || supportsTransfer()) && typeof data === 'string') {
        try {
          const message = JSON.parse(data);
          if (socket.protocol === DISK_PROTOCOL && message?.type === 'disk-offer') {
            const item = message.item;
            if (item && item.size === DISK_BYTES && /^[a-f0-9]{64}$/.test(item.sha256) &&
                [item.title, item.filename, item.category, item.machine, item.description].every(v => typeof v === 'string')) {
              this.cancelDisk();
              this.diskHandshake = true;
              this.onDisk?.(item);
            }
          } else if (message?.type === 'disk-error') {
            this.cancelDisk('镜像已变更或下架，请重新选择。');
          } else if (message?.type === 'disk-chunk') {
            const transfer = this.diskTransfer;
            if (!transfer || transfer.item.sha256 !== message.sha256) return;
            try {
              if (message.offset !== transfer.offset || typeof message.data !== 'string' || message.data.length !== 81920) {
                throw new Error('invalid chunk');
              }
              const chunk = atob(message.data);
              if (chunk.length !== 61440) throw new Error('invalid size');
              for (let i = 0; i < chunk.length; ++i) transfer.data[transfer.offset++] = chunk.charCodeAt(i);
              transfer.progress(Math.floor(transfer.offset * 100 / DISK_BYTES));
              if (transfer.offset === DISK_BYTES) {
                window.clearTimeout(transfer.timer);
                this.diskTransfer = undefined;
                transfer.resolve(transfer.data);
              }
            } catch { this.cancelDisk('镜像数据不完整，未写盘。'); }
          }
          if (supportsTransfer() && message?.type === 'transfer-start') {
            if (message.native) {
              const p = message.native;
              if (!this.nativeCommand || p.part !== this.nextPart || !Number.isInteger(p.total) || p.total < p.part || p.total > 4 ||
                  !Number.isInteger(p.stop) || p.stop < 1 || p.stop > 2880 || (p.part === p.total) !== (p.stop === 2880) ||
                  typeof p.token !== 'string' || !!p.token !== (p.part < p.total) || !/^[a-f0-9]{64}$/.test(p.sha)) {
                this.disconnect('无效的磁盘分段信息', true); return;
              }
              this.part = p;
              this.status(`裕兴原生写盘，第 ${p.part}/${p.total} 段，请勿换盘`);
            }
            this.transferring = true;
          }
          if (supportsTransfer() && message?.type === 'transfer-end') {
            this.transferring = false;
            if (this.part && message.native) this.settling = 1;
            else this.clearNative();
            // A transfer packet may acknowledge many serial bytes at once.
            this.awaitingReplies = 0;
            window.clearTimeout(this.replyTimer);
            this.replyTimer = undefined;
          }
          if ((message?.type === 'management-status' || message?.type === 'transfer-end')
              && typeof message.text === 'string' && message.text.length <= 120) this.status(message.text);
        } catch { /* Ignore malformed status notifications. */ }
        return;
      }
      if (!(data instanceof ArrayBuffer) || data.byteLength > 3072) {
        this.remoteFailure('远程服务返回了无效数据');
        return;
      }
      const frame = new Uint8Array(data);
      if (!this.transferring && this.connected && (socket.protocol === CHAT_PROTOCOL || socket.protocol === COMPOSE_PROTOCOL || socket.protocol === MANAGEMENT_PROTOCOL || supportsTransfer()) && frame[0] === 0x60 && frame[1] === 0x08) {
        if (this.instance.modemReceiveCall(frame.subarray(2))) this.signals.rxUntil = performance.now() + 180;
        return;
      }
      const bytes = Array.from(frame);
      if (!this.connected) {
        if (this.dialTimer === undefined || bytes.length < 2 ||
            !REMOTE_GREETING.every((value, index) => bytes[bytes.length - 2 + index] === value)) {
          this.remoteFailure('远程服务未返回瀛海威欢迎帧');
          return;
        }
        window.clearTimeout(this.dialTimer);
        this.dialTimer = undefined;
        this.connected = true;
        this.guestHasCarrier = true;
        this.signals.dialing = false;
        this.signals.carrier = true;
        this.feed([...encoded('\r\nCARRIER\r\n'), ...bytes]);
        if (this.connected) this.status('已连接裕兴瀛海威复活站');
      } else {
        if (this.transferring) this.awaitingReplies = 1;
        this.receivedReply();
        if ((socket.protocol === COMPOSE_PROTOCOL || socket.protocol === MANAGEMENT_PROTOCOL || supportsTransfer()) && frame.length === COMPOSE_READY.length
            && COMPOSE_READY.every((byte, i) => frame[i] === byte)) {
          this.compose = { body: [], line: [], tooLong: false, acked: 0, cancelFrames: 0 };
        }
        if (this.browserInput === 'starting') {
          const [first, second, tens, units] = bytes.slice(-4);
          this.browserInput = first === 0x7e && second === 0x7e &&
            tens >= 0x30 && tens <= 0x39 && units >= 0x30 && units <= 0x39 ? 'keys' : 'off';
        }
        if (this.transferring && this.part) {
          if (this.queue.length >= 512) { this.disconnect('接收数据超限', true); return; }
          this.queue.push(frame);
          this.drain();
        } else this.feed(bytes);
      }
    };
    socket.onclose = () => {
      if (socket !== this.socket) return;
      if (this.connected) this.disconnect('远程服务已断开。若原版仍停在等待界面，可复位后重新拨号。', true);
      else this.remoteFailure('远程拨号失败，请检查地址和服务端允许的来源');
    };
    socket.onerror = () => {
      if (socket === this.socket) this.remoteFailure('远程连接失败，请检查地址、证书和服务端允许的来源');
    };
  }

  private remoteFailure(text: string) {
    this.disconnect(text, this.guestHasCarrier);
    this.feed(encoded('\r\nNO CARRIER\r\n'));
  }

  private feed(bytes: number[]) {
    for (const byte of bytes) {
      if (!this.instance.modemReceive(byte)) {
        this.disconnect('调制解调器接收缓冲区已满。可复位后重新拨号。', this.guestHasCarrier);
        break;
      }
      this.signals.rxUntil = performance.now() + 180;
    }
  }

  downloadDisk(item: DiskOffer, progress: (percent: number) => void) {
    const socket = this.socket;
    if (!this.connected || !socket || socket.readyState !== WebSocket.OPEN || socket.protocol !== DISK_PROTOCOL) {
      throw new Error('连接已关闭，请重新拨号。');
    }
    if (this.diskTransfer) throw new Error('已有镜像正在下载。');
    return new Promise<Uint8Array<ArrayBuffer>>((resolve, reject) => {
      this.diskTransfer = { item, data: new Uint8Array(DISK_BYTES), offset: 0, resolve, reject, progress,
        timer: window.setTimeout(() => this.cancelDisk('镜像下载超时，未写盘。'), 45000) };
      try { socket.send('disk:' + item.sha256); }
      catch { this.cancelDisk('下载请求失败，未写盘。'); }
    });
  }

  cancelDisk(reason = '下载已取消，未写盘。') {
    const transfer = this.diskTransfer;
    if (!transfer) return;
    window.clearTimeout(transfer.timer);
    this.diskTransfer = undefined;
    transfer.reject(new Error(reason));
  }

  private disconnect(text: string, canRecover = false) {
    this.cancelDisk();
    this.onDisk?.(null);
    this.sound?.stop();
    if (this.dialTimer !== undefined) window.clearTimeout(this.dialTimer);
    this.dialTimer = undefined;
    window.clearTimeout(this.replyTimer);
    this.replyTimer = undefined;
    this.awaitingReplies = 0;
    const socket = this.socket;
    this.socket = undefined;
    if (socket && socket.readyState < WebSocket.CLOSING) socket.close();
    this.queue = [];
    this.cursor = 0;
    this.connected = false;
    this.browserInput = 'off';
    this.compose = undefined;
    this.transferring = false;
    this.diskHandshake = false;
    this.clearNative();
    this.line = [];
    this.signals.dialing = false;
    this.signals.carrier = false;
    this.status(text, canRecover);
  }
}
