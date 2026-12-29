package io.github.usvg12.lumaport.core

import com.google.common.truth.Truth.assertThat
import io.github.usvg12.lumaport.engine.Content
import io.github.usvg12.lumaport.engine.CutoutSettings
import io.github.usvg12.lumaport.engine.NdiSource
import io.github.usvg12.lumaport.engine.PlayerState
import io.github.usvg12.lumaport.engine.Projection
import io.github.usvg12.lumaport.engine.StereoLayout
import io.github.usvg12.lumaport.engine.VideoInfo
import io.github.usvg12.lumaport.engine.ViewerState
import org.junit.Test

class ScreenStateTest {
    private fun state(
        content: Content = Content(),
        settings: SourceSettings = SourceSettings(),
        detect: Boolean = true,
        alpha: Boolean = false,
        aspect: List<Float> = listOf(1.5f, 2f, 2.5f),
    ): ScreenState {
        val video = VideoInfo(
            width = 1920, height = 1080, fps = 60.0, interlaced = false, pixel = "UYVY", sampling = "4:2:2", bits = 8, alpha = alpha, matrix = "BT.709",
            transfer = "BT.1886", primaries = "BT.709", hdr = false, declared = false, content = content, aspect = aspect,
        )
        return ScreenState(NdiSource("A (B)"), ViewerState(1, PlayerState.Live, video = video), settings, detect)
    }

    private val named = Content(StereoLayout.SideBySide, Projection.Vr180, Content.Reason.Name)
    private val seen = Content(StereoLayout.TopBottom, Projection.Flat, Content.Reason.Picture)

    @Test fun `a name is an instruction`() {
        assertThat(state(named).layout).isEqualTo(StereoLayout.SideBySide)
        assertThat(state(named).projection).isEqualTo(Projection.Vr180)
        assertThat(state(named).suggestion).isNull()
    }

    @Test fun `a picture is only a hint`() {
        assertThat(state(seen).layout).isEqualTo(StereoLayout.Mono)
        assertThat(state(seen).suggestion).isEqualTo(StereoLayout.TopBottom)
        // Once the user has decided there is nothing left to ask.
        assertThat(state(seen, SourceSettings(layout = StereoLayout.Mono)).suggestion).isNull()
        assertThat(state(Content(reason = Content.Reason.Picture)).suggestion).isNull()
    }

    @Test fun `the user has the last word`() {
        val settings = SourceSettings(layout = StereoLayout.Mono, projection = Projection.Vr360)
        assertThat(state(named, settings).layout).isEqualTo(StereoLayout.Mono)
        assertThat(state(named, settings).projection).isEqualTo(Projection.Vr360)
        assertThat(state(named, detect = false).layout).isEqualTo(StereoLayout.Mono)
        assertThat(state(named, detect = false).projection).isEqualTo(Projection.Flat)
        assertThat(state(seen, detect = false).suggestion).isNull()
    }

    @Test fun `the screen has the shape of what one eye sees`() {
        fun shape(layout: StereoLayout?, aspect: List<Float> = listOf(1.5f, 2f, 2.5f)) = state(settings = SourceSettings(layout = layout), aspect = aspect).aspectRatio
        assertThat(shape(null)).isEqualTo(1.5f)
        assertThat(shape(StereoLayout.SideBySide)).isEqualTo(2f)
        assertThat(shape(StereoLayout.TopBottom)).isEqualTo(2.5f)
        // Before there is a picture, or if the engine cannot tell.
        assertThat(ScreenState(NdiSource("A"), ViewerState(1, PlayerState.Connecting), SourceSettings()).aspectRatio).isEqualTo(16f / 9)
        assertThat(shape(StereoLayout.TopBottom, listOf(0f))).isEqualTo(16f / 9)
        assertThat(shape(null, listOf(0f))).isEqualTo(16f / 9)
    }

    @Test fun `knows when to look through`() {
        assertThat(state(alpha = true).seeThrough).isTrue()
        assertThat(state(alpha = false).seeThrough).isFalse()
        assertThat(state(alpha = true, settings = SourceSettings(cutout = CutoutSettings(useAlpha = false))).seeThrough).isFalse()
        assertThat(state(settings = SourceSettings(cutout = CutoutSettings(key = true))).seeThrough).isTrue()
    }
}
