package com.example.robotcontroller.ui

import kotlin.math.atan2
import kotlin.math.hypot
import kotlin.math.min

/**
 * Converts a thumb position into the polar pair the firmware expects.
 *
 * Kept free of Compose and Android types so the convention can be unit tested.
 * The convention is right-handed (x forward, y left, z up, anticlockwise
 * positive) and is specified in docs/ble-protocol.md; kinematics.c derives
 * wheel vectors from it, so rotating the zero point would silently rotate the
 * machine's idea of "forward" rather than failing loudly.
 *
 *     up    ->    0 deg   straight ahead
 *     left  ->  +90 deg
 *     right ->  -90 deg
 *     down  -> +/-180 deg astern
 */
object JoystickGeometry {

    /** Fraction of the travel treated as centred, to reject resting-thumb jitter. */
    const val DEAD_ZONE = 0.08f

    data class Polar(
        /** 0..100, matching DriveCommand's speed range. */
        val magnitude: Float,
        /** -180..180, zero pointing up. */
        val angleDegrees: Float,
    ) {
        companion object {
            val CENTRE = Polar(0f, 0f)
        }
    }

    /**
     * @param dx horizontal offset from the pad centre, in pixels, right positive
     * @param dy vertical offset from the pad centre, in pixels, **down positive**
     *           (the Android screen convention)
     * @param radius travel of the pad in pixels; offsets beyond it are clamped
     */
    fun fromOffset(dx: Float, dy: Float, radius: Float, deadZone: Float = DEAD_ZONE): Polar {
        if (radius <= 0f) return Polar.CENTRE

        val distance = hypot(dx, dy)
        val normalized = min(1f, distance / radius)
        if (normalized <= deadZone) return Polar.CENTRE

        // Rescale so the stick still reaches 0 and 100 either side of the dead
        // zone; without this the output would jump from 0 to deadZone*100.
        val magnitude = ((normalized - deadZone) / (1f - deadZone)) * 100f

        // Screen y grows downward, so a raw atan2 measures clockwise from the
        // +x axis. Shift by 90 degrees to put zero at the top, then negate to
        // make anticlockwise positive.
        var degrees = Math.toDegrees(atan2(dy, dx).toDouble()).toFloat() + 90f
        if (degrees > 180f) degrees -= 360f else if (degrees <= -180f) degrees += 360f

        return Polar(magnitude = magnitude, angleDegrees = -degrees)
    }

    /**
     * Rotation contribution of the left stick: its sideways component only, so
     * pushing straight up or down does not spin the machine.
     */
    fun rotationFrom(polar: Polar): Float =
        polar.magnitude * kotlin.math.sin(polar.angleDegrees * Math.PI.toFloat() / 180f)
}
