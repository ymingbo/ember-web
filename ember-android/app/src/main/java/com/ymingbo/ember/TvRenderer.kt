package com.ymingbo.ember

import android.content.res.AssetManager
import android.opengl.GLES20
import android.os.SystemClock
import android.util.Log
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.nio.FloatBuffer
import kotlin.math.PI
import kotlin.math.min
import kotlin.math.sqrt
import kotlin.math.tan

/**
 * 3D 电视渲染器 —— 逐 pass 移植自 Web 版 tvRenderer.ts（上游是 em-fceux 的 es2.cpp）。
 *
 * 策略是：结构、顺序、参数全部照搬，不改算法。凡是看起来"可以简化"的地方都不简化，
 * 因为那些地方往往正是画面效果的来源（比如 stretchFbo 当采样源时必须临时改 NEAREST，
 * 否则扫描线和像素硬边会被平均成灰雾）。
 *
 * pass 顺序（es2.cpp:696-753）：
 *   passSharpen    256x240 原始画面 → sharpenFbo (1024x240)
 *   passStretch    sharpenFbo       → stretchFbo (1024x960)，扫描线在这一步
 *   passScreen     stretchFbo       → tvFbo，贴到 3D 屏幕网格
 *   passDownsample tvFbo            → 6 级降采样（辉光用）
 *   passTV         外壳网格         → tvFbo，叠在屏幕上
 *   passCombine    tvFbo + 辉光     → 屏幕
 */
/**
 * 电视输入画面的标准尺寸：NES 的 **256×240**。
 *
 * 整条 CRT 管线（sharpen / stretch / screen / TV / combine）都按这个尺寸标定：
 *   · `sharpen_vs.vert` 里 `floor((256.0*a_2.x + 12.0)/280.0)` 写死 256 / 280
 *   · FBO 按 SCREEN_W = 4×256 = 1024、SCREEN_H = 4×240 = 960 分配
 *
 * 所以**任何非该尺寸的画面都必须在上传前适配成 256×240**
 * （苹果 II 类 / 中华学习机是 560×384，见 video-apple2.hpp:88-89）。
 * Web 版注释原话：「别的尺寸直接喂进来会错位成黑屏（Apple II 类机型 560x384 全黑）」。
 */
internal const val TV_INPUT_W = 256
internal const val TV_IDX_H = 240

class TvRenderer(private val assets: AssetManager) {

    // ---- 尺寸常量（es2.cpp:76-88，Web 版 tvRenderer.ts:45-49）----
    private val numSubps = 4
    private val inputW = TV_INPUT_W
    private val idxH = TV_IDX_H
    private val screenW = numSubps * inputW      // 1024
    private val screenH = 4 * idxH               // 960

    // ---- 视角常量（Web 版 tvRenderer.ts:88-99）----
    private val viewFovScale = 1.1677f
    private val gridCenterOffsetY = 0.0923f
    private val originalViewAspect = (292.0 / 240.0) * 1.04

    // ---- 材质常量（es2.cpp:570-573）----
    private val lightDir = floatArrayOf(0f, 0.866025f, 0.5f)
    private val viewPos = floatArrayOf(0f, 0f, 2.5f)
    private val xAxis = floatArrayOf(1f, 0f, 0f)
    private val shadowPoint = floatArrayOf(0f, 0.7737f, 0.048f)

    // ---- 降采样参数（es2.cpp:148-152）----
    private val dsWDivs = intArrayOf(4, 4, 16, 16, 64, 64)
    private val dsHDivs = intArrayOf(1, 4, 4, 16, 16, 64)
    private val dsOffs = floatArrayOf(
        -6.892337f, -4.922505f, -2.953262f, -0.98438f,
        0.98438f, 2.953262f, 4.922505f, 6.892337f,
    )
    private val dsWeights = floatArrayOf(
        0.045894f, 0.096038f, 0.157115f, 0.200954f,
        0.200954f, 0.157115f, 0.096038f, 0.045894f,
    )

    /**
     * 锐化卷积核：**5 个 vec3**，当前是恒等核（中间 1、其余 0），即 passSharpen 直通。
     * 不要"优化"回 es2 原版：原版四个 -0.28 负权重造成过冲，白字边缘镶深色、
     * 黑字边缘镶浅色，文字上肉眼可见脏像素。Web 版实测后改成恒等核。
     */
    private val sharpenKernel = floatArrayOf(
        0f, 0f, 0f,
        0f, 0f, 0f,
        1f, 1f, 1f,
        0f, 0f, 0f,
        0f, 0f, 0f,
    )

    private val convergenceV = 0.0f
    private val scanlinesV = 0.0f
    private val smoothenY = 0.0f

    /** 屏幕配色编码（displayEffects.ts:27）：0=彩色 1=绿色磷光 2=灰白。 */
    private var screenColorMode = 0f

    /**
     * 设置屏幕配色（0=彩色 / 1=绿色磷光 / 2=灰白）。
     *
     * 🔴 2026-12-19 先生指出「画面色彩在 3d 模式不生效」，根因就在这里：
     * `screenColorMode` 声明成 0f 之后**从来没有被赋值过** ——
     * 声明时写了「照 es2.cpp / displayEffects.ts」，draw() 里也老老实实
     * `glUniform1f(u_colorMode, screenColorMode)` 提交了，但这个变量永远是 0。
     * 于是 3D 模式不论界面上选绿屏还是黑白，着色器拿到的都是「彩色」，
     * 看起来就是「色彩开关没反应」。
     *
     * 2D 路径没这个问题 —— EmulatorSurfaceView.colorMode 的 setter 直接换
     * ColorMatrix，所以同一个开关在 2D 下是好的，只在 3D 下失灵，
     * 这也正是「只在 3D 模式不生效」的原因。
     *
     * 编码必须跟 Web 版 screenColorCode 完全一致（color:0 / green:1 / gray:2），
     * 界面传下来的 Int 直接当 float 用，不做任何重映射。
     */
    fun setScreenColorMode(mode: Int) {
        screenColorMode = mode.coerceIn(0, 2).toFloat()
    }

    /** u_uvScale —— 照 es2.cpp:605 原值（1+25/256, 1+15/240），不是 1.0。 */
    private val uvScaleX = 1.0f + 25.0f / inputW
    private val uvScaleY = 1.0f + 15.0f / idxH

    // ---- GL 对象 ----
    private var sharpenProg: GlProgram? = null
    private var stretchProg: GlProgram? = null
    private var screenProg: GlProgram? = null
    private var tvProg: GlProgram? = null

    /* ---- 底部控制面板（电源键 / 指示灯 / 音量旋钮）----
       这块面板 fceux 原版没有，tvMesh.json 里也不含，是我们自己加的，
       几何由 TvPanelMesh 程序化生成（见 Web 版 tvPanelMesh.ts）。 */
    private var panelProg: GlProgram? = null
    private var panelMeshGpu: PanelMeshGpu? = null
    private var panelMeshData: TvPanelMesh? = null

    /** 面板当前是否可见。 */
    var panelVisible = true

    /** 指示灯是否点亮（机器上电时亮）。 */
    var panelLedOn = false

    /** 电源键锁定按下状态：开机时凹进去、关机时弹出来。 */
    var panelPowerLatched = false

    /** 音量旋钮角度（弧度），由 [setVolume] 换算。 */
    private var panelKnobAngle = 0f
    private var dsProg: GlProgram? = null
    private var combineProg: GlProgram? = null

    private var sharpenFbo: GlFbo? = null
    private var stretchFbo: GlFbo? = null
    private var tvFbo: GlFbo? = null
    private val dsFbos = arrayOfNulls<GlFbo>(6)

    private var screenMesh: TvMesh? = null
    private var rimMesh: TvMesh? = null

    private var quadPosBuf = 0
    private var quadUvBuf = 0
    private var noiseTex = 0

    private val proj = FloatArray(16)
    private val view = FloatArray(16)
    private val mvp = FloatArray(16)

    /** 输出画布尺寸（屏幕上那块矩形的像素尺寸）。 */
    private var canvasW = 1
    private var canvasH = 1

    private var ready = false
    var initError: String? = null
        private set

    /** 在 EGL 上下文已生效的线程上调用一次。 */
    fun init(): Boolean {
        initError = null

        /* 🔴 失败时把 **驱动返回的真实编译日志** 一起带出去。
         *
         * 之前只写 "sharpen 着色器加载失败"，看不到 GLSL 到底哪一行不合法，
         * 只能靠猜 —— 猜错一次就白等先生一次实机测试。
         * 现在 GlProgram.lastError 里存了带行号的源码 + 原始 log，
         * 直接显示在界面状态条上，一次定位。 */
        sharpenProg = GlProgram.loadFromAssets(assets, "sharpen")
            ?: return fail("sharpen: ${GlProgram.lastError ?: "读取着色器文件失败"}")
        stretchProg = GlProgram.loadFromAssets(assets, "stretch")
            ?: return fail("stretch: ${GlProgram.lastError ?: "读取着色器文件失败"}")
        screenProg = GlProgram.loadFromAssets(assets, "screen")
            ?: return fail("screen: ${GlProgram.lastError ?: "读取着色器文件失败"}")
        tvProg = GlProgram.loadFromAssets(assets, "tv")
            ?: return fail("tv: ${GlProgram.lastError ?: "读取着色器文件失败"}")
        dsProg = GlProgram.loadFromAssets(assets, "downsample")
            ?: return fail("downsample: ${GlProgram.lastError ?: "读取着色器文件失败"}")
        combineProg = GlProgram.loadFromAssets(assets, "combine")
            ?: return fail("combine: ${GlProgram.lastError ?: "读取着色器文件失败"}")
        panelProg = GlProgram.loadFromAssets(assets, "panel")
            ?: return fail("panel: ${GlProgram.lastError ?: "读取着色器文件失败"}")

        // passSharpen / passStretch 的目标缓冲（es2.cpp:905 / 911）
        sharpenFbo = GlFbo.create(screenW, idxH, GLES20.GL_NEAREST) ?: return fail("sharpenFbo 创建失败")
        stretchFbo = GlFbo.create(screenW, screenH, GLES20.GL_LINEAR) ?: return fail("stretchFbo 创建失败")
        tvFbo = GlFbo.create(screenW, screenH, GLES20.GL_NEAREST) ?: return fail("tvFbo 创建失败")

        for (i in 0 until 6) {
            dsFbos[i] = GlFbo.create(screenW / dsWDivs[i], screenH / dsHDivs[i], GLES20.GL_LINEAR)
                ?: return fail("dsFbos[$i] 创建失败")
        }

        // 3D 网格（screen + rim，rim 的 extra 由 screen 边缘算出）
        val meshes = TvMesh.loadFromAssets(assets) ?: return fail("tvMesh.json 加载失败")
        screenMesh = meshes.first
        rimMesh = meshes.second

        // 底部控制面板几何（程序化生成，不在 tvMesh.json 里）
        panelMeshData = TvPanelMesh.build()
        panelMeshGpu = PanelMeshGpu.upload(panelMeshData!!)

        // 全屏四边形
        val pos = floatArrayOf(-1f, -1f, 1f, -1f, -1f, 1f, 1f, 1f)
        val uv = floatArrayOf(0f, 0f, 1f, 0f, 0f, 1f, 1f, 1f)
        val bufs = IntArray(2)
        GLES20.glGenBuffers(2, bufs, 0)
        quadPosBuf = bufs[0]
        quadUvBuf = bufs[1]
        GLES20.glBindBuffer(GLES20.GL_ARRAY_BUFFER, quadPosBuf)
        GLES20.glBufferData(GLES20.GL_ARRAY_BUFFER, pos.size * 4, pos.toFb(), GLES20.GL_STATIC_DRAW)
        GLES20.glBindBuffer(GLES20.GL_ARRAY_BUFFER, quadUvBuf)
        GLES20.glBufferData(GLES20.GL_ARRAY_BUFFER, uv.size * 4, uv.toFb(), GLES20.GL_STATIC_DRAW)

        noiseTex = createNoiseTexture()

        // ---- 纹理单元绑定点：初始化设一次（Web 版 tvRenderer.ts:1590-1625）----
        screenProg!!.use()
        GLES20.glUniform1i(screenProg!!.uniform("u_stretchTex"), 0)
        GLES20.glUniform1i(screenProg!!.uniform("u_noiseTex"), 1)
        GLES20.glUniform2f(screenProg!!.uniform("u_uvScale"), uvScaleX, uvScaleY)

        tvProg!!.use()
        GLES20.glUniform1i(tvProg!!.uniform("u_noiseTex"), 1)
        GLES20.glUniform1i(tvProg!!.uniform("u_downsample1Tex"), 2)
        GLES20.glUniform1i(tvProg!!.uniform("u_downsample3Tex"), 3)
        GLES20.glUniform1i(tvProg!!.uniform("u_downsample5Tex"), 4)

        dsProg!!.use()
        GLES20.glUniform1i(dsProg!!.uniform("u_downsampleTex"), 2)

        combineProg!!.use()
        GLES20.glUniform1i(combineProg!!.uniform("u_tvTex"), 0)
        GLES20.glUniform1i(combineProg!!.uniform("u_noiseTex"), 1)
        GLES20.glUniform1i(combineProg!!.uniform("u_downsample3Tex"), 3)
        GLES20.glUniform1i(combineProg!!.uniform("u_downsample5Tex"), 5)
        /* es2.cpp:807-810  u_glow = (v, v², v + v²)，其中 v = 0.1 * GLOW。
           GLOW 默认 0.2（config.inc.hpp:10）⇒ v = 0.02。 */
        val glowV = 0.1f * 0.2f
        GLES20.glUniform3f(combineProg!!.uniform("u_glow"), glowV, glowV * glowV, glowV + glowV * glowV)

        // ---- 两套材质（es2.cpp:609 / 631）----
        initShading(screenProg!!, 4.0f, 0.001f, 0.0f, 0.065f, 41f, 0.04f, 4f)
        initShading(tvProg!!, 4.0f, 0.0038f, 0.0035f, 0.039f, 49f, 0.03f, 4f)

        buildMvp()

        ready = true
        Log.i(TAG, "TV 渲染器初始化完成：$screenW x $screenH")
        return true
    }

    // ==================== CRT 关机动画（照搬 Web 版 tvRenderer.ts:1753-1798）====================

    /** 塌缩段时长：整屏 → 一条线 → 一个点（Web 版 CRT_COLLAPSE_MS） */
    private val crtCollapseMs = 250L

    /** 余辉衰减时长，接在塌缩段之后（Web 版 CRT_GLOW_MS） */
    private val crtGlowMs = 220L

    /** 整段时长 = 塌缩 + 余辉（Web 版 CRT_OFF_TOTAL） */
    private val crtOffTotal = crtCollapseMs + crtGlowMs

    /**
     * 动画起始时刻（uptimeMillis 口径），null 表示没在播放。
     *
     * Web 版用 performance.now()，安卓对应 SystemClock.uptimeMillis() ——
     * 都是"开机以来的单调毫秒数"，不受系统时间调整影响，正合适做动画计时。
     */
    private var crtOffStart: Long? = null

    /** 开始播放关机动画。[atMs] 传未来时刻表示"待启动"。 */
    fun startCrtOff(atMs: Long) {
        crtOffStart = atMs
    }

    /** 是否正在播放关机动画。 */
    fun isCrtOffPlaying(): Boolean = crtOffStart != null

    /** 取消关机动画（重新开机时调，否则余辉会残留在新画面后面）。 */
    fun cancelCrtOff() {
        crtOffStart = null
    }

    /**
     * 按当前时刻算出四个动画参数，逐行照搬 Web 版 computeCrtParams
     * （tvRenderer.ts:1768-1798）。
     *
     * @return [phase, collapse, width, glow]
     *   正常显示时返回 [0, 1, 1, 0] —— **collapse/width 是 1 不是 0**。
     */
    private fun computeCrtParams(now: Long): FloatArray {
        // 没在播放 → 正常显示
        if (crtOffStart == null) return floatArrayOf(0f, 1f, 1f, 0f)

        /* 待启动（起点在未来）：说明这是断电后第一帧之前 —— 从这一刻起算。
           Web 版同样处理：断电到首帧之间要跑重渲染 + wasm 断电，
           若从点按时刻算，动画头一段会被整个跳过。 */
        val start = crtOffStart!!
        if (start > now) {
            crtOffStart = now
            return computeCrtParams(now)
        }

        val tMs = (now - start).coerceAtLeast(0L)
        // 播完 → 定在最终态（收成一点、无辉光）
        if (tMs >= crtOffTotal) return floatArrayOf(1f, 0.0008f, 0.0008f, 0f)

        /* 下面全部用 Float 毫秒量计算 —— 避免 Long 与 Float 混算
         * （Kotlin 里 Long * Float 会要求字面量是 Long，编译不过）。
         * 动画精度只需到亚毫秒，Float 完全够。 */
        val t = tMs.toFloat()
        val collapseMs = crtCollapseMs.toFloat()
        val glowMs = crtGlowMs.toFloat()

        /* ① 纵向压缩：塌缩段的前 55% 把画面压成一条横线。
           曲线 (1-t)^2 —— 前段快、后段慢，像真的塌下去。 */
        val squashT = (t / (collapseMs * 0.55f)).coerceAtMost(1f)
        val collapse = Math.pow((1f - squashT).toDouble(), 2.0).toFloat()

        /* ② 横向压缩：从塌缩段的 20% 处跟上，到末尾收成一个点。
           两条曲线叠着走，先塌成线、线再收成点。 */
        val wStart = collapseMs * 0.2f
        val widthT = ((t - wStart) / (collapseMs - wStart)).coerceIn(0f, 1f)
        val width = Math.pow((1f - widthT).toDouble(), 1.8).toFloat()

        /* ③ 余辉：塌缩段结束后接管，按自己的时长衰减。
           起始一小段淡入避免光点凭空冒出，之后 (1-t)^3 让前段保持亮再陡降。 */
        val glowElapsed = (t - collapseMs).coerceAtLeast(0f)
        val glowT = (glowElapsed / glowMs).coerceAtMost(1f)
        val glowIn = Math.min(1f, glowT * 10f)
        val glow = if (t < collapseMs) {
            0f
        } else {
            Math.pow((1f - glowT).toDouble(), 3.0).toFloat() * glowIn
        }

        return floatArrayOf(
            1f,
            Math.max(collapse, 0.0008f),
            Math.max(width, 0.0008f),
            glow,
        )
    }

    private fun fail(msg: String): Boolean {
        Log.e(TAG, msg)
        initError = msg
        ready = false
        return false
    }

    /** 画布尺寸变化时调用（旋转/分屏）。宽高比与 Web 版一样取画布实际值。 */
    fun resize(width: Int, height: Int) {
        if (width <= 0 || height <= 0) return
        canvasW = width
        canvasH = height
        buildMvp()
    }

    /**
     * 构建 MVP（Web 版 buildMvp，tvRenderer.ts:1483-1502）。
     *
     * 宽高比取**画布实际 w/h**，不是原版的固定常量 —— Web 版注释说明过：
     * 用固定常量会让网格不按画布比例落位。fov 单独由 VIEW_FOV_SCALE 控制，
     * 两者不能绑在同一个常量上（否则横向被压 22%，电视会变扁）。
     */
    /**
     * 电视机网格（含底部面板）的宽高比。
     *
     * Web 版 EmulatorCanvas.tsx:212 的 TV_ASPECT，注释写明实测值：
     *   网格（rim + 面板）宽 2.0722（X ±1.0361）、高 1.8434（Y +0.8294 ~ -1.014）
     *   → 比例 1.1241
     *
     * 这个值**必须同时用于两处**，否则投影和画布比例不一致：
     *   ① buildMvp 里的投影 aspect
     *   ② 视口 letterbox 的宽高比（见 updateViewport）
     *
     * 🔴 这是「画面溢出 / 外壳下方画不完整」的根因。
     * 安卓侧原先用 canvasW/canvasH（Surface 实际尺寸，实测 1168×993 = 1.176），
     * 而 Web 版 3D 模式用的是固定 1.1241。1.176 比 1.1241 宽 4.6%，
     * 投影按更宽的比例算 → 电视机被横向拉伸变形，
     * 纵向可容纳的高度变小 → 外壳下方超出视口被裁掉。
     *
     * 为什么不用视图比例：网格尺寸是固定的，画布的宽高比如果跟着
     * 手机屏幕变，电视要么撑不满、要么超出被裁。Web 版也是这个道理，
     * 所以它宁可让画布留黑边（letterbox），也要保证网格比例恒定。
     */
    private val tvAspect = 2.0722f / 1.8434f

    /**
     * Surface 比例与网格比例允许的偏差。
     *
     * 3D 容器已锁 [2.0722f/1.8434f]，剩下的差异只来自像素取整
     * （例如 1168×993 时容器算出 993 高，实际比例可能差零点几个百分点）。
     * 2% 足够覆盖取整误差；超过 2% 说明布局异常（分屏/自由窗口），
     * 那时退回 letterbox 保比例，不硬拉伸。
     */
    private val ASPECT_TOLERANCE = 0.02f

    /**
     * 横向填充系数：让外壳最宽处正好贴到视口左右边界。
     *
     * 来源（实测反算，不是估的）：
     *   · 外壳最宽顶点 x = ±1.0361，位于 z = +0.0495 → zc = 2.5-0.0495 = 2.4505
     *   · 当前投影下该点落在 NDC ±0.99201 ⇒ 两侧共差 0.8%
     *   · 1168px × 0.8% ≈ 4.7px，正是先生实测的「侧留 4.7px」
     *
     * 1 / 0.99201 = 1.00805，横向只放大 0.805%。
     * 这个量级肉眼不可辨，但能把两侧那条缝收掉。
     * 若以后网格或视点 z 变了，须重算此值。
     */
    private val H_FILL_SCALE = 1.00805f

    /**
     * 按 TV_ASPECT 算出居中 letterbox 后的实际绘制视口。
     *
     * 参照 Web 版 fitViewport（EmulatorCanvas.tsx:216-222）的自适应逻辑：
     *   先按宽度撑满，若高度超出则改为按高度撑满
     * 这里换算成 viewport 的 x/y/w/h。剩余部分留黑（glClear 过的底色），
     * 保证电视机完整可见、比例不变形。
     *
     * @return intArrayOf(x, y, w, h)
     */
    /** 当前 letterbox 后的绘制区域（Surface 像素坐标），供触摸拾取换算。 */
    fun viewportRect(): IntArray = computeViewport()

    /**
     * 电视屏幕内腔在画布内的归一化矩形（0~1，左上原点）。
     *
     * 对应 Web 版 getScreenRect（tvRenderer.ts:2114）。「已关机」提示要盖在
     * **屏幕内腔**上，不能盖整个画布 —— 3D 模式的外框画在外壳网格上，
     * 盖满会把外框一起糊黑；关机后外框必须一直看得见。
     *
     * 算法照 Web 版：**逐顶点投影屏幕网格**取极值，不用平面公式。
     * 网格是带 z 起伏的曲面（z -0.094~0.006），透视后外圈顶点比平面算的
     * 更靠内，逐顶点投影取极值才是真实画面边界。
     *
     * 返回 [x0, y0, x1, y1]。
     */
    fun getScreenRect(): FloatArray {
        val vp = computeViewport()
        // aspect / fov 与 buildMvp 必须完全一致，否则覆盖层与画面错位
        val aspect = vp[2].toFloat() / maxOf(1, vp[3])
        /* 注意：这里**不乘** H_FILL_SCALE。
           Web 版 getScreenRect 用的就是裸 aspect + 裸 tanHalfFov，
           与它保持一致才能和鼠标拾取（hitTestPanel 那条同源链路）对上。 */
        val t = Math.tan(
            ((0.25 * PI) / originalViewAspect * viewFovScale) / 2.0,
        ).toFloat()
        val vz = 2.5f

        val verts = screenMesh?.cpuVerts ?: return floatArrayOf(0f, 0f, 1f, 1f)
        var minX = Float.MAX_VALUE
        var maxX = -Float.MAX_VALUE
        var minY = Float.MAX_VALUE
        var maxY = -Float.MAX_VALUE
        var i = 0
        while (i + 2 < verts.size) {
            val x = verts[i]
            val y = verts[i + 1]
            val z = verts[i + 2]
            /* 与 buildMvp 同一条变换：view 先平移 (0, OFFSET, -2.5)，再透视。
               保留符号取极值 —— 加了偏移后上下不对称，
               用绝对值会把「偏下的那半」当对称边界。 */
            val yv = y + gridCenterOffsetY
            val zc = -(z - vz)
            val ndcX = x / (t * aspect * zc)
            val ndcY = yv / (t * zc)
            if (ndcX < minX) minX = ndcX
            if (ndcX > maxX) maxX = ndcX
            if (ndcY < minY) minY = ndcY
            if (ndcY > maxY) maxY = ndcY
            i += 3
        }
        return floatArrayOf(
            Math.max(0f, (1f + minX) / 2f),
            Math.max(0f, (1f - maxY) / 2f),
            Math.min(1f, (1f + maxX) / 2f),
            Math.min(1f, (1f - minY) / 2f),
        )
    }

    /** 诊断用：只在尺寸变化时打一行，便于核对「电视到底占了多少宽」。 */
    /**
     * 计算绘制视口。
     *
     * 🔴 2026-12-18 按 Web 版思路重写（先生反馈「左右还是有溢出」）。
     *
     * Web 版的链路是：
     *   ① fitViewport 把 **canvas 本身**缩成网格比例 1.1241；
     *   ② 投影 aspect = canvas.width/canvas.height（即 1.1241）；
     *   ③ viewport 铺满整个 canvas —— 不存在 letterbox，两侧不会有第二条边。
     *
     * 安卓这边 Surface 尺寸是外部（Compose 容器）给的，不可能像 canvas 那样
     * 想多高就多高。原来的做法是「在 Surface 里挖一块 1.1241 的区域居中」，
     * 于 1168×993 下算出 1116×993，左右各留 26px。
     * 而 passCombine 的清屏色是**纯黑**、容器背景却是 0xFF12171D（深灰蓝），
     * 两种不同颜色并排夹在电视两侧 —— 视觉上就是「电视边上有条异色缝、
     * 看着像没贴合或溢出了」。
     *
     * 现在改成：**viewport 尽量铺满 Surface**（只保留比例失真容差），
     * 投影 aspect 跟着实际视口比例走。这样两侧不再有异色条，
     * 与 Web 版「铺满」的观感一致。
     *
     * 比例失真上限用 [ASPECT_TOLERANCE]：容器比例理论上已锁 1.1241，
     * 剩下的差异只来自像素取整（零点几个百分点），可忽略；
     * 若某机型差异超过容差（比如分屏），仍走 letterbox 保比例，不硬拉伸。
     */
    private fun computeViewport(): IntArray {
        val vw = maxOf(1, canvasW)
        val vh = maxOf(1, canvasH)
        val actual = vw.toFloat() / vh

        /* 容器已按网格比例排布 → 直接铺满，两侧不留任何边。
           这是正常路径（MainActivity 的 3D 容器已锁 TV_GRID_ASPECT）。 */
        if (Math.abs(actual - tvAspect) / tvAspect <= ASPECT_TOLERANCE) {
            return intArrayOf(0, 0, vw, vh)
        }

        /* 比例差得远（分屏/自由窗口等意外情形）：退回居中 letterbox，保住不变形。 */
        var w = vw
        var h = (w / tvAspect).toInt()
        if (h > vh) {
            h = vh
            w = (h * tvAspect).toInt()
        }
        return intArrayOf((vw - w) / 2, (vh - h) / 2, maxOf(1, w), maxOf(1, h))
    }

    private fun buildMvp() {
        /* 投影 aspect 取**实际视口比例**，照 Web 版 buildMvp：
         *   const aspect = canvas.width / Math.max(1, canvas.height);
         *
         * 之前写死 tvAspect 常量，而视口是取整过的（1116/993=1.1239 ≠ 1.1241），
         * 投影与视口比例不同源，几何边界就不落在视口边界上 ——
         * 差一点点也会让两侧留出不均匀的边。
         * 现在两者同源：视口铺满时 aspect 就是 Surface 比例，天然贴合。 */
        val vp = computeViewport()
        val aspect = vp[2].toFloat() / maxOf(1, vp[3])

        /* 🔴 2026-12-18 修「左右还有一条缝」（先生实测数据确认）：
         *
         * 实测：画布 1168×1039(1.1242)，视口铺满，电视只占 99.2%，两侧各留 4.7px。
         *
         * 为什么差 0.8%：`2.0722/1.8434` 是拿网格的 **X 宽度 ÷ Y 高度** 当投影比例，
         * 但两者不在同一个 z 平面上 ——
         *   · 最宽处 x=±1.0361 出现在 z=+0.0495（面板接缝那一圈）
         *   · 最高处 y 的 z 与它不同
         * 透视投影的缩放因子是 1/zc，不同 z 的点缩放不同，
         * 所以「X宽/Y高」**不是**能保证横向贴边的 aspect。
         *
         * 反算：要让最宽点落在 NDC ±1.0，需要 aspect = 1.0361/(t·2.4505) = 1.115176，
         * 而现用的是 1.124118 —— 差 0.7955%，正好对应那 4.7px（1168×0.8%≈4.7）。
         *
         * 修法：不动投影（改投影会把画面横向压扁 0.8%），
         * 改为**横向微放大**：把视口宽度按内容实际需要放大，让最宽点贴边。
         * 放大系数取反算值，横向只多 0.8%，肉眼不可辨，
         * 但两侧那条缝会消失。
         */
        val aspectFit = aspect * H_FILL_SCALE
        // fovY = (0.25π) / ORIGINAL_VIEW_ASPECT * VIEW_FOV_SCALE（Web 版 tvRenderer.ts:1494）
        val fovY = (0.25 * PI / originalViewAspect * viewFovScale).toFloat()
        Mat4.persp(proj, fovY, aspectFit, 0.125f, 16.0f)
        // 视点抬 0.0923（网格含面板后中心不在 Y=0），后退 2.5
        Mat4.trans(view, 0f, gridCenterOffsetY, -2.5f)
        Mat4.mul(mvp, proj, view)
    }

    fun draw(rgbTexture: Int) {
        if (!ready) return
        passSharpen(rgbTexture)
        passStretch()
        passScreen()
        passDownsample()
        passTv()
        passPanel()
        passCombine()
    }

    /** passSharpen：256x240 → 1024x240。 */
    private fun passSharpen(rgbTexture: Int) {
        val p = sharpenProg ?: return
        sharpenFbo!!.bind()
        p.use()
        GLES20.glUniform1i(p.uniform("u_rgbTex"), 0)
        GLES20.glUniform1f(p.uniform("u_convergence"), convergenceV)
        GLES20.glUniform3fv(p.uniform("u_sharpenKernel[0]"), 5, sharpenKernel, 0)
        GLES20.glActiveTexture(GLES20.GL_TEXTURE0)
        GLES20.glBindTexture(GLES20.GL_TEXTURE_2D, rgbTexture)
        bindQuad(p)
        GLES20.glDrawArrays(GLES20.GL_TRIANGLE_STRIP, 0, 4)
    }

    /** passStretch：1024x240 → 1024x960。扫描线在这里生成。 */
    private fun passStretch() {
        val p = stretchProg ?: return
        stretchFbo!!.bind()
        p.use()
        GLES20.glUniform1i(p.uniform("u_sharpenTex"), 0)
        GLES20.glUniform1f(p.uniform("u_scanlines"), scanlinesV)
        GLES20.glUniform2f(p.uniform("u_smoothenOffs"), 0f, smoothenY)
        // 纵向偏移为 0 时两行采样同点，直接走直通分支，避开 lowp 精度损失
        GLES20.glUniform1f(p.uniform("u_doSmoothen"), if (smoothenY != 0f) 1f else 0f)
        GLES20.glActiveTexture(GLES20.GL_TEXTURE0)
        GLES20.glBindTexture(GLES20.GL_TEXTURE_2D, sharpenFbo!!.tex)
        bindQuad(p)
        GLES20.glDrawArrays(GLES20.GL_TRIANGLE_STRIP, 0, 4)
    }

    /** passScreen：stretchFbo 贴到 3D 屏幕网格 → tvFbo。 */
    private fun passScreen() {
        val p = screenProg ?: return
        val mesh = screenMesh ?: return
        tvFbo!!.bind()
        GLES20.glClearColor(0f, 0f, 0f, 0f)
        GLES20.glClear(GLES20.GL_COLOR_BUFFER_BIT)
        p.use()
        GLES20.glUniformMatrix4fv(p.uniform("u_mvp"), 1, false, mvp, 0)
        // 屏幕配色：0=彩色 1=绿色磷光 2=灰白（displayEffects.ts:27）
        GLES20.glUniform1f(p.uniform("u_colorMode"), screenColorMode)
        /* CRT 关机动画：四个参数按当前时刻算（照搬 Web 版 tvRenderer.ts:1982-1993）。
         *
         * 🔴 注意默认值：正常显示时是 [phase=0, collapse=1, width=1, glow=0]，
         * **collapse 和 width 必须是 1，不是 0**。
         * 之前的代码四个全写 0，即使开启动画也会把画面压成一个点看不见。
         * 依据 Web 版 computeCrtParams 第 1769 行：`if (crtOffStart === null)
         * return [0, 1, 1, 0];` —— 没在播动画时返回的就是 1/1。 */
        val crt = computeCrtParams(SystemClock.uptimeMillis())
        GLES20.glUniform1f(p.uniform("u_crtPhase"), crt[0])
        GLES20.glUniform1f(p.uniform("u_crtCollapse"), crt[1])
        GLES20.glUniform1f(p.uniform("u_crtWidth"), crt[2])
        GLES20.glUniform1f(p.uniform("u_crtGlow"), crt[3])

        GLES20.glActiveTexture(GLES20.GL_TEXTURE0)
        GLES20.glBindTexture(GLES20.GL_TEXTURE_2D, stretchFbo!!.tex)
        /* 这一步决定扫描线存亡：stretchFbo 里带着 1024x960 的扫描线周期，
           屏幕网格采样它若用 LINEAR，相邻行会被平均掉，扫描线和像素硬边
           一起糊成灰雾；NEAREST 则原样取点。stretchFbo 平时是渲染目标
           （LINEAR），只有这里当采样源，所以每帧重设一次。 */
        GLES20.glTexParameteri(GLES20.GL_TEXTURE_2D, GLES20.GL_TEXTURE_MIN_FILTER, GLES20.GL_NEAREST)
        GLES20.glTexParameteri(GLES20.GL_TEXTURE_2D, GLES20.GL_TEXTURE_MAG_FILTER, GLES20.GL_NEAREST)

        GLES20.glActiveTexture(GLES20.GL_TEXTURE1)
        GLES20.glBindTexture(GLES20.GL_TEXTURE_2D, noiseTex)

        mesh.bind(p, isRim = false)
        mesh.draw()
    }

    /** passDownsample：tvFbo → 6 级。偶数级水平、奇数级垂直。 */
    private fun passDownsample() {
        val p = dsProg ?: return
        p.use()
        val offsets = FloatArray(16)
        for (i in 0 until 6) {
            val dst = dsFbos[i] ?: continue
            dst.bind()
            val horizontal = (i and 1) == 0
            val srcW = if (i == 0) screenW else dsFbos[i - 1]!!.width
            val srcH = if (i == 0) screenH else dsFbos[i - 1]!!.height
            for (k in 0 until 8) {
                offsets[k * 2] = if (horizontal) dsOffs[k] / srcW else 0f
                offsets[k * 2 + 1] = if (horizontal) 0f else dsOffs[k] / srcH
            }
            GLES20.glUniform2fv(p.uniform("u_offsets[0]"), 8, offsets, 0)
            GLES20.glUniform1fv(p.uniform("u_weights[0]"), 8, dsWeights, 0)

            GLES20.glActiveTexture(GLES20.GL_TEXTURE2)
            GLES20.glBindTexture(GLES20.GL_TEXTURE_2D, if (i == 0) tvFbo!!.tex else dsFbos[i - 1]!!.tex)

            bindQuad(p)
            GLES20.glDrawArrays(GLES20.GL_TRIANGLE_STRIP, 0, 4)
        }
    }

    /** passTV：外壳网格叠到 tvFbo 上。 */
    private fun passTv() {
        val p = tvProg ?: return
        val mesh = rimMesh ?: return
        tvFbo!!.bind()
        p.use()
        GLES20.glUniformMatrix4fv(p.uniform("u_mvp"), 1, false, mvp, 0)

        GLES20.glActiveTexture(GLES20.GL_TEXTURE1)
        GLES20.glBindTexture(GLES20.GL_TEXTURE_2D, noiseTex)
        GLES20.glActiveTexture(GLES20.GL_TEXTURE2)
        GLES20.glBindTexture(GLES20.GL_TEXTURE_2D, dsFbos[0]!!.tex)
        GLES20.glActiveTexture(GLES20.GL_TEXTURE3)
        GLES20.glBindTexture(GLES20.GL_TEXTURE_2D, dsFbos[2]!!.tex)
        GLES20.glActiveTexture(GLES20.GL_TEXTURE4)
        GLES20.glBindTexture(GLES20.GL_TEXTURE_2D, dsFbos[4]!!.tex)

        mesh.bind(p, isRim = true)
        mesh.draw()
    }

    /**
     * passPanel（新增）：底部控制面板叠到 tv_fb 上。
     *
     * 必须在 passTV 之后、passCombine 之前：它和外壳是同一张 tv_fb 的不同部分，
     * 先画外壳再画面板，面板的 z 更靠前自然盖住外壳下沿的接缝。
     */
    private fun passPanel() {
        if (!panelVisible) return
        val p = panelProg ?: return
        val mesh = panelMeshGpu ?: return
        val data = panelMeshData ?: return

        tvFbo!!.bind()
        p.use()
        GLES20.glUniformMatrix4fv(p.uniform("u_mvp"), 1, false, mvp, 0)

        /* 用机身同一套光照方向（LIGHT_DIR = [0, 0.866, 0.5]），
           取值 (0.25,0.86,0.44) 横向会多 0.25 —— 面板和机身的高光位置
           对不上，融不到一起。 */
        GLES20.glUniform3f(p.uniform("u_lightDir"), 0f, 0.866025f, 0.5f)
        GLES20.glUniform3f(p.uniform("u_viewPos"), 0f, 0f, 2.5f)
        GLES20.glUniform1f(p.uniform("u_ledOn"), if (panelLedOn) 1f else 0f)
        GLES20.glUniform3f(p.uniform("u_ledColor"), 0.231f, 0.941f, 0.541f)

        /* 面板真实上下边界，着色器用它算纵向衰减和屏幕反光范围。
           硬编码在 GLSL 里改一次几何就要跟着改一次，容易忘。 */
        GLES20.glUniform1f(p.uniform("u_panelTop"), data.topY)
        GLES20.glUniform1f(p.uniform("u_panelBottom"), data.bottomY)

        /* 材质参数与 tvProg 完全同一套（es2.cpp:631 的 initShading 调用：
           intensity=4.0, diff=0.0038, fill=0.0035, spec=0.039, m=49, fr0=0.03, frexp=4）。
           按同一个公式换算成 u_material/u_fresnel，两块料的光照曲线才一致。 */
        GLES20.glUniform4f(
            p.uniform("u_material"),
            (4.0f * 0.0038f) / Math.PI.toFloat(),
            (4.0f * 0.039f * (49.0f + 8.0f)) / (8.0f * Math.PI.toFloat()),
            49.0f,
            (4.0f * 0.0035f) / Math.PI.toFloat(),
        )
        GLES20.glUniform3f(p.uniform("u_fresnel"), 0.03f, 1f - 0.03f, 4f)

        /* 控件参数：几何只有平板，形状与按下状态全部走参数 */
        val n = 6
        val rect = FloatArray(n * 4)
        val style = FloatArray(n * 4)
        var k = 0
        for (c in data.controls) {
            if (k >= n) break
            rect[k * 4] = c.center[0]
            rect[k * 4 + 1] = c.center[1]
            rect[k * 4 + 2] = c.half[0]
            rect[k * 4 + 3] = c.half[1]
            style[k * 4] = c.corner
            style[k * 4 + 1] = c.bevel
            /* 0=矩形按键 1=旋钮圆柱 2=指示灯圆孔 3=带图标的矩形键 */
            style[k * 4 + 2] = when {
                c.id == "led" -> 2f
                c.circle -> 1f
                c.id == "power" -> 3f
                else -> 0f
            }
            val latched = if (c.id == "power" && panelPowerLatched) 1f else 0f
            style[k * 4 + 3] = latched
            k++
        }
        GLES20.glUniform4fv(p.uniform("u_ctlRect"), n, rect, 0)
        GLES20.glUniform4fv(p.uniform("u_ctlStyle"), n, style, 0)
        GLES20.glUniform1i(p.uniform("u_ctlCount"), k)
        GLES20.glUniform1f(p.uniform("u_knobAngle"), panelKnobAngle)

        mesh.bind(p)
        mesh.draw()
    }

    /**
     * 设置音量旋钮角度（照 Web 版 setKnobAngle，tvRenderer.ts:2238）。
     *
     * 刻度方向：音量 0 → 8 点、50 → 12 点、100 → 4 点。
     * 着色器里 kdir = (sin θ, -cos θ)；+π 上下颠倒、取反左右镜像。
     *
     * 之前我按「-135°..+135°」线性映射写的，是照接口注释猜的，
     * 与真实实现不符 —— 真实公式绕了 240°→120° 再补 +π，直接照抄才对得上刻度。
     */
    fun setVolume(volume01: Float) {
        val v = volume01.coerceIn(0f, 1f)
        val a0 = (240.0 / 180.0) * Math.PI
        val a1 = (120.0 / 180.0) * Math.PI + Math.PI * 2.0
        panelKnobAngle = (-(a0 + (a1 - a0) * v) + Math.PI).toFloat()
    }

    /**
     * 面板控件拾取（照 Web 版 hitTestPanel，tvRenderer.ts:2155）。
     *
     * @param nx 画布内归一化横坐标 0..1（左上原点）
     * @param ny 画布内归一化纵坐标 0..1（左上原点）
     * @return 命中的控件 id 与控件内局部参数 u，未命中返回 null
     */
    fun hitTestPanel(nx: Float, ny: Float): PanelHit? {
        if (!panelVisible) return null
        val mesh = panelMeshGpu ?: return null

        /* 这里必须用**画布实际比例**，不是 tvAspect。
           Web 版 getScreenRect/hitTestPanel 都用 canvas.width/canvas.height，
           因为鼠标坐标是在整个画布上归一化的；而投影本身也是按这个比例算的
           （见 buildMvp 注释），两者同源才不错位。 */
        val vp = computeViewport()
        val aspect = vp[2].toFloat() / maxOf(1, vp[3])
        val t = Math.tan(
            ((0.25 * PI) / originalViewAspect * viewFovScale) / 2.0,
        ).toFloat()
        val vz = 2.5f

        /* 归一化坐标是「左上原点、y 向下」，NDC 是「中心原点、y 向上」，换算时翻 y。 */
        val ndcX = nx * 2f - 1f
        val ndcY = 1f - ny * 2f

        for (c in mesh.controls) {
            if (c.id == "led") continue   // 指示灯不可点
            val cx = c.center[0]
            val cy = c.center[1]
            val cz = c.center[2]
            val zc = -(cz - vz)
            /* 控件中心投影到 NDC */
            val px = cx / (t * aspect * zc)
            /* Y 要加上视图平移量，跟 buildMvp 一致，否则面板拾取会整体偏移 */
            val py = (cy + gridCenterOffsetY) / (t * zc)
            /* 半尺寸换算到 NDC：同一 z 平面上，1 单位 = 1/(t*aspect*zc) */
            val hx = c.half[0] / (t * aspect * zc)
            val hy = c.half[1] / (t * zc)
            if (Math.abs(ndcX - px) <= hx && Math.abs(ndcY - py) <= hy) {
                /* 命中：把点击位置换算成控件内的局部参数 0~1（旋钮用 u 算角度） */
                val u = (ndcX - (px - hx)) / (2f * hx)
                return PanelHit(c.id, u)
            }
        }
        return null
    }

    /** 面板命中结果。u 是控件内的横向参数 0~1（旋钮左右半边用来加减音量）。 */
    data class PanelHit(val id: String, val u: Float)

    /** passCombine：tvFbo + 辉光 → 屏幕。 */
    private fun passCombine() {
        val p = combineProg ?: return
        GLES20.glBindFramebuffer(GLES20.GL_FRAMEBUFFER, 0)
        /* 🔴 视口按 TV_ASPECT 居中 letterbox，不再铺满整个 Surface。
         *
         * 之前是 glViewport(0,0,canvasW,canvasH)：Surface 的实际尺寸比例
         * （1168×993=1.176）与网格比例（1.1241）不一致，网格投影到
         * 铺满的画面上就会被横向拉伸，纵向也多出/缺一截 ——
         * 表现就是「画面溢出、外壳下方画不完整」。
         *
         * 现在只在实际比例正确的中间区域绘制，两侧/上下留黑边。
         * 与 Web 版 fitViewport 先按宽撑满、超了再按高撑满的算法一致。 */
        /* 🔴 先把整个 Surface 清成不透明黑，再在中间区域画电视。
         *
         * letterbox 那两条边（左右或上下）不会被子网格覆盖，
         * 若不先清，就会显示上一帧残留的像素 —— 看着像画面"拖尾"。
         * 清成全黑与 CRT 熄灭后的底色一致，视觉上就是正常的黑边。
         *
         * 注意必须在设置 viewport **之前**用全屏 viewport 清，
         * 否则 scissor/clear 只会作用在中间那一小块。 */
        GLES20.glViewport(0, 0, canvasW, canvasH)
        /* 清屏色用**容器背景色 0xFF12171D**（MachineSkin.ScreenBezel），
         * 不是纯黑。原因：一旦 viewport 没铺满（分屏等意外比例），
         * 两侧会露出这块清屏色 —— 若它和容器背景不同色，
         * 就会看到一条明显异色的竖条夹在电视旁边，像是没贴合。
         * 用同一个颜色，留边也等于隐形。 */
        GLES20.glClearColor(0x12 / 255f, 0x17 / 255f, 0x1D / 255f, 1f)
        GLES20.glClear(GLES20.GL_COLOR_BUFFER_BIT)

        val vp = computeViewport()
        GLES20.glViewport(vp[0], vp[1], vp[2], vp[3])
        p.use()

        GLES20.glActiveTexture(GLES20.GL_TEXTURE0)
        GLES20.glBindTexture(GLES20.GL_TEXTURE_2D, tvFbo!!.tex)
        // 最终上屏的采样方式：NEAREST 保留像素与扫描线硬边
        GLES20.glTexParameteri(GLES20.GL_TEXTURE_2D, GLES20.GL_TEXTURE_MIN_FILTER, GLES20.GL_NEAREST)
        GLES20.glTexParameteri(GLES20.GL_TEXTURE_2D, GLES20.GL_TEXTURE_MAG_FILTER, GLES20.GL_NEAREST)

        GLES20.glActiveTexture(GLES20.GL_TEXTURE3)
        GLES20.glBindTexture(GLES20.GL_TEXTURE_2D, dsFbos[2]!!.tex)
        GLES20.glActiveTexture(GLES20.GL_TEXTURE5)
        GLES20.glBindTexture(GLES20.GL_TEXTURE_2D, dsFbos[4]!!.tex)
        GLES20.glActiveTexture(GLES20.GL_TEXTURE1)
        GLES20.glBindTexture(GLES20.GL_TEXTURE_2D, noiseTex)

        bindQuad(p)
        GLES20.glDrawArrays(GLES20.GL_TRIANGLE_STRIP, 0, 4)
    }

    /**
     * 材质参数（es2.cpp:575-593）。
     *
     * u_material = (intensity*diff/π, intensity*spec*(m+8)/(8π), m, intensity*fill/π)
     * u_fresnel  = (fr0, 1-fr0, frexp)
     * u_shadowPlane = normalize(cross(xAxis, lightDir)), w = dot(plane, shadowPoint)
     */
    private fun initShading(
        p: GlProgram,
        intensity: Float, diff: Float, fill: Float,
        spec: Float, m: Float, fr0: Float, frexp: Float,
    ) {
        p.use()
        GLES20.glUniform3fv(p.uniform("u_lightDir"), 1, lightDir, 0)
        GLES20.glUniform3fv(p.uniform("u_viewPos"), 1, viewPos, 0)
        GLES20.glUniform4f(
            p.uniform("u_material"),
            intensity * diff / PI.toFloat(),
            intensity * spec * (m + 8.0f) / (8.0f * PI.toFloat()),
            m,
            intensity * fill / PI.toFloat(),
        )
        GLES20.glUniform3f(p.uniform("u_fresnel"), fr0, 1f - fr0, frexp)

        val sx = xAxis[1] * lightDir[2] - xAxis[2] * lightDir[1]
        val sy = xAxis[2] * lightDir[0] - xAxis[0] * lightDir[2]
        val sz = xAxis[0] * lightDir[1] - xAxis[1] * lightDir[0]
        val len = sqrt(sx * sx + sy * sy + sz * sz).takeIf { it != 0f } ?: 1f
        val px = sx / len; val py = sy / len; val pz = sz / len
        val pw = px * shadowPoint[0] + py * shadowPoint[1] + pz * shadowPoint[2]
        GLES20.glUniform4f(p.uniform("u_shadowPlane"), px, py, pz, pw)
    }

    /**
     * 256x256 灰度噪声纹理（Web 版 createNoiseTexture，tvRenderer.ts:1190-1216）。
     * 固定种子，保证每次一致 —— 随机种子会让画面每帧不同。
     */
    private fun createNoiseTexture(): Int {
        val size = 256
        val data = ByteArray(size * size * 4)
        var seed = 0x2f6e2b1
        for (i in 0 until size * size) {
            seed = (seed * 1103515245 + 12345) and 0x7fffffff
            val v = (seed.toFloat() / 0x7fffffff.toFloat() * 256).toInt().coerceIn(0, 255)
            data[i * 4] = v.toByte()
            data[i * 4 + 1] = v.toByte()
            data[i * 4 + 2] = v.toByte()
            data[i * 4 + 3] = 255.toByte()
        }
        val arr = IntArray(1)
        GLES20.glGenTextures(1, arr, 0)
        GLES20.glBindTexture(GLES20.GL_TEXTURE_2D, arr[0])
        val buf = ByteBuffer.allocateDirect(data.size).order(ByteOrder.nativeOrder())
        buf.put(data); buf.position(0)
        GLES20.glTexImage2D(
            GLES20.GL_TEXTURE_2D, 0, GLES20.GL_RGBA, size, size, 0,
            GLES20.GL_RGBA, GLES20.GL_UNSIGNED_BYTE, buf,
        )
        GLES20.glTexParameteri(GLES20.GL_TEXTURE_2D, GLES20.GL_TEXTURE_MIN_FILTER, GLES20.GL_LINEAR)
        GLES20.glTexParameteri(GLES20.GL_TEXTURE_2D, GLES20.GL_TEXTURE_MAG_FILTER, GLES20.GL_LINEAR)
        GLES20.glTexParameteri(GLES20.GL_TEXTURE_2D, GLES20.GL_TEXTURE_WRAP_S, GLES20.GL_REPEAT)
        GLES20.glTexParameteri(GLES20.GL_TEXTURE_2D, GLES20.GL_TEXTURE_WRAP_T, GLES20.GL_REPEAT)
        return arr[0]
    }

    private fun bindQuad(p: GlProgram) {
        val a0 = p.attrib("a_0")
        val a2 = p.attrib("a_2")
        GLES20.glBindBuffer(GLES20.GL_ARRAY_BUFFER, quadPosBuf)
        GLES20.glEnableVertexAttribArray(a0)
        GLES20.glVertexAttribPointer(a0, 2, GLES20.GL_FLOAT, false, 0, 0)
        if (a2 >= 0) {
            GLES20.glBindBuffer(GLES20.GL_ARRAY_BUFFER, quadUvBuf)
            GLES20.glEnableVertexAttribArray(a2)
            GLES20.glVertexAttribPointer(a2, 2, GLES20.GL_FLOAT, false, 0, 0)
        }
    }

    fun release() {
        ready = false
        sharpenFbo?.release(); sharpenFbo = null
        stretchFbo?.release(); stretchFbo = null
        tvFbo?.release(); tvFbo = null
        for (i in 0 until 6) { dsFbos[i]?.release(); dsFbos[i] = null }
        screenMesh?.release(); screenMesh = null
        rimMesh?.release(); rimMesh = null
        panelMeshGpu?.release(); panelMeshGpu = null
        panelMeshData = null
        sharpenProg?.release(); sharpenProg = null
        stretchProg?.release(); stretchProg = null
        screenProg?.release(); screenProg = null
        tvProg?.release(); tvProg = null
        panelProg?.release(); panelProg = null
        dsProg?.release(); dsProg = null
        combineProg?.release(); combineProg = null
        if (noiseTex != 0) {
            GLES20.glDeleteTextures(1, intArrayOf(noiseTex), 0); noiseTex = 0
        }
        if (quadPosBuf != 0) {
            GLES20.glDeleteBuffers(2, intArrayOf(quadPosBuf, quadUvBuf), 0)
            quadPosBuf = 0; quadUvBuf = 0
        }
    }

    private fun FloatArray.toFb(): FloatBuffer =
        ByteBuffer.allocateDirect(size * 4).order(ByteOrder.nativeOrder())
            .asFloatBuffer().apply { put(this@toFb); position(0) }

    private companion object {
        const val TAG = "TvRenderer"

    }
}
