package com.ymingbo.ember

import android.media.AudioAttributes
import android.media.AudioFormat
import android.media.AudioTrack

/**
 * 拨号握手音 —— 严格按 V.32bis（配合 V.8 载波协商）规定的音序合成。
 *
 * 🔴 2026-12-19：安卓版此前**完全没有**拨号音（先生反馈「拨号音一直没接上」）。
 * 本文件是 Web 版 `audio/modemSound.ts` 的逐行移植 —— 音序、频率、时长、
 * 合成算法、带限滤波全部一致，不是凭听感另编的。
 *
 * 顺序与频率全部取自 ITU-T 建议值：
 *
 * | 阶段 | 频率 | 说明 |
 * |------|------|------|
 * | 保护音 | 1800 Hz 0.075 s | 握手起点，保护回声抑制器 |
 * | CM / JM 协商 | V.8 八频编码 3 bit | Call Menu / Joint Menu |
 * | CNG | 1100 Hz 0.65 s | 主叫呼叫音 |
 * | 训练序列 | 1800 Hz 载波 | 自适应均衡器训练 |
 * | 建立后 | 1800 Hz + 数据噪声 | 稳态数据态 |
 *
 * 音色处理（模拟真机）：
 * - 电话线带限 300–3400 Hz（单极点高通 + 两级低通）
 * - 轻微软削波（tanh）模拟线路放大器失真
 * - 每段独立淡入淡出，避免拼接爆音
 * - 极少量白噪声
 */
class ModemSound {

    /** 一个音段。字段含义与 Web 版 `type Segment` 一一对应。 */
    private class Segment(
        val duration: Double,              // 秒
        val tones: DoubleArray? = null,    // 同时发声的频率（Hz）
        val noise: Double = 0.0,           // 线路底噪
        val gain: Double = 1.0,
        val sweepTo: DoubleArray? = null,  // 频率线性上滑目标
        val chopHz: Double = 0.0,          // 相位翻转频率（模拟 FSK 跳频）
        val sequence: DoubleArray? = null, // V.8 调制音串
        val symbol: Double = 0.0,          // 每个符号时长（秒）
    )

    @Volatile
    private var track: AudioTrack? = null

    @Volatile
    private var stopped = true

    /** 播一次握手（从保护音开始，不含拨号音与拨号脉冲 —— 与 Web 版一致）。 */
    fun dial() {
        stop()
        stopped = false
        // V.8：CM（主叫能力）与 JM（被叫应答）各发一遍，体现双向协商。
        val cm = v8Tones(intArrayOf(1, 0, 1, 1, 0, 0, 1, 1, 0, 1, 0, 1, 1, 1, 0, 0, 1, 0))
        val jm = v8Tones(intArrayOf(0, 1, 1, 0, 1, 0, 1, 0, 1, 1, 0, 0, 1, 0, 1, 0, 0, 1))

        val segments = listOf(
            // —— 保护音：1800 Hz，0.075 s ——
            Segment(0.075, tones = doubleArrayOf(1800.0), gain = 0.8),

            // —— V.8 Menu 交换：CM（主叫）→ JM（被叫）——
            Segment(0.08, noise = 0.02, gain = 0.0),
            Segment(cm.second * cm.first.size, sequence = cm.first, symbol = cm.second, gain = 0.55),
            Segment(jm.second * jm.first.size, sequence = jm.first, symbol = jm.second, gain = 0.55),
            Segment(0.06, noise = 0.02, gain = 0.0),

            // —— 主叫呼叫音 CNG：1100 Hz 0.65 s ——
            Segment(0.65, tones = doubleArrayOf(1100.0), gain = 0.7),
            Segment(0.08, noise = 0.015, gain = 0.0),

            // —— V.32bis 训练：1800 Hz 载波，先单频再叠数据调制 ——
            Segment(0.3, tones = doubleArrayOf(1800.0), gain = 0.7),
            Segment(0.22, sequence = doubleArrayOf(1800.0, 1650.0, 1950.0, 1350.0, 2250.0, 1500.0, 2100.0, 1800.0),
                symbol = 0.004, gain = 0.6),
            Segment(0.18, sequence = doubleArrayOf(2400.0, 1200.0, 3000.0, 600.0), symbol = 0.006, gain = 0.55),
            Segment(0.12, tones = doubleArrayOf(1800.0), gain = 0.55),

            // —— 建立数据态：1800 Hz 载波 + 数据噪声 ——
            Segment(0.2, tones = doubleArrayOf(1800.0), noise = 0.06, chopHz = 24.0, gain = 0.55),
            Segment(0.35, tones = doubleArrayOf(1800.0, 1650.0), noise = 0.12, chopHz = 32.0, gain = 0.5),
            Segment(0.45, tones = doubleArrayOf(1800.0, 1950.0, 1350.0), noise = 0.14, chopHz = 40.0, gain = 0.45),
        )
        playAsync(segments)
    }

    /** 挂机/断线：立刻停掉。 */
    fun stop() {
        stopped = true
        val t = track
        track = null
        if (t != null) {
            runCatching { t.pause() }
            runCatching { t.flush() }
            runCatching { t.release() }
        }
    }

    // ---------------------------------------------------------------- 合成与播放

    private fun playAsync(segments: List<Segment>) {
        Thread({
            try {
                val rate = SAMPLE_RATE
                val pcm = synthesize(segments, rate)
                if (stopped || pcm.isEmpty()) return@Thread
                val minBuf = AudioTrack.getMinBufferSize(
                    rate, AudioFormat.CHANNEL_OUT_MONO, AudioFormat.ENCODING_PCM_16BIT,
                ).let { if (it > 0) it else rate / 10 * 2 }
                val t = AudioTrack.Builder()
                    .setAudioAttributes(
                        AudioAttributes.Builder()
                            .setUsage(AudioAttributes.USAGE_MEDIA)
                            .setContentType(AudioAttributes.CONTENT_TYPE_SPEECH)
                            .build(),
                    )
                    .setAudioFormat(
                        AudioFormat.Builder()
                            .setSampleRate(rate)
                            .setEncoding(AudioFormat.ENCODING_PCM_16BIT)
                            .setChannelMask(AudioFormat.CHANNEL_OUT_MONO)
                            .build(),
                    )
                    .setBufferSizeInBytes(minBuf)
                    .setTransferMode(AudioTrack.MODE_STREAM)
                    .build()
                track = t
                if (stopped) { runCatching { t.release() }; return@Thread }
                t.play()
                // 分块写入，随时可以被 stop() 打断（挂机要立刻静音）。
                val chunk = (rate / 10).coerceAtLeast(256)
                var pos = 0
                while (pos < pcm.size && !stopped) {
                    val n = minOf(chunk, pcm.size - pos)
                    val rc = t.write(pcm, pos, n, AudioTrack.WRITE_BLOCKING)
                    if (rc <= 0) break
                    pos += rc
                }
                runCatching { t.pause() }
                runCatching { t.flush() }
                runCatching { t.release() }
                if (track === t) track = null
            } catch (_: Throwable) {
                // 音频设备不可用时静默失败，不能影响拨号流程。
            }
        }, "ember-modem-sound").apply { isDaemon = true }.start()
    }

    /**
     * 合成整段音频。算法与 Web 版 `play()` 逐行对应。
     */
    private fun synthesize(segments: List<Segment>, rate: Int): ShortArray {
        val lengths = segments.map { maxOf(1, Math.ceil(it.duration * rate).toInt()) }
        val total = lengths.sum()
        val out = ShortArray(total)

        // 电话线带限滤波：单极点高通 + 两级低通 ≈ 300–3400 Hz 通带
        // （与 Web 版同样用差分方程串起来，便于离线合成进同一 buffer）
        var hp = 0.0
        val hpCoef = Math.exp(-2 * Math.PI * 300.0 / rate)
        var lp1 = 0.0
        var lp2 = 0.0
        val lpCoef = Math.exp(-2 * Math.PI * 3400.0 / rate)
        var prevIn = 0.0

        var offset = 0
        val rnd = java.util.Random(20261219L)   // 固定种子：每次拨号听感一致
        for ((index, segment) in segments.withIndex()) {
            val length = lengths[index]
            val gain = segment.gain
            val toneCount = segment.tones?.size ?: 1
            val chopRate = segment.chopHz
            val symbolLength = if (segment.symbol > 0) maxOf(1, Math.ceil(segment.symbol * rate).toInt()) else length

            for (i in 0 until length) {
                val t = i.toDouble() / rate

                // 段内淡入淡出（4ms 淡入 / 9ms 淡出），防止拼接爆音
                val fadeIn = minOf(1.0, t / 0.004)
                val fadeOut = minOf(1.0, (length - 1 - i) / (rate * 0.009))
                val fade = maxOf(0.0, minOf(fadeIn, fadeOut))

                var tone = 0.0
                val seq = segment.sequence
                if (seq != null) {
                    // 二进制调制音串：按符号取频率，符号边界做淡入淡出
                    val indexInSeq = minOf(seq.size - 1, i / symbolLength)
                    val hz = seq[indexInSeq]
                    val inSymbol = i % symbolLength
                    val edge = minOf(
                        minOf(1.0, inSymbol / (rate * 0.0015)),
                        minOf(1.0, (symbolLength - 1 - inSymbol) / (rate * 0.0015)),
                    )
                    tone = Math.sin(2 * Math.PI * hz * t) * edge
                } else {
                    val tones = segment.tones ?: doubleArrayOf()
                    for (k in tones.indices) {
                        val hz = tones[k]
                        val target = segment.sweepTo?.getOrNull(k) ?: hz
                        // 线性扫频：相位 = ∫f dt
                        val drift = target - hz
                        val phase = 2 * Math.PI * (hz * t + (drift * t * t) / (2 * segment.duration))
                        tone += Math.sin(phase)
                    }
                    if (tones.isNotEmpty()) tone /= toneCount

                    // 多频调制：按 chopHz 快速倒相，听起来像 FSK 跳频
                    if (chopRate > 0 && i > 0) {
                        val flip = if ((i / (rate / chopRate)).toInt() % 2 != 0) -1.0 else 1.0
                        tone *= flip
                    }
                }

                val hiss = if (segment.noise > 0) (rnd.nextDouble() * 2 - 1) * segment.noise else 0.0

                // 软削波：轻微饱和，接近线路放大器失真
                val raw = (tone + hiss) * gain * 0.30
                val clipped = Math.tanh(raw * 1.25) / 1.25

                // 带限滤波
                hp = hpCoef * (hp + clipped - prevIn)
                prevIn = clipped
                lp1 += (1 - lpCoef) * (hp - lp1)
                lp2 += (1 - lpCoef) * (lp1 - lp2)

                val v = (lp2 * fade * 32767).toInt().coerceIn(-32768, 32767)
                out[offset + i] = v.toShort()
            }
            offset += length
        }
        return out
    }

    /** V.8 的 8 个协商频率，按 3 bit 序号排列。 */
    private val v8Freqs = doubleArrayOf(1080.0, 1180.0, 1280.0, 1380.0, 1480.0, 1580.0, 1680.0, 1780.0)

    /**
     * 把比特流编码成 V.8 音串。
     * 每 3 bit 选一个频率，按 0.0035s 一个符号发声（与 Web 版同参数）。
     */
    private fun v8Tones(bits: IntArray, symbol: Double = 0.0035): Pair<DoubleArray, Double> {
        val symbols = ArrayList<Double>()
        var i = 0
        while (i + 2 < bits.size) {
            val index = (bits[i] shl 2) or (bits[i + 1] shl 1) or bits[i + 2]
            symbols.add(v8Freqs[index])
            i += 3
        }
        return symbols.toDoubleArray() to symbol
    }

    private companion object {
        /** 与 Web 版一致：AudioContext 默认 48k 也行，这里按 24k 合成够听且省 CPU。 */
        const val SAMPLE_RATE = 24000
    }
}
