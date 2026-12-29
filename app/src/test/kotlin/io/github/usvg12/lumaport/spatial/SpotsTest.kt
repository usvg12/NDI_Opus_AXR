package io.github.usvg12.lumaport.spatial

import com.google.common.truth.Truth.assertThat
import com.google.common.truth.Truth.assertWithMessage
import org.junit.Test
import kotlin.math.atan2
import kotlin.math.cos
import kotlin.math.hypot
import kotlin.math.sin
import kotlin.math.sqrt

/** Whatever the sizes, everything has to face the user, and nothing may hide anything that it should not. */
class SpotsTest {
    private data class Point(val x: Double, val y: Double, val z: Double) {
        /** As seen by the user: distance, and degrees to the right of and above straight ahead. */
        val distance get() = sqrt(x * x + y * y + (VIEWING_DISTANCE - z) * (VIEWING_DISTANCE - z))
        val right get() = Math.toDegrees(atan2(x, VIEWING_DISTANCE - z))
        val up get() = Math.toDegrees(atan2(y, hypot(x, VIEWING_DISTANCE - z)))
    }

    /** The point [x] to the right of and [y] above the middle of something that is at this spot. */
    private fun Spot.at(x: Float, y: Float): Point {
        val (p, w) = Math.toRadians(pitch.toDouble()) to Math.toRadians(yaw.toDouble())
        val (tiltedY, tiltedZ) = y * cos(p) to y * sin(p)
        return Point(this.x + x * cos(w) + tiltedZ * sin(w), this.y + tiltedY, z - x * sin(w) + tiltedZ * cos(w))
    }

    private fun Spot.corners(width: Float, height: Float) =
        listOf(-1, 1).flatMap { a -> listOf(-1, 1).map { b -> at(a * width / 2, b * height / 2) } }

    private val widths = generateSequence(480f) { it + 180 }.takeWhile { it <= 3000 }
    private val shapes = listOf(16f / 9, 4f / 3, 2.39f, 9f / 16)
    private val sizes = widths.flatMap { width -> shapes.map { width to width / it } }.toList()

    @Test fun `everything faces the user`() {
        val spots = sizes.flatMap { size ->
            (0..3).map { screenSpot(it, mapOf(0 to size, it to size)) } +
                listOf(belowScreen(size.second, 92f), besideScreen(size.first, 560f), besideScreen(size.first, 560f, left = true))
        }
        for (spot in spots) {
            // All corners of what faces somebody are equally far away from them.
            val distances = spot.corners(400f, 300f).map { it.distance }
            assertWithMessage("$spot").that(distances.max() - distances.min()).isLessThan(0.5)
        }
    }

    @Test fun `screens do not overlap`() {
        for (middle in sizes) for (other in sizes) {
            val all = mapOf(0 to middle, 1 to other, 2 to other, 3 to other)
            fun corners(slot: Int) = screenSpot(slot, all).corners(all.getValue(slot).first, all.getValue(slot).second)
            assertThat(corners(1).minOf { it.right }).isGreaterThan(corners(0).maxOf { it.right } + 2)
            assertThat(corners(2).maxOf { it.right }).isLessThan(corners(0).minOf { it.right } - 2)
            // Seen from below, straight edges appear bent, so compare the middles of the edges.
            val lowest = screenSpot(3, all).at(0f, -other.second / 2).up
            assertThat(lowest).isGreaterThan(screenSpot(0, all).at(0f, middle.second / 2).up + 2)
        }
    }

    @Test fun `an empty middle keeps its place`() {
        val screen = 1280f to 720f
        assertThat(screenSpot(1, mapOf(1 to screen))).isEqualTo(screenSpot(1, mapOf(0 to screen, 1 to screen)))
    }

    @Test fun `nothing hides the controls`() {
        for ((width, height) in sizes) for (bar in listOf(92f, 200f)) {  // With large text it takes more than one line.
            val controls = belowScreen(height, bar).corners(880f, bar) + besideScreen(width, 560f).corners(560f, 720f) + besideScreen(width, 560f, left = true).corners(560f, 720f)
            // No screen has any part that is nearer than its middle.
            for (corner in controls) assertThat(corner.distance).isLessThan(VIEWING_DISTANCE.toDouble())
        }
    }

    @Test fun `controls leave the picture alone unless it is very large`() {
        val (width, height) = 1280f to 720f
        val picture = Spot().corners(width, height)
        assertThat(besideScreen(width, 560f).at(-280f, 0f).right).isGreaterThan(picture.maxOf { it.right })
        assertThat(besideScreen(width, 560f, left = true).at(280f, 0f).right).isLessThan(picture.minOf { it.right })
        for (bar in listOf(92f, 200f)) assertThat(belowScreen(height, bar).at(0f, bar / 2).up).isLessThan(Spot().at(0f, -height / 2).up)
        // Within easy reach of the eyes even then.
        for ((w, h) in sizes) {
            assertThat(besideScreen(w, 560f).at(0f, 0f).right).isLessThan(46.1)
            assertThat(belowScreen(h, 92f).at(0f, 0f).up).isGreaterThan(-25.1)
        }
    }
}
