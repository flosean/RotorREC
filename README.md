# QuadREC

**[Open the configurator](https://flosean.github.io/QuadREC/)** · [Offline configurator](https://github.com/flosean/QuadREC/releases/download/v1.5.2/QuadREC-1.5.2-configurator.zip) · [Firmware downloads](https://github.com/flosean/QuadREC/releases/tag/v1.5.2)

**RotorREC is now QuadREC.** Update your bookmarks to [flosean.github.io/QuadREC](https://flosean.github.io/QuadREC/). If you already have a dual-slot RotorREC installation, use the update ZIP for your board. Your settings and saved pairings use the same storage as before.

Start and stop a DJI or GoPro camera from your Betaflight radio. See the camera's recording status in your goggles. **`CAM REC` means the camera confirmed recording.** If a command is still pending, QuadREC shows that separately.

An ESP32 connects to a spare flight controller (FC) UART and pairs with one camera over Bluetooth Low Energy (BLE). It writes camera status to the Betaflight on-screen display (OSD). [QuadREC 1.5.2](https://github.com/flosean/QuadREC/releases/tag/v1.5.2) defaults to DJI Action 2, a USER1 switch and two OSD lines. Both board images include all camera adapters.

| Where to start | Guide |
| --- | --- |
| New board or version 1.0 | [Wire the board](#boards-and-wiring) and [install via ESP32 USB](https://flosean.github.io/QuadREC/install.html) |
| Dual-slot firmware already installed | [Update the module](tools/web-configurator/README.md#update-the-module) or [connect and pair](#connect-and-pair) |
| Setting up a radio or goggles | [Step-by-step guide](docs/user-journey.md) · [Recording modes and OSD templates](docs/camera-settings.md) |
| Checking a specific camera | [Camera support](#camera-support) · [Hardware and software test results](docs/verification-status.md) |

## Camera support

Choose the adapter in the configurator. You can change cameras without rebuilding the firmware.

| Camera | Adapter | What has been verified |
| --- | --- | --- |
| [DJI Action 2](docs/action2.md) | `action2` | A C6 reconnected after restart and read standby status, video format, storage, time remaining and battery data. Earlier builds recorded clips. Recording and optional photo-to-video switching still need a new bench test. |
| DJI Osmo Action 4, Action 5 Pro, Action 6 and Osmo 360 | `dji-rsdk` | Earlier Action 4 tests covered connection, recording and settings. The current adapter needs a bench test on each model. |
| [DJI Osmo Nano](docs/osmo-nano.md) | `nano` | Experimental. Pairing and normal video control have passed simulations. Wake the camera manually and keep the Vision Dock nearby for first pairing. |
| [Open GoPro BLE 2.0](docs/gopro.md) | `gopro` | Simulations cover one-byte and two-byte IDs, including the Mission path. GoPro hardware testing is pending. |

## Boards and wiring

Remove the propellers for bench work. Disconnect power before wiring. Use a spare bidirectional UART with **3.3 V logic, 115200 baud, 8N1** and a common ground. Cross TX and RX as shown. Keep 5 V and battery voltage off the UART pins.

QuadREC 1.5.2 can [detect the signal direction](docs/betaflight-setup.md#automatic-uart-direction) on this same pair of pins. If both pins stay high, check the wiring before using the [manual direction setting](docs/betaflight-setup.md#manual-direction). Keep using the wiring below for new installations.

| Waveshare board | Build profile | ESP TX → FC RX | ESP RX ← FC TX | Indicator |
| --- | --- | --- | --- | --- |
| [ESP32-C3-Zero](docs/esp32-c3-zero.md), 4 MB | `c3` | GPIO0 | GPIO1 | RGB LED |
| ESP32-C6-LCD-1.47, 8 MB | `c6` | GPIO18 | GPIO19 | LCD |

The C3-Zero uses GPIO18 and GPIO19 for USB. Use GPIO0 and GPIO1 for its FC connection. See [wiring and port setup](docs/betaflight-setup.md) for details.

## First installation

**Use the ESP32 USB port for the first flash and boot logs. Use the FC USB port for setup and subsequent wired updates.** A blank ESP32 or a version 1.0 single-slot board needs a full USB installation. Version 1.1 already has the dual-slot layout.

In desktop Chrome or Edge, open the [web installer](https://flosean.github.io/QuadREC/install.html). Choose **Detect ESP32** and select the ESP32 USB Serial/JTAG port. The page checks the chip and flash capacity and downloads the matching stable firmware. Confirm the printed model before installing. Other boards can share the same chip and capacity. Keep power connected, then check startup after the flash is verified.

For a normal update, connect through the FC in the [online configurator](https://flosean.github.io/QuadREC/). Follow **Update available** when shown. No file selection is required. The installer and automatic update have been tested with simulated devices. Physical board verification is pending.

### Download firmware manually

Select the file for your board and installation type. The [release page](https://github.com/flosean/QuadREC/releases/tag/v1.5.2) includes checksums and [third-party notices](https://github.com/flosean/QuadREC/releases/download/v1.5.2/QuadREC-1.5.2-notices.zip).

| Board | New board or 1.0 | Existing dual-slot firmware |
| --- | --- | --- |
| C3-Zero | [C3 USB installer](https://github.com/flosean/QuadREC/releases/download/v1.5.2/QuadREC-1.5.2-c3-usb.zip) | [C3 update](https://github.com/flosean/QuadREC/releases/download/v1.5.2/QuadREC-1.5.2-c3-update.zip) |
| C6-LCD-1.47 | [C6 USB installer](https://github.com/flosean/QuadREC/releases/download/v1.5.2/QuadREC-1.5.2-c6-usb.zip) | [C6 update](https://github.com/flosean/QuadREC/releases/download/v1.5.2/QuadREC-1.5.2-c6-update.zip) |

Extract a USB package and follow `INSTALL.md`. Leave an update ZIP intact for the configurator. See [release packages](docs/build-and-flash.md#release-packages) for details.

### Build from source (optional)

Open an ESP-IDF v5.5.5 PowerShell terminal. Replace `COMxx` with the ESP32 port. For the C3-Zero, replace `c6` with `c3`.

```powershell
git clone --branch v1.5.2 https://github.com/flosean/QuadREC.git
cd QuadREC
.\tools\passthrough.ps1 -Board c6 -IdfArguments @('-p','COMxx','flash','monitor')
```

Check the boot log for `QuadREC 1.5.2`. Press **Ctrl+]** to close the monitor. The [build guide](docs/build-and-flash.md) includes commands for other shells.

### Set up Betaflight

Use Betaflight 2025.12 or later with MSP API 1.47 or later in the 1.x series. Connect the FC USB port and open Betaflight Configurator.

1. In **Ports**, enable MSP at 115200 on the UART wired to QuadREC.
2. In **Modes**, assign a two-position AUX switch to USER1. The current desktop [AUX detector](tools/web-configurator/README.md#find-the-recording-switch) identifies the channel and verifies the switch. If USER1 is missing, check [PinioBox assignments](docs/betaflight-setup.md#flight-controller-setup).
3. In **OSD**, place Custom Messages 1 and 2. For the extended display, also place 3 and 4 and select four lines in QuadREC. Save and close Betaflight Configurator.

## Connect and pair

Keep the FC disarmed and make sure the ESP32 has power. Some flight controllers leave peripherals unpowered on USB.

Open the [QuadREC configurator](https://flosean.github.io/QuadREC/) in desktop Chrome or Edge. For offline use, extract the [desktop ZIP](https://github.com/flosean/QuadREC/releases/download/v1.5.2/QuadREC-1.5.2-configurator.zip) and open `index.html`. Keep both HTML files together. The desktop ZIP cannot be flashed to a module.

1. Under **Device**, enter the wired UART number, click **Select port and connect** and choose the **FC** serial port.
2. Open **Settings** on the camera panel and choose **Camera model or protocol**. If you changed it, select **Save camera and restart** and wait for verification.
3. Allow a saved camera to reconnect automatically. For a replacement, put the new camera in pairing mode. In **Find cameras**, check its Bluetooth address, select it and click **Pair selected camera**. Follow any prompt on the camera. See [specific camera pairing](docs/passthrough.md#choose-a-specific-camera). Published v1.3.0 uses **Pair camera** instead. Keep other cameras out of pairing mode on that version. **Its GoPro search clears the saved GoPro pairing.**
4. On **Device**, select **Disconnect**. **Fully power-cycle the FC** to exit serial passthrough and restore radio control and the OSD. Disconnect every supply keeping the FC powered, including USB.

## Check your first recording

Select video mode on the camera. In the default USER1 mode, leave the switch inactive for at least 200 ms after startup or signal recovery. Wait for `CAM STANDBY`, switch on and look for `CAM REC`. Switch off, wait for the camera to finish saving and play back the clip before flying.

This four-line example shows an Action 2 in video standby.

```text
CAM STANDBY
B94% R20:22
4K60 4:3
MEM 18445MB
```

Here the battery is at 94%, the camera estimates 20 minutes 22 seconds of recording time left, and the active storage has 18,445 MB free. A leading `~` marks estimated elapsed time. Unavailable values appear as `--`.

**If the module loses power or the UART disconnects, the FC can keep displaying old text.** Check the camera directly if the OSD stops updating.

## BOOT button and maintenance

After normal startup, hold BOOT and release it to perform an action.

| Hold time | Action |
| --- | --- |
| 60 ms to under 1.2 s | Request a start or stop when the camera is ready |
| 1.2 s to under 8 s | Request pairing or resume a paused link |
| 8 s or more | Enter Wi-Fi maintenance when permitted |

Save the hotspot credentials before entering [Wi-Fi maintenance](tools/web-configurator/README.md#use-wi-fi-on-a-phone). This mode suspends BLE and FC communication, including ARM monitoring. Hold BOOT for at least 1.2 seconds and release to exit.

The [Python manager](docs/passthrough.md#open-the-python-manager) offers a wired GUI and CLI. The [OSD placement tool](tools/web-configurator/README.md#position-the-betaflight-osd) in v1.5.2 supports Betaflight MSP APIs 1.47, 1.48 and 1.49, including Betaflight 2026.12.2. The original v1.3.0 offline ZIP supports 1.47 and 1.48.

## Development

See the [architecture guide](docs/architecture.md), [documentation index](docs/README.md) and [changelog](CHANGELOG.md). To run the [host tests](docs/build-and-flash.md#host-tests) on Windows, install Visual Studio C++ Build Tools, the Windows SDK, Python 3.10+ with Tk and Node.js. Run these commands from the repository root.

```powershell
python -m pip install pyserial==3.5
.\tools\test-all.ps1
python tests/test_manager_gui.py
node --test tests/test_web_configurator.mjs tests/test_bf_setup.mjs
```

## Licenses and credits

QuadREC's original firmware, tools, tests and documentation use the [MIT License](LICENSE). Include the copyright and permission notices in all copies or substantial portions of the software.

[Third-party notices](THIRD_PARTY_NOTICES.md) cover the modified DJI Osmo GPS Controller Demo and Waveshare LCD example, an Action 2 test packet from FPVShutter, dependencies and protocol references. Review the [firmware distribution checklist](THIRD_PARTY_NOTICES.md#before-distributing-firmware) before sharing binaries.

QuadREC is an independent project. Product names identify hardware and protocols.
