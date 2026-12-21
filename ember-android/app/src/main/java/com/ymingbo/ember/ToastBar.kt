package com.ymingbo.ember

import androidx.compose.foundation.clickable
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.shadow
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp

/**
 * 悬浮提示条 —— 照搬 Web 版 `App.tsx:1048` 的 `renderError` toast。
 *
 * 🔴 2026-12-19 先生指出「这种警告和提示信息根本不用管顶栏那个指示灯，
 * 你看看 web 版逻辑是什么，照搬」。查完 Web 版确实分成两条独立通道：
 *
 *   · **顶栏状态灯** 读核心状态机 `state.status`（App.tsx:908），
 *     `error` 态只在机器起不来时出现（useEmulator.ts:658/671/713）。
 *
 *   · **操作反馈** 走 `showNotice(msg, level)`（App.tsx:369），
 *     渲染成这个悬浮 toast，**5 秒自动消失**，用户还能点 × 手动关。
 *     它跟顶栏灯毫无关系 —— 存档被拒、插盘失败都属于这一类。
 *
 * 视觉参数取自 app.css `.toast`（528 行起）：
 *   绝对定位顶栏下方 60px（窄屏 56px）、水平居中、
 *   max-width 两侧留 12px、padding 8/10/8/12、圆角 6px、
 *   字号 12px、行高 1.45、投影 0 4px 16px rgba(0,0,0,.45)。
 *
 * 三档配色（`.toast-ok` / `-warn` / `-error`）也逐条照抄，
 * 因为先生明确要求「质感要跟 Web 版一致」。
 */

/** 提示级别 —— 对应 Web 版 `.toast-ok` / `-warn` / `-error`。 */
enum class ToastLevel { Ok, Warn, Error }

/**
 * 提示条本体。
 *
 * 调用方负责「何时显示、何时消失」：本组件是纯展示，不做计时。
 * 计时放在 MainActivity 里，因为只有那里能感知用户操作。
 */
@Composable
internal fun ToastBar(
    message: String,
    level: ToastLevel,
    onClose: () -> Unit,
    modifier: Modifier = Modifier,
) {
    /* 配色照 app.css：
         ok    background: var(--success-a33)  border: var(--success)
         warn  background: var(--warning-deep-a22) border: var(--warning-deep)
         error background: var(--danger-a22)   border: var(--danger)
       安卓没有那套 CSS 变量，取等价 ARGB（沿用工程里已有的强调/警示色）。 */
    val (bg, border) = when (level) {
        ToastLevel.Ok -> Color(0x553BF08A) to Color(0xFF3BF08A)      // success-a33 + success
        ToastLevel.Warn -> Color(0x38FFB020) to Color(0xFFFFB020)    // warning-deep-a22 + warning
        ToastLevel.Error -> Color(0x38E5484D) to Color(0xFFE5484D)   // danger-a22 + danger
    }
    val textColor = when (level) {
        ToastLevel.Ok -> Color(0xFF7DF3B2)
        ToastLevel.Warn -> Color(0xFFFFC44D)
        ToastLevel.Error -> Color(0xFFFF8A8F)
    }

    Row(
        modifier = modifier
            /* 悬浮在画面上方，不占布局位 —— 出现/消失都不会把下面的画面和面板顶来顶去
               （这是 Web 版那行注释的原意，App.tsx:1042）。 */
            /* 🔴 2026-12-19 先生第二轮反馈「黄色悬浮提示改小一点，太大了」。
               原来照 Web 版桌面尺寸：max 360dp + 8/10/12 内边距 + 12sp 字。
               那是宽屏的数值，手机上一条提示几乎横跨半屏、高度也厚。
               现在整体收紧约 27%：
                 · 最大宽度 360 → 300dp（占屏宽不到 3/4）
                 · 内边距 8/10/12 → 4/6/8dp
                 · 圆角 6 → 5dp、投影 16 → 10dp（小体量不配大投影，否则发虚）
                 · 字号 12 → 11sp、行高 16 → 13sp
                 · × 号 16 → 13sp，视觉重心跟着降
               仍然保持单行（maxLines=1），所以缩小不会截掉更多内容。 */
            .widthIn(max = 300.dp)
            .shadow(10.dp, RoundedCornerShape(5.dp), clip = false)
            .clip(RoundedCornerShape(5.dp))
            .background(bg)
            .border(1.dp, border, RoundedCornerShape(5.dp))
            .padding(start = 8.dp, end = 6.dp, top = 4.dp, bottom = 4.dp),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(5.dp),
    ) {
        Text(
            text = message,
            color = textColor,
            fontSize = 11.sp,
            lineHeight = 13.sp,          // 单行不需要 1.45 的行距，13sp 更紧凑
            /* 🔴 2026-12-19 先生要求「只显示一行，不能有两行」。
               Web 版 CSS 写的是 -webkit-line-clamp: 2，但 Android 这边先生明确要一行，
               所以 maxLines = 1，超出按省略号截断。
               既然只显示一行，文案就必须短 —— 这也是为什么
               存档/读档提示改回直接透出核心原文（Web 版就是这么做的），
               而不是我之前自己扩写的那句长指引。 */
            maxLines = 1,
            overflow = TextOverflow.Ellipsis,
            modifier = Modifier.weight(1f, fill = false),
        )
        /* 关闭按钮：只占一个字符宽，颜色跟随前景（.toast-close）。 */
        Box(
            modifier = Modifier
                .clip(RoundedCornerShape(3.dp))
                .padding(horizontal = 2.dp)
                .clickableNoRipple(onClose),
        ) {
            Text(
                text = "×",
                color = textColor.copy(alpha = 0.65f),
                fontSize = 13.sp,
                lineHeight = 13.sp,
            )
        }
    }
}

/** 无涟漪点击（toast 上的 × 用，涟漪会显得笨重）。 */
private fun Modifier.clickableNoRipple(onClick: () -> Unit): Modifier =
    this.then(
        clickable(
            interactionSource = androidx.compose.foundation.interaction.MutableInteractionSource(),
            indication = null,
            onClick = onClick,
        ),
    )
