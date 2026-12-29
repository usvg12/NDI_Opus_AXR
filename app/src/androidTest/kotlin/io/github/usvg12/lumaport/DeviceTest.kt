package io.github.usvg12.lumaport

import android.content.Intent
import android.os.Build
import android.os.SystemClock
import android.util.Log
import androidx.lifecycle.Lifecycle
import androidx.test.core.app.ActivityScenario
import androidx.test.ext.junit.runners.AndroidJUnit4
import androidx.test.platform.app.InstrumentationRegistry
import androidx.xr.runtime.Session
import androidx.xr.scenecore.scene
import com.google.common.truth.Truth.assertThat
import com.google.common.truth.Truth.assertWithMessage
import io.github.usvg12.lumaport.core.AppSettings
import io.github.usvg12.lumaport.core.AudioRoute
import io.github.usvg12.lumaport.core.Receiver
import io.github.usvg12.lumaport.core.Report
import io.github.usvg12.lumaport.core.Screen
import io.github.usvg12.lumaport.engine.NdiSource
import io.github.usvg12.lumaport.engine.PlayerState
import io.github.usvg12.lumaport.engine.Projection
import io.github.usvg12.lumaport.engine.StereoLayout
import org.junit.After
import org.junit.Assume.assumeNotNull
import org.junit.Before
import org.junit.Test
import org.junit.runner.RunWith

/**
 * The whole app on a real device: in the room if that is a headset, in its window otherwise. It shows the built-in
 * pictures, so it needs neither a network nor the NDI library. The app's own reports go to the system's log under the
 * name DeviceTest.
 */
@RunWith(AndroidJUnit4::class)
class DeviceTest {
    private val instrumentation = InstrumentationRegistry.getInstrumentation()
    private val app = instrumentation.targetContext.applicationContext as LumaPortApp
    private val receiver: Receiver get() = app.receiver
    private val screens: List<Screen> get() = receiver.stage.state.value.screens
    private val selected: Screen get() = checkNotNull(receiver.stage.state.value.selected)

    /** An emulator has the same system, but not the same speed. */
    private val emulator = Build.HARDWARE in setOf("ranchu", "goldfish", "cutf_cvm")

    private lateinit var scenario: ActivityScenario<MainActivity>

    private fun <T> onMain(work: () -> T): T {
        var result: Result<T>? = null
        instrumentation.runOnMainSync { result = runCatching(work) }
        return result!!.getOrThrow()
    }

    private fun eventually(what: String, look: () -> Boolean) {
        val seconds = if (emulator) 300 else 20
        val end = SystemClock.elapsedRealtime() + seconds * 1000
        while (!look()) {
            if (SystemClock.elapsedRealtime() > end) throw AssertionError("Not within $seconds s: $what\n${Report.of(receiver)}")
            Thread.sleep(50)
        }
    }

    /** Pictures keep reaching the display, on every screen. */
    private fun expectPictures(where: String) {
        for (screen in screens) {
            eventually("a picture $where") { screen.state.value.viewer.run { shown && state == PlayerState.Live } }
            val before = screen.viewer.stats().shown
            eventually("the next pictures $where") { screen.viewer.stats().shown > before + 5 }
            assertWithMessage(where).that(screen.viewer.stats().gpuError).isEmpty()
        }
        Log.i("DeviceTest", "$where: ${screens.map { it.viewer.stats() }}")
    }

    private fun open(picture: String, onNewScreen: Boolean = false) =
        onMain { receiver.stage.open(NdiSource("Test $picture", "test:$picture"), onNewScreen) }

    /** Null where there is no room to put anything in. */
    private fun session(): Session? {
        var session: Session? = null
        scenario.onActivity { session = it.window.decorView.getTag(androidx.xr.compose.R.id.compose_xr_session) as? Session }
        return session
    }

    @Before fun start() {
        onMain {
            screens.forEach(receiver.stage::close)
            receiver.store.update { AppSettings() }
        }
        scenario = ActivityScenario.launch(
            Intent(app, MainActivity::class.java).putExtra(MainActivity.EXTRA_SOURCE, "Test motion").putExtra(MainActivity.EXTRA_ADDRESS, "test:motion"),
        )
        eventually("the display") { selected.viewer.stats().surface.width > 0 }
    }

    @After fun end() {
        Log.i("DeviceTest", Report.of(receiver).toString())
        scenario.close()
    }

    @Test fun showsEveryTestPicture() {
        assertThat(selected.flatDisplay).isEqualTo(session() == null)
        for (picture in listOf("motion", "stereo", "cutout", "hdr")) {
            open(picture)
            expectPictures("of $picture")
        }
    }

    @Test fun showsSeveralScreensAtOnce() {
        for (picture in listOf("stereo", "cutout", "hdr")) open(picture, onNewScreen = true)
        assertThat(screens).hasSize(4)
        // A window has room for the selected one only.
        if (session() != null) expectPictures("on every screen")
        while (screens.size > 1) onMain { receiver.stage.close(screens.first()) }
        expectPictures("on the last screen")
    }

    @Test fun showsPicturesAllAround() {
        assumeNotNull(session())
        expectPictures("on a screen")
        for (projection in listOf(Projection.Vr180, Projection.Vr360, Projection.Flat)) for (layout in StereoLayout.entries) {
            onMain { selected.change { it.copy(projection = projection, layout = layout) } }
            expectPictures("as $projection, $layout")
        }
        assertThat(selected.flatDisplay).isFalse()
    }

    @Test fun keepsPlayingFromOneSpaceToTheOther() {
        assumeNotNull(session())
        val scene = session()!!.scene
        expectPictures("in the room")
        repeat(3) {
            onMain { scene.requestHomeSpace() }
            eventually("the window") { selected.flatDisplay }
            expectPictures("in the window")
            onMain { scene.requestFullSpace() }
            eventually("the room") { !selected.flatDisplay }
            expectPictures("in the room again")
        }
        assertThat(selected.state.value.viewer.reconnects).isEqualTo(0)
    }

    @Test fun comesBackAfterAnInterruption() {
        expectPictures("at first")
        repeat(3) {
            scenario.moveToState(Lifecycle.State.CREATED)
            eventually("a rest") { selected.state.value.viewer.state == PlayerState.Paused }
            scenario.moveToState(Lifecycle.State.RESUMED)
            expectPictures("after a rest")
        }
        scenario.recreate()
        expectPictures("in a new activity")
    }

    @Test fun playsSound() {
        for (route in AudioRoute.entries) {
            onMain { receiver.store.update { it.copy(audioRoute = route) } }
            eventually("sound, $route") { selected.viewer.stats().audio.run { playing && direct == (route == AudioRoute.Direct) } }
            Thread.sleep(2000)
            if (!emulator) assertThat(selected.viewer.stats().audio.playing).isTrue()  // One of those may well stutter.
            Log.i("DeviceTest", "Sound, $route: ${selected.viewer.stats().audio}, ${receiver.sound.outputLatencyMs} ms, ${receiver.sound.outputUnderruns} underruns")
        }
    }
}
