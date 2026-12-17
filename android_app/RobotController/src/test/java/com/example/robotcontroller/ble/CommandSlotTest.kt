package com.example.robotcontroller.ble

import com.example.robotcontroller.protocol.DriveCommand
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class CommandSlotTest {

    private val slot = CommandSlot()

    private fun command(speed: Float) = DriveCommand.of(speed, 0f, 0f)

    @Test
    fun `starts idle and offers nothing`() {
        assertTrue(slot.isIdle)
        assertNull(slot.poll())
    }

    @Test
    fun `poll returns the offered command and marks it in flight`() {
        slot.offer(command(10f))
        assertEquals(command(10f), slot.poll())
        assertTrue(slot.hasWriteInFlight)
    }

    @Test
    fun `withholds a second frame until the first write completes`() {
        slot.offer(command(10f))
        slot.poll()
        slot.offer(command(20f))
        assertNull("must not issue a second concurrent GATT write", slot.poll())

        slot.onWriteComplete()
        assertEquals(command(20f), slot.poll())
    }

    /**
     * The behaviour that makes this a slot rather than a queue: frames are
     * absolute positions, so the operator's newest thumb position wins and
     * everything older is discarded instead of driving the robot along a path
     * seconds out of date.
     */
    @Test
    fun `keeps only the newest frame offered during a write`() {
        slot.offer(command(10f))
        slot.poll()

        slot.offer(command(20f))
        slot.offer(command(30f))
        slot.offer(command(40f))

        slot.onWriteComplete()
        assertEquals(command(40f), slot.poll())
        slot.onWriteComplete()
        assertNull("intermediate frames must be dropped, not queued", slot.poll())
    }

    @Test
    fun `completing a write with nothing pending leaves the slot idle`() {
        slot.offer(command(10f))
        slot.poll()
        slot.onWriteComplete()
        assertTrue(slot.isIdle)
        assertNull(slot.poll())
    }

    @Test
    fun `reset drops the pending frame and clears the in-flight flag`() {
        slot.offer(command(10f))
        slot.poll()
        slot.offer(command(20f))

        slot.reset()

        assertTrue(slot.isIdle)
        assertFalse(slot.hasWriteInFlight)
        assertNull(slot.poll())
    }

    /**
     * A rejected write releases the slot without a callback; the stream has to
     * recover on the next frame rather than stalling forever.
     */
    @Test
    fun `recovers after a write that was released without success`() {
        slot.offer(command(10f))
        slot.poll()
        slot.onWriteComplete()

        slot.offer(command(20f))
        assertEquals(command(20f), slot.poll())
    }
}
