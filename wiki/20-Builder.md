---
title: "Desktop builder"
tier: proposal
status: open
sources:
  - "https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/builder/README.md"
  - "https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/builder/RELEASE_NOTES_2.1.0.md"
  - "https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/builder/RELEASE_NOTES_2.2.0.md"
  - "https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/builder/pipeline.py"
  - "https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/builder/gui.py"
  - "https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/builder/homebrew.py"
  - "https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/builder/mods.py"
  - "https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/builder/updater.py"
  - "https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/builder/wup_update.py"
  - "https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/builder/texpack.py"
  - "https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/builder/modsite.py"
updated: 2026-12-15
tags: [ps5, builder]
---

# Desktop builder

These are PS5 project tasks. References describe the upstream builder, not a released PS5 product. The normal path is **Add game**, **Build**, **Open folder**.

## Library and setup

Desktop windows, settings and package behavior.[11][14][51]

- [ ] **B01** Start without a terminal or separate tools. Test an ordinary Windows and Linux account. Track the upstream Mac source-build route separately.[15]
- [ ] **B02** Offer setup only for missing files. Remember folders, reset settings and recover if a window fails to draw. Test safe mode and low-end graphics.
- [ ] **B03** Open, drop or scan game files. Test `.3ds`, `.cci`, `.cia`, `.cxi` and `.app` separately; check file content, not just extensions. Scan two folder levels and skip demos or unreadable files without touching them.
- [ ] **B04** Read game name, publisher, region, program ID and art. Reject a broken header without touching the source.
- [ ] **B05** Handle clear and encrypted inputs distinctly. Validate user-supplied files locally; offer a clear refusal when unavailable. No keys, uploads or automatic downloads of private files.
- [ ] **B06** Find optional system archives, fonts, Mii and language data from approved local folders. Explain only the missing item. Never request Wii U OTP for PS5 output.
- [ ] **B07** Match nearby updates and DLC by ID and version. Let the player browse, replace or remove them; reject wrong-region or unrelated files.
- [ ] **B08** Restore per-game options and extras on reopen. Test duplicate versions, moved files, rescan, forget, recent history and reset without deleting user files.
- [ ] **B09** Offer grid/list, search, sort, filters and favorites. Check empty lists, artwork fallback and stable selection after a rebuild.
- [ ] **B10** Set game language separately from builder language. Respect saved choices and test fallback when a title lacks the chosen text.
- [ ] **B11** Cover English, Dutch, French, Spanish, German, Italian, Brazilian Portuguese, Russian, Polish, Japanese, Chinese and Korean. Review translated help and keyboard navigation.
- [ ] **B12** Test light, dark and color themes, compact layouts, effects, music, separate volume levels and completion notifications. Keep one quiet default.
- [ ] **B13** Show Help, About, licenses, version and release changes on demand. Keep credits out of the play path.

## Mods and presentation

Mod layouts, code changes, version matching and optional downloads.[15][58][80]

- [ ] **M01** Import a folder, ZIP, 7z, RAR or xdelta. Test corrupt archives, unsafe paths, links, oversized expansion and cancellation.
- [ ] **M02** Recognize Luma3DS, Azahar and Citra layouts, loose files, nested and versioned folders. Explain mismatches before applying changes.
- [ ] **M03** Order multiple mods, show conflicts, enable, disable and remove each. Verify the final file wins in the documented order.
- [ ] **M04** Apply data overlays to a private build copy. Test RomFS rebuild, code.bin, IPS and BPS changes and new code entry points. Reject unsupported runtime plugins, reanalyze after a code or module change, and mark modded builds untested until they pass.
- [ ] **M05** Offer optional GameBanana search, matching, paging, file selection, download and cancellation. Check listing restrictions, scan result, size and checksum. Never treat a checksum as publisher authentication.
- [ ] **M06** Import supported `tex1_*` PNG/DDS texture packs. Test resizing, hash matching, skipped normal maps and supplied lower mips, regenerated mips, RGBA/BC1/BC3 output, the 4× and 2048-side limits, a 1200 MiB sizing budget, cache eviction and an untouched original texture on a miss.[79]
- [ ] **M07** Keep separate modded names, IDs, covers, sound and saves. Copy an original save only on request and only into an empty slot.
- [ ] **M08** Use original local icons or a player’s custom icon, background, frame and separate pad image. Preview, reset and test aspect ratio and precedence.
- [ ] **M09** Offer optional cover search and choice, frame styles, automatic or custom borders and a clean blank fallback. Never publish downloaded art with the tool.
- [ ] **M10** Preview, replace or clear a startup sound; distinguish game jingle, title launch, PS5 tile audio and builder sounds. Verify silence when disabled.
- [ ] **M11** Choose in-game menu style, visibility, shortcut and extended controls per title. Keep Classic and modern layouts; track the optional source-dependent Virtual Console mode as a separate compatibility decision.[14][40]

## Build and transfer

The original offers installed titles, updates, Homebrew bundles and smaller exports. Replace target formats, not the outcomes.[11][56][60]

- [ ] **D01** Choose a local folder or removable destination. Detect free space, permissions, missing media, accented paths and invalid names before compiling.
- [ ] **D02** Build one title with progress, Cancel, error recovery, optional details and a verified output folder. Keep the previous successful build on failure.
- [ ] **D03** Snapshot each queued game’s options and destination. Test remove, clear, start, stop, retry, later entries after failure and close while active.
- [ ] **D04** Keep build history of the 40 newest results plus the last and last successful build per destination, with elapsed time, open-folder and clear-history actions. Detect outdated games and queue their rebuilds.
- [ ] **D05** Support full builds and test code-only, shader-only and combined rebuilds against a matching base manifest. Changed inputs invalidate unsafe shortcuts.
- [ ] **D06** Reject a mismatched base or shader contract at build and startup. Preserve versions, prior output, art, save identity and rollback. Do not promise Wii U-style native update semantics on PS5.
- [ ] **D07** Test local export first. Then discover approved PS5 destinations, confirm the device and transfer an inactive build. Verify every published file before reporting delivery.
- [ ] **D08** Test cancellation, bad connection, low space and failed verification. Keep the prior title and saves usable. Do not overwrite a running title.
- [ ] **D09** Keep builder updates distinct from game updates. Check release source and integrity, defer, cancel, restart, roll back and offer a manual package if needed.[59]
- [ ] **D10** Test the standalone UI and command-line path against the same build inputs and outcomes. Keep advanced flags out of the default window.

Save import and editing: [Play and saves](23-Play.md) · [[23-Play]]. Compatibility and play reports: [Compatibility](41-Compatibility.md) · [[41-Compatibility]].

[3DS on PS5](00-Home.md) · [[00-Home]]<br>
[Project checklist](01-Open-Items.md) · [[01-Open-Items]]<br>
[Build and test tools](25-Tooling.md) · [[25-Tooling]]

## Sources

[11] https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/builder/README.md

[14] https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/builder/RELEASE_NOTES_2.1.0.md

[15] https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/builder/RELEASE_NOTES_2.2.0.md

[40] https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/builder/pipeline.py

[51] https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/builder/gui.py

[56] https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/builder/homebrew.py

[58] https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/builder/mods.py

[59] https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/builder/updater.py

[60] https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/builder/wup_update.py

[79] https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/builder/texpack.py

[80] https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/builder/modsite.py
