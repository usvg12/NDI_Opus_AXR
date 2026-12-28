package io.github.usvg12.lumaport.ui

import android.view.SurfaceHolder
import android.view.SurfaceView
import androidx.activity.compose.LocalActivity
import androidx.compose.animation.AnimatedVisibility
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.gestures.detectTapGestures
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.aspectRatio
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawingPadding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.layout.widthIn
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Surface
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.key
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.min
import androidx.compose.ui.viewinterop.AndroidView
import androidx.core.view.WindowCompat
import androidx.core.view.WindowInsetsCompat
import androidx.core.view.WindowInsetsControllerCompat
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import io.github.usvg12.lumaport.core.Receiver
import io.github.usvg12.lumaport.core.Screen
import io.github.usvg12.lumaport.core.ScreenState

/** The app in an ordinary window: in Home Space, or on a phone or tablet. */
@Composable
fun FlatApp(receiver: Receiver, ui: UiState, actions: Actions) {
    val stage by receiver.stage.state.collectAsStateWithLifecycle()
    val screen = stage.selected
    // On the way here from the room. What it is about has no meaning in a window.
    LaunchedEffect(Unit) { if (ui.panel == Panel.Place) ui.open(null) }
    val panel = ui.panel
    if (screen == null) {
        // Nothing to watch yet, so choosing something is all there is to do.
        Surface(Modifier.fillMaxSize()) {
            Box(Modifier.safeDrawingPadding(), contentAlignment = Alignment.TopCenter) {
                PanelContent(
                    panel.takeIf { it == Panel.App } ?: Panel.Sources, receiver, ui, actions, spatial = false, canClose = false,
                    Modifier.widthIn(max = 720.dp),
                )
            }
        }
        return
    }
    BoxWithConstraints(Modifier.fillMaxSize().background(Color.Black).safeDrawingPadding()) {
        val width = maxWidth
        val panelWidth = min(460.dp, width * 0.55f)
        // The picture stays in view while something is being adjusted. If it is small, that means without the bar.
        val beside = width > maxHeight
        val roomForBar = panel == null || (if (beside) width - panelWidth else width) >= 600.dp
        val picture = @Composable { modifier: Modifier -> FlatScreen(screen, receiver, ui, actions, roomForBar, modifier) }
        val content = @Composable { modifier: Modifier ->
            if (panel != null) PanelContent(panel, receiver, ui, actions, spatial = false, canClose = true, modifier)
        }
        if (beside) Row {
            picture(Modifier.weight(1f).fillMaxHeight())
            content(Modifier.width(panelWidth))
        } else Column {
            picture(Modifier.weight(0.4f).fillMaxWidth())
            if (panel != null) content(Modifier.weight(0.6f))
        }
    }
}

@Composable
private fun FlatScreen(screen: Screen, receiver: Receiver, ui: UiState, actions: Actions, roomForBar: Boolean, modifier: Modifier) {
    val state by screen.state.collectAsStateWithLifecycle()
    val settings by receiver.store.settings.collectAsStateWithLifecycle()
    val interrupted by receiver.sound.interrupted.collectAsStateWithLifecycle()
    ui.HideControls(allowed = settings.hideControls && state.viewer.shown)
    SystemBars(visible = ui.controls || !state.viewer.shown)
    Box(
        modifier.pointerInput(ui) { detectTapGestures { ui.toggleControls() } },
        contentAlignment = Alignment.Center,
    ) {
        val tally = tallyColor(state)
        key(screen.id) {
            VideoSurface(screen, Modifier.aspectRatio(state.aspectRatio).then(if (tally != null) Modifier.border(4.dp, tally) else Modifier))
        }
        messageFor(state)?.let { MessageCard(it) }
        AnimatedVisibility(ui.controls && roomForBar, Modifier.align(Alignment.BottomCenter), enter = fadeIn(), exit = fadeOut()) {
            ControlBar(
                state, ui.panel, ui::open, screen::change, onClose = { receiver.stage.close(screen) },
                Modifier.widthIn(max = 960.dp).padding(12.dp).then(with(ui) { Modifier.keepsControls() }),
                interrupted, receiver.sound::reclaim, spatial = false, actions.toggleSpace, onSuggestion = { ui.adjust(AdjustTab.Format) },
            )
        }
    }
}

/** The part of the window that the engine draws into. */
@Composable
private fun VideoSurface(screen: Screen, modifier: Modifier) = AndroidView(
    factory = { context ->
        SurfaceView(context).also { view ->
            view.holder.addCallback(object : SurfaceHolder.Callback {
                private var attached = false

                override fun surfaceCreated(holder: SurfaceHolder) {}  // How large it is comes right after.
                override fun surfaceChanged(holder: SurfaceHolder, format: Int, width: Int, height: Int) {
                    screen.viewer.setViewSize(width, height)
                    if (!attached) screen.attach(view, holder.surface, flat = true)
                    attached = true
                }
                override fun surfaceDestroyed(holder: SurfaceHolder) {
                    attached = false
                    screen.detach(view)
                }
            })
        }
    },
    modifier = modifier,
)

@Composable
private fun SystemBars(visible: Boolean) {
    val window = LocalActivity.current?.window ?: return
    LaunchedEffect(window, visible) {
        val controller = WindowCompat.getInsetsController(window, window.decorView)
        controller.systemBarsBehavior = WindowInsetsControllerCompat.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE
        if (visible) controller.show(WindowInsetsCompat.Type.systemBars()) else controller.hide(WindowInsetsCompat.Type.systemBars())
    }
}

/** Red while the source is on air somewhere, green while it is about to be. */
fun tallyColor(state: ScreenState): Color? = when {
    state.viewer.onProgram -> Signal.Program
    state.viewer.onPreview -> Signal.Preview
    else -> null
}
