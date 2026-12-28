package io.github.usvg12.lumaport.spatial

import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.xr.compose.platform.LocalSession
import androidx.xr.scenecore.SpatialEnvironment
import androidx.xr.scenecore.SpatialEnvironment.SpatialEnvironmentPreference
import androidx.xr.scenecore.scene
import io.github.usvg12.lumaport.core.Surroundings

/** How much of the room to let through, and whether to have nothing in place of the rest rather than the system's own scene. */
private fun wishesFor(surroundings: Surroundings): Pair<Float, Boolean> = when (surroundings) {
    Surroundings.System -> SpatialEnvironment.NO_PASSTHROUGH_OPACITY_PREFERENCE to false
    Surroundings.Room -> 1f to false
    Surroundings.DimRoom -> 0.25f to true  // The room blended with black: as if the lights had been turned down.
    Surroundings.Dark -> 0f to true
}

/**
 * Asks for one thing after the other. Each takes effect at once, so they must come in an order in which the system's
 * scene, which may be a bright one, does not show for a moment in between.
 */
internal fun establish(surroundings: Surroundings, setBlack: (Boolean) -> Unit, setOpacity: (Float) -> Unit) {
    val (opacity, black) = wishesFor(surroundings)
    if (black) setBlack(true)
    setOpacity(opacity)
    if (!black) setBlack(false)
}

private fun SpatialEnvironment.show(surroundings: Surroundings) = establish(
    surroundings,
    setBlack = { preferredSpatialEnvironment = if (it) SpatialEnvironmentPreference(imageBasedLightingAsset = null, geometry = null) else null },
    setOpacity = { preferredPassthroughOpacity = it },
)

/** Sets the scene while the app has the room to itself, and leaves it as it was. The system may have its own ideas. */
@Composable
fun Environment(surroundings: Surroundings) {
    val environment = (LocalSession.current ?: return).scene.spatialEnvironment
    DisposableEffect(environment) {
        onDispose {
            try {
                environment.show(Surroundings.System)
            } catch (_: IllegalStateException) {
                // The session is already over, and its wishes with it.
            }
        }
    }
    // On its own, so that a change goes straight from one to the other.
    DisposableEffect(environment, surroundings) {
        environment.show(surroundings)
        onDispose {}
    }
}
