package io.github.usvg12.lumaport

import android.app.Application
import android.os.Looper
import androidx.compose.ui.test.junit4.ComposeTestRule
import androidx.test.core.app.ApplicationProvider
import io.github.usvg12.lumaport.core.Receiver
import io.github.usvg12.lumaport.core.Report
import io.github.usvg12.lumaport.core.Screen
import org.junit.rules.ExternalResource
import org.robolectric.Shadows.shadowOf
import java.io.File
import java.time.Duration

/**
 * A device for the app to run on: a headset or not, with an NDI library or without. The engine is the real one; only
 * NDI and the display are not.
 */
class AppRule(private val headset: Boolean = true, private val withNdi: Boolean = true) : ExternalResource() {
    val app: LumaPortApp get() = ApplicationProvider.getApplicationContext()
    val receiver: Receiver get() = app.receiver
    val screens: List<Screen> get() = receiver.stage.state.value.screens
    val selected: Screen? get() = receiver.stage.state.value.selected

    /** The selected screen has a picture. */
    val hasPicture get() = selected?.state?.value?.viewer?.shown == true

    override fun before() {
        shadowOf(app.packageManager).setSystemFeature("android.software.xr.api.spatial", headset)
        if (withNdi) supplyNdi()
    }

    /** As if the user had chosen the file before. */
    fun supplyNdi() {
        val folder = File(app.filesDir, "ndi").apply { mkdirs() }
        File(System.getProperty("lp.fakeNdi")!!).copyTo(File(folder, "libndi-000001.so"), overwrite = true)
    }

    fun allow(permission: String) = shadowOf(app as Application).grantPermissions(permission)

    /** What there is to know when something has gone wrong. */
    fun describe() = Report.of(receiver).toString()

    override fun after() {
        screens.forEach { it.viewer.close() }
        receiver.engine.close()
    }

    /** Lets time pass for everything that waits on the main thread. */
    fun pass(ms: Long) = shadowOf(Looper.getMainLooper()).idleFor(Duration.ofMillis(ms))
}

/** The engine works in real time, unlike the test's clock. */
fun ComposeTestRule.until(what: String, describe: () -> String = { "" }, seconds: Int = 20, condition: () -> Boolean) {
    val end = System.nanoTime() + seconds * 1_000_000_000L
    while (true) {
        waitForIdle()
        if (condition()) return
        check(System.nanoTime() < end) { "Did not happen in time: $what\n${describe()}" }
        Thread.sleep(10)
    }
}
