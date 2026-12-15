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
| `interp.h` / `interp.cpp` | IR interpreter with Thumb IT state, SWI halt, optional SVC hook |
| `trace.h` / `trace.cpp` | Per-instruction log: `pc  encoding  disasm` for the debug server |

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
- **Coprocessor** — CDP/MCR/MRC/LDC/STC are *decoded for the trace* and then
  halt as `Unimplemented` (no CP15 / VFP / NEON model).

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

## What a real 3DS binary still needs

This slice alone cannot boot a title. Still missing, in rough dependency order:

1. **Coprocessor / system** — CP15 (SCTLR, TTBR, DACR, TLB/cache ops),
   VFP/NEON, performance monitors. Misaligned loads currently fault instead of
   rotating when SCTLR.A=0.
2. **Caches / MMU** — instruction/data cache model, page tables, domains;
   the current map is a flat user-mode sketch.
3. **Kernel / SVC surface** — svc numbers beyond "halt", threads, events,
   shared-memory mapping, process address space.
4. **Services** — GSP, HID, DSP, FS, APT, CFG, … (and the PICA command stream).
5. **Recompiler proper** — IR → C or x86-64 codegen, block discovery, unresolved
   branch recording, AOT completeness (wiki C05–C11).
6. **Media / peripherals** — GPU, audio, camera, Circle Pad Pro, NFC (wiki R\*).

Trace output is shaped so a later debug-server compare against a real emulator
(Citra/Azahar/unicorn) can diff `pc` + disassembly line by line.
