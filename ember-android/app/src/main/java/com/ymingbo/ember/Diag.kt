package com.ymingbo.ember

import android.content.Context
import java.io.File

object Diag {
    private const val MAX_BYTES = 256 * 1024

    @Volatile
    private var file: File? = null

    fun init(context: Context) {
        if (file != null) return
        file = File(context.filesDir, "ember-diag.log")
    }

    fun crash(tag: String, message: String) {
        runCatching {
            val f = file ?: return
            val stamp = java.text.SimpleDateFormat("MM-dd HH:mm:ss.SSS", java.util.Locale.US)
                .format(java.util.Date())
            // 崩溃可能很频繁，也给它截断，别把日志撑爆。
            if (f.length() > MAX_BYTES) {
                val keep = f.readText().takeLast(MAX_BYTES / 2)
                f.writeText(keep)
            }
            f.appendText("$stamp [CRASH][$tag] $message\n")
        }
    }
}
