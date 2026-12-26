# DJI Action 2

Select `action2`, restart the module and [pair the camera](user-journey.md#4-select-and-pair-a-camera). Action 2 is the default on a new installation. If the module already has a saved camera, turn it on and wait for reconnection. Startup, connection and status checks leave the camera's shooting mode unchanged.

## Start and stop recording

Set the camera to video. Once the camera reports standby, briefly press BOOT or use the configured Betaflight control. Check the camera and OSD before taking off. After stopping, wait for the camera to finish saving before removing power.

| Display | What to do |
| --- | --- |
| `VIDEO` and `4K60 4:3` | Check the format in standby. Change resolution and frame rate on the camera. |
| `!SELECT VIDEO` | Select video on the camera. |
| `REC STARTING` | Wait for `CAM REC`. The camera has yet to confirm recording. |
| `CAM REC ~00:12` | Recording is confirmed. The tilde marks elapsed time estimated from the observed start. |
| `CAM BUSY` | Wait for the camera to finish saving. |
| `!STORAGE FULL` | Free space on the active storage medium before starting another recording. You can still request a stop. |
| `!CHECK STORAGE` | The camera reports zero total and available space. Check the selected medium. |

Before starting, RotorREC checks the active medium with `02/71` after any switch to video. It waits up to about 500 ms. A failed write, rejected or malformed response, or timeout after a prior valid capacity reply in this session blocks that start. A silent camera that has never supplied capacity this session keeps the legacy recording path. Stopping skips the query.

### Switch from photo standby to video

**Automatic switching is off by default.** To enable it, select Action 2 in the web configurator or desktop manager, save the camera selection and restart. Enable the Action 2 option, save settings and restart again. The [manager CLI](camera-settings.md#command-line-examples) accepts `settings --action2-auto-video` and `settings --no-action2-auto-video`.

On a start request, RotorREC checks the mode again. With automatic switching enabled and photo standby confirmed, it sends one request to switch to video. It must then read back video mode and receive a fresh idle status before sending the recording command. If either check fails, that start request ends. Stopping a recording never requires a mode change.

Some older cameras only answer the recording status query. RotorREC can still start recording if automatic switching is off, the camera has never supplied a mode in this session, the mode query was sent successfully but received no reply, and standby is still current. A failed write or an explicit error blocks that start.

## Read the display

The C6 LCD shows mode, format and battery level. In standby it also shows free and total capacity, plus estimated recording time remaining in video mode. Betaflight uses two lines by default. This [four-line OSD](camera-settings.md#four-line-osd) example shows video standby.

```text
CAM STANDBY
B94% R20:22
4K60 4:3
MEM 18445MB
```

`MEM` means free space on the selected medium. The reply cannot reliably distinguish internal storage from a microSD card in an attached module. The camera estimates remaining time for the current video format. Capacity and remaining time disappear outside standby. Missing or stale values display as `--`. If RotorREC reconnects during a recording, it leaves elapsed time unknown.

Custom layouts can use `{total}`, `{voltage}`, `{bat_temp}` and `{current}`. Temperature comes from the battery sensor. It cannot tell you whether the camera body is overheating. Current is experimental. The test camera reported zero even as its battery level fell, so do not use this reading to estimate power consumption.

## Protocol and verification

| DUML command | Behavior and reference |
| --- | --- |
| `02/70`, `02/71` | Poll status every 0.5 seconds and capacity every 3 seconds in standby. Only `0x81` confirms recording. See [FPVShutter's status and storage samples](https://github.com/FPVShutter/FPVShutter/blob/ca0a7d7173de12a5ab10f6075ee7c39fb4c007e9/src/dji_action_camera.cpp#L309-L378). |
| `02/EB`, `02/19`, `02/E1` | Poll mode every 2 seconds and query format only in video mode. Unrecognized formats show as unknown. See [Florian Sauvé's mode and format tables](https://github.com/FLORIANSV35/MSP-control-dji-action2/blob/7050a8a9153d92dcbb06e0ff9f6fab7f09cb8b64/dji_action2/dji_action2.ino#L852-L963). |
| `0D/02` | Poll battery data every 2 seconds. Readings expire after 10 seconds. See [OpenSlate's battery field offsets](https://github.com/myaicloud/OpenSlate/blob/348e21f11199f657def01cd2e89e9cdb3c40e95c/src/dji_camera.cpp#L683-L710). |

If the BLE link stays up but `02/70` replies stop for 15 seconds, RotorREC tries to restore the session once when no recording command or mode change is pending. After another 5 seconds without a reply, it reconnects to the saved target. Reconnecting alone does not resend the shutter command.

The [verification log](verification-status.md) records a C6 reconnect and standby readings from a physical Action 2. Host tests cover the optional mode switch and command failures. Verify the switch, recording, file playback and link recovery on your hardware. See the [third-party notices](../THIRD_PARTY_NOTICES.md) and [MIT notices for Action 2 references and test data](licenses/action2-mit.txt).
