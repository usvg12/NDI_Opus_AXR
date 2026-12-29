package io.github.usvg12.lumaport.ui

import androidx.compose.foundation.gestures.detectTapGestures
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.Stable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import androidx.compose.runtime.withFrameNanos
import androidx.compose.ui.Modifier
import androidx.compose.ui.input.pointer.PointerEventPass
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.platform.LocalAccessibilityManager
import kotlinx.coroutines.delay

/** What the user is doing with the interface, as opposed to with the pictures. */
@Stable
class UiState {
    var panel by mutableStateOf<Panel?>(null)
        private set
    var tab by mutableStateOf(AdjustTab.Picture)
    var controls by mutableStateOf(true)
        private set

    /** The screens accompany the user through the room. */
    var following by mutableStateOf(false)
    /** They cannot, because the user has not allowed the app to know where they are looking. */
    var trackingRefused by mutableStateOf(false)

    /** Counts how often the screens have been called back to where they started. */
    var recentered by mutableIntStateOf(0)
        private set

    /** What became of the NDI library that the user has chosen. */
    var importResult by mutableStateOf<String?>(null)

    private var touches by mutableIntStateOf(0)

    fun open(panel: Panel?) {
        this.panel = panel
        importResult = null  // Old news.
        showControls()
    }

    fun adjust(tab: AdjustTab) {
        this.tab = tab
        open(Panel.Adjust)
    }

    /** For a tap on a picture. */
    fun toggleControls() {
        if (controls && panel == null) controls = false
        else open(null)
    }

    fun showControls() {
        controls = true
        touches++
    }

    fun recenter() {
        recentered++
    }

    /** Starts counting anew whenever the user does something. A tap that misses the buttons does nothing else. */
    fun Modifier.keepsControls() = pointerInput(Unit) {
        awaitPointerEventScope {
            while (true) {
                awaitPointerEvent(PointerEventPass.Initial)
                touches++
            }
        }
    }.pointerInput(Unit) { detectTapGestures {} }

    /** Takes the controls away when they have not been used for a while, so that nothing distracts from the picture. */
    @Composable
    fun HideControls(allowed: Boolean) {
        val accessibility = LocalAccessibilityManager.current
        LaunchedEffect(allowed, controls, panel, touches) {
            if (!allowed || !controls || panel != null) return@LaunchedEffect
            // Some people need longer, and with a screen reader nothing should vanish at all.
            val timeout = accessibility?.calculateRecommendedTimeoutMillis(HIDE_AFTER_MS, containsControls = true) ?: HIDE_AFTER_MS
            if (timeout == Long.MAX_VALUE) return@LaunchedEffect
            withFrameNanos {}  // Counts from when they can be seen. On a busy device, the first time takes a while.
            delay(timeout)
            controls = false
        }
    }

    companion object {
        const val HIDE_AFTER_MS = 7000L
    }
}

/** What the interface needs from the rest of the system. */
class Actions(
    val importLibrary: () -> Unit,
    val copyReport: () -> Unit,
    val openLink: (String) -> Unit,
    /** Between Home Space and Full Space. Null on devices that know no such thing. */
    val toggleSpace: (() -> Unit)?,
    val follow: (Boolean) -> Unit,
)
