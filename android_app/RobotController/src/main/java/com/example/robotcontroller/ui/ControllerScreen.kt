package com.example.robotcontroller.ui

import androidx.compose.animation.animateColorAsState
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.BoxScope
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Button
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.unit.dp
import com.example.robotcontroller.ble.ConnectionState
import com.example.robotcontroller.protocol.BatteryStatus
import com.example.robotcontroller.protocol.DriveCommand
import com.example.robotcontroller.protocol.DriverStatus
import com.example.robotcontroller.protocol.Telemetry
import com.example.robotcontroller.ui.theme.TemperatureColors
import com.example.robotcontroller.ui.theme.DriveAccent
import com.example.robotcontroller.ui.theme.ReadoutTextStyle
import com.example.robotcontroller.ui.theme.RotateAccent
import java.util.Locale

@Composable
fun ControllerScreen(
    connection: ConnectionState,
    command: DriveCommand,
    telemetry: Telemetry?,
    framesSent: Int,
    onConnectClick: () -> Unit,
    onDisconnect: () -> Unit,
    onDriveStick: (JoystickGeometry.Polar) -> Unit,
    onRotationStick: (JoystickGeometry.Polar) -> Unit,
    modifier: Modifier = Modifier,
) {
    Column(modifier.fillMaxSize().padding(16.dp)) {
        StatusBar(
            connection = connection,
            framesSent = framesSent,
            onConnectClick = onConnectClick,
            onDisconnect = onDisconnect,
        )

        Spacer(Modifier.size(12.dp))

        BoxWithConstraints(Modifier.fillMaxSize()) {
            // A controller wants both thumbs at the edges, which only works when
            // the display is wider than it is tall. Portrait stacks the readouts
            // above the sticks instead of squeezing three columns together.
            val wide = maxWidth > maxHeight

            val rotate: @Composable (Modifier) -> Unit = { m ->
                JoystickControl(
                    label = "Turn",
                    accent = RotateAccent,
                    modifier = m,
                    onChange = onRotationStick,
                )
            }
            val drive: @Composable (Modifier) -> Unit = { m ->
                JoystickControl(
                    label = "Drive",
                    accent = DriveAccent,
                    modifier = m,
                    onChange = onDriveStick,
                )
            }

            if (wide) {
                // Size the sticks explicitly rather than letting fillMaxHeight
                // plus aspectRatio decide: on a wide tablet that would leave the
                // readouts between the sticks no room.
                val stickSize = minOf(maxHeight, maxWidth * STICK_WIDTH_SHARE)
                Row(
                    Modifier.fillMaxSize(),
                    horizontalArrangement = Arrangement.spacedBy(16.dp),
                    verticalAlignment = Alignment.CenterVertically,
                ) {
                    rotate(Modifier.size(stickSize))
                    Readouts(command, telemetry, Modifier.weight(1f).widthIn(min = 200.dp))
                    drive(Modifier.size(stickSize))
                }
            } else {
                Column(
                    Modifier.fillMaxSize(),
                    verticalArrangement = Arrangement.spacedBy(16.dp),
                ) {
                    Readouts(command, telemetry, Modifier.fillMaxWidth())
                    Row(
                        Modifier.fillMaxWidth().weight(1f),
                        horizontalArrangement = Arrangement.spacedBy(16.dp),
                        verticalAlignment = Alignment.CenterVertically,
                    ) {
                        rotate(Modifier.weight(1f))
                        drive(Modifier.weight(1f))
                    }
                }
            }
        }
    }
}

@Composable
private fun StatusBar(
    connection: ConnectionState,
    framesSent: Int,
    onConnectClick: () -> Unit,
    onDisconnect: () -> Unit,
) {
    Row(verticalAlignment = Alignment.CenterVertically) {
        StatusDot(connection)
        Spacer(Modifier.width(10.dp))
        Column(Modifier.weight(1f)) {
            Text(statusHeadline(connection), style = MaterialTheme.typography.titleMedium)
            statusDetail(connection, framesSent)?.let {
                Text(
                    text = it,
                    style = MaterialTheme.typography.bodySmall.copy(fontFamily = FontFamily.Monospace),
                    color = MaterialTheme.colorScheme.onSurfaceVariant,
                )
            }
        }
        if (connection is ConnectionState.Connected) {
            OutlinedButton(onClick = onDisconnect) { Text("Disconnect") }
        } else {
            Button(
                onClick = onConnectClick,
                enabled = connection !is ConnectionState.Connecting,
            ) { Text("Connect") }
        }
    }
}

@Composable
private fun StatusDot(connection: ConnectionState) {
    val target = when (connection) {
        is ConnectionState.Connected -> MaterialTheme.colorScheme.primary
        is ConnectionState.Failed -> MaterialTheme.colorScheme.error
        is ConnectionState.Connecting, ConnectionState.Scanning -> RotateAccent
        ConnectionState.Idle -> MaterialTheme.colorScheme.outline
    }
    val colour by animateColorAsState(target, label = "status-colour")
    Box(Modifier.size(12.dp).clip(CircleShape).background(colour))
}

private fun statusHeadline(connection: ConnectionState): String = when (connection) {
    ConnectionState.Idle -> "Not connected"
    ConnectionState.Scanning -> "Scanning…"
    is ConnectionState.Connecting -> "Connecting…"
    is ConnectionState.Connected -> connection.name ?: "Connected"
    is ConnectionState.Failed -> connection.reason
}

/**
 * The MTU and write mode are shown deliberately: they decide whether each frame
 * goes out as one unacknowledged packet or as a split, acknowledged long write,
 * which is the difference between crisp and sluggish control. Worth seeing
 * without attaching a debugger.
 */
private fun statusDetail(connection: ConnectionState, framesSent: Int): String? =
    when (connection) {
        is ConnectionState.Connected -> buildString {
            append(connection.address)
            append("  MTU ").append(connection.mtu)
            append(if (connection.writeWithoutResponse) "  fast write" else "  long write")
            append("  ").append(framesSent).append(" frames")
        }

        is ConnectionState.Connecting -> connection.address
        else -> null
    }

@Composable
private fun Readouts(
    command: DriveCommand,
    telemetry: Telemetry?,
    modifier: Modifier = Modifier,
) {
    Column(
        modifier
            .clip(RoundedCornerShape(20.dp))
            .background(MaterialTheme.colorScheme.surfaceVariant)
            .verticalScroll(rememberScrollState())
            .padding(20.dp),
        verticalArrangement = Arrangement.spacedBy(18.dp),
    ) {
        // Speed is 0..100 with no negative half, so it fills from the left.
        // Turn runs +/-100 either side of centre and gets the signed bar.
        Readout("SPEED", format(command.speed), "%", DriveAccent, command.speed / 100f, signed = false)
        // Heading is signed too: centre is straight ahead, the ends are astern.
        Readout("HEADING", format(command.angle), "°", DriveAccent, command.angle / 180f, signed = true)
        Readout("TURN", format(command.rotation), "%", RotateAccent, command.rotation / 100f, signed = true)
        BatteryReadout(telemetry)
        DriverSection(telemetry)
    }
}

/**
 * One five-segment bar per stepper driver.
 *
 * The TMC2209 exposes no temperature, only four threshold comparators, so the
 * bar has exactly five states and each segment carries its own colour. Lighting
 * segments cumulatively means a glance at the length reads as "how hot", while
 * the colour of the leading segment says which threshold has been crossed.
 */
@Composable
private fun DriverSection(telemetry: Telemetry?) {
    Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
        Text(
            text = "DRIVERS",
            style = MaterialTheme.typography.labelSmall,
            color = MaterialTheme.colorScheme.onSurfaceVariant,
        )
        if (telemetry == null || telemetry.drivers.isEmpty()) {
            Text(
                text = "not reporting",
                style = MaterialTheme.typography.bodySmall,
                color = MaterialTheme.colorScheme.onSurfaceVariant,
            )
            return@Column
        }
        // Fixed order, and a row even for a driver that did not answer: a
        // missing wheel should be visible, not silently absent from the list.
        for (index in 0 until 4) {
            DriverRow(index = index, driver = telemetry.driver(index))
        }
    }
}

@Composable
private fun DriverRow(index: Int, driver: DriverStatus?) {
    val label = driver?.label ?: listOf("FR", "FL", "RL", "RR").getOrElse(index) { "#$index" }
    Row(verticalAlignment = Alignment.CenterVertically) {
        Text(
            text = label,
            style = MaterialTheme.typography.bodySmall.copy(fontFamily = FontFamily.Monospace),
            color = MaterialTheme.colorScheme.onSurfaceVariant,
            modifier = Modifier.width(28.dp),
        )
        Spacer(Modifier.width(8.dp))
        TemperatureBar(level = driver?.band?.ordinal, modifier = Modifier.weight(1f))
        Spacer(Modifier.width(8.dp))
        Text(
            text = when {
                driver == null -> "--"
                driver.isOverTemperature -> "OT"
                driver.isShorted -> "SHORT"
                driver.hasFault -> "WARN"
                else -> driver.band.label
            },
            style = MaterialTheme.typography.labelSmall,
            color = when {
                driver == null -> MaterialTheme.colorScheme.onSurfaceVariant
                driver.hasFault -> MaterialTheme.colorScheme.error
                else -> TemperatureColors[driver.band.ordinal]
            },
            modifier = Modifier.width(64.dp),
        )
    }
}

/** @param level 0..4, or null when the driver is not reporting. */
@Composable
private fun TemperatureBar(level: Int?, modifier: Modifier = Modifier) {
    Row(modifier, horizontalArrangement = Arrangement.spacedBy(3.dp)) {
        TemperatureColors.forEachIndexed { index, colour ->
            val lit = level != null && index <= level
            Box(
                Modifier
                    .weight(1f)
                    .height(10.dp)
                    .clip(RoundedCornerShape(3.dp))
                    .background(
                        if (lit) colour
                        else MaterialTheme.colorScheme.outline.copy(alpha = 0.25f)
                    )
            )
        }
    }
}

/**
 * Pack voltage, shown whether or not the robot is reporting it, so its absence
 * is visible rather than silent. Below the 3S thresholds the colour changes and
 * a warning line appears.
 */
@Composable
private fun BatteryReadout(telemetry: Telemetry?) {
    val status = telemetry?.battery
    val accent = when (status) {
        BatteryStatus.CRITICAL -> MaterialTheme.colorScheme.error
        BatteryStatus.WARNING -> RotateAccent
        BatteryStatus.OK -> MaterialTheme.colorScheme.primary
        null -> MaterialTheme.colorScheme.outline
    }

    Column {
        Text(
            text = "BATTERY",
            style = MaterialTheme.typography.labelSmall,
            color = MaterialTheme.colorScheme.onSurfaceVariant,
        )
        Row(verticalAlignment = Alignment.Bottom) {
            Text(
                text = telemetry?.batteryVolts?.let { format(it) } ?: "     -",
                style = ReadoutTextStyle,
                color = if (status == null) MaterialTheme.colorScheme.onSurfaceVariant else accent,
            )
            Text(
                text = "V",
                style = MaterialTheme.typography.bodySmall,
                color = MaterialTheme.colorScheme.onSurfaceVariant,
                modifier = Modifier.padding(start = 3.dp, bottom = 3.dp),
            )
        }
        Spacer(Modifier.size(6.dp))
        // Scaled between the critical threshold and a full pack, so the bar
        // empties as the usable charge does rather than running to 0 V.
        val span = BatteryStatus.FULL_VOLTS - BatteryStatus.CRITICAL_VOLTS
        LevelBar(
            fraction = telemetry?.batteryVolts
                ?.let { (it - BatteryStatus.CRITICAL_VOLTS) / span }
                ?: 0f,
            accent = accent,
        )
        val warning = when (status) {
            BatteryStatus.CRITICAL -> "Critical - stop driving and charge"
            BatteryStatus.WARNING -> "Low - below %.1f V".format(Locale.US, BatteryStatus.WARNING_VOLTS)
            else -> null
        }
        if (warning != null) {
            Spacer(Modifier.size(6.dp))
            Text(text = warning, style = MaterialTheme.typography.labelSmall, color = accent)
        }
    }
}

@Composable
private fun Readout(
    label: String,
    value: String,
    unit: String,
    accent: Color,
    /** Bar fill, or null to omit it (a heading has no magnitude). */
    fraction: Float?,
    /** True for a value that runs either side of zero. */
    signed: Boolean,
) {
    Column {
        Text(
            text = label,
            style = MaterialTheme.typography.labelSmall,
            color = MaterialTheme.colorScheme.onSurfaceVariant,
        )
        Row(verticalAlignment = Alignment.Bottom) {
            Text(text = value, style = ReadoutTextStyle, color = MaterialTheme.colorScheme.onSurface)
            Text(
                text = unit,
                style = MaterialTheme.typography.bodySmall,
                color = MaterialTheme.colorScheme.onSurfaceVariant,
                modifier = Modifier.padding(start = 3.dp, bottom = 3.dp),
            )
        }
        if (fraction != null) {
            Spacer(Modifier.size(6.dp))
            if (signed) {
                SignedBar(fraction = fraction, accent = accent)
            } else {
                LevelBar(fraction = fraction, accent = accent)
            }
        }
    }
}

/** A left-anchored bar for a value with no negative half. */
@Composable
private fun LevelBar(fraction: Float, accent: Color) {
    BarTrack {
        Box(
            Modifier
                .fillMaxWidth(fraction.coerceIn(0f, 1f))
                .fillMaxHeight()
                .clip(CircleShape)
                .background(accent)
        )
    }
}

/**
 * A centre-anchored bar: turn runs either side of zero, so a left-anchored
 * bar would misrepresent it.
 */
@Composable
private fun SignedBar(fraction: Float, accent: Color) {
    val clamped = fraction.coerceIn(-1f, 1f)
    BarTrack {
        BoxWithConstraints(Modifier.fillMaxSize()) {
            val full = maxWidth
            val half = full / 2
            val magnitude = half * kotlin.math.abs(clamped)
            Box(
                Modifier
                    .padding(start = if (clamped >= 0f) half else half - magnitude)
                    .width(magnitude)
                    .fillMaxHeight()
                    .clip(CircleShape)
                    .background(accent)
            )
        }
    }
}

/** Shared groove both bar styles draw into. */
@Composable
private fun BarTrack(content: @Composable BoxScope.() -> Unit) {
    Box(
        Modifier
            .fillMaxWidth()
            .height(6.dp)
            .clip(CircleShape)
            .background(MaterialTheme.colorScheme.outline.copy(alpha = 0.35f)),
        content = content,
    )
}

private fun format(value: Float): String = String.format(Locale.US, "%6.1f", value)

/** Fraction of a wide layout's width given to each thumb stick. */
private const val STICK_WIDTH_SHARE = 0.34f
