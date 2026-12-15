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
| `fs.hpp/.cpp` | VFS, `VfsMount` interface, `InMemoryMount`, path policy |
| `mmio.hpp/.cpp` | `IoMap` plus LCD, GPU framebuffer, HID shared page, timer devices |
| `services.hpp/.cpp` | Service dispatch, thread-safe request queue, per-service tables |
| `kernel.hpp/.cpp` | SVC table, handle table, fake threads, virtual clock, `GuestOs` assembly |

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
| APT (`APT:U`, `APT:A`) | GetLockHandle, Initialize, Enable, Finalize, GetLastSignaledAppletId, CountRegisteredApplet, IsRegistered, GetAttribute, InquireNotification, SendParameter, ReceiveParameter, ReplySleepNotificationComplete, SleepSystem, Set/GetApplicationCpuTimeLimit (validated 5-89%), NotifyToWait (retail stub = generic). Sleep/wake (`sleep_console` / `wake_console`) delivers COMMAND_DSP_SLEEP/DSP_WAKEUP parameters and notifications. |
| GSP (`gsp::Gpu`) | WriteHWRegs, WriteHWRegsWithMask, ReadHWRegs (through the MMIO map), SetBufferSwap (drives the GPU framebuffer registers), SetLcdForceBlack, AcquireRight (PROVISIONAL id 0x0016) / ReleaseRight, SetCommandList + RequestDma (retail-stubbed = generic), cache flush/invalidate, SetAxiConfigQoSMode, ImportDisplayCaptureInfo, SetLedForceOff. |
| HID (`hid:USER`) | GetIPCHandles (shared page + 4 events), Enable/DisableAccelerometer, Enable/DisableGyroscopeLow, GetSoundVolume. Input reports flow through `HidSharedPage::push_report` (pad ring with pressed/released deltas, circle pad, touch ring). |
| FS (`fs:USER`) + file sessions | Initialize, OpenArchive, CloseArchive (PROVISIONAL id 0x080E), OpenFile, OpenFileDirectly; per-file surface: Read, Write, GetSize, SetSize, Close, Flush over a caller-supplied `VfsMount` (`InMemoryMount` in tests). Path policy: relative, no `..`, no embedded NUL, 255 bytes max — refused before the mount is touched. |
| GTS/PTM (`ptm:u`, `ptm:gets`, `gts`) | RegisterAlarmClient, GetSystemTime + SetSystemTime (PROVISIONAL ids 0x0002/0x0003), CancelRtcAlarm, GetShellState, GetBatteryLevel. |
| SOC (`soc:U`, `soc:P`) | InitializeSockets, socket/listen/accept/bind/connect/sendto/recvfrom/close/shutdown/gethostid/ShutdownSockets over an in-memory loopback; getsockopt/setsockopt/fcntl/sockatmark/getsockname/getpeername generic; DNS/poll/ICMP unavailable. |
| default handler | Unknown service name → `err::service_not_found`; unknown command id → `err::invalid_command`; stubbed command → `err::unimplemented`; malformed header/descriptor → `err::invalid_header` / `err::invalid_descriptor`. Nothing crashes. |

## MMIO map

| Region | Base | Covered |
| --- | --- | --- |
| LCD registers | `0x1ED02000` (phys `0x10202000`) | parallax/status/clock/reset, per-screen config: flags, fill color (bit24), backlight level, backlight interval (bit16 = LCD on) |
| GPU framebuffer regs | `0x1EF00000` (phys `0x1EB00000`) | per screen `+0x70` format, `+0x78` display select, `+0x90` stride, `+0x80/0x84` fb addresses (PROVISIONAL) |
| HID shared page | `0x1E000000`, 0x2B0 bytes | pad section (3dbrew layout: ticks, index, current, 8 ring entries), touch section (validity word 0 = contact, -1 = none — PSDS convention, retail unverified), debug pad section. Guest writes are dropped by design. |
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
0x24, WaitSynchronizationN 0x25 (waitAll defined as `err::unimplemented`),
DuplicateHandle 0x27, GetSystemTick 0x28 (268111856 Hz), ConnectToPort
0x2D, SendSyncRequest 0x32, ExitProcess 0x03. Known-but-absent calls
(ControlMemory, QueryMemory, SignalAndWait) return `err::unimplemented`;
unknown numbers return `err::invalid_svc`.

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

* **srv:** the retail service manager port is not modelled —
  `svcConnectToPort` resolves service names directly instead of going
  through `srv:` GetServiceHandle.
* **APT:** the app-jump family (PrepareToDoApplicationJump, DoApplicationJump,
  PrepareToStartApplication/StartApplication, PrepareToDoSystemApplet...),
  GetSharedFont (needs the shared font asset), AppletUtility, GetProgramInfo,
  Wrap/Unwrap. Sleep/wake uses the DSP_SLEEP/DSP_WAKEUP pair only.
* **GSP:** the real framebuffer flip path is the shared-memory GX command
  queue plus the interrupt relay (InitializeInterruptRelayQueue, event
  signaling) — not modelled; WriteHWRegRepeat, capture buffers, and the
  AcquireRight id (0x0016) is inferred from the published ReleaseRight
  0x0017 pairing. Games also talk to gsp::Lcd (brightness, backlights).
* **HID:** analog-stick/touch calibration commands (hid:SPVR), accelerometer
  and gyroscope shared-page sections (0x108/0x158) are not populated by
  reports yet, touch validity convention unverified against retail.
* **FS:** directories (OpenDirectory/Read), DeleteFile/DeleteDirectory,
  Rename, CreateFile/CreateDirectory, GetFormatInfo, extdata and shared-extdata
  archives (R05), OpenSubFile/OpenLinkFile, archive binary paths (unique id)
  are accepted but ignored, the u64 file-handle encoding is simplified to a
  zero-extended kernel handle, CloseArchive id 0x080E is PROVISIONAL.
* **GTS/PTM:** ptm:gets time query ids are PROVISIONAL, alarm registration is
  a no-op, the battery level range is our own (retail semantics unverified),
  ptm:play / ptm:sets / system notifications are absent.
* **SOC:** no DNS (gethostbyname/getaddrinfo), poll, ICMP, SendToMultiple,
  global sockets; recvfrom returns 0 bytes instead of blocking; the retail
  PID translate descriptor sent with socket/bind/connect is not modelled
  (our messages carry no PID descriptor).
* **SVC:** ControlMemory/QueryMemory (K01 memory model slice), address
  arbiters, OutputDebugString, Break, waitAll waits, priority preemption
  (the scheduler is cooperative), SignalAndWait (retail-stubbed).
* **MMIO:** only the regions above; GPU register space beyond the
  framebuffer words, camera/mic/IR registers and the parallax barrier
  semantics are unmodelled.

## Provenance note

Command ids and layouts were checked against the 3dbrew pages for NS/APT,
GSP, HID, Filesystem, Socket and PTM services and the SVC / Kernel ABI
pages during the audit that produced `docs/FEATURE-STATUS.md`. Anything
labelled PROVISIONAL above has not been verified against those pages or
hardware and must be re-checked before claiming retail parity.
