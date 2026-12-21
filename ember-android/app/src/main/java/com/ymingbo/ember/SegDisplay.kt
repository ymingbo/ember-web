package com.ymingbo.ember

import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.runtime.Composable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp

/**
 * 七段数码管，与 Web 版 RetroControls.tsx 的 Seg 同款。
 *
 * 段位几何直接照搬 Web 版（viewBox 0 0 20 34）：
 *   a 顶、b 右上、c 右下、d 底、e 左下、f 左上、g 中
 * 配色也一致：点亮 #FFB020，熄灭 #2B1D08。
 *
 * 顶栏帧率原来是一行普通文字「60 FPS」，与 Web 版数码管不一致 ——
 * 先生要求改成数码管字体，两端读数看起来才是一套东西。
 */
private val SEG_GEOMETRY = listOf(
    "a" to floatArrayOf(3f, 2f, 14f, 3f),
    "b" to floatArrayOf(16f, 5f, 3f, 11f),
    "c" to floatArrayOf(16f, 18f, 3f, 11f),
    "d" to floatArrayOf(3f, 29f, 14f, 3f),
    "e" to floatArrayOf(1f, 18f, 3f, 11f),
    "f" to floatArrayOf(1f, 5f, 3f, 11f),
    "g" to floatArrayOf(3f, 15f, 14f, 3f),
)

private val SEG_DIGITS = mapOf(
    '0' to "abcdef", '1' to "bc", '2' to "abged", '3' to "abgcd", '4' to "fgbc",
    '5' to "afgcd", '6' to "afgedc", '7' to "abc", '8' to "abcdefg", '9' to "abfgcd",
    '-' to "g", ' ' to "",
)

private val SegOn = Color(0xFFFFB020)
private val SegOff = Color(0xFF2B1D08)

/**
 * 绘制一串数码管读数。
 *
 * @param value 显示的字符，逐位渲染。
 * @param unit 数值后缀。
 */
@Composable
fun SegDisplay(
    value: String,
    modifier: Modifier = Modifier,
    unit: String = "",
    cellWidth: Dp = 8.dp,
    cellHeight: Dp = 14.dp,
) {
    Row(
        modifier = modifier
            .background(Color(0xFF120D06), RoundedCornerShape(2.dp))
            .border(1.dp, Color.Black, RoundedCornerShape(2.dp))
            .padding(horizontal = 4.dp, vertical = 2.dp),
        horizontalArrangement = Arrangement.spacedBy(2.dp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        for (ch in value) {
            if (ch == '.') {
                Canvas(modifier = Modifier.size(cellWidth, cellHeight)) {
                    drawRect(
                        SegOn,
                        topLeft = Offset(size.width * 0.8f, size.height * 0.85f),
                        size = Size(size.width * 0.2f, size.height * 0.15f),
                    )
                }
            } else {
                SegDigit(ch, cellWidth, cellHeight)
            }
        }
        if (unit.isNotEmpty()) {
            androidx.compose.material3.Text(
                text = unit,
                color = Color(0xFF7A5320),
                fontSize = 8.sp,
                modifier = Modifier.padding(start = 3.dp),
            )
        }
    }
}

/** 单个字符的七段管。 */
@Composable
private fun SegDigit(ch: Char, cellWidth: Dp, cellHeight: Dp) {
    val lit = SEG_DIGITS[ch] ?: ""
    Canvas(modifier = Modifier.size(cellWidth, cellHeight)) {
        // viewBox 20x34 映射到画布尺寸。
        val sx = size.width / 20f
        val sy = size.height / 34f
        for ((name, rect) in SEG_GEOMETRY) {
            val on = lit.contains(name)
            drawRect(
                color = if (on) SegOn else SegOff,
                topLeft = Offset(rect[0] * sx, rect[1] * sy),
                size = Size(rect[2] * sx, rect[3] * sy),
            )
        }
    }
}
