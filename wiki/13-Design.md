---
title: "How the parts fit"
tier: proposal
status: open
sources:
  - "https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/README.md"
  - "https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/libwupstream/wupstream.h"
  - "https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/ARCHITECTURE.md"
updated: 2026-12-15
tags: [ps5, design]
---

# How the parts fit

**Proposed:** compile on the computer. Run the resulting game on PS5. Use the original GamePad as a second screen and controller. No Wii U emulator, remote PC game session or per-frame code generation.

## Build once per game

3Dii U converts ARM code to C, then targets PowerPC and GX2. Its tree includes a modified 3dsrecomp, a desktop trial and Wii U platform code.[1][12] Start from that exact fork for comparison. Preserve the portable work where permitted. Do not translate the Wii U executable or treat its shaders as PS5 binaries.

| Part | Input | Output / rule |
| --- | --- | --- |
| Builder | Local game, optional update, add-ons and mods | A sealed work folder. Source files stay unchanged. |
| Analyzer | Validated program, modules and data | Entry points, generated C, initial shader states and unresolved work. |
| Compiler | Generated C and target runtime | x86-64 game linked to the native title. No runtime loader of arbitrary generated code. |
| Packager | Executable, content, artwork, runtime dependencies | One private title folder and matching manifest. No Wii U packaging keys or Wii U installer. |
| PS5 runtime | Immutable content and separate user data | Game services, top and lower images, mixed audio and input. |
| Optional Stream host | Lower image, sound, selected device | GamePad display and speakers; returns buttons, touch and permitted sensors. |

## Interfaces to freeze before parallel work

| Owner | Contract | Stop condition |
| --- | --- | --- |
| Build | `BuildSpec`: program ID, region, source digests, ordered layers, compiler and profile revisions, target, options | Wrong base or incompatible options; no partial package. |
| CPU | 32-bit guest addresses, checked translation, deterministic ticks and dispatch errors | Unknown target reports a location in local diagnostics; never silently skip. |
| Display | `ScreenPair`: same sequence, timestamp, orientation, size, stride and lease per surface | Don’t present mixed frames, reuse live buffers or crop a TV screenshot. |
| Audio | Timestamped sample blocks, distinct TV and pad readers | A stalled pad cannot stall the TV or advance the game clock. |
| Input | `InputSample`: source, session, sequence, time, buttons, axes, contact, motion | Reject stale sessions. Release held controls on loss, system interception or ownership change. |
| Storage | Per-user game identity plus variant and schema. Keep test title ID separate. | Never write through to the import, reuse another user’s data or silently move a save. |

Use C interfaces at platform boundaries. Verify the generated code’s standard library, threading, memory, math and graphics requirements against the selected runtime before a full port. The 64-bit reference reserves a large virtual address space; do not assume the PS5 title can use the same mapping.[12]

## Display and timing

Keep separate top and lower surfaces. Compose the TV locally. Give a separate sender the newest completed image only. Never call the pacing video function on the game thread. Stream repeats frames when the source is slower than the display.[10] Keep a bounded audio queue and measure drift, skipped frames, encoding time and input delay. Drop stale pictures rather than building a queue of old ones. Limit memory and CPU use before enabling texture packs or additional views.

If direct transmission cannot meet the budget, keep TV play working and record why. An optional desktop relay would only forward the second screen and controls. It is a separate experiment, not acceptance of direct support.

[3DS on PS5](00-Home.md) · [[00-Home]]<br>
[Build plan](11-Build-Plan.md) · [[11-Build-Plan]]<br>
[Wii U GamePad](30-GamePad.md) · [[30-GamePad]]

## Sources

[1] https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/README.md

[10] https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/libwupstream/wupstream.h

[12] https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/ARCHITECTURE.md
