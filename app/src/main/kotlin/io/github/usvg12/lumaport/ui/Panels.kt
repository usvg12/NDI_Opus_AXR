package io.github.usvg12.lumaport.ui

import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.key
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import io.github.usvg12.lumaport.core.Receiver
import io.github.usvg12.lumaport.core.Screen
import io.github.usvg12.lumaport.engine.Projection
import io.github.usvg12.lumaport.engine.ViewerStats
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext

/** One of the panels, connected to everything it shows and changes. [canClose]: there is something else to look at. */
@Composable
fun PanelContent(panel: Panel, receiver: Receiver, ui: UiState, actions: Actions, spatial: Boolean, canClose: Boolean, modifier: Modifier = Modifier) {
    val stage by receiver.stage.state.collectAsStateWithLifecycle()
    val screen = stage.selected
    when {
        panel == Panel.App -> App(receiver, ui, actions, modifier)
        panel == Panel.Sources || screen == null -> Sources(receiver, ui, actions, spatial, canClose, modifier)
        panel == Panel.Adjust -> Adjust(screen, receiver, ui, actions, modifier)
        else -> Place(screen, receiver, ui, actions, modifier)
    }
}

@Composable
private fun Sources(receiver: Receiver, ui: UiState, actions: Actions, spatial: Boolean, canClose: Boolean, modifier: Modifier) {
    val stage by receiver.stage.state.collectAsStateWithLifecycle()
    val engine by receiver.engine.state.collectAsStateWithLifecycle()
    val scope = rememberCoroutineScope()
    SourcesPane(
        state = engine,
        open = stage.screens.map { key(it.id) { it.state.collectAsStateWithLifecycle().value.source.name } }.toSet(),
        onOpen = { source, onNewScreen ->
            receiver.stage.open(source, onNewScreen)
            ui.open(null)
        },
        // One window shows one screen.
        canAdd = spatial && stage.screens.isNotEmpty() && receiver.stage.canAdd,
        onRefresh = { scope.launch { receiver.engine.setDiscovering(true) } },
        onImport = actions.importLibrary,
        importResult = ui.importResult,
        onAddAddress = { address -> receiver.store.update { it.copy(network = it.network.withAddress(address)) } },
        onOpenLink = actions.openLink,
        onApp = { ui.open(Panel.App) },
        onClose = if (canClose) ({ ui.open(null) }) else null,
        modifier = modifier,
    )
}

@Composable
private fun Adjust(screen: Screen, receiver: Receiver, ui: UiState, actions: Actions, modifier: Modifier) {
    val state by screen.state.collectAsStateWithLifecycle()
    val settings by receiver.store.settings.collectAsStateWithLifecycle()
    // The camera tab goes away with the camera.
    val tab = ui.tab.takeIf { it != AdjustTab.Camera || state.viewer.ptz } ?: AdjustTab.Picture
    AdjustPane(
        state = state,
        tab = tab,
        onTab = { ui.tab = it },
        onChange = screen::change,
        audioRoute = settings.audioRoute,
        onAudioRoute = { route -> receiver.store.update { it.copy(audioRoute = route) } },
        onPtz = { screen.viewer.send(it) },
        onWebControl = actions.openLink,
        onClose = { ui.open(null) },
        modifier = modifier,
    ) {
        var stats by remember(screen) { mutableStateOf(ViewerStats()) }
        LaunchedEffect(screen) {
            while (true) {
                stats = withContext(Dispatchers.Default) { screen.viewer.stats() }
                delay(500)
            }
        }
        DetailsTab(state, stats, receiver.sound.outputLatencyMs, receiver.sound.outputUnderruns, actions.copyReport)
    }
}

@Composable
private fun Place(screen: Screen, receiver: Receiver, ui: UiState, actions: Actions, modifier: Modifier) {
    val state by screen.state.collectAsStateWithLifecycle()
    val width by screen.widthDp.collectAsStateWithLifecycle()
    val settings by receiver.store.settings.collectAsStateWithLifecycle()
    PlacePane(
        widthDp = width,
        onWidth = { screen.widthDp.value = it },
        nativeWidthDp = state.nativeWidthDp,
        onRecenter = ui::recenter,
        follow = ui.following,
        followRefused = ui.trackingRefused,
        onFollow = actions.follow,
        surroundings = settings.surroundings,
        onSurroundings = { surroundings -> receiver.store.update { it.copy(surroundings = surroundings) } },
        immersive = state.projection != Projection.Flat,
        onClose = { ui.open(null) },
        modifier = modifier,
    )
}

@Composable
private fun App(receiver: Receiver, ui: UiState, actions: Actions, modifier: Modifier) {
    val settings by receiver.store.settings.collectAsStateWithLifecycle()
    val engine by receiver.engine.state.collectAsStateWithLifecycle()
    val changes by receiver.library.changes.collectAsStateWithLifecycle()
    var hasImported by remember { mutableStateOf(false) }
    LaunchedEffect(changes) { hasImported = withContext(Dispatchers.IO) { receiver.library.hasImported() } }
    val scope = rememberCoroutineScope()
    AppPane(
        settings = settings,
        onChange = receiver.store::update,
        runtime = engine.runtime,
        hasImported = hasImported,
        onImport = actions.importLibrary,
        importResult = ui.importResult,
        onRemoveImported = { scope.launch { receiver.library.removeImported() } },
        onOpenLink = actions.openLink,
        onBack = { ui.open(Panel.Sources) },
        modifier = modifier,
    )
}
