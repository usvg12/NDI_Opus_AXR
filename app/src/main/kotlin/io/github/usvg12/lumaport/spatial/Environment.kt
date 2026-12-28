package io.github.usvg12.lumaport.spatial

import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.xr.compose.platform.LocalSession
import androidx.xr.scenecore.SpatialEnvironment
import androidx.xr.scenecore.SpatialEnvironment.SpatialEnvironmentPreference
import androidx.xr.scenecore.scene
import io.github.usvg12.lumaport.core.Surroundings

/** How much of the room to let through, and what to show in place of the rest. */
private fun wishesFor(surroundings: Surroundings): Pair<Float, SpatialEnvironmentPreference?> {
    val black = SpatialEnvironmentPreference(imageBasedLightingAsset = null, geometry = null)
    return when (surroundings) {
        Surroundings.System -> SpatialEnvironment.NO_PASSTHROUGH_OPACITY_PREFERENCE to null
        Surroundings.Room -> 1f to null
        Surroundings.DimRoom -> 0.25f to black  // The room blended with black: as if the lights had been turned down.
        Surroundings.Dark -> 0f to black
    }
}

/** Sets the scene while the app has the room to itself, and leaves it as it was. The system may have its own ideas. */
@Composable
fun Environment(surroundings: Surroundings) {
    val environment = (LocalSession.current ?: return).scene.spatialEnvironment
    DisposableEffect(environment, surroundings) {
        val (opacity, scenery) = wishesFor(surroundings)
        environment.preferredSpatialEnvironment = scenery
        environment.preferredPassthroughOpacity = opacity
        onDispose {
            try {
                environment.preferredSpatialEnvironment = null
                environment.preferredPassthroughOpacity = SpatialEnvironment.NO_PASSTHROUGH_OPACITY_PREFERENCE
            } catch (_: IllegalStateException) {
                // The session is already over, and its wishes with it.
            }
        }
    }
}
