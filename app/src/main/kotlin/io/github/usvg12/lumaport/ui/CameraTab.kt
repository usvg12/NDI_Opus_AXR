package io.github.usvg12.lumaport.ui

import androidx.compose.foundation.Canvas
import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.awaitFirstDown
import androidx.compose.foundation.gestures.drag
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.FlowRow
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.size
import androidx.compose.material3.FilledTonalButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.unit.dp
import io.github.usvg12.lumaport.R
import io.github.usvg12.lumaport.core.ScreenState
import io.github.usvg12.lumaport.engine.PtzCommand
import kotlin.math.abs
import kotlin.math.sign

/** Remote control for a camera that can be moved over the network. */
@Composable
fun CameraTab(state: ScreenState, onCommand: (PtzCommand) -> Unit, onWebControl: (String) -> Unit) {
    if (!state.viewer.ptz) {
        Hint(stringResource(R.string.no_ptz))
        return
    }
    Column(Modifier.fillMaxWidth(), horizontalAlignment = Alignment.CenterHorizontally) {
        Joystick(stringResource(R.string.joystick), Modifier.size(220.dp)) { x, y -> onCommand(PtzCommand.PanTilt(-x, -y)) }
    }
    SpringSlider(stringResource(R.string.zoom)) { onCommand(PtzCommand.Zoom(it)) }
    SpringSlider(stringResource(R.string.focus)) { onCommand(PtzCommand.Focus(it)) }
    FlowRow(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
        FilledTonalButton({ onCommand(PtzCommand.AutoFocus) }) { Text(stringResource(R.string.auto_focus)) }
        FilledTonalButton({ onCommand(PtzCommand.AutoExposure) }) { Text(stringResource(R.string.auto_exposure)) }
        FilledTonalButton({ onCommand(PtzCommand.AutoWhiteBalance) }) { Text(stringResource(R.string.auto_white)) }
    }

    var storing by remember { mutableStateOf(false) }
    Heading(stringResource(R.string.presets))
    FlowRow(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
        for (number in 0..7) {
            FilledTonalButton({
                onCommand(if (storing) PtzCommand.StorePreset(number) else PtzCommand.RecallPreset(number))
                storing = false
            }) { Text("${number + 1}") }
        }
    }
    SwitchSetting(stringResource(R.string.store_preset), storing, { storing = it }, stringResource(if (storing) R.string.store_preset_now else R.string.store_preset_detail))

    if (state.viewer.webControl.isNotBlank()) {
        FilledTonalButton({ onWebControl(state.viewer.webControl) }) { Text(stringResource(R.string.web_control)) }
    }
}

/** Fine control around the middle, full speed at the edge. */
private fun shape(value: Float) = value * abs(value)

/** Reports -1..1 in both directions (right and down are positive) while held, and 0, 0 once let go. */
@Composable
private fun Joystick(description: String, modifier: Modifier, onMove: (Float, Float) -> Unit) {
    var knob by remember { mutableStateOf(Offset.Zero) }
    val move by rememberUpdatedState(onMove)
    val colors = MaterialTheme.colorScheme
    Canvas(
        modifier.semantics { contentDescription = description }.pointerInput(Unit) {
            fun follow(position: Offset) {
                val radius = size.width / 2f
                val from = Offset((position.x - radius) / radius, (position.y - size.height / 2f) / radius)
                val limited = if (from.getDistance() > 1) from / from.getDistance() else from
                if (limited == knob) return
                knob = limited
                move(shape(limited.x), shape(limited.y))
            }
            awaitEachGesture {
                try {
                    val down = awaitFirstDown()
                    follow(down.position)
                    drag(down.id) { change ->
                        change.consume()
                        follow(change.position)
                    }
                } finally {
                    // However the gesture ends, the camera must not keep moving.
                    if (knob != Offset.Zero) {
                        knob = Offset.Zero
                        move(0f, 0f)
                    }
                }
            }
        },
    ) {
        val radius = size.minDimension / 2
        drawCircle(colors.surfaceContainerHigh, radius)
        drawCircle(colors.outlineVariant, radius * 0.5f, style = Stroke(1.dp.toPx()))
        drawLine(colors.outlineVariant, Offset(center.x - radius, center.y), Offset(center.x + radius, center.y), 1.dp.toPx())
        drawLine(colors.outlineVariant, Offset(center.x, center.y - radius), Offset(center.x, center.y + radius), 1.dp.toPx())
        val reach = radius - 30.dp.toPx()
        drawCircle(colors.primary, 28.dp.toPx(), center + knob * reach)
    }
}

/** A slider that returns to the middle when let go. */
@Composable
private fun SpringSlider(label: String, onMove: (Float) -> Unit) {
    var position by remember { mutableFloatStateOf(0f) }
    val move by rememberUpdatedState(onMove)
    // The panel may be closed while the slider is held. The camera must not go on without anyone at the controls.
    DisposableEffect(Unit) { onDispose { if (position != 0f) move(0f) } }
    Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(16.dp)) {
        Text(label, Modifier.weight(0.3f), style = MaterialTheme.typography.bodyLarge)
        ValueSlider(
            position,
            {
                // A small dead zone makes it possible to stand still while holding on.
                position = it
                move(if (abs(it) < 0.05f) 0f else sign(it) * it * it)
            },
            Modifier.weight(0.7f).semantics { contentDescription = label },
            range = -1f..1f,
            onFinished = {
                position = 0f
                move(0f)
            },
        )
    }
}
