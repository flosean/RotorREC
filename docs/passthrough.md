# Betaflight passthrough: camera selection and firmware updates

Connect the computer to the **flight controller (FC) USB port** and select that port in the manager. Betaflight serial passthrough sends settings and firmware to RotorREC over its existing UART1 wiring. The manager works without BOOT or EN wiring and leaves the ESP ROM downloader unused.

RotorREC v1.5.0 supports saved USER assignments, recording modes, delayed stops, OSD templates, C3 LED brightness, battery and telemetry warnings, Link Pause and reset operations. See [camera settings](camera-settings.md) for commands and restart checks. If you already have the dual-slot layout from 1.1 or later, go straight to [update packages](#update-packages).

The Python manager offers a wired GUI and CLI. [Wi-Fi maintenance](../tools/web-configurator/README.md#use-wi-fi-on-a-phone) uses the same update package. Camera and FC control are suspended in Wi-Fi mode.

The board builds and automated tests pass. The [verification log](verification-status.md) tracks the remaining physical tests for FC passthrough, camera switching, power loss and rollback.

## First installation / migration from 1.0

For a blank board or a single-slot installation, use the [USB release package](build-and-flash.md#release-packages) for your board and follow its `INSTALL.md` with the ESP32 connected directly over USB. To build from source instead, run the following commands in an ESP-IDF PowerShell terminal.

```powershell
.\tools\passthrough.ps1 -Board c3
.\tools\passthrough.ps1 -Board c3 -IdfArguments @('-p','COMxx','flash')
```

Use `-Board c6` for the Waveshare C6-LCD-1.47. This installs bootloader, partition table, initial OTA metadata and application. It preserves the NVS region; do not erase all Flash unless intentionally clearing profiles. An app-only `.bin` cannot migrate 1.0. Keep ESP USB accessible for recovery if no application can run.

Fixed supported wiring (3.3V UART, 115200, 8N1):

| Board | ESP TX → FC RX | ESP RX ← FC TX | Flash |
| --- | --- | --- | --- |
| C3-Zero | GP0 | GP1 | 4 MB |
| C6-LCD-1.47 | GPIO18 | GPIO19 | 8 MB |

Use common ground and an FC UART with MSP enabled at 115200. Some FCs do not supply this peripheral from USB; provide its normal regulated supply when needed. Bench operation only, with propellers removed.

## Open the Chrome configurator

Open the [hosted configurator](https://flosean.github.io/RotorREC/) in desktop Chrome or Edge, or use the [offline ZIP](https://github.com/flosean/RotorREC/releases/download/v1.5.0/RotorREC-1.5.0-configurator.zip). To run the source locally, start a static server from the repository root.

```sh
python -m http.server 8000 --bind 127.0.0.1 --directory tools/web-configurator
```

For a local server, open `http://127.0.0.1:8000`. In the configurator, select the FC serial port and the wired UART, then connect. A blank UART selects only a single eligible MSP UART. The browser handles the same camera selection, pairing, USER/OSD/LED/battery/Link Pause settings and update ZIPs as the Python manager. See the [browser guide](../tools/web-configurator/README.md) for reconnect, cancellation and test instructions. A hosted copy requires HTTPS. The ESP USB console is not this management port.

The 1.5.0 web and Python tools recognize numeric port IDs, named UARTs and per-slot MSP settings. If Betaflight omits the baud rate, the tool reads the selected slot with a command such as `get msp_2_baud`. It only opens passthrough after confirming MSP at 115200 on the selected hardware UART. The check leaves the FC settings unchanged.

## Open the Python manager

Requires Python 3.10+ and pyserial 3.5. The GUI also requires tkinter (included in standard Windows Python).

```sh
python -m pip install pyserial==3.5
python tools/rotorrec_manager.py gui
```

1. Close Betaflight Configurator / serial monitors.
2. Select the FC port and the UART wired to RotorREC. A blank UART field auto-selects only when exactly one hardware UART is configured for MSP. The tool never probes every attached peripheral.
3. Use **Read status**, **Save camera & restart**, **Pair camera**, or **Update firmware**.
4. Read status to populate the actual camera selection and settings. After the first connection, the GUI checks “already in passthrough” automatically for subsequent operations. Changing port/UART clears that check; uncheck it manually after power-cycling the same FC.
5. When finished, power-cycle the **FC** to leave passthrough and restore MSP/OSD/USER control. Restarting only the ESP cannot exit FC passthrough.

If an operation loses its connection, an abandoned session expires in 30 seconds. Reconnect using the already-in-passthrough option, or power-cycle the FC for a fresh connection. A GUI window cannot close during an operation; **Cancel update** stops before committing the image. An in-flight packet may finish first.

## Camera selection

| Selection | Meaning |
| --- | --- |
| `action2` | DJI Action 2 legacy DUML; default |
| `dji-rsdk` | DJI public R SDK / existing Action 4 path |
| `gopro` | Official Open GoPro BLE; hardware validation pending |
| `nano` | [DJI Osmo Nano](osmo-nano.md) experimental DUML. Requires `nano_capable=1`, manual wake and normal video mode. |

Saving writes one NVS setting and restarts the ESP. Only the selected adapter initializes BLE. Each adapter has its own saved target. Changing brands preserves other profiles. GoPro must be in Video mode for recording.

### Choose a specific camera

Use FC USB with firmware and a configurator from 1.4.0 or later. This feature is unavailable over Wi-Fi. Let startup discovery finish, leave the existing camera idle, wake the replacement and put it in pairing mode. On a fresh module, keep unrelated cameras out of pairing mode during startup. The BOOT button and normal startup still use automatic discovery.

- In the browser click **Find cameras**, check the address and choose **Pair selected camera**. In the Python GUI use **Read status**, **Scan nearby**, the device dropdown and **Pair camera**.
- The five-second scan lists up to eight matching advertisements by signal strength. Nothing is preselected. Names can be missing, shortened or identical. If unsure, switch off other cameras and scan again. Action 2 and R SDK advertisements can overlap. The selected adapter checks the protocol during pairing.
- Confirm any prompt on the camera. The module verifies the address, address type and live camera status before saving. Cancelling the list or failing verification leaves the saved target intact. After opening the picker, a module without a saved target waits for an explicit pairing request until reboot. A previously connected camera may need to reconnect. A storage error requires checking which camera reconnects after restart.
- Python scans again when pairing and matches the full address and type. If a random address changes, rescan. The type suffix is `/0` for public or `/1` for random.

Management pauses automatic recording commands and button actions. It does not send STOP on connection or disconnection. Camera changes, reboot and update are rejected while recording, saving or a camera command is pending. Unresolved recording-unknown/stop-failed feedback also blocks these operations after disconnection. A camera can still be operated physically; keep it idle during maintenance. Known armed/failsafe or stale FC state rejects a new management session without suspending flight operation.

CLI equivalents (global options precede the command):

```sh
python tools/rotorrec_manager.py --port COM7 --uart 2 info
python tools/rotorrec_manager.py --port COM7 --direct camera action2
python tools/rotorrec_manager.py --port COM7 --direct scan
python tools/rotorrec_manager.py --port COM7 --direct pair --address AA:BB:CC:DD:EE:FF/1
```

`--direct` means the FC is already forwarding this UART. Select the FC USB port. Replace the example address with a result from `scan`. Python waits up to 140 seconds after selecting a camera or 120 seconds for legacy pairing. Confirm recording separately on the camera.

**Published v1.3.0** uses `pair` with only the intended camera in pairing mode. A fresh GoPro search on that firmware removes the saved address and Bluetooth bond and requires `pair --confirm`. A request with `--address` fails on older firmware without starting a legacy search.

## Update packages

For an existing dual-slot installation, download the [v1.5.0 update ZIP for your board](build-and-flash.md#release-packages). Keep the ZIP intact and select it in the manager. The full USB installation package cannot be used for this step.

If you built the firmware locally, use `pack` to create an update ZIP. The second command sends it through the FC on COM7, UART2. Substitute your port and UART or use `--direct` if the FC is already in passthrough.

```sh
python tools/rotorrec_manager.py pack build-passthrough-c3/rotorrec_esp32c3.bin build-passthrough-c3/rotorrec-c3-update.zip
python tools/rotorrec_manager.py --port COM7 --uart 2 update build-passthrough-c3/rotorrec-c3-update.zip
```

For C6 use `build-passthrough-c6/rotorrec_esp32c6.bin`. Only matching RotorREC app images are accepted. A ZIP contains exactly `manifest.json` and `app.bin`; the manifest includes board, protocol/layout versions, file size, SHA-256 and ELF fingerprint. These checks detect corruption/mismatch; they are not a publisher signature. Use trusted local build/release files.

The inactive slot receives 1024-byte chunks with incremental erase and stop-and-wait ACKs. The receiver rejects incorrect offsets, oversized/mismatched images and damaged frames. An exact retransmission returns the previous response without repeating a write, pairing or settings commit. After full SHA-256 and ESP-IDF image validation, it switches the boot slot. The tool then restarts the ESP and checks both version **and ELF fingerprint**, including same-version updates, before reporting completion.

An interrupted transfer leaves the selected boot image unchanged. Restart the transfer from the beginning; there is no partial resume. If transfer completion was committed but its reply was lost, the device restarts into the validated image after the session timeout. Both managers wait using a new session and verify the resulting image instead of sending an ambiguous abort. If verification still fails, inspect status before assuming the update failed or succeeded.

Two app slots and IDF rollback are enabled. On a new image's first startup, a 20-second restart timer guards initialization; after two seconds of main-loop operation, working NVS/UART service permits confirmation. Camera availability is not a health requirement. A crash/reset before confirmation returns to the previous working app. This does not guarantee recovery from every later application bug or bootloader/partition-table corruption. The initial USB-installed app has no previous valid image until a successful subsequent update exists.

At 115200 8N1, 1 MiB takes at least about 91 seconds before protocol/Flash overhead. The GUI reports actual transfer progress; do not interpret 100% bytes sent as verified boot completion.

## Developer protocol and tests

Wire layout, little endian: `RREC` magic (4), version `1` (1), command (1), nonzero session (4), sequence (4), payload length (2), payload (0–1040), CRC32 (4) over header and payload. Responses set command bit 7 and start their payload with a 32-bit ESP error code; INFO/HELLO append JSON. HELLO starts at sequence 0. Subsequent requests increment by one; one request is in flight. Different active sessions and stale/reordered requests are ignored. A partial frame expires after 300ms between bytes; the session expires after 30 seconds without an accepted request.

BEGIN is `<size:u32, layout:u32, board:char[32], version:char[32], sha256:byte[32]>`. DATA is `<offset:u32, bytes>`, maximum 1024 data bytes. Strings are NUL-padded. Camera IDs are 1=R SDK, 2=Action 2, 3=GoPro and 4=Osmo Nano. The first DATA chunk must contain the full image/app descriptor (at least 288 bytes). Bootloader and partition-table changes require USB installation and a new layout version.

| Command | Operation in v1.5.0 |
| --- | --- |
| 12 | Read telemetry JSON. Unavailable values are `null`. |
| 13, 14 | Read active and saved OSD templates (257 bytes each), or save one template block. |
| 15, 16, 17 | Read Wi-Fi credentials, enter Wi-Fi on restart or exit Wi-Fi, respectively. |
| 18 | Schedule a reset. The one-byte scope is 1 for all pairings or 2 for factory reset. |
| 23 DJI_WAKE | When INFO reports a saved R SDK target, send one enable byte (0 or 1) and the seven bytes in `wake_peer` (address and type). Read INFO again to check the target and setting. |
| 24 DIAGNOSTICS | With `diag_v=1` in INFO, read control observations and optional Nano timer bytes as JSON. This command has no request payload. |
| 25 SET_UART_DIRECTION | Only when diagnostics contains both `uart_direction` and `saved_uart_direction`, send one byte (0 Auto, 1 Standard, 2 Reversed). Read back the saved value. The active setting changes at restart. |

Firmware 1.4.1 adds optional `wake_broadcasts`, `wake_result` and `status_recovery` to diagnostics. These observations cover the current normal boot. The CLI command `python tools/rotorrec_manager.py --port COM7 uart-direction auto` restores automatic pin selection at the next startup. Replace COM7 with your port. The separate `--uart` option selects the FC port.

RotorREC 1.4.0 and later advertise `picker_version: 1` in telemetry. Only use the following commands when that flag is present.

| Command | USB operation |
| --- | --- |
| 19 SCAN | Reserve a new scan. |
| 20 NEARBY | Poll to start and monitor discovery. Returns JSON with `id`, `state` and a `cameras` array of name, address, type and RSSI. |
| 21 CHOOSE | Send the current ready list's little-endian 32-bit ID and one zero-based slot byte. Expires 60 seconds after scan start. |
| 22 CANCEL_SCAN | Discard an unconfirmed list. The radio can finish its current scan. |

Poll through `waiting` and `scanning` to `ready`. An empty array at that point means no candidates. After CHOOSE follow the same ID through `queued` and `pairing`. Only `saved` confirms success. Handle `failed`, `save_error`, `scan_error` and `idle` separately. A prior camera's ready status cannot confirm the replacement.

RESET saves the job before replying. Clients read `reset_pending` in INFO, issue REBOOT and verify completion. On startup, the module applies the reset before loading settings or starting BLE. It clears the job only after all storage commits succeed. A factory reset removes Wi-Fi credentials, so reconnect over USB to verify the result.

```powershell
.\tools\test-management.ps1
.\tools\test-betaflight.ps1
.\tools\test-gopro.ps1
```

Management tests compile the **actual receiver/state machine** against Windows NVS/OTA fault-injection stubs; native SHA-256 checks use Windows BCrypt. They cover corrupted/random framing, exact replays, settings persistence/failure, concurrent-client rejection, incorrect offset/board/size, hash/write/image-validation/boot-selection failures, cancellation and session expiry. Python tests exercise actual host framing, packages, lost-ACK retransmission, update/reboot verification, cancellation and UART selection. The stubs do not simulate physical Flash/bootloader behavior or BLE.

**Hardware checks remain open on both boards.** Record the FC model, Betaflight version, camera model and firmware. Verify USB migration with saved profiles, passthrough detection, camera selection and pairing, and USER and OSD operation after restarting the FC. Test both update slots, GUI reconnection and cancellation. On a recovery bench, check interrupted transfers, power loss during boot selection and first boot, and rollback from a crashing pending image. Measure free heap and complete 20 recording cycles. See the [hardware checklist](user-journey.md#7-hardware-acceptance-checklist).
