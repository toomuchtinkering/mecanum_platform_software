package com.example.robotcontroller.ble

/** A device seen during a scan. Immutable so it can drive Compose state directly. */
data class ScannedDevice(
    val address: String,
    val name: String?,
    val rssi: Int,
) {
    /** Rough four-bar signal strength, for display only. */
    val signalBars: Int
        get() = when {
            rssi >= -60 -> 4
            rssi >= -70 -> 3
            rssi >= -80 -> 2
            else -> 1
        }
}

/**
 * Where the link currently is. Modelled as a closed hierarchy so the UI has to
 * handle every case.
 */
sealed interface ConnectionState {
    data object Idle : ConnectionState

    data object Scanning : ConnectionState

    data class Connecting(val address: String) : ConnectionState

    /**
     * Connected and ready to drive. [writeWithoutResponse] records which write
     * type the negotiated MTU allowed; it is surfaced because it materially
     * changes control latency and is worth seeing during hardware testing.
     */
    data class Connected(
        val address: String,
        val name: String?,
        val mtu: Int,
        val writeWithoutResponse: Boolean,
    ) : ConnectionState

    /** Terminal for this attempt; the UI shows [reason] and offers a retry. */
    data class Failed(val reason: String) : ConnectionState
}
