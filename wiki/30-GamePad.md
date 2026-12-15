---
title: "Wii U GamePad"
tier: proposal
status: open
sources:
  - "https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/README.md"
  - "https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/libwupstream/wupstream.h"
  - "https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/libwupstream/build.sh"
  - "https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/libwupstream/wupstream.c"
  - "https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/menu/stream/main.c"
  - "https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/libwup/README.md"
  - "https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/installer/README.md"
  - "https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/port/wiiu/screen_layouts.h"
  - "https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/menu/app/ui.c"
  - "https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/libwupstream/x264-drh-mode.patch"
  - "https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/website/help.html"
updated: 2026-12-15
tags: [ps5, gamepad]
---

# Wii U GamePad

**Preferred route:** run the game and the Stream host on PS5. Use the existing Stream screen on a prepared WUP-010. The PC builds the game but is not required during play. This route has not been tested on PS5.

## What the player needs

| Requirement | Detail |
| --- | --- |
| Pad model | WUP-010 |
| Homebrew menu | Compatible version; the SDK states LVC revision 7677.[35] |
| Wi-Fi | 5 GHz, WPA2 or a compatible mixed mode; not WPA3-only. Check channel, region, client isolation and broadcast reachability.[2][98] |
| Start | **−** → **Stream** → **Ready to Connect**.[67] The menu advertises version 3 to UDP 50001, listens on 50000 and hands the port to Stream.[19] |

An upstream Wii U installer and removal path exist.[38] Stock pairing alone is not this feature. Link to the upstream setup guide rather than handling firmware in the PS5 app.

## Proposed connection

1. Both devices join the same trusted local network. The PS5 may use Ethernet if discovery reaches the GamePad.
2. The player opens **Stream** with **−**. The PS5 offers **Connect**. Do not make the player type an address.
3. If several devices appear, require a choice. Never silently switch to another pad. An announcement is not a connection.
4. Confirm a live touch or button press from the selected pad and a fresh displayed frame. Enable game input only after neutral controls.
5. On disconnect, release controls, stop pad audio and rumble, pause when safe and move both screens to the TV. Offer **Reconnect** or **Use TV**. Never discard unsaved progress.

## What needs proving

| Direction | Work | First proof |
| --- | --- | --- |
| PS5 to GamePad | The 3DS lower screen, scaled to the pad, with stereo sound | Independent moving counter and a timed tone on physical hardware |
| GamePad to PS5 | Buttons, sticks, touch and motion | A touch changes the TV counter once and releases correctly |
| Optional sensors | Mic, camera, NFC and remote functions | Each passes a device test and a separate consumer test |

Stream uses a modified x264 encoder and a particular decoder input, not ordinary H.264 streaming.[17][18][72] Test that encoder and the PS5 networking and threading interfaces **before** spending time on a large game build. A PC sending pictures to the pad is only a reference test.

## Touch geometry

Use the rendered rectangle, not the full panel. The reference fits the 320 × 240 lower screen into a centered 640 × 480 area on an 854 × 480 GamePad.[52][10]

| Pad pixel | Expected 3DS point |
| --- | --- |
| (107, 0) | (0, 0) |
| (427, 240) | (160, 120) |
| (746, 479) | (319, 239) |
| x = 106 or 747 | Outside. Release any active touch. |

For every layout, subtract the lower image origin and scale by its displayed width and height, rounding down. Reject the margins before conversion. If only the top screen is visible, gameplay touch is off. Release an active point before changing layouts. The pause menu and keyboard consume their own touches.

## Privacy

The current Stream client accepts the first compatible sender and keeps one peer address. There is no identity authentication or transport encryption.[18][19] Treat it as a trusted-LAN feature, not authenticated pairing. Start discovery only by request. No internet relay, port forwarding or personal machine names. Mic, camera and NFC are off by default. Require consent before the first read. Stop capture on exit, loss or revoked access; verify on the pad, not just in the menu.

[3DS on PS5](00-Home.md) · [[00-Home]]<br>
[Stream checklist](31-Stream.md) · [[31-Stream]]<br>
[GamePad software](32-GamePad-System.md) · [[32-GamePad-System]]<br>
[Hardware tests](40-Tests.md) · [[40-Tests]]

## Sources

[2] https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/README.md

[10] https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/libwupstream/wupstream.h

[17] https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/libwupstream/build.sh

[18] https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/libwupstream/wupstream.c

[19] https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/menu/stream/main.c

[35] https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/libwup/README.md

[38] https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/installer/README.md

[52] https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/port/wiiu/screen_layouts.h

[67] https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/menu/app/ui.c

[72] https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/libwupstream/x264-drh-mode.patch

[98] https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/website/help.html
