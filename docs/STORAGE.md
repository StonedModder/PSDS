# Storage (`/data/PSDS`)

PSDS persists library, art, saves and screenshots under `/data/PSDS` on the
console — outside the title sandbox. The implementation lives with the title
source at `/var/home/ps5/ps5-baseline/native/storage.{hpp,cpp}`; the full
mechanism study (PShare's sandbox escape with file/line citations, 13.60
behavior and the hard-rule refusals) is
[ps5-baseline/docs/STORAGE.md](../../ps5-baseline/docs/STORAGE.md). This page
is the product-side contract.

## Entry points (shell builder)

```cpp
#include "../native/storage.hpp"                   // beside the other includes
const auto storage = ps5::storage::prepare();      // in main(), before the frame loop
```

That is the whole wiring — these two lines, and `main.cpp` stays untouched
until the shell builder applies them (this storage work deliberately does not
edit `main.cpp` or `demo_renderer.*`). Then:

| Call | Meaning |
| --- | --- |
| `ps5::storage::prepare()` | Requests the sandbox escape, then creates the layout. Returns `PrepareResult{escape, layout}`; `ok()` means everything below is usable. |
| `ps5::storage::base_dir()` | `"/data/PSDS"` — the root everything lives under. |

## Layout and operations

```text
/data/PSDS/library/   art/   saves/   screenshots/
```

`ensure_layout` creates the root and the four folders (idempotent). Files are
written through `write_file`, `read_file`, `delete_file`, `make_dir` with paths
**relative to `/data/PSDS`**. The path policy refuses anything with a `..`
segment, an absolute path, an embedded NUL or an overlong name — before any
syscall runs. Writes land via a temp file and rename, so a failed or partial
write never corrupts an existing file.

Errors are values, never crashes: `Status::{ok, invalid_path, not_found,
already_exists, io_error, escape_unavailable}` with the captured `errno`. With
the sandbox intact every operation reports `escape_unavailable` (or
`not_found`/`io_error`) and the title keeps running.

## Escape

`prepare()` → `request_escape()` reproduces PShare's elevation client
(StonedModder/PShare, `src/elevation/elevation.cpp`) on fw 13.60: a `/data`
probe (create/write/read-back + directory listing, so a write-only fake mount
is not mistaken for elevation), the cooperative `seteuid(geteuid())` prep, the
`/download0/elevate_proc` drop-file request for a resident daemon, and a
fallback that streams a per-title helper ELF to the jailbreak's loader on
127.0.0.1:9021 (frozen 24-byte "ELV1" exchange). The privileged half stays in
the helper/daemon; PSDS copies none of Lapy's kernel work — in particular not
the raw `kernel_copyin` root-pointer writes that crashed this console twice.

When no elevated context exists (payload or helper), `escape.status` is
`unavailable`/`timeout`/`prepare_failed` and the app degrades to read-only
behavior inside its own sandbox. Nothing here touches kernel or `.sprx`
memory, and no `SceSystemService`/`SceNet` import is linked for this module —
the 9021 transport is injected at runtime.

## Tests

`tests/native/` compiles the shipping `storage.cpp` against mock syscalls and
proves the contract: layout creation, write/read/delete round trip, path
refusals with zero syscalls, partial-write safety, the probe classifications,
the resident and 9021 helper flows, the golden wire ABI, and clean degradation
with the sandbox intact (29 tests).

```bash
pytest tests/native/            # or: make -C tests/native run
```
