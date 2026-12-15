---
title: "Decisions and corrections"
tier: proposal
status: open
sources:
  - "https://github.com/StonedModder/ps5-native-app-boilerplate/blob/6772f104dd79aa068268abe07b79e10f2d6bede4/README.md"
  - "https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/libwupstream/README.md"
  - "https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/libwupstream/wupstream.c"
  - "https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/menu/stream/main.c"
  - "https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/builder/pipeline.py"
  - "https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/third_party/3dsrecomp/runtime/services/misc.cpp"
  - "https://github.com/BlackBearRevived/ps5-opengl/blob/490f369db7e04528eb41c4b4dc0ff0ab523cc3d4/README.md"
  - "https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/builder/compat.json"
  - "https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/libwupstream/x264-drh-mode.patch"
updated: 2026-12-15
tags: [ps5, planning]
---

# Decisions and corrections

| Question | Current decision | Revisit when |
| --- | --- | --- |
| One universal launcher? | Start with a desktop builder and a native title per game. | A tested native loading model preserves static recompilation and ordinary launch. |
| New GamePad software? | Use the existing Stream mode first.[9] | A measured incompatibility needs a client change. |
| Computer required during play? | No for the target. A relay is an explicit fallback, not direct support. | Direct encoding has been measured on PS5. |
| Target renderer? | Compare the OpenGL candidate with controlled reference images.[46] | Native draw, readback and timing results are available. |
| Core controls? | DualSense always available; GamePad optional, never a prerequisite. | Physical input tests show a conflict. |
| Which template? | Use the preserved StonedModder base first.[3] | A comparison validates a replacement. |
| Name and license? | Directory name is descriptive, not a brand. Distribution terms remain open. | Public release review. |

## Corrections

| Assumption | Evidence | Consequence |
| --- | --- | --- |
| A normal H.264 stream will work. | The client needs a modified encoder format.[18][72] | Test the exact encoder early. |
| A tag read proves a game can scan it. | The fork assigns `nfc:u` to a generic handler.[44] | Require an independent guest test. |
| Upstream compatibility proves PS5 support. | The upstream list distinguishes Wii U and Cemu.[57] | Start with an empty PS5 record. |
| Closing a stream is immediate. | The host sends a 1-byte close; the receiver drops frames under four bytes before handling it.[18][19] | Expect a timeout; test reconnect and a four-byte close. |
| The GUI runs the same trial as the console. | A separate PC trial can learn missing targets at runtime; console misses can be fatal.[40] | Treat host success as weaker evidence than a native run. |

[3DS on PS5](00-Home.md) · [[00-Home]]<br>
[Build plan](11-Build-Plan.md) · [[11-Build-Plan]]<br>
[Open-source release](42-Release.md) · [[42-Release]]

## Sources

[3] https://github.com/StonedModder/ps5-native-app-boilerplate/blob/6772f104dd79aa068268abe07b79e10f2d6bede4/README.md

[9] https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/libwupstream/README.md

[18] https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/libwupstream/wupstream.c

[19] https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/menu/stream/main.c

[40] https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/builder/pipeline.py

[44] https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/third_party/3dsrecomp/runtime/services/misc.cpp

[46] https://github.com/BlackBearRevived/ps5-opengl/blob/490f369db7e04528eb41c4b4dc0ff0ab523cc3d4/README.md

[57] https://github.com/J-Glitch2502/3dii-u/blob/33850dee74ac50883ca55129205e18b14a6a54fb/builder/compat.json

[72] https://github.com/ravensclawx/wup-homebrew/blob/5252e7d0ba365ae93d19746c66f27902ba5fbd1c/libwupstream/x264-drh-mode.patch
