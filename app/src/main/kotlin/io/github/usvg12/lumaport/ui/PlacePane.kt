package io.github.usvg12.lumaport.ui

import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.unit.dp
import io.github.usvg12.lumaport.R
import io.github.usvg12.lumaport.core.ScreenState
import io.github.usvg12.lumaport.core.Surroundings
import io.github.usvg12.lumaport.engine.StereoLayout
import kotlin.math.atan
import kotlin.math.roundToInt

const val MIN_SCREEN_SIZE = 320f
const val MAX_SCREEN_SIZE = 3000f

/** Width and height. A size is that of the longer side, so that a portrait screen is like any other, only turned. */
fun screenSize(sizeDp: Float, aspectRatio: Float): Pair<Float, Float> =
    if (aspectRatio >= 1) sizeDp to sizeDp / aspectRatio else sizeDp * aspectRatio to sizeDp

// Android XR lays apps out so that, seen from where they first appear, one dp is as wide as 0.868 mm at one metre.
private const val METERS_PER_DP = 0.000868f

// Galaxy XR spreads 3552 pixels over 109 degrees, which makes 1267 for something as wide as it is far away. Its
// lenses magnify the middle less than the edges, so that there are about 1.47 times as many in the middle.
private const val PIXELS_PER_METER = 3552 / 2.8037f
private const val MIDDLE_DENSITY = 1.47f

/** How much of the view, in degrees, something of this width fills when it is placed straight ahead. */
fun fieldOfView(widthDp: Float): Float = Math.toDegrees(2.0 * atan(widthDp * METERS_PER_DP / 2)).toFloat()

/** How many pixels of the display something of this width covers, going by the parts of it that matter most. */
fun pixelsCovered(widthDp: Float): Float = widthDp * METERS_PER_DP * PIXELS_PER_METER * TYPICAL_DENSITY
const val TYPICAL_DENSITY = 1.3f

/** Size at which one pixel of the source covers one pixel in the middle of the display. */
val ScreenState.nativeSizeDp: Float?
    get() = viewer.video?.let { video ->
        val width = (if (layout == StereoLayout.SideBySide) video.width / 2 else video.width) / (METERS_PER_DP * PIXELS_PER_METER * MIDDLE_DENSITY)
        if (aspectRatio >= 1) width else width / aspectRatio
    }

/** The surroundings of the picture, and its size and place in them. */
@Composable
fun PlacePane(
    sizeDp: Float,
    onSize: (Float) -> Unit,
    /** Size at which one pixel of the source covers one pixel of the display, or null if there is no picture. */
    nativeSizeDp: Float?,
    onRecenter: () -> Unit,
    follow: Boolean,
    followRefused: Boolean,
    onFollow: (Boolean) -> Unit,
    surroundings: Surroundings,
    onSurroundings: (Surroundings) -> Unit,
    /** The picture is all around: it has no size or place of its own. */
    immersive: Boolean,
    onClose: () -> Unit,
    modifier: Modifier = Modifier,
) = Pane(stringResource(R.string.place), onClose, modifier) {
    if (immersive) {
        Hint(stringResource(R.string.place_immersive))
    } else {
        // This panel is attached to the screen. If the size changed while the slider is held, the slider would move
        // away from under the hand that holds it.
        var chosen by remember(sizeDp) { mutableFloatStateOf(sizeDp) }
        SliderSetting(
            stringResource(R.string.screen_size), chosen, MIN_SCREEN_SIZE..MAX_SCREEN_SIZE, chosen,
            { "${fieldOfView(it).roundToInt()}°" }, { chosen = it }, onFinished = { onSize(chosen) },
        )
        Buttons {
            ActionButton(stringResource(R.string.size_small)) { onSize(640f) }
            ActionButton(stringResource(R.string.size_medium)) { onSize(1280f) }
            ActionButton(stringResource(R.string.size_large)) { onSize(1920f) }
            if (nativeSizeDp != null) {
                ActionButton(stringResource(R.string.size_native)) { onSize(nativeSizeDp.coerceIn(MIN_SCREEN_SIZE, MAX_SCREEN_SIZE)) }
            }
            ActionButton(stringResource(R.string.recenter), onRecenter)
        }
        Hint(stringResource(R.string.place_detail))
        SwitchSetting(stringResource(R.string.follow), follow, onFollow, stringResource(if (followRefused) R.string.follow_refused else R.string.follow_detail))
        ChoiceSetting(
            stringResource(R.string.surroundings),
            listOf(
                Surroundings.System to stringResource(R.string.surroundings_system),
                Surroundings.Room to stringResource(R.string.surroundings_room),
                Surroundings.DimRoom to stringResource(R.string.surroundings_dim),
                Surroundings.Dark to stringResource(R.string.surroundings_dark),
            ),
            surroundings, onSurroundings,
        )
    }
}
