package com.ymingbo.ember

import android.content.Context
import android.os.Handler
import android.os.HandlerThread
import java.io.File
import java.util.concurrent.CountDownLatch
import kotlin.coroutines.resume
import kotlinx.coroutines.android.asCoroutineDispatcher
import kotlinx.coroutines.suspendCancellableCoroutine
import kotlinx.coroutines.withContext

/**
 * 模拟器实例的持有者：创建、载入机型、跑帧循环。
 *
 * 模拟器实例线程亲和——所有核心调用都在模拟线程执行，界面线程通过 [post] / [call] 投递。
 * 跑帧节奏按核心实际场频推进（裕兴等 PAL 机型约 50.007Hz），与 Web 版 useEmulator 同策略。
 */
class EmulatorController(private val context: Context) {

    /** 模拟线程：核心的创建、跑帧、输入都在这里。 */
    private val thread = HandlerThread("ember-sim", android.os.Process.THREAD_PRIORITY_DISPLAY).apply {
        start()
    }
    private val handler = Handler(thread.looper)
    private val simDispatcher = handler.asCoroutineDispatcher()

    @Volatile
    var machineRevision: Long = 0
        private set

    @Volatile
    var handle: Long = 0L
        private set

    @Volatile
    var frameWidth: Int = 0
        private set

    @Volatile
    var frameHeight: Int = 0
        private set

    /** 最近一帧的 RGBA 像素（界面线程读取，模拟线程写入）。 */
    @Volatile
    var frameBuffer: ByteArray = ByteArray(0)
        private set

    /** 帧计数：界面线程据此判断是否有新帧。 */
    @Volatile
    var frameCount: Long = 0L
        private set

    @Volatile
    var lastError: String = ""
        private set

    /** 最近一次存档/读档失败的原因（警告级，不进顶栏红灯）。 */
    @Volatile
    var lastSaveError: String = ""
        private set

    /**
     * 核心真故障 —— 等价于 Web 状态机的 `status: 'error'`。
     *
     * Web 版只有三处会把状态机推进 error（useEmulator.ts:658/671/713）：
     * ROM 缓冲分配失败、ROM 载入失败、载入过程抛异常。
     * 共同点是「这台机器起不来」。**只有这类才点亮顶栏红灯。**
     */
    @Volatile
    var coreError: String = ""
        private set

    /** 界面层上报**操作反馈**（如本地 ROM 读不出来、磁带载入失败）—— 走 toast，不碰红灯。 */
    fun reportError(message: String) {
        lastError = message
    }

    /**
     * 清除已展示过的错误。
     *
     * 🔴 2026-12-19 先生问「为什么标题栏亮红灯，报内核错误」——
     * 根因之一就在这里：lastError 全项目有十来处写入，**没有一处清除**，
     * 所以哪怕是一次性、早已自愈的偶发错误（比如某次插盘失败、
     * 或旧版本留下的 "内核错误" 字符串），红灯会一直亮到进程重启，
     * 让人误以为机器现在还在出错。
     *
     * 现在界面确认展示后就可以调它清掉；下一次真出事会重新写进来。
     */
    fun clearError() {
        lastError = ""
    }

    /**
     * 把核心错误串清洗成**纯中文提示**。
     *
     * 🔴 2026-12-19 先生：「CoreError:请先关闭Modem再存档(hardware.stateUnsupported)
     * 不需要这么复杂，怎么前后还有英文，只需要中文就可以了啊」。
     *
     * 那串英文是 `ember_web_api.cpp:230` 拼的：
     *   lastError = "CoreError: " + e.what() + " (" + e.code() + ")";
     * 其中 `e.what()` 才是给人看的（「请先关闭 Modem 再存档」），
     * 前后两截分别是异常类名和机器可读错误码（hardware.stateUnsupported），
     * 对用户毫无意义。
     *
     * 注意：那份 cpp 是 Web/安卓**共用**的前端 API 层，不去改它
     * （改了 Web 版行为也跟着变）。只在安卓显示层剥掉，Web 版保持原样。
     *
     * 处理规则：
     *   1. 去掉开头 `CoreError: ` / `SchemaError: ` 之类的前缀
     *   2. 去掉结尾 ` (xxx.yyyZzz)` 形式的错误码括号
     *   3. 去不掉就不动，原样返回（宁可多显示，也不要凭空吞掉信息）
     */
    private fun cleanCoreMessage(raw: String): String {
        var text = raw.trim()
        /* 前缀：`CoreError:` 或任意 `XxxError:`，后面可能带空格。 */
        text = text.replace(Regex("^[A-Za-z]*Error:\\s*"), "")
        /* 后缀：结尾的空格 + 半角括号包着的错误码（形如 hardware.stateUnsupported）。
           只认「括号里不含中文、且形如 a.b.c」的情况，避免误删正常括号说明。 */
        text = text.replace(Regex("\\s*\\(([A-Za-z][A-Za-z0-9]*(\\.[A-Za-z0-9_]+)*)\\)\\s*$"), "")
        return text.trim()
    }

    @Volatile
    private var running = false

    /** 模拟线程的 Handler，用于投递有延时的输入事件。 */
    val simHandler: Handler get() = handler

    /**
     * 外设机械音效（软驱/打印机/磁带/马达）。
     *
     * 2026-12-18 接入：素材与 Web 版同一份 mechanical.wav，
     * 播放走独立 AudioTrack，与模拟器声音完全隔离。
     * 这里只在**状态变化**时触发（新写入、马达刚启动、打印头活动位图变了），
     * 不做每帧无脑播放 —— 否则一秒钟几十声，比没声音还糟。
     */
    @Volatile
    var sfx: PeripheralSound? = null

    @Volatile
    private var machineName: String = ""

    /** 跑帧循环是否在运行（顶栏状态灯用）。
     *
     * 🔴 2026-12-19 语义修正。原来 `running` 只在 loadMachine 置 true、
     * 之前 v29 又在 powerOff 里置 false，于是：
     *   关机 → running=false → 再开机时**没有任何地方把它置回 true**
     *   → 顶栏灯灭、`isRunning` 永久 false → 表现就是
     *   「关机后似乎被暂停了，再次开机画面不动」。
     *
     * 现在对齐 Web 版的六态（useEmulator.ts）：
     *   idle    —— 没载入任何机器           → 灯：暗底座
     *   loading —— 正在载入                 → 灯：琥珀
     *   ready   —— 已载入、未通电（关机）    → 灯：琥珀
     *   running —— 已通电、帧循环在跑        → 灯：亮绿
     *   paused  —— 已通电、帧循环停住        → 灯：暗绿
     *   error   —— 机器起不来               → 灯：红
     *
     * 🔴 2026-12-19 修正（先生反馈「关机状态还是绿点，跟 web 版不一致」）：
     *   本类的 `running` 字段语义是「**已载入 ROM**」，不是「在跑」——
     *   这个名字从 v29 起就没改，很容易误读。
     *   而 `isRunning` 之前写成 `running && !paused`，**漏了通电判断**：
     *   关机只清 paused、running 保持 true → isRunning 仍为 true
     *   → 顶栏拿到「在跑」→ 绿点长亮。这正是先生看到的现象。
     *
     *   现在 isRunning 把通电一并纳入（直接问核心），于是：
     *     关机 → isRunning=false → 顶栏按「已载入未通电」显示琥珀就绪，
     *     与 Web 版 powerOff 里 `status: 'ready'`（useEmulator.ts:752）一致。
     */
    @Volatile
    private var paused: Boolean = false

    /** 已载入 ROM（≠ 正在跑）。关机后仍为 true —— 机器还在，只是没通电。 */
    val hasMachine: Boolean get() = running

    /** 当前是否处于暂停（已开机、但帧循环停下）。 */
    val isPaused: Boolean get() = paused

    /** 真正在跑：已载入 + 已通电 + 未暂停。 */
    val isRunning: Boolean
        get() = running && !paused && handle.takeIf { it != 0L }
            ?.let { EmberNative.nativeIsPoweredOn(it) } == true

    /** 当前机型显示名（顶栏副标题用），未载入时返回「未载入」。
     *
     * 🔴 2026-12-19：machineName 存的是**机型 id**（`yuxing98` / `bbg`），
     * 直接拿去显示会是一串英文代号，不是用户认识的机型名。
     * currentRomName 在载入时已经算好了可读名（`MachineEntry.labelOf` 查表，
     * 形如「裕兴 V9.2 · F型卡」），顶栏要的是这个。
     * 卡带路径 currentRomName 被设成「卡带」或本地文件名，同样合适。 */
    val machineLabel: String
        get() = currentRomName.ifEmpty { machineName.ifEmpty { "未载入" } }

    /**
     * 当前机型 id（如 yuxing98 / bbg / bung），未载入时为空串。
     *
     * 内置软盘按这个 id 过滤（builtin.json 每条带 machines 数组），
     * 保证只列出当前机型能运行的盘 —— 与 Web 版行为一致。
     */
    @Volatile
    var currentMachineId: String = ""
        private set

    /**
     * 🔴 2026-12-19 先生指出「Web 版识别到是学习机，标题栏就显示学习机标志，
     * 是游戏就没有，这个功能没移植过来」。
     *
     * **判定依据必须问核心，不能看清单**。
     * Web 版 useEmulator.ts:305 写的是 `instance.hasKeyboard()` →
     * ember_web_api.cpp:619 `emu->machine->keyboardIsMachineInput()`。
     * 也就是说看的是**这台机器实际接了键盘输入路径**，
     * 而不是「机型清单里这条有没有 machine 字段」。
     *
     * 反例正是本工程里已有的 MachineEntry.isLearningMachine ——
     * 它只看 `machine` 字段非空，FC 卡带一律 false。
     * 但那只说明「载入方式」，不等于机器有键盘：
     * 若某个学习机机型核心没接键盘，Web 版不会显示标志，
     * 而按清单判断就会误显示。所以这里照 Web 版走核心。
     *
     * 生命周期：**每次载入后重新问**，不能缓存 —— 换 ROM 后机器对象整个换掉，
     * 旧值会串到新机型上。未载入（handle=0）时返回 false。
     */
    val isLearningMachine: Boolean
        get() = handle.takeIf { it != 0L }?.let { EmberNative.nativeHasKeyboard(it) != 0 } ?: false

    /**
     * 当前运行的 ROM 显示名（文件名或机型名）。
     *
     * 照 Web 版 `state.romName`：下拉框与 rom-line 都靠它显示，
     * 否则切过几个机型后下拉框一直停在第一个选中项，与实际运行的对不上。
     */
    @Volatile
    var currentRomName: String = ""
        private set

    /**
     * 当前 ROM 是从本地文件导入的吗。
     *
     * 照 Web 版 `loadedFromLocal`：决定 rom-line 徽章是「本地」还是「内置」，
     * 以及下拉框里要不要多出一个「本地 ROM」分组。
     */
    @Volatile
    var currentFromLocal: Boolean = false
        private set

    /**
     * 当前载入的内置机型文件（如 `yuxing_v9.2-f.rom`），本地 ROM 时为空串。
     * 下拉框据此回显「现在选的是哪一项」。
     */
    @Volatile
    var currentRomFile: String = ""
        private set

    /**
     * 两个手柄口当前按下的按键位掩码。
     *
     * 🔴 为什么掩码要放这里而不是直接塞给 JNI：核心的 `setButtons(port, mask)`
     * 收的是**完整位集合**，不是单个键。若前端每次只传单个键的位，
     * 按 A 再按 B 会把 A 覆盖掉（B 单独生效），松开 B 又会让 A 一起失效。
     * Web 版同样在 `useEmulator.ts` 里用 controller1Ref/controller2Ref 维护掩码。
     */
    private val padMasks = IntArray(2)

    /**
     * 当前机型的手柄口数量（默认 2，载入机型后按核心实际值刷新）。
     *
     * 为什么要本地缓存一份：`setPadButton` / `releasePad` 都在**主线程**被调用，
     * 而 `nativePadPortCount` 需要读核心状态（核心非线程安全，必须在模拟线程访问）。
     * 所以载入机型时在模拟线程查一次，存进这个 volatile 值，主线程直接读。
     */
    @Volatile
    var padPortHint: Int = 2
        private set

    /**
     * 手柄按下/松开。
     *
     * @param port 1 或 2
     * @param mask 单个按键的位值（见 [PadButton]）
     * @param pressed true 按下（|=），false 松开（&= ~mask）
     *
     * 投递到模拟线程执行：核心不是线程安全的，所有机器状态改动
     * 都必须和 runFrame 串行，否则会在帧中间改到一半的 IO 状态。
     */
    fun setPadButton(port: Int, mask: Int, pressed: Boolean) {
        if (port !in 1..2) return
        post {
            val h = handle
            if (h == 0L) return@post
            /* 🔴 2026-12-19 端口门禁：单口机型（步步高 / 小霸王97 / 中华学习机 /
               邦谷 / 苹果II / 苹果IIe）根本没有 2 号手柄，给它们发 2 号口指令
               会让核心抛 CoreError —— 以前这个异常穿过 JNI 边界把进程打死，
               表现就是「游戏中断开手柄闪退」。
               核心侧已包 catchAll 兜底，这里再挡一道：宿主本来就不该发。 */
            if (port > padPortHint) return@post
            val index = port - 1
            padMasks[index] = if (pressed) padMasks[index] or mask
            else padMasks[index] and mask.inv()
            EmberNative.nativeSetController(h, port, padMasks[index])
        }
    }

    /**
     * 松开某个手柄口的所有键（手柄栏收起、界面失焦时调用，防止方向键卡住）。
     *
     * ⚠️ 单口机型传 2 会**直接被忽略**，不再转发给核心 —— 那正是
     * 「步步高断开手柄闪退」的触发点（2 号口 → CoreError → 穿 JNI → abort）。
     */
    fun releasePad(port: Int) {
        if (port !in 1..2) return
        post {
            val h = handle
            if (h == 0L) return@post
            if (port > padPortHint) return@post
            padMasks[port - 1] = 0
            EmberNative.nativeSetController(h, port, 0)
        }
    }

    /** 裕兴串口桥（阶段 5）：模拟线程每帧驱动。 */
    @Volatile
    var modem: YuxingModem? = null
        private set

    /** 创建串口桥。[status] 回调在模拟线程触发，界面层需自行切回主线程。 */
    fun initModem(status: (String, Boolean) -> Unit) {
        post { modem = YuxingModem(this, handler, status) }
    }

    /** 资产解包目录：plugins 需要真实文件路径（原生平台没有预加载文件系统）。 */
    private val pluginDir = File(context.filesDir, "ember-plugins")

    /** 音频输出（载入机型后按核心采样率创建）。 */
    @Volatile
    private var audio: AudioPlayer? = null

    @Volatile
    private var audioScratch = FloatArray(4096)

    init {
        post { createInstance() }
    }

    /** 在模拟线程执行 [block]（核心调用必须走这里）。 */
    fun post(block: () -> Unit) {
        handler.post(block)
    }

    /** 阻塞等待模拟线程执行完并返回结果（界面线程调用会等待）。 */
    /**
     * 阻塞等待模拟线程执行完并返回结果（界面线程调用会等待）。
     *
     * 🔴 2026-12-20 死锁防护：
     * 若在**模拟线程自身**调用本函数，post 出去的任务只能等自己完成，
     * latch.await() 永远等不到 → 模拟线程永久死锁（后续所有任务饿死）。
     * 这正是 SlotPanel.refresh() → hasSlots() 造成的。
     *
     * 现在检测调用线程：已在模拟线程上就直接执行块 —— 此时线程亲和性天然满足。
     * 另外异常时也必须 countDown，否则界面线程会永久挂起。
     */
    fun <T> call(block: () -> T): T {
        if (Thread.currentThread() === thread) {
            @Suppress("UNCHECKED_CAST")
            return block() as T
        }
        val latch = CountDownLatch(1)
        var result: T? = null
        var failure: Throwable? = null
        handler.post {
            try {
                result = block()
            } catch (t: Throwable) {
                failure = t
            } finally {
                latch.countDown()
            }
        }
        latch.await()
        failure?.let { throw it }
        @Suppress("UNCHECKED_CAST")
        return result as T
    }

    /** 把 assets 里的插件解包到本机目录（.emap 逐个复制，幂等）。 */
    private fun unpackPlugins() {
        pluginDir.mkdirs()
        val names = context.assets.list("plugins") ?: return
        for (name in names) {
            val target = File(pluginDir, name)
            if (target.exists() && target.length() > 0) continue
            context.assets.open("plugins/$name").use { input ->
                target.outputStream().use { output -> input.copyTo(output) }
            }
        }
    }

    private fun createInstance() {
        unpackPlugins()
        handle = EmberNative.nativeCreate(pluginDir.absolutePath)
        if (handle == 0L) lastError = "创建模拟器实例失败"
    }

    /** 读 assets 里的文件为字节数组。 */
    fun readAsset(path: String): ByteArray =
        context.assets.open(path).use { it.readBytes() }

    /**
     * 载入机型并上电、插入系统盘。
     * @param rom 资产路径（如 "roms/yuxing_v9.2-f.rom"）
     * @param machine 核心认识的机型名（"yuxingf" 等）
     * @param bootDisk 可选开机盘资产路径（插入 A 驱）
     */
    fun loadMachine(rom: String, machine: String, bootDisk: String? = null) {
        post {
            val h = handle
            if (h == 0L) return@post
            /* 换机型 = 全新一台机器，上一台的暂停状态不能带过来。 */
            paused = false
            /* 旧存档同时作废：存档块里记着机型和卡带指纹，换过就必然对不上，
               读回去只会报 stateCorrupt。Web 版 App.tsx:740/699 在换机型、
               换卡带两条路径上都显式清 savedStateRef —— 安卓之前漏了这两处，
               结果是读档键亮着但一点就失败。 */
            if (savedState != null) savedState = null
            val romData = runCatching { readAsset(rom) }
                .onFailure { lastError = "读取 ROM 失败：${it.message}" }
                .getOrNull() ?: return@post
            machineName = machine
            currentMachineId = machine   // 内置软盘按它过滤机型
            currentRomFile = rom.substringAfterLast('/')
            currentRomName = MachineEntry.labelOf(rom) ?: currentRomFile
            currentFromLocal = false
            val code = EmberNative.nativeLoadRomAsMachine(h, romData, machine)
            if (code != 0) {
                /* 机器起不来 = 真故障，这属于 Web 状态机的 error 态，点亮红灯。 */
                coreError = cleanCoreMessage(EmberNative.nativeGetError(h))
                return@post
            }
            /* 载入成功 = 回到 ready/running 态，旧的红灯必须熄灭
               （Web 版重新载入后状态机直接进 ready，不会留着上一次的 error）。 */
            resetPeripheralState()
            machineRevision++
            coreError = ""
            EmberNative.nativePowerOn(h)
            sfx?.resetPrinter(EmberNative.nativePrinterActivity(h))
            modem?.onMachineStarted(defaultPower = true)
            // 上电后先跑一帧，确保帧缓冲已分配，再读尺寸。
            EmberNative.nativeRunFrame(h)
            refreshTargetFps()
            /* 刷新手柄口数量（必须在模拟线程读核心）。单口机型之后不会再收到 2 号口指令。 */
            refreshPadPorts(h)
            val width = EmberNative.nativeFrameWidth(h)
            val height = EmberNative.nativeFrameHeight(h)
            // 尺寸异常时兜底 NES 标准 256x240，避免缓冲为空导致画面永远不显示。
            frameWidth = if (width > 0) width else 256
            frameHeight = if (height > 0) height else 240
            frameBuffer = ByteArray(frameWidth * frameHeight * 4)
            val rate = EmberNative.nativeAudioSampleRate(h)
            if (rate > 0) {
                audio?.release()
                audio = AudioPlayer(rate).also { it.start() }
            }
            if (bootDisk != null) {
                runCatching { readAsset(bootDisk) }.onSuccess { image ->
                    val code2 = EmberNative.nativeFloppyInsert(h, 0, image, false, "YuXing.img")
                    if (code2 != 0) lastError = "插入系统盘失败（$code2）"
                }.onFailure { lastError = "读取系统盘失败：${it.message}" }
            }
        }
    }
    /** 载入 FC 卡带（核心按 mapper 自动分流机型）并上电。 */
    fun loadCartridge(rom: ByteArray, localRomName: String = "") {
        post {
            val h = handle
            if (h == 0L) return@post
            paused = false
            /* 换卡带同样作废旧存档（Web 版 App.tsx:699 这条路径专门补过：
               "换了卡带，旧存档同样作废 —— 之前这条路径漏了清"）。 */
            if (savedState != null) savedState = null
            machineName = "卡带"
            currentMachineId = "cartridge"
            currentRomFile = ""
            currentRomName = localRomName.ifEmpty { "卡带" }
            currentFromLocal = localRomName.isNotEmpty()
            val code = EmberNative.nativeLoadRom(h, rom)
            if (code != 0) {
                /* 卡带起不来同样是真故障（Web 状态机 error 态）。 */
                coreError = cleanCoreMessage(EmberNative.nativeGetError(h))
                return@post
            }
            resetPeripheralState()
            machineRevision++
            coreError = ""
            EmberNative.nativePowerOn(h)
            sfx?.resetPrinter(EmberNative.nativePrinterActivity(h))
            modem?.onMachineStarted(defaultPower = true)
            EmberNative.nativeRunFrame(h)
            refreshTargetFps()
            /* 刷新手柄口数量（必须在模拟线程读核心）。单口机型之后不会再收到 2 号口指令。 */
            refreshPadPorts(h)
            val width = EmberNative.nativeFrameWidth(h)
            val height = EmberNative.nativeFrameHeight(h)
            frameWidth = if (width > 0) width else 256
            frameHeight = if (height > 0) height else 240
            frameBuffer = ByteArray(frameWidth * frameHeight * 4)
        }
    }

    data class SwitchCheck(
        val disks: List<FloppySlot>, val printOutput: Boolean, val recording: Boolean,
        val blocked: Boolean, val resumeAfter: Boolean = false,
    ) {
        val needsConfirmation get() = disks.isNotEmpty() || printOutput || recording
    }

    /**
     * 切换机型前的状态检查。
     *
     * 🔴 2026-12-20：整体跑在模拟线程上（withContext(simDispatcher)），
     * 一旦模拟线程被卡住，这个调用会永远等不到调度 —— 界面表现是
     * 「正在载入」之后既不启动也不报错。改为在本协程直接读状态，
     * 只有真正需要暂停核心那一步才 post 到模拟线程。
     */
    suspend fun prepareMachineSwitch(): SwitchCheck {
        val slots = floppySlots()
        val blocked = modem?.writingDisk == true || slots.any { it.inserted && it.motor }
        val dirty = slots.filter { it.inserted && it.modified }
        val printer = readPrinterState()
        val recording = handle != 0L && (EmberNative.nativeTapeIsRecording(handle) != 0 ||
            (savedTapeRevision != tapeRevision && EmberNative.nativeTapeGetRecording(handle, PROBE) > 0))
        val check = SwitchCheck(dirty, printer?.let { it.hasContent || it.pagesOutput > 0 } == true, recording, blocked)
        return if (!blocked && check.needsConfirmation && isRunning) {
            post {
                EmberNative.nativePause(handle)
                paused = true
            }
            check.copy(resumeAfter = true)
        } else check
    }

    suspend fun diskExport(index: Int): DiskExport? = withContext(simDispatcher) {
        val image = readFloppyImage(index) ?: return@withContext null
        DiskExport(image, floppyGeneration[index], EmberNative.nativeFloppyWrites(handle, index))
    }

    data class DiskExport(val bytes: ByteArray, val generation: Long, val writes: Long)

    fun markDiskExported(index: Int, disk: DiskExport) = post {
        if (floppyGeneration[index] == disk.generation) floppyExportedWrites[index] = disk.writes
    }

    suspend fun printerPagesForSwitch(): List<Triple<Int, Int, ByteArray>> = withContext(simDispatcher) {
        if (readPrinterState()?.hasContent == true) EmberNative.nativePrinterFlushPage(handle)
        readPrinterPages()
    }

    suspend fun recordingForSwitch(): TapeExportData? = withContext(simDispatcher) {
        if (handle != 0L && EmberNative.nativeTapeIsRecording(handle) != 0) EmberNative.nativeTapeStop(handle)
        readTapeRecordingPcm()?.let { TapeExportData(it, tapeRevision) }
    }

    fun resumeAfterMachineSwitch(revision: Long) = post {
        if (machineRevision == revision && handle != 0L) {
            EmberNative.nativeResume(handle)
            paused = false
        }
    }

    private fun resetPeripheralState() {
        /* 切机型 = 全新一台机器，上一台软驱里的盘片必须从核心退掉。
           Web 端 ejectAllForMachineSwitch() 在换机前显式 floppyEject(i)；
           这里的 floppyMeta 只是界面元数据，清掉它不会动核心状态。
           核心的 MachineCatalog::floppyDrive_ 是跨机型共享的同一个实例，
           machine.reset() 只复位机械状态、不 ejectImage，所以不调原生退盘
           的话，下一台机器一查 floppyInserted 还是 1，界面又查不到名字
           （floppyMeta 已清空）就回退显示「未命名盘」。 */
        val h = handle
        if (h != 0L) {
            val count = EmberNative.nativeFloppyDriveCount(h)
            for (index in 0 until count) EmberNative.nativeFloppyEject(h, index)
        }
        floppyMeta.fill(null)
        for (index in floppyGeneration.indices) floppyGeneration[index]++
        floppyExportedWrites.fill(null)
        tapeName = ""
        tapeRevision++
    }

    /**
     * 目标帧率。
     *
     * 早先写死 60fps，但裕兴/学习机多数机型是 **50Hz 场频**：每帧核心自己跑出约
     * 1/50 秒的画面与采样，外部再按 16.67ms 硬推，等于「多塞帧」——画面追不上、
     * 音频按 60fps 产出喂给 50fps 时钟，听起来就是快放/发颤。
     * 所以这里按核心实际场频取间隔，核心没给（返回 0）才回到 60fps。
     */
    @Volatile
    private var targetFps: Double = 60.0

    /**
     * 读取当前机型的手柄口数量并缓存进 [padPortHint]。
     *
     * 只能在模拟线程调用（要访问核心 machine 对象，核心非线程安全）。
     * 值异常（<=0）时保守取 1：宁可少显示一个手柄，也不要发出会抛异常的端口。
     */
    private fun refreshPadPorts(h: Long) {
        val n = runCatching { EmberNative.nativePadPortCount(h) }.getOrDefault(0)
        padPortHint = if (n in 1..2) n else 1
    }

    /** 核心报告的实际场频（Hz）；0 = 未知。 */
    fun refreshTargetFps() {
        val h = handle
        val fps = if (h != 0L) EmberNative.nativeGetFps(h) else 0.0
        val native = if (fps > 1.0 && fps < 200.0) fps else 60.0
        // 强制 60Hz 时忽略核心报告的原生场频（对应 Web 版「强制 60 Hz」按钮）。
        targetFps = if (force60Hz) 60.0 else native
        frameIntervalNanos = (1_000_000_000.0 / targetFps).toLong()
    }

    /**
     * 是否强制 60Hz 跑帧。
     *
     * 为什么要这个开关：PAL 学习机原生场频是 50.007Hz，核心按真实场频推进；
     * 但部分游戏/程序是按 60Hz 写的，用 50Hz 跑会略慢。Web 版提供了这个切换，
     * 原生版对齐过来。⚠️ 强制 60Hz 会让原生 50Hz 的机型**整体加速约 20%**，
     * 这是预期行为，不是 bug。
     */
    @Volatile
    var force60Hz: Boolean = false
        set(value) {
            field = value
            refreshTargetFps()
        }

    @Volatile
    private var frameIntervalNanos: Long = 16_666_667L

    /** 启动跑帧循环（按核心场频推进）。 */
    fun start() {
        post {
            if (running) return@post
            running = true
            handler.post(frameLoop)
        }
    }

    fun stop() {
        post { running = false }
    }

    /**
     * 音频暂停（Activity 熄屏 / 切后台时调用）。
     *
     * 🔴 2026-12-18 修「息屏后再亮屏没声音」：原来完全没有生命周期处理，
     * 系统暂停 AudioTrack 后就再也没人叫醒它 —— 亮屏后画面照跑、声音永久消失，
     * 而且复位也没用（复位只重启核心，不动音频通路）。
     */
    fun pauseAudio() {
        audio?.pause()
    }

    /**
     * 音频恢复（Activity 亮屏 / 回前台时调用）。
     * 底层流若被系统回收会自动重建，见 [AudioPlayer.resume]。
     */
    fun resumeAudio() {
        audio?.resume()
    }

    /** 核心是否已通电（控制面板的「通电/断电」按钮状态用）。 */
    val isPoweredOn: Boolean
        get() = handle != 0L && EmberNative.nativeIsPoweredOn(handle)

    /** 通电：核心开机（与 Web 版电源按钮同义）。 */
    fun powerOn() = post {
        val h = handle
        if (h != 0L) {
            val wasPowered = EmberNative.nativeIsPoweredOn(h)
            EmberNative.nativePowerOn(h)
            if (!wasPowered) modem?.onMachineStarted()
        }
        /* 🔴 2026-12-19 二次修正（先生反馈「关机后似乎被暂停了，再次开机画面不动」）。
         *
         * v29 我在这里写了 `running = false`，那是错的：running 只代表
         * 「机器已载入」，把它置 false 就等于「机器没了」，而再开机时
         * 没有任何地方会把它置回 true —— 于是重新开机画面永远不动。
         *
         * 正确做法：电源开关只管 `paused` 与核心自身。
         * Web 版（useEmulator.ts:735）断电后 status 从 running 退回 ready，
         * 但机器实例仍在、随时可以再开。这里用 paused 表达「停跑」，
         * 机器（running=已载入）保持不变。 */
        paused = false
    }

    /** 断电：核心关机。 */
    fun powerOff() = post {
        handle.takeIf { it != 0L }?.let { EmberNative.nativePowerOff(it) }
        modem?.onMachineStopped()
        /* 断电 = 停跑，但机器仍在（running 不动）。
           核心侧 ember_power_off 自己会把 emu->paused 清掉，这里同步一份。 */
        paused = false
    }

    /** 暂停：帧循环停下，画面停在最后一帧（跟 Web 版 pause 一致）。 */
    fun pause() = post {
        handle.takeIf { it != 0L }?.let { EmberNative.nativePause(it) }
        paused = true
    }

    /** 继续：从暂停处恢复。 */
    fun resume() = post {
        handle.takeIf { it != 0L }?.let { EmberNative.nativeResume(it) }
        paused = false
    }

    /** 复位：相当于按机器上的 Reset 键。 */
    fun reset() = post {
        val h = handle
        if (h != 0L && EmberNative.nativeIsPoweredOn(h)) {
            EmberNative.nativeReset(h)
            modem?.onMachineStarted()
        }
    }

    private val frameLoop = object : Runnable {
        override fun run() {
            if (!running) return
            val started = System.nanoTime()
            val h = handle
            modem?.pump()
            if (h != 0L) {
                // 跑帧直到本次调度真的出画面（核心跑一步就产一帧，正常一步即可）。
                // 加次数上限只为防极端情况下单次调度被卡太久（3 步 ≈ 60ms）。
                var steps = 0
                while (steps < 3) {
                    if (EmberNative.nativeRunFrame(h) == 0L) break
                    steps++
                    if (EmberNative.nativeCopyFramebuffer(h, frameBuffer) > 0) {
                        frameCount++
                        audio?.let { player ->
                            var samples = audioScratch
                            val got = EmberNative.nativeCopyAudioSamples(h, samples)
                            if (got > samples.size) {
                                samples = FloatArray(got)
                                audioScratch = samples
                            }
                            if (got > 0) player.write(samples, got)
                        }
                        // 外设音效按帧采样 —— 与 Web 版 hooks/useEmulator.ts:526 同粒度。
                        // 一次寻道/写入只有几十毫秒，用定时器采样必然错位。
                        tickPeripheralSound()
                        break
                    }
                }
            }
            // 节奏：用 parkNanos 补足剩余时间（Handler postDelayed 有毫秒级抖动，
            // 会把帧率拖到 50 以下）。核心单帧超预算时不等待，直接下一轮把速度追回来。
            val remaining = frameIntervalNanos - (System.nanoTime() - started)
            if (remaining > 0) java.util.concurrent.locks.LockSupport.parkNanos(remaining)
            handler.post(this)
        }
    }

    /**
     * 鼠标事件（帧坐标 256x240）。[kind]：0 移动 1 按下 2 抬起。
     *
     * ⚠️ [dx]/[dy] 不是可选项，必须一起送。核心的 MouseInput 契约里
     * 绝对坐标 x/y 与相对位移 dx/dy 是**并列的两套**：
     *   · 裕兴学习机吃绝对坐标（自己算增量）
     *   · 步步高 / 小霸王吃 dx/dy（MouseMotion::take 只读位移，x/y 完全不看）
     * 只送 x/y 会让后两类机型的指针纹丝不动 —— 2026-12-18 先生报的
     * 「步步高和小霸王鼠标动不了」就是这个原因。
     */
    fun sendMouse(kind: Int, x: Int, y: Int, dx: Int = 0, dy: Int = 0, buttons: Int = 0) {
        post {
            val h = handle
            if (h != 0L) EmberNative.nativeSendMouse(h, kind, x, y, dx, dy, buttons, 0)
        }
    }

    fun sendKey(code: String, down: Boolean) {
        post {
            val h = handle
            if (h != 0L) EmberNative.nativeSendKey(h, code, down)
        }
    }

    /* ------------------------------------------------------------ 金手指 */

    /** 添加 Game Genie 金手指码；返回 true 表示成功。 */
    fun addGameGenieCheat(code: String): Boolean {
        val h = handle
        if (h == 0L) return false
        return call { EmberNative.nativeCheatAddGameGenie(h, code) == 0 }
    }

    /** 清空本机型的金手指。 */
    fun clearCheats() {
        post {
            val h = handle
            if (h != 0L) EmberNative.nativeCheatClear(h)
        }
    }

    /** 当前金手指数。 */
    fun cheatCount(): Int {
        val h = handle
        if (h == 0L) return 0
        return call { EmberNative.nativeCheatCount(h) }
    }

    /* ------------------------------------------------------------ 扩展槽 */

    /**
     * 当前机型是否有扩展槽。
     *
     * 🔴 2026-12-20 修复「安卓模拟线程永久死锁，所有机型都启动不了」。
     *
     * 原来这里用 call{}：call{} 把任务 post 到模拟线程并 latch.await() 等它完成。
     * 而 SlotPanel.refresh() 本身就是 controller.post { ... } 到模拟线程执行的，
     * 在模拟线程内部再调 call{} 等于「模拟线程等自己完成」→ 永久死锁。
     *
     * 死锁一旦发生，模拟线程上所有任务全部饿死（载入机型、帧循环、探针），
     * 表现就是「点机型一直显示正在载入，既不启动也不报错」。
     * 只要打开过「扩展槽」面板就会触发。
     *
     * 修法：这两个是纯查询接口，直接读原生即可，不必绕线程。
     */
    fun hasSlots(): Boolean {
        val h = handle
        if (h == 0L) return false
        return EmberNative.nativeHasSlots(h) != 0
    }

    /** 当前机型的扩展槽清单（JSON 文本）。 */
    fun listSlotsJson(): String {
        val h = handle
        if (h == 0L) return "[]"
        return EmberNative.nativeListSlots(h)
    }

    /** 往槽里插一张内置卡。 */
    fun insertCard(slot: Int, card: String): Boolean {
        val h = handle
        if (h == 0L) return false
        return call { EmberNative.nativeInsertCard(h, slot, card) == 0 }
    }

    /** 往槽里插一张卡目录里的 ROM 卡。 */
    fun insertCardFile(slot: Int, file: String): Boolean {
        val h = handle
        if (h == 0L) return false
        return call { EmberNative.nativeInsertCardFile(h, slot, file) == 0 }
    }

    /** 拔掉槽里的卡。 */
    fun removeCard(slot: Int): Boolean {
        val h = handle
        if (h == 0L) return false
        return call { EmberNative.nativeRemoveCard(h, slot) == 0 }
    }

    /** 卡目录里的 .rom 文件名列表（JSON 文本）。 */
    fun listCardRomsJson(): String {
        val h = handle
        if (h == 0L) return "[]"
        return call { EmberNative.nativeListCardRoms(h) }
    }

    /** 把 .rom 卡文件加入卡目录。 */
    fun importCardRom(fileName: String, data: ByteArray): Boolean {
        val h = handle
        if (h == 0L) return false
        return call { EmberNative.nativeImportCardRom(h, fileName, data) == 0 }
    }

    /* ------------------------------------------------------------ 外设状态快照（界面线程轮询） */

    /** 软驱槽位状态。 */
    data class FloppySlot(
        val index: Int,
        val inserted: Boolean,
        val modified: Boolean,
        val motor: Boolean,
        val writeProtected: Boolean,
        val name: String,
        val source: String,   // blank / builtin / file
    )

    /** 软驱盘片的名字与来源由界面层登记（核心只认镜像数据）。 */
    private val floppyMeta = arrayOfNulls<Pair<String, String>>(8)
    private val floppyGeneration = LongArray(floppyMeta.size)
    private val floppyExportedWrites = arrayOfNulls<Long>(floppyMeta.size)

    fun registerFloppyMeta(index: Int, name: String, source: String) {
        if (index in floppyMeta.indices) {
            floppyMeta[index] = name to source
            floppyGeneration[index]++
            floppyExportedWrites[index] = null
        }
    }

    fun floppySlots(): List<FloppySlot> {
        val h = handle
        if (h == 0L) return emptyList()
        val count = EmberNative.nativeFloppyDriveCount(h)
        return (0 until count).map { index ->
            val inserted = EmberNative.nativeFloppyInserted(h, index) != 0
            val meta = floppyMeta[index]
            FloppySlot(
                index = index,
                inserted = inserted,
                modified = EmberNative.nativeFloppyModified(h, index) != 0 &&
                    floppyExportedWrites[index] != EmberNative.nativeFloppyWrites(h, index),
                motor = EmberNative.nativeFloppyMotorRunning(h, index) != 0,
                writeProtected = EmberNative.nativeFloppyWriteProtected(h, index) != 0,
                name = if (inserted) (meta?.first ?: "未命名盘") else "",
                source = if (inserted) (meta?.second ?: "file") else "",
            )
        }
    }

    /** 插入镜像到软驱槽位（来源标记 blank/builtin/file）。 */
    fun insertFloppy(index: Int, image: ByteArray, name: String, source: String, writeProtected: Boolean) {
        post {
            val h = handle
            if (h == 0L) return@post
            val code = EmberNative.nativeFloppyInsert(h, index, image, writeProtected, name)
            if (code == 0) {
                registerFloppyMeta(index, name, source)
                sfx?.insert()   // 「咔哒」插盘声
            } else lastError = "插入失败：$name"
        }
    }

    fun ejectFloppy(index: Int) {
        post {
            val h = handle
            if (h != 0L) EmberNative.nativeFloppyEject(h, index)
            registerFloppyMeta(index, "", "")
            sfx?.eject()   // 弹盘声（顺带停掉马达音，Web 版同样是 eject 时 fade motor）
        }
    }

    fun setFloppyWriteProtected(index: Int, on: Boolean) {
        post {
            val h = handle
            if (h != 0L) EmberNative.nativeFloppySetWriteProtected(h, index, on)
        }
    }

    /** 打印机状态。 */
    data class PrinterState(
        val model: Int, val paper: Int, val pagesOutput: Long, val hasContent: Boolean,
        val saved: Boolean, val headOffset: Int, val pageRevision: Long,
    )

    suspend fun printerState(): PrinterState? = withContext(simDispatcher) { readPrinterState() }

    private fun readPrinterState(): PrinterState? {
        val h = handle
        if (h == 0L || EmberNative.nativeHasPrinter(h) == 0) return null
        return PrinterState(
            model = EmberNative.nativePrinterGetModel(h),
            paper = EmberNative.nativePrinterGetPaper(h),
            pagesOutput = EmberNative.nativePrinterPagesOutput(h),
            hasContent = EmberNative.nativePrinterPageHasContent(h) != 0,
            saved = EmberNative.nativePrinterPageSaved(h) != 0,
            headOffset = EmberNative.nativePrinterHeadOffset(h),
            pageRevision = EmberNative.nativePrinterPageRevision(h),
        )
    }

    fun setPrinterModel(model: Int) = post {
        val h = handle
        if (h != 0L) EmberNative.nativePrinterSetModel(h, model)
    }

    suspend fun printerPage(index: Int): Triple<Int, Int, ByteArray>? = withContext(simDispatcher) {
        readPrinterPage(handle, index)
    }

    /** Snapshot the packed pages together before opening the system save dialog. */
    suspend fun printerPages(): List<Triple<Int, Int, ByteArray>> = withContext(simDispatcher) {
        readPrinterPages()
    }

    private fun readPrinterPages(): List<Triple<Int, Int, ByteArray>> {
        val h = handle
        if (h == 0L) return emptyList()
        val count = EmberNative.nativePrinterPagesOutput(h).toInt()
        return List(count) { index -> checkNotNull(readPrinterPage(h, index)) }
    }

    private fun readPrinterPage(h: Long, index: Int): Triple<Int, Int, ByteArray>? {
        if (h == 0L) return null
        val probe = EmberNative.nativePrinterGetPage(h, index, ByteArray(0)) ?: return null
        val (width, height, size) = probe
        if (width <= 0 || height <= 0 || size <= 0) return null
        val bytes = ByteArray(size)
        val meta = EmberNative.nativePrinterGetPage(h, index, bytes) ?: return null
        if (!meta.contentEquals(probe)) return null
        return Triple(width, height, bytes)
    }

    /** 纸张：0 = 窄行 80 列，1 = 宽行 136 列（仅 24 针可用，Web 版同）。 */
    fun setPrinterPaper(paper: Int) = post {
        val h = handle
        if (h != 0L) EmberNative.nativePrinterSetPaper(h, paper)
    }

    /**
     * 外设音效的统一驱动。
     *
     * 🔴 2026-12-18 修正「软驱音效不同步」：
     * 原来由界面 250ms 轮询调用，颗粒太粗 —— 一次寻道/写入只有几十毫秒，
     * 250ms 采样经常整个错过，听起来就是「声音跟动作对不上」。
     * Web 版（hooks/useEmulator.ts:526）是**每帧**调 `mechanical.drive(...)`，
     * 现在改成在跑帧循环里每帧调用，粒度一致。
     *
     * 另外写入计数以前用 modified 标志近似（只在「有未保存修改」时置位、
     * 保存后清零），根本反映不了写入的**时刻**；现在改读核心真实的
     * `ember_floppy_writes` 单调计数，与 Web 版同一个接口。
     */
    fun tickPeripheralSound() {
        val s = sfx ?: return
        val h = handle
        if (h == 0L) return
        // 软驱：马达转动 / 新写入 / 刚启动 —— 每台驱动器分别判断。
        val driveCount = EmberNative.nativeFloppyDriveCount(h)
        for (index in 0 until driveCount) {
            val motor = EmberNative.nativeFloppyMotorRunning(h, index) != 0
            val writes = EmberNative.nativeFloppyWrites(h, index)
            s.drive(index, motor, writes)
        }
        // 打印机：打印头活动位图变化即触发敲击/走纸声。
        val model = EmberNative.nativePrinterGetModel(h)
        /* 开机/复位时核心可能重置或推进 activity，但此时当前页没有内容。
           Web 版也只在真正打印/退纸路径播放声音，不能把启动变化当打印头动作。 */
        if (model != 0 && EmberNative.nativePrinterPageHasContent(h) != 0) {
            val activity = EmberNative.nativePrinterActivity(h)
            s.printer(activity, model)
        }
    }
    fun flushPrinterPage() = post {
        val h = handle
        if (h != 0L) {
            /* Web 版在退纸前按 printerPageHasContent() 播放 paper 声。必须在
               native flush 前读取，否则 flush 会把当前页内容状态清掉。 */
            if (EmberNative.nativePrinterPageHasContent(h) != 0) sfx?.paper()
            EmberNative.nativePrinterFlushPage(h)
        }
    }

    /** 查「有没有录到音频」用的 1 元素探针，避免整段拷贝 PCM。 */
    private val PROBE = ShortArray(1)

    /** 磁带机状态。
     *
     * saved 照 Web 版 useEmulator.ts:289：
     *   const saved = !recording && instance.tapeGetRecording() !== 0;
     * 即「不在录音 且 录到过音频」→ 界面显示「重新导出 MP3」。
     */
    data class TapeState(
        val loaded: Boolean, val playing: Boolean, val recording: Boolean,
        val position: Int, val duration: Int, val saved: Boolean,
    )

    // The core advances playback while reading mode and position. Serialize those
    // reads with frame execution and tape commands on the simulation thread.
    suspend fun tapeState(): TapeState? = withContext(simDispatcher) { readTapeState() }

    private fun readTapeState(): TapeState? {
        val h = handle
        if (h == 0L || EmberNative.nativeHasTape(h) == 0) return null
        /* 先确认当前机型确实挂了磁带设备，再调用其余 nativeTape* 接口。
           Tape 标签是通用标签，旧代码只判断 handle，切到不带磁带机的机型
           时会让 JNI 直接访问空 tape 指针，native 崩溃无法由 runCatching 捕获。 */
        val recording = EmberNative.nativeTapeIsRecording(h) != 0
        /* Web: const saved = !recording && instance.tapeGetRecording() !== 0;
           这里用 1 元素 PROBE 探针问核心有没有录到过音频（不整段拷贝 PCM），
           不直接调 nativeTapeGetRecording(h, 大数组)，避免首帧轮询拷贝整段录音。
           注意 Web 导出后录音仍在核心，saved 仍为 true → 仍显示「重新导出 MP3」，
           所以这里不引入导出过的排除条件（与 Web 一致）。 */
        val hasRecording = !recording && h != 0L && EmberNative.nativeTapeGetRecording(h, PROBE) > 0
        return TapeState(
            loaded = EmberNative.nativeTapeIsLoaded(h) != 0,
            playing = EmberNative.nativeTapeIsPlaying(h) != 0,
            recording = recording,
            position = EmberNative.nativeTapePosition(h),
            duration = EmberNative.nativeTapeDuration(h),
            saved = hasRecording,
        )
    }

    /** 取出录音 PCM（int16 单声道）。没有录音返回 null。
     *
     * JNI 侧 nativeTapeGetRecording 是「拷进 out 数组，返回实际拷贝的采样数」，
     * 所以要先问一次采样总数才能开数组。核心的 ember_tape_get_recording
     * 每次调用都会返回完整录音，因此用「先传大数组，若被截断再按返回值重来」两步走。
     */
    private var tapeRevision = 0L
    private var savedTapeRevision = -1L

    data class TapeExportData(val pcm: ShortArray, val revision: Long)

    /** 核心是否保存着一份已结束的录音（Web: tapeGetRecording() !== 0）。
     *  用于导出前先判断，避免没录音还弹出选保存位置。 */
    suspend fun hasTapeRecording(): Boolean = withContext(simDispatcher) {
        val h = handle
        h != 0L && EmberNative.nativeTapeIsRecording(h) == 0 &&
            EmberNative.nativeTapeGetRecording(h, PROBE) > 0
    }

    suspend fun tapeRecordingExport(): TapeExportData? = withContext(simDispatcher) {
        readTapeRecordingPcm()?.let { TapeExportData(it, tapeRevision) }
    }

    fun markTapeExported(recording: TapeExportData) = post {
        if (recording.revision == tapeRevision) savedTapeRevision = recording.revision
    }

    private fun readTapeRecordingPcm(): ShortArray? {
        val h = handle
        if (h == 0L) return null
        if (EmberNative.nativeTapeIsRecording(h) != 0) return null
        /* 32kHz 采样，先按 10 分钟预算开数组；不够再按实际返回值扩容一次。 */
        val rate = EmberNative.nativeTapeRecordingRate().coerceAtLeast(1)
        var capacity = rate * 60 * 10
        var out = ShortArray(capacity)
        var got = EmberNative.nativeTapeGetRecording(h, out)
        if (got <= 0) return null
        if (got >= capacity) {
            /* 被截断了：真实长度 ≥ capacity，翻倍重取。最多翻 4 次（防止异常数据撑爆内存）。 */
            repeat(4) {
                capacity *= 2
                out = ShortArray(capacity)
                got = EmberNative.nativeTapeGetRecording(h, out)
                if (got > 0 && got < capacity) {
                    return out.copyOf(got)
                }
                if (got <= 0) return null
            }
        }
        return out.copyOf(got)
    }

    /** 录音采样率（Web: tapeRecordingSampleRate()）。 */
    fun tapeRecordingRate(): Int = EmberNative.nativeTapeRecordingRate()

    /** Web tapePlay: result===0 才响音效；失败给错误文案。返回 null 表示成功。 */
    suspend fun tapePlay(): String? = withContext(simDispatcher) {
        val h = handle
        if (h == 0L) return@withContext "无法播放磁带"
        val result = EmberNative.nativeTapePlay(h)
        if (result == 0) {
            sfx?.tape("play")      // 磁带走带声
            null
        } else {
            cleanCoreMessage(runCatching { EmberNative.nativeGetError(h) }.getOrNull().orEmpty())
                .ifBlank { "无法播放磁带" }
        }
    }

    /** Web tapeStop: result===0 才响音效；失败给错误文案。返回 null 表示成功。 */
    suspend fun tapeStop(): String? = withContext(simDispatcher) {
        val h = handle
        if (h == 0L) return@withContext "无法停止磁带机"
        val result = EmberNative.nativeTapeStop(h)
        if (result == 0) {
            sfx?.tape("stop")      // 「啪」按键声
            null
        } else {
            cleanCoreMessage(runCatching { EmberNative.nativeGetError(h) }.getOrNull().orEmpty())
                .ifBlank { "无法停止磁带机" }
        }
    }

    /** 停止磁带并在模拟线程里等它真正停完（停止并导出用：必须先停完再读录音）。
     *  返回 nativeTapeStop 的结果（Web: tapeStop() 的 result；0=成功才继续导出）。 */
    /** 停止磁带并返回 (nativeTapeStop 结果, 停止前是否在录音)。
     *  recording 与 stop 在模拟线程里原子取，对齐 Web: const recording = tapeIsRecording(); const result = tapeStop(); */
    suspend fun tapeStopAndWait(): Pair<Int, Boolean> = withContext(simDispatcher) {
        val h = handle
        if (h == 0L) return@withContext Pair(-1, false)
        val recording = EmberNative.nativeTapeIsRecording(h) != 0
        val result = EmberNative.nativeTapeStop(h)
        if (result == 0) sfx?.tape("stop")
        Pair(result, recording)
    }

    /** Web tapeStop 的错误文案（停止失败时用；成功返回 null）。 */
    suspend fun tapeStopError(): String? = withContext(simDispatcher) {
        val h = handle
        cleanCoreMessage(runCatching { EmberNative.nativeGetError(h) }.getOrNull().orEmpty())
            .ifBlank { "无法停止磁带机" }
    }

    /** Web tapeRecord: result===0 才响音效；失败给错误文案。返回 null 表示成功。 */
    suspend fun tapeRecord(): String? = withContext(simDispatcher) {
        val h = handle
        if (h == 0L) return@withContext "无法开始磁带录音"
        val result = EmberNative.nativeTapeRecord(h)
        if (result == 0) {
            tapeRevision++
            sfx?.tape("record")
            null
        } else {
            cleanCoreMessage(runCatching { EmberNative.nativeGetError(h) }.getOrNull().orEmpty())
                .ifBlank { "无法开始磁带录音" }
        }
    }

    /** 当前磁带文件名（界面显示用）。 */
    @Volatile
    var tapeName: String = ""
        private set

    /** 装入已解码的 96 kHz 单声道 PCM，返回失败原因。 */
    suspend fun tapeLoad(pcm: ByteArray, name: String, revision: Long): String? =
        suspendCancellableCoroutine { result ->
            val queued = handler.post {
                if (!result.isActive) return@post
                val h = handle
                val error = when {
                    revision != machineRevision -> "机型已切换，请重新载入磁带"
                    h == 0L || EmberNative.nativeHasTape(h) == 0 -> "当前机型不支持磁带"
                    EmberNative.nativeTapeIsRecording(h) != 0 -> "请先停止录音"
                    EmberNative.nativeTapeLoad(h, pcm) != 0 ->
                        /* Web: throw new Error(instance.getError() || '无法载入磁带') */
                        cleanCoreMessage(
                            runCatching { EmberNative.nativeGetError(h) }.getOrNull().orEmpty(),
                        ).ifBlank { "无法载入磁带" }
                    else -> {
                        tapeName = name
                        /* Web tapeLoad 不响音效（insert 是软驱插盘声，不能用在磁带载入）。 */
                        null
                    }
                }
                result.resume(error)
            }
            if (!queued) result.resume("模拟器已关闭")
        }

    /** Web tapeRewind: 无返回值，总是响倒带声。 */
    suspend fun tapeRewind() = withContext(simDispatcher) {
        val h = handle
        if (h != 0L) {
            EmberNative.nativeTapeRewind(h)
            sfx?.tape("rewind")    // 快速倒带声
        }
    }

    /* ------------------------------------------------------------ 存档（内存，与 Web 版一致） */

    @Volatile
    private var savedState: ByteArray? = null

    /** 存档：把主机与卡带的完整状态存进内存。 */
    fun saveState(): Boolean = call {
        val h = handle
        if (h == 0L) return@call false
        val state = EmberNative.nativeSaveState(h)
        if (state == null || state.isEmpty()) {
            /* 🔴 2026-12-19 先生报红灯显示「请先关闭modem再存档」——
             * 这条**不是程序故障，是核心的合理限制**：
             * yuxing.cpp:282 `if (modemPort_.enabled()) throw CoreError(
             *   ERROR_STATE_UNSUPPORTED, "请先关闭 Modem 再存档")`。
             * 原因：裕兴存档要序列化二十多个硬件部件，但 modem 连接是外部会话、
             * 不可逆，存进去读回来必然不一致，所以核心宁可拒绝也不产残缺存档。
             *
             * 而安卓 loadMachine 末尾会自动 modem?.autoPower()（为接通拨号），
             * 所以裕兴机型**一载入 ROM modem 就是开的** → 存档必然撞上这条。
             *
             * 之前我把这句写进 lastError → 顶栏红灯常亮，看起来像「内核错误」。
             * Web 版对同类限制用的是 showNotice(..., 'warn') 警告级（App.tsx:765），
             * 不是 error。这里照此对齐：**只作为这次操作的返回原因**，
             * 不进 lastError、不点红灯。由调用方以警告样式显示。
             */
            lastSaveError = cleanCoreMessage(runCatching { EmberNative.nativeGetError(h) }.getOrNull().orEmpty())
            return@call false
        }
        savedState = state
        true
    }

    /** 读档：恢复上次存档（主机与卡带必须与存档时是同一种）。 */
    fun loadState(): Boolean = call {
        val h = handle
        val state = savedState
        if (h == 0L || state == null) return@call false
        if (EmberNative.nativeLoadState(h, state)) {
            true
        } else {
            /* 失败原因同 saveState：取核心原文，供 toast 直接显示（不点红灯）。 */
            lastSaveError = cleanCoreMessage(runCatching { EmberNative.nativeGetError(h) }.getOrNull().orEmpty())
            false
        }
    }

    /** 是否有可读的存档。 */
    fun hasSavedState(): Boolean = savedState != null

    /** 新建一张空白 1.44MB 软盘并插入指定槽位。 */
    fun insertBlankFloppy(index: Int, name: String = "空白盘") {
        post {
            val h = handle
            if (h == 0L) return@post
            val image = ByteArray(1474560)
            val code = EmberNative.nativeFloppyInsert(h, index, image, false, name)
            if (code == 0) {
                registerFloppyMeta(index, name, "blank")
                sfx?.insert()
            } else lastError = "新建空白盘失败"
        }
    }

    /** 读回软驱里的镜像（写盘校验用）；没有盘片返回 null。 */
    fun readFloppyImage(index: Int): ByteArray? {
        val h = handle
        if (h == 0L) return null
        val buffer = ByteArray(1474560)
        val size = EmberNative.nativeFloppyGetImage(h, index, buffer)
        return when {
            size <= 0 -> null
            size == buffer.size -> buffer
            else -> buffer.copyOf(size)
        }
    }

    fun shutdown() {
        post {
            running = false
            val h = handle
            audio?.stop()
            audio?.release()
            audio = null
            if (h != 0L) {
                EmberNative.nativePowerOff(h)
                EmberNative.nativeDestroy(h)
            }
            handle = 0L
        }
        thread.quitSafely()
    }
}
