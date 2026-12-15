# Host fixture: two screens

Reusable app-side implementation of debug protocol v1 (`wiki/45-Debug-Protocol.md`),
exercised by an original two-screen scene. Host native only; no guest, console or
PS5 code, no file access, no network.

    make -C native/debug OUT="$TMPDIR/lane"   # -> $TMPDIR/lane/two-screens
    make -C native/debug                      # default OUT=../../build/host
    echo HELLO | build/host/two-screens

Layout:

- `protocol.hpp`, `protocol.cpp` — transport-agnostic session: line/reply framing,
  validation, frame clock, actions, event history, `CAPTURE` payload assembly. It
  touches no stdio and no scene state directly; the host delivers one request line
  at a time and writes the returned reply (already LF-terminated, binary body last).
- `main.cpp` — disposable host shell: `poll`/`read` on stdin, 60 Hz scene advance
  while running, exit 0 at end of input.
- `fixtures/two_screens/scene.{hpp,cpp}` — the fixture app: two independent RGB8
  surfaces (400x240 then 320x240), audio block meter, draw timer.

Input is applied for the ticks of one request only, then released, so a reply never
reports held state and the scene renders as ordinary play on the next tick.
