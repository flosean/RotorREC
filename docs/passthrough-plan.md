# Camera setup and firmware updates through Betaflight

**Historical design plan, 2026-09-19.** The software and automated tests were in place. Physical acceptance was still open. Use the [passthrough guide](passthrough.md) for current instructions and the [October audit](passthrough-audit.md) for the subsequent software results.

## Scope

After one full installation over the ESP's USB-C port, a user should be able to select a camera protocol, pair again, check status and update RotorREC through the flight controller's USB port. The design uses the existing power, ground, TX and RX connections. It requires no BOOT or EN wiring and no changes to Betaflight firmware.

Betaflight's `serialpassthrough` command forwards UART traffic to the running RotorREC application. RotorREC receives the image and calls the ESP-IDF `esp_ota_*` APIs to write the inactive slot. This path works without Wi-Fi or the ESP ROM downloader.

The first release targeted DJI Action 2, DJI R SDK (the Action 4 path at the time) and GoPro. Each protocol kept one paired target. Scan lists, multiple saved favorites and support for additional models remained outside this plan.

## Design decisions

| Constraint in the earlier firmware | Decision |
| --- | --- |
| UART1 used GP0/GP1 on C3 and GPIO18/GPIO19 on C6. | Keep the wiring. The running application handles the update on these pins. |
| `bf_bridge.c` read the UART and `exchange()` flushed input, which could discard a management handshake. | Give one task ownership of the UART. Parse MSP and management packets in the same receive path. |
| Kconfig, CMake and `camera_controller.c` selected DJI or GoPro at build time. | Include every supported adapter in each target image. Read the selected protocol from nonvolatile storage (NVS) at startup. |
| Each adapter initialized Bluetooth Low Energy (BLE) and registered global callbacks. | Start one adapter per boot. Restart the ESP to switch protocols. |
| The `single_app_large` layout had no rollback support. | Install two application slots and a rollback-capable bootloader over ESP USB. |
| The DJI SDK could erase all NVS data after certain initialization errors. | Centralize storage initialization and error handling to preserve pairing and management settings. |

The initial proposal put UART I/O in a separate `serial_link` module. The implementation kept [`bf_bridge.c`](../main/betaflight/bf_bridge.c) as the sole UART owner. It parsed management traffic in its existing receive loop and while waiting for MSP replies, without adding another task. [`management.c`](../main/management/management.c) handled both management and OTA. Erasing flash one block at a time removed the need for a separate `busy` packet.

## Operator workflow

1. For a single-slot installation, first install the bootloader, partition table and application together through ESP USB-C. An application-only update cannot migrate the old layout.
2. Close Betaflight Configurator, open the RotorREC manager and select the flight controller (FC) port. Check that the module has power. Some FCs leave peripheral power off when powered only by USB.
3. Read the Betaflight version and serial configuration. If several UARTs qualify, ask the user to select one. Never send probes to unrelated devices such as receivers or GPS units.
4. Enter the Betaflight CLI and open full-duplex `serialpassthrough` at 115200 baud on the selected UART. This step leaves persistent FC settings unchanged.
5. Send `HELLO`. The ESP suspends MSP polling, OSD output and switch control, then reports its target, version, camera protocol and update capabilities. An existing recording continues. Camera changes and updates are blocked during recording or saving.
6. To switch protocols, save the selection and restart the ESP. To pair again, display the pairing code and result. The camera may still require approval on its screen.
7. For an update, select a package for the exact target. Show transfer progress and report success only after validating the image, restarting and confirming the running version.
8. End management and power-cycle the FC to leave passthrough. An ESP restart or `EXIT` alone leaves the FC in passthrough.

## UART and session handling

The proposed sequence was `NORMAL → MANAGEMENT → UPDATING → VERIFYING → REBOOT`, with separate paths for cancellation and timeout.

- In `NORMAL`, accept MSP replies and look for a complete `HELLO`. Validate the magic, protocol version, length, CRC and session nonce before changing modes. Ignore unrelated MSP traffic and noise.
- During the handshake, the manager tolerates outstanding MSP requests and retries `HELLO` a limited number of times. The ESP stops sending MSP requests once it accepts the handshake.
- In `MANAGEMENT`, pause automatic USER control and OSD writes. Suppress button actions that could interfere with configuration or updates. Route status and pairing through `camera_controller`.
- In `UPDATING`, keep one block in flight and acknowledge it only after the flash write. Allow enough time for flash erasure. The original plan considered separate busy and progress replies for long erases.
- If the connection drops or times out before commit, call `esp_ota_abort` and leave the boot selection unchanged. The next transfer starts from byte zero.
- On exit, discard stale MSP replies, reset control state and establish a fresh MSP connection. Keep control disabled while the FC remains in passthrough. Require the switch to return LOW before accepting a new action.
- Start management before camera initialization so BLE failures cannot block recovery. Allow a brief handshake window after reboot for the manager to reconnect.

## Proposed wire format

Settings and binary update blocks share one frame format. In order, the fields are `magic`, `protocol_version`, `command`, `session_id`, `sequence`, `payload_length`, `payload` and `CRC32`. Bound the payload length, reassemble fragmented frames, separate consecutive frames and resynchronize after noise.

These were the working command names. The [implemented protocol](passthrough.md#developer-protocol-and-tests) documents the wire format in use.

| Proposed commands | Purpose |
| --- | --- |
| `HELLO` / `GET_INFO` | Negotiate protocol support and report target, version, capabilities, partition layout version and available update space. |
| `GET_CONFIG` / `SET_CONFIG` | Read or write camera settings with a `schema_version`. Validate the full change before committing it. |
| `PAIR` / `GET_STATUS` | Start pairing and return its code and outcome, confirmed recording state and battery level. |
| `UPDATE_BEGIN` | Check target, chip, image length, partition layout and compatibility before opening the inactive slot. |
| `UPDATE_DATA` | Validate the offset and sequence. Acknowledge an identical retry without writing twice. Reject out-of-order blocks. |
| `UPDATE_END` | Check the final length and SHA-256, then validate the image with `esp_ota_end` before selecting the next boot slot. |
| `UPDATE_ABORT` / `REBOOT` / `EXIT` | Cancel the transfer, restart the ESP or close the management session. Each acts on the ESP. |

CRC and SHA-256 detect corruption. They cannot authenticate the publisher. The plan assumed trusted local update packages and deferred signature verification to a future online distribution channel.

## Camera settings and storage

A small switch in `camera_controller` dispatches commands to the active adapter. NVS holds `schema_version` and `camera_type`. Each protocol has its own pairing namespace so changing protocols preserves the other profiles.

Validate a selection and commit it to NVS before requesting a restart. The manager restarts the ESP, which initializes only the selected adapter. An explicit Action 2 selection starts its pairing path directly. DJI R SDK must never fall back to Action 2 automatically. A separate automatic detection option remained open pending camera regression tests.

Action 2 was the default for this milestone. The manager identified GoPro hardware validation as pending. Older NVS records had to remain readable after rollback, so the plan deferred destructive migrations until the new image had passed its first-boot checks. UART pins and baud rate stayed fixed to protect access to the management channel.

## Flash layout and recovery

C3 and C6 need separate images. Each includes all supported camera adapters. Only the initial USB installation writes the bootloader and partition table. A subsequent package contains the application and its manifest.

Both layouts require `nvs`, `otadata`, `ota_0` and `ota_1` plus any other required data partitions. The first feasibility check was the 4 MB C3 target. Measure the combined image, linker output and heap use before fixing two equally sized, aligned slots with room for growth. The 8 MB C6 target uses its own layout.

If the combined C3 image exceeded the slot, the plan called for removing unused build features and measuring again. Remaining options were more flash or a documented reduction in camera support. A single-slot overwrite would lose rollback protection.

The proposed manifest required `product`, `board_id`, `chip`, `firmware_version`, `management_protocol_version`, `partition_layout_version`, `image_size` and `sha256`. Cross-check the target against the embedded application descriptor. A filename or chip family alone cannot establish compatibility.

Enable `CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE`. On first boot, check the UART management service, NVS reads, required tasks and internal diagnostics before marking the application valid. The checks must work with no camera nearby and while the FC remains in passthrough. A crash or reset before confirmation should trigger rollback to a previous valid image. A watchdog or bounded startup timeout must force a reset if initialization stalls.

At 115200 baud with 8N1 framing, theoretical throughput is 11.52 kB/s. Sending 1 MiB takes at least 91 seconds before acknowledgements and flash operations. The manager should report measured throughput and progress. Higher speeds could wait until the complete transfer and recovery path worked reliably at 115200.

Recovery over ESP USB-C remains necessary if the bootloader, partition table or both applications are damaged.

## Delivery and acceptance plan

These were acceptance criteria. The table does not establish that physical tests passed.

| Stage | Deliverable | Acceptance criteria |
| --- | --- | --- |
| 0. Feasibility | Build both images, measure image and RAM use, and design the UART receive path. | Confirm two slots fit on C3, rule out BLE callback conflicts and record the FC model and Betaflight version. |
| 1. Management | UART framing, `HELLO`, `GET_INFO` and a local CLI. | Read information through a real FC without losing packets to input flushing. Repeat MSP and OSD tests. |
| 2. Camera selection | Persist profiles, select an adapter at boot and expose pairing and status. | Switch between DJI and GoPro without reflashing, verify persistence and record results for each camera separately. |
| 3. Updates and rollback | Partition tables, OTA receiver, manifest and transfer tool. | Test valid updates, damaged packages, mismatched targets, power loss, rollback and a second update. |
| 4. User interface | Connection, camera and update controls plus installation and update packages. | Complete setup without entering CLI commands manually. Make camera approval, ESP restart and FC power cycling explicit. |

The first tool was a Python CLI using `pyserial`. A browser front end would also need tests for Web Serial availability, port permission and USB reconnection. The proposal required no hosted service.

The proposed changes covered `main/betaflight/bf_bridge.c`, `main/camera/camera_controller.c`, `main/app_main.c`, `main/CMakeLists.txt`, `main/Kconfig.projbuild`, both target defaults, partition CSV files and `tools/rotorrec_manager.py`. The original plan assigned separate directories to `main/serial/`, `main/management/` and `main/update/`. The [design decisions](#design-decisions) describe how the implementation combined these responsibilities.

### Tests still required at the planning stage

- Exercise split and concatenated frames, CRC failures, excessive lengths, timeouts and interleaved MSP and `HELLO` traffic.
- Replay a block and verify a single write. Reject an incorrect offset, truncated image, wrong target and image larger than the slot. Cancel a transfer and close the tool mid-transfer.
- Interrupt power during a write, boot-slot selection and first startup. Force a crash before validation, check rollback and NVS compatibility, then run consecutive updates.
- Repeat pairing and recording on C3 and C6. Record FC and firmware versions for each run and mark untested cases as pending.

## References

- [Betaflight serial configuration](https://betaflight.com/docs/wiki/guides/current/Serial) covers port identifiers, baud rates and leaving passthrough.
- [ESP-IDF v5.5 OTA for ESP32-C3](https://docs.espressif.com/projects/esp-idf/en/v5.5/esp32c3/api-reference/system/ota.html) describes application slots, `otadata`, image confirmation and rollback. The implementation targeted the installed v5.5.5 APIs.
- [Betaflight passthrough workflow](https://www.expresslrs.org/software/updating/betaflight-passthrough/) was a reference for the operator steps.
