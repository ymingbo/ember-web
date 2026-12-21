package com.ymingbo.ember

import android.graphics.Bitmap
import android.os.Bundle
import android.os.SystemClock
import android.view.KeyEvent
import androidx.activity.ComponentActivity
import androidx.activity.compose.setContent
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.border
import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.awaitFirstDown
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.aspectRatio
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.offset
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.text.BasicTextField
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.TextButton
import androidx.compose.material3.Button
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableLongStateOf
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.focus.FocusRequester
import androidx.compose.ui.focus.focusRequester
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.SolidColor
import androidx.compose.ui.graphics.StrokeCap
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.ui.draw.alpha
import androidx.compose.ui.draw.clip
import androidx.compose.ui.focus.onFocusChanged
import androidx.compose.ui.input.key.KeyEventType
import androidx.compose.ui.input.key.onPreviewKeyEvent
import androidx.compose.ui.input.key.type
import androidx.compose.ui.input.pointer.PointerEventPass
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.layout.onGloballyPositioned
import androidx.compose.ui.layout.Layout
import androidx.compose.ui.draw.clipToBounds
import androidx.compose.ui.unit.Constraints
import android.content.res.Configuration
import kotlin.math.roundToInt
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.viewinterop.AndroidView
import androidx.compose.ui.platform.LocalConfiguration
import androidx.compose.ui.platform.LocalSoftwareKeyboardController
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.unit.IntSize
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.em
import androidx.compose.ui.unit.sp
import android.graphics.Rect
import androidx.compose.runtime.key
import androidx.compose.runtime.rememberCoroutineScope
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.draw.drawWithCache

/**
 * App 版本号（关于弹窗显示用）。
 *
 * 🔴 必须与 `app/build.gradle` 的 `versionName` 保持一致 —— 这里没引 BuildConfig
 * （项目没开 buildFeatures.buildConfig），所以手工同步。改版本号时两处一起改。
 */
const val APP_VERSION = "1.5.0"

/**
 * 3D 电视机网格（含底部控制面板）的宽高比。
 *
 * 与 Web 版 EmulatorCanvas.tsx:212 的 `TV_ASPECT = 2.0722 / 1.8434` 同值：
 * 网格实测宽 2.0722（X ±1.0361）、高 1.8434（Y +0.8294 ~ -1.014，含面板到 -1.014）。
 * 3D 容器的 aspectRatio 与 TvRenderer 里的投影都必须是这个值，否则电视会被拉伸或留大边。
 */
private const val TV_GRID_ASPECT = 2.0722f / 1.8434f

/**
 * 阶段 1-3：开机画面 + 触控鼠标 + 键盘输入 + 音频。
 *
 * - 画面：模拟线程 60fps 跑帧，界面把帧缓冲转成 Bitmap 显示（等比放大）。
 * - 触控：按下/移动/抬起映射到 256x240 帧坐标的鼠标事件（裕兴鼠标是绝对坐标）。
 * - 键盘：隐藏输入框接收软键盘与物理键盘事件，映射成核心认识的按键码。
 * - 音频：模拟线程每帧取采样写入 AudioTrack。
 */
class MainActivity : ComponentActivity() {

    private lateinit var controller: EmulatorController

    /**
     * 键盘输入框当前是否持有焦点。
     *
     * 为 true 时 dispatchKeyEvent 必须把按键**全部放行**给输入法——
     * 输入法要先拿到按键才能组合出文字（这是它存在的意义）。
     * Activity 层抢先吞掉按键，输入法就永远无法上屏，这是之前键盘无效的真因之一。
     */
    @Volatile
    private var keyboardInputFocused = false

    /** 由界面里的隐藏输入框回调，同步焦点状态。 */
    fun setKeyboardInputFocused(focused: Boolean) {
        keyboardInputFocused = focused
    }

    /**
     * 全屏开关：隐藏/恢复状态栏与导航栏。
     *
     * 用旧的 setSystemUiVisibility（API 16 起一直有效）而不是 WindowInsetsControllerCompat，
     * 是为了不额外依赖 androidx.core 的版本，且 IMMERSIVE_STICKY 在各代系统上行为稳定。
     * 退出全屏直接置 SYSTEM_UI_FLAG_VISIBLE 恢复默认；不碰 requestedOrientation，
     * 自动旋转（fullSensor）保持原样。
     */
    fun setImmersiveFullscreen(enabled: Boolean) {
        val decor = window.decorView
        decor.systemUiVisibility = if (enabled) (
            android.view.View.SYSTEM_UI_FLAG_LAYOUT_STABLE
            or android.view.View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION
            or android.view.View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN
            or android.view.View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
            or android.view.View.SYSTEM_UI_FLAG_FULLSCREEN
            or android.view.View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY
        ) else android.view.View.SYSTEM_UI_FLAG_VISIBLE
    }

    /**
     * 键盘事件在这里统一拦截（等价 Web 版的 window keydown 监听）。
     *
     * Compose 的 onPreviewKeyEvent 只在焦点链上有焦点时触发，隐藏输入框未必拿得到
     * 焦点，键盘会完全失效——所以用 Activity 的 dispatchKeyEvent 兜住所有按键。
     */
    override fun dispatchKeyEvent(event: android.view.KeyEvent): Boolean {
        val emu = controller
        if (emu.handle != 0L) {
            // 🔴 2026-12-18 关键修正：**键盘打开时必须把按键全部放行给输入法**。
            //
            // 之前这里无条件把能映射的按键吞掉（return true），Activity 层先于输入法
            // 拿到事件，输入法永远收不到按键 → 拼不出字 → onValueChange 永远不触发。
            // 这正是「键盘始终无效」的第二个真因：不是没接住，是根本没让输入法开始工作。
            //
            // 现在的分工：
            //   · 键盘打开（输入框获得焦点）：一律 super，交给输入法组合出文字，
            //     再由 BasicTextField 的 onValueChange 逐字符转发给核心。
            //   · 键盘关闭：活动窗口里没有输入框在处理输入，这里直接映射发送——
            //     支持蓝牙键盘 / 车机按键，也不受输入法影响。
            if (keyboardInputFocused) return super.dispatchKeyEvent(event)

            val code = codeOf(event.keyCode)
            if (code != null) {
                // 功能键（Esc/Tab/Ctrl/Alt 等）按下即松开：系统输入法不派发这些键，
                // 必须自己补「按下 + 松开」这一对（与 Web 版 tapFuncKey 同）。
                val isFunction = code in setOf(
                    "Escape", "Tab", "ControlLeft", "ControlRight", "AltLeft", "AltRight",
                    "Backspace", "Enter",
                )
                when (event.action) {
                    android.view.KeyEvent.ACTION_DOWN -> {
                        emu.sendKey(code, true)
                        if (isFunction) {
                            emu.simHandler.postDelayed({ emu.sendKey(code, false) }, 120)
                        }
                    }
                    android.view.KeyEvent.ACTION_UP -> {
                        if (!isFunction) emu.sendKey(code, false)
                    }
                }
                return true
            }
        }
        return super.dispatchKeyEvent(event)
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        controller = EmulatorController(this)
        Diag.init(this)
        /* 把日志路径交给原生层：C++ 崩溃由原生信号处理器直接写这个文件，
           Java 层的 handler 抓不到 SIGSEGV。两者写同一个文件，方便一次看全。 */
        runCatching {
            EmberNative.nativeSetCrashLog(java.io.File(filesDir, "ember-diag.log").absolutePath)
        }
        /* 🔴 2026-12-19 装崩溃捕获。
         *
         * 起因：先生报「步步高调用游戏软件、游戏中断开手柄会闪退」。
         * 之前全工程**没有** setDefaultUncaughtExceptionHandler，
         * 闪退之后什么都留不下，Diag 里的日志又走异步队列、
         * 进程被系统杀掉时来不及刷盘 —— 只能靠猜原因，这不符合「数据严谨」。
         *
         * 这里接管两层：
         *   ① Java/Kotlin 未捕获异常 → 同步保存堆栈
         *   ② Native（C++）崩溃 → JNI 的 ember_jni.cpp 里用 __android_log + 文件双写，
         *      这里顺带把线程名和机型/端口等上下文一起记下来
         *
         * 记完**必须交回系统默认处理器**：不交回会把 ANR 机制一起吞掉，
         * 系统会认为应用一直没死、后续行为不可预期。所以末尾原样转发。
         */
        val prevHandler = Thread.getDefaultUncaughtExceptionHandler()
        Thread.setDefaultUncaughtExceptionHandler { thread, err ->
            runCatching {
                val sw = java.io.StringWriter()
                err.printStackTrace(java.io.PrintWriter(sw))
                Diag.crash(
                    "java",
                    "thread=${thread.name} rom=${runCatching { controller.currentRomName }.getOrDefault("?")}\n${sw}",
                )
            }
            prevHandler?.uncaughtException(thread, err)
        }
        // 外设机械音效（软驱/打印机/磁带/马达）：素材与 Web 版同一份 mechanical.wav。
        // 挂在控制器上，这样面板关着时软驱转动、打印机打印照样有声音。
        controller.sfx = PeripheralSound.get(this)
        // 🔴 2026-12-18 先生要求：**启动默认不开机，选机型后才自动开机**。
        // 原来这里直接 loadMachine 把裕兴 V9.2 连同系统盘一起上电，
        // 于是开机就进学习机桌面，想玩卡带还得先换机型 —— 而且启动瞬间
        // 同时做「载 ROM + 上电 + 跑首帧 + 建音频」四件事，声音起播明显滞后。
        // 现在交给 MachinePicker：选中机型 → entry.loadInto() 内部完成
        // 载 ROM + nativePowerOn + 首帧，音频随之上电后创建。
        controller.start()
        // 串口桥（阶段 5）：状态文字由界面轮询 modem.statusText，不走跨线程回调。
        controller.initModem { _, _ -> }
        // 触控与外设面板都会抢焦点：焦点一旦被按钮拿走，键盘事件就送不进核心。
        // 这里让窗口默认不可聚焦（按钮用 focusable=false 保持不抢焦点）。
        //
        // 🔴 2026-12-19 先生要求：「呼出手机键盘会把画面往上顶、遮住顶栏，
        // 应该保持画面不动，呼出的键盘直接覆盖就可以了」。
        //
        // 原来写的是 SOFT_INPUT_ADJUST_RESIZE（这也是不指定时的默认值）：
        // 输入法一弹出，系统把窗口可用高度**收缩掉键盘那一段**，
        // Compose 拿到的 constraints 变矮，整条 Column（顶栏/画面/功能键栏/面板）
        // 一起被压 —— 顶栏被推出可见区，画面也被挤扁，
        // 模拟画面的比例和面板的按键位置全跟着跳一下。
        // 宽屏手机上尤其明显，因为键盘只占一部分宽度、却要整窗让位。
        //
        // 改成 SOFT_INPUT_ADJUST_NOTHING：
        //   · 窗口高度**完全不变**，顶栏、画面、面板原地不动
        //   · 输入法以 Overlay 方式画在最上层，直接盖住它下面那块
        //   · 模拟器画面本来就是 SurfaceView 独占输出 + Compose 面板叠加，
        //     根本不需要「看见输入框」—— 输入框是 1dp 全透明的，
        //     键盘盖住画面完全不影响使用
        //
        // 为什么不用 ADJUST_PAN：它会把整个窗口往上平移来给出键盘位置，
        // 顶栏同样会跑出屏幕，只是方向不同 —— 先生要的是「不动」。
        window.setSoftInputMode(android.view.WindowManager.LayoutParams.SOFT_INPUT_ADJUST_NOTHING)
        setContent {
            MaterialTheme {
                EmulatorScreen(
                    controller = controller,
                    onInputFocusChanged = { focused -> setKeyboardInputFocused(focused) },
                )
            }
        }
    }

    override fun onDestroy() {
        super.onDestroy()
        controller.shutdown()
    }

    /**
     * 熄屏 / 切后台：暂停音频输出。
     *
     * 🔴 2026-12-18 修「息屏后再亮屏没声音」。
     * 原来 Activity 里只有 onDestroy，完全没有生命周期处理 ——
     * 系统暂停 AudioTrack 之后没有任何地方叫醒它，亮屏后画面照常跑但声音永久消失，
     * 复位也救不回来（复位只重启核心，不重建音频通路）。
     * 现在成对处理：onPause 暂停、onResume 恢复（必要时重建底层流）。
     */
    override fun onPause() {
        super.onPause()
        controller.pauseAudio()
    }

    override fun onResume() {
        super.onResume()
        controller.resumeAudio()
    }
}

/** Android 按键码 → 核心认识的按键码（浏览器 e.code 风格，与 Web 版一致）。 */
private fun codeOf(keyCode: Int): String? = when (keyCode) {
    in KeyEvent.KEYCODE_A..KeyEvent.KEYCODE_Z -> "Key${'A' + (keyCode - KeyEvent.KEYCODE_A)}"
    in KeyEvent.KEYCODE_0..KeyEvent.KEYCODE_9 -> "Digit${keyCode - KeyEvent.KEYCODE_0}"
    KeyEvent.KEYCODE_ENTER, KeyEvent.KEYCODE_NUMPAD_ENTER -> "Enter"
    KeyEvent.KEYCODE_DEL -> "Backspace"
    KeyEvent.KEYCODE_SPACE -> "Space"
    KeyEvent.KEYCODE_DPAD_UP -> "ArrowUp"
    KeyEvent.KEYCODE_DPAD_DOWN -> "ArrowDown"
    KeyEvent.KEYCODE_DPAD_LEFT -> "ArrowLeft"
    KeyEvent.KEYCODE_DPAD_RIGHT -> "ArrowRight"
    KeyEvent.KEYCODE_ESCAPE -> "Escape"
    KeyEvent.KEYCODE_TAB -> "Tab"
    KeyEvent.KEYCODE_PAGE_UP -> "PageUp"
    KeyEvent.KEYCODE_PAGE_DOWN -> "PageDown"
    KeyEvent.KEYCODE_SHIFT_LEFT -> "ShiftLeft"
    KeyEvent.KEYCODE_SHIFT_RIGHT -> "ShiftRight"
    KeyEvent.KEYCODE_CTRL_LEFT -> "ControlLeft"
    KeyEvent.KEYCODE_PERIOD -> "Period"
    KeyEvent.KEYCODE_COMMA -> "Comma"
    KeyEvent.KEYCODE_SLASH -> "Slash"
    KeyEvent.KEYCODE_MINUS -> "Minus"
    KeyEvent.KEYCODE_EQUALS -> "Equal"
    in KeyEvent.KEYCODE_F1..KeyEvent.KEYCODE_F10 -> "F${keyCode - KeyEvent.KEYCODE_F1 + 1}"
    else -> null
}

@OptIn(androidx.compose.material3.ExperimentalMaterial3Api::class)
@Composable
private fun EmulatorScreen(
    controller: EmulatorController,
    onInputFocusChanged: (Boolean) -> Unit = {},
) {
    var error by remember { mutableStateOf("") }
    var keyboardOn by remember { mutableStateOf(false) }
    /* 系统输入法开关 —— 只由功能键栏右端那颗键切换（照 Web 版 imeOpen）。
       与 keyboardOn 分离：keyboardOn 管「功能键栏在不在」，
       imeOn 管「系统键盘弹没弹出来」。合并成一个就会出现
       「点右端键把整排功能键也关了」的错误行为。 */
    var imeOn by remember { mutableStateOf(false) }
    // 关于弹窗开关（先生 2026-12-18：顶栏右边要显示关于）。
    var showAbout by remember { mutableStateOf(false) }
    /* 触屏双手柄开关。照 Web 版 `showTouchControls`：默认关，
       由顶栏「手柄」按钮切换。收起时必须把按键全松掉，否则隐藏那一刻
       正被按住的方向会一直生效。 */
    var padOn by remember { mutableStateOf(false) }
    /* 全屏开关（先生 2026-12-21 要求补回）。由顶栏按钮切换，
       LaunchedEffect 把状态送到 Activity 的 setImmersiveFullscreen，
       避免在 Composable 里直接持有 Activity 引用去调。 */
    var fullscreenOn by remember { mutableStateOf(false) }
    LaunchedEffect(padOn) {
        if (!padOn) {
            controller.releasePad(1)
            controller.releasePad(2)
        }
    }
    val focusRequester = remember { FocusRequester() }
    val keyboard = LocalSoftwareKeyboardController.current

    /**
     * 浏览本地 ROM：系统文件选择器选 .nes/.rom/.bin，读成字节交给核心。
     * 照 Web 版 `App.tsx` 的 `romFileRef` + `handleLoadRom`：
     * accept 放 .nes/.rom/.bin 三类，选中后按文件名登记来源，
     * 下拉框与 rom-line 才会显示「本地」徽章。
     */
    val romContext = androidx.compose.ui.platform.LocalContext.current
    val switchScope = rememberCoroutineScope()
    var switchAction by remember { mutableStateOf<(() -> Unit)?>(null) }
    var switchCheck by remember { mutableStateOf<EmulatorController.SwitchCheck?>(null) }
    var switchRevision by remember { mutableLongStateOf(0L) }
    var switchBusy by remember { mutableStateOf(false) }
    var switchNotice by remember { mutableStateOf("") }

    fun finishSwitch(proceed: Boolean) {
        if (proceed) switchAction?.invoke()
        if (switchCheck?.resumeAfter == true) controller.resumeAfterMachineSwitch(switchRevision)
        switchAction = null
        switchCheck = null
        switchNotice = ""
    }

    fun requestSwitch(load: () -> Unit) {
        if (switchBusy || switchAction != null) return
        switchBusy = true
        switchScope.launch {
            try {
                val check = controller.prepareMachineSwitch()
                if (check.blocked) {
                    switchNotice = "软驱正在工作，请稍后再切换机型。"
                } else if (check.needsConfirmation) {
                    switchRevision = controller.machineRevision
                    switchAction = load
                    switchCheck = check
                } else {
                    load()
                }
            } catch (t: Throwable) {
                switchNotice = "切换机型失败：${t.message ?: "未知错误"}"
            } finally {
                switchBusy = false
            }
        }
    }

    val saveSwitchFolder = androidx.activity.compose.rememberLauncherForActivityResult(
        androidx.activity.result.contract.ActivityResultContracts.OpenDocumentTree(),
    ) { folder ->
        val check = switchCheck
        if (folder == null || check == null) {
            switchBusy = false
            return@rememberLauncherForActivityResult
        }
        switchScope.launch {
            try {
                saveMachineSwitchData(romContext, folder, controller, check)
                finishSwitch(proceed = true)
            } catch (cancelled: CancellationException) {
                throw cancelled
            } catch (error: Exception) {
                switchNotice = "保存未完成，已保留当前机型。${error.localizedMessage.orEmpty()}"
            } finally {
                switchBusy = false
            }
        }
    }

    val romPicker = androidx.activity.compose.rememberLauncherForActivityResult(
        androidx.activity.result.contract.ActivityResultContracts.OpenDocument(),
    ) { uri ->
        if (uri == null) return@rememberLauncherForActivityResult
        switchScope.launch {
            try {
                val bytes = withContext(Dispatchers.IO) {
                    val input = romContext.contentResolver.openInputStream(uri) ?: error("无法打开 ROM")
                    input.use { it.readBytes() }
                }
                val name = uri.lastPathSegment?.substringAfterLast('/') ?: "custom.rom"
                requestSwitch { controller.loadCartridge(bytes, name) }
            } catch (cancelled: CancellationException) {
                throw cancelled
            } catch (error: Exception) {
                switchNotice = "读取 ROM 失败：${error.localizedMessage.orEmpty()}"
            }
        }
    }

    switchCheck?.let { check ->
        AlertDialog(
            onDismissRequest = { if (!switchBusy) finishSwitch(proceed = false) },
            title = { Text("切换机型前保存") },
            text = {
                val items = buildList {
                    check.disks.forEach { add("${('A' + it.index)} 驱软盘有未保存的修改") }
                    if (check.printOutput) add("打印机有输出")
                    if (check.recording) add("磁带机有未保存的录音")
                }
                Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
                    Text(items.joinToString("\n"))
                    Text(if (switchBusy) "正在保存…" else "切换后将清空软盘、磁带和打印记录。")
                    if (switchNotice.isNotEmpty()) Text(switchNotice)
                }
            },
            confirmButton = {
                TextButton(enabled = !switchBusy, onClick = {
                    switchNotice = ""
                    switchBusy = true
                    try {
                        saveSwitchFolder.launch(null)
                    } catch (_: Exception) {
                        switchNotice = "无法打开系统文件夹选择器。"
                        switchBusy = false
                    }
                }) { Text("保存并切换") }
            },
            dismissButton = {
                Row {
                    TextButton(enabled = !switchBusy, onClick = { finishSwitch(proceed = false) }) { Text("取消") }
                    TextButton(enabled = !switchBusy, onClick = { finishSwitch(proceed = true) }) { Text("不保存并切换") }
                }
            },
        )
    }
    if (switchCheck == null && switchNotice.isNotEmpty()) {
        AlertDialog(
            onDismissRequest = { switchNotice = "" },
            text = { Text(switchNotice) },
            confirmButton = { TextButton(onClick = { switchNotice = "" }) { Text("知道了") } },
        )
    }

    // ROM 来源变化时刷新界面：controller 里的字段是 @Volatile，Compose 感知不到，
    // 靠这里低频轮询把值搬进 State 才会触发重组。
    var peripheralRevision by remember { mutableLongStateOf(controller.machineRevision) }
    var romName by remember { mutableStateOf("") }
    var romFromLocal by remember { mutableStateOf(false) }
    /* 🔴 2026-12-19 合并轮询（先生要求「重复的、浪费的、能合并的都清掉」）。
     *
     * 原来是两个各自独立的 while(true) 循环（ROM 名 300ms、核心错误 200ms）。
     * 两者读的都是控制器里的几个字段、频率也同量级，拆成两个协程没有意义 ——
     * 每多一个协程就多一份调度开销，而且 Compose 侧每个 State 写入都要过一次快照系统。
     *
     * 合并且加「值变才写」保护：State 赋相同值时虽不必然重组，
     * 但仍会走一遍快照写入 + 读取失效检查，白白消耗。
     */
    LaunchedEffect(controller) {
        while (true) {
            peripheralRevision = controller.machineRevision
            val n = controller.currentRomName
            if (n != romName) romName = n
            val local = controller.currentFromLocal
            if (local != romFromLocal) romFromLocal = local
            /* 红字只放「核心真故障」。按 Web 版语义，这等价于状态机进入 error 态，
               即机器起不来（ROM 载入失败、缓冲分配失败、抛异常）。
               存档被拒这类操作反馈不在这里 —— 它们走 toast。 */
            val e = controller.coreError
            if (e != error) error = e
            delay(300L)
        }
    }
    /* ���️ 2026-12-19 按 Web 版拆成两个开关（先生指出功能键栏右端按钮逻辑错了）。
     *
     * Web 版是**两层**开关，职责完全不同：
     *   showVirtualKeyboard  —— 顶栏 ⌨ 控制。决定「虚拟键盘栏」整块是否存在，
     *                           连带功能键栏一起显隐（App.tsx:1476
     *                           `showVirtualKeyboard && running`）。
     *   imeOpen              —— 功能键栏**最右边**那颗键控制
     *                           （App.tsx:1535 `setImeOpen((v) => !v)`）。
     *                           只切换系统输入法本身，功能键栏**留着不动**。
     *
     * 安卓这边之前只有 keyboardOn 一个开关，两件事混在一起：
     * 右端按钮走 onHideKeyboard → keyboardOn = false，
     * 既收起系统键盘、又把整排功能键栏一起干掉，
     * 于是「Esc/Tab/Ctrl 这排没了」，跟顶栏那个开关变成同一件事 ——
     * 正是先生说的「不应该跟顶栏键盘按钮一样」。
     *
     * 现在：
     *   keyboardOn —— 总开关（顶栏）。控制功能键栏是否出现。
     *   imeOn      —— 系统输入法开关（功能键栏右端）。只控制 IME 显隐。
     *
     * 联动规则（照 Web 版行为）：
     *   · 打开总开关 → imeOn 跟随打开（Web 版 VirtualKeyboard 挂载即聚焦唤出输入法）
     *   · 关闭总开关 → 两者一起关。
     *   · 功能键栏里点任意功能键 → 收起 IME（Web 版 App.tsx:1510 setImeOpen(false)），
     *     因为那些键正是「系统键盘挡着按不到」才做的，用完就该让它让位。
     */
    LaunchedEffect(keyboardOn, imeOn) {
        if (keyboardOn && imeOn) {
            // 加一点延迟再请求焦点：输入法弹出瞬间抢焦点常失败，
            // 且 SurfaceView 刚布局完时焦点也可能被系统重置。
            delay(80L)
            runCatching { focusRequester.requestFocus() }
            keyboard?.show()
        } else {
            /* 只收 IME，不动布局。
               🔴 注意这里**不能**清 onInputFocusChanged(false) ——
               那会让 Activity 的 dispatchKeyEvent 立刻放行按键给输入法，
               而输入法此时正要收起。Web 版收起 IME 后按键栏仍在，
               蓝牙/车机键盘照样要能送进核心，所以焦点标志留给
               BasicTextField 的 onFocusChanged 自己报。 */
            keyboard?.hide()
        }
    }

        // 存档/读档、画面色彩与外设面板的状态（顶栏、画面区与面板共用）。
        var surfaceView by remember { mutableStateOf<EmulatorSurfaceView?>(null) }
        var colorMode by remember { mutableStateOf(0) }
        var stateNote by remember { mutableStateOf("") }
        /* toast 文案与显隐：stateNote 变化 → 显示 5 秒 → 自动隐藏（照 Web 版 5000ms）。 */
        var toastMsg by remember { mutableStateOf("") }
        /* toast 的定位锚点（2026-12-19 先生要求放到面板标签栏下面）：
           · panelTopY —— 控制面板整体顶部在根坐标系里的 y（px）
           · tabBarH   —— 面板一级标签栏自身高度（px），由 ControlPanelHost 上报
           两者相加 = 标签栏下沿，toast 就贴在这条线上。 */
        var tabBarH by remember { mutableStateOf(0f) }
        /* 操作反馈 → toast。Web 版 showNotice(msg,level) 走 5000ms 自动消失，
           跟顶栏状态灯无关 —— 存档被拒、插盘失败这类都属于操作反馈。 */
        LaunchedEffect(stateNote) {
            if (stateNote.isEmpty()) return@LaunchedEffect
            toastMsg = stateNote
            delay(5000L)
            toastMsg = ""
        }
        /* 🔴 2026-12-19 先生要求「打开 app 默认选中机型板块，不要什么都不选」。
         *
         * 原来默认停在 render（渲染），而机型/卡带那条是空的「请选择机型或卡带」，
         * 一进 app 机器是空的、面板却停在色彩设置上，等于「什么都没选」。
         * 机型是所有操作的前提 —— 没装卡什么都跑不了，所以默认停在机型。 */
        var peripheralTab by remember { mutableStateOf("machine") }
        // 扫描线开关（渲染面板）。
        var scanlines by remember { mutableStateOf(false) }
        // 3D 电视模式（渲染面板）。true = GLES2 完整 pass 链渲染，
        // false = 原来的 2D 平面贴图。默认关，先生要对比着看两边是否一致。
        var use3d by remember { mutableStateOf(false) }
        // 功能键栏的修饰键按住状态（Ctrl / Alt 是开关式，不是瞬时按键）。
        var heldModifiers by remember { mutableStateOf(setOf<String>()) }
        // 帧率读数：每秒从控制器取一次，不做每帧重组。
        var fpsReadout by remember { mutableStateOf(0f) }
    /* 顶栏灯色要的三个状态，全部走轮询同步进来（controller 里是 @Volatile 字段，
       Compose 观察不到）。 */
    var runningUi by remember { mutableStateOf(controller.isRunning) }
    var pausedUi by remember { mutableStateOf(controller.isPaused) }
    /* 🔴 2026-12-19：学习机标志（顶栏「学习机」徽标）。
       依据是核心 `keyboardIsMachineInput()`（见 controller.isLearningMachine 注释），
       换 ROM 后必须重新问，所以跟灯色一起走同一处轮询同步成 State。 */
    var learnUi by remember { mutableStateOf(controller.isLearningMachine) }
    /* 已载入机器（≠ 在跑）：顶栏灯要区分「关机（琥珀）」和「待机（暗底座）」。 */
    var hasMachineUi by remember { mutableStateOf(controller.hasMachine) }

        /* 机器通电状态 + 屏幕内腔矩形 + Surface 尺寸。
         *
         * 「已关机」提示（照 Web 版 EmulatorCanvas.tsx:1241）只在断电时出现，
         * 而且要精确盖在**屏幕内腔**上 —— 3D 模式下外框画在外壳网格上，
         * 盖满整个画面会把外框一起糊黑；关机后外框必须一直看得见。
         *
         * 内腔矩形由 TvRenderer.getScreenRect() 逐顶点投影算出（归一化 0~1），
         * 这里再乘上容器像素尺寸换成 Compose 的 dp。3D 关着时没有渲染器，
         * 退化成铺满（2D 模式画面本来就铺满容器）。
         *
         * 轮询而不是回调：渲染和断电都发生在渲染线程，且断电那一刻内腔矩形
         * 不会变（网格固定），100ms 一次足够，也避免跨线程改 Compose 状态。
         */
        var poweredUi by remember { mutableStateOf(false) }
        var screenBox by remember { mutableStateOf<FloatArray?>(null) }
        /* Surface 真实像素尺寸：screenBox 是按它算出来的，换算显示尺寸时要用同一个数。 */
        var surfaceSize by remember { mutableStateOf(IntSize.Zero) }

        // Modem 面板状态：轮询协议桥（状态文字 + 指示灯信号 + 电源）。
        // 100ms 一次即可 —— 指示灯是「刚发过/刚收过」的短时点亮，太快没必要。
        var modemUi by remember { mutableStateOf(ModemUiState()) }
        /* 🔴 2026-12-19 性能修复（先生报「运行吃力」，要求清掉浪费）。
         *
         * 这里原来每 100ms（每秒 10 次）无条件 modemUi = modemUi.copy(...)，
         * 而且每次都新建一个 `{ on -> controller.modem?.power(on) }` lambda。
         *
         * 危害是双重的：
         *   ① ModemUiState 的 onTogglePower 是函数字段，新 lambda 与旧 lambda
         *      引用不同 → data class 的 equals 恒为 false →
         *      即使状态一个字都没变，Compose 也判定「变了」。
         *   ② 这个 State 在页面顶层，一变就让整个 Composable 重组 ——
         *      顶栏、AndroidView 画面、底栏、控制面板全跟着重走一遍。
         *      于是每秒被强行重组 10 次，画面和声音自然发涩。
         *
         * 现在：
         *   · 回调移出 State（UI 侧直接拿 controller 调），消除引用不等
         *   · 只在**值真的变了**时才写 State（copy 后与旧值比一次）
         *   · 轮询降到 200ms —— modem 的 tx/rx 指示灯本来就是给人看的，
         *     5Hz 完全够，10Hz 是浪费
         */
        LaunchedEffect(controller) {
            while (true) {
                val m = controller.modem
                val now = System.currentTimeMillis()
                val next = ModemUiState(
                    powered = m != null && m.powered,
                    status = m?.statusText ?: "调制解调器电源已关闭",
                    dialing = m?.dialing == true,
                    carrier = m?.carrier == true,
                    tx = m != null && now < m.txUntil,
                    rx = m != null && now < m.rxUntil,
                )
                if (next != modemUi) modemUi = next
                delay(200L)
            }
        }

        /* 通电状态 + 内腔矩形轮询。
         *
         * 只在断电时才需要矩形（提示层只在断电显示），通电时清空省掉换算。
         * surfacePx 由 AndroidView 的 onSizeChanged 写入，保证是 Surface 真实像素；
         * getScreenRect 内部用的是与 buildMvp 同一个 viewport，两边同源才对得上。
         */
        LaunchedEffect(controller, surfaceView, use3d) {
            while (true) {
                val on = controller.isPoweredOn
                /* 🔴 2026-12-19：所有 State 写入都加「值变才写」。
                 * 这几个都是低频变化的状态（通电/运行/暂停/载入），
                 * 但循环是 100ms 一轮 —— 原来每轮无条件赋值，
                 * Compose 每次都要走一遍快照写入 + 依赖失效检查，
                 * 这是白烧的 CPU（每秒 10 轮 × 5 个 State）。 */
                if (poweredUi != on) poweredUi = on
                /* 顶栏灯色同步（同一处轮询，不额外起协程）：
                   在跑 → 绿；已载入未通电 → 琥珀就绪；
                   通电但暂停 → 暗绿；什么都没载入 → 暗。 */
                val running = controller.isRunning
                if (runningUi != running) runningUi = running
                val paused = controller.isPaused
                if (pausedUi != paused) pausedUi = paused
                val hasMach = controller.hasMachine
                if (hasMachineUi != hasMach) hasMachineUi = hasMach
                /* 学习机标志同步：核心判定（keyboardIsMachineInput），换机型后自动跟着变。 */
                val learn = controller.isLearningMachine
                if (learnUi != learn) learnUi = learn
                if (on) {
                    screenBox = null
                } else {
                    val view = surfaceView
                    /* 用 View 自报的 Surface 像素而非 Compose 的 surfacePx：
                       两者理论上相同，但 letterbox / 重建后的真实值只有 View 知道，
                       混用会导致提示层与画面错位。 */
                    val px = view?.surfaceSizePx()
                    val rect = if (use3d) view?.screenRect() else null
                    /* 3D：按 getScreenRect 归一化矩形换算成 Surface 像素；
                       2D：画面铺满（Web 版 2D 的 screenRect 就是 {0,0,1,1}）。 */
                    /* 只存**归一化**矩形（0~1）和 Surface 像素尺寸，不在这里换算成
                       容器 dp —— 容器的真实尺寸只有 Compose 测量后才知道，
                       提前换算等于拿旧值算新布局，必偏（这就是上一版「偏右下」的根因）。 */
                    val wPx = px?.get(0) ?: 0
                    val hPx = px?.get(1) ?: 0
                    if (wPx > 0 && hPx > 0 && (surfaceSize.width != wPx || surfaceSize.height != hPx)) {
                        surfaceSize = IntSize(wPx, hPx)
                    }
                    screenBox = when {
                        wPx > 0 && hPx > 0 -> rect ?: floatArrayOf(0f, 0f, 1f, 1f)
                        else -> null
                    }
                }
                delay(100L)
            }
        }

        /**
         * 整体布局：顶栏 / 画面 / 功能键栏 / 底栏，纵向四段。
         *
         * 先生 2026-12-18 反馈「选择栏目应该在下面，模拟器画面在上面，添加顶栏」，
         * 参照 Web 版移动端（.topbar + .stage + .bottom-stack + .bottombar）：
         *   · 顶栏常驻，只放品牌/状态/帧率/键盘开关，信息最少化
         *   · 画面用 weight(1f) 吃掉所有剩余高度 —— 之前诊断文字和提示挂在顶部
         *     逐行往下推，把画面挤成一条，这是「排版混乱」的主要原因
         *   · 功能键栏只在键盘打开时出现（Esc/Tab/Ctrl 输入法根本不发）
         *   · 底栏常驻一排栏目入口，所有面板从这里弹出
         */
        /* 整页背板：Web 版 .app 是「点阵 + 斜向渐变」两层背景（app.css:203）：
             background-color: #2e343c;
             radial-gradient(#1b2127 1.1px, transparent 1.2px)  ← 小孔点阵
             linear-gradient(145deg, #343c44 0%, #2e353d 44%, #292f38 100%)
             background-size: 5px 5px
           先生要求「整个软件底图是很多小孔的背板」，这里照搬：
           底色 #2e343c 打底、上面画 5dp 网格的小孔，再叠 145deg 斜向渐变。
           点阵用 drawBehind 逐点画 —— 5dp 格子在 1080p 屏约 13px，
           一屏约 100×200 = 2 万个小孔，Canvas 一次 drawCircle 循环代价可接受，
           且只在尺寸变化时重画（drawBehind 跟随布局，不是每帧）。 */
        /* toast 要叠在画面上方（Web 版 .toast 是 position:absolute），
           Column 的子项只会顺排、做不到叠放，所以外面包一层 Box：
           Column 铺满，toast 用 Box 的 TopCenter 对齐压在顶部。 */
        /* 画面内容：全屏模式下要单独铺满整屏，所以抽成变量可复用。 */
        val screenContent: @Composable () -> Unit = {
            Box(modifier = Modifier.fillMaxSize().clipToBounds().background(MachineSkin.ScreenBezel)) {
                val emu = controller
                AndroidView(
                    factory = { context ->
                        EmulatorSurfaceView(context).apply {
                            this.controller = emu
                            this.use3d = use3d
                            this.colorMode = colorMode
                            this.scanlines = scanlines
                            surfaceView = this
                        }
                    },
                    // update 块：Compose 状态变化时重新应用到 view 上。
                    // 之前只靠面板回调里的 surfaceView?.use3d = it 赋值，
                    // 一旦 surfaceView 引用没拿到（factory 未执行/被回收），
                    // 开关就变成「只改了 Compose 状态、view 毫无反应」。
                    update = { view ->
                        if (view.use3d != use3d) view.use3d = use3d
                        /* 3D 面板控件动作（照 Web 版 handlePanelControl，App.tsx:809）：
                           电源键 —— 运行中则关机，否则开机。
                           音量旋钮暂未接（安卓侧还没有音量状态，接之前不假装能调）。 */
                        view.onPanelControl = { id ->
                            if (id == "power") {
                                val emuNow = controller
                                if (emuNow != null) {
                                    if (emuNow.isPoweredOn) emuNow.powerOff() else emuNow.powerOn()
                                }
                            }
                        }
                        surfaceView = view
                    },
                    modifier = Modifier.fillMaxSize(),
                )

                /* ---- 「已关机」提示（照 Web 版 EmulatorCanvas.tsx:1241）----
                 *
                 * 只在断电时出现，盖在**屏幕内腔**上而不是整个容器 ——
                 * 3D 电视的外框画在外壳网格上，盖满会把外框糊黑，
                 * 而关机后外框必须一直看得见（外壳走环境光）。
                 *
                 * 🔴 2026-12-19 修两个问题（先生反馈「偏右下」+「影响电视机大小」）：
                 *
                 *  1) **影响电视机大小** —— 上一版把 BoxWithConstraints 直接放进画面 Box，
                 *     还给了固定 size(dp)。Compose 的 Box 按「最大子项」测尺寸，
                 *     这个子项一旦算出比容器大/小，外面 aspectRatio 的约束就被顶歪，
                 *     电视机整体被缩放。根因是「提示层参与了布局测量」。
                 *     现在：外层 Box 用 matchParentSize()（尺寸恒等于容器，不外扩），
                 *     内层内容用 graphicsLayer 的 translationX/Y 定位 —— 
                 *     graphicsLayer 只在绘制阶段平移，**完全不参与测量**，撑不动容器。
                 *
                 *  2) **偏右下** —— 上一版拿 surfaceSize（上一轮轮询的旧值）去换算 dp，
                 *     再和这一帧的 constraints 混算，单位与时序两重错位。
                 *     现在 screenBox 只存归一化矩形（0~1），换算只用**本次测量**的
                 *     constraints.maxWidth/Height —— 与 Surface 像素无关了，
                 *     因为 Surface 本来就铺满容器（aspectRatio 已锁网格比例）。
                 *
                 * 三件元素与配色逐项照搬 app.css：
                 *   电源图标 46dp（窄屏 34dp）、色 #4A5568
                 *   「已关机」15sp（窄屏 13sp）、色 #A3ADB7、字距 0.08em
                 *   「请加载镜像并开机」11sp（窄屏 10sp）、色 #586069、字距 0.04em
                 *   纵向间距 10dp（窄屏 7dp），三件元素两处 gap 同值
                 *
                 * 交互：不消费事件 —— 与 Web 版 pointer-events:none 一致。
                 */
                val boxNorm = screenBox
                if (!poweredUi && boxNorm != null) {
                    Box(modifier = Modifier.matchParentSize()) {
                        BoxWithConstraints(modifier = Modifier.matchParentSize()) {
                            val narrow = maxWidth <= 520.dp
                            val cw = constraints.maxWidth.toFloat()
                            val ch = constraints.maxHeight.toFloat()
                            // 内腔中心（容器 px）。归一化矩形直接乘容器尺寸，无中间换算
                            val cx = (boxNorm[0] + boxNorm[2]) / 2f * cw
                            val cy = (boxNorm[1] + boxNorm[3]) / 2f * ch
                            var contentW by remember { mutableStateOf(0f) }
                            var contentH by remember { mutableStateOf(0f) }

                            /* 内容尺寸自适应（图标 + 两行字撑出来的实际大小），
                               用 translation 把它的中心对到内腔中心，而不是给它一个
                               固定 size —— 固定 size 才是不参与布局却仍被测量的祸根。 */
                            Column(
                                modifier = Modifier
                                    .graphicsLayer {
                                        // 内容以自身左上为原点，先画出来再平移：
                                        // 平移量在 layout 阶段是未知的，所以用 onGloballyPositioned
                                        // 拿到自身尺寸后再回填（见下方 state）。
                                        translationX = cx - contentW / 2f
                                        translationY = cy - contentH / 2f
                                    }
                                    .onGloballyPositioned { p ->
                                        contentW = p.size.width.toFloat()
                                        contentH = p.size.height.toFloat()
                                    }
                                    .pointerInput(Unit) { /* 不消费：事件继续传给下面的画面 */ },
                                horizontalAlignment = Alignment.CenterHorizontally,
                            ) {
                                /* 电源符号，逐段照 Web 版 SVG：
                                   viewBox 0 0 24 24，stroke-width 1.6，圆头线帽。
                                     M12 3.5 L12 11        竖线
                                     M7.2 6.4 A7.2 7.2 0 1 0 16.8 6.4
                                  圆弧按 SVG 参数解算：圆心必在 x=12 中垂线上，
                                  到 (7.2,6.4)/(16.8,6.4) 距离均为 7.2 → y=11.7666；
                                  large-arc=1 + sweep=0 → 绕底部的大弧，上方留缺口。
                                  SVG 数学角 -131.81° 起、逆时针 276.38°
                                  → Android drawArc 顺时针坐标：startAngle=131.81、sweep=276.38。 */
                                val iconSz = if (narrow) 34.dp else 46.dp
                                Canvas(modifier = Modifier.size(iconSz)) {
                                    val s = size.minDimension
                                    fun u(v: Float) = v / 24f * s
                                    val sw = u(1.6f)
                                    val ink = Color(0xFF4A5568)
                                    drawLine(
                                        color = ink,
                                        start = Offset(u(12f), u(3.5f)),
                                        end = Offset(u(12f), u(11f)),
                                        strokeWidth = sw,
                                        cap = StrokeCap.Round,
                                    )
                                    /* 🔴 2026-12-19 先生反馈「已关机图标倒了，圆圈开口应该朝上」。
                                     *
                                     * 错因：drawArc 的起始角换算方向反了。
                                     * SVG 里那段弧是 M7.2 6.4 A7.2 7.2 0 1 0 16.8 6.4 ——
                                     * large-arc=1 + sweep=0（逆时针），从左边起笔绕过底部到右边，
                                     * 所以**缺口在正上方**，这是电源键的标准图形。
                                     *
                                     * 之前按「数学角 -131.81° 起、逆时针 276.38°」换算时，
                                     * 把方向套进了 Android 的顺时针坐标系却没一起翻符号，
                                     * 得到 131.81° 起顺时针扫 276.38°：扫过区间
                                     * 131.81°→408.19°(=48.19°)，缺口就落在 48° 附近 ——
                                     * 也就是**右上方偏右**，整体看上去就是"倒过来了"。
                                     *
                                     * 正确口径：缺口必须居中在正上方 270°。缺口宽度 =
                                     * 360 - 276.38 = 83.62°，两侧各 41.81°，
                                     * 所以起点 = 270° + 41.81° = 311.81°，
                                     * 顺时针扫 276.38° 到 588.19°(=228.19°)，
                                     * 缺口恰好是 228.19°→311.81°，正对上方、左右对称。
                                     */
                                    drawArc(
                                        color = ink,
                                        startAngle = 311.81f,
                                        sweepAngle = 276.38f,
                                        useCenter = false,
                                        topLeft = Offset(u(4.8f), u(4.5666f)),
                                        size = Size(u(14.4f), u(14.4f)),
                                        style = Stroke(width = sw, cap = StrokeCap.Round),
                                    )
                                }
                                val gap = if (narrow) 7.dp else 10.dp
                                Spacer(Modifier.height(gap))
                                Text(
                                    text = "已关机",
                                    fontSize = if (narrow) 13.sp else 15.sp,
                                    letterSpacing = 0.08.em,
                                    color = Color(0xFFA3ADB7),
                                )
                                Spacer(Modifier.height(gap))
                                Text(
                                    text = "请加载镜像并开机",
                                    fontSize = if (narrow) 10.sp else 11.sp,
                                    letterSpacing = 0.04.em,
                                    color = Color(0xFF586069),
                                )
                            }
                        }
                    }
                }
            }
        }

        Box(modifier = Modifier.fillMaxSize()) {
            if (fullscreenOn) {
                /* 画面全屏（先生 2026-12-21）：只留模拟器画面，隐藏顶栏、功能键栏、
                   底栏、外设面板、toast 等一切其他内容；画面按自身比例居中，不溢出屏幕。
                   3D 电视用 TV_GRID_ASPECT，普通机器 4:3。背景纯黑，四周不留机身背板。
                   退出：按系统返回键，或点一下画面。 */
                BoxWithConstraints(modifier = Modifier.fillMaxSize().background(Color.Black)) {
                    val ratio = if (use3d) TV_GRID_ASPECT else 4f / 3f
                    val w = (maxHeight * ratio).coerceAtMost(maxWidth)
                    val h = (w / ratio).coerceAtMost(maxHeight)
                    Box(
                        modifier = Modifier
                            .align(Alignment.Center)
                            .size(width = w, height = h)
                            .clickable { fullscreenOn = false },
                    ) {
                        screenContent()
                    }
                }
                androidx.activity.compose.BackHandler(enabled = fullscreenOn) {
                    fullscreenOn = false
                }
            } else {
                Column(
                    modifier = Modifier
                        .fillMaxSize()
                        .background(Color(0xFF2E343C))
                        /* 🔴 2026-12-19 性能修复（先生报「切面板卡、打开下拉菜单有延迟」）。
                         *
                         * 原来是 drawBehind 里用双层 while 循环 drawCircle 逐点画背板小孔。
                         * 注释当时写着「只在尺寸变化时重画」，**这是错的**：
                         * drawBehind 的 lambda 在**每一次重绘**都会执行，而上层任何 State
                         * 变化（切面板、开下拉、帧率读数每秒更新）都会触发重组 + 重绘 →
                         * 每一轮都把整屏小孔重画一遍。1080p 上 5dp 一格约 2 万个圆，
                         * 一个 drawCircle 就是一次独立的 Skia 路径填充，
                         * 单次重绘几十毫秒，主线程直接被它吃掉 ——
                         * 表现出来就是「换个面板画面卡一下、下拉菜单点半天才弹」。
                         *
                         * 现在拆开：
                         *   · 渐变很便宜，照旧每次 drawRect（一个 shader 填充）
                         *   · 小孔点阵用 drawWithCache 烘成 ImageBitmap，**只栅格化一次**，
                         *     之后每帧只是 drawImage 贴一张位图（GPU 走纹理，几乎零成本）
                         */
                        .drawWithCache {
                            val holeBitmap = run {
                                val w = size.width.toInt().coerceAtLeast(1)
                                val h = size.height.toInt().coerceAtLeast(1)
                                val bmp = androidx.compose.ui.graphics.ImageBitmap(w, h)
                                val c = androidx.compose.ui.graphics.Canvas(bmp)
                                val p = androidx.compose.ui.graphics.Paint().apply {
                                    color = Color(0xFF1B2127)
                                }
                                val stepPx = 5.dp.toPx()
                                val radiusPx = 1.1.dp.toPx()
                                var y = stepPx / 2f
                                while (y < size.height) {
                                    var x = stepPx / 2f
                                    while (x < size.width) {
                                        c.drawCircle(Offset(x, y), radiusPx, p)
                                        x += stepPx
                                    }
                                    y += stepPx
                                }
                                bmp
                            }
                            onDrawBehind {
                                /* ① 斜向渐变 145deg：左上亮、右下暗，模拟机箱表面的漫反射。 */
                                drawRect(
                                    brush = Brush.linearGradient(
                                        colors = listOf(Color(0xFF343C44), Color(0xFF2E353D), Color(0xFF292F38)),
                                        start = Offset(0f, 0f),
                                        end = Offset(size.width, size.height),
                                    ),
                                )
                                /* ② 小孔点阵：贴烘焙好的位图，不再逐点画。 */
                                drawImage(holeBitmap)
                            }
                        },
                ) {
                    // ---- 顶栏 ----
                    MachineTopBar(
                        /* 🔴 2026-12-19：这里原来直接读 controller.isRunning —— 那是
                           普通 getter，不是 Compose State。关机后控制器内部值变了，
                           但 Compose 不知道要重组，顶栏灯色就**不会刷新**
                           （这也是 v29 那次「绿点不熄灭」的另一半原因：
                            我只改了控制器里的值，界面读的是非 State 字段）。
                           现在读一个随 500ms 轮询同步的 State。 */
                        running = runningUi,
                        paused = pausedUi,
                        /* 通电 + 已载入：顶栏要把「关机」和「待机」分成两种灯色，
                           没有这两个量就只能靠 statusNote 猜，关机就会被当成运行中。 */
                        powered = poweredUi,
                        hasMachine = hasMachineUi,
                        /* 学习机标志（Web 版 App.tsx:887 的 .tag-learn）。 */
                        learningMachine = learnUi,
                        fps = fpsReadout,
                        /* 🔴 2026-12-19 先生指出「这种警告和提示信息根本不用管顶栏那个指示灯，
                           你看看 web 版逻辑是什么，照搬」—— 先生说得对，我照 Web 版重做。
                         *
                         * Web 版（App.tsx:908）顶栏状态灯**只读核心状态机** state.status：
                         *   idle/loading/ready/running/paused/error 六态（STATUS_TEXT）。
                         * 其中 error 只在三处出现（useEmulator.ts:658/671/713）——
                         * ROM 缓冲分配失败、ROM 载入失败、载入过程抛异常，
                         * 全是「这台机器起不来」级别的真故障。
                         *
                         * 而操作反馈（存档被拒、插盘失败、载入磁带失败……）走的是
                         * showNotice(msg,'warn') → **悬浮 toast**（App.tsx:1048），
                         * 5 秒自动消失，跟顶栏灯**完全无关**。
                         *
                         * 所以这里顶栏只留 error（真故障），stateNote 挪去 toast。 */
                        statusNote = if (error.isNotEmpty()) error else "",
                        statusIsError = error.isNotEmpty(),
                        keyboardOn = keyboardOn,
                        onToggleKeyboard = {
                            /* 顶栏总开关。打开时顺手把 IME 也唤出（Web 版虚拟键盘栏
                               一挂载就聚焦唤出输入法）；关闭时 IME 一并收起，
                               并把按住中的修饰键全部松开 —— 整排键都要消失了，
                               Ctrl 若还停在按下态，后续按键会被当成组合键。 */
                            keyboardOn = !keyboardOn
                            imeOn = keyboardOn
                            if (!keyboardOn) {
                                heldModifiers.forEach { code -> controller.sendKey(code, false) }
                                heldModifiers = emptySet()
                            }
                        },
                        /* 换成非学习机（FC 卡带）时键盘钮会消失，但 keyboardOn 是
                           Activity 层独立状态，不会自动归零 —— 这里兜住，
                           否则换到游戏后功能键栏还挂在画面上。 */
                        onForceKeyboardOff = {
                            if (keyboardOn) {
                                keyboardOn = false
                                imeOn = false
                                heldModifiers.forEach { code -> controller.sendKey(code, false) }
                                heldModifiers = emptySet()
                            }
                        },
                        padOn = padOn,
                        onTogglePad = { padOn = !padOn },
                        fullscreenOn = fullscreenOn,
                        onToggleFullscreen = { fullscreenOn = !fullscreenOn },
                        onAbout = { showAbout = true },
                        /* 用户点了「知道了」：清掉控制器里的错误，红灯随之熄灭。
                           同时把本地 error 也清空 —— 否则界面自己还留着旧文案。 */
                        onDismissError = {
                            controller.clearError()
                            error = ""
                        },
                    )

                    val landscape = LocalConfiguration.current.orientation == Configuration.ORIENTATION_LANDSCAPE
                    EmulatorWorkspace(
                        modifier = Modifier.weight(1f),
                        landscape = landscape,
                        screenAspect = if (use3d) TV_GRID_ASPECT else 4f / 3f,
                        screen = screenContent,
                        inputs = {
                        Column {
                    // ---- 功能键栏：仅键盘打开时出现 ----
                    if (keyboardOn) {
                        Box(modifier = Modifier.padding(top = 6.dp)) {
                            FuncKeyBar(
                                heldModifiers = heldModifiers,
                                /* 点功能键 = 「我现在要用功能键，别让系统键盘挡着」。
                                   照 Web 版 App.tsx:1510 setImeOpen(false)：
                                   先收起系统输入法，**按键栏本身留着不动**。
                                   不这么做的话，用户手动收起系统键盘后隐藏输入框仍是
                                   activeElement，点这里会让系统键盘又弹回来盖住这排键。 */
                                onTap = { code ->
                                    imeOn = false
                                    controller.sendKey(code, true)
                                    controller.simHandler.postDelayed({ controller.sendKey(code, false) }, 90)
                                },
                                onToggleModifier = { code ->
                                    imeOn = false
                                    val nowHeld = code in heldModifiers
                                    // 修饰键是「按住/松开」开关：按下发 down，再点一次发 up。
                                    if (nowHeld) {
                                        controller.sendKey(code, false)
                                        heldModifiers = heldModifiers - code
                                    } else {
                                        controller.sendKey(code, true)
                                        heldModifiers = heldModifiers + code
                                    }
                                },
                                /* 右端那颗键 = 「呼出/折叠手机键盘」，**只管 IME**。
                                   照 Web 版 App.tsx:1535 setImeOpen(v => !v)：
                                   只翻 imeOn，keyboardOn 保持 true ——
                                   功能键栏必须留着，否则用户收起输入法后
                                   Esc/Tab/Ctrl 就一起没了，正是先生指出的错误。 */
                                imeOn = imeOn,
                                onToggleIme = { imeOn = !imeOn },
                            )
                        }
                    }

                    /* ---- 触屏双手柄栏：紧贴画面下方，与 Web 版 .touch-bar 位置一致。
                       放在面板之外，因为它是「输入设备」而不是「面板内容」；
                       收起时整块不渲染，不占高度。 */
                    OnScreenPadBar(controller = controller, visible = padOn)

                        }
                        },
                        panel = {
                    Box(modifier = Modifier.fillMaxSize()) {
                    ControlPanelHost(
                        modifier = Modifier.fillMaxSize(),
                        controller = controller,
                        modemUi = modemUi,
                        /* 🔴 2026-12-19 修复「modem 拨号坏了」+ 兼顾性能。
                         *
                         * 回调用 remember 固定住引用：如果每次重组都新建 lambda，
                         * ControlPanelHost 的参数就会每次都变，虽然它不是 State
                         * 不会自己触发重组，但会给 Compose 多一次无效比较。
                         * remember 让它在整个页面生命周期里是同一个对象。 */
                        onToggleModemPower = remember(controller) {
                            { on: Boolean -> controller.modem?.power(on) }
                        },
                        tab = peripheralTab,
                        onTab = { peripheralTab = it },
                        colorMode = colorMode,
                        onColorMode = {
                            colorMode = it
                            surfaceView?.colorMode = it
                        },
                        scanlines = scanlines,
                        onScanlines = {
                            scanlines = it
                            surfaceView?.scanlines = it
                        },
                        use3d = use3d,
                        onUse3d = {
                            use3d = it
                            surfaceView?.use3d = it
                        },
                        stateNote = stateNote,
                        onStateNote = { stateNote = it },
                        /* 标签栏高度回传给 MainActivity：toast 要贴在标签栏下沿（见下方 toast 注释）。 */
                        onTabBarHeight = { tabBarH = it },
                        onBrowseLocalRom = { romPicker.launch(arrayOf("application/octet-stream", "*/*")) },
                        currentRomName = romName,
                        currentRomFromLocal = romFromLocal,
                        onPickMachine = { entry -> requestSwitch { entry.loadInto(controller) } },
                        peripheralRevision = peripheralRevision,
                    )
                    if (toastMsg.isNotEmpty() && tabBarH > 0f) {
                        val top = with(LocalDensity.current) { tabBarH.toDp() }
                        Box(
                            modifier = Modifier.fillMaxWidth().padding(top = top + 6.dp, start = 12.dp, end = 12.dp),
                            contentAlignment = Alignment.TopCenter,
                        ) {
                            ToastBar(message = toastMsg, level = ToastLevel.Warn, onClose = { toastMsg = "" })
                        }
                    }
                    }
                        },
                    )
                }
            }
        }

        // ---- 关于弹窗（顶栏「关于」触发）----
        // 放在 Column 之外：Dialog 自己开独立窗口，不参与页面布局。
        if (showAbout) {
            AboutDialog(version = APP_VERSION, onClose = { showAbout = false })
        }

        /* 帧率轮询（每秒一次）：帧计数差值是真实渲染帧率，比理论场频更能反映实机状态。
         *
         * 🔴 2026-12-20 改成按**真实耗时**算小数：原来直接用「一秒内的帧数」
         * 当帧率，读出来是整数（50 / 60），数码管只能显示 50.0 这种值，
         * 而且采样窗口整好一秒、稍有偏差就会跳到 49 或 51。
         * 现在按两次采样之间的实际毫秒数折算，读数带一位小数，
         * 与 Web 版 useEmulator 的 fps 口径一致。 */
        LaunchedEffect(controller) {
            var lastCount = controller.frameCount
            var lastAt = SystemClock.elapsedRealtime()
            while (true) {
                delay(1000L)
                val now = controller.frameCount
                val nowAt = SystemClock.elapsedRealtime()
                val elapsed = (nowAt - lastAt).coerceAtLeast(1L)
                fpsReadout = (now - lastCount) * 1000f / elapsed
                lastCount = now
                lastAt = nowAt
            }
        }

        // 隐藏输入框：只用来接收软键盘/物理键盘的输入，本身不可见。
        //
        // 🔴 2026-12-18 关键修正：之前写的是 `value = ""` + `onValueChange` 里只发键，
        // 这在 Compose 里是**受控输入**——状态永远是空串，框架每次都会把输入框重置，
        // 输入法提交的文本被丢弃，onValueChange 甚至可能不触发。
        // 现在改成非受控：用 remember 保存真实文本，收到就立刻转发并清空。
        var inputBuffer by remember { mutableStateOf("") }
        // 已转发过的字符数：只发新增部分，避免重复提交同一个字符。
        var lastSubmitted by remember { mutableIntStateOf(0) }
        BasicTextField(
            value = inputBuffer,
            onValueChange = { text ->
                // 🔴 2026-12-19 修「输入 8 位口令实际只发出去 7 位、少一个 0」。
                //
                // 原来这里是：转发完立刻 `inputBuffer = ""`。清空会触发重组，
                // 而重组还没落地时输入法又提交了下一个字符 —— 新值被旧的空串覆盖，
                // 那一下输入就丢了。表现就是快速输入时**随机少一个字符**。
                //
                // 现在两步都改：
                //   1. 缓冲区不再清空（保持内容稳定，不做无谓重组）；
                //   2. 只处理「新增的那部分」——取上次长度的后缀，避免重复发送。
                val added = if (text.length > lastSubmitted) text.substring(lastSubmitted) else ""
                lastSubmitted = text.length
                if (added.isNotEmpty()) {
                    for (ch in added) enqueueCharacter(controller, ch)
                }
                inputBuffer = text
            },
            textStyle = TextStyle(color = Color.Transparent, fontSize = 1.sp),
            keyboardOptions = androidx.compose.foundation.text.KeyboardOptions(
                capitalization = androidx.compose.ui.text.input.KeyboardCapitalization.None,
                autoCorrect = false,
                keyboardType = androidx.compose.ui.text.input.KeyboardType.Ascii,
                imeAction = androidx.compose.ui.text.input.ImeAction.None,
            ),
            cursorBrush = SolidColor(Color.Transparent),
            modifier = Modifier
                .size(1.dp)
                // alpha 0.01 只是视觉隐藏，仍可聚焦接收输入。
                .alpha(0.01f)
                .focusRequester(focusRequester)
                // 焦点状态必须同步给 Activity：它决定 dispatchKeyEvent 是否放行给输入法。
                .onFocusChanged { state ->
                    onInputFocusChanged(state.isFocused)
                },
        )
}

/**
 * 软键盘输入的一个字符 → 核心按键码，按下后延迟松开（模拟敲击）。
 *
 * 输入法提交的是文本而不是 KeyEvent，所以要自己按「字符 → e.code 等价键码」转换。
 * 组合输入（拼音未上屏）时输入法会给带下划线的合成串，这里只处理单字符，
 * 合成串里出现多个字符（如选词后一次提交「你好」）就逐字符发。
 */
/**
 * 串行输入队列：**同一时刻只允许一次「按下-松开」在飞**。
 *
 * 🔴 2026-12-19：原来每个字符都立刻按下、60ms 后松开。快速输入时，
 * 第 2 个字符的「按下」会赶在第 1 个字符的「松开」之前到达，
 * 键盘矩阵每帧只扫一次 —— 同一个键「按下→按下→松开」，中间那次按下被吞，
 * 结果就是**输入 8 位只发出去 7 位**。
 *
 * 现在改成排队：队列里有待处理的字符时，上一个松开完成后才发下一个按下。
 * 60ms 间隔（按下与松开要落在不同帧）保留，但不再彼此重叠。
 */
private val keyQueue = ArrayDeque<Triple<String, Boolean, EmulatorController>>()
private var keyBusy = false

private fun enqueueCharacter(controller: EmulatorController, ch: Char) {
    val base = shiftedBase(ch)?.toString() ?: codeOfChar(ch) ?: return
    val code = if (base.length == 1) codeOfChar(base[0]) ?: return else base
    enqueueKeyTap(controller, code, needsShift(ch))
}

private fun enqueueKeyTap(controller: EmulatorController, code: String, withShift: Boolean) {
    keyQueue.addLast(Triple(code, withShift, controller))
    drainKeyQueue()
}

private fun drainKeyQueue() {
    if (keyBusy) return
    val next = keyQueue.removeFirstOrNull() ?: return
    keyBusy = true
    val (code, withShift, controller) = next
    if (withShift) controller.sendKey("ShiftLeft", true)
    controller.sendKey(code, true)
    // 键盘矩阵扫描每帧一次：按下与松开必须落在不同帧，否则矩阵里看不到。
    controller.simHandler.postDelayed({
        controller.sendKey(code, false)
        if (withShift) controller.sendKey("ShiftLeft", false)
        keyBusy = false
        drainKeyQueue()
    }, 60)
}

/** 字符 → 核心认识的按键码（浏览器 e.code 风格）。 */
private fun codeOfChar(ch: Char): String? = when (ch) {
    in 'a'..'z' -> "Key${ch.uppercaseChar()}"
    in 'A'..'Z' -> "Key$ch"
    in '0'..'9' -> "Digit$ch"
    ' ' -> "Space"
    '\n', '\r' -> "Enter"
    '.' -> "Period"
    ',' -> "Comma"
    '/' -> "Slash"
    '-' -> "Minus"
    '=' -> "Equal"
    ';' -> "Semicolon"
    '\'' -> "Quote"
    '[' -> "BracketLeft"
    ']' -> "BracketRight"
    '\\' -> "Backslash"
    '`' -> "Backquote"
    else -> null
}

/**
 * 这个字符是否需要按住 Shift 才能打出来（键位表里带 Shift 的那批符号）。
 *
 * 裕兴键盘的矩阵只记「哪一行哪一列按下」，不区分大小写——
 * 大写字母和上档符号都要配上 Shift 行（0 行 7 列）才有正确效果。
 */
private fun needsShift(ch: Char): Boolean = when (ch) {
    in 'A'..'Z' -> true
    '!', '@', '#', '$', '%', '^', '&', '*', '(', ')', '_', '+', '{', '}', '|',
    ':', '"', '<', '>', '?', '~' -> true
    else -> false
}

/**
 * 上档符号 → 对应的物理键位（Shift + 该键）。
 *
 * 输入法提交的是最终字符（比如「!」），核心矩阵要的是「Digit1 加 Shift」，
 * 所以这里先还原成物理键，再配 Shift。
 */
private fun shiftedBase(ch: Char): String? = when (ch) {
    '!' -> "1"
    '@' -> "2"
    '#' -> "3"
    '$' -> "4"
    '%' -> "5"
    '^' -> "6"
    '&' -> "7"
    '*' -> "8"
    '(' -> "9"
    ')' -> "0"
    '_' -> "Minus"
    '+' -> "Equal"
    '{' -> "BracketLeft"
    '}' -> "BracketRight"
    '|' -> "Backslash"
    ':' -> "Semicolon"
    '"' -> "Quote"
    '<' -> "Comma"
    '>' -> "Period"
    '?' -> "Slash"
    '~' -> "Backquote"
    else -> null
}

/** Keep the SurfaceView in the same composition when the window rotates. */
@Composable
private fun EmulatorWorkspace(
    modifier: Modifier,
    landscape: Boolean,
    screenAspect: Float,
    screen: @Composable () -> Unit,
    inputs: @Composable () -> Unit,
    panel: @Composable () -> Unit,
) {
    Layout(
        modifier = modifier.fillMaxWidth(),
        content = {
            Box { screen() }
            Box { inputs() }
            Box { panel() }
        },
    ) { children, bounds ->
        val width = bounds.maxWidth
        val height = bounds.maxHeight
        val inputBar = children[1].measure(Constraints(maxWidth = width, maxHeight = height / 2))
        val availableHeight = height - inputBar.height
        val screenAreaWidth = if (landscape) (width * 0.54f).roundToInt() else width
        val panelMinHeight = if (landscape) 0 else minOf(112.dp.roundToPx(), availableHeight / 2)
        val screenAreaHeight = availableHeight - panelMinHeight
        val screenWidth = minOf(screenAreaWidth, (screenAreaHeight * screenAspect).roundToInt())
        val screenHeight = minOf(screenAreaHeight, (screenWidth / screenAspect).roundToInt())
        val display = children[0].measure(Constraints.fixed(screenWidth, screenHeight))
        val controls = children[2].measure(
            if (landscape) Constraints.fixed(width - screenAreaWidth, availableHeight)
            else Constraints.fixed(width, availableHeight - screenHeight),
        )
        layout(width, height) {
            display.placeRelative((screenAreaWidth - screenWidth) / 2, 0)
            if (landscape) {
                controls.placeRelative(screenAreaWidth, 0)
                inputBar.placeRelative(0, availableHeight)
            } else {
                inputBar.placeRelative(0, screenHeight)
                controls.placeRelative(0, screenHeight + inputBar.height)
            }
        }
    }
}
