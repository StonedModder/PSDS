---
title: "Build and test tools"
tier: proposal
status: open
sources:
  - "https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/ARCHITECTURE.md"
  - "https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/builder/pipeline.py"
  - "https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/tools/win/build3ds.py"
  - "https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/CONTRIBUTING.md"
  - "https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/builder/package_audit.py"
  - "https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/tools/wiiu_session_recorder/README.md"
  - "https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/tools/shader_observations/README.md"
updated: 2026-12-15
tags: [ps5, tools]
---

# Build and test tools

The PS5 project needs equivalents for useful build and diagnostic outcomes. The Wii U packaging and deployment programs stay upstream. Keep development tools out of the player interface.

## Build tools

Reference: the desktop pipeline, object cache, host trials and release checks.[40][62][74]

- [ ] **T01** Provide one local build engine for the desktop UI and optional command line. Check version, credits, configuration validation, exit codes and cancellation.
- [ ] **T02** Pin compiler, renderer, dependencies and license sources. Run a clean, offline-capable build after prerequisites have been acquired and checked.
- [ ] **T03** Test parallel job limits, retained work folders, fresh runs, failed subprocesses, stale caches, disk limits and interrupted object writes. Publish only complete outputs.
- [ ] **T04** Track full game, optional modules, binary and shader changes independently. Verify the manifest against every packaged file and the precise compiler input.
- [ ] **T05** Separate Windows, Linux, macOS source builds and compatibility-layer tests. Report the platform actually run. Check Unicode paths and system certificate stores.
- [ ] **T06** Package the builder without private files, test keys, original artwork, local saves or generated game code. Negative-test the package audit with disposable markers.[81]
- [ ] **T07** Check startup art, audio, title metadata, version and export paths before transfer. Test recovery from an incomplete update and preserve the prior working build.

## Test and diagnostic tools

Preserve the purpose of upstream trial, capture and observation tools.[12][82][83]

- [ ] **Q01** Port repeatable host trials, input scripts, CPU traces, missing-target reports and module discovery. Distinguish no-input boot from actual interaction.
- [ ] **Q02** Check shader extraction, disassembly, state catalogs, material analysis, compile reports and coverage summaries. Record rejected work, not just success counts.
- [ ] **Q03** Replay a deterministic GPU trace. Compare reference pixels, masks, image differences and contact sheets; classify unsupported paths and cache regressions.
- [ ] **Q04** Use repeatable audio, camera, touch, storage and scheduling fixtures. Confirm tests exercise real code, not a silent stub.
- [ ] **Q05** Measure per-stage CPU time, GPU time, memory, load time, frame delivery, audio gaps and missing draws. Keep performance profiles per build and scene.
- [ ] **Q06** Offer opt-in local session recording with start, stop, reconnect and export. Redact user paths, addresses and private input. Do not ship a listening debug service by default.
- [ ] **Q07** Test failure categories, hang reports and safe recovery. Keep technical details behind an explicit export and provide a short player-facing action.
- [ ] **Q08** Map upstream test files and title-specific regressions to reproducible tests or documented exclusions. Read known issues before widening compatibility claims.
- [ ] **Q09** Check the original feasibility benchmark, optional experiments, patch sets, release scripts, manifests, old packaging and updater tools. Replace target-specific work or record why it stays upstream.

## Command-line coverage

These are upstream options, not PS5 commands. A row is closed only when every option has a tested replacement or documented exclusion.[40]

- [ ] **F01** Information: `--version` · `--credits`
- [ ] **F02** Input: `--game` · `--update` · `--dlc` · `--download-play-child` · `--mod` · `--keys` · `--emulator` · `--save`
- [ ] **F03** Wii U only; remove or replace: `--otp` · `--card` · `--wup-base-version` · `--wup-update-version` · `--wup-base-manifest` · `--wup-update-parts` · `--homebrew-parts`
- [ ] **F04** Output: `--out` · `--output-format` · `--keep` · `--name` · `--separate-mod` · `--vanilla-save`
- [ ] **F05** Presentation: `--art` · `--icon-art` · `--pad-bezel` · `--pad-art` · `--boot-sound` · `--art-style` · `--tdb`
- [ ] **F06** Controls and menus: `--vc-menu` · `--no-vc-menu` · `--menu-style` · `--no-circle-pad-pro` · `--language`
- [ ] **F07** Build policy: `--mixed` · `--cold` · `--jobs`

[3DS on PS5](00-Home.md) · [[00-Home]]<br>
[Project checklist](01-Open-Items.md) · [[01-Open-Items]]<br>
[File and function index](06-Source-Index.md) · [[06-Source-Index]]<br>
[Open-source release](42-Release.md) · [[42-Release]]<br>
[Debug server](46-Debugger.md) · [[46-Debugger]]

## Sources

[12] https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/ARCHITECTURE.md

[40] https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/builder/pipeline.py

[62] https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/tools/win/build3ds.py

[74] https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/CONTRIBUTING.md

[81] https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/builder/package_audit.py

[82] https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/tools/wiiu_session_recorder/README.md

[83] https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/tools/shader_observations/README.md
