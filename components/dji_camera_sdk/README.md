# DJI camera SDK component

Source: DJI Osmo GPS Controller Demo, imported on 2026-08-24. Original license notices are preserved in `LICENSE`.

RotorREC builds the parts used by its three DJI adapters.

- `ble/` handles discovery, saved targets and notification setup. Action 2 and Nano process their own DUML messages under `main/camera/dji`.
- `protocol/` and `utils/crc/` validate the R SDK frames for pairing, version, recording, status subscription and status reports.
- `data/` separates command replies from camera approval. Each queue holds one message. Replies use fixed-size storage and status callbacks consume their input synchronously.
- `logic/` manages the connection and supported commands. Application-level recording confirmation stays in the R SDK adapter.

Unused GPS, key, mode-switch and demo status APIs have been removed. This subset is maintained with RotorREC. Run `tools/test-all.ps1 -Suite dji` from the project root after changing it.
