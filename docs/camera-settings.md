# Camera settings, OSD and Link Pause

This guide covers RotorREC v1.3.0. The settings and recording controls have passed software tests. The [verification log](verification-status.md) and [recording test plan](recording-completion-plan.md) identify the checks that still require hardware.

## Save settings

Stop recording and wait for the camera to finish saving. Connect the [Python manager](passthrough.md) to the flight controller (FC) USB port. Choose **Read status**, make your changes and choose **Save settings & restart**. Wait for the manager to reconnect and verify the active settings. It locks the fields while working. Read status again whenever you change the port or UART.

In the [web configurator](../tools/web-configurator/README.md), use **Save settings and restart**. Camera selection and OSD templates have separate save buttons. A settings change preserves camera pairings.

RotorREC blocks changes, restarts and updates during recording, saving, a pending command or an update in progress. A connected camera must report a known recording state. An unresolved `!REC UNKNOWN` or `!NOT STOPPED` can block maintenance even after disconnection. Reconnect and confirm the camera has stopped. The manager never sends a stop on your behalf.

| Setting | Choices | Default |
| --- | --- | --- |
| Recording switch | USER1–USER4 | Build setting, usually USER1 |
| Recording mode | USER, ARM, Button, Combi, Off | USER |
| Stop delay after disarm | 0–30 seconds in ARM or Combi | 5 seconds |
| Automatic start and stop | Independent switches in ARM or Combi | Both on |
| [GoPro HiLight](gopro.md#hilight) | 0 disables tags. Choose a separate momentary USER1–USER4 input for tags. | 0 |
| GoPro auto wake | When off, only recognized awake advertisements qualify. | On |
| [Action 2 automatic video mode](action2.md) | Switch from photo standby only on a start request. Verify video and idle before recording. | Off |
| OSD lines | 2 or 4 | 2 |
| C3 LED brightness | 1–100%. The C6 stores this value without changing LCD brightness. | 5% |
| Low camera battery | 0–100%. Set 0 to disable. | 0 |
| Low recording time remaining | 0–3600 seconds. Set 0 to disable. | 0 |
| Heads-up warnings | General heat and cold advisories. Critical errors stay visible. | On |
| Link Pause | Disable the camera link across restarts. | Off |

For [Osmo Nano](osmo-nano.md), wake the camera manually and select normal video. GoPro wake and HiLight settings do not apply.

## Recording modes

| Mode | How to operate it |
| --- | --- |
| USER | Use a maintained switch. A change to active requests start. A change to inactive requests stop. |
| ARM | Use the FC's actual armed state. Arming can start recording. Disarming can start the stop countdown. |
| Button | Press a momentary USER switch to toggle recording. Release before pressing again. |
| Combi | Combine ARM automation with a momentary USER switch. Pressing it during a stop countdown cancels the countdown and keeps recording. |
| Off | Disable FC recording automation and HiLight. BOOT and the camera's own controls remain available. |

Hold the selected USER input inactive for at least 200 ms after startup or signal recovery. This establishes the initial position without stopping a recording already in progress. ARM and Combi can act on a valid armed state at startup. Rearming cancels a delayed stop. A manual BOOT stop takes effect without the delay.

An accepted pending stop is saved in nonvolatile storage (NVS). On restart, RotorREC restores it if the camera protocol and recording controls still match and the mode is not Off. A newer valid command can supersede it. Loss of contact never confirms a stop. If `!STOP NOT SAVED` appears, confirm the camera has stopped before removing power.

## Command-line examples

Replace `COM7` and UART `2` with the FC USB port and the number printed on the FC. Put global options before the command. The first example enters passthrough. Use `--direct` for later commands only while the FC is still forwarding that UART. Choose the examples you need. Settings you omit keep their saved values.

```sh
python tools/rotorrec_manager.py --port COM7 --uart 2 info
python tools/rotorrec_manager.py --port COM7 --direct settings --user 2 --osd-lines 4 --led-percent 25 --low-battery-percent 20
python tools/rotorrec_manager.py --port COM7 --direct link-pause on
python tools/rotorrec_manager.py --port COM7 --direct link-pause off
python tools/rotorrec_manager.py --port COM7 --direct settings --record-mode ARM --stop-delay-seconds 5
```

**Reset commands delete data.** To remove all camera pairings and BLE bonds, keep the settings and enable Link Pause, use the pairing reset.

```sh
python tools/rotorrec_manager.py --port COM7 --direct reset pairings --confirm
```

A **factory reset** also clears settings, layouts, pending stops and Wi-Fi credentials.

```sh
python tools/rotorrec_manager.py --port COM7 --direct reset factory --confirm
```

When finished, **power-cycle the FC** to restore MSP, OSD and USER control. Restarting only the ESP32 leaves the FC in passthrough.

## Storage and compatibility

The module stores basic settings and recording controls together in `settings_v2`. It reads `settings_v1` only when the newer key is absent. If neither exists, it uses the defaults above. A corrupt or unsupported value produces a storage error and blocks BLE startup without erasing pairings. `INFO` reports both active and saved values so a pending restart or failed verification is visible.

Legacy four-byte settings requests preserve the extended options. Eight-byte requests update both parts. In `settings_raw`, bit 19 enables Action 2 automatic video mode. Existing settings default to zero for this bit. The manager requires Action 2 to be selected and `action2_controls=1` before changing it. With `gopro_controls=1`, bits 20–22 select the HiLight USER input and bit 23 disables automatic wake.

## Before downgrading

Older firmware may reject settings or templates it cannot read. Make these changes while the current firmware is still installed.

1. Confirm the camera is idle and no stop is pending. Disable Action 2 automatic video mode, set GoPro HiLight to 0 and enable GoPro auto wake. Select the relevant protocol first if necessary.
2. Remove tokens the older version does not support, including `{preset}`, `{tags}`, `{eis}`, `{voltage}`, `{bat_temp}`, `{current}` and `{total}` where applicable. Check all four rows.
3. If the target version lacks Nano support, select a supported camera protocol. Save each change, restart and read back the settings before installing the older image.

Version 1.1 ignores 1.2 settings. Do not rely on Link Pause surviving a downgrade or rollback to 1.1.

## Four-line OSD

Set RotorREC to four lines. In the active Betaflight OSD profile, enable and position **Custom Message 1–4**. The module leaves FC placement unchanged. Use Betaflight Configurator or the separate [desktop placement tool](../tools/web-configurator/README.md). Each line displays up to 16 ASCII characters.

| Line | Example | Default content |
| --- | --- | --- |
| 1 | `CAM REC 02:15` | Confirmed recording state and elapsed time when available. A tilde marks an estimate. |
| 2 | `B53% R01:30` | Battery and remaining video time. Without a time value, the battery line reads `CAM BAT 53%`. |
| 3 | `4K60 4:3` | Resolution and frame rate. Missing format data gives `CAM SETTINGS --`. |
| 4 | `MEM 12800MB` | Free space. Action 2 uses `MEM` for the active medium, Nano uses `INT` for internal storage and other adapters use `SD`. |

The examples are independent. Action 2 reports free space and time remaining only in standby. It estimates elapsed time after observing a confirmed start and marks it `~`. Reconnection or 5 seconds without a valid recording state clears that estimate.

DJI R SDK status expires after 5 seconds, on disconnect or after a command while awaiting new data. Photo counts cannot stand in for video seconds, and slow-motion multipliers cannot supply the frame rate. GoPro falls back to basic status when optional time, space or format queries are unavailable. A confirmed zero is valid. Missing, stale and reserved values appear as unknown.

**Once you enable four lines, RotorREC keeps control of lines 3 and 4.** Returning to two lines clears their text. Installations that have always used two lines leave them untouched. Link Pause clears only the lines RotorREC controls. If UART or module power fails, the FC can retain old text. See [OSD limitations](betaflight-setup.md).

### Templates and warnings

Leave a row blank to use its default. Each template can contain up to 63 printable ASCII characters and eight tokens. Only the first 16 characters of the expanded text appear on screen.

Use `{state}`, `{battery}`, `{elapsed}`, `{remaining}`, `{format}`, `{space}`, `{mode}`, `{preset}`, `{tags}` or `{eis}` for custom rows. Firmware reporting `action2_controls=1` also supports `{voltage}`, `{bat_temp}`, `{current}` and `{total}`. These readings work independently of automatic video switching. Temperature is measured at the battery. Current is experimental.

Line 1 prioritizes recording failures, uncertain results, other camera warnings and stop countdowns, even with a custom template. The manager can show multiple active warnings. Check storage, mode and temperature on the camera. A command acknowledgment alone cannot confirm recording.

The default second line can show `LOW BAT 20%`. A 20% threshold triggers at or below 20% and clears at 23%. The recovery point is capped at 100%, and a threshold of 100% warns for every valid reading. Low remaining time clears 10 seconds above its threshold. Disabling a threshold or losing valid data clears its warning.

## Link Pause

Choose **Pause camera link** in the Python manager. The module saves the setting and restarts with BLE disabled. Scanning, reconnection, keepalive and recording control stop. Pairings survive power loss. The C3-Zero shows steady blue and the C6 displays `LINK PAUSE`.

Choose **Resume camera link** or, outside maintenance, hold BOOT for at least 1.2 seconds but less than 8 seconds and release. The module saves the change before restarting. If saving fails, it stays paused. Return USER to inactive after restart. ARM and Combi use the current armed state and automatic start setting.

## Update and hardware checks

Single-slot 1.0 installations require a full USB installation on the ESP32. With the dual-slot layout from 1.1 or later, use the [update ZIP for your board](build-and-flash.md#release-packages). Record each camera model and firmware version, FC model and Betaflight version. Repeat these checks independently on C3 and C6.

1. Verify passthrough, updates and rollback on the 1.1 layout before checking 1.2. Keep separate results for each camera.
2. Check the original USER and two-line defaults during migration. Save all settings and read them back after a restart and a full power cycle. Compare C3 LED brightness at 5%, 25% and 100%.
3. Switch from two lines to four and back. Check line lengths, clearing and warning priority. Compare times, formats, capacity and units against the camera in video, photo and slow motion. Confirm stale values disappear on disconnect.
4. Cross the warning thresholds in both directions. Verify recovery, valid 0% battery readings and clearing on disconnect against the camera.
5. Pause in standby. Check BLE stays off, OSD clears and indicators agree across power cycles. Resume from the manager and BOOT separately. Confirm pairings remain, an initially active USER does not start recording, and unsafe or unresolved camera states block changes.
6. On a recovery bench, test interrupted saves and updates, retries, wrong-board packages, profile retention and rollback. Measure free heap, the largest available block and task stack usage under load.
