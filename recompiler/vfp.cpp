/*
 * PSDS recompiler - VFPv3-D16 floating point model.
 * Copyright (C) 2026 BlackBearReloaded
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * See vfp.hpp for scope. Encoding fields (D/Vd, N/Vn, M/Vm pairing, the
 * two-register-misc and three-register op splits) were verified against
 * llvm-mc (clang 20); singles number as (Vd<<1)|D and doubles as (D<<4)|Vd.
 * IEEE results come from host float/double arithmetic; exception flags are
 * accumulated from the host FP environment into FPSCR.
 * C++17, no exceptions.
 */
#include "vfp.hpp"

#include "interp.h" // Cpu

#include <cfenv>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>

namespace psds {
namespace recomp {

namespace {

inline uint32_t bits_of(float f)
{
    uint32_t b;
    std::memcpy(&b, &f, sizeof b);
    return b;
}

inline float float_of(uint32_t b)
{
    float f;
    std::memcpy(&f, &b, sizeof f);
    return f;
}

inline uint64_t bits_of(double d)
{
    uint64_t b;
    std::memcpy(&b, &d, sizeof b);
    return b;
}

inline double double_of(uint64_t b)
{
    double d;
    std::memcpy(&d, &b, sizeof d);
    return d;
}

bool is_nan_s(uint32_t b)
{
    return (b & 0x7F800000u) == 0x7F800000u && (b & 0x007FFFFFu) != 0u;
}

bool is_nan_d(uint64_t b)
{
    return (b & 0x7FF0000000000000ull) == 0x7FF0000000000000ull &&
           (b & 0x000FFFFFFFFFFFFFull) != 0u;
}

bool is_snan_s(uint32_t b)
{
    return is_nan_s(b) && (b & 0x00400000u) == 0u;
}

uint32_t fenv_to_fpscr(int raised)
{
    uint32_t f = 0;
    if (raised & FE_INVALID)
        f |= Vfp::FPSCR_IOC;
    if (raised & FE_DIVBYZERO)
        f |= Vfp::FPSCR_DZC;
    if (raised & FE_OVERFLOW)
        f |= Vfp::FPSCR_OFC;
    if (raised & FE_UNDERFLOW)
        f |= Vfp::FPSCR_UFC;
    if (raised & FE_INEXACT)
        f |= Vfp::FPSCR_IXC;
    return f;
}

} // namespace

Vfp::Vfp()
{
    reset();
}

void Vfp::reset()
{
    for (uint32_t& v : s_)
        v = 0;
    fpscr_ = 0;
    fpexc_ = FPEXC_EN;
}

uint32_t Vfp::s(unsigned n) const
{
    return s_[n & 31u];
}

void Vfp::set_s(unsigned n, uint32_t v)
{
    s_[n & 31u] = v;
}

uint64_t Vfp::d(unsigned n) const
{
    if (n >= 16u)
        return 0;
    return (uint64_t)s_[2u * n] | ((uint64_t)s_[2u * n + 1u] << 32);
}

void Vfp::set_d(unsigned n, uint64_t v)
{
    if (n >= 16u)
        return;
    s_[2u * n] = (uint32_t)v;
    s_[2u * n + 1u] = (uint32_t)(v >> 32);
}

void Vfp::set_nzcv(bool n, bool z, bool c, bool v)
{
    fpscr_ &= ~(FPSCR_N | FPSCR_Z | FPSCR_C | FPSCR_V);
    if (n)
        fpscr_ |= FPSCR_N;
    if (z)
        fpscr_ |= FPSCR_Z;
    if (c)
        fpscr_ |= FPSCR_C;
    if (v)
        fpscr_ |= FPSCR_V;
}

void Vfp::add_fpscr_from_fenv()
{
    fpscr_ |= fenv_to_fpscr(std::fetestexcept(FE_ALL_EXCEPT));
}

float Vfp::qnan_s() const
{
    return float_of(0x7FC00000u); // ARM default NaN (single)
}

double Vfp::qnan_d() const
{
    return double_of(0x7FF8000000000000ull); // ARM default NaN (double)
}

const char* vfp_status_name(VfpStatus s)
{
    switch (s)
    {
    case VfpStatus::Ok:
        return "ok";
    case VfpStatus::Unimplemented:
        return "unimplemented";
    case VfpStatus::Undefined:
        return "undefined";
    case VfpStatus::Disabled:
        return "vfp-disabled";
    case VfpStatus::MemFault:
        return "mem-fault";
    }
    return "ok";
}

VfpOp Vfp::execute(const Insn& in, Cpu& cpu, GuestMemory* mem)
{
    if (in.kind != Kind::Coproc || in.thumb)
    {
        VfpOp op;
        op.status = VfpStatus::Undefined;
        op.detail = "not an A32 coprocessor instruction";
        return op;
    }
    return execute_word(in.raw, cpu, mem);
}

VfpOp Vfp::execute_word(uint32_t w, Cpu& cpu, GuestMemory* mem)
{
    VfpOp op;
    const unsigned top4 = (w >> 24) & 0xFu;
    const unsigned cp = (w >> 8) & 0xFu;
    const bool enabled = (fpexc_ & FPEXC_EN) != 0u;

    auto fail = [&op](VfpStatus st, const char* name, const char* detail) {
        op.status = st;
        op.op = name;
        op.detail = detail;
        return op;
    };

    if (((w >> 25) & 7u) < 6u) // coprocessor space is bits 27:25 = 11x
        return fail(VfpStatus::Undefined, "", "outside the coprocessor space");
    if (cp != 10u && cp != 11u)
        return fail(VfpStatus::Unimplemented, "", "coprocessor is not VFP (p10/p11)");

    // Register fields as the encoding pairs them: singles number (Vd<<1)|D,
    // doubles number (D<<4)|Vd.
    const unsigned vd_f = (w >> 12) & 0xFu;
    const unsigned vn_f = (w >> 16) & 0xFu;
    const unsigned vm_f = w & 0xFu;
    const unsigned dbit = (w >> 22) & 1u;
    const unsigned nbit = (w >> 7) & 1u;
    const unsigned mbit = (w >> 5) & 1u;
    const unsigned d_dst = (dbit << 4) | vd_f;
    const unsigned s_dst = (vd_f << 1) | dbit;
    const unsigned d_srcn = (nbit << 4) | vn_f;
    const unsigned s_srcn = (vn_f << 1) | nbit;
    const unsigned d_srcm = (mbit << 4) | vm_f;
    const unsigned s_srcm = (vm_f << 1) | mbit;

    // ------------------------------------------------------------------
    // LDC/STC space: VLDR/VSTR and the core<->VFP pair moves.
    // ------------------------------------------------------------------
    if (top4 == 0xCu || top4 == 0xDu)
    {
        const bool to_core = ((w >> 20) & 1u) != 0u;
        if (((w >> 4) & 1u) != 0u && ((w >> 24) & 1u) == 0u)
        {
            // VMOV Rt, Rt2, Dm / VMOV Dm, Rt, Rt2 (and the two-singles form).
            if (!enabled)
                return fail(VfpStatus::Disabled, "vmov", "FPEXC.EN = 0");
            const unsigned rt = vd_f;  // bits 15:12 hold Rt in this shape
            const unsigned rt2 = vn_f; // bits 19:16 hold Rt2
            if (cp == 11u)
            {
                if (d_srcm >= 16u)
                    return fail(VfpStatus::Unimplemented, "vmov", "d16-d31 not modelled (D16)");
                if (to_core)
                {
                    const uint64_t v = d(d_srcm);
                    cpu.r[rt] = (uint32_t)v;
                    cpu.r[rt2] = (uint32_t)(v >> 32);
                }
                else
                    set_d(d_srcm, (uint64_t)cpu.r[rt] | ((uint64_t)cpu.r[rt2] << 32));
                op.op = to_core ? "vmov rt, rt2, dm" : "vmov dm, rt, rt2";
                return op;
            }
            // cp == 10: two singles Sn, Sn+1 with Sn = (Vm<<1)|M.
            if (s_srcm >= 31u)
                return fail(VfpStatus::Unimplemented, "vmov", "s31 has no pair");
            if (to_core)
            {
                cpu.r[rt] = s_[s_srcm];
                cpu.r[rt2] = s_[s_srcm + 1u];
            }
            else
            {
                set_s(s_srcm, cpu.r[rt]);
                set_s(s_srcm + 1u, cpu.r[rt2]);
            }
            op.op = to_core ? "vmov rt, rt2, sn, sn+1" : "vmov sn, sn+1, rt, rt2";
            return op;
        }
        if (((w >> 24) & 1u) != 0u && ((w >> 4) & 1u) == 0u)
        {
            // VLDR/VSTR: [Rn, #+/-imm8*4].
            const bool load = to_core;
            const bool up = ((w >> 23) & 1u) != 0u;
            const unsigned rn = vn_f;
            const uint32_t off = (w & 0xFFu) << 2;
            const uint32_t addr = cpu.r[rn] + (up ? off : (0u - off));
            if (!enabled)
                return fail(VfpStatus::Disabled, load ? "vldr" : "vstr", "FPEXC.EN = 0");
            if (!mem)
            {
                op.status = VfpStatus::MemFault;
                op.op = load ? "vldr" : "vstr";
                op.detail = "no guest memory attached";
                op.mem_fault = Fault::Unmapped;
                op.mem_addr = addr;
                return op;
            }
            if (cp == 11u)
            {
                if (d_dst >= 16u)
                    return fail(VfpStatus::Unimplemented, load ? "vldr" : "vstr",
                                "d16-d31 not modelled (D16)");
                if (load)
                {
                    const MemResult lo = mem->read32(addr);
                    if (!lo.ok)
                    {
                        op.status = VfpStatus::MemFault;
                        op.op = "vldr";
                        op.detail = "double load low half faulted";
                        op.mem_fault = lo.fault;
                        op.mem_addr = addr;
                        return op;
                    }
                    const MemResult hi = mem->read32(addr + 4u);
                    if (!hi.ok)
                    {
                        op.status = VfpStatus::MemFault;
                        op.op = "vldr";
                        op.detail = "double load high half faulted";
                        op.mem_fault = hi.fault;
                        op.mem_addr = addr + 4u;
                        return op;
                    }
                    set_d(d_dst, (uint64_t)lo.value | ((uint64_t)hi.value << 32));
                }
                else
                {
                    const uint64_t v = d(d_dst);
                    MemResult lo = mem->write32(addr, (uint32_t)v);
                    if (!lo.ok)
                    {
                        op.status = VfpStatus::MemFault;
                        op.op = "vstr";
                        op.detail = "double store low half faulted";
                        op.mem_fault = lo.fault;
                        op.mem_addr = addr;
                        return op;
                    }
                    MemResult hi = mem->write32(addr + 4u, (uint32_t)(v >> 32));
                    if (!hi.ok)
                    {
                        op.status = VfpStatus::MemFault;
                        op.op = "vstr";
                        op.detail = "double store high half faulted";
                        op.mem_fault = hi.fault;
                        op.mem_addr = addr + 4u;
                        return op;
                    }
                }
                op.op = load ? "vldr.f64" : "vstr.f64";
                return op;
            }
            if (load)
            {
                const MemResult m = mem->read32(addr);
                if (!m.ok)
                {
                    op.status = VfpStatus::MemFault;
                    op.op = "vldr";
                    op.detail = "single load faulted";
                    op.mem_fault = m.fault;
                    op.mem_addr = addr;
                    return op;
                }
                set_s(s_dst, m.value);
            }
            else
            {
                const MemResult m = mem->write32(addr, s_[s_dst]);
                if (!m.ok)
                {
                    op.status = VfpStatus::MemFault;
                    op.op = "vstr";
                    op.detail = "single store faulted";
                    op.mem_fault = m.fault;
                    op.mem_addr = addr;
                    return op;
                }
            }
            op.op = load ? "vldr.f32" : "vstr.f32";
            return op;
        }
        return fail(VfpStatus::Unimplemented, "", "LDC/STC shape outside the VFP set");
    }

    // ------------------------------------------------------------------
    // MCR/MRC space: VMOV core<->single, VMRS/VMSR.
    // ------------------------------------------------------------------
    if (top4 == 0xEu || top4 == 0xFu)
    {
        if (((w >> 4) & 1u) != 0u)
        {
            const unsigned opc1 = (w >> 21) & 7u;
            const bool to_core = ((w >> 20) & 1u) != 0u;
            const unsigned rt = vd_f; // bits 15:12 hold Rt in this shape
            const unsigned crm = w & 0xFu;
            const unsigned opc2 = (w >> 5) & 7u;
            if (opc1 == 0u && crm == 0u && ((w >> 5) & 3u) == 0u)
            {
                // VMOV Rt, Sn / VMOV Sn, Rt (Sn = (Vd<<1)|D with D at bit 7).
                if (!enabled)
                    return fail(VfpStatus::Disabled, "vmov", "FPEXC.EN = 0");
                const unsigned sn = (vn_f << 1) | ((w >> 7) & 1u);
                if (to_core)
                {
                    cpu.r[rt] = s_[sn];
                    op.op = "vmov rt, sn";
                }
                else
                {
                    set_s(sn, cpu.r[rt]);
                    op.op = "vmov sn, rt";
                }
                return op;
            }
            if (opc1 == 7u && crm == 0u && opc2 == 0u)
            {
                // VMRS/VMSR: reg = bits 19:16. Allowed with EN = 0 so a
                // disabled VFP can be re-enabled through FPEXC.
                const unsigned reg = vn_f;
                if (to_core)
                {
                    uint32_t value = 0;
                    switch (reg)
                    {
                    case 0:
                        value = FPSID_VALUE;
                        break;
                    case 1:
                        value = fpscr_;
                        break;
                    case 6:
                        value = MVFR1_VALUE;
                        break;
                    case 7:
                        value = MVFR0_VALUE;
                        break;
                    case 8:
                        value = fpexc_;
                        break;
                    default:
                        return fail(VfpStatus::Unimplemented, "vmrs",
                                    "system register not modelled");
                    }
                    if (rt == 15u) // MRC Rd=15 sets NZCV from bits 31:28
                        cpu.set_nzcv((value & 0x80000000u) != 0, (value & 0x40000000u) != 0,
                                     (value & 0x20000000u) != 0, (value & 0x10000000u) != 0);
                    else
                        cpu.r[rt] = value;
                    op.op = "vmrs";
                    return op;
                }
                const uint32_t value = cpu.r[rt & 0xFu];
                switch (reg)
                {
                case 1:
                    fpscr_ = value;
                    break;
                case 8:
                    fpexc_ = value & FPEXC_EN;
                    break;
                case 0:
                case 6:
                case 7:
                    return fail(VfpStatus::Unimplemented, "vmsr",
                                "ID register is read-only");
                default:
                    return fail(VfpStatus::Unimplemented, "vmsr",
                                "system register not modelled");
                }
                op.op = "vmsr";
                return op;
            }
            return fail(VfpStatus::Unimplemented, "",
                        "coprocessor transfer outside the VFP set");
        }

        // --------------------------------------------------------------
        // CDP space: VFP data processing.
        // --------------------------------------------------------------
        if (((w >> 9) & 7u) != 5u)
            return fail(VfpStatus::Undefined, "", "not a VFP data-processing encoding");
        const bool sz = ((w >> 8) & 1u) != 0u; // 1 = double, 0 = single
        const unsigned misc_op = (w >> 16) & 0xFu;
        const bool e_bit = nbit != 0u;
        const bool lo_bit = ((w >> 6) & 1u) != 0u;
        if (!enabled)
            return fail(VfpStatus::Disabled, "", "FPEXC.EN = 0");

        const unsigned op_mid = (w >> 20) & 3u;
        const bool two_reg_misc = ((w >> 23) & 1u) != 0u && op_mid == 3u;

        if (!two_reg_misc)
        {
            // Three registers of the same type: (bit23, bits21:20, bit6).
            const unsigned hi_bit = (w >> 23) & 1u;
            enum class Dp { Unimpl, Add, Sub, Mul, Div };
            Dp dp = Dp::Unimpl;
            const char* name = "";
            if (hi_bit == 0u && op_mid == 3u && !lo_bit)
            {
                dp = Dp::Add;
                name = sz ? "vadd.f64" : "vadd.f32";
            }
            else if (hi_bit == 0u && op_mid == 3u && lo_bit)
            {
                dp = Dp::Sub;
                name = sz ? "vsub.f64" : "vsub.f32";
            }
            else if (hi_bit == 0u && op_mid == 2u && !lo_bit)
            {
                dp = Dp::Mul;
                name = sz ? "vmul.f64" : "vmul.f32";
            }
            else if (hi_bit == 1u && op_mid == 0u && !lo_bit)
            {
                dp = Dp::Div;
                name = sz ? "vdiv.f64" : "vdiv.f32";
            }
            else if (hi_bit == 0u && (op_mid == 0u || op_mid == 1u || (op_mid == 2u && lo_bit)))
            {
                return fail(VfpStatus::Unimplemented, "",
                            "multiply-accumulate forms not modelled (trap)");
            }
            else
            {
                return fail(VfpStatus::Unimplemented, "",
                            "data-processing op not modelled (trap)");
            }

            std::feclearexcept(FE_ALL_EXCEPT);
            if (sz)
            {
                if (d_dst >= 16u || d_srcn >= 16u || d_srcm >= 16u)
                    return fail(VfpStatus::Unimplemented, name, "d16-d31 not modelled (D16)");
                const double a = double_of(d(d_srcn));
                const double b = double_of(d(d_srcm));
                double r = 0;
                switch (dp)
                {
                case Dp::Add:
                    r = a + b;
                    break;
                case Dp::Sub:
                    r = a - b;
                    break;
                case Dp::Mul:
                    r = a * b;
                    break;
                case Dp::Div:
                    r = a / b;
                    break;
                default:
                    break;
                }
                if ((fpscr_ & FPSCR_DN) != 0u && std::isnan(r))
                    r = qnan_d();
                set_d(d_dst, bits_of(r));
            }
            else
            {
                const float a = float_of(s_[s_srcn]);
                const float b = float_of(s_[s_srcm]);
                float r = 0;
                switch (dp)
                {
                case Dp::Add:
                    r = a + b;
                    break;
                case Dp::Sub:
                    r = a - b;
                    break;
                case Dp::Mul:
                    r = a * b;
                    break;
                case Dp::Div:
                    r = a / b;
                    break;
                default:
                    break;
                }
                if ((fpscr_ & FPSCR_DN) != 0u && std::isnan(r))
                    r = qnan_s();
                set_s(s_dst, bits_of(r));
            }
            add_fpscr_from_fenv();
            op.op = name;
            return op;
        }

        // Two-register miscellaneous: op = (bits19:16, bit7, bit6).
        if (!lo_bit)
            return fail(VfpStatus::Unimplemented, "", "two-register op not modelled (trap)");

        std::feclearexcept(FE_ALL_EXCEPT);
        switch (misc_op)
        {
        case 0: // VMOV (reg) / VABS
        case 1: // VNEG / VSQRT
        {
            const bool is_move = misc_op == 0u && !e_bit;
            const bool is_abs = misc_op == 0u && e_bit;
            const bool is_neg = misc_op == 1u && !e_bit;
            const bool is_sqrt = misc_op == 1u && e_bit;
            if (sz)
            {
                if (d_dst >= 16u || d_srcm >= 16u)
                    return fail(VfpStatus::Unimplemented, "", "d16-d31 not modelled (D16)");
                const double a = double_of(d(d_srcm));
                double r = a;
                if (is_abs)
                    r = std::fabs(a);
                else if (is_neg)
                    r = -a;
                else if (is_sqrt)
                    r = std::sqrt(a);
                if ((fpscr_ & FPSCR_DN) != 0u && std::isnan(r))
                    r = qnan_d();
                set_d(d_dst, bits_of(r));
                op.op = is_move ? "vmov.f64" : is_abs ? "vabs.f64" : is_neg ? "vneg.f64"
                                                                           : "vsqrt.f64";
            }
            else
            {
                const float a = float_of(s_[s_srcm]);
                float r = a;
                if (is_abs)
                    r = std::fabs(a);
                else if (is_neg)
                    r = -a;
                else if (is_sqrt)
                    r = std::sqrt(a);
                if ((fpscr_ & FPSCR_DN) != 0u && std::isnan(r))
                    r = qnan_s();
                set_s(s_dst, bits_of(r));
                op.op = is_move ? "vmov.f32" : is_abs ? "vabs.f32" : is_neg ? "vneg.f32"
                                                                           : "vsqrt.f32";
            }
            add_fpscr_from_fenv();
            return op;
        }
        case 4: // VCMP/VCMPE Rm
        case 5: // VCMP/VCMPE #0
        {
            const bool vs_zero = misc_op == 5u;
            if (vm_f != 0u && vs_zero)
                return fail(VfpStatus::Undefined, "", "VCMP #0 encoding");
            bool n = false, z = false, c = false, v = false;
            bool invalid = false;
            if (sz)
            {
                if (d_dst >= 16u || (!vs_zero && d_srcm >= 16u))
                    return fail(VfpStatus::Unimplemented, "", "d16-d31 not modelled (D16)");
                const double a = double_of(d(d_dst));
                const double b = vs_zero ? 0.0 : double_of(d(d_srcm));
                const bool any_nan = std::isnan(a) || std::isnan(b);
                const bool snan = is_nan_d(bits_of(a)) && (bits_of(a) & 0x0008000000000000ull) == 0;
                invalid = e_bit ? any_nan : snan;
                if (any_nan)
                {
                    n = false;
                    z = false;
                    c = true;
                    v = true;
                }
                else
                {
                    n = a < b;
                    z = a == b;
                    c = a >= b;
                    v = false;
                }
                op.op = e_bit ? (vs_zero ? "vcmpe.f64 #0" : "vcmpe.f64")
                              : (vs_zero ? "vcmp.f64 #0" : "vcmp.f64");
            }
            else
            {
                const float a = float_of(s_[s_dst]);
                const float b = vs_zero ? 0.0f : float_of(s_[s_srcm]);
                const bool any_nan = std::isnan(a) || std::isnan(b);
                const bool snan = is_snan_s(s_[s_dst]) || (!vs_zero && is_snan_s(s_[s_srcm]));
                invalid = e_bit ? any_nan : snan;
                if (any_nan)
                {
                    n = false;
                    z = false;
                    c = true;
                    v = true;
                }
                else
                {
                    n = a < b;
                    z = a == b;
                    c = a >= b;
                    v = false;
                }
                op.op = e_bit ? (vs_zero ? "vcmpe.f32 #0" : "vcmpe.f32")
                              : (vs_zero ? "vcmp.f32 #0" : "vcmp.f32");
            }
            set_nzcv(n, z, c, v);
            if (invalid)
                fpscr_ |= FPSCR_IOC;
            return op;
        }
        case 7: // VCVT between single and double (bit7 must be 1)
        {
            if (!e_bit)
                return fail(VfpStatus::Unimplemented, "", "VCVT size encoding (trap)");
            if (sz)
            {
                // double source -> single destination
                if (d_srcm >= 16u)
                    return fail(VfpStatus::Unimplemented, "", "d16-d31 not modelled (D16)");
                const double a = double_of(d(d_srcm));
                float r;
                if (std::isnan(a))
                    r = (fpscr_ & FPSCR_DN) != 0u ? qnan_s() : (float)a;
                else if (a >= 3.4028235677973366e38) // round-to-nearest overflow
                {
                    // threshold (2 - 2^-24) * 2^127; above it the conversion
                    // rounds to infinity and raises OFC+IXC.
                    r = std::numeric_limits<float>::infinity();
                    fpscr_ |= FPSCR_OFC | FPSCR_IXC;
                }
                else if (a <= -3.4028235677973366e38)
                {
                    r = -std::numeric_limits<float>::infinity();
                    fpscr_ |= FPSCR_OFC | FPSCR_IXC;
                }
                else
                {
                    r = (float)a;
                }
                if (!std::isnan(a))
                    add_fpscr_from_fenv();
                set_s(s_dst, bits_of(r));
                op.op = "vcvt.f32.f64";
            }
            else
            {
                // single source -> double destination (always exact)
                const float a = float_of(s_[s_srcm]);
                double r = (double)a;
                if ((fpscr_ & FPSCR_DN) != 0u && std::isnan(r))
                    r = qnan_d();
                if (d_dst >= 16u)
                    return fail(VfpStatus::Unimplemented, "", "d16-d31 not modelled (D16)");
                set_d(d_dst, bits_of(r));
                op.op = "vcvt.f64.f32";
            }
            return op;
        }
        case 8: // VCVT to floating-point from S32/U32 in a single register
        {
            const bool is_signed = e_bit;
            const uint32_t iv = s_[s_srcm];
            if (sz)
            {
                if (d_dst >= 16u)
                    return fail(VfpStatus::Unimplemented, "", "d16-d31 not modelled (D16)");
                const double r = is_signed ? (double)(int32_t)iv : (double)iv;
                set_d(d_dst, bits_of(r));
                op.op = is_signed ? "vcvt.f64.s32" : "vcvt.f64.u32";
            }
            else
            {
                const float r = is_signed ? (float)(int32_t)iv : (float)iv;
                set_s(s_dst, bits_of(r));
                add_fpscr_from_fenv(); // u32->f32 can be inexact
                op.op = is_signed ? "vcvt.f32.s32" : "vcvt.f32.u32";
            }
            return op;
        }
        case 12: // VCVT/VCVTR to U32
        case 13: // VCVT/VCVTR to S32
        {
            const bool to_signed = misc_op == 13u;
            const bool truncate = e_bit; // bit7: 1 = VCVT (to zero), 0 = VCVTR
            double a;
            if (sz)
            {
                if (d_srcm >= 16u)
                    return fail(VfpStatus::Unimplemented, "", "d16-d31 not modelled (D16)");
                a = double_of(d(d_srcm));
            }
            else
                a = (double)float_of(s_[s_srcm]);

            uint32_t result = 0;
            bool invalid = false;
            if (std::isnan(a))
            {
                result = 0;
                invalid = true;
            }
            else
            {
                double r;
                if (truncate)
                    r = std::trunc(a);
                else
                {
                    switch ((fpscr_ >> 22) & 3u)
                    {
                    case 0: // nearest, ties to even
                    {
                        r = std::floor(a);
                        const double frac = a - r;
                        if (frac > 0.5 || (frac == 0.5 && std::fmod(r, 2.0) != 0.0))
                            r += 1.0;
                        break;
                    }
                    case 1:
                        r = std::ceil(a);
                        break;
                    case 2:
                        r = std::floor(a);
                        break;
                    default:
                        r = std::trunc(a);
                        break;
                    }
                }
                const double lo = to_signed ? -2147483648.0 : 0.0;
                const double hi = to_signed ? 2147483647.0 : 4294967295.0;
                if (r < lo)
                {
                    result = to_signed ? 0x80000000u : 0u;
                    invalid = true;
                }
                else if (r > hi)
                {
                    result = to_signed ? 0x7FFFFFFFu : 0xFFFFFFFFu;
                    invalid = true;
                }
                else
                {
                    result = to_signed ? (uint32_t)(int32_t)r : (uint32_t)r;
                    if (a != r)
                        fpscr_ |= FPSCR_IXC;
                }
            }
            set_s(s_dst, result);
            if (invalid)
                fpscr_ |= FPSCR_IOC;
            op.op = to_signed ? (truncate ? "vcvt.s32" : "vcvtr.s32")
                              : (truncate ? "vcvt.u32" : "vcvtr.u32");
            return op;
        }
        default:
            return fail(VfpStatus::Unimplemented, "",
                        "two-register op not modelled (trap)");
        }
    }

    return fail(VfpStatus::Undefined, "", "unallocated coprocessor encoding");
}

void Vfp::identify(uint32_t word, char* buf, unsigned cap) const
{
    if (!buf || cap == 0)
        return;
    buf[0] = '\0';
    // Reuse execute()'s decode table by describing only the shape here; the
    // trace uses format_insn() for the full form, this is for debug listings.
    const unsigned cp = (word >> 8) & 0xFu;
    if (((word >> 25) & 7u) == 7u && (cp == 10u || cp == 11u))
        std::snprintf(buf, cap, "vfp p%u", cp);
}

} // namespace recomp
} // namespace psds