package com.ymingbo.ember

import kotlin.math.PI
import kotlin.math.tan

/**
 * 4x4 矩阵工具，逐字移植自 Web 版 tvRenderer.ts:992-1021。
 * **列主序（column-major）**，与 OpenGL 一致，可直接交给 glUniformMatrix4fv(transpose=false)。
 */
object Mat4 {

    /** 透视投影（es2util.cpp mat4Persp）。 */
    fun persp(out: FloatArray, fovy: Float, aspect: Float, near: Float, far: Float) {
        val t = 1.0 / tan(fovy / 2.0)
        val nf = 1.0 / (near - far)
        out.fill(0f)
        out[0] = (t / aspect).toFloat()
        out[5] = t.toFloat()
        out[10] = ((far + near) * nf).toFloat()
        out[11] = -1f
        out[14] = (2.0 * far * near * nf).toFloat()
    }

    /** 纯平移（es2util.cpp mat4Trans）。 */
    fun trans(out: FloatArray, x: Float, y: Float, z: Float) {
        out.fill(0f)
        out[0] = 1f; out[5] = 1f; out[10] = 1f; out[15] = 1f
        out[12] = x
        out[13] = y
        out[14] = z
    }

    /** out = a * b（es2util.cpp mat4Mul）。 */
    fun mul(out: FloatArray, a: FloatArray, b: FloatArray) {
        for (c in 0 until 4) {
            for (r in 0 until 4) {
                var s = 0f
                for (k in 0 until 4) s += a[k * 4 + r] * b[c * 4 + k]
                out[c * 4 + r] = s
            }
        }
    }

    const val QUARTER_PI = (0.25 * PI)
}
