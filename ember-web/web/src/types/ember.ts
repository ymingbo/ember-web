/**
 * Ember WASM 模块类型定义
 * 对应 wasm_bindings.cpp 中的 EmberWasm 类
 * v3：完整外设支持（键盘、鼠标、软驱、打印机、磁带机）
 */

export interface EmberWasmModule {
  EmberWasm: new () => EmberWasmInstance;
  // 手柄按键
  PAD_A: number;
  PAD_B: number;
  PAD_SELECT: number;
  PAD_START: number;
  PAD_UP: number;
  PAD_DOWN: number;
  PAD_LEFT: number;
  PAD_RIGHT: number;
  // 鼠标事件类型
  MOUSE_MOVE: number;
  MOUSE_DOWN: number;
  MOUSE_UP: number;
  MOUSE_WHEEL: number;
  MOUSE_LEAVE: number;
  // 鼠标按键位
  MOUSE_LEFT: number;
  MOUSE_RIGHT: number;
  MOUSE_MIDDLE: number;
  // WASM 内存视图
  HEAPU8: Uint8Array;
  /** Emscripten 堆分配（读档时把字节拷进 wasm 内存用） */
  _malloc(size: number): number;
  /** 释放 _malloc 分配的内存 */
  _free(ptr: number): void;
  HEAPF32: Float32Array;
}

export interface EmberWasmInstance {
  // ---- 内存管理 ----
  /** 在 wasm 内存中分配缓冲区，返回地址（0 = 失败） */
  allocBuffer(size: number): number;
  /** 释放 allocBuffer 分配的缓冲区 */
  freeBuffer(address: number): void;

  // ---- ROM 加载 ----
  /** 加载 ROM（数据在 wasm 内存中），返回 0 成功，非 0 失败 */
  loadRom(address: number, size: number): number;
  /**
   * 按机型名装载裸 ROM —— 用于没有 iNES 头的学习机固件（上游 ember/roms/*.rom）。
   * machineName 必须是核心认识的机型名（yuxing/bbg98/bbg1/sb97/sb2000/pec9588/cec1）。
   */
  loadRomAsMachine(address: number, size: number, machineName: string): number;

  // ---- 电源控制 ----
  powerOn(): void;
  powerOff(): void;
  reset(): void;
  releaseInput(): void;
  pause(): void;
  resume(): void;
  isRunning(): boolean;
  isPoweredOn(): boolean;

  // ---- 帧 ----
  runFrame(): number;
  getFramebufferPtr(): number;
  copyFramebuffer(dst: number, maxBytes: number): number;
  /** 当前帧调色板索引指针（每像素 1 字节，0..511）；不支持时返回 0 */
  getFrameWidth(): number;
  getFrameHeight(): number;

  // ---- 手柄 ----
  setController1(buttons: number): void;
  setController2(buttons: number): void;

  // ---- 音频 ----
  getAudioSamples(dst: number, maxSamples: number): number;
  getAudioSampleRate(): number;
  getFps(): number;

  // ---- 错误 ----
  getError(): string;

  // ====================================================================
  // 键盘（学习机必备）
  // ====================================================================
  /**
   * 发送键盘事件。
   * @param code 物理键位，取 KeyboardEvent.code，如 "KeyA"、"Enter"、"Space"
   * @param down 是否按下
   * @return 0 成功，非 0 失败
   */
  sendKey(code: string, down: boolean): number;
  /** 当前机型是否有内置键盘（学习机为 true，FC 为 false） */
  hasKeyboard(): boolean;

  // ====================================================================
  // 金手指
  // ====================================================================
  /**
   * 添加一个 NES Game Genie 金手指码（6 或 8 位字母）。
   * @param code 金手指码
   * @return 0 成功，非 0 失败
   */
  addGameGenie(code: string): number;
  /** 清空当前模拟器实例的金手指 */
  clearCheats(): void;
  /** 当前模拟器实例中的金手指数 */
  cheatCount(): number;

  // ====================================================================
  // 扩展槽
  // ====================================================================
  /** 当前机型是否有扩展槽 */
  hasSlots(): boolean;
  /** 当前机型的扩展槽清单（JSON 文本） */
  listSlots(): string;
  /** 往槽里插一张内置卡，返回 0 成功 */
  insertCard(slot: number, card: string): number;
  /** 往槽里插一张卡目录里的 ROM 卡，返回 0 成功 */
  insertCardFile(slot: number, file: string): number;
  /** 拔掉槽里的卡，返回 0 成功 */
  removeCard(slot: number): number;
  /** 按当前机型与槽位配置重新装配主机（重启生效用），返回 0 成功 */
  reassembleMachine(): number;
  /** 卡目录里的 .rom 文件名列表（JSON 文本） */
  listCardRoms(): string;
  /** 把 .rom 卡文件加入卡目录，返回 0 成功 */
  importCardRom(fileName: string, address: number, size: number): number;

  // ====================================================================
  // 鼠标
  // ====================================================================
  /**
   * 发送鼠标事件。
   * @param kind 事件类型（MOUSE_MOVE/DOWN/UP/WHEEL/LEAVE）
   * @param x 画面 X 坐标（256x240 标准帧像素）
   * @param y 画面 Y 坐标
   * @param dx 相对位移 X
   * @param dy 相对位移 Y
   * @param buttons 当前按住的按键位（MOUSE_LEFT/RIGHT/MIDDLE）
   * @param wheel 滚轮滚动量
   * @return 0 成功，非 0 失败
   */
  sendMouse(
    kind: number,
    x: number,
    y: number,
    dx: number,
    dy: number,
    buttons: number,
    wheel: number,
  ): number;
  /** 当前机型是否支持鼠标 */
  hasMouse(): boolean;
  hasYuxingModem(): boolean;
  modemEnable(enabled: boolean): void;
  modemTakeSent(): number;
  modemReceive(value: number): boolean;
  modemReceiveCall(bytes: Uint8Array): boolean;

  // ====================================================================
  // 软驱（磁盘）
  // ====================================================================
  /** 软驱数量 */
  floppyDriveCount(): number;
  /**
   * 插入软盘镜像到指定软驱。
   * @param index 软驱编号（从 0 开始）
   * @param dataAddr 镜像数据在 wasm 内存中的地址
   * @param size 镜像大小（字节）
   * @param writeProtected 是否写保护
   * @param name 镜像名称
   * @return 0 成功，非 0 失败
   */
  floppyInsert(
    index: number,
    dataAddr: number,
    size: number,
    writeProtected: boolean,
    name: string,
  ): number;
  /** 弹出指定软驱的盘片，返回 0 成功 */
  floppyEject(index: number): number;
  floppyWriteBlank(index: number, dataAddr: number, size: number): number;
  /** 指定软驱里是否有盘片 */
  floppyInserted(index: number): boolean;
  /** 盘片是否已修改（需要保存） */
  floppyModified(index: number): boolean;
  /**
   * 软驱马达是否在转。真机的读写灯跟马达同亮同灭，界面据此点亮驱动器指示灯。
   */
  floppyMotorRunning(index: number): boolean;
  /**
   * 设置或取消盘片的写保护。
   * 写保护由 FDC 控制器在写数据、格式化命令时拦截，学习机会收到「不可写」错误，
   * 与真机磁盘角上拨到写保护位置的效果一致。
   * @return 0 成功，非 0 失败
   */
  floppySetWriteProtected(index: number, protect: boolean): number;
  /** 盘片是否写保护 */
  floppyWriteProtected(index: number): boolean;
  /**
   * 获取盘片镜像数据（用于保存到本地）。
   * 尺寸写在 lastImageSize 属性里（Embind 不支持引用出参）。
   * @param index 软驱编号
   * @return 镜像数据在 wasm 内存中的地址；没有盘片返回 0
   */
  floppyGetImage(index: number): number;
  /** 上一次 floppyGetImage 的镜像字节数 */
  readonly lastImageSize: number;

  // ====================================================================
  // 存档与读档
  // ====================================================================
  /**
   * 存档：把主机与卡带的可变状态写成字节块，返回 wasm 内存地址；
   * 字节数从 lastStateSize 读（Embind 没有引用出参）。
   * 拷出来后必须调 freeState 释放核心分配的那块内存。
   * @return 数据地址；失败返回 0
   */
  saveState(): number;
  /** 释放 saveState 分配的内存 */
  freeState(address: number): void;
  /** 上一次 saveState 的字节数 */
  readonly lastStateSize: number;
  /** 读档：把存档字节块恢复到主机，成功返回 true */
  loadState(address: number, size: number): boolean;

  // ====================================================================
  // 打印机
  // ====================================================================
  /** 当前机型是否有打印机 */
  hasPrinter(): boolean;
  /** 自启动以来输出的页数 */
  printerPagesOutput(): number;
  /** 最新位图的更新序号，含同一张纸的再次输出。 */
  printerPageRevision(): number;
  /**
   * 获取最新一页打印输出（位图）。
   * 宽高和尺寸分别写在 lastPageW / lastPageH / lastPageSize 属性里。
   * @return 位图数据在 wasm 内存中的地址（1 位每像素，每行按字节补齐，高位在左）；没有页返回 0
   */
  /** 手柄口数量：1 = 单口，2 = 双口。 */
  padPortCount(): number;
  printerGetPage(index: number): number;
  /** 上一次 printerGetPage 的页面宽高与字节数 */
  readonly lastPageW: number;
  readonly lastPageH: number;
  readonly lastPageSize: number;
  /** 当前页上是否已经有点 */
  printerPageHasContent(): boolean;
  /** 当前页有内容且都已输出（纸停在撕纸位置，之后没有新内容） */
  printerPageSaved(): boolean;
  /** 打印头在当前这张纸上已走的距离（像素，从页首算起）。 */
  printerHeadOffset(): number;
  printerActivity(): number;
  floppyWrites(index: number): number;
  /** 退纸：输出纸上全部内容，之后从新一张纸的页首打印；没有内容时无效果 */
  printerFlushPage(): void;
  /** 打印机型号：0 不接、1 九针、2 二十四针 */
  printerGetModel(): number;
  /** 设置打印机型号（选 0 时 ROM 会读到没纸） */
  printerSetModel(model: number): void;
  /** 纸张：0 窄行（80 列）、1 宽行（136 列，只有二十四针机认） */
  printerGetPaper(): number;
  /** 设置纸张（打印机在开始一张新纸时读取） */
  printerSetPaper(paper: number): void;

  // ====================================================================
  // 磁带机
  // ====================================================================
  /** 当前机型是否有磁带机接口 */
  hasTape(): boolean;
  /**
   * 载入磁带音频数据（96kHz 16位 PCM）。
   * @param dataAddr 音频数据在 wasm 内存中的地址
   * @param size 数据大小（字节）
   * @return 0 成功，非 0 失败
   */
  tapeLoad(dataAddr: number, size: number): number;
  tapePlay(): number;
  tapeRecord(): number;
  tapeStop(): number;
  tapeIsLoaded(): boolean;
  tapeIsRecording(): boolean;
  /** 已停止录音的 PCM 地址；拷贝后无需释放。 */
  tapeGetRecording(): number;
  lastTapeRecordingSamples: number;
  tapeRecordingSampleRate(): number;
  /** 倒带 */
  tapeRewind(): void;
  /** 磁带当前位置（毫秒）。 */
  tapePosition(): number;
  /** 磁带总时长（毫秒）；未知时为 0。 */
  tapeDuration(): number;
  /** 磁带是否正在播放 */
  tapeIsPlaying(): boolean;
}

/** 手柄按键掩码 */
export const PadButtons = {
  A: 0x01,
  B: 0x02,
  SELECT: 0x04,
  START: 0x08,
  UP: 0x10,
  DOWN: 0x20,
  LEFT: 0x40,
  RIGHT: 0x80,
} as const;

export type PadButton = keyof typeof PadButtons;

/** 鼠标事件类型 */
export const MouseEventKind = {
  MOVE: 0,
  DOWN: 1,
  UP: 2,
  WHEEL: 3,
  LEAVE: 4,
} as const;

/** 鼠标按键位 */
export const MouseButtons = {
  LEFT: 1,
  RIGHT: 2,
  MIDDLE: 4,
} as const;

/** 模拟器状态 */
export type EmulatorStatus = 'idle' | 'loading' | 'ready' | 'running' | 'paused' | 'error';

/** 模拟器状态信息 */
export interface EmulatorState {
  status: EmulatorStatus;
  error: string | null;
  fps: number;
  frameCount: number;
  romName: string | null;
  /** 是否为学习机模式（有键盘） */
  isLearningMachine: boolean;
  /** 是否支持鼠标 */
  hasMouse: boolean;
  /** 软驱数量 */
  floppyDriveCount: number;
  /** 是否有打印机 */
  hasPrinter: boolean;
  /** 打印机型号：0 不接、1 九针、2 二十四针 */
  printerModel: number;
  /** 纸张：0 窄行（80 列）、1 宽行（136 列，只有二十四针机认） */
  printerPaper: number;
  /** 当前页上是否已经有点（决定「退纸」按钮能不能点） */
  printerPageHasContent: boolean;
  /** 当前页有内容且都已输出，纸停在撕纸位置 */
  printerPageSaved: boolean;
  /** 打印头在当前这张纸上已走的距离（像素，已按 10 像素量化），驱动走纸动效 */
  paperHeadOffset: number;
  /** 是否有磁带机 */
  hasTape: boolean;
}

/** 软驱状态 */
export interface BuiltinFloppy {
  file: string;
  label: string;
  category: string;
  size: number;
  machines: string[];
}

export interface FloppyDriveState {
  index: number;
  inserted: boolean;
  modified: boolean;
  name: string;
  /** 仅由「新盘」创建的盘片使用空白盘配色。 */
  source?: 'blank' | 'builtin' | 'file';
  builtinFile?: string;
  /** 马达是否在转：真机的读写灯跟马达同亮同灭。 */
  motor: boolean;
  /** 盘片是否写保护：真机磁盘角上的滑块，拨到保护位置后学习机写不进去。 */
  writeProtected: boolean;
  /** 镜像大小（字节）；没有盘片时为 0。用来判断是 720K 还是 1440K。 */
  size: number;
}

/** 打印机页信息 */
export interface PrinterPageInfo {
  width: number;
  height: number;
  data: Uint8Array | null;
}
