# Third-party notices

The [MIT License](LICENSE) covers RotorREC's original software and accompanying documentation. Third-party code, data and dependencies retain their own licenses and notices. Links in the protocol references identify sources of information.

## Hosted USB installer

GitHub Pages distributes [esptool-js](https://github.com/espressif/esptool-js) 0.7.1 (Apache-2.0) and its bundled dependencies. The [installer license file](https://flosean.github.io/RotorREC/web-installer/licenses.txt) includes the upstream notices for esptool-js, atob-lite and pako. The desktop ZIP and embedded configurator do not include this installer.

## Code included in the repository

### DJI Osmo GPS Controller Demo

[components/dji_camera_sdk](components/dji_camera_sdk/README.md) contains a modified subset of [DJI's demo](https://github.com/dji-sdk/Osmo-GPS-Controller-Demo/tree/92fe23e5a749f189593f980a26a105c3bb66aa1c). Copyright (c) 2025 SZ DJI Technology Co., Ltd. The linked revision is the source used for verification.

Keep the [complete upstream notice](components/dji_camera_sdk/LICENSE) and the headers in the source files. The demo carries the MIT text and references the [DJI Developer EULA](https://developer.dji.com/policies/eula/). The headers also carry DJI's proprietary information notices. Section 3.5 of the EULA addresses how restrictions interact with open-source component licenses. The upstream notice separately identifies the R SDK protocol documents as subject to the EULA. No copy of those documents is included here.

### Waveshare LCD and Espressif ST7789 driver

The C6 [display component](components/waveshare_c6_lcd/README.md) contains six files from the Waveshare ESP32-C6-LCD-1.47 example. The [official example](https://github.com/waveshareteam/ESP32-C6-LCD-1.47/tree/a1240f1d5e93fe0fc04feba335bb1addbdf25efb/examples/esp-idf/ESP32-C6-LCD-1.47-Test/main) and its [Apache-2.0 notice](https://github.com/waveshareteam/ESP32-C6-LCD-1.47/blob/a1240f1d5e93fe0fc04feba335bb1addbdf25efb/LICENSE) were used to verify file provenance. The original import came from the vendor demo archive.

- Copyright 2026 Waveshare. See the [Waveshare notice](components/waveshare_c6_lcd/WAVESHARE-LICENSE.txt).
- `Vernon_ST7789T.c` and `Vernon_ST7789T.h` retain the 2021–2022 Espressif Systems (Shanghai) CO LTD headers.
- The [Apache License 2.0](components/waveshare_c6_lcd/LICENSE.Apache-2.0) is included. Each modified driver file identifies the RotorREC changes.

### Action 2 test data

The 18-byte `02/71` sample in [storage_limits](tests/dji_action2_test.c) comes from [FPVShutter's published packet capture](https://github.com/FPVShutter/FPVShutter/blob/ca0a7d7173de12a5ab10f6075ee7c39fb4c007e9/src/dji_action_camera.cpp#L352-L365), copyright (c) 2026 rover1312. It is used in host tests only. See the [MIT notices](docs/licenses/action2-mit.txt).

## Dependencies supplied at build time

| Dependency | Used by | Terms and attribution |
| --- | --- | --- |
| [ESP-IDF v5.5.5](https://github.com/espressif/esp-idf/tree/v5.5.5) | All firmware | Espressif's original code uses Apache-2.0. Individual libraries and binary components have their own terms. See the [SDK copyright and license inventory](https://docs.espressif.com/projects/esp-idf/en/v5.5.5/esp32c6/COPYRIGHT.html). |
| [LVGL 8.3.11](https://github.com/lvgl/lvgl/tree/v8.3.11) | C6 display | Copyright (c) 2021 LVGL Kft. [MIT license](docs/licenses/lvgl-8.3.11.txt). Resolved through [the dependency lock](dependencies.lock). |
| [Montserrat Medium 7.200](https://github.com/JulietaUla/Montserrat/blob/v7.200/OFL.txt) and [Font Awesome 5 Free Solid 5.9.0](https://github.com/FortAwesome/Font-Awesome/blob/5.9.0/LICENSE.txt) | LVGL's 14 px and 20 px built-in fonts on C6 | The generated glyph tables include text and symbols. [Font copyrights and SIL Open Font License 1.1](docs/licenses/display-fonts.txt). |

The desktop manager imports [pySerial 3.5](https://github.com/pyserial/pyserial/blob/v3.5/LICENSE.txt) from the user's Python environment. The browser configurator uses local JavaScript modules and browser APIs. Neither the Python runtime nor pySerial is bundled with the firmware.

## Protocol references

These sources informed packet fields, identifiers and interoperability tests. The adapters in [main/camera](main/camera) implement their own control flow. The imported DJI code and the test packet are identified separately above.

- **DJI Action 2.** [Florian Sauvé's mode and format tables](https://github.com/FLORIANSV35/MSP-control-dji-action2/blob/7050a8a9153d92dcbb06e0ff9f6fab7f09cb8b64/dji_action2/dji_action2.ino#L852-L963) informed the mode query, format display and optional switch to video. See the [MIT notices](docs/licenses/action2-mit.txt). [OpenSlate](https://github.com/myaicloud/OpenSlate/blob/348e21f11199f657def01cd2e89e9cdb3c40e95c/src/dji_camera.cpp#L683-L710) by FPVRookie documented the battery field offsets. Its [GPL and additional terms](https://github.com/myaicloud/OpenSlate/blob/348e21f11199f657def01cd2e89e9cdb3c40e95c/NOTICE) cover its own implementation. RotorREC uses the field layout and does not bundle that implementation.
- **DJI Osmo Nano.** The [Nano protocol notes](docs/osmo-nano.md#protocol-references) credit GarminOsmoNano, Osmosis, DJI-ESP32-Remote and Action Multicam Remote for advertisement, session and camera-state observations.
- **GoPro.** The [Open GoPro BLE specification](https://gopro.github.io/OpenGoPro/docs/) defines the interface. The GoPro SDK and its example applications are not bundled.
- **Betaflight.** The [MSP and mode references](docs/betaflight-setup.md#reference-sources) document communication with separately installed flight controller firmware.

## Before distributing firmware

1. Identify the exact target, SDK version, linked components and assets in the build. Review the linker map and the matching SDK component notices, including any prebuilt radio libraries.
2. Include [RotorREC's MIT license and copyright notice](LICENSE) and the [DJI notice](components/dji_camera_sdk/LICENSE) for all targets. For C6 also include the Waveshare, Espressif, LVGL and font notices above.
3. Keep the validated update ZIP unchanged. The updater expects only `manifest.json` and `app.bin`. Supply the notices alongside the ZIP or in the enclosing release package.
4. Check the components in the final binary for any additional license texts, modification notices, attribution or source distribution requirements.
