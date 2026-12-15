# Third-party notices — PSDS

PSDS itself is licensed **GPL-3.0-or-later** (see [LICENSE](LICENSE)).

This file records every upstream component PSDS pins as a review reference or a
build input, per `wiki/42-Release.md` Z01: authors, repository, pinned revision,
changes, license, build recipe, binary source and redistribution decision.
Nothing in this list is vendored into the PSDS source tree; revisions are pinned
in `wiki/06-Source-Index.md` and `tools/check_baseline.py`, and
`tools/release_check.py` re-checks this file against those pins.

| Component | Authors | Repository | Pinned revision | Changes | License | Build recipe | Binary source | Redistribution decision |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| 3dii-u | J-Glitch2502 | https://github.com/J-Glitch2502/3dii-u | 33850dee74ac50883ca55129205e18b14a6a54fb | None; reviewed as a reference only (wiki/06-Source-Index.md) | EUPL-1.2 | Not built here; upstream desktop builder | None shipped | Not redistributed. EUPL-1.2 authorship, change and source obligations apply to any future derivative; GPL compatibility is conditional (wiki/42-Release.md), not a blanket relicense. |
| 3dsrecomp (bundled in 3dii-u) | 3dii-u and 3dsrecomp authors | https://github.com/J-Glitch2502/3dii-u (third_party/3dsrecomp) | 33850dee74ac50883ca55129205e18b14a6a54fb | None; reference only | EUPL-1.2 | Not built here | None shipped | Not redistributed; see the 3dii-u row. |
| wup-homebrew (libwupstream, Stream) | ravensclawx | https://github.com/ravensclawx/wup-homebrew | 5252e7d0ba365ae93d19746c66f27902ba5fbd1c | None; protocol reviewed in pad/ (Python reference only) | GPL-3.0-or-later | Upstream build.sh (pulls a patched x264; checked separately) | None shipped | Not redistributed here; device-side GamePad tooling stays upstream. |
| wup-homebrew installer | ravensclawx | https://github.com/ravensclawx/wup-homebrew (installer/) | 5252e7d0ba365ae93d19746c66f27902ba5fbd1c | None | GPL-2.0-or-later | Upstream installer build | None shipped | Left on the GamePad; not redistributed and not part of the PS5 path. |
| ps5-native-app-boilerplate | StonedModder | https://github.com/StonedModder/ps5-native-app-boilerplate | 6772f104dd79aa068268abe07b79e10f2d6bede4 | The local ps5-baseline checkout is modified ahead of this pin; tools/check_baseline.py accepts only the pristine pin and reports the difference | GPL-3.0 | ps5-baseline tools/build.sh (clang target; pinned toolchain) | Local dist/PPSA99999/ title package only | Source is not vendored in PSDS. Any binary distribution needs the GPL-3.0 corresponding-source review first (wiki/42-Release.md). |
| ps5-homebrew-ui | StonedModder | https://github.com/StonedModder/ps5-homebrew-ui | b36f0d7fcdcf02ed108576c65551702072a46634 | None; UI reference only | GPL-3.0 | Not built here | None shipped | Not redistributed; keep original notices even for a rewritten UI. |
| ps5-opengl | BlackBearRevived | https://github.com/BlackBearRevived/ps5-opengl | 490f369db7e04528eb41c4b4dc0ff0ab523cc3d4 | None; graphics reference only | GPL-3.0 | Not built here | None shipped | Not redistributed. |
| zlib | Jean-loup Gailly and Mark Adler | https://zlib.net/ (zlib-1.3.2.tar.gz) | bb329a0a2cd0274d05519d61c667c062e06990d72e125ee2dfa8de64f0119d16 | None | Zlib | ps5-baseline build fetches and verifies the pinned tarball (tools/check_baseline.py) | Linked into the local PS5 title build | Redistributable under the Zlib license; ship only with this notice and the corresponding source. |
| googletest | Google Inc. | https://github.com/google/googletest (googletest-1.17.0.tar.gz) | 65fab701d9829d38cb77c14acdc431d2108bfdbf8979e40eb8ae567edf10b27c | None | BSD-3-Clause | ps5-baseline test build (tools/check_baseline.py) | Test binaries only, never shipped | Test-only dependency; excluded from any distribution. |
| ps5-payload-sdk | Not stated in the pinned archive | Pinned zip consumed by the ps5-baseline toolchain (v0.42) | 8cfbc7cd5811e719eb4f0c47eea668d3dc7b40bc8ab11c4a5031d40c23ec02da | None | license not stated | ps5-baseline toolchain (tools/build.sh) | Objects linked into the local build | Permission unresolved: the pinned archive carries no license file. Not redistributed and not to be shipped until the terms are resolved (wiki/42-Release.md Z01). |

## Notes

- License texts for each component ship with the pinned upstream at the pinned
  revision; PSDS does not vendor those texts because it vendors no code.
- No Wii U asset bundle, no game data, no keys and no firmware are inherited
  from any upstream (checked by `tools/release_check.py`).
- Upstream licenses can change; re-verify each pinned revision before any
  publication and update this table plus `tools/release_check.py` PINS together.
