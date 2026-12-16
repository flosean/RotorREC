# RotorREC Configurator

Pair a camera, set up recording controls and update RotorREC from a browser. The configurator runs locally. It needs no account, npm install or cloud service.

| Connection | What you can do |
| --- | --- |
| [Flight controller USB](#connect-over-usb) in desktop Chrome or Edge | Read module status, pair a camera, change settings, save the hotspot password and install an update ZIP |
| [Module Wi-Fi](#use-wi-fi-on-a-phone) on a phone or computer | Edit settings and OSD templates, update firmware or reset the module while Bluetooth and flight controller communication are suspended |
| [Betaflight OSD setup](#position-the-betaflight-osd) over USB | Read flight controller settings and position Custom Messages 1–4 |

A blank ESP32, a version 1.0 single-slot installation or a damaged bootloader or partition table needs a [full installation via ESP32 USB](../../docs/build-and-flash.md). The configurator updates the RotorREC application only. It cannot flash Betaflight or start the ESP ROM downloader.

## Connect over USB

Remove the propellers, keep the flight controller (FC) disarmed and wait for the camera to finish saving. In Betaflight Configurator, enable MSP at 115200 on the UART wired to RotorREC. Close Betaflight Configurator and any serial monitor. Check that RotorREC has power. Some FCs leave peripherals unpowered when connected by USB.

From the repository root, start a local server with Python 3.

```sh
python -m http.server 8000 --bind 127.0.0.1 --directory tools/web-configurator
```

1. Open [the configurator](http://127.0.0.1:8000/) in desktop Chrome or Edge. Web Serial requires localhost or HTTPS. Opening `index.html` as a local file will not work.
2. Enter the wired UART number in **RotorREC UART**, such as `2` for UART2. Leave it blank only when exactly one eligible hardware UART has MSP enabled.
3. Click **Select port and connect** and choose the **flight controller USB port**. The configurator identifies Betaflight, reads its UART assignments, starts serial passthrough and reads the module.
4. Under **Camera model or protocol**, choose the adapter. If it changed, click **Save camera and restart** and wait for verification. Allow a saved camera to reconnect first. **Re-pairing a GoPro clears its saved address and Bluetooth bond.** For a fresh search, put only the intended camera in pairing mode, click **Pair camera** and check the camera screen for approval. The configurator waits up to 120 seconds.
5. When finished, click **Disconnect** and **fully power-cycle the FC**. Remove USB and any other supply keeping it powered. Restarting only the ESP32 leaves the FC in passthrough, with normal MSP, OSD updates and radio recording controls unavailable.

### Reconnect after an interruption

Use **Already in passthrough mode** only if the same FC has stayed powered and is still forwarding the same UART. Clear it after changing controllers or cycling power. If a command timed out, wait at least 30 seconds for the abandoned session to expire. Reconnect and read the status before repeating the operation.

The camera, settings and layout have separate save buttons. Saving one section preserves drafts in the others. **Refresh** replaces all drafts with values read from the module. **Export diagnostics (JSON)** saves a local report without the Wi-Fi password.

## Set recording controls and OSD text

Select a **Recording mode** and the matching USER assignment in Betaflight. Choose **Save settings and restart** and wait for verification.

| Mode | What the control does |
| --- | --- |
| USER switch | High starts recording and low stops it. Start with the switch low. |
| ARM | Start on arm and stop on disarm, with independent start and stop options. |
| Button | Toggle recording on each low-to-high edge of a momentary USER button. |
| Combi | Combine ARM behavior with the momentary USER button. |
| Off | Suspend FC recording automation and HiLight. Monitoring and manual controls remain available. |

ARM and Combi allow a 0–30 second stop delay. Rearming cancels the countdown. A manual stop takes effect immediately. For Button and Combi, release the button between presses. See [camera settings](../../docs/camera-settings.md) for defaults, warnings, Link Pause and [downgrade precautions](../../docs/camera-settings.md#before-downgrading).

### Camera-specific controls

- **[DJI Action 2](../../docs/action2.md)** requires video mode to record. Automatic switching to video is off by default. If enabled, RotorREC acts only on a start request when the camera reports idle photo mode. It waits for video standby before requesting recording. A `~` timer starts after a confirmed transition into recording. If the camera was already recording when it connected, the start time is unknown. The estimate clears after 5 seconds without valid status.
- **[DJI Osmo Nano](../../docs/osmo-nano.md)** is experimental. Save the Nano selection and verify it after restart. A disabled option means the module needs newer firmware. Wake the camera manually. First pairing may require the Vision Dock and a four-digit code. Storage refers to the camera's internal memory.
- **[GoPro](../../docs/gopro.md#hilight)** can use a separate momentary USER button for HiLight tags. You can disable automatic wake. That option applies to GoPro only. Cameras that lack optional telemetry queries still provide basic status where supported.

Camera options identify implemented protocols. Check [hardware test coverage](../../docs/verification-status.md) for your model. Missing telemetry cannot establish that storage is empty, a card is missing or the camera temperature is normal.

### Edit the lines

Each line displays up to 16 characters. Leave a template blank to use its built-in line. Warnings and countdowns take priority on line 1. **Load defaults** changes the draft. Use **Save layout and restart** to apply it. For four lines, enable four-line output in settings and position all four messages in Betaflight.

| Information | Template fields |
| --- | --- |
| Status, power and time | `{state}`, `{battery}`, `{elapsed}`, `{remaining}` |
| Video, free space and camera options | `{format}`, `{space}`, `{mode}`, `{preset}`, `{tags}`, `{eis}` |
| Additional Action 2 fields on supported firmware | `{voltage}`, `{bat_temp}`, `{current}`, `{total}` |

The Action 2 temperature reading comes from the battery sensor. It cannot tell you whether the camera body is overheating. Battery current is experimental. Free space and total capacity refer to the active storage medium, which can be internal storage or a card.

## Use Wi-Fi on a phone

1. While connected over USB, select **Show Wi-Fi details** and save the network name and random password. In Wi-Fi mode, the C6 also shows these on its LCD and the C3 prints them to the ESP USB console.
2. With the FC disarmed and recording stopped, click **Restart in Wi-Fi mode**. Alternatively, after normal startup, hold BOOT for **at least 8 seconds** and release. Holding BOOT during power-up can enter the ESP downloader. A hold of 1.2 to under 8 seconds during normal operation requests pairing or resumes a paused link.
3. Join `RotorREC-XXXXXX`. Stay connected if your phone reports no internet access. Only one client can connect at a time. Open [the module page](http://192.168.4.1/) and select **Connect over Wi-Fi**.
4. Save settings, edit the layout or install an update. The module returns to Wi-Fi after a settings or update restart so the page can verify the result. Exit Wi-Fi before pairing a camera.
5. Select **Exit Wi-Fi** or hold BOOT for at least 1.2 seconds and release. If you entered through FC passthrough, fully power-cycle the FC as well.

**Keep the arm switch off throughout maintenance.** Wi-Fi mode suspends Bluetooth and FC communication, including ARM monitoring. It cannot prevent the FC from arming. Closing the page leaves the hotspot running. The module returns to normal operation after 10 idle minutes with no work in progress, after a normal power cycle or if hotspot startup fails. Button exit is blocked during updates.

## Update the module

Build a [board-specific update ZIP](../../docs/passthrough.md#update-packages) with `rotorrec_manager.py pack`. Use a trusted package. The integrity checks cannot identify its publisher.

1. Choose a local ZIP. The configurator checks the archive, CRC, SHA-256 and application descriptor, then compares the board, layout and size with the connected module.
2. Click **Start update**. Keep the tab in the foreground, disable sleep and maintain power. Leave the page open until verification finishes. The module writes the inactive application slot.
3. Wait for the new firmware to boot. The configurator checks both the version and the ELF fingerprint. A full progress bar alone confirms only the transfer.

**Cancel update** waits for the current packet acknowledgement. Cancellation is available until the commit and boot verification stage. If all final `END` replies are lost, the client waits for automatic restart and checks the running image in a new session. It does not send `ABORT` to the previous session. If the result is unknown, reconnect and check the installed version and fingerprint before retrying.

Compressed ZIP entries require `DecompressionStream('deflate-raw')`. Browsers without it can still edit settings and use an uncompressed ZIP. The module's local HTTP page includes a SHA-256 fallback for browsers without Web Crypto there.

## Reset the module

Select a scope, check the confirmation box and choose **Reset and restart**.

- **Clear all camera pairings** removes every saved camera profile and BLE bond, retains settings and enables Link Pause.
- **Factory reset** also clears settings, OSD templates, pending stop requests and Wi-Fi credentials.

Over USB, the page checks for `reset_pending=0` and storage errors after restart. A factory reset over Wi-Fi removes the hotspot password and drops the connection. The page can confirm only that the request was saved. Reconnect through FC USB to verify completion.

## Position the Betaflight OSD

Disconnect the module management session and power-cycle the FC to leave passthrough. Open **Check Betaflight and position the OSD** on the desktop page. This [separate tool](bf-setup.html) supports Betaflight MSP APIs 1.47 and 1.48.

1. Choose **Connect and read flight controller** and select the FC USB port. Review the active profile, canvas and USER ranges. Configure ports and switch assignments in Betaflight Configurator.
2. Enter positions or choose **Place four lines at the top left**. Coordinates start at zero. Each line needs 16 columns and enabled lines cannot overlap one another.
3. Choose **Preview changes**. Confirm the bench conditions and proposed layout, then select **Apply, save and verify**. The tool checks ARM and FAILSAFE before each write and EEPROM save. It reads back positions before and after saving.
4. Power-cycle the FC and check your goggles. Other OSD elements may overlap the messages. If the connection broke during a write, read the configuration again before assuming anything was saved.

Positions are shared across profiles. Visibility changes apply to the active profile only. The tool preserves the other profiles' visibility bits and unrelated OSD elements.

## Run the software tests

From the repository root, run the Node tests and start the browser test server.

```sh
node --test tests/test_web_configurator.mjs tests/test_bf_setup.mjs
python -m http.server 8001 --bind 127.0.0.1
```

The Node tests cover Python wire compatibility, CRC and fragmented packets, settings, UART selection, ZIP and image checks, retries, cancellation, wrong-board rejection, lost replies, boot fingerprints and serial stream cleanup.

| Browser test | Coverage |
| --- | --- |
| [Web Serial](http://127.0.0.1:8001/tests/web-configurator-ui.html) | Connection, settings, pairing, firmware updates, cancellation and USB loss |
| [Wi-Fi at 390 px](http://127.0.0.1:8001/tests/web-configurator-ui.html?transport=wifi) | HTTP management, mobile layout and reset verification limits |
| [Betaflight OSD](http://127.0.0.1:8001/tests/bf-setup-ui.html) | Failed port opens, ARM protection, explicit writes, readback and reconnection |

These pages exercise the real interface with simulated devices and request no serial permissions. Physical USB, UART, radio, camera, power interruption and rollback checks remain separate. See the [verification log](../../docs/verification-status.md).

Implementation references include [Chrome Web Serial](https://developer.chrome.com/docs/capabilities/serial) and the [Betaflight serial CLI](https://github.com/betaflight/betaflight/blob/master/src/main/cli/cli.c).
