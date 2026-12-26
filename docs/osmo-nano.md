# DJI Osmo Nano

**Nano support remains experimental in RotorREC v1.4.1.** The adapter has passed simulated BLE tests and firmware builds. Recording with a physical Nano still needs verification. Before flying, record a short clip on the bench, stop, let the camera finish saving and play the file back.

## Set up and pair

1. [Install the firmware for your board](build-and-flash.md). Each image includes the Nano adapter. A blank board or an older single-slot installation needs the full USB installation first. Updating an existing module preserves its camera selection.
2. In the web configurator or Python manager, select **DJI Osmo Nano (experimental)** or `nano`. Save the selection and restart the module. A new installation defaults to Action 2. If Nano is unavailable, update the manager and check that firmware reports `nano_capable=1`.
3. **Wake the Nano manually** and select normal video. RotorREC sends no wake command. For initial pairing, keep only one Nano awake, disconnect DJI Mimo and other remotes, and attach the Vision Dock if needed to see the approval prompt. Exit Wi-Fi maintenance to start BLE.
4. Allow the automatic scan to finish. If the camera asks for approval, compare the four-digit code with the manager, C6 LCD or active OSD, then approve on the camera within 30 seconds. If multiple eligible cameras appear during discovery, RotorREC declines to choose one. After rejection, timeout or a failed manual search, select **Pair camera** or leave maintenance and hold BOOT for at least 1.2 seconds but less than 8 seconds, then release.
5. If you used flight controller (FC) passthrough, disconnect the manager and **power-cycle the FC**. Remove all power sources, including USB. Wait for `CAM STANDBY` before testing BOOT, USER or ARM. Confirm `CAM REC` on the OSD and check the camera itself.

RotorREC stores the target in `dji_nano` and reconnects only to the saved BLE address and address type. To change cameras, confirm the original has stopped recording, turn it off, wake the replacement and request pairing. Clearing pairings or restoring factory settings removes the Nano target and local identifier along with the other camera profiles.

## Recording and OSD

The [recording modes, stop delay and Link Pause](camera-settings.md) apply to Nano. Select normal video on the camera. Playback, photo, slow motion, timelapse, other modes, busy states and unknown status block recording commands.

- **Recording confirmation.** RotorREC waits for a new camera status after each command. A command acknowledgment alone cannot confirm recording. If `!REC UNKNOWN` or `!NOT STOPPED` appears, check recording and saving on the camera. Only file playback can confirm you captured a usable clip.
- **Missing data.** A short status packet, a disconnect or 4 seconds without a fresh status suspends recording control. After pairing, roughly 10 seconds without a complete status triggers reconnection. Battery data expires after 10 seconds.
- **Display.** The [four-line OSD](camera-settings.md#four-line-osd) can show elapsed and remaining time, battery level, resolution, frame rate and free internal storage. Use `{elapsed}`, `{remaining}`, `{format}`, `{mode}`, `{battery}` and `{space}` in custom layouts. Format comes from settings notifications on the current connection. Missing values display as `--`.
- **Storage.** `INT` shows free internal capacity. `!INT FULL` means the camera reported a valid total and zero free space. RotorREC blocks new starts and still allows stops. Removing the Dock or leaving its card slot empty does not trigger a missing-card warning. See [DJI's Nano storage FAQ](https://www.dji.com/nano/faq).

Before installing firmware without Nano support, confirm the camera has stopped and there is no pending stop request. Select a protocol the older version supports, restart, verify the selection and follow the [downgrade checklist](camera-settings.md#before-downgrading).

## Hardware checklist

Record the Nano firmware version, controller board and power source. Repeat the checks with the camera alone and with the Vision Dock attached.

- [ ] Test approval, rejection, timeout and manual re-pairing. Restart both devices and verify the saved target reconnects. Repeat with two cameras nearby.
- [ ] Run 20 start/stop cycles. Compare the camera and OSD, then play every clip. Test a long recording, another request while saving and a stop from the camera button.
- [ ] Start the module while the camera is already recording. Test link loss, reconnection, restart with a pending stop and cancellation of a delayed stop by rearming.
- [ ] Confirm sleep and power-off never appear as standby. Try playback, slow motion, photo mode, full storage, low battery and a long idle period.
- [ ] Compare battery, times, storage units, video format and mode changes with the camera. Capture pairing, start, stop and saving packets to check field layouts across camera firmware versions.

## Timer verification

The experimental adapter retains its 16-bit little-endian readings. A low word of `FFFF` is unknown. Fresh status is required, and elapsed time is shown only during confirmed recording. The adjacent bytes have not been identified on hardware. The [simulator](../tests/dji_nano_test.c) exercises fragmented frames, 255 to 256 seconds, nonzero adjacent bytes, unknown values, saving, stale status and reconnection. Nano still requires manual wake.

For a bench comparison, connect over USB with the Nano awake and manually start a clip. Refresh **Tools → Control history**. Export JSON and capture the camera display at the same instant. In `diagnostics.nano_0280`, `at_17` is the four bytes starting at payload offset 17 and `at_29` starts at 29, both in wire order. The same sample includes `remaining_s`, `elapsed_s`, `saving` and `recording`. A missing object means no usable current Nano packet. These excerpts do not contain a full Bluetooth capture.

Collect standby, 255 and 256 seconds, a longer recording, a manual stop while saving, and a reconnect during recording. Save the original 02/80 packets alongside the images when possible. Nonzero third and fourth bytes require comparison with the display before treating them as part of a timer.

## Protocol references

The [Nano BLE adapter](../main/camera/dji/dji_nano.c) uses the shared [DUML framing and CRC code](../main/camera/dji/dji_duml.c). Nano was absent from the [DJI R SDK model table](https://github.com/dji-sdk/Osmo-GPS-Controller-Demo/blob/main/docs/protocol_data_segment.md) reviewed for this implementation.

- [GarminOsmoNano's advertisement parser](https://github.com/Gnzlt/GarminOsmoNano/blob/8369691f558020d236f7d6cd0ffa7a91612362bc/source/duml/Nano.mc#L186-L209) identifies awake legacy model `0x0019` and product code `222`. The product-code layout has no confirmed power-state field. RotorREC still requires pairing and valid video status.
- [Osmosis](https://github.com/KonradIT/osmosis/blob/main/MEDIA_PROTOCOL.md) documents subscriptions to FFF4 and FFF5, the FFF4 enable write, pairing, heartbeats, status and battery messages. [GarminOsmoNano's BLE implementation](https://github.com/Gnzlt/GarminOsmoNano/blob/8369691f558020d236f7d6cd0ffa7a91612362bc/source/ble/BleLink.mc#L602-L608) distinguishes incoming FFF4 frames from FFF5 writes.
- [DJI-ESP32-Remote's Nano recording test](https://github.com/KonradIT/DJI-ESP32-Remote/blob/side-by-side/logic/command_logic.c#L182-L208) uses explicit `02/02` start and stop commands. [Action Multicam Remote](https://github.com/dstrat28/action-multicam-remote/blob/main/ActionCamRemote/Bluetooth/DJINanoProtocol.swift) and the [Osmosis status table](https://github.com/KonradIT/osmosis/blob/main/MEDIA_PROTOCOL.md#18-camera-status) inform the checks of both work class and shooting mode in `02/80`. RotorREC reads the low 16 bits of the time fields as seconds and rejects short status layouts it cannot verify.

See the [third-party notices](../THIRD_PARTY_NOTICES.md) for attribution and licensing.
