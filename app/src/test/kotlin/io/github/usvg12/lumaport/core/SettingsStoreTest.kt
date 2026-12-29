package io.github.usvg12.lumaport.core

import androidx.test.ext.junit.runners.AndroidJUnit4
import com.google.common.truth.Truth.assertThat
import io.github.usvg12.lumaport.engine.NdiSource
import io.github.usvg12.lumaport.engine.NetworkSettings
import io.github.usvg12.lumaport.engine.PictureSettings
import io.github.usvg12.lumaport.engine.SoundSettings
import io.github.usvg12.lumaport.engine.StereoLayout
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.runBlocking
import kotlinx.coroutines.test.TestScope
import kotlinx.coroutines.test.advanceTimeBy
import kotlinx.coroutines.test.runTest
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder
import org.junit.runner.RunWith
import org.robolectric.annotation.Config

@RunWith(AndroidJUnit4::class)
@Config(sdk = [35])
class SettingsStoreTest {
    @get:Rule val folder = TemporaryFolder()
    private val file get() = folder.root.resolve("settings.json")
    private fun read() = SettingsStore(file, TestScope()).settings.value

    private val camera = NdiSource("STUDIO (Camera 1)", "10.0.0.5:5961")
    private val changed = AppSettings(
        network = NetworkSettings(extraIps = "10.0.0.5", groups = "public,studio"),
        surroundings = Surroundings.Dark,
        audioRoute = AudioRoute.Direct,
        screens = listOf(SavedScreen(camera, 900f)),
        hideControls = false,
    ).with(camera, SourceSettings(layout = StereoLayout.TopBottom, picture = PictureSettings(brightness = 0.25f), sound = SoundSettings(volume = 0.5f)))

    @Test fun `remembers everything`() = runBlocking<Unit> {
        val store = SettingsStore(file, TestScope())
        assertThat(store.settings.value).isEqualTo(AppSettings())
        store.update { changed }
        store.save()
        assertThat(read()).isEqualTo(changed)
        assertThat(read().of(camera).picture.brightness).isEqualTo(0.25f)
    }

    @OptIn(ExperimentalCoroutinesApi::class)
    @Test fun `writes by itself, but not at every step of a slider`() = runTest {
        val store = SettingsStore(file, backgroundScope)
        repeat(20) { step ->
            store.update { it.with(camera, SourceSettings(sound = SoundSettings(volume = step / 20f))) }
            advanceTimeBy(100)
        }
        assertThat(file.exists()).isFalse()
        advanceTimeBy(600)
        // Writing happens on a thread of its own.
        val end = System.nanoTime() + 5_000_000_000
        while (!file.exists() && System.nanoTime() < end) Thread.sleep(5)
        assertThat(read().of(camera).sound.volume).isEqualTo(0.95f)
    }

    @Test fun `survives a damaged file, and one from another version`() {
        for (damaged in listOf("", "{", "[]", "null", "\u0000\u0000", """{"screens":[{"sizeDp":"wide"}]}""", """{"network":7}""")) {
            file.writeText(damaged)
            assertThat(read()).isEqualTo(AppSettings())
        }
        file.writeText("""{"surroundings":"Underwater","newThing":{"a":1},"hideControls":false}""")
        assertThat(read()).isEqualTo(AppSettings(hideControls = false))
    }

    @Test fun `goes on when there is no room, and writes once there is`() = runBlocking<Unit> {
        val obstacle = folder.newFile("folder")
        fun open() = SettingsStore(obstacle.resolve("settings.json"), TestScope())
        val store = open()
        assertThat(store.settings.value).isEqualTo(AppSettings())
        store.update { changed }
        store.save()
        assertThat(store.settings.value).isEqualTo(changed)
        assertThat(obstacle.delete()).isTrue()
        store.save()
        assertThat(open().settings.value).isEqualTo(changed)
    }

    @Test fun `forgets the sources that have not been changed for longest`() {
        var settings = AppSettings()
        val loud = SourceSettings(sound = SoundSettings(volume = 0.1f))
        for (i in 1..150) settings = settings.with(NdiSource("Source $i"), loud)
        assertThat(settings.sources).hasSize(100)
        assertThat(settings.sources.keys.first()).isEqualTo("Source 51")
        settings = settings.with(NdiSource("Source 51"), loud.copy(layout = StereoLayout.Mono)).with(NdiSource("Another"), loud)
        assertThat(settings.sources).hasSize(100)
        assertThat(settings.sources.keys).contains("Source 51")
        assertThat(settings.sources.keys).doesNotContain("Source 52")
        // What is as it would be anyway takes no room.
        assertThat(settings.with(NdiSource("Another"), SourceSettings()).sources).hasSize(99)
    }
}
