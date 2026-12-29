package io.github.usvg12.lumaport.ui

import androidx.annotation.DrawableRes
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ColumnScope
import androidx.compose.foundation.layout.FlowRow
import androidx.compose.foundation.layout.FlowRowScope
import androidx.compose.foundation.layout.IntrinsicSize
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.relocation.BringIntoViewRequester
import androidx.compose.foundation.relocation.bringIntoViewRequester
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.selection.selectable
import androidx.compose.foundation.selection.selectableGroup
import androidx.compose.foundation.selection.toggleable
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.FilledTonalButton
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Slider
import androidx.compose.material3.SliderState
import androidx.compose.material3.Surface
import androidx.compose.material3.Switch
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.remember
import androidx.compose.runtime.withFrameNanos
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.res.painterResource
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.LiveRegionMode
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.liveRegion
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.semantics.stateDescription
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import io.github.usvg12.lumaport.R

/** Large enough to hit with a hand ray or a pinch, which is less precise than a finger. */
val TouchTarget = 56.dp

@Composable
fun Symbol(@DrawableRes icon: Int, modifier: Modifier = Modifier, size: Dp = 24.dp, tint: Color = MaterialTheme.colorScheme.onSurface) =
    Icon(painterResource(icon), contentDescription = null, modifier.size(size), tint)

/** An icon with its name written below it: in a headset there is no hovering over things to find out what they are. */
@Composable
fun Action(
    @DrawableRes icon: Int,
    label: String,
    onClick: () -> Unit,
    modifier: Modifier = Modifier,
    selected: Boolean = false,
    /** Wants to be noticed. */
    emphasized: Boolean = false,
) {
    val colors = MaterialTheme.colorScheme
    Column(
        modifier
            .clip(MaterialTheme.shapes.medium)
            .background(if (selected) colors.primaryContainer else Color.Transparent)
            .clickable(role = Role.Button, onClick = onClick)
            .widthIn(min = 60.dp)
            .heightIn(min = TouchTarget)
            .padding(horizontal = 6.dp, vertical = 8.dp),
        horizontalAlignment = Alignment.CenterHorizontally,
        verticalArrangement = Arrangement.spacedBy(4.dp, Alignment.CenterVertically),
    ) {
        val tint = if (selected || emphasized) colors.primary else colors.onSurface
        Symbol(icon, tint = tint)
        Text(label, style = MaterialTheme.typography.labelMedium, color = tint, maxLines = 1)
    }
}

@Composable
fun IconAction(@DrawableRes icon: Int, label: String, onClick: () -> Unit, modifier: Modifier = Modifier, tint: Color = MaterialTheme.colorScheme.onSurface) =
    IconButton(onClick, modifier.size(TouchTarget)) { Icon(painterResource(icon), contentDescription = label, tint = tint) }

/** The frame that all panels share: a title, a way to close it, and content that scrolls. */
@Composable
fun Pane(
    title: String,
    onClose: (() -> Unit)?,
    modifier: Modifier = Modifier,
    actions: @Composable () -> Unit = {},
    below: @Composable ColumnScope.() -> Unit = {},
    content: @Composable ColumnScope.() -> Unit,
) = Surface(modifier.fillMaxSize(), color = MaterialTheme.colorScheme.surface) {
    Column {
        Row(
            Modifier.fillMaxWidth().padding(start = 24.dp, end = 8.dp, top = 8.dp),
            verticalAlignment = Alignment.CenterVertically,
        ) {
            // Where there is no room for both, the actions go below the title.
            FlowRow(Modifier.weight(1f), itemVerticalAlignment = Alignment.CenterVertically) {
                Text(title, Modifier.weight(1f).width(IntrinsicSize.Max), style = MaterialTheme.typography.titleLarge, maxLines = 1, overflow = TextOverflow.Ellipsis)
                actions()
            }
            if (onClose != null) IconAction(R.drawable.ic_close, stringResource(R.string.close_panel), onClose)
            else Spacer(Modifier.heightIn(min = TouchTarget))
        }
        below()
        Column(
            Modifier.weight(1f).verticalScroll(rememberScrollState()).padding(horizontal = 24.dp, vertical = 12.dp),
            verticalArrangement = Arrangement.spacedBy(16.dp),
            content = content,
        )
    }
}

@Composable
fun Heading(text: String, modifier: Modifier = Modifier) =
    Text(text, modifier.padding(top = 8.dp), style = MaterialTheme.typography.titleSmall, color = MaterialTheme.colorScheme.primary)

@Composable
fun Hint(text: String, modifier: Modifier = Modifier) =
    Text(text, modifier, style = MaterialTheme.typography.bodyMedium, color = MaterialTheme.colorScheme.onSurfaceVariant)

/** A value between two bounds. One that is not at its default can be put back with a tap. */
@Composable
fun SliderSetting(
    label: String,
    value: Float,
    range: ClosedFloatingPointRange<Float>,
    default: Float,
    text: (Float) -> String,
    onChange: (Float) -> Unit,
    enabled: Boolean = true,
    onFinished: (() -> Unit)? = null,
) = Column {
    FlowRow(Modifier.fillMaxWidth(), itemVerticalAlignment = Alignment.CenterVertically) {
        Text(label, Modifier.weight(1f), style = MaterialTheme.typography.bodyLarge)
        Row(verticalAlignment = Alignment.CenterVertically) {
            Text(text(value), style = MaterialTheme.typography.bodyMedium, color = MaterialTheme.colorScheme.onSurfaceVariant)
            if (value != default) {
                Spacer(Modifier.width(8.dp))
                Text(
                    stringResource(R.string.reset),
                    Modifier.clip(CircleShape).clickable(role = Role.Button) { onChange(default) }.padding(horizontal = 10.dp, vertical = 6.dp),
                    style = MaterialTheme.typography.labelLarge,
                    color = MaterialTheme.colorScheme.primary,
                )
            }
        }
    }
    val described = text(value)
    ValueSlider(value.coerceIn(range), onChange, Modifier.semantics { contentDescription = label; stateDescription = described }, range, enabled, onFinished)
}

/** A slider for a value that is kept elsewhere. */
@Composable
fun ValueSlider(
    value: Float,
    onChange: (Float) -> Unit,
    modifier: Modifier = Modifier,
    range: ClosedFloatingPointRange<Float> = 0f..1f,
    enabled: Boolean = true,
    onFinished: (() -> Unit)? = null,
) {
    val state = remember(range) { SliderState(value, trackRange = range) }
    state.value = value
    Slider(state, onChange, modifier, enabled, onFinished)
}

@Composable
fun SwitchSetting(label: String, checked: Boolean, onChange: (Boolean) -> Unit, detail: String? = null, enabled: Boolean = true) = FlowRow(
    Modifier
        .fillMaxWidth()
        .clip(MaterialTheme.shapes.small)
        .toggleable(checked, enabled, Role.Switch, onValueChange = onChange)
        .heightIn(min = TouchTarget),
    verticalArrangement = Arrangement.Center,
    itemVerticalAlignment = Alignment.CenterVertically,
) {
    Column(Modifier.weight(1f).padding(end = 16.dp)) {
        Text(label, style = MaterialTheme.typography.bodyLarge)
        if (detail != null) Hint(detail)
    }
    Switch(checked, onCheckedChange = null, enabled = enabled)
}

/** Several things next to each other, or below each other where there is no room. */
@Composable
fun Buttons(modifier: Modifier = Modifier, content: @Composable FlowRowScope.() -> Unit) = FlowRow(
    modifier,
    horizontalArrangement = Arrangement.spacedBy(8.dp),
    verticalArrangement = Arrangement.spacedBy(8.dp),
    itemVerticalAlignment = Alignment.CenterVertically,
    content = content,
)

/** Something to do, in the size of the choices below. */
@Composable
fun ActionButton(text: String, onClick: () -> Unit) = FilledTonalButton(onClick, Modifier.heightIn(min = 48.dp)) { Text(text) }

/** One of a few. All of them are visible, so that choosing takes a single tap. */
@Composable
fun <T> ChoiceSetting(label: String?, options: List<Pair<T, String>>, selected: T, onSelect: (T) -> Unit, detail: String? = null) =
    Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
        if (label != null) Text(label, style = MaterialTheme.typography.bodyLarge)
        Buttons(Modifier.selectableGroup()) {
            for ((value, text) in options) {
                val chosen = value == selected
                val colors = MaterialTheme.colorScheme
                Box(
                    Modifier
                        .clip(CircleShape)
                        .background(if (chosen) colors.primary else colors.surfaceContainerHigh)
                        .selectable(chosen, role = Role.RadioButton) { onSelect(value) }
                        .heightIn(min = 48.dp)
                        .padding(horizontal = 18.dp),
                    contentAlignment = Alignment.Center,
                ) {
                    Text(text, style = MaterialTheme.typography.labelLarge, color = if (chosen) colors.onPrimary else colors.onSurface)
                }
            }
        }
        if (detail != null) Hint(detail)
    }

/** A short word on a coloured background. */
@Composable
fun Tag(text: String, background: Color, modifier: Modifier = Modifier, color: Color = Color.White) = Text(
    text,
    modifier.clip(MaterialTheme.shapes.extraSmall).background(background).padding(horizontal = 8.dp, vertical = 3.dp),
    style = MaterialTheme.typography.labelMedium,
    fontWeight = FontWeight.SemiBold,
    color = color,
    maxLines = 1,
)

/** Something the user needs to know, perhaps with something they can do about it. */
@Composable
fun Notice(@DrawableRes icon: Int, title: String, text: String, modifier: Modifier = Modifier, actions: @Composable FlowRowScope.() -> Unit = {}) = Surface(
    modifier.fillMaxWidth(), shape = MaterialTheme.shapes.medium, color = MaterialTheme.colorScheme.surfaceContainerHigh,
) {
    Column(Modifier.padding(20.dp), verticalArrangement = Arrangement.spacedBy(10.dp)) {
        Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(12.dp)) {
            Symbol(icon, tint = MaterialTheme.colorScheme.primary)
            Text(title, style = MaterialTheme.typography.titleMedium)
        }
        Hint(text)
        Buttons(content = actions)
    }
}

/** What came of something the user has just done. It moves to where they can see it, and screen readers say it at once. */
@Composable
fun Outcome(text: String, modifier: Modifier = Modifier) {
    val view = remember { BringIntoViewRequester() }
    LaunchedEffect(text) {
        withFrameNanos {}  // Before the first frame it is nowhere.
        view.bringIntoView()
    }
    Text(
        text,
        modifier.bringIntoViewRequester(view).semantics { liveRegion = LiveRegionMode.Polite },
        style = MaterialTheme.typography.bodyLarge,
    )
}

@Composable
fun Centered(text: String, modifier: Modifier = Modifier) =
    Text(text, modifier, textAlign = TextAlign.Center, style = MaterialTheme.typography.bodyLarge)
