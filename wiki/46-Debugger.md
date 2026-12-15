---
title: "Debug server"
tier: proposal
status: open
sources:
  - "45-Debug-Protocol.md"
  - "40-Tests.md"
updated: 2026-12-15
tags: [ps5, testing]
---

# Debug server

Local stdio MCP server for development builds. Thirteen tools, three resources, three prompts. No network listener, no file or save access, no process control. A build is reachable only through a private loopback forward to a port that the build itself exposed.

## Tools

| Tool | Answers |
| --- | --- |
| `status` | Session, build identity, frame and pause state. Never launches anything. |
| `connect` | Forwarded build, or the original two-screen fixture when no port is given. |
| `disconnect` | Restores playback, then releases the session. |
| `playback` | Pause or resume without discarding progress. |
| `step` | Advances neutral frames; pauses first if needed. |
| `pad_press` | Holds one control for one frame, then releases it. |
| `capture` | Both surfaces from one frame, with a hash and per-screen description. |
| `screen_image` | One captured surface as a PNG. |
| `diff_frames` | Changed pixels, bounds and peak delta for an optional region. |
| `stats` | Audio, frame, drop and last render timing counters. |
| `events` | Bounded recent runtime events. |
| `run_scenario` | Ordered steps, stop at the first failure, restore playback. |
| `evidence` | Last scenario result and the state observed after it. |

Reads are allowed by default. Playback, stepping, input and scenarios require `--control` at launch. Every response is a JSON object; every mutating path restores playback on disconnect.

## How to run

```sh
make setup
make debug                                   # fixture or an already forwarded build
uv run python -m debugger --forward 44032 --build local-1 --control
```

Register with Hermes:

```sh
printf 'y\n' | hermes mcp add ps5-3ds-debug \
  --command "$PWD/.venv/bin/python" --args -m debugger
```

The registered command runs from the agent host, so use an absolute path and the project's own interpreter. `serve_debug.py` works from any directory. A running chat needs `/reload-mcp` before the tools appear.

## Verified locally

`make test-debug` runs 27 checks: 16 protocol/link, plus the compiled fixture end to end (connect, both surfaces, touch, diff, audio counters, restore). No listening socket exists in the server; it only dials a forward or spawns the fixture. Resources and prompts are exercised over a real stdio session.

## Checks

- [x] **DB01** Start the server with no build present. Confirm `status` reports disconnected and `capture` refuses.
- [x] **DB02** Connect to the fixture, capture both screens and confirm the sizes, hashes and black percentage.
- [x] **DB03** Refuse a build whose identity or target differs from the requested one.
- [x] **DB04** Drop the stream mid-request. Confirm the session closes, the reason is short and no stale frame is reused.
- [x] **DB05** Confirm a read-only launch refuses stepping, presses, playback and scenarios without changing the app.
- [x] **DB06** Run a failing scenario. Confirm it stops at the failed step, resumes playback and reports whether restoration worked.
- [x] **DB07** Map GamePad pixels to the lower screen and confirm a border tap is refused rather than clamped.
- [x] **DB08** Confirm the reply, capture and scenario limits hold, including the 600-frame session budget.
- [ ] **DB09** Attach a real development build through a loopback forward and repeat DB02, DB06 and DB07.
- [x] **DB10** Confirm the server opens no listening socket and exposes no file, save, shell or process operation.
- [x] **DB11** Read both resources and run all three prompts against a stalled fixture.
- [x] **DB12** Register in Hermes, run one real tool call, then confirm the entry survives a restart.

[Debug protocol](45-Debug-Protocol.md) · [[45-Debug-Protocol]]<br>
[Hardware tests](40-Tests.md) · [[40-Tests]]
