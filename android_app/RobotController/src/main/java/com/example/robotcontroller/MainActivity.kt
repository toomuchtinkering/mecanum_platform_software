package com.example.robotcontroller

import android.bluetooth.BluetoothAdapter
import android.content.Intent
import android.os.Bundle
import android.view.WindowManager
import androidx.activity.ComponentActivity
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.compose.setContent
import androidx.activity.enableEdgeToEdge
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.safeDrawingPadding
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Surface
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.lifecycle.compose.LifecycleResumeEffect
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import androidx.lifecycle.viewmodel.compose.viewModel
import com.example.robotcontroller.ble.ConnectionState
import com.example.robotcontroller.ui.ControllerScreen
import com.example.robotcontroller.ui.DeviceSheet
import com.example.robotcontroller.ui.theme.RobotControllerTheme

class MainActivity : ComponentActivity() {

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        enableEdgeToEdge()
        setContent {
            RobotControllerTheme {
                Surface(
                    modifier = Modifier.fillMaxSize(),
                    color = MaterialTheme.colorScheme.background,
                ) {
                    ControllerApp(
                        onKeepScreenOn = ::keepScreenOn,
                        modifier = Modifier.safeDrawingPadding(),
                    )
                }
            }
        }
    }

    /**
     * Holds the screen awake while connected. A display timeout mid-manoeuvre
     * would pause the joystick stream and leave the operator looking at a dark
     * screen until the firmware's data timeout caught up.
     */
    private fun keepScreenOn(enabled: Boolean) {
        if (enabled) {
            window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        } else {
            window.clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        }
    }
}

@Composable
private fun ControllerApp(
    onKeepScreenOn: (Boolean) -> Unit,
    modifier: Modifier = Modifier,
    viewModel: ControllerViewModel = viewModel(),
) {
    val connection by viewModel.connection.collectAsStateWithLifecycle()
    val command by viewModel.command.collectAsStateWithLifecycle()
    val telemetry by viewModel.telemetry.collectAsStateWithLifecycle()
    val devices by viewModel.devices.collectAsStateWithLifecycle()
    val framesSent by viewModel.framesSent.collectAsStateWithLifecycle()

    var showSheet by remember { mutableStateOf(false) }

    fun beginScan() {
        viewModel.startScan()
        showSheet = true
    }

    val enableBluetooth = rememberLauncherForActivityResult(
        ActivityResultContracts.StartActivityForResult()
    ) { if (viewModel.isBluetoothEnabled) beginScan() }

    val requestPermissions = rememberLauncherForActivityResult(
        ActivityResultContracts.RequestMultiplePermissions()
    ) { granted ->
        // Proceed only if every requested permission was granted: scanning
        // without BLUETOOTH_SCAN raises a SecurityException rather than simply
        // returning no results.
        if (granted.values.all { it }) beginScan()
    }

    // Stream only while the UI is actually in front of the operator. Switching
    // apps, locking the screen or taking a call all release the controls.
    LifecycleResumeEffect(Unit) {
        viewModel.setActive(true)
        onPauseOrDispose { viewModel.setActive(false) }
    }

    val connected = connection is ConnectionState.Connected
    DisposableEffect(connected) {
        onKeepScreenOn(connected)
        onDispose { onKeepScreenOn(false) }
    }

    ControllerScreen(
        connection = connection,
        command = command,
        telemetry = telemetry,
        framesSent = framesSent,
        onConnectClick = {
            val missing = viewModel.missingPermissions()
            when {
                missing.isNotEmpty() -> requestPermissions.launch(missing.toTypedArray())
                !viewModel.isBluetoothEnabled ->
                    enableBluetooth.launch(Intent(BluetoothAdapter.ACTION_REQUEST_ENABLE))

                else -> beginScan()
            }
        },
        onDisconnect = viewModel::disconnect,
        onDriveStick = viewModel::onDriveStick,
        onRotationStick = viewModel::onRotationStick,
        modifier = modifier,
    )

    if (showSheet) {
        DeviceSheet(
            devices = devices,
            isScanning = connection is ConnectionState.Scanning,
            onSelect = { device ->
                showSheet = false
                viewModel.connect(device.address)
            },
            onRescan = viewModel::startScan,
            onDismiss = {
                showSheet = false
                viewModel.stopScan()
            },
        )
    }
}
