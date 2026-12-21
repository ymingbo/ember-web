package com.ymingbo.ember

import android.content.Context
import android.media.AudioFormat
import android.media.MediaCodec
import android.media.MediaExtractor
import android.media.MediaFormat
import android.net.Uri
import java.io.ByteArrayOutputStream
import java.nio.ByteBuffer
import java.nio.ByteOrder
import kotlinx.coroutines.currentCoroutineContext
import kotlinx.coroutines.ensureActive

/** Decode the first audio track to the tape core's 96 kHz, mono, little-endian PCM. */
internal object TapeAudio {
    private const val TAPE_RATE = 96_000
    private const val CODEC_WAIT_US = 10_000L

    suspend fun decode(context: Context, uri: Uri): ByteArray {
        val extractor = MediaExtractor()
        try {
            extractor.setDataSource(context, uri, null)
            val track = (0 until extractor.trackCount).firstOrNull {
                extractor.getTrackFormat(it).getString(MediaFormat.KEY_MIME)?.startsWith("audio/") == true
            } ?: error("文件没有可解码的音轨")
            extractor.selectTrack(track)
            val format = extractor.getTrackFormat(track)
            val mime = requireNotNull(format.getString(MediaFormat.KEY_MIME))
            val codec = MediaCodec.createDecoderByType(mime)
            try {
                codec.configure(format, null, null, 0)
                codec.start()
                val info = MediaCodec.BufferInfo()
                var pcm: TapePcm? = null
                var inputEnded = false
                while (true) {
                    currentCoroutineContext().ensureActive()
                    if (!inputEnded) {
                        val input = codec.dequeueInputBuffer(CODEC_WAIT_US)
                        if (input >= 0) {
                            val buffer = requireNotNull(codec.getInputBuffer(input)).apply { clear() }
                            val size = extractor.readSampleData(buffer, 0)
                            inputEnded = size < 0
                            codec.queueInputBuffer(
                                input, 0, size.coerceAtLeast(0), extractor.sampleTime.coerceAtLeast(0),
                                if (inputEnded) MediaCodec.BUFFER_FLAG_END_OF_STREAM else 0,
                            )
                            if (!inputEnded) extractor.advance()
                        }
                    }
                    val output = codec.dequeueOutputBuffer(info, CODEC_WAIT_US)
                    if (output < 0) continue
                    val ended = info.flags and MediaCodec.BUFFER_FLAG_END_OF_STREAM != 0
                    try {
                        if (info.size > 0 && info.flags and MediaCodec.BUFFER_FLAG_CODEC_CONFIG == 0) {
                            val buffer = requireNotNull(codec.getOutputBuffer(output))
                            buffer.limit(info.offset + info.size)
                            buffer.position(info.offset)
                            val sink = pcm ?: TapePcm(codec.getOutputFormat(output)).also { pcm = it }
                            sink.append(buffer)
                        }
                    } finally {
                        codec.releaseOutputBuffer(output, false)
                    }
                    if (ended) return pcm?.finish()?.takeIf { it.isNotEmpty() } ?: error("音频没有采样数据")
                }
            } finally {
                codec.release()
            }
        } finally {
            extractor.release()
        }
    }

    private class TapePcm(format: MediaFormat) {
        private val rate = format.getInteger(MediaFormat.KEY_SAMPLE_RATE).also { require(it > 0) }
        private val channels = format.getInteger(MediaFormat.KEY_CHANNEL_COUNT).also { require(it > 0) }
        private val encoding = if (format.containsKey(MediaFormat.KEY_PCM_ENCODING)) {
            format.getInteger(MediaFormat.KEY_PCM_ENCODING)
        } else AudioFormat.ENCODING_PCM_16BIT
        private val bytesPerSample = when (encoding) {
            AudioFormat.ENCODING_PCM_8BIT -> 1
            AudioFormat.ENCODING_PCM_16BIT -> 2
            AudioFormat.ENCODING_PCM_FLOAT -> 4
            else -> error("不支持的解码采样格式")
        }
        private val bytesPerFrame = bytesPerSample * channels
        private val output = ByteArrayOutputStream()
        private var frames = 0L
        private var nextOutput = 0L
        private var previous = 0

        fun append(buffer: ByteBuffer) {
            buffer.order(ByteOrder.nativeOrder())
            while (buffer.remaining() >= bytesPerFrame) {
                val start = buffer.position()
                // Match the Web tape importer by using the first channel.
                val sample = when (encoding) {
                    AudioFormat.ENCODING_PCM_8BIT -> ((buffer.get().toInt() and 255) - 128) shl 8
                    AudioFormat.ENCODING_PCM_16BIT -> buffer.short.toInt()
                    else -> (buffer.float.coerceIn(-1f, 1f) * 32768f).toInt().coerceIn(-32768, 32767)
                }
                buffer.position(start + bytesPerFrame)
                val time = frames * TAPE_RATE
                while (nextOutput <= time) {
                    val sampleAtOutput = if (frames == 0L) sample else {
                        val fraction = nextOutput - (time - TAPE_RATE)
                        previous + ((sample - previous).toLong() * fraction / TAPE_RATE).toInt()
                    }
                    write(sampleAtOutput)
                }
                previous = sample
                frames++
            }
        }

        fun finish(): ByteArray {
            while (nextOutput < frames * TAPE_RATE) write(previous)
            return output.toByteArray()
        }

        private fun write(sample: Int) {
            output.write(sample and 255)
            output.write((sample shr 8) and 255)
            nextOutput += rate
        }
    }
}
