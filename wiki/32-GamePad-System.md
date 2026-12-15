---
title: "GamePad software"
tier: proposal
status: open
sources:
  - "https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/menu/README.md"
  - "https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/libwup/README.md"
  - "https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/kernel/README.md"
  - "https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/emulator/README.md"
  - "https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/installer/README.md"
  - "https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/menu/app/ui.c"
  - "https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/libwup/docs/apps.md"
  - "https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/menu/docs/architecture.md"
  - "https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/libwupstream/tools/standin.py"
  - "https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/CONTRIBUTING.md"
  - "https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/menu/app/remote.c"
  - "https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/menu/docs/install.md"
  - "https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/menu/app/apps.c"
updated: 2026-12-15
tags: [ps5, gamepad]
---

# GamePad software

These tasks cover dependencies and optional tools, **not features to copy into the PS5 app**. Close an upstream-only item by recording the compatible version, where the function lives and what interaction must keep working. A destructive operation is not a test requirement.

## Menu and setup

Use the upstream menu, installer and their documentation.[16][38][68]

- [ ] **H01** Record WUP-010, supported firmware, menu version, region and Stream availability. Explain unsupported stock devices without offering to modify them.
- [ ] **H02** Reference the Wii U installer, existing-version transition, removal, update and recovery notes. Keep alternate Wi-Fi and UART tooling upstream. Do not package firmware.[85]
- [ ] **H03** Check manual start, Autoboot, return to stock, app exit, sleep or power loss and safe return to the menu. No PS5 control of boot settings.
- [ ] **H04** Review app selection, controller shortcuts, status bar, signal, clock, battery and on-screen keyboard. Ensure Stream entry and return preserve focus.
- [ ] **H05** Cover network scan, hidden networks, join, forget, reconnect and timeouts. Confirm both devices can communicate without internet access.
- [ ] **H06** Review appearance, theme, audio cues, brightness, region, time format, time zone, developer settings, storage, reset and update notices. Keep all on the pad.[67]
- [ ] **H07** Track App Store catalogs, repository add/remove, previews, install, update, deletion and low space. Test that the PS5 path needs no third-party store app.[90]
- [ ] **H08** Track app folders, optional password-protected file sharing and Netloader. A streaming session must not depend on file sharing or developer mode.
- [ ] **H09** Check TV remote, learned codes and the TV button outside Stream. Do not discard existing pad settings.[84]
- [ ] **H10** Keep app catalog, website, release metadata, firmware compatibility, troubleshooting and user help links current. External apps are not bundled dependencies.[73]

## GamePad runtime and developer tools

Upstream owns the kernel, SDK, app format and hardware drivers.[35][36][69]

- [ ] **L01** Review display initialization, buffers, fades, backlight, input, power and shutdown. Require the physical pad to return to usable controls and brightness.
- [ ] **L02** Track CPU, memory limits, scheduler, semaphores, time, interrupt and app lifecycle, API version, allocation and cleanup. Do not move the 3DS runtime onto the pad.
- [ ] **L03** Review audio, video decoder, camera, microphone, rumble, light, radio, touch, NFC, infrared, sensor bar and storage drivers against actual Stream exposure.
- [ ] **L04** Track C/C++ runtime, SDK headers, app metadata, icons, `.wup` packaging, files, graphics, LVGL, widgets, fonts, keyboard and library loading. No new client unless a demonstrated gap requires it.
- [ ] **L05** Review sockets, DNS, threads, HTTPS roots, dependencies, compression and RAM limits. Do not assume every SDK function is remotely accessible.
- [ ] **L06** Index build, pack, send, log, monitor, call, serial and dependency tools. Preserve test coverage for memory, kernel, input, HTTPS, sockets, C++, threads, UI, file transfer and launch.
- [ ] **L07** Track menu release, catalog generation, Stream embedding, installer previews, artifact checks and upstream license notices. Never mix a GamePad `.wup` app with a Wii U install package.

## Test environments

The firmware emulator and Stream stand-in have different purposes.[37][70]

- [ ] **J01** Use the protocol stand-in for session, report and timeout tests. Record missing physical behavior explicitly.
- [ ] **J02** Review optional firmware emulator support for boot, display, input scripts, touch, sound, virtual devices, headless runs, screenshots and tracing. Use only permitted local inputs.
- [ ] **J03** Separate emulator results from physical GamePad timing, radio, camera, sensor and battery tests. Keep private dumps outside the project.

[3DS on PS5](00-Home.md) · [[00-Home]]<br>
[Wii U GamePad](30-GamePad.md) · [[30-GamePad]]<br>
[Stream checklist](31-Stream.md) · [[31-Stream]]<br>
[File and function index](06-Source-Index.md) · [[06-Source-Index]]

## Sources

[16] https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/menu/README.md

[35] https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/libwup/README.md

[36] https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/kernel/README.md

[37] https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/emulator/README.md

[38] https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/installer/README.md

[67] https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/menu/app/ui.c

[68] https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/libwup/docs/apps.md

[69] https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/menu/docs/architecture.md

[70] https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/libwupstream/tools/standin.py

[73] https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/CONTRIBUTING.md

[84] https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/menu/app/remote.c

[85] https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/menu/docs/install.md

[90] https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/menu/app/apps.c
