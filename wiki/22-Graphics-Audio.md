---
title: "Graphics, audio and camera"
tier: proposal
status: open
sources:
  - "https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/ARCHITECTURE.md"
  - "https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/port/wiiu/gx2_backend.cpp"
  - "https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/third_party/3dsrecomp/runtime/services/cam.cpp"
  - "https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/tools/shader_observations/README.md"
  - "https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/third_party/3dsrecomp/runtime/audio/dsp_core.cpp"
  - "https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/third_party/3dsrecomp/runtime/services/y2r.cpp"
updated: 2026-12-15
tags: [ps5, runtime]
---

# Graphics, audio and camera

Replace GX2 and its compiled shaders. Preserve what the guest draws and hears. Compare output to controlled captures, not to an empty successful present.

## Graphics

PICA work, shader discovery and Wii U rendering.[12][53][83]

- [ ] **G01** Start with a CPU reference draw and a patterned top and lower surface. Match orientation, color order, padded stride, clipping and both display transfers.
- [ ] **G02** Decode PICA command lists, register changes, vertex formats, indices, primitive order, uniforms and geometry stages. Compare a deterministic draw trace.
- [ ] **G03** Test tiled, compressed, mipmapped and indexed sources where applicable; check texture formats, sampling, swizzle, coordinate modes and replacement lookup.
- [ ] **G04** Match lighting tables, material combiners, fragment tests, fog, depth/stencil, masks, blending, viewport and scissor. Retain a known pixel result per fixture.
- [ ] **G05** Track target ownership, memory fills, aliasing, copies, readbacks, scaled transfers, partial slices and reuse. Fail on stale or prematurely retired surfaces.
- [ ] **G06** Prove the PS5 graphics path with an offscreen target and readback. Record driver, shader limits and stalls; do not assume desktop features from a version string.
- [ ] **G07** Gather vertex, geometry, fragment and material states from static assets, compressed archives, headless trials and permitted user observations. Deduplicate by full state.
- [ ] **G08** Generate target shaders, validate cache keys and precompile common variants. Invalidate on compiler, device, source or render-state changes. Never ship GX2 binaries as PS5 shaders.
- [ ] **G09** Exercise shader branches, register pressure, loops, jumps, missing variants and compiler failures. Compare fallback output with the reference and disclose incomplete draws.
- [ ] **G10** Bound shader workers, draw-state, texture and surface caches. Test eviction under pressure, delayed completion and recovery after a rejected compile.
- [ ] **G11** Verify frame pacing, VBlank, rendering resolution, independent layouts and clean screen capture. Count original game frames separately from repeated transport frames.

## Sound, movies and sensors

The source has DSP, microphone, camera and color-conversion paths.[88][66][89]

- [ ] **A01** Test channel mixing, gain, resampling, loop points, codec selection and buffer completion. Check stereo and silence with known audio and an audible PS5 test.
- [ ] **A02** Compare AAC and other required decoder paths. Verify licensing and measure startup, seek and playback before selecting platform or portable decoding.
- [ ] **A03** Drive TV and GamePad from the same timeline with separate queues. Test mute, volume, routing, underrun, overflow, pause, reconnect and drift.
- [ ] **A04** Exercise movie playback, Y2R conversion, tiled output, timing, frame skipping and return to gameplay. Check audio sync through a long clip.
- [ ] **A05** Request microphone access only when needed. Convert GamePad mono capture to the requested guest format. Test denied input, release and the optional blow shortcut.
- [ ] **A06** Request camera access only when needed. Decode the returning image, then test crop, flip, resolution, cadence, YUYV/RGB565, lost frame recovery and completion events.
- [ ] **A07** Check accelerometer and gyro axis order, signs, calibration, idle drift and timestamps. Prevent a device change from causing a sudden rotation.

[3DS on PS5](00-Home.md) · [[00-Home]]<br>
[Project checklist](01-Open-Items.md) · [[01-Open-Items]]<br>
[Recompiler and runtime](21-Recompiler.md) · [[21-Recompiler]]<br>
[Stream checklist](31-Stream.md) · [[31-Stream]]

## Sources

[12] https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/ARCHITECTURE.md

[53] https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/port/wiiu/gx2_backend.cpp

[66] https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/third_party/3dsrecomp/runtime/services/cam.cpp

[83] https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/tools/shader_observations/README.md

[88] https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/third_party/3dsrecomp/runtime/audio/dsp_core.cpp

[89] https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/third_party/3dsrecomp/runtime/services/y2r.cpp
