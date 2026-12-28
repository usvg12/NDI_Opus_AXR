package io.github.usvg12.lumaport.engine

import kotlinx.serialization.Serializable

/** How the NDI library uses the network. Applied when the runtime starts. */
@Serializable
data class NetworkSettings(
    /** Machines to ask directly, for networks where discovery does not work. Comma-separated. */
    val extraIps: String = "",
    val discoveryServers: String = "",
    val groups: String = "",
    /** Wi-Fi delivers multicast slowly and unreliably, so senders are normally asked for unicast. */
    val allowMulticast: Boolean = false,
    val showLocalSources: Boolean = false,
)

// The order of the entries below is the engine's; settings are handed over by ordinal.

@Serializable
enum class Precision {
    /** Up to 16 bits, unless this device proves unable to keep up. */
    Auto,
    Best,
    Fastest,
}

@Serializable
data class PlaybackSettings(
    val precision: Precision = Precision.Auto,
    /** Ask the source for its small preview picture. */
    val preview: Boolean = false,
    val audio: Boolean = true,
    /** Hold frames back just long enough to even out how irregularly they arrive. */
    val smooth: Boolean = false,
    val audioDelayMs: Int = 0,
    val tallyProgram: Boolean = false,
    val tallyPreview: Boolean = false,
)

@Serializable
enum class ColorMatrix { Bt601, Bt709, Bt2020 }

@Serializable
data class PictureSettings(
    /** Null: what the source says, else Rec.709. */
    val matrix: ColorMatrix? = null,
    /** The source ignores convention and uses codes 0 to 255. */
    val fullRange: Boolean = false,
    val brightness: Float = 0f,
    val contrast: Float = 1f,
    val saturation: Float = 1f,
    /** Display gamma to emulate, such as 2.4; 0 leaves the picture as it is. */
    val gamma: Float = 0f,
    val sharpness: Float = 0.7f,
    val deinterlace: Boolean = true,
    /** False: always tone map to standard range. */
    val allowHdr: Boolean = true,
    /** Brightest highlight to expect when tone mapping. */
    val hdrPeakNits: Float = 1000f,
    val layout: StereoLayout = StereoLayout.Mono,
    val swapEyes: Boolean = false,
    /** Show only one eye, and black where the picture is transparent: there is nothing behind an ordinary display. */
    val flatDisplay: Boolean = false,
)

/** What makes parts of the picture transparent. */
@Serializable
data class CutoutSettings(
    /** Honour the source's own alpha channel. */
    val useAlpha: Boolean = true,
    /** Remove a background colour. */
    val key: Boolean = false,
    val red: Float = 0f,
    val green: Float = 1f,
    val blue: Float = 0f,
    val similarity: Float = 0.18f,
    val smoothness: Float = 0.10f,
    val spill: Float = 0.8f,
)

@Serializable
enum class ChannelMode {
    /** Stereo as it is, surround folded down, otherwise the first two. */
    Auto,
    /** The pair that starts at [SoundSettings.firstChannel]. */
    Pair,
    /** Everything to both ears. */
    Sum,
}

/** What a sample value of 1.0 stands for. */
@Serializable
enum class LevelReference { Auto, FullScale, Smpte, Ebu }

@Serializable
data class SoundSettings(
    val volume: Float = 1f,
    val muted: Boolean = false,
    val channelMode: ChannelMode = ChannelMode.Auto,
    val firstChannel: Int = 0,
    val reference: LevelReference = LevelReference.Auto,
)

/** Camera control. Speeds run from -1 to 1 and stay in force until changed. */
sealed interface PtzCommand {
    /** Positive is left and up. */
    data class PanTilt(val pan: Float, val tilt: Float) : PtzCommand
    data class Zoom(val speed: Float) : PtzCommand
    data class Focus(val speed: Float) : PtzCommand
    data object AutoFocus : PtzCommand
    data class StorePreset(val number: Int) : PtzCommand
    data class RecallPreset(val number: Int, val speed: Float = 1f) : PtzCommand
    data object AutoWhiteBalance : PtzCommand
    data object AutoExposure : PtzCommand
}
