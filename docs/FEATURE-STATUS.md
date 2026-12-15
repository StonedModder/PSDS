# Feature status — verified against code and test runs

Audit date: 2026-12-15. Every ID in `wiki/01-Open-Items.md` and its linked pages appears exactly once below (246 IDs).

Status meanings (strict): **implemented** = working code verified by a passing test that was actually run for this audit; **partial** = some of the requested behavior is implemented and tested, the rest is missing; **absent** = no implementation exists. A plan, a wiki note or a checked box is not an implementation — every checked `DB*` box was re-verified against code and tests, and one (DB10) no longer matches the code.

## How this was verified

- `uv run pytest tests/` → **325 passed, 70 subtests passed** (this collects the unittest suites too).
- `make -C tests/native run` → storage proof compiled from the shipping `ps5-baseline/native/storage.cpp` against mock syscalls: **all 29 tests passed**.
- `make -C tests/native -f Makefile.coverflow run` → native coverflow/shell/PNG-decoder proof: **83 tests, 1445 checks, 0 failures**.
- `tests/native/test_wup_transport.cpp` (compiled standalone against `ps5-baseline/native/wup_transport.cpp`) → **all vectors match the Python reference**.
- `tests/native/test_png_writer.cpp` (against `ps5-baseline/src/devloop_capture.cpp`) → frame writer round-trips a known picture.
- `python3 tools/check_baseline.py /var/home/ps5/ps5-baseline` → `FAIL checkout: wrong checkout pin 07f44ac…` — correct behavior: the checker accepts only the pristine template pin `6772f104…`, and the PSDS-modified baseline is intentionally ahead of it.
- This slice (builder/compat/release tooling): `uv run pytest tests/webui/test_jobs_real.py tests/release/` → **47 passed, 21 subtests passed** (real job pipeline with a tiny fake builder script, compatibility reporting, release gates). `uv run python -m tools.release_check` → all gates PASS (`147 tracked files clean; private/ untracked`). Whole tree minus the two in-flight parallel slices: `uv run pytest tests/ --ignore=tests/play --ignore=tests/rooms` → **376 passed, 105 subtests passed**; the excluded `tests/play` (6 failures) and `tests/rooms` (2 failures) are unfinished work in untracked trees (`play/`, `rooms/`, `runtime/`, `graphics/`) added after this audit began and outside this slice.
- All other verdicts come from reading the code. Absence claims come from repo-wide searches (recompiler, shader, room/UDS, x264/h264/aac, extdata, Mii, Circle Pad Pro, manifest — all empty).

Cross-repo caveat: where a row cites `ps5-baseline/…`, the implementation lives in the sibling checkout `/var/home/ps5/ps5-baseline` (the PS5 title template this repo builds and tests against) and is proven here only by this repo's host tests. That code is not in this repository and not on the public PSDS repo.

## Public GitHub parity (https://github.com/StonedModder/PSDS)

The tree changed while this audit ran: work-in-progress was committed and pushed mid-audit (`688fe29 feat(webui,debugger): console proxy, pad pairing and storage docs`, then `86ffa35 feat(coverflow): true 3D cartridge solid with bevels, label recess and depth`). At the end of the audit `origin/main` == local `HEAD` = `86ffa35`, and the only difference between the public repo and the local working tree is this document (`docs/FEATURE-STATUS.md`, untracked by design). The full suite was re-run on the final tree: `uv run pytest tests/` → 325 passed, 70 subtests passed. Verdict: **GitHub matches the local tree as of `86ffa35`** — but the repo is being actively committed to, so re-check parity before publishing.

## Missing items, ordered by what blocks end-to-end use

End-to-end use is: pick a game → build a title → run it on PS5 → play on two screens with the GamePad → save. The blockers below are ordered by where that chain hits them.

### 1. The builder verifies images but builds nothing — no packaging stage exists

`webui/jobs.py:207` is now a real job pipeline: it runs `builder/cli.py` (preflight) on a supplied game folder, streams the builder's log lines to the job log API, cancels with a process-group kill (partial log preserved) and marks a job verified only when preflight returns `ok` with a verified image (`tests/webui/test_jobs_real.py`, 9 tests, including a real `builder.cli` run). But the builder has no recompile, packaging, export or transfer code, so nothing downstream can be produced.

Missing: D01, D04, D05, D06, D07, D09, M01, M02, M03, M04, M05, M06, M07, M09, M10, M11, B02, B06, B07, B08, B11, B12, B13, F01, F02, F04, F05, F06, F07, T04, T05.

### 2. No 3DS recompiler or guest runtime at all

Nothing can decode or execute a 3DS program: no ARM/Thumb decoder, no code generator, no guest memory model, no kernel/scheduler and no service layer exists in the tree.

Missing: C03, C04, C05, C06, C07, C08, C09, C10, C11, K01, K02, K03, K04, K05, R01, R02, R03, R04, R05, R06, R07, R08, R09.

### 3. No graphics or audio execution path

No PICA/texture/fixed-function/shader pipeline and no audio mixing/decoder/mic/camera path — even a running core could not present output.

Missing: G02, G03, G04, G05, G07, G08, G09, G10, A01, A02, A03, A04, A05, A06, A07.

### 4. No play loop, input routing or save handling

No screen layouts, play-time touch/button routing, menus, keyboard, save lifecycle, save editor or checkpoints.

Missing: P01, P02, P03, P04, P05, P07, P08, P09, P10, P11, P12, P13, S02, S03, S04, S05, S06, S07, S08, E01, E02, E03.

### 5. GamePad stream and PS5 runs unproven on hardware; sensors and encoder missing

Host-side transport decode exists but no physical WUP-010 or PS5 run is recorded (README: "GamePad / integration — Not tested on hardware"); mic/camera/NFC/IR/sensor-bar/rumble are hello-flags only; the x264 encoder lives outside the repo; the debug server has never attached a real development build.

Missing: W04, W05, W06, W07, W08, W09, W10, W11, W17, V03, V05, V07, V08, V09, V10, V11, X04, X05, X06, X07, Y03, Y04, Y05, Y07, DB09.

### 6. Rooms and multiplayer entirely absent

No room, UDS, Download Play or socket-client code anywhere in the tree.

Missing: N01, N02, N03, N04, N05, N06, N07, N08, N09, N10, N11, N12, N13.

### 7. Compatibility reporting exists; the library surface is not tested

Per-game results keyed by program/region/revision/setup (and update, add-on set, mod order, runtime, renderer, GamePad mode), separate hardware tables with never a combined score, play reports with preview/redaction/consent, moderation and the feature-combination matrix are implemented in `tools/compat_report.py` with `tests/release/test_compat_report.py` (16 tests).

Missing: U02 (library badges, search, filters, offline and stale-refresh behavior).

### 8. Release gates partly in place

A GPL-3.0-or-later `LICENSE`, `THIRD_PARTY_NOTICES.md` for every pinned upstream and a distribution audit (`tools/release_check.py`: license, no game data/keys, reproducible build instructions, third-party notices, archive scan) all exist and are tested (`tests/release/test_release_check.py`, 22 tests). Version separation, a public issue template and a publication checklist do not exist.

Missing: Z05, Z07, Z08.

### 9. Tooling and QA gaps

No shader tooling, performance profiling, failure/hang reporting, upstream-test mapping or benchmark disposition.

Missing: Q02, Q05, Q07, Q08, Q09.

### 10. Upstream GamePad firmware/system reviews not started (blocks compatibility claims, not first play)

The wup-homebrew review rows are all `open`; these items are records of upstream behavior that must stay on the pad.

Missing: H03, H04, H05, H06, H07, H08, H09, H10, L01, L02, L03, L04, L05, L06, L07, J02.

## Per-ID status

### Source index (wiki/06-Source-Index.md)

| ID | Status | Evidence | What closes it |
| --- | --- | --- | --- |
| ID01 | partial | wiki/index/3dii-u-files.csv — 1,367 rows, all review=open, 0 evidence | Review DESK rows; attach a tested desktop flow per window/action. |
| ID02 | partial | wiki/index/3dii-u-files.csv — 1,367 rows, all review=open, 0 evidence | Map each BUILD tool to a PS5 equivalent or a named exclusion. |
| ID03 | partial | wiki/index/3dii-u-files.csv — 1,367 rows, all review=open, 0 evidence | Test extras vs an unchanged original and a clean rebuild. |
| ID04 | partial | wiki/index/3dii-u-files.csv — 1,367 rows, all review=open, 0 evidence | Compare generated vs expected CPU traces, incl. alt profiles. |
| ID05 | partial | wiki/index/3dii-u-files.csv — 1,367 rows, all review=open, 0 evidence | Verify service requests; list unsupported command IDs. |
| ID06 | partial | wiki/index/3dii-u-files.csv — 1,367 rows, all review=open, 0 evidence | Check shader states/tools/display vs controlled scenes. |
| ID07 | partial | wiki/index/3dii-u-files.csv — 1,367 rows, all review=open, 0 evidence | Confirm physical output, sensor handoff and device cleanup. |
| ID08 | partial | wiki/index/3dii-u-files.csv — 1,367 rows, all review=open, 0 evidence | Map the play loop and menus; record substitutions. |
| ID09 | partial | wiki/index/3dii-u-files.csv — 1,367 rows, all review=open, 0 evidence | Test saves, backups and checkpoints separately. |
| ID10 | partial | wiki/index/3dii-u-files.csv — 1,367 rows, all review=open, 0 evidence | Check rooms and the Download Play boundary with a peer. |
| ID11 | partial | wiki/index/3dii-u-files.csv — 1,367 rows, all review=open, 0 evidence | Classify each test/experiment; keep its original purpose. |
| ID12 | partial | wiki/index/3dii-u-files.csv — 1,367 rows, all review=open, 0 evidence | Check docs, metadata, CI, licensing and distribution bounds. |
| ID13 | partial | wiki/index/3dii-u-files.csv — 1,367 rows, all review=open, 0 evidence | Check third-party headers, Lua and Apple paths and terms. |
| IW01 | partial | wiki/index/wup-homebrew-files.csv — 337 rows, all review=open, 0 evidence | Check wup-homebrew docs, CI, licensing and distribution bounds. |
| IW02 | partial | wiki/index/wup-homebrew-files.csv — 337 rows, all review=open, 0 evidence | Trace each HOST call to a physical effect and cleanup. |
| IW03 | partial | wiki/index/wup-homebrew-files.csv — 337 rows, all review=open, 0 evidence | Match CLIENT session states and wire data to the pad. |
| IW04 | partial | wiki/index/wup-homebrew-files.csv — 337 rows, all review=open, 0 evidence | Document pad menu prerequisites; no PS5 duplicate. |
| IW05 | partial | wiki/index/wup-homebrew-files.csv — 337 rows, all review=open, 0 evidence | Keep firmware setup/removal/recovery upstream. |
| IW06 | partial | wiki/index/wup-homebrew-files.csv — 337 rows, all review=open, 0 evidence | Check SDK, runtime, tools, examples and tests dependencies. |
| IW07 | partial | wiki/index/wup-homebrew-files.csv — 337 rows, all review=open, 0 evidence | List Stream hardware/kernel services; leave them on the pad. |
| IW08 | partial | wiki/index/wup-homebrew-files.csv — 337 rows, all review=open, 0 evidence | Record emulator coverage vs real-hardware requirements. |

### Desktop builder (wiki/20-Builder.md)

| ID | Status | Evidence | What closes it |
| --- | --- | --- | --- |
| B01 | partial | webui/__main__.py:15; tests/webui/test_coverflow.py:81 test_root_serves_coverflow_page | Setup flow, safe mode, Windows/Linux account test. |
| B02 | absent | no setup/settings/recovery code (repo-wide search) | Setup wizard, folder memory, settings reset, safe-mode draw. |
| B03 | partial | builder/preflight.py:179 _inspect (NCSD/NCCH/CIA/3DSX by content); webui/jobs.py:158 one-level glob | Drop/scan UI, two-level scan, .app, skip demos/unreadable. |
| B04 | partial | builder/smdh.py:133 read_smdh, :214 describe (title/publisher/icon only) | Read region and program ID; reject broken headers cleanly. |
| B05 | partial | builder/preflight.py:224 inspect_game; tests/builder/test_preflight.py:341 test_never_writes_or_leaks | Distinguish encrypted vs clear inputs; refusal copy. |
| B06 | absent | no system-archive/font/Mii code | Local discovery of archives/fonts/Mii/language data. |
| B07 | absent | no update/DLC matching code | Match updates/DLC by ID+version; browse/replace/remove. |
| B08 | absent | no per-game options store | Options/extras persistence; rescan/forget/recent/reset. |
| B09 | partial | webui/library.py:160 Library; tests/webui/test_coverflow.py:257 | Search, sort options, filters, favorites, art fallback. |
| B10 | partial | builder/smdh.py:91 Smdh.title fallback; tests/builder/test_smdh.py:51 | Separate game vs builder language settings; saved choices. |
| B11 | absent | no i18n code | 12-language coverage, translated help, keyboard review. |
| B12 | absent | no theme/audio settings code | Themes, volumes, effects, notifications, quiet default. |
| B13 | absent | no Help/About/licenses UI | Help/About/licenses/version/release notes on demand. |
| M01 | absent | no mod import code (repo-wide search) | Archive/xdelta import with path/size/cancel safety. |
| M02 | absent | no mod layout recognition | Luma3DS/Azahar/Citra layout handling + mismatch explain. |
| M03 | absent | no mod ordering | Order/conflict/enable/disable/remove with final-file rule. |
| M04 | absent | no RomFS/code.bin/IPS/BPS pipeline | Overlay application, reanalysis, untested marking. |
| M05 | absent | no GameBanana client | Optional search/download with size/checksum checks. |
| M06 | absent | no texture-pack code | tex1_* pack import, mip/hash handling, size budget. |
| M07 | absent | no modded identity storage | Separate names/IDs/covers/sound/saves per mod. |
| M08 | partial | builder/smdh.py:160 art (game icon -> cart art); webui/library.py:229 art + placeholder | Custom icon/background/frame/pad art with preview. |
| M09 | absent | no cover search/frame styles | Cover search/choice, frames, borders, blank fallback. |
| M10 | absent | no startup-sound code | Preview/replace/clear boot sound; silence when disabled. |
| M11 | absent | no in-game menu style config | Per-title menu style/shortcut/controls; VC-mode decision. |
| D01 | absent | no destination picker | Folder/removable destination checks (space, perms, names). |
| D02 | partial | webui/jobs.py:207 _run_builder (real builder.cli pipeline: streamed log lines, process-group cancel, verified only on preflight ok+verified); tests/webui/test_jobs_real.py (9 tests) | A verified output folder — the builder verifies images but packages nothing yet (D05, D06, D07). |
| D03 | partial | webui/jobs.py:158 start (caps/prune, supplied game folder); tests/webui/test_jobs.py:87 | Per-game option snapshots, destinations, close-while-active. |
| D04 | absent | jobs pruned to 8 (webui/limits.py:21 MAX_JOBS) | 40-entry history, last/last-success per destination. |
| D05 | absent | no incremental build code | Full + code-only/shader-only rebuilds vs base manifest. |
| D06 | absent | no base/shader contract checks | Contract rejection + rollback of art/save identity. |
| D07 | absent | no export/transfer code (webui/console.py:81 only launches/grabs) | Local export, PS5 discovery, transfer, per-file verify. |
| D08 | partial | tests/webui/test_jobs.py:74/:87 (cancel; cleanup gated on verified) | Transfer failure tests: bad link, low space, verify fail. |
| D09 | absent | no self-update code | Builder update flow separate from game updates. |
| D10 | implemented | webui/jobs.py:207 runs builder.cli as the one shared build path; tests/webui/test_jobs_real.py compares the UI job outcome with a direct builder.cli run on the same inputs (both reject a bad image with 'invalid image' and verify the same image) | — |

### Recompiler and runtime (wiki/21-Recompiler.md)

| ID | Status | Evidence | What closes it |
| --- | --- | --- | --- |
| C01 | partial | fixtures/two_screens/scene.cpp:16 draw, :25 touch, :42 audio meter; tests/host/test_fixture.py:45 test_steps | Real 3DS build of the test program, saved counter, guest trace. |
| C02 | partial | builder/preflight.py:140 _cxi, :128 _regions; tests/builder/test_preflight.py:145 | RomFS, overlays, system archives; missing/truncated cases. |
| C03 | absent | no recompiler code (repo-wide search) | Update/mod application and Download Play child selection. |
| C04 | absent | no recompiler code (repo-wide search) | ARM/Thumb/Thumb-2 decoder with flag/VFP/unaligned tests. |
| C05 | absent | no recompiler code (repo-wide search) | Control-flow discovery; record unresolved targets. |
| C06 | absent | no recompiler code (repo-wide search) | C codegen with dispatcher returns and register sync. |
| C07 | absent | no recompiler code (repo-wide search) | CRO module load/relocate/unload handling. |
| C08 | absent | no recompiler code (repo-wide search) | Headless discovery runs with repeatable input. |
| C09 | absent | no recompiler code (repo-wide search) | AOT completeness proof; clean stop on unresolved jump. |
| C10 | absent | no recompiler code (repo-wide search) | x86-64 compile/link of generated code; FP/alias checks. |
| C11 | absent | no recompiler code (repo-wide search) | Object size/link/startup measurements; safe chunk reuse. |
| K01 | absent | no guest memory model (repo-wide search) | 32-bit guest address space: bounds, guards, aliases. |
| K02 | absent | no guest scheduler | Thread create/priority/join/exit semantics. |
| K03 | absent | no SVC/IPC layer | SVC dispatch, sessions, IPC buffers, bad-pointer rejection. |
| K04 | absent | no sync primitive emulation | Mutex/semaphore/timer/arbiter behavior vs scripted traces. |
| K05 | absent | no focus/watchdog handling | Focus loss/recovery and watchdog timeouts under load. |
| R01 | absent | no service table | Service table by name/command with response states. |
| R02 | absent | no applet services | Startup/applet events, text entry, profile/Mii, QR. |
| R03 | absent | no config services | Language/region/time/font/game-data queries; New 3DS. |
| R04 | absent | no HID/GSP/DSP/camera/Y2R services | Interrupt/command-queue traces through guest buffers. |
| R05 | absent | no guest FS layer | FS archives, quotas, partial reads, writeback, first save. |
| R06 | absent | no auxiliary services | BOSS/AM/notifications/SSL/networking dispositions. |
| R07 | absent | no CPP/IR/NFC services | Separate services + in-guest tag insertion proof. |
| R08 | absent | no local-wireless/DLP stack | Controlled peer tests for rooms and Download Play. |
| R09 | absent | no extras review record | Disposition of Metal/HUD/touch/cloud extras; no implicit uploads. |

### Graphics, audio and camera (wiki/22-Graphics-Audio.md)

| ID | Status | Evidence | What closes it |
| --- | --- | --- | --- |
| G01 | partial | fixtures/two_screens/scene.cpp:16 draw (400x240 + 320x240); tests/host/test_fixture.py:127 test_pixels | 3DS display path: orientation, stride, clipping, transfers. |
| G02 | absent | no PICA command decoding | PICA command-list decode + deterministic draw trace. |
| G03 | absent | no texture pipeline | Texture format/swizzle/sampling/mip handling. |
| G04 | absent | no fixed-function state emulation | Lighting/combiner/depth/blend/scissor vs known pixels. |
| G05 | absent | no render-target management | Surface ownership, fills, copies, readback tracking. |
| G06 | partial | ps5-baseline src/devloop_capture.cpp write_png; tests/native/test_png_writer.cpp (round-trips) | Offscreen target + readback proof; record driver limits. |
| G07 | absent | no shader state gathering | Vertex/geometry/fragment state collection and dedupe. |
| G08 | absent | no shader generation/cache | Target shader generation with cache-key validation. |
| G09 | absent | no shader variant tests | Branch/pressure/loop tests vs reference output. |
| G10 | absent | no cache bounding/eviction | Worker/cache bounds, eviction, recovery after rejects. |
| G11 | partial | native/debug/protocol.cpp frame clock + CAPTURE; pad/transport_wup.py:96 frames_waiting | VBlank/pacing/resolution work; game-frame vs repeat counters. |
| A01 | absent | pad/session.py:74 session_audio is FakeTransport-only (pad/transport.py:21) | Real mixing/gain/resample path + audible PS5 test. |
| A02 | absent | no codec/decoder code (repo grep: aac/h264 none) | AAC/other decoder comparison with license/latency measures. |
| A03 | absent | no audio queues | TV/pad dual-queue timing; mute/route/underrun/drift tests. |
| A04 | absent | no movie/Y2R path | Video playback, Y2R, timing, frame skip, sync. |
| A05 | absent | want_mic flag only (pad/transport_wup.py:176) | Mic capture -> guest format, denial/release handling. |
| A06 | absent | want_camera flag only (pad/transport_wup.py:177) | Camera decode, crop/flip/format, lost-frame recovery. |
| A07 | absent | raw report only; accel/gyro not decoded (pad/transport_wup.py:70) | Axis order/sign/calibration/drift handling with timestamps. |

### Play and saves (wiki/23-Play.md)

| ID | Status | Evidence | What closes it |
| --- | --- | --- | --- |
| P01 | absent | no TV layout code | Seven TV layout modes with saved choices. |
| P02 | absent | no GamePad layout code | Five pad layout modes, swap, reconnect behavior. |
| P03 | absent | debugger/controls.py:47 pixel map is debug-only | Play-time touch routing to the lower image only. |
| P04 | absent | no play input mapping | Full button/stick/trigger map with remap + edge cases. |
| P05 | absent | no CPP/New-3DS handling | C Stick and ZL/ZR behind an enable switch. |
| P06 | partial | ps5-baseline src/main.cpp:181 poll_input (scePadRead d-pad/cross/options) | DualSense touch/gyro/pointer fallback; multi-controller rules. |
| P07 | absent | no controller lifecycle handling | No-controller start, user change, disconnect/reconnect. |
| P08 | absent | no pause menu | Pause shortcut, conflicts, disabled-menu path. |
| P09 | absent | shell settings rows are wrap/shadows/close only (ps5-baseline native/shell.hpp:91) | In-game menu styles with tap focus/activation and return. |
| P10 | absent | no runtime settings (speed/volume/language/resolution) | Settings surface + persistence; hidden diagnostics. |
| P11 | absent | no keyboard/overlay | System keyboard + overlay + game-suggested text. |
| P12 | absent | no profile/Mii/QR handling | Local profile/Mii/QR with consent and missing-data paths. |
| P13 | absent | no session lifecycle code | Resume/Restart/Quit with unsaved-progress warnings. |
| S01 | partial | ps5-baseline native/storage.cpp (layout, round trip, refusals); tests/native/test_storage_native.py (29 tests) | Split saves/shared/extdata/caches; full-close persistence proof. |
| S02 | absent | no save identity code | Create/update/reload lifecycle per game/user/region/mod. |
| S03 | absent | no quota/write-failure handling | Quota, growth, busy writes, power-loss recovery. |
| S04 | absent | no save import | Checkpoint/JKSM import with path/ID validation. |
| S05 | absent | no save editor | Hex pages, search, edits, backups, restore, limits. |
| S06 | absent | no export/undo | Replace/extract/export with byte-for-byte comparison. |
| S07 | absent | no extdata pairing | Extdata pairing, staged restore, rollback. |
| S08 | absent | no migration flow | Confirmed migration with verified backup. |
| E01 | absent | no save-state engine | Resumable build with pause boundaries across subsystems. |
| E02 | absent | no checkpoint store | In-memory/durable save-load with mismatch rejection. |
| E03 | absent | no interrupted-write handling | Interrupt/rollback tests; checkpoint never sole copy. |

### Local play and rooms (wiki/24-Rooms.md)

| ID | Status | Evidence | What closes it |
| --- | --- | --- | --- |
| N01 | absent | no networking/room code in tree (repo grep: room/UDS/socket-client) | Prove sockets/DNS stay silent until rooms are enabled. |
| N02 | absent | no networking/room code in tree (repo grep: room/UDS/socket-client) | Shared room profile in builder + in-title edit; local accounts. |
| N03 | absent | no networking/room code in tree (repo grep: room/UDS/socket-client) | Private LAN room, direct join, opt-in public directory. |
| N04 | absent | no networking/room code in tree (repo grep: room/UDS/socket-client) | Directory failure handling; secure credential transport. |
| N05 | absent | no networking/room code in tree (repo grep: room/UDS/socket-client) | Browse/refresh/search/sort rooms with filters and latency. |
| N06 | absent | no networking/room code in tree (repo grep: room/UDS/socket-client) | Latency probe without joining; list navigation input. |
| N07 | absent | no networking/room code in tree (repo grep: room/UDS/socket-client) | Join/leave/member view; back must not disconnect. |
| N08 | absent | no networking/room code in tree (repo grep: room/UDS/socket-client) | UDS delivery/loss/termination with two observed peers. |
| N09 | absent | no networking/room code in tree (repo grep: room/UDS/socket-client) | Download Play host/child flows independent of rooms. |
| N10 | absent | no networking/room code in tree (repo grep: room/UDS/socket-client) | Recent chat messages with expiry and layout handling. |
| N11 | absent | no networking/room code in tree (repo grep: room/UDS/socket-client) | Live chat while streaming; per-link disconnect. |
| N12 | absent | no networking/room code in tree (repo grep: room/UDS/socket-client) | Relay hosting and peer-version docs after a repeatable session. |
| N13 | absent | no networking/room code in tree (repo grep: room/UDS/socket-client) | One room port default shared by builder and runtime. |

### Build and test tools (wiki/25-Tooling.md)

| ID | Status | Evidence | What closes it |
| --- | --- | --- | --- |
| T01 | partial | one local build engine shared by UI and CLI: webui/jobs.py:207 invokes builder.cli; exit codes, streamed logs and cancellation proven in tests/webui/test_jobs_real.py | Version and credits validation; a build engine past preflight (F01, D05). |
| T02 | partial | tools/check_baseline.py:10 PIN, :75 digests; Makefile `uv sync --frozen` | Clean offline build evidence for this project itself. |
| T03 | partial | webui/limits.py:17/:21 MAX_TRANSFERS/MAX_JOBS; tests/webui/test_jobs.py | Work-folder, disk-limit, interrupted-object-write tests. |
| T04 | absent | no manifest code (repo grep: manifest) | Build manifest verified against packaged files/inputs. |
| T05 | absent | no platform-separated test reporting | Per-platform reports; Unicode path and cert-store checks. |
| T06 | partial | tools/release_check.py:123 check_no_game_data (git ls-files + tree scan, private/ must stay untracked) and :215 check_archive; disposable-marker negatives in tests/release/test_release_check.py (12 markers per category run) | An explicit packaging allowlist (the audit is a category denylist) and name markers for generated game code and original artwork. |
| T07 | partial | builder/smdh.py:214 describe; tests/webui/test_upload.py:65 commit gate | Startup art/audio, version, export-path checks before transfer. |
| Q01 | partial | debugger/station.py:127 run_scenario; tests/debug/test_stdio.py:80 | CPU traces, missing-target reports, module discovery. |
| Q02 | absent | no shader tooling | Extraction, disassembly, state catalogs, compile reports. |
| Q03 | partial | debugger/frames.py:20 describe, :54 diff; tests/debug/test_frames.py:7 | Deterministic GPU trace replay + reference corpus. |
| Q04 | partial | tests/native/test_storage.cpp (shipping logic); tests/native/test_wup_transport.cpp | Camera/mic fixtures; integration past FakeTransport. |
| Q05 | absent | no profiling code | Per-stage CPU/GPU/memory/frame/audio measurements. |
| Q06 | partial | debugger/__main__.py:171 evidence, :178 _artifacts; serve_debug.py:11 stdio-only | Opt-in session recording with redaction and export. |
| Q07 | absent | no failure/hang reporting in a runtime | Failure categories, hang reports, player-facing recovery. |
| Q08 | absent | no upstream test mapping | Map upstream tests to reproducible tests or exclusions. |
| Q09 | absent | no benchmark/release-script disposition | Benchmark, patch sets, release scripts disposition. |
| F01 | absent | builder/cli.py:22 argparse: only --root/--alias/--verify | Add --version and --credits. |
| F02 | absent | builder/cli.py:22 argparse | Add input flags: --game/--update/--dlc/--mod/--keys/--save... |
| F03 | implemented | builder/cli.py:22-27: none of the listed Wii U-only flags exist | Keep absent; pin the CLI surface in a test. |
| F04 | absent | builder/cli.py:22 argparse | Add output flags: --out/--keep/--name/--vanilla-save... |
| F05 | absent | builder/cli.py:22 argparse | Add art/sound flags: --art/--pad-art/--boot-sound... |
| F06 | absent | builder/cli.py:22 argparse | Add menu/language flags: --menu-style/--language... |
| F07 | absent | builder/cli.py:22 argparse | Add build-policy flags: --mixed/--cold/--jobs. |

### Stream (wiki/31-Stream.md)

| ID | Status | Evidence | What closes it |
| --- | --- | --- | --- |
| W01 | partial | pad/transport_wup.py:186 discover (first pad only), :202 open, :220 close; tests/pad/test_session.py | Pad selection; busy/incompatible/cancel on real wire. |
| W02 | partial | pad/transport_wup.py:247 send_video_packet (1400B + offsets); tests/pad/test_transport_wup.py:194 | RGBA/BGRA/stride handling; off-thread send proof. |
| W03 | partial | pad/include/psds_pad.h:148 psds_pad_audio; pad/session.py:74 (FakeTransport) | Real wire audio path + drift tests on hardware. |
| W04 | absent | want_mic flag only (pad/transport_wup.py:176) | Mic capture path with consent and shutdown tests. |
| W05 | absent | want_camera flag only (pad/transport_wup.py:177) | H.264 receive/decode with buffer bounds and recovery. |
| W06 | absent | want_nfc flag only (pad/transport_wup.py:178) | Tag insert/change/remove lifecycle + guest reaction. |
| W07 | absent | no IR send code (only named in pad/transport_wup.py:15 docstring) | IR send timing/carrier proof with a consenting receiver. |
| W08 | absent | no IR learn code | IR learn with timeout/cancel and video recovery. |
| W09 | absent | want_sensorbar flag only (pad/transport_wup.py:179) | Physical on/off verification and exit restore. |
| W10 | absent | no HOME light code | Brightness steps verified physically; cleanup. |
| W11 | absent | no rumble code | Rumble start/stop and crash/loss cleanup. |
| W12 | partial | pad/transport_wup.py:181 light, :96 Input.backlight; tests/pad/test_transport_wup.py | Physical level/persistence verification on the pad. |
| W13 | partial | pad/transport_wup.py:88 decode_input; tests/native/test_wup_transport.cpp (matches Python vectors) | Motion decode; exercise every field on a real pad. |
| W14 | partial | pad/transport_wup.py:238 offer_quit flag | Wire Quit to a safe runtime end; HOME/Resume tests. |
| W15 | partial | pad/transport_wup.py:83 Input.quit_asked; tests/pad/test_transport_wup.py:240 | Consume-once semantics; finish session without process exit. |
| W16 | partial | pad/transport_wup.py:220 close; pad/session.py:94; tests/pad/test_session.py:87 | Prove reconnect and the 4-byte close on hardware. |
| W17 | absent | no physical-pad run recorded (README: 'Not tested on hardware') | Measure close-on-timeout delay on a physical pad. |
| V01 | partial | tests/pad/test_transport_wup.py:175 short packets; tests/pad/test_pairing.py:84 version reject | Versioned announcements, device choice, busy pad on wire. |
| V02 | partial | pad/transport_wup.py:236 send_hello (32B, name at 8, flags); tests/pad/test_transport_wup.py:179 | Keepalive + display clock lock; ready vs announced. |
| V03 | absent | encoder outside the repo (pad/transport_wup.py:26 docstring) | Modified x264 build test on host then PS5. |
| V04 | partial | pad/transport_wup.py:146 decode_resend; tests/pad/test_transport_wup.py:148/:254 | Pacing, stalls, rate limits; repeat != speed accounting. |
| V05 | absent | no audio queue/gap handling | Sequence-gap handling under full sensor load. |
| V06 | partial | pad/transport_wup.py:88 full 128-byte parse (SYNC dropped by design); tests/pad/test_transport_wup.py:90 | Exercise every button/click on real hardware. |
| V07 | absent | no HOME menu flow | Neutral controls while open; suspension; cleanup. |
| V08 | absent | no reconnect/stale-packet handling (timeouts only) | Per-side loss tests and stale packet rejection. |
| V09 | absent | hello flags only; no revocation proof | Prove revocation stops data at the source. |
| V10 | absent | no upstream examples in tree | Port sketch/padtest/camera/mirror/play as baselines. |
| V11 | absent | no developer settings gating | Gate dev settings; verify encoder patch revision. |
| V12 | partial | pad/transport_wup.py:38 VIDEO_PAYLOAD=1400, :146 resend history | Encoder patch/CRF/bitrate/I420/45 ms cutoff tests. |

### GamePad software (wiki/32-GamePad-System.md)

| ID | Status | Evidence | What closes it |
| --- | --- | --- | --- |
| H01 | partial | wiki/30-GamePad.md:27-33 (WUP-010, menu rev 7677, Wi-Fi, Stream start) | Record region and unsupported-stock-device guidance. |
| H02 | partial | wiki/30-GamePad.md:34 (installer/removal reference); no firmware in tree | Transition/update/recovery notes; keep tooling links upstream. |
| H03 | absent | no boot-mode review record | Autoboot/return-to-stock review; pad-only boot settings. |
| H04 | absent | no menu UI review record | App selection/status bar/keyboard review; focus on Stream. |
| H05 | absent | no Wi-Fi review record | Network scan/join/forget review; offline comms proof. |
| H06 | absent | no settings review record | Appearance/brightness/reset review; keep all on the pad. |
| H07 | absent | no App Store review record | Catalog/install/update tracking; no store app on PS5 path. |
| H08 | absent | no file-sharing review record | App folders/Netloader review; streaming independence. |
| H09 | absent | no TV remote review record | TV codes/button review outside Stream. |
| H10 | absent | no link maintenance record | Keep catalog/help/compat links current. |
| L01 | absent | no display/power driver review | Display/init/backlight/shutdown review with pad recovery. |
| L02 | absent | no kernel/API review | CPU/memory/scheduler/lifecycle review; runtime stays host-side. |
| L03 | absent | no driver review vs Stream exposure | Driver-by-driver review against what Stream exposes. |
| L04 | absent | no SDK/UI stack review | C runtime/SDK/LVGL/widgets review; client only on gap. |
| L05 | absent | no network/limits review | Sockets/DNS/HTTPS/RAM review; no assumed reachability. |
| L06 | absent | no tool index | Index build/pack/send/log tools; keep test coverage. |
| L07 | absent | no release/catalog tracking | Menu release, catalog, installer previews, license notices. |
| J01 | implemented | pad/transport.py:21 FakePad; tests/pad/test_session.py:87, tests/pad/test_expiry.py:11 | Re-run stand-in tests on any protocol change. |
| J02 | absent | no emulator review record | Review emulator boot/input/screenshot/tracing support. |
| J03 | partial | .gitignore private/ *.3ds; nothing tracked (git ls-files) — but private/dumps/*.3ds sits in the tree | Move private dumps out of the tree; separate result tiers. |

### Hardware tests (wiki/40-Tests.md)

| ID | Status | Evidence | What closes it |
| --- | --- | --- | --- |
| X01 | partial | tools/check_baseline.py:12 check_source, :105 check_artifacts; tests/baseline/test_baseline.py (9 tests) | On-console launch/close/repeat evidence. |
| X02 | partial | ps5-baseline src/main.cpp:181 poll_input, :221 draw_scene, :251 capture_frame; tests/native/test_storage_native.py | Record tone, focus-loss and cold-relaunch runs on PS5. |
| X03 | partial | tests/host/test_fixture.py:45 test_steps (expected traces for the two-screen scene) | Real 3DS build + guest register/output traces. |
| X04 | absent | no recompiled guest run exists | Run the recompiled test on PS5 (both screens, tone, save). |
| X05 | absent | Stream sample never run on hardware (README: 'Not tested on hardware') | Run a Stream sample with a physical GamePad. |
| X06 | absent | no PS5-side sender test | Pad counter, tap-to-TV, stereo sound, safe exit on PS5. |
| X07 | absent | no combined run | No-PC combined session; saved value survives relaunch. |
| Y01 | partial | debugger/controls.py:47 pixel map + tests/debug/test_controls.py:5; tests/pad/test_transport_wup.py:119 | Automated screen-pairing and expected-vs-actual touch points. |
| Y02 | partial | tests/pad/test_pairing.py:28/:84; tests/pad/test_session.py:104 | Real Wi-Fi loss, reconnect and wrong-version scenarios. |
| Y03 | absent | no long-run instrumentation | 30-minute scene metrics (frames, queues, drift, drops). |
| Y04 | absent | no latency measurement | High-speed-camera input latency with percentiles. |
| Y05 | absent | no budget measurement | Measure against the proposed drift/latency budgets. |
| Y06 | partial | tests/native/test_storage.cpp (corrupt-proof, sandbox-intact cases) | End-to-end save/build recovery after injected failures. |
| Y07 | absent | no physical-user test record | Audible/sensor/menu pass by someone without a dev setup. |

### Debug server (wiki/46-Debugger.md)

| ID | Status | Evidence | What closes it |
| --- | --- | --- | --- |
| DB01 | implemented | tests/debug/test_stdio.py:48 test_launch_without_target | — |
| DB02 | implemented | debugger/frames.py:20 describe (sizes, sha256, black_pct); tests/debug/test_frames.py:13; tests/debug/test_fixture_live.py:21 | — |
| DB03 | implemented | tests/debug/test_link.py:57 test_refuse_bad_handshake (identity/target mismatch) | — |
| DB04 | implemented | tests/debug/test_link.py:75 test_lost_session; tests/debug/test_stdio.py:110 | — |
| DB05 | implemented | tests/debug/test_stdio.py:64 test_attach_read_only | — |
| DB06 | implemented | tests/debug/test_stdio.py:80 test_script_and_rollback | — |
| DB07 | implemented | debugger/controls.py:47 pixel map; tests/debug/test_controls.py:5 test_vectors | — |
| DB08 | implemented | debugger/station.py:168 600-frame scenario budget; tests/debug/test_stdio.py:91 | — |
| DB09 | absent | --forward/--build accepted (debugger/__main__.py:38) but never exercised against a real build | Attach a real development build via loopback forward. |
| DB10 | partial | stdio-only (serve_debug.py:11) but console_* spawn ps5loop.py and write PNGs (debugger/__main__.py:178; webui/console.py:95) | Reconcile the 'no process/file operation' claim with the console tools. |
| DB11 | partial | debugger/__main__.py:245-287 resources+prompts registered; tests/debug/test_stdio.py:59 only lists them | Run every prompt against a stalled fixture in a test. |
| DB12 | implemented | /var/home/ps5/.hermes/config.yaml:668 registers serve_debug.py; tests/debug/test_stdio.py tool calls via SDK client | — |

### Compatibility (wiki/41-Compatibility.md)

| ID | Status | Evidence | What closes it |
| --- | --- | --- | --- |
| U01 | implemented | tools/compat_report.py:122 validate_records — one result per program/region/revision/update/add-on set/mod order/runtime/renderer/GamePad mode/setup; tests/release/test_compat_report.py SeparationTests | — |
| U02 | partial | webui/library.py:160 (title sort, malformed-catalog fallback); tests/webui/test_coverflow.py:257/:308 | Badges, search, filters; PS5-only results. |
| U03 | implemented | tools/compat_report.py:235 build_play_report (tested scene + problem), :251 preview_play_report (every field), :203 redact_play_report (paths, digests, dump names, key material, private fields), :267 send_play_report (consent required); tests/release/test_compat_report.py PlayReportTests | — |
| U04 | implemented | tools/compat_report.py:290 moderate_report (conflicting/outdated/reject), :278 link_regression (exact build + reproducible steps), publish gated on has_private_data (never private game files or logs); tests/release/test_compat_report.py ModerationTests | — |
| U05 | implemented | tools/compat_report.py:143 render_report feature table (ordinary play, touch, motion, mic, camera, NFC, multiplayer recorded separately) plus the 'Still untested' section; tests/release/test_compat_report.py FeatureMatrixTests | — |

### Open-source release (wiki/42-Release.md)

| ID | Status | Evidence | What closes it |
| --- | --- | --- | --- |
| Z01 | implemented | THIRD_PARTY_NOTICES.md records authors, repository, pinned revision, changes, license, build recipe, binary source and redistribution decision for all 10 pins; tools/release_check.py:39 PINS + :195 check_third_party re-verify against wiki/06-Source-Index.md and tools/check_baseline.py pins; tests/release/test_release_check.py | — |
| Z02 | implemented | LICENSE (verbatim GPL-3.0 at the root, designated GPL-3.0-or-later in README.md) and THIRD_PARTY_NOTICES.md; tools/release_check.py:105 check_license + :195 check_third_party; tests/release/test_release_check.py. Nothing third-party is shipped, so no shipped-dependency build scripts are owed. | — |
| Z03 | partial | tools/release_check.py:123 check_no_game_data rejects games, saves, keys and firmware across git ls-files and the tree, and fails on any tracked private/ file (tests/release/test_release_check.py, 12 disposable markers) | An explicit file allowlist (the gate is a category denylist) and moving the dump out of the tree — it stays local and untracked in private/dumps/. |
| Z04 | partial | tests/host/test_fixture.py:19 clean temp build; tools/check_baseline.py:105 check_artifacts; tools/release_check.py:215 check_archive (archive scan + SHA256SUMS verify; tests/release/test_release_check.py) | A fresh-checkout release build from the documented public inputs. |
| Z05 | absent | no version separation/update flow | Separate versions; install/repair/upgrade/removal/export tests. |
| Z06 | partial | README.md (setup, honest status); CONTRIBUTING.md separate | Controls, known-limits, recovery help; original art. |
| Z07 | absent | no .github/ issue template in tree | Public issue template with privacy warnings. |
| Z08 | partial | tools/release_check.py:215 check_archive verifies archive contents and download checksums | A publication checklist and separate approval step; keep unpublished tests off the compatibility page. |

## Counts

- **implemented: 18** · **partial: 76** · **absent: 152** · total IDs: 246

Implemented IDs: DB01, DB02, DB03, DB04, DB05, DB06, DB07, DB08, DB12, D10, F03, J01, U01, U03, U04, U05, Z01, Z02.

Per `wiki/01-Open-Items.md`: these are functional tasks, device dependencies, release checks and source reviews with different meanings — the combined count is not a compatibility rating.
