# GoPro setup

The GoPro adapter uses the official Open GoPro BLE interface. It implements scanning, BLE bonding, session setup, saved-target reconnect, keepalive, video recording control and camera-reported status/battery. **No GoPro model or firmware has been verified on hardware in this project yet.**

## Protocol scope

The camera must provide Open GoPro API 2.0, the FEA6 control/query service, GP-0090 management service and the documented one-byte or two-byte status queries. Consult the [official supported-camera list](https://gopro.github.io/OpenGoPro/docs/) for model and minimum firmware requirements. Legacy undocumented GoPro control and Wi-Fi/HTTP control are outside this implementation.

All supported adapters are now included in each board image. Action 2 remains the default; select `gopro` using the [passthrough manager](passthrough.md). The ESP restarts and initializes only the selected BLE adapter. No GoPro-specific build or menuconfig choice is needed.

## Build

Use the standard board build and initial USB installation described in [building and flashing](build-and-flash.md). Old GoPro-only single-app builds also require this one-time migration before UART updates work.

## Pair and operate

1. Put the camera in its app/Bluetooth pairing mode, and keep other GoPros out of pairing range during the first connection. Initial discovery checks the pairing flag on recognized v2/v3 advertisements. Service-only advertisements cannot identify pairing mode.
2. Select GoPro in RotorREC and restart the ESP. It scans, bonds, discovers characteristics and restores response notifications. Session setup checks hardware readiness/API version, identifies a third-party client and finishes pairing through camera management.
3. Select **Video** on the camera. On Mission cameras, use Standard Video for the first test. Photo and timelapse modes block recording commands. Configure video settings on the camera.
4. Short-press BOOT to start/stop, or use the existing Betaflight USER switch. The USER switch still needs its initial inactive position. OSD reports actual encoding state and battery percentage.
5. When idle or offline, [choose the GoPro by address over USB](passthrough.md#choose-a-specific-camera) on supported firmware. Holding BOOT for 1.2 seconds starts automatic pairing instead. Recording, saving, a pending command or unknown connected state blocks re-pairing. The local firmware keeps the previous address and bond during discovery and saves the new target after it receives camera status. The DJI profile is separate. Published v1.3.0 clears the old GoPro target and bond at the start of a new search.

A saved GoPro reconnects automatically after link loss or module restart. Reconnection scans for its stored BLE address; a camera that changes its address or resets pairing may need another BOOT hold and pairing-mode setup. Auto wake is enabled by default. A BLE connection can wake a sleeping GoPro while it still advertises. Disable **GoPro auto wake** to accept only positively identified awake v2/v3 advertisements. This can exclude older cameras. A camera that stops advertising needs manual wake.

### HiLight

Set a separate momentary Betaflight USER switch in the configurator, or use `settings --user 1 --hilight-user 2 --gopro-auto-wake` with the manager. Use `--hilight-user 0` to disable tags (default), or `--no-gopro-auto-wake` to disable wake. After recording is confirmed, release the switch, then hold it for about half a second. A held switch generates one [HiLight](https://gopro.github.io/OpenGoPro/docs/ble/hilights/). Off, Link Pause, failsafe, a pending shutter or unconfirmed video inhibit tagging. STOP takes priority over queued tags. A missing tag ACK disables further tagging until reconnect.

Use `{preset} {tags}` in an OSD template to show the current preset ID (status 97) and the current clip's camera-reported marker count (status 58). A missing count displays H--. Verify marker positions in the recording with a compatible editor.

## State and failure behavior

- Query status 1 (battery present), 10 (encoding), 8 (busy), 82 (ready), 70 (battery percentage) and 96 (preset group). Explicitly absent batteries suppress the percentage and low-battery alarm. Encoding is never inferred from a successful shutter acknowledgement.
- Poll normally about once per second, and send keepalive setting 0x5B with value 0x42 about every three seconds. The camera stays awake while the session is maintained.
- Third-party client identification may omit its reply, matching the official SDK. Only a completed GATT write with no response is tolerated; malformed/partial responses, explicit errors and disconnects still fail setup. API-version, pairing completion and shutter responses remain mandatory.
- A start/stop request is sent once. The adapter waits for the command response and subsequent matching camera status; a missing reply or state confirmation causes reconnection, with no automatic shutter resend.
- A malformed/incomplete status reply cannot partially overwrite state. Data older than five seconds is invalid; disconnection immediately invalidates it when the worker processes the event.
- The adapter uses bounded packet assembly and checks continuation order. Bond keys are stored by Bluedroid; the target address is stored in the `gopro` NVS namespace.
- Before sending a start command, RotorREC refreshes camera status. The compact fallback also requests [storage status 33](https://github.com/gopro/OpenGoPro/blob/gh-pages/references.json#L7215-L7241) and free space 54. Missing or unsupported fields stay unknown. A failed status exchange cancels that start. Stopping skips this extra query.
- A full status reply may include [write-speed status 111 and cumulative count 112](https://github.com/gopro/OpenGoPro/blob/gh-pages/references.json#L8169-L8203). Only the current error blocks a start. GoPro reports space in KiB. Positive readings below 1 MB display as 1 MB to preserve the distinction from zero. See [storage checks](camera-settings.md#storage-checks-before-recording).
- Optional queries also expose recording duration, remaining time, temperature, resolution and FPS. Changing presets, GPS time sync and automatic cross-brand selection are not implemented.

## Automatic ID width selection

Select **GoPro** for either protocol. The [Open GoPro camera table](https://github.com/gopro/OpenGoPro/blob/gh-pages/references.json#L11113-L11121) lists Mission 1 and Mission 1 Pro for two-byte queries. RotorREC skips the capability probe for known one-byte models (HERO9 through HERO13 Black, HERO11 Black Mini, MAX 2 and LIT HERO). On other models, each connection sends `02 F5 6C` on Query after pairing. A successful [F5 EC response](https://github.com/gopro/OpenGoPro/blob/main/protobuf/request_get_camera_capabilities.proto#L24-L42) with `protocol.supports_2byte_ids` set selects the extended format. The firmware logs `Open GoPro ID width` at setup.

| Operation | One-byte IDs | Two-byte IDs |
| --- | --- | --- |
| [Read statuses](https://gopro.github.io/OpenGoPro/docs/ble/query/) | `13` | `16` |
| Read resolution and FPS | `12 02 03` | `15 00 02 00 03` |
| Keepalive on Setting | `5B 01 42` | `FF 00 5B 01 42` |

The table omits BLE length headers. Only the element IDs widen to big-endian 16-bit values. Each value retains its original length and encoding. A missing or false flag, an unsupported query or a completed write with no capability response within 1.5 seconds selects one-byte requests. Malformed or partial capability messages abort setup. Neither mode becomes ready until the camera supplies a valid status. A failed all-status query falls back to essential IDs of the same width, including flatmode on two-byte cameras.

Mission models use a [single preset group](https://gopro.github.io/OpenGoPro/docs/ble/settings/#setting-239). For the GENERAL group (2000), status 89 must identify Video, Looping or Slo-Mo ([flatmode IDs 12, 15 and 27](https://github.com/gopro/OpenGoPro/blob/main/protobuf/preset_status.proto#L19-L50)). Photo, timelapse and unrecognized modes cannot trigger a shutter. Changing presets and push subscriptions remain outside this polling adapter.

The [extended Setting write](https://gopro.github.io/OpenGoPro/docs/ble/protocol/data_protocol/) is documented. The exact Mission keepalive acknowledgement still needs a capture. RotorREC accepts a complete `FF 00 5B 00` or `5B 00`. Only an explicit error (1 or 2) on the extended form enables one attempt with the dedicated `5B` command. On success, this connection keeps that form for keepalive only. A timeout, partial reply or wrong setting ID cannot trigger this retry.

## Verification

```powershell
.\tools\test-gopro.ps1
.\tools\test-betaflight.ps1
```

Host tests cover packet headers, continuation ordering/wrap, truncation/overflow, independent response streams, capability protobuf fields, both ID widths, flatmode guards, keepalive replies, format values, advertisement filtering and GoPro state through the shared Betaflight policy/OSD. They do not simulate the radio or prove pairing compatibility.

On Mission 1 and Mission 1 Pro, confirm width 2 after initial pairing and reconnect. Capture the keepalive response and statuses 89 and 96 in Video, Photo and Timelapse. Compare resolution/FPS with the camera screen. Repeat on a one-byte HERO and confirm width 1, including after switching back from a Mission camera.

Hardware acceptance must record the camera model/firmware and board, then verify first pairing, module/camera restart, loss-of-range recovery, 20 start/stop cycles, actual recording-file creation, battery against the camera UI, at least 10 minutes of idle keepalive, Photo-mode rejection, camera-busy behavior, and BOOT/USER/OSD operation. Confirm that command timeout never produces a repeated shutter request.

## Official references

- [BLE setup and characteristic UUIDs](https://gopro.github.io/OpenGoPro/docs/ble/protocol/ble_setup/)
- [Packetization and TLV format](https://gopro.github.io/OpenGoPro/docs/ble/protocol/data_protocol/)
- [Shutter and keepalive](https://gopro.github.io/OpenGoPro/docs/ble/control/)
- [Status IDs](https://gopro.github.io/OpenGoPro/docs/ble/statuses/)
- [Official Python command definitions](https://github.com/gopro/OpenGoPro/blob/main/demos/python/sdk_wireless_camera_control/open_gopro/api/ble_commands.py)
- [Pairing completion protobuf](https://github.com/gopro/OpenGoPro/blob/main/protobuf/network_management.proto)
- [Preset-group IDs (Video = 1000)](https://github.com/gopro/OpenGoPro/blob/main/protobuf/preset_status.proto)

This is an independent implementation from the public specification. GoPro hardware compatibility remains unverified.
