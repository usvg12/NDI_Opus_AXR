package io.github.usvg12.lumaport

import android.graphics.Canvas
import androidx.compose.ui.platform.ViewRootForTest
import androidx.compose.ui.test.SemanticsMatcher
import androidx.compose.ui.test.hasAnyDescendant
import androidx.compose.ui.test.hasClickAction
import androidx.compose.ui.test.hasContentDescription
import androidx.compose.ui.test.hasText
import androidx.compose.ui.test.isRoot
import androidx.compose.ui.test.junit4.v2.createAndroidComposeRule
import androidx.compose.ui.test.performClick
import androidx.compose.ui.test.performScrollTo
import androidx.core.graphics.createBitmap
import androidx.test.ext.junit.runners.AndroidJUnit4
import androidx.xr.arcore.testing.ArCoreTestRule
import androidx.xr.scenecore.testing.SceneCoreTestRule
import com.github.takahirom.roborazzi.captureRoboImage
import io.github.usvg12.lumaport.engine.PtzCommand
import org.junit.Assume.assumeTrue
import org.junit.Rule
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.annotation.Config

/** Draws every panel as it looks in the headset. There is nothing to compare them with: they are for looking at. */
@RunWith(AndroidJUnit4::class)
@Config(sdk = [35], qualifiers = "xhdpi")
class PanelPictures {
    @get:Rule(order = 0) val scene = SceneCoreTestRule()
    @get:Rule(order = 1) val tracking = ArCoreTestRule()
    @get:Rule(order = 2) val device = AppRule()
    @get:Rule(order = 3) val compose = createAndroidComposeRule<MainActivity>()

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

    private fun take(name: String, containing: SemanticsMatcher, without: SemanticsMatcher = hasText("Something that is nowhere")) {
        val root = compose.onNode(isRoot() and hasAnyDescendant(containing) and !hasAnyDescendant(without)).fetchSemanticsNode().root as ViewRootForTest
        val view = root.view
        compose.runOnUiThread { createBitmap(view.width, view.height).also { view.draw(Canvas(it)) } }.captureRoboImage("build/outputs/$folder/$name.png")
    }

    private var folder = "panels"

    @Test @Config(fontScale = 2f) fun `take them with the largest text`() {
        assumeTrue("Nobody is going to look at them", System.getProperty("roborazzi.test.record").toBoolean())
        folder = "panels-large-text"
        `take them`()
    }

    @Test fun `take them`() {
        val sources = hasText("Built-in pictures")
        compose.until("the sources") { device.receiver.engine.state.value.sources.size == 3 }
        take("1-start", sources)
        press("Settings")
        take("2-settings", hasText("Finding sources"))
        press("Close the panel")

        press("Camera 1")
        compose.waitForIdle()
        take("3-connecting", hasText("Connecting to Camera 1"), without = hasText("Home Space"))
        device.ndi.startSending(camera = true)
        compose.until("the camera") { device.hasPicture && device.selected!!.state.value.viewer.ptz }
        device.ndi.sendMetadata("""<ndi_tally_echo on_program="true" on_preview="false"/>""")
        Thread.sleep(1500)
        compose.waitForIdle()
        take("4-controls", hasText("Home Space"))
        press("Adjust")
        for ((i, tab) in listOf("Picture", "3D", "Cut-out", "Sound", "Signal", "Camera", "Details").withIndex()) {
            press(tab)
            if (tab == "Cut-out") press("Remove a colour")
            Thread.sleep(300)
            compose.waitForIdle()
            take("5-adjust-${i + 1}-$tab", hasContentDescription("Close the panel"))
        }
        device.selected!!.viewer.send(PtzCommand.AutoFocus)
        press("Place")
        take("6-place", hasContentDescription("Close the panel"))
        press("Sources")
        take("7-sources", hasContentDescription("Close the panel"))
        press("Moving test picture")
        compose.until("the test picture") { device.selected!!.state.value.let { it.source.url == "test:motion" && it.viewer.shown } }
        take("8-controls", hasText("Home Space"))
    }
}
