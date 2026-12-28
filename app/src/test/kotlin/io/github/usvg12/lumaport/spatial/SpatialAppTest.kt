package io.github.usvg12.lumaport.spatial

import android.content.pm.PackageManager
import android.media.AudioAttributes
import android.media.AudioFormat
import android.media.AudioTrack
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.semantics.SemanticsActions
import androidx.compose.ui.test.SemanticsMatcher
import androidx.compose.ui.test.assertIsDisplayed
import androidx.compose.ui.test.hasClickAction
import androidx.compose.ui.test.hasContentDescription
import androidx.compose.ui.test.hasSetTextAction
import androidx.compose.ui.test.hasText
import androidx.compose.ui.test.junit4.v2.createAndroidComposeRule
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.test.performClick
import androidx.compose.ui.test.performScrollTo
import androidx.compose.ui.test.performSemanticsAction
import androidx.compose.ui.test.performTextInput
import androidx.compose.ui.test.performTouchInput
import androidx.compose.ui.unit.LayoutDirection
import androidx.compose.ui.unit.toSize
import androidx.lifecycle.Lifecycle
import androidx.test.ext.junit.runners.AndroidJUnit4
import androidx.xr.arcore.testing.ArCoreTestRule
import androidx.xr.compose.subspace.node.SubspaceSemanticsInfo
import androidx.xr.compose.testing.onSubspaceNodeWithTag
import androidx.xr.runtime.DeviceTrackingMode
import androidx.xr.runtime.Session
import androidx.xr.runtime.math.FloatSize3d
import androidx.xr.runtime.math.IntSize2d
import androidx.xr.runtime.math.Matrix4
import androidx.xr.runtime.math.Pose
import androidx.xr.runtime.math.Quaternion
import androidx.xr.runtime.math.Ray
import androidx.xr.runtime.math.Vector3
import androidx.xr.scenecore.Entity
import androidx.xr.scenecore.InputEvent
import androidx.xr.scenecore.InteractableComponent
import androidx.xr.scenecore.MovableComponent
import androidx.xr.scenecore.PerceivedResolutionResult
import androidx.xr.scenecore.ResizableComponent
import androidx.xr.scenecore.ResizeEvent
import androidx.xr.scenecore.SpatialCapability
import androidx.xr.scenecore.SpatialEnvironment
import androidx.xr.scenecore.SurfaceEntity
import androidx.xr.scenecore.scene
import androidx.xr.scenecore.testing.InteractableComponentTester
import androidx.xr.scenecore.testing.MovableComponentTester
import androidx.xr.scenecore.testing.ResizableComponentTester
import androidx.xr.scenecore.testing.SceneCoreTestRule
import androidx.xr.scenecore.testing.SurfaceEntityTester
import com.google.common.truth.Truth.assertThat
import com.google.common.truth.Truth.assertWithMessage
import io.github.usvg12.lumaport.AppRule
import io.github.usvg12.lumaport.MainActivity
import io.github.usvg12.lumaport.core.Surroundings
import io.github.usvg12.lumaport.canRead
import io.github.usvg12.lumaport.cutOffTexts
import io.github.usvg12.lumaport.directionOf
import io.github.usvg12.lumaport.engine.PlayerState
import io.github.usvg12.lumaport.engine.Projection
import io.github.usvg12.lumaport.engine.StereoLayout
import io.github.usvg12.lumaport.ui.asName
import io.github.usvg12.lumaport.ui.fieldOfView
import io.github.usvg12.lumaport.until
import org.junit.Rule
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.Shadows.shadowOf
import org.robolectric.annotation.Config

/** The app in Full Space, on a simulated headset with the real engine. */
@RunWith(AndroidJUnit4::class)
@Config(sdk = [35])
class SpatialAppTest {
    @get:Rule(order = 0) val scene = SceneCoreTestRule()
    @get:Rule(order = 1) val tracking = ArCoreTestRule()
    @get:Rule(order = 2) val device = AppRule()
    @get:Rule(order = 3) val compose = createAndroidComposeRule<MainActivity>()

    private val session get() = compose.activity.window.decorView.getTag(androidx.xr.compose.R.id.compose_xr_session) as Session
    private val environment get() = session.scene.spatialEnvironment

    private fun node(tag: String): SubspaceSemanticsInfo = compose.onSubspaceNodeWithTag(tag).fetchSemanticsNode()
    private fun isThere(tag: String) = try {
        node(tag)
        true
    } catch (_: AssertionError) {
        false
    } catch (_: IllegalStateException) {  // Nothing at all is in the room.
        false
    }
    private fun isThere(matcher: SemanticsMatcher) = compose.onAllNodes(matcher).fetchSemanticsNodes().isNotEmpty()
    private fun picture(slot: Int = 0) = node("screen $slot").semanticsEntity as SurfaceEntity
    private inline fun <reified T> component(tag: String) = node(tag).components!!.filterIsInstance<T>().single()

    private fun press(label: String) {
        val button = compose.onNode((hasText(label) or hasContentDescription(label)) and hasClickAction())
        try {
            button.performScrollTo()
        } catch (_: AssertionError) {
            // It is in nothing that scrolls.
        }
        button.performClick()
        compose.waitForIdle()
    }

    private fun open(source: String) {
        // The list must have settled, because a tap on something that moves away under the finger does not count.
        compose.until("the sources") { device.receiver.engine.state.value.sources.size == 3 && isThere(hasText(source)) }
        press(source)
        compose.until("$source on a screen", { device.describe() }) { device.selected?.state?.value?.source?.channel == source }
    }

    private fun choose(source: String) {
        open(source)
        compose.until("a picture of $source", { device.describe() }) { device.hasPicture }
    }

    /** Points at [hit], holds for a while, and lets go in a direction that differs by [turned]. */
    private fun tap(slot: Int = 0, hit: Entity = picture(slot), heldMs: Long = 80, turned: Float = 0f, end: InputEvent.Action = InputEvent.Action.UP) {
        val tester = scene.createTester<InteractableComponentTester>(component<InteractableComponent>("screen $slot"))
        fun send(action: InputEvent.Action, at: Long, direction: Vector3) = tester.triggerOnInputEvent(
            InputEvent(InputEvent.Source.HANDS, InputEvent.Pointer.RIGHT, at, Vector3.Zero, direction, action, listOf(InputEvent.HitInfo(hit, Vector3.Zero, Matrix4.Identity))),
        )
        send(InputEvent.Action.DOWN, 1000, Vector3.Forward)
        send(end, 1000 + heldMs, Quaternion.fromAxisAngle(Vector3.Up, turned) * Vector3.Forward)
        compose.waitForIdle()
    }

    @Test fun `offers sources, and shows the chosen one on a screen in the room`() {
        compose.until("the sources") { isThere("start") }
        choose("Moving test picture")
        assertThat(isThere("start")).isFalse()
        assertThat(isThere("controls")).isTrue()
        assertThat(isThere("message")).isFalse()

        val node = node("screen 0")
        assertThat(node.size.width).isEqualTo(with(node.density) { 1280f.let { (it * density).toInt() } })
        val quad = picture().shape as SurfaceEntity.Shape.Quad
        val perMeter = session.scene.virtualPixelDensity.pixelsPerMeter
        assertThat(quad.extents.width).isWithin(0.002f).of(node.size.width / perMeter)
        assertThat(quad.extents.width / quad.extents.height).isWithin(0.01f).of(16f / 9)
        assertThat(picture().stereoMode).isEqualTo(SurfaceEntity.StereoMode.MONO)

        // As many pixels as the display can show at this size, and no more.
        compose.until("the size to match the view") { device.selected!!.viewer.stats().surface.width in 1500..2600 }
        assertThat(device.selected!!.flatDisplay).isFalse()
    }

    @Test fun `asks about a picture that looks like 3D, and shows it in 3D`() {
        choose("3D test picture")
        if (device.selected!!.state.value.layout == StereoLayout.Mono) {
            compose.until("the question") { device.selected!!.state.value.suggestion != null }
            press("In 3D?")
            press("Show in 3D")
        }
        compose.until("depth") { picture().stereoMode == SurfaceEntity.StereoMode.SIDE_BY_SIDE }
        // One eye's half, stretched to its proper shape.
        assertThat(device.selected!!.state.value.aspectRatio).isWithin(0.01f).of(16f / 9)
        compose.until("both eyes to be drawn") { device.selected!!.viewer.stats().surface.let { it.width > 3 * it.height } }
    }

    @Test fun `puts a panorama all around the user`() {
        choose("Moving test picture")
        val screen = device.selected!!
        val flat = picture()
        screen.change { it.copy(projection = Projection.Vr360) }
        compose.until("the sphere") { picture().shape is SurfaceEntity.Shape.Sphere }
        // The user is in the middle of it, in the dark, with the controls still at hand.
        assertThat(node("screen 0").poseInRoot.translation.z).isWithin(2f).of(with(node("screen 0").density) { VIEWING_DISTANCE * density })
        assertThat(picture()).isSameInstanceAs(flat)
        assertThat(isThere("controls")).isTrue()
        assertThat(environment.preferredPassthroughOpacity).isEqualTo(0f)
        assertThat(environment.preferredSpatialEnvironment).isNotNull()
        assertThat(screen.soundPlace.value).isNull()
        // Nobody can take hold of the world.
        assertThat(node("screen 0").components!!.filterIsInstance<MovableComponent>()).isEmpty()

        screen.change { it.copy(projection = Projection.Vr180, layout = StereoLayout.SideBySide) }
        compose.until("the hemisphere") { picture().shape is SurfaceEntity.Shape.Hemisphere && picture().stereoMode == SurfaceEntity.StereoMode.SIDE_BY_SIDE }

        screen.change { it.copy(projection = Projection.Flat, layout = StereoLayout.Mono) }
        compose.until("the screen again") { picture().shape is SurfaceEntity.Shape.Quad }
        assertThat(environment.preferredPassthroughOpacity).isEqualTo(SpatialEnvironment.NO_PASSTHROUGH_OPACITY_PREFERENCE)
        assertThat(environment.preferredSpatialEnvironment).isNull()
        assertThat(node("screen 0").poseInRoot.translation.length).isLessThan(1f)
        assertThat(device.hasPicture).isTrue()
    }

    @Test fun `a tap on the picture shows and hides the controls`() {
        choose("Moving test picture")
        assertThat(isThere("controls")).isTrue()
        tap()
        assertThat(isThere("controls")).isFalse()
        compose.onNodeWithText("Close").assertDoesNotExist()  // Its content must not linger either.
        // None of these is a tap on the picture.
        tap(heldMs = 900)
        tap(turned = 20f)
        tap(end = InputEvent.Action.CANCEL)
        assertThat(isThere("controls")).isFalse()
        tap()
        assertThat(isThere("controls")).isTrue()
        tap(hit = node("controls").semanticsEntity!!)
        assertThat(isThere("controls")).isTrue()

        // With a panel open, the first tap only closes that.
        press("Adjust")
        assertThat(isThere("panel")).isTrue()
        tap()
        assertThat(isThere("panel")).isFalse()
        assertThat(isThere("controls")).isTrue()
    }

    @Test fun `controls hide by themselves, but not while something is open`() {
        choose("Moving test picture")
        compose.mainClock.advanceTimeBy(8000)
        assertThat(isThere("controls")).isFalse()
        tap()
        press("Adjust")
        compose.mainClock.advanceTimeBy(20_000)
        assertThat(isThere("controls")).isTrue()
        press("Close the panel")
        device.receiver.store.update { it.copy(hideControls = false) }
        compose.mainClock.advanceTimeBy(20_000)
        assertThat(isThere("controls")).isTrue()
    }

    @Test fun `resizing takes effect once it is over`() {
        choose("Moving test picture")
        val screen = device.selected!!
        val tester = scene.createTester<ResizableComponentTester>(component<ResizableComponent>("screen 0"))
        val perMeter = session.scene.virtualPixelDensity.pixelsPerMeter
        fun send(state: ResizeEvent.ResizeState, widthDp: Float) {
            val width = widthDp * node("screen 0").density.density / perMeter
            tester.triggerOnResizeEvent(ResizeEvent(picture(), state, FloatSize3d(width, width * 9 / 16, 0f)))
            compose.waitForIdle()
        }
        send(ResizeEvent.ResizeState.START, 1280f)
        send(ResizeEvent.ResizeState.ONGOING, 1500f)
        assertThat(screen.sizeDp.value).isEqualTo(1280f)
        send(ResizeEvent.ResizeState.END, 1800f)
        assertThat(screen.sizeDp.value).isWithin(2f).of(1800f)
        assertThat((picture().shape as SurfaceEntity.Shape.Quad).extents.width).isWithin(0.01f).of(1800 * node("screen 0").density.density / perMeter)
        assertThat(device.receiver.store.settings.value.screens.single().sizeDp).isWithin(2f).of(1800f)
    }

    @Test fun `a portrait picture is as high as others are wide`() {
        open("Camera 1")
        device.ndi.startSending(width = 1080, height = 1920)
        compose.until("the picture") { device.hasPicture }
        fun size() = node("screen 0").run { size.width / density.density to size.height / density.density }
        fun checkSize(width: Float, height: Float) = size().let {
            assertThat(it.first).isWithin(2f).of(width)
            assertThat(it.second).isWithin(2f).of(height)
        }
        checkSize(720f, 1280f)
        press("Place")
        press("Small")
        checkSize(360f, 640f)
        press("Pixel for pixel")
        // As large as a landscape picture with as many pixels.
        assertThat(fieldOfView(device.selected!!.sizeDp.value)).isWithin(1f).of(54.5f)

        val tester = scene.createTester<ResizableComponentTester>(component<ResizableComponent>("screen 0"))
        val meters = 1600 * node("screen 0").density.density / session.scene.virtualPixelDensity.pixelsPerMeter
        for (state in listOf(ResizeEvent.ResizeState.START, ResizeEvent.ResizeState.END)) {
            tester.triggerOnResizeEvent(ResizeEvent(picture(), state, FloatSize3d(meters * 9 / 16, meters, 0f)))
            compose.waitForIdle()
        }
        checkSize(900f, 1600f)
    }

    @Test fun `several screens side by side`() {
        choose("Moving test picture")
        val first = device.selected!!
        press("Sources")
        press("Open Cut-out test picture on another screen")
        compose.until("a second picture") { device.screens.size == 2 && device.hasPicture }
        val second = device.selected!!
        assertThat(second).isNotSameInstanceAs(first)

        // To the right of the first, as far away from the user, and facing them.
        val beside = node("screen 1").poseInRoot
        val density = node("screen 1").density.density
        assertThat(beside.translation.x / density).isGreaterThan(1280f * 0.75f)
        val user = Vector3(0f, 0f, VIEWING_DISTANCE * density)
        assertThat((user - beside.translation).length / density).isWithin(3f).of(VIEWING_DISTANCE)
        assertThat((beside.rotation * Vector3.Backward).dot((user - beside.translation).toNormalized())).isWithin(0.001f).of(1f)
        assertThat(isThere("name")).isTrue()

        // Only the selected one can be heard.
        compose.until("silence on the first") { !first.audible.value && second.audible.value }
        tap(slot = 0)
        assertThat(device.selected).isSameInstanceAs(first)
        assertThat(isThere("controls")).isTrue()
        compose.until("sound on the first") { first.audible.value && !second.audible.value }

        press("Close")
        compose.until("the first to go") { device.screens == listOf(second) }
        assertThat(isThere("screen 0")).isFalse()
        assertThat(isThere("screen 1")).isTrue()
        assertThat(device.selected).isSameInstanceAs(second)
        press("Close")
        assertThat(isThere("start")).isTrue()
    }

    @Test fun `the picture survives a visit to Home Space`() {
        choose("Moving test picture")
        val screen = device.selected!!
        press("Place")
        press("Home Space")
        compose.until("the window") { scene.sceneTester.spatialCapabilities.isEmpty() || SpatialCapability.SPATIAL_UI !in scene.sceneTester.spatialCapabilities }
        assertThat(environment.preferredPassthroughOpacity).isEqualTo(SpatialEnvironment.NO_PASSTHROUGH_OPACITY_PREFERENCE)
        // There is nothing to place in a window.
        assertThat(isThere(hasText("Back to the start"))).isFalse()
        press("Full Space")
        compose.until("the room") { isThere("screen 0") }
        compose.until("the picture") { device.hasPicture }
        assertThat(device.selected).isSameInstanceAs(screen)
        assertThat(screen.flatDisplay).isFalse()
        // It never went away, so nothing had to be connected anew.
        assertThat(screen.state.value.viewer.state).isEqualTo(PlayerState.Live)
        assertThat(screen.state.value.viewer.reconnects).isEqualTo(0)
    }

    @Test fun `sound comes from the screen that it belongs to`() {
        choose("Moving test picture")
        val place = device.selected!!.soundPlace.value!!
        val track = AudioTrack.Builder()
            .setAudioAttributes(AudioAttributes.Builder().setUsage(AudioAttributes.USAGE_MEDIA).build())
            .setAudioFormat(AudioFormat.Builder().setSampleRate(48_000).setEncoding(AudioFormat.ENCODING_PCM_FLOAT).setChannelMask(AudioFormat.CHANNEL_OUT_STEREO).build())
            .build()
        place(track)
        assertThat(scene.spatialAudioTrackTester.isCurrentPointSource(track, picture())).isTrue()
    }

    @Test fun `surroundings as the user wants them`() {
        choose("Moving test picture")
        press("Place")
        press("Dark")
        assertThat(environment.preferredPassthroughOpacity).isEqualTo(0f)
        assertThat(environment.preferredSpatialEnvironment).isNotNull()
        press("Your room")
        assertThat(environment.preferredPassthroughOpacity).isEqualTo(1f)
        assertThat(environment.preferredSpatialEnvironment).isNull()
        press("Your room, dimmed")
        assertThat(environment.preferredPassthroughOpacity).isWithin(0.2f).of(0.3f)
        assertThat(environment.preferredSpatialEnvironment).isNotNull()
        assertThat(device.receiver.store.settings.value.surroundings).isEqualTo(Surroundings.DimRoom)
    }

    @Test fun `the size slider waits until it is let go`() {
        choose("Moving test picture")
        press("Place")
        val slider = compose.onNode(hasContentDescription("Size") and SemanticsMatcher.keyIsDefined(SemanticsActions.SetProgress))
        slider.performScrollTo().performSemanticsAction(SemanticsActions.SetProgress) { set -> check(set(2000f)) }
        compose.waitForIdle()
        assertThat(device.selected!!.sizeDp.value).isWithin(1f).of(2000f)
        press("Small")
        assertThat(device.selected!!.sizeDp.value).isEqualTo(640f)
        press("Pixel for pixel")
        // 1920 pixels where the display has 1.47 times 1267 for something as wide as it is far away.
        assertThat(fieldOfView(device.selected!!.sizeDp.value)).isWithin(1f).of(54.5f)
    }

    @Test fun `knows how large the picture appears once it may track the head`() {
        choose("Moving test picture")
        device.allow(HEAD_TRACKING)
        assertThat(session.trackHead()).isTrue()
        assertThat(session.config.deviceTracking).isEqualTo(DeviceTrackingMode.SPATIAL)
        scene.createTester<SurfaceEntityTester>(picture()).perceivedResolutionResult = PerceivedResolutionResult.Success(IntSize2d(600, 338))
        val before = device.selected!!.viewer.stats().surface.width
        compose.until("fewer pixels for a distant screen", seconds = 30) {
            device.pass(500)
            compose.mainClock.advanceTimeBy(500)
            device.selected!!.viewer.stats().surface.width < before
        }
        assertThat(device.selected!!.viewer.stats().surface.width).isIn(700..1200)
        pauseTracking()
    }

    @Test fun `adds the address of a computer to look at`() {
        compose.until("the sources") { isThere("start") }
        press("Settings")
        compose.onAllNodes(hasSetTextAction())[0].performScrollTo().performTextInput("10.1.2.3")
        press("Add")
        compose.until("the address") { device.receiver.store.settings.value.network.extraIps == "10.1.2.3" }
        press("Remove 10.1.2.3")
        compose.until("no address") { device.receiver.store.settings.value.network.extraIps.isEmpty() }
    }

    @Test fun `says what it is waiting for`() {
        open("Camera 1")
        assertThat(isThere("message")).isTrue()
        assertThat(isThere(hasText("Connecting to Camera 1"))).isTrue()
        assertThat(isThere("controls")).isTrue()

        device.ndi.startSending()
        compose.until("the picture") { device.hasPicture }
        assertThat(isThere("message")).isFalse()

        // The last picture stays, with a note that it is an old one.
        device.ndi.stopSending()
        compose.until("the note") { isThere("notice") }
        assertThat(isThere(hasText("Reconnecting to Camera 1"))).isTrue()
        assertThat(device.hasPicture).isTrue()
        assertThat(isThere("message")).isFalse()

        device.ndi.startSending()
        compose.until("the picture to move again") { !isThere("notice") }
        assertThat(device.selected!!.state.value.viewer.state).isEqualTo(PlayerState.Live)
    }

    @Test fun `shows names of every kind, and the format beside them`() {
        val names = arrayOf(
            "OB VAN 12 - NORTH STAND GATE 4 (Camera 17 - Super Slow Motion behind the goal, left side)",
            "استوديو (كاميرا ١)", "📷 ÉMETTEUR (🎥 Caméra №1)", "スタジオ (カメラ1)", "STUDIO ()",
        )
        compose.until("the library") { device.receiver.engine.state.value.sources.size == 3 }
        device.ndi.offer(*names)
        compose.until("the names", { device.describe() }) { device.receiver.engine.state.value.sources.map { it.name }.toSet() == names.toSet() }
        device.ndi.startSending()
        for (source in device.receiver.engine.state.value.sources) {
            if (device.screens.isNotEmpty()) press("Sources")
            press(source.channel.asName())
            compose.until("a picture of ${source.name}", { device.describe() }) { device.hasPicture && device.selected!!.state.value.source.name == source.name }
            // A long name must not push it out, nor an Arabic one turn it around.
            compose.until("the format beside ${source.name}", seconds = 5) { compose.canRead("1920 × 1080p60") }
        }
    }

    @Test fun `frames a camera that is on air`() {
        open("Camera 1")
        device.ndi.startSending()
        compose.until("the picture") { device.hasPicture }
        assertThat(isThere("tally")).isFalse()
        device.ndi.sendMetadata("""<ndi_tally_echo on_program="true" on_preview="false"/>""")
        compose.until("the frame") { isThere("tally") }
        // Around the picture, not on it.
        assertThat(node("tally").size.width).isGreaterThan(node("screen 0").size.width)
        device.ndi.sendMetadata("""<ndi_tally_echo on_program="false" on_preview="false"/>""")
        compose.until("no frame") { !isThere("tally") }
    }

    @Test fun `steers a camera, and stops it whatever happens`() {
        open("Camera 1")
        device.ndi.startSending(camera = true)
        compose.until("the camera") { device.hasPicture && device.selected!!.state.value.viewer.ptz }
        press("Adjust")
        press("Camera")
        val joystick = compose.onNode(hasContentDescription("Pan and tilt. Drag to move the camera"))
        joystick.performScrollTo().performTouchInput {
            down(center)
            moveTo(centerRight - Offset(4f, 0f))
        }
        // Pushing right turns the camera to the right, which NDI counts as negative.
        compose.until("the camera to turn", { device.ndi.cameraCommands.toString() }) { device.ndi.cameraCommands.any { it.startsWith("panTilt -0.9") } }

        // The panel goes away while the joystick is held.
        tap()
        assertThat(isThere("panel")).isFalse()
        compose.until("the camera to stop", { device.ndi.cameraCommands.toString() }) { device.ndi.cameraCommands.last().matches(Regex("panTilt -?0.000000 -?0.000000")) }

        press("Adjust")
        press("4")
        compose.until("the preset", { device.ndi.cameraCommands.toString() }) { device.ndi.cameraCommands.last().startsWith("recall 3 ") }
    }

    @Test fun `brings the screens back to where they were`() {
        choose("Moving test picture")
        val start = node("screen 0").poseInRoot
        val tester = scene.createTester<MovableComponentTester>(component<MovableComponent>("screen 0"))
        val ray = Ray(Vector3.Zero, Vector3.Forward)
        tester.triggerOnMoveStart(ray, Pose.Identity, Vector3.One, picture().parent!!)
        tester.triggerOnMoveUpdate(ray, Pose(Vector3(0.5f, 0.2f, 0f)), Vector3.One)
        tester.triggerOnMoveEnd(ray, Pose(Vector3(0.5f, 0.2f, 0f)), Vector3.One)
        compose.waitForIdle()
        assertThat((node("screen 0").poseInRoot.translation - start.translation).length).isGreaterThan(10f)
        press("Place")
        press("Back to the start")
        compose.until("the screen to be back") { (node("screen 0").poseInRoot.translation - start.translation).length < 1f }
        // And it can be moved again.
        assertThat(node("screen 0").components!!.filterIsInstance<MovableComponent>()).hasSize(1)
    }

    @Test fun `comes along with the user, if it may know where they are`() {
        choose("Moving test picture")
        val screen = device.selected!!
        press("Place")
        press("Come along with me")
        val asked = shadowOf(compose.activity).lastRequestedPermission
        assertThat(asked.requestedPermissions.toList()).containsExactly(HEAD_TRACKING)
        @Suppress("DEPRECATION")  // The way in which the answer arrives, whoever has asked.
        compose.activity.onRequestPermissionsResult(asked.requestCode, asked.requestedPermissions, intArrayOf(PackageManager.PERMISSION_DENIED))
        compose.waitForIdle()
        assertThat(isThere(hasText("For this the app must be allowed", substring = true))).isTrue()

        device.allow(HEAD_TRACKING)
        press("Come along with me")
        compose.until("tracking") { session.config.deviceTracking == DeviceTrackingMode.SPATIAL }
        compose.until("the picture to come along") { isThere("screen 0") && device.hasPicture }
        // It is the same screen in the same place, and it has not lost its source.
        assertThat(device.selected).isSameInstanceAs(screen)
        assertThat(screen.state.value.viewer.reconnects).isEqualTo(0)
        assertThat(isThere("panel")).isTrue()
        press("Come along with me")
        compose.until("the picture to stay where it is") { isThere("screen 0") && device.hasPicture }
        pauseTracking()
    }

    /** The simulated tracking only survives the end of a test if it has been paused before. */
    @Test
    @Config(qualifiers = "ar-rEG-ldrtl")
    fun `English stays English in Arabic surroundings`() {
        choose("Moving test picture")
        press("Adjust")
        press("Sound")
        for (text in listOf("1920 × 1080p60", "2 channels, 48 kHz")) assertThat(compose.directionOf(text)).isEqualTo(LayoutDirection.Ltr)
    }

    @Test fun `everything has the room it needs`() = checkThatEverythingFits()
    @Test @Config(fontScale = 1.3f) fun `everything has the room it needs with larger text`() = checkThatEverythingFits()
    @Test @Config(fontScale = 2f) fun `everything has the room it needs with the largest text`() = checkThatEverythingFits()

    private fun checkThatEverythingFits() {
        fun check(where: String) = assertWithMessage(where).that(compose.cutOffTexts()).isEmpty()
        compose.until("the sources") { device.receiver.engine.state.value.sources.size == 3 }
        check("Start")
        press("Settings")
        check("Settings")
        press("Close the panel")
        device.ndi.startSending(camera = true)
        choose("Camera 1")
        compose.until("the camera") { device.selected!!.state.value.viewer.ptz }
        val controls = listOf("Sources", "Adjust", "Place", "Home Space", "Close")
        for (label in controls) {
            val button = compose.onNodeWithText(label).assertIsDisplayed().fetchSemanticsNode()
            assertWithMessage(label).that(button.boundsInRoot.size).isEqualTo(button.size.toSize())  // All of it.
        }
        check("Controls")
        press("Adjust")
        for (tab in listOf("3D", "Cut-out", "Sound", "Signal", "Camera", "Details", "Picture")) {
            press(tab)
            if (tab == "Cut-out") press("Remove a colour")
            check(tab)
        }
        for (panel in listOf("Place", "Sources")) {
            press(panel)
            check(panel)
        }
    }

    private fun pauseTracking() {
        compose.activityRule.scenario.moveToState(Lifecycle.State.CREATED)
        compose.waitForIdle()
    }
}
