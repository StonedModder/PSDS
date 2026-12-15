---
title: "Native PS5 examples"
tier: source
status: confirmed
sources:
  - "https://github.com/StonedModder/ps5-native-app-boilerplate/blob/6772f104dd79aa068268abe07b79e10f2d6bede4/README.md"
  - "https://github.com/StonedModder/PShare/blob/45c1cc5f4e220a2328640bd478999edb70ae0cff/README.md"
  - "https://github.com/StonedModder/ps5-homebrew-ui/blob/b36f0d7fcdcf02ed108576c65551702072a46634/README.md"
  - "https://github.com/StonedModder/Ghostcontrol-PS5-USB-Controller-Patcher/blob/34b0c72662542aec28336ae5e2dc5c6551543071/README.md"
  - "https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/libwupstream/wupstream.c"
  - "https://github.com/StonedModder/ps5-native-app-boilerplate/blob/6772f104dd79aa068268abe07b79e10f2d6bede4/docs/GETTING_STARTED.md"
  - "https://github.com/StonedModder/ps5-native-app-boilerplate/blob/6772f104dd79aa068268abe07b79e10f2d6bede4/docs/PLATFORM_NOTES.md"
  - "https://github.com/StonedModder/ps5-native-app-boilerplate/blob/6772f104dd79aa068268abe07b79e10f2d6bede4/docs/DEPLOYMENT.md"
  - "https://github.com/StonedModder/ps5-native-app-boilerplate/blob/6772f104dd79aa068268abe07b79e10f2d6bede4/docs/NATIVE_TOOLING.md"
  - "https://github.com/StonedModder/VITA5/blob/ac6fbd893f2e9c3e93bf7d8b4e1b2b400289e851/docs/STREAMING.md"
  - "https://github.com/StonedModder/PShare/blob/45c1cc5f4e220a2328640bd478999edb70ae0cff/docs/ARCHITECTURE.md"
  - "https://github.com/StonedModder/ps5-homebrew-ui/blob/b36f0d7fcdcf02ed108576c65551702072a46634/docs/COMPONENTS.md"
  - "https://github.com/StonedModder/ps5-native-app-boilerplate/blob/6772f104dd79aa068268abe07b79e10f2d6bede4/tooling/native/runtime/imports.txt"
  - "https://github.com/StonedModder/ps5-native-app-boilerplate/blob/6772f104dd79aa068268abe07b79e10f2d6bede4/tooling/native/runtime/api-surface.txt"
  - "https://github.com/BlackBearRevived/ps5-native-app-boilerplate/blob/de688dfd938dbed3f01d6d839bcbf08e1a9ee998/README.md"
  - "https://github.com/BlackBearRevived/ps5-opengl/blob/490f369db7e04528eb41c4b4dc0ff0ab523cc3d4/README.md"
  - "https://github.com/BlackBearRevived/ps5-native-gamepad-input-research/blob/bda3543ab4a070a385e605c9b8981fb4a7faadcd/README.md"
  - "https://github.com/BlackBearRevived/ps5-homebrew-ui/blob/86cbd2fa83af5ce02f6016563195d4b7a8858e6d/README.md"
  - "https://github.com/BlackBearRevived/ProsperoLight/blob/c90d4e47381b0279fe8106fa1fda5ad49c3f8a3f/README.md"
  - "https://github.com/BlackBearRevived/ps5-audio-decoding-research/blob/2bbe1a455d734bc4a16413a17ed7cb1e2b848f6b/README.md"
  - "https://github.com/StonedModder/VITA5/blob/ac6fbd893f2e9c3e93bf7d8b4e1b2b400289e851/app/src/vd/touch_bridge.cpp"
  - "https://github.com/StonedModder/VITA5/blob/ac6fbd893f2e9c3e93bf7d8b4e1b2b400289e851/app/src/audio_pipe.cpp"
  - "https://github.com/StonedModder/PShare/blob/45c1cc5f4e220a2328640bd478999edb70ae0cff/src/platform/ps5/pad.cpp"
  - "https://github.com/StonedModder/Ghostcontrol-PS5-USB-Controller-Patcher/blob/34b0c72662542aec28336ae5e2dc5c6551543071/ui/src/main.cpp"
  - "https://github.com/StonedModder/PShare/releases/tag/1.0"
  - "https://github.com/StonedModder/VITA5/releases/tag/v1.0.0"
  - "https://github.com/StonedModder/Ghostcontrol-PS5-USB-Controller-Patcher/releases/tag/v2.2.5-beta"
  - "https://github.com/BlackBearRevived"
  - "https://github.com/drakmor/ps5-native-app-boilerplate/tree/470695e0c557f99ff2df0e36e4df713c5e636526"
  - "https://github.com/BlackBearRevived/ps5-native-app-boilerplate/tree/de688dfd938dbed3f01d6d839bcbf08e1a9ee998"
  - "https://github.com/BlackBearRevived/ps5-native-app-boilerplate/releases/tag/1.000.010"
updated: 2026-12-15
tags: [ps5, ps5]
---

# Native PS5 examples

**Starting point:** use StonedModder’s preserved native template for the first unchanged build. Keep its converter, runtime, packaging and lifetime rules together. Test alternatives on separate builds, not by mixing template files.

## Released examples

| Public project | Use as a reference | What it does not prove |
| --- | --- | --- |
| VITA5 · v1.0.0[91] | USB video and audio arrive from a Vita. Study its touch bridge, audio feed and neutralization on capture change; upstream warns of a stream memory leak.[28][75][76] | Outbound GamePad video, Wi-Fi timing or a 3DS runtime. |
| PShare · 1.0[92] | Native UI and background work outside the UI. Reuse its deadzone, press-edge and menu-repeat behavior for menus, not guest buttons.[4][29][77] | Its upload service is unrelated to play. |
| Ghostcontrol Toolbox · v2.2.5-beta[93] | Controller status, retry and service ownership versus foreground reads.[7][78] Its GPL notice scopes evidence to another revision and has no root LICENSE in the snapshot. | A Wii U GamePad connects as a Bluetooth controller. |

Release tags identify published builds. Source links pin the snapshots reviewed, not necessarily the code in each release. None was run for this plan.

## BlackBear references

| Source | Decision |
| --- | --- |
| StonedModder’s native app template[3] | Read setup and build profiles first.[24][27] Check the filesystem and package layout separately.[25][26] Its demo advances after a rejected frame submission; the Revived template draws the pending buffer once, bounds resubmission and advances only on success.[96] Adopt one behavior inside a single tree. |
| StonedModder’s preserved UI kit[6] | Borrow focus behavior, lists and dialogs, not a gallery of themes.[30] |
| BlackBearRevived template and UI[45][48] | Compare revisions and licenses before adopting changes. Do not assume identical history or ABI. |
| OpenGL SDK[46] | Candidate for the 3DS renderer. Validate a draw, offscreen target, readback and synchronization before committing to it. |
| Native input research[47] | Signed-in user, batched reads, edge detection, loss and reconnect. Test physical touch and motion separately. |
| Audio research[50] | Check PCM playback first. Measure decoder compatibility independently. |
| ProsperoLight[49] | Study pacing and return-to-menu behavior. A receiver is not our video sender. |

Both historical BlackBearReloaded repository URLs returned 404 during review. The BlackBearRevived profile states “Formerly BlackBearReloaded”; treat that as self-identification, not proof of a continuous repository history.[94] StonedModder’s template is marked both fork and template, with drakmor as parent, and its README keeps the old owner links.[95] The Revived template has a bot-published `1.000.010` skeleton release with a placeholder ID, not an owner application.[96][97] The two Pad trees differ even at the same header path, so do not mix revisions. Keep the copyright names in each file.

## Constraints to settle early

The template documents a native FE10 ELF in an FSELF, a generated `sce_module/libc.prx`, read-only `/app0` and conditional writable `/download0`. SaveData setup is not included.[25] Its converter handles FE10/import metadata and FSELF packaging, not guest instruction translation, and its C++ bridge is a loader shim with compatibility stubs, not a full libc.[24][27] `imports.txt` lists `scePthreadCreate` but not the ordinary `socket`, `bind`, `sendto` or `recvfrom` names used by the Stream host.[33][18] The API surface manifest uses identifiers, not a list of C names.[34] Check the actual link and a bounded native network test; this discrepancy does not prove networking is impossible.

Keep the normal title self-contained. A separate service is a design change requiring a measured blocker and approval. No firmware, kernel, loader or shell changes are part of this plan.

[3DS on PS5](00-Home.md) · [[00-Home]]<br>
[Build plan](11-Build-Plan.md) · [[11-Build-Plan]]<br>
[How the parts fit](13-Design.md) · [[13-Design]]

## Sources

[3] https://github.com/StonedModder/ps5-native-app-boilerplate/blob/6772f104dd79aa068268abe07b79e10f2d6bede4/README.md

[4] https://github.com/StonedModder/PShare/blob/45c1cc5f4e220a2328640bd478999edb70ae0cff/README.md

[6] https://github.com/StonedModder/ps5-homebrew-ui/blob/b36f0d7fcdcf02ed108576c65551702072a46634/README.md

[7] https://github.com/StonedModder/Ghostcontrol-PS5-USB-Controller-Patcher/blob/34b0c72662542aec28336ae5e2dc5c6551543071/README.md

[18] https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/libwupstream/wupstream.c

[24] https://github.com/StonedModder/ps5-native-app-boilerplate/blob/6772f104dd79aa068268abe07b79e10f2d6bede4/docs/GETTING_STARTED.md

[25] https://github.com/StonedModder/ps5-native-app-boilerplate/blob/6772f104dd79aa068268abe07b79e10f2d6bede4/docs/PLATFORM_NOTES.md

[26] https://github.com/StonedModder/ps5-native-app-boilerplate/blob/6772f104dd79aa068268abe07b79e10f2d6bede4/docs/DEPLOYMENT.md

[27] https://github.com/StonedModder/ps5-native-app-boilerplate/blob/6772f104dd79aa068268abe07b79e10f2d6bede4/docs/NATIVE_TOOLING.md

[28] https://github.com/StonedModder/VITA5/blob/ac6fbd893f2e9c3e93bf7d8b4e1b2b400289e851/docs/STREAMING.md

[29] https://github.com/StonedModder/PShare/blob/45c1cc5f4e220a2328640bd478999edb70ae0cff/docs/ARCHITECTURE.md

[30] https://github.com/StonedModder/ps5-homebrew-ui/blob/b36f0d7fcdcf02ed108576c65551702072a46634/docs/COMPONENTS.md

[33] https://github.com/StonedModder/ps5-native-app-boilerplate/blob/6772f104dd79aa068268abe07b79e10f2d6bede4/tooling/native/runtime/imports.txt

[34] https://github.com/StonedModder/ps5-native-app-boilerplate/blob/6772f104dd79aa068268abe07b79e10f2d6bede4/tooling/native/runtime/api-surface.txt

[45] https://github.com/BlackBearRevived/ps5-native-app-boilerplate/blob/de688dfd938dbed3f01d6d839bcbf08e1a9ee998/README.md

[46] https://github.com/BlackBearRevived/ps5-opengl/blob/490f369db7e04528eb41c4b4dc0ff0ab523cc3d4/README.md

[47] https://github.com/BlackBearRevived/ps5-native-gamepad-input-research/blob/bda3543ab4a070a385e605c9b8981fb4a7faadcd/README.md

[48] https://github.com/BlackBearRevived/ps5-homebrew-ui/blob/86cbd2fa83af5ce02f6016563195d4b7a8858e6d/README.md

[49] https://github.com/BlackBearRevived/ProsperoLight/blob/c90d4e47381b0279fe8106fa1fda5ad49c3f8a3f/README.md

[50] https://github.com/BlackBearRevived/ps5-audio-decoding-research/blob/2bbe1a455d734bc4a16413a17ed7cb1e2b848f6b/README.md

[75] https://github.com/StonedModder/VITA5/blob/ac6fbd893f2e9c3e93bf7d8b4e1b2b400289e851/app/src/vd/touch_bridge.cpp

[76] https://github.com/StonedModder/VITA5/blob/ac6fbd893f2e9c3e93bf7d8b4e1b2b400289e851/app/src/audio_pipe.cpp

[77] https://github.com/StonedModder/PShare/blob/45c1cc5f4e220a2328640bd478999edb70ae0cff/src/platform/ps5/pad.cpp

[78] https://github.com/StonedModder/Ghostcontrol-PS5-USB-Controller-Patcher/blob/34b0c72662542aec28336ae5e2dc5c6551543071/ui/src/main.cpp

[91] https://github.com/StonedModder/PShare/releases/tag/1.0

[92] https://github.com/StonedModder/VITA5/releases/tag/v1.0.0

[93] https://github.com/StonedModder/Ghostcontrol-PS5-USB-Controller-Patcher/releases/tag/v2.2.5-beta

[94] https://github.com/BlackBearRevived

[95] https://github.com/drakmor/ps5-native-app-boilerplate/tree/470695e0c557f99ff2df0e36e4df713c5e636526

[96] https://github.com/BlackBearRevived/ps5-native-app-boilerplate/tree/de688dfd938dbed3f01d6d839bcbf08e1a9ee998

[97] https://github.com/BlackBearRevived/ps5-native-app-boilerplate/releases/tag/1.000.010
