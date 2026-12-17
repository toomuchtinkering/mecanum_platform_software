# Motion Controller System — ESP32-C3

Firmware for the motion controller of a four-wheel mecanum robot. Receives joystick commands over BLE and drives 4 stepper motors via TMC2209 drivers. Built with ESP-IDF via PlatformIO, targeting the ESP32-C3.

## Features

- **BLE joystick input** — NimBLE GATT server receives speed, angle, and rotation data from a mobile app
- **4× stepper motor control** — Hardware timer (gptimer) ISR at 200 kHz generates jitter-free step pulses using a phase accumulator/Bresenham approach
- **TMC2209 UART drivers** — Single-wire UART protocol for configuring and monitoring 4 TMC2209 stepper drivers (StealthChop, 16× microstepping with 256× interpolation, configurable current)
- **Switchable kinematics** — Compile-time choice between a custom quadrant-based model (ported from Arduino) and standard Mecanum inverse kinematics
- **Linear acceleration ramps** — Configurable acceleration rate for smooth speed transitions (can be disabled)
- **Multi-layer motor safety** — BLE disconnect stop, data timeout, and ISR-level hardware watchdog ensure motors stop if communication is lost
- **Runtime debug control** — Optional BLE characteristic for changing per-module log levels without reflashing
- **TMC2209 diagnostics** — Background task monitors driver status (current, chopper mode, stall detection, overtemp, open-load)

## Hardware

| Function | GPIO | Notes |
|---|---|---|
| Console UART (USB) | IO20 (RX), IO21 (TX) | CP2102 USB-to-UART bridge |
| TMC2209 UART | IO18 (RX), IO19 (TX) | Single-wire: IO19 → 1KΩ → IO18, shared bus |
| Stepper 0 (FR) | IO2 (STEP), IO3 (DIR) | |
| Stepper 1 (FL) | IO4 (STEP), IO5 (DIR) | |
| Stepper 2 (RL) | IO6 (STEP), IO7 (DIR) | |
| Stepper 3 (RR) | IO8 (STEP), IO10 (DIR) | IO9 skipped (boot button) |

**TMC2209 driver addresses:** 0x00, 0x01, 0x02, 0x03 on the shared UART bus.

**Default motor settings:** 1200 mA RMS, 16× microstepping (256× interpolation via intpol), StealthChop enabled.

## Prerequisites

- **[PlatformIO Core](https://docs.platformio.org/en/latest/core/installation/index.html)** (`pio`) or the **PlatformIO IDE** extension for VS Code
- **ESP32-C3 development board** connected via USB

PlatformIO downloads the ESP-IDF framework and the RISC-V toolchain itself on
the first build — there is no separate ESP-IDF installation to manage and no
`export.sh` to source. The exact ESP-IDF version is pinned by the `platform`
line in `platformio.ini`.

> The project keeps the standard ESP-IDF layout, so a manual
> `idf.py build` against a locally installed ESP-IDF still works if you
> prefer it. Both build systems read the same `CMakeLists.txt`,
> `Kconfig.projbuild`, and `sdkconfig.defaults`.

## Build & Flash

### Using VS Code PlatformIO Extension (recommended)

1. Open this folder in VS Code
2. Build, Upload, and Monitor are on the PlatformIO toolbar at the bottom of
   the window (checkmark / arrow / plug icons)

### Using Command Line

```bash
# Build
pio run

# Flash (PlatformIO auto-detects the port; override with upload_port in platformio.ini)
pio run -t upload

# Monitor serial output (Ctrl+C to exit)
pio device monitor

# Build, flash, and monitor in one command
pio run -t upload -t monitor

# Wipe build output
pio run -t clean

# List detected serial ports
pio device list
```

## Configuration

Run `pio run -t menuconfig` and navigate to **Motion Controller Configuration**:

| Option | Default | Description |
|---|---|---|
| Kinematic model | Mecanum | `Custom` (original Arduino quadrant-based) or `Mecanum` (standard inverse kinematics) |
| Motor RMS current | 1200 mA | Configurable 500–1500 mA via menuconfig |
| Acceleration ramp | Enabled | Linear ramp for smooth speed transitions |
| Acceleration rate | 50000 µsteps/s² | Reaches full speed (16000 µsteps/s) in ~0.32 s |
| BLE debug control | Enabled | Runtime log level changes via BLE |
| Startup log level | 3 (INFO) | 0=NONE, 1=ERROR, 2=WARN, 3=INFO, 4=DEBUG, 5=VERBOSE |

## BLE Interface

> The normative wire contract lives in [`../docs/ble-protocol.md`](../docs/ble-protocol.md)
> and is shared with the Android controller app. The summary below is a
> convenience copy; if the two disagree, that document wins.

| Item | UUID |
|---|---|
| Service | `4fafc201-1fb5-459e-8fcc-c5c9c331914b` |
| Joystick characteristic | `beb5483e-36e1-4688-b7f5-ea07361b26a8` (write) |
| Debug characteristic | `beb5483e-36e1-4688-b7f5-ea07361b26a9` (write, optional) |
| Telemetry characteristic | `beb5483e-36e1-4688-b7f5-ea07361b26aa` (read, notify) |

**Telemetry** (`<V,{volts}>`, notified) reports pack voltage. It is inert on
this board: `CONFIG_MOTION_BATTERY_MONITOR_ENABLE` defaults to `n` and cannot
be enabled, because ADC1 spans GPIO0–GPIO4 and every one of those is spoken
for — GPIO2–4 by the steppers, GPIO0/GPIO1 by CAN. The code is kept for a
future extension board; the app shows a dash until a voltage arrives.

**Joystick data format** (ASCII):
```
<1,{speed}>\n<2,{angle}>\n<3,{rotation}>
```
- `speed` — **0 to 100** (percentage of maximum)
- `angle` — **-180 to +180** (degrees, direction of travel)
- `rotation` — **-100 to +100** (in-place rotation, positive = anticlockwise)

All three are percentages/degrees, not normalized 0–1 values: the firmware
divides `speed` and `rotation` by 100 (`kinematics.c`), matching the original
Arduino code. A packet whose values fall outside these ranges — or that
contains `nan`/`inf` — is logged and dropped, and the motors keep their last
valid command until the ISR watchdog stops them after 500 ms.

The `\n` separators are optional: `sscanf` treats whitespace in its format
string as "any run of whitespace, including none", so `<1,50><2,90><3,0>`
parses identically and is easier to type into a generic BLE app.

**Debug control format** (ASCII):
```
<LOG,{tag},{level}>
```
Example: `<LOG,TMC,4>` sets the TMC module to DEBUG level.

## Project Structure

```
├── platformio.ini              PlatformIO env: platform pin, board, monitor settings
├── CMakeLists.txt              Top-level project CMake (shared with idf.py)
├── sdkconfig.defaults          Default Kconfig values (BLE, UART, FreeRTOS)
├── partitions.csv              Partition table: 3 MB factory app on 4 MB flash
├── README.md                   This file
└── main/                       The ESP-IDF "main" component (PlatformIO's src_dir)
    ├── CMakeLists.txt          Component registration & dependencies
    ├── Kconfig.projbuild       Custom menuconfig options
    ├── main.c                  app_main(), init sequence, motor control task
    ├── ble_server.h/.c         NimBLE GATT server, joystick parsing
    ├── stepper_control.h/.c    gptimer ISR, phase accumulator step generation
    ├── tmc2209_uart.h/.c       TMC2209 single-wire UART protocol driver
    ├── tmc2209_diagnostics.h/.c  Periodic driver status monitoring
    ├── kinematics.h/.c         Joystick → wheel speed conversion
    └── accel_ramp.h/.c         Linear acceleration interpolation
```

`temp.ino`, which the code mentions, is the robot's earlier Arduino sketch. The
custom kinematic model is a port of it; the sketch itself is not published.

`sdkconfig.defaults` is the tracked source of truth for build configuration.
PlatformIO generates `sdkconfig.esp32c3` from it; that generated file is
gitignored. As with plain ESP-IDF, changes made in `menuconfig` land in the
generated file only — copy anything you want to keep into
`sdkconfig.defaults`.

## Architecture

```
BLE (NimBLE)                    Joystick App
     │
     ▼
 xQueueOverwrite ──► Motor Control Task (10 ms loop, prio 22)
                          │
                          ├─► ble_server_is_connected()  → disconnect stop
                          ├─► kinematics_compute()       → 4 wheel speeds
                          ├─► accel_ramp_update()        → smoothed speeds
                          ├─► stepper_set_speeds()       → ISR speed array
                          └─► stepper_feed_watchdog()    → reset ISR WDT
                                    │
                                    ▼
                          gptimer ISR (200 kHz)
                          Phase accumulator per motor
                          Direct GPIO register writes
                          ISR watchdog (500 ms timeout)
                                    │
                                    ▼
                          TMC2209 × 4 (StealthChop)
                          16× µstep + 256× interpolation
                          STEP/DIR pulse generation

 TMC Diagnostics Task (1 Hz, prio 2)
     └─► Reads DRV_STATUS, TSTEP via UART
```

## Motor Safety

Three independent safety layers ensure motors stop if communication is lost:

1. **BLE disconnect** — The motor task polls `ble_server_is_connected()` every 10 ms. On disconnect, motors immediately ramp to zero. The BLE disconnect event handler also sends a zero-speed command.
2. **Data timeout** — If no valid joystick data arrives for 2 seconds (regardless of connection state), the motor task ramps its speeds to zero. The ISR watchdog has stopped the motors by then; this layer makes them start from standstill when data returns.
3. **ISR watchdog** — `stepper_feed_watchdog()` is only called when valid joystick data arrives. After 500 ms without it, the hardware timer ISR force-zeros all motor speeds on every tick, before it makes a step. Speeds that `accel_ramp_update()` writes in the meantime have no effect. This is the layer that stops the motors when the data stops, and it works even if the motor task is completely stalled.

Layers 1 and 2 have been exercised on hardware; layer 3 has not been tested on
its own. To test it, lift the wheels off the floor and stop sending joystick
data while the robot is connected and driving: the motors must stop after 500 ms.

**Kinematic models:** the standard Mecanum model is the default and is checked on
the robot: forward, reverse, sideways, diagonals, turning on the spot and
combined moves. The custom model can be selected in `menuconfig`.

## Troubleshooting

- **TMC2209 UART timeouts** — Verify motor voltage (VM) is supplied; the TMC2209 UART won't respond without it. Check the 1KΩ resistor between IO19 (TX) and IO18 (RX). Ensure correct driver addresses (MS1/MS2 pins set to 0x00–0x03).
- **BLE not visible** — The device advertises as "MotionCtrl". Make sure no other device is already connected (max 1 connection).
- **Motors not moving** — Check that BLE data is being received (enable DEBUG logging). Verify STEP/DIR wiring matches the GPIO table above.
- **Motors stall at high speed** — Reduce microstepping or enable SpreadCycle transition via TPWMTHRS. The default 16× microstepping with intpol provides good performance. Higher microstepping (64×) may cause stalls due to ISR timing constraints.
- **Build errors** — Run `pio run -t clean` (or delete `.pio/`) and rebuild. To force PlatformIO to re-resolve the toolchain and framework packages, `pio pkg update` in the project directory.
- **Debugging** — `debug_tool = esp-builtin` is unavailable: `sdkconfig.defaults` disables USB-Serial-JTAG so that IO18/19 are free for the TMC2209 bus. JTAG debugging requires an external adapter.

## TMC2209 Diagnostics

A background task (`tmc_diag`, priority 2) reads each driver's status registers once per second and logs them. Example output:

```
I (12345) TMC_DIAG: [0] SG=  0 CS= 5 stealth moving | temp=<120C ot=0 otpw=0 ola=0 olb=0 s2ga=0 s2gb=0 tstep=142
I (12345) TMC_DIAG: [1] SG= 12 CS= 8 stealth moving | temp=<120C ot=0 otpw=0 ola=1 olb=1 s2ga=0 s2gb=0 tstep=71
```

### Field Reference

| Field | Source Register | Description |
|---|---|---|
| `SG` | SG_RESULT (0x41) | StallGuard result (0–1023). Lower values = higher load. 0 may indicate a stall. |
| `CS` | DRV_STATUS[20:16] | Actual motor current scale (0–31). Reflects real-time current after StealthChop regulation. |
| `stealth` / `spread` | DRV_STATUS[30] | Active chopper mode. `stealth` = StealthChop (quiet), `spread` = SpreadCycle (high-torque). |
| `moving` / `standstill` | DRV_STATUS[31] | Motor state. `standstill` when no step pulses detected (IHOLD active). |
| `otpw` | DRV_STATUS[0] | Over-temperature pre-warning (~120 °C). Warning only, motors still run. |
| `ot` | DRV_STATUS[1] | Over-temperature shutdown. **Driver output disabled if 1.** |
| `s2ga` | DRV_STATUS[2] | Short to ground phase A. **Check wiring if 1.** |
| `s2gb` | DRV_STATUS[3] | Short to ground phase B. **Check wiring if 1.** |
| `s2vsa` / `s2vsb` | DRV_STATUS[4] / [5] | Short to supply, phase A / B. **Check wiring if 1.** |
| `ola` | DRV_STATUS[6] | Open load indicator phase A. Often 1 at low speed/standstill — normal. |
| `olb` | DRV_STATUS[7] | Open load indicator phase B. Often 1 at low speed/standstill — normal. |
| `temp` | DRV_STATUS[11:8] | Temperature band from the t120/t143/t150/t157 comparators. |
| `tstep` | TSTEP | Time between microsteps in clock cycles. 1048575 (0xFFFFF) = standstill/very slow. Lower = faster. |

### Interpreting Common Patterns

- **`olb=1` at standstill** — Normal. TMC2209 open-load detection requires current flow and is unreliable below ~100 mA.
- **`CS` value lower than IRUN** — StealthChop auto-tuning is actively reducing current to match load. This is expected and efficient.
- **`tstep=1048575`** — Motor is at standstill or moving extremely slowly (register saturates at 0xFFFFF).
- **`SG=0` while moving** — Motor may be stalled or under very heavy load. Check mechanical binding.
- **`otpw=1`** — Driver is getting hot. Consider reducing motor current via menuconfig or improving cooling.
