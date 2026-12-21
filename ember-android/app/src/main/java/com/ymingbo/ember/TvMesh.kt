package com.ymingbo.ember

import android.content.res.AssetManager
import android.opengl.GLES20
import android.util.Log
import org.json.JSONArray
import org.json.JSONObject
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.nio.FloatBuffer

/**
 * 3D 网格：位置 / 法线 / 第二属性(uv 或 extra) / 顶点色 / 索引。
 * 对应 Web 版 tvRenderer.ts 的 mkMesh()。
 *
 * 两种网格的第二属性不同：
 *   screen —— a_2 是 uv(vec2)
 *   rim    —— a_2 是 extra(vec3)，另有 a_3 顶点色(UNSIGNED_BYTE, 归一化)
 */
class TvMesh(
    val posBuf: Int,
    val normBuf: Int,
    val attr2Buf: Int,
    val attr2Size: Int,
    val vcolBuf: Int,     // 0 表示没有
    val idxBuf: Int,
    val indexCount: Int,
    /**
     * CPU 侧的顶点坐标拷贝（x,y,z 交错）。
     *
     * 上传 VBO 后原始数据本来可以丢，但 `TvRenderer.getScreenRect()`
     * 要**逐顶点投影**求屏幕内腔边界（Web 版 tvRenderer.ts:2114 同款算法），
     * 从 GPU 读回来代价太大，所以留一份。只对 screen 网格保留。
     */
    val cpuVerts: FloatArray? = null,
) {
    /** 按着色器里的 a_0/a_1/a_2/a_3 绑定，照 Web 版 bindMesh()。 */
    fun bind(p: GlProgram, isRim: Boolean) {
        val a0 = p.attrib("a_0")
        val a1 = p.attrib("a_1")
        val a2 = p.attrib("a_2")
        val a3 = p.attrib("a_3")

        GLES20.glBindBuffer(GLES20.GL_ARRAY_BUFFER, posBuf)
        GLES20.glEnableVertexAttribArray(a0)
        GLES20.glVertexAttribPointer(a0, 3, GLES20.GL_FLOAT, false, 0, 0)

        GLES20.glBindBuffer(GLES20.GL_ARRAY_BUFFER, normBuf)
        GLES20.glEnableVertexAttribArray(a1)
        GLES20.glVertexAttribPointer(a1, 3, GLES20.GL_FLOAT, false, 0, 0)

        GLES20.glBindBuffer(GLES20.GL_ARRAY_BUFFER, attr2Buf)
        GLES20.glEnableVertexAttribArray(a2)
        GLES20.glVertexAttribPointer(a2, attr2Size, GLES20.GL_FLOAT, false, 0, 0)

        if (isRim && a3 >= 0 && vcolBuf != 0) {
            // 顶点色是 UNSIGNED_BYTE，必须归一化到 0..1
            GLES20.glBindBuffer(GLES20.GL_ARRAY_BUFFER, vcolBuf)
            GLES20.glEnableVertexAttribArray(a3)
            GLES20.glVertexAttribPointer(a3, 3, GLES20.GL_UNSIGNED_BYTE, true, 0, 0)
        }

        GLES20.glBindBuffer(GLES20.GL_ELEMENT_ARRAY_BUFFER, idxBuf)
    }

    fun draw() {
        GLES20.glDrawElements(GLES20.GL_TRIANGLES, indexCount, GLES20.GL_UNSIGNED_SHORT, 0)
    }

    fun release() {
        val bufs = mutableListOf(posBuf, normBuf, attr2Buf, idxBuf)
        if (vcolBuf != 0) bufs.add(vcolBuf)
        GLES20.glDeleteBuffers(bufs.size, bufs.toIntArray(), 0)
    }

    companion object {
        private const val TAG = "TvMesh"

        /**
         * 从 assets/tv/tvMesh.json 读取 screen 与 rim 两个网格。
         * JSON 结构与 Web 版 tvPanelMesh 输出一致，纯数据，不需要任何换算。
         */
        fun loadFromAssets(assets: AssetManager): Pair<TvMesh, TvMesh>? {
            val text = try {
                assets.open("tv/tvMesh.json").bufferedReader().use { it.readText() }
            } catch (e: Exception) {
                Log.e(TAG, "读取 tvMesh.json 失败: ${e.message}")
                return null
            }
            return try {
                val root = JSONObject(text)
                val screenObj = root.getJSONObject("screen")
                val rimObj = root.getJSONObject("rim")

                // rim 的 a_2(extra) 必须由 screen 网格算出来，所以先解 screen
                val screenVerts = screenObj.getJSONArray("verts").toFloatArray()
                val screenFaces = screenObj.getJSONArray("faces").toIntArray()
                val rimVerts = rimObj.getJSONArray("verts").toFloatArray()
                val rimExtra = computeRimExtra(screenVerts, screenFaces, rimVerts)

                val screen = parse(screenObj, false, null)
                val rim = parse(rimObj, true, rimExtra)
                if (screen == null || rim == null) null else screen to rim
            } catch (e: Exception) {
                Log.e(TAG, "解析 tvMesh.json 失败: ${e.message}")
                null
            }
        }

        /**
         * 外壳每个顶点「到最近屏幕边」的向量（照 es2.cpp:939-966）。
         *
         * tv.vert 用它算 v_blend = min(19.6 * |a_2|, 1.0)：
         * 靠近屏幕时 v_blend→0（外框显出更多反射光），远离时→1（纯材质）。
         * 外框边上那圈柔光就是它做出来的 —— 所以**绝不能补零**，
         * 补零等于 v_blend 恒 0，外壳会变成一坨亮面。
         */
        private fun computeRimExtra(
            screenVerts: FloatArray,
            screenFaces: IntArray,
            rimVerts: FloatArray,
        ): FloatArray {
            val edges = createUniqueEdges(screenFaces)
            val rimCount = rimVerts.size / 3
            val out = FloatArray(rimCount * 3)
            val closest = FloatArray(3)

            for (i in 0 until rimCount) {
                val px = rimVerts[3 * i]
                val py = rimVerts[3 * i + 1]
                val pz = rimVerts[3 * i + 2]
                var shortestDist = 1000000f
                var sx = 0f; var sy = 0f; var sz = 0f

                var j = 0
                while (j < edges.size) {
                    val ai = 3 * edges[j]
                    val bi = 3 * edges[j + 1]
                    closestOnSegment(
                        closest, px, py, pz,
                        screenVerts[ai], screenVerts[ai + 1], screenVerts[ai + 2],
                        screenVerts[bi], screenVerts[bi + 1], screenVerts[bi + 2],
                    )
                    val dx = closest[0] - px
                    val dy = closest[1] - py
                    val dz = closest[2] - pz
                    val dist = dx * dx + dy * dy + dz * dz
                    if (dist < shortestDist) {
                        shortestDist = dist
                        sx = dx; sy = dy; sz = dz
                    }
                    j += 2
                }
                out[3 * i] = sx
                out[3 * i + 1] = sy
                out[3 * i + 2] = sz
            }
            return out
        }

        /** 找出只属于一个面的边（es2util.cpp createUniqueEdges）。 */
        private fun createUniqueEdges(faces: IntArray): IntArray {
            // LinkedHashMap 保持插入顺序，与 Web 版 Map 的遍历顺序一致
            val seen = LinkedHashMap<Long, Int>()
            var f = 0
            while (f < faces.size) {
                val t0 = faces[f]; val t1 = faces[f + 1]; val t2 = faces[f + 2]
                val tri = intArrayOf(t0, t1, t2)
                for (e in 0 until 3) {
                    val a = tri[e]
                    val b = tri[(e + 1) % 3]
                    val lo = minOf(a, b)
                    val hi = maxOf(a, b)
                    // 用 long 拼 key，避免字符串拼接开销（语义与 "a_b" 相同）
                    val key = (lo.toLong() shl 32) or (hi.toLong() and 0xFFFFFFFFL)
                    seen[key] = (seen[key] ?: 0) + 1
                }
                f += 3
            }
            val out = ArrayList<Int>()
            for ((key, n) in seen) {
                if (n != 1) continue
                out.add((key shr 32).toInt())
                out.add((key and 0xFFFFFFFFL).toInt())
            }
            return out.toIntArray()
        }

        /** 线段上的最近点（es2util.cpp vec3ClosestOnSegment）。 */
        private fun closestOnSegment(
            out: FloatArray,
            px: Float, py: Float, pz: Float,
            ax: Float, ay: Float, az: Float,
            bx: Float, by: Float, bz: Float,
        ) {
            val ux = bx - ax; val uy = by - ay; val uz = bz - az
            val len2 = ux * ux + uy * uy + uz * uz
            var t = if (len2 > 0f) ((px - ax) * ux + (py - ay) * uy + (pz - az) * uz) / len2 else 0f
            t = if (t < 0f) 0f else if (t > 1f) 1f else t
            out[0] = ax + ux * t
            out[1] = ay + uy * t
            out[2] = az + uz * t
        }

        /**
         * @param rimExtra rim 的 a_2：由 computeRimExtra 算出的向量数组；
         *                 非 rim 网格传 null。
         */
        private fun parse(o: JSONObject, isRim: Boolean, rimExtra: FloatArray?): TvMesh? {
            val verts = o.getJSONArray("verts").toFloatArray()
            val norms = o.getJSONArray("norms").toFloatArray()
            val faces = o.getJSONArray("faces").toShortArray()
            val vertNum = o.getInt("vertNum")

            // screen 用 uvs(vec2)；rim 的 a_2 是**运行时算出来的** rim_extra(vec3)，
            // 不是 JSON 里的字段 —— 见下方 computeRimExtra 说明。
            val attr2: FloatArray
            val attr2Size: Int
            if (!isRim) {
                attr2 = o.getJSONArray("uvs").toFloatArray()
                attr2Size = 2
                require(attr2.size == vertNum * 2) { "screen uvs 长度不对: ${attr2.size} != ${vertNum * 2}" }
            } else {
                attr2Size = 3
                attr2 = rimExtra ?: run {
                    Log.e(TAG, "rim 缺少 extra 数据（computeRimExtra 未执行）")
                    return null
                }
                require(attr2.size == vertNum * 3) { "rim extra 长度不对: ${attr2.size} != ${vertNum * 3}" }
            }

            val vcols = if (isRim && o.has("vcols")) o.getJSONArray("vcols").toFloatArray() else null

            require(verts.size == vertNum * 3) { "verts 长度不对: ${verts.size} != ${vertNum * 3}" }
            require(norms.size == vertNum * 3) { "norms 长度不对: ${norms.size} != ${vertNum * 3}" }

            val posBuf = uploadFloats(verts)
            val normBuf = uploadFloats(norms)
            val attr2Buf = uploadFloats(attr2)
            val vcolBuf = if (vcols != null) uploadBytes(vcols) else 0
            val idxBuf = uploadShorts(faces)

            Log.i(TAG, "${if (isRim) "rim" else "screen"}: $vertNum 顶点, ${faces.size / 3} 面")
            return TvMesh(
                posBuf, normBuf, attr2Buf, attr2Size, vcolBuf, idxBuf, faces.size,
                // screen 留 CPU 顶点供 getScreenRect 逐顶点投影；rim 不用
                cpuVerts = if (isRim) null else verts,
            )
        }

        private fun uploadFloats(data: FloatArray): Int {
            val b = IntArray(1)
            GLES20.glGenBuffers(1, b, 0)
            GLES20.glBindBuffer(GLES20.GL_ARRAY_BUFFER, b[0])
            GLES20.glBufferData(GLES20.GL_ARRAY_BUFFER, data.size * 4, data.toFb(), GLES20.GL_STATIC_DRAW)
            return b[0]
        }

        /** 顶点色：JSON 里是 0..255 的数值，转 UNSIGNED_BYTE 上传。 */
        private fun uploadBytes(data: FloatArray): Int {
            val bytes = ByteArray(data.size) { i -> data[i].toInt().coerceIn(0, 255).toByte() }
            val b = IntArray(1)
            GLES20.glGenBuffers(1, b, 0)
            GLES20.glBindBuffer(GLES20.GL_ARRAY_BUFFER, b[0])
            val buf = ByteBuffer.allocateDirect(bytes.size).order(ByteOrder.nativeOrder())
            buf.put(bytes); buf.position(0)
            GLES20.glBufferData(GLES20.GL_ARRAY_BUFFER, bytes.size, buf, GLES20.GL_STATIC_DRAW)
            return b[0]
        }

        private fun uploadShorts(data: ShortArray): Int {
            val b = IntArray(1)
            GLES20.glGenBuffers(1, b, 0)
            GLES20.glBindBuffer(GLES20.GL_ELEMENT_ARRAY_BUFFER, b[0])
            val buf = ByteBuffer.allocateDirect(data.size * 2).order(ByteOrder.nativeOrder())
                .asShortBuffer().apply { put(data); position(0) }
            GLES20.glBufferData(GLES20.GL_ELEMENT_ARRAY_BUFFER, data.size * 2, buf, GLES20.GL_STATIC_DRAW)
            return b[0]
        }

        private fun FloatArray.toFb(): FloatBuffer =
            ByteBuffer.allocateDirect(size * 4).order(ByteOrder.nativeOrder())
                .asFloatBuffer().apply { put(this@toFb); position(0) }

        private fun JSONArray.toFloatArray(): FloatArray =
            FloatArray(length()) { getDouble(it).toFloat() }

        private fun JSONArray.toIntArray(): IntArray =
            IntArray(length()) { getInt(it) }

        private fun JSONArray.toShortArray(): ShortArray =
            ShortArray(length()) { getInt(it).toShort() }
    }
}
