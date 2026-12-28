package io.github.usvg12.lumaport.ui

import android.content.ActivityNotFoundException
import android.content.ClipData
import android.content.ClipboardManager
import android.content.Context
import android.content.Intent
import android.content.pm.PackageManager
import android.view.WindowManager
import androidx.activity.compose.BackHandler
import androidx.activity.compose.LocalActivity
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.key
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.runtime.setValue
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalResources
import androidx.core.net.toUri
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import androidx.xr.compose.platform.LocalSession
import androidx.xr.compose.platform.LocalSpatialCapabilities
import androidx.xr.compose.platform.LocalSpatialConfiguration
import io.github.usvg12.lumaport.spatial.HEAD_TRACKING
import androidx.xr.scenecore.scene
import io.github.usvg12.lumaport.R
import io.github.usvg12.lumaport.core.NdiLibrary
import io.github.usvg12.lumaport.core.Receiver
import io.github.usvg12.lumaport.core.Report
import io.github.usvg12.lumaport.spatial.SpatialApp
import io.github.usvg12.lumaport.spatial.trackHead
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext

private const val SESSION_TIMEOUT_MS = 3000L

/** The whole interface: in the room when the app has it to itself, and in a window otherwise. */
@Composable
fun App(receiver: Receiver, ui: UiState = remember { UiState() }) {
    if (LocalSpatialConfiguration.current.hasXrSpatialFeature && LocalSession.current == null) {
        // It takes a headset a moment to say where the app is. Better nothing until then than the wrong thing.
        var waiting by remember { mutableStateOf(true) }
        LaunchedEffect(Unit) {
            delay(SESSION_TIMEOUT_MS)
            waiting = false
        }
        if (waiting) return
    }
    val inRoom = LocalSpatialCapabilities.current.isSpatialUiEnabled
    val actions = rememberActions(receiver, ui, inRoom)

    // From the app's settings back to the sources they belong to, and from there to the picture.
    BackHandler(enabled = ui.panel != null) { ui.open(Panel.Sources.takeIf { ui.panel == Panel.App }) }
    KeepAwake(receiver)
    if (inRoom) SpatialApp(receiver, ui, actions) else FlatApp(receiver, ui, actions)
}

@Composable
private fun rememberActions(receiver: Receiver, ui: UiState, inRoom: Boolean): Actions {
    val context = LocalContext.current
    val texts by rememberUpdatedState(LocalResources.current)
    val session = LocalSession.current
    val scope = rememberCoroutineScope()

    val chooseLibrary = rememberLauncherForActivityResult(ActivityResultContracts.OpenDocument()) { uri ->
        if (uri != null) scope.launch {
            ui.importResult = null
            ui.importResult = when (receiver.library.import(context.contentResolver, uri)) {
                NdiLibrary.ImportResult.Done -> null  // The runtime's own state says the rest.
                NdiLibrary.ImportResult.NotNdi -> texts.getString(R.string.import_not_ndi)
                NdiLibrary.ImportResult.WrongProcessor -> texts.getString(R.string.import_wrong_processor)
                NdiLibrary.ImportResult.Incomplete -> texts.getString(R.string.import_incomplete)
                NdiLibrary.ImportResult.Failed -> texts.getString(R.string.import_failed)
            }
        }
    }
    val askForTracking = rememberLauncherForActivityResult(ActivityResultContracts.RequestPermission()) { granted ->
        ui.following = granted && session?.trackHead() == true
        ui.trackingRefused = !ui.following
    }
    // Knowing where the user is makes the picture exactly as fine as it needs to be. Without permission it is estimated.
    LaunchedEffect(session) { if (context.mayTrackHead()) session?.trackHead() }

    return remember(session, inRoom) {
        Actions(
            importLibrary = {
                try {
                    chooseLibrary.launch(arrayOf("*/*"))
                } catch (_: ActivityNotFoundException) {
                    ui.importResult = texts.getString(R.string.import_no_chooser)
                }
            },
            copyReport = {
                scope.launch {
                    val report = withContext(Dispatchers.Default) { Report.of(receiver).toString() }
                    context.getSystemService(ClipboardManager::class.java)?.setPrimaryClip(ClipData.newPlainText("LumaPort", report))
                }
            },
            openLink = { url ->
                try {
                    context.startActivity(Intent(Intent.ACTION_VIEW, url.toUri().normalizeScheme()))
                } catch (_: ActivityNotFoundException) {
                    // No browser. There is nothing we could do about it.
                }
            },
            toggleSpace = if (session == null) null else ({ if (inRoom) session.scene.requestHomeSpace() else session.scene.requestFullSpace() }),
            follow = { follow ->
                when {
                    !follow -> ui.following = false
                    context.mayTrackHead() -> ui.following = session?.trackHead() == true
                    else -> askForTracking.launch(HEAD_TRACKING)
                }
            },
        )
    }
}

private fun Context.mayTrackHead() = checkSelfPermission(HEAD_TRACKING) == PackageManager.PERMISSION_GRANTED

/** While there is something to see, the display must not switch itself off. */
@Composable
private fun KeepAwake(receiver: Receiver) {
    val stage by receiver.stage.state.collectAsStateWithLifecycle()
    val watching = stage.screens.map { key(it.id) { it.state.collectAsStateWithLifecycle().value.viewer.shown } }.any { it }
    // Of the window rather than of a view, because in Full Space there is no view to be seen.
    val window = LocalActivity.current?.window ?: return
    DisposableEffect(window, watching) {
        if (watching) window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        onDispose { window.clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON) }
    }
}
