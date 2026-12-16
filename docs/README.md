# RotorREC documentation

Start with the [project quick start](../README.md#first-installation) or [繁體中文完整操作指南](user-journey.md). The [verification log](verification-status.md) distinguishes hardware observations from software tests.

## Setup and operation

| Task | Guide |
| --- | --- |
| Build and flash the ESP32 | [Toolchain, board profiles and USB installation](build-and-flash.md) |
| Connect the flight controller | [UART, USER switches and OSD](betaflight-setup.md) · [C3-Zero LEDs](esp32-c3-zero.md) |
| Select and pair a camera | [Action 2](action2.md) · [DJI R SDK pairing](user-journey.md#4-選相機與對頻) · [Osmo Nano](osmo-nano.md) · [GoPro](gopro.md) |
| Configure recording and warnings | [Camera settings, OSD templates and Link Pause](camera-settings.md) |
| Manage or update a module | [Browser and ground Wi-Fi](../tools/web-configurator/README.md) · [Wired management and update packages](passthrough.md) |

## Development

- [Architecture](architecture.md) and [requirements](requirements.md)
- [Build and test commands](build-and-flash.md#host-tests)
- [Passthrough audit](passthrough-audit.md) and [recording test plan](recording-completion-plan.md)
- [Changelog](../CHANGELOG.md) and [third-party notices](../THIRD_PARTY_NOTICES.md)
