# Architecture

PSDS splits into five boundaries. Freeze the contracts before parallel work. C interfaces at platform edges. Host evidence does not close console or GamePad tasks.

## Overview

```
  webui/  --->  builder/  --->  packaged title
                     |
                     v
              native runtime (PS5 title)
                 |          |
            TV / DualSense  pad/  --->  Wii U GamePad (Stream)
                 |
            debug protocol <--- debugger/ (stdio MCP, host only today)
```

## Native runtime

**Owns:** the PS5 title process, guest services, top and lower surfaces, TV compose, DualSense input, mixed audio, per-user storage, process lifetime.

**Does not own:** desktop packaging UI, GamePad Wi-Fi transport details, MCP tool surface, image preflight.

**Today:** host fixture under `native/debug/` only. No console title in this tree yet. Planned adapters live under `native/src/` per [PLAN.md](../PLAN.md) (display, input, audio, storage, stream worker).

**Rules:** separate top and lower buffers; never present mixed frames. A failed pad worker must leave TV input live. Disposable test title IDs only; never reuse a failed identity. Unmodified template path is the baseline before adapters.

## Debug protocol

**Owns:** request/reply framing (protocol v1), session state, capture payload layout, action model. Spec: [wiki/45-Debug-Protocol.md](../wiki/45-Debug-Protocol.md).

**Implementations that must agree:**

| Piece | Role |
| --- | --- |
| `native/debug/protocol.*` | App-side session; no stdio of its own |
| `fixtures/two_screens/` | Original scene driving the fixture |
| `debugger/` | MCP client of the stream; tools and schemas |
| `tests/debug/`, `tests/host/` | Contract tests |

**Does not own:** public listeners, file/save/shell/process tools, GamePad networking.

**Rules:** stdio or private loopback forward only. Reads by default; `--control` for playback, input and scenarios. Restore ordinary play on disconnect. No protocol change without updating client, server, fixture and [wiki/45-Debug-Protocol.md](../wiki/45-Debug-Protocol.md) together.

## Builder

**Owns:** local game intake, structural preflight, prepare/recompile pipeline (planned), package folder and manifest, CLI and the engine behind the UI.

**Today:** `builder/preflight.py` and `builder/cli.py` — read-only header/consistency check. Reports only `ok` / `format` / `verified` and a short fixed error. No keys, decrypt, extract or path leakage.

**Does not own:** runtime playback, debug MCP, GamePad session, console deployment until readback is proven.

**Rules:** source files stay unchanged. Wrong base or incompatible options → no partial package. Private images stay on the operator machine.

## Web UI (`webui/`)

**Owns:** desktop presentation of the same builder engine: library, options, progress, open-folder. Planned default path: Add game → Build → Open folder.

**Does not own:** build semantics (builder), protocol, pad transport, native adapters.

**Rules:** first-time flow without a terminal. Advanced flags stay out of the default window. CLI and UI must share inputs and outcomes. Directory is a reserved slot; not present in the tree yet.

## Pad library (`pad/`)

**Owns:** Stream-mode session toward a prepared WUP-010: discovery/connect, lower-screen send, audio, button/touch/motion return, clean disconnect and timeout behavior. Upstream reference: wup-homebrew Stream / libwupstream.

**Does not own:** TV compose, DualSense, builder packaging, debug protocol.

**Rules:** stock GamePad pairing alone is not this feature. Host (PC) proof ≠ integrated PS5 proof. Sender runs off the game thread; drop stale frames rather than queue them. On loss: release controls, stop pad audio, keep TV play. Directory is a reserved slot; not present in the tree yet.

## Ownership summary

| Boundary | Code home | Primary wiki |
| --- | --- | --- |
| Native runtime | `native/` | [13-Design](../wiki/13-Design.md), [12-PS5-References](../wiki/12-PS5-References.md) |
| Debug protocol | `native/debug/`, `debugger/`, `fixtures/` | [45-Debug-Protocol](../wiki/45-Debug-Protocol.md), [46-Debugger](../wiki/46-Debugger.md) |
| Builder | `builder/` | [20-Builder](../wiki/20-Builder.md) |
| Web UI | `webui/` (planned) | [10-Experience](../wiki/10-Experience.md), [20-Builder](../wiki/20-Builder.md) |
| Pad library | `pad/` (planned) | [30-GamePad](../wiki/30-GamePad.md), [31-Stream](../wiki/31-Stream.md) |

One integrator owns build contracts, entry point and manifests. Separate owners may take desktop prep, CPU/graphics, device transport and evidence review. One person controls hardware at a time. A later stage is never marked done because an earlier stage passed.
