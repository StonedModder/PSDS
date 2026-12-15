---
title: "Hardware tests"
tier: proposal
status: open
sources:
  - "https://github.com/StonedModder/ps5-native-app-boilerplate/blob/6772f104dd79aa068268abe07b79e10f2d6bede4/docs/GETTING_STARTED.md"
  - "https://github.com/StonedModder/ps5-native-app-boilerplate/blob/6772f104dd79aa068268abe07b79e10f2d6bede4/docs/PLATFORM_NOTES.md"
updated: 2026-12-15
tags: [ps5, testing]
---

# Hardware tests

**No hardware results yet.** These are acceptance tests, not measurements. Use an original homebrew fixture first. Freeze the exact build and test one change at a time.

## First demonstrations

Capture the TV and GamePad together. Save the build ID, hardware versions, settings and what changed.

- [ ] **X01** Build the unchanged template. Check the package, read back the installed files, verify the precise title starts and remains visible, close it normally and repeat.[24][25]
- [ ] **X02** Prove DualSense input, a continuously updating screen, a tone and writable storage independently on PS5. Check focus loss and cold relaunch.
- [ ] **X03** Build an original 3DS test program on the computer. Compare guest register and output traces with deterministic expected values. Exercise a bad branch and missing input.
- [ ] **X04** Run the recompiled test on PS5. Show different moving patterns on top and bottom, hear the tone, change a counter by touch, close fully and reload the saved value.
- [ ] **X05** On a computer, use a compatible Stream sample with the physical GamePad. Check image, speaker, buttons and touch. This is the device baseline only.
- [ ] **X06** On PS5, run a separate sender test with the computer disconnected. Show a live pad counter, read a tap back on TV, hear stereo sound and exit safely.
- [ ] **X07** Combine the last two PS5 tests. No PC in the play path. Change a value on the pad, verify both screens, save it and confirm it survives a full close.

## Stress and recovery

Initial targets below are design criteria. Revisit them only with recorded measurements.

- [ ] **Y01** Exercise every screen pairing, touch corners, border rejection, drag release, swap, scaling and menu focus. Compare expected and actual touch points automatically.
- [ ] **Y02** Test no pad, two waiting pads, busy pad, vanished announcements, poor Wi-Fi, wrong version, repeated loss and reconnect. No stuck input, frozen TV or lost save.
- [ ] **Y03** Run a 30-minute scene with and without the GamePad. Record frame times, unique frames, encode time, queue depth, memory, audio gaps, drift, drop and repeat counts.
- [ ] **Y04** Measure input-to-visible response with a high-speed camera and a contact indicator. Report median and 95th percentile with sample count, network and baseline. Never substitute ping for input latency.
- [ ] **Y05** Proposed first budget: no unbounded queue growth, no persistent audio underruns, under 50 ms sound drift and under 100 ms 95th-percentile touch-to-TV delay. Record misses, not just averages.
- [ ] **Y06** Test source loss while saving, storage exhaustion, malformed data, interrupted transfers and mismatched updates. Recover the prior save and playable build without a reinstall.
- [ ] **Y07** Repeat with actual speakers, physical motion, permitted sensors and ordinary menus. Test clean setup by someone without a development environment.

## Evidence to retain

Keep a local manifest with source revision, dependency versions, compiler options, artifact hashes, test identity, firmware, pad/menu versions and results. For native builds record file integrity, permissions, registration, launch, interaction and exit separately. Do not publish private captures, content hashes that identify a user, network identifiers or unredacted logs.

[3DS on PS5](00-Home.md) · [[00-Home]]<br>
[Project checklist](01-Open-Items.md) · [[01-Open-Items]]<br>
[What counts as tested](03-Evidence.md) · [[03-Evidence]]<br>
[Compatibility](41-Compatibility.md) · [[41-Compatibility]]

## Sources

[24] https://github.com/StonedModder/ps5-native-app-boilerplate/blob/6772f104dd79aa068268abe07b79e10f2d6bede4/docs/GETTING_STARTED.md

[25] https://github.com/StonedModder/ps5-native-app-boilerplate/blob/6772f104dd79aa068268abe07b79e10f2d6bede4/docs/PLATFORM_NOTES.md
