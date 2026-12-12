# RotorREC C3 Mini R4

ESP32-C3FH4, 4 MB embedded flash, 40 MHz crystal, no display. The build profile is `r4` and the OTA board ID is `rotorrec_c3_mini_r4`. Mini R1 and C3-Zero have separate identities.

## Wiring

Use regulated 5 V power and a common ground. UART logic is 3.3 V.

| Connection | Signal |
| --- | --- |
| J1 pins 1, 2 | FC 5 V, GND |
| J1 pin 3 | GPIO20 RX from FC TX |
| J1 pin 4 | GPIO21 TX via 510 Ω to FC RX |
| J2 pads 1–4 | USB 5 V, D− (GPIO18), D+ (GPIO19), GND |
| JP1 | Square B is GPIO9, round G is ground. Normally open |
| SW1 | Hardware reset via EN |

UART1 carries MSP and serial management at 115200 8N1. J2 provides native USB flashing and the console. The ESP32-C3 ROM can print on UART0 TX (GPIO21) before firmware takes control. Check FC startup including power cycles on the bench. See [Espressif boot control](https://documentation.espressif.com/esp32-c3_technical_reference_manual_en.pdf#page=200) and [USB Serial/JTAG](https://docs.espressif.com/projects/esp-idf/en/v5.5/esp32c3/api-guides/usb-serial-jtag-console.html).

## Installation

Run `./tools/passthrough.ps1 -Board r4`. The wrapper isolates the R4 sdkconfig and build directory. The app uses the two OTA slots in `config/partitions-c3.csv`.

For first installation, connect USB to J2. Short B to G on JP1, press and release SW1, then open JP1. Run the following with the actual serial port. After flashing, tap SW1 with JP1 open. See [ESP32-C3 download mode](https://docs.espressif.com/projects/esptool/en/latest/esp32c3/advanced-topics/boot-mode-selection.html).

```powershell
./tools/passthrough.ps1 -Board r4 -IdfArguments @('-p','COMxx','flash','monitor')
```

Alternatively, the merged `Mini_R4_factory.bin` is for a blank board at address `0x0`. It overwrites the NVS region. Subsequent R4 updates use `Mini_R4_OTA.zip` through the updated manager or web configurator. The packaged application is board-specific. Use USB for an existing installation with an older board ID.

## Indication and controls

LED1 is active-high green on GPIO4 and LED2 is active-high red on GPIO10. Both use hardware PWM at 5 kHz, with 1–100% brightness and a 5% default.

| Display | Meaning |
| --- | --- |
| Red slow blink | Disconnected |
| Red fast blink | Scanning, pairing or reconnecting |
| Green steady | Ready, idle |
| Green slow blink | Recording confirmed |
| Both fast blink | Pending action, warning or uncertain camera state |
| Both steady | Link Pause |
| Red and green alternating every 0.5 s | Wi-Fi maintenance |

Once normal startup completes, bridge JP1 and release without pressing SW1. With the camera ready, a short contact (60 ms to under 1.2 s) requests a recording toggle. Holding for 1.2 to under 8 seconds requests pairing or resumes a paused link. Holding at least 8 seconds requests Wi-Fi maintenance. Ground-only operations require the existing ground and camera checks. Save Wi-Fi credentials before using this shortcut. In Wi-Fi mode, hold for at least 1.2 seconds and release to exit.

Bench checks remain necessary for LED brightness, USB enumeration, startup with the FC, MSP, BLE camera control, Wi-Fi, RF performance, OTA rollback and supply temperature.
