package io.github.usvg12.lumaport.core

import io.github.usvg12.lumaport.engine.CutoutSettings
import io.github.usvg12.lumaport.engine.NdiSource
import io.github.usvg12.lumaport.engine.NetworkSettings
import io.github.usvg12.lumaport.engine.PictureSettings
import io.github.usvg12.lumaport.engine.PlaybackSettings
import io.github.usvg12.lumaport.engine.Projection
import io.github.usvg12.lumaport.engine.SoundSettings
import io.github.usvg12.lumaport.engine.StereoLayout
import kotlinx.serialization.Serializable

/** Everything the app remembers. */
@Serializable
data class AppSettings(
    val network: NetworkSettings = NetworkSettings(),
    /** By name, the most recently changed last. */
    val sources: Map<String, SourceSettings> = emptyMap(),
    /** What was open when the app was last used. */
    val screens: List<SavedScreen> = emptyList(),
    val surroundings: Surroundings = Surroundings.System,
    val audioRoute: AudioRoute = AudioRoute.Screen,
    /** Recognise 3D and panoramic sources by their names and pictures. */
    val detectFormat: Boolean = true,
    val hideControls: Boolean = true,
) {
    fun of(source: NdiSource): SourceSettings = sources[source.name] ?: SourceSettings()

    fun with(source: NdiSource, settings: SourceSettings): AppSettings {
        val others = sources - source.name
        // Sources come and go; do not collect them for ever.
        val kept = others.entries.drop(maxOf(0, others.size - MAX_SOURCES + 1)).associate { it.toPair() }
        return copy(sources = if (settings == SourceSettings()) others else kept + (source.name to settings))
    }
}

private const val MAX_SOURCES = 100

/** How one source is to be shown and heard. */
@Serializable
data class SourceSettings(
    /** Null: as detected. */
    val layout: StereoLayout? = null,
    /** Null: as detected. */
    val projection: Projection? = null,
    val playback: PlaybackSettings = PlaybackSettings(),
    val picture: PictureSettings = PictureSettings(),
    val cutout: CutoutSettings = CutoutSettings(),
    val sound: SoundSettings = SoundSettings(),
)

@Serializable
data class SavedScreen(val source: NdiSource, val widthDp: Float = DEFAULT_SCREEN_WIDTH)

/** At the distance and scale at which Android XR first places an app, this fills about 58 degrees. */
const val DEFAULT_SCREEN_WIDTH = 1280f

/** What there is to see around the screens. */
@Serializable
enum class Surroundings {
    /** Whatever the user has chosen for the whole system. */
    System,
    Room,
    DimRoom,
    Dark,
}

@Serializable
enum class AudioRoute {
    /** The sound comes from where the picture is. */
    Screen,
    /** The least possible delay. */
    Direct,
}
