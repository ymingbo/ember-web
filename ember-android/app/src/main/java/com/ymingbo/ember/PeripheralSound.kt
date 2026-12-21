package com.ymingbo.ember

import android.content.Context
import android.media.AudioAttributes
import android.media.AudioFormat
import android.media.AudioTrack
import android.os.SystemClock
import org.json.JSONObject
import java.util.concurrent.Executors
import java.util.concurrent.atomic.AtomicInteger

/**
 * 外设机械音效：软驱、打印机、磁带、马达。
 *
 * 素材来源与 Web 版**完全相同** —— `audio/mechanical.wav`（CC0 录音剪辑）
 * 加 `audio/mechanical.json`（每个音效在素材里的起始帧与长度）。
 * 这样两端的听感一致，不需要另找素材。
 *
 * 为什么不用 SoundPool / MediaPlayer：
 *   · 素材是**一段连续录音**，每个音效只是其中一个采样区间（见 json 里的
 *     [起始帧, 帧数]）。SoundPool / MediaPlayer 只能整文件播，切不了区间 ——
 *     除非把 wav 预先切成 16 个文件塞进 raw/，那要多管理 16 个资源。
 *   · AudioTrack 可以直接 `write(short[], offset, length)` 精确播放任意帧区间，
 *     一个文件搞定全部音效。
 *
 * 线程模型与 Web 版一致：
 *   · 每个声道（floppy / printer / tape / motor）同一时刻只响一个音，
 *     新音效先停掉该声道旧的（对应 Web 版 PeripheralSound 的 voices Map + fade）
 *   · 马达是循环音，软驱转动期间一直响
 *   · 所有播放都丢到单线程池，绝不阻塞模拟线程/UI 线程
 *
 * ⚠️ 与模拟器声音**完全隔离**：模拟器音频走 AudioPlayer（核心采样），
 * 这里走独立的 AudioTrack，两路互不干扰 —— 与 Web 版 audio/uiSfx.ts 头注释
 * 里说的「必须走另一条路」同一个道理。
 */
class PeripheralSound(context: Context) {

    /** 音效名 → (起始帧, 帧数)，来自 mechanical.json。 */
    private val clips = HashMap<String, IntArray>()

    /** 整段素材的 16 位单声道采样。 */
    private var samples: ShortArray? = null

    private val sampleRate = 24000
    private val channels = 1

    /** 各声道常驻复用的 track（**存在 ≠ 正在响**，是否在响看 tokens）。 */
    private val voices = HashMap<String, AudioTrack>()

    /**
     * 各声道「当前这一条音」的令牌。
     *
     * 🔴 2026-12-18（第二版）软驱声音停不下来，根因就在这里，记清楚：
     *   上一版用 HashSet<String> 表示活跃，靠 `channel in active` 让循环退出。
     *   但 start() 跑在**单线程 executor** 上，马达循环一旦进去就一直在写；
     *   而 fade() 只是从集合里删名字 + pause 一下 track —— 循环**下一轮又会
     *   把 track 写满并继续播**，而且它永远占着 executor，后面的写入音/寻道音
     *   全部排队出不来。听起来就是「读盘结束了，声音还在响」。
     *
     * 现在每个声道持有一个自增令牌：start() 生成新令牌占位，循环每轮比对
     * 「我的令牌还是不是当前令牌」，不是就立刻退出 —— 谁都不能赖着不停。
     * track 常驻复用不影响这套判断。
     */
    private val tokens = HashMap<String, Long>()
    private var tokenSeq = 0L

    /** 各声道当前这条音的预计结束时刻（毫秒），用于「播完才许新音」的门闩。 */
    private val voiceEnds = HashMap<String, Long>()

    /** 单线程池：串行处理播放请求，避免并发写同一 track。 */
    private val executor = Executors.newSingleThreadExecutor { r ->
        Thread(r, "ember-periph-sfx").apply { isDaemon = true }
    }

    /**
     * 马达循环专用线程。
     *
     * 🔴 2026-12-19 修「软驱只剩电机声、没有磁头读盘声」：
     * 马达音是 loop=true 的**死循环**（靠令牌退出），它一旦跑在单线程 executor 上，
     * 就把 executor 整个占死 —— 而 `drive()` 的决策、寻道音、写入音全都要排这个线程。
     * 结果：马达一转，磁头声永远排不上队，听起来就只剩电机嗡嗡响。
     *
     * Web 版没这个问题：Web Audio 的循环是引擎内部行为，不占 JS 调用栈。
     * 安卓这里给马达单开一条线程，让它跟音效决策彻底分家。
     */
    private val motorExecutor = Executors.newSingleThreadExecutor { r ->
        Thread(r, "ember-periph-motor").apply { isDaemon = true }
    }

    /**
     * 一次性音的收尾定时器。
     *
     * 对应 Web 版的 `source.onended` —— 播完就静音，但**不占用播放线程**。
     * 之前在播放线程里 sleep 等尾巴，会把整个 executor 堵住。
     */
    private val endTimer = java.util.Timer("ember-sfx-end", true)

    /** 节流计数：printer 打印头活动变化检测用。 */
    private var lastPrintActivity = 0
    private var printVariant = 0
    /** 软驱：上次写计数与马达状态，用来判断「新写入」和「刚启动」。 */
    private val driveWrites = HashMap<Int, Long>()
    private val driveMotors = HashMap<Int, Boolean>()
    private var seekIndex = 0
    private var nextSeek = 0L

    @Volatile
    private var muted = false

    init {
        runCatching {
            val json = JSONObject(context.assets.open("mechanical.json").bufferedReader().use { it.readText() })
            for (key in json.keys()) {
                val arr = json.getJSONArray(key)
                clips[key] = intArrayOf(arr.getInt(0), arr.getInt(1))
            }
            samples = readWavPcm(context.assets.open("mechanical.wav").readBytes())
        }.onFailure { }

        executor.execute { loadBank(context) }
    }

    /** 读取 wav 的 data 段并转成 ShortArray（素材是 16 位单声道 24kHz）。 */
    private fun readWavPcm(bytes: ByteArray): ShortArray? {
        if (bytes.size < 44) return null
        // 找 "data" 块（标准 wav 在 36 字节处，但有些编码器会有额外 chunk，稳妥起见搜一下）。
        var pos = 12
        while (pos + 8 <= bytes.size) {
            val id = String(bytes, pos, 4, Charsets.US_ASCII)
            val size = (bytes[pos + 4].toInt() and 0xff) or
                ((bytes[pos + 5].toInt() and 0xff) shl 8) or
                ((bytes[pos + 6].toInt() and 0xff) shl 16) or
                ((bytes[pos + 7].toInt() and 0xff) shl 24)
            if (id == "data") {
                val end = minOf(pos + 8 + size, bytes.size)
                val count = (end - pos - 8) / 2
                val out = ShortArray(count)
                for (i in 0 until count) {
                    val lo = bytes[pos + 8 + i * 2].toInt() and 0xff
                    val hi = bytes[pos + 8 + i * 2 + 1].toInt()
                    out[i] = ((hi shl 8) or lo).toShort()
                }
                return out
            }
            pos += 8 + size + (size and 1)
        }
        return null
    }

    private fun loadBank(context: Context) {
        // samples 在 init 里已经读过；这里只做一次预检日志（不影响功能）。
        if (samples == null || clips.isEmpty()) {
            runCatching { context.assets.open("mechanical.wav").close() }
        }
    }

    /**
     * 建一个用于某声道的 AudioTrack。
     *
     * 🔴 2026-12-18 修「软驱声音仍然不同步」：
     * 之前缓冲写的是 `max(minBuf, sampleRate*2/4)` = 12000 字节 = **250ms**，
     * 而且**每次触发都新建 track 再 play()** —— 新建要过一遍音频服务握手 + 填满缓冲，
     * 才真正出声。触发点是对的（已经在帧循环里按帧采样），但声音实际要晚两三百毫秒
     * 才出来，听感就是「跟动作对不上」。
     *
     * 现在：
     *   · 缓冲压到最小（minBuf），少囤积一秒的四分之一
     *   · 加 PERFORMANCE_MODE_LOW_LATENCY，让系统给低延迟通路（约 10~20ms）
     *   · track 改成**常驻复用**（见 acquireTrack），不再每条音重建
     */
    private fun createTrack(): AudioTrack? = runCatching {
        val minBuf = AudioTrack.getMinBufferSize(
            sampleRate, AudioFormat.CHANNEL_OUT_MONO, AudioFormat.ENCODING_PCM_16BIT,
        )
        val safeMinBuf = if (minBuf > 0) minBuf else sampleRate / 10 * 2   // 240ms 兜底
        AudioTrack.Builder()
            .setAudioAttributes(
                AudioAttributes.Builder()
                    .setUsage(AudioAttributes.USAGE_GAME)
                    .setContentType(AudioAttributes.CONTENT_TYPE_SONIFICATION)
                    .build(),
            )
            .setAudioFormat(
                AudioFormat.Builder()
                    .setSampleRate(sampleRate)
                    .setEncoding(AudioFormat.ENCODING_PCM_16BIT)
                    .setChannelMask(AudioFormat.CHANNEL_OUT_MONO)
                    .build(),
            )
            .setBufferSizeInBytes(safeMinBuf)
            .setTransferMode(AudioTrack.MODE_STREAM)
            .setPerformanceMode(if (android.os.Build.VERSION.SDK_INT >= 26)
                AudioTrack.PERFORMANCE_MODE_LOW_LATENCY else AudioTrack.PERFORMANCE_MODE_NONE)
            .build()
    }.getOrNull()

    /**
     * 取一个可用的常驻 track。
     *
     * 声道已有就复用（先 flush 掉残留数据，避免旧音尾巴叠在新音前面）；
     * 没有或已失效才新建。**复用的意义就是省掉「新建 → 握手 → 起播」的延迟。**
     */
    private fun acquireTrack(channel: String): AudioTrack? {
        voices[channel]?.let { old ->
            if (runCatching { old.state == AudioTrack.STATE_INITIALIZED }.getOrDefault(false)) {
                runCatching { old.pause() }
                runCatching { old.flush() }
                runCatching { old.play() }
                return old
            }
            runCatching { old.release() }
            voices.remove(channel)
        }
        val track = createTrack() ?: return null
        voices[channel] = track
        runCatching { track.play() }
        return track
    }

    /** 某声道当前是否在响（有令牌即在响）。 */
    private fun channelToken(channel: String): Long? = synchronized(tokens) { tokens[channel] }

    /**
     * 立刻停掉某声道。
     *
     * 🔴 关键：这个函数**必须在调用线程直接执行**，不能丢进 executor 队列。
     * executor 是单线程，马达循环正占着它的时候，排队进来的 fade 永远轮不到，
     * 循环又等着 fade 作废令牌才退出 —— 自锁，声音就停不下来。
     * 现在先作废令牌（纯内存操作，立刻生效），再直接 pause+flush。
     */
    private fun fade(channel: String) {
        // 作废令牌：纯内存操作，立刻让该声道的循环退出（绝不阻塞调用线程）。
        tokens.remove(channel)
        // 真正停声交给 executor —— 不能在这里直接 pause/flush：
        // drive() 是模拟线程每帧调用的，任何阻塞都会直接拖慢帧循环。
        // 即使马达循环正占着 executor，它也会在 50ms 内因令牌失效自己退出，
        // 这条任务随即被处理，不会自锁。
        executor.execute { stopTrack(voices[channel]) }
    }

    /** 真正停声：pause + flush。任何线程都可调用，失败忽略。 */
    private fun stopTrack(track: AudioTrack?) {
        val t = track ?: return
        runCatching { t.stop() }
        runCatching { t.pause() }
        runCatching { t.flush() }
    }

    /**
     * 在指定声道播放一个音效片段。
     *
     * @param loop 是否循环（马达用）。循环时把片段当整个循环体反复写。
     */
    /** 投递式起播（供外部/非 executor 线程调用）。 */
    private fun start(channel: String, clipKey: String, loop: Boolean = false) {
        executor.execute { startInline(channel, clipKey, loop) }
    }

    /**
     * 起播：**必须在 executor 线程调用**。
     *
     * 与之对应的 Web 版是 `peripheralSound.ts:start()`，同步完成
     * 「fade 同声道 → 建 voice → 记录 end → 开始播放」这几步。
     */
    private fun startInline(channel: String, clipKey: String, loop: Boolean = false) {
        val pcm = samples ?: return
        val range = clips[clipKey] ?: return
        val startFrame = range[0]
        val count = range[1]
        if (startFrame < 0 || count <= 0 || startFrame + count > pcm.size) return

        run {
            // 已在 executor 内部，直接停声：此时前一条循环已因令牌失效退出。
            tokens.remove(channel)
            stopTrack(voices[channel])
            if (muted) return
            // 复用常驻 track（已 pause+flush 干净），立刻 play 起播，不再每次新建。
            val track = acquireTrack(channel) ?: return
            val myToken = synchronized(tokens) { ++tokenSeq }
            tokens[channel] = myToken
            // 🔴 到这一步才真正出声（track 已就绪并 play），此刻才开始计结束时刻。
            // 之前是在 drive() 里「调用 start 的那一刻」就记 voiceEnds，
            // 但 start 只是投递到 executor 队列 —— 排出队、拿 track、play 都是之后的事。
            // 队列一有积压，记的 end 就比真实出声早，门闩提前放行，
            // 新音叠在旧音上，听感就是「读盘声跟动作对不上」。
            if (!loop) {
                voiceEnds[channel] = System.currentTimeMillis() + count.toLong() * 1000L / sampleRate
            }
            if (loop) {
                // 循环音（目前只有马达）：**必须换到马达专用线程**，不能占着音效线程。
                // 这里把整段循环体搬到 motorExecutor，音效线程立刻返回继续处理寻道/写入音。
                val loopPcm = pcm
                val loopTrack = track
                val loopToken = myToken
                motorExecutor.execute {
                    runLoopBlocking(channel, loopPcm, startFrame, count, loopTrack, loopToken)
                }
                return
            }

            // 🔴 2026-12-19 补回：一次性音（寻道 / 写入 / 插盘 / 弹盘…）的播放体。
            // 上一版重构 loop 分支时把这段删空了 —— loop=false 时只记了 voiceEnds
            // 时间戳就返回，压根没往 track 写采样。结果：门闩照样挡住后续触发，
            // 但**一个采样都没发出去**，听起来就是「只有马达声、没有磁头声」。
            runCatching {
                var offset = startFrame
                val end = startFrame + count
                while (offset < end && channelToken(channel) == myToken) {
                    val n = track.write(pcm, offset, end - offset, AudioTrack.WRITE_BLOCKING)
                    if (n <= 0) break
                    offset += n
                }
            }
            // 写完立刻返回，不在这里 sleep 等播完（会堵住整条音效线程）。
            // 尾巴交给定时器收：到点若还是我这条音，就静音。
            val tailMs = (count.toLong() * 1000L / sampleRate) + 40
            endTimer.schedule(object : java.util.TimerTask() {
                override fun run() {
                    executor.execute {
                        if (channelToken(channel) == myToken) {
                            tokens.remove(channel)
                            stopTrack(track)
                        }
                    }
                }
            }, tailMs)
        }
    }

    /**
     * 循环音播放体（马达）。**只在 motorExecutor 线程执行**。
     *
     * 分小块写（~50ms），每块之间检查令牌：被 fade() 或新音顶替就立刻退出。
     * 不能一次 WRITE_BLOCKING 整段 —— 那样会一直阻塞到缓冲消费完，
     * 中间回不到检查点，表现就是「马达声停不下来」。
     */
    private fun runLoopBlocking(
        channel: String,
        pcm: ShortArray,
        startFrame: Int,
        count: Int,
        track: AudioTrack,
        myToken: Long,
    ) {
        val chunk = (sampleRate / 20).coerceAtLeast(256)   // 50ms
        while (channelToken(channel) == myToken) {
            var pos = 0
            var alive = true
            while (pos < count && alive) {
                if (channelToken(channel) != myToken) { alive = false; break }
                val n = minOf(chunk, count - pos)
                val rc = runCatching {
                    track.write(pcm, startFrame + pos, n, AudioTrack.WRITE_BLOCKING)
                }.getOrDefault(-1)
                if (rc < 0) { alive = false; break }
                pos += rc
            }
            if (!alive) break
        }
        // 退出循环（令牌变了或写完）：停声但保留 track 复用。
        stopTrack(track)
    }

    // ---------------------------------------------------------------- 对外接口

    /** 软驱：插盘 / 弹盘 / 写入 / 马达转动。 */
    fun drive(index: Int, motor: Boolean, writes: Long) {
        // 🔴 2026-12-19 重写（先生第三次反馈不同步，这次严格照 Web 版结构）：
        //
        // Web 版 peripheralSound.ts 的 start() 是**同步**的 —— drive() 里的
        // 判断、fade()、voices.set()、source.start() 全在同一个调用栈里完成，
        // 所以 `voices.get('floppy').end` 记的就是真实出声时刻，门闩判断和出声
        // 之间**没有任何时间缝隙**。
        //
        // 安卓原来是：drive() 在模拟线程判断 → start() 把任务投进单线程 executor
        // → 真正出声要等排队。判断用的是一个时刻，出声是另一个时刻，中间排队
        // 越久偏得越多 —— 这就是「怎么改都不同步」的总根源。
        //
        // 现在把**整个 drive() 的决策都搬进 executor**：马达判断、门闩判断、
        // 选片段、记录结束时刻、出声，全部在同一线程串行，结构与 Web 版一致。
        // 模拟线程只负责把「这一帧读到的马达/写入状态」投递进来，不做任何决策。
        /* 🔴 2026-12-19 性能修复（先生报「运行吃力」，要求「重复的、浪费的」都清掉）。
         *
         * 原来**每一帧**都无条件 executor.execute{...}：50Hz × 2 台驱动器 = 每秒 100 个
         * 任务投进单线程 executor，每个任务都是一个新 lambda 对象，还要经历一次
         * 线程交接。而绝大多数帧里马达状态和写入计数根本没变。
         *
         * 现在按两级节流：
         *   ① 状态（马达/写入计数）一变 → 立刻投递。这是必须实时响应的路径。
         *   ② 状态没变但马达在转 → 每 10 帧投一次（约 200ms）。
         *      driveInternal 里 seek 音的最小间隔本身就是 1150ms，
         *      200ms 的检查粒度绰绰有余，绝不会漏掉该响的 seek。
         *   ③ 状态没变且马达停 → 直接返回，一次任务都不投。
         *
         * 为什么节流不能更激进：门闩（voiceEnds["floppy"] > now 时跳过）依赖
         * 周期性被触达才能重新排上 seek，间隔太长会让马达声之后迟迟没有读盘声。
         */
        val changed = lastMotorSent[index] != motor || lastWritesSent[index] != writes
        if (changed) {
            lastMotorSent[index] = motor
            lastWritesSent[index] = writes
            driveTick[index] = 0
        } else if (motor) {
            /* 马达在转：每 10 帧（约 200ms）放行一次，让门闩逻辑有机会重排 seek。 */
            val t = (driveTick[index] ?: 0) + 1
            if (t < 10) {
                driveTick[index] = t
                return
            }
            driveTick[index] = 0
        } else {
            /* 马达停且状态没变：一次任务都不投。 */
            return
        }
        val snapshotMotor = motor
        val snapshotWrites = writes
        executor.execute { driveInternal(index, snapshotMotor, snapshotWrites) }
    }

    /* 模拟线程侧记录的「上次投递状态」，只用于上面那个变化判断。
     * 只在模拟线程读写，无需同步；用 HashMap 直接改值，不产生临时对象。 */
    private val lastMotorSent = HashMap<Int, Boolean>()
    private val lastWritesSent = HashMap<Int, Long>()
    private val driveTick = HashMap<Int, Int>()

    /** drive 的真正实现。**只在 executor 线程执行**，所有状态读写都无并发问题。 */
    private fun driveInternal(index: Int, motor: Boolean, writes: Long) {
        // ---- 与 Web 版 drive() 逐行对应 ----
        val previous = driveWrites[index]
        val writing = previous != null && writes != previous   // Web: writes !== (this.writes[i] ?? 0)
        val starting = motor && driveMotors[index] != true      // Web: motor && !this.motors[i]
        driveWrites[index] = writes
        driveMotors[index] = motor

        val now = System.currentTimeMillis()                     // Web: this.ctx.currentTime

        // Web: if (!this.motors.some(Boolean)) this.fade('motor');
        //      else if (!this.voices.has('motor')) this.start('motor','motor',true);
        if (driveMotors.values.none { it }) {
            fade("motor")
        } else if (channelToken("motor") == null) {
            startInline("motor", "motor", loop = true)
        }

        // Web: if ((this.voices.get('floppy')?.end ?? 0) > now) return;
        // 门闩：上一条磁盘音还没播完就整帧跳过（不叠新音、也不推进 nextSeek）。
        val playingUntil = voiceEnds["floppy"] ?: 0L
        if (playingUntil > now) return

        // Web: if (writing) this.play('write');
        //      else if (starting || (motor && now >= this.nextSeek)) { seek; nextSeek = now + 1.15 + rand*.7 }
        if (writing) {
            startInline("floppy", "write")
        } else if (starting || (motor && now >= nextSeek)) {
            val key = if (seekIndex++ % 2 == 1) "seek2" else "seek"
            startInline("floppy", key)
            nextSeek = now + 1150 + (Math.random() * 700).toLong()
        }
    }

    /** 软驱插盘/弹盘 —— 由 UI 动作直接触发。 */
    fun insert() = start("floppy", "insert")
    fun eject() {
        fade("motor")
        start("floppy", "eject")
    }

    @Volatile private var printerGeneration = 0L
    @Volatile private var printerSuppressUntil = 0L

    /** 换机后以新打印机的计数为基线，并停止上一台机型的打印声。 */
    fun resetPrinter(activity: Int) {
        lastPrintActivity = activity
        printerGeneration++
        printerSuppressUntil = SystemClock.uptimeMillis() + 1000L
        executor.execute {
            tokens.remove("printer")
            voiceEnds.remove("printer")
            stopTrack(voices["printer"])
        }
    }

    /**
     * 打印头活动声。每帧调用一次，必须保留每一次活动变化的顺序。
     * 旧版 printerSoundPending + 100ms 超时会直接丢掉帧循环中的打印事件，
     * 导致声音明显落后或与打印头动作错位。队列本身已经是单线程，交给
     * voiceEnds 在真正播放线程里做节流即可。
     */
    fun printer(activity: Int, model: Int) {
        val changes = activity xor lastPrintActivity
        lastPrintActivity = activity
        if (model == 0 || changes == 0) return
        val nowUptime = SystemClock.uptimeMillis()
        if (nowUptime < printerSuppressUntil) return
        /* 对齐 Web PeripheralSound.printer：当前片段还没接近结束时，
           直接跳过新的 activity，不排队、不叠音。 */
        val now = System.currentTimeMillis()
        if ((voiceEnds["printer"] ?: 0L) > now + 25L) return
        val generation = printerGeneration
        executor.execute {
            if (generation != printerGeneration) return@execute
            /* 当前片段由 startInline 记录 voiceEnds，下一段只在接近结束时
               才允许启动，和 Web Audio 的 voice.end 判断一致。 */
            val clip = if (changes and 0xffff == 0) {
                "feed"
            } else {
                val alternate = printVariant++ % 2 == 1
                when (model) {
                    2 -> if (alternate) "pin24b" else "pin24"
                    else -> if (alternate) "pin9b" else "pin9"
                }
            }
            startInline("printer", clip)
        }
    }

    /** 退纸声，对齐 Web 版 mechanical.play('paper')。 */
    fun paper() {
        start("printer", "paper")
    }

    /** 磁带：播放 / 录音 / 停止 / 倒带。 */
    fun tape(effect: String) = start("tape", effect)

    /** 静音开关（跟整体音频策略走）。 */
    fun setMuted(value: Boolean) {
        muted = value
        if (value) {
            // 静音：全部停声并真正释放常驻 track（避免泄漏；下次出声时重建）。
            for (ch in voices.keys.toList()) fade(ch)
            for (track in voices.values) runCatching { track.release() }
            voices.clear()
            tokens.clear()
        }
    }

    fun release() {
        for (ch in voices.keys.toList()) fade(ch)
        for (track in voices.values) runCatching { track.release() }
        voices.clear()
        tokens.clear()
        endTimer.cancel()
        motorExecutor.shutdownNow()
        executor.shutdownNow()
    }

    companion object {
        /** 全局单例（外设音效与机型无关，全局共享一个即可）。 */
        @Volatile
        private var instance: PeripheralSound? = null

        fun get(context: Context): PeripheralSound =
            instance ?: synchronized(this) {
                instance ?: PeripheralSound(context.applicationContext).also { instance = it }
            }
    }
}
