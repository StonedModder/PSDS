/*
 * PSDS recompiler - typed intermediate representation for decoded guest code.
 * Copyright (C) 2026 BlackBearReloaded
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Every ARM (A32) and Thumb/Thumb-2 (T32) instruction the decoder accepts maps
 * to one Insn: a precise Op (what it does), a Kind (which class it belongs to)
 * and typed operand fields. The interpreter executes only this IR, so the
 * decoder is the single place that knows instruction encodings.
 *
 * C++17, no exceptions.
 */
#ifndef PSDS_RECOMPILER_IR_H
#define PSDS_RECOMPILER_IR_H

#include <cstdint>

namespace psds {
namespace recomp {

// ARM condition codes, in encoding order (0..14); Nv is the 0xF "never /
// unconditional extension space" marker.
enum class Cond : uint8_t
{
    Eq = 0, Ne, Cs, Cc, Mi, Pl, Vs, Vc, Hi, Ls, Ge, Lt, Gt, Le,
    Al = 14,
    Nv = 15,
};

// Operand-2 / standalone shift types, in encoding order. Ror with shift 0 is
// the RRX rotate-through-carry form.
enum class ShiftType : uint8_t { Lsl = 0, Lsr, Asr, Ror };

// Instruction classes. The decoder never returns a Kind without an Op.
enum class Kind : uint8_t
{
    Unallocated = 0,
    DataProc,    // and/eor/add/cmp/mov/... incl. standalone shifts
    Mul,         // mul/mla/mls/umull/... (32x32 and 64-bit results)
    LdSt,        // ldr/str byte/half/signed/double, all addressing modes
    LdStMulti,   // ldm/stm incl. push/pop forms
    Branch,      // b/bl/bx/blx/blx-imm
    Swi,         // svc
    Psr,         // mrs/msr
    Hint,        // nop, it (it is recorded as a hint; state lives in the CPU)
    Coproc,      // mrc/mcr/ldc/stc/cdp - decoded for tracing, traps at runtime
};

// Precise operations. Keep in sync with op_name() in ir.cpp.
enum class Op : uint8_t
{
    Undefined = 0,
    // data processing
    And, Eor, Sub, Rsb, Add, Adc, Sbc, Rsc,
    Tst, Teq, Cmp, Cmn,
    Orr, Mov, Bic, Mvn, Orn,
    Lsl, Lsr, Asr, Ror, // Thumb ALU register-shifted ops (always set flags)
    Adr,               // pc/sp-relative address: rd = align4(pc+4)/sp +/- imm
    Movt,              // move to top halfword
    // multiply
    Mul, Mla, Mls, SMull, SMlal, UMull, UMlal,
    // loads and stores
    Ldr, Ldrb, Ldrh, Ldrsb, Ldrsh,
    Str, Strb, Strh,
    Ldrd, Strd,
    Ldm, Stm,
    // control flow
    B, Bl, Bx, BlxImm,
    Cbz, Cbnz, // Thumb compare-and-branch on zero
    Swi,
    // psr / hint / coprocessor
    Mrs, Msr, Clz, Nop, It,
    Cdp, Mcr, Mrc, Ldc, Stc,
};

// LDM/STM addressing modes (encoding order: IA, IB, DA, DB).
enum class AddrMode : uint8_t { Ia = 0, Ib, Da, Db };

// Addressing shape for the single-transfer family (LdSt):
//   pre=true  w=false  -> [Rn, #off]        (offset)
//   pre=true  w=true   -> [Rn, #off]!       (pre-indexed, writeback)
//   pre=false w=true   -> [Rn], #off        (post-indexed)
struct Insn
{
    Op op = Op::Undefined;
    Kind kind = Kind::Unallocated;
    Cond cond = Cond::Al;

    // Registers: rd = destination (or Rd for stores), rn = base/first source,
    // rm/rs = source registers (op2, shifts, multiplies), rdhi = second
    // destination for long multiplies and ldrd/strd.
    uint8_t rd = 0;
    uint8_t rn = 0;
    uint8_t rm = 0;
    uint8_t rs = 0;
    uint8_t rdhi = 0;

    // Immediate: expanded data-processing immediate, load/store offset,
    // absolute branch target (B/Bl/BlxImm), or SWI number.
    uint32_t imm = 0;

    // Data-processing operand 2 / load-store register offset:
    //   op2_imm       -> operand is `imm`
    //   reg_offset    -> operand is `rm` shifted by `shift`/`shift_imm`
    //                    (or by register `rs` when shift_by_reg).
    bool op2_imm = false;
    bool reg_offset = false;
    // When op2_imm: true when the immediate expansion rotated (shifter carry
    // out is then bit 31 of `imm` instead of the incoming carry).
    bool op2_carry_out = false;
    ShiftType shift = ShiftType::Lsl;
    uint8_t shift_imm = 0;
    bool shift_by_reg = false;

    bool s = false; // set condition flags
    bool w = false; // writeback
    bool pre = true; // pre/post index for LdSt
    bool up = true; // add (true) or subtract offset
    // Two-operand display form ("adds r0, #0x1", "and r0, r1"): the first
    // source register is the destination itself and is not printed.
    bool two_op = false;

    AddrMode addr_mode = AddrMode::Ia; // LdStMulti
    uint16_t reglist = 0;              // LdStMulti / push / pop

    // Coprocessor fields (Kind::Coproc).
    uint8_t cp = 0;
    uint8_t crn = 0;
    uint8_t crm = 0;
    uint8_t opc1 = 0;
    uint8_t opc2 = 0;

    uint32_t raw = 0;  // original encoding word(s), low halfword first for T32
    uint8_t size = 0;  // encoded size in bytes: 2 or 4 (0 = invalid)
    bool thumb = false; // decoded in Thumb state
};

// Disassembly text for one instruction, e.g. "ldrneh r0, [r1, #-2]!". The
// format is stable: the debug server compares these lines against real
// emulator traces.
void format_insn(const Insn& insn, char* buf, unsigned cap);

// Mnemonic only (no operands, no condition suffix), e.g. "ldr", "umull".
const char* op_name(Op op);

// Class name for reports, e.g. "LdStMulti".
const char* kind_name(Kind kind);

} // namespace recomp
} // namespace psds

#endif // PSDS_RECOMPILER_IR_H
