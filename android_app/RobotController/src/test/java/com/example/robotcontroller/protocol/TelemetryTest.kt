package com.example.robotcontroller.protocol

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class TelemetryTest {

    @Test
    fun `parses a battery-only frame`() {
        val telemetry = Telemetry.parse("<V,11.85>")!!
        assertEquals(11.85f, telemetry.batteryVolts!!, 0.001f)
        assertTrue(telemetry.drivers.isEmpty())
    }

    @Test
    fun `parses a driver-only frame, as sent when no divider is fitted`() {
        val telemetry = Telemetry.parse("<T,0,0,00><T,1,0,00><T,2,0,00><T,3,0,00>")!!
        assertNull(telemetry.batteryVolts)
        assertEquals(4, telemetry.drivers.size)
        assertEquals("FR", telemetry.drivers[0].label)
        assertEquals("RR", telemetry.drivers[3].label)
    }

    @Test
    fun `parses a full frame`() {
        val telemetry = Telemetry.parse("<V,12.10><T,0,0,00><T,1,2,01><T,2,4,02><T,3,1,40>")!!
        assertEquals(12.10f, telemetry.batteryVolts!!, 0.001f)
        assertEquals(TemperatureBand.OK, telemetry.driver(0)!!.band)
        assertEquals(TemperatureBand.T143, telemetry.driver(1)!!.band)
        assertEquals(TemperatureBand.T157, telemetry.driver(2)!!.band)
        assertEquals(TemperatureBand.T120, telemetry.driver(3)!!.band)
    }

    /**
     * A driver that never answered over UART is omitted entirely, so "silent"
     * stays distinguishable from "reporting 0" — which for a temperature is the
     * difference between no information and a reassuring one.
     */
    @Test
    fun `omitted drivers are absent, not defaulted`() {
        val telemetry = Telemetry.parse("<V,12.10><T,0,0,00><T,3,0,00>")!!
        assertEquals(2, telemetry.drivers.size)
        assertNull(telemetry.driver(1))
        assertNull(telemetry.driver(2))
    }

    @Test
    fun `decodes fault flags from the low byte of DRV_STATUS`() {
        val otpw = Telemetry.parse("<T,0,1,01>")!!.driver(0)!!
        assertTrue(otpw.hasFault)
        assertFalse(otpw.isOverTemperature)

        val ot = Telemetry.parse("<T,0,3,02>")!!.driver(0)!!
        assertTrue(ot.isOverTemperature)
        assertTrue(ot.hasFault)

        val short = Telemetry.parse("<T,0,0,0C>")!!.driver(0)!!
        assertTrue(short.isShorted)
        assertTrue(short.hasFault)
    }

    /**
     * The TMC2209 asserts open load routinely at standstill, so counting it as
     * a fault would light a warning that is on nearly always and thus ignored.
     */
    @Test
    fun `open load alone is not treated as a fault`() {
        val openLoad = Telemetry.parse("<T,0,0,C0>")!!.driver(0)!!
        assertTrue(openLoad.isOpenLoad)
        assertFalse(openLoad.hasFault)
    }

    @Test
    fun `tolerates fields added by a later firmware`() {
        val telemetry = Telemetry.parse("<V,10.40><T,0,0,00><X,something>")!!
        assertEquals(10.40f, telemetry.batteryVolts!!, 0.001f)
        assertEquals(1, telemetry.drivers.size)
    }

    @Test
    fun `rejects frames carrying nothing recognisable`() {
        assertNull(Telemetry.parse(""))
        assertNull(Telemetry.parse("<1,50.00>"))
        assertNull(Telemetry.parse("<V,abc>"))
        assertNull(Telemetry.parse("<T,0,0,ZZ>"))
        assertNull(Telemetry.parse("garbage"))
    }

    @Test
    fun `rejects a negative pack voltage`() {
        assertNull(Telemetry.parse("<V,-1.00>"))
    }

    @Test
    fun `an unknown band clamps to the hottest, never to OK`() {
        assertEquals(TemperatureBand.T157, TemperatureBand.of(9))
        assertEquals(TemperatureBand.OK, TemperatureBand.of(-1))
    }

    @Test
    fun `battery thresholds follow the 3S per-cell figures`() {
        assertEquals(10.50f, BatteryStatus.WARNING_VOLTS, 0.001f)
        assertEquals(9.90f, BatteryStatus.CRITICAL_VOLTS, 0.001f)
        assertEquals(12.60f, BatteryStatus.FULL_VOLTS, 0.001f)
    }

    @Test
    fun `classifies pack voltage`() {
        assertEquals(BatteryStatus.OK, BatteryStatus.of(12.4f))
        assertEquals(BatteryStatus.OK, BatteryStatus.of(10.51f))
        assertEquals(BatteryStatus.WARNING, BatteryStatus.of(10.50f)) // inclusive
        assertEquals(BatteryStatus.CRITICAL, BatteryStatus.of(9.90f)) // inclusive
        assertEquals(BatteryStatus.CRITICAL, BatteryStatus.of(0f))
    }
}
