package com.example.robotcontroller.protocol

import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test
import java.util.Locale

/**
 * Covers the wire format against docs/ble-protocol.md. The firmware parses
 * these bytes with sscanf, so anything wrong here fails silently on the robot
 * rather than loudly in the app -- which is exactly why it is worth testing.
 */
class DriveCommandTest {

    private val defaultLocale: Locale = Locale.getDefault()

    @After
    fun restoreLocale() {
        Locale.setDefault(defaultLocale)
    }

    @Test
    fun `neutral command encodes all three fields as zero`() {
        assertEquals("<1,0.00>\n<2,0.00>\n<3,0.00>", DriveCommand.NEUTRAL.encode())
    }

    @Test
    fun `encodes each field into its own numbered frame`() {
        val command = DriveCommand.of(speed = 42.5f, angle = -90f, rotation = 12.25f)
        assertEquals("<1,42.50>\n<2,-90.00>\n<3,12.25>", command.encode())
    }

    /**
     * String.format without an explicit locale follows the device language: a
     * German tablet would emit "42,50", which sscanf("%f") truncates at the
     * comma -- the field count then fails and every frame is dropped.
     */
    @Test
    fun `uses a decimal point even under a comma locale`() {
        Locale.setDefault(Locale.GERMANY)
        val encoded = DriveCommand.of(42.5f, 0f, 0f).encode()
        assertTrue("expected a decimal point, got: $encoded", encoded.contains("42.50"))
    }

    @Test
    fun `always emits exactly two decimal places`() {
        val encoded = DriveCommand.of(1f, 2f, 3f).encode()
        assertEquals("<1,1.00>\n<2,2.00>\n<3,3.00>", encoded)
    }

    @Test
    fun `clamps speed to the range the firmware accepts`() {
        assertEquals(100f, DriveCommand.of(150f, 0f, 0f).speed)
        assertEquals(0f, DriveCommand.of(-5f, 0f, 0f).speed)
        assertEquals(100f, DriveCommand.of(100f, 0f, 0f).speed) // inclusive bound
    }

    @Test
    fun `clamps angle to plus or minus 180`() {
        assertEquals(180f, DriveCommand.of(0f, 200f, 0f).angle)
        assertEquals(-180f, DriveCommand.of(0f, -200f, 0f).angle)
        assertEquals(180f, DriveCommand.of(0f, 180f, 0f).angle) // inclusive bound
    }

    @Test
    fun `clamps rotation to plus or minus 100`() {
        assertEquals(100f, DriveCommand.of(0f, 0f, 300f).rotation)
        assertEquals(-100f, DriveCommand.of(0f, 0f, -300f).rotation)
    }

    /**
     * sscanf("%f") accepts the literal text "nan" and "inf", and the firmware
     * casts the parsed value to int32 in kinematics_compute(), which is
     * undefined behaviour for those. They must not reach the wire.
     */
    @Test
    fun `replaces non-finite input with zero`() {
        val command = DriveCommand.of(Float.NaN, Float.POSITIVE_INFINITY, Float.NEGATIVE_INFINITY)
        assertEquals(DriveCommand.NEUTRAL, command)
        assertEquals("<1,0.00>\n<2,0.00>\n<3,0.00>", command.encode())
    }

    @Test
    fun `encoded frame stays well under the firmware's 128 byte write cap`() {
        val longest = DriveCommand.of(-100f, -180f, -100f).encode()
        assertTrue("frame was ${longest.toByteArray().size} bytes", longest.toByteArray().size < 128)
    }

    @Test
    fun `isNeutral reports whether the machine is being asked to move`() {
        assertTrue(DriveCommand.NEUTRAL.isNeutral)
        assertTrue(!DriveCommand.of(0f, 0f, 1f).isNeutral)
    }
}
