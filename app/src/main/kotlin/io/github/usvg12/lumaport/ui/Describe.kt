package io.github.usvg12.lumaport.ui

import android.text.BidiFormatter
import androidx.compose.runtime.Composable
import androidx.compose.ui.res.pluralStringResource
import androidx.compose.ui.res.stringResource
import io.github.usvg12.lumaport.R
import io.github.usvg12.lumaport.core.ScreenState
import io.github.usvg12.lumaport.engine.AudioInfo
import io.github.usvg12.lumaport.engine.PlayerState
import io.github.usvg12.lumaport.engine.Reception
import io.github.usvg12.lumaport.engine.RuntimeInfo
import io.github.usvg12.lumaport.engine.RuntimeStatus
import io.github.usvg12.lumaport.engine.VideoInfo
import java.util.Locale
import kotlin.math.roundToInt

/** 59.94, 50, 23.98. */
fun formatRate(fps: Double): String = String.format(Locale.ROOT, "%.2f", fps).trimEnd('0').trimEnd('.')

/** 0.5 as "50 %". */
fun percent(value: Float): String = "${(value * 100).roundToInt()} %"

/** 1920 × 1080p59.94, 1920 × 1080i25, or 1920 × 1080p if there is no steady rate. */
fun VideoInfo.summary(): String = "$width × $height${if (interlaced) "i" else "p"}${if (fps > 0) formatRate(fps) else ""}"

/** 2 channels, 48 kHz. */
@Composable
fun AudioInfo.summary(): String = pluralStringResource(R.plurals.audio_format, channels, channels, formatRate(rate / 1000.0))

/** For names from elsewhere. In Arabic or Hebrew they would otherwise change the order of what is next to them. */
fun String.asName(): String = BidiFormatter.getInstance(false).unicodeWrap(this)

/** What to say in place of a picture, or null while there is one. */
data class Message(val title: String, val detail: String = "", val busy: Boolean = false)

@Composable
fun messageFor(state: ScreenState): Message? {
    val name = state.source.channel.asName()
    return when (state.viewer.state) {
        PlayerState.Idle, PlayerState.Paused -> null
        PlayerState.Connecting -> Message(stringResource(R.string.connecting, name), stringResource(R.string.connecting_detail), busy = true)
        PlayerState.Reconnecting -> Message(stringResource(R.string.reconnecting, name), stringResource(R.string.reconnecting_detail), busy = true)
        PlayerState.Live, PlayerState.Stalled ->
            if (state.viewer.shown) null else Message(stringResource(R.string.waiting, name), stringResource(R.string.waiting_detail), busy = true)
        PlayerState.Failed ->
            if (state.viewer.error == "runtime") Message(stringResource(R.string.no_runtime_title), stringResource(R.string.no_runtime_short))
            else Message(stringResource(R.string.failed, name), stringResource(R.string.failed_detail))
    }
}

/** Something is less good than it could be, although there is a picture. */
@Composable
fun cautionFor(state: ScreenState): String? = when {
    !state.viewer.shown -> null
    state.viewer.state == PlayerState.Stalled -> stringResource(R.string.caution_still)
    state.viewer.reception == Reception.SlowNetwork -> stringResource(R.string.caution_network)
    state.viewer.reception == Reception.SlowDevice -> stringResource(R.string.caution_device)
    else -> null
}

/** Why there is no NDI, or null if there is. */
@Composable
fun problemWith(runtime: RuntimeInfo): Message? = when (runtime.status) {
    RuntimeStatus.Starting, RuntimeStatus.Ok -> null
    RuntimeStatus.NotFound -> Message(stringResource(R.string.no_runtime_title), stringResource(R.string.no_runtime))
    RuntimeStatus.NotLoadable, RuntimeStatus.NotNdi -> Message(stringResource(R.string.bad_runtime_title), stringResource(R.string.bad_runtime))
    RuntimeStatus.UnsupportedCpu -> Message(stringResource(R.string.unsupported_title), stringResource(R.string.unsupported))
    RuntimeStatus.InitializeFailed -> Message(stringResource(R.string.runtime_failed_title), stringResource(R.string.runtime_failed))
}
