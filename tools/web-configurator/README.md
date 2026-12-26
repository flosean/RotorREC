# QuadREC Configurator

Pair a camera, set up recording controls and update QuadREC from a browser. The configurator runs in your browser. The online version fetches stable firmware from GitHub Pages. The offline package needs no internet connection.

Start on **Device**. Once connected, choose your camera in **Settings**. Use **Recording** for the trigger, **OSD** to preview and edit the line count and text, and **Tools** for Wi-Fi, updates, diagnostics and resets. Switching pages keeps your drafts. Save changes on each page before disconnecting.

| Connection | What you can do |
| --- | --- |
| [Flight controller USB](#connect-over-usb) in desktop Chrome or Edge | Read module status, pair a camera, change settings, save the hotspot password and update firmware |
| [Module Wi-Fi](#use-wi-fi-on-a-phone) on a phone or computer | Edit settings and OSD templates, update firmware or reset the module while Bluetooth and flight controller communication are suspended |
| [Betaflight AUX and OSD setup](#find-the-recording-switch) over USB | Identify the radio switch, check USER activation and [position Custom Messages 1–4](#position-the-betaflight-osd) |

For a blank ESP32, version 1.0 or recovery, use the [online installer via ESP32 USB](https://flosean.github.io/QuadREC/install.html) or the [manual USB procedure](../../docs/build-and-flash.md). The installer checks chip and capacity. You must confirm the exact Waveshare model. Normal FC updates write only the QuadREC application. Neither tool flashes Betaflight.

## Connect over USB

Remove the propellers, keep the flight controller (FC) disarmed and wait for the camera to finish saving. In Betaflight Configurator, enable MSP at 115200 on the UART wired to QuadREC. Close Betaflight Configurator and any serial monitor. Check that QuadREC has power. Some FCs leave peripherals unpowered when connected by USB.

Open the [online configurator](https://flosean.github.io/QuadREC/) in Chrome or Edge. For offline use, extract the [desktop ZIP](https://github.com/flosean/QuadREC/releases/download/v1.5.2/QuadREC-1.5.2-configurator.zip) and open its **index.html** in Chrome or Edge. Keep **bf-setup.html** beside it. You can build the ZIP and the two standalone pages with `python tools/build_configurator.py` from this checkout. The output is in `build-configurator/`. Never use this ZIP as a firmware update.

For the unbundled source files, start a local server with Python 3 from the repository root.

```sh
python -m http.server 8000 --bind 127.0.0.1 --directory tools/web-configurator
```

1. Use the online configurator, the offline package or [the local server](http://127.0.0.1:8000/) in desktop Chrome or Edge. The source page in `tools/web-configurator/` needs the server to load its modules.
2. Enter the wired UART number in **QuadREC UART**, such as `2` for UART2. Leave it blank only when exactly one eligible hardware UART has MSP enabled.
3. Click **Select port and connect** and choose the **flight controller USB port**. The configurator identifies Betaflight, reads its UART assignments, starts serial passthrough and reads the module.
4. In **Device → Settings → Camera model or protocol**, choose the adapter. If it changed, click **Save camera and restart** and wait for verification. Allow a saved camera to reconnect first. To replace it on supported firmware, put the replacement in pairing mode and click **Find cameras** over USB. Select the matching Bluetooth address, click **Pair selected camera** and check the camera screen for approval. The list expires one minute after scanning starts. The configurator waits up to 140 seconds after selection. See [what happens on cancellation or failure](../../docs/passthrough.md#choose-a-specific-camera).

   Published v1.3.0 shows **Pair camera** and waits up to 120 seconds. Put only the intended camera in pairing mode. **On that firmware a fresh GoPro search clears the saved address and Bluetooth bond.**
5. When finished, click **Disconnect** and **fully power-cycle the FC**. Remove USB and any other supply keeping it powered. Restarting only the ESP32 leaves the FC in passthrough, with normal MSP, OSD updates and radio recording controls unavailable.

### Reconnect after an interruption

Use **Already in passthrough mode** only if the same FC has stayed powered and is still forwarding the same UART. Clear it after changing controllers or cycling power. If a command timed out, wait at least 30 seconds for the abandoned session to expire. Reconnect and read the status before repeating the operation.

The camera, recording settings and OSD layout have separate save buttons. **Refresh status** and saving another section preserve your drafts. Reconnecting, resetting or updating firmware reloads all fields. To reconnect without cycling power, expand **Wiring and reconnection help** (**First installation or reconnecting?** offline) and select passthrough again. **Tools → Activity and diagnostics** exports a local report without the Wi-Fi password.

If pairing reports a storage error, keep the camera idle, check storage and try pairing again. The previous camera may reconnect after reboot. Confirm the correct camera reconnects before flying. If Link Pause is on, open **Recording → Camera link**, clear Link Pause and save. In Wi-Fi mode, exit Wi-Fi after saving before you pair.

## Set recording controls and OSD text

Select a **Recording mode** and the matching USER assignment in Betaflight if required. Automatic controls appear in ARM and Combi. Select automatic stop to adjust the delay. Save a changed camera first to see its specific controls. Choose **Save settings and restart** and wait for verification.

| Mode | What the control does |
| --- | --- |
| USER switch | High starts recording and low stops it. Start with the switch low. |
| ARM | Start on arm and stop on disarm, with independent start and stop options. |
| Button | Toggle recording on each low-to-high edge of a momentary USER button. |
| Combi | Combine ARM behavior with the momentary USER button. |
| Off | Suspend FC recording automation and HiLight. Monitoring and manual controls remain available. |

ARM and Combi allow a 0–30 second stop delay. Rearming cancels the countdown. A manual stop takes effect immediately. For Button and Combi, release the button between presses. See [camera settings](../../docs/camera-settings.md) for defaults, warnings, Link Pause and [downgrade precautions](../../docs/camera-settings.md#before-downgrading).

### Check why the camera did not record

On supporting firmware, connect over USB before cycling power. **Device** shows the last control observation before setup separately from the current camera status. If the switch was high at startup, return the selected USER input to low for at least 200 ms before switching it on. Check the FC mode assignment if the input was unavailable.

Open **Tools → Control history** for the last stop request and outcome, blocked start, confirmed recording and automatic retry. Times refer to the last refresh. A stop request can remain unconfirmed. Check the camera before removing power. Export diagnostics before restarting or entering Wi-Fi setup, which clears the flight history.

To let your phone control the camera, enable **Recording → Camera link → Link Pause** and save. After restart, connect your phone to the camera. Disconnect the phone, disable Link Pause and save again to resume module control. The pairing is kept.

### Camera-specific controls

- **DJI R SDK** has experimental startup wake on supporting firmware. It defaults to off. Pair the awake camera first. On **Device**, check the saved address and choose **Enable auto wake**. The setting takes effect on the next normal startup and clears when you replace the camera. QuadREC tries for up to 30 seconds. DJI requires a recent successful connection and no more than 30 minutes of sleep. If the camera stays asleep, wake it manually. Check recording on the camera before flying. Action 2 and Nano still require manual wake.
- **[DJI Action 2](../../docs/action2.md)** requires video mode to record. Automatic switching to video is off by default. If enabled, QuadREC acts only on a start request when the camera reports idle photo mode. It waits for video standby before requesting recording. A `~` timer starts after a confirmed transition into recording. If the camera was already recording when it connected, the start time is unknown. The estimate clears after 5 seconds without valid status.
- **[DJI Osmo Nano](../../docs/osmo-nano.md)** is experimental. Save the Nano selection and verify it after restart. A disabled option means the module needs newer firmware. Wake the camera manually. First pairing may require the Vision Dock and a four-digit code. Storage refers to the camera's internal memory.
- **[GoPro](../../docs/gopro.md#hilight)** can use a separate momentary USER button for HiLight tags. You can disable automatic wake. That option applies to GoPro only. Cameras that lack optional telemetry queries still provide basic status where supported.

Camera options identify implemented protocols. Check [hardware test coverage](../../docs/verification-status.md) for your model. Missing telemetry cannot establish that storage is empty, a card is missing or the camera temperature is normal.

### Edit the lines

Use **Preview example** to compare recording, standby, starting, the stop countdown, saving, low battery, overheating, a disconnected camera and a failed stop. **Still recording after restart** previews [the new reminder](../../docs/camera-settings.md#changing-batteries) for an unconfirmed stop. These examples use simulated values. Choosing a scene sends no commands. Warnings, starting and countdowns take priority on line 1. A custom line without `{state}` can hide normal changes such as a disconnected camera.

Each line displays up to 16 characters. The preview shows any text cut off in that example. Actual readings vary in length. Choose **Replace line** for a preset or **Insert at cursor** to add a field. Unsupported fields are disabled in the menu. If you switch camera types, existing templates remain editable and unavailable fields show placeholders. Leave a template blank to use its built-in line.

Switching to two lines keeps the drafts for lines 3 and 4. **Load defaults** clears all four draft lines. Use **Save layout and restart** to apply the line count and templates together. The configurator verifies both after one restart and keeps unsaved recording changes separate. If the save is interrupted, reconnect and check both values. On older firmware without the layout editor, set the line count in **Recording**. Position the corresponding messages in Betaflight.

| Information | Template fields |
| --- | --- |
| Status, power and time | `{state}`, `{battery}`, `{elapsed}`, `{remaining}` |
| Video, free space and camera options | `{format}`, `{space}`, `{mode}`, `{preset}`, `{tags}`, `{eis}` |
| Additional Action 2 fields on supported firmware | `{voltage}`, `{bat_temp}`, `{current}`, `{total}` |

The Action 2 temperature reading comes from the battery sensor. It cannot tell you whether the camera body is overheating. Battery current is experimental. Free space and total capacity refer to the active storage medium, which can be internal storage or a card.

## Module UART direction

On 1.5.2, leave **Device → Module → Wiring guide** on **Auto** unless both lines stay high and detection fails. Save your Wi-Fi details first. Check the [board pin table](../../docs/betaflight-setup.md#automatic-uart-direction) before choosing **Standard** or **Reversed**. Select **Save direction**, check the next startup setting, exit setup and power-cycle. If passthrough stops working, enter Wi-Fi with BOOT and restore Auto. This selection only affects the two module signal pins.

For DJI R SDK, read **Tools → Control history** over USB to see startup broadcast count, wake result and status recovery separately. Entering Wi-Fi starts a new boot with the camera link off.

## Use Wi-Fi on a phone

1. While connected over USB, select **Show Wi-Fi details** and save the network name and random password. In Wi-Fi mode, the C6 also shows these on its LCD and the C3 prints them to the ESP USB console.
2. With the FC disarmed and recording stopped, click **Restart in Wi-Fi mode**. Alternatively, after normal startup, hold BOOT for **at least 8 seconds** and release. Holding BOOT during power-up can enter the ESP downloader. A hold of 1.2 to under 8 seconds during normal operation requests pairing or resumes a paused link.
3. Join the network shown by the module. Its name starts with `QuadREC-` on 1.5.1 and later, and `RotorREC-` on earlier versions. The suffix and password stay the same after a normal update. Stay connected if your phone reports no internet access. Only one client can connect at a time. Open [the module page](http://192.168.4.1/) and select **Connect over Wi-Fi**.
4. Save settings, edit the layout or install an update. The module returns to Wi-Fi after a settings or update restart so the page can verify the result. Exit Wi-Fi before pairing a camera.
5. Select **Exit Wi-Fi** or hold BOOT for at least 1.2 seconds and release. If you entered through FC passthrough, fully power-cycle the FC as well.

**Keep the arm switch off throughout maintenance.** Wi-Fi mode suspends Bluetooth and FC communication, including ARM monitoring. It cannot prevent the FC from arming. Closing the page leaves the hotspot running. The module returns to normal operation after 10 idle minutes with no work in progress, after a normal power cycle or if hotspot startup fails. Button exit is blocked during updates.

## Update the module

On the [hosted page](https://flosean.github.io/QuadREC/), connect through the flight controller. The configurator reads the module identity and checks the latest stable firmware. Select **Update available** or open **Tools → Update QuadREC firmware**. Check the model and versions, save any unsaved edits, then choose **Update to v…** and confirm. Wait for the module to restart and the page to verify the new version and build fingerprint. Power-cycle the FC when done.

If the hosted page still shows an earlier version after a release, check [the latest GitHub release](https://github.com/flosean/QuadREC/releases/latest). For an existing dual-slot installation, download the matching board's **update ZIP**, verify it against `SHA256SUMS.txt` and use the local update steps below. For a blank board or a migration from 1.0, follow the [USB installation guide](../../docs/build-and-flash.md#release-packages).

The offline configurator and module hotspot also accept a local update ZIP. You can [build one for your board](../../docs/passthrough.md#update-packages) with `rotorrec_manager.py pack`. Use a trusted package. The integrity checks cannot identify its publisher.

1. Choose a local ZIP. The configurator checks the archive, CRC, SHA-256 and application descriptor, then compares the board, layout and size with the connected module.
2. Click **Start update** (**Install local update** online). Keep the tab in the foreground, disable sleep and maintain power. Leave the page open until verification finishes. The module writes the inactive application slot.
3. Wait for the new firmware to boot. The configurator checks both the version and the ELF fingerprint. A full progress bar alone confirms only the transfer.

**Cancel update** waits for the current packet acknowledgement. Cancellation is available until the commit and boot verification stage. If all final `END` replies are lost, the client waits for automatic restart and checks the running image in a new session. It does not send `ABORT` to the previous session. If the result is unknown, reconnect and check the installed version and fingerprint before retrying.

Compressed ZIP entries require `DecompressionStream('deflate-raw')`. Browsers without it can still edit settings and use an uncompressed ZIP. The module's local HTTP page includes a SHA-256 fallback for browsers without Web Crypto there.

## Reset the module

Select a scope, check the confirmation box and choose **Reset and restart**.

- **Clear all camera pairings** removes every saved camera profile and BLE bond, retains settings and enables Link Pause.
- **Factory reset** also clears settings, OSD templates, pending stop requests and Wi-Fi credentials.

Over USB, the page checks for `reset_pending=0` and storage errors after restart. A factory reset over Wi-Fi removes the hotspot password and drops the connection. The page can confirm only that the request was saved. Reconnect through FC USB to verify completion.

## Find the recording switch

Use the current desktop configurator in Chrome or Edge. This feature works over the flight controller USB port even if the board lacks Custom Message support. It requires no QuadREC firmware update. The original v1.3.0 ZIP predates this feature.

1. Remove the propellers and keep the arm switch off. Close any serial session and power-cycle the FC to exit passthrough. Turn on the radio and make sure the receiver has power and a valid link. A mapped switch can still operate connected equipment.
2. Open **Betaflight AUX and OSD setup**. With the recording switch off, choose **Connect and detect AUX** and select the FC USB port. If already connected, choose **Detect AUX channel**.
3. Wait for the prompt, move only the intended switch to the recording position and hold it until asked to return to OFF. Use just two positions of a three-position switch. The detector samples for up to 20 seconds. It expects three steady readings per position and at least 250 µs of travel.
4. **Verified** means a single USER range matches and the FC reported inactive, active and inactive again. Select that USER in QuadREC. **Suggested** gives a candidate USER and range. Check PINIO and HiLight usage, disconnect here, assign the range in Betaflight Modes, save and repeat detection. **Review required** means you should inspect the existing assignments or try another switch.

The detector reads AUX1–14, mode ranges, linked modes and live mode flags. It ignores the four sticks and stops on multiple moving channels, RX loss, failsafe or arming. It cannot check transmitter mixes, PINIO wiring or QuadREC HiLight settings directly. It sends no control, assignment or save commands. Use **Cancel detection** to stop early.

## Position the Betaflight OSD

Disconnect the module management session and power-cycle the FC to leave passthrough. Open **Betaflight AUX and OSD setup** on the desktop page. This [separate tool](bf-setup.html) supports Betaflight MSP APIs 1.47, 1.48 and 1.49. For Betaflight 2026.12.2 (API 1.49), use the 1.4.0 or later configurator. The original v1.3.0 ZIP only accepts 1.47 and 1.48. This desktop change requires no module firmware update.

1. Choose **Connect and read flight controller** and select the FC USB port. Review the active profile, canvas and USER ranges. Configure ports and switch assignments in Betaflight Configurator.
2. Choose **Place two lines at the top left** for the default layout. This preserves the current entries for lines 3 and 4. For extended output choose **Place four lines at the top left**. You can also enter positions manually. Coordinates start at zero. Each line needs 16 columns and enabled lines cannot overlap one another.
3. Choose **Preview changes**. Confirm the bench conditions and proposed layout, then select **Apply, save and verify**. The tool checks ARM and FAILSAFE before each write and EEPROM save. It reads back positions before and after saving.
4. Power-cycle the FC and check your goggles. Other OSD elements may overlap the messages. If the connection broke during a write, read the configuration again before assuming anything was saved.

The tool lists only changed rows and skips writes and EEPROM save if everything already matches. Positions are shared across profiles. Visibility changes apply to the active profile only. The tool preserves the other profiles' visibility bits and unrelated OSD elements.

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
| Betaflight OSD [1.47](http://127.0.0.1:8001/tests/bf-setup-ui.html?minor=47), [1.48](http://127.0.0.1:8001/tests/bf-setup-ui.html?minor=48), [1.49](http://127.0.0.1:8001/tests/bf-setup-ui.html?minor=49) | Failed port opens, ARM protection, explicit writes, readback and reconnection |

These pages exercise the real interface with simulated devices and request no serial permissions. Physical USB, UART, radio, camera, power interruption and rollback checks remain separate. See the [verification log](../../docs/verification-status.md).

Implementation references include [Chrome Web Serial](https://developer.chrome.com/docs/capabilities/serial) and the [Betaflight serial CLI](https://github.com/betaflight/betaflight/blob/master/src/main/cli/cli.c).
