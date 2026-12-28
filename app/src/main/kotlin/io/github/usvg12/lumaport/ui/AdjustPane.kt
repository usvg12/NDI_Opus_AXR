package io.github.usvg12.lumaport.ui

import androidx.annotation.DrawableRes
import androidx.annotation.StringRes
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.IntrinsicSize
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.ui.Modifier
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.unit.dp
import io.github.usvg12.lumaport.R
import io.github.usvg12.lumaport.core.AudioRoute
import io.github.usvg12.lumaport.core.ScreenState
import io.github.usvg12.lumaport.core.SourceSettings
import io.github.usvg12.lumaport.engine.ChannelMode
import io.github.usvg12.lumaport.engine.ColorMatrix
import io.github.usvg12.lumaport.engine.CutoutSettings
import io.github.usvg12.lumaport.engine.LevelReference
import io.github.usvg12.lumaport.engine.PictureSettings
import io.github.usvg12.lumaport.engine.PlaybackSettings
import io.github.usvg12.lumaport.engine.Precision
import io.github.usvg12.lumaport.engine.Projection
import io.github.usvg12.lumaport.engine.PtzCommand
import io.github.usvg12.lumaport.engine.SoundSettings
import io.github.usvg12.lumaport.engine.StereoLayout
import kotlin.math.roundToInt

enum class AdjustTab(@DrawableRes val icon: Int, @StringRes val label: Int) {
    Picture(R.drawable.ic_picture, R.string.tab_picture),
    Format(R.drawable.ic_stereo, R.string.tab_format),
    Cutout(R.drawable.ic_cutout, R.string.tab_cutout),
    Sound(R.drawable.ic_sound, R.string.tab_sound),
    Signal(R.drawable.ic_signal, R.string.tab_signal),
    Camera(R.drawable.ic_camera, R.string.tab_camera),
    Details(R.drawable.ic_stats, R.string.tab_details),
}

/** All that can be changed about the source on the selected screen. It is remembered for that source. */
@Composable
fun AdjustPane(
    state: ScreenState,
    tab: AdjustTab,
    onTab: (AdjustTab) -> Unit,
    onChange: ((SourceSettings) -> SourceSettings) -> Unit,
    audioRoute: AudioRoute,
    onAudioRoute: (AudioRoute) -> Unit,
    onPtz: (PtzCommand) -> Unit,
    onWebControl: (String) -> Unit,
    onClose: () -> Unit,
    modifier: Modifier = Modifier,
    details: @Composable () -> Unit,
) = Surface(modifier.fillMaxSize(), color = MaterialTheme.colorScheme.surface) {
    Row {
        Column(
            Modifier.fillMaxHeight().background(MaterialTheme.colorScheme.surfaceContainerLow).verticalScroll(rememberScrollState())
                .padding(8.dp).widthIn(min = 76.dp).width(IntrinsicSize.Max),
            verticalArrangement = Arrangement.spacedBy(4.dp),
        ) {
            for (entry in AdjustTab.entries) {
                if (entry == AdjustTab.Camera && !state.viewer.ptz) continue
                Action(entry.icon, stringResource(entry.label), { onTab(entry) }, Modifier.fillMaxWidth(), selected = entry == tab)
            }
        }
        Pane(
            stringResource(tab.label), onClose, Modifier.weight(1f),
            actions = {
                val untouched = when (tab) {
                    AdjustTab.Picture -> state.settings.picture == PictureSettings()
                    AdjustTab.Cutout -> state.settings.cutout == CutoutSettings()
                    AdjustTab.Sound -> state.settings.sound == SoundSettings() && state.settings.playback.audioDelayMs == 0
                    else -> true
                }
                if (!untouched) TextButton({ onChange { it.withDefaults(tab) } }) { Text(stringResource(R.string.reset_all)) }
            },
        ) {
            when (tab) {
                AdjustTab.Picture -> PictureTab(state) { edit -> onChange { it.copy(picture = edit(it.picture)) } }
                AdjustTab.Format -> FormatTab(state, onChange)
                AdjustTab.Cutout -> CutoutTab(state) { edit -> onChange { it.copy(cutout = edit(it.cutout)) } }
                AdjustTab.Sound -> SoundTab(state, onChange, audioRoute, onAudioRoute)
                AdjustTab.Signal -> SignalTab(state, onWebControl) { edit -> onChange { it.copy(playback = edit(it.playback)) } }
                AdjustTab.Camera -> CameraTab(onPtz)
                AdjustTab.Details -> details()
            }
        }
    }
}

private fun SourceSettings.withDefaults(tab: AdjustTab) = when (tab) {
    AdjustTab.Picture -> copy(picture = PictureSettings(swapEyes = picture.swapEyes))
    AdjustTab.Cutout -> copy(cutout = CutoutSettings())
    AdjustTab.Sound -> copy(sound = SoundSettings(), playback = playback.copy(audioDelayMs = 0))
    else -> this
}

private fun percent(value: Float) = "${(value * 100).roundToInt()} %"
private fun signedPercent(value: Float) = (value * 100).roundToInt().let { if (it > 0) "+$it %" else "$it %" }

@Composable
private fun PictureTab(state: ScreenState, onChange: ((PictureSettings) -> PictureSettings) -> Unit) {
    val p = state.settings.picture
    SliderSetting(stringResource(R.string.brightness), p.brightness, -0.5f..0.5f, 0f, ::signedPercent, { v -> onChange { it.copy(brightness = v) } })
    SliderSetting(stringResource(R.string.contrast), p.contrast, 0f..2f, 1f, ::percent, { v -> onChange { it.copy(contrast = v) } })
    SliderSetting(stringResource(R.string.saturation), p.saturation, 0f..2f, 1f, ::percent, { v -> onChange { it.copy(saturation = v) } })
    SliderSetting(stringResource(R.string.sharpness), p.sharpness, 0f..1f, PictureSettings().sharpness, ::percent, { v -> onChange { it.copy(sharpness = v) } })
    ChoiceSetting(
        stringResource(R.string.gamma), listOf(0f to stringResource(R.string.gamma_none), 2.2f to "2.2", 2.4f to "2.4", 2.6f to "2.6"),
        p.gamma, { v -> onChange { it.copy(gamma = v) } }, stringResource(R.string.gamma_detail),
    )

    Heading(stringResource(R.string.hdr))
    SwitchSetting(stringResource(R.string.allow_hdr), p.allowHdr, { v -> onChange { it.copy(allowHdr = v) } }, stringResource(R.string.allow_hdr_detail))
    SliderSetting(stringResource(R.string.hdr_peak), p.hdrPeakNits, 400f..4000f, 1000f, { "${(it / 50).roundToInt() * 50} nits" }, { v -> onChange { it.copy(hdrPeakNits = v) } })

    Heading(stringResource(R.string.interpretation))
    val described = state.viewer.video?.matrix.orEmpty()
    ChoiceSetting(
        stringResource(R.string.matrix),
        listOf(null to stringResource(R.string.automatic), ColorMatrix.Bt709 to "BT.709", ColorMatrix.Bt601 to "BT.601", ColorMatrix.Bt2020 to "BT.2020"),
        p.matrix, { v -> onChange { it.copy(matrix = v) } },
        when {
            p.matrix != null || described.isEmpty() -> null
            state.viewer.video?.declared == true -> stringResource(R.string.matrix_declared, described)
            else -> stringResource(R.string.matrix_assumed, described)
        },
    )
    SwitchSetting(stringResource(R.string.full_range), p.fullRange, { v -> onChange { it.copy(fullRange = v) } }, stringResource(R.string.full_range_detail))
    SwitchSetting(stringResource(R.string.deinterlace), p.deinterlace, { v -> onChange { it.copy(deinterlace = v) } }, stringResource(R.string.deinterlace_detail))
}

@Composable
private fun layoutName(layout: StereoLayout) = stringResource(
    when (layout) {
        StereoLayout.Mono -> R.string.layout_mono
        StereoLayout.SideBySide -> R.string.layout_sbs
        StereoLayout.TopBottom -> R.string.layout_tb
    },
)

@Composable
private fun projectionName(projection: Projection) = stringResource(
    when (projection) {
        Projection.Flat -> R.string.projection_flat
        Projection.Vr180 -> R.string.projection_180
        Projection.Vr360 -> R.string.projection_360
    },
)

@Composable
private fun FormatTab(state: ScreenState, onChange: ((SourceSettings) -> SourceSettings) -> Unit) {
    val s = state.settings
    state.suggestion?.let { layout ->
        Notice(R.drawable.ic_stereo, stringResource(R.string.looks_3d), stringResource(R.string.looks_3d_detail, layoutName(layout))) {
            ActionButton(stringResource(R.string.show_3d)) { onChange { it.copy(layout = layout) } }
            TextButton({ onChange { it.copy(layout = StereoLayout.Mono) } }) { Text(stringResource(R.string.keep_2d)) }
        }
    }
    ChoiceSetting(
        stringResource(R.string.stereo_layout), listOf(null to stringResource(R.string.automatic)) + StereoLayout.entries.map { it to layoutName(it) },
        s.layout, { v -> onChange { it.copy(layout = v) } },
        if (s.layout == null) stringResource(R.string.shown_as, layoutName(state.layout)) else null,
    )
    if (state.layout != StereoLayout.Mono) {
        SwitchSetting(stringResource(R.string.swap_eyes), s.picture.swapEyes, { v -> onChange { it.copy(picture = it.picture.copy(swapEyes = v)) } }, stringResource(R.string.swap_eyes_detail))
    }
    ChoiceSetting(
        stringResource(R.string.projection), listOf(null to stringResource(R.string.automatic)) + Projection.entries.map { it to projectionName(it) },
        s.projection, { v -> onChange { it.copy(projection = v) } },
        if (s.projection == null) stringResource(R.string.shown_as, projectionName(state.projection)) else null,
    )
    Hint(stringResource(R.string.format_detail))
}

@Composable
private fun CutoutTab(state: ScreenState, onChange: ((CutoutSettings) -> CutoutSettings) -> Unit) {
    val c = state.settings.cutout
    Hint(stringResource(R.string.cutout_detail))
    SwitchSetting(
        stringResource(R.string.use_alpha), c.useAlpha, { v -> onChange { it.copy(useAlpha = v) } },
        stringResource(if (state.viewer.video?.alpha == true) R.string.has_alpha else R.string.has_no_alpha),
    )
    SwitchSetting(stringResource(R.string.key), c.key, { v -> onChange { it.copy(key = v) } }, stringResource(R.string.key_detail))
    if (!c.key) return
    val green = Triple(0f, 1f, 0f)
    val blue = Triple(0f, 0f, 1f)
    ChoiceSetting(
        stringResource(R.string.key_color), listOf(green to stringResource(R.string.green), blue to stringResource(R.string.blue)),
        Triple(c.red, c.green, c.blue), { (r, g, b) -> onChange { it.copy(red = r, green = g, blue = b) } },
    )
    val defaults = CutoutSettings()
    SliderSetting(stringResource(R.string.similarity), c.similarity, 0f..0.6f, defaults.similarity, ::percent, { v -> onChange { it.copy(similarity = v) } })
    SliderSetting(stringResource(R.string.softness), c.smoothness, 0f..0.4f, defaults.smoothness, ::percent, { v -> onChange { it.copy(smoothness = v) } })
    SliderSetting(stringResource(R.string.spill), c.spill, 0f..1f, defaults.spill, ::percent, { v -> onChange { it.copy(spill = v) } })
}

@Composable
private fun SoundTab(
    state: ScreenState,
    onChange: ((SourceSettings) -> SourceSettings) -> Unit,
    route: AudioRoute,
    onRoute: (AudioRoute) -> Unit,
) {
    val s = state.settings.sound
    fun change(edit: (SoundSettings) -> SoundSettings) = onChange { it.copy(sound = edit(it.sound)) }
    val channels = state.viewer.audio?.channels ?: 0
    state.viewer.audio?.let { Hint(it.summary()) } ?: Hint(stringResource(R.string.no_audio))
    SliderSetting(stringResource(R.string.volume), s.volume, 0f..1f, 1f, ::percent, { v -> change { it.copy(volume = v, muted = false) } })
    val pairs = (0 until maxOf(channels, 2) step 2).take(8).map { first ->
        val name = if (first + 1 < maxOf(channels, 2)) "${first + 1} + ${first + 2}" else "${first + 1}"
        (ChannelMode.Pair to first) to name
    }
    ChoiceSetting(
        stringResource(R.string.channels),
        listOf((ChannelMode.Auto to 0) to stringResource(R.string.automatic)) + pairs + listOf((ChannelMode.Sum to 0) to stringResource(R.string.channels_sum)),
        s.channelMode to (if (s.channelMode == ChannelMode.Pair) s.firstChannel else 0),
        { (mode, first) -> change { it.copy(channelMode = mode, firstChannel = first) } },
        stringResource(R.string.channels_detail),
    )
    SliderSetting(
        stringResource(R.string.audio_delay), state.settings.playback.audioDelayMs.toFloat(), 0f..500f, 0f, { "${it.roundToInt()} ms" },
        { v -> onChange { it.copy(playback = it.playback.copy(audioDelayMs = v.roundToInt())) } },
    )
    ChoiceSetting(
        stringResource(R.string.reference),
        listOf(LevelReference.Auto to stringResource(R.string.automatic), LevelReference.Smpte to "SMPTE", LevelReference.Ebu to "EBU", LevelReference.FullScale to stringResource(R.string.reference_full)),
        s.reference, { v -> change { it.copy(reference = v) } }, stringResource(R.string.reference_detail),
    )
    Heading(stringResource(R.string.for_all_sources))
    ChoiceSetting(
        stringResource(R.string.route), listOf(AudioRoute.Screen to stringResource(R.string.route_screen), AudioRoute.Direct to stringResource(R.string.route_direct)),
        route, onRoute, stringResource(R.string.route_detail),
    )
}

@Composable
private fun SignalTab(state: ScreenState, onWebControl: (String) -> Unit, onChange: ((PlaybackSettings) -> PlaybackSettings) -> Unit) {
    val p = state.settings.playback
    ChoiceSetting(
        stringResource(R.string.precision),
        listOf(Precision.Auto to stringResource(R.string.automatic), Precision.Best to stringResource(R.string.precision_best), Precision.Fastest to stringResource(R.string.precision_fastest)),
    if (state.viewer.webControl.isNotBlank()) {
        ActionButton(stringResource(R.string.web_control)) { onWebControl(state.viewer.webControl) }
    }
        p.precision, { v -> onChange { it.copy(precision = v) } },
        stringResource(if (state.viewer.reducedPrecision) R.string.precision_reduced else R.string.precision_detail),
    )
    SwitchSetting(stringResource(R.string.preview), p.preview, { v -> onChange { it.copy(preview = v) } }, stringResource(R.string.preview_detail))
    SwitchSetting(stringResource(R.string.smooth), p.smooth, { v -> onChange { it.copy(smooth = v) } }, stringResource(R.string.smooth_detail))
    Heading(stringResource(R.string.tally))
    Hint(stringResource(R.string.tally_detail))
    SwitchSetting(stringResource(R.string.tally_program), p.tallyProgram, { v -> onChange { it.copy(tallyProgram = v) } })
    SwitchSetting(stringResource(R.string.tally_preview), p.tallyPreview, { v -> onChange { it.copy(tallyPreview = v) } })
}
