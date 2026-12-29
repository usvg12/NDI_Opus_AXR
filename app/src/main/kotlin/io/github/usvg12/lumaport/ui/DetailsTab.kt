package io.github.usvg12.lumaport.ui

import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.FlowRow
import androidx.compose.foundation.layout.IntrinsicSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.width
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.ui.Modifier
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.dp
import io.github.usvg12.lumaport.R
import io.github.usvg12.lumaport.core.ScreenState
import io.github.usvg12.lumaport.engine.Percentiles
import io.github.usvg12.lumaport.engine.ViewerStats
import java.util.Locale

/** Unlike a nominal rate, a measured one always has the same number of digits, so that it does not jump about. */
private fun measured(fps: Double) = String.format(Locale.ROOT, "%.1f", fps)

private fun ms(value: Double) = String.format(Locale.ROOT, if (value < 10) "%.1f ms" else "%.0f ms", value)

@Composable
private fun spread(p: Percentiles) = stringResource(R.string.spread, ms(p.p50), ms(p.p95))

/** Measurements, for those who want to know exactly. */
@Composable
fun DetailsTab(state: ScreenState, stats: ViewerStats, outputLatencyMs: Double, outputUnderruns: Int, onCopyReport: () -> Unit) {
    val video = state.viewer.video
    Group(R.string.details_source) {
        Line(R.string.details_name, state.source.name.asName())
        if (video != null) {
            Line(R.string.details_format, video.summary())
            Line(R.string.details_samples, "${video.sampling}, ${video.bits}-bit (${video.pixel})")
            Line(R.string.details_color, listOf(video.matrix, video.transfer, video.primaries).joinToString(" / "))
        }
        state.viewer.audio?.let { Line(R.string.tab_sound, it.summary()) }
    }
    Group(R.string.details_reception) {
        Line(R.string.details_rate, stringResource(R.string.details_rate_value, measured(stats.receivedFps), measured(stats.shownFps)))
        Line(R.string.details_lost, String.format(Locale.ROOT, "%d (%.2f %%)", stats.dropped, stats.loss * 100))
        Line(R.string.details_jitter, spread(stats.jitterMs))
        Line(R.string.details_reconnects, "${state.viewer.reconnects}")
    }
    Group(R.string.details_delay) {
        Line(R.string.details_latency, spread(stats.latencyMs))
        Line(R.string.details_upload, spread(stats.uploadMs))
        Line(R.string.details_gpu, spread(stats.gpuMs))
        if (stats.pacingDelayMs > 0) Line(R.string.smooth, ms(stats.pacingDelayMs))
        Line(R.string.details_skipped, "${stats.superseded}")
    }
    Group(R.string.details_output) {
        val surface = stats.surface
        Line(R.string.details_surface, if (surface.width == 0) "–" else "${surface.width} × ${surface.height}, ${surface.bits}-bit ${surface.encoding}")
        Line(R.string.details_gpu_name, stats.gpu.ifBlank { "–" })
        if (stats.recoveries > 0) Line(R.string.details_recoveries, "${stats.recoveries}  ${stats.gpuError}")
    }
    Group(R.string.tab_sound) {
        val audio = stats.audio
        Line(R.string.details_buffer, ms(audio.bufferedMs))
        val output = if (audio.direct) audio.outputMs else outputLatencyMs
        Line(R.string.details_audio_output, if (output < 0) "–" else ms(output))
        Line(R.string.details_drift, String.format(Locale.ROOT, "%+.0f ppm", audio.ppm))
        Line(R.string.details_gaps, "${audio.underruns + if (audio.direct) audio.outputUnderruns else outputUnderruns.toLong()}")
    }
    ActionButton(stringResource(R.string.copy_report), onCopyReport)
    Hint(stringResource(R.string.copy_report_detail))
}

@Composable
private fun Group(title: Int, content: @Composable () -> Unit) = Column(verticalArrangement = Arrangement.spacedBy(6.dp)) {
    Heading(stringResource(title))
    content()
}

@Composable
private fun Line(label: Int, value: String) = FlowRow(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(16.dp)) {
    Text(stringResource(label), style = MaterialTheme.typography.bodyMedium, color = MaterialTheme.colorScheme.onSurfaceVariant)
    // Goes to the next line unless all of it fits.
    Text(value, Modifier.weight(1f).width(IntrinsicSize.Max), style = MaterialTheme.typography.bodyMedium.copy(fontFeatureSettings = "tnum"), textAlign = TextAlign.End)
}
