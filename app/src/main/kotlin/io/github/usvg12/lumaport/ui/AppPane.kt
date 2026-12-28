package io.github.usvg12.lumaport.ui

import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.text.KeyboardActions
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.material3.Button
import androidx.compose.material3.FilledTonalButton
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
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.input.ImeAction
import androidx.compose.ui.text.input.KeyboardType
import io.github.usvg12.lumaport.BuildConfig
import io.github.usvg12.lumaport.R
import io.github.usvg12.lumaport.core.AppSettings
import io.github.usvg12.lumaport.engine.NetworkSettings
import io.github.usvg12.lumaport.engine.RuntimeInfo

/** Settings that are not about any one source. */
@Composable
fun AppPane(
    settings: AppSettings,
    onChange: ((AppSettings) -> AppSettings) -> Unit,
    runtime: RuntimeInfo,
    hasImported: Boolean,
    onImport: () -> Unit,
    /** What became of the last attempt. */
    importResult: String?,
    onRemoveImported: () -> Unit,
    onOpenLink: (String) -> Unit,
    onBack: () -> Unit,
    modifier: Modifier = Modifier,
) = Pane(stringResource(R.string.app_settings), onBack, modifier) {
    val network = settings.network
    fun change(edit: (NetworkSettings) -> NetworkSettings) = onChange { it.copy(network = edit(it.network)) }

    Heading(stringResource(R.string.finding_sources))
    val addresses = network.extraIps.split(',').map { it.trim() }.filter { it.isNotEmpty() }
    if (addresses.isEmpty()) Hint(stringResource(R.string.addresses_detail))
    for (address in addresses) {
        Row(verticalAlignment = Alignment.CenterVertically) {
            Text(address, Modifier.weight(1f), style = MaterialTheme.typography.bodyLarge)
            IconAction(R.drawable.ic_delete, stringResource(R.string.remove, address), { change { it.copy(extraIps = (addresses - address).joinToString(",")) } })
        }
    }
    AddAddress { address -> change { it.withAddress(address) } }
    TextSetting(stringResource(R.string.discovery_servers), network.discoveryServers, stringResource(R.string.discovery_servers_detail)) { v -> change { it.copy(discoveryServers = v) } }
    TextSetting(stringResource(R.string.groups), network.groups, stringResource(R.string.groups_detail)) { v -> change { it.copy(groups = v) } }
    SwitchSetting(stringResource(R.string.multicast), network.allowMulticast, { v -> change { it.copy(allowMulticast = v) } }, stringResource(R.string.multicast_detail))
    SwitchSetting(stringResource(R.string.local_sources), network.showLocalSources, { v -> change { it.copy(showLocalSources = v) } })

    Heading(stringResource(R.string.playback))
    SwitchSetting(stringResource(R.string.hide_controls), settings.hideControls, { v -> onChange { it.copy(hideControls = v) } }, stringResource(R.string.hide_controls_detail))
    SwitchSetting(stringResource(R.string.detect_format), settings.detectFormat, { v -> onChange { it.copy(detectFormat = v) } }, stringResource(R.string.detect_format_detail))

    Heading(stringResource(R.string.runtime))
    val problem = problemWith(runtime)
    if (problem != null) Hint(problem.detail)
    if (runtime.version.isNotEmpty()) Hint(runtime.version)
    if (runtime.detail.isNotEmpty()) Hint(runtime.detail)
    if (importResult != null) Text(importResult, style = MaterialTheme.typography.bodyLarge)
    Row {
        if (problem != null) Button(onImport) { Text(stringResource(R.string.import_runtime)) }
        else FilledTonalButton(onImport) { Text(stringResource(R.string.import_other_runtime)) }
        if (hasImported) TextButton(onRemoveImported) { Text(stringResource(R.string.remove_runtime)) }
    }

    Heading(stringResource(R.string.about))
    Hint(stringResource(R.string.about_app, BuildConfig.VERSION_NAME))
    Hint(stringResource(R.string.about_ndi))
    TextButton({ onOpenLink("https://ndi.video") }) { Text("ndi.video") }
}

fun NetworkSettings.withAddress(address: String): NetworkSettings {
    val known = extraIps.split(',').map { it.trim() }.filter { it.isNotEmpty() }
    return copy(extraIps = (known + address.trim()).distinct().joinToString(","))
}

/** Takes effect when confirmed, because applying it means starting the search anew. */
@Composable
private fun TextSetting(label: String, value: String, detail: String, onChange: (String) -> Unit) {
    var text by rememberSaveable(value) { mutableStateOf(value) }
    OutlinedTextField(
        text, { text = it },
        Modifier.fillMaxWidth(),
        label = { Text(label) },
        supportingText = { Text(detail) },
        singleLine = true,
        shape = MaterialTheme.shapes.medium,
        trailingIcon = if (text.trim() == value) null else ({ TextButton({ onChange(text.trim()) }) { Text(stringResource(R.string.apply)) } }),
        keyboardOptions = KeyboardOptions(keyboardType = KeyboardType.Uri, imeAction = ImeAction.Done, autoCorrectEnabled = false),
        keyboardActions = KeyboardActions(onDone = { onChange(text.trim()) }),
    )
}
