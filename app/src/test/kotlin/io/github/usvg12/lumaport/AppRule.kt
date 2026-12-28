package io.github.usvg12.lumaport

import android.app.Application
import android.os.Looper
import androidx.compose.ui.semantics.SemanticsActions
import androidx.compose.ui.semantics.SemanticsNode
import androidx.compose.ui.test.SemanticsMatcher
import androidx.compose.ui.test.junit4.ComposeTestRule
import androidx.compose.ui.text.TextLayoutResult
import androidx.compose.ui.unit.LayoutDirection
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

    private val library get() = File(app.filesDir, "ndi/libndi-000001.so")
    /** The network that the app sees. */
    val ndi by lazy { FakeNdi(library) }

    /** As if the user had chosen the file before. */
    private fun supplyNdi() {
        library.parentFile!!.mkdirs()
        fakeNdi.copyTo(library, overwrite = true)
    }

    fun allow(permission: String) = shadowOf(app as Application).grantPermissions(permission)

    /** What there is to know when something has gone wrong. */
    fun describe() = Report.of(receiver).toString()

    override fun after() {
        if (withNdi) ndi.stopSending()
        screens.forEach { it.viewer.close() }
        if (withNdi) check(ndi.misuse.isEmpty()) { ndi.misuse.joinToString() }
        receiver.engine.close()
    }

    /** Lets time pass for everything that waits on the main thread. */
    fun pass(ms: Long) = shadowOf(Looper.getMainLooper()).idleFor(Duration.ofMillis(ms))

    /** The same until something has happened. For when the app is out of view, because Compose waits for it to return. */
    fun passUntil(what: String, condition: () -> Boolean) {
        val end = System.nanoTime() + 20_000_000_000L
        while (!condition()) {
            check(System.nanoTime() < end) { "Did not happen in time: $what\n${describe()}" }
            pass(100)
            Thread.sleep(10)
        }
    }

    companion object {
        /** A library that the app cannot tell from NDI. */
        val fakeNdi = File(System.getProperty("lp.fakeNdi")!!)
    }
}

/** All texts there are, and how they are laid out. */
private fun ComposeTestRule.texts(): List<Pair<SemanticsNode, TextLayoutResult>> =
    onAllNodes(SemanticsMatcher.keyIsDefined(SemanticsActions.GetTextLayoutResult), useUnmergedTree = true).fetchSemanticsNodes().map { node ->
        val layouts = mutableListOf<TextLayoutResult>()
        check(node.config[SemanticsActions.GetTextLayoutResult].action!!(layouts))
        node to layouts.single()
    }

private val TextLayoutResult.text get() = layoutInput.text.text

/** Which way a text is written, or null if it is not there. From right to left, "1920 × 1080p60" reads "1080p60 × 1920". */
fun ComposeTestRule.directionOf(text: String): LayoutDirection? =
    texts().map { it.second }.singleOrNull { it.text == text }?.layoutInput?.layoutDirection

/** Whether all of [part] is there somewhere, on its own or in a longer text, and in the right order from left to right. */
fun ComposeTestRule.canRead(part: String): Boolean = texts().map { it.second }.any { layout ->
    val start = layout.text.indexOf(part)
    start >= 0 && !layout.isLineEllipsized(layout.getLineForOffset(start)) &&
        part.indices.map { layout.getBoundingBox(start + it).left }.zipWithNext().all { (one, next) -> one <= next }
}

/** Every text of which something is cut off, or a word broken in two. What is further down in a list is only out of sight. */
fun ComposeTestRule.cutOffTexts(): List<String> =
    texts().mapNotNull { (node, layout) ->
        val text = layout.text
        val visible = node.boundsInRoot
        val lines = 0 until layout.lineCount
        text.takeIf {
            layout.didOverflowHeight || !visible.isEmpty && visible.width < node.size.width - 1 ||
                lines.any { layout.getLineRight(it) - layout.getLineLeft(it) > node.size.width + 1 } ||
                lines.drop(1).any { line -> layout.getLineStart(line).let { text[it - 1].isLetterOrDigit() && text[it].isLetterOrDigit() } }
        }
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
