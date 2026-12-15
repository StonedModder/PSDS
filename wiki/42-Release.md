---
title: "Open-source release"
tier: proposal
status: open
sources:
  - "https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/README.md"
  - "https://github.com/StonedModder/ps5-native-app-boilerplate/blob/6772f104dd79aa068268abe07b79e10f2d6bede4/README.md"
  - "https://github.com/StonedModder/ps5-homebrew-ui/blob/b36f0d7fcdcf02ed108576c65551702072a46634/README.md"
  - "https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/libwupstream/README.md"
  - "https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/libwupstream/build.sh"
  - "https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/LICENSE"
  - "https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/installer/LICENSE"
  - "https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/THIRD_PARTY_LICENSES.md"
  - "https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/third_party/3dsrecomp/LICENSE"
  - "https://github.com/BlackBearRevived/ps5-opengl/blob/490f369db7e04528eb41c4b4dc0ff0ab523cc3d4/README.md"
updated: 2026-12-15
tags: [ps5, release]
---

# Open-source release

Publish the builder, native runtime, build instructions and original test fixtures. Games, generated game code, keys, console files and personal saves stay local. **The project license is undecided. No software has been released.**

## License review

| Component | Source terms to check | Distribution decision |
| --- | --- | --- |
| 3Dii U and bundled 3dsrecomp | EUPL 1.2.[20][32] | Preserve authorship, changes and source obligations. Article 5 and its appendix list GPL v3 compatibility under conditions, not a blanket relicense. |
| PS5 template, UI and graphics | GPL notices and third-party terms.[3][6][46] | Pin exact versions. Confirm source, notices and redistribution rights for the selected build. |
| wup-homebrew and Stream | The project identifies GPL-3.0-or-later for the main code and GPL-2.0-or-later for the installer.[2][9][22] | Leave installer and device system upstream. Check the linked host library and patched x264 separately.[17] |
| Builder dependencies | Toolchain, GUI, archive utilities, decoders, fonts, libraries and art have separate terms.[31] | Distinguish build-time tools, desktop distribution and libraries in local titles. Do not inherit a Wii U asset bundle. |

A GPLv3-compatible combined distribution is a candidate, not a conclusion. Resolve the actual link graph and corresponding-source requirements before publishing a binary. Preserve original notices even for a rewritten user interface.

## Before a public release

Review the actual release archive, not just the working tree.

- [ ] **Z01** Record authors, repository, pinned revision, changes, license, build recipe, binary source and redistribution decision per component. Resolve uncertain permissions first.
- [ ] **Z02** Select a project license after review. Include license texts, third-party notices, versioned source and build scripts for shipped dependencies and patches.
- [ ] **Z03** Use explicit file allowlists. Reject games, generated game-specific C, user shaders, private keys, firmware, proprietary SDK files, personal configuration, saves and raw recordings.
- [ ] **Z04** Build from a fresh checkout and the documented public inputs. Test an original homebrew fixture without private files. Scan the final archives and verify checksums.
- [ ] **Z05** Keep the builder, PS5 runtime and GamePad compatibility versions separate. Test installation, repair, upgrade, clean removal and save export before recommending updates.
- [ ] **Z06** Ship plain setup, controls, known limits, supported combinations and recovery help. Use original art and no implied platform endorsement. Keep contributor and player instructions separate.
- [ ] **Z07** Offer a public issue template for build version, expected result and reproducible steps. Warn against sharing games, keys, saves and private addresses.
- [ ] **Z08** Approve publication separately. Verify the public source revision, assets and download checksums after release. Keep unpublished tests off the compatibility page.

[3DS on PS5](00-Home.md) · [[00-Home]]<br>
[Project checklist](01-Open-Items.md) · [[01-Open-Items]]<br>
[Compatibility](41-Compatibility.md) · [[41-Compatibility]]<br>
[Updating this wiki](43-Maintenance.md) · [[43-Maintenance]]

## Sources

[2] https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/README.md

[3] https://github.com/StonedModder/ps5-native-app-boilerplate/blob/6772f104dd79aa068268abe07b79e10f2d6bede4/README.md

[6] https://github.com/StonedModder/ps5-homebrew-ui/blob/b36f0d7fcdcf02ed108576c65551702072a46634/README.md

[9] https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/libwupstream/README.md

[17] https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/libwupstream/build.sh

[20] https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/LICENSE

[22] https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/installer/LICENSE

[31] https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/THIRD_PARTY_LICENSES.md

[32] https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/third_party/3dsrecomp/LICENSE

[46] https://github.com/BlackBearRevived/ps5-opengl/blob/490f369db7e04528eb41c4b4dc0ff0ab523cc3d4/README.md
