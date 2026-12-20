# Changelog

## [1.3.0](https://github.com/flosean/RotorREC/releases/tag/v1.3.0) - 2026-12-20

- Open the [RotorREC configurator](https://flosean.github.io/RotorREC/) from desktop Chrome or Edge, or use the standalone offline ZIP. Device, Recording, OSD and Tools now have separate pages that retain drafts.
- Preview OSD templates and clipping, choose fields from presets and position two or four Custom Messages in Betaflight. Preview changes before writing.
- Validate UART selection before requesting a port. Preserve keyboard focus during status refresh and show pairing codes across pages.
- Ask for confirmation before replacing a saved GoPro pairing. CLI scripts must use `pair --confirm` when GoPro is active.
- Report camera profile storage failures and preserve pending stops when a pairing request cannot start. Handle new USER switch requests after a failed stop and retry Wi-Fi exit after a failed handoff.

For first installation or migration from 1.0, use the [board-specific USB installer](docs/build-and-flash.md#release-packages). Check the [verification log](docs/verification-status.md) before flying.

## [1.2.0](https://github.com/flosean/RotorREC/releases/tag/v1.2.0) - 2026-12-16

**Upgrading from 1.0.0 requires a full USB installation on the ESP32.** Use the [USB package for your board](docs/build-and-flash.md#release-packages). Existing dual-slot installations can use the matching update ZIP.

- Provide separate USB and update packages for C3-Zero and C6-LCD-1.47, SHA-256 checksums and a companion notice archive.
- Add USER switch, ARM, Button, Combi and Off recording modes, delayed stops, camera confirmation and recording warnings.
- Add on-device Wi-Fi maintenance, OSD templates, a Betaflight Custom Message placement tool and pairing and factory resets.
- License the original firmware, tools, tests and documentation under [MIT](LICENSE).

- Publish the [setup guide](docs/user-journey.md), camera guides and development notes in English. Use English throughout the [web configurator](tools/web-configurator/README.md) and Betaflight OSD setup tool.
- Add [Action 2 standby telemetry](docs/action2.md), video format, battery readings and an opt-in switch from photo standby to video. Require video and idle confirmation after switching.
- Add an experimental [Osmo Nano adapter](docs/osmo-nano.md) and [GoPro capability-based ID width selection](docs/gopro.md#automatic-id-width-selection), HiLight tags and auto-wake settings.
- Document [third-party code, test data and firmware notices](THIRD_PARTY_NOTICES.md).

- Add a Chrome/Edge Web Serial configurator for Betaflight passthrough, camera selection/pairing, saved settings and validated local firmware ZIP updates.
- Handle fragmented Betaflight CLI prompts and recover a lost final update acknowledgement by verifying the booted image; retain explicit failure when the result cannot be confirmed.

- Read all Betaflight BOXIDS pages so USER modes beyond the first 32 entries can control recording.
- Retry remembered R SDK sessions after transient handshake/version/subscription failures; keep explicit camera rejection separate and require manual retry after rejection.
- Apply the camera-busy protection to BOOT re-pairing, and show unknown/pending/busy R SDK recording state correctly on the C6 LCD.
- Populate the manager camera selector from device status, clear passthrough selection when changing connections, and allow up to 120 seconds for DJI pairing.
- Add controller-worker, paginated-mode, LCD-text and manager regressions, plus a complete first-use and recovery guide. Hardware acceptance remains pending.

- Preserve the verified Action 2 payloads while extracting DUML framing and adding bounded split/concatenated notification handling with captured-byte regression checks.
- Correct R SDK remembered pairing and approval handling, gate recording by video mode/status, wait for actual-state confirmation and restore full sessions outside BLE callbacks after link loss.
- Align GoPro API 2.0 validation and optional client-identification timeout behavior with the official SDK; retain strict shutter acknowledgement/status confirmation.

- Add saved USER1-USER4 selection, two/four-line OSD, C3 LED brightness (1-100%) and optional low-battery warning with hysteresis. Defaults retain the existing two-line behavior.
- Expose individually validated DJI R SDK recording duration, remaining video time, resolution/FPS and storage capacity. Photo/unknown modes, sentinel values and stale/disconnected data do not masquerade as valid video telemetry.
- Add persistent Link Pause with pairing retained, BLE disabled at startup and owned OSD lines cleared. Resume through the manager or a 1.2-second BOOT hold; settings changes restart the ESP and obey camera/OTA busy gates.
- Extend the UART manager GUI/CLI with verified settings save/reboot; lock connection fields during operations. Fix stale offline recording flags blocking recovery.
- Add native telemetry, settings/NVS fault-injection and hidden Tk GUI regressions. Both board builds pass; physical BLE, OSD, power-cycle and update acceptance remain pending.

### Changes from the 1.1 development cycle included in 1.2.0

- Add a runtime-selectable official Open GoPro BLE adapter: bonding, session setup, saved-target reconnection, keepalive, video start/stop and actual encoding/battery status. Connect it to BOOT, Betaflight and both board interfaces; hardware validation is pending.
- Add GoPro protocol/bridge host tests, unified board builds and pairing instructions.
- Translate all tracked documentation, source comments, and remaining localized diagnostic and camera mode strings into English.
- Record the project owner's confirmation that Betaflight UART communication and OSD functionality have been tested on real hardware and work correctly.
- Add the Betaflight passthrough GUI/CLI, saved camera selection, bounded management framing, dual OTA slots, SHA-256/image checks, replay protection and startup rollback. Existing installations need one USB migration.
- Add management fault-injection tests and host update/reboot tests. Physical passthrough, camera switching and power-cut acceptance remain pending.

## 1.0.0 - 2026-09-18

Initial source release under the RotorREC name.

- Separate ESP32-C3-Zero and ESP32-C6-LCD-1.47 builds sharing camera and Betaflight logic.
- DJI Action 2 legacy BLE/DUML and DJI public R SDK protocol paths.
- Pairing, saved camera profiles, reconnection, recording control, and camera status reporting.
- Betaflight MSPv2, USER1-USER4 control, two OSD lines, and loss-of-link control policy.
- LCD, BOOT button, C3 RGB indicator, and USB status logs.
- Host tests, board defaults, and setup and architecture documentation.
- Firmware version 1.0.0 from `version.txt`; application output named `rotorrec.bin`.
- Exclude build caches, captures, historical snapshots, and downloaded references.

Remaining checks include Action 4 regression, repeated reconnection stress tests, and visual confirmation of the revised C3 LED colors. GoPro is not implemented. The project owner subsequently confirmed successful Betaflight UART and OSD hardware testing; see [verification status](docs/verification-status.md).
