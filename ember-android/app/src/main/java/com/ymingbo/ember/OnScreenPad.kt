package com.ymingbo.ember

import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.awaitFirstDown
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.gestures.detectTapGestures
import androidx.compose.foundation.layout.Column
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.offset
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.drawBehind
import androidx.compose.ui.draw.shadow
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.Shape
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp

/**
 * 触屏双手柄 —— 逐条照 Web 版 `OnScreenController.tsx` 重画。
 *
 * 🔴 2026-12-19 先生指出「手柄拟物化画得不好，参照 web 版重画」。
 * 上一版是我凭印象拼的，实测与 Web 版差在这些地方（这次全部按源码数值来）：
 *   1. 机身分组间距是 **gap 14 三组**（十字键 / SEL+START / A+B），
 *      上一版把三组塞进一个 Row 用 spacedBy(14) 但组内宽度算错
 *   2. SELECT/START 是 **42×14 横向胶囊、间距 14、深棕红渐变**，
 *      上一版做成 98 宽竖排、深黑，完全不是一个东西
 *   3. A/B 是 **radial-gradient 高光偏到 34%/26%** 的酒红圆键，
 *      上一版用了线性渐变，少了「球面受光」的立体感
 *   4. 所有键都缺 **inset 内高光**（`inset 0 1px 0 rgba(255,255,255,.16)`），
 *      少了它就是一块贴纸而不是一颗键
 *   5. 机身缺 **外投影** `0 3px 10px rgba(0,0,0,.45)` + 内上沿高光
 *   6. SELECT/START 必须 `marginTop 63`（flex-start + 反推）才能和 A/B
 *      **圆心同高**（Y=79），上一版直接 Center 排的，飘在上面
 *
 * 尺寸单位：Web 版 CSS px 与安卓 dp 在视觉上等价（都是逻辑像素），直接 1:1。
 */
object PadButton {
    const val A = 0x01
    const val B = 0x02
    const val SELECT = 0x04
    const val START = 0x08
    const val UP = 0x10
    const val DOWN = 0x20
    const val LEFT = 0x40
    const val RIGHT = 0x80
}

/* ---- 尺寸常量，全部取自 Web 版 ---- */
private const val BODY_W = 318f      // 机身宽
private const val BODY_H = 108f      // 机身高原点：36px 圆键比十字键更靠下
private const val GROUP_GAP = 14f    // 三组之间
private const val SQ = 24f           // 十字键每格
private const val DQ_GAP = 2f        // 十字键格间缝
private const val ROUND_KEY = 36f    // A/B 直径
private const val CAP_W = 42f        // SELECT/START 宽
private const val CAP_H = 14f        // SELECT/START 高
private const val CAP_GAP = 14f      // 两胶囊间距
private const val AB_GAP = 16f       // A/B 间距

/**
 * 方形键（十字键）背景。
 *
 * Web: `linear-gradient(180deg,#2a2a2a,#161616 60%,#0d0d0d)`
 *        + `inset 0 1px 0 rgba(255,255,255,.16)` + `0 1px 2px rgba(0,0,0,.5)`
 */
private val sqKeyBrush = Brush.verticalGradient(
    0f to Color(0xFF2A2A2A),
    0.6f to Color(0xFF161616),
    1f to Color(0xFF0D0D0D),
)

/**
 * SELECT/START 胶囊键背景。
 *
 * Web: `linear-gradient(180deg,#8a5a3a,#5d3320 55%,#3d1f11)`
 * 真机是深棕红橡胶键，比机身明显深一档 —— 之前用深灰会跟机身糊在一起。
 */
private val capKeyBrush = Brush.verticalGradient(
    0f to Color(0xFF8A5A3A),
    0.55f to Color(0xFF5D3320),
    1f to Color(0xFF3D1F11),
)

/**
 * A/B 圆键的酒红球面渐变。
 *
 * Web: `radial-gradient(circle at 34% 26%,#8e3030,#a83232 46%,#5e1919)`
 * 高光中心在圆内 34%/26% 处（偏左上），这是「球面受光」的关键 ——
 * 用线性渐变就变成一块平贴纸。36dp 直径即圆心 (12.24, 9.36)、半径 36。
 *
 * ⚠️ 这里必须显式给 center 和 radius：`Offset.Unspecified` 会让渐变退回
 * 几何中心，高光就跑正中间去了，立体感全丢。
 */
private fun abBrush(sizeDp: Float = ROUND_KEY): Brush {
    val r = sizeDp
    return Brush.radialGradient(
        0f to Color(0xFF8E3030),
        0.46f to Color(0xFFA83232),
        1f to Color(0xFF5E1919),
        center = Offset(r * 0.34f, r * 0.26f),
        /* circle at 34% 26% 的最远角半径：从左上有光射来，
           覆盖整圆取到对角距离即可。 */
        radius = r * 1.15f,
    )
}

/**
 * 单个可按键的「键帽」外观。
 *
 * 抽出来是因为十字键 / 胶囊键 / 圆键共用同一套立体做法：
 *   底 → 1px 深色边 → 顶部 1px 内高光 → 底部 1~2px 内暗压
 * Compose 画不了 CSS 的 inset box-shadow，所以在 drawBehind 里手画线条。
 */
private fun Modifier.keyCap(
    brush: Brush,
    shape: Shape,
    /** 内高光不透明度。圆键 .1、方键 .16、胶囊 .28（越小越平）。 */
    topHighlight: Float = 0.16f,
    /** 底部内暗压厚度（dp）。圆键 2、方键 0。 */
    bottomInner: Float = 0f,
    /** 外投影。Web 版方键 0 1px 2px、圆键 0 3px 6px。 */
    dropShadow: Float = 0f,
): Modifier = this
    .then(if (dropShadow > 0f) Modifier.shadow(dropShadow.dp, shape) else Modifier)
    .clip(shape)
    .background(brush, shape)
    .drawBehind {
        val top = Color.White.copy(alpha = topHighlight)
        drawLine(top, Offset(0f, 0.5f), Offset(size.width, 0.5f), strokeWidth = 1f)
        if (bottomInner > 0f) {
            /* inset 0 -2px 4px rgba(0,0,0,.35)：在底边内侧压一条深带。 */
            val h = bottomInner * density
            drawRect(
                brush = Brush.verticalGradient(
                    listOf(Color.Transparent, Color.Black.copy(alpha = 0.35f)),
                    startY = size.height - h,
                    endY = size.height,
                ),
                topLeft = Offset(0f, size.height - h),
                size = androidx.compose.ui.geometry.Size(size.width, h),
            )
        }
    }

/**
 * 单个可按键。按下时上报，抬起/取消时上报松开。
 *
 * 用 `awaitEachGesture` 而不是 clickable：clickable 只认「按下-抬起」，
 * 手指按住拖动时不会保持按下状态；手柄要的是「按住就一直按住」。
 */
@Composable
private fun PadKey(
    mask: Int,
    port: Int,
    controller: EmulatorController,
    modifier: Modifier = Modifier,
    brush: Brush = sqKeyBrush,
    shape: Shape = RoundedCornerShape(4.dp),
    topHighlight: Float = 0.16f,
    bottomInner: Float = 0f,
    dropShadow: Float = 0f,
    content: @Composable () -> Unit = {},
) {
    var held by remember { mutableStateOf(false) }

    /* 手柄栏收起或界面销毁时补发松开 —— 否则最后一次按下的键会永远按住。 */
    DisposableEffect(Unit) {
        onDispose {
            if (held) {
                controller.setPadButton(port, mask, false)
                held = false
            }
        }
    }

    Box(
        modifier = modifier
            /* 按下态：Web 用 active:brightness-150（方键）/
               active:translate-y-[1px]（胶囊）。这里统一用「提亮 + 位移」。 */
            .then(
                if (held) {
                    Modifier
                        .offset(y = if (shape is RoundedCornerShape) 1.dp else 0.dp)
                        .keyCap(brush, shape, (topHighlight + 0.35f).coerceAtMost(1f), bottomInner, dropShadow)
                } else {
                    Modifier.keyCap(brush, shape, topHighlight, bottomInner, dropShadow)
                },
            )
            .pointerInput(mask, port) {
                awaitEachGesture {
                    /* 🔴 2026-12-19 必须用 try/finally。
                     *
                     * 原写法把「松开」放在 awaitEachGesture 块末尾：一旦组合在手指按住时
                     * 被移除（收起手柄栏、切换机型、界面重建），awaitPointerEvent 会抛
                     * CancellationException 直接从块里跳出去 —— 末尾那两行**根本不执行**。
                     * 结果是 held 停在 true、核心那边按键永远按住：方向键卡死，
                     * 游戏里表现为人物一直往一个方向跑，松不开。
                     *
                     * DisposableEffect 只在**整个 PadKey 组件销毁**时补松，
                     * 拦不住「组合还在、只是这次手势被取消」的情况，所以两处都要有。
                     */
                    var pressedDown = false
                    try {
                        awaitFirstDown(requireUnconsumed = false)
                        pressedDown = true
                        held = true
                        controller.setPadButton(port, mask, true)
                        /* 一直等到所有手指抬起；中途滑出边界也不提前松 ——
                           与 Web 版 setPointerCapture 一致。 */
                        var pressed = true
                        while (pressed) {
                            val event = awaitPointerEvent()
                            pressed = event.changes.any { it.pressed }
                        }
                    } finally {
                        /* 手势被取消时也要把键松开，否则按键永远按住。 */
                        if (pressedDown) {
                            held = false
                            controller.setPadButton(port, mask, false)
                        }
                    }
                }
            },
        contentAlignment = Alignment.Center,
    ) {
        content()
    }
}

/**
 * 一个手柄（[port] 1 或 2）。尺寸与分部间距逐条对齐 Web 版。
 *
 * 机身 318×108，padding 8/14/10，三个子组之间 gap 14：
 *   十字键 (24*3+2*2)=76  →  14  →  SEL/START 42+14+42=98  →  14  →  A/B 36+16+36=88
 *   合计 76+14+98+14+88 = 290 + padding 28 = 318 ✓
 */
@Composable
fun OnScreenPad(port: Int, controller: EmulatorController, modifier: Modifier = Modifier) {
    Box(
        modifier = modifier
            .width(BODY_W.dp)
            .height(BODY_H.dp)
            .shadow(10.dp, RoundedCornerShape(14.dp))
            .clip(RoundedCornerShape(14.dp))
            /* FC 机身：上浅下深的暖白，55% 处是中间调。 */
            .background(
                Brush.verticalGradient(
                    0f to Color(0xFFE8E0D0),
                    0.55f to Color(0xFFD9CFB9),
                    1f to Color(0xFFC8BDA4),
                ),
                RoundedCornerShape(14.dp),
            )
            .border(1.dp, Color(0xFFA89B80), RoundedCornerShape(14.dp))
            /* 内上沿高光 inset 0 1px 0 rgba(255,255,255,.65) —— 塑料壳的反光边。 */
            .drawBehind {
                drawLine(
                    Color.White.copy(alpha = 0.65f),
                    Offset(14.dp.toPx(), 1f),
                    Offset(size.width - 14.dp.toPx(), 1f),
                    strokeWidth = 1.5f,
                )
            }
            .padding(start = 14.dp, end = 14.dp, top = 8.dp, bottom = 10.dp),
    ) {
        /* ---- 手柄编号：机身内绝对定位，top 15px、水平居中 ----
         * Web: `.pad-number { position:absolute; top:15px; left:50%;
         *   transform:translateX(-50%); min-width:24px; padding:1px 5px;
         *   border:1px solid #8d402e; border-radius:4px;
         *   color:#fff2db; background:#8d402e; font:700 13px/17px }`
         */
        Box(
            modifier = Modifier
                .align(Alignment.TopCenter)
                .offset(y = (15f - 8f).dp)   // 机身 padding-top 8 已占掉一部分
                .height(19.dp)               // 17 行高 + 上下 1px 边
                .width(24.dp)                // min-width
                .clip(RoundedCornerShape(4.dp))
                .background(Color(0xFF8D402E))
                .border(1.dp, Color(0xFF8D402E), RoundedCornerShape(4.dp)),
            contentAlignment = Alignment.Center,
        ) {
            Text(
                port.toString(),
                color = Color(0xFFFFF2DB),
                fontSize = 13.sp,
                lineHeight = 17.sp,
                fontWeight = FontWeight.Bold,
            )
        }

        /* ---- 三个子组：机身内垂直居中，组间 gap 14 ---- */
        Row(
            modifier = Modifier
                .fillMaxWidth()
                .align(Alignment.Center),
            horizontalArrangement = Arrangement.spacedBy(GROUP_GAP.dp),
            /* 十字键和 SEL/START 组要「机身内居中」，A/B 组要贴底，
               所以这里的 CenterVertically 只是默认，A/B 用 align 覆盖。 */
            verticalAlignment = Alignment.CenterVertically,
        ) {
            /* ---- 十字键：3×3 网格，只占四边中格 ---- */
            Box(modifier = Modifier.size((SQ * 3 + DQ_GAP * 2).dp)) {
                /* 用显式 Row/Column 拼 3×3：Compose 的 Layout 网格要写自定义
                   measure，这里只有 9 格、结构固定，手排更直观不易错。 */
                androidx.compose.foundation.layout.Column(
                    verticalArrangement = Arrangement.spacedBy(DQ_GAP.dp),
                ) {
                    /* 第 1 行：空 / 上 / 空 */
                    Row(horizontalArrangement = Arrangement.spacedBy(DQ_GAP.dp)) {
                        Box(Modifier.size(SQ.dp))
                        PadKey(PadButton.UP, port, controller, Modifier.size(SQ.dp))
                        Box(Modifier.size(SQ.dp))
                    }
                    /* 第 2 行：左 / 空 / 右 */
                    Row(horizontalArrangement = Arrangement.spacedBy(DQ_GAP.dp)) {
                        PadKey(PadButton.LEFT, port, controller, Modifier.size(SQ.dp))
                        Box(Modifier.size(SQ.dp))
                        PadKey(PadButton.RIGHT, port, controller, Modifier.size(SQ.dp))
                    }
                    /* 第 3 行：空 / 下 / 空 */
                    Row(horizontalArrangement = Arrangement.spacedBy(DQ_GAP.dp)) {
                        Box(Modifier.size(SQ.dp))
                        PadKey(PadButton.DOWN, port, controller, Modifier.size(SQ.dp))
                        Box(Modifier.size(SQ.dp))
                    }
                }
            }

            /* ---- SELECT / START：42×14 横向胶囊，间距 14 ----
             * 必须 marginTop 63 才能与 A/B 圆心同高（Web 版实测反推：
             *   A/B 圆键 36 高贴底 → 圆心 Y = 108-10(padding)-18 = 80
             *   SEL/START 14 高 → 目标 top = 80-7 = 73
             *   机身内容区上沿 = 8(padding) + 1px 边 = 9
             *   marginTop = 73 - 9 = 64，Web 实测取 63 因为边框算在 padding 外
             * 这里用 63 保持一致。 */
            Row(
                horizontalArrangement = Arrangement.spacedBy(CAP_GAP.dp),
                modifier = Modifier
                    .align(Alignment.Top)
                    .padding(top = 63.dp),
            ) {
                PadKey(
                    PadButton.SELECT, port, controller,
                    Modifier.width(CAP_W.dp).height(CAP_H.dp),
                    capKeyBrush, RoundedCornerShape(7.dp),
                    topHighlight = 0.28f, dropShadow = 0f,
                ) {
                    Text(
                        "SELECT",
                        color = Color(0xFFF0E6D2),
                        fontSize = 6.5.sp,
                        lineHeight = 8.sp,
                        fontWeight = FontWeight.Bold,
                        letterSpacing = 0.1.sp,
                    )
                }
                PadKey(
                    PadButton.START, port, controller,
                    Modifier.width(CAP_W.dp).height(CAP_H.dp),
                    capKeyBrush, RoundedCornerShape(7.dp),
                    topHighlight = 0.28f, dropShadow = 0f,
                ) {
                    Text(
                        "START",
                        color = Color(0xFFF0E6D2),
                        fontSize = 6.5.sp,
                        lineHeight = 8.sp,
                        fontWeight = FontWeight.Bold,
                        letterSpacing = 0.1.sp,
                    )
                }
            }

            /* ---- A / B 圆键：B 在左、A 在右，间距 16 ----
             * 贴机身底部对齐：容器高度 = 圆键直径，圆心自然落到底边中线，
             * 与十字键下键落在同一条水平线上。 */
            Row(
                horizontalArrangement = Arrangement.spacedBy(AB_GAP.dp),
                verticalAlignment = Alignment.CenterVertically,
                modifier = Modifier.align(Alignment.Bottom).height(ROUND_KEY.dp),
            ) {
                PadKey(
                    PadButton.B, port, controller,
                    Modifier.size(ROUND_KEY.dp),
                    /* Web: radial-gradient(circle at 34% 26%,#8e3030,#a83232 46%,#5e1919)
                     * —— 高光偏到左上方 34%/26%，这是「球面受光」的关键，
                     *   用线性渐变就变成一块平贴纸。 */
                    abBrush(),
                    CircleShape,
                    topHighlight = 0.10f, bottomInner = 2f, dropShadow = 3f,
                ) {
                    Text(
                        "B",
                        color = Color(0xFFF3EAD8),
                        fontSize = 13.sp,
                        fontWeight = FontWeight.Bold,
                    )
                }
                PadKey(
                    PadButton.A, port, controller,
                    Modifier.size(ROUND_KEY.dp),
                    abBrush(),
                    CircleShape,
                    topHighlight = 0.10f, bottomInner = 2f, dropShadow = 3f,
                ) {
                    Text(
                        "A",
                        color = Color(0xFFF3EAD8),
                        fontSize = 13.sp,
                        fontWeight = FontWeight.Bold,
                    )
                }
            }
        }
    }
}

/**
 * 手柄横条。由顶栏「手柄」按钮控制显隐。
 *
 * 🔴 2026-12-19 先生要求「两个手柄不同时显示出来，每次只显示一个手柄，居中，
 * 在手柄左边设置一个切换 1 号和 2 号手柄的标签」。
 *
 * 为什么要改：单只机身宽 318dp（BODY_W），两只并排 636dp + 间距，
 * 手机屏根本放不下 —— 之前靠 `horizontalScroll` 撑着，等于必须横向拖动
 * 才能碰到 2 号手柄，实际很难用。
 *
 * 现在：
 *   · 同一时刻**只渲染一只**（不是隐藏另一只）——
 *     隐藏仍会参与测量，318dp 的机身会把 Row 撑爆；
 *     不渲染才是真的只占一格的宽度
 *   · 机身**水平居中**（Arrangement.Center）
 *   · 标签固定在**机身左侧**（Row 的第一个子项），不随居中漂移
 *
 * 切换时松键：从 1 号切到 2 号，如果 1 号还有按键按着（手指还压着方向键
 * 又去点标签，完全可能发生），不松就会一直生效 ——
 * 和收起手柄时必须松键是同一个道理。用 DisposableEffect 以 port 为 key，
 * 切换/离开时把该口按键清零。
 *
 * 收起时（visible=false）整块不进组合，同样经由 DisposableEffect 的
 * onDispose 把按键松掉，不会留下按住不放的方向。
 */
@Composable
fun OnScreenPadBar(
    controller: EmulatorController,
    visible: Boolean,
    modifier: Modifier = Modifier,
) {
    if (!visible) return
    /* 当前显示哪个口。默认 1 号 —— 单人游戏绝大多数只用 1 号口。 */
    var port by remember { mutableStateOf(1) }
    /* 换了机型（比如从裕兴切到步步高）时，原来选的 2 号口就不存在了，
       必须回落 1 —— 否则继续拿 2 号口去发指令。 */
    LaunchedEffect(controller.padPortHint) {
        if (port > controller.padPortHint) port = 1
    }
    /* 切换/收起时把该口按键全部松开（0 = 全松开），
       否则按住的方向键会跨切换/跨显隐一直生效。 */
    DisposableEffect(port, visible) {
        onDispose { controller.releasePad(port) }
    }
    Row(
        modifier = modifier
            .fillMaxWidth()
            .background(Color(0xFF202730))
            .padding(horizontal = 8.dp, vertical = 6.dp),
        /* 机身居中需要 Row 能分走剩余空间：
           标签按内容宽度，机身居中 → 用 Center 会把「标签+机身」整体居中，
           机身本身就不在屏幕中心了。
           所以机身外面套一个 weight(1f) 的 Box 再居中，标签留在最左。 */
        horizontalArrangement = Arrangement.spacedBy(8.dp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        /* 手柄口数量从控制器读（载入机型时在模拟线程刷好的缓存值）。
           单口机型不显示切换器：只有一个口，切换器毫无意义还占 22dp 版面。 */
        val padPorts = controller.padPortHint
        if (padPorts > 1) {
            PadPortSwitch(current = port, ports = padPorts, onChange = { port = it })
        }
        BoxWithConstraints(
            modifier = Modifier.weight(1f),
            contentAlignment = Alignment.Center,
        ) {
            /* 🔴 窄屏兜底（去掉横向滚动后的新问题）。
             *
             * 机身固定 318dp，加上左侧 22dp 标签与 8dp 间距、两侧 16dp 内边距，
             * 整行需要 348dp。实测核算：
             *     360dp 屏 → 可用 344dp，**溢出 4dp**
             *     390dp 屏 → 可用 374dp，剩 26dp（紧但够）
             *
             * 之前靠 horizontalScroll 兜着，现在改成「只显示一只 + 居中」
             * 就不能再滚了 —— 一滚「居中」就失去意义，右侧还会被裁掉。
             * 所以这里按可用宽度等比缩小机身，最小缩到 0.8，
             * 与 Web 版 `.pad-wrap` 窄屏 scale(0.92/0.86) 是同一个思路
             * （那边在 ≤430px 断点缩，这里由实测宽度算，更精确）。
             * 缩放用 graphicsLayer —— 只影响绘制，不改变布局尺寸，
             * 不会把 Row 重新撑开。
             */
            val avail = constraints.maxWidth.toFloat()
            val scale = (avail / (BODY_W.dp.value + 0.5f)).coerceIn(0.80f, 1f)
            OnScreenPad(
                port, controller,
                modifier = Modifier.graphicsLayer {
                    scaleX = scale
                    scaleY = scale
                },
            )
        }
    }
}

/**
 * 1 号 / 2 号手柄切换标签。
 *
 * 形态：两个**键帽**上下或左右并排？这里选**并排两枚小键帽**，
 * 因为它本质是「选择当前操作哪个口」，不是开关 ——
 * 两枚键帽能同时显示「1 和 2 都存在、现在选的是哪个」，
 * 单个循环按钮只能显示当前值，看不到另一个选项。
 *
 * 材质沿用面板键帽（MachineSkin.KeyTop/KeyBottom + 1dp 边框 + 2dp 实体底边），
 * 与顶栏、控制面板的按键同一套语汇，不另发明一种样式。
 * 选中态走强调色（Accent），未选中为蚀刻灰。
 *
 * 尺寸：22dp 方块，两枚之间 3dp。
 * 22dp 是「能看清并点准」的下限，标签本身是低频操作，不需要更大；
 * 但也不能再小 —— 低于 20dp 手指容易点偏。
 */
@Composable
private fun PadPortSwitch(current: Int, ports: Int, onChange: (Int) -> Unit) {
    val shape = RoundedCornerShape(3.dp)
    Column(
        verticalArrangement = Arrangement.spacedBy(3.dp),
        horizontalAlignment = Alignment.CenterHorizontally,
    ) {
        /* 只列出真实存在的口：单口机型（步步高/小霸王97/中华学习机/邦谷/
           苹果II/IIe）只有一个键，选都没得选 —— 也就不该给出「2 号口」这个入口。 */
        for (p in 1..ports) {
            val on = p == current
            var pressed by remember { mutableStateOf(false) }
            Box(
                modifier = Modifier
                    .offset(y = if (pressed) 1.dp else 0.dp)
                    .size(22.dp)
                    .clip(shape)
                    .then(
                        if (on) {
                            Modifier.background(MachineSkin.Accent.copy(alpha = 0.18f), shape)
                        } else {
                            Modifier.background(
                                Brush.verticalGradient(
                                    listOf(MachineSkin.KeyTop, MachineSkin.KeyBottom),
                                ),
                                shape,
                            )
                        },
                    )
                    .border(1.dp, if (on) MachineSkin.Accent else MachineSkin.KeyBorder, shape)
                    .drawBehind {
                        /* 底边 2dp 实体边，按下收到 1dp —— 与顶栏键帽同一规则。 */
                        val edge = if (pressed) 1.dp.toPx() else 2.dp.toPx()
                        drawRect(
                            color = if (on) MachineSkin.Accent.copy(alpha = 0.8f)
                                    else MachineSkin.KeyEdge,
                            topLeft = Offset(0f, size.height - edge),
                            size = androidx.compose.ui.geometry.Size(size.width, edge),
                        )
                    }
                    .pointerInput(p, current) {
                        detectTapGestures(
                            onPress = {
                                pressed = true
                                tryAwaitRelease()
                                pressed = false
                            },
                            onTap = { onChange(p) },
                        )
                    },
                contentAlignment = Alignment.Center,
            ) {
                Text(
                    text = p.toString(),
                    color = if (on) MachineSkin.Accent else MachineSkin.Etch,
                    fontSize = 11.sp,
                    fontWeight = FontWeight.SemiBold,
                    /* 显式行高：不给会被默认行高撑开，22dp 方块里字就贴边。 */
                    lineHeight = 12.sp,
                )
            }
        }
    }
}
