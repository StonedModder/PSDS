/*
 * PSDS recompiler - VFPv3-D16 floating point: register file, load/store,
 * moves and the arithmetic a game uses.
 * Copyright (C) 2026 BlackBearReloaded
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The 3DS ARM11 ships VFP; this module models the VFPv3 register file a
 * binary touches: 32 single-precision registers (s0-s31) aliased into 16
 * double-precision registers (d0-d15), FPSCR (flags, rounding mode, DN) and
 * FPEXC (EN). Operations covered:
 *
 *   moves      VMOV (single/single, double/double, core<->single,
 *              core<->double pair)
 *   memory     VLDR/VSTR (single and double, pre-indexed [Rn, #+/-imm8*4])
 *   arithmetic VADD/VSUB/VMUL/VDIV/VSQRT (single and double), VABS/VNEG
 *   compare    VCMP/VCMP #0/VCMP(E) (FPSCR NZCV)
 *   convert    VCVT between single/double, VCVT to S32/U32 (truncating and
 *              FPSCR-rounding forms), VCVT from S32/U32
 *   system     VMRS/VMSR (FPSID/FPSCR/FPEXC/MVFR0/MVFR1)
 *
 * Results are IEEE-754: single-precision ops compute in host `float`,
 * double-precision in host `double`, so rounding is the real one and the
 * test suite pins the results against Python floats (see
 * tests/recompiler/tools/gen_vfp_expected.py). Exception flags accumulate
 * into FPSCR the same way via the host FP environment (invalid -> IOC,
 * divide-by-zero -> DZC, overflow -> OFC, underflow -> UFC, inexact -> IXC).
 * FPSCR.DN (default NaN) replaces NaN results with the ARM default NaN.
 *
 * Anything outside this set - scalar-by-element forms, fused multiply-add,
 * short vectors, NEON, coprocessors other than 10/11 - is trapped and
 * reported in the VfpOp value. Nothing here throws, aborts or crashes.
 * Encodings were verified against llvm-mc (clang 20); representative words
 * are pinned in tests/recompiler/test_vfp.cpp.
 * C++17, no exceptions.
 */
#ifndef PSDS_RECOMPILER_VFP_HPP
#define PSDS_RECOMPILER_VFP_HPP

#include "ir.h"
#include "mem.h"

#include <cstdint>

namespace psds {
namespace recomp {

struct Cpu;

enum class VfpStatus : uint8_t
{
    Ok = 0,
    Unimplemented, // decoded shape outside the modelled set (trap + report)
    Undefined,     // not a modelled VFP instruction at all
    Disabled,      // FPEXC.EN = 0: VFP is off, access is reported
    MemFault       // VLDR/VSTR faulted (fault value in mem_fault/mem_addr)
};

struct VfpOp
{
    VfpStatus status = VfpStatus::Ok;
    const char* op = ""; // executed mnemonic, e.g. "vadd.f64"
    const char* detail = "";
    Fault mem_fault = Fault::None;
    uint32_t mem_addr = 0;
};

class Vfp
{
public:
    Vfp();
    void reset();

    // Register file (VFPv3-D16: d16-d31 accesses are reported, not modelled).
    uint32_t s(unsigned n) const;
    void set_s(unsigned n, uint32_t v);
    uint64_t d(unsigned n) const;
    void set_d(unsigned n, uint64_t v);

    uint32_t fpscr() const { return fpscr_; }
    void set_fpscr(uint32_t v) { fpscr_ = v; }
    uint32_t fpexc() const { return fpexc_; }
    void set_fpexc(uint32_t v) { fpexc_ = v; }

    static constexpr uint32_t FPSCR_IOC = 0x00000001u; // invalid operation
    static constexpr uint32_t FPSCR_DZC = 0x00000002u; // divide by zero
    static constexpr uint32_t FPSCR_OFC = 0x00000004u; // overflow
    static constexpr uint32_t FPSCR_UFC = 0x00000008u; // underflow
    static constexpr uint32_t FPSCR_IXC = 0x00000010u; // inexact
    static constexpr uint32_t FPSCR_IDC = 0x00000080u; // input denormal
    static constexpr uint32_t FPSCR_N = 0x80000000u;
    static constexpr uint32_t FPSCR_Z = 0x40000000u;
    static constexpr uint32_t FPSCR_C = 0x20000000u;
    static constexpr uint32_t FPSCR_V = 0x10000000u;
    static constexpr uint32_t FPSCR_RMODE = 0x00C00000u; // rounding mode
    static constexpr uint32_t FPSCR_FZ = 0x01000000u;    // flush-to-zero
    static constexpr uint32_t FPSCR_DN = 0x02000000u;    // default NaN

    static constexpr uint32_t FPEXC_EN = 0x40000000u;

    // Read-only ID registers (pinned constants; games only pattern-match).
    static constexpr uint32_t FPSID_VALUE = 0x41020200u; // ARM, VFPv3
    static constexpr uint32_t MVFR0_VALUE = 0x00000230u; // 16x d, s+d support
    static constexpr uint32_t MVFR1_VALUE = 0x00000000u; // no NEON/FP16

    // Execute one decoded coprocessor instruction (Kind::Coproc, cp 10/11
    // from decode.h) - the decode-path hook. `mem` may be null: then memory
    // ops report a mem fault value instead of touching the guest map.
    VfpOp execute(const Insn& in, Cpu& cpu, GuestMemory* mem);

    // Same as execute() but from a raw A32 encoding word.
    VfpOp execute_word(uint32_t word, Cpu& cpu, GuestMemory* mem);

    // Decode only (for trace/debug): fills `op` with the mnemonic for
    // supported instructions, or "" when this word is outside the model set.
    void identify(uint32_t word, char* buf, unsigned cap) const;

private:
    uint32_t s_[32] = {0};
    uint32_t fpscr_ = 0;
    uint32_t fpexc_ = FPEXC_EN;

    void set_nzcv(bool n, bool z, bool c, bool v);
    void add_fpscr_from_fenv();
    float qnan_s() const;
    double qnan_d() const;
    VfpOp exec_dp(uint32_t word, bool sz_two_reg, VfpOp op);
};

const char* vfp_status_name(VfpStatus s);

} // namespace recomp
} // namespace psds

#endif // PSDS_RECOMPILER_VFP_HPP
