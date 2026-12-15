---
title: "Project checklist"
tier: project
status: open
sources:
  - "00-Home.md"
  - "03-Evidence.md"
  - "43-Maintenance.md"
updated: 2026-12-15
tags: [ps5, tasks]
---

# Project checklist

**Start with X01** in [Hardware tests](40-Tests.md). Open the linked page to check an item. Each box lives in one place. An unchecked item describes work to verify here, not a claim that the upstream project lacks it.

| Work | IDs | What closes it |
| --- | --- | --- |
| [File and function index](06-Source-Index.md) · [[06-Source-Index]] | ID01–ID13, IW01–IW08 | Reconcile every source area, including files with no indexed symbols. |
| [Desktop builder](20-Builder.md) · [[20-Builder]] | B01–B13, M01–M11, D01–D10 | Build and export from a clean desktop account. |
| [Recompiler and runtime](21-Recompiler.md) · [[21-Recompiler]] | C01–C11, K01–K05, R01–R09 | Compare generated execution and service traces. |
| [Graphics, audio and camera](22-Graphics-Audio.md) · [[22-Graphics-Audio]] | G01–G11, A01–A07 | Compare independent images, audio and sensor results. |
| [Play and saves](23-Play.md) · [[23-Play]] | P01–P13, S01–S08, E01–E03 | Exercise layouts and input; verify save recovery after relaunch. |
| [Local play and rooms](24-Rooms.md) · [[24-Rooms]] | N01–N13 | Observe two peers in a real session. |
| [Build and test tools](25-Tooling.md) · [[25-Tooling]] | T01–T07, Q01–Q09, F01–F07 | Rebuild, cancel, inspect and reproduce outputs. |
| [Stream checklist](31-Stream.md) · [[31-Stream]] | W01–W17, V01–V12 | Test every host call against a real GamePad, including close. |
| [GamePad software](32-GamePad-System.md) · [[32-GamePad-System]] | H01–H10, L01–L07, J01–J03 | Document compatible device functions and upstream-only boundaries. |
| [Hardware tests](40-Tests.md) · [[40-Tests]] | X01–X07, Y01–Y07 | Native launch, combined demonstration and recovery tests. |
| [Debug server](46-Debugger.md) · [[46-Debugger]] | DB01–DB12 | Server limits hold, then one real development build attaches. |
| [Compatibility](41-Compatibility.md) · [[41-Compatibility]] | U01–U05 | Verify reporting and separate hardware results. |
| [Open-source release](42-Release.md) · [[42-Release]] | Z01–Z08 | Reproduce a clean distribution and clear the release review. |

## Open design questions

- Can a native title host the modified encoder and network transport while keeping the game responsive? X06 and Y03–Y05 decide.
- Can the selected runtime link the generated code without behavioral stubs? C10 and X04 decide.
- Can a player recover a save independently of title identity? S07 and S08 decide.
- Can all selected dependencies be distributed together? Z01–Z04 decide.

Functional tasks, device dependencies, release checks and source reviews have different meanings. Do not convert the combined count into a compatibility rating.

[3DS on PS5](00-Home.md) · [[00-Home]]<br>
[What counts as tested](03-Evidence.md) · [[03-Evidence]]<br>
[Updating this wiki](43-Maintenance.md) · [[43-Maintenance]]