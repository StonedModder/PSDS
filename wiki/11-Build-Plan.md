---
title: "Build plan"
tier: proposal
status: open
sources:
  - "00-Home.md"
  - "01-Open-Items.md"
  - "12-PS5-References.md"
  - "13-Design.md"
  - "40-Tests.md"
updated: 2026-12-15
tags: [ps5, planning]
---

# Build plan

**First milestone:** an original 3DS homebrew test running as a native PS5 title. The TV shows one live counter. The GamePad shows a different one. Tapping the pad changes the TV, the pad plays a tone and the saved value returns after a full close. Disconnect the computer during play.

## Order of work

| Stage | Deliverable | Pass condition |
| --- | --- | --- |
| 0. Baseline | Unmodified native title with a fresh test identity | Starts and closes on the target PS5. No feature changes yet. |
| 1A. Recompiler | Original 3DS fixture and deterministic host trace | Native output matches arithmetic, input and storage results. |
| 1B. GamePad | Desktop reference, then standalone PS5 Stream sender | Physical image, sound and return input without a relay. |
| 1C. PS5 runtime | Controller, storage, graphics and audio tests | Each works on the same native runtime; verify one change per build. |
| 2. Integration | Recompiled fixture with both displays and failover | Meets the first milestone and survives loss and reconnection. |
| 3. Builder | Add game, build, verify, export, optional transfer | A new user completes the flow without a terminal. |
| 4. Compatibility | Expand CPU, graphics, services, saves and title tests | Every claim names the exact version and evidence. |
| 5. Release | Public source, notices, clean builds and short player guide | Independent reproduction, archive audit and approval. |

Run the host portions of 1A and 1B in parallel. The PS5 is single-owner. Serialize native tests and hold any affected milestone when evidence is missing.

## Decisions that can change the design

| Question | Cheapest decisive test | If it fails |
| --- | --- | --- |
| Can generated code use the native runtime? | Link a tiny generated program and exercise memory, threading and math. | Isolate missing contracts; compare a second build without replacing the known-good app. |
| Can PS5 send directly? | Send a controlled frame with the exact encoder under game-like load. | Measure networking and encoding separately. Keep TV mode. A relay remains a separate option. |
| Can the renderer preserve both images? | Compare independent moving patterns with GPU readback. | Keep a software reference while profiling the backend. |
| Will saves survive upgrades? | Export, close, install an isolated new candidate, import and compare. | Keep the earlier title and backup; do not promise migration. |
| Can source and binaries ship? | Review the dependency and asset list per deliverable. | Replace the component or withhold its distribution. |

The small fixture isolates compiler errors from graphics, services and transport problems. Once it passes, progress to broader homebrew samples and private compatibility tests.

[3DS on PS5](00-Home.md) · [[00-Home]]<br>
[Project checklist](01-Open-Items.md) · [[01-Open-Items]]<br>
[Native PS5 examples](12-PS5-References.md) · [[12-PS5-References]]<br>
[How the parts fit](13-Design.md) · [[13-Design]]<br>
[Hardware tests](40-Tests.md) · [[40-Tests]]
