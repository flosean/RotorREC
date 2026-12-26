# Building and flashing

## Release packages

Download the firmware for your board from [QuadREC v1.5.2 on GitHub](https://github.com/flosean/QuadREC/releases/tag/v1.5.2). Both boards support the same camera protocols. Each needs its own firmware image.

| Board | Blank board, migration from 1.0 or USB recovery | Existing dual-slot installation (1.1 or later) |
| --- | --- | --- |
| Waveshare ESP32-C3-Zero (4 MB) | `QuadREC-1.5.2-c3-usb.zip` | `QuadREC-1.5.2-c3-update.zip` |
| Waveshare ESP32-C6-LCD-1.47 (8 MB) | `QuadREC-1.5.2-c6-usb.zip` | `QuadREC-1.5.2-c6-update.zip` |

Compare the ZIP's SHA-256 hash with its entry in `SHA256SUMS.txt` before installing. In PowerShell, for example, run `Get-FileHash -Algorithm SHA256 .\QuadREC-1.5.2-c3-usb.zip` for the C3 USB package. If the hashes differ, stop and download the file again. Keep `QuadREC-1.5.2-notices.zip` with any firmware you redistribute. See the [third-party notices](../THIRD_PARTY_NOTICES.md#before-distributing-firmware).

### Install over ESP32 USB

1. Extract the matching **USB ZIP**, preserving its directory structure. Open the included `INSTALL.md` and follow its setup instructions.
2. Connect the ESP32 directly to the computer. Close any serial monitor and identify the ESP32 port.
3. From the extracted directory containing `flash_args`, run the flash command in `INSTALL.md` with that port. The ESP-IDF argument file supplies flash settings and offsets for `bootloader/bootloader.bin`, `partition_table/partition-table.bin`, `ota_data_initial.bin` and the board's `rotorrec_esp32c3.bin` or `rotorrec_esp32c6.bin`. Keep these files together. The app alone cannot install or migrate the partition layout.
4. Wait for flash verification to finish. Restart the board and check the USB log for `QuadREC 1.5.2`. Continue with [Betaflight setup](user-journey.md#3-configure-betaflight).

### Update a dual-slot installation

Keep the matching **update ZIP** intact. Connect the [wired manager](passthrough.md#update-packages) or [web configurator](../tools/web-configurator/README.md) through the flight controller's USB port. The web configurator also supports Wi-Fi maintenance on the ground. Select the update ZIP, let the module restart and wait for verification of the version and ELF fingerprint. This updates the inactive application slot and preserves the existing partition layout.

## Toolchain

To build from source, use ESP-IDF v5.5.5. Open the ESP-IDF terminal or run your SDK's export script so that `idf.py`, Python, CMake, Ninja and the RISC-V compiler are available.

### Application optimization and build cache

With IDF's default debug optimization profile, QuadREC uses `-O2` for C sources in `main` and `dji_camera_sdk`. IDF libraries, the bootloader, assertion level, watchdogs and CPU clock still use the board configuration. A non-default IDF optimization profile takes precedence. To step through the application at IDF's original optimization level, configure the same build directory with `-DQUADREC_OPTIMIZE=OFF`.

When available, ccache caches those two components. A first build must populate the cache. Rebuilding matching objects can then skip compilation. Ninja can already skip unchanged files. An existing compiler launcher or IDF-wide ccache setting takes precedence. Use `-DQUADREC_CCACHE=OFF` to disable the project launcher. CMake remembers both switches per build directory. Pass `ON` to restore either default.

## Board builds and first USB installation

Use a fresh build directory for each board. Old configurations may still target a single-app layout. The build rejects missing rollback, a wrong partition CSV or nonstandard board UART/Flash settings.

```powershell
.\tools\passthrough.ps1 -Board c3
.\tools\passthrough.ps1 -Board c6
.\tools\passthrough.ps1 -Board c3 -IdfArguments @('-p','COMxx','flash','monitor')
```

Select `c3` for C3-Zero or `c6` for the LCD board. The existing `c3-zero.ps1` wrapper also uses the C3-Zero build directory. You can also run `idf.py` directly in an ESP-IDF shell.

```sh
idf.py -B build-passthrough-c3 -DIDF_TARGET=esp32c3 -DSDKCONFIG=build-passthrough-c3/sdkconfig -DSDKCONFIG_DEFAULTS=config/sdkconfig.c3-zero.defaults build
idf.py -B build-passthrough-c6 -DIDF_TARGET=esp32c6 -DSDKCONFIG=build-passthrough-c6/sdkconfig -DSDKCONFIG_DEFAULTS=sdkconfig.defaults build
```

Component Manager downloads LVGL on the first C6 build. C3 excludes LCD dependencies and disables Component Manager.

## Output and version

`version.txt` supplies the firmware version, `1.5.2` for release **v1.5.2**. Application files are `rotorrec_esp32c3.bin` and `rotorrec_esp32c6.bin`. The update receiver checks the app descriptor against the board identity. Each image contains all camera adapters. The selection is stored in NVS.

For a first installation from source, `idf.py flash` or the wrapper above writes the bootloader, partition table, initial OTA metadata and app. Avoid `erase-flash` to retain existing pairing profiles. NVS remains at 0x9000 with size 0x6000.

To package a local build for later updates, run the command for your board.

```sh
python tools/rotorrec_manager.py pack build-passthrough-c3/rotorrec_esp32c3.bin build-passthrough-c3/quadrec-c3-update.zip
python tools/rotorrec_manager.py pack build-passthrough-c6/rotorrec_esp32c6.bin build-passthrough-c6/quadrec-c6-update.zip
```

The update ZIP contains only the application and its manifest. When sharing a build, supply [third-party notices](../THIRD_PARTY_NOTICES.md#before-distributing-firmware) alongside the ZIP. See [passthrough setup](passthrough.md).

## Flashing and monitoring

Replace `PORT` or `COMxx` with the actual serial port. Exit the monitor with Ctrl+]. If automatic download mode fails, hold BOOT, press and release RST, then release BOOT.

## LCD board requirements

- Physical panel: 172x320; application display: 320x172 landscape.
- LVGL rotation: `LV_DISP_ROT_270`; apply the 34-pixel offset on the Y axis after rotation.
- Draw buffer: 320x20 pixels; initialize SPI2 and use a 40 MHz LCD clock.

## Host tests

On Windows use Visual Studio C++ Build Tools, the Windows SDK and a Python environment with pyserial on PATH. The GUI check requires Tk. The web tests use Node.js.

```powershell
.\tools\test-all.ps1
python tests/test_manager_gui.py
node --test tests/test_web_configurator.mjs tests/test_bf_setup.mjs
```

Host tests and build commands do not flash hardware. See [verification status](verification-status.md) for hardware results.
