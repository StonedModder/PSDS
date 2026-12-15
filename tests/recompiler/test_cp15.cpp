/*
 * PSDS recompiler - host tests for CP15 and the ARMv6 MMU walk.
 * Copyright (C) 2026 BlackBearReloaded
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Proves, on the host, that recompiler/cp15 implements what a 3DS binary
 * touches and that its faults are values, never crashes:
 *
 *   1. decode path: real MCR/MRC p15 encodings (pinned against llvm-mc,
 *      clang 20) flow through decode_arm() into the cp15 hook and dispatch;
 *   2. register semantics: SCTLR/TTBR/TTBCR/DACR/DFSR/IFSR/FAR read/write,
 *      read-only and write-only traps, thread ID registers, privilege,
 *      MRC-to-Rd15 flag updates, cache and TLB maintenance ops;
 *   3. MMU walks: 1MB sections and 4KB small pages over the guest memory
 *      map, mapped / unmapped / domain / permission violations reported as
 *      FSR+FAR values with DFSR (data) vs IFSR (execute) populated;
 *   4. TLB: cached translations, explicit invalidation semantics;
 *   5. the interpreter hook executes MCR/MRC end-to-end and the default
 *      (no hook) still halts cleanly.
 *
 * Build and run: make -C tests/recompiler -f Makefile.cp15 run
 * C++17, no exceptions.
 */
#include "cp15.hpp"
#include "decode.h"
#include "interp.h"
#include "ir.h"
#include "mem.h"
#include "vfp.hpp"

#include <cstdio>
#include <cstring>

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
// Pinned MCR/MRC p15 encodings (llvm-mc, clang 20).
// ---------------------------------------------------------------------------
constexpr uint32_t MRC_MIDR = 0xEE100F10u;      // mrc p15, 0, r0, c0, c0, 0
constexpr uint32_t MRC_MPIDR = 0xEE100FB0u;     // mrc p15, 0, r0, c0, c0, 5
constexpr uint32_t MRC_SCTLR = 0xEE110F10u;     // mrc p15, 0, r0, c1, c0, 0
constexpr uint32_t MCR_SCTLR_R1 = 0xEE011F10u;  // mcr p15, 0, r1, c1, c0, 0
constexpr uint32_t MRC_TTBR0 = 0xEE120F10u;     // mrc p15, 0, r0, c2, c0, 0
constexpr uint32_t MCR_TTBR0_R1 = 0xEE021F10u;  // mcr p15, 0, r1, c2, c0, 0
constexpr uint32_t MRC_TTBR1 = 0xEE120F30u;     // mrc p15, 0, r0, c2, c0, 1
constexpr uint32_t MCR_TTBR1_R1 = 0xEE021F30u;  // mcr p15, 0, r1, c2, c0, 1
constexpr uint32_t MRC_TTBCR = 0xEE120F50u;     // mrc p15, 0, r0, c2, c0, 2
constexpr uint32_t MCR_TTBCR_R1 = 0xEE021F50u;  // mcr p15, 0, r1, c2, c0, 2
constexpr uint32_t MRC_DACR = 0xEE130F10u;      // mrc p15, 0, r0, c3, c0, 0
constexpr uint32_t MCR_DACR_R1 = 0xEE031F10u;   // mcr p15, 0, r1, c3, c0, 0
constexpr uint32_t MRC_DFSR = 0xEE150F10u;      // mrc p15, 0, r0, c5, c0, 0
constexpr uint32_t MCR_DFSR_R0 = 0xEE050F10u;   // mcr p15, 0, r0, c5, c0, 0
constexpr uint32_t MRC_IFSR = 0xEE150F30u;      // mrc p15, 0, r0, c5, c0, 1
constexpr uint32_t MRC_FAR = 0xEE160F10u;       // mrc p15, 0, r0, c6, c0, 0
constexpr uint32_t MCR_FAR_R0 = 0xEE060F10u;    // mcr p15, 0, r0, c6, c0, 0
constexpr uint32_t MCR_ICIALLU = 0xEE070F15u;   // mcr p15, 0, r0, c7, c5, 0
constexpr uint32_t MCR_ISB = 0xEE070F95u;       // mcr p15, 0, r0, c7, c5, 4
constexpr uint32_t MCR_DCIALL = 0xEE070F16u;    // mcr p15, 0, r0, c7, c6, 0
constexpr uint32_t MCR_DCCMVAU = 0xEE070F3Au;   // mcr p15, 0, r0, c7, c10, 1
constexpr uint32_t MCR_DSB = 0xEE070F9Au;       // mcr p15, 0, r0, c7, c10, 4
constexpr uint32_t MCR_DCCIMVAC = 0xEE070F3Eu;  // mcr p15, 0, r0, c7, c14, 1
constexpr uint32_t MCR_ITLBIALL = 0xEE080F15u;  // mcr p15, 0, r0, c8, c5, 0
constexpr uint32_t MCR_DTLBIALL = 0xEE080F16u;  // mcr p15, 0, r0, c8, c6, 0
constexpr uint32_t MCR_TLBIALL = 0xEE080F17u;  // mcr p15, 0, r0, c8, c7, 0
constexpr uint32_t MCR_TLBIMVA = 0xEE080F37u;   // mcr p15, 0, r0, c8, c7, 1
constexpr uint32_t MRC_TPIDRURW = 0xEE1D0F50u;  // mrc p15, 0, r0, c13, c0, 2
constexpr uint32_t MCR_TPIDRURW = 0xEE0D0F50u;  // mcr p15, 0, r0, c13, c0, 2
constexpr uint32_t MRC_TPIDRURO = 0xEE1D0F70u;  // mrc p15, 0, r0, c13, c0, 3
constexpr uint32_t MCR_TPIDRURO = 0xEE0D0F70u;  // mcr p15, 0, r0, c13, c0, 3
constexpr uint32_t MRC_TPIDRPRW = 0xEE1D0F90u;  // mrc p15, 0, r0, c13, c0, 4
constexpr uint32_t MCR_TPIDRPRW = 0xEE0D0F90u;  // mcr p15, 0, r0, c13, c0, 4
constexpr uint32_t MRC_MIDR_R15 = 0xEE10FF10u;  // mrc p15, 0, r15, c0, c0, 0

// Guest memory map anchors used by the walk tests (mem.h region map).
constexpr uint32_t L1_BASE = 0x00200000u; // 16KB-aligned L1 table in Code
constexpr uint32_t L2_BASE = 0x00204000u; // coarse L2 table
constexpr uint32_t L1_HI_BASE = 0x00208000u; // L1 for the TTBR1 half

// Run one word through the full decode path into the cp15 hook.
CoprocReport run_word(Cpu& cpu, Cp15& cp15, uint32_t word)
{
    CoprocReport rep;
    const Insn in = decode_arm(word, 0x00100000u);
    coproc_execute(in, cpu, &cp15, nullptr, nullptr, &rep);
    return rep;
}

void test_cp15_decode_path()
{
    begin("cp15: decode path delivers MCR/MRC p15 fields");
    const Insn in = decode_arm(MRC_SCTLR, 0x1000);
    CHECK(in.kind == Kind::Coproc);
    CHECK(in.op == Op::Mrc);
    CHECK_EQ(in.cp, 15u);
    CHECK_EQ(in.crn, 1u);
    CHECK_EQ(in.crm, 0u);
    CHECK_EQ(in.opc1, 0u);
    CHECK_EQ(in.opc2, 0u);
    CHECK_EQ(in.rd, 0u);
    CHECK_EQ(in.raw, MRC_SCTLR);

    const Insn w = decode_arm(MCR_TLBIMVA, 0x1000);
    CHECK(w.op == Op::Mcr);
    CHECK_EQ(w.cp, 15u);
    CHECK_EQ(w.crn, 8u);
    CHECK_EQ(w.crm, 7u);
    CHECK_EQ(w.opc2, 1u);
    CHECK_EQ(w.rd, 0u);

    begin("cp15: every pinned MCR/MRC p15 encoding decodes to its fields");
    struct Pin
    {
        uint32_t word;
        Op op;
        uint8_t crn;
        uint8_t crm;
        uint8_t opc2;
        uint8_t rd;
    };
    static const Pin pins[] = {
        {MRC_MIDR, Op::Mrc, 0, 0, 0, 0},          {MRC_MPIDR, Op::Mrc, 0, 0, 5, 0},
        {MRC_MIDR_R15, Op::Mrc, 0, 0, 0, 15},     {MRC_SCTLR, Op::Mrc, 1, 0, 0, 0},
        {MCR_SCTLR_R1, Op::Mcr, 1, 0, 0, 1},      {MRC_TTBR0, Op::Mrc, 2, 0, 0, 0},
        {MCR_TTBR0_R1, Op::Mcr, 2, 0, 0, 1},      {MRC_TTBR1, Op::Mrc, 2, 0, 1, 0},
        {MCR_TTBR1_R1, Op::Mcr, 2, 0, 1, 1},      {MRC_TTBCR, Op::Mrc, 2, 0, 2, 0},
        {MCR_TTBCR_R1, Op::Mcr, 2, 0, 2, 1},      {MRC_DACR, Op::Mrc, 3, 0, 0, 0},
        {MCR_DACR_R1, Op::Mcr, 3, 0, 0, 1},       {MRC_DFSR, Op::Mrc, 5, 0, 0, 0},
        {MCR_DFSR_R0, Op::Mcr, 5, 0, 0, 0},       {MRC_IFSR, Op::Mrc, 5, 0, 1, 0},
        {MRC_FAR, Op::Mrc, 6, 0, 0, 0},           {MCR_FAR_R0, Op::Mcr, 6, 0, 0, 0},
        {MCR_ICIALLU, Op::Mcr, 7, 5, 0, 0},       {MCR_ISB, Op::Mcr, 7, 5, 4, 0},
        {MCR_DCIALL, Op::Mcr, 7, 6, 0, 0},        {MCR_DCCMVAU, Op::Mcr, 7, 10, 1, 0},
        {MCR_DSB, Op::Mcr, 7, 10, 4, 0},          {MCR_DCCIMVAC, Op::Mcr, 7, 14, 1, 0},
        {MCR_ITLBIALL, Op::Mcr, 8, 5, 0, 0},      {MCR_DTLBIALL, Op::Mcr, 8, 6, 0, 0},
        {MCR_TLBIALL, Op::Mcr, 8, 7, 0, 0},       {MCR_TLBIMVA, Op::Mcr, 8, 7, 1, 0},
        {MRC_TPIDRURW, Op::Mrc, 13, 0, 2, 0},     {MCR_TPIDRURW, Op::Mcr, 13, 0, 2, 0},
        {MRC_TPIDRURO, Op::Mrc, 13, 0, 3, 0},     {MCR_TPIDRURO, Op::Mcr, 13, 0, 3, 0},
        {MRC_TPIDRPRW, Op::Mrc, 13, 0, 4, 0},     {MCR_TPIDRPRW, Op::Mcr, 13, 0, 4, 0},
    };
    for (const Pin& p : pins)
    {
        const Insn d = decode_arm(p.word, 0x1000);
        CHECK(d.kind == Kind::Coproc);
        CHECK(d.op == p.op);
        CHECK_EQ(d.cp, 15u);
        CHECK_EQ(d.crn, p.crn);
        CHECK_EQ(d.crm, p.crm);
        CHECK_EQ(d.opc2, p.opc2);
        CHECK_EQ(d.rd, p.rd);
    }

    begin("cp15: decoded MCR/MRC dispatches through the hook");
    GuestMemory mem;
    Cp15 cp15(&mem);
    Cpu cpu;
    cpu.cpsr = 0x13u; // SVC: privileged (USR default would trap)
    CoprocReport rep = run_word(cpu, cp15, MRC_MIDR);
    CHECK(rep.handled);
    CHECK(rep.module == std::string("cp15"));
    CHECK_EQ(cpu.r[0], Cp15::MIDR_VALUE);

    cpu.r[1] = 0x10000000u;
    rep = run_word(cpu, cp15, MCR_TTBR0_R1);
    CHECK(rep.handled);
    CHECK_EQ(cp15.ttbr0(), 0x10000000u);
    rep = run_word(cpu, cp15, MRC_TTBR0);
    CHECK(rep.handled);
    CHECK_EQ(cpu.r[0], 0x10000000u);

    begin("cp15: unimplemented register is trapped and reported");
    const Insn unk = decode_arm(0xEE100F11u, 0x1000); // mrc p15, 0, r0, c0, c1, 0
    CoprocReport rep2;
    const bool ok = coproc_execute(unk, cpu, &cp15, nullptr, nullptr, &rep2);
    CHECK(!ok);
    CHECK(!rep2.handled);
    CHECK(rep2.module == std::string("cp15"));
    CHECK(rep2.detail[0] != '\0');
    CHECK(cp15.traps() >= 1u);

    begin("cp15: coprocessors other than p15 report, never crash");
    const Insn cp14 = decode_arm(0xEE100E10u, 0x1000); // mrc p14, 0, r0, c0, c0, 0
    CoprocReport rep3;
    CHECK(!coproc_execute(cp14, cpu, &cp15, nullptr, nullptr, &rep3));
    CHECK(!rep3.handled);
}

void test_cp15_registers()
{
    begin("cp15: SCTLR read/write with write mask and RES1 bits");
    GuestMemory mem;
    Cp15 cp15(&mem);
    Cpu cpu;
    cpu.cpsr = 0x13u; // SVC: privileged

    CHECK_EQ(cp15.sctlr(), 0x78u); // reset: RES1 bits [6:3]
    Cp15Op op = cp15.mrc(1, 0, 0, 0, 0, cpu);
    CHECK(op.status == Cp15Status::Ok);
    CHECK_EQ(op.value, 0x78u);
    CHECK(op.reg == std::string("SCTLR"));

    cpu.r[1] = 0xDEADBEEFu;
    op = cp15.mcr(1, 0, 0, 0, 1, cpu);
    CHECK(op.status == Cp15Status::Ok);
    CHECK_EQ(cp15.sctlr(), 0x0000387Fu); // (0xDEADBEEF & writable) | RES1
    CHECK(cp15.mmu().enabled());         // M bit came through

    begin("cp15: TTBR0/TTBR1/TTBCR/DACR read/write");
    cpu.r[1] = 0x00200000u;
    CHECK(cp15.mcr(2, 0, 0, 0, 1, cpu).status == Cp15Status::Ok);
    cpu.r[1] = 0x00300000u;
    CHECK(cp15.mcr(2, 0, 0, 1, 1, cpu).status == Cp15Status::Ok);
    cpu.r[1] = 0xF5u;
    CHECK(cp15.mcr(2, 0, 0, 2, 1, cpu).status == Cp15Status::Ok);
    CHECK_EQ(cp15.ttbr0(), 0x00200000u);
    CHECK_EQ(cp15.ttbr1(), 0x00300000u);
    CHECK_EQ(cp15.ttbcr(), 5u); // N field, low 3 bits
    cpu.r[1] = 0x12345678u;
    CHECK(cp15.mcr(3, 0, 0, 0, 1, cpu).status == Cp15Status::Ok);
    CHECK_EQ(cp15.dacr(), 0x12345678u);
    CHECK_EQ(cp15.mrc(3, 0, 0, 0, 0, cpu).value, 0x12345678u);

    begin("cp15: DFSR/IFSR/FAR are writable and readable");
    cpu.r[0] = 0x80Du;
    CHECK(cp15.mcr(5, 0, 0, 0, 0, cpu).status == Cp15Status::Ok);
    CHECK(cp15.mcr(5, 0, 0, 1, 0, cpu).status == Cp15Status::Ok);
    cpu.r[0] = 0x20001000u;
    CHECK(cp15.mcr(6, 0, 0, 0, 0, cpu).status == Cp15Status::Ok);
    CHECK_EQ(cp15.dfsr(), 0x80Du);
    CHECK_EQ(cp15.ifsr(), 0x80Du);
    CHECK_EQ(cp15.far(), 0x20001000u);

    begin("cp15: MIDR/MPIDR are read-only");
    CHECK_EQ(cp15.mrc(0, 0, 0, 0, 0, cpu).value, Cp15::MIDR_VALUE);
    CHECK_EQ(cp15.mrc(0, 0, 0, 5, 0, cpu).value, Cp15::MPIDR_VALUE);
    const uint64_t before = cp15.traps();
    op = cp15.mcr(0, 0, 0, 0, 0, cpu);
    CHECK(op.status == Cp15Status::ReadOnly);
    CHECK_EQ(cp15.traps(), before + 1u);

    begin("cp15: thread ID registers (c13) read/write + TPIDRURO is RO");
    cpu.r[0] = 0x11112222u;
    CHECK(cp15.mcr(13, 0, 0, 2, 0, cpu).status == Cp15Status::Ok); // TPIDRURW
    cpu.r[0] = 0x33334444u;
    CHECK(cp15.mcr(13, 0, 0, 3, 0, cpu).status == Cp15Status::ReadOnly); // TPIDRURO
    cpu.r[0] = 0x55556666u;
    CHECK(cp15.mcr(13, 0, 0, 4, 0, cpu).status == Cp15Status::Ok); // TPIDRPRW
    cpu.r[0] = 0x77778888u;
    CHECK(cp15.mcr(13, 0, 0, 0, 0, cpu).status == Cp15Status::Ok); // CONTEXTIDR
    CHECK_EQ(cp15.tpidrurw(), 0x11112222u);
    CHECK_EQ(cp15.tpidruro(), 0u);
    CHECK_EQ(cp15.tpidrprw(), 0x55556666u);
    CHECK_EQ(cp15.contextidr(), 0x77778888u);
    CHECK_EQ(cp15.mrc(13, 0, 0, 2, 0, cpu).value, 0x11112222u);

    begin("cp15: USR mode is rejected except its thread ID register");
    cpu.cpsr = 0x10u; // USR
    CHECK(cp15.mcr(13, 0, 0, 2, 0, cpu).status == Cp15Status::Ok); // TPIDRURW ok
    CHECK(cp15.mrc(13, 0, 0, 3, 0, cpu).status == Cp15Status::Ok); // TPIDRURO read ok
    CHECK(cp15.mcr(1, 0, 0, 0, 0, cpu).status == Cp15Status::Privileged);
    CHECK(cp15.mrc(2, 0, 0, 0, 0, cpu).status == Cp15Status::Privileged);
    CHECK(cp15.mcr(13, 0, 0, 4, 0, cpu).status == Cp15Status::Privileged); // TPIDRPRW
    cpu.cpsr = 0x1Fu; // SYS: privileged
    CHECK(cp15.mcr(1, 0, 0, 0, 0, cpu).status == Cp15Status::Ok);

    begin("cp15: MRC with Rd=15 sets the CPSR NZCV flags");
    cpu.cpsr = 0x13u;
    cpu.cpsr &= ~0xF0000000u;
    cpu.r[15] = 0;
    Cp15Op f = cp15.mrc(0, 0, 0, 0, 15, cpu); // MIDR = 0x410FB022 -> Z only
    CHECK(f.status == Cp15Status::Ok);
    CHECK(!cpu.flag_n());
    CHECK(cpu.flag_z());
    CHECK(!cpu.flag_c());
    CHECK(!cpu.flag_v());

    begin("cp15: cache maintenance ops are recognised and counted");
    CHECK(cp15.mcr(7, 5, 0, 0, 0, cpu).status == Cp15Status::Ok);  // ICIALLU
    CHECK(cp15.mcr(7, 5, 0, 4, 0, cpu).status == Cp15Status::Ok);  // ISB
    CHECK(cp15.mcr(7, 6, 0, 0, 0, cpu).status == Cp15Status::Ok);  // DCIALL
    CHECK(cp15.mcr(7, 10, 0, 1, 0, cpu).status == Cp15Status::Ok); // DCCMVAU
    CHECK(cp15.mcr(7, 10, 0, 4, 0, cpu).status == Cp15Status::Ok); // DSB
    CHECK(cp15.mcr(7, 14, 0, 1, 0, cpu).status == Cp15Status::Ok); // DCCIMVAC
    CHECK_EQ(cp15.cache_ops(), 6u);
    op = cp15.mcr(7, 13, 0, 2, 0, cpu); // unknown c7 op
    CHECK(op.status == Cp15Status::Unimplemented);
    op = cp15.mrc(7, 5, 0, 0, 0, cpu); // MRC from a maintenance op
    CHECK(op.status == Cp15Status::WriteOnly);

    begin("cp15: TLB ops are recognised, counted and flush translations");
    const uint64_t flushes_before = cp15.mmu().tlb_flushes();
    CHECK(cp15.mcr(8, 5, 0, 0, 0, cpu).status == Cp15Status::Ok); // ITLBIALL
    CHECK(cp15.mcr(8, 6, 0, 0, 0, cpu).status == Cp15Status::Ok); // DTLBIALL
    CHECK(cp15.mcr(8, 7, 0, 0, 0, cpu).status == Cp15Status::Ok); // TLBIALL
    CHECK(cp15.mcr(8, 7, 0, 1, 0, cpu).status == Cp15Status::Ok); // TLBIMVA
    CHECK_EQ(cp15.tlb_ops(), 4u);
    CHECK_EQ(cp15.mmu().tlb_flushes() - flushes_before, 4u);
    op = cp15.mcr(8, 3, 0, 0, 0, cpu);
    CHECK(op.status == Cp15Status::Unimplemented);
}

// Build an L1/L2 table pair in guest memory for the walk tests.
//   section_va: 1MB section mapped at L1[idx] -> section_pa (AP full).
//   page_va / page_pa: 4KB small page through a coarse table (AP full).
void build_tables(GuestMemory& mem, Cp15& cp15, uint32_t section_va, uint32_t section_pa,
                  uint8_t domain, uint32_t l1_ap, bool xn, uint32_t page_va, uint32_t page_pa,
                  uint8_t l2_domain, uint32_t l2_ap, bool l2_xn)
{
    // L1 entries live at L1_BASE + 4 * (va >> 20). AP is 3 bits: APX + AP[1:0]
    // at bit 15 / bits [11:10] for sections, bit 9 / bits [5:4] for pages.
    const uint32_t l1_section = L1_BASE + ((section_va >> 20) << 2);
    const uint32_t desc = section_pa | ((l1_ap & 3u) << 10) | (((l1_ap >> 2) & 1u) << 15) |
                          ((uint32_t)domain << 5) | (xn ? 0x10u : 0u) | 0x2u;
    mem.load(l1_section, &desc, sizeof desc);

    const uint32_t l1_page = L1_BASE + ((page_va >> 20) << 2);
    const uint32_t coarse = L2_BASE | ((uint32_t)l2_domain << 5) | 0x1u;
    mem.load(l1_page, &coarse, sizeof coarse);

    const uint32_t l2_entry = L2_BASE + (((page_va >> 12) & 0xFFu) << 2);
    const uint32_t page_desc = page_pa | ((l2_ap & 3u) << 4) | (((l2_ap >> 2) & 1u) << 9) |
                               (l2_xn ? 1u : 0u) | 0x2u;
    mem.load(l2_entry, &page_desc, sizeof page_desc);
    cp15.mmu().invalidate_tlb(); // page tables changed: flush like the kernel
}

void test_mmu_sections_and_pages()
{
    begin("mmu: disabled MMU is the identity map");
    GuestMemory mem;
    Cp15 cp15(&mem);
    Cpu cpu;
    cpu.cpsr = 0x13u;
    CHECK(!cp15.mmu().enabled());
    WalkResult r = cp15.translate(0x12345678u, AccessKind::Read, true);
    CHECK(r.ok);
    CHECK_EQ(r.addr, 0x12345678u);

    begin("mmu: 1MB section walk maps VA -> PA");
    build_tables(mem, cp15, 0x20000000u, 0x10000000u, 0, 0x3u, false, 0x30001000u, 0x08000000u, 3,
                 0x3u, false);
    cpu.r[1] = L1_BASE;
    cp15.mcr(2, 0, 0, 0, 1, cpu); // TTBR0
    cpu.r[1] = 0xFFFFFFFFu;
    cp15.mcr(3, 0, 0, 0, 1, cpu); // DACR: all domains manager+client
    cpu.r[1] = Cp15::SCTLR_M;
    cp15.mcr(1, 0, 0, 0, 1, cpu); // SCTLR.M = 1
    CHECK(cp15.mmu().enabled());

    r = cp15.translate(0x20000000u, AccessKind::Read, true);
    CHECK(r.ok);
    CHECK_EQ(r.addr, 0x10000000u);
    r = cp15.translate(0x200ABCDEu, AccessKind::Read, false);
    CHECK(r.ok);
    CHECK_EQ(r.addr, 0x100ABCDEu);  // 1MB offset preserved
    CHECK_EQ(cp15.dfsr(), 0u);      // no fault registered yet

    begin("mmu: 4KB small page walk maps VA -> PA");
    r = cp15.translate(0x30001004u, AccessKind::Read, true);
    CHECK(r.ok);
    CHECK_EQ(r.addr, 0x08000004u);
    r = cp15.translate(0x30001FFCu, AccessKind::Write, true);
    CHECK(r.ok);
    CHECK_EQ(r.addr, 0x08000FFCu);

    begin("mmu: unmapped VA faults as a translation fault with FAR/DFSR");
    r = cp15.translate(0x40000000u, AccessKind::Read, true); // L1 entry invalid
    CHECK(!r.ok);
    CHECK(r.fault == MmuFault::TranslationSection);
    CHECK_EQ(r.fsr, 0x5u);
    CHECK_EQ(r.far, 0x40000000u);
    CHECK_EQ(cp15.dfsr(), 0x5u); // data side
    CHECK_EQ(cp15.far(), 0x40000000u);

    r = cp15.translate(0x30002000u, AccessKind::Write, true); // L2 entry invalid
    CHECK(!r.ok);
    CHECK(r.fault == MmuFault::TranslationPage);
    CHECK_EQ(r.fsr, 0x807u); // FS = translation-page, WnR at bit 11
    CHECK_EQ(r.far, 0x30002000u);
    CHECK_EQ(cp15.dfsr(), 0x807u);

    begin("mmu: a page-table read fault is reported, not a crash");
    cpu.r[1] = 0x00001000u; // TTBR into the null guard region
    cp15.mcr(2, 0, 0, 0, 1, cpu);
    r = cp15.translate(0x20000000u, AccessKind::Read, true);
    CHECK(!r.ok);
    CHECK(r.fault == MmuFault::TranslationSection);
    CHECK(r.detail[0] != '\0');
    cpu.r[1] = L1_BASE;
    cp15.mcr(2, 0, 0, 0, 1, cpu);

    begin("mmu: execute faults go to IFSR, data faults to DFSR");
    // Re-map the section as executable so only XN changes (below).
    build_tables(mem, cp15, 0x21000000u, 0x11000000u, 0, 0x3u, true, 0x30001000u, 0x08000000u, 3,
                 0x3u, true);
    r = cp15.translate(0x21000000u, AccessKind::Execute, true); // XN section
    CHECK(!r.ok);
    CHECK(r.fault == MmuFault::PermissionSection);
    CHECK_EQ(cp15.ifsr(), 0xDu);
    CHECK_EQ(cp15.far(), 0x21000000u);
    r = cp15.translate(0x21000000u, AccessKind::Read, true);
    CHECK(r.ok); // readable
    r = cp15.translate(0x30001000u, AccessKind::Execute, true); // XN page
    CHECK(!r.ok);
    CHECK(r.fault == MmuFault::PermissionPage);
    CHECK_EQ(cp15.ifsr(), 0xFu);
    r = cp15.translate(0x30001000u, AccessKind::Read, true);
    CHECK(r.ok);
}

void test_mmu_domains_and_permissions()
{
    begin("mmu: domain 0b00 gives a domain fault (section and page)");
    GuestMemory mem;
    Cp15 cp15(&mem);
    Cpu cpu;
    cpu.cpsr = 0x13u;
    build_tables(mem, cp15, 0x20000000u, 0x10000000u, 2, 0x3u, false, 0x30001000u, 0x08000000u, 3,
                 0x3u, false);
    cpu.r[1] = L1_BASE;
    cp15.mcr(2, 0, 0, 0, 1, cpu);
    cpu.r[1] = Cp15::SCTLR_M;
    cp15.mcr(1, 0, 0, 0, 1, cpu);
    cpu.r[1] = 0x00000000u; // DACR: nothing accessible
    cp15.mcr(3, 0, 0, 0, 1, cpu);

    WalkResult r = cp15.translate(0x20000000u, AccessKind::Read, false);
    CHECK(!r.ok);
    CHECK(r.fault == MmuFault::DomainSection);
    CHECK_EQ(r.fsr, 0x9u);
    r = cp15.translate(0x30001000u, AccessKind::Read, true);
    CHECK(!r.ok);
    CHECK(r.fault == MmuFault::DomainPage);
    CHECK_EQ(r.fsr, 0xBu);

    begin("mmu: DACR 0b10 manager skips AP checks");
    // domain 2 (section) -> manager (0b10), domain 3 (page) -> manager.
    cpu.r[1] = (0x2u << 4) | (0x2u << 6); // domains 2 and 3 manager
    cp15.mcr(3, 0, 0, 0, 1, cpu);
    r = cp15.translate(0x20000000u, AccessKind::Write, true);
    CHECK(r.ok);
    CHECK_EQ(r.addr, 0x10000000u);

    begin("mmu: client domain checks AP (user vs privileged, RW vs RO)");
    cpu.r[1] = 0x55555555u; // 0b01 per domain: every domain client
    cp15.mcr(3, 0, 0, 0, 1, cpu);
    // Rebuild with restrictive APs: section AP=0b001 (privileged only),
    // page AP=0b010 (user read-only).
    build_tables(mem, cp15, 0x20000000u, 0x10000000u, 2, 0x1u, false, 0x30001000u, 0x08000000u, 3,
                 0x2u, false);

    r = cp15.translate(0x20000000u, AccessKind::Read, true); // user read: denied
    CHECK(!r.ok);
    CHECK(r.fault == MmuFault::PermissionSection);
    CHECK_EQ(r.fsr, 0xDu);
    r = cp15.translate(0x20000000u, AccessKind::Read, false); // privileged read: ok
    CHECK(r.ok);
    r = cp15.translate(0x20000000u, AccessKind::Write, false); // privileged write: ok
    CHECK(r.ok);

    r = cp15.translate(0x30001000u, AccessKind::Read, true); // user read: ok
    CHECK(r.ok);
    r = cp15.translate(0x30001000u, AccessKind::Write, true); // user write: denied
    CHECK(!r.ok);
    CHECK(r.fault == MmuFault::PermissionPage);
    CHECK_EQ(r.fsr, 0x80Fu); // FS | WnR
    r = cp15.translate(0x30001000u, AccessKind::Write, false); // privileged write: ok
    CHECK(r.ok);

    begin("mmu: read-only APs deny writes at both privilege levels");
    build_tables(mem, cp15, 0x20000000u, 0x10000000u, 2, 0x5u, false, 0x30001000u, 0x08000000u, 3,
                 0x7u, false); // section: priv RO; page: RO both
    r = cp15.translate(0x20000000u, AccessKind::Write, false);
    CHECK(!r.ok);
    CHECK_EQ(r.fsr, 0x80Du); // permission-section | WnR
    r = cp15.translate(0x20000000u, AccessKind::Read, true); // user read denied (priv-only)
    CHECK(!r.ok);
    r = cp15.translate(0x30001000u, AccessKind::Write, true);
    CHECK(!r.ok);
    CHECK_EQ(r.fsr, 0x80Fu);
    r = cp15.translate(0x30001000u, AccessKind::Read, true);
    CHECK(r.ok);
}

void test_mmu_tlb()
{
    begin("mmu: repeated walks hit the translation cache");
    GuestMemory mem;
    Cp15 cp15(&mem);
    Cpu cpu;
    cpu.cpsr = 0x13u;
    build_tables(mem, cp15, 0x20000000u, 0x10000000u, 0, 0x3u, false, 0x30001000u, 0x08000000u, 0,
                 0x3u, false);
    // A second small page through the same coarse table (L2 index 5).
    const uint32_t l2_entry5 = L2_BASE + (((0x30005000u >> 12) & 0xFFu) << 2);
    const uint32_t page5_desc = 0x08100000u | (0x3u << 4) | 0x2u;
    mem.load(l2_entry5, &page5_desc, sizeof page5_desc);
    cpu.r[1] = L1_BASE;
    cp15.mcr(2, 0, 0, 0, 1, cpu);
    cpu.r[1] = 0xFFFFFFFFu;
    cp15.mcr(3, 0, 0, 0, 1, cpu);
    cpu.r[1] = Cp15::SCTLR_M;
    cp15.mcr(1, 0, 0, 0, 1, cpu);

    WalkResult r = cp15.translate(0x30001000u, AccessKind::Read, true);
    CHECK(r.ok);
    CHECK_EQ(cp15.mmu().walks(), 1u);
    r = cp15.translate(0x30001000u, AccessKind::Read, true);
    CHECK(r.ok);
    CHECK_EQ(cp15.mmu().walks(), 1u);  // cached
    CHECK_EQ(cp15.mmu().tlb_hits(), 1u);

    begin("mmu: a PTE change stays hidden until TLB invalidation");
    // Change the page descriptor behind the cached translation.
    const uint32_t l2_entry = L2_BASE + (((0x30001000u >> 12) & 0xFFu) << 2);
    const uint32_t new_desc = 0x08200000u | (0x3u << 4) | 0x2u;
    mem.load(l2_entry, &new_desc, sizeof new_desc);
    r = cp15.translate(0x30001000u, AccessKind::Read, true);
    CHECK(r.ok);
    CHECK_EQ(r.addr, 0x08000000u); // still the cached translation
    CHECK_EQ(cp15.mmu().walks(), 1u);

    cpu.r[0] = 0x30001000u;
    CHECK(cp15.mcr(8, 7, 0, 1, 0, cpu).status == Cp15Status::Ok); // TLBIMVA
    r = cp15.translate(0x30001000u, AccessKind::Read, true);
    CHECK(r.ok);
    CHECK_EQ(r.addr, 0x08200000u); // re-walked after invalidation
    CHECK_EQ(cp15.mmu().walks(), 2u);

    begin("mmu: TLBIALL clears every cached translation");
    r = cp15.translate(0x30005000u, AccessKind::Read, true);
    CHECK(r.ok);
    CHECK_EQ(cp15.mmu().walks(), 3u);
    cpu.r[0] = 0;
    CHECK(cp15.mcr(8, 7, 0, 0, 0, cpu).status == Cp15Status::Ok); // TLBIALL
    r = cp15.translate(0x30001000u, AccessKind::Read, true);
    CHECK_EQ(cp15.mmu().walks(), 4u); // both pages re-walk
    r = cp15.translate(0x30005000u, AccessKind::Read, true);
    CHECK_EQ(cp15.mmu().walks(), 5u);

    begin("mmu: TTBCR.N splits the map across TTBR0/TTBR1");
    const uint32_t hi_desc = 0x14000000u | (0x3u << 10) | (1u << 5) | 0x2u;
    mem.load(L1_HI_BASE + ((0xC0000000u >> 20) & 0x3FFu) * 4u, &hi_desc, sizeof hi_desc);
    cpu.r[1] = L1_HI_BASE;
    cp15.mcr(2, 0, 0, 1, 1, cpu); // TTBR1
    cpu.r[1] = 2u;
    cp15.mcr(2, 0, 0, 2, 1, cpu); // TTBCR.N = 2 (VA[31:30] select)
    r = cp15.translate(0xC0000000u, AccessKind::Read, true);
    CHECK(r.ok);
    CHECK_EQ(r.addr, 0x14000000u);
    r = cp15.translate(0x10000000u, AccessKind::Read, true); // TTBR0 half (VA[31:30]=0)
    CHECK(!r.ok);
    CHECK(r.fault == MmuFault::TranslationSection);
}

void test_interp_hook()
{
    begin("interp hook: MCR/MRC execute end-to-end in guest code");
    // mrc p15, 0, r0, c0, c0, 0   -> r0 = MIDR
    // mcr p15, 0, r1, c2, c0, 0   -> TTBR0 = r1
    // mrc p15, 0, r2, c2, c0, 0   -> r2 = TTBR0
    // svc #0
    const uint32_t code[4] = {MRC_MIDR, MCR_TTBR0_R1, 0xEE122F10u, 0xEF000000u};
    Interpreter in;
    CHECK(in.mem.load(0x00100000u, code, sizeof code) == Fault::None);
    in.reset(0x00100000u, 0x08000000u, false);
    in.cpu.cpsr = 0x13u; // SVC: privileged (MCR p15 from USR would trap)
    in.cpu.r[1] = 0x00200000u;

    Cp15 cp15(&in.mem);
    Vfp vfp;
    CoprocTarget target;
    target.cp15 = &cp15;
    target.vfp = &vfp;
    target.mem = &in.mem;
    in.set_coproc(coproc_hook, &target);

    RunResult r = in.run(16);
    CHECK(r.halt == Halt::Swi); // ended at svc with no SVC hook
    CHECK_EQ(in.cpu.r[0], Cp15::MIDR_VALUE);
    CHECK_EQ(in.cpu.r[2], 0x00200000u);
    CHECK_EQ(cp15.ttbr0(), 0x00200000u);

    begin("interp hook: without a hook the coprocessor still halts cleanly");
    Interpreter plain;
    CHECK(plain.mem.load(0x00100000u, code, sizeof code) == Fault::None);
    plain.reset(0x00100000u, 0x08000000u, false);
    r = plain.run(16);
    CHECK(r.halt == Halt::Unimplemented);
    CHECK(r.op == Op::Mrc);

    begin("interp hook: a failing coprocessor op halts with a report");
    const uint32_t bad[1] = {0xEE100F32u}; // mrc p15, 0, r0, c0, c1, 0 (unknown)
    Interpreter t2;
    CHECK(t2.mem.load(0x00100000u, bad, sizeof bad) == Fault::None);
    t2.reset(0x00100000u, 0x08000000u, false);
    t2.set_coproc(coproc_hook, &target);
    r = t2.run(16);
    CHECK(r.halt == Halt::Unimplemented);
    CHECK(!target.last.handled);
    CHECK(target.last.detail[0] != '\0');
}

} // namespace

int main()
{
    test_cp15_decode_path();
    test_cp15_registers();
    test_mmu_sections_and_pages();
    test_mmu_domains_and_permissions();
    test_mmu_tlb();
    test_interp_hook();

    std::printf("\ncp15 tests: %d tests, %d checks, %d failures\n", tests, checks, failures);
    return failures == 0 ? 0 : 1;
}