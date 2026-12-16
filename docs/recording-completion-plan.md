# Recording and setup acceptance plan

**Historical record, 2026-10-22 to 2026-10-25 · Baseline `885c6a1`**

**All eight software acceptance criteria passed on 2026-10-25.** Work began with recording failure alerts, then covered automatic recording on arm and delayed stops, camera telemetry and warnings, and easier setup. The review used host tests, simulated devices and firmware builds without opening a physical serial port. The [verification log](verification-status.md) records hardware evidence separately.

The scope covered the three camera adapters available at the time. Additional camera brands, a second camera (`Camera 2`), KISS support and GoPro presets, HiLight, GPS and camera location were outside this milestone. Each adapter exposed only the data its protocol and parser could supply.

## Final software review on 2026-10-25

Each checked item refers to the software reviewed on this date. The [earlier checkpoints](#earlier-checkpoints) explain why other test counts and image sizes appear in the development record.

### 1. Recording feedback

- [x] All control paths report the same camera-confirmed result.

In [`camera_controller.c`](../main/camera/camera_controller.c), BOOT and automatic control shared `recording_request` and `recording_feedback`. The OSD, LCD, LED, `INFO` and manager screens distinguished a pending start or stop, a failed start, a camera that kept recording, an unknown state and an unexpected stop. A command acknowledgement alone could never confirm recording.

[Feedback tests](../tests/recording_feedback_test.c) covered an acknowledgement without confirmation, the 12-second timeout, late confirmation, loss of connection, unexpected stops, saving and clock wraparound. Controller, dashboard and interface regressions also passed.

### 2. Recording modes and stop delay

- [x] ARM can start recording. Disarming can schedule a stop after 0–30 seconds, and rearming cancels the countdown. Automatic start and stop have independent switches.

[`bf_control.c`](../main/betaflight/bf_control.c) and [`bf_bridge.c`](../main/betaflight/bf_bridge.c) supported ARM, USER, Button, Combi and Off (monitor only). Button and Combi used Betaflight USER modes. They did not learn raw AUX channels.

[Automation tests](../tests/recording_automation_test.c) covered startup while armed, late camera connection, reconnection, manual override, rearming, failsafe, both delay limits, independent start and stop settings and clock wraparound.

### 3. Pending stops across restarts

- [x] The module can recover a pending stop after reboot. A newer manual command takes precedence, and loss of contact leaves the recording state unknown.

[`management.c`](../main/management/management.c) stored `stop_v1` in NVS. The bridge restored and maintained the request. The controller checked the manual command sequence so an old request could not override a newer command or countdown.

Management and controller tests verified that a different camera or mismatched settings prevented recovery of a stale request. A failed save still allowed a STOP attempt. A START was rejected if the old stop could not be cleared. Failed dispatch restored the prior request. A storage warning persisted until a write succeeded, even if the old value could still be read. The controller avoided blindly replaying a shutter toggle.

### 4. Camera telemetry

- [x] Each field has its own validity and capability checks. Unsupported, damaged or stale data stays unavailable.

[`camera_telemetry.c`](../main/camera/camera_telemetry.c) marked the Action 2 elapsed time with `~`. It started the estimate only after a confirmed transition from standby to recording. It cleared the estimate on disconnect or after more than five seconds of unknown state. Connecting during an existing clip never produced an inferred start time.

The GoPro parser decoded elapsed time, remaining time, free space, resolution and frame rate. A failed optional query fell back to basic status. The DJI R SDK path used the production status callback. Tests checked units, modes, malformed replies, missing fields and stale values. A separate, size-limited telemetry packet kept `INFO` within its payload limit.

### 5. Warnings and display priority

- [x] Warnings use data supplied by the active adapter. Recording failures remain visible even when a timer or custom OSD template is active.

The software checked low battery and remaining recording time against configured thresholds. It also handled storage, mode, high and low temperature and write-speed warnings when available. [Telemetry tests](../tests/camera_telemetry_test.c) covered priority, hysteresis, clearing warnings, unknown values, Link Pause and disconnects. Critical errors took over the first OSD row.

### 6. Saved settings and readback

- [x] The browser and Python managers can read, edit, save and verify settings after restart. Invalid values or readback mismatches prevent a success report.

[`settings.c`](../main/management/settings.c) and `management.c` checked versions, migrated v1 settings to v2, accepted both 4-byte and 8-byte requests and distinguished the active settings from saved changes. Evidence included management fault injection, 25 Python tests, 17 web protocol tests, the hidden Tk regression and browser tests of save, reboot and readback.

### 7. Setup and maintenance

- [x] First-use and preflight guidance, explicit FC configuration, editable OSD rows, diagnostics, reset controls and phone Wi-Fi maintenance are available in the tools.

The desktop Betaflight page read FC identity, Modes and OSD positions, then showed a proposed layout. Only an explicit user action could apply it. Background operation left persistent FC settings unchanged. Seven Betaflight Node tests and the browser page covered checks before writing, rejection of unknown protocol versions and mode tables, and recovery from USB errors.

The configurator supported four OSD rows with seven template tokens at this milestone, diagnostic JSON export, removal of all pairings, factory reset, and Wi-Fi setup, updates and exit. The reset tests injected a failure at each NVS commit.

[Wi-Fi tests](../tests/ground_wifi_test.c) exercised the production HTTP handlers with corrupt, concatenated and maximum-size packets. They also checked request origin, tokens, timeouts, mutually exclusive operations, one-time entry and startup failure. [BOOT tests](../tests/boot_button_test.c) exercised the actual button loop at 60, 1,200 and 8,000 ms, including release-only actions and clock wraparound.

### 8. Builds, packages and documentation

- [x] The host suites, browser simulations, both target builds, package checks and documentation review passed.

All four native scripts passed, along with Python, Tk and 24 Node tests (17 manager and 7 Betaflight). The Web Serial interface and a 390-pixel-wide phone Wi-Fi view each passed 18 simulated checks. The Betaflight page passed 9. The Betaflight native suite recorded 11,966 assertions.

ESP-IDF v5.5.5 produced the following final images. The percentages describe space left in the application slot. Runtime heap still needed measurement on the devices.

| Target | Application bytes / slot bytes | Free | Local package |
| --- | --- | ---: | --- |
| C3 | `0x17ef70 / 0x1f0000` | 23% | `build-audit-c3/rotorrec-c3-update.zip` |
| C6 | `0x1f1610 / 0x3f0000` | 51% | `build-audit-c6/rotorrec-c6-update.zip` |

The production Python and JavaScript package loaders verified both ZIPs. Each application matched its binary byte for byte. The [October 25 verification record](verification-status.md#2026-10-25-recording-and-setup-software-completion) lists the SHA-256 values and ELF fingerprints.

The review covered the README, user workflow, camera setup, Betaflight, GoPro and maintenance instructions. Local Markdown links and whitespace checks passed. The audit involved no flashing, commit, push or release.

## Repeating the software checks

The recorded commands below run from the repository root. Run the native scripts sequentially because they share `build-host-tests`. Use the ESP-IDF Python environment with `pyserial` for the manager and Tk tests.

```powershell
.\tools\test-management.ps1
.\tools\test-betaflight.ps1
.\tools\test-dji.ps1
.\tools\test-gopro.ps1
node --test tests/test_web_configurator.mjs tests/test_bf_setup.mjs
python tests/test_manager_gui.py
```

The management suite included Wi-Fi, BOOT, reset and Python tests. The [configurator guide](../tools/web-configurator/README.md) describes how to repeat the browser simulations.

## Hardware checks pending at the time

The [operator acceptance checklist](user-journey.md) covers each target separately. The October software review left real BLE and Wi-Fi behavior, camera files, FC communication, display and button behavior, settings retention across power loss, interrupted updates and bootloader rollback for physical tests.

Wi-Fi maintenance suspends FC and BLE tasks. A phone connected to the module cannot configure the FC or pair a camera in that mode. Betaflight setup uses a desktop USB connection. A Wi-Fi factory reset removes the credentials for the active network, so the same session cannot verify the next boot.

## Earlier checkpoints

### Interim review on 2026-10-25

This checkpoint preceded the final review above. Its open software items were the HTTP server and BOOT boundary tests, documentation and link checks, and a review of every acceptance criterion.

- The browser, Python CLI and Tk could remove pairings and request a factory reset. Each tool saved the job, read it back and requested a reboot. Wired sessions then checked that the job had cleared and storage was healthy. Tests interrupted each NVS commit and verified recovery after reboot, settings isolation and migration.
- The Python manager now passed the recording settings into reboot verification. A test exercised the real `Client` readback path. The maintenance guard also fixed inconsistent ARM state from separate atomic reads. It read ARM independently when no USER mode was configured. A known armed state, failsafe or stale data blocked `HELLO` and entry into maintenance.
- Wi-Fi transfer tests covered lost acknowledgements, identical retries, token renewal after reboot, cancellation and fingerprint verification. The SHA-256 fallback matched Node's implementation at padding boundaries and the maximum package size. Failed access point startup restored normal operation. Duplicate exit requests could not postpone a scheduled exit, and BOOT could not interrupt an update.
- Browser simulations passed for Web Serial, the 390-pixel Wi-Fi view and the Betaflight page. Tests retried a failed port open, blocked writes when the FC armed after preview, verified saved OSD positions and recovered from USB exceptions. Tk tests checked capability-based controls, cancelling a reset prompt and dispatching pairing removal. No physical port was opened.
- The native management, reset, camera, controller, Betaflight, LCD, recording and telemetry checks passed. The controller tests included failed STOP persistence, rejection of START after a failed clear and protection against stale manual sequence numbers. This run passed 25 Python tests, 23 Node tests and the Tk regression.
- C3 used `0x17ef50 / 0x1f0000` bytes and C6 used `0x1f1600 / 0x3f0000` bytes, leaving 23% and 51% free. The JavaScript loader checked the contents, hashes and ELF fingerprints of both `build-audit-*/rotorrec-*-update.zip` packages.

### Initial implementation

Recording feedback, the five control modes, independent start and stop options, delayed stops, rearm cancellation, manual override, persisted stops and v2 settings migration were in place. The three adapters supplied the telemetry described above. The OSD, LCD, LED, browser and Python manager handled invalid readings and recording risks. Four-row templates supported NVS storage and readback after saving and restarting.

At this point, management and NVS/OTA fault injection, 23 Python tests, 14 JavaScript tests and 11,966 Betaflight checks had passed. Native recording, telemetry and template tests passed, as did Tk tests for older firmware and reconnection. Web Serial simulations covered telemetry, saving, pairing, updates, cancellation and disconnect recovery. The browser checks still needed another run after template editing was added.

The telemetry builds used `0xdee10 / 0x1f0000` bytes on C3 and `0x13d960 / 0x3f0000` bytes on C6. Later OSD and setup changes required fresh builds and packages.

First-use guidance, preflight steps, diagnostic export and template editing were available. The separate Betaflight MSP tool for OSD placement still needed a full simulation and documentation review. Phone Wi-Fi, pairing removal, factory reset, the maintenance ARM guard and final integration checks were still open at this earlier checkpoint.

## Protocol references

- [Open GoPro BLE queries](https://gopro.github.io/OpenGoPro/docs/ble/query/) defined `0x13` with an empty ID list to read all available statuses and `0x12` to read settings 2 and 3. The review used the pinned [SDK status declarations](https://github.com/gopro/OpenGoPro/blob/0f963572611c4410a15678531e9681a6ff874edb/demos/python/sdk_wireless_camera_control/open_gopro/api/ble_statuses.py), [setting IDs](https://github.com/gopro/OpenGoPro/blob/0f963572611c4410a15678531e9681a6ff874edb/demos/python/sdk_wireless_camera_control/open_gopro/models/constants/settings.py) and [status IDs](https://github.com/gopro/OpenGoPro/blob/0f963572611c4410a15678531e9681a6ff874edb/demos/python/sdk_wireless_camera_control/open_gopro/models/constants/statuses.py). Dividing the reported KB by 1,024 gives the displayed MB value without implying byte-level precision.
- The [bundled DJI SDK](../components/dji_camera_sdk/protocol/dji_protocol_data_structures.h#L91) defines `camera_status_push_command_frame.temp_over`. Values 0, 1, 2 and 3 indicate normal temperature, a warning, recording blocked and shutdown imminent, respectively. The Action 2 adapter did not infer storage or temperature from unidentified bits.
- Betaflight's [OSD constants and position flags](https://github.com/betaflight/betaflight/blob/master/src/main/osd/osd.h) and [MSP handlers](https://github.com/betaflight/betaflight/blob/master/src/main/msp/msp.c) supplied the Custom Message indices 81–84, position and profile bits, and read, set and save commands. The desktop page rechecked ARM and FAILSAFE before each approved write. During normal operation the firmware read MSP state and wrote only temporary OSD text.
