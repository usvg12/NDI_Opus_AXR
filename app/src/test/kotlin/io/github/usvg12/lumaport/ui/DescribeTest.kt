package io.github.usvg12.lumaport.ui

import android.app.Application
import androidx.compose.runtime.Composable
import androidx.compose.ui.test.junit4.v2.createComposeRule
import androidx.test.ext.junit.runners.AndroidJUnit4
import com.google.common.truth.Truth.assertThat
import com.google.common.truth.Truth.assertWithMessage
import io.github.usvg12.lumaport.core.ScreenState
import io.github.usvg12.lumaport.core.SourceSettings
import io.github.usvg12.lumaport.engine.Content
import io.github.usvg12.lumaport.engine.NdiSource
import io.github.usvg12.lumaport.engine.PlayerState
import io.github.usvg12.lumaport.engine.Reception
import io.github.usvg12.lumaport.engine.RuntimeInfo
import io.github.usvg12.lumaport.engine.RuntimeStatus
import io.github.usvg12.lumaport.engine.VideoInfo
import io.github.usvg12.lumaport.engine.ViewerState
import org.junit.Rule
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.annotation.Config

@RunWith(AndroidJUnit4::class)
@Config(sdk = [35], application = Application::class)
class DescribeTest {
    @get:Rule val compose = createComposeRule()

    private fun video(fps: Double, interlaced: Boolean = false) = VideoInfo(
        width = 1920, height = 1080, fps = fps, interlaced = interlaced, pixel = "UYVY", sampling = "4:2:2", bits = 8, alpha = false, matrix = "BT.709",
        transfer = "SDR", primaries = "BT.709", hdr = false, declared = false, content = Content(), aspect = emptyList(),
    )

    private fun screen(state: PlayerState, shown: Boolean = false, error: String = "", reception: Reception = Reception.Good) =
        ScreenState(NdiSource("STUDIO (Camera 1)"), ViewerState(state = state, shown = shown, error = error, reception = reception), SourceSettings())

    /** What [describe] says about each of [things]. */
    private fun <T, R> describe(things: List<T>, describe: @Composable (T) -> R): Map<T, R> {
        val all = mutableMapOf<T, R>()
        compose.setContent { for (thing in things) all[thing] = describe(thing) }
        compose.waitForIdle()
        return all
    }

    @Test fun `frame rates are written the way the trade does`() {
        assertThat(video(60.0).summary()).isEqualTo("1920 × 1080p60")
        assertThat(video(100.0).summary()).isEqualTo("1920 × 1080p100")
        assertThat(video(60000 / 1001.0).summary()).isEqualTo("1920 × 1080p59.94")
        assertThat(video(24000 / 1001.0).summary()).isEqualTo("1920 × 1080p23.98")
        assertThat(video(12.5).summary()).isEqualTo("1920 × 1080p12.5")
        assertThat(video(25.0, interlaced = true).summary()).isEqualTo("1920 × 1080i25")
    }

    @Test fun `nothing is claimed about a source without a steady rate`() {
        assertThat(video(0.0).summary()).isEqualTo("1920 × 1080p")
    }

    @Test fun `there is always a picture or a word about why not`() {
        val expected = mapOf(
            screen(PlayerState.Connecting) to "Connecting to Camera 1",
            screen(PlayerState.Live) to "Waiting for a picture from Camera 1",
            screen(PlayerState.Stalled) to "Waiting for a picture from Camera 1",
            screen(PlayerState.Reconnecting) to "Reconnecting to Camera 1",
            screen(PlayerState.Reconnecting, shown = true) to "Reconnecting to Camera 1",
            screen(PlayerState.Failed, error = "runtime") to "The NDI library is missing",
            screen(PlayerState.Failed, error = "receiver") to "Camera 1 cannot be shown",
            screen(PlayerState.Live, shown = true) to null,
            screen(PlayerState.Stalled, shown = true) to null,
            // Neither lasts for longer than it takes to look.
            screen(PlayerState.Idle) to null,
            screen(PlayerState.Paused) to null,
        )
        assertThat(expected.keys.map { it.viewer.state }.toSet()).containsExactlyElementsIn(PlayerState.entries)
        val said = describe(expected.keys.toList()) { messageFor(it) }
        for ((state, title) in expected) {
            assertWithMessage("$state").that(said[state]?.title).isEqualTo(title)
            if (title != null) assertWithMessage("$state").that(said[state]?.detail).isNotEmpty()
        }
        // Where there is something to wait for, something turns.
        assertThat(said.filterValues { it?.busy == true }.keys.map { it.viewer.state }.toSet())
            .containsExactly(PlayerState.Connecting, PlayerState.Live, PlayerState.Stalled, PlayerState.Reconnecting)
    }

    @Test fun `warns of what the picture suffers from, if there is one`() {
        val expected = mapOf(
            screen(PlayerState.Live, shown = true) to null,
            screen(PlayerState.Stalled, shown = true) to "The picture has stopped changing",
            screen(PlayerState.Live, shown = true, reception = Reception.SlowNetwork) to "Frames are getting lost on the network",
            screen(PlayerState.Live, shown = true, reception = Reception.SlowDevice) to "This device cannot keep up with the source",
            screen(PlayerState.Live, reception = Reception.SlowDevice) to null,
        )
        assertThat(describe(expected.keys.toList()) { cautionFor(it) }).isEqualTo(expected)
    }

    @Test fun `explains why there is no NDI`() {
        val said = describe(RuntimeStatus.entries) { problemWith(RuntimeInfo(it)) }
        assertThat(said.filterValues { it == null }.keys).containsExactly(RuntimeStatus.Starting, RuntimeStatus.Ok)
        assertThat(said.getValue(RuntimeStatus.NotFound)!!.title).isEqualTo("The NDI library is missing")
        assertThat(said.getValue(RuntimeStatus.NotLoadable)!!.title).isEqualTo("The NDI library does not work")
        assertThat(said.getValue(RuntimeStatus.NotNdi)!!.title).isEqualTo("The NDI library does not work")
        assertThat(said.getValue(RuntimeStatus.UnsupportedCpu)!!.title).isEqualTo("This device is not supported by NDI")
        assertThat(said.getValue(RuntimeStatus.InitializeFailed)!!.title).isEqualTo("NDI did not start")
        for (message in said.values.filterNotNull()) assertThat(message.detail).isNotEmpty()
    }
}
