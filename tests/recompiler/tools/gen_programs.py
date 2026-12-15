#!/usr/bin/env python3
"""Generate tests/recompiler/guest_programs.inc from hand-written assembly.

The guest test programs are written as ARMv6K / Thumb / Thumb-2 assembly and
assembled with llvm-mc (clang 20), so the encodings in the generated file come
from a real assembler rather than being hand-encoded. The .inc file is checked
in; this script only needs to run when a program changes.

Usage:  python3 tests/recompiler/tools/gen_programs.py [output.inc]

Requires llvm-mc and llvm-objcopy on PATH (or set LLVM_BIN).
"""
import os
import subprocess
import sys
import tempfile

LLVM_BIN = os.environ.get("LLVM_BIN", "")

def tool(name):
    return os.path.join(LLVM_BIN, name) if LLVM_BIN else name

# name -> (isa, expected-result note, assembly)
PROGRAMS = {}

def prog(name, isa, expect, asm):
    assert name not in PROGRAMS
    PROGRAMS[name] = (isa, expect, asm)

prog("sum_loop", "thumb", "r0 = 55 (sum 1..10)", """
    .syntax unified
    .text
    .thumb
    movs r0, #0
    movs r1, #1
    movs r2, #10
1:
    adds r0, r0, r1
    adds r1, r1, #1
    cmp r1, r2
    ble 1b
    svc #0
""")

prog("fib_iter", "thumb", "r0 = 55 (iterative fib(10))", """
    .syntax unified
    .text
    .thumb
    movs r0, #0
    movs r1, #1
    movs r2, #10
1:
    cmp r2, #0
    beq 2f
    mov r3, r0
    add r0, r0, r1
    mov r1, r3
    subs r2, r2, #1
    b 1b
2:
    svc #0
""")

prog("mul_loop", "thumb", "r0 = 21 (3*7 by repeated add)", """
    .syntax unified
    .text
    .thumb
    movs r0, #0
    movs r1, #3
    movs r2, #7
1:
    adds r0, r0, r1
    subs r2, r2, #1
    bne 1b
    svc #0
""")

prog("shift_flags", "thumb", "r0 = 0x80000000, r1 = 1, r2 = 0xFFFFFFFF, N/Z/C per step", """
    .syntax unified
    .text
    .thumb
    movs r0, #1
    lsls r0, r0, #31
    lsrs r1, r0, #31
    movs r3, #0
    mvns r3, r3
    asrs r2, r3, #32
    svc #0
""")

prog("adc_chain", "thumb", "r0 = 0, r1 = 1 (0xFFFFFFFF + 1 with carry chain)", """
    .syntax unified
    .text
    .thumb
    movs r0, #0
    mvns r0, r0
    movs r1, #0
    movs r2, #1
    movs r3, #0
    adds r0, r0, r2
    adcs r1, r1, r3
    svc #0
""")

prog("push_pop", "thumb", "r2 = 5, r3 = 7, sp restored", """
    .syntax unified
    .text
    .thumb
    movs r0, #5
    movs r1, #7
    push {r0, r1}
    movs r0, #0
    movs r1, #0
    pop {r2, r3}
    svc #0
""")

prog("fn_call", "thumb", "r0 = 6 (call double(r0=3) via bl/bx lr)", """
    .syntax unified
    .text
    .thumb
    bl 1f
    svc #0
1:
    adds r0, r0, r0
    bx lr
""")

prog("fib_rec", "thumb", "r0 = 55 (recursive fib(10) via stack frames)", """
    .syntax unified
    .text
    .thumb
    movs r0, #10
    bl 1f
    svc #0
1:
    cmp r0, #2
    blt 2f
    push {r4, r5, lr}
    mov r4, r0
    subs r0, r0, #1
    bl 1b
    mov r5, r0
    subs r0, r4, #2
    bl 1b
    add r0, r0, r5
    pop {r4, r5, pc}
2:
    bx lr
""")

prog("memcpy_words", "thumb", "4 words copied r0 -> r1", """
    .syntax unified
    .text
    .thumb
    movs r3, #0
1:
    ldr r4, [r0, r3]
    str r4, [r1, r3]
    adds r3, r3, #4
    subs r2, r2, #1
    bne 1b
    svc #0
""")

prog("memset_bytes", "thumb", "8 bytes of r0&0xFF written at r1", """
    .syntax unified
    .text
    .thumb
    movs r2, #8
1:
    strb r0, [r1]
    adds r1, r1, #1
    subs r2, r2, #1
    bne 1b
    svc #0
""")

prog("ldm_stm_copy", "thumb", "3 words copied r0 -> r1, r0/r1 advanced 12", """
    .syntax unified
    .text
    .thumb
    ldmia r0!, {r2, r3, r4}
    stmia r1!, {r2, r3, r4}
    svc #0
""")

prog("nested_calls", "thumb", "r0 = 14 ((3+4)*2 via two call levels)", """
    .syntax unified
    .text
    .thumb
    movs r0, #3
    movs r1, #4
    bl 1f
    svc #0
1:
    push {lr}
    bl 2f
    movs r2, #2
    muls r0, r2
    pop {pc}
2:
    add r0, r0, r1
    bx lr
""")

prog("signed_loads", "thumb", "r0 = 0xFFFFFF80, r2 = 0x80, r3 = 0xFFFF8000, r4 = 0x8000", """
    .syntax unified
    .text
    .thumb
    ldrsb r0, [r1]
    ldrb r2, [r1]
    ldrsh r3, [r1, #2]
    ldrh r4, [r1, #2]
    svc #0
""")

prog("post_pre_index", "thumb", "r0 = [r1]+4 loaded, r1/r2 advanced", """
    .syntax unified
    .text
    .thumb
    ldr r0, [r1], #4
    str r0, [r2, #4]!
    svc #0
""")

prog("literal_adr", "thumb", "r0 = 0x12345678 (literal), r1 = address of data", """
    .syntax unified
    .text
    .thumb
    ldr r0, [pc, #4]
    adr r1, 1f
    svc #0
    nop
1:
    .word 0x12345678
""")

prog("sp_ops", "thumb", "r1 = [sp+4] written value, r2 = sp+8", """
    .syntax unified
    .text
    .thumb
    str r0, [sp, #4]
    ldr r1, [sp, #4]
    add r2, sp, #8
    sub sp, #16
    svc #0
""")

prog("cbz_loop", "thumb", "r0 = 3 (loop counted down with cbz)", """
    .syntax unified
    .text
    .thumb
    movs r0, #0
    movs r1, #3
1:
    adds r0, r0, #1
    subs r1, r1, #1
    cbz r1, 2f
    b 1b
2:
    svc #0
""")

prog("it_block", "thumb", "r0 = 15 (IT-block predication)", """
    .syntax unified
    .text
    .thumb
    movs r0, #0
    cmp r0, #0
    itttt eq
    addeq r0, r0, #1
    addeq r0, r0, #2
    addeq r0, r0, #4
    addeq r0, r0, #8
    cmp r0, #0
    it eq
    addeq r0, r0, #16
    svc #0
""")

prog("cond_pred", "thumb", "r0 = 3 (taken/not-taken conditional branches)", """
    .syntax unified
    .text
    .thumb
    movs r0, #0
    movs r1, #5
    cmp r1, #5
    bne 1f
    adds r0, r0, #1
1:
    cmp r1, #6
    beq 2f
    adds r0, r0, #2
2:
    cmp r1, #4
    bgt 3f
    adds r0, r0, #4
3:
    svc #0
""")

prog("alu_ops", "thumb", "r2 = 0xFF, r3 = 0xF0, r4 = 0, r5 = 42", """
    .syntax unified
    .text
    .thumb
    movs r0, #0xF0
    movs r1, #0x0F
    mov r2, r0
    orrs r2, r1
    mov r3, r2
    eors r3, r1
    mov r4, r3
    bics r4, r0
    movs r5, #7
    movs r6, #6
    muls r5, r6
    svc #0
""")

prog("neg_op", "thumb", "r0 = -7", """
    .syntax unified
    .text
    .thumb
    movs r1, #7
    negs r0, r1
    svc #0
""")

prog("movw_movt", "thumb", "r0 = 0x12345678", """
    .syntax unified
    .text
    .thumb
    movw r0, #0x5678
    movt r0, #0x1234
    svc #0
""")

prog("wide_ldr_str", "thumb", "r1 = r0+300, r3 = r2 (via [r1, #2048]), r4 = r0", """
    .syntax unified
    .text
    .thumb
    addw r1, r0, #300
    str r2, [r1, #2048]
    ldr r3, [r1, #2048]
    subw r4, r1, #300
    svc #0
""")

prog("wide_bl", "thumb", "r0 = 42 (long bl across padding)", """
    .syntax unified
    .text
    .thumb
    bl 1f
    svc #0
    .space 300
1:
    movs r0, #42
    bx lr
""")

prog("wide_mul", "thumb", "r2 = 42, r3 = 0, r4:r5 = 42, r6:r7 = 42", """
    .syntax unified
    .text
    .thumb
    movs r0, #7
    movs r1, #6
    movs r2, #0
    mla r2, r0, r1, r2
    mls r3, r0, r1, r2
    umull r4, r5, r0, r1
    smull r6, r7, r0, r1
    svc #0
""")

prog("wide_ldm_stm", "thumb", "r3/r4/r5 = original r0/r1/r2", """
    .syntax unified
    .text
    .thumb
    stmdb sp!, {r0, r1, r2}
    movs r0, #0
    movs r1, #0
    movs r2, #0
    ldmia sp!, {r3, r4, r5}
    svc #0
""")

prog("ldrd_strd", "thumb", "8 bytes copied r0+8 -> r1 (strd post-index)", """
    .syntax unified
    .text
    .thumb
    ldrd r2, r3, [r0, #8]
    strd r2, r3, [r1], #8
    svc #0
""")

prog("arm_sum_loop", "arm", "r0 = 55 (sum 1..10, A32)", """
    .syntax unified
    .text
    .arm
    mov r0, #0
    mov r1, #1
    mov r2, #10
1:
    add r0, r0, r1
    add r1, r1, #1
    cmp r1, r2
    ble 1b
    swi #0
""")

prog("arm_cond_exec", "arm", "r1 = 1, r2 = 0, r3 = 0x40000001 (#5 ror 2)", """
    .syntax unified
    .text
    .arm
    mov r0, #0
    cmp r0, #0
    moveq r1, #1
    movne r2, #2
    add r3, r0, #5, 2
    swi #0
""")

prog("arm_mem_ops", "arm", "r2 loaded pre-index, r0 advanced 4, 2 words copied to r1", """
    .syntax unified
    .text
    .arm
    ldr r2, [r0, #4]!
    str r2, [r1], #4
    ldmia r0, {r4, r5}
    stmia r1, {r4, r5}
    swi #0
""")

prog("arm_mul", "arm", "r0 = 42, r3 = 49, r4:r5 = 42, r6:r7 = -42", """
    .syntax unified
    .text
    .arm
    mov r1, #7
    mov r2, #6
    mul r0, r1, r2
    mov r7, #7
    mla r3, r1, r2, r7
    umull r4, r5, r1, r2
    mvn r2, #5
    smull r6, r7, r1, r2
    swi #0
""")

prog("arm_halfword", "arm", "r2 = 0x80, r3 = 0xFFFFFF80, r4 = 0xFFFF8000", """
    .syntax unified
    .text
    .arm
    ldrh r2, [r0]
    ldrsb r3, [r0]
    ldrsh r4, [r0, #2]
    strh r2, [r1, #2]
    swi #0
""")

prog("arm_clz_mrs", "arm", "r0 = 12, r2 has all NZCV set", """
    .syntax unified
    .text
    .arm
    clz r0, r1
    mov r2, #0
    mvn r2, r2
    msr cpsr_f, r2
    mrs r2, cpsr
    swi #0
""")

prog("interwork", "arm", "r0 = 99 after ARM->Thumb call and return", """
    .syntax unified
    .text
    .arm
    mov r0, #0
    blx 1f
    swi #0
    .align 1
    .thumb
1:
    movs r0, #99
    bx lr
""")

prog("trace_prog", "thumb", "r0 = 3; used for exact trace output check", """
    .syntax unified
    .text
    .thumb
    movs r0, #1
    movs r1, #2
    add r0, r0, r1
    svc #0
""")

prog("fault_prog", "thumb", "loads through r1 (test passes a bad address)", """
    .syntax unified
    .text
    .thumb
    ldr r0, [r1]
    svc #0
""")

prog("wide_cond_branch", "thumb", "r0 = 1 (wide conditional beq taken over padding)", """
    .syntax unified
    .text
    .thumb
    movs r0, #0
    cmp r0, #0
    beq 1f
    movs r0, #99
    .space 300
1:
    movs r0, #1
    svc #0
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
        # ARM bl/blx to labels leave R_ARM_CALL relocations in the object;
        # link (no output segments needed) so the guest bytes are final.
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
        os.path.dirname(os.path.abspath(__file__)), "..", "guest_programs.inc")
    parts = []
    parts.append(
        "/*\n"
        " * Generated by tests/recompiler/tools/gen_programs.py - do not edit.\n"
        " *\n"
        " * Guest test programs for the PSDS recompiler interpreter. Each program\n"
        " * was written as ARMv6K/Thumb assembly and assembled with llvm-mc\n"
        " * (clang 20), so the encodings come from a real assembler. The\n"
        " * disassembly listing below each array is llvm-objdump output for the\n"
        " * same object. Expected results are checked in\n"
        " * tests/recompiler/test_recompiler.cpp.\n"
        " *\n"
        " * Regenerate: python3 tests/recompiler/tools/gen_programs.py\n"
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
    parts.append("/* name table */\n"
                 "struct GuestProgramInfo\n"
                 "{\n"
                 "    const char* name;\n"
                 "    const unsigned char* code;\n"
                 "    unsigned size;\n"
                 "    bool thumb;\n"
                 "};\n\n"
                 "static const GuestProgramInfo kGuestPrograms[] = {\n")
    for name, (isa, _, _) in PROGRAMS.items():
        parts.append('    {"%s", prog_%s, (unsigned)sizeof(prog_%s), %s},\n'
                     % (name, name, name, "true" if isa == "thumb" else "false"))
    parts.append("};\n\n"
                 "static const unsigned kGuestProgramCount =\n"
                 "    (unsigned)(sizeof(kGuestPrograms) / sizeof(kGuestPrograms[0]));\n")
    with open(out, "w") as f:
        f.write("".join(parts))
    total = sum(len(assemble(n, *PROGRAMS[n][:2])[0]) for n in names) if False else 0
    print("wrote %s: %d programs" % (out, len(names)))


if __name__ == "__main__":
    main()
