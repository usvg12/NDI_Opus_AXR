package io.github.usvg12.lumaport.engine

import android.view.Surface
import java.nio.ByteBuffer

/**
 * The engine's entry points; see jni_bridge.cpp. Loading the library checks every signature here against the
 * native side. A handle that has been destroyed is simply ignored, so a late call can do no harm.
 */
internal object Native {
    init {
        System.loadLibrary("lumaport_engine")
    }

    @JvmStatic external fun createEngine(filesDir: String, cacheDir: String, receiverName: String, version: String, audioRate: Int): Long
    @JvmStatic external fun destroyEngine(engine: Long)
    @JvmStatic external fun start(
        engine: Long, candidates: Array<String>, extraIps: String, discoveryServers: String, groups: String,
        allowMulticast: Boolean, showLocalSources: Boolean,
    ): String?
    @JvmStatic external fun setDiscovering(engine: Long, discovering: Boolean)
    @JvmStatic external fun waitForChange(engine: Long, version: Long, timeoutMs: Int): String?

    @JvmStatic external fun createViewer(engine: Long): Long
    @JvmStatic external fun destroyViewer(viewer: Long)
    @JvmStatic external fun viewerId(viewer: Long): Int
    @JvmStatic external fun setSurface(viewer: Long, surface: Surface?)
    @JvmStatic external fun setViewSize(viewer: Long, width: Int, height: Int)
    @JvmStatic external fun open(viewer: Long, name: String, url: String)
    @JvmStatic external fun close(viewer: Long)
    @JvmStatic external fun setActive(viewer: Long, active: Boolean)
    @JvmStatic external fun retry(viewer: Long)
    @JvmStatic external fun setPlayback(
        viewer: Long, precision: Int, preview: Boolean, audio: Boolean, smooth: Boolean, audioDelayMs: Double,
        tallyProgram: Boolean, tallyPreview: Boolean,
    )
    @JvmStatic external fun setPicture(
        viewer: Long, matrix: Int, fullRange: Boolean, brightness: Float, contrast: Float, saturation: Float, gamma: Float,
        sharpness: Float, deinterlace: Boolean, allowHdr: Boolean, hdrPeakNits: Float, layout: Int, swapEyes: Boolean, flatDisplay: Boolean,
    )
    @JvmStatic external fun setCutout(
        viewer: Long, useAlpha: Boolean, key: Boolean, red: Float, green: Float, blue: Float, similarity: Float,
        smoothness: Float, spill: Float,
    )
    @JvmStatic external fun setSound(viewer: Long, volume: Float, muted: Boolean, channelMode: Int, firstChannel: Int, reference: Int)
    @JvmStatic external fun setDirectAudio(viewer: Long, enabled: Boolean)
    @JvmStatic external fun renderAudio(viewer: Long, buffer: ByteBuffer, frames: Int): Int
    @JvmStatic external fun sendPtz(viewer: Long, kind: Int, x: Float, y: Float, preset: Int)
    @JvmStatic external fun stats(viewer: Long): String?
    @JvmStatic external fun settings(viewer: Long): String?
}
