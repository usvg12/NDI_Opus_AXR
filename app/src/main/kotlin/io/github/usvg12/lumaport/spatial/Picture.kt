package io.github.usvg12.lumaport.spatial

import android.media.AudioTrack
import android.util.Log
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.SideEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.unit.dp
import androidx.xr.compose.platform.LocalSession
import androidx.xr.compose.platform.LocalSpatialCapabilities
import androidx.xr.compose.subspace.SceneCoreEntity
import androidx.xr.compose.subspace.SubspaceComposable
import androidx.xr.compose.subspace.layout.SubspaceModifier
import androidx.xr.compose.subspace.node.SubspaceModifierNodeElement
import androidx.xr.runtime.Session
import androidx.xr.runtime.math.FloatSize2d
import androidx.xr.runtime.math.IntSize2d
import androidx.xr.runtime.math.Pose
import androidx.xr.runtime.math.Vector3
import androidx.xr.scenecore.InputEvent
import androidx.xr.scenecore.InteractableComponent
import androidx.xr.scenecore.PointSourceParams
import androidx.xr.scenecore.SpatialAudioTrack
import androidx.xr.scenecore.SurfaceEntity
import androidx.xr.scenecore.scene
import io.github.usvg12.lumaport.core.Screen
import io.github.usvg12.lumaport.core.ScreenState
import io.github.usvg12.lumaport.engine.Projection
import io.github.usvg12.lumaport.engine.StereoLayout
import io.github.usvg12.lumaport.ui.TYPICAL_DENSITY
import io.github.usvg12.lumaport.ui.pixelsCovered
import kotlinx.coroutines.delay
import kotlin.math.roundToInt

/** Far enough away that both eyes see the same, as with anything at the horizon. */
private const val SPHERE_RADIUS = 20f

/**
 * A screen's picture as an object in the room, with everything in [content] attached to it.
 *
 * [projection] is given on its own because only one picture at a time can be all around.
 */
@Composable
@SubspaceComposable
fun Picture(
    screen: Screen,
    state: ScreenState,
    projection: Projection,
    width: Float,
    height: Float,
    onTap: () -> Unit,
    modifier: SubspaceModifier,
    content: @Composable @SubspaceComposable () -> Unit,
) {
    val session = checkNotNull(LocalSession.current)
    val tap by rememberUpdatedState(onTap)
    // Of a picture all around, every pixel there is.
    val estimate = if (projection != Projection.Flat) IntSize2d(0, 0) else IntSize2d(pixelsCovered(width).roundToInt(), pixelsCovered(height).roundToInt())
    val anchor = remember { PictureAnchor(session, screen, estimate) { tap() } }
    val density = LocalDensity.current
    val shape = remember(projection, width, height, density) {
        fun meters(dp: Float) = session.scene.virtualPixelDensity.convertPixelsToMeters(with(density) { dp.dp.toPx() })
        when (projection) {
            Projection.Flat -> SurfaceEntity.Shape.Quad(FloatSize2d(meters(width), meters(height)))
            Projection.Vr180 -> SurfaceEntity.Shape.Hemisphere(SPHERE_RADIUS)
            Projection.Vr360 -> SurfaceEntity.Shape.Sphere(SPHERE_RADIUS)
        }
    }
    SceneCoreEntity(
        factory = { anchor.entity },
        modifier = modifier then ConnectElement(anchor),
        update = { entity ->
            if (entity.shape !== shape) entity.shape = shape
            val stereo = when (state.layout) {
                StereoLayout.Mono -> SurfaceEntity.StereoMode.MONO
                StereoLayout.SideBySide -> SurfaceEntity.StereoMode.SIDE_BY_SIDE
                StereoLayout.TopBottom -> SurfaceEntity.StereoMode.TOP_BOTTOM
            }
            if (entity.stereoMode != stereo) entity.stereoMode = stereo
        },
        content = content,
    )

    // Sound from all around has no place in the room. The system lets it come from the front.
    val canPlaceSound = LocalSpatialCapabilities.current.isSpatialAudioEnabled && projection == Projection.Flat
    SideEffect { anchor.placeSound(canPlaceSound) }

    LaunchedEffect(anchor, estimate, projection) {
        while (true) {
            // The library's idea of how many pixels something covers is an average over the whole display, but the
            // user looks through the middle, where there are more.
            val seen = if (projection == Projection.Flat) session.pixelsCoveredBy(anchor.entity) else null
            val size = seen?.let { IntSize2d((it.width * TYPICAL_DENSITY).roundToInt(), (it.height * TYPICAL_DENSITY).roundToInt()) } ?: estimate
            screen.viewer.setViewSize(size.width, size.height)
            delay(500)  // The user may have moved it, or themselves.
        }
    }
}

/** What stands in the room for a screen. */
private class PictureAnchor(private val session: Session, private val screen: Screen, private val firstSize: IntSize2d, onTap: () -> Unit) {
    val entity = SurfaceEntity.create(session, Pose.Identity, SurfaceEntity.Shape.Quad(FloatSize2d(1f, 1f)))
    private var soundPlaced = false

    init {
        entity.addComponent(InteractableComponent.create(session, TapDetector(entity, onTap)::onEvent))
    }

    fun connect() {
        screen.viewer.setViewSize(firstSize.width, firstSize.height)
        screen.attach(this, entity.getSurface(), flat = false)
    }

    fun disconnect() {
        soundPlaced = false
        screen.detach(this)
    }

    fun placeSound(possible: Boolean) {
        if (possible == soundPlaced) return
        soundPlaced = possible
        screen.soundPlace.value = if (possible) ::place else null
    }

    private fun place(track: AudioTrack) {
        try {
            SpatialAudioTrack.setPointSourceParams(session, track, PointSourceParams(), entity)
        } catch (e: RuntimeException) {
            // Sound from the wrong place is better than none.
            Log.w("Picture", "Could not place the sound", e)
        }
    }
}

/**
 * Has the engine draw while the picture is part of the scene.
 *
 * A modifier hears of the end before the scene lets go of the entity, and effects only do so afterwards. By then the
 * engine must have stopped using its surface.
 */
private data class ConnectElement(val anchor: PictureAnchor) : SubspaceModifierNodeElement<ConnectNode>() {
    override fun create() = ConnectNode(anchor)
    override fun update(node: ConnectNode) = check(node.anchor === anchor) { "A picture cannot change its entity" }
}

private class ConnectNode(val anchor: PictureAnchor) : SubspaceModifier.Node() {
    override fun onAttach() = anchor.connect()
    override fun onDetach() = anchor.disconnect()
}

/** Tells a tap on the picture from everything else that users do with their hands. */
internal class TapDetector(private val entity: SurfaceEntity, private val onTap: () -> Unit) {
    private var down: InputEvent? = null

    fun onEvent(event: InputEvent) {
        when (event.action) {
            // Whatever is attached to the picture passes its events on to it.
            InputEvent.Action.DOWN -> down = event.takeIf { it.hitInfoList.firstOrNull()?.inputEntity === entity }
            InputEvent.Action.UP -> {
                val start = down ?: return
                down = null
                val turned = Math.toDegrees(start.direction.angleTo(event.direction))
                if (event.timestamp - start.timestamp <= TAP_MS && turned <= TAP_DEGREES) onTap()
            }
            InputEvent.Action.CANCEL -> down = null
            else -> {}
        }
    }

    private fun Vector3.angleTo(other: Vector3): Double {
        val lengths = length * other.length
        return if (lengths == 0f) 0.0 else Math.acos((dot(other) / lengths).toDouble().coerceIn(-1.0, 1.0))
    }

    private companion object {
        const val TAP_MS = 500L
        const val TAP_DEGREES = 5.0
    }
}
