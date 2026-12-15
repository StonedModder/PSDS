---
title: "Compatibility"
tier: proposal
status: open
sources:
  - "https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/builder/RELEASE_NOTES_2.2.0.md"
  - "https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/builder/gui.py"
  - "https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/builder/compat.json"
updated: 2026-12-15
tags: [ps5, testing]
---

# Compatibility

No titles have been tested on PS5 for this project. The source list separates Cemu and Wii U outcomes by program ID; neither column is PS5 evidence.[57]

## Test matrix

| Case | Build | Boot | Play | Save / reload | GamePad | Evidence |
| --- | --- | --- | --- | --- | --- | --- |
| Original two-screen test | Untested | Untested | Untested | Untested | Untested | None |

Record one row per exact revision, region, update, add-on set, mod order and runtime version. Keep phone, desktop, emulator, PS5 and PS5 with GamePad results separate. Never promote **Boots** to **Playable** without a repeatable gameplay test and save check where supported.

| Label | Requirement |
| --- | --- |
| Untested | No matching observation. |
| Build failed | Valid inputs did not produce a checked artifact. |
| Failed to start | A checked title failed to reach its first interactive screen. |
| Boots | Reached an interactive screen. Gameplay not established. |
| Limited | Name the exercised scene and the specific limitation. |
| Playable | Repeatable gameplay, working controls, acceptable audio and graphics, and save/reload when applicable. State the tested extent. |
| Completed | The specified build was played through to the end. |


## Reporting

The upstream builder supports community play reports and refreshed compatibility data.[15][51]

- [ ] **U01** Keep program, region, revision and setup separate. A changed update, mod, renderer or GamePad mode requires another result.
- [ ] **U02** Test library badges, search, sort, filters, cached data, an offline start and a stale or malformed refresh. Never replace PS5 results with upstream ratings.
- [ ] **U03** Add an optional play report with the tested scene and problem. Preview every field, remove private data and require consent before sending.
- [ ] **U04** Moderate reports, mark conflicting or outdated results and link a reproducible regression to the exact build. Never publish private game files or logs.
- [ ] **U05** Record combinations of ordinary play, touch, motion, mic, camera, NFC and multiplayer separately. State what is still untested.

[3DS on PS5](00-Home.md) · [[00-Home]]<br>
[Project checklist](01-Open-Items.md) · [[01-Open-Items]]<br>
[What counts as tested](03-Evidence.md) · [[03-Evidence]]<br>
[Hardware tests](40-Tests.md) · [[40-Tests]]

## Sources

[15] https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/builder/RELEASE_NOTES_2.2.0.md

[51] https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/builder/gui.py

[57] https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/builder/compat.json
