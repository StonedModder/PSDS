# Current work

**Phase:** Foundation. Host-side parts are working; no console build yet. [Project checklist](wiki/01-Open-Items.md)

| Area | Evidence | Next check |
| --- | --- | --- |
| Source inventory | [Pinned files and symbols](wiki/06-Source-Index.md) | Review behavior and exclusions by module. |
| Debug server | 27 tests pass; registered with Hermes and probes 13 tools. | DB09: attach a real development build. |
| Native fixture | Two-screen program builds and serves protocol v1; 9 tests. | Audio and timing stress. |
| Image preflight | 33 tests; private images only. | Run against your own dump. |
| PS5 baseline | 8 host tests; pinned template doctor/runtime path still blocked on SDK and clang-18. | X01: launch and close the unmodified template. |
| PS5 | [Native examples](wiki/12-PS5-References.md) | X01: launch and close the unmodified template. |
| Recompiler | [Design](wiki/21-Recompiler.md) | C01: create an original two-screen test program. |
| GamePad | [Stream interface](wiki/31-Stream.md) | X05: verify a physical GamePad with the upstream host. |
| Integration | No hardware results | X07: run both screens, sound, touch and saves with no PC. |

**Known issue to test:** the host sends a one-byte close that the pad receiver discards before handling, so a session may end by timeout. See [Stream checklist](wiki/31-Stream.md).

Record results against the exact build. Update this summary and the affected wiki pages together.
