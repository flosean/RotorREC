# RotorREC documentation

Choose the [firmware package for your board](build-and-flash.md#release-packages). Follow the [quick start](../README.md#first-installation) to install RotorREC or use the [step-by-step guide](user-journey.md) for pairing, recording and troubleshooting. Check the [verification log](verification-status.md) to see which features have been tested on hardware.

## Setup and operation

| Task | Guide |
| --- | --- |
| Build and flash the ESP32 | [Toolchain, board profiles and USB installation](build-and-flash.md) |
| Connect the flight controller | [UART, USER switches and OSD](betaflight-setup.md) · [C3-Zero LEDs](esp32-c3-zero.md) |
| Select and pair a camera | [Action 2](action2.md) · [DJI R SDK pairing](user-journey.md#4-select-and-pair-a-camera) · [Osmo Nano](osmo-nano.md) · [GoPro](gopro.md) |
| Configure recording and warnings | [Camera settings, OSD templates and Link Pause](camera-settings.md) |
| Manage or update a module | [Open the configurator](https://flosean.github.io/RotorREC/) · [Browser guide](../tools/web-configurator/README.md) · [Phone over Wi-Fi](../tools/web-configurator/README.md#use-wi-fi-on-a-phone) · [Wired management and update packages](passthrough.md) |
| Check a recording or recover a connection | [Indicators and recording checks](user-journey.md#5-record-and-check-the-result) · [Recovery](user-journey.md#6-recover-connections-and-maintain-the-module) |

## Development

- [Architecture](architecture.md) and [requirements](requirements.md)
- [Configurator and firmware review](setup-review.md)
- [Build and test commands](build-and-flash.md#host-tests)
- [Passthrough design](passthrough-plan.md), [software audit](passthrough-audit.md) and [recording test plan](recording-completion-plan.md)
- [Changelog](../CHANGELOG.md) and [third-party notices](../THIRD_PARTY_NOTICES.md)
