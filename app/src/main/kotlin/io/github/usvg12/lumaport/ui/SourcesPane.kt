package io.github.usvg12.lumaport.ui

import androidx.annotation.DrawableRes
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.text.KeyboardActions
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.material3.Button
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.heading
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.input.ImeAction
import androidx.compose.ui.text.input.KeyboardType
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import io.github.usvg12.lumaport.R
import io.github.usvg12.lumaport.engine.EngineState
import io.github.usvg12.lumaport.engine.NdiSource
import io.github.usvg12.lumaport.engine.RuntimeStatus

/** Pictures made by the app itself: something to look at without any NDI source, and to check settings with. */
enum class BuiltInPicture(val url: String, val title: Int, val detail: Int) {
    Motion("test:motion", R.string.pattern_motion, R.string.pattern_motion_detail),
    Stereo("test:stereo", R.string.pattern_stereo, R.string.pattern_stereo_detail),
    Cutout("test:cutout", R.string.pattern_cutout, R.string.pattern_cutout_detail),
    Hdr("test:hdr", R.string.pattern_hdr, R.string.pattern_hdr_detail),
}

/** What there is to watch. */
@Composable
fun SourcesPane(
    state: EngineState,
    /** Names of the sources that are open. */
    open: Set<String>,
    onOpen: (source: NdiSource, onNewScreen: Boolean) -> Unit,
    /** There is room for another screen beside the ones that are open. */
    canAdd: Boolean,
    onRefresh: () -> Unit,
    onImport: () -> Unit,
    /** What became of the last attempt. */
    importResult: String?,
    onAddAddress: (String) -> Unit,
    onOpenLink: (String) -> Unit,
    onApp: () -> Unit,
    onClose: (() -> Unit)?,
    modifier: Modifier = Modifier,
) = Pane(
    stringResource(R.string.sources), onClose, modifier,
    actions = {
        IconAction(R.drawable.ic_refresh, stringResource(R.string.refresh), onRefresh)
        IconAction(R.drawable.ic_settings, stringResource(R.string.app_settings), onApp)
    },
) {
    val problem = problemWith(state.runtime)
    if (problem != null) {
        Notice(R.drawable.ic_warning, problem.title, problem.detail) {
            Button(onImport) { Text(stringResource(R.string.import_runtime)) }
            NdiLink(onOpenLink)
        }
        if (importResult != null) Text(importResult, style = MaterialTheme.typography.bodyLarge)
        if (state.runtime.detail.isNotBlank() && state.runtime.status != RuntimeStatus.NotFound) Hint(state.runtime.detail)
    } else if (state.sources.isEmpty()) {
        Searching(onAddAddress)
    }

    for ((host, sources) in state.sources.byHost()) {
        Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
            if (host.isNotEmpty()) GroupTitle(R.drawable.ic_computer, host.asName())
            for (source in sources) {
                SourceRow(R.drawable.ic_sources, source.channel.asName(), null, source.name in open, canAdd, { onOpen(source, false) }, { onOpen(source, true) })
            }
        }
    }

    Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
        GroupTitle(R.drawable.ic_pattern, stringResource(R.string.built_in))
        for (picture in BuiltInPicture.entries) {
            val source = NdiSource(stringResource(picture.title), picture.url)
            SourceRow(R.drawable.ic_pattern, source.name, stringResource(picture.detail), source.name in open, canAdd, { onOpen(source, false) }, { onOpen(source, true) })
        }
    }
    if (problem == null) {
        if (state.sources.isNotEmpty()) AddAddress(onAddAddress)
        NdiLink(onOpenLink)
    }
    Spacer(Modifier.size(4.dp))
}

/** Capitals only matter where nothing else makes a difference. */
private val alphabetical = String.CASE_INSENSITIVE_ORDER.then(naturalOrder())

/** Every computer with its sources, in an order that does not depend on which was found first. */
fun List<NdiSource>.byHost(): Map<String, List<NdiSource>> =
    sortedWith(compareBy(alphabetical, NdiSource::host).thenBy(alphabetical, NdiSource::channel)).groupBy { it.host }

/** The terms of the NDI library ask for this wherever NDI is used. */
@Composable
fun NdiLink(onOpen: (String) -> Unit) = TextButton({ onOpen("https://ndi.video") }) { Text(stringResource(R.string.ndi_link)) }

@Composable
private fun GroupTitle(@DrawableRes icon: Int, text: String) = Row(
    Modifier.padding(top = 4.dp).semantics { heading() },
    verticalAlignment = Alignment.CenterVertically,
    horizontalArrangement = Arrangement.spacedBy(10.dp),
) {
    Symbol(icon, size = 18.dp, tint = MaterialTheme.colorScheme.onSurfaceVariant)
    Text(text, style = MaterialTheme.typography.titleSmall, color = MaterialTheme.colorScheme.onSurfaceVariant, maxLines = 1, overflow = TextOverflow.Ellipsis)
}

@Composable
private fun SourceRow(
    @DrawableRes icon: Int,
    title: String,
    detail: String?,
    isOpen: Boolean,
    canAdd: Boolean,
    onOpen: () -> Unit,
    onAdd: () -> Unit,
) {
    val colors = MaterialTheme.colorScheme
    Row(
        Modifier
            .fillMaxWidth()
            .clip(MaterialTheme.shapes.medium)
            .background(if (isOpen) colors.primaryContainer else colors.surfaceContainerHigh)
            .clickable(role = Role.Button, onClick = onOpen)
            .heightIn(min = 64.dp)
            .padding(start = 16.dp, end = 4.dp, top = 4.dp, bottom = 4.dp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        Symbol(if (isOpen) R.drawable.ic_check else icon, tint = if (isOpen) colors.primary else colors.onSurfaceVariant)
        Spacer(Modifier.width(16.dp))
        Column(Modifier.weight(1f)) {
            Text(title, style = MaterialTheme.typography.titleMedium, maxLines = 1, overflow = TextOverflow.Ellipsis)
            if (detail != null) Hint(detail)
        }
        if (canAdd && !isOpen) IconAction(R.drawable.ic_add_screen, stringResource(R.string.open_beside, title), onAdd)
        else Spacer(Modifier.width(12.dp))
    }
}

@Composable
private fun Searching(onAddAddress: (String) -> Unit) = Column(verticalArrangement = Arrangement.spacedBy(16.dp)) {
    Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(16.dp)) {
        CircularProgressIndicator(Modifier.size(24.dp), strokeWidth = 2.5.dp)
        Text(stringResource(R.string.searching), style = MaterialTheme.typography.titleMedium)
    }
    Hint(stringResource(R.string.searching_detail))
    AddAddress(onAddAddress)
}

/** For networks where discovery does not get through: ask a computer directly. */
@Composable
fun AddAddress(onAdd: (String) -> Unit) {
    var address by rememberSaveable { mutableStateOf("") }
    val valid = isAddress(address)
    fun submit() {
        if (!valid) return
        onAdd(address.trim())
        address = ""
    }
    Row(verticalAlignment = Alignment.CenterVertically) {
        OutlinedTextField(
            address, { address = it },
            Modifier.weight(1f),
            label = { Text(stringResource(R.string.add_address)) },
            placeholder = { Text("192.168.1.20") },
            singleLine = true,
            shape = MaterialTheme.shapes.medium,
            keyboardOptions = KeyboardOptions(keyboardType = KeyboardType.Uri, imeAction = ImeAction.Done, autoCorrectEnabled = false),
            keyboardActions = KeyboardActions(onDone = { submit() }),
        )
        Box(Modifier.padding(start = 4.dp, top = 8.dp).clip(CircleShape)) {
            IconAction(R.drawable.ic_add, stringResource(R.string.add), ::submit, tint = if (valid) MaterialTheme.colorScheme.primary else MaterialTheme.colorScheme.outline)
        }
    }
}

/** An IPv4 or IPv6 address, or a host name. */
fun isAddress(text: String): Boolean {
    val address = text.trim()
    if (address.isEmpty() || address.length > 253) return false
    if (address.all { it.isDigit() || it == '.' }) {
        val parts = address.split('.')
        return parts.size == 4 && parts.all { it.length in 1..3 && it.toInt() <= 255 }
    }
    if (':' in address) return address.count { it == ':' } >= 2 && address.all { it.isLetterOrDigit() || it in ":.%" }
    return address.split('.').all { part -> part.isNotEmpty() && part.all { it.isLetterOrDigit() || it == '-' } && !part.startsWith('-') && !part.endsWith('-') }
}
