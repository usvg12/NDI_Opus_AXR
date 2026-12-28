package io.github.usvg12.lumaport.engine

import kotlinx.serialization.SerialName
import kotlinx.serialization.Serializable
import kotlinx.serialization.json.Json

/** Everything the engine knows at one moment. */
@Serializable
data class EngineState(
    internal val version: Long = 0,
    val runtime: RuntimeInfo = RuntimeInfo(),
    val sources: List<NdiSource> = emptyList(),
    val viewers: List<ViewerState> = emptyList(),
)

/** A source as discovery reports it. [url] may be blank: the name is enough once the source is on the network. */
@Serializable
data class NdiSource(val name: String, val url: String = "") {
    /** "STUDIO" of "STUDIO (Camera 1)", or blank. */
    val host: String get() = name.take(split())

    /** "Camera 1" of "STUDIO (Camera 1)", or all of the name if that leaves nothing. */
    val channel: String get() = split().let { if (it > 0) name.substring(it + 2, name.length - 1).trim() else "" }.ifEmpty { name }

    /**
     * Where " (" separates the computer from the source, or 0. It is the one that belongs to the last parenthesis, since
     * both may have others in their names: "iPhone (2) (Camera)" as well as "STUDIO (Camera 1 (left))".
     */
    private fun split(): Int {
        if (!name.endsWith(")")) return 0
        var open = 0
        for (i in name.indices.reversed()) when (name[i]) {
            ')' -> open++
            '(' -> if (--open == 0) return if (name.getOrNull(i - 1) == ' ') i - 1 else 0
        }
        return name.indexOf(" (").coerceAtLeast(0)
    }
}

@Serializable
data class RuntimeInfo(
    val status: RuntimeStatus = RuntimeStatus.Starting,
    val version: String = "",
    val path: String = "",
    val detail: String = "",
)

@Serializable
enum class RuntimeStatus {
    @SerialName("starting") Starting,
    @SerialName("ok") Ok,
    /** There is no NDI library in the app or in its storage. */
    @SerialName("notFound") NotFound,
    /** There is one, but the system refuses it: usually built for another processor. */
    @SerialName("notLoadable") NotLoadable,
    @SerialName("notNdi") NotNdi,
    @SerialName("unsupportedCpu") UnsupportedCpu,
    @SerialName("initializeFailed") InitializeFailed,
}

@Serializable
enum class PlayerState {
    @SerialName("idle") Idle,
    @SerialName("connecting") Connecting,
    @SerialName("live") Live,
    /** Connected, but nothing has arrived for a while. Some senders only send when the picture changes. */
    @SerialName("stalled") Stalled,
    @SerialName("reconnecting") Reconnecting,
    @SerialName("paused") Paused,
    @SerialName("failed") Failed,
}

@Serializable
enum class Reception {
    @SerialName("good") Good,
    /** Frames are lost because this device cannot decode them fast enough. */
    @SerialName("slowDevice") SlowDevice,
    /** Frames are lost on the way here. */
    @SerialName("slowNetwork") SlowNetwork,
}

@Serializable
data class ViewerState(
    val id: Int = 0,
    val state: PlayerState = PlayerState.Idle,
    /** Why [state] is [PlayerState.Failed]: "runtime" or "receiver". */
    val error: String = "",
    val source: NdiSource = NdiSource(""),
    val reconnects: Int = 0,
    /** This source's picture has reached the screen. */
    val shown: Boolean = false,
    val video: VideoInfo? = null,
    val audio: AudioInfo? = null,
    /** What the source itself reports about being on air anywhere. */
    val onProgram: Boolean = false,
    val onPreview: Boolean = false,
    val ptz: Boolean = false,
    /** Address of the source's own settings page, or blank. */
    val webControl: String = "",
    val reception: Reception = Reception.Good,
    /** [Precision.Auto] has settled for 8 bits because this device could not keep up. */
    val reducedPrecision: Boolean = false,
)

@Serializable
data class VideoInfo(
    val width: Int,
    val height: Int,
    /** Pictures per second, or 0 if the source does not keep to any rate. */
    val fps: Double,
    val interlaced: Boolean,
    /** NDI's name for the arrangement of the samples, such as "UYVY". */
    val pixel: String,
    /** How much colour detail there is: "4:2:2" and the like, or "RGB". */
    val sampling: String,
    val bits: Int,
    val alpha: Boolean,
    val matrix: String,
    val transfer: String,
    val primaries: String,
    val hdr: Boolean,
    /** The colour description came from the source rather than from convention. */
    val declared: Boolean,
    val content: Content,
    private val aspect: List<Float>,
) {
    /** Width divided by height of what one eye sees if the frame is packed like [layout]. */
    fun aspectRatio(layout: StereoLayout): Float = aspect.getOrNull(layout.ordinal)?.takeIf { it > 0 } ?: (16f / 9)
}

/** What the picture seems to be, and why we think so. */
@Serializable
data class Content(
    val layout: StereoLayout = StereoLayout.Mono,
    val projection: Projection = Projection.Flat,
    val reason: Reason = Reason.None,
) {
    @Serializable
    enum class Reason {
        @SerialName("none") None,
        @SerialName("name") Name,
        @SerialName("picture") Picture,
    }
}

/** How a frame holds the pictures for both eyes. The order is the engine's. */
@Serializable
enum class StereoLayout {
    @SerialName("mono") Mono,
    @SerialName("sideBySide") SideBySide,
    @SerialName("topBottom") TopBottom,
}

@Serializable
enum class Projection {
    @SerialName("flat") Flat,
    @SerialName("vr180") Vr180,
    @SerialName("vr360") Vr360,
}

@Serializable
data class AudioInfo(val rate: Int, val channels: Int)

@Serializable
data class Percentiles(val p50: Double = 0.0, val p95: Double = 0.0, val max: Double = 0.0)

/** Measurements, sampled at the moment they were asked for. */
@Serializable
data class ViewerStats(
    val receivedFps: Double = 0.0,
    val shownFps: Double = 0.0,
    val received: Long = 0,
    /** Lost before they got to us. */
    val dropped: Long = 0,
    val rejected: Long = 0,
    val queued: Int = 0,
    val loss: Double = 0.0,
    val uptime: Double = 0.0,
    val shown: Long = 0,
    /** Overtaken by a newer frame before they could be drawn. */
    val superseded: Long = 0,
    val pacingDelayMs: Double = 0.0,
    val jitterMs: Percentiles = Percentiles(),
    /** From leaving the NDI library until the GPU has finished. */
    val latencyMs: Percentiles = Percentiles(),
    val uploadMs: Percentiles = Percentiles(),
    val gpuMs: Percentiles = Percentiles(),
    val surface: SurfaceStats = SurfaceStats(),
    val gpu: String = "",
    val recoveries: Int = 0,
    val gpuError: String = "",
    val gpuFailed: Boolean = false,
    val audio: AudioStats = AudioStats(),
)

@Serializable
data class SurfaceStats(
    val width: Int = 0,
    val height: Int = 0,
    val bits: Int = 0,
    val encoding: String = "",
    val mailbox: Boolean = false,
)

@Serializable
data class AudioStats(
    val playing: Boolean = false,
    val rate: Int = 0,
    val channels: Int = 0,
    val bufferedMs: Double = 0.0,
    val marginMs: Double = 0.0,
    val ppm: Double = 0.0,
    val underruns: Long = 0,
    val left: Float = 0f,
    val right: Float = 0f,
    /** The engine itself is playing the sound. */
    val direct: Boolean = false,
    /** Delay of the output beyond our own buffer, or negative if it is not known. */
    val outputMs: Double = -1.0,
    val outputUnderruns: Long = 0,
    val outputPath: String = "",
)

internal val engineJson = Json {
    ignoreUnknownKeys = true
    coerceInputValues = true
}
