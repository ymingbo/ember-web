package com.ymingbo.ember

import android.util.Log

/**
 * 电视机底部控制面板的几何（移植自 Web 版 `tvPanelMesh.ts`，302 行）。
 *
 * ## 为什么面板不走 JSON
 *
 * `tvMesh.json` 里只有 `screen` 和 `rim` 两个网格 —— 那是 fceux 原版导出的
 * 电视机屏幕与外壳。底部那块控制面板（电源键、指示灯、音量旋钮）是**我们
 * 自己加的**，原版没有，所以它不在 JSON 里，而是由代码程序化生成。
 *
 * ## 为什么面板要跟外壳"连成一体"
 *
 * 第一版做成「一个独立盒子贴在 rim 下沿」，被用户直接否掉：「面板那么粗糙，
 * 应该跟电视边框成为一体渲染」。
 *
 * 病根是没读清 rim 的真实结构 —— 它不是盒子，外壳下沿
 * （Y -0.704 → -0.829）是一整条**逐层推进的圆弧倒角带**：
 *
 *     Y=-0.704  Z=-0.052   n=(0,+1.00,0)     正面朝上
 *     Y=-0.725  Z=+0.006   n=(0,+0.47,+0.88) 开始转向
 *     Y=-0.744  Z=+0.018   n=(0,+0.58,+0.81)
 *     Y=-0.761  Z=+0.032   n=(0,+0.68,+0.73)
 *     Y=-0.777  Z=+0.048   n=(0,+0.41,+0.91)
 *     Y=-0.829  Z=+0.049   n=(0,+0.02,+1.00) 正面
 *
 * 每层独立法线 → 看起来是有厚度的圆润塑料壳。所以面板必须从 rim 收口处
 * （Y=-0.829, Z=+0.049）**接着长**，顶端复用同一种「逐层推进 + 独立法线」
 * 的过渡带，接缝才不会硬拼出一道沟。
 *
 * 坐标约定同 rim：X 右、Y 上、Z 朝观众。
 */
class TvPanelMesh(
    val verts: FloatArray,
    val norms: FloatArray,
    val colors: FloatArray,
    val idx: ShortArray,
    val count: Int,
    val controls: List<PanelControl>,
    val topY: Float,
    val bottomY: Float,
    val knobCenter: FloatArray,
    val knobVerts: IntArray,
) {
    /** 面板上的一个控件（电源键 / 指示灯 / 音量旋钮）。 */
    data class PanelControl(
        val id: String,
        /** 控件中心（面板表面上的 x、y，z 取面板面） */
        val center: FloatArray,
        /** 半宽、半高（圆形控件两者相等 = 半径） */
        val half: FloatArray,
        /** 圆角半径 */
        val corner: Float,
        /** 倒角宽度（网格单位）：决定四条边明暗过渡的宽度 */
        val bevel: Float,
        /** 是否圆形（旋钮、指示灯）：着色器走圆柱解法 */
        val circle: Boolean,
    )

    companion object {
        private const val TAG = "TvPanelMesh"

        // ---- rim 下沿收口位置：圆弧带终止于 Y=-0.829 / Z=+0.049，法线朝正前 ----
        private const val RIM_EDGE_Y = -0.829f
        private const val RIM_EDGE_Z = 0.049f

        /** 面板高度与前后位置 */
        private const val PANEL_H = 0.185f

        /** 面板正面与 rim 收口齐平，机身框与面板之间不留浅槽 */
        private const val PANEL_FACE_Z = RIM_EDGE_Z

        /** 面板半宽与 rim 最宽处相同。两者前表面 Z 一致，透视缩放相同，取同一个值才能左右对齐。 */
        private const val PANEL_HALF_W = 1.0361f

        /* 配色与机身同源深灰，色相中性。
           tv.vert 里 v_radiance = (a_3*a_3) * vec3(0.15,0.2,1.0)，顶点色先平方、
           再乘偏色系数，实际比原始值暗得多。上下明度差控制在 24 以内，
           整块面板才像一个整体。 */
        private val C_FACE_TOP = floatArrayOf(58f / 255f, 58f / 255f, 60f / 255f)
        private val C_FACE_BOT = floatArrayOf(34f / 255f, 34f / 255f, 36f / 255f)

        private fun dim(c: FloatArray, k: Float): FloatArray =
            floatArrayOf(c[0] * k, c[1] * k, c[2] * k)

        private fun lerp(a: FloatArray, b: FloatArray, t: Float): FloatArray =
            floatArrayOf(
                a[0] + (b[0] - a[0]) * t,
                a[1] + (b[1] - a[1]) * t,
                a[2] + (b[2] - a[2]) * t,
            )

        /** 生成面板几何。对应 Web 版 buildPanelMesh()。 */
        fun build(): TvPanelMesh {
            val b = Builder()

            val yTop = RIM_EDGE_Y              // 接在 rim 收口处，无缝
            val yFaceTop = yTop - 0.032f       // 顶部过渡带高度（够宽才过渡得开）
            val yBottom = yTop - PANEL_H
            val yBandTop = yBottom + 0.032f    // 下沿圆弧带起点

            /* 1) 顶部过渡：从 rim 收口过渡到面板正面，Z 齐平不做沟槽。
                  7 层让法线连续，过渡像同一块塑料的折角。 */
            b.roundBand(
                -PANEL_HALF_W, PANEL_HALF_W,
                yTop, yFaceTop,
                PANEL_FACE_Z, PANEL_FACE_Z,
                7, C_FACE_TOP, C_FACE_TOP, fromFront = false,
            )

            /* 2) 面板正面大平面，上下做受光渐变 */
            run {
                val bb = b.push(-PANEL_HALF_W, yBandTop, PANEL_FACE_Z, 0f, 0f, 1f, C_FACE_BOT)
                b.push(PANEL_HALF_W, yBandTop, PANEL_FACE_Z, 0f, 0f, 1f, C_FACE_BOT)
                b.push(PANEL_HALF_W, yFaceTop, PANEL_FACE_Z, 0f, 0f, 1f, C_FACE_TOP)
                b.push(-PANEL_HALF_W, yFaceTop, PANEL_FACE_Z, 0f, 0f, 1f, C_FACE_TOP)
                b.idx.add(bb.toShort()); b.idx.add((bb + 1).toShort()); b.idx.add((bb + 2).toShort())
                b.idx.add(bb.toShort()); b.idx.add((bb + 2).toShort()); b.idx.add((bb + 3).toShort())
            }

            /* 3) 下沿圆弧收口：面板自己的倒角，和 rim 同一种语言。
                  末端色不要压暗：着色器会平方，压暗后成黑边。收口只靠几何微退。 */
            b.roundBand(
                -PANEL_HALF_W, PANEL_HALF_W,
                yBandTop, yBottom,
                PANEL_FACE_Z, PANEL_FACE_Z - 0.006f,
                6, dim(C_FACE_BOT, 1.15f), C_FACE_BOT, fromFront = true,
            )

            /* 4) 左右侧壁，从面板正面退回到 rim 前表面，形成内凹感 */
            b.sideWall(
                -PANEL_HALF_W, yFaceTop, yBottom, PANEL_FACE_Z, RIM_EDGE_Z - 0.002f,
                -1f, C_FACE_TOP, C_FACE_BOT,
            )
            b.sideWall(
                PANEL_HALF_W, yFaceTop, yBottom, PANEL_FACE_Z, RIM_EDGE_Z - 0.002f,
                1f, C_FACE_TOP, C_FACE_BOT,
            )

            /* 5) 控件：从左到右 电源 / 指示灯 / 音量旋钮（旋钮在最右端）
                  几何只画一块平板（比控件略大一点，保证着色器的倒角带不出界）。
                  形状、四条边倒角、按下凹陷全部在 panel_fs 的 skeuoControl 里算。
                  这样倒角的锐度是一个参数（bevel），跟层数无关，也不用堆几何。 */
            val faceZ = PANEL_FACE_Z
            val rowY = (yFaceTop + yBandTop) / 2 - 0.004f

            /** 1px 对应的网格单位：画布 880px 宽 = 网格 2.0722 */
            val px = 0.002355f

            fun addCtl(
                id: String, cx: Float, cy: Float,
                halfX: Float, halfY: Float,
                corner: Float, bevelPx: Float, circle: Boolean = false,
            ) {
                b.controls += PanelControl(
                    id = id,
                    center = floatArrayOf(cx, cy, faceZ),
                    half = floatArrayOf(halfX, halfY),
                    corner = corner,
                    bevel = bevelPx * px,
                    circle = circle,
                )
            }

            /* ---- 电源键（自锁开关：按下凹进去，再按弹起来略凸） ----
                   不画方形几何：直角的平板边会露在着色器圆角外，键帽全由着色器画 */
            val powerX = -0.70f
            addCtl("power", powerX, rowY, 0.135f / 2f, 0.078f / 2f, 0.007f, 4.5f)

            /* ---- 指示灯（面板小圆孔，不参与按下）----
                   圆形控件不画几何：方形平板会在圆外露出方框。
                   圆孔由着色器在面板底色上直接绘制。 */
            val ledX = -0.47f
            val ledR = 0.019f
            addCtl("led", ledX, rowY, ledR, ledR, ledR, 0.0022f, circle = true)

            /* ---- 音量旋钮（圆柱体，带一条旋转指示槽）
                   放在面板最右侧，与左端的电源键分列两端 ---- */
            val volX = 0.80f
            val volR = 0.050f
            addCtl("volume", volX, rowY, volR, volR, volR, 0.0190f, circle = true)
            b.knobCenter = floatArrayOf(volX, rowY, faceZ)

            val m = b.build()
            Log.i(
                TAG,
                "面板几何：${m.verts.size / 3} 顶点 / ${m.count / 3} 面 / " +
                    "${m.controls.size} 个控件，Y范围 [${m.topY}, ${m.bottomY}]",
            )
            return m
        }
    }

    private class Builder {
        val verts = ArrayList<Float>()
        val norms = ArrayList<Float>()
        val colors = ArrayList<Float>()
        val idx = ArrayList<Short>()
        val controls = ArrayList<PanelControl>()
        var knobCenter = floatArrayOf(0f, 0f, 0f)

        fun push(
            x: Float, y: Float, z: Float,
            nx: Float, ny: Float, nz: Float,
            c: FloatArray,
        ): Int {
            val i = verts.size / 3
            verts.add(x); verts.add(y); verts.add(z)
            norms.add(nx); norms.add(ny); norms.add(nz)
            colors.add(c[0]); colors.add(c[1]); colors.add(c[2])
            return i
        }

        /**
         * 圆弧过渡带：沿 Y 从 yStart 走到 yEnd，同时 Z 从 zStart 推到 zEnd，
         * 分成 layers 片，每片独立法线（法线从「朝前」连续转到「朝下」）。
         *
         * 这就是 rim 下沿的写法，面板沿用它才能跟外壳连成一体。
         *
         * @param fromFront true = 从朝前开始转向朝下；false = 从朝下开始转向朝前
         */
        fun roundBand(
            x0: Float, x1: Float,
            yStart: Float, yEnd: Float,
            zStart: Float, zEnd: Float,
            layers: Int,
            cTop: FloatArray, cBot: FloatArray,
            fromFront: Boolean,
        ) {
            for (L in 0 until layers) {
                val t0 = L.toFloat() / layers
                val t1 = (L + 1).toFloat() / layers
                // 圆弧插值：Z 用 sin 走，比线性更像塑料倒角
                val e0 = Math.sin(t0 * Math.PI / 2).toFloat()
                val e1 = Math.sin(t1 * Math.PI / 2).toFloat()
                val y0 = yStart + (yEnd - yStart) * t0
                val y1 = yStart + (yEnd - yStart) * t1
                val z0 = zStart + (zEnd - zStart) * e0
                val z1 = zStart + (zEnd - zStart) * e1

                // 法线：把半圆的参数角映射到 (ny, nz)
                val ang0 = t0 * Math.PI / 2
                val ang1 = t1 * Math.PI / 2
                val ny0 = if (fromFront) -Math.sin(ang0) else -Math.cos(ang0)
                val nz0 = if (fromFront) Math.cos(ang0) else Math.sin(ang0)
                val ny1 = if (fromFront) -Math.sin(ang1) else -Math.cos(ang1)
                val nz1 = if (fromFront) Math.cos(ang1) else Math.sin(ang1)

                val cc0 = lerp(cTop, cBot, t0)
                val cc1 = lerp(cTop, cBot, t1)

                val b = push(x0, y0, z0, 0f, ny0.toFloat(), nz0.toFloat(), cc0)
                push(x1, y0, z0, 0f, ny0.toFloat(), nz0.toFloat(), cc0)
                push(x1, y1, z1, 0f, ny1.toFloat(), nz1.toFloat(), cc1)
                push(x0, y1, z1, 0f, ny1.toFloat(), nz1.toFloat(), cc1)
                quad(b)
            }
        }

        /** 竖直侧壁，法线朝 ±X */
        fun sideWall(
            x: Float, yTop: Float, yBot: Float, zFront: Float, zBack: Float,
            nx: Float, cTop: FloatArray, cBot: FloatArray,
        ) {
            val b = push(x, yBot, zBack, nx, 0f, 0f, cBot)
            push(x, yTop, zBack, nx, 0f, 0f, cTop)
            push(x, yTop, zFront, nx, 0f, 0f, cTop)
            push(x, yBot, zFront, nx, 0f, 0f, cBot)
            quad(b)
        }

        private fun quad(b: Int) {
            idx.add(b.toShort()); idx.add((b + 1).toShort()); idx.add((b + 2).toShort())
            idx.add(b.toShort()); idx.add((b + 2).toShort()); idx.add((b + 3).toShort())
        }

        fun build(): TvPanelMesh = TvPanelMesh(
            verts = verts.toFloatArray(),
            norms = norms.toFloatArray(),
            colors = colors.toFloatArray(),
            idx = idx.toShortArray(),
            count = idx.size,
            controls = controls,
            topY = RIM_EDGE_Y - 0.020f,
            bottomY = RIM_EDGE_Y - PANEL_H,
            knobCenter = knobCenter,
            knobVerts = IntArray(0),
        )
    }
}
