# RotorREC setup and reliability review

RotorREC 1.3.0 changes since [v1.2.0](https://github.com/flosean/RotorREC/releases/tag/v1.2.0).

## Design choices

The controller already isolates the four adapters from Betaflight, the dashboard and the button. Keep the adapters separate. The most useful changes are at their boundaries, where a saved target, a live connection and a confirmed recording can disagree.

Three setup designs were considered. A wizard with a single next step is easy to start but forces returning users through unrelated steps. A generic form schema can cover many models but duplicates firmware validation. A status-driven page can guide a new pilot and still let a returning pilot jump to recording or OSD. The configurator now groups connection and camera controls under Device. Recording, OSD and Tools each have their own page. Hash navigation keeps forms mounted so drafts survive a page change.

The navigation and spacing follow [Linear’s approach to visual hierarchy](https://linear.app/now/how-we-redesigned-the-linear-ui). The forms use [Carbon’s progressive disclosure pattern](https://www.carbondesignsystem.com/building-blocks/core/patterns/forms) for advanced settings. The illustrations and icons are inline SVG. No external images, fonts or scripts are needed on the module hotspot.

- `settingsPolicy(info, selected, mode, autoStop)` controls model and mode visibility. For example, a USER switch does not need a stop-delay field. Preserve existing camera preferences across changes.
- `pairingBlock(info, selected)` explains what prevents pairing. A saved pause takes precedence over advice to exit Wi-Fi and hold BOOT.
- `sampleLayout(rows, lines, camera, extended)` validates templates with the protocol encoder, expands sample values and reports clipping. Firmware keeps authority over live data, warnings and the countdown.

The [CAMLINK setup guide](https://itsfpv.de/en-de/pages/camlink-quickstart) illustrates checking and confirming OSD placement. RotorREC adds a two-line shortcut alongside its four-line option and previews only changed messages. [ShutterLink](https://github.com/rover1312/shutterlink) lets users choose content for individual OSD slots. RotorREC pairs simple field choices with its existing templates. [ShutterBridge](https://shutterbridge.yarosfpv.com/en/docs/web-ui/) shows controls according to camera capabilities. RotorREC also checks the selected recording mode and firmware support. These are independent implementations. No third-party source was imported.

## Standards

The review used the [architecture](architecture.md), [requirements](requirements.md) and [recording rules](camera-settings.md) as the baseline. One important failure involved clearing a pending STOP before a pairing worker had been allocated. Failed requests now restore the previous stop and delay. An Action 2 reconnect worker can accept a handoff only once running. A failed camera-selection write or a same-camera restart should retain the old stop. An actual power cut between flash writes still needs a bench test.

The browser and firmware share template limits through regression cases. One remaining maintenance risk is the separate C and JavaScript formatting logic. Keep sample values labelled and test new tokens in both implementations. The desktop packaging script handles the current static relative imports. A new import form needs a packaging test.

## Spec

The review found that background refresh could interrupt typing, UART validation ran after the field was disabled and Wi-Fi pairing advice could hide Link Pause. These paths now have browser or policy coverage. Destructive GoPro searches require confirmation in the web and Tk pages and `pair --confirm` in the CLI. The desktop configurator can open without a server. Phone setup still requires firmware containing the new embedded page.

The USER switch can now supersede a previous failed STOP even when recording is still active. A BOOT command cancels a queued switch request. A rejected pairing, a missing profile write and a lost connection have distinct recovery paths. USB passthrough and Wi-Fi maintenance continue to suspend normal FC control. No new automatic FC configuration writes or camera commands were introduced.

## Remaining work in priority order

1. Verify old-camera isolation with two physical cameras, including failed storage, reconnect and cold boot. If a target cannot be saved, a previous target may return after power cycling. Check actual recorded files, especially after a failed STOP and a new start.
2. Run the [hardware checklist](user-journey.md#7-hardware-acceptance-checklist) on both boards. Include real phone sleep and Wi-Fi expiry, camera button events, interrupted updates, power cuts and BLE heap headroom. The GoPro worker still needs a transport and NVS fault-injection harness.
3. Test with a first-time pilot. Measure whether they choose FC USB, discover the correct UART and finish one confirmed recording without help. Keep the camera and layout saves separate until firmware supports a single verified transaction across sections.
4. Consider a device picker for nearby cameras before adding simultaneous cameras, automatic AUX assignment or remote preset changes. Those features need explicit target identity, channel conflict checks and per-model hardware tests. The current module operates one camera at a time.
