# Set up and use RotorREC

This guide covers installation, recording, maintenance and recovery for RotorREC v1.5.0. Start on the bench with the **propellers removed**. Keep the camera in view so you can check its recording indicator and play back a test clip. The [verification log](verification-status.md) separates hardware observations from software tests.

## 1. Check your equipment and wiring

Turn off power before wiring. Use a spare, bidirectional, non-inverted UART on the flight controller (FC). Connect TX to RX in both directions and join the grounds. Leave receiver, GPS and video transmitter (VTX) ports dedicated to those devices.

| Board | Flash | ESP32 TX to FC RX | ESP32 RX from FC TX |
| --- | --- | --- | --- |
| Waveshare ESP32-C3-Zero | 4 MB | GP0 | GP1 |
| Waveshare ESP32-C6-LCD-1.47 | 8 MB | GPIO18 | GPIO19 |

Use 3.3 V UART logic at 115200 baud, 8N1. On the C3, GPIO18 and GPIO19 carry USB. Follow the wiring and firmware choice for your board.

Power the ESP32 from its own USB port for initial tests. If you later use FC power, check the board's regulated supply requirements. Some FCs leave peripherals unpowered on USB alone. Never connect battery voltage or 5 V to a UART pin. Check the power circuit before connecting two supplies at once.

| USB connection | Tasks | Tool |
| --- | --- | --- |
| ESP32 | First installation, partition migration, recovery and logs | ESP-IDF `flash` and `monitor` |
| FC | Ports, Modes and OSD placement | Betaflight Configurator |
| FC | Camera selection, pairing, settings and later firmware updates | RotorREC manager or web configurator, with Betaflight Configurator closed |

The Python option `--direct` means the FC is already forwarding the module's UART. The ESP32 USB port is a console. Normal recording needs no computer.

## 2. Install the ESP32 firmware

Choose your board's [v1.5.0 release package](build-and-flash.md#release-packages). For a blank board or an upgrade from 1.0, extract the USB ZIP and follow its `INSTALL.md`. If the module already uses the dual-slot layout from 1.1 or later, use the intact update ZIP through the [manager](passthrough.md#update-packages).

To build and flash from source instead, open an initialized ESP-IDF v5.5.5 PowerShell terminal in the project root. Replace `COMxx` with the ESP32 port. For the LCD board, use `-Board c6` in both commands.

```powershell
.\tools\passthrough.ps1 -Board c3
.\tools\passthrough.ps1 -Board c3 -IdfArguments @('-p','COMxx','flash','monitor')
```

A blank board or an upgrade from 1.0 requires a full `flash`. It writes the bootloader, partition table, OTA metadata and application. An app `.bin` or update ZIP alone cannot migrate a single-slot installation. A normal flash preserves nonvolatile storage (NVS), including saved pairings. Avoid `erase-flash` during routine updates.

Check that verification succeeds, the log shows `RotorREC 1.5.0` and the expected UART pins, and the board starts without a reboot loop. Look for the C3 status LED or C6 display. A failed camera scan is expected when no camera is available.

If automatic download mode fails, hold BOOT, press and release RESET, then release BOOT. Check the port again in case it changed. Use Ctrl+] to leave the monitor. See [building and flashing](build-and-flash.md).

## 3. Configure Betaflight

Use Betaflight 2025.12 or later. RotorREC checks for `BTFL` and MSP API major 1 with minor 47 or higher. Record the FC model and firmware version, then back up your settings in Betaflight Configurator.

1. In **Ports**, enable standard MSP at 115200 on the UART wired to RotorREC. Save and reboot.
2. In **Modes**, assign your AUX switch range to **USER1**. Move the switch and verify the active range. If you choose USER2–USER4, select the same USER in RotorREC.
3. In the active **OSD** profile, position Custom Messages 1 and 2. Add 3 and 4 for [four-line output](camera-settings.md#four-line-osd). Keep the existing VTX and goggles OSD path. RotorREC sends text to the FC and does not act as a DisplayPort device.
4. Close Betaflight Configurator. Hold the switch inactive for at least 200 ms. Check the ESP32 log for the API and USER selection, then check camera status and battery in the goggles once paired.

### If USER is missing

Run `get pinio_box` and `resource` in the Betaflight CLI. Check that the FC firmware includes PinioBox. The permanent IDs for USER1–USER4 are 40–43. Preserve existing assignments, especially VTX power control. RotorREC only reads the mode and needs no physical GPIO assigned to USER.

**Use this example only if the current value is `255,255,255,255` and the first PINIO resource is unused.**

```text
set pinio_box = 40,255,255,255
save
```

Otherwise, change only a confirmed free entry. If all four are occupied, resolve the conflict first. See [Betaflight PinioBox](https://betaflight.com/docs/wiki/guides/current/Pinio-and-PinioBox) and [UART and OSD setup](betaflight-setup.md).

RotorREC reads each required [MSP BOXIDS page](https://github.com/betaflight/betaflight/blob/master/src/main/msp/msp.c) in [groups of 32](https://github.com/betaflight/betaflight/blob/master/src/main/msp/msp_box.c). A failed page prevents use of an incomplete mode map. Available modes depend on the FC build.

## 4. Select and pair a camera

Charge the camera, check storage and record a playable clip with its own button first. Wake the target camera, disconnect competing apps and remotes, and keep other cameras out of pairing mode. RotorREC uses one selected protocol at a time. A new installation defaults to Action 2. An update preserves the previous selection.

Use the [desktop web configurator](https://flosean.github.io/RotorREC/) in Chrome or Edge, or launch the Python GUI with Python 3.10 or later and tkinter.

```powershell
python -m pip install pyserial==3.5
python tools/rotorrec_manager.py gui
```

1. Close other serial tools. Select the **FC USB port** and enter its UART number, such as `2` for UART2. Leave this blank only when exactly one eligible hardware UART has MSP enabled at 115200.
2. In the Python GUI, choose **Read status**. In the browser, choose **Select port and connect**. Check the current camera and settings.
3. To change protocols in the browser, open **Device → Settings**, choose the camera and select **Save camera and restart**. In Python, choose the camera and select **Save camera & restart**. Wait for reconnection and verify the selection.
4. Allow the startup scan to finish. For a replacement, use **Find cameras** in the browser or **Scan nearby** in Python and [select the exact camera](passthrough.md#choose-a-specific-camera). On published v1.3.0, **Pair camera** starts an automatic search and clears the current GoPro target and bond if GoPro is selected.
5. Follow the camera-specific steps below. After **Connected**, check that recording status is known and the battery reading makes sense. Pairing alone cannot establish that recording works.
6. Disconnect the manager. **Power-cycle the FC**, including unplugging USB and any battery still supplying power. Restarting only the ESP32 leaves the [FC in passthrough](https://github.com/betaflight/betaflight/blob/master/src/main/cli/cli.c). Hold USER inactive again before testing the switch and OSD.

| Camera | Selection | First connection |
| --- | --- | --- |
| [DJI Action 2](action2.md) | `action2` | Accept the prompt on the camera. Select video for the first test. |
| DJI Action 4, Action 5 Pro, Action 6 or Osmo 360 | `dji-rsdk` | Compare the four-digit code on the camera with the manager, C6 LCD or C3 USB log. Approve on the camera and select video. |
| [GoPro](gopro.md) | `gopro` | Enter App or Bluetooth pairing mode. Select the Video preset group. |
| [DJI Osmo Nano](osmo-nano.md) (experimental) | `nano` | Wake manually and select normal video. Have the Vision Dock available to check the four-digit code. |

Each protocol has a separate saved target. Changing protocols preserves the other profiles. DJI replaces its target after a successful new pairing.

If the first Action 2 or R SDK scan fails and there is no saved target, prepare the camera and request pairing again. A saved target reconnects automatically. R SDK retries transient connection, version and subscription failures. An explicit rejection requires manual pairing. GoPro and Nano retry normal searches. After Nano approval times out or is rejected, choose **Pair camera** again or use the BOOT pairing gesture outside maintenance.

## 5. Record and check the result

The default USER mode follows stable switch changes. If the switch is active at startup or after signal recovery, hold it inactive for at least 200 ms before switching on. Establishing this initial position leaves an existing recording running.

| Action | Expected result |
| --- | --- |
| Switch USER on | One start request. Wait for `CAM REC` and check the camera. |
| Switch USER off | One stop request. Wait for saving to finish and confirm standby. |
| Use the camera button | OSD follows the camera. In USER mode, the module waits for a new switch change before issuing another request. |
| Request a start in Action 2 photo standby | By default, select video manually. The optional [automatic switch](action2.md) requires confirmed video mode and a new idle status before starting. |

ARM can start on arming and stop 0–30 seconds after disarming. Each action has its own enable switch. Rearming cancels the countdown. Button uses a momentary USER input. Combi combines that input with ARM. Pressing USER during a Combi countdown keeps recording. A manual BOOT stop skips the delay. Off disables FC automation. See [recording modes and pending stops](camera-settings.md#recording-modes).

### BOOT button

Let the ESP32 boot normally first. Holding BOOT at power-on can enter download mode. Each gesture takes effect **on release**.

| Hold time | Action |
| --- | --- |
| 60 ms to under 1.2 seconds | Toggle recording when status is known and the camera is ready. During Action 2 session setup or rejection, retry pairing. |
| 1.2 to under 8 seconds | Request pairing or resume [Link Pause](camera-settings.md#link-pause). |
| 8 seconds or longer | Request Wi-Fi maintenance without triggering pairing first. |
| 1.2 seconds or longer while in Wi-Fi mode | Exit Wi-Fi when no update is in progress. |

Disarm and confirm the camera has stopped before maintenance. Known armed, failsafe or stale FC status blocks ground operations. Recording, saving, pending commands and unresolved recording results can also block them. A pending stop blocks Wi-Fi entry. A module that has never received FC status cannot confirm the FC is disarmed.

### Understand the indicators

| Message | Action |
| --- | --- |
| `REC STARTING` or `REC STOPPING` | Wait for camera confirmation. A command acknowledgment does not confirm that a file exists. |
| `CAM STATUS ?` or `STATUS UNKNOWN` | Check the camera mode and connection. Neither idle nor recording has been confirmed. |
| `CAM BUSY` | Allow saving or other work to finish before pressing again. |
| `CAM NO LINK` | Check camera power, range, pairing and the selected protocol. |
| `!REC FAILED`, `!NOT STOPPED` or `!REC UNKNOWN` | RotorREC could not confirm the start, stop or final state. Check the camera directly. Avoid repeated toggles. |
| `!REC STOPPED` | RotorREC saw a stop it did not request. This can include the camera's own button. Check the clip. |

Storage, mode, temperature and time warnings can replace the main status. A tilde marks estimated elapsed time on Action 2. Unavailable telemetry appears as unknown.

On C3-Zero, steady green means standby and slow green flashes mean recording. Fast red flashes indicate search, pairing or reconnection. Slow red flashes indicate disconnection or failure. Fast yellow flashes take priority for warnings, uncertain status, pending commands or saving. Steady blue means Link Pause and flashing blue means Wi-Fi. Check actual LED colors on your board. The C6 LCD shows available actions along the bottom and hides recording prompts during maintenance or unknown status.

Record a separate clip with BOOT, USER and the camera button. Stop, wait for saving to finish and play back each file.

## 6. Recover connections and maintain the module

| Problem | Recovery |
| --- | --- |
| BLE disconnects | Link loss alone does not stop recording. A saved target reconnects. With valid FC input, a queued USER request can run when the camera returns. Check the switch and camera. |
| UART or receiver signal fails, or FAILSAFE activates | No new command is inferred from loss of signal. Return USER to inactive. A previously accepted stop or disarm delay can survive and be evaluated when valid status returns. |
| OSD appears frozen | The FC can retain the last message after ESP32 power or UART loss. A frozen `CAM REC` cannot prove the module is online. |
| USER or BOOT stops responding during management | Camera controls pause without sending a stop. Keep the camera idle during maintenance. If control stays unavailable afterward, power-cycle the FC. |
| Changing the USB port or UART | The Python GUI clears the previous passthrough and settings state. Select **FC is already in passthrough** only if that FC still forwards the UART. Clear it after a power cycle and choose **Read status** again. |
| Manager disconnects unexpectedly | Wait about 30 seconds for the previous session to expire before reconnecting. Read back the actual state. |
| The manager rejects a save or update | Confirm the camera has stopped and finished saving. Return to video mode where required. After an unknown or failed stop, reconnect and confirm standby. Turning the camera off cannot confirm success. |
| Link Pause is active | Pairings are retained, BLE is off and owned OSD lines are cleared. Resume in the manager or with BOOT, then establish the inactive USER position. |

### Settings and phone access

Read the current settings before editing. Save and restart, then verify the values. Four-line output also needs Custom Messages 3 and 4 positioned in Betaflight. After you return to two lines, RotorREC keeps clearing lines 3 and 4 to avoid stale text.

On the wired web configurator, choose **Show Wi-Fi details** and save the network name and password. Choose **Restart in Wi-Fi mode** or use BOOT. The C6 displays the connection details and the C3 prints them on its USB console. Join the network, stay connected without internet, open `http://192.168.4.1` and choose **Connect over Wi-Fi**.

Wi-Fi mode accepts one client for settings, templates, updates and resets. BLE and FC control stop, so pairing must wait. The module cannot monitor arming in this mode. Choose **Exit Wi-Fi** when finished. The module also exits after 10 idle minutes with no active job. If you previously used FC passthrough, power-cycle the FC too.

Use the separate desktop tool for OSD placement on MSP API 1.47, 1.48 or 1.49. Assign UART and USER in Betaflight Configurator. See the [configurator guide](../tools/web-configurator/README.md).

Clearing pairings removes all saved camera targets and bonds, keeps settings and enables Link Pause. A factory reset also deletes settings, OSD layouts, pending stops and Wi-Fi credentials. The wired manager verifies the reset after restart. A Wi-Fi factory reset breaks the connection, so the page can confirm only that the request was saved. Reconnect over FC USB to verify. Use **Export diagnostics (JSON)** to save a report without the Wi-Fi password.

### Firmware updates and recovery

Download your board's [update ZIP](build-and-flash.md#release-packages) or package your own build with the [manager's `pack` command](passthrough.md#update-packages). Keep the ZIP intact. Select **Update firmware** in Python or **Start update** in the browser. Wait for the restart and verification of the version and ELF fingerprint, even after transfer reaches 100%.

- If you cancel or lose the connection before the update is committed, the original boot image stays selected. Restart the transfer from the beginning.
- If the final response is lost after commit, the new image may boot when the session expires. Read back the version and fingerprint before retrying.
- Dual-slot rollback can recover from early startup failures when a previous valid image exists. Later failures may require manual recovery. If the bootloader or partition table is damaged, or no app boots, perform a full USB flash on the ESP32.
- For storage errors, save the logs and check power and image selection first. Use `erase-flash` only as a last resort if you accept losing settings, pairings and BLE bonds. Reinstall and pair again afterward.

## 7. Hardware acceptance checklist

Record the date, board, ELF fingerprint, FC model, Betaflight version, camera model and camera firmware. Run these checks separately on C3-Zero and C6-LCD. Software tests alone cannot establish that each combination works.

- [ ] Test a clean USB installation and migration from 1.0. Confirm retained profiles on migration and check for boot loops.
- [ ] Start the camera before and after the module. Test first pairing, approval, rejection and a manual retry after a failed scan.
- [ ] Restart each device independently 10 times. Check saved-target recovery and switching protocols and back.
- [ ] Run 20 start/stop cycles each with BOOT and USER. Compare the camera, goggles, LCD or LED and play every file.
- [ ] Test ARM, Button, Combi and Off, independent start and stop options, 0/5/30-second delays, rearming, manual overrides and restart during a countdown. Verify pending stops against the files.
- [ ] Compare timing, estimated-time markers, format and capacity against the camera. Test photo mode, saving, full or missing storage, low battery and remaining time, and the priority and clearing of warnings. Unknown readings must stay unknown.
- [ ] Test Wi-Fi entry and pairing on BOOT release, phone access without internet, reconnection after saving and updating, exit and idle timeout. Confirm BOOT cannot interrupt an update.
- [ ] Verify OSD placement proposals, explicit application, readback and goggles positions. Test clearing pairings, factory reset, the new Wi-Fi password, USB readback, diagnostics and migration of old settings.
- [ ] Test USER1–USER4, AUX ranges, an initially active switch and enough modes to require multiple BOXIDS pages.
- [ ] Interrupt BLE, UART and receiver input while recording. Check for duplicate commands and delayed USER actions after recovery. Restart the module and FC separately and check for stale OSD text.
- [ ] Verify camera changes, saved settings, Link Pause across power cycles and BOOT resume. Restart the FC after passthrough.
- [ ] Test right and wrong board packages, cancellation, disconnects, interrupted power on a recovery bench, early boot rollback and USB recovery.
- [ ] Leave the camera idle for at least 10 minutes. Test a long recording, BLE traffic and available heap. Check physical LED colors and LCD layout.
