---
title: "Recompiler and runtime"
tier: proposal
status: open
sources:
  - "https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/README.md"
  - "https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/ARCHITECTURE.md"
  - "https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/builder/pipeline.py"
  - "https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/third_party/3dsrecomp/runtime/services/misc.cpp"
  - "https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/third_party/3dsrecomp/runtime/kernel.cpp"
  - "https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/tools/win/build3ds.py"
  - "https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/third_party/3dsrecomp/runtime/services/apt.cpp"
  - "https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/third_party/3dsrecomp/runtime/services/fs.cpp"
updated: 2026-12-15
tags: [ps5, runtime]
---

# Recompiler and runtime

The target is **static recompilation**, not emulation of Wii U hardware. The baseline is the fork in `third_party/3dsrecomp`, not an assumed match to its upstream.[1][12]

## From input to native code

Source paths: `builder/pipeline.py`, `tools/win/build3ds.py`, `third_party/3dsrecomp/tools/recomp/`.[40][62][12]

- [ ] **C01** Create an original, redistributable 3DS test program with two different screens, touch, a tone and a saved counter. Keep an expected output trace.
- [ ] **C02** Read program metadata, ExHeader, ExeFS, executable compression, RomFS, overlays and system archives. Test missing, truncated and overlapping ranges.
- [ ] **C03** Apply the selected update and ordered mods before discovery. Select a Download Play child explicitly. Keep parent and child output separate.
- [ ] **C04** Decode ARM, Thumb and Thumb-2. Test condition flags, signed loads, multiply wrap, unaligned access, byte operations, VFP and branch exchanges against known results.
- [ ] **C05** Find entry points, tail calls, jump tables, indirect calls, callbacks, exception returns, data pointers and mixed instruction modes. Record every unresolved target.
- [ ] **C06** Generate C with dispatcher returns and correct register synchronization. Compare conservative, ABI and mixed modes on nonstandard calls, long jumps and video code.
- [ ] **C07** Load static and compressed CRO modules. Check relocation slots, imports, unload/reload, callback rebasing and the no-module path.
- [ ] **C08** Run headless discovery on the computer with repeatable input. Record function misses, shader states and stop conditions. Compare cold and learned runs.
- [ ] **C09** Prove ahead-of-time completeness for each exercised path. An unresolved jump must stop cleanly with a local report, not a guessed return value.
- [ ] **C10** Compile and link the generated program for x86-64. Check little-endian loads, integer widths, aliasing and floating-point behavior without PowerPC assembly.
- [ ] **C11** Measure object size, link time, memory and startup. Reuse chunks only when tools, headers, source, module tables, options and all code dependencies match.

**Slice status (2026-12):** the codegen backend (`recompiler/codegen.{hpp,cpp}`, tests in `tests/recompiler/test_codegen.cpp`) covers the execution core of C05, C06, C09 and C10: basic-block discovery with unresolved-target recording, a phi-free SSA-ish LIR with explicit boundary moves, x86-64 emission into a caller-supplied buffer (SysV frame/alignment), an RX-after-emit (W^X) JIT harness and an emitted-code disassembly dump for path compare. JITed results are identical to the IR interpreter on all 52 guest programs. Still open per item: jump-table/data-pointer discovery (C05), C generation and ABI mode comparison (C06), CRO modules (C07), headless discovery runs (C08), link-time measurement (C11), and any coprocessor/VFP execution stays a runtime callout rather than jitted code.

## Memory and scheduling

The reference uses a guest kernel, host scheduling and platform-specific memory policies.[12][61]

- [ ] **K01** Prove a safe 32-bit guest-address model on a 64-bit host. Test reservation failure, bounds, permissions, aliases, shared memory, heap, linear memory and stack guards.
- [ ] **K02** Test startup, thread creation, priorities, yields, preemption points, wake, join, exit and cleanup. Check handle lifetime on repeated creation.
- [ ] **K03** Cover SVC dispatch, session handles, service lookup, IPC buffers and invalid requests. Reject bad pointers and lengths before reading or writing.
- [ ] **K04** Validate mutexes, semaphores, timers, events, arbiters, timeouts and multiple waits against a scripted trace. Pause and resume without deadlock.
- [ ] **K05** Test application focus loss and recovery, slow reads and watchdog timeouts. Keep the UI responsive through guest failure and clean shutdown.

## System services

Audit real command handling. A registered name is not proof that all commands work.[44][86][87]

- [ ] **R01** Map the service table by name and command. Record implemented, partial, generic and unavailable responses; preserve expected failure codes.
- [ ] **R02** Handle startup and application events, applet requests, text entry, profile and Mii selection, QR paths and return values. Use only permitted local assets.
- [ ] **R03** Check configuration, language, region, time, shared font, game data, update and DLC queries. Test New 3DS profiles independently.
- [ ] **R04** Trace HID, GSP interrupts and command queues, DSP, camera, microphone and Y2R through guest-visible buffers and completion events.
- [ ] **R05** Test FS archives, storage quotas, paths, file and directory operations, partial reads, writeback, extdata, shared data and a first save. See the saves checklist.
- [ ] **R06** Check auxiliary requests such as BOSS, application management, system notifications, SSL and networking. List remaining generic handlers by title rather than claiming support.
- [ ] **R07** Treat Circle Pad Pro, raw infrared and NFC as separate services. Prove tag insertion and removal inside a guest before listing NFC support.
- [ ] **R08** Test local wireless and Download Play against controlled peers. Mark missing room, account or external-service semantics separately.
- [ ] **R09** Review bundled platform-only extras such as Metal, single-screen helpers, custom HUDs, touch UI and cloud storage. Record disposition; never enable uploads implicitly.

[3DS on PS5](00-Home.md) · [[00-Home]]<br>
[Project checklist](01-Open-Items.md) · [[01-Open-Items]]<br>
[Graphics, audio and camera](22-Graphics-Audio.md) · [[22-Graphics-Audio]]<br>
[Play and saves](23-Play.md) · [[23-Play]]<br>
[Local play and rooms](24-Rooms.md) · [[24-Rooms]]

## Sources

[1] https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/README.md

[12] https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/ARCHITECTURE.md

[40] https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/builder/pipeline.py

[44] https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/third_party/3dsrecomp/runtime/services/misc.cpp

[61] https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/third_party/3dsrecomp/runtime/kernel.cpp

[62] https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/tools/win/build3ds.py

[86] https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/third_party/3dsrecomp/runtime/services/apt.cpp

[87] https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/third_party/3dsrecomp/runtime/services/fs.cpp
