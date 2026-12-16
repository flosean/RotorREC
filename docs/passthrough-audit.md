# Betaflight passthrough and browser configurator audit

**Historical software audit, 2026-10-22 · RotorREC 1.2.0-dev**

The host tests and both firmware builds passed. The audit covered UART management, camera selection, saved settings, dual-slot updates and the first-boot rollback logic. It also covered fixes to host error handling and the new Web Serial interface for Chrome and Edge.

The audit involved no physical devices or flashing. The [hardware checklist](#hardware-checks-pending-at-the-time) records the work that remained on that date. See the [verification log](verification-status.md) for later evidence.

## Workflow reviewed

| Step | Behavior checked |
| --- | --- |
| First installation | Both C3 and C6 used two OTA slots, `otadata` and rollback. A single-slot 1.0 installation still required a [full installation over ESP USB](build-and-flash.md#board-builds-and-first-usb-installation). |
| Flight controller connection | The manager identified Betaflight and read the UART configuration. It accepted the specified MSP UART or the only eligible one, required 115200 baud and left unrelated peripherals alone. |
| UART management | `bf_bridge` was the only UART reader. RREC v1 checked CRC, session, sequence and length, cached replies for retries and timed out incomplete frames and idle connections. |
| Camera and settings | The manager supported Action 2, DJI R SDK and GoPro pairing. It saved USER1–4, two or four OSD lines, LED brightness, the low-battery threshold and Link Pause, then checked the values after restart. |
| Package validation | A ZIP had to contain exactly `manifest.json` and `app.bin`. Checks covered target, chip, application descriptor, version, size, SHA-256 and ELF fingerprint. |
| Transfer | The receiver wrote 1,024-byte blocks to the inactive slot, with one block in flight. An exact retry returned the previous response without repeating the write. Cancellation left the boot selection unchanged. |
| Completion | The firmware checked the full hash and ESP image before selecting a slot. The manager waited for reboot, checked the version and ELF fingerprint and confirmed that `pending_verify` had cleared. |
| Return to normal control | Closing management or restarting only the ESP left the flight controller (FC) in passthrough. The operator still had to power-cycle the FC. |

## Fixes and additions

- **Fragmented CLI replies.** The Python CLI could mistake a fragment ending in `#` or `# ` for the final prompt and misidentify Betaflight. After the fix, both managers waited for a complete prompt followed by an idle read.
- **Lost final acknowledgement.** If every `END` reply was lost, the manager opened a new session, waited for the device to restart after its timeout and checked the running image. It avoided sending `ABORT` to a session that might already have committed the update.
- **Reset during first boot.** A new application could answer `HELLO` and restart before confirming itself. The manager repeated the handshake and checked for rollback. A matching version with a different ELF fingerprint failed verification.
- **Browser controls.** The new interface exposed connection status, camera selection, pairing, basic settings, package validation, transfer progress, cancellation and an activity log.
- **Recovery.** Rejecting an invalid package kept the current connection open. Changing the port or UART cleared remembered passthrough state. An acknowledged cancellation released the session. If the outcome was unclear, the manager waited for timeout and checked again.

## Software evidence

| Test | Recorded result |
| --- | --- |
| `tools/test-management.ps1` | The production C receiver and state machine passed simulated NVS and OTA failures. All 20 Python manager tests passed. |
| `tools/test-betaflight.ps1` | 11,965 checks passed, including LCD text regression checks. |
| `tools/test-dji.ps1` and `tools/test-gopro.ps1` | Both suites passed. |
| `tests/test_manager_gui.py` | The hidden Tk regression passed using ESP-IDF Python with `pyserial` installed. |
| `node --test tests/test_web_configurator.mjs` | 11 tests passed. These covered reference packets shared across languages, fragmentation, CRC, ZIP handling, settings, lost acknowledgements, cancellation, rollback and stream cleanup. |
| [Browser test page](../tests/web-configurator-ui.html) | The actual interface ran against simulated Web Serial streams. Tests covered saving camera and settings changes, pairing, file selection, updates, cancellation, USB read failures and disconnects. The test page ran on a local HTTP server rooted at the repository and opened no physical serial port. |
| Chromium package checks | Both ZIPs from the builds passed SHA-256 validation. The interface rejected invalid files. The browser console showed no errors or warnings. |

### ESP-IDF v5.5.5 builds

Both builds succeeded. The size limits below refer to an application slot. The toolchain warned that `ESP_ROM_ELF_DIR` was missing. This affected debug symbol lookup but did not prevent firmware generation. Hardware debugging was outside the audit.

| Target | Application bytes | Slot bytes | Local update package |
| --- | ---: | ---: | --- |
| C3 | 903,648 | 2,031,616 | `build-passthrough-c3/rotorrec-c3-update.zip` |
| C6 | 1,290,688 | 4,128,768 | `build-passthrough-c6/rotorrec-c6-update.zip` |

## Hardware checks pending at the time

For each target, record the FC model, Betaflight version, camera model and camera firmware. The [passthrough guide](passthrough.md) covers the operating steps and acceptance checks.

- Verify that the initial USB installation preserves existing settings. Enter and leave passthrough through a real FC.
- Select and pair each camera, save the settings and confirm them after reboot.
- Update twice to exercise both slots. Test cancellation and reconnection.
- Disconnect the cable or interrupt power during transfer. Test power loss at commit and on first boot. Force a crash before image confirmation and check bootloader rollback.
- Power-cycle the FC and verify USER switch control and OSD output.

## References

- [Browser configurator guide](../tools/web-configurator/README.md)
- [Betaflight 4.5.2 serial passthrough CLI](https://github.com/betaflight/betaflight/blob/4.5.2/src/main/cli/cli.c#L1400-L1594)
- [ESP-IDF v5.5 OTA for ESP32-C3](https://docs.espressif.com/projects/esp-idf/en/v5.5/esp32c3/api-reference/system/ota.html)
- [Chrome Web Serial API](https://developer.chrome.com/docs/capabilities/serial)
