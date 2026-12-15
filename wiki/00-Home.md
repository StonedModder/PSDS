---
title: "PSDS"
tier: project
status: open
sources:
  - "https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/libwupstream/README.md"
updated: 2026-12-15
tags: [ps5, project]
---

# PSDS

**PlayStation Dual Screen · Foundation · No PS5 build or GamePad test yet.**

Build a 3DS game on a computer. Open it from the PS5 home screen. Play on the TV with a DualSense, or use a real Wii U GamePad for the lower screen and touch.

**First test:** two live screens, a tap, a tone and a save that survives a restart. No computer in the play path.

[Build plan](11-Build-Plan.md) · [[11-Build-Plan]]<br>
[Project checklist](01-Open-Items.md) · [[01-Open-Items]]<br>
[Screens and controls](10-Experience.md) · [[10-Experience]]

## Project map

- [Where to start](05-Reading-Paths.md) · [[05-Reading-Paths]]
- [How the parts fit](13-Design.md) · [[13-Design]]
- [Native PS5 examples](12-PS5-References.md) · [[12-PS5-References]]
- [Wii U GamePad](30-GamePad.md) · [[30-GamePad]]
- [Compatibility](41-Compatibility.md) · [[41-Compatibility]]
- [Hardware tests](40-Tests.md) · [[40-Tests]]
- [Debug protocol](45-Debug-Protocol.md) · [[45-Debug-Protocol]]
- [Debug server](46-Debugger.md) · [[46-Debugger]]
- [File and function index](06-Source-Index.md) · [[06-Source-Index]]
- [Upstream reading list](07-Document-Map.md) · [[07-Document-Map]]
- [Open-source release](42-Release.md) · [[42-Release]]
- [Updating this wiki](43-Maintenance.md) · [[43-Maintenance]]
- [Decisions and corrections](02-Decisions.md) · [[02-Decisions]]
- [What counts as tested](03-Evidence.md) · [[03-Evidence]]
- [Terms](04-Glossary.md) · [[04-Glossary]]

## Repo docs

- [README](../README.md) — status and quickstart
- [Contributing](../CONTRIBUTING.md) — branch, tests, private files
- [Architecture](../docs/ARCHITECTURE.md) — runtime, debug, builder, UI, pad
- [Repo layout](../docs/REPO-LAYOUT.md) — directory map
- [Implementation plan](../PLAN.md) · [Current work](../PROGRESS.md)

## Scope

The project targets a native title per game. A stock GamePad alone is not enough: the design uses the existing wup-homebrew Stream mode.[9] No game files or keys are included. Nothing here claims universal compatibility.

[Desktop builder](20-Builder.md) · [[20-Builder]]<br>
[Recompiler and runtime](21-Recompiler.md) · [[21-Recompiler]]<br>
[Graphics, audio and camera](22-Graphics-Audio.md) · [[22-Graphics-Audio]]<br>
[Play and saves](23-Play.md) · [[23-Play]]<br>
[Local play and rooms](24-Rooms.md) · [[24-Rooms]]<br>
[Build and test tools](25-Tooling.md) · [[25-Tooling]]<br>
[Stream checklist](31-Stream.md) · [[31-Stream]]<br>
[GamePad software](32-GamePad-System.md) · [[32-GamePad-System]]

## Sources

[9] https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/libwupstream/README.md
