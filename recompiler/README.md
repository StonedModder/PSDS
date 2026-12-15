# PSDS guest CPU foundation

Host-testable ARMv6K + Thumb/Thumb-2 decoder, 3DS guest memory model, IR
interpreter and instruction trace. This is the first slice of the recompiler:
enough to decode and interpret the instruction classes 3DS user code actually
uses, with known-output programs as the proof. It is **not** a full recompiler
(no C/x86-64 codegen, no kernel/services, no PICA).

C++17, no exceptions. Run the harness:

```
make -C tests/recompiler -f Makefile.recompiler run
```

## Modules

| File | Role |
|------|------|
| `ir.h` / `ir.cpp` | Typed IR (`Insn`, `Op`, `Kind`), condition helpers, disassembly text |
| `decode.h` / `decode.cpp` | A32 + T16/T32 decoder → `Insn` |
| `mem.h` / `mem.cpp` | 3DS user-mode address map; 8/16/32-bit R/W; faults as values |
| `interp.h` / `interp.cpp` | IR interpreter with Thumb IT state, SWI halt, optional SVC and coprocessor hooks |
| `trace.h` / `trace.cpp` | Per-instruction log: `pc  encoding  disasm` for the debug server |
| `codegen.hpp` / `codegen.cpp` | Backend: typed IR → SSA-ish LIR (basic blocks, explicit moves, no phis), x86-64 emission into a caller-supplied buffer, JIT execution harness (W^X), emitted-code disassembly dump |
| `cp15.hpp` / `cp15.cpp` | CP15 system-control registers (SCTLR, TTBR, DACR, DFSR/IFSR/FAR, cache/TLB ops, thread IDs) + ARMv6 two-level MMU walk |
| `vfp.hpp` / `vfp.cpp` | VFPv3-D16 model: register file, VMOV/VLDR/VSTR, VADD/VSUB/VMUL/VDIV/VSQRT, VCMP, VCVT, VMRS/VMSR |

## Instruction classes covered

Decoder returns a typed `Insn` for each of these (Kind / Op):

- **Data processing** — AND/EOR/SUB/RSB/ADD/ADC/SBC/RSC, TST/TEQ/CMP/CMN,
  ORR/MOV/BIC/MVN/ORN, LSL/LSR/ASR/ROR (imm and reg), ADR, MOVT, CLZ;
  ARM expand-imm and ThumbExpandImm (with carry out).
- **Multiply** — MUL/MLA/MLS, UMULL/UMLAL, SMULL/SMLAL.
- **Load/store single** — LDR/STR/LDRB/STRB/LDRH/STRH/LDRSB/LDRSH/LDRD/STRD;
  imm/reg offset, pre/post-index, writeback; Thumb-2 wide forms.
- **Load/store multiple** — LDM/STM (IA/IB/DA/DB), PUSH/POP.
- **Branches** — B/BL/BX/BLX (reg and imm), CBZ/CBNZ, Thumb-2 wide BL/B.cond;
  A32↔Thumb interworking via BX/BLX LSB.
- **SWI/SVC** — imm captured; interpreter halts (or calls an SVC hook).
- **Conditional execution** — A32 cond field; Thumb IT blocks (up to 4 slots),
  with 16-bit flag suppression inside IT (CMP/CMN/TST/TEQ still set flags).
- **PSR / hints** — MRS/MSR (flags), NOP, IT.
- **Coprocessor** — MCR/MRC p15 route to the CP15 model (see below); VFP
  (p10/p11) route to the VFP model; everything else (CDP/LDC/STC on other
  coprocessors, NEON, unmodelled registers) halts as `Unimplemented` with a
  structured report — never a crash. The `Interpreter::set_coproc` hook is
  optional; without it every coprocessor instruction halts as before.

## Guest memory map

| Range | Kind | Access |
|-------|------|--------|
| `0x00000000–0x000FFFFF` | Guard | unmapped |
| `0x00100000–0x004FFFFF` | Code | r-x (host `load()` may write) |
| `0x07F00000–0x07FFFFFF` | Stack | rw, top `0x08000000` |
| `0x08000000–0x087FFFFF` | Heap | rw |
| `0x14000000–0x147FFFFF` | Linear heap | rw |
| `0x1EC00000–0x1EFFFFFF` | I/O | rw device |
| `0x1F000000–0x1F5FFFFF` | VRAM | rw |
| `0x1FF00000–0x1FF7FFFF` | DSP RAM | rw |
| `0x1FF80000–0x1FFFFFFF` | Shared | rw |

16/32-bit accesses must be aligned; misaligned / unmapped / read-only writes
return `MemResult` faults (`Misaligned`, `Unmapped`, `ReadOnly`) — never a
host crash. Alignment is strict because CP15 SCTLR.A is not modelled.

## CP15, the MMU walk and VFP

`cp15.hpp` / `cp15.cpp` model the system-control coprocessor a 3DS binary
touches: SCTLR (M/A/C/Z/I/V/U), TTBR0/TTBR1/TTBCR, DACR, DFSR/IFSR/FAR,
cache and TLB maintenance (c7/c8; counted, no-ops on the uncached map) and
the thread ID registers (CONTEXTIDR, TPIDRURW/TPIDRURO/TPIDRPRW). MCR/MRC
read/write semantics are exact for that set (MIDR/MPIDR are read-only,
TPIDRURO rejects writes, USR mode is rejected except its thread ID register,
MRC with Rd=15 sets NZCV); every other access returns a `Cp15Op` report
(`Unimplemented`/`ReadOnly`/`WriteOnly`/`Privileged`) instead of guessing.

The MMU performs a real ARMv6 short-descriptor walk over `GuestMemory`:
first-level 4KB table -> 1MB section or coarse second-level table -> 4KB
small page (large/fine pages report as unmodelled), with DACR domain checks
(no-access / client / manager) and AP[2:0] permission checks (privileged vs
user, R/W/Execute, XN). Faults are values: the faulting VA and the short-
descriptor FSR encoding (FS[3:0] | WnR<<11) come back in `WalkResult` and
`Cp15::translate()` fills FAR plus DFSR (data side) or IFSR (execute side).
Resolved translations are cached in a small fully-associative TLB;
c8 TLB ops invalidate it exactly like the hardware.

`vfp.hpp` / `vfp.cpp` model VFPv3-D16: 32 singles aliased into 16 doubles,
FPSCR (flags, RMode, DN) and FPEXC.EN. Results are IEEE-754 (host
float/double arithmetic) and pinned against Python floats in the tests;
exception flags accumulate from the host FP environment into FPSCR
(IOC/DZC/OFC/UFC/IXC). Covered: VMOV (all forms), VLDR/VSTR, VADD/VSUB/
VMUL/VDIV/VSQRT, VABS/VNEG, VCMP/VCMP #0/VCMPE, VCVT (f32<->f64, to/from
S32/U32, VCVTR with FPSCR rounding), VMRS/VMSR. Scalar-by-element, fused
multiply-add, short vectors, NEON and d16-d31 are trapped and reported.

## Backend (codegen, wiki C05–C11 slice)

`codegen.{hpp,cpp}` turns the typed IR into native x86-64 that runs guest
programs with **results identical to the interpreter**. Three stages:

1. **Lowering** — block discovery from the entry (direct branch targets, call
   return points, fallthroughs; dynamic targets resolved at run time) and a
   per-instruction lowering to a simple SSA-ish LIR: basic blocks, values
   defined once, phi-free — data flow across blocks is reconciled by explicit
   moves (`GetReg`/`SetReg`/`Move`) through the canonical guest register file
   and CPSR in `JitState`.
2. **Emission** — x86-64 into a caller-supplied buffer (`Codegen::emit`, with a
   `buf == nullptr` measurement pass). Prologue/epilogue, 16-byte stack
   alignment at every call and the SysV call ABI are tracked by the internal
   assembler, which also records a disassembly line per host instruction.
   Emitted natively: data processing (exact shifter carry-out for immediate
   shifts), multiply (32- and 64-bit results), load/store address arithmetic,
   branch control flow, guest call/return and interworking, NZCV updates with
   the interpreter's exact carry/overflow formulas. Callouts into the runtime
   (never an allocation): guest memory accesses (faults as values), register-
   specified shifts (exact ARM amount ≥ 32 / RRX semantics), SWI hooks, the
   per-instruction preamble (Thumb IT state, trace record, condition
   evaluation) and dynamic branch dispatch.
3. **Harness** — `JitEngine` lowers + emits into an RW buffer, flips it to RX
   before running (W^X), and runs natively. An unresolved dynamic jump stops
   cleanly with a local report (`JitRunResult::unresolved` + target pc) instead
   of a guessed result. `Codegen::dump()` prints the emitted bytes mapped to
   guest pc + guest disassembly in the exact trace.h line format, so the debug
   server can diff host paths against guest traces.

Verified host run: `codegen tests: 82 tests, 1671 checks, 0 failures`; the
JIT-vs-interpreter parity sweep compares halt reason, all 16 registers, CPSR,
step count and the full instruction trace for **all 37 guest programs plus 15
new ones with loops and calls** (`tests/recompiler/guest_programs_jit.inc`:
nested loops, call chains, recursion, interworking, IT blocks in loops,
register-specified shifts, 64-bit multiplies, Thumb-2 wide forms, SWI hooks,
`pop {pc}` returns) — identical in every case.

**Still not jittable:** the coprocessor space (CP15, MRC/MCR/LDC/STC/CDP) and
VFP/NEON. Coprocessor instructions are decoded for the trace and execute only
through the interpreter's coprocessor hook adapter (`set_coproc`, e.g.
cp15.hpp/vfp.hpp) as a runtime callout — the JIT mirrors that exactly; without
a model attached both engines stop cleanly with `Halt::Unimplemented`. Note
the decoder/interpreter pair also stops on the T32 immediate test forms
(TST/TEQ/CMP/CMN encode `rd == 15` and the interpreter treats `S && rd == 15`
as an exception return); the JIT matches that behavior exactly. Guest code
never allocates at run time; the optional trace log records exactly like the
interpreter's.

## Tests

`tests/recompiler/test_recompiler.cpp` + `guest_programs.inc` (regenerate with
`python3 tests/recompiler/tools/gen_programs.py`, which assembles via
`llvm-mc`):

- Unit coverage for expand-imm, decode tables, memory faults, IT/cond,
  trace formatting.
- **37 guest programs** with known outputs: arithmetic loops, stack frames,
  recursive/iterative calls, memcpy/memset, LDM/STM, Thumb-2 wide forms,
  A32 conditionals, interworking, intentional faults.

Verified host run: `56 tests, 465 checks, 0 failures`; `37` guest programs
executed.

`tests/recompiler/test_cp15.cpp` + `test_vfp.cpp` (run with
`make -C tests/recompiler -f Makefile.cp15 run`) cover the CPU features:

- CP15: pinned MCR/MRC p15 encodings (llvm-mc) through the decode hook,
  register read/write semantics, privilege, Rd=15 flags, cache/TLB ops.
- MMU: section and small-page walks over the guest map, mapped / unmapped /
  domain / permission violations as FSR+FAR values, IFSR vs DFSR, TLB
  caching and invalidation, TTBCR TTBR0/TTBR1 split.
- VFP: encodings pinned against llvm-mc, arithmetic/VCMP/VCVT results pinned
  against Python floats (`tools/gen_vfp_expected.py` -> `vfp_expected.inc`),
  FPSCR flags and default NaN, and trap-and-report for everything outside the
  model set.

Verified host run (both g++ and clang++): `cp15 tests: 31 tests, 422 checks,
0 failures`; `vfp tests: 26 tests, 307 checks, 0 failures`.

## What a real 3DS binary still needs

This slice alone cannot boot a title. Still missing, in rough dependency order:

1. **Coprocessor / system** — NEON, VFP scalar-by-element and fused forms,
   performance monitors. Misaligned loads currently fault instead of
   rotating when SCTLR.A=0 (SCTLR.A is now stored but not yet honoured).
2. **Caches / MMU** — instruction/data cache model (CP15 cache ops are
   counted no-ops); the walk is modelled but the interpreter's data accesses
   still use the flat map (translation is not yet applied to every fetch).
3. **Kernel / SVC surface** — svc numbers beyond "halt", threads, events,
   shared-memory mapping, process address space.
4. **Services** — GSP, HID, DSP, FS, APT, CFG, … (and the PICA command stream).
5. **Recompiler proper** — IR → C or x86-64 codegen, block discovery, unresolved
   branch recording, AOT completeness (wiki C05–C11).
6. **Media / peripherals** — GPU, audio, camera, Circle Pad Pro, NFC (wiki R\*).

Trace output is shaped so a later debug-server compare against a real emulator
(Citra/Azahar/unicorn) can diff `pc` + disassembly line by line.