package io.github.usvg12.lumaport.ui

import androidx.compose.runtime.AbstractApplier
import androidx.compose.runtime.BroadcastFrameClock
import androidx.compose.runtime.Composition
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.Recomposer
import androidx.compose.ui.platform.LocalAccessibilityManager
import androidx.test.ext.junit.runners.AndroidJUnit4
import com.google.common.truth.Truth.assertThat
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.launch
import kotlinx.coroutines.test.advanceTimeBy
import kotlinx.coroutines.test.runTest
import org.junit.Test
import org.junit.runner.RunWith

@OptIn(ExperimentalCoroutinesApi::class)
@RunWith(AndroidJUnit4::class)
class UiStateTest {
    /** Shows nothing at all. */
    private object Nowhere : AbstractApplier<Unit>(Unit) {
        override fun insertTopDown(index: Int, instance: Unit) {}
        override fun insertBottomUp(index: Int, instance: Unit) {}
        override fun remove(index: Int, count: Int) {}
        override fun move(from: Int, to: Int, count: Int) {}
        override fun onClear() {}
    }

    @Test fun `controls that take long to draw stay as long as any others`() = runTest {
        val ui = UiState()
        val frames = BroadcastFrameClock()
        val recomposer = Recomposer(backgroundScope.coroutineContext)
        backgroundScope.launch(frames) { recomposer.runRecomposeAndApplyChanges() }
        val composition = Composition(Nowhere, recomposer)
        composition.setContent { CompositionLocalProvider(LocalAccessibilityManager provides null) { ui.HideControls(allowed = true) } }

        advanceTimeBy(60_000)
        assertThat(ui.controls).isTrue()
        frames.sendFrame(0)  // Only now have they been drawn.
        advanceTimeBy(UiState.HIDE_AFTER_MS)
        assertThat(ui.controls).isTrue()
        advanceTimeBy(1)
        assertThat(ui.controls).isFalse()
        composition.dispose()
    }
}
