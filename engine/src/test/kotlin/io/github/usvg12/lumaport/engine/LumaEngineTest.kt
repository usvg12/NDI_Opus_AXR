package io.github.usvg12.lumaport.engine

import android.graphics.SurfaceTexture
import android.view.Surface
import com.google.common.truth.Truth.assertThat
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.runBlocking
import kotlinx.coroutines.withTimeout
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.jsonObject
import org.junit.After
import org.junit.Before
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder
import java.nio.ByteBuffer
import java.nio.ByteOrder
import kotlin.math.abs

/** The Kotlin API against the real engine: nothing here is mocked except NDI itself and the screen. */
class LumaEngineTest {
    @get:Rule val folder = TemporaryFolder()
    private lateinit var engine: LumaEngine

    private val fakeNdi: String = System.getProperty("lp.fakeNdi")!!
    private val motion = NdiSource("Test pattern", "test:motion")

    private class ValidSurface : Surface(SurfaceTexture(0)) {
        override fun isValid() = true
    }

    @Before fun setUp() {
        engine = LumaEngine(LumaEngine.Config(folder.newFolder(), folder.newFolder(), "Test headset 🥽", "1.0"))
    }

    @After fun tearDown() = engine.close()

    private fun waitFor(what: (EngineState) -> Boolean): EngineState = runBlocking {
        withTimeout(10_000) { engine.state.first(what) }
    }

    private fun Viewer.waitFor(what: (ViewerState) -> Boolean): ViewerState = runBlocking {
        withTimeout(10_000) { state.first(what) }
    }

    @Test fun `explains why there is no runtime, and recovers when there is`() = runBlocking<Unit> {
        engine.start(listOf("/nowhere/libndi.so"), NetworkSettings())
        assertThat(waitFor { it.runtime.status != RuntimeStatus.Starting }.runtime.status).isEqualTo(RuntimeStatus.NotFound)

        engine.start(listOf("/nowhere/libndi.so", fakeNdi), NetworkSettings(groups = "public, studio"))
        val state = waitFor { it.sources.size == 2 }
        assertThat(state.runtime.status).isEqualTo(RuntimeStatus.Ok)
        assertThat(state.runtime.version).isNotEmpty()
        assertThat(state.runtime.path).isEqualTo(fakeNdi)
        val camera = state.sources.single { it.host == "STUDIO" }
        assertThat(camera).isEqualTo(NdiSource("STUDIO (Camera 1)", "10.0.0.5:5961"))
        assertThat(camera.channel).isEqualTo("Camera 1")

        engine.setDiscovering(false)
        engine.setDiscovering(true)
        assertThat(waitFor { it.sources.size == 2 }.sources).containsExactlyElementsIn(state.sources)
    }

    @Test fun `plays pictures and sound`() {
        engine.createViewer().use { viewer ->
            assertThat(viewer.currentState.state).isEqualTo(PlayerState.Idle)
            viewer.setSurface(ValidSurface())
            viewer.setViewSize(1280, 720)
            viewer.open(motion)
            val live = viewer.waitFor { it.state == PlayerState.Live && it.video != null && it.audio != null }
            assertThat(live.source).isEqualTo(motion)
            assertThat(live.audio).isEqualTo(AudioInfo(48_000, 2))
            with(live.video!!) {
                assertThat(listOf(width, height)).containsExactly(1920, 1080).inOrder()
                assertThat(fps).isWithin(0.1).of(60.0)
                assertThat(hdr).isFalse()
                assertThat(content.layout).isEqualTo(StereoLayout.Mono)
                assertThat(aspectRatio(StereoLayout.Mono)).isWithin(0.01f).of(16f / 9)
            }

            // Somebody has to listen, or the sound never starts. It beeps once a second.
            val buffer = ByteBuffer.allocateDirect(480 * 8).order(ByteOrder.nativeOrder())
            var loudest = 0f
            repeat(200) {
                assertThat(viewer.renderAudio(buffer, 480)).isTrue()
                for (i in 0 until 960) loudest = maxOf(loudest, abs(buffer.getFloat(i * 4)))
                Thread.sleep(10)
            }
            assertThat(loudest).isGreaterThan(0.01f)
            assertThat(viewer.renderAudio(ByteBuffer.allocateDirect(8), 480)).isFalse()  // Too small.

            val stats = viewer.stats()
            assertThat(stats.receivedFps).isWithin(8.0).of(60.0)
            assertThat(stats.audio.playing).isTrue()
            assertThat(stats.audio.channels).isEqualTo(2)

            viewer.setDirectAudio(true)
            assertThat(viewer.stats().audio.direct).isTrue()
            viewer.setDirectAudio(false)
            assertThat(viewer.stats().audio.direct).isFalse()

            viewer.stop()
            viewer.waitFor { it.state == PlayerState.Idle }
        }
    }

    @Test fun `every setting arrives where it belongs`() {
        fun parse(text: String): JsonObject = Json.parseToJsonElement(text).jsonObject
        engine.createViewer().use { viewer ->
            // All different, so that no two can be mixed up unnoticed.
            viewer.setPlayback(
                PlaybackSettings(Precision.Fastest, preview = true, audio = false, smooth = true, audioDelayMs = 42, tallyProgram = true, tallyPreview = false),
            )
            viewer.setPicture(
                PictureSettings(
                    ColorMatrix.Bt2020, fullRange = true, brightness = 0.125f, contrast = 1.25f, saturation = 1.5f, gamma = 2.5f, sharpness = 0.25f,
                    deinterlace = false, allowHdr = false, hdrPeakNits = 600f, layout = StereoLayout.TopBottom, swapEyes = false, flatDisplay = true,
                ),
            )
            viewer.setCutout(CutoutSettings(useAlpha = false, key = true, 0.125f, 0.25f, 0.375f, similarity = 0.5f, smoothness = 0.625f, spill = 0.75f))
            viewer.setSound(SoundSettings(volume = 0.5f, muted = true, ChannelMode.Pair, firstChannel = 6, LevelReference.Ebu))
            assertThat(parse(viewer.describeSettings())).isEqualTo(
                parse(
                    """
                    {"playback":{"precision":2,"preview":true,"audio":false,"smooth":true,"audioDelayMs":42,"tallyProgram":true,"tallyPreview":false},
                     "picture":{"matrix":"BT.2020","fullRange":true,"brightness":0.125,"contrast":1.25,"saturation":1.5,"gamma":2.5,"sharpness":0.25,
                        "deinterlace":false,"allowHdr":false,"hdrPeakNits":600,"layout":"topBottom","swapEyes":false,"singleEye":true,"exactSize":true},
                     "cutout":{"useAlpha":false,"opaque":true,"key":true,"color":[0.125,0.25,0.375],"similarity":0.5,"smoothness":0.625,"spill":0.75},
                     "sound":{"volume":0.5,"muted":true,"channelMode":1,"firstChannel":6,"reference":3}}
                    """,
                ),
            )
            // The defaults on both sides agree as well.
            val untouched = engine.createViewer()
            val before = untouched.describeSettings()
            untouched.setPlayback(PlaybackSettings())
            untouched.setPicture(PictureSettings())
            untouched.setCutout(CutoutSettings())
            untouched.setSound(SoundSettings())
            assertThat(parse(untouched.describeSettings())).isEqualTo(parse(before))
            untouched.close()
        }
    }

    @Test fun `several viewers live side by side`() {
        val viewers = List(3) { engine.createViewer() }
        assertThat(viewers.map { it.id }.toSet()).hasSize(3)
        viewers[0].open(motion)
        viewers[1].open(NdiSource("Stereo", "test:stereo"))
        viewers[1].waitFor { it.video?.content?.layout == StereoLayout.SideBySide }
        viewers[0].waitFor { it.state == PlayerState.Live }
        assertThat(viewers[2].currentState.state).isEqualTo(PlayerState.Idle)
        viewers[0].setActive(false)
        viewers[0].waitFor { it.state == PlayerState.Paused }
        viewers[0].setActive(true)
        viewers[0].waitFor { it.state == PlayerState.Live }
        viewers.forEach { it.close() }
        waitFor { it.viewers.isEmpty() }
    }

    @Test fun `nothing done too late does any harm`() {
        val viewer = engine.createViewer()
        viewer.setDirectAudio(true)
        viewer.open(motion)
        viewer.close()
        viewer.close()
        viewer.open(motion)
        viewer.setSurface(ValidSurface())
        viewer.setPicture(PictureSettings())
        viewer.send(PtzCommand.PanTilt(1f, 0f))
        assertThat(viewer.renderAudio(ByteBuffer.allocateDirect(64), 8)).isFalse()
        assertThat(viewer.stats()).isEqualTo(ViewerStats())
        engine.close()
        engine.close()
        runBlocking { engine.start(listOf(fakeNdi), NetworkSettings()) }
        assertThat(engine.createViewer().id).isEqualTo(0)
    }
}
