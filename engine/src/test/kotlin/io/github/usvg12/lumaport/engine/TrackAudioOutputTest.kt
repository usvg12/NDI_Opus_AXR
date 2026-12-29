package io.github.usvg12.lumaport.engine

import android.media.AudioFormat
import android.media.AudioTrack
import com.google.common.truth.Truth.assertThat
import org.junit.After
import org.junit.Before
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config
import org.robolectric.annotation.Implementation
import org.robolectric.annotation.Implements
import org.robolectric.shadows.ShadowAudioTrack
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.util.concurrent.CopyOnWriteArrayList
import java.util.concurrent.atomic.AtomicBoolean
import java.util.concurrent.atomic.AtomicInteger
import kotlin.math.abs

@RunWith(RobolectricTestRunner::class)
@Config(sdk = [35])
class TrackAudioOutputTest {
    @get:Rule val folder = TemporaryFolder()
    private lateinit var engine: LumaEngine
    private val loudChunks = AtomicInteger()
    private val formats = CopyOnWriteArrayList<AudioFormat>()

    @Before fun setUp() {
        engine = LumaEngine(LumaEngine.Config(folder.newFolder(), folder.newFolder(), "Test", "1.0"))
        ShadowAudioTrack.addAudioDataListener { _, data, format ->
            formats += format
            val samples = ByteBuffer.wrap(data).order(ByteOrder.nativeOrder()).asFloatBuffer()
            if ((0 until samples.limit()).any { abs(samples[it]) > 0.01f }) loudChunks.incrementAndGet()
            Thread.sleep(5)  // Real tracks take as long as the sound does.
        }
    }

    @After fun tearDown() = engine.close()  // Robolectric forgets the listener by itself.

    private fun eventually(what: () -> Boolean) {
        val deadline = System.nanoTime() + 10_000_000_000
        while (!what()) {
            check(System.nanoTime() < deadline) { "Nothing happened" }
            Thread.sleep(5)
        }
    }

    @Test fun `plays what the viewer receives, from where it is told`() {
        val viewer = engine.createViewer()
        viewer.open(NdiSource("Test pattern", "test:motion"))
        val placed = CopyOnWriteArrayList<AudioTrack>()
        val output = TrackAudioOutput(viewer, engine.audioRate)
        output.setPlacement { placed += it }
        eventually { loudChunks.get() > 10 }
        with(formats.first()) {
            assertThat(encoding).isEqualTo(AudioFormat.ENCODING_PCM_FLOAT)
            assertThat(channelCount).isEqualTo(2)
            assertThat(sampleRate).isEqualTo(48_000)
        }
        eventually { placed.isNotEmpty() }
        val first = placed.last()
        assertThat(first.playState).isEqualTo(AudioTrack.PLAYSTATE_PLAYING)

        // Undoing a placement takes a new track, and playback goes on.
        output.setPlacement(null)
        eventually { first.state == AudioTrack.STATE_UNINITIALIZED }
        val before = loudChunks.get()
        eventually { loudChunks.get() > before + 5 }

        output.close()
        val after = loudChunks.get()
        Thread.sleep(50)
        assertThat(loudChunks.get()).isEqualTo(after)
        viewer.close()
    }

    @Test fun `goes on after the audio system has failed`() {
        val broken = AtomicBoolean(true)
        val failures = AtomicInteger()
        ShadowAudioTrack.addAudioDataListener { _, _, _ ->
            if (broken.get()) {
                failures.incrementAndGet()
                throw IllegalStateException("The audio server has died")
            }
        }
        val viewer = engine.createViewer()
        viewer.open(NdiSource("Test pattern", "test:motion"))
        val output = TrackAudioOutput(viewer, engine.audioRate)
        eventually { failures.get() == 2 }
        broken.set(false)
        val before = loudChunks.get()
        eventually { loudChunks.get() > before + 5 }
        output.close()
        viewer.close()
    }

    @Test
    @Config(shadows = [SimulatedTrack::class])
    fun `takes more time when the sound breaks up, and says how much`() {
        val viewer = engine.createViewer()
        val output = TrackAudioOutput(viewer, engine.audioRate)
        eventually { SimulatedTrack.bufferSize == 480 }  // 10 ms.
        SimulatedTrack.underruns = 1
        eventually { SimulatedTrack.bufferSize == 720 }
        Thread.sleep(50)
        assertThat(SimulatedTrack.bufferSize).isEqualTo(720)  // Once each time.
        SimulatedTrack.underruns = 2
        eventually { SimulatedTrack.bufferSize == 960 }
        assertThat(output.underruns).isEqualTo(2)
        assertThat(output.latencyMs).isWithin(8.0).of(20.0)
        output.close()
        viewer.close()
    }

    /** One that can be told to break up. What it is given can be heard after 20 ms. */
    @Implements(AudioTrack::class)
    class SimulatedTrack : ShadowAudioTrack() {
        private var written = 0L

        @Implementation protected fun native_get_underrun_count(): Int = underruns
        @Implementation protected fun native_set_buffer_size_frames(frames: Int): Int = frames.also { bufferSize = it }
        @Implementation override fun native_get_buffer_size_frames(): Int = bufferSize
        @Implementation override fun native_write_native_bytes(buffer: ByteBuffer, position: Int, size: Int, format: Int, blocking: Boolean): Int =
            super.native_write_native_bytes(buffer, position, size, format, blocking).also { written += it / 8 }
        @Implementation protected fun native_get_timestamp(frameAndTime: LongArray): Int {
            frameAndTime[0] = written - 960
            frameAndTime[1] = System.nanoTime()
            return AudioTrack.SUCCESS
        }

        companion object {
            @Volatile var underruns = 0
            @Volatile var bufferSize = 0
        }
    }

    @Test fun `stops by itself when the viewer is closed`() {
        val viewer = engine.createViewer()
        val output = TrackAudioOutput(viewer, engine.audioRate)
        eventually { formats.isNotEmpty() }
        viewer.close()
        output.close()
        output.setPlacement {}
        assertThat(output.latencyMs).isLessThan(0.0)
    }
}
