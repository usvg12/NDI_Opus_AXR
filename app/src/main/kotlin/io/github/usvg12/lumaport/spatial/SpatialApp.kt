package io.github.usvg12.lumaport.spatial

import androidx.compose.foundation.border
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.shape.CornerSize
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.SideEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.key
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.runtime.withFrameNanos
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.UiComposable
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.platform.AbstractComposeView
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.platform.LocalView
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import androidx.xr.compose.spatial.ExperimentalFollowingSubspaceApi
import androidx.xr.compose.spatial.Subspace
import androidx.xr.compose.subspace.SpatialBox
import androidx.xr.compose.subspace.SpatialBoxScope
import androidx.xr.compose.subspace.SpatialPanel
import androidx.xr.compose.subspace.SubspaceComposable
import androidx.xr.compose.subspace.animation.follow.FollowMode
import androidx.xr.compose.subspace.animation.follow.FollowTarget
import androidx.xr.compose.subspace.animation.follow.FollowThresholds
import androidx.xr.compose.subspace.animation.follow.TrackedDimensions
import androidx.xr.compose.subspace.layout.MovePolicy
import androidx.xr.compose.subspace.layout.ResizePolicy
import androidx.xr.compose.subspace.layout.SpatialResizeEventType
import androidx.xr.compose.subspace.layout.SpatialRoundedCornerShape
import androidx.xr.compose.subspace.layout.SubspaceModifier
import androidx.xr.compose.subspace.layout.absoluteOffset
import androidx.xr.compose.subspace.layout.movable
import androidx.xr.compose.subspace.layout.requiredSize
import androidx.xr.compose.subspace.layout.resizable
import androidx.xr.compose.subspace.layout.rotate
import androidx.xr.compose.subspace.semantics.testTag
import androidx.xr.compose.unit.DpVolumeSize
import io.github.usvg12.lumaport.core.Receiver
import io.github.usvg12.lumaport.core.Screen
import io.github.usvg12.lumaport.core.ScreenState
import io.github.usvg12.lumaport.core.Surroundings
import io.github.usvg12.lumaport.engine.PlayerState
import io.github.usvg12.lumaport.engine.Projection
import io.github.usvg12.lumaport.ui.Actions
import io.github.usvg12.lumaport.ui.AdjustTab
import io.github.usvg12.lumaport.ui.ControlBar
import io.github.usvg12.lumaport.ui.LumaPortTheme
import io.github.usvg12.lumaport.ui.MAX_SCREEN_SIZE
import io.github.usvg12.lumaport.ui.MIN_SCREEN_SIZE
import io.github.usvg12.lumaport.ui.MessageCard
import io.github.usvg12.lumaport.ui.Panel
import io.github.usvg12.lumaport.ui.PanelContent
import io.github.usvg12.lumaport.ui.UiState
import io.github.usvg12.lumaport.ui.asName
import io.github.usvg12.lumaport.ui.messageFor
import io.github.usvg12.lumaport.ui.screenSize
import io.github.usvg12.lumaport.ui.tallyColor

private const val PANEL_WIDTH = 560f
private const val PANEL_HEIGHT = 720f
private const val BAR_WIDTH = 880f
private const val BAR_HEIGHT = 92f
private const val FRAME = 10f

/**
 * The app when it has the room to itself: every screen is an object of its own that can be put anywhere, and the
 * controls are around the selected one.
 */
@Composable
fun SpatialApp(receiver: Receiver, ui: UiState, actions: Actions) {
    val stage by receiver.stage.state.collectAsStateWithLifecycle()
    val settings by receiver.store.settings.collectAsStateWithLifecycle()
    val selected = stage.selected?.state?.collectAsStateWithLifecycle()?.value

    ui.HideControls(allowed = settings.hideControls && selected?.viewer?.shown == true)
    // Around a picture that is all around there must be nothing.
    Environment(if (selected != null && selected.immersive) Surroundings.Dark else settings.surroundings)

    Room(ui.following) {
        if (stage.screens.isEmpty()) {
            Panel(PANEL_WIDTH + 80, PANEL_HEIGHT, Spot(), SubspaceModifier.movable().testTag("start")) {
                PanelContent(ui.panel.takeIf { it == Panel.App } ?: Panel.Sources, receiver, ui, actions, spatial = true, canClose = false)
            }
        }
        val sizes = stage.screens.associate { screen -> key(screen.id) { screen.slot to screen.size() } }
        for (screen in stage.screens) key(screen.id) {
            RoomScreen(screen, screen === stage.selected, stage.screens.size > 1, screenSpot(screen.slot, sizes), receiver, ui, actions)
        }
    }
}

/** This picture belongs all around the user rather than on a screen. Only once there is one: a message needs a place. */
private val ScreenState.immersive get() = projection != Projection.Flat && viewer.shown

@Composable
private fun Screen.size(): Pair<Float, Float> {
    val size by sizeDp.collectAsStateWithLifecycle()
    val state by state.collectAsStateWithLifecycle()
    return screenSize(size, state.aspectRatio)
}

/** Where everything stands: where the system puts the app, or wherever the user goes. */
@OptIn(ExperimentalFollowingSubspaceApi::class)
@Composable
private fun Room(following: Boolean, content: @Composable @SubspaceComposable SpatialBoxScope.() -> Unit) {
    if (!following) {
        Subspace(content = content)
        return
    }
    val user = remember {
        val movement = TrackedDimensions(isXTracked = true, isYTracked = true, isZTracked = true, isPitchTracked = true, isYawTracked = true)
        // Looking around must not move anything. Turning or walking away should.
        FollowTarget.view(FollowMode.soft(movement, startThresholds = FollowThresholds(translationMeters = 0.35f, pitchDegrees = 28f, yawDegrees = 35f)))
    }
    Subspace(user) {
        // The library already keeps half a metre, before scaling. An unscaled metre is where the layout belongs.
        SpatialBox(SubspaceModifier.absoluteOffset(z = (-VIEWING_DISTANCE / 2).dp), content = content)
    }
}

@Composable
@SubspaceComposable
private fun RoomScreen(
    screen: Screen,
    selected: Boolean,
    oneOfSeveral: Boolean,
    spot: Spot,
    receiver: Receiver,
    ui: UiState,
    actions: Actions,
) {
    val state by screen.state.collectAsStateWithLifecycle()
    val (width, height) = screen.size()
    val immersive = selected && state.immersive
    // Without the modifier for a moment, the library forgets where the screen has been moved to.
    var movable by remember { mutableStateOf(true) }
    LaunchedEffect(ui.recentered) {
        if (ui.recentered == 0) return@LaunchedEffect
        movable = false
        repeat(2) { withFrameNanos {} }
        movable = true
    }
    val density = LocalDensity.current
    fun limit(size: Float) = screenSize(size, state.aspectRatio).let { (x, y) -> DpVolumeSize(x.dp, y.dp, 0.dp) }
    val modifier = if (immersive) {
        SubspaceModifier.absoluteOffset(z = VIEWING_DISTANCE.dp).requiredSize(0.dp)  // The user is in the middle of it.
    } else {
        SubspaceModifier.at(spot)
            .then(if (movable) SubspaceModifier.movable(movePolicy = MovePolicy.system(scaleWithDistance = true)) else SubspaceModifier)
            .resizable(
                minimumSize = limit(MIN_SCREEN_SIZE),
                maximumSize = limit(MAX_SCREEN_SIZE),
                maintainAspectRatio = true,
                resizePolicy = ResizePolicy.custom { event ->
                    // While it lasts, the system hides the screen and draws an outline instead.
                    if (event.type == SpatialResizeEventType.End) {
                        val longer = with(density) { maxOf(event.size.width, event.size.height).toDp() }.value
                        screen.sizeDp.value = longer.coerceIn(MIN_SCREEN_SIZE, MAX_SCREEN_SIZE)
                    }
                },
            )
            .requiredSize(width.dp, height.dp, 0.dp)
    }
    Picture(
        screen, state, if (immersive) state.projection else Projection.Flat, width, height,
        onTap = {
            if (selected) ui.toggleControls()
            else {
                receiver.stage.select(screen)
                ui.showControls()
            }
        },
        modifier.testTag("screen ${screen.slot}"),
    ) {
        if (immersive) return@Picture
        Frame(state, width, height)
        Message(state, width, height)
        if (selected) Controls(screen, state, width, height, receiver, ui, actions)
        else if (oneOfSeveral && ui.controls) NameTag(state, height)
    }
    // Everything attached to a sphere would have the user as its centre, so these stand by themselves.
    if (immersive) Controls(screen, state, width = 900f, height = 500f, receiver, ui, actions, closer = 200f)
}

private fun SubspaceModifier.at(spot: Spot) = absoluteOffset(spot.x.dp, spot.y.dp, spot.z.dp).rotate(pitch = spot.pitch, yaw = spot.yaw)

/** A panel of a fixed size, whatever the size of the thing it belongs to. */
@Composable
@SubspaceComposable
private fun Panel(
    width: Float,
    height: Float,
    spot: Spot,
    modifier: SubspaceModifier = SubspaceModifier,
    corners: Float = 32f,
    content: @Composable @UiComposable () -> Unit,
) {
    val life = remember { PanelLife() }
    DisposableEffect(life) { onDispose(life::end) }
    SpatialPanel(
        SubspaceModifier.at(spot).then(modifier).requiredSize(width.dp, height.dp, 0.dp),
        shape = SpatialRoundedCornerShape(CornerSize(corners.dp)),
    ) {
        if (life.present) {
            val view = LocalView.current
            SideEffect { life.host = view.parent as? AbstractComposeView }
            LumaPortTheme { content() }
        }
    }
}

/**
 * Ends the content of a panel together with the panel.
 *
 * The library takes a panel out of sight at once, but keeps what is in it going until the garbage collector finds it.
 * That is too late for a button that is moving a camera.
 */
private class PanelLife {
    var present by mutableStateOf(true)
        private set
    var host: AbstractComposeView? = null

    fun end() {
        present = false  // A view that is laid out once more starts its content again.
        host?.disposeComposition()
    }
}

/** What is needed often is below the screen, and everything else opens beside it. */
@Composable
@SubspaceComposable
private fun Controls(
    screen: Screen,
    state: ScreenState,
    width: Float,
    height: Float,
    receiver: Receiver,
    ui: UiState,
    actions: Actions,
    closer: Float = 0f,
) {
    val interrupted by receiver.sound.interrupted.collectAsStateWithLifecycle()
    if (ui.controls) {
        var barHeight by remember { mutableFloatStateOf(BAR_HEIGHT) }
        Panel(BAR_WIDTH, barHeight, belowScreen(height, barHeight, closer), SubspaceModifier.testTag("controls"), corners = 28f) {
            ControlBar(
                state, ui.panel, ui::open, screen::change, onClose = { receiver.stage.close(screen) },
                Modifier.fillMaxSize().then(with(ui) { Modifier.keepsControls() }),
                interrupted, receiver.sound::reclaim, spatial = true, actions.toggleSpace, onSuggestion = { ui.adjust(AdjustTab.Format) },
                onHeight = { barHeight = maxOf(BAR_HEIGHT, it.value) },
            )
        }
    }
    ui.panel?.let { panel ->
        // A screen that is already far to the right has its panel on the side where the others are.
        Panel(PANEL_WIDTH, PANEL_HEIGHT, besideScreen(width, PANEL_WIDTH, left = screen.slot == 1, closer), SubspaceModifier.testTag("panel")) {
            PanelContent(panel, receiver, ui, actions, spatial = true, canClose = true)
        }
    }
}

/** Red or green around a source that is on air or about to be. */
@Composable
@SubspaceComposable
private fun Frame(state: ScreenState, width: Float, height: Float) {
    val color = tallyColor(state) ?: return
    Panel(width + 2 * FRAME, height + 2 * FRAME, Spot(z = -1f), SubspaceModifier.testTag("tally"), corners = FRAME) {
        Box(Modifier.fillMaxSize().border(FRAME.dp, color, RoundedCornerShape(FRAME.dp)))
    }
}

/** Instead of a picture that is not there, or in front of one that has stopped. */
@Composable
@SubspaceComposable
private fun Message(state: ScreenState, width: Float, height: Float) {
    val message = messageFor(state) ?: return
    if (!state.viewer.shown) {
        Panel(width, height, Spot(z = 2f), SubspaceModifier.testTag("message"), corners = 0f) {
            Box(Modifier.fillMaxSize(), contentAlignment = Alignment.Center) {
                Surface(Modifier.fillMaxSize(), color = Color(0xFF0B0B0C)) {}
                MessageCard(message)
            }
        }
    } else if (state.viewer.state == PlayerState.Reconnecting) {
        Panel(480f, 56f, Spot(y = -height / 2 + 60, z = 20f), SubspaceModifier.testTag("notice"), corners = 28f) { Label(message.title) }
    }
}

/** Tells the screens apart. Below the picture, as on a wall of monitors. */
@Composable
@SubspaceComposable
private fun NameTag(state: ScreenState, height: Float) =
    Panel(320f, 48f, Spot(y = -height / 2 - 40, z = 10f), SubspaceModifier.testTag("name"), corners = 24f) { Label(state.source.channel.asName()) }

@Composable
private fun Label(text: String) = Surface(Modifier.fillMaxSize(), color = MaterialTheme.colorScheme.surface) {
    Box(Modifier.padding(horizontal = 20.dp).fillMaxWidth(), contentAlignment = Alignment.Center) {
        Text(text, style = MaterialTheme.typography.titleMedium, maxLines = 1, overflow = TextOverflow.Ellipsis)
    }
}
