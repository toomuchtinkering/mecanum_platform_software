# Robot Controller — Android app

Touchscreen controller for the ESP32-C3 motion controller. Two analogue thumb
sticks drive the machine over BLE at 10 Hz; the robot reports pack voltage and
per-driver status back.

> The wire format is specified in [`../docs/ble-protocol.md`](../docs/ble-protocol.md)
> and shared with the firmware. Change both halves in the same commit.

## Requirements

| | |
|---|---|
| Android Studio | any recent release (only needed for the IDE and the SDK manager) |
| JDK | 21 or newer — Temurin 25 LTS is what this is built and tested on |
| Android SDK | platform 37, installed by Studio's setup wizard |
| Device | Android 13 (API 33) or newer, with Bluetooth LE |

There is no emulator path. The Android emulator cannot reach a real BLE
peripheral — its virtual Bluetooth only connects emulators to each other — and
the BLE link is essentially the whole app, so a physical device is required.

## Build and deploy

`tools/android-dev.sh` wraps the whole loop. Run it from this directory:

```bash
tools/android-dev.sh deploy    # build + install + launch
tools/android-dev.sh test      # JVM unit tests, no device needed
tools/android-dev.sh logs      # logcat filtered to this app's pid
```

It finds its own JDK (newest in `~/.jdks`, else Android Studio's bundled one)
and the SDK, so `JAVA_HOME` need not be set — though an explicit one wins.

### Wireless debugging

`adb` over Wi-Fi needs a manual pairing step if the development machine cannot
see the device's mDNS announcements. Pair directly with the address and code
from the tablet:

```bash
tools/android-dev.sh pair      # Developer options -> Wireless debugging
tools/android-dev.sh connect
```

The pairing port and the communication port are different, and both change
every time wireless debugging is toggled.

## Architecture

```
MainActivity            Compose entry point, permissions, lifecycle gating
  └── ControllerViewModel   owns the BLE client and the 10 Hz send loop
        └── ble/RobotBleClient   scan, connect, MTU, writes, telemetry
              └── ble/CommandSlot    the single outstanding-write slot
        └── protocol/DriveCommand    outbound frame, clamped and encoded
        └── protocol/Telemetry       inbound frame, battery + driver status
  └── ui/ControllerScreen   layout, readouts, driver bars
        └── ui/JoystickControl   the thumb sticks
        └── ui/JoystickGeometry  pure polar maths, unit tested
```

The connection lives in the ViewModel, so it survives rotation without the
Activity needing `android:configChanges`.

### Why a slot and not a queue

Android permits exactly one outstanding GATT operation. Issuing a second write
before `onCharacteristicWrite` arrives fails, and the failure is reported only
in a return code.

`CommandSlot` holds **at most one** pending frame: offering while a write is in
flight replaces it rather than queueing behind it. Joystick frames are absolute
positions, not increments, so a backlog would be worse than useless — it would
steer the machine along a path seconds behind the operator's thumb. Latency
stays bounded by a single write however far behind the radio falls.

### MTU and write type

A full joystick frame is 34 bytes. The default 23-byte MTU leaves a 20-byte ATT
payload, so every frame would be split into a queued long write. The client
requests a larger MTU after service discovery and only uses unacknowledged
single-packet writes when the negotiated payload is big enough, falling back to
acknowledged writes otherwise. The connection line in the UI shows which is in
force, because it materially changes control latency.

### Safety

- **Streaming is gated on the lifecycle.** Leaving the app, locking the screen
  or taking a call releases the controls and pushes a neutral frame
  immediately, rather than leaving a moving machine running on the last
  joystick position until the firmware's watchdog stops it after 500 ms.
- **Releasing a stick emits neutral before the spring-back animation**, so
  letting go means stop at once, not when the knob finishes sliding home.
- **The screen is held awake while connected**, so a display timeout cannot
  pause the command stream mid-manoeuvre.
- **Values are clamped, not passed through.** The firmware *drops* an
  out-of-range frame and feeds its watchdog only on valid ones, so a stick held
  a hair over the limit would not just lose updates — it would stop the machine
  after 500 ms.

### Permissions

`minSdk` is 33, so only `BLUETOOTH_SCAN` and `BLUETOOTH_CONNECT` apply.
`BLUETOOTH_SCAN` is declared with `usesPermissionFlags="neverForLocation"`,
which removes the location-permission requirement entirely — the app scans for
one specific service UUID and infers no position from the results.

## Tests

41 JVM unit tests, no device required:

| Suite | Covers |
|---|---|
| `DriveCommandTest` | wire format, clamping, non-finite input, locale independence |
| `TelemetryTest` | inbound parsing, optional fields, fault-byte decoding |
| `JoystickGeometryTest` | the polar convention the firmware's kinematics depend on |
| `CommandSlotTest` | latest-wins conflation and recovery from a rejected write |

What they deliberately cover is the part that fails *silently* on the robot
rather than loudly in the app: a wrong angle sign or a comma decimal separator
produces no exception, just a machine that drives sideways or not at all.

The BLE layer itself has no unit tests — it is a thin adapter over the platform
GATT API, and a mock of that API would test the mock. It is exercised against
real hardware instead.

## Known gaps

- `applicationId` is still `com.example.robotcontroller`.
- No instrumented UI tests.
- Debug builds only; there is no release signing configuration.
