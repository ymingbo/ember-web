package com.ymingbo.ember

import android.opengl.GLES20
import android.util.Log
import java.nio.ByteBuffer
import java.nio.ByteOrder

/**
 * 底部控制面板的 GPU 资源封装。
 *
 * 与 [TvMesh] 的区别：
 *   · TvMesh 走 `a_0/a_1/a_2/a_3`（含 uv、顶点色按 UNSIGNED_BYTE 归一化），
 *     是从 tvMesh.json 读的原版网格；
 *   · 面板走 `a_0`(位置) / `a_1`(法线) / `a_3`(顶点色，这里是 **float** 而非 byte)，
 *     顶点色在 [TvPanelMesh] 里就是 0..1 的 float，不需要归一化。
 *
 * 面板用的是自己的 panel_vs.vert / panel_fs.frag，不套 tv.vert 那套
 * `v_radiance = (a_3*a_3) * vec3(0.15,0.2,1.0)` —— 那是给外壳木纹算反射用的，
 * 面板套上去会变成一片暗蓝（见 Web 版 tvRenderer.ts:517 的说明）。
 */
class PanelMeshGpu private constructor(
    val posBuf: Int,
    val normBuf: Int,
    val colorBuf: Int,
    val idxBuf: Int,
    val indexCount: Int,
    val controls: List<TvPanelMesh.PanelControl>,
) {
    /** 按 panel_vs.vert 里的 a_0 / a_1 / a_3 绑定。 */
    fun bind(p: GlProgram) {
        val a0 = p.attrib("a_0")
        val a1 = p.attrib("a_1")
        val a3 = p.attrib("a_3")

        GLES20.glBindBuffer(GLES20.GL_ARRAY_BUFFER, posBuf)
        GLES20.glEnableVertexAttribArray(a0)
        GLES20.glVertexAttribPointer(a0, 3, GLES20.GL_FLOAT, false, 0, 0)

        GLES20.glBindBuffer(GLES20.GL_ARRAY_BUFFER, normBuf)
        GLES20.glEnableVertexAttribArray(a1)
        GLES20.glVertexAttribPointer(a1, 3, GLES20.GL_FLOAT, false, 0, 0)

        if (a3 >= 0) {
            GLES20.glBindBuffer(GLES20.GL_ARRAY_BUFFER, colorBuf)
            GLES20.glEnableVertexAttribArray(a3)
            // 顶点色是 FLOAT 0..1，不归一化（与 TvMesh 的 UNSIGNED_BYTE 路径不同）
            GLES20.glVertexAttribPointer(a3, 3, GLES20.GL_FLOAT, false, 0, 0)
        }

        GLES20.glBindBuffer(GLES20.GL_ELEMENT_ARRAY_BUFFER, idxBuf)
    }

    fun draw() {
        GLES20.glDrawElements(GLES20.GL_TRIANGLES, indexCount, GLES20.GL_UNSIGNED_SHORT, 0)
    }

    fun release() {
        GLES20.glDeleteBuffers(4, intArrayOf(posBuf, normBuf, colorBuf, idxBuf), 0)
    }

    companion object {
        private const val TAG = "PanelMeshGpu"

        /** 上传几何到 GPU。必须在 EGL 上下文 current 的线程调用。 */
        fun upload(mesh: TvPanelMesh): PanelMeshGpu {
            val posBuf = uploadFloats(mesh.verts)
            val normBuf = uploadFloats(mesh.norms)
            val colorBuf = uploadFloats(mesh.colors)

            val ib = ByteBuffer.allocateDirect(mesh.idx.size * 2)
                .order(ByteOrder.nativeOrder()).asShortBuffer()
            ib.put(mesh.idx).position(0)
            val bufs = IntArray(1)
            GLES20.glGenBuffers(1, bufs, 0)
            val idxBuf = bufs[0]
            GLES20.glBindBuffer(GLES20.GL_ELEMENT_ARRAY_BUFFER, idxBuf)
            GLES20.glBufferData(
                GLES20.GL_ELEMENT_ARRAY_BUFFER,
                mesh.idx.size * 2, ib, GLES20.GL_STATIC_DRAW,
            )

            Log.i(
                TAG,
                "面板已上传：${mesh.verts.size / 3} 顶点，${mesh.count / 3} 三角形，" +
                    "控件=${mesh.controls.map { it.id }}",
            )
            return PanelMeshGpu(posBuf, normBuf, colorBuf, idxBuf, mesh.count, mesh.controls)
        }

        private fun uploadFloats(data: FloatArray): Int {
            val fb = ByteBuffer.allocateDirect(data.size * 4)
                .order(ByteOrder.nativeOrder()).asFloatBuffer()
            fb.put(data).position(0)
            val bufs = IntArray(1)
            GLES20.glGenBuffers(1, bufs, 0)
            GLES20.glBindBuffer(GLES20.GL_ARRAY_BUFFER, bufs[0])
            GLES20.glBufferData(GLES20.GL_ARRAY_BUFFER, data.size * 4, fb, GLES20.GL_STATIC_DRAW)
            return bufs[0]
        }
    }
}
