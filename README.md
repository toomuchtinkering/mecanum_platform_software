# Motion Controller System

A four-wheel mecanum robot: ESP32-C3 firmware driving four stepper motors,
and an Android app that controls it over Bluetooth LE.

```
┌─────────────────────┐        BLE GATT         ┌──────────────────────┐
│  Android tablet     │  ────────────────────>  │  ESP32-C3            │
│                     │     joystick, 10 Hz     │                      │
│  two thumb sticks   │                         │  kinematics          │
│  telemetry readouts │  <────────────────────  │  200 kHz step ISR    │
└─────────────────────┘     telemetry, 2 Hz     │  4× TMC2209 drivers  │
                                                └──────────────────────┘
```

| Directory | |
|---|---|
| [`esp32c3_software/`](esp32c3_software/README.md) | Firmware — ESP-IDF via PlatformIO |
| [`android_app/`](android_app/README.md) | Controller app — Kotlin, Jetpack Compose |
| [`docs/`](docs/ble-protocol.md) | The BLE wire contract shared by both |

[![Firmware and App](https://img.youtube.com/vi/uYFJz-Ui4gA/maxresdefault.jpg)](https://youtu.be/uYFJz-Ui4gA)

**Video:** [Firmware and App](https://youtu.be/uYFJz-Ui4gA) on YouTube, the
fourth and last video of a series on this robot: how the firmware makes the
steps, the kinematic models, the app, and the layers that stop the robot.

## Why one repository

The two halves are joined by a wire protocol that neither owns. Keeping them
together means a change to that protocol lands on both sides in a single
commit, so no revision of this repository has an app that disagrees with its
firmware.

**[`docs/ble-protocol.md`](docs/ble-protocol.md) is the normative contract.**
The READMEs on each side summarise it for convenience; if they disagree, that
document wins. Changing the protocol means editing it *first*, then landing
both halves in the same commit.

### Coordinate convention

Right-handed and body-fixed: **+x forward, +y left, +z up**. `angle` is measured
from the forward axis and increases anticlockwise seen from above; `rotation` is
positive anticlockwise.

## Getting started

Each half builds independently; neither needs the other installed.

```bash
# Firmware — needs PlatformIO
cd esp32c3_software && pio run -t upload && pio device monitor

# App — needs a JDK and the Android SDK
cd android_app && tools/android-dev.sh deploy
```

See each directory's README for the toolchain details, including the JDK
version the app needs and the manual `adb` pairing step required when mDNS
cannot reach the tablet.

## Testing

The app has 41 JVM unit tests (`tools/android-dev.sh test`) covering the wire
format, the joystick geometry and the BLE write conflation. They exist because
those are the failures that are *silent* on the robot rather than loud in the
app: a wrong angle sign or a comma decimal separator throws no exception, it
just drives the machine sideways or not at all.

The firmware has no automated tests. Everything below the protocol boundary —
step generation, the acceleration ramp, the safety layers — is verified on
hardware, and `esp32c3_software/README.md` records which paths have been
exercised and which have not.

## Safety

Three independent layers stop the motors if communication is lost: BLE
disconnect, a 2 s data timeout, and an ISR-level watchdog that works even if
the motor task is completely stalled. The app adds a fourth of its own kind —
losing the foreground sends a stop immediately rather than leaving a moving
machine running on the last stick position.

Details, including which layers have been tested on hardware and why one of
them cannot meaningfully be, are in
[`esp32c3_software/README.md`](esp32c3_software/README.md#motor-safety).

## The robot

The printed parts of the robot, its wheels and its body, are a parametric
FreeCAD model in
[toomuchtinkering/mecanum_platform_cad](https://github.com/toomuchtinkering/mecanum_platform_cad).
The controller board, an ESP32-C3-WROOM-02 with four TMC2209 stepper
drivers, is a KiCad design in
[toomuchtinkering/mecanum_platform_kicad](https://github.com/toomuchtinkering/mecanum_platform_kicad);
the pins the firmware uses are listed in
[`esp32c3_software/README.md`](esp32c3_software/README.md#hardware).

## Licence

| What | Licence |
|---|---|
| The firmware, the app, their build files and tools | MIT, see [LICENSE](LICENSE) |
| The documentation: the README files and [`docs/`](docs/ble-protocol.md) | CC BY 4.0, see [LICENSES/CC-BY-4.0.txt](LICENSES/CC-BY-4.0.txt) |

Copyright © 2026 Too Much Tinkering.

One part comes from elsewhere and keeps its own licence: the Gradle wrapper,
under the Apache License 2.0. [CREDITS.md](CREDITS.md) names its files.
