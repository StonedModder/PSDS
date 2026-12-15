# runtime/ — PSDS guest OS service layer

The kernel and OS surface a recompiled 3DS game calls at startup and during
play: a SVC handler table, the APT/GSP/HID/FS/GTS-PTM/SOC service dispatch
tables, memory-mapped I/O handlers for the register regions a game touches,
and a syscall trace log in the same format as the CPU trace so the debug
server can diff them. Everything is host-testable: in-memory mounts, a fake
guest address space and fake threads. Tests live in `tests/runtime/`
(`make -C tests/runtime -f Makefile.runtime run`).

## Files

| File | Contents |
| --- | --- |
| `result.hpp` | Result encoding (3dbrew layout) and every PSDS error code |
| `trace.hpp/.cpp` | TraceLog and the one line grammar shared with the CPU trace |
| `ipc.hpp/.cpp` | IPC command headers, translate descriptors, bad-pointer rejection |
| `fs.hpp/.cpp` | VFS, `VfsMount` interface, `InMemoryMount`, path policy, directory handles, the published archive-id table |
| `mmio.hpp/.cpp` | `IoMap` plus LCD, GPU framebuffer, HID shared page (pad/touch/accel/gyro), timer devices |
| `services.hpp/.cpp` | Service dispatch, thread-safe request queue, per-service tables, the `srv:` port model |
| `kernel.hpp/.cpp` | SVC table, handle table, fake threads, virtual clock, `GuestOs` assembly, guest memory map (ControlMemory/QueryMemory), address arbiters |

## Trace format (shared with the CPU trace)

One line per event, LF terminated, identical envelope for `cpu`, `svc`,
`ipc` and `io` kinds so the debug server can diff a CPU trace against a
syscall trace field by field:

```
<seq> <cycle> <tid> <kind> <event> <key=value>... -> <result>
000001 000000000000 t000 svc CreateThread arg0=0x00000030 -> 0x00000000
```

* `seq` 6-digit decimal, strictly increasing per log
* `cycle` 12-digit decimal virtual CPU cycle
* `tid` `t` + 3-digit thread id
* `kind` `cpu` | `svc` | `ipc` | `io`
* `event` `[A-Za-z][A-Za-z0-9_.:]{0,47}` (`:` carries service names)
* `key` `[A-Za-z][A-Za-z0-9_]{0,31}`
* `value` `0x%08X` | decimal | `[A-Za-z0-9_:.+/-]+`
* `result` `0x%08X` after ` -> `

Field order inside one event is fixed by the emitter and never sorted.
The recompiler's CPU tracer must emit `cpu` lines through the same
`format_trace_line()` so both logs stay diffable.

## Services covered

Command ids follow the published 3dbrew service pages (see each table in
`services.cpp`); ids marked PROVISIONAL there and below are PSDS wire
contract until verified. Every table entry carries one of four R01 response
states: `implemented`, `partial`, `generic` (accepted, fixed zero effect —
matches retail stubs where noted), `unavailable` (returns `err::unimplemented`).

| Service (connect names) | Covered |
| --- | --- |
| srv: (`srv:`) | The retail service manager port: RegisterClient, GetServiceHandle (resolves services by name), RegisterPort / UnregisterPort / GetPort (named handle transfer), IsServiceRegistered. RegisterService / UnregisterService unavailable (caller-serving model absent); EnableNotification / Subscribe / Unsubscribe / ReceiveNotification / PublishTo* generic. ConnectToPort resolves kernel ports only ("srv:"); service names no longer resolve there. |
| APT (`APT:U`, `APT:A`) | GetLockHandle, Initialize, Enable, Finalize, GetLastSignaledAppletId, CountRegisteredApplet, IsRegistered, GetAttribute, InquireNotification, SendParameter, ReceiveParameter, ReplySleepNotificationComplete, SleepSystem, Set/GetApplicationCpuTimeLimit (validated 5-89%), NotifyToWait (retail stub = generic). Sleep/wake (`sleep_console` / `wake_console`) delivers COMMAND_DSP_SLEEP/DSP_WAKEUP parameters and notifications. |
| GSP (`gsp::Gpu`) | WriteHWRegs, WriteHWRegsWithMask, ReadHWRegs (through the MMIO map), SetBufferSwap (drives the GPU framebuffer registers), SetLcdForceBlack, TryAcquireRight / AcquireRight / ReleaseRight (published 0x0015/0x0016/0x0017 trio), SetCommandList + RequestDma (retail-stubbed = generic), cache flush/invalidate, SetAxiConfigQoSMode, ImportDisplayCaptureInfo, SetLedForceOff. |
| HID (`hid:USER`) | GetIPCHandles (shared page + 4 events), Enable/DisableAccelerometer, Enable/DisableGyroscopeLow, GetSoundVolume. Input reports flow through `HidSharedPage::push_report` (pad ring with pressed/released deltas, circle pad, touch ring) and `push_motion` / `set_motion_source` (accel section 0x108 and gyro section 0x158 in the 3dbrew layout). |
| FS (`fs:USER`) + file/directory sessions | Initialize, OpenArchive (binary lowpath parsed per the archive-id table), CloseArchive (published 0x080E header), OpenFile, OpenFileDirectly, CreateFile, CreateDirectory, DeleteFile, DeleteDirectory, DeleteDirectoryRecursively, RenameFile, RenameDirectory, OpenDirectory, ControlArchive (generic); per-file surface: Read, Write, GetSize, SetSize, Close, Flush; per-directory surface: Read (retail 0x228-byte DirectoryEntry blobs), Close. Extdata / shared extdata / system-save archives resolve by the binary lowpath (3dbrew 4.2.1). Path policy: relative, no `..`, no embedded NUL, 255 bytes max — refused before the mount is touched. |
| GTS/PTM (`ptm:u`, `ptm:gets`, `ptm:sets`, `gts`) | ptm:u: RegisterAlarmClient (partial — never fires), SetRtcAlarm/GetRtcAlarm (partial — stored, never armed), CancelRtcAlarm, GetShellState, GetBatteryLevel; ptm:gets: common commands + 0x0401 GetSystemTime; ptm:sets: 0x0001 SetSystemTime. All published ids (3dbrew "PTM Services"); the earlier PROVISIONAL 0x0002/0x0003 time ids were the SetRtcAlarm/GetRtcAlarm slots and are resolved. |
| SOC (`soc:U`, `soc:P`) | InitializeSockets, socket/listen/accept/bind/connect/sendto/recvfrom/close/shutdown/gethostid/ShutdownSockets over an in-memory loopback; getsockopt/setsockopt/fcntl/sockatmark/getsockname/getpeername generic; DNS/poll/ICMP unavailable. |
| default handler | Unknown service name → `err::service_not_found`; unknown command id → `err::invalid_command`; stubbed command → `err::unimplemented`; malformed header/descriptor → `err::invalid_header` / `err::invalid_descriptor`. Nothing crashes. |

## MMIO map

| Region | Base | Covered |
| --- | --- | --- |
| LCD registers | `0x1ED02000` (phys `0x10202000`) | parallax/status/clock/reset, per-screen config: flags, fill color (bit24), backlight level, backlight interval (bit16 = LCD on) |
| GPU framebuffer regs | `0x1EF00000` (phys `0x1EB00000`) | per screen `+0x70` format, `+0x78` display select, `+0x90` stride, `+0x80/0x84` fb addresses (PROVISIONAL) |
| HID shared page | `0x1E000000`, 0x2B0 bytes | pad section (3dbrew layout: ticks, index, current, 8 ring entries), touch section (validity byte at entry +4: 0x0 = no data, 0x1 = contact — 3dbrew layout, retail behavior verified), accel section 0x108 (current s16 x/y/z entry + 8-entry ring), gyro section 0x158 (current roll/pitch/yaw entry + 32-entry ring; ring entries store roll, yaw, pitch per 3dbrew), debug pad section. Guest writes are dropped by design. |
| Timer block | `0x10003000` | 4 timers: counter/reload/control, prescaler, overflow counter (GBATEK-style; offsets beyond the control word are PROVISIONAL) |

Unmapped addresses never crash: reads return 0 and report `false`, writes are
dropped and report `false`, and every access can emit an `io` trace line.

## SVC table

Numbers and register order follow 3dbrew "SVC" / "Kernel ABI":
CreateThread 0x08 (priority range 0x18-0x3F enforced), ExitThread 0x09,
SleepThread 0x0A (virtual clock), Get/SetThreadPriority 0x0B/0x0C,
Create/ReleaseMutex 0x13/0x14 (owner-checked), Create/ReleaseSemaphore
0x15/0x16, Create/Signal/ClearEvent 0x17-0x19 (ONESHOT/STICKY/PULSE reset
types), Create/SetTimer 0x1A/0x1B, CloseHandle 0x23, WaitSynchronization1
0x24, WaitSynchronizationN 0x25 (waitAll waits until every object is
signalled at once, then consumes all of them; the index output is -1 for an
all-wait — PSDS-defined, retail value unverified), DuplicateHandle 0x27,
GetSystemTick 0x28 (268111856 Hz), ConnectToPort 0x2D (kernel ports only —
`srv:`), SendSyncRequest 0x32, ExitProcess 0x03, ControlMemory 0x01,
QueryMemory 0x02 (the K01 memory slice, below), CreateAddressArbiter 0x21 /
ArbitrateAddress 0x22 (all five ArbitrationType values; the arbiter-side
wait is the "WaitSynchronizationArbiter" of the gap list — there is no
separate retail SVC by that name, verified against the 3dbrew SVC table),
OutputDebugString 0x3D (string captured per call and traced through the
shared line grammar), Break 0x3C (records the BreakReason and stops every
thread). SignalAndWait 0x26 is "Stubbed" on retail (3dbrew); its stub
return is unverified, so PSDS keeps answering `err::unimplemented`.
Unknown numbers return `err::invalid_svc`.

### Memory model (ControlMemory / QueryMemory)

`GuestMemoryMap` carries the retail user-land region layout (3dbrew
"Memory_layout", ARM11 table, Old3DS memory mode 0): code at `0x00100000`
(CODE, R|X), the heap window `0x08000000`+64MB, the main stack at
`0x0FFFC000` (LOCKED, R|W), the shared-memory window at `0x10000000`, the
three linear FCRAM windows at `0x14000000`/`0x18000000`/`0x1AC00000`, IO
registers at `0x1EC00000`, VRAM at `0x1F000000` and DSP at `0x1FF00000`.
QueryMemory merges adjacent equal regions like the retail VMA view and
reports MemoryState/MemoryPermission values from the libctru enum (which
matches the retail kernel). VRAM/DSP/config-page states are PSDS-defined.

ControlMemory operations follow libctru's semantics: MEMOP_FREE 1,
MEMOP_RESERVE 2, MEMOP_ALLOC 3 (heap blocks land at the top of the heap
window, retail placement), MEMOP_MAP 4 (mirrors a mapped RW source; the
source becomes ALIASED and the mirror ALIAS, per the retail state layout),
MEMOP_UNMAP 5, MEMOP_PROT 6; region bits MEMOP_REGION_APP/SYSTEM/BASE
select the FCRAM window for linear allocations (MEMOP_LINEAR_FLAG allocates
CONTINUOUS memory there). EXECUTE permission is refused (libctru). Faults:
`err::misaligned_address` / `err::misaligned_size` for alignment,
`err::invalid_memory_op` for unknown operations and permission sets,
`err::invalid_memory_state` for state conflicts, `err::invalid_address` for
out-of-window frees and overlapping mirrors, `err::out_of_memory` when a
window is exhausted. Arbiter faults: `err::invalid_arbiter_type` for types
outside 0-4, `err::misaligned_address` / `err::invalid_address` for bad
words, `err::timeout` when a timeout form expires.

Threads are fake guest threads: logical objects with priorities and handles,
driven by `Kernel::spawn` (host thread) or directly by a test through
`Kernel::set_current_thread`. Waits block against the virtual clock
(`Kernel::advance_ticks`) — no wall-clock waiting is required, and every
host wait carries a 5 s safety guard so a miswired test fails loudly.
Requests travel a thread-safe queue (`RequestQueue`): producers submit,
consumers pump; `SendSyncRequest` submits and waits for its reply.

## Result codes

Zero is success. All other codes use the 3DS Result layout (bit 31 error,
level/module/description per 3dbrew "Error codes") but are **PSDS-internal
values** — deterministic and documented in `result.hpp`, not verified
bit-identical with retail. Modules: 0x1 kernel, 0x2 service manager, 0x3 FS,
0x4 IPC.

## Known gaps for a real title

* **srv:** RegisterService / UnregisterService (caller-served services need
  the KServerPort/ReplyAndReceive model) and the notification bus
  (EnableNotification / Subscribe / ReceiveNotification / PublishTo*) are
  not modelled; the commands return defined answers. GetServiceHandle
  blocks on retail until an accessible-but-unregistered service appears —
  PSDS answers `err::service_not_found` immediately. Registration state is
  tracked per srv: service, not per session.
* **APT:** the app-jump family (PrepareToDoApplicationJump, DoApplicationJump,
  PrepareToStartApplication/StartApplication, PrepareToDoSystemApplet...),
  GetSharedFont (needs the shared font asset), AppletUtility, GetProgramInfo,
  Wrap/Unwrap. Sleep/wake uses the DSP_SLEEP/DSP_WAKEUP pair only.
* **GSP:** the real framebuffer flip path is the shared-memory GX command
  queue plus the interrupt relay (InitializeInterruptRelayQueue, event
  signaling) — not modelled; WriteHWRegRepeat, capture buffers. Games also
  talk to gsp::Lcd (brightness, backlights).
* **HID:** analog-stick/touch calibration commands (hid:SPVR) are absent;
  the touch "raw" entry at +0x18 carries pixel coordinates (no calibration
  stage exists), the accel/gyro unit scales (milli-g / raw counts) are
  PSDS-defined, and touch/accel/gyro sample delivery is host-driven rather
  than paced by the retail HID module.
* **FS:** GetFormatInfo, OpenSubFile/OpenLinkFile, secure values, quotas
  (GetFreeBytes is generic), the u64 file-handle encoding is simplified to
  a zero-extended kernel handle, and archives without a registered mount
  resolve to `err::not_found` rather than mounting real NAND/SD storage.
  Binary lowpaths for ids other than extdata/shared-extdata/system-save are
  keyed by their first u64 (PSDS-defined; the per-archive structures are
  not fully parsed).
* **GTS/PTM:** alarm registration is stored but never fires
  (RegisterAlarmClient/SetRtcAlarm are `partial`); the battery level range
  is the libctru 0-5 scale; ptm:play / ptm:s / ptm:sysm are absent.
* **SOC:** no DNS (gethostbyname/getaddrinfo), poll, ICMP, SendToMultiple,
  global sockets; recvfrom returns 0 bytes instead of blocking; the retail
  PID translate descriptor sent with socket/bind/connect is not modelled
  (our messages carry no PID descriptor).
* **SVC:** SignalAndWait (retail-stubbed, stub return unverified),
  GetThreadContext, the SendSyncRequest1-4 stubs, CreateMemoryBlock /
  MapMemoryBlock (the 0x10000000 shared-memory window is described but not
  populated), resource-limit calls, priority preemption (the scheduler is
  cooperative). waitAll consumes every object on success; retail's exact
  all-wait consumption order is unverified.
* **MMIO:** only the regions above; GPU register space beyond the
  framebuffer words, camera/mic/IR registers and the parallax barrier
  semantics are unmodelled.

## Resolved ids (previously PROVISIONAL)

Checked against the 3dbrew pages during this pass; nothing below carries a
PROVISIONAL marker any more:

* FS:CloseArchive 0x080E — published header 0x080E0080. The whole FS:USER /
  FSFile / FSDir command tables and the archive-id table now match the
  published "Filesystem services" page (extdata binary lowpath per 4.2.1).
* GSP AcquireRight 0x0016 — published (plus TryAcquireRight 0x0015).
* PTM Get/SetSystemTime — the old 0x0002/0x0003 ids were the ptm:u
  SetRtcAlarm/GetRtcAlarm slots; time queries are ptm:gets 0x0401 and
  ptm:sets 0x0001, all published.

Still unverified and labelled above: the GPU framebuffer `+0x80/0x84`
address registers and the timer offsets beyond the control word (MMIO),
the waitAll output index, accel/gyro unit scales, VRAM/DSP MemoryState
values, and the SignalAndWait stub return.

## Provenance note

Command ids and layouts were checked against the 3dbrew pages for NS/APT,
GSP, HID, Filesystem services (including the archive-id table and the
extdata binary lowpath), Socket, PTM and Services ("srv:") and the SVC /
Kernel ABI / Memory_layout pages. Memory operation, permission and state
values follow libctru's `svc.h`; mirror-mapping state transitions follow
the retail Process::Map layout (source ALIASED, mirror ALIAS). Anything
labelled PROVISIONAL or PSDS-defined above has not been verified against
those pages or hardware and must be re-checked before claiming retail
parity.
