package com.example.robotcontroller.ble

import com.example.robotcontroller.protocol.DriveCommand

/**
 * Holds at most one outstanding joystick frame.
 *
 * Android's BLE stack accepts exactly one GATT operation at a time: issuing a
 * second write before `onCharacteristicWrite` arrives for the first fails, and
 * the failure is reported only as a return code.
 *
 * This is a slot and not a queue. Joystick frames are absolute positions, not
 * increments, so a backlog is worse than useless -- it would drive the machine
 * along a stale path some seconds behind the operator's thumb. Offering a frame
 * while a write is in flight overwrites the pending one, so latency stays bounded
 * by a single write no matter how far behind the radio falls.
 *
 * Not thread-safe by design. Every caller runs on the main dispatcher, which
 * makes the state machine single-threaded and removes the need for locking.
 */
internal class CommandSlot {

    private var pending: DriveCommand? = null
    private var inFlight: Boolean = false

    /** Records [command] as the frame to send next, replacing any earlier one. */
    fun offer(command: DriveCommand) {
        pending = command
    }

    /**
     * Returns the frame to write now and marks it in flight, or null if a write
     * is still outstanding or nothing is pending. The caller must eventually
     * call [onWriteComplete] for every non-null result.
     */
    fun poll(): DriveCommand? {
        if (inFlight) return null
        val next = pending ?: return null
        pending = null
        inFlight = true
        return next
    }

    /** Signals that the outstanding write finished, successfully or not. */
    fun onWriteComplete() {
        inFlight = false
    }

    /** Drops any pending frame and clears the in-flight flag, as on disconnect. */
    fun reset() {
        pending = null
        inFlight = false
    }

    val hasWriteInFlight: Boolean get() = inFlight

    val isIdle: Boolean get() = !inFlight && pending == null
}
