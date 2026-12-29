package io.github.usvg12.lumaport.spatial

import androidx.xr.scenecore.SpatialEnvironment
import com.google.common.truth.Truth.assertWithMessage
import io.github.usvg12.lumaport.core.Surroundings
import org.junit.Test

class EnvironmentTest {
    /** What a headset does with an app's wishes, as documented for SpatialEnvironment. */
    private class Headset {
        var black = false
        var opacity = SpatialEnvironment.NO_PASSTHROUGH_OPACITY_PREFERENCE
        val seen = mutableListOf<String>()

        private val view: String
            get() = when {
                opacity == 1f -> "room"
                // With nothing to blend it with, a room that is half there is not there at all.
                !black -> "system"
                opacity > 0 -> "dim room"
                else -> "dark"
            }

        fun show(surroundings: Surroundings) {
            seen.clear()
            establish(surroundings, setBlack = { black = it; seen += view }, setOpacity = { opacity = it; seen += view })
        }
    }

    @Test fun `every change goes straight from one scene to the other`() {
        val views = mapOf(Surroundings.System to "system", Surroundings.Room to "room", Surroundings.DimRoom to "dim room", Surroundings.Dark to "dark")
        assertWithMessage("all of them").that(views.keys).containsExactlyElementsIn(Surroundings.entries)
        for (from in Surroundings.entries) for (to in Surroundings.entries) {
            val headset = Headset().apply { show(from) }
            headset.show(to)
            assertWithMessage("$from to $to").that(headset.seen.last()).isEqualTo(views[to])
            if (from != Surroundings.System && to != Surroundings.System) {
                assertWithMessage("$from to $to").that(headset.seen).doesNotContain("system")
            }
        }
    }
}
