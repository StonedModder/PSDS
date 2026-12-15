---
title: "Stream checklist"
tier: proposal
status: open
sources:
  - "https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/libwupstream/README.md"
  - "https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/libwupstream/wupstream.h"
  - "https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/libwupstream/build.sh"
  - "https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/libwupstream/wupstream.c"
  - "https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/menu/stream/main.c"
  - "https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/third_party/3dsrecomp/runtime/services/misc.cpp"
  - "https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/libwupstream/tools/standin.py"
  - "https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/libwupstream/tools/drcverify.py"
  - "https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/libwupstream/x264-drh-mode.patch"
updated: 2026-12-15
tags: [ps5, gamepad]
---

# Stream checklist

**Host** means PS5 in the proposed design. **Client** means the GamePad’s existing Stream mode. Host API calls and guest-visible behavior must be checked separately.

## Wire facts behind the checklist

The pad is the UDP **listener** even though it displays the stream. The host sends a 32-byte version 3 hello, then a keepalive about every 250 ms. The first hello owns the pad's one peer slot; the pad expires after 1.5 s of silence and the host after 2 s without input.[10][18][19]

| Path | Format and limit |
| --- | --- |
| Video in | 854 × 480 RGBA or BGRA with byte stride, converted to limited-range BT.601 I420 |
| Encoder | Single-thread patched x264, veryfast/zerolatency, nominal 60 fps, CRF 18, 10,000 kb/s cap |
| Video out | CABAC slices in fragments of at most 1400 bytes, four assembly slots of 128 packets, resend from an eight-frame history and a 45 ms incomplete-frame cutoff |
| Audio | 48 kHz signed 16-bit stereo, 16-byte blocks up to 1408 payload bytes; queued in arrival order only below 128 ms; no sequence repair |
| Input | 8-byte feedback header plus the 128-byte report on sequence change or every 50 ms; latest state, not guaranteed edges |

The refresh feedback targets 59.94 Hz with about two frames (33 ms) of cushion. That is not an end-to-end latency promise. Frame submission waits on the sender, not on a display acknowledgement, so keep it off the TV, render and audio deadlines.[18]

Audio needs a continuous feed. The upstream sketch advances about 800.8 stereo frames per refresh; the simpler examples use 800 or alternate 801/800 and will drift.[9][18]

**Close needs its own test.** The host sends three one-byte `Q` packets. The pad receiver ignores packets shorter than four bytes before it checks for `Q`, so a close may appear as a timeout rather than an immediate exit. The desktop stand-in accepts the short packet, which can hide this.[18][19][70]

## Public interface

Each function links to its pinned implementation. Signatures and device contract: `libwupstream/wupstream.h`.[10][18]

- [ ] **W01** [`wupstream_open`](https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/libwupstream/wupstream.c#L167) · Find the selected waiting pad, open one session and synchronize. Test none, two, busy, incompatible and canceled attempts. Keep explicit-address handling internal.
- [ ] **W02** [`wupstream_frame`](https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/libwupstream/wupstream.c#L372) · Check RGBA and BGRA, stride, moving patterns, repeats and failure. Keep the blocking send off the game and TV threads.
- [ ] **W03** [`wupstream_audio`](https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/libwupstream/wupstream.c#L396) · Send signed 16-bit left/right pairs at 48 kHz. Test channel separation, gaps, pause and long-run drift without rounding every video frame to the same sample count.
- [ ] **W04** [`wupstream_mic`](https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/libwupstream/wupstream.c#L415) · Read 48 kHz mono only after consent. Test short reads, denial, a guest response to a sound and capture shutdown.
- [ ] **W05** [`wupstream_camera`](https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/libwupstream/wupstream.c#L436) · Receive 640 × 480 H.264. Bound the buffer and recover after a missing frame and a new keyframe. Verify a decoded guest image, not just a packet.
- [ ] **W06** [`wupstream_nfc`](https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/libwupstream/wupstream.c#L473) · Test startup, no tag, placement, change, removal, UID-only versus complete Type 2 data and the guest reaction. No write support implied.
- [ ] **W07** [`wupstream_ir_send`](https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/libwupstream/wupstream.c#L503) · Verify timing count, carrier, completion and failure with a consenting test receiver. Keep separate from 3DS accessory input.
- [ ] **W08** [`wupstream_ir_learn`](https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/libwupstream/wupstream.c#L506) · Learn a test code, handle timeout and cancellation, and recover video after learning. Keep the blocking operation off the render thread.
- [ ] **W09** [`wupstream_sensorbar`](https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/libwupstream/wupstream.c#L514) · Turn the sensor bar on and off, verify the physical change and restore it on exit. This does not provide Wii Remote input.
- [ ] **W10** [`wupstream_home_light`](https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/libwupstream/wupstream.c#L515) · Verify off, intermediate and full HOME light brightness and cleanup. Avoid changes unless requested.
- [ ] **W11** [`wupstream_rumble`](https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/libwupstream/wupstream.c#L519) · Test start, stop and cleanup on crash or loss. Only map to a game where a real effect exists.
- [ ] **W12** [`wupstream_backlight`](https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/libwupstream/wupstream.c#L468) · Test levels 1–6, off, recovery and explicit persistence. Keep the stock brightness setting unchanged.
- [ ] **W13** [`wupstream_input`](https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/libwupstream/wupstream.c#L256) · Check all buttons, stick clicks, both sticks, touch, motion, raw report, volume, backlight, battery, charging and plugged state. Treat unknown battery as unknown.
- [ ] **W14** [`wupstream_offer_quit`](https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/libwupstream/wupstream.c#L251) · Expose Quit Game only when the runtime can end a game safely. Check HOME, Resume and Disconnect with the option disabled and enabled.
- [ ] **W15** [`wupstream_quit_asked`](https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/libwupstream/wupstream.c#L252) · Consume a repeated remote quit request once. Test while saving. Finish the guest session without forcing the PS5 process to exit.
- [ ] **W16** [`wupstream_close`](https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/libwupstream/wupstream.c#L526) · End the session cleanly. Stop workers, sockets, sensors and effects, release buttons and verify another session can connect. A pad may observe the host's short `Q` only as a timeout; accept either path and prove reconnect.
- [ ] **W17** Verify close on physical hardware. If the pad exits only by timeout, measure the delay and test a four-byte close as a compatible host change.

## Connection and recovery

The upstream client describes version 3, UDP discovery on 50001 and a pad listener on 50000. Its timeout is not the same as the host timeout.[19][18]

- [ ] **V01** Check versioned announcements, device choice, first sender ownership and a busy pad. Ignore malformed replies, unsupported versions and unexpected peers.
- [ ] **V02** Verify hello, keepalive, display clock lock, feature flags and the short program name. A device that only announces itself must not read as ready.
- [ ] **V03** Test the modified x264 build on a host and then PS5. Check the patch, pixel conversion, packet boundaries, refresh lock, decoder buffer and recovery frames.[17][72]
- [ ] **V04** Test the 59.94 Hz path, slow source repeats, long loading pauses, lost fragments, resend requests, stalls and rate limits. Never equate repeats with game speed.[10]
- [ ] **V05** Handle audio sequence gaps and queue limits. Check timing while camera, mic, NFC and both screens are active together.
- [ ] **V06** Parse the complete 128-byte input report. Exercise A/B/X/Y, D-pad, L/R, ZL/ZR, +/−, HOME, TV and both clicks. Leave SYNC to the pad.[18]
- [ ] **V07** Test normal HOME menu entry, neutral controls while open, Resume, Disconnect, Quit Game, power-off, PS5 suspension and new-session cleanup.
- [ ] **V08** Test a lost connection on each side, delayed packets from the prior session and a fresh reconnect without stuck controls. Check concurrent independent handles separately from the single-player UI.
- [ ] **V09** Check that revoking mic, camera or NFC access stops data at the source. If no individual stop call exists, close and reopen without those features.
- [ ] **V10** Exercise upstream sketch, padtest, camera, mirror and play examples as separate baselines. Use the stand-in, loss controls and decoder checker only as host tests.[9][70][71]
- [ ] **V11** Keep quality, bitrate, statistics, packet-loss injection, dumps and advanced encoder settings in developer builds. Verify the checked source revision and patch before updating.
- [ ] **V12** Test the exact encoder patch, CRF, bitrate cap, I420 conversion, 1400-byte fragments, resend history and 45 ms cutoff before optimizing a game scene.

## Limits

The upstream 3DS fork lists `nfc:u` among its generic service registrations.[44] A pad tag read alone does not implement the guest service. Likewise, the GamePad’s remote functions do not replace the Circle Pad Pro. Keep these tests separate.

[3DS on PS5](00-Home.md) · [[00-Home]]<br>
[Wii U GamePad](30-GamePad.md) · [[30-GamePad]]<br>
[GamePad software](32-GamePad-System.md) · [[32-GamePad-System]]<br>
[Hardware tests](40-Tests.md) · [[40-Tests]]

## Sources

[9] https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/libwupstream/README.md

[10] https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/libwupstream/wupstream.h

[17] https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/libwupstream/build.sh

[18] https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/libwupstream/wupstream.c

[19] https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/menu/stream/main.c

[44] https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/third_party/3dsrecomp/runtime/services/misc.cpp

[70] https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/libwupstream/tools/standin.py

[71] https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/libwupstream/tools/drcverify.py

[72] https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/libwupstream/x264-drh-mode.patch
