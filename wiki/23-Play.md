---
title: "Play and saves"
tier: proposal
status: open
sources:
  - "https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/port/wiiu/frontend_wiiu.cpp"
  - "https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/tools/wiiu_diagnostics/SAVE_STATES.md"
  - "https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/port/wiiu/screen_layouts.h"
  - "https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/port/wiiu/gx2_backend.cpp"
  - "https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/builder/saveedit.py"
  - "https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/builder/saves.py"
  - "https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/port/wiiu/save_backup.cpp"
  - "https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/third_party/3dsrecomp/runtime/services/hid.cpp"
updated: 2026-12-15
tags: [ps5, runtime]
---

# Play and saves

**Default:** TV shows both screens until a GamePad connects. Then the TV shows the top screen and the GamePad shows the lower screen. Keep the game playable if the GamePad leaves.

## Screens and input

The reference defines seven TV layouts and five GamePad layouts, including top-only stretch.[52][53] Its input loop also accepts additional controllers.[39]

- [ ] **P01** Test TV layouts: top, stretched top, bottom, side by side, stacked, large top with small bottom and large bottom with small top.
- [ ] **P02** Test GamePad layouts: bottom, top, stacked, side by side and stretched top. Check every combination, saved choices, swapping and reconnect.
- [ ] **P03** Make the lower image the only touch target during play. Test corners, edges, drag, pen-up, black bars, menus and top-only layouts.
- [ ] **P04** Map face buttons, D-pad, Start, Select, triggers, sticks and stick clicks. Verify simultaneous input, dead zones, quick taps, hold, release and remapping.
- [ ] **P05** Expose Circle Pad Pro and New 3DS controls where supported. Verify C Stick and ZL/ZR with the feature enabled and disabled.[65]
- [ ] **P06** Check DualSense touch, pointer fallback, gyro and additional-controller behavior. Compare the upstream combined-buttons and strongest-stick rule to explicit single-owner mode. Avoid duplicate presses.
- [ ] **P07** Handle startup with no controller, signed-in user changes, interception, disconnect and reconnect. Clear stale motion, touch and held buttons before switching sources.
- [ ] **P08** Test the pause shortcut, custom combinations, shortcut conflicts and disabling the menu. Capture menu input without sending it into the game.
- [ ] **P09** Test single-tap focus, second-tap activation, setting changes, controller navigation and return to play in each menu style.
- [ ] **P10** Check speed, volume, game language, both displays, resolution, frame counter, frame limit, smooth or sharp filtering, keyboard and persistence. Hide diagnostics by default.
- [ ] **P11** Support system keyboard where available, an overlay and game-suggested text. Check cancellation, unsupported text, rejected defaults and fallback.
- [ ] **P12** Test selection of a local profile, Mii display and QR input. Check consent, missing local data and return to the game.
- [ ] **P13** Test Resume, Restart, Quit and the system close path separately. Confirm lost progress before restart or quit; never report an unsaved session as saved.

## Ordinary saves

The builder edits a working copy. The runtime handles backups and staged restores.[54][55][63]

- [ ] **S01** Separate writable configuration, saves, shared saves, extdata and disposable caches. Confirm persistence after a full close before selecting storage.
- [ ] **S02** Start with no save, create one, update it, close and reload. Check distinct games, users, regions and mod variants for cross-contamination.
- [ ] **S03** Handle small quotas, growth, out-of-space, busy writes, failed closes and power interruption. Preserve the last verified copy and show a recoverable error.
- [ ] **S04** Import a user backup from a folder or supported archive, including Checkpoint and JKSM layouts. Validate paths, file sizes, duplicates and expected IDs.
- [ ] **S05** List files in 512-byte hex pages, search text or bytes and inspect a copied save. Test 8-, 16- and 32-bit little-endian edits with bounds checks, a backup before each change and restore from up to 20 backups. Reject links, changed files, empty saves and imports above 8 MiB.
- [ ] **S06** Replace, extract or export a file or complete save. Undo an edit and restore the original copy. Compare exported contents byte for byte.
- [ ] **S07** Pair saves with the correct extdata. Check backup, staged restore at next start, interruption, rollback and rejection of malformed archives.
- [ ] **S08** Migrate only with confirmation and a verified backup. Preserve the original when moving between test IDs, builds or separate mod installations.

## Experimental save states

The upstream checkpoint mode is experimental and distinct from normal saves.[43]

- [ ] **E01** Run a separate resumable build. Verify pause boundaries across CPU, kernel, threads, services, graphics, audio and timers before enabling the menu.
- [ ] **E02** Test in-memory save/load, durable restore after relaunch, replacement under memory pressure and mismatch rejection by title, version and content.
- [ ] **E03** Interrupt a write and a restore. Reject corruption without changing ordinary saves. Never treat a checkpoint as the only copy of progress.

[3DS on PS5](00-Home.md) · [[00-Home]]<br>
[Project checklist](01-Open-Items.md) · [[01-Open-Items]]<br>
[Screens and controls](10-Experience.md) · [[10-Experience]]<br>
[Stream checklist](31-Stream.md) · [[31-Stream]]

## Sources

[39] https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/port/wiiu/frontend_wiiu.cpp

[43] https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/tools/wiiu_diagnostics/SAVE_STATES.md

[52] https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/port/wiiu/screen_layouts.h

[53] https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/port/wiiu/gx2_backend.cpp

[54] https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/builder/saveedit.py

[55] https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/builder/saves.py

[63] https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/port/wiiu/save_backup.cpp

[65] https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/third_party/3dsrecomp/runtime/services/hid.cpp
