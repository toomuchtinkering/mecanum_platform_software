package com.example.robotcontroller

import android.app.Application
import androidx.lifecycle.AndroidViewModel
import androidx.lifecycle.viewModelScope
import com.example.robotcontroller.ble.ConnectionState
import com.example.robotcontroller.ble.RobotBleClient
import com.example.robotcontroller.protocol.DriveCommand
import com.example.robotcontroller.ui.JoystickGeometry
import kotlinx.coroutines.Job
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.isActive
import kotlinx.coroutines.launch

/**
 * Owns the BLE client and the joystick stream.
 *
 * Living in a ViewModel means the connection survives rotation.
 */
class ControllerViewModel(application: Application) : AndroidViewModel(application) {

    private val client = RobotBleClient(application)

    val connection: StateFlow<ConnectionState> = client.state
    val devices = client.devices
    val framesSent = client.framesSent

    /** Robot status, or null when the firmware reports none. */
    val telemetry = client.telemetry

    private val _command = MutableStateFlow(DriveCommand.NEUTRAL)

    /** The frame currently being streamed; also what the readouts display. */
    val command: StateFlow<DriveCommand> = _command.asStateFlow()

    private var drive = JoystickGeometry.Polar.CENTRE
    private var rotation = 0f

    /** False whenever the UI is not in the foreground. See [setActive]. */
    private var active = false
    private var streamJob: Job? = null

    init {
        viewModelScope.launch {
            client.state.collect { syncStream() }
        }
    }

    // ------------------------------------------------------------------ input

    /** Right stick: travel speed and heading. */
    fun onDriveStick(polar: JoystickGeometry.Polar) {
        drive = polar
        recompute()
    }

    /** Left stick: only its sideways component turns the machine. */
    fun onRotationStick(polar: JoystickGeometry.Polar) {
        rotation = JoystickGeometry.rotationFrom(polar)
        recompute()
    }

    private fun recompute() {
        _command.value = DriveCommand.of(drive.magnitude, drive.angleDegrees, rotation)
    }

    // ----------------------------------------------------------- connection

    fun startScan() = client.startScan()

    fun stopScan() = client.stopScan()

    fun connect(address: String) = client.connect(address)

    fun disconnect() {
        releaseControls()
        client.disconnect()
    }

    fun missingPermissions(): List<String> = client.missingPermissions()

    val isBluetoothEnabled: Boolean get() = client.isBluetoothEnabled

    // -------------------------------------------------------------- streaming

    /**
     * Gates the stream on the UI being in the foreground.
     *
     * This is a safety property, not an optimisation. When the operator switches
     * apps or the screen locks, a neutral frame goes out and the stream halts, so
     * a machine in motion does not carry on with the last joystick position. The
     * firmware's 2 s data timeout is the backstop, not the first line of defence.
     */
    fun setActive(active: Boolean) {
        if (this.active == active) return
        this.active = active
        if (!active) releaseControls()
        syncStream()
    }

    private fun releaseControls() {
        drive = JoystickGeometry.Polar.CENTRE
        rotation = 0f
        _command.value = DriveCommand.NEUTRAL
        // Push the stop immediately rather than waiting for the next tick.
        client.send(DriveCommand.NEUTRAL)
    }

    private fun syncStream() {
        val shouldStream = active && connection.value is ConnectionState.Connected
        if (shouldStream) {
            if (streamJob?.isActive == true) return
            streamJob = viewModelScope.launch {
                while (isActive) {
                    client.send(_command.value)
                    delay(SEND_INTERVAL_MS)
                }
            }
        } else {
            streamJob?.cancel()
            streamJob = null
        }
    }

    override fun onCleared() {
        super.onCleared()
        client.close()
    }

    private companion object {
        /**
         * 10 Hz, as docs/ble-protocol.md specifies. Comfortably inside the
         * firmware's 2 s data timeout while leaving the radio idle most of
         * the time.
         */
        const val SEND_INTERVAL_MS = 100L
    }
}
