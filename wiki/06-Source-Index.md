---
title: "File and function index"
tier: source
status: confirmed
sources:
  - "00-Home.md"
  - "01-Open-Items.md"
  - "07-Document-Map.md"
  - "43-Maintenance.md"
updated: 2026-12-15
tags: [ps5, reference]
---

# File and function index

**Review queue, not a feature score.** Start with the feature checklist. Use these files when assigning a module or checking an upstream change. Each row has a review status and an evidence field. No program code or game data is included.

| Pinned source | File list | Detected definitions | Declarations | Assembly labels | Function review |
| --- | ---: | ---: | ---: | ---: | ---: |
| [J-Glitch2502/3dii-u @ 33850dee7](https://github.com/J-Glitch2502/3dii-u/tree/33850dee74ac50883ca55129205e18b14a6a54fb) | [1,367 files](index/3dii-u-files.csv) | 9,974 | 1,884 | 0 | [Rows: 11,858](index/3dii-u-functions.csv) |
| [ravensclawx/wup-homebrew @ 5252e7d0b](https://github.com/ravensclawx/wup-homebrew/tree/5252e7d0ba365ae93d19746c66f27902ba5fbd1c) | [337 files](index/wup-homebrew-files.csv) | 2,232 | 837 | 30 | [Rows: 3,099](index/wup-homebrew-functions.csv) |

Open the CSV in a spreadsheet or on GitHub. Filter by `area`, then by `path`. The file table links to the exact GitHub file. Use the function table’s line number within that file. A declaration and its definition can both appear. These are not counts of unique callable features.

## Review by area

Initial assignments are path-based, not a conclusion about what each function does. Move misclassified rows as they are reviewed. Close each group only after checking its file rows, including those with no detected symbol, and reconciling changes with the owning feature list.

### 3dii-u

- [ ] **ID01** `DESK` · 54 files · Map every window, action, language and saved preference to a tested desktop flow. [Desktop builder](20-Builder.md) · [[20-Builder]]
- [ ] **ID02** `BUILD` · 115 files · Map each build, packaging and upload tool to a PS5 equivalent or a named Wii U exclusion. [Build and test tools](25-Tooling.md) · [[25-Tooling]]
- [ ] **ID03** `EXTRAS` · 8 files · Test extras against an unchanged original and a clean rebuild. [Desktop builder](20-Builder.md) · [[20-Builder]]
- [ ] **ID04** `CPU` · 43 files · Compare generated and expected execution traces, including alternate profiles. [Recompiler and runtime](21-Recompiler.md) · [[21-Recompiler]]
- [ ] **ID05** `OS` · 32 files · Verify service requests and list unsupported command IDs. [Recompiler and runtime](21-Recompiler.md) · [[21-Recompiler]]
- [ ] **ID06** `GPU` · 523 files · Check shader states, tools and display results against controlled scenes. [Graphics, audio and camera](22-Graphics-Audio.md) · [[22-Graphics-Audio]]
- [ ] **ID07** `MEDIA` · 26 files · Confirm physical output, sensor handoff and device cleanup. [Graphics, audio and camera](22-Graphics-Audio.md) · [[22-Graphics-Audio]]
- [ ] **ID08** `PLAY` · 41 files · Map the complete play loop and menus. Record platform substitutions. [Play and saves](23-Play.md) · [[23-Play]]
- [ ] **ID09** `SAVES` · 18 files · Test ordinary saves, backups and optional checkpoints separately. [Play and saves](23-Play.md) · [[23-Play]]
- [ ] **ID10** `ROOM` · 118 files · Check each room, local wireless and Download Play boundary with a peer. [Local play and rooms](24-Rooms.md) · [[24-Rooms]]
- [ ] **ID11** `QA` · 300 files · Classify each test or experiment and retain its original purpose. [Build and test tools](25-Tooling.md) · [[25-Tooling]]
- [ ] **ID12** `META` · 14 files · Check documentation, metadata, CI, licensing and distribution boundaries. [Open-source release](42-Release.md) · [[42-Release]]
- [ ] **ID13** `DEPS` · 75 files · Check third-party headers, Lua and Apple-specific paths for applicability and terms. [Open-source release](42-Release.md) · [[42-Release]]

### wup-homebrew

- [ ] **IW01** `META` · 25 files · Check documentation, metadata, CI, licensing and distribution boundaries. [Open-source release](42-Release.md) · [[42-Release]]
- [ ] **IW02** `HOST` · 14 files · Trace each call to a physical effect and cleanup. [Stream checklist](31-Stream.md) · [[31-Stream]]
- [ ] **IW03** `CLIENT` · 3 files · Match session states, wire data and device behavior to the unmodified pad. [Stream checklist](31-Stream.md) · [[31-Stream]]
- [ ] **IW04** `PAD` · 46 files · Document menu prerequisites and regressions without duplicating it on PS5. [GamePad software](32-GamePad-System.md) · [[32-GamePad-System]]
- [ ] **IW05** `SETUP` · 66 files · Keep firmware setup, installation, removal and recovery upstream. [GamePad software](32-GamePad-System.md) · [[32-GamePad-System]]
- [ ] **IW06** `KIT` · 118 files · Check public SDK, runtime, tools, examples and tests for relevant dependencies. [GamePad software](32-GamePad-System.md) · [[32-GamePad-System]]
- [ ] **IW07** `SYSTEM` · 42 files · Identify hardware and kernel services used by Stream; leave them on the pad. [GamePad software](32-GamePad-System.md) · [[32-GamePad-System]]
- [ ] **IW08** `LAB` · 23 files · Record what the emulator covers and where real hardware is required. [GamePad software](32-GamePad-System.md) · [[32-GamePad-System]]

## Coverage boundary

The Git trees were complete, not truncated. Every regular file matched the Git blob ID at its pin. Two 3Dii U profile symlinks are listed by Git mode and blob, not counted as additional source definitions. External dependencies fetched at build time are not in these trees.

Universal Ctags 6.2.1 supplied function, method, prototype and assembly-label candidates, including an extra C++ pass over `.mm`. Python definitions came from the syntax tree, including nested and decorated methods. Named QML functions and simple JavaScript assignments received an additional scan. Rows are keyed by path, line, kind and qualified name. This is a static discovery aid: macros, generated code, callbacks, conditional builds, inline UI handlers and parser mistakes require manual review. No claim of complete semantic equivalence follows from a symbol count.

Use `open`, `mapped`, `tested`, `upstream` or `excluded` in the CSV review field. For any state other than `open`, add a task ID and evidence or a reason. Never count `excluded` as working support.

[3DS on PS5](00-Home.md) · [[00-Home]]<br>
[Project checklist](01-Open-Items.md) · [[01-Open-Items]]<br>
[Upstream reading list](07-Document-Map.md) · [[07-Document-Map]]<br>
[Updating this wiki](43-Maintenance.md) · [[43-Maintenance]]
