package com.ymingbo.ember

import android.content.res.AssetManager
import android.opengl.GLES20
import android.util.Log

/**
 * 着色器程序封装。
 *
 * 这里的 GLSL 源码是**原样**从 Web 版 tvRenderer.ts 抽出来的（见 assets/tv 下的 .vert/.frag），
 * 一个字都没改。原因：Web 版跑在 WebGL1 上，就是 GLSL ES 1.00；Android GLES2 用的是
 * 同一套方言（attribute / varying / gl_FragColor 全都在），所以可以原样复用。
 *
 * 千万不要「顺手升级到 GLES3 / 加 #version 300 es」：
 * 那会要求把 attribute 改成 in、varying 改成 out/in、gl_FragColor 改成自定义 out 变量，
 * 等于把 14 个着色器全部重写一遍，还容易在某个 pass 里改错导致画面微妙不一致。
 * 上游 es2.cpp 就是 ES2，保持一致才是「跟 Web 版一致」的正确做法。
 */
class GlProgram private constructor(
    val id: Int,
    val name: String,
) {
    private val uniformCache = HashMap<String, Int>()

    /** 取 uniform 位置（带缓存；不存在时返回 -1，调用方自己决定要不要报错）。 */
    fun uniform(name: String): Int {
        uniformCache[name]?.let { return it }
        val loc = GLES20.glGetUniformLocation(id, name)
        uniformCache[name] = loc
        return loc
    }

    /** 取 attribute 位置。 */
    fun attrib(name: String): Int = GLES20.glGetAttribLocation(id, name)

    fun use() = GLES20.glUseProgram(id)

    fun release() {
        GLES20.glDeleteProgram(id)
    }

    companion object {
        private const val TAG = "GlProgram"

        /**
         * 最近一次着色器编译/链接失败的真实日志。
         *
         * 用途：只写 logcat 的话，先生实机测试时看不到具体是哪一行报错，
         * 只能转述"sharpen 着色器加载失败"这种笼统结论。
         * 把驱动返回的原始信息暴露到界面上，才能一次定位。
         */
        var lastError: String? = null
            private set

        /**
         * 从 assets 加载一对顶点/片元着色器并链接。
         * 必须在 EGL 上下文已 makeCurrent 的线程上调用。
         *
         * 🔴 文件名后缀是 `_vs.vert` / `_fs.frag`，不是单纯的 `.vert` / `.frag`。
         *
         * 这是 2026-12-18「sharpen: 读取着色器文件失败」的根因。
         *
         * 文件是从 Web 版 assets 目录整体拷过来的，那边命名是
         *   sharpen_vs.vert / sharpen_fs.frag / tv_fs.frag ...
         * （vs = vertex shader，fs = fragment shader），
         * 而这里的调用方只传逻辑名 "sharpen"，我拼的是 "$name.vert"，
         * 于是去找 tv/sharpen.vert —— 文件不存在，assets.open 抛异常，
         * 被 readAsset 捕获取而返回 null，最终表现为"读取着色器文件失败"。
         *
         * 更隐蔽的是：这跟 GLSL 语法一点关系都没有。前一版我一直在查
         * precision 声明、varying 数组、uniform 索引这些编译期问题，
         * 方向完全错了 —— 报错文字已经明说"读取文件失败"，是 IO 层的事。
         *
         * 现在按真实命名拼接：顶点 `_vs.vert`，片元 `_fs.frag`。
         *
         * 注：`tv` 这个逻辑名对应 tv_vs.vert / tv_fs.frag，与其它命名规律一致，
         * 不会有歧义（面板用的 panel_fs.frag 走的是另一条加载路径，见 PanelRenderer）。
         */
        fun loadFromAssets(assets: AssetManager, name: String): GlProgram? {
            val vs = readAsset(assets, "${name}_vs.vert") ?: return null
            val fs = readAsset(assets, "${name}_fs.frag") ?: return null
            val id = build(vs, fs, name) ?: return null
            return GlProgram(id, name)
        }

        private fun readAsset(assets: AssetManager, path: String): String? {
            return try {
                assets.open("tv/$path").bufferedReader().use { it.readText() }
            } catch (e: Exception) {
                /* 🔴 读取失败也要写进 lastError。
                 *
                 * 之前这里只 logcat，lastError 保持上一次的值（通常是 null），
                 * 于是 TvRenderer 拿到 null 只能显示兜底的"读取着色器文件失败"，
                 * 看不出到底是哪个文件、什么原因。
                 *
                 * 现在把完整路径和异常原因都带上，界面一眼可见 ——
                 * 上次那个 `_vs/_fs` 后缀问题，若早有这条信息，
                 * 第一次实机就能直接看到 "assets/tv/sharpen.vert 不存在"。 */
                val msg = "读取 assets/tv/$path 失败: ${e.javaClass.simpleName}: ${e.message}"
                lastError = msg
                Log.e(TAG, msg)
                null
            }
        }

        fun build(vsSrc: String, fsSrc: String, name: String): Int? {
            lastError = null
            val vs = compile(GLES20.GL_VERTEX_SHADER, vsSrc, "$name.vert") ?: return null
            val fs = compile(GLES20.GL_FRAGMENT_SHADER, fsSrc, "$name.frag") ?: run {
                GLES20.glDeleteShader(vs)
                return null
            }
            val prog = GLES20.glCreateProgram()
            if (prog == 0) {
                Log.e(TAG, "[$name] glCreateProgram 失败")
                GLES20.glDeleteShader(vs)
                GLES20.glDeleteShader(fs)
                return null
            }
            GLES20.glAttachShader(prog, vs)
            GLES20.glAttachShader(prog, fs)
            GLES20.glLinkProgram(prog)

            val status = IntArray(1)
            GLES20.glGetProgramiv(prog, GLES20.GL_LINK_STATUS, status, 0)
            if (status[0] != GLES20.GL_TRUE) {
                val info = GLES20.glGetProgramInfoLog(prog)
                val msg = "[$name] 链接失败: $info"
                lastError = msg
                Log.e(TAG, msg)
                GLES20.glDeleteProgram(prog)
                GLES20.glDeleteShader(vs)
                GLES20.glDeleteShader(fs)
                return null
            }
            // 链接完就可以删 shader 对象了，程序里已经保留编译结果
            GLES20.glDeleteShader(vs)
            GLES20.glDeleteShader(fs)
            return prog
        }

        private fun compile(type: Int, src: String, label: String): Int? {
            val sh = GLES20.glCreateShader(type)
            if (sh == 0) {
                Log.e(TAG, "[$label] glCreateShader 失败")
                return null
            }
            val finalSrc = ensureFragmentPrecision(src, type)
            GLES20.glShaderSource(sh, finalSrc)
            GLES20.glCompileShader(sh)
            val status = IntArray(1)
            GLES20.glGetShaderiv(sh, GLES20.GL_COMPILE_STATUS, status, 0)
            if (status[0] != GLES20.GL_TRUE) {
                val log = GLES20.glGetShaderInfoLog(sh)
                /* 把驱动原始报错 + 出错位置的源码行一起带出去。
                 * 只给错误码（"编译失败"）没法定位；只给 log 也可能缺少上下文。
                 * 这里把 log 与带行号源码都塞进 lastError，界面上直接可读。 */
                val msg = "[$label] 编译失败:\n$log\n---- 源码 ----\n${withLineNumbers(finalSrc)}"
                lastError = msg
                Log.e(TAG, msg)
                GLES20.glDeleteShader(sh)
                return null
            }
            return sh
        }

        /**
         * 给片元着色器补上默认浮点精度声明。
         *
         * 🔴 这是 2026-12-18「sharpen 着色器加载失败」的根因修复。
         *
         * GLSL ES 1.00 规范要求：片元着色器**必须**有默认浮点精度声明
         * （`precision mediump float;` 或 highp），除非每个 float 变量都写了
         * 显式精度限定符。
         *
         * 我们这批着色器是原样从 Web 版抽的，7 个片元里只有 panel_fs.frag 带了
         * precision 声明，其余 6 个没有 —— 而 sharpen_fs.frag 里还有
         * `uniform vec3 u_sharpenKernel[5]` 这种没写精度的变量。
         *
         * Web 版能跑是因为桌面浏览器的 WebGL 实现普遍宽松（把缺失精度当
         * mediump 处理）；但移动 GPU 驱动多数严格按规范判，缺声明直接编译失败。
         *
         * 处理方式：**不改源文件**，编译前在版本号行/注释之后插入
         * `precision mediump float;`。这样 Web 与 Android 仍是同一份源码，
         * 只有 Android 侧补齐规范要求。已有 precision 声明的（panel）不重复插入。
         */
        private fun ensureFragmentPrecision(src: String, type: Int): String {
            if (type != GLES20.GL_FRAGMENT_SHADER) return src
            if (Regex("""(?m)^\s*precision\s+\w+\s+float\s*;""").containsMatchIn(src)) return src

            val lines = src.lines().toMutableList()
            // 插在 #version / #extension / 注释之后、第一行实际声明之前
            var insertAt = 0
            for (i in lines.indices) {
                val t = lines[i].trim()
                if (t.isEmpty() || t.startsWith("#version") ||
                    t.startsWith("#extension") || t.startsWith("//") ||
                    (t.startsWith("/*") && !t.endsWith("*/")) || t.endsWith("*/")
                ) {
                    insertAt = i + 1
                } else break
            }
            lines.add(insertAt, "precision mediump float;")
            Log.i(TAG, "已为片元着色器补默认精度声明（插入第 ${insertAt + 1} 行）")
            return lines.joinToString("\n")
        }

        /** 编译失败时带行号打印，方便对着 Web 版源码定位。 */
        private fun withLineNumbers(src: String): String =
            src.lines().mapIndexed { i, l -> "%3d| %s".format(i + 1, l) }.joinToString("\n")
    }
}
