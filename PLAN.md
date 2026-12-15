# Implementation plan

**Product:** PSDS (PlayStation Dual Screen).

**Goal:** Build one game locally, start it on PS5 and use the real Wii U GamePad without a computer in the play path.

**Architecture:** A desktop builder prepares and recompiles a program ahead of time. A native title provides the 3DS runtime and independent displays. A separate sender thread handles the GamePad. DualSense and TV operation remain independent of that connection. Boundaries: [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md). Layout: [docs/REPO-LAYOUT.md](docs/REPO-LAYOUT.md).

**Proposed stack:** 3Dii U’s modified 3dsrecomp, generated C, C/C++ adapters, native PS5 template, candidate OpenGL renderer, libwupstream and its modified x264. Verify each before adoption.

[Project wiki](wiki/00-Home.md) · [Acceptance tasks](wiki/01-Open-Items.md) · [Pinned sources](wiki/06-Source-Index.md) · [Contributing](CONTRIBUTING.md)

## Scope

The paths below are proposals, not existing source files. Use original test programs. Keep games, keys, generated game code and console files out of this repository.

## Task 1 — Unchanged baseline (X01)

- Read the template’s `docs/GETTING_STARTED.md`, `docs/PLATFORM_NOTES.md`, `docs/NATIVE_TOOLING.md` and `docs/DEPLOYMENT.md` at the revision in the wiki. Preserve this wiki if establishing a separate clean template checkout under `native/`.
- Use a Linux build directory. Keep `native/Makefile`, `native/src/main.cpp`, the target CRT, converter, generated runtime and lifetime model unchanged. Reserve a fresh, unused test identity per candidate; never reuse a failed one. Record it outside public source.
- In `native/`, after selecting the actual fresh values: `make init TITLE_ID="$TITLE_ID" APP_NAME="$APP_NAME"`, `make doctor`, `make`, `make lint`, `make test`. Check each exit code and inspect the actual test list. Reference: [baseline](wiki/12-PS5-References.md).
- Verify native image type, runtime digest, dependencies, identity, package integrity and all files. During a hardware test, verify staged files, permissions, exact registration and running process. Record a visible frame and normal shell close. Stop on an unexplained difference. Do not change the console environment.

## Task 1b — Debug server (DB01–DB12)

- Keep `debugger/` stdio-only: no listener, file, save, shell or process tool. Run `make test-debug`; it must pass before any hardware session.
- Attach a build only through a private loopback forward with `--build`, and require `--control` for playback, input and scenarios. Confirm playback is restored on disconnect.
- Do not extend the protocol without updating [the protocol](wiki/45-Debug-Protocol.md); client, server and fixture parse the same fields.

## Task 2 — Controlled input and host proof (C01–C11, X03)

- Write expected register, pixel, audio and save results first in `tests/fixtures/two_screens/expected.json`. Verify missing or altered output fails comparison in `tests/host/test_fixture.py`.
- Create original `fixtures/two_screens/source/main.c`: independent counters, corner targets, a tap that changes the TV, a stereo tone and a persisted counter. Establish the trusted reference trace.
- Pin the modified compiler and licenses under `deps/manifest.toml`. In `builder/prepare.py` and `builder/recompile.py`, select input, discover entries, generate C, compile x86-64, compare output. Deliberately remove one indirect target to require an actionable failure.
- Add `tests/host/test_memory.cpp` before `runtime/guest_memory.cpp`. Check range, overflow, permissions, thread safety, 64-bit host pointer handling and failure to reserve the address space. Verify generated object linkage, not just compilation.

## Task 3 — Physical GamePad proof (W01–W17, V01–V12, X05–X06)

- Start with a physical prepared GamePad and the matching desktop reference. Record menu version, independent picture, input and sound. Do not modify firmware. Host evidence does not pass X06.
- Write `tests/host/test_pad_session.cpp` and `tests/host/test_pad_touch.cpp`. First fail on stale input, borders, a changed layout, packet loss, repeated quit or blocked sender. Derive the pixel vectors from [GamePad geometry](wiki/30-GamePad.md).
- Prototype `native/src/stream/session.cpp`, `native/src/stream/encoder.cpp` and `native/src/stream/input.cpp` with the real encoder patch. Check every import, socket, timer, worker start, memory budget and license before linking. No dummy symbols. A failed worker must leave TV input live.
- Exercise `native/src/tests/pad_pattern.cpp` as an isolated test build. Confirm pad display, touch return, audible output and cleanup with the PC disconnected. Measure load and jitter. Keep any optional relay evidence separate. Test close explicitly: the pad may only notice the host's one-byte `Q` as a 1.5 s timeout, so verify reconnect and, if needed, a four-byte close as a compatible host change.

## Task 4 — Native adapters and integration (X02, X04, X07)

- Add `tests/host/test_screen_pair.cpp`, `tests/host/test_mixer.cpp` and `tests/host/test_storage.cpp` first. Fail on mixed frames, swapped channels, stale ownership or a partial write. After each adapter lands, rerun that test and its rejection cases.
- Implement `native/src/platform/{display,input,audio,storage}.cpp` and `runtime/{services,dispatcher}.cpp`. Prove each on a separate candidate. Read the native renderer and controller examples first. Check imports and actual compiled tests after each change.
- Integrate in `native/src/main.cpp` only after independent results. Compare the host trace, distinguish top and lower buffers, test unplug, resume, restart and migration. Run [hardware tests](wiki/40-Tests.md) with no relay. Save artifacts locally and update `PROGRESS.md`.

## Task 5 — Builder and compatibility (B, M, D, F, U)

- Define tests in `tests/builder/test_manifest.py`, `test_queue.py`, `test_layers.py`, `test_cancel.py` and `test_transfer.py` before implementing the matching `builder/` modules. Reject wrong updates, interrupted outputs and changed bases; compare user files before and after.
- Provide `desktop/` UI and `builder/cli.py` around the same engine. User path: Add game, Build, Open folder. Review [copy and controls](wiki/10-Experience.md). Confirm a first-time user can finish without commands. Add device transfer only when readback is proven.
- Expand guest support by the source index and test cases. Write a failing fixture for each gap, make the smallest change, rerun focused and regression tests, then request independent review. Track each title, revision and environment separately.

## Task 6 — Publication gate (Z01–Z08)

- Prepare `LICENSE`, `THIRD_PARTY_NOTICES.md`, `docs/BUILDING.md`, `tests/release/test_contents.py` and a release allowlist only after dependency review. Test a contaminated fixture, then a clean archive. Check licenses, clean checkout, corresponding source and original art.
- Update the wiki with evidence in the same change. Keep unsupported features out of the UI. For a release, verify the public commit and release archive separately.

## Responsibilities

One owner integrates build contracts, entry point and manifests. Separate owners can work on desktop preparation, CPU traces, graphics, device transport and evidence review. One person controls hardware at a time. No next-stage success may be inferred from a successful earlier step.