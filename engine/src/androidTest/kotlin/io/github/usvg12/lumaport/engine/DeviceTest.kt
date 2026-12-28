package io.github.usvg12.lumaport.engine

import android.graphics.Bitmap
import android.graphics.ColorSpace
import android.hardware.HardwareBuffer
import android.media.Image
import android.media.ImageReader
import android.os.Build
import android.os.SystemClock
import android.util.Log
import androidx.test.ext.junit.runners.AndroidJUnit4
import androidx.test.platform.app.InstrumentationRegistry
import com.google.common.truth.Truth.assertThat
import com.google.common.truth.Truth.assertWithMessage
import org.junit.After
import org.junit.Assume.assumeTrue
import org.junit.Test
import org.junit.runner.RunWith
import kotlin.math.abs

/**
 * What only an Android device can show: its graphics driver, its windows, its loudspeakers. Everything else is tested on
 * a computer. The measurements go to the system's log under the name DeviceTest.
 */
@RunWith(AndroidJUnit4::class)
class DeviceTest {
    private val context = InstrumentationRegistry.getInstrumentation().targetContext
    private val engine = LumaEngine(LumaEngine.Config(context.filesDir, context.cacheDir, "Device test", "1"))
    private val viewer = engine.createViewer()
    private val motion = NdiSource("Test picture", "test:motion")
    private val hdr = NdiSource("HDR test picture", "test:hdr")

    /** An emulator has the same system, but not the same speed. */
    private val emulator = Build.HARDWARE in setOf("ranchu", "goldfish", "cutf_cvm")

    @After fun tearDown() {
        viewer.close()
        engine.close()
    }

    private fun <T : Any> eventually(what: String, look: () -> T?): T {
        val seconds = if (emulator) 300 else 30
        val end = SystemClock.elapsedRealtime() + seconds * 1000
        while (true) {
            look()?.let { return it }
            assertWithMessage("$what within $seconds s; the last measurements were ${viewer.stats()}").that(SystemClock.elapsedRealtime()).isLessThan(end)
            Thread.sleep(20)
        }
    }

    private fun report(what: String) = Log.i("DeviceTest", "$what: ${viewer.stats()}")

    /** Pictures with ten bits for each colour can often not be read directly. The graphics processor can always copy them. */
    private fun Image.toBitmap(): Bitmap = checkNotNull(hardwareBuffer).use { buffer ->
        checkNotNull(Bitmap.wrapHardwareBuffer(buffer, ColorSpace.get(ColorSpace.Named.SRGB))).copy(Bitmap.Config.RGBA_F16, false)
    }

    /** Red, green and blue from 0 to 1. */
    private fun Bitmap.colorAt(x: Int, y: Int): List<Float> =
        getColor(x, y).convert(ColorSpace.get(ColorSpace.Named.SRGB)).run { listOf(red(), green(), blue()) }

    private fun reader(width: Int, height: Int, format: Int = HardwareBuffer.RGBA_8888) =
        ImageReader.Builder(width, height).setDefaultHardwareBufferFormat(format).setUsage(HardwareBuffer.USAGE_GPU_SAMPLED_IMAGE).setMaxImages(3).build()

    /** Hands every picture to [look] until that has seen enough. */
    private fun watch(source: NdiSource, width: Int, height: Int, look: (Image) -> Boolean) {
        // The engine prefers ten bits for each colour, but takes eight if there is nothing better. A reader has to know.
        for (format in listOf(HardwareBuffer.RGBA_1010102, HardwareBuffer.RGBA_8888)) {
            reader(width, height, format).use { reader ->
                viewer.setSurface(reader.surface)
                viewer.setViewSize(width, height)
                viewer.open(source)
                try {
                    // Before the first picture there is an empty one, which is tiny. The others are as large as the engine sees fit.
                    eventually("the pictures") { reader.acquireLatestImage()?.use { image -> true.takeIf { image.width > 64 && look(image) } } }
                    return
                } catch (e: UnsupportedOperationException) {
                    Log.i("DeviceTest", "Not $format: ${e.message}")
                } finally {
                    viewer.setSurface(null)
                }
            }
        }
        throw AssertionError("The engine draws in a format that this test does not know")
    }

    @Test fun drawsTheColorsThatWereSent() {
        val bars = listOf(
            listOf(.75f, .75f, .75f), listOf(.75f, .75f, 0f), listOf(0f, .75f, .75f), listOf(0f, .75f, 0f),
            listOf(.75f, 0f, .75f), listOf(.75f, 0f, 0f), listOf(0f, 0f, .75f),
        )
        var pictures = 0
        watch(motion, 1920, 1080) { picture ->
            val image = picture.toBitmap()
            // An emulator's OpenGL may not know such pictures, and then the copy is empty.
            if (emulator) assumeTrue(image.getColor(0, 0).alpha() > 0)
            for ((i, bar) in bars.withIndex()) {
                // A white line crosses the picture. It cannot be in two places at once.
                val seen = listOf(.35f, .65f).map { image.colorAt(((i + it) / 7 * image.width).toInt(), image.height * 3 / 10) }
                val off = seen.minOf { color -> color.zip(bar).maxOf { (a, b) -> abs(a - b) } }
                assertWithMessage("bar $i should be $bar and is $seen").that(off).isLessThan(0.012f)
            }
            for (x in listOf(.25f, .5f, .75f)) {
                assertWithMessage("the ramp at $x").that(image.colorAt((x * image.width).toInt(), image.height * 7 / 10)[1]).isWithin(0.012f).of(x)
            }
            ++pictures >= 10
        }
        report("Colours")
        assertThat(viewer.stats().gpuError).isEmpty()
        assertThat(viewer.stats().recoveries).isEqualTo(0)
    }

    @Test fun keepsUpWithTheSource() {
        for ((source, shape) in listOf(motion to (1920 to 1080), hdr to (1920 to 1080), motion to (3840 to 2160))) {
            val (width, height) = shape
            val start = SystemClock.elapsedRealtime()
            var first = viewer.stats()
            watch(source, width, height) {
                val elapsed = SystemClock.elapsedRealtime() - start
                if (elapsed < 2000) first = viewer.stats()  // Everything has to get going first.
                elapsed > 6000 && viewer.stats().shown > first.shown + 5
            }
            report("${source.url} on $width x $height")
            val last = viewer.stats()
            if (emulator) continue
            // Sixty pictures per second, none left out, each of them finished before the next one comes.
            assertThat(last.receivedFps).isWithin(2.0).of(60.0)
            assertThat(last.superseded - first.superseded).isLessThan(5)
            assertThat(last.latencyMs.p95).isLessThan(16.7)
        }
    }

    @Test fun survivesWindowsThatComeAndGo() {
        viewer.open(motion)
        repeat(20) { round ->
            // Of every size, and gone at any moment: before the first picture, or while one is being drawn.
            val width = 320 + 137 * round
            reader(width, width * 9 / 16).use { reader ->
                viewer.setSurface(reader.surface)
                viewer.setViewSize(width, width * 9 / 16)
                Thread.sleep(round * 11L)
                viewer.setSurface(null)
            }
        }
        var pictures = 0
        watch(motion, 1280, 720) { ++pictures >= 3 }
        assertThat(viewer.stats().gpuFailed).isFalse()
        report("Windows")
    }

    @Test fun playsSoundTheShortWay() {
        viewer.open(motion)
        viewer.setDirectAudio(true)
        val playing = eventually("the sound") { viewer.stats().audio.takeIf { it.playing && it.outputPath.startsWith("AAudio") && it.outputMs >= 0 } }
        assertThat(playing.direct).isTrue()
        assertThat(playing.rate).isEqualTo(engine.audioRate)
        Thread.sleep(3000)
        report("AAudio")
        with(viewer.stats().audio) {
            assertThat(this.playing).isTrue()
            assertThat(outputMs).isLessThan(if (emulator) 1000.0 else 100.0)
            // What an emulator sends comes in lumps.
            if (!emulator) assertThat(bufferedMs).isLessThan(100.0)
        }

        // On and off at any moment, and gone while it plays.
        repeat(20) {
            viewer.setDirectAudio(false)
            Thread.sleep(it * 3L)
            viewer.setDirectAudio(true)
            Thread.sleep(it * 7L)
        }
        eventually("the sound again") { viewer.stats().audio.takeIf { it.playing && it.outputPath.startsWith("AAudio") } }
        viewer.setDirectAudio(false)
        assertThat(viewer.stats().audio.direct).isFalse()
        viewer.setDirectAudio(true)
    }

    @Test fun playsSoundThroughATrack() {
        viewer.open(motion)
        TrackAudioOutput(viewer, engine.audioRate).use { output ->
            eventually("the sound") { true.takeIf { viewer.stats().audio.playing && output.latencyMs >= 0 } }
            Thread.sleep(3000)
            report("AudioTrack, ${output.latencyMs} ms, ${output.underruns} underruns")
            assertThat(viewer.stats().audio.playing).isTrue()
            assertThat(output.latencyMs).isLessThan(if (emulator) 1000.0 else 200.0)
        }
        repeat(10) { TrackAudioOutput(viewer, engine.audioRate).close() }
    }
}
