# Betaflight UART control and OSD

**Hardware status:** The project owner has tested Betaflight UART communication and OSD functionality on real hardware and confirmed that both work correctly. Confirmation recorded on 2026-09-18.

## Operation

In the default USER mode, activating **USER1** requests a start and deactivating it requests a stop. Select USER1–4 in RotorREC and set the AUX channel, direction and range in Betaflight Modes.

RotorREC v1.5.0 also supports ARM, Button, Combi and Off. ARM and Combi use the flight controller's armed state. You can enable automatic start and stop independently and delay stopping by 0–30 seconds after disarm. Rearming cancels the delay. See [camera settings](camera-settings.md) for details.

After startup, UART loss, RXLOSS, or FAILSAFE recovery, hold USER1 inactive for at least 200 ms before activating control. This initial inactive position does not stop an existing recording. During normal operation, each stable mode change produces one explicit start or stop request; a failed request does not cause repeated toggling.

In USER mode, the current switch request waits for camera readiness and valid status. A newer switch position replaces it. Invalid FC data clears unexecuted switch edges and requires a return to the inactive position. During the same control session an accepted STOP waits for valid FC and camera status. After a restart, current source builds show [a reminder if the camera is still recording](camera-settings.md#changing-batteries). Camera buttons and BOOT remain available. ARM mode can retry its requested start after 20 seconds with fresh status. An accepted manual stop overrides that intent until a new ARM transition.

The desktop [OSD placement tool](../tools/web-configurator/README.md) reads the FC identity, modes, canvas and Custom Message positions. It writes only an explicitly reviewed placement, rechecks disarmed/failsafe status before each write and save, and verifies the result. UART and USER assignments remain in Betaflight Configurator. This tool is separate from module Wi-Fi maintenance.

## Default wiring

| Board | ESP32 TX to FC RX | ESP32 RX to FC TX |
| --- | --- | --- |
| ESP32-C6-LCD-1.47 | GPIO18 | GPIO19 |
| ESP32-C3-Zero | GP0 | GP1 |

Connect GND to GND. C3 GPIO18/19 are USB pins and must not use the C6 wiring. See [C3 wiring](esp32-c3-zero.md).

- Use 3.3 V logic, 115200 baud, 8N1, no inversion, and no flow control. USB remains available for power and logs.
- For initial bench tests, power the ESP32 over USB. Do not connect battery voltage to GPIO or combine supplies without checking the power circuit.
- Select an unused FC UART and enable standard bidirectional MSP at the same baud rate. Do not share a receiver, GPS, or video transmitter UART.
- RotorREC writes Custom Messages to the FC; the existing video transmitter/goggles OSD path stays in place. The ESP32 is not a DisplayPort video device.
- The supported update images require the fixed board pins above and UART enabled at 115200; CMake rejects changes to these settings even if `menuconfig` exposes them. Set the initial USER1-USER4 default (permanent IDs 40-43) in `RotorREC serial bridge`, or save a USER override with the manager without rebuilding.

## Automatic UART direction

RotorREC 1.5.0 checks the two module signal pins on every boot. It keeps the board's pin pair and 115200 baud. Select the wired FC UART number as before. This feature cannot detect a different port, a different baud rate, inversion, or incorrect power or ground wiring.

| Module | Standard TX / RX | Swapped TX / RX |
| --- | --- | --- |
| C3-Zero | GP0 / GP1 | GP1 / GP0 |
| C6-LCD-1.47 | GPIO18 / GPIO19 | GPIO19 / GPIO18 |
| Mini R1 and R4 | GPIO21 / GPIO20 | GPIO20 / GPIO21 |

RotorREC starts with both pins as inputs and checks how they respond to weak pull resistors. Three consistent samples select a candidate. Camera automation and OSD still require a supported MSP API and a Betaflight identity. The module keeps the selected direction after a successful handshake through link loss and maintenance. It checks again at the next boot. Disconnect power before changing wires.

In Auto, if both lines stay high, the module listens for a valid RotorREC management HELLO and keeps checking the pins. A USB passthrough connection can identify the direction for that boot. A silent FC with strong pull-ups on both pins may still fail to establish MSP at the next cold start.

### Manual direction

Starting with 1.4.1, use a fixed direction only if Auto fails after a normal cold start. Check the actual wiring against the table. When both pins stay high, the module cannot tell if your choice is wrong. A wrong choice can connect two outputs and prevent communication.

1. Save your [module Wi-Fi credentials](../tools/web-configurator/README.md#use-wi-fi-on-a-phone). Connect over USB or module Wi-Fi.
2. Open **Device → Module → Wiring guide**. Choose **Standard** or **Reversed** (the Swapped column). Check the signal paths for the connected board. Select **Save direction** and check the setting shown for the next startup. This leaves the active connection unchanged.
3. Exit setup and fully power-cycle the FC and module. Verify OSD updates and the switch without opening passthrough. **Tools → Control history** can then show the actual TX/RX pins and whether Betaflight was identified.
4. If passthrough fails, stop recording and keep the FC disarmed. After normal startup hold BOOT for at least 8 seconds and release to enter Wi-Fi maintenance. Restore **Auto**, save and exit Wi-Fi. The existing camera and maintenance checks still apply.

Fixed modes use only the board's original pin pair. A conflicting detected transmitter, unstable samples or a stuck-low line prevent transmission. The module never tries the opposite direction in a fixed mode. Factory reset restores Auto. Clearing camera pairings preserves this setting.

The desktop and web managers show **Module UART** in the control history on supported firmware. **Management only** means no Betaflight identity has been confirmed this boot. **Betaflight identified this boot** records an earlier handshake. Check the FC input age for freshness.

Automatic detection runs in application firmware. It provides no protection during ROM boot, recovery or rollback to an older image. The Mini boards have a series resistor on the GPIO21 side only. Use the standard wiring for installation and recovery. This feature still needs physical verification.

## Flight controller setup

1. Enable MSP at 115200 baud on the selected UART. RotorREC checks `BTFL` and MSP API major 1, minor >=47 before controlling the camera. The target is Betaflight 2025.12 or newer.
2. Use the desktop [AUX detector](../tools/web-configurator/README.md#find-the-recording-switch) to identify the switch and direction. Assign **USER1** to the desired range in Betaflight Modes. Repeat detection to check actual USER activation.
3. If USER1 is missing, check PINIO/USER support and existing `pinio_box` assignments. Betaflight exposes USER modes monitored by PinioBox. Do not overwrite all assignments or repurpose existing PINIO resources; some boards use them for video transmitter power. Select an unused USER mode and match its ID in RotorREC if needed.
4. Enable and position **Custom Message 1** and **Custom Message 2** in the OSD layout. Optional four-line mode also requires 3/4. Fresh two-line setups leave 3/4 untouched; after four-line use, RotorREC continues clearing its previously owned 3/4 in two-line mode. See [camera settings](camera-settings.md).

## OSD display

| Element | Examples |
| --- | --- |
| Custom Message 1 | `CAM REC`, `CAM STANDBY`, `CAM BUSY`, `CAM STATUS ?`, `CAM NO LINK` |
| Custom Message 2 | `CAM BAT 53%`, or `CAM BAT --` when no valid value is available |

Recording status comes from the camera, not from switch position or command acknowledgement. Action 2 battery data represents the verified camera percentage; separate camera/display-module battery values are not claimed.

Text updates when changed and is resent on reconnection. A five-second RAM refresh restores text after an FC restart too fast to be detected by polling. RotorREC never writes EEPROM. OSD writes require acknowledgements; failed writes remain eligible for retry, while rejection suspends OSD writes until a new MSP session.

**If the ESP32 loses power or the UART cable disconnects, it cannot clear the FC's last text. Custom Messages may remain visible because there is no FC-side TTL. A static `CAM REC` is not proof that the module is still connected.** BLE loss with working UART can update the text to `CAM NO LINK`.

## Implementation and verification

- Dedicated UART1 task with native MSPv2, CRC, fragmented receive handling, a 256-byte payload limit, noise recovery, and a 150 ms reply timeout. Status polling is approximately 10 Hz, slowed on errors; only one request is outstanding at a time.
- `MSP_BOXIDS` refreshes every five seconds, reading its 32-ID pages in order before mapping permanent IDs to `MSP_STATUS` bits. Extended flags support more than 32 modes; bit 40 is not hard-coded. Missing, incomplete, oversized or malformed mappings prevent control.
- FAILSAFE mode and FAILSAFE, RX_FAILSAFE, and BOXFAILSAFE arming-disable flags block recording changes. Invalid replies and UART timeouts do not mean the switch is inactive.
- Requests are limited to API_VERSION, FC_VARIANT, BOXIDS, STATUS, and SET_TEXT. No RC injection, ARM, motor, PID, FC settings, or EEPROM writes are sent.
- Camera commands run outside the UART polling task and share gating with BOOT. Action 2 waits for a fresh 02/70 state after acknowledgement; unverified 02/80 fields cannot overwrite confirmed state.
- Host tests cover framing, noise, CRC, length, mode ordering, extended bits, failsafe flags, 20 switch cycles, duplicate prevention, readiness, busy state, timer rollover, unknown battery, and OSD text.
- UART and OSD operation are hardware verified by the project owner. No specific board/FC firmware combination, cycle count, or complete fault-injection matrix was supplied with that confirmation; repeated stress and fault tests remain separately tracked.

## Repeatable bench checks

Remove propellers before testing.

1. Confirm UART/API and USER mode detection. Compare OSD state and battery with the camera.
2. Start inactive, then perform 20 active/inactive cycles. Confirm one recording command per transition and matching OSD updates.
3. Use the camera's own record button and confirm the OSD follows actual status.
4. During recording, test receiver, UART, and BLE loss. Confirm missing control data does not send stop. After recovery, return the switch inactive before trying a new command.
5. Restart the module and FC independently. Check startup behavior with an active switch and observe the stale-text limitation.

## Reference sources

- [Modes and permanent IDs](https://betaflight.com/docs/wiki/guides/current/Modes) and [PinioBox / USER visibility](https://betaflight.com/docs/wiki/guides/current/Pinio-and-PinioBox).
- [MSP_BOXIDS and packed mode flags](https://github.com/betaflight/betaflight/blob/master/src/main/msp/msp_box.c).
- [MSP_STATUS and SET_TEXT handling](https://github.com/betaflight/betaflight/blob/master/src/main/msp/msp.c) and [MSPv2 text constants](https://github.com/betaflight/betaflight/blob/master/src/main/msp/msp_protocol_v2_betaflight.h).
- [Failsafe flags](https://github.com/betaflight/betaflight/blob/master/src/main/fc/runtime_config.h) and [RXLOSS handling](https://github.com/betaflight/betaflight/blob/master/src/main/flight/failsafe.c).
- [Waveshare C6 resources](https://docs.waveshare.com/ESP32-C6-LCD-1.47/Resources-And-Documents).

These references were reviewed on 2026-09-12. Upstream master is not necessarily the firmware running on a particular FC.
