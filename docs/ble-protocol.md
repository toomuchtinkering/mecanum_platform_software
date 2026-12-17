# BLE protocol — controller app ↔ ESP32-C3 firmware

This is the single source of truth for the wire contract between the two
halves of this repository. It is **normative**: where this document and
either implementation disagree, the implementation is wrong.

Both sides hardcode the UUIDs and the payload grammar independently, so a
change to anything below must land in **one commit that touches both
halves**. That requirement is the reason the firmware and the app share a
repository.

| Side | Implemented in |
|---|---|
| Firmware | `esp32c3_software/main/ble_server.c` |
| App (UUIDs, transport) | `android_app/RobotController/src/main/java/com/example/robotcontroller/ble/RobotBleClient.kt` |
| App (payload format) | `android_app/RobotController/src/main/java/com/example/robotcontroller/protocol/DriveCommand.kt` (joystick), `Telemetry.kt` (telemetry) |

## Transport

| Property | Value |
|---|---|
| Role | Firmware = GATT server / peripheral; app = GATT client / central |
| Advertised name | `MotionCtrl` |
| Advertising data | Flags (general discoverable, BR/EDR unsupported) + complete 128-bit service UUID list |
| Scan response | Device name |
| Concurrent connections | **1** (`CONFIG_BT_NIMBLE_MAX_CONNECTIONS=1`) |
| Connection interval | Not constrained by the firmware — it accepts whatever the central negotiates |
| Bonding / encryption | None. The link is unauthenticated, which is why the firmware validates every payload. |

## GATT layout

Primary service **`4fafc201-1fb5-459e-8fcc-c5c9c331914b`**

| Characteristic | UUID | Properties |
|---|---|---|
| Joystick | `beb5483e-36e1-4688-b7f5-ea07361b26a8` | Write, Write Without Response |
| Debug (optional) | `beb5483e-36e1-4688-b7f5-ea07361b26a9` | Write, Write Without Response |
| Telemetry | `beb5483e-36e1-4688-b7f5-ea07361b26aa` | Read, Notify |

The two write characteristics support neither **Read**, **Notify** nor
**Indicate**, and carry no CCCD. Do not attempt to subscribe to them.

Telemetry is the only path from firmware to app. It carries a CCCD
(`00002902-…`) which NimBLE adds automatically for a notify characteristic;
the app subscribes by writing `0x0001` to it. A **Read** returns the most
recent frame, or an empty value if none has been published yet.

The debug characteristic exists only when the firmware is built with
`CONFIG_MOTION_DEBUG_BLE_CONTROL=y` (the default). The app must treat it,
and telemetry, as optional and tolerate their absence — firmware predating
this document exposes no telemetry characteristic at all.

### MTU

A full joystick frame is 34 bytes at its longest, which does not fit the
20-byte ATT payload of the default 23-byte MTU; at that size the stack has
to split every frame into a queued long write. The app therefore requests a
185-byte MTU after service discovery and only uses unacknowledged writes when
the negotiated payload is large enough, falling back to acknowledged writes
otherwise. The firmware accepts either.

## Joystick payload

ASCII, written to the joystick characteristic:

```
<1,{speed}>\n<2,{angle}>\n<3,{rotation}>
```

| Field | Range | Unit | Meaning |
|---|---|---|---|
| `speed` | `0` … `100` | percent | Translation speed magnitude |
| `angle` | `-180` … `+180` | degrees | Direction of travel — see below |
| `rotation` | `-100` … `+100` | percent | In-place rotation; **positive = anticlockwise** |

These are percentages and degrees, **not** normalised 0–1 values: the
firmware divides `speed` and `rotation` by 100 in `kinematics.c`.

### Angle convention

Right-handed, body-fixed: **x forward, y left, z up**, angle measured from the
forward axis and increasing anticlockwise seen from above.

| `angle` | Direction |
|---|---|
| `0` | straight ahead |
| `+90` | left |
| `-90` | right |
| `+180` / `-180` | astern |

`speed` is a magnitude and is never negative; reversing is `angle = ±180`, not
a negative speed.

`rotation` shares the frame: positive turns anticlockwise seen from above,
which is a left turn — the same sense in which `angle` increases.

Parsing rules:

- The firmware parses with `sscanf(buf, "<1,%f>\n<2,%f>\n<3,%f>", …)`.
  Whitespace in a `sscanf` format matches any run of whitespace **including
  none**, so `<1,50><2,90><3,0>` parses identically to the newline-separated
  form. The `\n` separators are therefore optional on the wire; the app
  currently sends them.
- Values are formatted by the app with `%.2f` under `Locale.US`. A
  locale-dependent decimal comma would fail to parse — keep the explicit
  locale.
- Maximum write length is **128 bytes**. Longer or empty writes are
  silently dropped.

Rejection behaviour — a write is **dropped, never clamped**, and the motors
keep their last valid command until a safety timeout fires, if:

- fewer than 3 fields parse (logged as `Malformed data` on tag `BLE_DATA`);
- any field is `nan` or `inf` (`sscanf("%f")` accepts both, and the later
  cast to `int32_t` would be undefined behaviour);
- any field falls outside the ranges above.

## Cadence and safety timeouts

The app must send continuously, not only on joystick movement. It currently
writes every **100 ms** (10 Hz) for as long as the connection is up.

Three independent firmware layers stop the motors, so a stalled app stops
the robot rather than latching its last command:

| Layer | Timeout | Trigger |
|---|---|---|
| Disconnect stop | immediate | BLE link drops |
| Data timeout | **2000 ms** | No valid joystick write arrives (`main.c`) |
| ISR watchdog | **500 ms** | Watchdog not fed from the motor task (`stepper_control.c`); fires even if that task is stalled |

The ISR watchdog is fed only when *valid* joystick data arrives, so a stream
of malformed or out-of-range writes stops the motors in 500 ms.

## Debug payload

ASCII, written to the debug characteristic:

```
<LOG,{tag},{level}>
```

Parsed with `sscanf(buf, "<LOG,%31[^,],%d>", …)`, so the tag is at most 31
characters. Levels: `0`=NONE, `1`=ERROR, `2`=WARN, `3`=INFO, `4`=DEBUG,
`5`=VERBOSE.

Valid tags: `MAIN`, `BLE`, `BLE_DATA`, `STEPPER`, `KINEM`, `ACCEL`, `TMC`,
`TMC_DIAG`.

Example: `<LOG,TMC,4>` raises the TMC driver module to DEBUG.

## Telemetry payload

Notified on the telemetry characteristic, ASCII, no separators between
fields and no trailing newline required:

    <V,{volts}><T,{driver},{band},{faults}>…

| Field | Range | Meaning |
|---|---|---|
| `volts` | `0.00` … `99.99` | Pack voltage measured at the divider |
| `driver` | `0` … `3` | Stepper index: 0 = FR, 1 = FL, 2 = RL, 3 = RR |
| `band` | `0` … `4` | Driver temperature band (below) |
| `faults` | `00` … `FF` | `DRV_STATUS[7:0]`, two uppercase hex digits |

**Every field is optional.** `<V,…>` is absent when no battery divider is
fitted, and a `<T,…>` entry is absent for a driver that did not answer over
UART. Absence means *not reporting*, and must not be displayed as zero — for a
temperature that is the difference between no information and a reassuring one.

Formatted with `%.2f` under the C locale. The `V` and `T` tags deliberately do
not collide with the numeric tags of the joystick frame, which travel in the
opposite direction on a different characteristic.

### Driver temperature bands

The TMC2209 reports no absolute temperature — only four comparators against
fixed thresholds, `DRV_STATUS[11:8]`. Five bands is therefore the entire
resolution available, and the app draws exactly five segments rather than
implying a continuum.

| `band` | Meaning |
|---|---|
| 0 | below 120 °C |
| 1 | at or above 120 °C |
| 2 | at or above 143 °C |
| 3 | at or above 150 °C |
| 4 | at or above 157 °C |

A band value beyond 4 must clamp to the hottest, never to 0.

### Fault byte

`faults` is the low byte of `DRV_STATUS` carried verbatim, because on a
TMC2209 that byte is exactly the eight fault flags:

| Bit | Flag | |
|---|---|---|
| 0 | `otpw` | over-temperature pre-warning |
| 1 | `ot` | over-temperature — **driver output disabled** |
| 2 / 3 | `s2ga` / `s2gb` | short to ground, phase A / B |
| 4 / 5 | `s2vsa` / `s2vsb` | short to supply, phase A / B |
| 6 / 7 | `ola` / `olb` | open load, phase A / B |

Open load asserts routinely at standstill and low speed, so it must not be
presented as a fault; a warning that is almost always on is a warning that gets
ignored.

Readers must **ignore unrecognised trailing content** so fields can be added
later without breaking older app builds, and must reject a frame they cannot
parse rather than substituting a default — a battery reading invented by the
app is worse than none.

### Battery monitoring is not enabled

`CONFIG_MOTION_BATTERY_MONITOR_ENABLE` defaults to `n` and **cannot be
turned on with the current board**. ADC1 on the ESP32-C3 covers GPIO0–GPIO4:
GPIO2–GPIO4 drive steppers and GPIO0/GPIO1 are used for CAN, so there is no
pin left for a divider. The firmware and app support the frame in
anticipation of an extension board.

Until then the firmware publishes nothing and the app shows a dash rather
than a voltage. The app treats a reading at or below 9.90 V as critical and
at or below 10.50 V as low, from the 3.30 V and 3.50 V per-cell figures for
the 3S pack; a pin left floating would read near zero and therefore show as
critical, which is the safe direction to be wrong in.

## Changing the protocol

1. Edit this document first.
2. Change `ble_server.c` and the app's `ble/RobotBleClient.kt` /
   `protocol/DriveCommand.kt` / `protocol/Telemetry.kt` in the **same
   commit**.
3. Note the change in `esp32c3_software/README.md` if the user-visible
   summary there goes stale.

Firmware and app are only guaranteed to interoperate at the same commit.
