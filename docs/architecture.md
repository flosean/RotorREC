# Architecture

## Design principles

The application uses one shared camera control interface and separate protocol adapters. Each board image contains all adapters. NVS selects Action 2 (default), DJI R SDK, GoPro or Osmo Nano at startup. Only the selected adapter initializes BLE. Switching requires an ESP restart.

```text
app_main
  platform/display -> Waveshare LCD component -> LVGL
  platform/boot_button -> camera requests, pairing, ground Wi-Fi
  management -> NVS settings, reset, OTA, serial and Wi-Fi maintenance
  ui/dashboard -> camera_controller_state
  camera/camera_controller -> recording_feedback, camera_telemetry
    camera/dji/dji_rs_sdk -> DJI public R SDK component
    camera/dji/dji_action2 -> model-specific payloads, NVS, keepalive
    camera/dji/dji_nano -> Nano-specific session, control and telemetry
    camera/dji/dji_duml -> bounded legacy framing/CRC shared by Action 2 and Nano
    camera/gopro/gopro -> Open GoPro BLE, bonding, NVS, keepalive
    camera/gopro/gopro_protocol -> packet assembly and status parsing
  betaflight
    msp_v2 -> framing and CRC8-DVB-S2
    osd_messages -> MSP2_SET_TEXT / Custom Message
    bf_control -> mode mapping, switch policy, actual camera OSD
    bf_bridge -> UART1 request/reply, polling, ACK cache
```

## Module responsibilities

### Board builds

Use `tools/passthrough.ps1 -Board` with one of the following profiles. Each has its own sdkconfig, build directory and OTA identity.

| Profile | Board | Output |
| --- | --- | --- |
| `c3` | C3-Zero | GPIO10 RGB via RMT |
| `c6` | C6-LCD-1.47 | LVGL dashboard with context-sensitive BOOT hints |

C3 builds exclude display dependencies. The C3-Zero wrapper delegates to the `c3` profile. UART1 runs at 115200 with board-specific pins.

### `main/camera/camera_controller.*`

- Provides pairing, recording-button, explicit recording-request, and state-query interfaces.
- Uses the explicitly selected DJI protocol without probing the other handshake.
- Reconnects directly when an Action 2 profile is already saved.
- Keeps DJI SDK calls and BLE globals out of UI code.
- GoPro and Nano each have a dedicated worker. Action 2 and R SDK initialize only their own selected session and callbacks.
- The controller, BOOT, Betaflight and dashboard use `camera_can_request_recording` for basic readiness. Each adapter still enforces its own mode and command guards. The dashboard and OSD share the same alert priority.

### `main/camera/gopro/*`

- Uses ESP-IDF Bluedroid directly; no DJI transport or pairing frames are reused.
- BLE callbacks copy events into a bounded queue. A single worker owns discovery, subscriptions, ordered request/response transactions, polling and reconnection. Queue overflow invalidates the session.
- Uses the official service/characteristic UUIDs, BLE bonding, hardware-readiness query, API-version query, third-party identification and protobuf pairing completion.
- Reassembles bounded response packets per characteristic; validates complete status TLVs before publishing a snapshot under a lock.
- The shutter request is nonblocking to BOOT/Betaflight. It is sent once, with acknowledgement and subsequent actual-state confirmation. A timeout reconnects instead of blindly retrying.
- Selects [one-byte or two-byte IDs](gopro.md#automatic-id-width-selection) from camera capabilities. The GENERAL group requires an explicit video, looping or slo-mo flatmode. Stale status blocks the shutter.
- Saves the selected camera in a separate NVS namespace. Long BOOT hold clears that profile and its bond before discovery. Normal reconnection retains bonding and restores notifications.

### `main/camera/dji/dji_rs_sdk.*`

- Wraps public R SDK pairing, status subscription, and recording control. Remembered connections use verify_mode=0; a recording ACK is followed by fresh actual-state confirmation.
- Unknown/photo/pre-record/playback states block shutter requests. Snapshot freshness and recording validity are separate, so valid battery telemetry remains available.
- BLE disconnect callbacks only invalidate the session. The controller worker reconnects saved targets and repeats protocol setup; failed approval/setup requires manual pairing. BOOT and USER share the asynchronous recording request.
- Converts DJI enums and frames to the shared `camera_snapshot_t`.
- A stale R SDK snapshot puts the public camera state into Waiting for status. The worker [retries the subscription](camera-settings.md#wake-results-and-status-recovery) under the same command and picker locks used by pairing. It checks the saved address and type before touching the radio. Subscription writes never count as fresh reports.
- Does not process Action 2 legacy frames.

### `main/camera/dji/dji_action2.*`

- Owns legacy pairing, session wake, keepalive, recording control, and acknowledgement frames.
- Saves and restores the NVS profile.
- Handles notifications and recording command confirmation.
- Uses `02/70` to confirm recording. The [Action 2 status decoder](../main/camera/dji/dji_action2_status.c) checks reply sequence and freshness for mode, video format and storage. Battery readings come from `0D/02`.

### `main/camera/dji/dji_nano.*`

- The [Nano worker](osmo-nano.md) owns discovery, explicit approval, paced DUML writes, keepalive and recovery. The BLE callback reassembles FFF4 notifications and publishes status under a lock.
- A fresh, connected 02/80 push matching normal video enables control. The adapter uses a separate NVS identifier and saves the peer after approval and a full status push. The worker rechecks the requested target before writing.

### `main/betaflight/*`

- `msp_v2`: framing, stream parsing, length checks, and CRC.
- `osd_messages`: four Custom Message payloads and the 16-byte limit.
- `bf_control`: testable USER mode mapping, debounce and loss-of-link policy, two/four camera OSD lines and low-battery hysteresis. Per-field validity gates extra telemetry. Empty templates skip token expansion. Layout validation and rendering use the same token parser.
- `bf_bridge`: a dedicated UART1 task that validates the FC/API, polls BOXIDS/STATUS, writes volatile OSD text, and handles acknowledgements and timeouts. It depends on the shared controller, not DJI details.
- Non-blocking `request_recording` specifies the desired state and shares command gating with BOOT to avoid blind toggling. Betaflight UART and OSD operation have been confirmed on hardware by the project owner.

### `main/management/*`

- `protocol.c` is a portable, bounded CRC32 framing parser. One session and one request in flight; exact request replays return the cached response without repeating side effects.
- `management.c` owns NVS selection and ESP-IDF OTA transactions. It accepts only a compatible app image, writes the inactive slot, verifies SHA-256 and IDF image validity, then selects it for boot.
- The `bf_bridge` task owns UART1. During [direction detection](betaflight-setup.md#automatic-uart-direction) it releases both outputs, samples weak pulls and discards stale input at route changes. In Auto, ambiguous samples trigger passive listening for a complete CRC-checked management HELLO on one pin at a time. A partial frame extends that window by up to 60 ms. A fixed direction can resolve three stable both-high samples. It is stored separately in `rotorrec/uart_dir` and loaded at boot. After a confirmed direction, polling and disconnected waits service management frames without switching or flushing the input. Active management suppresses MSP and USER control.
- Startup has a 20-second restart guard. After two seconds of main-loop operation, NVS/UART health gates pending-image confirmation. Camera presence is not required.
- Management failure never erases all NVS. DJI SDK initialization returns storage errors rather than silently clearing profiles.
- `settings.c` validates both words of `settings_v2`. Older `settings_v1` data inherits control defaults. Current settings are immutable for the boot; committed settings are reported separately until restart. Missing keys retain compile-time USER selection and display defaults. Invalid stored formats block camera startup and leave profiles intact.
- Link Pause skips adapter/BLE initialization, invalidates USER input and blanks owned OSD lines. BOOT only queues resume; the UART task owns the NVS commit and restart. Camera profiles are retained.

### Configuration tools

- The Python CLI and Tk interface validate settings and packages before opening the serial port. A dialog retains the selected device while its action is pending.
- The web configurator shares one protocol implementation across USB and Wi-Fi. The optional INFO fields `profile_save_error` and `camera_busy` report target storage failures and the firmware's maintenance gate. The receiver rechecks that gate when handling a command. A cached page state cannot authorize a write.
- [setup.mjs](../tools/web-configurator/setup.mjs) decides which controls apply to the active adapter, mode and firmware. It also builds the illustrative OSD preview. [app.mjs](../tools/web-configurator/app.mjs) manages the session and separates status refreshes from loading saved settings. Disconnect clears telemetry and credentials except for the explicit Wi-Fi handoff.
- The standalone desktop pages use the same source modules via an import map. [build_configurator.py](../tools/build_configurator.py) collects the dependencies for each page. The ESP serves the main page and its modules directly. The separate Betaflight tool requires desktop USB.
- Betaflight OSD placement uses the same coordinates for preview and overlap checks. Placement on the FC is independent of the four text templates stored on QuadREC. An unchanged preview cannot trigger an EEPROM save.

See the [setup and reliability review](setup-review.md) for the implementation choices, remaining risks and bench checks.

### `components/dji_camera_sdk`

The [local DJI component](../components/dji_camera_sdk/README.md) owns BLE discovery and subscription. It waits for the FFF4 descriptor write before the handshake. Nano also requires FFF5 and its FFF4 enable write. The R SDK path validates frame size and both CRCs, then routes status updates directly. One queue receives the matching command reply and another holds pairing approval, in either arrival order. Disconnect wakes both waiters.

### `components/waveshare_c6_lcd`

The board's ST7789 and LVGL port, including the rotated 34-pixel offset, 320x20 draw buffer, SPI2 initialization, and 40 MHz clock.

## Dependency rules

- UI depends on shared camera types, not `ble.h` or DJI protocol headers.
- Platform code contains no camera protocols.
- Action 2 and R SDK adapters do not include each other.
- Betaflight depends only on shared camera state, used by both DJI and GoPro.
- Third-party code stays in `components`; application behavior stays in `main`.

## Adding a camera

Keep new protocol implementations behind the existing connect, explicit recording request and state-query interface. Each board image includes all four adapters. The manager saves the selected protocol in NVS and restarts the ESP. Automatic cross-brand discovery and simultaneous camera control are not implemented. See [camera settings](camera-settings.md) for user-facing controls.

## QuadREC compatibility with RotorREC

Version 1.5.1 changes the public name. Protocol v1 keeps `RREC` framing, the `RotorREC` product ID in device replies and update manifests, the `rotorrec_*` ESP application names and the `X-RotorREC` Wi-Fi header. Keep these identifiers stable so existing updaters can install and verify new images. The NVS namespaces, partition layout and board checks are unchanged. The visible hotspot prefix and GoPro pairing name use QuadREC.
