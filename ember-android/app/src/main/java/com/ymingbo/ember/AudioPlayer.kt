package com.ymingbo.ember

import android.media.AudioAttributes
import android.media.AudioFormat
import android.media.AudioTrack
import java.util.concurrent.LinkedBlockingQueue
import java.util.concurrent.TimeUnit

/**
 * 模拟器音频输出：单声道 float 采样走 AudioTrack。
 *
 * 采样由模拟线程产出、AudioTrack 消费，两者节奏不同步 —— 模拟线程直接写
 * AudioTrack 会在缓冲满时丢采样（表现为声音颤抖）。这里把写入放到**独立音频线程**：
 * 模拟线程只把采样块入队（非阻塞），音频线程阻塞写入（保证连续），互不拖累。
 *
 * 生命周期（2026-12-18 补，修「息屏后再亮屏没声音」）：
 *   · [pause]  熄屏 / 切后台时调用，只暂停输出，核心与画面状态全部保留
 *   · [resume] 亮屏 / 回前台时调用，能救活就 play()，救不活就重建底层流
 */
class AudioPlayer(private val rate: Int) {

    /**
     * 音频输出流。
     *
     * 🔴 var 而非 val：系统在熄屏、来电、切后台时会把底层流暂停甚至回收，
     * 恢复时若 play() 无效就必须重建一个新的（见 [resume]）。
     * 原来写成 val，一旦底层流死掉就再也救不回来 —— 这正是
     * 「息屏后再亮屏没声音，复位也不行」的根因：复位只重启核心，
     * 不会重建音频通路。
     */
    @Volatile
    private var track: AudioTrack? = buildTrack()

    /** 采样块队列：模拟线程入队，音频线程消费。
     *
     * 🔴 2026-12-18：容量 48 → 12。一块约 961 采样 ≈ 20ms，48 块 ≈ 1 秒 ——
     * 一旦模拟线程跑快于消费，队列就攒出一秒的积压，声音一直落后画面一秒。
     * 12 块 ≈ 250ms，足够吸收抖动，超出就丢最旧块（宁可丢也不能越拖越久）。 */
    private val queue = LinkedBlockingQueue<AudiChunk>(12)

    /** 队列元素：复用块 + 有效长度。 */
    private class AudiChunk(val data: FloatArray, val length: Int)

    /** 写线程是否应当继续跑。 */
    @Volatile
    private var running = true

    /** 欠载时的静音块（约 10ms）。 */
    private val silence = FloatArray((rate / 100).coerceAtLeast(64))

    @Volatile
    private var writer: Thread? = null

    /** 按采样率建一个 AudioTrack；采样率无效时返回 null（静音运行）。 */
    private fun buildTrack(): AudioTrack? {
        if (rate <= 0) return null
        return runCatching {
            val minBuffer = AudioTrack.getMinBufferSize(
                rate, AudioFormat.CHANNEL_OUT_MONO, AudioFormat.ENCODING_PCM_FLOAT,
            )
            AudioTrack.Builder()
                .setAudioAttributes(
                    AudioAttributes.Builder()
                        .setUsage(AudioAttributes.USAGE_GAME)
                        .setContentType(AudioAttributes.CONTENT_TYPE_SONIFICATION)
                        .build(),
                )
                .setAudioFormat(
                    AudioFormat.Builder()
                        .setSampleRate(rate)
                        .setChannelMask(AudioFormat.CHANNEL_OUT_MONO)
                        .setEncoding(AudioFormat.ENCODING_PCM_FLOAT)
                        .build(),
                )
                // 缓冲取 0.15 秒（rate × 4 字节 × 0.15），再取系统最小值兜底。
                // 原来是 0.6 秒，开机后要先攒满才出声，实测起播延迟小半秒以上。
                // 0.15 秒既能吸收模拟线程的节奏抖动（一帧 20ms 级），又不会让起播等太久。
                .setBufferSizeInBytes(maxOf(minBuffer, (rate * 4 * 15 / 100)))
                .setTransferMode(AudioTrack.MODE_STREAM)
                .build()
        }.getOrNull()
    }

    /** 音频写线程主循环。 */
    private fun writeLoop() {
        android.os.Process.setThreadPriority(android.os.Process.THREAD_PRIORITY_URGENT_AUDIO)
        while (running) {
            val chunk = queue.poll(10, TimeUnit.MILLISECONDS)
            val t = track ?: continue
            if (chunk == null) {
                // 欠载（模拟线程帧率低时采样产出慢于消费）：主动写静音，
                // 避免 AudioTrack 重复旧数据或输出噪声 —— 表现为颤抖的元凶。
                runCatching { t.write(silence, 0, silence.size, AudioTrack.WRITE_BLOCKING) }
                continue
            }
            // 阻塞写入：保证采样连续不丢；写不完的下一轮接着写。
            var offset = 0
            while (offset < chunk.length && running) {
                val written = runCatching {
                    t.write(chunk.data, offset, chunk.length - offset, AudioTrack.WRITE_BLOCKING)
                }.getOrDefault(-1)
                if (written <= 0) break
                offset += written
            }
            // 写完归还复用块（池满了就自然丢弃，不影响正确性）。
            returnBlock(chunk.data)
        }
    }

    /** 若无写线程则启动一个。 */
    private fun ensureWriter() {
        val w = writer
        if (w == null || !w.isAlive) {
            running = true
            writer = Thread(::writeLoop, "ember-audio").apply {
                isDaemon = true
                start()
            }
        }
    }

    fun start() {
        track?.play()
        ensureWriter()
    }

    /**
     * 恢复播放（Activity 回到前台 / 屏幕重新点亮时调用）。
     *
     * 步骤：
     *   1. 先直接 play() —— 大多数情况底层流还在，这一步就够
     *   2. playState 仍是非 PLAYING（STOPPED / 初始化失败）→ 说明底层流被系统回收，重建
     *   3. 重建时清空队列：积压的是熄屏前的旧采样，播出来是延迟的老声音
     */
    fun resume() {
        val t = track
        if (t != null) {
            runCatching { t.play() }
            if (t.playState == AudioTrack.PLAYSTATE_PLAYING) {
                ensureWriter()
                return
            }
        }
        rebuild()
    }

    /** 暂停输出（熄屏 / 切后台），核心与画面状态全部保留。 */
    fun pause() {
        runCatching { track?.pause() }
    }

    /** 销毁旧流、重建新的，并重启写线程。 */
    private fun rebuild() {
        running = false
        queue.clear()
        runCatching { writer?.join(300) }
        runCatching { track?.release() }
        track = buildTrack()
        running = true
        track?.play()
        ensureWriter()
    }

    /* 复用池（2026-12-19 性能修复）：原来每次 write 都 samples.copyOf(count)，
     * 50Hz 下每秒分配 50 个 FloatArray（约 4KB 一个 → 200KB/s），
     * 加上模拟线程与音频线程之间还容易撞上 GC 停顿 —— 先生听到的"卡顿"里，
     * 有一部分就是这种持续小对象分配造成的。现在用定长池：
     *   · 取出一个空块 → 填数据 → 入队
     *   · 音频线程写完后归还
     * 池内块数上限略高于队列容量，永不无限增长。 */
    private val pool = ArrayDeque<FloatArray>(16)
    private val poolLock = Any()

    private fun borrowBlock(size: Int): FloatArray {
        synchronized(poolLock) {
            /* 逐个检查，尺寸不符的**放回去**而不是丢掉 —— 原来直接丢弃，
             * 一旦池里混进一个尺寸不同的块，每借一次就少一个，池会被慢慢掏空，
             * 复用就名存实亡、退回每帧分配。 */
            val n = pool.size
            repeat(n) {
                val b = pool.removeFirst()
                if (b.size == size) return b
                pool.addLast(b)
            }
        }
        return FloatArray(size)
    }

    private fun returnBlock(b: FloatArray) {
        synchronized(poolLock) {
            if (pool.size < 16) pool.addLast(b)
        }
    }

    /**
     * 模拟线程调用：把一段采样入队（非阻塞）。队列满时丢弃最旧块，避免堆积。
     *
     * 队列里存的是 (数组, 长度) 对 —— 块本身是池借来的，长度单独带，
     * 这样块可以用定长、不需要为每帧精确尺寸重新分配。
     */
    fun write(samples: FloatArray, count: Int) {
        if (track == null || count <= 0) return
        /* 池块按"本次采样长度"取；长度变化不频繁（采样率固定），
           所以正常情况下整场只分配开头几次。 */
        val block = borrowBlock(count)
        System.arraycopy(samples, 0, block, 0, count)
        val entry = AudiChunk(block, count)
        if (!queue.offer(entry)) {
            val dropped = queue.poll()
            dropped?.let { returnBlock(it.data) }
            queue.offer(entry)
        }
    }

    fun stop() {
        running = false
        queue.clear()
        runCatching { track?.pause() }
        runCatching { track?.flush() }
    }

    fun release() {
        stop()
        runCatching { writer?.join(300) }
        runCatching { track?.release() }
        track = null
    }
}
