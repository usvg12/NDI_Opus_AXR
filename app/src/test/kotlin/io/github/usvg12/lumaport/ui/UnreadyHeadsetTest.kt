package io.github.usvg12.lumaport.ui

import androidx.activity.ComponentActivity
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.ui.test.hasText
import androidx.compose.ui.test.junit4.v2.createAndroidComposeRule
import androidx.test.ext.junit.runners.AndroidJUnit4
import androidx.xr.compose.platform.LocalSession
import androidx.xr.compose.platform.LocalSpatialCapabilities
import androidx.xr.compose.platform.SpatialCapabilities
import com.google.common.truth.Truth.assertThat
import io.github.usvg12.lumaport.AppRule
import org.junit.Rule
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.annotation.Config

@RunWith(AndroidJUnit4::class)
@Config(sdk = [35])
class UnreadyHeadsetTest {
    @get:Rule(order = 0) val device = AppRule()
    @get:Rule(order = 1) val compose = createAndroidComposeRule<ComponentActivity>()

    @Test fun `a headset that never says where the app is gets a window in the end`() {
        compose.setContent {
            CompositionLocalProvider(LocalSession provides null, LocalSpatialCapabilities provides SpatialCapabilities.NoCapabilities) {
                LumaPortTheme { App(device.receiver) }
            }
        }
        fun isThere() = compose.onAllNodes(hasText("Built-in pictures")).fetchSemanticsNodes().isNotEmpty()
        compose.mainClock.advanceTimeBy(2500)
        assertThat(isThere()).isFalse()
        compose.mainClock.advanceTimeBy(1000)
        assertThat(isThere()).isTrue()
    }
}
