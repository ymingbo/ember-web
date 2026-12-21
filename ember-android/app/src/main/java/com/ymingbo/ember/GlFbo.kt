package com.ymingbo.ember

import android.opengl.GLES20
import android.util.Log

/**
 * 离屏渲染目标：一张 RGBA8 纹理 + 一个挂它的 FBO。
 * 对应 Web 版 tvRenderer.ts 的 makeTex()。
 */
class GlFbo(val tex: Int, val fb: Int, val width: Int, val height: Int) {

    /** 绑定为本帧的绘制目标。 */
    fun bind() {
        GLES20.glBindFramebuffer(GLES20.GL_FRAMEBUFFER, fb)
        GLES20.glViewport(0, 0, width, height)
    }

    fun release() {
        GLES20.glDeleteFramebuffers(1, intArrayOf(fb), 0)
        GLES20.glDeleteTextures(1, intArrayOf(tex), 0)
    }

    companion object {
        private const val TAG = "GlFbo"

        /**
         * 建一个可当渲染目标的纹理并挂到 FBO 上。
         *
         * filter 必须是 GLES20.GL_NEAREST 或 GL_LINEAR —— Web 版各个 FBO 用的
         * 滤波不同且都有理由（比如 tv_fb 用 NEAREST 保硬边、降采样链用 LINEAR
         * 平滑），这里原样照搬，不要统一。
         */
        fun create(width: Int, height: Int, filter: Int): GlFbo? {
            val texArr = IntArray(1)
            GLES20.glGenTextures(1, texArr, 0)
            val tex = texArr[0]
            GLES20.glBindTexture(GLES20.GL_TEXTURE_2D, tex)
            GLES20.glTexImage2D(
                GLES20.GL_TEXTURE_2D, 0, GLES20.GL_RGBA, width, height, 0,
                GLES20.GL_RGBA, GLES20.GL_UNSIGNED_BYTE, null,
            )
            GLES20.glTexParameteri(GLES20.GL_TEXTURE_2D, GLES20.GL_TEXTURE_MIN_FILTER, filter)
            GLES20.glTexParameteri(GLES20.GL_TEXTURE_2D, GLES20.GL_TEXTURE_MAG_FILTER, filter)
            GLES20.glTexParameteri(GLES20.GL_TEXTURE_2D, GLES20.GL_TEXTURE_WRAP_S, GLES20.GL_CLAMP_TO_EDGE)
            GLES20.glTexParameteri(GLES20.GL_TEXTURE_2D, GLES20.GL_TEXTURE_WRAP_T, GLES20.GL_CLAMP_TO_EDGE)

            val fbArr = IntArray(1)
            GLES20.glGenFramebuffers(1, fbArr, 0)
            val fb = fbArr[0]
            GLES20.glBindFramebuffer(GLES20.GL_FRAMEBUFFER, fb)
            GLES20.glFramebufferTexture2D(
                GLES20.GL_FRAMEBUFFER, GLES20.GL_COLOR_ATTACHMENT0, GLES20.GL_TEXTURE_2D, tex, 0,
            )
            val status = GLES20.glCheckFramebufferStatus(GLES20.GL_FRAMEBUFFER)
            GLES20.glBindFramebuffer(GLES20.GL_FRAMEBUFFER, 0)
            if (status != GLES20.GL_FRAMEBUFFER_COMPLETE) {
                Log.e(TAG, "FBO ${width}x$height 不完整，status=0x${status.toString(16)}")
                GLES20.glDeleteFramebuffers(1, intArrayOf(fb), 0)
                GLES20.glDeleteTextures(1, intArrayOf(tex), 0)
                return null
            }
            return GlFbo(tex, fb, width, height)
        }
    }
}
