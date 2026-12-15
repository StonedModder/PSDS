# Repository layout

Directory purposes for PSDS. Planned slots are marked; do not invent parallel trees for the same job.

## Top level

| Path | Purpose |
| --- | --- |
| `README.md` | Front page, status, quickstart |
| `CONTRIBUTING.md` | Branch, test, evidence and private-file rules |
| `PLAN.md` | Implementation plan and task sequence |
| `PROGRESS.md` | Current milestone table |
| `Makefile` | `setup`, `test`, `test-debug`, `lint`, `debug` |
| `pyproject.toml` | Python project metadata and pytest/ruff config |
| `uv.lock` | Locked Python deps |
| `serve_debug.py` | Absolute-path launcher for Hermes MCP registration |
| `docs/` | Architecture and layout reference |
| `wiki/` | Design vault (Obsidian + GitHub) |

## Code and tests

| Path | Purpose |
| --- | --- |
| `builder/` | Build engine; image preflight and CLI |
| `builder/preflight.py` | Read-only structural check for one local image |
| `builder/cli.py` | JSON result CLI; no path or digest output |
| `debugger/` | Stdio MCP debug server (13 tools) |
| `debugger/station.py` | Session attach, fixture spawn, forward dial |
| `debugger/schemas.py` | Tool and reply shapes |
| `native/` | Native title tree (host fixture today) |
| `native/debug/` | Host two-screen fixture and protocol v1 session |
| `native/debug/protocol.*` | Transport-agnostic debug session |
| `native/debug/main.cpp` | Stdin host shell for the fixture |
| `fixtures/` | Original fixture scene sources |
| `fixtures/two_screens/` | Two independent RGB8 surfaces + audio meter |
| `tests/` | Host test suites |
| `tests/debug/` | Debugger and protocol tests (27) |
| `tests/host/` | Live fixture behavior (9) |
| `tests/builder/` | Preflight and CLI tests (33) |
| `tests/baseline/` | Pinned native-template check (8) |
| `tools/` | Offline helpers |
| `tools/check_baseline.py` | Stock template pin, tree and tool probe |
| `pad/` | Planned GamePad / Stream library |
| `webui/` | Planned desktop builder UI |

## Generated / local (not source of truth)

| Path | Purpose |
| --- | --- |
| `build/` | Local build outputs (ignored) |
| `.venv/` | Project virtualenv (ignored) |
| `local/`, `private/` | Operator-only material (ignored) |
| `dumps/`, `keys/`, `saves/`, `captures/` | Private inputs and evidence (ignored) |

## Wiki

| Path | Purpose |
| --- | --- |
| `wiki/00-Home.md` | Vault home |
| `wiki/01-Open-Items.md` | Checklist index |
| `wiki/03-Evidence.md` | Evidence tiers |
| `wiki/13-Design.md` | How the parts fit |
| `wiki/20-Builder.md` | Builder tasks |
| `wiki/30-GamePad.md` | GamePad route |
| `wiki/45-Debug-Protocol.md` | Protocol v1 |
| `wiki/46-Debugger.md` | Debug server |
| `wiki/43-Maintenance.md` | How to update the wiki |
| `wiki/index/` | Pinned upstream file/symbol CSVs |

See [ARCHITECTURE.md](ARCHITECTURE.md) for ownership across `native/`, `debugger/`, `builder/`, `webui/` and `pad/`.
