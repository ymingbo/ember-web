package com.ymingbo.ember

/**
 * ember 核心的 JNI 绑定（对应 cpp/ember_jni.cpp）。
 *
 * 与 Web 版共用同一套 C API（ember_web_api.cpp），行为一致。
 * 句柄是非零的模拟器实例指针；所有方法都是线程亲和的——模拟器实例只能在
 * 同一个线程上调用（阶段 1 由 [EmulatorController] 的模拟线程独占）。
 */
object EmberNative {

    init {
        System.loadLibrary("ember_jni")
    }

    /** [pluginDirectory]：mapper 插件目录的本机绝对路径（原生平台没有预加载文件系统）。 */
    external fun nativeCreate(pluginDirectory: String): Long
    external fun nativeDestroy(handle: Long)
    external fun nativeGetError(handle: Long): String

    // 机器
    external fun nativeLoadRomAsMachine(handle: Long, rom: ByteArray, machine: String): Int

    /** FC 卡带模式：核心按 mapper 自动分流机型。 */
    external fun nativeLoadRom(handle: Long, rom: ByteArray): Int
    external fun nativePowerOn(handle: Long)
    external fun nativePowerOff(handle: Long)
    external fun nativePause(handle: Long)
    external fun nativeResume(handle: Long)
    external fun nativeReset(handle: Long)
    external fun nativeIsPoweredOn(handle: Long): Boolean
    external fun nativeIsRunning(handle: Long): Boolean
    external fun nativeHasKeyboard(handle: Long): Int
    external fun nativeHasMouse(handle: Long): Int
    external fun nativeHasPrinter(handle: Long): Int
    external fun nativeHasTape(handle: Long): Int
    external fun nativeHasYuxingModem(handle: Long): Int

    // 金手指
    external fun nativeCheatAddGameGenie(handle: Long, code: String): Int
    external fun nativeCheatClear(handle: Long)
    external fun nativeCheatCount(handle: Long): Int

    // 扩展槽
    external fun nativeHasSlots(handle: Long): Int
    external fun nativeListSlots(handle: Long): String
    external fun nativeInsertCard(handle: Long, slot: Int, card: String): Int
    external fun nativeInsertCardFile(handle: Long, slot: Int, file: String): Int
    external fun nativeRemoveCard(handle: Long, slot: Int): Int
    external fun nativeListCardRoms(handle: Long): String
    external fun nativeImportCardRom(handle: Long, fileName: String, data: ByteArray): Int

    // 画面
    external fun nativeRunFrame(handle: Long): Long
    external fun nativeFrameWidth(handle: Long): Int
    external fun nativeFrameHeight(handle: Long): Int

    /** 帧缓冲（RGBA 序，与 Android ARGB_8888 内存序一致）拷进 [out]，返回拷贝字节数；0 表示失败。 */
    external fun nativeCopyFramebuffer(handle: Long, out: ByteArray): Int

    // 输入
    external fun nativeSendKey(handle: Long, code: String, down: Boolean): Int

    /**
     * [kind]：0 移动 1 按下 2 抬起 3 滚轮 4 离开。
     * 未捕获时 x/y 是绝对坐标；捕获时 x/y 传 -1 并用 dx/dy 位移。
     */
    external fun nativeSendMouse(
        handle: Long, kind: Int, x: Int, y: Int, dx: Int, dy: Int, buttons: Int, wheel: Int,
    ): Int

    /**
     * 手柄按键。[port] 1/2；[buttons] 位掩码 A=1 B=2 SELECT=4 START=8
     * UP=0x10 DOWN=0x20 LEFT=0x40 RIGHT=0x80，与 Web 版 PadButtons 一致。
     *
     * 核心侧转 machine->setButtons，与 Web 版同一条路径；按下/松开各调一次，
     * 传的是「按下后的完整位集合」而不是单个键，所以前端必须自己维护掩码。
     */
    external fun nativeSetController(handle: Long, port: Int, buttons: Int)

    external fun nativeReleaseInput(handle: Long)

    // 软驱
    external fun nativeFloppyDriveCount(handle: Long): Int
    external fun nativeFloppyInsert(
        handle: Long, index: Int, image: ByteArray, writeProtected: Boolean, name: String,
    ): Int

    external fun nativeFloppyEject(handle: Long, index: Int): Int
    external fun nativeFloppyInserted(handle: Long, index: Int): Int
    external fun nativeFloppyModified(handle: Long, index: Int): Int
    external fun nativeFloppyMotorRunning(handle: Long, index: Int): Int

    /** 软驱写入活动计数（单调递增）。相邻两次不同 = 正在写盘。 */
    external fun nativeFloppyWrites(handle: Long, index: Int): Long
    external fun nativeFloppyWriteProtected(handle: Long, index: Int): Int
    external fun nativeFloppySetWriteProtected(handle: Long, index: Int, on: Boolean): Int

    // 音频
    external fun nativeAudioSampleRate(handle: Long): Int

    /** 机型场频（Hz，PAL 约 50.007，NTSC 约 60.098）；0 表示未知。跑帧节奏按它走。 */
    external fun nativeGetFps(handle: Long): Double

    /** 音频采样（float32）拷进 [out]，返回采样数；0 表示没有新采样。 */
    external fun nativeCopyAudioSamples(handle: Long, out: FloatArray): Int

    // 存档（内存存档，与 Web 版一致：只放当前进程内存，不落盘）
    external fun nativeSaveState(handle: Long): ByteArray?
    external fun nativeLoadState(handle: Long, state: ByteArray): Boolean

    // 打印机
    external fun nativePrinterPagesOutput(handle: Long): Long
    external fun nativePrinterPageRevision(handle: Long): Long
    external fun nativePrinterPageHasContent(handle: Long): Int
    external fun nativePrinterPageSaved(handle: Long): Int
    external fun nativePrinterHeadOffset(handle: Long): Int
    external fun nativePrinterActivity(handle: Long): Int
    external fun nativePrinterFlushPage(handle: Long)
    external fun nativePrinterGetModel(handle: Long): Int
    external fun nativePrinterSetModel(handle: Long, model: Int)
    external fun nativePrinterGetPaper(handle: Long): Int
    external fun nativePrinterSetPaper(handle: Long, paper: Int)

    /** 最后一页打印内容拷进 [out]；返回 [宽, 高, 字节数]，无内容返回 null。 */
    external fun nativePrinterGetPage(handle: Long, index: Int, out: ByteArray): IntArray?

    // 磁带机
    external fun nativeTapeLoad(handle: Long, data: ByteArray): Int
    external fun nativeTapePlay(handle: Long): Int
    external fun nativeTapeRecord(handle: Long): Int
    external fun nativeTapeStop(handle: Long): Int
    external fun nativeTapeRewind(handle: Long)
    external fun nativeTapeIsLoaded(handle: Long): Int
    external fun nativeTapeIsPlaying(handle: Long): Int
    external fun nativeTapeIsRecording(handle: Long): Int
    external fun nativeTapePosition(handle: Long): Int
    external fun nativeTapeDuration(handle: Long): Int
    external fun nativeTapeRecordingRate(): Int

    /** 录音数据（int16 单声道）拷进 [out]，返回采样数。 */
    external fun nativeTapeGetRecording(handle: Long, out: ShortArray): Int

    // 裕兴 Modem
    external fun nativeModemEnable(handle: Long, enabled: Boolean)
    external fun nativeModemTakeSent(handle: Long): Int
    external fun nativeModemReceive(handle: Long, value: Int): Boolean

    /** 来电帧负载（已去掉 0x60 0x08 头）喂给核心的来电通道。 */
    external fun nativeModemReceiveCall(handle: Long, payload: ByteArray): Boolean

    /** 读回软驱镜像到 [out]，返回拷贝字节数；0 表示没有盘片或缓冲不够。 */
    external fun nativeFloppyGetImage(handle: Long, index: Int, out: ByteArray): Int

    /**
     * 把崩溃日志文件路径交给原生层。
     *
     * 🔴 2026-12-19：C++ 崩溃（SIGSEGV 等）Java 层完全看不到，
     * 原生侧会装信号处理器，但它需要知道往哪写 —— 路径从 Kotlin 传进来，
     * 原生侧存进固定长度 char 缓冲（信号处理器里不能碰堆）。
     */
    external fun nativeSetCrashLog(path: String)

    /** 当前机型的手柄口数量：2 = 裕兴/FC/金字塔/SB-2000，1 = 步步高等单口机型。 */
    external fun nativePadPortCount(handle: Long): Int
}
