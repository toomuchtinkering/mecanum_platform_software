package com.example.robotcontroller.ble

import android.Manifest
import android.annotation.SuppressLint
import android.bluetooth.BluetoothAdapter
import android.bluetooth.BluetoothDevice
import android.bluetooth.BluetoothGatt
import android.bluetooth.BluetoothGattCallback
import android.bluetooth.BluetoothGattCharacteristic
import android.bluetooth.BluetoothGattDescriptor
import android.bluetooth.BluetoothManager
import android.bluetooth.BluetoothProfile
import android.bluetooth.BluetoothStatusCodes
import android.bluetooth.le.ScanCallback
import android.bluetooth.le.ScanFilter
import android.bluetooth.le.ScanResult
import android.bluetooth.le.ScanSettings
import android.content.Context
import android.content.pm.PackageManager
import android.os.ParcelUuid
import android.util.Log
import androidx.core.content.ContextCompat
import com.example.robotcontroller.protocol.DriveCommand
import com.example.robotcontroller.protocol.Telemetry
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.launch
import java.util.UUID

/**
 * Scans for, connects to and drives the MotionCtrl firmware.
 *
 * Everything mutable here is touched only from the main dispatcher. GATT
 * callbacks arrive on a binder thread and are immediately re-dispatched, which
 * makes the whole state machine single-threaded: no state is shared between the
 * binder thread and the UI thread, so none needs synchronisation.
 *
 * The wire contract is docs/ble-protocol.md; change both halves together.
 */
@SuppressLint("MissingPermission") // Guarded by hasPermission() at every entry point.
class RobotBleClient(private val context: Context) {

    private val scope = CoroutineScope(SupervisorJob() + Dispatchers.Main.immediate)

    private val _state = MutableStateFlow<ConnectionState>(ConnectionState.Idle)
    val state: StateFlow<ConnectionState> = _state.asStateFlow()

    private val _devices = MutableStateFlow<List<ScannedDevice>>(emptyList())
    val devices: StateFlow<List<ScannedDevice>> = _devices.asStateFlow()

    private val _telemetry = MutableStateFlow<Telemetry?>(null)

    /** Latest status reported by the robot, or null when it reports none. */
    val telemetry: StateFlow<Telemetry?> = _telemetry.asStateFlow()

    /** Frames actually written since connecting; a cheap liveness indicator. */
    private val _framesSent = MutableStateFlow(0)
    val framesSent: StateFlow<Int> = _framesSent.asStateFlow()

    private val adapter: BluetoothAdapter?
        get() = (context.getSystemService(Context.BLUETOOTH_SERVICE) as? BluetoothManager)?.adapter

    private var gatt: BluetoothGatt? = null
    private var joystick: BluetoothGattCharacteristic? = null
    private var telemetryCharacteristic: BluetoothGattCharacteristic? = null
    private var writeType: Int = BluetoothGattCharacteristic.WRITE_TYPE_DEFAULT

    /** Held between MTU negotiation and the Connected state being published. */
    private var negotiatedMtu: Int = DEFAULT_MTU
    private var negotiatedWithoutResponse: Boolean = false

    private val slot = CommandSlot()
    private var writeTimeoutJob: Job? = null
    private var scanTimeoutJob: Job? = null
    private var scanning = false

    // ---------------------------------------------------------------- scanning

    fun startScan() {
        if (!hasPermission(Manifest.permission.BLUETOOTH_SCAN)) {
            _state.value = ConnectionState.Failed("Bluetooth scan permission not granted")
            return
        }
        val scanner = adapter?.takeIf { it.isEnabled }?.bluetoothLeScanner
        if (scanner == null) {
            _state.value = ConnectionState.Failed("Bluetooth is turned off")
            return
        }
        if (scanning) return

        _devices.value = emptyList()
        _state.value = ConnectionState.Scanning
        scanning = true

        // The firmware advertises the 128-bit service UUID as a complete list,
        // so the BLE stack can filter on it. Without the filter every beacon,
        // headset and TV in range would be listed.
        val filter = ScanFilter.Builder()
            .setServiceUuid(ParcelUuid(SERVICE_UUID))
            .build()
        val settings = ScanSettings.Builder()
            .setScanMode(ScanSettings.SCAN_MODE_LOW_LATENCY)
            .build()
        scanner.startScan(listOf(filter), settings, scanCallback)

        scanTimeoutJob?.cancel()
        scanTimeoutJob = scope.launch {
            delay(SCAN_TIMEOUT_MS)
            if (_state.value is ConnectionState.Scanning) stopScan()
        }
    }

    fun stopScan() {
        scanTimeoutJob?.cancel()
        scanTimeoutJob = null
        if (!scanning) return
        scanning = false
        if (hasPermission(Manifest.permission.BLUETOOTH_SCAN)) {
            adapter?.bluetoothLeScanner?.stopScan(scanCallback)
        }
        if (_state.value is ConnectionState.Scanning) _state.value = ConnectionState.Idle
    }

    private val scanCallback = object : ScanCallback() {
        override fun onScanResult(callbackType: Int, result: ScanResult) = scope.launch {
            addDevice(result)
        }.let { }

        override fun onBatchScanResults(results: List<ScanResult>) = scope.launch {
            results.forEach { addDevice(it) }
        }.let { }

        override fun onScanFailed(errorCode: Int) = scope.launch {
            scanning = false
            _state.value = ConnectionState.Failed("Scan failed (code $errorCode)")
        }.let { }
    }

    private fun addDevice(result: ScanResult) {
        // scanRecord.deviceName reads the name out of the advertisement itself.
        // BluetoothDevice.name would consult the bonded-device cache and needs
        // BLUETOOTH_CONNECT, which is not held during a scan.
        val found = ScannedDevice(
            address = result.device.address,
            name = result.scanRecord?.deviceName,
            rssi = result.rssi,
        )
        _devices.value = (_devices.value.filterNot { it.address == found.address } + found)
            .sortedByDescending { it.rssi }
    }

    // -------------------------------------------------------------- connecting

    // API 37 replaces this with connectGatt(BluetoothGattConnectionSettings,
    // Executor, callback), but that is a @FlaggedApi addition and minSdk here is
    // 33, so the overload below stays until minSdk can move.
    @Suppress("DEPRECATION")
    fun connect(address: String) {
        if (!hasPermission(Manifest.permission.BLUETOOTH_CONNECT)) {
            _state.value = ConnectionState.Failed("Bluetooth connect permission not granted")
            return
        }
        stopScan()
        val device: BluetoothDevice = try {
            adapter?.getRemoteDevice(address) ?: return
        } catch (e: IllegalArgumentException) {
            _state.value = ConnectionState.Failed("Invalid device address")
            return
        }

        closeGatt()
        _state.value = ConnectionState.Connecting(address)
        // autoConnect = false: direct connect is far quicker, and the operator
        // is standing there waiting. TRANSPORT_LE stops the stack from trying
        // BR/EDR first on a dual-mode adapter.
        gatt = device.connectGatt(context, false, gattCallback, BluetoothDevice.TRANSPORT_LE)
    }

    fun disconnect() {
        slot.reset()
        gatt?.disconnect() ?: closeGatt()
    }

    /** Releases the GATT client. Safe to call repeatedly. */
    fun close() {
        stopScan()
        slot.reset()
        closeGatt()
        _state.value = ConnectionState.Idle
    }

    private fun closeGatt() {
        writeTimeoutJob?.cancel()
        writeTimeoutJob = null
        gatt?.close()
        gatt = null
        joystick = null
        telemetryCharacteristic = null
        _telemetry.value = null
        _framesSent.value = 0
    }

    private val gattCallback = object : BluetoothGattCallback() {

        override fun onConnectionStateChange(gatt: BluetoothGatt, status: Int, newState: Int) {
            scope.launch {
                if (status != BluetoothGatt.GATT_SUCCESS) {
                    closeGatt()
                    slot.reset()
                    _state.value = ConnectionState.Failed(gattErrorText(status))
                    return@launch
                }
                when (newState) {
                    BluetoothProfile.STATE_CONNECTED -> gatt.discoverServices()
                    BluetoothProfile.STATE_DISCONNECTED -> {
                        closeGatt()
                        slot.reset()
                        _state.value = ConnectionState.Idle
                    }
                }
            }
        }

        override fun onServicesDiscovered(gatt: BluetoothGatt, status: Int) {
            scope.launch {
                if (status != BluetoothGatt.GATT_SUCCESS) {
                    _state.value = ConnectionState.Failed("Service discovery failed ($status)")
                    return@launch
                }
                val service = gatt.getService(SERVICE_UUID)
                if (service == null) {
                    _state.value = ConnectionState.Failed("This device is not a MotionCtrl robot")
                    disconnect()
                    return@launch
                }
                // Optional: firmware without it simply reports no telemetry,
                // and the app shows a dash rather than refusing to connect.
                telemetryCharacteristic = service.getCharacteristic(TELEMETRY_CHARACTERISTIC_UUID)

                joystick = service.getCharacteristic(JOYSTICK_CHARACTERISTIC_UUID)
                if (joystick == null) {
                    _state.value = ConnectionState.Failed("Joystick characteristic missing")
                    disconnect()
                    return@launch
                }

                // A larger MTU is what makes single-packet writes possible. The
                // 23-byte default leaves a 20-byte ATT payload, and a full frame
                // is up to MAX_FRAME_BYTES -- so at the default the stack has to
                // split every frame into a queued long write. Connected is only
                // published once this resolves, in onMtuChanged.
                if (!gatt.requestMtu(REQUESTED_MTU)) {
                    onMtuResolved(gatt, DEFAULT_MTU)
                }
            }
        }

        override fun onMtuChanged(gatt: BluetoothGatt, mtu: Int, status: Int) {
            scope.launch {
                onMtuResolved(gatt, if (status == BluetoothGatt.GATT_SUCCESS) mtu else DEFAULT_MTU)
            }
        }

        override fun onDescriptorWrite(
            gatt: BluetoothGatt,
            descriptor: BluetoothGattDescriptor,
            status: Int,
        ) {
            scope.launch {
                if (status != BluetoothGatt.GATT_SUCCESS) {
                    Log.w(TAG, "Telemetry subscription failed with status $status")
                }
                // Connected either way: telemetry is a nicety, driving is not.
                publishConnected(gatt)
            }
        }

        override fun onCharacteristicChanged(
            gatt: BluetoothGatt,
            characteristic: BluetoothGattCharacteristic,
            value: ByteArray,
        ) {
            if (characteristic.uuid != TELEMETRY_CHARACTERISTIC_UUID) return
            val frame = value.toString(Charsets.UTF_8)
            val parsed = Telemetry.parse(frame)
            if (parsed == null) {
                Log.w(TAG, "Unparseable telemetry frame: $frame")
                return
            }
            scope.launch { _telemetry.value = parsed }
        }

        override fun onCharacteristicWrite(
            gatt: BluetoothGatt,
            characteristic: BluetoothGattCharacteristic,
            status: Int,
        ) {
            scope.launch {
                writeTimeoutJob?.cancel()
                if (status == BluetoothGatt.GATT_SUCCESS) {
                    _framesSent.value += 1
                } else {
                    Log.w(TAG, "Write failed with status $status")
                }
                slot.onWriteComplete()
                pump()
            }
        }
    }

    private fun onMtuResolved(gatt: BluetoothGatt, mtu: Int) {
        // ATT reserves 3 bytes of the MTU for its own header.
        val payload = mtu - ATT_HEADER_BYTES
        val withoutResponse = payload >= MAX_FRAME_BYTES
        writeType = if (withoutResponse) {
            BluetoothGattCharacteristic.WRITE_TYPE_NO_RESPONSE
        } else {
            // Falls back to an acknowledged write, which the stack will split
            // into a long write when the frame does not fit. Slower, but correct.
            BluetoothGattCharacteristic.WRITE_TYPE_DEFAULT
        }
        negotiatedMtu = mtu
        negotiatedWithoutResponse = withoutResponse

        // Subscribing is a GATT operation of its own, and only one may be in
        // flight. Connected is therefore published after it settles, so the
        // joystick stream cannot start writing on top of the descriptor write.
        if (!subscribeToTelemetry(gatt)) publishConnected(gatt)
    }

    /** @return true if a descriptor write is now in flight. */
    private fun subscribeToTelemetry(gatt: BluetoothGatt): Boolean {
        val characteristic = telemetryCharacteristic ?: return false
        val cccd = characteristic.getDescriptor(CCCD_UUID) ?: run {
            // The firmware declares notify without a CCCD -- nothing to enable.
            Log.w(TAG, "Telemetry characteristic has no CCCD; not subscribing")
            return false
        }
        if (!gatt.setCharacteristicNotification(characteristic, true)) return false
        return gatt.writeDescriptor(cccd, BluetoothGattDescriptor.ENABLE_NOTIFICATION_VALUE) ==
            BluetoothStatusCodes.SUCCESS
    }

    private fun publishConnected(gatt: BluetoothGatt) {
        val device = gatt.device
        _state.value = ConnectionState.Connected(
            address = device.address,
            name = device.name,
            mtu = negotiatedMtu,
            writeWithoutResponse = negotiatedWithoutResponse,
        )
    }

    // ----------------------------------------------------------------- writing

    /**
     * Queues [command] as the next frame. Safe to call faster than the radio can
     * drain: an unsent frame is replaced rather than stacked up. See [CommandSlot].
     */
    fun send(command: DriveCommand) {
        if (_state.value !is ConnectionState.Connected) return
        scope.launch {
            slot.offer(command)
            pump()
        }
    }

    private fun pump() {
        val gatt = this.gatt ?: return
        val characteristic = joystick ?: return
        val command = slot.poll() ?: return

        val status = gatt.writeCharacteristic(
            characteristic,
            command.encode().toByteArray(Charsets.UTF_8),
            writeType,
        )
        if (status != BluetoothStatusCodes.SUCCESS) {
            // No callback will arrive for a rejected write, so release the slot
            // here or the stream would stall permanently.
            Log.w(TAG, "writeCharacteristic rejected with status $status")
            slot.onWriteComplete()
            return
        }

        // Belt and braces: if the stack loses a write silently we would never
        // see onCharacteristicWrite and the slot would stay in flight forever.
        writeTimeoutJob?.cancel()
        writeTimeoutJob = scope.launch {
            delay(WRITE_TIMEOUT_MS)
            Log.w(TAG, "No write callback within ${WRITE_TIMEOUT_MS}ms; releasing slot")
            slot.onWriteComplete()
            pump()
        }
    }

    // ------------------------------------------------------------- permissions

    fun missingPermissions(): List<String> = REQUIRED_PERMISSIONS.filterNot { hasPermission(it) }

    private fun hasPermission(permission: String): Boolean =
        ContextCompat.checkSelfPermission(context, permission) == PackageManager.PERMISSION_GRANTED

    val isBluetoothEnabled: Boolean get() = adapter?.isEnabled == true

    private fun gattErrorText(status: Int): String = when (status) {
        8 -> "Connection timed out -- is the robot powered on?"
        19 -> "The robot closed the connection"
        22 -> "Connection terminated locally"
        133 -> "Connection failed; move closer and try again"
        else -> "Connection error $status"
    }

    companion object {
        private const val TAG = "RobotBleClient"

        val SERVICE_UUID: UUID = UUID.fromString("4fafc201-1fb5-459e-8fcc-c5c9c331914b")
        val JOYSTICK_CHARACTERISTIC_UUID: UUID =
            UUID.fromString("beb5483e-36e1-4688-b7f5-ea07361b26a8")

        /** Notify-only status from the robot; absent on older firmware. */
        val TELEMETRY_CHARACTERISTIC_UUID: UUID =
            UUID.fromString("beb5483e-36e1-4688-b7f5-ea07361b26aa")

        /** Standard Client Characteristic Configuration Descriptor. */
        val CCCD_UUID: UUID = UUID.fromString("00002902-0000-1000-8000-00805f9b34fb")

        /**
         * minSdk is 33, so only the Android 12+ permissions apply. Location is
         * deliberately absent: the manifest declares BLUETOOTH_SCAN with
         * usesPermissionFlags="neverForLocation", which removes that requirement.
         */
        val REQUIRED_PERMISSIONS = listOf(
            Manifest.permission.BLUETOOTH_SCAN,
            Manifest.permission.BLUETOOTH_CONNECT,
        )

        private const val DEFAULT_MTU = 23
        private const val ATT_HEADER_BYTES = 3
        /* More than a joystick frame needs: a telemetry notification carries the
         * pack voltage plus an entry per driver, and is capped at MTU-3 like any
         * other ATT payload. */
        private const val REQUESTED_MTU = 185
        private const val SCAN_TIMEOUT_MS = 15_000L
        private const val WRITE_TIMEOUT_MS = 1_000L

        /**
         * Worst-case encoded frame, measured rather than assumed so it tracks any
         * change to the format. Built with the constructor, not of(), because the
         * extremes of every field at once are what set the upper bound.
         */
        private val MAX_FRAME_BYTES =
            DriveCommand(100f, -180f, -100f).encode().toByteArray(Charsets.UTF_8).size
    }
}
