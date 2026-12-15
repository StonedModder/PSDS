---
title: "Debug protocol"
tier: proposal
status: open
sources:
  - "13-Design.md"
  - "25-Tooling.md"
updated: 2026-12-15
tags: [ps5, testing]
---

# Debug protocol

Development builds only. A single controller talks to one application over a private, ordered stream. The host fixture uses pipes. An attached build must use a private loopback forward to a trusted development session. No public listener, process access, file commands, or save operations. Close on timeout, truncation, or an invalid reply. Never replay a command automatically.

## Version 1

One ASCII request per line (LF, at most 96 bytes including LF). One compact JSON object per reply (LF, at most 4096 bytes including LF). A successful `CAPTURE` appends a fixed binary body **without** a trailing delimiter. Serialize requests. Use unsigned decimal integers, one space between fields, no blank lines. No unsolicited output. A rejected request must not change state. Error: `{"ok":false,"error":"invalid"}`; other codes: `running`, `paused`, `unsupported`, `busy`. No free-form messages.

| Request | Reply in addition to `ok: true` |
| --- | --- |
| `HELLO` | `protocol: 1`, `app: "ps5-3ds"`, `target: "host"` or `"ps5"`, `build` (1–64 letters, digits, dots, underscores or hyphens), `scene: "two-screens"` or `"title"` |
| `STATUS` | State below |
| `PAUSE`, `RESUME` | State; idempotent. The fixture starts paused at frame zero. Running advances at 60 ticks per second on a monotonic clock. |
| `STEP n` | State after 1–600 neutral frames while paused; a scenario budgets 600 stepped frames in total |
| `PRESS button n` | State after holding one control for 1–120 frames while paused. Release before replying. Choices: A B X Y L R START SELECT UP DOWN LEFT RIGHT. |
| `TOUCH x y n` | Same, on the lower surface: x 0–319, y 0–239. A new press or touch increments `actions` exactly once, not once per tick. |
| `CAPTURE` | `frame`, `bytes: 518400`. Packed RGB8, top-left first, 400×240 then 320×240 from **one** frame. No padding. |
| `STATS` | `frame`, `audio_frames` (stereo pairs generated), `peak_l`, `peak_r` (absolute 16-bit peaks), `underruns`, `dropped`, `render_us` (last measured draw). Nonnegative integers or null if unavailable. |
| `EVENTS` | `events`: chronological array of up to 24 objects with integer `frame` and short `code` matching `[a-z][a-z0-9_]{0,31}`. No raw logs. |

State fields: `frame` (integer), `paused` (boolean), `actions` (integer), `button` (string or null), `touch` (pair of integers or null). Released controls read null. Frame and action counts never decrease within a session. No reset command: end and start a new host process for a clean run. The application must release any test input and restore ordinary play on loss of an attached controller. For game builds, use a disposable profile only.

[Design](13-Design.md) · [[13-Design]]<br>
[Diagnostics](25-Tooling.md) · [[25-Tooling]]<br>
[Debug server](46-Debugger.md) · [[46-Debugger]]
