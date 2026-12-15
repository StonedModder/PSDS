/*
 * PSDS recompiler - host tests for the VFPv3-D16 model.
 * Copyright (C) 2026 BlackBearReloaded
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Proves, on the host, that recompiler/vfp computes what a 3DS binary needs
 * and that everything else is trapped and reported:
 *
 *   1. encodings: representative words pinned against llvm-mc (clang 20) and
 *      the register-parameterised builders verified against those pins;
 *   2. register file (s0-s31 / d0-d15 aliasing), VMOV core<->VFP moves,
 *      VLDR/VSTR including fault values on bad addresses;
 *   3. arithmetic VADD/VSUB/VMUL/VDIV/VSQRT and VABS/VNEG pinned against
 *      Python floats (tools/gen_vfp_expected.py -> vfp_expected.inc), for
 *      single and double precision, including zeros, subnormals, infinities,
 *      NaN and rounding-to-even;
 *   4. VCMP/VCMP #0/VCMPE flag semantics and VCVT conversions (f32<->f64,
 *      to S32/U32 truncating and saturating, from S32/U32) pinned the same
 *      way, plus FPSCR exception flags (IOC/DZC/OFC/IXC) and DN default NaN;
 *   5. trap-and-report: unimplemented ops, d16-d31 on the D16 core,
 *      disabled VFP (FPEXC.EN = 0) and foreign coprocessors all come back
 *      as structured results - never a crash.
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

#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

#include "vfp_expected.inc"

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
// Encoding builders. Each builder's pattern is verified below against pinned
// llvm-mc (clang 20) words before any test relies on it.
// ---------------------------------------------------------------------------

void enc_reg(bool dbl, unsigned reg, unsigned* field, unsigned* hi)
{
    if (dbl)
    {
        *hi = (reg >> 4) & 1u;
        *field = reg & 0xFu;
    }
    else
    {
        *field = (reg >> 1) & 0xFu;
        *hi = reg & 1u;
    }
}

// Three registers of the same type: vadd/vsub/vmul/vdiv/vmla/... family.
uint32_t dp3(bool dbl, unsigned hi, unsigned mid, unsigned lo, unsigned vd, unsigned vn,
             unsigned vm)
{
    unsigned vd_f, vd_h, vn_f, vn_h, vm_f, vm_h;
    enc_reg(dbl, vd, &vd_f, &vd_h);
    enc_reg(dbl, vn, &vn_f, &vn_h);
    enc_reg(dbl, vm, &vm_f, &vm_h);
    uint32_t w = 0xEE000000u;
    w |= (hi & 1u) << 23;
    w |= vd_h << 22;
    w |= (mid & 3u) << 20;
    w |= vn_f << 16;
    w |= vd_f << 12;
    w |= (dbl ? 0xBu : 0xAu) << 8;
    w |= vn_h << 7;
    w |= (lo & 1u) << 6;
    w |= vm_h << 5;
    w |= vm_f;
    return w;
}

// Two-register miscellaneous: vmov/vabs/vneg/vsqrt/vcmp/vcvt family.
uint32_t misc(bool dbl, unsigned op16, bool e, unsigned vd, unsigned vm)
{
    unsigned vd_f, vd_h, vm_f, vm_h;
    enc_reg(dbl, vd, &vd_f, &vd_h);
    enc_reg(dbl, vm, &vm_f, &vm_h);
    uint32_t w = 0xEEB00000u;
    w |= vd_h << 22;
    w |= (op16 & 0xFu) << 16;
    w |= vd_f << 12;
    w |= (dbl ? 0xBu : 0xAu) << 8;
    w |= (e ? 1u : 0u) << 7;
    w |= 1u << 6;
    w |= vm_h << 5;
    w |= vm_f;
    return w;
}

// VCVT between single and double (op16 = 7): sz bit = source type.
uint32_t vcvt_sz(bool dbl_src, unsigned vm_src, bool dbl_dst, unsigned vd_dst)
{
    unsigned vd_f, vd_h, vm_f, vm_h;
    enc_reg(dbl_dst, vd_dst, &vd_f, &vd_h);
    enc_reg(dbl_src, vm_src, &vm_f, &vm_h);
    uint32_t w = 0xEEB00000u;
    w |= vd_h << 22;
    w |= 7u << 16;
    w |= vd_f << 12;
    w |= (dbl_src ? 0xBu : 0xAu) << 8;
    w |= 1u << 7;
    w |= 1u << 6;
    w |= vm_h << 5;
    w |= vm_f;
    return w;
}

// VCVT to floating point from S32/U32 in a single (op16 = 8).
uint32_t vcvt_to_fp(bool dbl_dst, unsigned vd_dst, bool is_signed, unsigned vm_src)
{
    unsigned vd_f, vd_h, vm_f, vm_h;
    enc_reg(dbl_dst, vd_dst, &vd_f, &vd_h);
    enc_reg(false, vm_src, &vm_f, &vm_h);
    uint32_t w = 0xEEB00000u;
    w |= vd_h << 22;
    w |= 8u << 16;
    w |= vd_f << 12;
    w |= (dbl_dst ? 0xBu : 0xAu) << 8;
    w |= (is_signed ? 1u : 0u) << 7;
    w |= 1u << 6;
    w |= vm_h << 5;
    w |= vm_f;
    return w;
}

// VCVT/VCVTR to S32 (op16 = 13) / U32 (op16 = 12) into a single.
uint32_t vcvt_to_int(bool is_signed, unsigned vd_dst, bool dbl_src, unsigned vm_src,
                     bool truncate)
{
    unsigned vd_f, vd_h, vm_f, vm_h;
    enc_reg(false, vd_dst, &vd_f, &vd_h);
    enc_reg(dbl_src, vm_src, &vm_f, &vm_h);
    uint32_t w = 0xEEB00000u;
    w |= vd_h << 22;
    w |= (is_signed ? 13u : 12u) << 16;
    w |= vd_f << 12;
    w |= (dbl_src ? 0xBu : 0xAu) << 8;
    w |= (truncate ? 1u : 0u) << 7;
    w |= 1u << 6;
    w |= vm_h << 5;
    w |= vm_f;
    return w;
}

// VLDR/VSTR (LDC/STC space): [Rn, #+/-imm8*4].
uint32_t vldr_str(bool load, bool dbl, unsigned vd, unsigned rn, int32_t off)
{
    unsigned vd_f, vd_h;
    enc_reg(dbl, vd, &vd_f, &vd_h);
    const bool up = off >= 0;
    const uint32_t imm8 = (uint32_t)(up ? off : -off) >> 2;
    uint32_t w = 0xEC000000u;
    w |= 1u << 24; // P
    w |= (up ? 1u : 0u) << 23;
    w |= vd_h << 22;
    w |= (load ? 1u : 0u) << 20;
    w |= (rn & 0xFu) << 16;
    w |= vd_f << 12;
    w |= (dbl ? 0xBu : 0xAu) << 8;
    w |= imm8 & 0xFFu;
    return w;
}

// VMOV Rt, Rt2, Dm / VMOV Dm, Rt, Rt2 (and the two-singles form).
uint32_t pair_move(bool to_core, bool dbl, unsigned reg, unsigned rt, unsigned rt2)
{
    unsigned rg_f, rg_h;
    enc_reg(dbl, reg, &rg_f, &rg_h);
    uint32_t w = 0xEC000000u; // bit 24 = 0: the pair-move form
    w |= 1u << 22; // bit 22 is a fixed 1 here (not the register bit)
    w |= (to_core ? 1u : 0u) << 20;
    w |= (rt2 & 0xFu) << 16;
    w |= (rt & 0xFu) << 12;
    w |= (dbl ? 0xBu : 0xAu) << 8;
    w |= rg_h << 5;
    w |= 1u << 4;
    w |= rg_f;
    return w;
}

// VMOV Rt, Sn / VMOV Sn, Rt (MCR/MRC-shaped, D at bit 7).
uint32_t vmov_single(bool to_core, unsigned sn, unsigned rt)
{
    uint32_t w = 0xEE000A10u;
    w |= (to_core ? 1u : 0u) << 20;
    w |= ((sn >> 1) & 0xFu) << 16;
    w |= (rt & 0xFu) << 12;
    w |= (sn & 1u) << 7;
    return w;
}

// VMRS/VMSR (system register in bits 19:16).
uint32_t vmrs_vmsr(bool to_core, unsigned reg, unsigned rt)
{
    uint32_t w = to_core ? 0xEEF00A10u : 0xEEE00A10u;
    w |= (reg & 0xFu) << 16;
    w |= (rt & 0xFu) << 12;
    return w;
}

bool bits_are_nan64(uint64_t b)
{
    return (b & 0x7FF0000000000000ull) == 0x7FF0000000000000ull &&
           (b & 0x000FFFFFFFFFFFFFull) != 0u;
}

bool bits_are_nan32(uint32_t b)
{
    return (b & 0x7F800000u) == 0x7F800000u && (b & 0x007FFFFFu) != 0u;
}

void check64(const char* what, uint64_t got, uint64_t want)
{
    ++checks;
    if (want == kNaN64)
    {
        if (!bits_are_nan64(got))
            fail_value(__FILE__, __LINE__, what, got, want);
        return;
    }
    if (got != want)
        fail_value(__FILE__, __LINE__, what, got, want);
}

void check32(const char* what, uint32_t got, uint32_t want)
{
    ++checks;
    if (want == kNaN32)
    {
        if (!bits_are_nan32(got))
            fail_value(__FILE__, __LINE__, what, (unsigned long long)got, want);
        return;
    }
    if (got != want)
        fail_value(__FILE__, __LINE__, what, (unsigned long long)got, want);
}

void test_encoding_builders()
{
    begin("vfp: builders reproduce llvm-mc pinned encodings");
    CHECK_EQ(dp3(true, 0, 3, 0, 0, 1, 2), 0xEE310B02u);  // vadd.f64 d0, d1, d2
    CHECK_EQ(dp3(false, 0, 3, 0, 0, 1, 2), 0xEE300A81u);  // vadd.f32 s0, s1, s2
    CHECK_EQ(dp3(true, 0, 3, 1, 3, 4, 5), 0xEE343B45u);  // vsub.f64 d3, d4, d5
    CHECK_EQ(dp3(false, 0, 2, 0, 6, 7, 8), 0xEE233A84u); // vmul.f32 s6, s7, s8
    CHECK_EQ(dp3(true, 1, 0, 0, 9, 10, 11), 0xEE8A9B0Bu); // vdiv.f64 d9, d10, d11
    CHECK_EQ(misc(true, 1, true, 12, 13), 0xEEB1CBCDu);  // vsqrt.f64 d12, d13
    CHECK_EQ(misc(true, 1, false, 7, 8), 0xEEB17B48u);   // vneg.f64 d7, d8
    CHECK_EQ(misc(true, 0, true, 11, 12), 0xEEB0BBCCu);  // vabs.f64 d11, d12
    CHECK_EQ(misc(false, 0, false, 0, 1), 0xEEB00A60u);  // vmov.f32 s0, s1
    CHECK_EQ(misc(true, 4, false, 14, 15), 0xEEB4EB4Fu);  // vcmp.f64 d14, d15
    CHECK_EQ(misc(true, 5, false, 16, 0), 0xEEF50B40u);  // vcmp.f64 d16, #0
    CHECK_EQ(vcvt_sz(false, 20, true, 19), 0xEEF73ACAu); // vcvt.f64.f32 d19, s20
    CHECK_EQ(vcvt_sz(true, 22, false, 21), 0xEEF7ABE6u); // vcvt.f32.f64 s21, d22
    CHECK_EQ(vcvt_to_fp(true, 31, true, 0), 0xEEF8FBC0u); // vcvt.f64.s32 d31, s0
    CHECK_EQ(vcvt_to_fp(false, 5, false, 6), 0xEEF82A43u); // vcvt.f32.u32 s5, s6
    CHECK_EQ(vcvt_to_int(true, 23, true, 24, true), 0xEEFDBBE8u); // vcvt.s32.f64 s23, d24
    CHECK_EQ(vcvt_to_int(false, 25, true, 26, true), 0xEEFCCBEAu); // vcvt.u32.f64 s25, d26
    CHECK_EQ(vcvt_to_int(true, 23, true, 24, false), 0xEEFDBB68u); // vcvtr.s32.f64 s23, d24
    CHECK_EQ(vldr_str(true, true, 23, 6, 0), 0xEDD67B00u);  // vldr d23, [r6]
    CHECK_EQ(vldr_str(true, false, 24, 7, 4), 0xED97CA01u); // vldr s24, [r7, #4]
    CHECK_EQ(vldr_str(false, true, 25, 8, 0), 0xEDC89B00u); // vstr d25, [r8]
    CHECK_EQ(vldr_str(false, false, 26, 9, -8), 0xED09DA02u); // vstr s26, [r9, #-8]
    CHECK_EQ(pair_move(true, true, 21, 2, 3), 0xEC532B35u); // vmov r2, r3, d21
    CHECK_EQ(pair_move(false, true, 22, 4, 5), 0xEC454B36u); // vmov d22, r4, r5
    CHECK_EQ(pair_move(true, false, 0, 2, 3), 0xEC532A10u); // vmov r2, r3, s0, s1
    CHECK_EQ(vmov_single(true, 19, 0), 0xEE190A90u); // vmov r0, s19
    CHECK_EQ(vmov_single(false, 20, 1), 0xEE0A1A10u); // vmov s20, r1
    CHECK_EQ(vmrs_vmsr(true, 1, 10), 0xEEF1AA10u);  // vmrs r10, fpscr
    CHECK_EQ(vmrs_vmsr(false, 1, 11), 0xEEE1BA10u); // vmsr fpscr, r11
}

void test_register_file_and_moves()
{
    begin("vfp: register file aliases s0-s31 into d0-d15");
    Vfp vfp;
    Cpu cpu;
    cpu.cpsr = 0x13u;
    GuestMemory mem;

    vfp.set_d(3, 0x0123456789ABCDEFull);
    CHECK_EQ(vfp.s(6), 0x89ABCDEFu); // little-endian double layout
    CHECK_EQ(vfp.s(7), 0x01234567u);
    vfp.set_s(8, 0xCAFEBABEu);
    vfp.set_s(9, 0xDEADBEEFu);
    CHECK_EQ(vfp.d(4), 0xDEADBEEFCAFEBABEull);
    CHECK_EQ(vfp.d(3), 0x0123456789ABCDEFull);

    begin("vfp: VMOV between core and single registers");
    cpu.r[0] = 0x11223344u;
    VfpOp op = vfp.execute_word(vmov_single(false, 19, 0), cpu, &mem); // s19 <- r0
    CHECK(op.status == VfpStatus::Ok);
    CHECK_EQ(vfp.s(19), 0x11223344u);
    op = vfp.execute_word(vmov_single(true, 19, 0), cpu, &mem); // r0 <- s19
    CHECK(op.status == VfpStatus::Ok);
    CHECK_EQ(cpu.r[0], 0x11223344u);

    begin("vfp: VMOV pair moves core <-> d/s");
    cpu.r[2] = 0xAAAA0000u;
    cpu.r[3] = 0x5555FFFFu;
    op = vfp.execute_word(pair_move(false, true, 5, 2, 3), cpu, &mem); // d5 <- r2,r3
    CHECK(op.status == VfpStatus::Ok);
    CHECK_EQ(vfp.d(5), 0x5555FFFFAAAA0000ull);
    cpu.r[2] = cpu.r[3] = 0;
    op = vfp.execute_word(pair_move(true, true, 5, 2, 3), cpu, &mem); // r2,r3 <- d5
    CHECK(op.status == VfpStatus::Ok);
    CHECK_EQ(cpu.r[2], 0xAAAA0000u);
    CHECK_EQ(cpu.r[3], 0x5555FFFFu);

    cpu.r[2] = 0x12345678u;
    cpu.r[3] = 0x9ABCDEF0u;
    op = vfp.execute_word(pair_move(false, false, 0, 2, 3), cpu, &mem); // s0,s1 <- r2,r3
    CHECK(op.status == VfpStatus::Ok);
    CHECK_EQ(vfp.s(0), 0x12345678u);
    CHECK_EQ(vfp.s(1), 0x9ABCDEF0u);

    begin("vfp: VLDR/VSTR single and double over the guest memory map");
    cpu.r[0] = 0x08000000u;
    vfp.set_d(0, 0x0123456789ABCDEFull);
    op = vfp.execute_word(vldr_str(false, true, 0, 0, 0), cpu, &mem); // vstr d0, [r0]
    CHECK(op.status == VfpStatus::Ok);
    CHECK_EQ(mem.read32(0x08000000u).value, 0x89ABCDEFu);
    CHECK_EQ(mem.read32(0x08000004u).value, 0x01234567u);

    vfp.set_d(1, 0);
    op = vfp.execute_word(vldr_str(true, true, 1, 0, 0), cpu, &mem); // vldr d1, [r0]
    CHECK(op.status == VfpStatus::Ok);
    CHECK_EQ(vfp.d(1), 0x0123456789ABCDEFull);

    op = vfp.execute_word(vldr_str(true, true, 2, 0, 8), cpu, &mem); // vldr d2, [r0, #8]
    CHECK(op.status == VfpStatus::Ok);
    CHECK_EQ(vfp.d(2), 0u); // heap above the store is still zero

    vfp.set_s(4, 0xF00DF00Du);
    cpu.r[0] = 0x00100000u; // code region: stores fault read-only
    op = vfp.execute_word(vldr_str(false, false, 4, 0, 0), cpu, &mem); // vstr s4, [r0]
    CHECK(op.status == VfpStatus::MemFault); // reported, not a crash
    CHECK(op.mem_fault == Fault::ReadOnly);
    CHECK_EQ(op.mem_addr, 0x00100000u);
    cpu.r[0] = 0x08000000u;

    begin("vfp: VLDR faults are values (unmapped and misaligned)");
    cpu.r[6] = 0x00000000u; // null guard
    op = vfp.execute_word(vldr_str(true, true, 0, 6, 0), cpu, &mem);
    CHECK(op.status == VfpStatus::MemFault);
    CHECK(op.mem_fault == Fault::Unmapped);
    CHECK_EQ(op.mem_addr, 0u);
    cpu.r[6] = 0x08000002u; // misaligned
    op = vfp.execute_word(vldr_str(true, false, 0, 6, 0), cpu, &mem);
    CHECK(op.status == VfpStatus::MemFault);
    CHECK(op.mem_fault == Fault::Misaligned);
}

void test_arithmetic()
{
    begin("vfp: double arithmetic pinned against Python floats");
    Vfp vfp;
    Cpu cpu;
    cpu.cpsr = 0x13u;
    GuestMemory mem;

    for (const VfpCase64& c : kAdd64)
    {
        vfp.set_d(0, c.a);
        vfp.set_d(1, c.b);
        vfp.execute_word(dp3(true, 0, 3, 0, 2, 0, 1), cpu, &mem);
        check64("vadd.f64", vfp.d(2), c.want);
    }
    for (const VfpCase64& c : kSub64)
    {
        vfp.set_d(0, c.a);
        vfp.set_d(1, c.b);
        vfp.execute_word(dp3(true, 0, 3, 1, 2, 0, 1), cpu, &mem);
        check64("vsub.f64", vfp.d(2), c.want);
    }
    for (const VfpCase64& c : kMul64)
    {
        vfp.set_d(0, c.a);
        vfp.set_d(1, c.b);
        vfp.execute_word(dp3(true, 0, 2, 0, 2, 0, 1), cpu, &mem);
        check64("vmul.f64", vfp.d(2), c.want);
    }
    for (const VfpCase64& c : kDiv64)
    {
        vfp.set_d(0, c.a);
        vfp.set_d(1, c.b);
        vfp.execute_word(dp3(true, 1, 0, 0, 2, 0, 1), cpu, &mem);
        check64("vdiv.f64", vfp.d(2), c.want);
    }
    for (const VfpCase64& c : kSqrt64)
    {
        vfp.set_d(0, c.a);
        vfp.execute_word(misc(true, 1, true, 2, 0), cpu, &mem);
        check64("vsqrt.f64", vfp.d(2), c.want);
    }

    begin("vfp: single arithmetic pinned against Python floats");
    for (const VfpCase32& c : kAdd32)
    {
        vfp.set_s(0, c.a);
        vfp.set_s(1, c.b);
        vfp.execute_word(dp3(false, 0, 3, 0, 2, 0, 1), cpu, &mem);
        check32("vadd.f32", vfp.s(2), c.want);
    }
    for (const VfpCase32& c : kSub32)
    {
        vfp.set_s(0, c.a);
        vfp.set_s(1, c.b);
        vfp.execute_word(dp3(false, 0, 3, 1, 2, 0, 1), cpu, &mem);
        check32("vsub.f32", vfp.s(2), c.want);
    }
    for (const VfpCase32& c : kMul32)
    {
        vfp.set_s(0, c.a);
        vfp.set_s(1, c.b);
        vfp.execute_word(dp3(false, 0, 2, 0, 2, 0, 1), cpu, &mem);
        check32("vmul.f32", vfp.s(2), c.want);
    }
    for (const VfpCase32& c : kDiv32)
    {
        vfp.set_s(0, c.a);
        vfp.set_s(1, c.b);
        vfp.execute_word(dp3(false, 1, 0, 0, 2, 0, 1), cpu, &mem);
        check32("vdiv.f32", vfp.s(2), c.want);
    }
    for (const VfpCase32& c : kSqrt32)
    {
        vfp.set_s(0, c.a);
        vfp.execute_word(misc(false, 1, true, 2, 0), cpu, &mem);
        check32("vsqrt.f32", vfp.s(2), c.want);
    }

    begin("vfp: vabs/vneg/vmov single-register results");
    vfp.set_d(5, 0x8000000000000001ull); // negative subnormal
    vfp.execute_word(misc(true, 0, true, 6, 5), cpu, &mem); // vabs
    CHECK_EQ(vfp.d(6), 0x0000000000000001ull);
    vfp.execute_word(misc(true, 1, false, 7, 5), cpu, &mem); // vneg
    CHECK_EQ(vfp.d(7), 0x0000000000000001ull);
    vfp.execute_word(misc(true, 0, false, 8, 5), cpu, &mem); // vmov
    CHECK_EQ(vfp.d(8), 0x8000000000000001ull);
}

void test_compare_and_flags()
{
    begin("vfp: VCMP/VCMPE set FPSCR NZCV like a float compare");
    Vfp vfp;
    Cpu cpu;
    cpu.cpsr = 0x13u;
    GuestMemory mem;

    for (const VfpCmpCase& c : kCmp64)
    {
        vfp.set_d(0, c.a);
        vfp.set_d(1, c.b);
        vfp.set_fpscr(0);
        VfpOp op = vfp.execute_word(misc(true, 4, false, 0, 1), cpu, &mem); // vcmp.f64 d0, d1
        CHECK(op.status == VfpStatus::Ok);
        CHECK_EQ(vfp.fpscr() & 0xF0000000u, c.nzcv);
        // VCMPE raises IOC on any NaN operand; VCMP only on signalling NaN.
        const bool any_nan = bits_are_nan64(c.a) || bits_are_nan64(c.b);
        vfp.set_fpscr(0);
        vfp.execute_word(misc(true, 4, true, 0, 1), cpu, &mem); // vcmpe.f64
        CHECK_EQ(vfp.fpscr() & 0xF0000000u, c.nzcv);
        CHECK_EQ(vfp.fpscr() & Vfp::FPSCR_IOC, any_nan ? Vfp::FPSCR_IOC : 0u);
    }

    begin("vfp: VCMP #0 works from the zero register form");
    vfp.set_d(2, 0x8000000000000000ull); // -0.0
    vfp.set_fpscr(0);
    vfp.execute_word(misc(true, 5, false, 2, 0), cpu, &mem); // vcmp.f64 d2, #0
    CHECK_EQ(vfp.fpscr() & 0xF0000000u, Vfp::FPSCR_Z | Vfp::FPSCR_C); // -0 == +0
    vfp.set_s(3, 0x3F800000u); // 1.0f
    vfp.set_fpscr(0);
    vfp.execute_word(misc(false, 5, false, 3, 0), cpu, &mem); // vcmp.f32 s3, #0
    CHECK_EQ(vfp.fpscr() & 0xF0000000u, Vfp::FPSCR_C); // 1 > 0: C only

    begin("vfp: exception flags accumulate into FPSCR");
    vfp.set_fpscr(0);
    vfp.set_d(0, 0x3FF0000000000000ull); // 1.0
    vfp.set_d(1, 0);                     // +0.0
    vfp.execute_word(dp3(true, 1, 0, 0, 2, 0, 1), cpu, &mem); // vdiv
    CHECK_EQ(vfp.d(2), 0x7FF0000000000000ull); // +inf
    CHECK_EQ(vfp.fpscr() & Vfp::FPSCR_DZC, Vfp::FPSCR_DZC);

    vfp.set_fpscr(0);
    vfp.set_d(1, 0);
    vfp.set_d(0, 0);
    vfp.execute_word(dp3(true, 1, 0, 0, 2, 0, 1), cpu, &mem); // 0/0
    CHECK(bits_are_nan64(vfp.d(2)));
    CHECK_EQ(vfp.fpscr() & Vfp::FPSCR_IOC, Vfp::FPSCR_IOC);

    vfp.set_fpscr(0);
    vfp.set_d(0, 0x7E70000000000000ull); // 2^1000
    vfp.set_d(1, 0x7E70000000000000ull);
    vfp.execute_word(dp3(true, 0, 2, 0, 2, 0, 1), cpu, &mem); // vmul -> inf
    CHECK_EQ(vfp.d(2), 0x7FF0000000000000ull);
    CHECK_EQ(vfp.fpscr() & Vfp::FPSCR_OFC, Vfp::FPSCR_OFC);

    vfp.set_fpscr(0);
    vfp.set_d(0, 0xBFF0000000000000ull); // -1.0
    vfp.execute_word(misc(true, 1, true, 2, 0), cpu, &mem); // vsqrt(-1)
    CHECK(bits_are_nan64(vfp.d(2)));
    CHECK_EQ(vfp.fpscr() & Vfp::FPSCR_IOC, Vfp::FPSCR_IOC);

    vfp.set_fpscr(0);
    vfp.set_d(0, 0x3FF0000000000000ull); // 1.0 + 2^-53 is inexact
    vfp.set_d(1, 0x3CA0000000000000ull); // 2^-53
    vfp.execute_word(dp3(true, 0, 3, 0, 2, 0, 1), cpu, &mem);
    CHECK_EQ(vfp.d(2), 0x3FF0000000000000ull);
    CHECK_EQ(vfp.fpscr() & Vfp::FPSCR_IXC, Vfp::FPSCR_IXC);

    begin("vfp: FPSCR.DN produces the ARM default NaN");
    vfp.set_fpscr(Vfp::FPSCR_DN);
    vfp.set_d(0, 0x7FF8000000000001ull); // quiet NaN with payload
    vfp.set_d(1, 0x3FF0000000000000ull);
    vfp.execute_word(dp3(true, 0, 3, 0, 2, 0, 1), cpu, &mem); // NaN + 1
    CHECK_EQ(vfp.d(2), 0x7FF8000000000000ull);
    vfp.set_s(0, 0x7FC00001u);
    vfp.set_s(1, 0x3F800000u);
    vfp.execute_word(dp3(false, 0, 3, 0, 2, 0, 1), cpu, &mem);
    CHECK_EQ(vfp.s(2), 0x7FC00000u);
    vfp.set_fpscr(0); // DN off: NaN stays NaN (payload not pinned)
    vfp.set_d(0, 0x7FF8000000000001ull);
    vfp.execute_word(dp3(true, 0, 3, 0, 2, 0, 1), cpu, &mem);
    CHECK(bits_are_nan64(vfp.d(2)));

    begin("vfp: VMRS/VMSR move FPSCR and set NZCV on Rt=15");
    vfp.set_fpscr(0xA0000000u); // N + Z
    cpu.r[10] = 0;
    VfpOp op = vfp.execute_word(vmrs_vmsr(true, 1, 10), cpu, &mem); // vmrs r10, fpscr
    CHECK(op.status == VfpStatus::Ok);
    CHECK_EQ(cpu.r[10], 0xA0000000u);
    cpu.r[11] = 0x00C00000u; // RMode = 0b11
    vfp.execute_word(vmrs_vmsr(false, 1, 11), cpu, &mem); // vmsr fpscr, r11
    CHECK_EQ(vfp.fpscr(), 0x00C00000u);
    vfp.set_fpscr(Vfp::FPSCR_N | Vfp::FPSCR_C);
    cpu.r[15] = 0;
    cpu.cpsr &= ~0xF0000000u;
    vfp.execute_word(vmrs_vmsr(true, 1, 15), cpu, &mem); // vmrs apsr_nzcv, fpscr
    CHECK(cpu.flag_n());
    CHECK(!cpu.flag_z());
    CHECK(cpu.flag_c());
    CHECK(!cpu.flag_v());

    begin("vfp: FPSID/MVFR are read-only, FPEXC gates the unit");
    cpu.r[1] = 0;
    op = vfp.execute_word(vmrs_vmsr(true, 0, 1), cpu, &mem); // vmrs r1, fpsid
    CHECK(op.status == VfpStatus::Ok);
    CHECK_EQ(cpu.r[1], Vfp::FPSID_VALUE);
    op = vfp.execute_word(vmrs_vmsr(false, 0, 1), cpu, &mem); // vmsr fpsid, r1
    CHECK(op.status == VfpStatus::Unimplemented);
    cpu.r[1] = 0;
    vfp.execute_word(vmrs_vmsr(true, 7, 1), cpu, &mem); // mvfr0
    CHECK_EQ(cpu.r[1], Vfp::MVFR0_VALUE);
}

void test_conversions()
{
    begin("vfp: VCVT f64 -> f32 pinned against Python floats");
    Vfp vfp;
    Cpu cpu;
    cpu.cpsr = 0x13u;
    GuestMemory mem;

    for (const VfpCvtF64F32& c : kCvtF64F32)
    {
        vfp.set_fpscr(0);
        vfp.set_d(0, c.a);
        vfp.execute_word(vcvt_sz(true, 0, false, 1), cpu, &mem); // vcvt.f32.f64 s1, d0
        check32("vcvt.f32.f64", vfp.s(1), c.want);
    }

    begin("vfp: VCVT to S32/U32 truncates and saturates (Python-pinned)");
    for (const VfpCvtToInt& c : kCvtToInt)
    {
        vfp.set_d(0, c.a);
        vfp.execute_word(vcvt_to_int(true, 3, true, 0, true), cpu, &mem); // vcvt.s32.f64 s3, d0
        CHECK_EQ(vfp.s(3), c.want_s32);
        vfp.execute_word(vcvt_to_int(false, 3, true, 0, true), cpu, &mem); // vcvt.u32.f64 s3, d0
        CHECK_EQ(vfp.s(3), c.want_u32);
    }

    begin("vfp: VCVT from S32/U32 is exact / Python-pinned");
    for (const VfpCvtFromInt& c : kCvtFromInt)
    {
        cpu.r[0] = c.iv;
        vfp.execute_word(vmov_single(false, 0, 0), cpu, &mem); // s0 <- r0
        vfp.execute_word(vcvt_to_fp(true, 1, c.is_signed != 0, 0), cpu, &mem); // d1 <- s0
        CHECK_EQ(vfp.d(1), c.want_f64);
        vfp.execute_word(vcvt_to_fp(false, 1, c.is_signed != 0, 0), cpu, &mem); // s1 <- s0
        CHECK_EQ(vfp.s(1), c.want_f32);
    }

    begin("vfp: VCVT single <-> double widens and narrows");
    vfp.set_s(2, 0x3FCCCCCDu); // 1.6f
    vfp.execute_word(vcvt_sz(false, 2, true, 3), cpu, &mem); // vcvt.f64.f32 d3, s2
    CHECK_EQ(vfp.d(3), 0x3FF99999A0000000ull); // 1.6f widened exactly (Python-pinned)
    vfp.set_d(4, 0x3FD3333333333333ull); // 0.3 double (0.1+0.2)
    vfp.execute_word(vcvt_sz(true, 4, false, 5), cpu, &mem); // vcvt.f32.f64 s5, d4
    CHECK_EQ(vfp.s(5), 0x3E99999Au); // rounded to float32 (Python-pinned value)

    begin("vfp: VCVTR honours FPSCR.RMode, VCVT truncates");
    vfp.set_d(0, 0x4006666666666666ull); // 2.8
    vfp.set_fpscr(0u << 22);            // round to nearest
    vfp.execute_word(vcvt_to_int(true, 3, true, 0, false), cpu, &mem); // vcvtr.s32 s3, d0
    CHECK_EQ(vfp.s(3), 3u);
    vfp.set_fpscr(2u << 22); // round toward -inf
    vfp.execute_word(vcvt_to_int(true, 3, true, 0, false), cpu, &mem);
    CHECK_EQ(vfp.s(3), 2u);
    vfp.set_fpscr(3u << 22); // round toward zero (same as VCVT)
    vfp.execute_word(vcvt_to_int(true, 3, true, 0, false), cpu, &mem);
    CHECK_EQ(vfp.s(3), 2u);
    vfp.set_fpscr(0u);
    vfp.execute_word(vcvt_to_int(true, 3, true, 0, true), cpu, &mem); // VCVT: trunc
    CHECK_EQ(vfp.s(3), 2u);
}

void test_trap_and_report()
{
    begin("vfp: unimplemented ops are trapped and reported, never a crash");
    Vfp vfp;
    Cpu cpu;
    cpu.cpsr = 0x13u;
    GuestMemory mem;

    VfpOp op = vfp.execute_word(dp3(true, 0, 0, 0, 0, 1, 2), cpu, &mem); // vmla.f64
    CHECK(op.status == VfpStatus::Unimplemented);
    CHECK(op.detail[0] != '\0');
    op = vfp.execute_word(dp3(true, 0, 2, 1, 0, 1, 2), cpu, &mem); // vnmul.f64
    CHECK(op.status == VfpStatus::Unimplemented);
    op = vfp.execute_word(dp3(true, 1, 1, 0, 0, 1, 2), cpu, &mem); // VFPv4 fused shape
    CHECK(op.status == VfpStatus::Unimplemented);
    op = vfp.execute_word(misc(true, 2, true, 0, 1), cpu, &mem); // unknown 2-reg op
    CHECK(op.status == VfpStatus::Unimplemented);
    op = vfp.execute_word(misc(true, 10, true, 0, 1), cpu, &mem); // VCVT fixed-point shape
    CHECK(op.status == VfpStatus::Unimplemented);
    CHECK(op.detail[0] != '\0');

    begin("vfp: d16-d31 accesses report (D16 register file)");
    op = vfp.execute_word(dp3(true, 0, 3, 0, 16, 0, 1), cpu, &mem); // vadd.f64 d16, ...
    CHECK(op.status == VfpStatus::Unimplemented);
    CHECK(std::string(op.detail).find("D16") != std::string::npos);
    op = vfp.execute_word(vldr_str(true, true, 17, 0, 0), cpu, &mem); // vldr d17, ...
    CHECK(op.status == VfpStatus::Unimplemented);
    CHECK_EQ(vfp.d(15), 0u); // d15 still reachable
    op = vfp.execute_word(dp3(true, 0, 3, 0, 15, 14, 13), cpu, &mem);
    CHECK(op.status == VfpStatus::Ok);

    begin("vfp: disabled unit (FPEXC.EN = 0) reports and can be re-enabled");
    vfp.set_fpexc(0);
    op = vfp.execute_word(dp3(true, 0, 3, 0, 2, 0, 1), cpu, &mem);
    CHECK(op.status == VfpStatus::Disabled);
    op = vfp.execute_word(vldr_str(true, true, 0, 0, 0), cpu, &mem);
    CHECK(op.status == VfpStatus::Disabled);
    cpu.r[3] = Vfp::FPEXC_EN;
    op = vfp.execute_word(vmrs_vmsr(false, 8, 3), cpu, &mem); // vmsr fpexc, r3
    CHECK(op.status == VfpStatus::Ok);
    op = vfp.execute_word(dp3(true, 0, 3, 0, 2, 0, 1), cpu, &mem);
    CHECK(op.status == VfpStatus::Ok);

    begin("vfp: unknown system registers and non-VFP coprocessors report");
    op = vfp.execute_word(vmrs_vmsr(true, 2, 1), cpu, &mem); // vmrs r1, c2 (unknown)
    CHECK(op.status == VfpStatus::Unimplemented);
    const Insn cp12 = decode_arm(0xEE100C10u, 0x1000); // mrc p12, 0, r0, c0, c0, 0
    CoprocReport rep;
    CHECK(!coproc_execute(cp12, cpu, nullptr, &vfp, &mem, &rep));
    CHECK(!rep.handled);
    CHECK(rep.detail[0] != '\0');

    begin("vfp: the decode path routes cp10/cp11 words into the model");
    const Insn add = decode_arm(0xEE310B02u, 0x1000); // vadd.f64 d0, d1, d2
    CHECK(add.kind == Kind::Coproc);
    CHECK(add.op == Op::Cdp);
    CHECK_EQ(add.cp, 11u);
    vfp.set_d(1, 0x3FF0000000000000ull);
    vfp.set_d(2, 0x4000000000000000ull);
    CHECK(coproc_execute(add, cpu, nullptr, &vfp, &mem, &rep));
    CHECK(rep.handled);
    CHECK(rep.module == std::string("vfp"));
    CHECK_EQ(vfp.d(0), 0x4008000000000000ull); // 1.0 + 2.0 = 3.0

    const uint32_t vldr_word = vldr_str(true, true, 5, 6, 0); // vldr d5, [r6]
    const Insn vldr = decode_arm(vldr_word, 0x1000);
    CHECK(vldr.kind == Kind::Coproc);
    CHECK(vldr.op == Op::Ldc);
    CHECK_EQ(vldr.cp, 11u);
    CHECK_EQ(vldr.rn, 6u);
    cpu.r[6] = 0x08000000u;
    CHECK(mem.write32(0x08000000u, 0x11112222u).ok);
    CHECK(mem.write32(0x08000004u, 0x33334444u).ok);
    CHECK(coproc_execute(vldr, cpu, nullptr, &vfp, &mem, &rep));
    CHECK_EQ(vfp.d(5), 0x3333444411112222ull);

    begin("vfp: coprocessor use in guest code executes via the interp hook");
    Interpreter in;
    const uint32_t code[3] = {
        vmov_single(false, 0, 0),        // s0 <- r0
        dp3(false, 0, 3, 0, 2, 0, 0),    // vadd.f32 s2, s0, s0
        0xEF000000u,                     // svc #0
    };
    CHECK(in.mem.load(0x00100000u, code, sizeof code) == Fault::None);
    in.reset(0x00100000u, 0x08000000u, false);
    in.cpu.cpsr = 0x13u;
    in.cpu.r[0] = 0x40400000u; // 3.0f
    Cp15 cp15(&in.mem);
    Vfp vfp2;
    CoprocTarget target;
    target.cp15 = &cp15;
    target.vfp = &vfp2;
    target.mem = &in.mem;
    in.set_coproc(coproc_hook, &target);
    RunResult r = in.run(16);
    CHECK(r.halt == Halt::Swi);
    CHECK_EQ(vfp2.s(2), 0x40C00000u); // 6.0f
}

} // namespace

int main()
{
    test_encoding_builders();
    test_register_file_and_moves();
    test_arithmetic();
    test_compare_and_flags();
    test_conversions();
    test_trap_and_report();

    std::printf("\nvfp tests: %d tests, %d checks, %d failures\n", tests, checks, failures);
    return failures == 0 ? 0 : 1;
}