# RotorREC

Control a DJI or GoPro action camera from a Betaflight switch and see whether the camera is recording in your goggles. RotorREC runs on an ESP32. It reads the flight controller (FC) over a spare UART, sends commands to one camera over Bluetooth Low Energy (BLE), and writes the camera's reported state to Betaflight OSD Custom Messages.

[繁體中文操作指南](docs/user-journey.md) · [Wiring](#boards-and-wiring) · [First installation](#first-installation) · [Verification log](docs/verification-status.md) · [Licenses and credits](#licenses-and-credits)

**[1.2.0-dev](version.txt) is a development build.** The default setup uses DJI Action 2, USER1 and two OSD lines. Both Waveshare images include every camera adapter. Change the camera in the configurator without rebuilding.

## Camera support

| Camera | Select | What has been tested |
| --- | --- | --- |
| [DJI Action 2](docs/action2.md) | `action2` | On C6, the camera reconnected after reboot and reported video standby, 4K60 4:3, storage, time remaining and battery data. Earlier builds recorded clips. The new optional switch from photo to video still needs a camera test. |
| DJI Osmo Action 4, 5 Pro, 6 and Osmo 360 | `dji-rsdk` | Earlier Action 4 tests covered connection, recording and settings. The current R SDK path needs a new bench test on each model. |
| [DJI Osmo Nano](docs/osmo-nano.md) | `nano` | Experimental. Simulated pairing and normal video control. Wake the camera manually and have the Vision Dock ready for first pairing. |
| [Open GoPro BLE 2.0](docs/gopro.md) | `gopro` | Simulated one-byte and two-byte ID queries, including the Mission path. No GoPro model has passed a RotorREC hardware test yet. |

A command acknowledgement alone never produces `CAM REC`. Wait for the camera to confirm recording. On Action 2, automatic switching from photo standby to video is **off by default**. When enabled, it only runs on a start request and requires fresh video and idle confirmation.

## Boards and wiring

Remove the propellers for bench tests. Disconnect power before wiring. Use a free bidirectional UART with **3.3 V logic, 115200 baud, 8N1** and common ground. Connect TX to RX in both directions. Keep 5 V and battery voltage off the UART pins.

| Board | Build profile | ESP TX → FC RX | ESP RX ← FC TX | Display |
| --- | --- | --- | --- | --- |
| [Waveshare ESP32-C3-Zero](docs/esp32-c3-zero.md), 4 MB | `c3` | GPIO0 | GPIO1 | RGB LED |
| Waveshare ESP32-C6-LCD-1.47, 8 MB | `c6` | GPIO18 | GPIO19 | LCD |

On the C3-Zero, GPIO18 and GPIO19 carry USB. Use GPIO0 and GPIO1 for the FC connection.

## First installation

### 1. Flash the ESP32 over its own USB connection

Use ESP-IDF v5.5.5. In an ESP-IDF PowerShell terminal, replace `c6` and `COMxx` with the profile above and the ESP32 port. [Build instructions](docs/build-and-flash.md) include direct `idf.py` commands for other shells.

```powershell
git clone https://github.com/flosean/RotorREC.git
cd RotorREC
.\tools\passthrough.ps1 -Board c6 -IdfArguments @('-p','COMxx','flash','monitor')
```

Confirm the board boots and prints `RotorREC 1.2.0-dev`. Exit the monitor with Ctrl+]. A blank board or a 1.0 single-app installation needs this full USB flash. Boards with the 1.1 dual-slot layout can use a [board-specific update ZIP](docs/passthrough.md).

### 2. Configure Betaflight

Use Betaflight 2025.12 or later with MSP API 1.47 or later in the 1.x series. Connect to the **FC USB port** and open Betaflight Configurator.

1. In **Ports**, enable MSP at 115200 on the wired UART.
2. In **Modes**, assign a two-position AUX switch to USER1. If USER1 is missing, check [PinioBox assignments](docs/betaflight-setup.md#flight-controller-setup) before changing existing resources.
3. In **OSD**, place Custom Messages 1 and 2. Enable 3 and 4 if you select four lines in RotorREC. Save and close Betaflight Configurator.

### 3. Select and pair the camera

Keep the FC connected and make sure the ESP32 has power. Some FCs leave peripherals unpowered on USB. From the repository root, serve the [web configurator](tools/web-configurator/README.md) locally.

```sh
python -m http.server 8000 --bind 127.0.0.1 --directory tools/web-configurator
```

Open [localhost:8000](http://127.0.0.1:8000/) in desktop Chrome or Edge. Connect to the FC serial port, select the wired UART and read the module status. The ESP32 USB port is for flashing and logs. A [Python GUI and CLI](docs/passthrough.md) are also available.

Choose the camera adapter, save and restart if it changed, then put only the intended camera in pairing mode. Accept the prompt or verify the pairing code on the camera. If the initial scan has ended, use the pair button. Close the configurator and **fully power-cycle the FC** to exit passthrough. Disconnect any USB or battery supply keeping it powered.

### 4. Check a recording on the bench

Select video on the camera. Leave USER1 inactive for at least 200 ms after startup or signal recovery. Check for `CAM STANDBY`, switch on and wait for `CAM REC`. Switch off, wait for saving to finish and play back the clip before flying.

This four-line example uses values reported by an Action 2 in standby.

```text
CAM STANDBY
B94% R20:22
4K60 4:3
MEM 18445MB
```

`R` is the camera's remaining time estimate. `MEM` is free space on the selected storage medium. A leading `~` marks elapsed time estimated from an observed start. Unavailable fields show `--`.

**If the ESP32 loses power or its UART disconnects, the FC can keep the last OSD text on screen.** Check the camera directly if the display stops updating.

## Controls and maintenance

After normal startup, BOOT actions take effect when you release the button.

| Hold time | Action |
| --- | --- |
| 60 ms to under 1.2 s | Request start or stop when the camera is ready |
| 1.2 s to under 8 s | Request pairing, or resume a paused link |
| 8 s or more | Enter ground Wi-Fi maintenance when the module permits it |

Save the Wi-Fi credentials before using the shortcut. Wi-Fi maintenance suspends BLE and FC communication, including ARM monitoring. Hold BOOT for at least 1.2 seconds and release to exit.

[Camera settings](docs/camera-settings.md) cover USER1–4, ARM, Button, Combi and Off, delayed stop, Link Pause, battery warnings and OSD templates. The separate [OSD placement tool](tools/web-configurator/README.md) supports Betaflight MSP APIs 1.47 and 1.48.

## Development

The [architecture guide](docs/architecture.md) explains how the adapters share recording confirmation and telemetry. See the [documentation index](docs/README.md) and [changelog](CHANGELOG.md) for protocol notes and release history.

On Windows, install Visual Studio C++ Build Tools, the Windows SDK, Python 3.10+ with Tk, and Node.js. Run the host tests from the repository root.

```powershell
python -m pip install pyserial==3.5
.\tools\test-all.ps1
python tests/test_manager_gui.py
node --test tests/test_web_configurator.mjs tests/test_bf_setup.mjs
```

## Licenses and credits

RotorREC has **no project-wide license** for its original code. Public access on GitHub does not grant a general right to reuse or redistribute it. See [GitHub's licensing guide](https://docs.github.com/en/repositories/managing-your-repositorys-settings-and-features/customizing-your-repository/licensing-a-repository).

The repository includes modified code from DJI's Osmo GPS Controller Demo and Waveshare's LCD example, plus an Action 2 test packet from FPVShutter. [Third-party notices](THIRD_PARTY_NOTICES.md) identify those files, their terms, the ESP-IDF and LVGL dependencies, and the protocol research behind the camera adapters. Review the [firmware distribution checklist](THIRD_PARTY_NOTICES.md#before-distributing-firmware) before publishing binaries.

RotorREC is an independent project. Product names identify compatible hardware and protocol references.
