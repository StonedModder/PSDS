#!/usr/bin/env python3
"""Generate tests/recompiler/guest_programs_jit.inc from hand-written assembly.

15 additional guest programs for the codegen parity tests: loops and calls
(nested loops, deep call chains, recursion, interworking calls, IT blocks
inside loops, register-specified shifts, 64-bit multiplies, Thumb-2 wide forms,
SWI in loops, pop {pc} returns, cbz/cbnz). Like tests/recompiler/tools/
gen_programs.py the encodings come from llvm-mc, not from hand encoding.

Usage:  python3 tests/recompiler/tools/gen_jit_programs.py [output.inc]

Requires llvm-mc, ld.lld and llvm-objcopy on PATH (or set LLVM_BIN).
"""
import os
import subprocess
import sys
import tempfile

LLVM_BIN = os.environ.get("LLVM_BIN", "")

def tool(name):
    return os.path.join(LLVM_BIN, name) if LLVM_BIN else name

PROGRAMS = {}

def prog(name, isa, expect, asm):
    assert name not in PROGRAMS
    PROGRAMS[name] = (isa, expect, asm)

prog("jit_sum_nested", "thumb", "r0 = 35 (sum over i=1..5 of sum 1..i)", """
    .syntax unified
    .text
    .thumb
    movs r0, #0
    movs r1, #1
1:
    movs r2, #0
    movs r3, #1
2:
    adds r2, r2, r3
    adds r3, r3, #1
    cmp r3, r1
    ble 2b
    adds r0, r0, r2
    adds r1, r1, #1
    cmp r1, #5
    ble 1b
    svc #0
""")

prog("jit_call_chain", "thumb", "r0 = 20 ((4+6)*2 via two calls)", """
    .syntax unified
    .text
    .thumb
    movs r0, #4
    movs r1, #6
    bl add_fn
    bl dbl_fn
    svc #0
add_fn:
    adds r0, r0, r1
    bx lr
dbl_fn:
    adds r0, r0, r0
    bx lr
""")

prog("jit_rec_tri", "thumb", "r0 = 21 (tri(6) = 6+5+4+3+2+1, recursion)", """
    .syntax unified
    .text
    .thumb
    movs r0, #6
    bl tri
    svc #0
tri:
    cmp r0, #0
    beq tri_done
    push {r4, lr}
    mov r4, r0
    subs r0, r0, #1
    bl tri
    adds r0, r0, r4
    pop {r4, pc}
tri_done:
    bx lr
""")

prog("jit_loop_mem", "thumb", "r0 = 6 (store 0..3 at [r1], sum them back)", """
    .syntax unified
    .text
    .thumb
    mov r3, r1
    movs r0, #0
1:
    str r0, [r3]
    adds r3, r3, #4
    adds r0, r0, #1
    cmp r0, #4
    blt 1b
    mov r3, r1
    movs r0, #0
    movs r2, #0
2:
    ldr r4, [r3]
    adds r0, r0, r4
    adds r3, r3, #4
    adds r2, r2, #1
    cmp r2, #4
    blt 2b
    svc #0
""")

prog("jit_call_in_loop", "thumb", "r4 = 55 (sum of squares 1..5), r0 = 25", """
    .syntax unified
    .text
    .thumb
    movs r4, #0
    movs r1, #1
1:
    mov r0, r1
    bl square
    adds r4, r4, r0
    adds r1, r1, #1
    cmp r1, #5
    ble 1b
    svc #0
square:
    muls r0, r0
    bx lr
""")

prog("jit_shift_loop", "thumb",
     "r0 = 1, r2 = 3, r3 = 1, r5 = 0xC000001E, r6 = 0xC0000000, r7 = 0xFFFFFFFF "
     "(reg-shift loop, -1<<30, mvn/orn/tst/adc/sbc chain)", """
    .syntax unified
    .text
    .thumb
    movs r0, #1
    movs r1, #0
    movs r2, #1
1:
    mov r3, r0
    lsls r3, r2
    adds r1, r1, r3
    adds r2, r2, #1
    cmp r2, #5
    blt 1b
    movs r4, #0
    mvns r4, r4
    movs r5, #30
    mov r6, r4
    lsls r6, r5
    adds r1, r1, r6
    movs r5, #0
    mov r7, r4
    lsls r7, r5
    mov r5, r1
    movs r0, #0xF0
    movs r1, #0x0F
    mvns r2, r0
    orn r3, r2, #0x0F
    tst r0, r1
    movs r0, #0
    mvns r0, r0
    movs r2, #1
    movs r3, #0
    adds r0, r0, r2
    adcs r3, r3
    movs r0, #5
    movs r2, #3
    sbcs r0, r2
    svc #0
""")

prog("jit_arm_call_thumb", "arm",
     "r0 = 6 (ARM loop calling a Thumb function), r2 = 0xFFFFFFFF (subs+rsc chain)", """
    .syntax unified
    .text
    .arm
    mov r2, #5
    mov r3, #3
    subs r2, r2, r3
    rsc r2, r3, r2
    mov r3, r2, ror #4
    mov r0, #0
    mov r1, #3
1:
    blx thumb_inc
    subs r1, r1, #1
    bne 1b
    swi #0
    .align 1
    .thumb
thumb_inc:
    adds r0, r0, #2
    bx lr
""")

prog("jit_it_loop", "thumb", "r0 = 15 (IT block predication across loop iterations)", """
    .syntax unified
    .text
    .thumb
    movs r0, #0
    movs r1, #0
1:
    adds r1, r1, #1
    cmp r1, #3
    itttt eq
    addeq r0, r0, #1
    addeq r0, r0, #2
    addeq r0, r0, #4
    addeq r0, r0, #8
    cmp r1, #5
    blt 1b
    svc #0
""")

prog("jit_fact_rec", "thumb", "r0 = 720 (factorial(6), stack frames)", """
    .syntax unified
    .text
    .thumb
    movs r0, #6
    bl fact
    svc #0
fact:
    cmp r0, #1
    ble fact_base
    push {r4, lr}
    mov r4, r0
    subs r0, r0, #1
    bl fact
    muls r0, r4
    pop {r4, pc}
fact_base:
    bx lr
""")

prog("jit_long_mul", "thumb",
     "r4 = 0xFFFFFFF2, r5 = 0xFFFFFFFF (smlal of -i*i), r2 = 14 (umlal of i*i)", """
    .syntax unified
    .text
    .thumb
    movs r4, #0
    movs r5, #0
    movs r2, #0
    movs r3, #0
    movs r6, #1
1:
    mov r0, r6
    negs r1, r0
    smlal r4, r5, r0, r1
    umlal r2, r3, r0, r0
    adds r6, r6, #1
    cmp r6, #4
    blt 1b
    svc #0
""")

prog("jit_cbz_mix", "thumb", "r0 = 36 (cbz taken/not-taken + cbnz fallthrough)", """
    .syntax unified
    .text
    .thumb
    movs r0, #0
    movs r1, #4
1:
    subs r1, r1, #1
    adds r0, r0, r1
    cbz r1, 2f
    b 1b
2:
    movs r3, #3
3:
    subs r3, r3, #1
    adds r0, r0, #10
    cbz r3, 4f
    b 3b
4:
    movs r2, #0
    cbnz r2, 5f
    adds r0, r0, #1
5:
    svc #0
""")

prog("jit_svc_loop", "thumb",
     "svc executed per iteration (hook tests); r0 = 3 with a 3-svc hook", """
    .syntax unified
    .text
    .thumb
    movs r0, #0
    movs r1, #3
1:
    adds r0, r0, #1
    svc #0
    subs r1, r1, #1
    bne 1b
    svc #0
""")

prog("jit_memcpy_fn", "thumb",
     "r0 = 120 (memcpy3 called twice, then checksum of 6 words)", """
    .syntax unified
    .text
    .thumb
    mov r4, r0
    mov r5, r1
    movs r2, #3
    bl memcpy3
    mov r0, r4
    mov r1, r5
    adds r1, r1, #12
    movs r2, #3
    bl memcpy3
    mov r0, r5
    movs r1, #0
    movs r2, #6
sumloop:
    ldr r3, [r0]
    adds r1, r1, r3
    adds r0, r0, #4
    subs r2, r2, #1
    bne sumloop
    mov r0, r1
    svc #0
memcpy3:
    ldr r3, [r0]
    str r3, [r1]
    adds r0, r0, #4
    adds r1, r1, #4
    subs r2, r2, #1
    bne memcpy3
    bx lr
""")

prog("jit_wide_loop", "thumb",
     "r0 = 2200, r3 = 1000 (Thumb-2 movw/movt, post-index store loop, wide bl)", """
    .syntax unified
    .text
    .thumb
    movw r0, #1000
    movt r0, #0
    movs r2, #4
1:
    str r0, [r1], #4
    addw r0, r0, #300
    subs r2, r2, #1
    bne 1b
    bl wide_helper
    svc #0
wide_helper:
    ldr r3, [r1, #-16]
    bx lr
""")

prog("jit_mutual_rec", "thumb",
     "r0 = 1 (is_odd(7) via even/odd mutual recursion with push {lr}/pop {pc})", """
    .syntax unified
    .text
    .thumb
    movs r0, #7
    bl is_odd
    svc #0
is_odd:
    cmp r0, #0
    beq ret_zero
    push {lr}
    subs r0, r0, #1
    bl is_even
    pop {pc}
is_even:
    cmp r0, #0
    beq ret_one
    push {lr}
    subs r0, r0, #1
    bl is_odd
    pop {pc}
ret_one:
    movs r0, #1
    bx lr
ret_zero:
    movs r0, #0
    bx lr
""")


def assemble(name, isa, asm):
    triples = {"thumb": "thumbv7-none-eabi", "arm": "armv6k-none-eabi",
               "both": "armv7-none-eabi"}
    triple = triples[isa]
    with tempfile.TemporaryDirectory() as td:
        src = os.path.join(td, "p.S")
        obj = os.path.join(td, "p.o")
        raw = os.path.join(td, "p.bin")
        with open(src, "w") as f:
            f.write(asm)
        r = subprocess.run([tool("llvm-mc"), "--triple", triple, "-filetype=obj",
                            src, "-o", obj], capture_output=True, text=True)
        if r.returncode != 0:
            raise SystemExit("llvm-mc failed for %s:\n%s" % (name, r.stderr))
        elf = os.path.join(td, "p.elf")
        r = subprocess.run([tool("ld.lld"), "-o", elf, obj], capture_output=True,
                           text=True)
        if r.returncode != 0:
            raise SystemExit("ld.lld failed for %s:\n%s" % (name, r.stderr))
        r = subprocess.run([tool("llvm-objcopy"), "-O", "binary", "-j", ".text",
                            elf, raw], capture_output=True, text=True)
        if r.returncode != 0:
            raise SystemExit("llvm-objcopy failed for %s:\n%s" % (name, r.stderr))
        with open(raw, "rb") as f:
            data = f.read()
        dis = subprocess.run([tool("llvm-objdump"), "-d", "--triple", triple, elf],
                             capture_output=True, text=True).stdout
    return data, dis


def c_array(data):
    lines = []
    row = "   "
    for i, b in enumerate(data):
        row += " 0x%02x," % b
        if (i + 1) % 12 == 0:
            lines.append(row)
            row = "   "
    if row.strip():
        lines.append(row)
    return "\n".join(lines)


def main():
    out = sys.argv[1] if len(sys.argv) > 1 else os.path.join(
        os.path.dirname(os.path.abspath(__file__)), "..", "guest_programs_jit.inc")
    parts = []
    parts.append(
        "/*\n"
        " * Generated by tests/recompiler/tools/gen_jit_programs.py - do not edit.\n"
        " *\n"
        " * 15 additional guest test programs for the x86-64 codegen parity tests\n"
        " * (loops and calls: nested loops, call chains, recursion, interworking,\n"
        " * IT blocks in loops, register-specified shifts, 64-bit multiplies,\n"
        " * Thumb-2 wide forms, SWI in loops, pop {pc} returns). Assembled with\n"
        " * llvm-mc like tests/recompiler/guest_programs.inc; the listing below\n"
        " * each array is llvm-objdump output. Expected results are checked in\n"
        " * tests/recompiler/test_codegen.cpp.\n"
        " *\n"
        " * Regenerate: python3 tests/recompiler/tools/gen_jit_programs.py\n"
        " */\n")
    names = []
    for name, (isa, expect, asm) in PROGRAMS.items():
        data, dis = assemble(name, isa, asm)
        if len(data) == 0:
            raise SystemExit("%s assembled to zero bytes" % name)
        names.append(name)
        dis_lines = "\n".join(" *   " + l.rstrip()
                              for l in dis.splitlines()
                              if l.strip() and not l.endswith(":") and "file format" not in l)
        parts.append(
            "/* program: %s (%s)\n * expected: %s\n * disassembly:\n%s\n */\n"
            "static const unsigned char prog_%s[%d] = {\n%s\n};\n"
            % (name, isa, expect, dis_lines, name, len(data), c_array(data)))
    parts.append("/* name table (reuses GuestProgramInfo from guest_programs.inc) */\n"
                 "static const GuestProgramInfo kJitGuestPrograms[] = {\n")
    for name, (isa, _, _) in PROGRAMS.items():
        parts.append('    {"%s", prog_%s, (unsigned)sizeof(prog_%s), %s},\n'
                     % (name, name, name, "true" if isa == "thumb" else "false"))
    parts.append("};\n\n"
                 "static const unsigned kJitGuestProgramCount =\n"
                 "    (unsigned)(sizeof(kJitGuestPrograms) / sizeof(kJitGuestPrograms[0]));\n")
    with open(out, "w") as f:
        f.write("".join(parts))
    print("wrote %s: %d programs" % (out, len(names)))


if __name__ == "__main__":
    main()
