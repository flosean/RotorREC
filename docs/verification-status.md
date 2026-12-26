# QuadREC verification status

Updated 2026-12-26. [QuadREC 1.5.2](https://github.com/flosean/QuadREC/releases/tag/v1.5.2) is a software-tested release. Hardware verification is incomplete.

## 2026-12-26 Release 1.5.2

Clean ESP-IDF v5.5.5 builds produced a 1,663,696-byte C3-Zero application and a 2,133,056-byte C6-LCD application. Each USB application matched its update ZIP byte for byte. The board configuration, partition table and flash arguments matched 1.5.1. The 1.5.0 and 1.5.1 web and Python updaters completed simulated transfers of both 1.5.2 images through the reboot request. All 82 Node tests passed against sites built with each of the 1.5.1 and 1.5.2 release asset sets. The Mini R1 and R4 builds were verified locally.

All seven [published release files](https://github.com/flosean/QuadREC/releases/tag/v1.5.2) were downloaded again after publication and matched the local files byte for byte. The verified SHA-256 values below refer to the application inside each USB and update ZIP. Check the ZIP itself against [SHA256SUMS.txt](https://github.com/flosean/QuadREC/releases/download/v1.5.2/SHA256SUMS.txt).

| Board | Application SHA-256 |
| --- | --- |
| C3-Zero | `52e8fb8cf669a2b53d8a4969beb3b72ae48ca260a22f18117fff2c883aadc46e` |
| C6-LCD | `be1d3943570f27ead227f539603ca86176dbdfb1106e802fe267072e6ce04039` |

The comparison starts from the local 1.5.1 development tree with the earlier GATT registration check and management changes already applied. These measurements cover individual stages. They cannot be added together to predict power-on time.

| Test | Before | After |
| --- | ---: | ---: |
| C3 application C recompilation, no cache | 3.709 s | 4.186 s |
| C3 application C recompilation, first cache fill | 3.709 s | 5.037 s |
| C3 application C recompilation, 33 cache hits | 3.709 s | 0.445 s |
| Saved DJI, GATT already registered at startup | 100 ms | 20 ms |
| DJI BLE open at 45 ms, handles ready at 117 ms | 200 ms | 120 ms |
| DJI BLE open at 701 ms, handles ready at 1,341 ms | 1,400 ms | 1,400 ms |
| GoPro setup through first valid status, immediately ready | 11 ms | 11 ms |
| GoPro setup through first valid status, one negative hardware reply | 513 ms | 113 ms |

Build times are local wall-clock medians of three runs on Windows with ESP-IDF 5.5.5, four workers and the C3-Zero compile commands for the 33 application and DJI C files. Each round used an empty ccache followed by an identical rebuild. CMake configuration, IDF libraries, linking and packaging are excluded. A normal Ninja build can already skip unchanged objects.

Camera times use scripted callbacks and virtual clocks. The GoPro test begins after BLE connection and uses 1 ms per queued event. The DJI link test ends at notification registration. The first targeted BLE scan can listen for the whole 50 ms interval instead of 30 ms, increasing radio activity until it finds the peer or times out. Later retries use the original window. Actual RF discovery, power draw, camera wake time and time to the first recorded frame remain unmeasured. For a bench comparison on the same board and camera, log `Camera ready to start recording` over repeated cold starts with an idle camera, the same profile and no maintenance session. This log samples eligibility every 50 ms. Confirm recording separately on the camera.

RV32 instruction traces from the four application ELFs gave the same counts for each fixed input. Building an empty MSPv2 command 101 request took 463 → 72 instructions. Parsing the captured 14-byte Action 2 DUML frame took 1,365 → 225, and a 128-byte test frame took 10,689 → 1,365. A service-only GoPro advertisement took 71 → 72. These are instructions executed in emulation. Flash wait states, radio time and RTOS scheduling require hardware measurement.

The four development builds retained byte-identical sdkconfig files, partition tables and flash arguments. Applications grew by 6,560 bytes on C3-Zero, 6,576 on Mini R1, 6,752 on Mini R4 and 6,368 on C6-LCD. All four fit their OTA slots and passed Python and browser-module package validation. Software checks passed for 21 native executables, 46 Python tests, one GUI test, 82 Node tests, Chrome and Edge simulations and additional GoPro and DJI BLE simulations. Storage faults, stale status, pairing rejection, interrupted links, rearming and cross-boot stop protection remain covered.

## 2026-12-26 Release 1.5.1

- Clean ESP-IDF v5.5.5 builds produced a 1,654,896-byte C3-Zero application and a 2,124,448-byte C6-LCD-1.47 application. Both use the same board configuration, flash arguments and partition table as RotorREC 1.5.0. The Mini R1 and R4 builds were checked locally.
- The Python and JavaScript clients from tag v1.5.0 loaded both QuadREC update ZIPs. Simulated transfers reproduced the full applications and requested verification of the new version and ELF fingerprint. The USB installers and update ZIPs carry identical applications for each board.
- All 21 native test programs, 46 Python tests and one Tk test passed. Tests cover the GoPro pairing name and packet lengths, Wi-Fi credentials and the original protocol identifiers. The 79 Node tests passed against both release sets. Chrome and Edge passed simulated USB, Wi-Fi and offline tests, including Betaflight APIs 1.47, 1.48 and 1.49.
- No hardware was flashed or flown. On the bench, check an upgrade from RotorREC, retained settings and camera pairings, the new Wi-Fi name with the saved password and a fresh GoPro pairing. Confirm recording and play back a test clip.

## 2026-12-26 Release 1.5.0

- The [release tag](https://github.com/flosean/QuadREC/tree/v1.5.0) points to `3b7e43d90f688c0e45429459dc5876f5f0d2c1e0`. The sizes and SHA-256 digests of all seven GitHub assets matched the local originals. The downloaded files were byte-for-byte identical and passed package verification again.
- Clean ESP-IDF v5.5.5 builds produced a 1,654,960-byte C3-Zero application and a 2,124,512-byte C6-LCD-1.47 application. Both identify as 1.5.0. Their board configurations, partition tables and flash arguments match 1.4.1.
- Python and JavaScript read the same update manifests. Both USB installers contain exactly the same applications as the corresponding update ZIPs. All eight embedded web files match the source on both boards. Package checks also covered SHA-256, bootloaders, OTA data, flash offsets, the offline pages and license notices.
- All 21 native programs, 46 Python tests, one Tk test and 79 Node tests passed. The installer tests used the 1.5.0 release packages. Chrome and Edge passed simulated USB and Wi-Fi sessions. Both browsers also passed the offline USB tests and the offline Betaflight setup tests for MSP APIs 1.47, 1.48 and 1.49.
- Browser checks covered 108 views across widths from 320 to 1280 pixels, including light and dark themes. No horizontal overflow, clipped controls or missing form labels were detected.
- No release image was flashed or flown. Verify the Wi-Fi interface on a phone, USB passthrough, camera pairing and OSD placement on the bench. Check the recording indicator and play back a test clip before flight.

## 2026-12-26 Release 1.4.1

- The [release tag](https://github.com/flosean/QuadREC/tree/v1.4.1) points to `de3bc35986759eb2c6ed56f0ac42c102aa0f4d75`. All seven GitHub assets matched the local sizes and SHA-256 digests. The downloaded files were byte-for-byte identical and passed the package checks again.

- Clean ESP-IDF v5.5.5 builds produced a 1,635,792-byte C3-Zero application and a 2,105,360-byte C6-LCD-1.47 application. Both identify as 1.4.1. The board configurations, partition tables and flash arguments match 1.4.0. The Mini R1 and R4 builds remain local tests.
- Python and JavaScript readers agreed on both update manifests. Both USB installers contain the same application bytes as the corresponding update ZIP. The six archives passed SHA-256 checks. Verification also covered bootloaders, OTA data, flash offsets, embedded web files and notices.
- All 21 native programs and 46 Python tests passed again. All 78 Node tests passed using the 1.4.1 release files with a local build of the hosted installer. The offline configurator matched the browser-tested pages.
- No release image was flashed or flown. The hardware checks below remain open.

## 1.4.1 local development builds

- The [UART simulation](../tests/uart_direction_test.c) covers three board pin pairs in both directions, both-high ties, conflicts, missing power, stuck-low lines and failed pulls. [Management tests](../tests/management_test.c) cover unsupported values, blocked writes, commit failure, separate active and saved settings, simulated restarts and restoration of Auto via Wi-Fi.
- The [DJI controller](../tests/camera_controller_test.c) and [R SDK adapter](../tests/dji_rs_sdk_test.c) tests cover a connected but silent camera, unsuccessful subscription writes, delayed reports, disconnect failure and reconnect cooldown. Fresh status can end recovery during setup. No shutter is used to test the connection. Wake cases include already awake, advertising failure, continued sleep, missing status and an earlier timeout preserved after recovery.
- All 21 native programs, 46 Python tests, one Tk test and 78 Node tests passed. Installer tests used existing 1.4.0 release assets. Chrome and Edge each passed 109 simulated USB checks on the source and offline pages, 93 Wi-Fi checks on the source page and 28 setup checks per Betaflight API (1.47, 1.48, 1.49) on both page types. Additional local simulations passed 47 GoPro, 46 DJI GATT and 28 DJI scan cases.
- ESP-IDF v5.5.5 built C3-Zero (1,635,792 bytes), C6-LCD-1.47 (2,105,360 bytes), Mini R1 (1,635,808 bytes) and Mini R4 (1,632,000 bytes). The Python and JavaScript update readers verified the four local 1.4.1 test packages against the compiled images. Embedded configuration pages and scripts matched the source files.
- No hardware was flashed. Bench checks still needed include fixed direction with actual FC pull-ups, cold boot and Wi-Fi recovery, DJI radio timing and camera status loss during recording. Check the camera display and saved clips on each model.

## 2026-12-26 Release 1.4.0

- The [release tag](https://github.com/flosean/QuadREC/tree/v1.4.0) points to `9750d516dabfbd06f49eecd221be6957a27687cf`. All seven GitHub assets matched the local sizes and SHA-256 digests. The downloaded archives passed a second round of package validation.
- Clean ESP-IDF v5.5.5 builds produced a 1,629,616-byte C3-Zero application and a 2,099,168-byte C6-LCD-1.47 application. Both identify as 1.4.0. The board configurations match 1.3.0. Mini R1 and R4 were checked separately and remain test builds.
- The Python and browser update readers agreed on each manifest. Checks covered the flash arguments, partitions, image digests, embedded web files and matching application bytes in the USB and update ZIPs. All six archives passed SHA-256 verification.
- All 21 native programs, 45 Python tests and the Tk test passed. The 77 Node tests passed with both 1.3.0 and 1.4.0 firmware assets. Chrome and Edge each passed 102 simulated USB checks on source and offline pages, 87 source Wi-Fi checks and 28 setup checks per supported MSP API on each page type.
- No release image was flashed or flown. Bench checks remain open for the complete recording cycle, physical UART detection, battery changes, DJI wake, Nano timing and update recovery.

## 2026-12-26 Pilot diagnostics and Nano timing

The following development tests used builds labeled 1.3.0 before the version bump. The changes first ship in 1.4.0. Earlier entries describe the releases and hosted pages available at the time of testing.

- [Flight control simulations](../tests/uart_direction_test.c) checked the initial high USER switch, a delayed camera, refused requests and automatic retries in both UART orientations on three pin pairs. The [management tests](../tests/management_test.c) checked independent stop, blocked start and recording observations, FC loss, failsafe, Link Pause, stale camera state, restart and Wi-Fi. The diagnostics command is read-only and requested only when the module advertises support.
- [Nano tests](../tests/dji_nano_test.c) passed with fragmented, synthetic 02/80 frames, nonzero adjacent bytes, 255 and 256 seconds, unknown values, saving, expiration and a reconnect during recording. The simulated transport rejects wake commands. [Hardware comparison](osmo-nano.md#timer-verification) remains open. No synchronized Nano capture and display readings were available. The 16-bit interpretation and manual wake are unchanged.
- All 21 native programs, 45 Python tests, one Tk test and 77 Node tests passed. Local simulations also passed 47 GoPro, 46 DJI GATT and 28 DJI scan cases. Chrome and Edge each passed 102 simulated USB checks on source and offline pages, 87 source Wi-Fi checks and 28 setup checks per Betaflight API (1.47, 1.48 and 1.49) on both page types.
- ESP-IDF built C3-Zero (1,629,616 bytes), C6-LCD-1.47 (2,099,168 bytes), Mini R1 (1,629,632 bytes) and Mini R4 (1,625,824 bytes). All four test packages passed manifest validation, image readback and comparison with the embedded web assets. No board was flashed.

## 2026-12-26 DJI R SDK startup wake

[Targeted wake](camera-settings.md#dji-r-sdk-startup-wake) is experimental and off by default. These local builds report 1.3.0 and include the battery changes below. The published 1.3.0 release lacks both changes.

- The [radio test](../tests/dji_wake_test.c) runs the real broadcast code against simulated Bluetooth callbacks and time. It checks the reversed target bytes, two seconds on air, clock wrap, cancellation, rejected commands, delayed start and repeated stop failures. The [worker test](../tests/camera_controller_test.c) covers permission, timing, explicit sleep, stale status, recording, disconnects and management. The [management test](../tests/management_test.c) exercises the device protocol, target changes and storage errors.
- All 21 native test programs, 44 Python tests, one Tk test and 76 Node tests passed. Additional local simulations passed 47 GoPro cases, 46 DJI GATT cases and 28 DJI scan cases. The five extra scan cases covered a different nearby camera, the same address with a different type, a connection failure after seeing the target, and scan start and stop errors.
- Chrome and Edge each passed 99 simulated USB checks on both source and offline pages and 84 source Wi-Fi checks. Each also passed 28 Betaflight setup checks per API (1.47, 1.48 and 1.49) on both page types.
- ESP-IDF built C3-Zero (1,624,640 bytes), C6-LCD-1.47 (2,094,192 bytes), Mini R1 (1,624,640 bytes) and Mini R4 (1,620,784 bytes). All four update ZIPs passed manager readback, manifest and byte checks. The embedded Device page, app and protocol matched the source files.

Hardware acceptance remains open. With props removed, pair one of two similar cameras, enable wake and confirm that only the chosen camera wakes after a short sleep. Repeat with the target absent, already recording, asleep over 30 minutes, and after replacing the target. Check actual radio timing and startup latency. Confirm that no shutter command precedes valid status, that the OSD agrees with the camera and that a previous boot's pending stop cannot stop a new clip. Repeat for each camera firmware and board before claiming support.

## 2026-12-26 Battery changes and rearming

These local builds still report 1.3.0. The published 1.3.0 release predates [the restart reminder](camera-settings.md#changing-batteries).

- Before the fix, the [bridge test](../tests/uart_direction_test.c) issued STOP on a recording after a simulated reboot with a saved stop. A separate test reproduced an old countdown stopping a later clip after a standby report. Both regressions now pass.
- The bridge ran against simulated UART, MSP, saved state, camera and time. It sent `!REC STILL ON` without operating the shutter in USER, ARM, Button and Combi for GoPro, DJI R SDK, Action 2 and Nano. Additional checks covered a second restart, late camera availability, a camera already in standby, and armed startup. The [management tests](../tests/management_test.c) exercise storage and failures separately.
- The [automation test](../tests/recording_automation_test.c) passed 96 combinations of four camera protocols, ARM and Combi, four delays (0, 2, 5 and 30 seconds) and three rearm timings (1 ms before, at, and 1 ms after expiry). These are policy input timestamps. If a STOP was already sent, a new START can follow confirmed standby. The camera may create two files.
- All 20 native test programs, 43 Python tests, one Tk test and 75 Node tests passed. Additional local simulations passed 47 GoPro, 46 DJI GATT and 23 DJI scan cases. Chrome and Edge each passed 92 USB checks on both source and offline pages, 77 source Wi-Fi checks and 28 setup checks per API (1.47, 1.48 and 1.49) on both page types. The OSD checks included a custom first line.
- ESP-IDF built C3-Zero (1,618,672 bytes), C6-LCD-1.47 (2,088,224 bytes), Mini R1 (1,618,864 bytes) and Mini R4 (1,614,976 bytes). Each test update ZIP passed manager readback, manifest validation and byte comparison to the image.

**Hardware acceptance remains open.** No device was flashed. With propellers removed, check each camera and firmware combination on the bench. Compare continuous power and complete module power loss during the delay. Try both an uninterrupted clip and a new clip started on the camera while the module is off. Verify the reminder in the goggles, manual stop, rearm and the next disarm. Compare the camera's playable files with the flight controller and command timeline.

## 2026-12-26 Local UART direction detection

These are local test builds, still labeled 1.3.0. Published v1.3.0 uses fixed signal roles. See [automatic UART direction](betaflight-setup.md#automatic-uart-direction) for the wiring, diagnostic labels and limits.

- The native [UART test](../tests/uart_direction_test.c) runs the bridge task and actual MSP and management packet codecs against simulated GPIO, time, UART, FC and camera behavior. It covers both orientations on pairs 0/1, 18/19 and 21/20, APIs 1.47–1.49, delayed power, status loss and recovery, high-at-boot USER, failsafe, recording, OSD, invalid identity, CRC errors, clock wrap, noisy inputs, a stuck line and GPIO failures. The test rejects any attempted TX on the modeled peer TX.
- The first timing sweep caught a partial HELLO lost at the end of a receive window. After allowing up to 60 ms for a partial frame to finish, all 540 simulated alignments passed (90 offsets × 2 orientations × 3 pin pairs). Checks also covered malformed HELLO, an unrelated command, suppression of MSP during maintenance and resuming through a new FC handshake.
- All 20 native programs, 43 Python tests, one Tk test and 75 Node tests passed. No Node tests were skipped. Chrome and Edge each passed 91 USB checks on source and offline pages, 76 source Wi-Fi checks and 28 Betaflight checks per API on both page types. The 360 OSD comparisons and separate simulations of 47 GoPro, 46 DJI GATT and 23 DJI scan cases passed.
- ESP-IDF built C3-Zero (1,618,400 bytes), C6-LCD-1.47 (2,087,808 bytes), Mini R1 (1,618,416 bytes) and Mini R4 (1,614,528 bytes). C3-Zero and C6 passed flash layout, ELF, image digest, embedded asset and simulated Python and browser update checks. Installer simulations used the published v1.3.0 fixtures.

**Hardware acceptance is open.** No board was flashed. The virtual pull model does not establish actual GPIO voltage thresholds, electrical contention, reset behavior or timing. Check cold boot with both power orders, including a board with [RX pull-up enabled in Betaflight](https://github.com/betaflight/betaflight/blob/2026.12.2/src/platform/common/stm32/serial_uart_hw.c#L225-L236). Use a protected bench fixture with the propellers removed. Monitor both lines through ROM startup, application startup and direction selection. Check repeated standalone boots without a host, passthrough, exit, reconnect, OSD, recording and update recovery. An ambiguous pair may stay in receive-only mode indefinitely without management traffic. Successful USB communication alone cannot establish flight readiness.

## 2026-12-26 Local AUX switch detection

The [desktop detector](../tools/web-configurator/README.md#find-the-recording-switch) runs against the FC USB port, independently of the OSD editor. The current offline ZIP includes it. The published v1.3.0 ZIP predates it. No module firmware update is required.

- All 75 Node tests passed with no skips. Tests checked channel offsets and byte order, reversed and middle positions, jitter, conflicting ranges and linked modes, missing USER IDs, actual USER transitions, malformed data and cancellation. Every suggested range in a 750–2250 µs sweep at 10 µs intervals included ON and excluded OFF.
- Chrome and Edge each passed 28 Betaflight checks per API (1.47, 1.48, 1.49) on both source and offline pages. The simulated 1.49 FC placed USER1 after the first 32 modes. Tests covered AUX detection without reading OSD settings, an ARM assignment, receiver loss, concurrent channels, retained drafts, unplug and reconnect. The detector sent only reads. The existing OSD editor still required explicit confirmation to write.
- Chrome tested the locally staged site at 320, 390, 720 and 1360 px. Simulated AUX2 verified USER1, reversed AUX3 suggested USER2 at 900–1300 µs and a reserved channel required review. A stationary receiver timed out after 20 seconds. The test captured only MSP commands 1, 2, 34, 101, 105, 119 and 238 during detection.
- All 19 native programs, 43 Python tests, one Tk test and 360 native versus browser OSD comparisons passed. Both browsers passed 90 USB checks on each page type, 75 source Wi-Fi checks and simulated installs and upgrades using the published installer assets. Separate local simulations passed 47 GoPro scenarios, 46 DJI GATT scenarios and 23 DJI scan scenarios.
- Local C3 (1,615,728 bytes) and C6 (2,085,104 bytes) builds passed flash layout, ELF, image digest, embedded asset and simulated update checks. The firmware contains the shared configurator styling and navigation changes. AUX detection runs on the desktop.

Physical acceptance remains open. With propellers removed and the FC disarmed, compare both switch positions with the Betaflight Receiver tab, check the intended mode in Modes and repeat detection after saving. Check real radio mixes, PINIO use, a separate GoPro HiLight switch and receiver loss. Verify recording and stopping with the actual camera. No flight controller or camera was used in the automated tests.

## 2026-12-26 Local storage checks before recording

These test builds retain version 1.3.0. Published v1.3.0 lacks the new [storage checks](camera-settings.md#storage-checks-before-recording).

- The original DJI R SDK callback simulation sent one START for each zero-capacity case before the fix. It now sends zero with the low-time threshold disabled or set to 60 seconds. With 128000 MB or an unsupported capacity field and a valid video state, it still sends one. These counts measure writes to a simulated transport.
- The 19 native programs, 43 Python tests, one Tk test and 68 Node tests passed with zero Node skips. Coverage included both GoPro status formats, a current versus historical speed error, Action 2 mode switching and storage timeouts, Nano status changes after enqueue, USER and ARM recovery, blocked button presses, delayed STOP, LCD and custom OSD alerts. All 360 native and browser OSD comparisons passed.
- Separate local Bluetooth simulations passed 47 GoPro scenarios (337 scripted writes), 46 DJI GATT scenarios and 23 DJI scan scenarios. Seven GoPro cases injected storage faults after enqueue and before the shutter write, then tested recovery and stopping with a full card.
- Chrome and Edge each passed 90 USB checks on both source and offline pages, 75 source Wi-Fi checks and 17 Betaflight setup checks per API (1.47, 1.48, 1.49) on both page types. USB install and FC upgrade simulations used published v1.3.0 installer assets.
- Local ESP-IDF images passed flash layout, ELF fingerprint, image digest, eight embedded asset and simulated Python and web update checks. C3-Zero used 1,615,440 bytes (20% slot space free). C6-LCD-1.47 used 2,084,816 bytes (50% free).

Physical acceptance remains open. Start with HERO11/13, Action 2 and Action 4/5 Pro. Log firmware versions and raw status during cold start, missing or full media, media changes in standby, recovery and reconnect. Check for transient zero readings and measure added start latency. Check that a recording can be stopped with a storage warning and verify playback after 20 start/stop cycles per camera. Confirm the OSD and control switch against a real flight controller. No device was flashed in this run.

## 2026-12-26 Local specific camera pairing

These test images still identify as 1.3.0. Published v1.3.0 lacks the picker. Use [the USB instructions](passthrough.md#choose-a-specific-camera) with matching local builds.

- All 19 native test programs, 42 Python tests, one Tk GUI test and 68 Node tests passed. No Node tests were skipped. The 360 native and browser OSD comparisons also passed.
- Simulated scans covered duplicates, identical names, address types, a weaker selected camera, malformed data, a full list, cancellation while scanning, expiry, timer wrap, stale requests and a repeated command. The management tests checked Wi-Fi, Link Pause, recording and busy states. Session tests covered Action 2 approval followed by fresh status, legacy profile reads and failed commits, R SDK peer mismatch and missing status, and Nano rejection, write failure and reconnect.
- Separate local Bluetooth simulations passed 40 GoPro sessions with 260 scripted writes, 46 DJI GATT scenarios and 22 prior DJI scan scenarios plus a scan and explicit selection by address and type. The GoPro tests included legacy profile loading, an unexpected peer, a failed commit and replacement after live status.
- Chrome and Edge each passed 87 USB checks on both source and offline pages, 72 source Wi-Fi checks and 17 Betaflight OSD setup checks per API (1.47, 1.48, 1.49) on both page types. The picker fit 320, 390, 720 and 1360 px. An old READY status did not mask failed verification or storage errors. Installer simulations used the published v1.3.0 assets.
- ESP-IDF built C3-Zero (1,613,136 bytes, 21% slot space free) and C6-LCD-1.47 (2,082,208 bytes, 50% free). Flash layouts, ELF fingerprints, image digests and all eight embedded assets matched. Python and browser readers simulated both local update transfers.

Physical acceptance remains open. For each board and protocol, test with two real cameras, choose the weaker peer and verify the prompt, status, recording and restart on that camera only. Repeat with cancellation, denial and a missing peer. Verify the prior target after a failed attempt and inspect GoPro bond behavior. Test interrupted storage on a recovery bench. The simulated commit failures do not establish behavior during physical power loss. Downgrading may restore a previous Action 2 or GoPro profile because older firmware reads the legacy keys.

## 2026-12-26 Local OSD preview and control history

The local builds include the earlier USER stop and Betaflight changes. They still identify as 1.3.0 and are separate from the published release.

- Compared the browser preview with the compiled C OSD formatter for four camera protocols, nine scenarios, two line counts and five layouts. All 360 synthesized cases matched, including line 1 priority, clipped templates and unknown fields.
- All 18 native test programs, 39 Python tests, one Tk test and 67 Node tests passed with no Node skips. History tests covered missing data, switch initialization, failsafe, interrupted MSP, an unconfirmed stop, camera recovery, pairing rejection, lost and rejected OSD replies, a restart and a long telemetry frame with escaped labels. Recording diagnostic history caused no NVS commits.
- Chrome and Edge each passed 76 USB checks on source and offline pages, 72 Wi-Fi checks on source and 17 OSD placement checks per API (1.47, 1.48, 1.49) on both page types. Chrome exported the simulated issue and FC age in JSON. The OSD and history pages fit 320, 390, 720, 1040 and 1360 px widths. Simulated installer tests used the published assets.
- Both local ESP-IDF builds passed. C3-Zero used 1,602,528 bytes with 21% slot space free. C6-LCD-1.47 used 2,071,648 bytes with 50% free. Both package readers verified the new images and completed simulated transfers. All eight embedded assets matched the source.

**Bench checks remain open.** Check real camera status transitions against the goggles and preview. With propellers removed, confirm an actual FC snapshot survives entry into USB setup and check the ages and camera response after recovery. Export before power-cycling and confirm a new boot clears the history.

## 2026-12-26 Betaflight 2026.12.2 desktop OSD compatibility

The desktop tool now accepts MSP API 1.49 alongside 1.47 and 1.48. The original v1.3.0 download and the hosted site have not been replaced. Both local firmware images remained byte-for-byte unchanged from the passthrough and USER stop checks below.

- Checked the [2026.12.2 API number](https://github.com/betaflight/betaflight/blob/2026.12.2/src/main/msp/msp_protocol.h#L61-L62), [Custom Message indices](https://github.com/betaflight/betaflight/blob/2026.12.2/src/main/osd/osd.h#L132-L246), [OSD reply](https://github.com/betaflight/betaflight/blob/2026.12.2/src/main/msp/msp.c#L1107-L1166), [position writes](https://github.com/betaflight/betaflight/blob/2026.12.2/src/main/msp/msp.c#L4975-L4988) and [EEPROM save](https://github.com/betaflight/betaflight/blob/2026.12.2/src/main/msp/msp.c#L3836-L3854). Compared the 2025.12 and 2026.6 maintenance branches for older layouts.
- Both 1.49 cases reproduced the version rejection before the fix. Synthetic USB replies with 86 items on 1.47, 98 on 1.48, and 88 or 99 on 1.49 passed after the fix. Tests check HD coordinates, all three profiles, writes only to items 81–84, one save and readback. Mismatches before saving suppress the save. Mismatches after saving report an uncertain result.
- All 64 Node tests passed with zero skips. All 18 native programs, 38 Python tests and one Tk test passed. The C3 and C6 incremental builds passed.
- Chrome and Edge each passed 17 simulated OSD checks per API on both source and offline pages, 60 USB checks on each and 56 Wi-Fi checks on source. Both browsers passed simulated C3/C6 installation and C3 update using local copies of the published assets. The OSD module in the generated ZIP and staged site matched the source.

**Physical verification remains open.** With propellers removed and the FC disarmed, check a real 2026.12.2 FC over USB. Confirm USER mappings, apply a two-line or four-line layout, power-cycle, read back the positions and verify the live display in goggles. Repeat on an older FC to check backward compatibility.

## 2026-12-26 Local passthrough and USER stop fixes

These local test builds retain the 1.3.0 version string. The published images and hosted configurator are unchanged.

- Both managers passed the same 20 CLI cases in `tests/uart_cases.json`. Checks cover legacy and named UARTs, MSP slot lookup, ambiguous selections, and missing or conflicting baud information. The tests compare every command sent to the simulated FC.
- The original offline USER stop reproduction now returns STOP after 200 ms of valid inactive input following MSP loss or failsafe. The 11 scenarios in `tests/recording_automation_test.c` also check cancellation, short inputs, busy cameras and stale status. The camera controller rejected requests from an earlier pairing session.
- All 18 native test programs, 38 Python tests, one Tk GUI test and 58 Node tests passed. Chrome and Edge each passed 60 USB, 56 Wi-Fi and 17 Betaflight setup checks against the source. Each also passed 60 USB and 17 setup checks on the offline bundle. The simulated online installer used the published 1.3.0 assets.
- Both local builds passed flash layout, image digest, ELF fingerprint and eight embedded web asset checks. The Python and web clients each read both new update ZIPs and sent the complete image to a simulated receiver. C3-Zero used 1,592,688 bytes with 22% of its slot free. C6-LCD-1.47 used 2,061,824 bytes with 50% free.

**Bench checks remain open.** Confirm passthrough with a real FC and its wired UART. While recording, disconnect the camera, switch USER off for at least 200 ms, then interrupt the FC link. Restore both links in either order and verify the saved clip. Repeat with USER back on before FC recovery and check that recording continues. Separately power-cycle RotorREC with a saved stop to verify restoration. A restored stop follows the existing restart policy. A high switch at boot alone does not cancel it.

## 2026-12-20 RotorREC 1.3.0 release

The C3 and C6 builds used ESP-IDF v5.5.5, fresh build directories and the documented board defaults. These hashes identify the application binaries. For the six ZIP files, use [SHA256SUMS.txt](https://github.com/flosean/QuadREC/releases/download/v1.3.0/SHA256SUMS.txt). See the [setup review](setup-review.md) for design decisions and remaining checks.

| Board | Application size | Free slot space | Application SHA-256 |
| --- | ---: | ---: | --- |
| C3-Zero | 1,590,000 bytes | 22% | `4dc9561d1a2d86138d03af82c3702fa59f4c302afc3e777784619505c6de143d` |
| C6-LCD-1.47 | 2,059,120 bytes | 50% | `f54bd2b4ba1ddce7d4c514e097e048a84547f9f9c7931ec34a4761ea5e0d6f6c` |

- Both the Python manager and the browser package reader verified each board's update ZIP. Each USB installer's application matched the update image. The bootloader, flash arguments, chip identifiers, partition layout and initial OTA data passed offline checks.
- All eight embedded web assets matched the source in both applications. The standalone HTML files matched the offline ZIP. Chrome and Edge each passed 59 USB and 17 Betaflight simulated checks on the bundled desktop pages and the local copy of the published website.
- All 18 native test programs, 37 Python manager tests, one hidden Tk regression and 33 Node tests passed. Native checks include a failed STOP followed by a new USER edge, Action 2 handoff and task allocation failure, DJI target storage failures and Wi-Fi exit retries. GoPro worker behavior still requires a bench check.
- Chrome simulations passed 59 USB, 56 Wi-Fi and 17 Betaflight UI checks. These include navigating with drafts, displaying a pairing code across pages and returning to an active firmware update to cancel it. The source page fit 320, 390, 768 and 1360 pixel viewports. Both standalone pages loaded from disk in Chrome and Edge with Web Serial available. The main page also passed back and forward navigation checks. Picker cancellation was simulated and no physical port was opened.

**The 1.3.0 images have not been flashed or flight-tested.** Verify pairing, recording and playback, stop recovery, the live OSD, physical USB passthrough, Wi-Fi maintenance and rollback on the bench. Earlier hardware observations below apply only to the builds identified there.

## 2026-12-16 RotorREC 1.2.0 release

The release images were built from fresh build directories with ESP-IDF v5.5.5 and the published board defaults. Use the [package guide](build-and-flash.md#release-packages) to select the correct installation method. The hashes below identify the application binaries inside the packages. For downloaded ZIP files, use [SHA256SUMS.txt](https://github.com/flosean/QuadREC/releases/download/v1.2.0/SHA256SUMS.txt).

| Board | Application size in bytes | Application SHA-256 |
| --- | --- | --- |
| C3-Zero | 1,556,624 | `8d7daa73cbf5c87fb336b6fbf222e6e3d7381366b23dc608f194e9d168c71d76` |
| C6-LCD-1.47 | 2,025,808 | `094cc1b23bb8277a09b0420cb78041e343c3609328d2416df7ddc6bb2024d9c4` |

- All 18 native test programs, 36 Python tests, one Tk test and 28 Node tests passed. The browser checks below used the same web assets embedded in the release.
- Both package readers verified the board, version, image length, SHA-256 and ELF fingerprint. The USB application matched the update image byte for byte on each board.
- Offline checks covered the bootloader, partition table, initial OTA data, flash ranges and the NVS gap. esptool 4.12.0 read both USB argument files without connecting to hardware.

The release binaries have not been flashed or flight-tested. Earlier Action 2 results describe the specific development build below. Camera recording and playback, physical passthrough, OSD behavior, interrupted updates and rollback still need bench verification on the release builds.

## 2026-12-16 English documentation and configurator

The [setup guide](user-journey.md), camera guides, development records, [web configurator](../tools/web-configurator/README.md) and Betaflight OSD tool now use English. A scan of all 172 tracked files found no remaining Chinese text. All local Markdown links and heading references resolved.

- All 18 native test programs, 36 Python tests, one Tk test and 28 Node tests passed.
- Chrome passed 38 simulated Web Serial checks, 37 Wi-Fi checks and 9 Betaflight OSD checks. At 390 px, the GoPro pairing warning fit without horizontal scrolling in both connection modes.
- ESP-IDF v5.5.5 built the C3-Zero image (1,556,624 bytes) and C6-LCD-1.47 image (2,025,808 bytes). All seven embedded web assets matched their source files byte for byte.

No device was flashed or tested during this update. Existing installations keep their embedded Wi-Fi page until the module firmware is updated.

## 2026-12-12 Action 2 telemetry and recording guards

The C6-LCD-1.47 received the [Action 2 update](action2.md) over USB. Only the active application at `0x20000` was written. Flash verification passed. The final C6 image SHA-256 is `7d8aad1cdf93fe08e7504c037ba3e65c942fab0eb760eb18a4dc397b2b37be3a`.

- The saved pairing was accepted on both restarts. On the final boot the controller reported a restored session after 5.05 s and all new standby fields by 6.96 s.
- The camera reported idle (`02/70 = 01`), video, 4K60 4:3 (format bytes `41 06`), 18,445 MB free of 22,817 MB and 1,222 seconds remaining. The same values were visible just before and after the final flash.
- A sample 23 s after the final boot showed 82%, 4,093 mV and 45.5 °C at the battery. Current stayed at zero despite a falling percentage. Treat the current field as experimental. These are camera reports without independent calibration.
- No shutter or mode change was requested on the connected camera. The latest recording cycle, saved clip playback, photo-to-video switch, deliberate link loss, LCD appearance and in-goggle OSD still need physical tests. UART1 had no MSP session during this run.

All 18 native test programs passed, including simulated DUML replies, readback timeouts, failed writes, start confirmation and STOP. The 36 Python tests, one hidden Tk test, 28 Node tests and Chrome simulations (38 Web Serial, 36 Wi-Fi, nine Betaflight) passed. ESP-IDF 5.5.5 built C3-Zero and C6 images of 1,554,448 and 2,023,632 bytes respectively. Python and web readers verified both OTA packages. The C3-Zero was not flashed.

## 2026-12-12 Software cleanup

The [architecture overview](architecture.md) describes the four camera adapters and shared recording, OSD and management paths. The source count fell from 15,074 to 10,981 lines across C, headers, Python, PowerShell, MJS, HTML and CSS in `main`, `components` and `tools`, including comments. The baseline is the working tree with Nano and two-byte GoPro support immediately before cleanup. Tests and documentation are excluded.

- The 17 native programs passed, including 12,766 Betaflight checks, DJI packet and pairing tests, GoPro ID widths, LCD hints, management fault injection and BOOT timing.
- The 33 Python manager tests, hidden Tk regression and 27 Node tests passed. Chrome with simulated devices passed 32 Web Serial, 30 mobile Wi-Fi and nine Betaflight OSD checks.
- Additional local simulations exercised 37 GoPro sessions, 46 DJI GATT scenarios and 22 DJI scanning scenarios. They included late subscription replies, scan start and stop failures, and multiple nearby Nano cameras. These local harnesses run separately from the checked-in suites.

ESP-IDF 5.5.5 application image sizes in bytes, measured before ZIP compression

| Board | Before cleanup | After cleanup | Reduction |
| --- | ---: | ---: | ---: |
| C3-Zero | 1,584,992 | 1,547,360 | 37,632 |
| C6-LCD-1.47 | 2,053,824 | 2,016,464 | 37,360 |

Python and web package readers verified both OTA packages. No board was flashed. The bench checks still include pairing and reconnect after subscription failures, playable recordings on each adapter, physical LED/LCD and FC OSD behavior, and OTA rollback after power loss.

## 2026-12-12 Open GoPro two-byte ID support

The [GoPro adapter](gopro.md#automatic-id-width-selection) passed the protocol suite for capability parsing, both query widths, flatmode guards, high IDs, format decoding and keepalive acknowledgements. A local test harness exercised the session functions with 37 simulated GATT scenarios and checked 245 writes. It covered reconnects, missing and malformed replies, failed writes, compact status fallback and explicit keepalive rejection. The four native test scripts and 30 Python manager tests passed.

ESP-IDF 5.5.5 built C3-Zero and C6. Python and Web Configurator package readers verified each OTA archive. No device was flashed. Mission hardware still needs pairing, flatmode and preset-group captures, keepalive acknowledgement checks, reconnects and recorded-file verification. The [GoPro bench checklist](gopro.md#verification) also covers regression on a one-byte camera.

## 2026-12-12 Osmo Nano experimental adapter

The [Nano bench checklist](osmo-nano.md) remains open. Host tests use simulated BLE, storage and time. They cover advertisement layouts, approval and rejection, profile reuse, reconnection during REC, fragment assembly, metadata, delayed confirmation, storage-full and mode guards. The four native suites passed, along with 30 manager tests, the Tk regression, 26 Node tests and simulated Serial and Wi-Fi setup. Python and browser package readers verified the ESP-IDF 5.5.5 OTA archives. No physical device was flashed or tested.

## 2026-12-12 GoPro and DJI software checks

The four native test scripts passed, including 12,686 Betaflight checks. The Python manager passed 27 tests plus its separate Tk regression. Node passed 25 tests. Headless Chrome passed the simulated Web Serial and Wi-Fi configurator flows.

ESP-IDF builds for C3-Zero and C6 passed. Both the Python and browser package readers verified the board-specific OTA archives. These checks do not exercise BLE hardware, confirm markers in a saved video, or test physical wake and reconnect. No device was flashed.

## 2026-10-25 recording and setup software completion

The four requested areas (recording failure feedback, ARM/stop delay, camera telemetry/warnings, setup convenience) passed the [eight-part completion audit](recording-completion-plan.md). This includes the phone Wi-Fi interface and update path, OSD templates, separate desktop BF OSD placement, diagnostics, pairing removal and factory reset. No physical serial port, camera or FC was accessed. Historical results below are not substitutes for this version's hardware acceptance.

- Native management/reset/Wi-Fi-server/BOOT tests pass, including storage/OTA failures, every reset commit boundary, malformed HTTP frames, token/origin checks, timeouts, startup failures, idle exit and release-only button thresholds. A failed STOP save remains visible after reading the old value, until a successful save.
- Betaflight reports 11,966 checks (assertions, not independent scenarios); LCD, recording feedback, automation and telemetry suites also pass. Actual DJI callbacks/handshake/DUML/controller and GoPro protocol suites pass with simulated transports.
- Python 25 tests, Node 24 tests (17 manager, 7 BF setup), and the Tk GUI regression pass. The actual Web Serial and 390px Wi-Fi interface simulations each pass 18 checks; BF UI passes 9, including ARM after preview and USB exception recovery. These do not exercise actual RF or hardware drivers.
- ESP-IDF 5.5.5 builds pass after the final firmware changes. C3 app: 1,568,624 / 2,031,616 bytes; C6: 2,037,264 / 4,128,768 bytes. Slot space remains 23% / 51%; this is not a runtime heap measurement.
- `build-audit-c3/rotorrec-c3-update.zip` and `build-audit-c6/rotorrec-c6-update.zip` were regenerated and loaded by both real Python and JavaScript package readers. Manifest, image bytes, board, size, SHA-256 and ELF fingerprint agree. Packages are local and unflashed.
- Current user-flow, camera, GoPro, Betaflight and maintenance documents have been reconciled with implementation. Local Markdown links and `git diff --check` pass. No commit, push or release publication was performed.

| Final app | SHA-256 | ELF fingerprint |
| --- | --- | --- |
| C3 | `5c93da31bf723c9346c588e7e2790055b30b2dd313497dbf85dcdcc31b5aef78` | `32758f5b1df16f8b4697f61d31ae83a5de82a4e35e83c930c14cec413c1938e6` |
| C6 | `1ba6796ec8d095b681a128f644cbf30de7d711a77ae52217b26da10ad9072494` | `5cd7d88bf46621050cd2c6bfc1aecf85a56771b832fd1ddebe4494510a7eb0c5` |

Remaining physical acceptance: exact camera/firmware compatibility, real radio timing and phone browser behavior on the AP, recording files, FC passthrough recovery, OSD/LCD/LED appearance, runtime heap, power-loss persistence and bootloader rollback on both boards. The user requested software-only completion while hardware is unavailable. Wi-Fi maintenance disables BLE/FC control; BF placement uses desktop USB, and Wi-Fi factory reset cannot verify completion over credentials it has just erased.

**The project owner confirms that Betaflight UART communication and OSD functionality have been tested on real hardware, used successfully, and work correctly.** This replaces the earlier pending-hardware status for UART and OSD. The confirmation did not include a specific FC firmware/board combination or a detailed cycle-count and fault-injection record.

## 2026-10-22 complete user-flow software audit

The subsequent [passthrough and Chrome configurator audit](passthrough-audit.md) adds the browser manager, fragmented CLI and lost-final-ACK recovery checks, 20 Python tests, 11 JavaScript tests, browser UI integration and current passthrough build packages. It preserves the hardware acceptance boundaries below.

Scope: initial USB installation/migration, wiring, Betaflight configuration, camera selection/pairing, BOOT/USER recording, status displays, maintenance, UART updates and recovery. Baseline: `c30200f`. The user explicitly confirmed that no test hardware was connected and requested software checks first. No device was opened, flashed, restarted or commanded to record. The [complete user guide](user-journey.md) provides success criteria, troubleshooting and the pending physical acceptance checklist.

### Confirmed issues repaired

| Issue / user impact | Repair and evidence |
| --- | --- |
| BOXIDS read only page zero: USER modes beyond the first 32 enabled modes could never control the camera | Read all 32-ID pages, reject incomplete/oversized maps, then map the full list to STATUS flags. Host regression covers USER at bit 40, exact full pages, 128-entry bound, missing page and duplicate/missing IDs. Page transport is build checked; actual UART timing remains a hardware check |
| R SDK transient handshake/version/subscription errors became permanent pairing rejection | Preserve explicit rejection separately from transport failures, allowing the existing saved-target worker to retry. Actual handshake, adapter and controller worker are tested with substituted transport/RTOS; explicit rejection still waits for manual pairing |
| BOOT long press bypassed the management recording/busy guard | Both paths now use the same busy check. Native receiver tests cover recording, saving, pending commands, connected unknown state, idle/offline pairing and paused resume |
| C6 R SDK display could label invalid photo/unknown state as REC or standby | Gate LCD recording text on valid recording state and pending/busy flags. Actual dashboard text tested with substituted LVGL; physical pixels/fonts/layout are not simulated |
| Manager camera selector retained the default rather than the connected device; passthrough checkbox carried into a different port/UART | Populate selection from status and reset passthrough on connection edits. Hidden Tk regression exercises the actual GUI and worker queue |
| Manager pairing deadline was shorter than the combined DJI scan/GATT/approval bounds | Use a 120-second monotonic deadline; simulated 70-second pairing completes and closes its session. Actual radio timings remain unverified |
| Manager could show standby during saving/pending work and a fictitious numeric GoPro pairing code | Display busy/pending status and restrict numeric codes to DJI; Python regression covers both |
| Setup documents contained old version, automatic protocol detection and configurable pin claims | Correct version, runtime selection, fixed update-board wiring, paused LED/button behavior and maintenance recovery instructions; add the end-to-end guide |

### Verification results

- Betaflight suite: **11,965 checks passed**, including the new paginated mode reader. This is an assertion count, not 11,965 independent user scenarios.
- GoPro protocol/status/advertisement/integration suite passed.
- DJI actual R SDK callback/recording, connection handshake, Action 2 DUML and new controller-worker regressions passed.
- Management NVS/OTA fault-injection suite passed, including the BOOT busy guard.
- **17 Python manager tests** and **one hidden Tk GUI regression** passed. Serial/RTOS/BLE/NVS/OTA/LVGL substitutes do not prove physical behavior.
- Both ESP-IDF **v5.5.5** boards built in new `build-audit-c3` / `build-audit-c6` directories from the tracked defaults, without the existing sdkconfig or object caches. Existing toolchain and downloaded C6 LVGL 8.3.11 were reused. Final source changes were included in subsequent build checks.
- C3 app: **903,648 / 2,031,616 bytes**; C6 app: **1,290,688 / 4,128,768 bytes**. Both fit their dual-slot layouts with rollback enabled. These are image sizes, not runtime memory measurements.
- Generated local `rotorrec-c3-1.2.0-dev-audit-update.zip` / `rotorrec-c6-1.2.0-dev-audit-update.zip` in their audit build directories; reloaded manifests, SHA-256, board/chip/version, ELF fingerprints and app bytes match the built images. USB flasher arguments include bootloader, partition table, OTA metadata and app; their file ranges do not overwrite the NVS region. No hardware write or physical rollback was tested.
- Local documentation links and `git diff --check` passed. Changes and audit packages remain local; no GitHub push or release publication was performed.

| Artifact | SHA-256 of application | ELF fingerprint |
| --- | --- | --- |
| C3 audit | `4f686b8cf4b9bfab7c0f7c96208aefcdee6b48813cb27ef15aa67e8d8c435693` | `5e8641d5a6a6610cf76451ff4b3abe74d34aff6ba67df58c82a499a74928c79c` |
| C6 audit | `35f7a69e858ec183824ad8da48973dc7f237506db7ef8df833a1d4e38e02d35f` | `58aadc9235cdfb49d6d688a1817e8e252d689a9df7626e031d70ad9abc3fa622` |

### Remaining acceptance boundaries

The repaired paths require current-version hardware regression on both boards. In particular: actual USB migration and retained profiles, FC passthrough entry/exit, first pairing/approval, 20 record cycles and playable files, camera/ESP restarts, BLE/UART/RX loss, four-line OSD and physical LCD/LED output, saved settings/Link Pause, interrupted updates and early-boot rollback. GoPro model compatibility, runtime heap under load and stress timing remain unverified. Existing earlier UART/OSD and Action 2 evidence does not establish these new results. The initial DJI search retry, stale FC OSD text and unknown extra Action 2/GoPro telemetry limitations below remain intentional and are explained in the user guide.

## 2026-10-22 protocol integration verification

The earlier Action 2 hardware results below remain valid historical evidence, reaffirmed by the project owner. This change preserves its known command payloads and status fields; the new receiver and controller behavior have not been flashed or hardware-regressed.

- DJI host tests pass against the actual R SDK adapter: remembered/first pairing mode, failed version reply, normal/photo/unknown/pre-record state gating, actual-state confirmation after ACK, no confirmation, missing/error ACK, disconnect, stale data and tick wrap.
- Actual DJI connection logic passes mocked transport tests for ACK plus approval, approval without ACK (one consumption), rejection, short approval, offline disconnect and a nonblocking disconnect callback.
- Extracted Action 2 DUML passes an independent captured query-byte comparison, every split boundary, concatenated frames, damaged CRC/noise resynchronization, maximum frame length and overflow rejection.
- GoPro protocol/API-version/status/advertisement/Betaflight tests pass. Optional identification-timeout handling and the full application reconnect worker are code/build checked, not simulated end-to-end; BLE compatibility still requires hardware.
- Betaflight passes 11,956 checks; management fault injection and 15 Python manager tests pass.
- ESP-IDF v5.5.5 final builds pass: C3 application 903,312 bytes; C6 application 1,290,240 bytes. No hardware was flashed and no new update ZIP was generated; older local ZIPs do not contain these changes.
- Nano source/command research is complete for this iteration, but no Nano runtime adapter is enabled. Neither the official support table nor the release notes checked provide current public confirmation of Nano R SDK support. For the later DUML implementation, see [Osmo Nano](osmo-nano.md).

## 1.2 development software verification

On 2026-10-02:

- Implemented saved camera settings, two/four-line OSD, per-field DJI telemetry validity, optional low-battery warning and persistent Link Pause. Usage and physical acceptance are in [camera settings](camera-settings.md).
- ESP-IDF v5.5.5 builds pass for both unified board images. C3 app: 903,616 / 2,031,616-byte slot (56% free); C6 app: 1,290,528 / 4,128,768-byte slot (69% free). These are image/partition figures, not runtime heap measurements.
- Betaflight host suite passes 11,956 checks, including wire formatting, four-line boundaries, unknown/zero/stale fields, warning hysteresis and maximum thresholds, settings validation, paused OSD and LED brightness. This count includes loops and is not a count of independent scenarios.
- Actual DJI R SDK adapter callbacks pass native tests for video/photo/unknown modes, seconds/MB conversion, parameter validity, malformed/maximum-length extension fields, stale/disconnected data, command invalidation, UINT32_MAX sentinels and tick wrap. Transport, clock and locks are substituted; no BLE radio is exercised.
- GoPro packet/status/advertisement and Betaflight integration suite passes.
- Actual management receiver passes native NVS/OTA fault injection, including new defaults/invalid storage, immutable current vs saved settings, commit failure, replayed saves, paused pairing rejection, BOOT resume and offline recovery with stale recording/saving flags. Storage/OTA are simulated; physical power-cut behavior remains unverified.
- Fifteen Python manager tests pass for wire/settings/package/reboot handling and existing update retries. One hidden Tk regression passes using ESP-IDF Python 3.12, Tk and pyserial: connection fields stay locked through queued replies; successful status populates settings; changing connections requires a fresh read; worker exceptions restore controls. No real serial device is opened. The system Python lacks pyserial; the GUI regression used the existing configured runtime.
- Versioned update ZIPs were generated for C3/C6, archive contents/hash/board/version were read back and compared with the final binaries. No hardware was flashed.

### Standards

Review covered the uncommitted implementation against baseline `83c3bf1`, repository architecture and the code-review smell baseline. One confirmed issue: GUI connection edits during a worker could apply an old status reply to a new connection. Connection/settings controls now remain locked until the FIFO completion event; the hidden Tk regression covers success and exception restoration. No remaining confirmed standards defects were found; no hard architecture violations were reported.

### Spec

Stale recording/saving flags after a complete disconnect could block Link Pause/reboot. The busy gate now requires a live connection for those flags, still rejects pending commands and live unknown/recording/saving states, and passes offline-recovery regression. No remaining confirmed spec defects were found. Optional Wi-Fi/ARM/new-model features remain deferred.

Review totals: Standards 1 finding resolved, worst was the GUI connection race; Spec 1 finding resolved, worst was blocked offline recovery. New features still require both-board BLE/OSD/power-cycle/update acceptance; the earlier owner's UART/OSD confirmation does not establish 1.2 validation.

## 1.1 software verification

- Unified C3-Zero and C6-LCD builds pass with two OTA slots and rollback enabled. C3 app: 900,528 bytes / 2,031,616-byte slot; C6 app: 1,287,296 bytes / 4,128,768-byte slot.
- Link-time RAM usage: C3 124,506 / 321,296 bytes; C6 199,520 / 452,112 bytes. These are static linker figures, not free heap measured during BLE operation.
- Matching update ZIPs and segmented USB-install ZIPs were generated in each `build-passthrough-*` directory and checked for archive integrity; update manifests/hashes were read back and matched to the final app binaries.
- Tk GUI construction passes a hidden-window smoke check using the existing ESP-IDF Python runtime (pyserial 3.5, Tk 8.6); interactive device operation is not covered.
- Existing Betaflight host suite: 10,971 checks pass; GoPro protocol/integration host suite passes.
- Actual management receiver tested with NVS/OTA fault injection and native SHA-256; framing includes one million noise bytes and a CRC32 known vector.
- Ten Python manager checks pass, including full mocked update/reboot with a dropped DATA ACK, same-version rollback detection, corrupted package rejection and cancellation.
- These are software tests. Real passthrough, runtime camera switching, GUI interaction, Flash power-cut recovery, RAM headroom under BLE load and bootloader rollback remain **pending on both boards**. See [passthrough acceptance](passthrough.md).

## Hardware evidence (earlier firmware)

| Area | Confirmed | Remaining checks |
| --- | --- | --- |
| Action 2 | Initial pairing, start/stop, actual recording state, battery, Bluetooth icon, and keepalive | Long-duration and repeated regression |
| Action 2 reconnection | Individual camera/module restarts and recovery after going out of range during recording; recording can be stopped after recovery | Ten restarts per device, 20 repeated recording cycles, recording-file integrity |
| Action 4 | Pairing, recording control, and settings retrieval in an earlier version | Full current modular-version regression |
| C6 LCD | Orientation, offset, buffer, and SPI initialization tested previously | Current-version hardware regression |
| C3-Zero | Flash verification, Action 2 session, standby and battery reception; UART TX0/RX1 confirmed in logs | Visual confirmation of corrected RGB colors; full button and reconnection regression |
| Betaflight UART and OSD | Project owner reports successful real-hardware testing and use; host tests also cover MSPv2, USER control, OSD, and loss-of-link policy | Repeated stress and fault-injection coverage beyond the reported functional test |
| GoPro | Software implementation and host protocol tests only | Pairing, start/stop, battery, keepalive, reboot/range recovery, BOOT and BF integration on a specific model/firmware |

## Known limitations

- When DJI is selected, without a saved camera, an unsuccessful initial search requires a BOOT hold or RESET. Saved targets reconnect automatically. GoPro repeats discovery automatically.
- Action 2 elapsed recording time is estimated only after a confirmed OFF-to-ON transition and marked `~`; reconnecting to an already recording camera leaves it unknown. Remaining capacity is unavailable. Unverified fields are not treated as valid data.
- Action 2 pairing retains fixed fields from an existing remote flow; behavior across multiple cameras has not been established.
- C3 uses RGB byte order based on observed color reversal. Other boards may differ; host tests cannot verify visible color.
- The FC may retain the last OSD text after module power loss or UART disconnection. See [Betaflight setup](betaflight-setup.md).
- GoPro uses saved runtime protocol selection and requires Video mode. No GoPro model is hardware-verified yet. See [GoPro setup](gopro.md) for protocol scope and acceptance checks.

## Initial release software checks

On 2026-09-18, the tracked source was copied to a separate clean directory without local sdkconfig files, downloaded components, or existing build caches:

- MSVC host tests passed 10,971 checks; this is not a count of independent scenarios.
- ESP-IDF v5.5.5 builds passed for ESP32-C3 and ESP32-C6.
- Both build descriptions reported project_name=rotorrec and project_version=1.0.0.
- Initial C3 application: 864,960 bytes, 44% partition space free. Initial C6 application: 1,257,120 bytes, 18% free. These sizes describe the original release before the English string update.
- The automated build session did not flash hardware. The owner's UART/OSD hardware confirmation is recorded separately above.

Acceptance procedures are in [requirements](requirements.md); build instructions are in [building and flashing](build-and-flash.md). Historical raw records and binary snapshots remain local and are excluded from Git.

## GoPro integration software checks

On 2026-09-19:

- GoPro host tests passed: packet reassembly, malformed/truncated replies, continuation order/wrap, status validation, advertisement filtering and shared Betaflight policy/OSD.
- The existing Betaflight suite passed all 10,971 checks.
- ESP-IDF v5.5.5 builds passed for all four board/protocol combinations: C3 GoPro, C6 GoPro, C3 DJI and C6 DJI.
- GoPro application sizes: C3 804,864 bytes (48% partition space free); C6 1,198,304 bytes (22% free).
- No hardware was flashed or tested during this integration. BLE pairing, radio timing and actual recording remain pending hardware acceptance.

## English documentation and text update

On 2026-09-18, all tracked files passed a scan for Chinese characters and all local Markdown links resolved. A source-token comparison confirmed that C/C++ code changed only in comments and explicitly translated display/log strings. The 10,971 host checks and both C3/C6 builds passed again. Firmware version remains 1.0.0; no hardware was flashed during this text update.
