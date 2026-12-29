package io.github.usvg12.lumaport.ui

import android.app.Activity
import android.app.Application
import android.content.Intent
import android.graphics.SurfaceTexture
import android.net.Uri
import android.view.Surface
import android.view.SurfaceHolder
import android.view.SurfaceView
import android.view.View
import android.view.ViewGroup
import android.view.WindowManager
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.test.assertIsDisplayed
import androidx.compose.ui.test.click
import androidx.compose.ui.test.hasClickAction
import androidx.compose.ui.test.hasContentDescription
import androidx.compose.ui.test.hasText
import androidx.compose.ui.test.junit4.v2.createAndroidComposeRule
import androidx.compose.ui.test.onNodeWithContentDescription
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.test.onRoot
import androidx.compose.ui.test.performClick
import androidx.compose.ui.test.performScrollTo
import androidx.compose.ui.test.performTouchInput
import androidx.compose.ui.unit.LayoutDirection
import androidx.compose.ui.unit.toSize
import androidx.test.ext.junit.runners.AndroidJUnit4
import androidx.test.platform.app.InstrumentationRegistry
import com.google.common.truth.Truth.assertThat
import com.google.common.truth.Truth.assertWithMessage
import io.github.usvg12.lumaport.AppRule
import io.github.usvg12.lumaport.MainActivity
import io.github.usvg12.lumaport.cutOffTexts
import io.github.usvg12.lumaport.directionOf
import io.github.usvg12.lumaport.engine.PlayerState
import io.github.usvg12.lumaport.engine.RuntimeStatus
import io.github.usvg12.lumaport.until
import org.junit.Before
import org.junit.Rule
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.Shadows.shadowOf
import org.robolectric.annotation.Config
import org.robolectric.shadows.ShadowBuild
import org.robolectric.shadows.ShadowSurfaceView
import java.io.ByteArrayInputStream

/** The app on a tablet or phone, which starts without an NDI library. */
@RunWith(AndroidJUnit4::class)
@Config(sdk = [35], qualifiers = "w1280dp-h800dp-land")
class FlatAppTest {
    @get:Rule(order = 0) val device = AppRule(headset = false, withNdi = false)
    @get:Rule(order = 1) val compose = createAndroidComposeRule<MainActivity>()

    private class RealSurface : Surface(SurfaceTexture(0)) {
        override fun isValid() = true
    }

    private fun isThere(text: String) = compose.onAllNodes(hasText(text)).fetchSemanticsNodes().isNotEmpty()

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

    private fun videoView(): SurfaceView? {
        fun find(view: View): SurfaceView? = when (view) {
            is SurfaceView -> view
            is ViewGroup -> (0 until view.childCount).firstNotNullOfOrNull { find(view.getChildAt(it)) }
            else -> null
        }
        return find(compose.activity.window.decorView)
    }

    /** The simulated window system never hands out a surface, so this does. */
    private fun giveSurface() {
        val view = videoView()!!
        val surface = RealSurface()
        val holder = object : SurfaceHolder by view.holder {
            override fun getSurface() = surface
        }
        for (callback in (view.holder as ShadowSurfaceView.FakeSurfaceHolder).callbacks) {
            callback.surfaceCreated(holder)
            callback.surfaceChanged(holder, 1, view.width, view.height)
        }
    }

    private fun choose(source: String) {
        compose.until("the runtime to be looked for") { device.receiver.engine.state.value.runtime.status != RuntimeStatus.Starting }
        press(source)
        giveSurface()
        compose.until("a picture of $source", { device.describe() }) { device.selected?.state?.value?.source?.name == source && device.hasPicture }
    }

    /** Chooses a file for the NDI library, or one that is no longer there. */
    private fun pick(content: ByteArray?) {
        press("Choose the file")
        val request = shadowOf(compose.activity).nextStartedActivityForResult.intent
        assertThat(request.action).isEqualTo(Intent.ACTION_OPEN_DOCUMENT)
        val uri = Uri.parse("content://files/${content?.size}")
        if (content != null) shadowOf(compose.activity.contentResolver).registerInputStream(uri, ByteArrayInputStream(content))
        shadowOf(compose.activity).receiveResult(request, Activity.RESULT_OK, Intent().setData(uri))
    }

    @Before fun setUp() = ShadowBuild.setSupportedAbis(arrayOf("x86_64"))

    @Test fun `asks for the NDI library, and uses it at once`() {
        compose.until("the question") { isThere("The NDI library is missing") }
        press("About NDI® at ndi.video")
        assertThat(shadowOf(compose.activity).nextStartedActivity.dataString).isEqualTo("https://ndi.video")
        shadowOf(device.app as Application).checkActivities(true)
        press("Choose the file")
        compose.until("the reason why nothing happens") { isThere("This device has no app to choose files with.") }
        shadowOf(device.app as Application).checkActivities(false)

        val library = AppRule.fakeNdi.readBytes()
        pick("This is the read-me".toByteArray())
        compose.until("the first explanation") { isThere("That is not the NDI library. The right file is called libndi.so.") }
        pick(library.copyOf().also { it[18] = 0x28 })
        compose.until("the second explanation") { isThere("That library is for another processor. Take the one from the arm64-v8a folder.") }
        pick(library.copyOf(library.size - 1))
        compose.until("the third explanation") { isThere("The end of that file is missing. Copy it to this device again.") }
        pick(null)
        compose.until("the fourth explanation") { isThere("The file could not be read.") }
        assertThat(device.receiver.library.hasImported()).isFalse()

        pick(library)
        compose.until("the sources", { device.describe() }) { isThere("Camera 1") }
        assertThat(isThere("The NDI library is missing")).isFalse()
        assertThat(isThere("STUDIO")).isTrue()
        assertThat(device.receiver.engine.state.value.runtime.status).isEqualTo(RuntimeStatus.Ok)
    }

    /** Somebody who sees nothing happen would choose the same file again and again. */
    private fun checkThatOutcomeIsSeen() {
        fun check(message: String) {
            compose.until("the explanation") { isThere(message) }
            compose.waitForIdle()
            val node = compose.onNodeWithText(message).fetchSemanticsNode()
            assertWithMessage("Visible part of \"$message\"").that(node.boundsInRoot.height).isWithin(1f).of(node.size.height.toFloat())
        }
        compose.until("the question") { isThere("The NDI library is missing") }
        pick("This is the read-me".toByteArray())
        val wrongFile = "That is not the NDI library. The right file is called libndi.so."
        check(wrongFile)
        press("Settings")
        assertThat(isThere(wrongFile)).isFalse()
        compose.onNodeWithText("Finding sources").assertIsDisplayed()
        pick(null)
        check("The file could not be read.")
    }

    @Test @Config(qualifiers = "w640dp-h400dp-land") fun `says beside the button what is wrong with a file`() = checkThatOutcomeIsSeen()
    @Test @Config(qualifiers = "w400dp-h400dp", fontScale = 2f) fun `says so with the largest text in the smallest window`() = checkThatOutcomeIsSeen()

    @Test fun `a source from before there was a library appears once there is one`() {
        val intent = Intent().putExtra(MainActivity.EXTRA_SOURCE, "STUDIO (Camera 1)")
        compose.runOnUiThread { InstrumentationRegistry.getInstrumentation().callActivityOnNewIntent(compose.activity, intent) }
        compose.until("the reason why there is no picture", { device.describe() }) { isThere("The NDI library is missing") }
        assertThat(isThere("Open Sources to add it.")).isTrue()
        giveSurface()
        press("Sources")
        pick(AppRule.fakeNdi.readBytes())
        compose.until("the library", { device.describe() }) { device.receiver.engine.state.value.runtime.status == RuntimeStatus.Ok }
        device.ndi.startSending()
        try {
            compose.until("the picture", { device.describe() }) { device.hasPicture }
        } finally {
            device.ndi.stopSending()
        }
        assertThat(isThere("The NDI library is missing")).isFalse()
    }

    @Test fun `lets go of the window before it disappears`() {
        choose("Moving test picture")
        val screen = device.selected!!
        val holder = videoView()!!.holder as ShadowSurfaceView.FakeSurfaceHolder
        for (callback in holder.callbacks) callback.surfaceDestroyed(holder)
        assertThat(screen.flatDisplay).isFalse()
        val shown = screen.viewer.stats().shown
        Thread.sleep(100)
        assertThat(screen.viewer.stats().shown).isEqualTo(shown)
        giveSurface()
        compose.until("the picture to go on") { screen.viewer.stats().shown > shown }
    }

    @Test fun `shows a picture without any NDI library`() {
        choose("Moving test picture")
        val screen = device.selected!!
        assertThat(screen.flatDisplay).isTrue()
        assertThat(screen.state.value.viewer.state).isEqualTo(PlayerState.Live)
        // As large as it fits, in its proper shape, and with exactly the pixels of the window.
        val view = videoView()!!
        assertThat(view.width / view.height.toFloat()).isWithin(0.01f).of(16f / 9)
        assertThat(view.width).isEqualTo(compose.activity.window.decorView.width)
        compose.until("one pixel for each of the window's") { screen.viewer.stats().surface.let { it.width == view.width && it.height == view.height } }
        assertThat(compose.activity.window.attributes.flags and WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON).isNotEqualTo(0)

        press("Close")
        assertThat(device.screens).isEmpty()
        assertThat(isThere("Built-in pictures")).isTrue()
        assertThat(compose.activity.window.attributes.flags and WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON).isEqualTo(0)
    }

    @Test fun `a tap on the picture hides the controls, one beside the buttons does not`() {
        choose("Moving test picture")
        compose.onNodeWithText("Adjust").assertIsDisplayed()
        // Between the volume and the edge of the bar there is nothing to press.
        val bar = compose.onNodeWithText("Adjust").fetchSemanticsNode().boundsInRoot
        compose.onRoot().performTouchInput { click(Offset(bar.center.x, bar.bottom + 6)) }
        compose.waitForIdle()
        assertThat(isThere("Adjust")).isTrue()

        compose.onRoot().performTouchInput { click(Offset(centerX, height * 0.3f)) }
        compose.waitForIdle()
        assertThat(isThere("Adjust")).isFalse()
        compose.onRoot().performTouchInput { click(Offset(centerX, height * 0.3f)) }
        compose.waitForIdle()
        assertThat(isThere("Adjust")).isTrue()
        compose.mainClock.advanceTimeBy(8000)
        assertThat(isThere("Adjust")).isFalse()
    }

    @Test fun `the picture stays in view while it is adjusted`() {
        choose("Moving test picture")
        press("Adjust")
        val picture = compose.runOnIdle { videoView()!!.let { view -> IntArray(2).also(view::getLocationInWindow)[0] + view.width } }
        val panel = compose.onNodeWithContentDescription("Close the panel").assertIsDisplayed().fetchSemanticsNode().boundsInRoot
        assertThat(picture.toFloat()).isLessThan(panel.left)
        press("Sound")
        press("Turn the sound off")
        assertThat(device.selected!!.state.value.settings.sound.muted).isTrue()

        // Back leads out of here step by step, and not out of the app.
        fun back() = compose.runOnIdle { compose.activity.onBackPressedDispatcher.onBackPressed() }.also { compose.waitForIdle() }
        press("Sources")
        press("Settings")
        back()
        assertThat(isThere("Built-in pictures")).isTrue()
        back()
        assertThat(isThere("Built-in pictures")).isFalse()
        assertThat(isThere("Adjust")).isTrue()
        assertThat(compose.activity.isFinishing).isFalse()
    }

    @Test
    @Config(qualifiers = "w411dp-h891dp-port")
    fun `everything fits on a phone`() {
        choose("Moving test picture")
        for (button in listOf("Sources", "Adjust", "Close")) compose.onNodeWithText(button).assertIsDisplayed()
        compose.onNodeWithContentDescription("Turn the sound off").assertIsDisplayed()
        press("Adjust")
        compose.onNodeWithText("Brightness").assertIsDisplayed()
        assertThat(videoView()!!.isShown).isTrue()
    }

    @Test
    @Config(qualifiers = "w891dp-h411dp-land")
    fun `everything fits on a phone on its side`() {
        choose("Moving test picture")
        for (button in listOf("Sources", "Adjust", "Close")) compose.onNodeWithText(button).assertIsDisplayed()
        press("Adjust")
        compose.onNodeWithText("Brightness").assertIsDisplayed()
        assertThat(videoView()!!.width).isGreaterThan(300)
    }

    @Test @Config(fontScale = 2f) fun `the largest text fits on a tablet`() = checkThatTextFits()
    @Test @Config(qualifiers = "w411dp-h891dp-port", fontScale = 2f) fun `the largest text fits on a phone`() = checkThatTextFits()
    @Test @Config(qualifiers = "w891dp-h411dp-land", fontScale = 2f) fun `the largest text fits on a phone on its side`() = checkThatTextFits()
    @Test @Config(qualifiers = "w400dp-h400dp", fontScale = 2f) fun `the largest text fits in the smallest window`() = checkThatTextFits()

    private fun checkThatTextFits() {
        fun check(where: String) = assertWithMessage(where).that(compose.cutOffTexts()).isEmpty()
        compose.until("the question") { isThere("The NDI library is missing") }
        check("Start")
        press("Settings")
        check("Settings")
        press("Close the panel")
        choose("Moving test picture")
        for (label in listOf("Sources", "Adjust", "Close")) {
            val button = compose.onNodeWithText(label).assertIsDisplayed().fetchSemanticsNode()
            assertWithMessage(label).that(button.boundsInRoot.size).isEqualTo(button.size.toSize())  // All of it.
        }
        check("Controls")
        press("Adjust")
        for (tab in listOf("3D", "Cut-out", "Sound", "Signal", "Details", "Picture")) {
            press(tab)
            if (tab == "Cut-out") press("Remove a colour")
            check(tab)
        }
        assertThat(videoView()!!.isShown).isTrue()
    }

    @Test
    @Config(qualifiers = "ar-rEG-ldrtl-w1280dp-h800dp-land")
    fun `English stays English in Arabic surroundings`() {
        choose("Moving test picture")
        press("Adjust")
        press("Sound")
        for (text in listOf("1920 × 1080p60", "2 channels, 48 kHz")) {
            compose.until("the words \"$text\"") { compose.directionOf(text) != null }
            assertThat(compose.directionOf(text)).isEqualTo(LayoutDirection.Ltr)
        }
    }

    @Test fun `remembers what was open`() {
        choose("Moving test picture")
        press("Adjust")
        press("Cut-out")
        press("Remove a colour")
        compose.until("the settings to be written") { device.app.filesDir.resolve("settings.json").let { it.exists() && "test:motion" in it.readText() && "cutout" in it.readText() } }
    }
}
