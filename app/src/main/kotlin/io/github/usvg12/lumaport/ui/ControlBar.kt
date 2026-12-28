package io.github.usvg12.lumaport.ui

import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.FlowRow
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.layout.onSizeChanged
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.clearAndSetSemantics
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.semantics.stateDescription
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import io.github.usvg12.lumaport.R
import io.github.usvg12.lumaport.core.ScreenState
import io.github.usvg12.lumaport.core.SourceSettings
import io.github.usvg12.lumaport.engine.PlayerState

/** Which panel is open besides the picture. */
enum class Panel { Sources, Adjust, Place, App }

/** What is on, and everything that is needed often. Lives below the picture. */
@Composable
fun ControlBar(
    state: ScreenState,
    open: Panel?,
    onPanel: (Panel?) -> Unit,
    onChange: ((SourceSettings) -> SourceSettings) -> Unit,
    onClose: () -> Unit,
    modifier: Modifier = Modifier,
    /** The sound is off because of another app. */
    interrupted: Boolean = false,
    onReclaimSound: () -> Unit = {},
    /** Placing screens in the room only makes sense where there is one. */
    spatial: Boolean = false,
    onToggleSpace: (() -> Unit)? = null,
    /** The picture looks like 3D, and somebody should decide whether it is. */
    onSuggestion: () -> Unit = {},
    /** How high it has to be to show everything: with large text it takes more than one line. */
    onHeight: (Dp) -> Unit = {},
) = Surface(modifier, shape = MaterialTheme.shapes.large, color = MaterialTheme.colorScheme.surface.copy(alpha = 0.94f)) {
    fun toggle(panel: Panel) = onPanel(if (open == panel) null else panel)
    val density = LocalDensity.current
    BoxWithConstraints(contentAlignment = Alignment.Center) {
        // Where the slider does not fit, the one among the sound settings has to do.
        val roomy = maxWidth >= 520.dp
        FlowRow(
            // Without room to scroll, a line that does not fit would be left out.
            Modifier.verticalScroll(rememberScrollState()).onSizeChanged { onHeight(with(density) { it.height.toDp() }) }.fillMaxWidth().padding(8.dp),
            horizontalArrangement = Arrangement.spacedBy(4.dp),
            itemVerticalAlignment = Alignment.CenterVertically,
        ) {
            NowShowing(state, Modifier.weight(1f).widthIn(min = 160.dp * density.fontScale).clickable(role = Role.Button) { toggle(Panel.Sources) })
            FlowRow(itemVerticalAlignment = Alignment.CenterVertically) {
                if (state.suggestion != null) Action(R.drawable.ic_stereo, stringResource(R.string.suggest_3d), onSuggestion, emphasized = true)
                Volume(state, interrupted, onReclaimSound, onChange, slider = roomy)
                Action(R.drawable.ic_sources, stringResource(R.string.sources), { toggle(Panel.Sources) }, selected = open == Panel.Sources)
                Action(R.drawable.ic_tune, stringResource(R.string.adjust), { toggle(Panel.Adjust) }, selected = open == Panel.Adjust)
                if (spatial) Action(R.drawable.ic_size, stringResource(R.string.place), { toggle(Panel.Place) }, selected = open == Panel.Place)
                if (onToggleSpace != null) {
                    if (spatial) Action(R.drawable.ic_home_space, stringResource(R.string.home_space), onToggleSpace)
                    else Action(R.drawable.ic_full_space, stringResource(R.string.full_space), onToggleSpace)
                }
                Action(R.drawable.ic_close, stringResource(R.string.close), onClose)
            }
        }
    }
}

/** The name of the source, its format, and whether all is well. */
@Composable
private fun NowShowing(state: ScreenState, modifier: Modifier = Modifier) = Column(
    modifier.clip(MaterialTheme.shapes.medium).heightIn(min = TouchTarget).padding(horizontal = 12.dp, vertical = 6.dp),
    verticalArrangement = Arrangement.spacedBy(4.dp, Alignment.CenterVertically),
) {
    val viewer = state.viewer
    val caution = cautionFor(state)
    Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(10.dp)) {
        val light = when {
            viewer.state == PlayerState.Failed -> MaterialTheme.colorScheme.error
            caution != null || viewer.state == PlayerState.Reconnecting -> Signal.Caution
            viewer.shown -> Signal.Live
            else -> MaterialTheme.colorScheme.outline
        }
        Box(Modifier.size(10.dp).background(light, CircleShape))
        Text(state.source.channel.asName(), Modifier.weight(1f, fill = false), style = MaterialTheme.typography.titleMedium, maxLines = 1, overflow = TextOverflow.Ellipsis)
        if (viewer.onProgram) Tag(stringResource(R.string.on_program), Signal.Program)
        else if (viewer.onPreview) Tag(stringResource(R.string.on_preview), Signal.Preview)
        if (viewer.video?.hdr == true) Tag("HDR", MaterialTheme.colorScheme.surfaceContainerHighest)
    }
    val news = caution ?: messageFor(state)?.title
    if (news != null) {
        Detail(news, color = if (caution != null) Signal.Caution else MaterialTheme.colorScheme.onSurfaceVariant)
    } else Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
        val host = state.source.host
        val video = viewer.video?.takeIf { viewer.shown }
        // A long name gives way to the format.
        if (host.isNotBlank()) Detail(host.asName(), Modifier.weight(1f, fill = false))
        if (host.isNotBlank() && video != null) Detail("·", Modifier.clearAndSetSemantics {})
        if (video != null) Detail(video.summary())
    }
}

@Composable
private fun Detail(text: String, modifier: Modifier = Modifier, color: Color = MaterialTheme.colorScheme.onSurfaceVariant) =
    Text(text, modifier, color, maxLines = 1, overflow = TextOverflow.Ellipsis, style = MaterialTheme.typography.bodyMedium)

@Composable
private fun Volume(
    state: ScreenState,
    interrupted: Boolean,
    onReclaim: () -> Unit,
    onChange: ((SourceSettings) -> SourceSettings) -> Unit,
    slider: Boolean,
) = Row(verticalAlignment = Alignment.CenterVertically) {
    val sound = state.settings.sound
    val silent = sound.muted || sound.volume == 0f || interrupted
    val label = stringResource(
        when {
            interrupted -> R.string.sound_reclaim
            silent -> R.string.unmute
            else -> R.string.mute
        },
    )
    IconAction(if (silent) R.drawable.ic_volume_off else R.drawable.ic_volume, label, onClick = {
        if (interrupted) onReclaim()
        else onChange { it.copy(sound = it.sound.copy(muted = !silent, volume = if (it.sound.volume == 0f) 1f else it.sound.volume)) }
    }, tint = if (silent) Signal.Caution else MaterialTheme.colorScheme.onSurface)
    val description = stringResource(R.string.volume)
    val volume = if (silent) 0f else sound.volume.coerceIn(0f, 1f)
    if (slider) ValueSlider(
        volume,
        { v -> onChange { it.copy(sound = it.sound.copy(volume = v, muted = false)) } },
        Modifier.padding(end = 12.dp).width(112.dp).semantics { contentDescription = description; stateDescription = percent(volume) },
    )
}

/** Shown instead of the picture while there is none. */
@Composable
fun MessageCard(message: Message, modifier: Modifier = Modifier) = Column(
    modifier.verticalScroll(rememberScrollState()).padding(24.dp),
    horizontalAlignment = Alignment.CenterHorizontally,
    verticalArrangement = Arrangement.spacedBy(12.dp),
) {
    if (message.busy) CircularProgressIndicator(Modifier.size(36.dp), strokeWidth = 3.dp)
    else Symbol(R.drawable.ic_warning, size = 36.dp, tint = MaterialTheme.colorScheme.primary)
    Text(message.title, style = MaterialTheme.typography.titleLarge, color = Color.White, textAlign = TextAlign.Center)
    if (message.detail.isNotEmpty()) Centered(message.detail, Modifier.widthIn(max = 460.dp))
}
