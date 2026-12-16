# Waveshare ESP32-C6-LCD-1.47 component

RotorREC imported the LCD and LVGL files from the Waveshare `ESP32-C6-LCD-1.47-Test` demo archive on 2026-08-24. The [official example](https://github.com/waveshareteam/ESP32-C6-LCD-1.47/tree/a1240f1d5e93fe0fc04feba335bb1addbdf25efb/examples/esp-idf/ESP32-C6-LCD-1.47-Test/main) provides a later reference for checking the six driver files. `Vernon_ST7789T.h` matches that reference. The other five files carry local modification notices.

See the [Waveshare notice](WAVESHARE-LICENSE.txt), the [Apache-2.0 text](LICENSE.Apache-2.0) and the [LVGL and font notices](../../THIRD_PARTY_NOTICES.md#dependencies-supplied-at-build-time).

Local board fixes verified on hardware:

- Initialize SPI2 with `spi_bus_initialize(SPI2_HOST, ...)`.
- Use a 40 MHz LCD SPI clock.
- Configure the physical 172x320 panel as a 320x172 application display using `LV_DISP_ROT_270`.
- Apply the 34-pixel offset to the Y axis after rotation.
- Use a 320x20 LVGL draw buffer.

MicroSD, Wi-Fi, RGB, and example UI applications are excluded. Source comments are translated into English; existing copyright and license headers are retained.
