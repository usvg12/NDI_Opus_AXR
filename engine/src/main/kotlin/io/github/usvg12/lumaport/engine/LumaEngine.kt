package io.github.usvg12.lumaport.engine

import android.view.Surface
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.distinctUntilChanged
import kotlinx.coroutines.flow.map
import kotlinx.coroutines.withContext
import kotlinx.serialization.SerializationException
import java.io.File
import java.nio.ByteBuffer
import java.util.concurrent.atomic.AtomicBoolean
import kotlin.concurrent.thread

/**
 * The receiver: NDI runtime, discovery, and any number of [Viewer]s.
 *
 * Safe to use from any thread. Everything there is to know is in [state], which always describes one consistent
 * moment.
 */
class LumaEngine(config: Config) : AutoCloseable {
    data class Config(
        val filesDir: File,
        val cacheDir: File,
        /** How this device introduces itself to senders. */
        val receiverName: String,
        val version: String,
        val audioRate: Int = 48_000,
    )

    private val handle = Native.createEngine(
        config.filesDir.path, config.cacheDir.path, config.receiverName, config.version, config.audioRate,
    )
    val audioRate = config.audioRate

    private val _state = MutableStateFlow(EngineState())
    val state: StateFlow<EngineState> = _state.asStateFlow()

    private val closed = AtomicBoolean(false)
    private val pump = thread(name = "lp-state", isDaemon = true) {
        while (!closed.get()) {
            // Waits for something newer than what we have. Null means nothing changed for a while.
            val json = Native.waitForChange(handle, _state.value.version, 1000) ?: continue
            try {
                _state.value = engineJson.decodeFromString(EngineState.serializer(), json)
            } catch (e: SerializationException) {
                throw IllegalStateException("The engine and its Kotlin API do not match: $json", e)
            }
        }
    }

    /**
     * Loads the NDI library from the first of [candidates] that works and starts looking for sources. Call it
     * again to change the settings or the library; whatever is playing carries on afterwards.
     */
    suspend fun start(candidates: List<String>, network: NetworkSettings) = withContext(Dispatchers.IO) {
        Native.start(
            handle, candidates.toTypedArray(), extraIps = network.extraIps, discoveryServers = network.discoveryServers,
            groups = network.groups, allowMulticast = network.allowMulticast, showLocalSources = network.showLocalSources,
        )
        Unit
    }

    /** Looking for sources costs power. Switching it on again starts afresh, which helps when the network changed. */
    suspend fun setDiscovering(discovering: Boolean) = withContext(Dispatchers.IO) { Native.setDiscovering(handle, discovering) }

    fun createViewer(): Viewer = Viewer(this, Native.createViewer(handle))

    /** Close the viewers first. */
    override fun close() {
        if (!closed.compareAndSet(false, true)) return
        Native.destroyEngine(handle)
        pump.join()
    }
}

/** One screen: a source, its picture and its sound. */
class Viewer internal constructor(private val engine: LumaEngine, private val handle: Long) : AutoCloseable {
    val id: Int = Native.viewerId(handle)

    val state: Flow<ViewerState> = engine.state.map { find(it) }.distinctUntilChanged()
    val currentState: ViewerState get() = find(engine.state.value)
    private fun find(state: EngineState) = state.viewers.find { it.id == id } ?: ViewerState(id)

    /** Plays [source], for as long as it takes to become available. Opening it again reconnects. */
    fun open(source: NdiSource) = Native.open(handle, source.name, source.url)
    fun stop() = Native.close(handle)

    /** Lets go of the source while nobody is looking, and picks it up again later. */
    fun setActive(active: Boolean) = Native.setActive(handle, active)

    /** Something changed for the better, such as the network coming back: do not wait for the next attempt. */
    fun retry() = Native.retry(handle)

    /** Where the picture goes. After setting null, or another surface, the previous one may be destroyed. */
    fun setSurface(surface: Surface?) = Native.setSurface(handle, surface?.takeIf { it.isValid })

    /** How many display pixels one eye's picture covers. The picture is rendered to suit. */
    fun setViewSize(width: Int, height: Int) = Native.setViewSize(handle, width, height)

    fun setPlayback(s: PlaybackSettings) = Native.setPlayback(
        handle, precision = s.precision.ordinal, preview = s.preview, audio = s.audio, smooth = s.smooth,
        audioDelayMs = s.audioDelayMs.toDouble(), tallyProgram = s.tallyProgram, tallyPreview = s.tallyPreview,
    )

    fun setPicture(s: PictureSettings) = Native.setPicture(
        handle, matrix = s.matrix?.ordinal ?: -1, fullRange = s.fullRange, brightness = s.brightness, contrast = s.contrast,
        saturation = s.saturation, gamma = s.gamma, sharpness = s.sharpness, deinterlace = s.deinterlace, allowHdr = s.allowHdr,
        hdrPeakNits = s.hdrPeakNits, layout = s.layout.ordinal, swapEyes = s.swapEyes, flatDisplay = s.flatDisplay,
    )

    fun setCutout(s: CutoutSettings) = Native.setCutout(
        handle, useAlpha = s.useAlpha, key = s.key, red = s.red, green = s.green, blue = s.blue, similarity = s.similarity,
        smoothness = s.smoothness, spill = s.spill,
    )

    fun setSound(s: SoundSettings) = Native.setSound(
        handle, volume = s.volume, muted = s.muted, channelMode = s.channelMode.ordinal, firstChannel = s.firstChannel,
        reference = s.reference.ordinal,
    )

    /** Has the engine play the sound itself, with the least possible delay. Otherwise call [renderAudio]. */
    fun setDirectAudio(enabled: Boolean) = Native.setDirectAudio(handle, enabled)

    /**
     * Fills a direct buffer with [frames] frames of interleaved stereo float samples; silence if there is nothing
     * to play. Returns false once the viewer has been closed. Never blocks.
     */
    fun renderAudio(buffer: ByteBuffer, frames: Int): Boolean = Native.renderAudio(handle, buffer, frames) == frames

    fun send(command: PtzCommand) = when (command) {
        is PtzCommand.PanTilt -> Native.sendPtz(handle, 0, command.pan, command.tilt, 0)
        is PtzCommand.Zoom -> Native.sendPtz(handle, 1, command.speed, 0f, 0)
        is PtzCommand.Focus -> Native.sendPtz(handle, 2, command.speed, 0f, 0)
        PtzCommand.AutoFocus -> Native.sendPtz(handle, 3, 0f, 0f, 0)
        is PtzCommand.StorePreset -> Native.sendPtz(handle, 4, 0f, 0f, command.number)
        is PtzCommand.RecallPreset -> Native.sendPtz(handle, 5, command.speed, 0f, command.number)
        PtzCommand.AutoWhiteBalance -> Native.sendPtz(handle, 6, 0f, 0f, 0)
        PtzCommand.AutoExposure -> Native.sendPtz(handle, 7, 0f, 0f, 0)
    }

    fun stats(): ViewerStats =
        Native.stats(handle)?.let { engineJson.decodeFromString(ViewerStats.serializer(), it) } ?: ViewerStats()

    /** Every setting in force, as JSON, for diagnostic reports. */
    fun describeSettings(): String = Native.settings(handle).orEmpty()

    /** When this returns, neither the surface nor the speakers are in use any more. */
    override fun close() = Native.destroyViewer(handle)
}
