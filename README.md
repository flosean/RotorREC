# RotorREC

**ESP32-based action camera control for Betaflight, with recording status and battery feedback on OSD.**

RotorREC connects an action camera to your FPV setup. An ESP32 communicates with the camera over BLE, reads Betaflight ARM and USER modes over UART/MSPv2, controls recording, and sends camera-confirmed status and available telemetry to the OSD.

Current firmware version: **1.2.0-dev (new features pending hardware validation)**. **Earlier Betaflight UART communication and OSD functionality have been tested on real hardware and confirmed working by the project owner.**

## Features

- [GoPro and DJI changes and CAMLINK comparison (2026-12-12)](docs/camlink-comparison-2026-12-12.md) covers GoPro HiLight and wake controls, preset and tag readouts, DJI R SDK 360 video modes, stabilization readouts, sleep and pre-record warnings. Hardware validation is pending.
- The Chrome/Edge configurator and Python [passthrough manager](docs/passthrough.md) support camera selection, pairing and dual-slot firmware updates over UART.
- [DJI Osmo Nano (experimental)](docs/osmo-nano.md) supports a saved BLE target, normal video start/stop and camera-reported OSD data. Wake the camera manually. Hardware acceptance is pending.
- Saved USER1-USER4 selection, two/four OSD lines, C3 LED brightness and optional low-battery warning. Four-line DJI R SDK telemetry uses individually validated camera fields. See [camera settings](docs/camera-settings.md).
- Development additions: shared recording failure/unknown feedback, ARM/Button/Combi/Off modes, 0–30 second disarm delay with re-arm cancellation, persisted pending STOP, per-field telemetry warnings and editable OSD templates. Final acceptance is tracked in the [completion plan](docs/recording-completion-plan.md).
- Ground-only phone Wi-Fi settings/update, pairing removal/factory reset, diagnostics export and a separate explicit Betaflight OSD installation tool. See the [configurator guide](tools/web-configurator/README.md). Wi-Fi mode stops BLE/FC control; it is not an FC arming interlock.
- Persistent Link Pause retains pairing, disables BLE and clears the owned camera OSD lines. Resume from the manager or by holding BOOT for 1.2 seconds.
- DJI Action 2 legacy BLE/DUML: pairing, saved camera profiles, automatic reconnection, recording control, actual recording state, and battery level.
- DJI public R SDK: a separate protocol path for Action 4 / 5 Pro / 6 and Osmo 360. On Action 4, connection, recording control, and recording settings were verified in an earlier hardware revision.
- DJI R SDK reconnect restores the full session; recording requests require a recognized video state and camera confirmation after the ACK. Photo, pre-recording, playback and unknown states block shutter control.
- The [Open GoPro BLE adapter](docs/gopro.md) selects one-byte or two-byte IDs automatically and supports pairing, reconnection, video start/stop, encoding status, battery and keepalive. The Mission 1 and Mission 1 Pro path has passed simulated tests. GoPro hardware validation is pending.
- Betaflight USER1-USER4 recording control. USER1 is the default; assign the AUX channel and switch range in Betaflight Modes.
- OSD Custom Messages 1/2 for camera status/battery by default; optional 3/4 for settings/storage. Action 2 elapsed time is explicitly estimated from a confirmed start. GoPro optional time/storage/format queries fall back to basic status when unavailable; unsupported fields remain unknown.
- Short-press BOOT to toggle recording; hold 1.2–8 seconds and release to pair or resume Link Pause. Hold at least 8 seconds after normal boot and release for Wi-Fi. Known armed/failsafe/stale FC state blocks maintenance entry; recording, saving, pending commands and unresolved recording results also block it. Do not hold BOOT during power-on for this gesture.
- C3 Mini R4 red and green indicators, C3-Zero RGB indicator or C6-LCD-1.47 display.

## Support status

| Component | Status |
| --- | --- |
| DJI Action 2 | Pairing, recording, and status reporting verified; individual restart and out-of-range recovery tests passed; repeated stress testing remains open |
| DJI Action 4 | Connection, recording, and settings retrieval verified previously; hardware regression of the current modular version remains open |
| ESP32-C3-Zero | Flashed and verified to receive Action 2 status and battery data; visual confirmation of the revised LED colors and full operational regression remain open |
| ESP32-C6-LCD-1.47 | LCD verified previously; current-version hardware regression remains open |
| Betaflight UART and OSD | Tested on real hardware and confirmed working by the project owner |
| GoPro | Official Open GoPro BLE adapter implemented; hardware compatibility and functional validation pending |
| DJI Osmo Nano | Experimental DUML adapter, ID 4. [Setup and hardware acceptance](docs/osmo-nano.md) |
| 1.2 settings, four-line OSD, warnings and Link Pause | Implemented; host tests and all three board builds pass; current-version hardware acceptance remains pending |

See [verification status](docs/verification-status.md) for evidence and remaining checks.

The historical [2026-10-22 protocol research](docs/camera-protocol-research.md) compares official DJI/Open GoPro sources, CAMLINK and public ESP32/Swift implementations. The Action 2 command payloads and verified status fields are retained; its DUML receiver now handles split and concatenated frames. These changes require hardware regression separately from the earlier verified Action 2 baseline.

## Hardware and wiring

| Board | ESP32 TX to FC RX | ESP32 RX to FC TX | Local interface |
| --- | --- | --- | --- |
| [RotorREC C3 Mini R4](docs/c3-mini-r4.md) (4 MB) | GPIO21 | GPIO20 | JP1 BOOT pads, RST, green GPIO4, red GPIO10, native USB |
| Waveshare ESP32-C3-Zero (4 MB) | GP0 | GP1 | BOOT, GPIO10 RGB, USB logs |
| Waveshare ESP32-C6-LCD-1.47 (8 MB) | GPIO18 | GPIO19 | BOOT, LCD, USB logs |

Connect a common ground. UART uses **3.3 V logic, 115200 baud, 8N1**. Power the board from USB for initial testing; never connect battery voltage or 5 V to a GPIO.

The integration targets **Betaflight 2025.12 or newer, with MSP API 1.47 or newer**. Enable MSP on an unused UART, assign an AUX switch to USER1, and enable both OSD Custom Message elements. Remove propellers for bench testing and move the switch to its inactive position before enabling control. See [Betaflight setup](docs/betaflight-setup.md).

## Quick start

For the complete first-use sequence, success checks and recovery steps, see the [end-to-end user guide](docs/user-journey.md) (Traditional Chinese).

Use **ESP-IDF v5.5.5**. Open an initialized ESP-IDF terminal, then clone the repository:

```sh
git clone https://github.com/flosean/RotorREC.git
cd RotorREC
```

For the custom **C3 Mini R4**, run `./tools/passthrough.ps1 -Board r4` from PowerShell. See [R4 wiring and first installation](docs/c3-mini-r4.md).

ESP32-C3-Zero, without a display or downloaded component dependencies:

```sh
idf.py -B build-passthrough-c3 -DIDF_TARGET=esp32c3 -DSDKCONFIG=build-passthrough-c3/sdkconfig -DSDKCONFIG_DEFAULTS=config/sdkconfig.c3-zero.defaults build
idf.py -B build-passthrough-c3 -p PORT flash monitor
```

ESP32-C6-LCD-1.47, with LVGL downloaded on the first build:

```sh
idf.py -B build-passthrough-c6 -DIDF_TARGET=esp32c6 -DSDKCONFIG=build-passthrough-c6/sdkconfig -DSDKCONFIG_DEFAULTS=sdkconfig.defaults build
idf.py -B build-passthrough-c6 -p PORT flash monitor
```

Replace `PORT` with your serial port. Use a separate build directory for each board and flash only the image for your board. See [building and flashing](docs/build-and-flash.md) for PowerShell wrappers and tool requirements.

Action 2 is the default. Select DJI R SDK, Osmo Nano or GoPro with the [passthrough manager](docs/passthrough.md). Changing the selection restarts the ESP. Version 1.0 installations require one USB installation of the new bootloader, partition table and application before passthrough updates work.

## Camera settings and Link Pause

Open the [Chrome configurator](tools/web-configurator/README.md) from a local server:

```sh
python -m http.server 8000 --bind 127.0.0.1 --directory tools/web-configurator
```

Visit `http://127.0.0.1:8000` in desktop Chrome or Edge. It connects directly through Web Serial and provides camera selection, pairing, saved settings and ZIP firmware updates. Python here only serves static files; serial communication needs no Python packages. Use HTTPS when hosting it elsewhere.

The alternative Python manager requires Python 3.10+ with pyserial 3.5; its GUI also uses tkinter:

```sh
python -m pip install pyserial==3.5
python tools/rotorrec_manager.py gui
```

Connect to the FC USB port, close Betaflight Configurator, and choose **Read status** before editing settings. **Save settings & restart** saves USER1-USER4, two/four OSD lines, C3 LED brightness (1-100%) and the camera low-battery threshold (0=off). Defaults are two OSD lines, 5% LED brightness and disabled low-battery/remaining-time thresholds; important recording/storage warnings remain enabled. Configure the matching USER mode and Custom Message elements in Betaflight.

Four-line mode adds available recording/remaining time, resolution/FPS and capacity. DJI R SDK and GoPro fields are individually validated; Action 2 only estimates elapsed time after an observed recording start and marks it `~`. Unknown or stale fields show `--`. After four-line mode has been enabled, switching back to two lines clears Messages 3/4; the module retains ownership of those lines.

**Pause camera link** saves Link Pause and restarts without initializing BLE. Pairing is retained across power cycles. Resume in the manager or hold BOOT for 1.2 seconds. Settings changes are rejected while the connected camera is recording, saving, awaiting a command or has unconfirmed recording status. After maintenance, power-cycle the **FC** to leave passthrough and restore OSD/USER control.

See [camera settings and acceptance](docs/camera-settings.md) for CLI commands and behavior, and [passthrough setup](docs/passthrough.md) for firmware update packages. Existing 1.1 dual-slot installations can update to 1.2 without another layout migration.

## Project layout

```text
main/
  app_main.c       Startup and main loop
  camera/          Shared camera state and control; separate DJI and GoPro adapters
  betaflight/      MSPv2, USER mode policy, UART, and OSD
  management/      Framing, saved settings, camera selection, UART update receiver
  platform/        Button, LCD, and RGB hardware interfaces
  ui/              Display, headless logging, and status indication
components/        Required DJI and Waveshare components
config/            Board defaults and partition tables
tests/             Host tests for protocol, control policy, and status indication
tools/             Build and test entry points
docs/              Setup, architecture, requirements, and verification
version.txt        Firmware version source
```

Camera protocols and Betaflight interact through the shared camera controller. UI code does not access BLE directly. See [architecture](docs/architecture.md).

Only current source, tests, and documentation are tracked. Build output, packet captures, historical snapshots, downloaded research material, unfinished PCB drafts, and personal settings stay outside Git.

## Tests

On Windows, use Visual Studio C++ Build Tools and a Python environment with pyserial. Run the native suites and Python manager tests together, followed by the Tk and Node checks.

```powershell
.\tools\test-all.ps1
python tests/test_manager_gui.py
node --test tests/test_web_configurator.mjs tests/test_bf_setup.mjs
```

For a single suite, use `-Suite betaflight`, `-Suite dji`, `-Suite gopro` or `-Suite management`. The existing per-suite scripts remain available. Tests cover MSP framing, USER policy, two/four-line OSD, LED brightness, DJI telemetry callbacks and management storage/update failures. The GUI test requires tkinter.

The [verification log](docs/verification-status.md) separates host tests, board builds and package checks from physical BLE, OSD and power-loss tests.

## Documentation and licensing

- [Documentation index](docs/README.md)
- [Changelog](CHANGELOG.md)
- [Third-party notices](THIRD_PARTY_NOTICES.md)

A project-wide license has not yet been selected for the original code. Third-party components retain their own notices and terms. RotorREC is an independent project.
