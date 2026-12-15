# PSDS — PlayStation Dual Screen

Build a native PS5 title from a 3DS game you own. Play on the TV with a DualSense, or use a real Wii U GamePad for the lower screen and touch. The PC builds the game; it is not required in the play path.

**Status:** Foundation. Host-side tools and tests work. No console build yet. No games, keys or firmware are included.

| Part | State |
| --- | --- |
| Debug server | 27 tests pass. Stdio MCP only; no console build attached. |
| Native fixture | Two-screen host app; 9 tests. Protocol v1. |
| Image preflight | 34 tests. Private images only; no paths or digests printed. Accepts real dump names. |
| Web UI backend | 15 tests. Loopback, token auth, upload tickets, job logs, cleanup gated on a verified build. |
| Pad library | 19 tests. C ABI plus Python reference; explicit pairing code, per-app tokens. |
| PS5 baseline | Pinned template builds and packages with the hash-verified v0.42 SDK; `make test` passes. clang 20 works here; clang 18 fails on libstdc++ 16. Host-only so far. |
| GamePad / integration | Not tested on hardware. |

## Quickstart

```sh
make setup          # uv sync --frozen
make test           # all host suites (77)
make test-debug     # debugger suite only
make lint
make debug          # stdio MCP server (fixture or forwarded build)
```

Host fixture binary:

```sh
make -C native/debug
echo HELLO | build/host/two-screens
```

Private image check (your dump folder, never committed):

```sh
uv run python -m builder.cli --root ~/dumps --alias my-game
```

## Layout

| Path | Purpose |
| --- | --- |
| `builder/` | Desktop build engine; image preflight and CLI today. |
| `debugger/` | Stdio MCP debug server for one development build. |
| `native/debug/` | Host two-screen fixture implementing protocol v1. |
| `fixtures/` | Original scene sources for host tests. |
| `tests/` | Host suites: debug, fixture, builder, baseline. |
| `tools/` | Offline baseline pin check for the native template. |
| `pad/` | Planned GamePad / Stream library boundary. |
| `webui/` | Planned desktop builder UI. |
| `wiki/` | Project vault (open in Obsidian). |
| `docs/` | Architecture and repo map. |

Full map: [docs/REPO-LAYOUT.md](docs/REPO-LAYOUT.md). Boundaries: [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md).

## Docs

| Link | What |
| --- | --- |
| [wiki/00-Home.md](wiki/00-Home.md) | Project home and map |
| [PLAN.md](PLAN.md) | Implementation steps |
| [PROGRESS.md](PROGRESS.md) | Current milestone |
| [CONTRIBUTING.md](CONTRIBUTING.md) | Branch, test and evidence rules |
| [wiki/01-Open-Items.md](wiki/01-Open-Items.md) | Acceptance checklist |
| [wiki/46-Debugger.md](wiki/46-Debugger.md) | Debug server |
| [wiki/43-Maintenance.md](wiki/43-Maintenance.md) | Wiki update rules |

## License

GPL-3.0-or-later (see [LICENSE](LICENSE)). Pinned third-party components and their terms: [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md). No software has been released yet; `uv run python -m tools.release_check` gates any distribution. See [wiki/42-Release.md](wiki/42-Release.md).
