package io.github.usvg12.lumaport.spatial

import kotlin.math.atan
import kotlin.math.cos
import kotlin.math.sin

/**
 * How far in front of the user the layout stands, in its own units (dp).
 *
 * Android XR scales an app with its distance, so that this is true wherever the user has put it.
 */
const val VIEWING_DISTANCE = 1152f

/** A place in the room and which way it faces. Units are dp and degrees; x goes right, y up, and z to the user. */
data class Spot(val x: Float = 0f, val y: Float = 0f, val z: Float = 0f, val pitch: Float = 0f, val yaw: Float = 0f)

private fun radians(degrees: Float) = Math.toRadians(degrees.toDouble()).toFloat()
private fun degrees(radians: Float) = Math.toDegrees(radians.toDouble()).toFloat()

/** Half the angle under which something of this size is seen. */
private fun halfAngle(size: Float, distance: Float = VIEWING_DISTANCE) = degrees(atan(size / 2 / distance))

/** So many degrees to the right of and above straight ahead, on a sphere around the user, and facing them. */
fun aroundUser(right: Float, up: Float, closer: Float = 0f): Spot {
    val distance = VIEWING_DISTANCE - closer
    return Spot(
        x = distance * sin(radians(right)) * cos(radians(up)),
        y = distance * sin(radians(up)),
        z = VIEWING_DISTANCE - distance * cos(radians(right)) * cos(radians(up)),
        pitch = up,
        yaw = -right,
    )
}

private const val SCREEN_GAP = 4f  // Degrees.

/**
 * Where to put the screen in [slot]: the first one in the middle, the next to its right and left, and the last
 * above. [sizes] has the width and height of the screens that there are, by slot.
 */
fun screenSpot(slot: Int, sizes: Map<Int, Pair<Float, Float>>): Spot {
    val (width, height) = sizes.getValue(slot)
    // An empty middle stays as wide as a normal screen, so that opening one there does not move the others.
    val (middleWidth, middleHeight) = sizes[0] ?: (1280f to 720f)
    val aside = halfAngle(middleWidth) + halfAngle(width) + SCREEN_GAP
    return when (slot) {
        0 -> Spot()
        1 -> aroundUser(right = aside, up = 0f)
        2 -> aroundUser(right = -aside, up = 0f)
        else -> aroundUser(right = 0f, up = halfAngle(middleHeight) + halfAngle(height) + SCREEN_GAP)
    }
}

/** Nearer to the user than any point of any screen, so that nothing can hide the controls. */
private const val IN_FRONT = 120f
private const val PANEL_GAP = 1.2f  // Degrees.
private const val LOWEST = 25f  // Degrees below the middle: looking further down is tiring.
private const val FURTHEST = 46f  // Degrees to the side.

/** For the controls: below a screen. In front of its lower edge if the screen is very large. */
fun belowScreen(screenHeight: Float, height: Float, closer: Float = 0f): Spot {
    val nearer = IN_FRONT + closer
    val natural = halfAngle(screenHeight) + PANEL_GAP + halfAngle(height, VIEWING_DISTANCE - nearer)
    return aroundUser(right = 0f, up = -minOf(natural, LOWEST), nearer)
}

/** For a panel: to the right or left of a screen. In front of its edge if the screen is very large. */
fun besideScreen(screenWidth: Float, width: Float, left: Boolean = false, closer: Float = 0f): Spot {
    val nearer = IN_FRONT + closer
    val natural = halfAngle(screenWidth) + PANEL_GAP + halfAngle(width, VIEWING_DISTANCE - nearer)
    val aside = minOf(natural, FURTHEST)
    return aroundUser(right = if (left) -aside else aside, up = 0f, nearer)
}
