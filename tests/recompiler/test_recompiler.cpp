/*
 * PSDS recompiler - host tests for the guest CPU foundation.
 * Copyright (C) 2026 BlackBearReloaded
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Proves, on the host, that recompiler/ can decode and execute the guest code
 * a 3DS program actually contains:
 *
 *   1. decoder tests: one pinned llvm-mc-assembled encoding per accepted
 *      instruction form (data processing, multiply, load/store single and
 *      multiple, branches, SWI, conditional execution, Thumb-2 wide forms);
 *   2. guest memory model tests: the 3DS region map, 8/16/32-bit access,
 *      alignment rules and out-of-range faults as values;
 *   3. 37 hand-written guest programs (arithmetic loops, stack frames,
 *      function calls, recursion, memory copy) with known outputs -
 *      see tests/recompiler/guest_programs.inc for the assembled code;
 *   4. trace output: exact per-instruction log lines with pc, decoded form
 *      and operands;
 *   5. failure modes: memory faults, undecoded instructions, coprocessor
 *      use - all halt cleanly with structured reasons.
 *
 * Build and run: make -C tests/recompiler -f Makefile.recompiler run
 * C++17, no exceptions.
 */
#include "decode.h"
#include "interp.h"
#include "ir.h"
#include "mem.h"
#include "trace.h"

#include <cstdio>
#include <cstring>
#include <string>

namespace
{
using namespace psds::recomp;

int failures = 0;
int checks = 0;
int tests = 0;
const char* current = "";

void begin(const char* name)
{
    current = name;
    ++tests;
}

void fail(const char* file, int line, const char* expr)
{
    ++failures;
    std::printf("FAIL %s (%s:%d): %s\n", current, file, line, expr);
}

void fail_value(const char* file, int line, const char* expr, unsigned long long got,
                unsigned long long want)
{
    ++failures;
    std::printf("FAIL %s (%s:%d): %s got 0x%llx want 0x%llx\n", current, file, line, expr,
                got, want);
}

#define CHECK(expr)                                                                                \
    do                                                                                             \
    {                                                                                              \
        ++checks;                                                                                  \
        if (!(expr))                                                                               \
            fail(__FILE__, __LINE__, #expr);                                                       \
    } while (false)

#define CHECK_EQ(got, want)                                                                        \
    do                                                                                             \
    {                                                                                              \
        ++checks;                                                                                  \
        const unsigned long long eq_got = (unsigned long long)(got);                               \
        const unsigned long long eq_want = (unsigned long long)(want);                              \
        if (eq_got != eq_want)                                                                     \
            fail_value(__FILE__, __LINE__, #got " == " #want, eq_got, eq_want);                    \
    } while (false)

// ---------------------------------------------------------------------------
// Shared setup: guest programs are loaded at the 3DS code base, sp at the top
// of the application stack.
// ---------------------------------------------------------------------------
#include "guest_programs.inc"

const uint32_t CODE_BASE = 0x00100000u;
const uint32_t STACK_TOP = 0x08000000u;
const uint32_t HEAP = 0x08000000u;

const GuestProgramInfo& find_prog(const char* name)
{
    for (unsigned i = 0; i < kGuestProgramCount; ++i)
        if (std::strcmp(kGuestPrograms[i].name, name) == 0)
            return kGuestPrograms[i];
    std::printf("FATAL: unknown guest program %s\n", name);
    std::fflush(stdout);
    std::abort();
}

void load(Interpreter& in, const char* name)
{
    const GuestProgramInfo& p = find_prog(name);
    const Fault f = in.mem.load(CODE_BASE, p.code, p.size);
    CHECK(f == Fault::None);
    in.reset(CODE_BASE, STACK_TOP, p.thumb);
}

bool swi_stop(void*, Cpu&, uint32_t) { return false; }
bool swi_continue(void* ctx, Cpu&, uint32_t)
{
    ++*static_cast<unsigned*>(ctx);
    return true;
}

// ---------------------------------------------------------------------------
// 1. Decoder tests (encodings produced by llvm-mc / clang 20).
// ---------------------------------------------------------------------------
void test_decode_arm_data_processing()
{
    begin("decode A32 data processing and operand2");
    // mov r0, #1
    Insn in = decode_arm(0xE3A00001u, 0x1000);
    CHECK(in.op == Op::Mov && in.kind == Kind::DataProc);
    CHECK_EQ(in.rd, 0);
    CHECK_EQ(in.imm, 1u);
    CHECK(in.op2_imm && !in.s && in.cond == Cond::Al);
    CHECK_EQ(in.size, 4);

    // movs r0, r1, lsl r2
    in = decode_arm(0xE1B00211u, 0x1000);
    CHECK(in.op == Op::Mov && in.s);
    CHECK_EQ(in.rd, 0);
    CHECK_EQ(in.rm, 1);
    CHECK_EQ(in.rs, 2);
    CHECK(in.shift_by_reg && in.shift == ShiftType::Lsl);

    // lsr r0, r1, #32 (imm5 = 0)
    in = decode_arm(0xE1A00021u, 0x1000);
    CHECK(in.op == Op::Mov);
    CHECK(in.shift == ShiftType::Lsr && in.shift_imm == 0 && !in.shift_by_reg);

    // rrx r0, r1
    in = decode_arm(0xE1A00061u, 0x1000);
    CHECK(in.shift == ShiftType::Ror && in.shift_imm == 0);

    // add r0, pc, r1, lsl #2
    in = decode_arm(0xE08F0101u, 0x1000);
    CHECK(in.op == Op::Add);
    CHECK_EQ(in.rn, 15);
    CHECK_EQ(in.rm, 1);
    CHECK_EQ(in.shift_imm, 2);
    CHECK(!in.op2_imm);
}

void test_decode_arm_psr_misc()
{
    begin("decode A32 MRS/MSR/CLZ/branches/SWI");
    Insn in = decode_arm(0xE10F0000u, 0x1000); // mrs r0, cpsr
    CHECK(in.op == Op::Mrs && in.kind == Kind::Psr);
    CHECK_EQ(in.rd, 0);

    in = decode_arm(0xE128F000u, 0x1000); // msr cpsr_f, r0
    CHECK(in.op == Op::Msr);
    CHECK_EQ(in.rn, 8); // flags field mask
    CHECK_EQ(in.rm, 0);

    in = decode_arm(0xE32FF010u, 0x1000); // msr cpsr_cxsf, #16
    CHECK(in.op == Op::Msr && in.op2_imm);
    CHECK_EQ(in.rn, 15);
    CHECK_EQ(in.imm, 0x10u);

    in = decode_arm(0xE16F0F11u, 0x1000); // clz r0, r1
    CHECK(in.op == Op::Clz);
    CHECK_EQ(in.rd, 0);
    CHECK_EQ(in.rm, 1);

    in = decode_arm(0xEAFFFFFEu, 0x1C); // b . (self)
    CHECK(in.op == Op::B && in.kind == Kind::Branch);
    CHECK_EQ(in.imm, 0x1Cu);

    in = decode_arm(0xEBFFFFFEu, 0x20); // bl . (self)
    CHECK(in.op == Op::Bl);
    CHECK_EQ(in.imm, 0x20u);

    in = decode_arm(0xE12FFF1Eu, 0x1000); // bx lr
    CHECK(in.op == Op::Bx);
    CHECK_EQ(in.rm, 14);
    CHECK_EQ(in.rs, 0);

    in = decode_arm(0xE12FFF33u, 0x1000); // blx r3
    CHECK(in.op == Op::Bx);
    CHECK_EQ(in.rm, 3);
    CHECK_EQ(in.rs, 1); // link

    in = decode_arm(0xEF001234u, 0x1000); // swi #0x1234
    CHECK(in.op == Op::Swi && in.kind == Kind::Swi);
    CHECK_EQ(in.imm, 0x1234u);

    in = decode_arm(0xEE110F10u, 0x1000); // mrc p15, #0, r0, c1, c0, #0
    CHECK(in.op == Op::Mrc && in.kind == Kind::Coproc);
    CHECK_EQ(in.cp, 15);
    CHECK_EQ(in.rd, 0);
    CHECK_EQ(in.crn, 1);
}

void test_decode_arm_load_store()
{
    begin("decode A32 load/store single/double/multiple");
    Insn in = decode_arm(0xE1D100B2u, 0); // ldrh r0, [r1, #2]
    CHECK(in.op == Op::Ldrh && in.kind == Kind::LdSt);
    CHECK_EQ(in.rd, 0);
    CHECK_EQ(in.rn, 1);
    CHECK_EQ(in.imm, 2u);
    CHECK(in.pre && in.up && !in.w);

    in = decode_arm(0xE0D100B2u, 0); // ldrh r0, [r1], #2 (post)
    CHECK(in.op == Op::Ldrh && !in.pre && in.w);

    in = decode_arm(0xE1B100D2u, 0); // ldrsb r0, [r1, r2]!
    CHECK(in.op == Op::Ldrsb && in.reg_offset);
    CHECK_EQ(in.rm, 2);
    CHECK(in.pre && in.w && in.up);

    in = decode_arm(0xE17100F2u, 0); // ldrsh r0, [r1, #-2]!
    CHECK(in.op == Op::Ldrsh);
    CHECK(!in.up && in.w);

    in = decode_arm(0xE1C10FBFu, 0); // strh r0, [r1, #255]
    CHECK(in.op == Op::Strh);
    CHECK_EQ(in.imm, 255u);

    in = decode_arm(0xE1C200D8u, 0); // ldrd r0, r1, [r2, #8]
    CHECK(in.op == Op::Ldrd);
    CHECK_EQ(in.rd, 0);
    CHECK_EQ(in.rdhi, 1);
    CHECK_EQ(in.rn, 2);
    CHECK_EQ(in.imm, 8u);

    in = decode_arm(0xE0C200F4u, 0); // strd r0, r1, [r2], #4
    CHECK(in.op == Op::Strd && !in.pre && in.w);
    CHECK_EQ(in.imm, 4u);

    in = decode_arm(0xE59F0004u, 0); // ldr r0, [pc, #4]
    CHECK(in.op == Op::Ldr && in.rn == 15 && in.imm == 4);

    in = decode_arm(0xE8BD400Fu, 0); // pop {r0-r3, lr} == ldmia sp!, {...}
    CHECK(in.op == Op::Ldm && in.kind == Kind::LdStMulti);
    CHECK_EQ(in.rn, 13);
    CHECK(in.w && in.addr_mode == AddrMode::Ia);
    CHECK_EQ(in.reglist, 0x400Fu);
}

void test_decode_arm_multiply()
{
    begin("decode A32 multiply family");
    Insn in = decode_arm(0xE0020493u, 0); // mul r2, r3, r4
    CHECK(in.op == Op::Mul && in.kind == Kind::Mul);
    CHECK_EQ(in.rd, 2);
    CHECK_EQ(in.rn, 3);
    CHECK_EQ(in.rm, 4);

    in = decode_arm(0xE0225493u, 0); // mla r2, r3, r4, r5
    CHECK(in.op == Op::Mla);
    CHECK_EQ(in.rd, 2);
    CHECK_EQ(in.rn, 3);
    CHECK_EQ(in.rm, 4);
    CHECK_EQ(in.rs, 5);

    in = decode_arm(0xE0810392u, 0); // umull r0, r1, r2, r3
    CHECK(in.op == Op::UMull);
    CHECK_EQ(in.rd, 0);
    CHECK_EQ(in.rdhi, 1);
    CHECK_EQ(in.rn, 2);
    CHECK_EQ(in.rm, 3);

    in = decode_arm(0xE0A10392u, 0); // umlal
    CHECK(in.op == Op::UMlal);
    in = decode_arm(0xE0C10392u, 0); // smull
    CHECK(in.op == Op::SMull);
    in = decode_arm(0xE0E10392u, 0); // smlal
    CHECK(in.op == Op::SMlal);
}

void test_decode_thumb_16()
{
    begin("decode Thumb-16 instruction forms");
    Insn in = decode_thumb(0x2001, 0, 0); // movs r0, #1
    CHECK(in.op == Op::Mov && in.s && in.two_op && in.op2_imm);
    CHECK_EQ(in.rd, 0);
    CHECK_EQ(in.imm, 1u);
    CHECK_EQ(in.size, 2);

    in = decode_thumb(0x07C8, 0, 0); // lsls r0, r1, #31
    CHECK(in.op == Op::Lsl && in.s);
    CHECK_EQ(in.shift_imm, 31);

    in = decode_thumb(0x1008, 0, 0); // asrs r2, r3, #32 (imm5 = 0)
    CHECK(in.op == Op::Asr && in.shift_imm == 0);

    in = decode_thumb(0x43C8, 0, 0); // mvns r0, r1
    CHECK(in.op == Op::Mvn && in.two_op);
    CHECK_EQ(in.rd, 0);
    CHECK_EQ(in.rm, 1);

    in = decode_thumb(0x4248, 0, 0); // negs r0, r1 == rsb r0, r1, #0
    CHECK(in.op == Op::Rsb && in.op2_imm && in.imm == 0);
    CHECK_EQ(in.rd, 0);
    CHECK_EQ(in.rn, 1);

    in = decode_thumb(0xB503, 0, 0); // push {r0, r1, lr}
    CHECK(in.op == Op::Stm && in.addr_mode == AddrMode::Db && in.rn == 13 && in.w);
    CHECK_EQ(in.reglist, 0x4003u);

    in = decode_thumb(0xBD03, 0, 0); // pop {r0, r1, pc}
    CHECK(in.op == Op::Ldm && in.addr_mode == AddrMode::Ia);
    CHECK_EQ(in.reglist, 0x8003u);

    in = decode_thumb(0x4718, 0, 0); // bx r3
    CHECK(in.op == Op::Bx && in.rm == 3 && in.rs == 0);
    in = decode_thumb(0x4798, 0, 0); // blx r3
    CHECK(in.op == Op::Bx && in.rm == 3 && in.rs == 1);

    in = decode_thumb(0x4802, 0, 0); // ldr r0, [pc, #8]
    CHECK(in.op == Op::Ldr && in.rn == 15 && in.imm == 8);

    in = decode_thumb(0xA101, 0, 0); // adr r1, #4
    CHECK(in.op == Op::Adr && in.rn == 15 && in.imm == 4 && in.up);

    in = decode_thumb(0xB084, 0, 0); // sub sp, #16
    CHECK(in.op == Op::Sub && in.rd == 13 && in.rn == 13 && in.imm == 16);

    in = decode_thumb(0xDF01, 0, 0); // svc #1
    CHECK(in.op == Op::Swi && in.imm == 1);

    in = decode_thumb(0xE00C, 0, 0); // b +0x18
    CHECK(in.op == Op::B);
    CHECK_EQ(in.imm, 4u + 0x18u);

    in = decode_thumb(0xD011, 0, 0x2); // beq +0x22
    CHECK(in.op == Op::B && in.cond == Cond::Eq);
    CHECK_EQ(in.imm, 0x2u + 4u + 0x22u);
}

void test_decode_thumb_it_cbz()
{
    begin("decode Thumb IT/NOP/CBZ");
    Insn in = decode_thumb(0xBF00, 0, 0); // nop
    CHECK(in.op == Op::Nop && in.kind == Kind::Hint);

    in = decode_thumb(0xBF03, 0, 0); // ittte eq (4 slots)
    CHECK(in.op == Op::It);
    CHECK_EQ(in.imm & 0xFu, 3u);
    CHECK_EQ((in.imm >> 4) & 0xFu, 0u);

    in = decode_thumb(0xBF08, 0, 0); // it eq (1 slot)
    CHECK(in.op == Op::It);
    CHECK_EQ(in.imm & 0xFu, 8u);

    in = decode_thumb(0xB391, 0, 0); // cbz r1, +100
    CHECK(in.op == Op::Cbz && in.kind == Kind::Branch);
    CHECK_EQ(in.rm, 1);
    CHECK_EQ(in.imm, 4u + 100u);

    in = decode_thumb(0xBB8A, 0, 0); // cbnz r2, +98
    CHECK(in.op == Op::Cbnz);
    CHECK_EQ(in.rm, 2);
    CHECK_EQ(in.imm, 4u + 98u);
}

void test_decode_thumb32()
{
    begin("decode Thumb-2 wide forms");
    CHECK(thumb32_prefix(0xF241));
    CHECK(thumb32_prefix(0xE9D2));
    CHECK(!thumb32_prefix(0x2001));

    Insn in = decode_thumb(0xF241, 0x2034, 0); // movw r0, #0x1234
    CHECK(in.op == Op::Mov && in.op2_imm && in.size == 4);
    CHECK_EQ(in.imm, 0x1234u);
    CHECK_EQ(in.rd, 0);

    in = decode_thumb(0xF2C5, 0x6078, 0); // movt r0, #0x5678
    CHECK(in.op == Op::Movt);
    CHECK_EQ(in.imm, 0x5678u);

    in = decode_thumb(0xF204, 0x132C, 0); // addw r3, r4, #300
    CHECK(in.op == Op::Add && in.op2_imm);
    CHECK_EQ(in.rd, 3);
    CHECK_EQ(in.rn, 4);
    CHECK_EQ(in.imm, 300u);

    in = decode_thumb(0xF2A4, 0x132C, 0); // subw r3, r4, #300
    CHECK(in.op == Op::Sub);
    CHECK_EQ(in.imm, 300u);

    in = decode_thumb(0xF04F, 0x7080, 0); // mov.w r0, #0x1000000
    CHECK(in.op == Op::Mov && in.op2_imm);
    CHECK_EQ(in.imm, 0x1000000u);

    in = decode_thumb(0xF1B0, 0x4F7F, 0); // cmp.w r0, #0xff000000
    CHECK(in.op == Op::Cmp);
    CHECK_EQ(in.rn, 0);
    CHECK_EQ(in.imm, 0xFF000000u);

    in = decode_thumb(0xF8D6, 0x5FFF, 0); // ldr.w r5, [r6, #4095]
    CHECK(in.op == Op::Ldr && in.kind == Kind::LdSt);
    CHECK_EQ(in.rd, 5);
    CHECK_EQ(in.rn, 6);
    CHECK_EQ(in.imm, 4095u);

    in = decode_thumb(0xF841, 0x0D07, 0); // str.w r0, [r1, #-7]!
    CHECK(in.op == Op::Str);
    CHECK(!in.up && in.pre && in.w);
    CHECK_EQ(in.imm, 7u);

    in = decode_thumb(0xF851, 0x0B04, 0); // ldr.w r0, [r1], #4
    CHECK(in.op == Op::Ldr && !in.pre && in.w && in.up);
    CHECK_EQ(in.imm, 4u);

    in = decode_thumb(0xE9D2, 0x0102, 0); // ldrd r0, r1, [r2, #8]
    CHECK(in.op == Op::Ldrd);
    CHECK_EQ(in.rd, 0);
    CHECK_EQ(in.rdhi, 1);
    CHECK_EQ(in.rn, 2);
    CHECK_EQ(in.imm, 8u);

    in = decode_thumb(0xFB03, 0xF204, 0); // mul r2, r3, r4
    CHECK(in.op == Op::Mul && in.kind == Kind::Mul);
    CHECK_EQ(in.rd, 2);
    CHECK_EQ(in.rn, 3);
    CHECK_EQ(in.rm, 4);

    in = decode_thumb(0xFB01, 0x3002, 0); // mla r0, r1, r2, r3
    CHECK(in.op == Op::Mla);
    CHECK_EQ(in.rd, 0);
    CHECK_EQ(in.rn, 1);
    CHECK_EQ(in.rm, 2);
    CHECK_EQ(in.rs, 3);

    in = decode_thumb(0xFB01, 0x3012, 0); // mls r0, r1, r2, r3
    CHECK(in.op == Op::Mls);
    CHECK_EQ(in.rs, 3);

    in = decode_thumb(0xFBA2, 0x0103, 0); // umull r0, r1, r2, r3
    CHECK(in.op == Op::UMull);
    CHECK_EQ(in.rd, 0);
    CHECK_EQ(in.rdhi, 1);
    CHECK_EQ(in.rn, 2);
    CHECK_EQ(in.rm, 3);

    in = decode_thumb(0xE892, 0x813F, 0); // ldmia.w r2, {r0-r5, r8, pc}
    CHECK(in.op == Op::Ldm && in.addr_mode == AddrMode::Ia);
    CHECK_EQ(in.rn, 2);
    CHECK_EQ(in.reglist, 0x813Fu);

    in = decode_thumb(0xE92D, 0x400F, 0); // push.w {r0-r3, lr}
    CHECK(in.op == Op::Stm && in.addr_mode == AddrMode::Db);
    CHECK_EQ(in.rn, 13);
    CHECK_EQ(in.reglist, 0x400Fu);
}

void test_decode_thumb32_branches()
{
    begin("decode Thumb-2 wide branches (J-bit rules)");
    // beq.w at 0x2 with offset +300 (S=0, hw2 J bits 0/0)
    Insn in = decode_thumb(0xF000, 0x8096, 0x2);
    CHECK(in.op == Op::B && in.kind == Kind::Branch);
    CHECK(in.cond == Cond::Eq);
    CHECK_EQ(in.imm, 0x132u);

    // beq.w at 0x136 with offset +0x40038 (J1=1, J2=0)
    in = decode_thumb(0xF000, 0xA01C, 0x136);
    CHECK_EQ(in.imm, 0x40172u);

    // beq.w at 0x402a4 with offset -0x134 (S=1, J1=J2=1)
    in = decode_thumb(0xF43F, 0xAF66, 0x402A4);
    CHECK_EQ(in.imm, 0x40174u);

    // b.w at 0xe with offset +0x16 (T4, I1/I2 = NOT(J^S))
    in = decode_thumb(0xF000, 0xB80B, 0xE);
    CHECK(in.op == Op::B && in.cond == Cond::Al);
    CHECK_EQ(in.imm, 0x28u);

    // bl at 0x2c with offset -8
    in = decode_thumb(0xF7FF, 0xFFFC, 0x2C);
    CHECK(in.op == Op::Bl);
    CHECK_EQ(in.imm, 0x28u);

    // blx at 0x30 with offset -4 (target word aligned)
    in = decode_thumb(0xF7FF, 0xEFFE, 0x30);
    CHECK(in.op == Op::BlxImm);
    CHECK_EQ(in.imm, 0x30u);
}

void test_expand_immediates()
{
    begin("expanded immediates (A32 rotate / T32 modified)");
    uint32_t carry = 0;
    CHECK_EQ(expand_imm_arm(0x001u, &carry, 0), 1u);
    CHECK_EQ(carry, 0u);
    CHECK_EQ(expand_imm_arm(0xF13u, &carry, 0), 0x4Cu); // ror(0x13, 30)
    CHECK_EQ(carry, 0u);                                // bit31 clear
    CHECK_EQ(expand_imm_arm(0x101u, &carry, 0), 0x40000000u);
    CHECK_EQ(carry, 0u); // bit31 clear
    CHECK_EQ(expand_imm_arm(0x102u, &carry, 0), 0x80000000u);
    CHECK_EQ(carry, 1u); // bit31 set

    CHECK_EQ(expand_imm_thumb(0x0FFu, &carry, 0), 0xFFu);      // imm8
    CHECK_EQ(expand_imm_thumb(0x780u, &carry, 0), 0x1000000u); // ror 15
    CHECK_EQ(expand_imm_thumb(0x47Fu, &carry, 0), 0xFF000000u);
    CHECK_EQ(expand_imm_thumb(0x380u, &carry, 0), 0x80808080u); // replicate
    CHECK_EQ(expand_imm_thumb(0x180u, &carry, 0), 0x00008080u);
    CHECK_EQ(expand_imm_thumb(0x880u, &carry, 0), 0x400000u); // i=1, rot5=17
    CHECK_EQ(expand_imm_thumb(0x407u, &carry, 0), 0x87000000u); // '1':0x07 ror 8
    CHECK_EQ(expand_imm_thumb(0x47Fu, &carry, 0), 0xFF000000u); // '1':0x7F ror 8
}

void test_format_insn()
{
    begin("IR disassembly formatting");
    char buf[96];
    format_insn(decode_arm(0xE3A00001u, 0), buf, sizeof(buf));
    CHECK(std::strcmp(buf, "mov r0, #0x1") == 0);
    format_insn(decode_arm(0xE1D100B2u, 0), buf, sizeof(buf));
    CHECK(std::strcmp(buf, "ldrh r0, [r1, #0x2]") == 0);
    format_insn(decode_arm(0xE8BD400Fu, 0), buf, sizeof(buf));
    CHECK(std::strcmp(buf, "ldmia sp!, {r0, r1, r2, r3, lr}") == 0);
    format_insn(decode_arm(0x02810001u, 0), buf, sizeof(buf)); // addeq r0, r1, #1
    CHECK(std::strcmp(buf, "addeq r0, r1, #0x1") == 0);
    format_insn(decode_thumb(0xB503, 0, 0), buf, sizeof(buf));
    CHECK(std::strcmp(buf, "stmdb sp!, {r0, r1, lr}") == 0);
    format_insn(decode_thumb(0xF841, 0x0D07, 0), buf, sizeof(buf));
    CHECK(std::strcmp(buf, "str r0, [r1, #-0x7]!") == 0);
    format_insn(decode_thumb(0xF7FF, 0xFFFC, 0x2C), buf, sizeof(buf));
    CHECK(std::strcmp(buf, "bl 0x00000028") == 0);
}

// ---------------------------------------------------------------------------
// 2. Guest memory model tests.
// ---------------------------------------------------------------------------
void test_memory_regions()
{
    begin("guest memory: 3DS region map");
    GuestMemory mem;
    CHECK(mem.region(0x00000000u) == RegionKind::Guard);
    CHECK(mem.region(0x000FFFFFu) == RegionKind::Guard);
    CHECK(mem.region(0x00100000u) == RegionKind::Code);
    CHECK(mem.region(0x07F00000u) == RegionKind::Stack);
    CHECK(mem.region(0x07FFFFFFu) == RegionKind::Stack);
    CHECK(mem.region(0x08000000u) == RegionKind::Heap);
    CHECK(mem.region(0x14000000u) == RegionKind::Linear);
    CHECK(mem.region(0x1EC00000u) == RegionKind::Io);
    CHECK(mem.region(0x1F000000u) == RegionKind::Vram);
    CHECK(mem.region(0x1FF00000u) == RegionKind::Dsp);
    CHECK(mem.region(0x1FF80000u) == RegionKind::Shared);
    CHECK(mem.region(0x20000000u) == RegionKind::Unmapped);
    CHECK(mem.region(0x12345678u) == RegionKind::Unmapped);
    CHECK(GuestMemory::is_mapped(0x08000000u, 16));
    CHECK(!GuestMemory::is_mapped(0x087FFFFFu, 16));
    CHECK(!GuestMemory::is_mapped(0x0u, 4));
}

void test_memory_access_widths()
{
    begin("guest memory: 8/16/32-bit read/write");
    GuestMemory mem;
    CHECK(mem.write32(HEAP + 0x100, 0x12345678u).ok);
    CHECK_EQ(mem.read32(HEAP + 0x100).value, 0x12345678u);
    CHECK_EQ(mem.read16(HEAP + 0x100).value, 0x5678u);
    CHECK_EQ(mem.read16(HEAP + 0x102).value, 0x1234u);
    CHECK_EQ(mem.read8(HEAP + 0x103).value, 0x12u);
    mem.write8(HEAP + 0x100, 0xAB);
    CHECK_EQ(mem.read32(HEAP + 0x100).value, 0x123456ABu);
    mem.write16(HEAP + 0x102, 0xBEEF);
    CHECK_EQ(mem.read32(HEAP + 0x100).value, 0xBEEF56ABu);
}

void test_memory_faults()
{
    begin("guest memory: faults are values, not crashes");
    GuestMemory mem;
    MemResult r = mem.read32(0x00000000u);
    CHECK(!r.ok && r.fault == Fault::Unmapped && r.value == 0);
    CHECK_EQ(r.addr, 0u);

    r = mem.read32(0x20000000u); // just past the map
    CHECK(!r.ok && r.fault == Fault::Unmapped);

    r = mem.read16(HEAP + 1); // odd halfword
    CHECK(!r.ok && r.fault == Fault::Misaligned);

    r = mem.read32(HEAP + 2); // unaligned word
    CHECK(!r.ok && r.fault == Fault::Misaligned);

    r = mem.write32(0x00100000u, 1); // code region is read-only
    CHECK(!r.ok && r.fault == Fault::ReadOnly);

    r = mem.read32(HEAP + 0x800000u); // just past the heap
    CHECK(!r.ok && r.fault == Fault::Unmapped);

    r = mem.read32(0x07EFFFFCu); // just below the stack region
    CHECK(!r.ok && r.fault == Fault::Unmapped);

    r = mem.write8(0x12345678u, 0); // unmapped write
    CHECK(!r.ok && r.fault == Fault::Unmapped);

    // The host loader may write the code region.
    const uint32_t code[2] = {0xE1A00000u, 0xEF000000u};
    CHECK(mem.load(0x00100000u, code, sizeof(code)) == Fault::None);
    CHECK_EQ(mem.read32(0x00100000u).value, 0xE1A00000u);
    CHECK(mem.load(0x00000000u, code, 4) == Fault::Unmapped);
    CHECK(mem.load(0x004FFFF8u, code, 16) == Fault::Unmapped); // past the code region

    CHECK(mem.write32(HEAP + 0x300, 5).ok);
    CHECK(mem.faults() >= 8);
    CHECK(mem.reads() >= 1);
    CHECK(mem.writes() >= 1);
}

// ---------------------------------------------------------------------------
// 3. Guest programs (hand-written, assembled by llvm-mc).
// ---------------------------------------------------------------------------
void test_arithmetic_programs()
{
    {
        begin("prog sum_loop: sum 1..10 = 55");
        Interpreter in;
        load(in, "sum_loop");
        RunResult r = in.run(10000);
        CHECK(r.halt == Halt::Swi);
        CHECK_EQ(in.cpu.r[0], 55u);
    }
    {
        begin("prog fib_iter: fib(10) = 55");
        Interpreter in;
        load(in, "fib_iter");
        CHECK(in.run(10000).halt == Halt::Swi);
        CHECK_EQ(in.cpu.r[0], 55u);
    }
    {
        begin("prog mul_loop: 3*7 = 21");
        Interpreter in;
        load(in, "mul_loop");
        CHECK(in.run(10000).halt == Halt::Swi);
        CHECK_EQ(in.cpu.r[0], 21u);
    }
    {
        begin("prog adc_chain: 0xFFFFFFFF + 1");
        Interpreter in;
        load(in, "adc_chain");
        CHECK(in.run(10000).halt == Halt::Swi);
        CHECK_EQ(in.cpu.r[0], 0u);
        CHECK_EQ(in.cpu.r[1], 1u);
    }
    {
        begin("prog neg_op: 0 - 7");
        Interpreter in;
        load(in, "neg_op");
        CHECK(in.run(10000).halt == Halt::Swi);
        CHECK_EQ(in.cpu.r[0], 0xFFFFFFF9u);
    }
    {
        begin("prog alu_ops: and/orr/eor/bic/mul");
        Interpreter in;
        load(in, "alu_ops");
        CHECK(in.run(10000).halt == Halt::Swi);
        CHECK_EQ(in.cpu.r[2], 0xFFu);
        CHECK_EQ(in.cpu.r[3], 0xF0u);
        CHECK_EQ(in.cpu.r[4], 0u);
        CHECK_EQ(in.cpu.r[5], 42u);
    }
    {
        begin("prog shift_flags: lsl/lsr/asr and flags");
        Interpreter in;
        load(in, "shift_flags");
        CHECK(in.run(10000).halt == Halt::Swi);
        CHECK_EQ(in.cpu.r[0], 0x80000000u);
        CHECK_EQ(in.cpu.r[1], 1u);
        CHECK_EQ(in.cpu.r[2], 0xFFFFFFFFu);
        CHECK(in.cpu.flag_n()); // asrs of a negative value left N set
    }
    {
        begin("prog movw_movt: build 0x12345678");
        Interpreter in;
        load(in, "movw_movt");
        CHECK(in.run(10000).halt == Halt::Swi);
        CHECK_EQ(in.cpu.r[0], 0x12345678u);
    }
    {
        begin("prog cond_pred: taken/not-taken conditions");
        Interpreter in;
        load(in, "cond_pred");
        CHECK(in.run(10000).halt == Halt::Swi);
        CHECK_EQ(in.cpu.r[0], 3u);
    }
    {
        begin("prog cbz_loop: counted loop with cbz");
        Interpreter in;
        load(in, "cbz_loop");
        CHECK(in.run(10000).halt == Halt::Swi);
        CHECK_EQ(in.cpu.r[0], 3u);
        CHECK_EQ(in.cpu.r[1], 0u);
    }
    {
        begin("prog it_block: IT predication");
        Interpreter in;
        load(in, "it_block");
        CHECK(in.run(10000).halt == Halt::Swi);
        CHECK_EQ(in.cpu.r[0], 15u);
    }
    {
        begin("prog arm_sum_loop: sum 1..10 in A32");
        Interpreter in;
        load(in, "arm_sum_loop");
        CHECK(in.run(10000).halt == Halt::Swi);
        CHECK_EQ(in.cpu.r[0], 55u);
    }
    {
        begin("prog arm_cond_exec: A32 conditional execution");
        Interpreter in;
        load(in, "arm_cond_exec");
        CHECK(in.run(10000).halt == Halt::Swi);
        CHECK_EQ(in.cpu.r[1], 1u);
        CHECK_EQ(in.cpu.r[2], 0u);
        // Encoding e2803105 = add r3,r0,#5,ror #2 → 0x40000001
        // (llvm-objdump: #1073741825). The gen_programs comment that
        // once said 0x50000000 was wrong for rotate=2.
        CHECK_EQ(in.cpu.r[3], 0x40000001u);
    }
}

void test_stack_and_call_programs()
{
    {
        begin("prog push_pop: stack round trip, sp restored");
        Interpreter in;
        load(in, "push_pop");
        CHECK(in.run(10000).halt == Halt::Swi);
        CHECK_EQ(in.cpu.r[2], 5u);
        CHECK_EQ(in.cpu.r[3], 7u);
        CHECK_EQ(in.cpu.r[13], STACK_TOP);
    }
    {
        begin("prog fn_call: bl/bx lr (double 3 = 6)");
        Interpreter in;
        load(in, "fn_call");
        in.cpu.r[0] = 3;
        CHECK(in.run(10000).halt == Halt::Swi);
        CHECK_EQ(in.cpu.r[0], 6u);
    }
    {
        begin("prog nested_calls: (3+4)*2 = 14 via frames");
        Interpreter in;
        load(in, "nested_calls");
        in.cpu.r[0] = 3;
        in.cpu.r[1] = 4;
        CHECK(in.run(10000).halt == Halt::Swi);
        CHECK_EQ(in.cpu.r[0], 14u);
        CHECK_EQ(in.cpu.r[13], STACK_TOP);
    }
    {
        begin("prog fib_rec: recursive fib(10) = 55 on stack frames");
        Interpreter in;
        load(in, "fib_rec");
        CHECK(in.run(100000).halt == Halt::Swi);
        CHECK_EQ(in.cpu.r[0], 55u);
        CHECK_EQ(in.cpu.r[13], STACK_TOP);
    }
    {
        begin("prog wide_ldm_stm: push.w/lm.w round trip");
        Interpreter in;
        load(in, "wide_ldm_stm");
        in.cpu.r[0] = 0x11111111u;
        in.cpu.r[1] = 0x22222222u;
        in.cpu.r[2] = 0x33333333u;
        CHECK(in.run(10000).halt == Halt::Swi);
        CHECK_EQ(in.cpu.r[3], 0x11111111u);
        CHECK_EQ(in.cpu.r[4], 0x22222222u);
        CHECK_EQ(in.cpu.r[5], 0x33333333u);
        CHECK_EQ(in.cpu.r[13], STACK_TOP);
    }
    {
        begin("prog sp_ops: sp-relative access");
        Interpreter in;
        load(in, "sp_ops");
        in.cpu.r[0] = 0x55;
        CHECK(in.run(10000).halt == Halt::Swi);
        CHECK_EQ(in.cpu.r[1], 0x55u);
        CHECK_EQ(in.cpu.r[2], STACK_TOP + 8);
        CHECK_EQ(in.cpu.r[13], STACK_TOP - 16);
        CHECK_EQ(in.mem.read32(STACK_TOP + 4).value, 0x55u);
    }
    {
        begin("prog wide_bl: long bl across 300 bytes");
        Interpreter in;
        load(in, "wide_bl");
        CHECK(in.run(10000).halt == Halt::Swi);
        CHECK_EQ(in.cpu.r[0], 42u);
    }
    {
        begin("prog interwork: A32 calls Thumb via blx, returns via bx lr");
        Interpreter in;
        load(in, "interwork");
        CHECK(in.run(10000).halt == Halt::Swi);
        CHECK_EQ(in.cpu.r[0], 99u);
        CHECK(!in.cpu.thumb()); // back in ARM state at the svc
    }
}

void test_memory_programs()
{
    {
        begin("prog memcpy_words: 4 words copied through ldr/str");
        Interpreter in;
        load(in, "memcpy_words");
        const uint32_t src = HEAP;
        const uint32_t dst = HEAP + 0x100;
        for (unsigned i = 0; i < 4; ++i)
            in.mem.write32(src + 4 * i, 0xA0000001u + i);
        in.cpu.r[0] = src;
        in.cpu.r[1] = dst;
        in.cpu.r[2] = 4;
        CHECK(in.run(10000).halt == Halt::Swi);
        for (unsigned i = 0; i < 4; ++i)
            CHECK_EQ(in.mem.read32(dst + 4 * i).value, 0xA0000001u + i);
        CHECK_EQ(in.cpu.r[3], 16u);
    }
    {
        begin("prog memset_bytes: 8 bytes written");
        Interpreter in;
        load(in, "memset_bytes");
        in.cpu.r[0] = 0xAB;
        in.cpu.r[1] = HEAP + 0x200;
        CHECK(in.run(10000).halt == Halt::Swi);
        for (unsigned i = 0; i < 8; ++i)
            CHECK_EQ(in.mem.read8(HEAP + 0x200 + i).value, 0xABu);
        CHECK_EQ(in.cpu.r[1], HEAP + 0x208);
    }
    {
        begin("prog ldm_stm_copy: block copy with writeback");
        Interpreter in;
        load(in, "ldm_stm_copy");
        const uint32_t src = HEAP;
        const uint32_t dst = HEAP + 0x100;
        for (unsigned i = 0; i < 3; ++i)
            in.mem.write32(src + 4 * i, 0xB1000000u + i);
        in.cpu.r[0] = src;
        in.cpu.r[1] = dst;
        CHECK(in.run(10000).halt == Halt::Swi);
        for (unsigned i = 0; i < 3; ++i)
            CHECK_EQ(in.mem.read32(dst + 4 * i).value, 0xB1000000u + i);
        CHECK_EQ(in.cpu.r[0], src + 12);
        CHECK_EQ(in.cpu.r[1], dst + 12);
    }
    {
        begin("prog signed_loads: ldrsb/ldrb/ldrsh/ldrh");
        Interpreter in;
        load(in, "signed_loads");
        in.mem.write32(HEAP, 0x00008080u); // bytes 0x80, 0x80 at +0/+1
        in.mem.write16(HEAP + 2, 0x8000u);
        in.cpu.r[1] = HEAP;
        CHECK(in.run(10000).halt == Halt::Swi);
        CHECK_EQ(in.cpu.r[0], 0xFFFFFF80u);
        CHECK_EQ(in.cpu.r[2], 0x80u);
        CHECK_EQ(in.cpu.r[3], 0xFFFF8000u);
        CHECK_EQ(in.cpu.r[4], 0x8000u);
    }
    {
        begin("prog post_pre_index: post-indexed ldr, pre-indexed str");
        Interpreter in;
        load(in, "post_pre_index");
        in.mem.write32(HEAP, 0x11223344u);
        in.cpu.r[1] = HEAP;
        in.cpu.r[2] = HEAP + 0x100;
        CHECK(in.run(10000).halt == Halt::Swi);
        CHECK_EQ(in.cpu.r[0], 0x11223344u);
        CHECK_EQ(in.cpu.r[1], HEAP + 4);
        CHECK_EQ(in.cpu.r[2], HEAP + 0x104);
        CHECK_EQ(in.mem.read32(HEAP + 0x104).value, 0x11223344u);
    }
    {
        begin("prog literal_adr: pc literal load and adr");
        Interpreter in;
        load(in, "literal_adr");
        CHECK(in.run(10000).halt == Halt::Swi);
        CHECK_EQ(in.cpu.r[0], 0x12345678u);
        CHECK_EQ(in.cpu.r[1], CODE_BASE + 8);
    }
    {
        begin("prog wide_ldr_str: addw/subw with wide ldr/str");
        Interpreter in;
        load(in, "wide_ldr_str");
        in.cpu.r[0] = HEAP;
        in.cpu.r[2] = 0xCAFEBABEu;
        CHECK(in.run(10000).halt == Halt::Swi);
        CHECK_EQ(in.cpu.r[1], HEAP + 300);
        CHECK_EQ(in.cpu.r[3], 0xCAFEBABEu);
        CHECK_EQ(in.cpu.r[4], HEAP);
        CHECK_EQ(in.mem.read32(HEAP + 300 + 2048).value, 0xCAFEBABEu);
    }
    {
        begin("prog ldrd_strd: doubleword copy");
        Interpreter in;
        load(in, "ldrd_strd");
        in.mem.write32(HEAP + 8, 0xAAAA0001u);
        in.mem.write32(HEAP + 12, 0xBBBB0002u);
        in.cpu.r[0] = HEAP;
        in.cpu.r[1] = HEAP + 0x100;
        CHECK(in.run(10000).halt == Halt::Swi);
        CHECK_EQ(in.cpu.r[2], 0xAAAA0001u);
        CHECK_EQ(in.cpu.r[3], 0xBBBB0002u);
        CHECK_EQ(in.mem.read32(HEAP + 0x100).value, 0xAAAA0001u);
        CHECK_EQ(in.mem.read32(HEAP + 0x104).value, 0xBBBB0002u);
        CHECK_EQ(in.cpu.r[1], HEAP + 0x108);
    }
    {
        begin("prog arm_mem_ops: A32 pre/post indexing and ldm/stm");
        Interpreter in;
        load(in, "arm_mem_ops");
        in.mem.write32(HEAP + 4, 0x100u);
        in.mem.write32(HEAP + 8, 0x200u);
        in.cpu.r[0] = HEAP;
        in.cpu.r[1] = HEAP + 0x100;
        CHECK(in.run(10000).halt == Halt::Swi);
        CHECK_EQ(in.cpu.r[2], 0x100u);
        CHECK_EQ(in.cpu.r[0], HEAP + 4);
        CHECK_EQ(in.cpu.r[4], 0x100u);
        CHECK_EQ(in.cpu.r[5], 0x200u);
        CHECK_EQ(in.cpu.r[1], HEAP + 0x104);
        CHECK_EQ(in.mem.read32(HEAP + 0x100).value, 0x100u);
        CHECK_EQ(in.mem.read32(HEAP + 0x104).value, 0x100u);
        CHECK_EQ(in.mem.read32(HEAP + 0x108).value, 0x200u);
    }
    {
        begin("prog arm_halfword: A32 halfword and signed loads");
        Interpreter in;
        load(in, "arm_halfword");
        in.mem.write32(HEAP, 0x00000080u); // byte 0x80 at +0
        in.mem.write16(HEAP + 2, 0x8000u); // halfword 0x8000 at +2
        in.cpu.r[0] = HEAP;
        in.cpu.r[1] = HEAP + 0x100;
        CHECK(in.run(10000).halt == Halt::Swi);
        CHECK_EQ(in.cpu.r[2], 0x80u);
        CHECK_EQ(in.cpu.r[3], 0xFFFFFF80u);
        CHECK_EQ(in.cpu.r[4], 0xFFFF8000u);
        CHECK_EQ(in.mem.read16(HEAP + 0x102).value, 0x80u);
    }
}

void test_multiply_programs()
{
    {
        begin("prog wide_mul: mla/mls/umull/smull");
        Interpreter in;
        load(in, "wide_mul");
        CHECK(in.run(10000).halt == Halt::Swi);
        CHECK_EQ(in.cpu.r[2], 42u);
        CHECK_EQ(in.cpu.r[3], 0u);
        CHECK_EQ(in.cpu.r[4], 42u);
        CHECK_EQ(in.cpu.r[5], 0u);
        CHECK_EQ(in.cpu.r[6], 42u);
        CHECK_EQ(in.cpu.r[7], 0u);
    }
    {
        begin("prog arm_mul: A32 mul/mla/umull/smull");
        Interpreter in;
        load(in, "arm_mul");
        CHECK(in.run(10000).halt == Halt::Swi);
        CHECK_EQ(in.cpu.r[0], 42u);
        CHECK_EQ(in.cpu.r[3], 49u);
        CHECK_EQ(in.cpu.r[4], 42u);
        CHECK_EQ(in.cpu.r[5], 0u);
        CHECK_EQ(in.cpu.r[6], 0xFFFFFFD6u); // -42
        CHECK_EQ(in.cpu.r[7], 0xFFFFFFFFu);
    }
    {
        begin("prog arm_clz_mrs: clz plus MRS/MSR flags");
        Interpreter in;
        load(in, "arm_clz_mrs");
        in.cpu.r[1] = 0x00080000u;
        CHECK(in.run(10000).halt == Halt::Swi);
        CHECK_EQ(in.cpu.r[0], 12u);
        CHECK_EQ(in.cpu.r[2] & 0xF0000000u, 0xF0000000u);
    }
}

void test_wide_cond_branch_program()
{
    begin("prog wide_cond_branch: B T3 taken over 300 bytes");
    Interpreter in;
    load(in, "wide_cond_branch");
    CHECK(in.run(10000).halt == Halt::Swi);
    CHECK_EQ(in.cpu.r[0], 1u);
}

// ---------------------------------------------------------------------------
// 4. Trace output.
// ---------------------------------------------------------------------------
void test_trace_output()
{
    begin("trace: exact per-instruction log lines");
    Interpreter in;
    load(in, "trace_prog");
    in.trace.enable(true);
    RunResult r = in.run(100);
    CHECK(r.halt == Halt::Swi);
    CHECK_EQ(in.cpu.r[0], 3u);
    CHECK_EQ(in.trace.count(), 4u);
    const char* expected =
        "00100000 T 00002001 movs r0, #0x1\n"
        "00100002 T 00002102 movs r1, #0x2\n"
        "00100004 T 00004408 add r0, r1\n"
        "00100006 T 0000df00 svc #0x0\n";
    CHECK(in.trace.text() == std::string(expected));

    begin("trace: disabled by default, A32 lines carry the mode flag");
    Interpreter in2;
    load(in2, "arm_sum_loop");
    in2.run(1000);
    CHECK_EQ(in2.trace.count(), 0u);
    in2.trace.enable(true);
    in2.reset(CODE_BASE, STACK_TOP, false);
    in2.run(3);
    CHECK(in2.trace.text().find("00100000 A e3a00000 mov r0, #0x0") == 0);
    CHECK(in2.trace.text().find("\n") != std::string::npos);
}

// ---------------------------------------------------------------------------
// 5. Failure modes: clean halts with structured reasons.
// ---------------------------------------------------------------------------
void test_fault_halts()
{
    {
        begin("halt: load through the null guard reports a fault");
        Interpreter in;
        load(in, "fault_prog");
        in.cpu.r[1] = 0x00000000u;
        RunResult r = in.run(10);
        CHECK(r.halt == Halt::MemFault);
        CHECK(r.fault == Fault::Unmapped);
        CHECK_EQ(r.fault_addr, 0u);
        CHECK_EQ(r.pc, CODE_BASE);
    }
    {
        begin("halt: unaligned load reports Misaligned");
        Interpreter in;
        load(in, "fault_prog");
        in.cpu.r[1] = HEAP + 2;
        RunResult r = in.run(10);
        CHECK(r.halt == Halt::MemFault);
        CHECK(r.fault == Fault::Misaligned);
        CHECK_EQ(r.fault_addr, HEAP + 2);
    }
    {
        begin("halt: undecoded instruction stops cleanly");
        Interpreter in;
        const uint16_t code[2] = {0xB672u, 0xDF00u}; // cpsie i (unmodelled), svc
        in.mem.load(CODE_BASE, code, sizeof(code));
        in.reset(CODE_BASE, STACK_TOP, true);
        RunResult r = in.run(10);
        CHECK(r.halt == Halt::Undefined);
        CHECK_EQ(r.pc, CODE_BASE);
    }
    {
        begin("halt: coprocessor (CP15) use halts as unimplemented");
        Interpreter in;
        const uint32_t code[2] = {0xEE110F10u, 0xEF000000u}; // mrc p15, ...; svc
        in.mem.load(CODE_BASE, code, sizeof(code));
        in.reset(CODE_BASE, STACK_TOP, false);
        RunResult r = in.run(10);
        CHECK(r.halt == Halt::Unimplemented);
        CHECK(r.op == Op::Mrc);
        // The trace still shows the coprocessor instruction.
        in.trace.enable(true);
        Interpreter in2;
        in2.mem.load(CODE_BASE, code, sizeof(code));
        in2.reset(CODE_BASE, STACK_TOP, false);
        in2.trace.enable(true);
        in2.run(10);
        CHECK(in2.trace.text().find("mrc p15") != std::string::npos);
    }
    {
        begin("svc hook can continue or halt");
        Interpreter in;
        load(in, "trace_prog");
        unsigned seen = 0;
        in.set_svc(swi_continue, &seen);
        RunResult r = in.run(100);
        CHECK(r.halt == Halt::Running); // hook continued past svc to the end
        CHECK_EQ(seen, 1u);
        CHECK_EQ(in.cpu.r[0], 3u);

        Interpreter in2;
        load(in2, "trace_prog");
        in2.set_svc(swi_stop, nullptr);
        RunResult r2 = in2.run(100);
        CHECK(r2.halt == Halt::Swi);
        CHECK_EQ(r2.swi_imm, 0u);
    }
    {
        begin("halt: step budget stops a non-terminating loop");
        Interpreter in;
        const uint16_t code[1] = {0xE7FEu}; // b .
        in.mem.load(CODE_BASE, code, sizeof(code));
        in.reset(CODE_BASE, STACK_TOP, true);
        RunResult r = in.run(50);
        CHECK(r.halt == Halt::Running);
        CHECK_EQ(r.steps, 50u);
        CHECK_EQ(in.steps(), 50u);
    }
}

} // namespace

int main()
{
    test_decode_arm_data_processing();
    test_decode_arm_psr_misc();
    test_decode_arm_load_store();
    test_decode_arm_multiply();
    test_decode_thumb_16();
    test_decode_thumb_it_cbz();
    test_decode_thumb32();
    test_decode_thumb32_branches();
    test_expand_immediates();
    test_format_insn();

    test_memory_regions();
    test_memory_access_widths();
    test_memory_faults();

    test_arithmetic_programs();
    test_stack_and_call_programs();
    test_memory_programs();
    test_multiply_programs();
    test_wide_cond_branch_program();

    test_trace_output();
    test_fault_halts();

    std::printf("\nrecompiler tests: %d tests, %d checks, %d failures\n", tests, checks,
                failures);
    std::printf("guest programs executed: %u\n", kGuestProgramCount);
    return failures == 0 ? 0 : 1;
}
