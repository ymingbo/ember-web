package com.ymingbo.ember

import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import kotlinx.coroutines.delay
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.drawBehind
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.ImageBitmap
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.platform.LocalContext
import android.graphics.BitmapFactory
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.layout.onGloballyPositioned
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.compose.foundation.gestures.detectTapGestures
import androidx.compose.foundation.layout.offset
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.foundation.text.BasicTextField
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.ui.text.input.KeyboardCapitalization
import androidx.compose.ui.text.input.KeyboardType
import androidx.compose.ui.text.input.ImeAction
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.text.font.FontStyle
import androidx.compose.foundation.layout.widthIn

/**
 * 控制面板 —— 分类与 Web 版侧边栏一致（先生 2026-12-18 要求）。
 *
 * Web 版 .sidebar 的 panel-title 顺序是：渲染 / 控制 / 机型卡带 / 声音 / 截图。
 * 外设（Modem/软驱/打印机/磁带）在 Web 版是各自独立的面板/弹窗，
 * 原生版把它们收进「外设」这个分类里。
 *
 * 所以原生版的标签顺序定为：
 *   渲染 · 控制 · 机型 · 外设（诊断已按先生要求移除）
 *
 * 布局形态：常驻在画面下方（**不是** ModalBottomSheet）。
 * 先生的要求是「下面的空间用来放控制面板」，展开着就能边看画面边调参数，
 * 不像底部弹窗那样把画面整个盖住。
 */

/**
 * 面板外框：暗底 + 细边 + 圆角，与顶栏底栏同一套机箱皮肤。
 *
 * 🔴 2026-12-19 先生指出「面板质感、阴影」不对。Web 版的 .panel 是三层叠加：
 *   · 底色   --bg-surface 上再盖一层 linear-gradient(180deg,#282f39,#222a33)
 *   · 边框   1px #353f46，但**上边缘更亮** #46515a —— 光从上方来
 *   · 立体感 --bevel: inset 0 1px rgba(255,255,255,.13)（上沿高光）
 *                     inset 0 -2px rgba(6,10,14,.44)（下沿暗压）
 * Compose 的 border 画不出 inset，所以拆成：底板 + 顶部 1px 高光线
 * + 底部 2px 暗线，三层叠出同样的「一片有厚度的金属板」观感。
 */
@Composable
private fun PanelCard(
    title: String,
    modifier: Modifier = Modifier,
    content: @Composable () -> Unit,
) {
    Column(
        modifier = modifier
            .fillMaxWidth()
            .clip(RoundedCornerShape(2.dp))
            /* 底板：Web 版 .panel 的上下渐变，上浅下深。 */
            .background(
                Brush.verticalGradient(listOf(Color(0xFF282F39), Color(0xFF222A33))),
                RoundedCornerShape(2.dp),
            )
            .border(1.dp, Color(0xFF353F46), RoundedCornerShape(2.dp))
            /* 上沿 1px 高光：inset 0 1px rgba(255,255,255,.13) */
            .drawBehind {
                drawLine(
                    color = Color(0x21FFFFFF),
                    start = Offset(0f, 0.5f),
                    end = Offset(size.width, 0.5f),
                    strokeWidth = 1f,
                )
            }
            /* 下沿 2px 暗压：inset 0 -2px rgba(6,10,14,.44) */
            .drawBehind {
                drawLine(
                    color = Color(0x700A0E0F),
                    start = Offset(0f, size.height - 1f),
                    end = Offset(size.width, size.height - 1f),
                    strokeWidth = 2f,
                )
            }
            .padding(horizontal = 10.dp, vertical = 8.dp),
    ) {
        /* 面板标题改用丝印样式：全大写 + 1.6px 字距 + 蚀刻阴影 +
           右侧「左实右淡」的渐隐分隔线（.panel-title::after）。
           原来只有一行灰字，没有分隔线，跟 Web 版差一截。 */
        SilkscreenTitle(title)
        Spacer(modifier = Modifier.height(9.dp))   /* .panel-title { margin: 0 0 9px } */
        content()
    }
}

/** 分段选择器：把一组互斥选项排成一行，选中项高亮。对应 Web 版的 <select>。 */
@Composable
private fun SegmentedRow(
    label: String,
    options: List<Pair<Int, String>>,
    current: Int,
    onPick: (Int) -> Unit,
) {
    Column(modifier = Modifier.padding(top = 6.dp)) {
        if (label.isNotEmpty()) {
            Text(text = label, color = MachineSkin.TextPrimary, fontSize = 11.sp)
        }
        Row(
            modifier = Modifier
                .fillMaxWidth()
                .padding(top = 4.dp)
                .clip(RoundedCornerShape(6.dp))
                .background(Color(0xFF2A323B)),
            horizontalArrangement = Arrangement.spacedBy(2.dp),
        ) {
            for ((value, text) in options) {
                val selected = value == current
                Box(
                    modifier = Modifier
                        .weight(1f)
                        /* 选中项用键帽形态（跟标签栏同一套），未选中透明。
                           这样「分段选择」和「一级标签」在视觉上是同一种交互。 */
                        .then(
                            if (selected) Modifier.keycap(radius = 5.dp)
                            else Modifier.clip(RoundedCornerShape(5.dp)),
                        )
                        .clickable { onPick(value) }
                        .padding(vertical = 7.dp),
                    contentAlignment = Alignment.Center,
                ) {
                    Text(
                        text = text,
                        color = Color(0xFFE9EFF5),
                        fontSize = 11.sp,
                        fontWeight = if (selected) FontWeight.SemiBold else FontWeight.Normal,
                        maxLines = 1,
                    )
                }
            }
        }
    }
}

/** 开关行：左侧标签 + 右侧拨动块。对应 Web 版 .switch。 */
@Composable
private fun ToggleRow(label: String, hint: String, on: Boolean, onChange: (Boolean) -> Unit) {
    Row(
        modifier = Modifier
            .fillMaxWidth()
            .padding(top = 8.dp)
            .clickable { onChange(!on) },
        verticalAlignment = Alignment.CenterVertically,
    ) {
        Column(modifier = Modifier.weight(1f)) {
            Text(text = label, color = MachineSkin.TextPrimary, fontSize = 11.sp)
            if (hint.isNotEmpty()) {
                Text(text = hint, color = MachineSkin.TextMuted, fontSize = 9.sp, maxLines = 2)
            }
        }
        Box(
            modifier = Modifier
                .width(38.dp)
                .height(20.dp)
                .clip(RoundedCornerShape(50))
                .background(if (on) MachineSkin.Accent.copy(alpha = 0.35f) else Color(0xFF3A434D))
                .border(
                    1.dp,
                    if (on) MachineSkin.Accent.copy(alpha = 0.7f) else MachineSkin.BorderSide,
                    RoundedCornerShape(50),
                ),
            contentAlignment = if (on) Alignment.CenterEnd else Alignment.CenterStart,
        ) {
            Box(
                modifier = Modifier
                    .padding(horizontal = 3.dp)
                    .size(14.dp)
                    .clip(RoundedCornerShape(50))
                    .background(if (on) MachineSkin.Accent else MachineSkin.TextMuted),
            )
        }
    }
}

/** 一行普通操作按钮（无选中态，点一次执行一次）。 */
/**
 * 一行按钮。第一个参数是按钮描述，后面是各自的回调。
 *
 * 🔴 2026-12-19 先生要求：
 *   ·「开机按钮随状态有颜色变化」→ 照 Web 版 .power-btn 四态配色
 *   ·「只有当有存档数据的时候，读档按钮才会亮」→ disabled 时压到 40% 透明
 *   ·「整个软件界面所有按钮的质感都要跟 web 版一致」→ 统一走 keycap 修饰符
 */
internal data class ActionButton(
    val label: String,
    val onClick: () -> Unit,
    val enabled: Boolean = true,
    /** 电源键的颜色态；非电源键给 null。 */
    val powerState: PowerState? = null,
)

/** 电源键四态（对应 Web 版 .power-btn.is-off / .is-ready / .is-on / .is-paused）。 */
internal enum class PowerState { Off, Ready, On, Paused }

@Composable
private fun ActionRow(vararg buttons: ActionButton) {
    var pressedIndex by remember { mutableStateOf(-1) }
    Row(
        modifier = Modifier.fillMaxWidth().padding(top = 8.dp),
        horizontalArrangement = Arrangement.spacedBy(5.dp),
    ) {
        buttons.forEachIndexed { idx, btn ->
            /* 按下视觉：translateY(1px)。Web 版注释强调「不改底边宽度」——
               高度恒定，旁边元素不会跳。这里用 offset 实现同样的 1dp 位移。 */
            val pressed = pressedIndex == idx
            Box(
                modifier = Modifier
                    .weight(1f)
                    .offset(y = if (pressed) 1.dp else 0.dp)
                    .keycap(pressed = pressed, enabled = btn.enabled)
                    /* 电源键的状态色：半透明叠在键帽渐变之上，
                       不实色覆盖 —— 实色会把键帽的高光暗部全盖掉，
                       立体感一没，轮廓就「涨」一圈。 */
                    .then(
                        if (btn.powerState != null) {
                            Modifier.background(
                                Brush.verticalGradient(
                                    when (btn.powerState) {
                                        PowerState.Off -> listOf(Color(0x4D1F6FEB), Color(0x4D1F6FEB))
                                        PowerState.Ready -> listOf(Color(0xBF1F6FEB), Color(0xBF1F6FEB))
                                        PowerState.On -> listOf(Color(0x8C3FDC72), Color(0x8C3FDC72))
                                        PowerState.Paused -> listOf(Color(0xB3238654), Color(0xB3238654))
                                    },
                                ),
                                RoundedCornerShape(2.dp),
                            )
                        } else {
                            Modifier
                        },
                    )
                    /* 用 press 交互自行记录按下态（点完立刻回落），
                       这样「按下变暗 + 下移 1dp」跟 Web 的 :active 一致。 */
                    .pointerInput(btn.enabled) {
                        if (!btn.enabled) return@pointerInput
                        detectTapGestures(
                            onPress = {
                                pressedIndex = idx
                                tryAwaitRelease()
                                pressedIndex = -1
                            },
                            onTap = { btn.onClick() },
                        )
                    }
                    .padding(horizontal = 4.dp, vertical = 7.dp),
                contentAlignment = Alignment.Center,
            ) {
                Text(
                    text = btn.label,
                    color = Color(0xFFE9EFF5),
                    fontSize = 12.sp,
                    fontWeight = FontWeight.SemiBold,
                    letterSpacing = 0.3.sp,
                    maxLines = 1,
                )
            }
        }
    }
}

/**
 * 渲染面板（对应 Web 版 .panel「渲染」）。
 *
 * Web 版有三项：渲染模式 / 画面色彩 / 场频。
 * 原生版：
 *   · 扫描线 —— 2D 路径的暗纹效果
 *   · 3D 电视 —— GLES2 完整 pass 链（外壳网格 + 辉光 + 扫描线），
 *     与网页版 tvRenderer 同一套管线
 */
@Composable
internal fun RenderPanel(
    controller: EmulatorController,
    colorMode: Int,
    onColorMode: (Int) -> Unit,
    scanlines: Boolean,
    onScanlines: (Boolean) -> Unit,
    use3d: Boolean,
    onUse3d: (Boolean) -> Unit,
) {
    PanelCard(title = "渲染", modifier = Modifier.padding(top = 0.dp)) {
        /* 🔴 2026-12-19 先生要求「画面色彩做成一个循环切换的按钮，点击后在
           彩色、绿色、黑白之间循环切换，节省版面」。
         *
         * 原来是一排三个分段按钮（占满一整行宽度）。改成单颗按钮：
         * 点一次 彩色→绿屏→黑白→彩色，按钮上直接显示**当前**是哪种，
         * 右侧小字提示「点击循环」。横向只占一行的一半，省下的空间留给别的设置。
         *
         * 为什么显示「当前」而不是「下一个」：这是状态按钮不是动作按钮 ——
         * 用户扫一眼就知道画面正处在哪种色彩，不用担心点错。
         */
        val colorIndex = colorMode.coerceIn(0, 2)
        val colorLabel = listOf("彩色", "绿屏", "黑白")[colorIndex]
        Row(
            modifier = Modifier.fillMaxWidth().padding(top = 6.dp),
            verticalAlignment = Alignment.CenterVertically,
        ) {
            Text("画面色彩", color = MachineSkin.TextPrimary, fontSize = 12.sp,
                modifier = Modifier.weight(1f))
            var colorPressed by remember { mutableStateOf(false) }
            Box(
                modifier = Modifier
                    .offset(y = if (colorPressed) 1.dp else 0.dp)
                    .keycap(pressed = colorPressed, radius = 4.dp)
                    .pointerInput(colorIndex) {
                        detectTapGestures(
                            onPress = {
                                colorPressed = true
                                tryAwaitRelease()
                                colorPressed = false
                            },
                            // 三档循环：0→1→2→0
                            onTap = { onColorMode((colorIndex + 1) % 3) },
                        )
                    }
                    .padding(horizontal = 14.dp, vertical = 6.dp),
                contentAlignment = Alignment.Center,
            ) {
                Row(verticalAlignment = Alignment.CenterVertically) {
                    /* 色块：一眼看出当前是哪种（彩=三色渐变 / 绿=磷光绿 / 灰=灰白）。 */
                    Box(
                        modifier = Modifier
                            .size(10.dp)
                            .clip(RoundedCornerShape(2.dp))
                            .background(
                                when (colorIndex) {
                                    0 -> Brush.horizontalGradient(
                                        listOf(Color(0xFFE04A4A), Color(0xFF4AD07A), Color(0xFF4A8CE0)),
                                    )
                                    1 -> Brush.horizontalGradient(
                                        listOf(Color(0xFF1F6B33), Color(0xFF5BE08A)),
                                    )
                                    else -> Brush.horizontalGradient(
                                        listOf(Color(0xFF6E7176), Color(0xFFCFD2D6)),
                                    )
                                },
                            ),
                    )
                    Spacer(Modifier.width(6.dp))
                    Text(colorLabel, color = Color(0xFFE9EFF5), fontSize = 12.sp,
                        fontWeight = FontWeight.SemiBold)
                    Spacer(Modifier.width(4.dp))
                    Text("▸", color = MachineSkin.TextMuted, fontSize = 10.sp)
                }
            }
        }
        ToggleRow(
            label = "扫描线",
            hint = "模拟 CRT 的隔行暗纹",
            on = scanlines,
            onChange = onScanlines,
        )
        ToggleRow(
            label = "3D 电视",
            hint = "带外壳的立体电视机（与网页版同一套渲染管线）",
            on = use3d,
            onChange = onUse3d,
        )
        /* 3D 状态直显已移除（2026-12-19 先生要求）：调试信息不留在界面上。
           状态与失败原因仍经 report3d 打进 logcat。 */
    }
}

/**
 * 控制面板（对应 Web 版 .panel「控制」）。
 *
 * Web 版是：电源 / 复位 / 暂停 / 存档 / 读档。
 * 原生版按核心真实存在的 JNI 接口来配：电源（nativePowerOn/Off）、
 * 复位（nativeReset）、存档 / 读档（nativeSaveState/LoadState）。
 * ⚠️ 没有静音接口，所以不做「静音」按钮 —— 不造不存在的功能。
 */
@Composable
internal fun ControlPanel(
    controller: EmulatorController,
    stateNote: String,
    onStateNote: (String) -> Unit,
) {
    // 🔴 2026-12-19 先生要求：电源按钮文案改为「开机 / 关机」（原来叫通电/断电）。
    // 同时让按钮状态跟真实电源走：外部（换机型、载入卡带）改变了电源时也能同步上，
    // 否则按钮会显示与实际相反的文案。
    var powered by remember { mutableStateOf(controller.isPoweredOn) }
    /* 存档存在与否也要进 State：controller.hasSavedState 是普通 getter，
       不放进 State 的话「点了存档、读档按钮依旧不亮」—— Compose 不知道要重组。 */
    var canLoadUi by remember { mutableStateOf(controller.hasSavedState()) }
    /* 暂停态和「有没有机器」同样要进 State，否则按钮文字和禁用态不刷新。
       暂停是用户动作，500ms 轮询够快（Web 版是事件驱动，安卓这边低频同步即可）。 */
    var paused by remember { mutableStateOf(controller.isPaused) }
    var hasMachine by remember { mutableStateOf(controller.hasMachine) }
    LaunchedEffect(Unit) {
        while (true) {
            /* 🔴 2026-12-19：三个 State 原来每 500ms 无条件赋值，
             * 无谓地触发重组（这块面板在页面里是常驻的，重组会连带动到父级布局）。
             * 和 canLoadUi 一样改成「值变才写」。
             * 注意这里是**双向同步**：换机型/换卡带时控制器会把存档作废，
             * 界面上的读档键要跟着熄灭，不能只置 true 不置 false。 */
            val p = controller.isPoweredOn
            if (powered != p) powered = p
            val ps = controller.isPaused
            if (paused != ps) paused = ps
            val hm = controller.hasMachine
            if (hasMachine != hm) hasMachine = hm
            val saved = controller.hasSavedState()
            if (saved != canLoadUi) canLoadUi = saved
            kotlinx.coroutines.delay(500L)
        }
    }
    PanelCard(title = "控制") {
        /* 🔴 2026-12-19 先生要求：关机 / 复位 / 存档 / 读档 四键「占了两行位置，
         * 合并到一行」。原来拆成两行（开关机+复位 / 存档+读档），
         * 每行两个键被拉得很宽，既浪费纵向空间又显得笨重。
         * 现在一行四键等分 —— 键变窄了反而更接近 Web 版 .btn 的观感
         * （Web 版 .machine-controls 用 grid 等分，padding-inline 收到 4px）。 */
        /* 五键一行：开机|关机 / 暂停|继续 / 复位 / 存档 / 读档
         *
         * 🔴 2026-12-19 先生指出「开机关机按钮似乎和暂停冲突了，少了一个暂停按钮」——
         * 确实少了。Web 版控制面板第一行本来就是三颗：
         *   .power-btn（开机/关机）+ 暂停/继续 + 复位（App.tsx:1160-1184）
         * 安卓之前把「开机/关机」和「复位」拼在一行、把暂停整个漏掉，
         * 于是用户只能靠关电源来「停下」，还以为关机把机器暂停了。
         *
         * 现在五键等分：多一个键，每个键宽度约 1/5 屏 —— 四键时约 1/4，
         * 字 12sp 在 360dp 屏上每键约 68dp，容得下两个字。
         */
        /* 🔴 2026-12-19 先生报「好像无法存档了」——根因就在这一行。
         *
         * 原来是 `val canLoad = controller.hasSavedState()`：组合时读一次普通 getter，
         * 点「存档」成功后**没有任何 State 变化**，Compose 不会重组，
         * 于是这个值永远停在组合那一刻的 false —— 读档键一直灰着，
         * 用户看到的现象就是「存了但用不了 = 无法存档」。
         *
         * 现在改读上面 500ms 轮询出来的 State（canLoadNote 由 canLoadUi 承载），
         * 存档成功 → State 变更 → 重组 → 读档键亮。
         *
         * 存档的语义跟 Web 版一致：**只存内存、不落盘**，刷新/退出即失效
         * （App.tsx:301「存档字节块通常几百 KB，刷新页面即失效」）。
         * 所以这里不做持久化，也不该指望重启 App 还在。 */
        val canLoad = canLoadUi
        ActionRow(
            ActionButton(
                label = if (powered) "关机" else "开机",
                powerState = if (powered) PowerState.On else PowerState.Off,
                enabled = hasMachine,
                onClick = {
                    val next = !powered
                    if (next) controller.powerOn() else controller.powerOff()
                    powered = next
                    onStateNote(if (next) "已开机" else "已关机")
                },
            ),
            ActionButton(
                label = if (paused) "继续" else "暂停",
                powerState = if (paused) PowerState.Paused else null,
                /* Web 版：disabled={!running} —— 没在跑就无所谓暂停。 */
                enabled = powered && hasMachine,
                onClick = {
                    if (paused) controller.resume() else controller.pause()
                    paused = !paused
                    onStateNote(if (paused) "已暂停" else "已继续")
                },
            ),
            ActionButton(
                label = "复位",
                enabled = powered,
                onClick = {
                    controller.reset()
                    onStateNote("已复位")
                },
            ),
            ActionButton(
                label = "存档",
                enabled = powered,
                onClick = {
                    val ok = controller.saveState()
                    /* 直接写 State，不必等下一轮 500ms 轮询 —— 点了就要立刻亮。 */
                    if (ok) canLoadUi = true
                    /* 🔴 「请先关闭 Modem 再存档」是核心的合理限制（yuxing.cpp:282），
                       不是故障 —— 给用户**可执行的指引**，而不是干巴巴一句失败。
                       modem 开着时裕兴存档必然被拒，因为连接状态不可序列化。 */
                    val reason = controller.lastSaveError
                    onStateNote(
                        /* 🔴 2026-12-19 先生要求「文案跟 web 版对齐，只显示一行」。
                         *
                         * Web 版 handleSaveState（App.tsx:765/767）就两种：
                         *   成功 → showNotice('已存档', 'ok')
                         *   失败 → showNotice(error.message, 'warn')   ← **直接透出原文**
                         * 不做任何改写、不补指引。我之前擅自扩写成
                         * 「存档需要先关 Modem：到「调制解调器」面板拨下电源开关，
                         *   存完再打开即可」—— 比 Web 版长一倍，还被折成两行。
                         * 现在恢复：直接显示核心原文「请先关闭 Modem 再存档」。
                         * 读档同理（App.tsx:777/779：已恢复存档 / error.message）。 */
                        when {
                            ok -> "已存档"
                            reason.isNotBlank() -> reason
                            else -> "存档失败"
                        },
                    )
                },
            ),
            ActionButton(
                label = "读档",
                enabled = powered && canLoad,
                onClick = {
                    /* 照 Web 版 App.tsx:777/779：
                       成功「已恢复存档」，失败透出核心原文。 */
                    onStateNote(
                        if (controller.loadState()) {
                            "已恢复存档"
                        } else {
                            controller.lastSaveError.ifBlank { "读档失败" }
                        },
                    )
                },
            ),
        )
        if (stateNote.isNotEmpty()) {
            Text(
                text = stateNote,
                color = MachineSkin.TextMuted,
                fontSize = 10.sp,
                modifier = Modifier.padding(top = 6.dp),
            )
        }
    }
}

/* 2026-12-18 先生要求：四个外设从「外设」二级标签提为一级标签后，
 * PeripheralPanelHost 这个二级容器就没有存在意义了，已整体移除。
 * 各面板直接由 ControlPanelHost 的 when 分支渲染。 */

/**
 * 控制面板外壳：一级分类标签 + 对应内容，常驻在画面下方。
 *
 * 用 Column + verticalScroll 而不是 ModalBottomSheet：
 *   · 先生要「下面的空间用来放控制面板」，弹窗会把画面整个盖住，违背意图
 *   · 面板高度固定（约 240dp），内容多时内部滚动，绝不挤压上方画面
 */
@Composable
internal fun ControlPanelHost(
    modifier: Modifier = Modifier,
    controller: EmulatorController,
    modemUi: ModemUiState,
    /* 🔴 2026-12-19：modem 的动作回调走显式参数，不再塞进 ModemUiState。
     * 原因见 PeripheralPanels.kt 里 ModemPanel 的注释：
     * State 里带 lambda 字段 → 每次 copy 都新建 lambda → equals 恒为 false
     * → 每秒 10 次全页重组；而直接删掉又会让人以为功能坏了。
     * 显式参数两全：回调稳定、State 纯粹。 */
    onToggleModemPower: (Boolean) -> Unit,
    peripheralRevision: Long,
    tab: String,
    onTab: (String) -> Unit,
    colorMode: Int,
    onColorMode: (Int) -> Unit,
    scanlines: Boolean,
    onScanlines: (Boolean) -> Unit,
    use3d: Boolean,
    onUse3d: (Boolean) -> Unit,
    stateNote: String,
    onStateNote: (String) -> Unit,
    onPickMachine: (MachineEntry) -> Unit,
    /** 点「浏览」时由上层弹系统文件选择器。 */
    onBrowseLocalRom: () -> Unit = {},
    /** 当前运行的 ROM 显示名与来源（上层轮询 controller 字段后传入）。 */
    currentRomName: String = "",
    currentRomFromLocal: Boolean = false,
    /** 一级标签栏实测高度（px）：上层用它算标签栏下沿，把 toast 贴在下面。 */
    onTabBarHeight: (Float) -> Unit = {},
) {
    val context = LocalContext.current
    var machines by remember(controller) { mutableStateOf<List<MachineEntry>>(emptyList()) }
    var floppyCatalog by remember(controller) { mutableStateOf<List<BuiltinFloppy>>(emptyList()) }
    var modemLogo by remember(context) { mutableStateOf<ImageBitmap?>(null) }
    LaunchedEffect(controller, context) {
        machines = withContext(Dispatchers.IO) {
            MachineEntry.load(controller).also { MachineEntry.rememberLabels(it) }
        }
        floppyCatalog = withContext(Dispatchers.IO) { BuiltinFloppy.load(controller) }
        modemLogo = withContext(Dispatchers.IO) {
            runCatching {
                context.assets.open("yuxing-modem-logo.png").use { stream ->
                    BitmapFactory.decodeStream(stream)?.asImageBitmap()
                }
            }.getOrNull()
        }
    }

    /* 一级分类标签（2026-12-18 先生要求）。
     *
     * 原先把四个外设塞进「外设」这个二级标签里，多一层点击才能碰到软驱。
     * 现在全部**提为一级标签**，顺序按先生指定的：
     *   机型 · 控制 · 软驱 · modem · 磁带 · 打印机
     *
     * 🔴 modem 不是所有机型都有 —— 这条逻辑 Web 版本来就有，之前没移植过来。
     * 依据 hooks/useEmulator.ts:688：
     *   setHasLocalModem((machine === 'yuxing98' || machine === 'yuxingf')
     *                    && instance.hasYuxingModem());
     *
     * 只有裕兴 98 型和 F 型整机带 modem 接口，其它机型（步步高、小霸王、
     * 学习机、卡带）根本没有这个硬件，显示了也点不出任何东西。
     */
    val machine = controller.currentMachineId
    val hasModem = machine == "yuxing98" || machine == "yuxingf"

    val tabs = buildList {
        add("machine" to "机型")
        add("control" to "控制")
        add("floppy" to "软驱")
        if (hasModem) add("modem" to "调制解调器")
        add("tape" to "磁带")
        add("printer" to "打印机")
    }

    /* 切换机型后标签数会变。若当前停在 modem 而新机型不支持，
     * 必须自动挪到「软驱」，否则 tab 指向一个不存在的分支 → 内容区空白。 */
    LaunchedEffect(hasModem) {
        if (!hasModem && tab == "modem") onTab("floppy")
    }
    Column(modifier = modifier.fillMaxWidth().padding(horizontal = 8.dp)) {
        /* 一级分类标签条。
         *
         * 🔴 从 3 个标签变成最多 6 个（机型/控制/软驱/modem/磁带/打印机），
         * 原来每个用 weight(1f) 均分：手机宽度 411dp 减去边距后，6 个标签
         * 每个约 63dp，而"打印机"三个字在 11sp 下约 33dp + 内边距就快贴边了，
         * 挤成一排很难看。
         *
         * 改成 **按内容自适应宽度 + 横向滚动**：
         *   · 标签少时（非裕兴机型只有 5 个）自然排开，不会留大片空白
         *   · 标签多或屏窄时可横向滑，字号不用缩，点按目标也够大
         */
        /* 诊断行已移除（2026-12-19 先生要求）：调试阶段用来核对画面实际尺寸的
           常驻小字，功能定稿后不该留在界面里。布局诊断仍会打进 logcat
           （EmulatorSurfaceView.report3d），排查时看日志即可。 */
        /* 🔴 2026-12-19 先生要求「包括顶栏和面板标签的悬浮感」都要跟 Web 版一致。
         *
         * 原来这条标签栏是一块纯色 + 一条描边的平板，跟顶栏的悬浮质感不配套。
         * 现在：
         *   ① 整条走 floatingCard —— 和顶栏同一套双层投影 + 顶部内高光，
         *      看起来是浮在点阵背板上的另一块铭牌
         *   ② 选中项做成「凸起的键帽」（keycap），未选中项透明 ——
         *      物理开关的选中就是「按下去留在里面」，键帽形态正好表达这个
         */
        Row(
            modifier = Modifier
                .fillMaxWidth()
                .floatingCard(radius = 8.dp)
                .background(MachineSkin.Panel, RoundedCornerShape(8.dp))
                .border(
                    width = 1.dp,
                    brush = Brush.verticalGradient(
                        listOf(MachineSkin.BorderTop, MachineSkin.BorderSide, MachineSkin.BorderSide),
                    ),
                    shape = RoundedCornerShape(8.dp),
                )
                .padding(horizontal = 4.dp, vertical = 4.dp)
                /* 高度上报给上层：toast 需要「标签栏下沿」这个 y 坐标（2026-12-19 先生要求）。 */
                .onGloballyPositioned { coords -> onTabBarHeight(coords.size.height.toFloat()) }
                .horizontalScroll(rememberScrollState()),
            horizontalArrangement = Arrangement.spacedBy(2.dp),
        ) {
            for ((key, label) in tabs) {
                val selected = tab == key
                Box(
                    modifier = Modifier
                        .then(
                            if (selected) {
                                /* 选中：实键帽 + 略微内缩的 1dp 位移，像被按下去留在里面。 */
                                Modifier.keycap(radius = 6.dp)
                            } else {
                                Modifier
                                    .clip(RoundedCornerShape(6.dp))
                                    .background(Color.Transparent)
                            },
                        )
                        .clickable { onTab(key) }
                        .padding(horizontal = 12.dp, vertical = 6.dp),
                    contentAlignment = Alignment.Center,
                ) {
                    Text(
                        text = label,
                        color = if (selected) Color(0xFFE9EFF5) else MachineSkin.TextMuted,
                        fontSize = 11.sp,
                        fontWeight = if (selected) FontWeight.SemiBold else FontWeight.Normal,
                        maxLines = 1,
                    )
                }
            }
        }
        // 内容区：**吃满剩余高度**，内容超出时才滚动。
        //
        // 🔴 2026-12-18 先生要求「整个面板下面还空出许多面积，应该填满手机屏幕
        // 下面区域，如果空间不够再触发滚动」。原来固定 210dp，屏幕高一点就
        // 在面板底下留一条空白。现在改成 weight(1f) 把剩余空间全吃下来，
        // 内容少时就是一块空面板（视觉上填满），内容多时才在内部滚动。
        Column(
            modifier = Modifier
                .fillMaxWidth()
                .weight(1f)
                .padding(top = 6.dp)
                .verticalScroll(rememberScrollState()),
        ) {
            androidx.compose.runtime.key(peripheralRevision) {
            when (tab) {
                // 「控制」= Web 版的「渲染」+「控制」两块合起来。
                "control" -> Column {
                    ControlPanel(controller, stateNote, onStateNote)
                    Spacer(modifier = Modifier.height(8.dp))
                    RenderPanel(controller, colorMode, onColorMode, scanlines, onScanlines, use3d, onUse3d)
                    Spacer(modifier = Modifier.height(8.dp))
                    CheatPanel(controller)
                }
                "machine" -> Column {
                    PanelCard(title = "机型 / 卡带") {
                        Column(modifier = Modifier.padding(top = 6.dp)) {
                            MachinePicker(
                                entries = machines,
                                controller = controller,
                                onPicked = onPickMachine,
                                onBrowseLocal = onBrowseLocalRom,
                                currentRomName = currentRomName,
                                currentFromLocal = currentRomFromLocal,
                            )
                        }
                    }
                    Spacer(modifier = Modifier.height(8.dp))
                    SlotPanel(controller)
                }
                /* 四个外设各自独占一级标签，不再套二级标签。
                 * 每个都用 PanelCard 包一层，保持与其它分类一致的机箱皮肤。 */
                "floppy" -> PanelCard(title = "软驱") { FloppyPanel(controller, floppyCatalog) }
                "modem" -> PanelCard(title = "调制解调器") { ModemPanel(modemUi, modemLogo, onToggleModemPower) }
                "tape" -> PanelCard(title = "磁带") { TapePanel(controller) }
                "printer" -> PanelCard(title = "打印机") { PrinterPanel(controller) }
            }
            }
        }
    }
}


/**
 * 金手指面板：输入 NES Game Genie 码（6 或 8 位字母），加进本机型的金手指表。
 *
 * 与 Web 版 w3.17.26 的「金手指」面板对齐：同一行内是输入框 + 添加 + 清空 + 计数。
 * 实际生效走共享 C API（ember_cheat_add_game_genie），Web 与安卓是同一套核心逻辑。
 */
@Composable
internal fun CheatPanel(controller: EmulatorController) {
    var code by remember { mutableStateOf("") }
    var notice by remember { mutableStateOf("") }
    var total by remember { mutableIntStateOf(0) }

    /* 计数要跟着核心走：添加/清空后同步一次即可（低频操作，不需要轮询）。 */
    fun refreshTotal() {
        total = controller.cheatCount()
    }

    PanelCard(title = "金手指") {
        Row(
            modifier = Modifier.fillMaxWidth().padding(top = 6.dp),
            verticalAlignment = Alignment.CenterVertically,
            horizontalArrangement = Arrangement.spacedBy(5.dp),
        ) {
            /* Web 版 .cheat-input { flex: 1 1 0; min-width: 0 } —
               输入框占满剩余宽度，两个键帽固定最小 44dp，不许被挤扁。 */
            BasicTextField(
                value = code,
                onValueChange = { text ->
                    /* Game Genie 码只有字母与数字，统一大写便于用户核对。 */
                    code = text.uppercase().filter { it.isLetterOrDigit() }.take(12)
                },
                singleLine = true,
                textStyle = androidx.compose.ui.text.TextStyle(
                    color = MachineSkin.TextPrimary,
                    fontSize = 12.sp,
                    fontFamily = FontFamily.Monospace,
                    letterSpacing = 0.5.sp,
                    textAlign = TextAlign.Start,
                ),
                keyboardOptions = KeyboardOptions(
                    capitalization = KeyboardCapitalization.Characters,
                    autoCorrect = false,
                    keyboardType = KeyboardType.Ascii,
                    imeAction = ImeAction.Done,
                ),
                modifier = Modifier
                    .weight(1f)
                    .height(28.dp)
                    .clip(RoundedCornerShape(3.dp))
                    .background(Color(0xFF12171D))
                    .border(1.dp, Color(0xFF39414A), RoundedCornerShape(3.dp))
                    .padding(horizontal = 8.dp, vertical = 5.dp),
                decorationBox = { inner ->
                    Box(
                        modifier = Modifier.fillMaxSize(),
                        contentAlignment = Alignment.CenterStart,
                    ) {
                        if (code.isEmpty()) {
                            Text(
                                text = "Game Genie 码",
                                color = MachineSkin.TextMuted,
                                fontSize = 11.sp,
                            )
                        }
                        inner()
                    }
                },
            )
            /* 键帽：照 ActionRow 的键帽样式，但宽度不抢输入框（Web 版 .btn-compact
               min-width:44px; flex:0 0 auto）。 */
            CompactKeycap("添加", enabled = code.isNotEmpty()) {
                val text = code.trim()
                if (text.isNotEmpty()) {
                    if (controller.addGameGenieCheat(text)) {
                        code = ""
                        notice = "已添加 $text"
                    } else {
                        notice = "金手指码无效"
                    }
                    refreshTotal()
                }
            }
            CompactKeycap("清空", enabled = total > 0) {
                controller.clearCheats()
                refreshTotal()
                notice = "已清空"
            }
        }
        Row(
            modifier = Modifier.fillMaxWidth().padding(top = 6.dp),
            verticalAlignment = Alignment.CenterVertically,
        ) {
            Text(
                text = if (total > 0) "$total 项" else "无",
                color = MachineSkin.TextMuted,
                fontSize = 11.sp,
            )
            if (notice.isNotEmpty()) {
                Text(
                    text = notice,
                    color = MachineSkin.TextMuted,
                    fontSize = 11.sp,
                    modifier = Modifier.padding(start = 8.dp),
                )
            }
        }
    }
}

/** 紧凑键帽按钮（Web: .btn.btn-compact，minWidth 44dp，不参与 weight 平分）。 */
@Composable
private fun CompactKeycap(label: String, enabled: Boolean = true, onClick: () -> Unit) {
    var pressed by remember { mutableStateOf(false) }
    Box(
        modifier = Modifier
            .widthIn(min = 44.dp)
            .height(28.dp)
            .offset(y = if (pressed) 1.dp else 0.dp)
            .keycap(pressed = pressed, enabled = enabled)
            .pointerInput(enabled) {
                if (!enabled) return@pointerInput
                detectTapGestures(
                    onPress = {
                        pressed = true
                        tryAwaitRelease()
                        pressed = false
                    },
                    onTap = { onClick() },
                )
            }
            .padding(horizontal = 10.dp),
        contentAlignment = Alignment.Center,
    ) {
        Text(
            text = label,
            color = Color(0xFFE9EFF5),
            fontSize = 12.sp,
            fontWeight = FontWeight.SemiBold,
            maxLines = 1,
        )
    }
}

/**
 * 扩展槽面板：按当前机型列出全部扩展槽，每个槽一个下拉框。
 *
 * 与 Web 版 w3.17.29 的「扩展槽」面板对齐：下拉里是「空 / 内置卡 / ROM 卡 /
 * 选择卡 ROM…」。数据来自共享 C API（ember_list_slots 的 JSON），
 * 与 Web 是同一套核心逻辑。
 */
internal data class SlotChoiceView(
    val kind: String,
    val card: String?,
    val file: String?,
    val name: String,
)

internal data class SlotRowView(
    val slot: Int,
    /** 槽里插着的卡：结构与上游 api::SlotCardInfo 一致的嵌套对象；空槽为 null */
    val card: SlotChoiceView?,
    val acceptsRomCards: Boolean,
    val choices: List<SlotChoiceView>,
)

private fun parseCardInfo(o: org.json.JSONObject): SlotChoiceView = SlotChoiceView(
    kind = o.optString("kind", ""),
    card = o.optString("card", "").ifEmpty { null },
    file = o.optString("file", "").ifEmpty { null },
    name = o.optString("name", ""),
)

private fun parseSlotRows(json: String): List<SlotRowView> = runCatching {
    val array = org.json.JSONArray(json)
    (0 until array.length()).map { i ->
        val item = array.getJSONObject(i)
        val choices = item.optJSONArray("choices") ?: org.json.JSONArray()
        SlotRowView(
            slot = item.getInt("slot"),
            card = item.optJSONObject("card")?.let { parseCardInfo(it) },
            acceptsRomCards = item.optBoolean("acceptsRomCards", false),
            choices = (0 until choices.length()).map { j -> parseCardInfo(choices.getJSONObject(j)) },
        )
    }
}.getOrDefault(emptyList())

@Composable
internal fun SlotPanel(controller: EmulatorController) {
    var rows by remember { mutableStateOf<List<SlotRowView>>(emptyList()) }
    var notice by remember { mutableStateOf("") }
    var pendingSlot by remember { mutableStateOf(-1) }

    /* 读槽位走模拟线程：post 到模拟线程执行，回写 State。
       ⚠️ 注意 hasSlots()/listSlotsJson() 内部**不能**用 call{}：
       那会把任务 post 回同一个模拟线程再 latch.await()，等于模拟线程等自己 → 永久死锁。
       这两个接口已改为直接读原生，详见 EmulatorController 里的说明。 */
    fun refresh() {
        controller.post {
            val next = if (controller.hasSlots()) parseSlotRows(controller.listSlotsJson()) else emptyList()
            if (next != rows) rows = next
        }
    }

    /* 机型切换后槽位清单会变：低频轮询即可（和面板其它状态一致）。 */
    LaunchedEffect(controller) {
        refresh()
        while (true) {
            kotlinx.coroutines.delay(800L)
            refresh()
        }
    }

    val composeContext = LocalContext.current
    val cardRomPicker = androidx.activity.compose.rememberLauncherForActivityResult(
        androidx.activity.result.contract.ActivityResultContracts.OpenDocument(),
    ) { uri ->
        if (uri == null) return@rememberLauncherForActivityResult
        val slot = pendingSlot
        if (slot < 0) return@rememberLauncherForActivityResult
        val bytes = runCatching {
            composeContext.contentResolver.openInputStream(uri)?.use { it.readBytes() }
        }.getOrNull()
        val name = uri.lastPathSegment?.substringAfterLast('/') ?: "card.rom"
        if (bytes == null) {
            notice = "卡 ROM 读取失败"
            return@rememberLauncherForActivityResult
        }
        if (controller.importCardRom(name, bytes)) {
            if (controller.insertCardFile(slot, name)) notice = "槽 $slot：已插 $name（重启后生效）" else notice = "插卡失败"
        } else {
            notice = "卡 ROM 导入失败"
        }
        refresh()
    }

    if (rows.isEmpty()) return

    PanelCard(title = "扩展槽") {
        Column(modifier = Modifier.padding(top = 6.dp)) {
            rows.forEach { row ->
                Row(
                    modifier = Modifier.fillMaxWidth().padding(top = 6.dp),
                    verticalAlignment = Alignment.CenterVertically,
                    horizontalArrangement = Arrangement.spacedBy(8.dp),
                ) {
                    Text(
                        text = "槽 ${row.slot}",
                        color = MachineSkin.TextMuted,
                        fontSize = 12.sp,
                        fontWeight = FontWeight.SemiBold,
                        modifier = Modifier.width(44.dp),
                    )
                    var expanded by remember { mutableStateOf(false) }
                    val current = row.card?.name ?: "空"
                    Box(modifier = Modifier.weight(1f)) {
                        Row(
                            modifier = Modifier
                                .fillMaxWidth()
                                .height(30.dp)
                                .background(
                                    Brush.verticalGradient(listOf(Color(0xFF39424B), Color(0xFF2A323A))),
                                    RoundedCornerShape(4.dp),
                                )
                                .border(1.dp, Color(0xFF3A4852), RoundedCornerShape(4.dp))
                                .clickable { expanded = true }
                                .padding(horizontal = 10.dp),
                            verticalAlignment = Alignment.CenterVertically,
                        ) {
                            Text(
                                text = current,
                                color = if (row.card == null) Color(0xFF8A94A0) else Color(0xFFECF1F6),
                                fontSize = 12.sp,
                                fontWeight = if (row.card == null) FontWeight.Normal else FontWeight.SemiBold,
                                fontStyle = if (row.card == null) FontStyle.Italic else FontStyle.Normal,
                                maxLines = 1,
                                overflow = TextOverflow.Ellipsis,
                                modifier = Modifier.weight(1f),
                            )
                            Text("▾", color = Color(0xFFA9B3BC), fontSize = 11.sp)
                        }
                        androidx.compose.material3.DropdownMenu(
                            expanded = expanded,
                            onDismissRequest = { expanded = false },
                            modifier = Modifier
                                .background(Color(0xFF232A32))
                                .widthIn(min = 200.dp, max = 300.dp),
                        ) {
                            androidx.compose.material3.DropdownMenuItem(
                                text = { Text("空", color = Color(0xFFECF1F6), fontSize = 12.sp) },
                                onClick = {
                                    expanded = false
                                    if (row.card != null) {
                                        if (controller.removeCard(row.slot)) notice = "槽 ${row.slot}：已卸卡（重启后生效）"
                                        refresh()
                                    }
                                },
                            )
                            row.choices.forEach { choice ->
                                val selected = (choice.kind == "builtin" && choice.card == row.card?.card) ||
                                    (choice.kind == "rom" && choice.file == row.card?.file)
                                androidx.compose.material3.DropdownMenuItem(
                                    text = {
                                        Text(
                                            choice.name,
                                            color = if (selected) Color(0xFFFFC857) else Color(0xFFECF1F6),
                                            fontSize = 12.sp,
                                        )
                                    },
                                    onClick = {
                                        expanded = false
                                        val ok = if (choice.kind == "rom" && choice.file != null)
                                            controller.insertCardFile(row.slot, choice.file)
                                        else if (choice.card != null)
                                            controller.insertCard(row.slot, choice.card)
                                        else false
                                        notice = if (ok) "槽 ${row.slot}：已插 ${choice.name}（重启后生效）" else "插卡失败"
                                        refresh()
                                    },
                                )
                            }
                            if (row.acceptsRomCards) {
                                androidx.compose.material3.DropdownMenuItem(
                                    text = { Text("选择卡 ROM…", color = Color(0xFFECF1F6), fontSize = 12.sp) },
                                    onClick = {
                                        expanded = false
                                        pendingSlot = row.slot
                                        cardRomPicker.launch(arrayOf("application/octet-stream", "*/*"))
                                    },
                                )
                            }
                        }
                    }
                }
            }
            if (notice.isNotEmpty()) {
                Text(
                    text = notice,
                    color = MachineSkin.TextMuted,
                    fontSize = 11.sp,
                    modifier = Modifier.padding(top = 6.dp),
                )
            }
        }
    }
}
