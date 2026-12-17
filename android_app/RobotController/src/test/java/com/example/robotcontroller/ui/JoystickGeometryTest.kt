package com.example.robotcontroller.ui

import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

/**
 * Locks down the angle convention specified in docs/ble-protocol.md:
 * right-handed, 0 forward, +90 left. kinematics.c on the firmware derives wheel
 * directions from these angles, so a sign flip here would not fail loudly -- it
 * would drive the machine sideways.
 */
class JoystickGeometryTest {

    private val radius = 100f
    private val tolerance = 0.01f

    @Test
    fun `centre is neutral`() {
        val polar = JoystickGeometry.fromOffset(0f, 0f, radius)
        assertEquals(JoystickGeometry.Polar.CENTRE, polar)
    }

    @Test
    fun `straight up is zero degrees`() {
        // Screen coordinates: up is negative y.
        val polar = JoystickGeometry.fromOffset(0f, -radius, radius)
        assertEquals(0f, polar.angleDegrees, tolerance)
        assertEquals(100f, polar.magnitude, tolerance)
    }

    @Test
    fun `right is minus ninety degrees`() {
        val polar = JoystickGeometry.fromOffset(radius, 0f, radius)
        assertEquals(-90f, polar.angleDegrees, tolerance)
    }

    @Test
    fun `left is plus ninety degrees`() {
        val polar = JoystickGeometry.fromOffset(-radius, 0f, radius)
        assertEquals(90f, polar.angleDegrees, tolerance)
    }

    @Test
    fun `down is at the plus or minus 180 boundary`() {
        val polar = JoystickGeometry.fromOffset(0f, radius, radius)
        assertEquals(180f, kotlin.math.abs(polar.angleDegrees), tolerance)
    }

    @Test
    fun `magnitude is clamped to 100 beyond the pad edge`() {
        val polar = JoystickGeometry.fromOffset(0f, -radius * 5f, radius)
        assertEquals(100f, polar.magnitude, tolerance)
    }

    @Test
    fun `angles stay inside the range the firmware accepts`() {
        for (degrees in 0 until 360) {
            val radians = Math.toRadians(degrees.toDouble())
            val polar = JoystickGeometry.fromOffset(
                dx = (radius * kotlin.math.cos(radians)).toFloat(),
                dy = (radius * kotlin.math.sin(radians)).toFloat(),
                radius = radius,
            )
            assertTrue(
                "angle ${polar.angleDegrees} out of range at $degrees deg",
                polar.angleDegrees >= -180f && polar.angleDegrees <= 180f,
            )
        }
    }

    @Test
    fun `dead zone suppresses a resting thumb`() {
        val justInside = radius * (JoystickGeometry.DEAD_ZONE - 0.01f)
        assertEquals(JoystickGeometry.Polar.CENTRE, JoystickGeometry.fromOffset(justInside, 0f, radius))
    }

    @Test
    fun `output resumes from zero at the dead zone edge, not from a step`() {
        val justOutside = radius * (JoystickGeometry.DEAD_ZONE + 0.001f)
        val polar = JoystickGeometry.fromOffset(0f, -justOutside, radius)
        assertTrue("expected a near-zero magnitude, got ${polar.magnitude}", polar.magnitude < 1f)
    }

    @Test
    fun `pushing the left stick straight up produces no rotation`() {
        val polar = JoystickGeometry.fromOffset(0f, -radius, radius)
        assertEquals(0f, JoystickGeometry.rotationFrom(polar), tolerance)
    }

    @Test
    fun `pushing the left stick sideways produces full rotation`() {
        val left = JoystickGeometry.fromOffset(-radius, 0f, radius)
        assertEquals(100f, JoystickGeometry.rotationFrom(left), tolerance)

        val right = JoystickGeometry.fromOffset(radius, 0f, radius)
        assertEquals(-100f, JoystickGeometry.rotationFrom(right), tolerance)
    }

    @Test
    fun `rotation never exceeds the firmware's range`() {
        for (degrees in 0 until 360) {
            val radians = Math.toRadians(degrees.toDouble())
            val polar = JoystickGeometry.fromOffset(
                dx = (radius * 2f * kotlin.math.cos(radians)).toFloat(),
                dy = (radius * 2f * kotlin.math.sin(radians)).toFloat(),
                radius = radius,
            )
            val rotation = JoystickGeometry.rotationFrom(polar)
            assertTrue("rotation $rotation out of range", rotation >= -100.01f && rotation <= 100.01f)
        }
    }
}
