/*
 * PSDS recompiler - ARMv6K (A32) + Thumb / Thumb-2 (T32) instruction decoder.
 * Copyright (C) 2026 BlackBearReloaded
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Every accepted encoding maps to one typed Insn (see ir.h). Encodings were
 * cross-checked against llvm-mc (clang 20) assembled samples; tests in
 * tests/recompiler/test_recompiler.cpp pin one sample per form.
 * C++17, no exceptions.
 */
#include "decode.h"

namespace psds {
namespace recomp {
namespace {

uint32_t ror32(uint32_t v, unsigned n)
{
    n &= 31u;
    return n == 0 ? v : (v >> n) | (v << (32u - n));
}

int32_t sext32(uint32_t v, unsigned bits)
{
    const uint32_t m = 1u << (bits - 1u);
    return (int32_t)((v ^ m) - m);
}

unsigned b(uint32_t w, unsigned hi, unsigned lo)
{
    return (w >> lo) & ((1u << (hi - lo + 1u)) - 1u);
}

// A32 data-processing opcodes (bits 24-21), in encoding order.
const Op kDataProcOps[16] = {
    Op::And, Op::Eor, Op::Sub, Op::Rsb, Op::Add, Op::Adc, Op::Sbc, Op::Rsc,
    Op::Tst, Op::Teq, Op::Cmp, Op::Cmn, Op::Orr, Op::Mov, Op::Bic, Op::Mvn,
};

// A32 operand-2 register shift: bits 11-4 of a data-processing / load-store
// register-offset instruction. Returns false for encodings this decoder does
// not accept (shift by register in load/store offsets, reserved patterns).
bool decode_arm_op2_reg(Insn& in, uint32_t word)
{
    in.op2_imm = false;
    in.rm = (uint8_t)b(word, 3, 0);
    in.shift = (ShiftType)b(word, 6, 5);
    in.shift_imm = (uint8_t)b(word, 11, 7);
    in.shift_by_reg = b(word, 4, 4) != 0 && b(word, 7, 7) == 0;
    if (in.shift_by_reg)
    {
        in.rs = (uint8_t)b(word, 11, 8);
        in.shift_imm = 0;
        if (b(word, 7, 7) != 0)
            return false;
    }
    return true;
}

void decode_arm_op2_imm(Insn& in, uint32_t word)
{
    in.op2_imm = true;
    uint32_t carry = 0;
    in.imm = expand_imm_arm(word & 0xFFFu, &carry, 0);
    in.op2_carry_out = b(word, 11, 8) != 0; // rotation present
    (void)carry;
}

void set_ldst_addr(Insn& in, bool pre, bool up, bool wb, uint32_t offset, bool reg_off)
{
    in.pre = pre;
    in.up = up;
    in.w = pre ? wb : true; // post-index always writes back
    in.reg_offset = reg_off;
    if (!reg_off)
        in.imm = offset;
}

// Top-level T32 16-bit decode groups (Thumb's major opcodes split finer than
// bits 15-11, so this maps each encoding space to a distinct group id).
unsigned group16(uint16_t h)
{
    if ((h & 0xF800u) == 0x1800u)
        return 0x03; // add/sub register or imm3
    if ((h & 0xE000u) == 0x0000u)
        return 0x00; // shift by immediate (lsl/lsr/asr)
    if ((h & 0xE000u) == 0x2000u)
        return 0x04; // mov/cmp/add/sub rd, #imm8
    if ((h & 0xFC00u) == 0x4000u)
        return 0x05; // alu operations
    if ((h & 0xFC00u) == 0x4400u)
        return 0x06; // hi-register add/cmp/mov, bx/blx
    if ((h & 0xF800u) == 0x4800u)
        return 0x07; // ldr rd, [pc, #imm]
    if ((h & 0xF000u) == 0x5000u)
        return 0x08; // load/store with register offset
    if ((h & 0xE000u) == 0x6000u)
        return 0x09; // load/store with imm5 offset
    if ((h & 0xF000u) == 0x8000u)
        return 0x0A; // ldrh/strh with imm5 offset
    if ((h & 0xF000u) == 0x9000u)
        return 0x0B; // sp-relative load/store
    if ((h & 0xF000u) == 0xA000u)
        return 0x0C; // adr / add rd, sp, #imm
    if ((h & 0xF000u) == 0xB000u)
        return 0x0D; // misc: add sp, push/pop, it, hints
    if ((h & 0xF000u) == 0xC000u)
        return 0x0E; // ldm/stm ia
    if ((h & 0xF000u) == 0xD000u)
        return 0x0F; // conditional branch / swi
    if ((h & 0xF800u) == 0xE000u)
        return 0x10; // unconditional branch
    return 0xFF;
}

} // namespace

bool thumb32_prefix(uint16_t hw1)
{
    const unsigned top = ((unsigned)hw1 >> 11) & 0x1Fu;
    return top == 0x1Du || top == 0x1Eu || top == 0x1Fu;
}

uint32_t expand_imm_arm(uint32_t imm12, uint32_t* carry, uint32_t carry_in)
{
    const unsigned rot = (imm12 >> 8) & 0xFu;
    const uint32_t imm8 = imm12 & 0xFFu;
    if (rot == 0)
    {
        if (carry)
            *carry = carry_in;
        return imm8;
    }
    const uint32_t value = ror32(imm8, rot * 2u);
    if (carry)
        *carry = value >> 31;
    return value;
}

uint32_t expand_imm_thumb(uint32_t imm12, uint32_t* carry, uint32_t carry_in)
{
    // imm12 = i:imm3:imm8. When imm12[11:10] == 00 (i == 0, imm3 < 4) the four
    // special cases apply; otherwise the value is ROR('1':imm8[6:0],
    // i:imm3:imm8[7]) per the ARMv7 ThumbExpandImm rule (the top bit of imm8
    // extends the rotation count and a leading 1 is inserted).
    const uint32_t imm8 = imm12 & 0xFFu;
    const unsigned i = (imm12 >> 11) & 1u;
    const unsigned imm3 = (imm12 >> 8) & 7u;
    if (i == 0 && imm3 < 4u)
    {
        uint32_t value;
        switch (imm3)
        {
        case 0: value = imm8; break;
        case 1: value = (imm8 << 8) | imm8; break;
        case 2: value = (imm8 << 24) | (imm8 << 8); break;
        default: value = imm8 * 0x01010101u; break;
        }
        if (carry)
            *carry = carry_in; // no rotation: carry unchanged
        return value;
    }
    const unsigned rot5 = ((imm12 >> 7) & 0x1Fu); // i:imm3:imm8[7]
    const uint32_t unrotated = 0x80u | (imm8 & 0x7Fu);
    const uint32_t value = ror32(unrotated, rot5);
    if (carry)
        *carry = value >> 31;
    return value;
}

Insn decode_arm(uint32_t word, uint32_t pc)
{
    Insn in;
    in.raw = word;
    in.size = 4;
    in.thumb = false;
    in.cond = (Cond)b(word, 31, 28);

    if (in.cond == Cond::Nv)
    {
        // Unconditional extension space: only BLX (immediate) is decoded.
        in.cond = Cond::Al;
        if (b(word, 27, 25) == 5u)
        {
            const uint32_t h = b(word, 24, 24);
            const int32_t off = sext32(((word & 0xFFFFFFu) << 2) | (h << 1), 26);
            in.op = Op::BlxImm;
            in.kind = Kind::Branch;
            in.imm = (((pc + 8) & ~3u) + (uint32_t)off);
        }
        return in;
    }

    const unsigned top3 = b(word, 27, 25);

    if (top3 <= 1u) // data processing / psr / multiply / extra load-store
    {
        // BX / BLX (register)
        if ((word & 0x0FFFFFF0u) == 0x012FFF10u || (word & 0x0FFFFFF0u) == 0x012FFF30u)
        {
            in.op = Op::Bx;
            in.kind = Kind::Branch;
            in.rm = (uint8_t)b(word, 3, 0);
            in.rs = (uint8_t)b(word, 5, 5); // 1 = link (BLX)
            return in;
        }
        // CLZ
        if ((word & 0x0FFF0FF0u) == 0x016F0F10u)
        {
            in.op = Op::Clz;
            in.kind = Kind::DataProc;
            in.rd = (uint8_t)b(word, 15, 12);
            in.rm = (uint8_t)b(word, 3, 0);
            return in;
        }
        // Multiply family (bits 7-4 == 1001)
        if (top3 == 0u && b(word, 7, 4) == 9u)
        {
            const unsigned m = b(word, 24, 21);
            in.kind = Kind::Mul;
            in.rm = (uint8_t)b(word, 3, 0); // multiplicand 1
            in.rs = (uint8_t)b(word, 11, 8); // multiplicand 2
            switch (m)
            {
            case 0x0: // MUL rd, rm, rs
                in.op = Op::Mul;
                in.rd = (uint8_t)b(word, 19, 16);
                in.rn = in.rm;
                in.rm = in.rs;
                in.rs = 0;
                break;
            case 0x1: // MLA rd, rm, rs, rn
                in.op = Op::Mla;
                in.rd = (uint8_t)b(word, 19, 16);
                in.rs = (uint8_t)b(word, 15, 12); // accumulate reg
                {
                    const uint8_t rm1 = in.rm;
                    in.rn = rm1;
                    in.rm = (uint8_t)b(word, 11, 8);
                }
                break;
            case 0x4: case 0x5: case 0x6: case 0x7:
                // UMULL/UMLAL/SMULL/SMLAL: rdlo = bits 15-12, rdhi = 19-16.
                in.op = (m == 0x4) ? Op::UMull
                        : (m == 0x5) ? Op::UMlal
                        : (m == 0x6) ? Op::SMull
                                     : Op::SMlal;
                in.rd = (uint8_t)b(word, 15, 12);
                in.rdhi = (uint8_t)b(word, 19, 16);
                in.rn = in.rm;
                in.rm = in.rs;
                in.rs = 0;
                break;
            default:
                in.op = Op::Undefined;
                in.kind = Kind::Unallocated; // swp/swpb
                break;
            }
            return in;
        }
        // Halfword / signed / double transfers (bits 7-4 = 1SH1)
        if (b(word, 4, 4) == 1u && b(word, 7, 7) == 1u)
        {
            const unsigned sh = b(word, 6, 5);
            const bool load = b(word, 20, 20) != 0;
            if (sh == 0u)
            {
                in.op = Op::Undefined; // reserved
                in.kind = Kind::Unallocated;
                return in;
            }
            in.kind = Kind::LdSt;
            switch (sh)
            {
            case 1u: in.op = load ? Op::Ldrh : Op::Strh; break;
            case 2u: in.op = load ? Op::Ldrsb : Op::Ldrd; break;
            default: in.op = load ? Op::Ldrsh : Op::Strd; break;
            }
            in.rn = (uint8_t)b(word, 19, 16);
            in.rd = (uint8_t)b(word, 15, 12);
            if (in.op == Op::Ldrd || in.op == Op::Strd)
                in.rdhi = (uint8_t)(in.rd + 1u);
            const bool imm_form = b(word, 22, 22) != 0;
            const uint32_t offset =
                imm_form ? ((b(word, 11, 8) << 4) | b(word, 3, 0)) : 0u;
            set_ldst_addr(in, b(word, 24, 24) != 0, b(word, 23, 23) != 0,
                          b(word, 21, 21) != 0, offset, !imm_form);
            if (!imm_form)
                in.rm = (uint8_t)b(word, 3, 0);
            return in;
        }
        if (b(word, 7, 7) == 1u && b(word, 4, 4) == 1u)
        {
            in.op = Op::Undefined; // remaining swap space
            in.kind = Kind::Unallocated;
            return in;
        }

        // Data processing (immediate or shifted register).
        const unsigned op = b(word, 24, 21);
        const bool s = b(word, 20, 20) != 0;
        in.rd = (uint8_t)b(word, 15, 12);
        in.rn = (uint8_t)b(word, 19, 16);
        in.s = s;

        if (op == 0x8u && !s) // MRS
        {
            if (in.rn == 15u && b(word, 11, 4) == 0u && b(word, 22, 22) == 0u)
            {
                in.op = Op::Mrs;
                in.kind = Kind::Psr;
            }
            return in;
        }
        if (op == 0x9u && !s) // MSR (register or immediate)
        {
            in.op = Op::Msr;
            in.kind = Kind::Psr;
            in.rn = (uint8_t)b(word, 19, 16); // field mask
            if (b(word, 22, 22) != 0)
            {
                in.op = Op::Undefined; // SPSR not modelled
                in.kind = Kind::Unallocated;
                return in;
            }
            if (b(word, 25, 25) != 0)
            {
                in.op2_imm = true;
                in.imm = expand_imm_arm(word & 0xFFFu, nullptr, 0);
            }
            else
            {
                in.rm = (uint8_t)b(word, 3, 0);
            }
            return in;
        }
        if (op >= 0x8u && op <= 0xBu)
        {
            if (!s || in.rd != 0u)
            {
                in.op = Op::Undefined; // tests always set flags and have no rd
                in.kind = Kind::Unallocated;
                return in;
            }
        }

        in.op = kDataProcOps[op];
        in.kind = Kind::DataProc;
        if (b(word, 25, 25) != 0)
        {
            decode_arm_op2_imm(in, word);
        }
        else if (!decode_arm_op2_reg(in, word))
        {
            in.op = Op::Undefined;
            in.kind = Kind::Unallocated;
        }
        return in;
    }

    if (top3 == 2u || top3 == 3u) // load/store word/byte
    {
        if (top3 == 3u && b(word, 4, 4) == 1u)
        {
            in.op = Op::Undefined; // media extension space
            in.kind = Kind::Unallocated;
            return in;
        }
        const bool load = b(word, 20, 20) != 0;
        const bool byte = b(word, 22, 22) != 0;
        in.kind = Kind::LdSt;
        in.op = load ? (byte ? Op::Ldrb : Op::Ldr) : (byte ? Op::Strb : Op::Str);
        in.rn = (uint8_t)b(word, 19, 16);
        in.rd = (uint8_t)b(word, 15, 12);
        if (top3 == 2u)
        {
            set_ldst_addr(in, b(word, 24, 24) != 0, b(word, 23, 23) != 0,
                          b(word, 21, 21) != 0, word & 0xFFFu, false);
        }
        else
        {
            if (!decode_arm_op2_reg(in, word) || in.shift != ShiftType::Lsl)
            {
                in.op = Op::Undefined;
                in.kind = Kind::Unallocated;
                return in;
            }
            set_ldst_addr(in, b(word, 24, 24) != 0, b(word, 23, 23) != 0,
                          b(word, 21, 21) != 0, 0, true);
        }
        return in;
    }

    if (top3 == 4u) // LDM / STM
    {
        if (b(word, 22, 22) != 0)
        {
            in.op = Op::Undefined; // user-register / SPSR forms not modelled
            in.kind = Kind::Unallocated;
            return in;
        }
        in.kind = Kind::LdStMulti;
        in.op = b(word, 20, 20) != 0 ? Op::Ldm : Op::Stm;
        in.rn = (uint8_t)b(word, 19, 16);
        in.w = b(word, 21, 21) != 0;
        in.reglist = (uint16_t)word;
        const unsigned pu = (b(word, 24, 24) << 1) | b(word, 23, 23);
        in.addr_mode = (AddrMode)(pu ^ 1u); // 01 -> Ia(0), 11 -> Ib(1), 00 -> Da(2), 10 -> Db(3)
        return in;
    }

    if (top3 == 5u) // B / BL
    {
        const int32_t off = sext32((word & 0xFFFFFFu) << 2, 26);
        in.kind = Kind::Branch;
        in.op = b(word, 24, 24) != 0 ? Op::Bl : Op::B;
        in.imm = (pc + 8) + (uint32_t)off;
        return in;
    }

    if (top3 == 6u) // LDC / STC
    {
        in.kind = Kind::Coproc;
        in.op = b(word, 20, 20) != 0 ? Op::Ldc : Op::Stc;
        in.cp = (uint8_t)b(word, 11, 8);
        in.rn = (uint8_t)b(word, 19, 16);
        in.crn = (uint8_t)b(word, 15, 12);
        in.imm = (word & 0xFFu) << 2;
        return in;
    }

    // top3 == 7
    if (b(word, 24, 24) != 0) // SWI
    {
        in.op = Op::Swi;
        in.kind = Kind::Swi;
        in.imm = word & 0xFFFFFFu;
        return in;
    }
    if (b(word, 4, 4) != 0) // MCR / MRC
    {
        in.kind = Kind::Coproc;
        in.op = b(word, 20, 20) != 0 ? Op::Mrc : Op::Mcr;
        in.cp = (uint8_t)b(word, 11, 8);
        in.crn = (uint8_t)b(word, 19, 16);
        in.rd = (uint8_t)b(word, 15, 12);
        in.crm = (uint8_t)b(word, 3, 0);
        in.opc1 = (uint8_t)b(word, 23, 21);
        in.opc2 = (uint8_t)b(word, 7, 5);
        return in;
    }
    in.kind = Kind::Coproc; // CDP
    in.op = Op::Cdp;
    in.cp = (uint8_t)b(word, 11, 8);
    in.crn = (uint8_t)b(word, 19, 16);
    in.rd = (uint8_t)b(word, 15, 12);
    in.crm = (uint8_t)b(word, 3, 0);
    in.opc1 = (uint8_t)b(word, 23, 20);
    in.opc2 = (uint8_t)b(word, 7, 5);
    return in;
}

Insn decode_thumb(uint16_t hw1, uint16_t hw2, uint32_t pc)
{
    Insn in;
    in.raw = (uint32_t)hw1 | ((uint32_t)hw2 << 16);
    in.thumb = true;
    in.cond = Cond::Al;

    if (thumb32_prefix(hw1))
    {
        in.size = 4;
        const uint32_t h1 = hw1, h2 = hw2;

        if (b(h1, 15, 11) == 0x1Du) // 11101: ldrd/strd, ldm/stm
        {
            if (b(h1, 10, 9) == 0u && b(h1, 6, 6) == 1u)
            {
                // LDRD/STRD T1: 11101 00 P U 1 W L Rn | Rt Rt2 imm8(x4)
                in.kind = Kind::LdSt;
                in.op = b(h1, 4, 4) != 0 ? Op::Ldrd : Op::Strd;
                in.rn = (uint8_t)b(h1, 3, 0);
                in.rd = (uint8_t)b(h2, 15, 12);
                in.rdhi = (uint8_t)b(h2, 11, 8);
                set_ldst_addr(in, b(h1, 8, 8) != 0, b(h1, 7, 7) != 0, b(h1, 5, 5) != 0,
                              b(h2, 7, 0) << 2, false);
                return in;
            }
            if (b(h1, 10, 9) == 0u && b(h1, 6, 6) == 0u && b(h1, 8, 8) != b(h1, 7, 7))
            {
                // LDM/STM T2: (0,1) = Ia, (1,0) = Db.
                in.kind = Kind::LdStMulti;
                in.op = b(h1, 4, 4) != 0 ? Op::Ldm : Op::Stm;
                in.rn = (uint8_t)b(h1, 3, 0);
                in.w = b(h1, 5, 5) != 0;
                in.reglist = (uint16_t)h2;
                in.addr_mode = b(h1, 7, 7) != 0 ? AddrMode::Ia : AddrMode::Db;
                return in;
            }
            return in; // undefined
        }

        if (b(h1, 15, 11) == 0x1Eu) // 11110: branches or wide data processing
        {
            if (b(h2, 15, 15) != 0)
            {
                const unsigned s = b(h1, 10, 10);
                const unsigned j1 = b(h2, 13, 13);
                const unsigned j2 = b(h2, 11, 11);
                const unsigned i1 = (j1 ^ s) ^ 1u;
                const unsigned i2 = (j2 ^ s) ^ 1u;
                in.kind = Kind::Branch;
                if (b(h2, 14, 14) == 0u)
                {
                    if (b(h2, 12, 12) == 0u)
                    {
                        // B T3: conditional wide. The two J bits fill the
                        // offset MSBs directly with hw2[11] first (validated
                        // against llvm-mc + capstone 5 for all J combinations).
                        in.op = Op::B;
                        in.cond = (Cond)b(h1, 9, 6);
                        const uint32_t imm21 =
                            (s << 20) | (b(h2, 11, 11) << 19) | (b(h2, 13, 13) << 18) |
                            (b(h1, 5, 0) << 12) | (b(h2, 10, 0) << 1);
                        in.imm = (pc + 4) + (uint32_t)sext32(imm21, 21);
                    }
                    else
                    {
                        // B T4: unconditional wide (I1/I2 = NOT(J^S)).
                        in.op = Op::B;
                        const uint32_t imm25 = (s << 24) | (i1 << 23) | (i2 << 22) |
                                               (b(h1, 9, 0) << 12) | (b(h2, 10, 0) << 1);
                        in.imm = (pc + 4) + (uint32_t)sext32(imm25, 25);
                    }
                }
                else
                {
                    if (b(h2, 12, 12) != 0)
                    {
                        // BL T2.
                        in.op = Op::Bl;
                        const uint32_t imm25 = (s << 24) | (i1 << 23) | (i2 << 22) |
                                               (b(h1, 9, 0) << 12) | (b(h2, 10, 0) << 1);
                        in.imm = (pc + 4) + (uint32_t)sext32(imm25, 25);
                    }
                    else
                    {
                        // BLX T2: same offset field as BL T2 (hw2 bit 0 is 0);
                        // target is word aligned and switches to A32.
                        in.op = Op::BlxImm;
                        const uint32_t imm25 = (s << 24) | (i1 << 23) | (i2 << 22) |
                                               (b(h1, 9, 0) << 12) | (b(h2, 10, 0) << 1);
                        in.imm = (((pc + 4) & ~3u) + (uint32_t)sext32(imm25, 25));
                    }
                }
                return in;
            }

            // Data-processing (modified immediate) and wide add/sub.
            const unsigned op1 = b(h1, 9, 5);
            const bool s = b(h1, 4, 4) != 0;
            const unsigned imm12 = (b(h1, 10, 10) << 11) | (b(h2, 14, 12) << 8) | b(h2, 7, 0);
            in.s = s;
            in.rn = (uint8_t)b(h1, 3, 0);
            in.rd = (uint8_t)b(h2, 11, 8);

            const unsigned wide = b(h1, 9, 4);
            if (wide == 0x24u) // 100100: MOVW
            {
                in.kind = Kind::DataProc;
                in.op = Op::Mov;
                in.op2_imm = true;
                in.imm = (b(h1, 10, 10) << 15) | (b(h1, 3, 0) << 12) | (b(h2, 14, 12) << 8) |
                         b(h2, 7, 0);
                in.rd = (uint8_t)b(h2, 11, 8);
                return in;
            }
            if (wide == 0x2Cu) // 101100: MOVT
            {
                in.kind = Kind::DataProc;
                in.op = Op::Movt;
                in.op2_imm = true;
                in.imm = (b(h1, 10, 10) << 15) | (b(h1, 3, 0) << 12) | (b(h2, 14, 12) << 8) |
                         b(h2, 7, 0);
                in.rd = (uint8_t)b(h2, 11, 8);
                return in;
            }
            if (op1 == 0x10u && !s) // ADDW (ADR T3 when rn == 15)
            {
                in.op2_imm = true;
                in.imm = (uint32_t)imm12;
                in.up = true;
                in.op = (in.rn == 15u) ? Op::Adr : Op::Add;
                in.kind = Kind::DataProc;
                return in;
            }
            if (op1 == 0x15u && !s) // SUBW (ADR T4 when rn == 15)
            {
                in.op2_imm = true;
                in.imm = (uint32_t)imm12;
                in.up = false;
                in.op = (in.rn == 15u) ? Op::Adr : Op::Sub;
                in.kind = Kind::DataProc;
                return in;
            }

            // Modified immediate data processing.
            static const Op kWideOps[32] = {
                Op::And, Op::Bic, Op::Orr, Op::Orn, Op::Eor, Op::Undefined, Op::Undefined,
                Op::Undefined,
                Op::Add, Op::Undefined, Op::Adc, Op::Sbc, Op::Undefined, Op::Sub, Op::Rsb,
                Op::Undefined,
                Op::Undefined, Op::Undefined, Op::Undefined, Op::Undefined, Op::Undefined,
                Op::Undefined, Op::Undefined, Op::Undefined,
                Op::Undefined, Op::Undefined, Op::Undefined, Op::Undefined, Op::Undefined,
                Op::Undefined, Op::Undefined, Op::Undefined,
            };
            in.kind = Kind::DataProc;
            in.op = kWideOps[op1];
            if (in.op == Op::Undefined)
            {
                in.kind = Kind::Unallocated;
                return in;
            }
            if (in.rn == 15u && in.op == Op::Orr)
                in.op = Op::Mov;
            else if (in.rn == 15u && in.op == Op::Orn)
                in.op = Op::Mvn;
            else if (s && in.rd == 15u && in.op == Op::And)
                in.op = Op::Tst;
            else if (s && in.rd == 15u && in.op == Op::Eor)
                in.op = Op::Teq;
            else if (s && in.rd == 15u && in.op == Op::Sub)
                in.op = Op::Cmp;
            else if (s && in.rd == 15u && in.op == Op::Add)
                in.op = Op::Cmn;
            in.op2_imm = true;
            uint32_t carry = 0;
            in.imm = expand_imm_thumb((uint32_t)imm12, &carry, 0);
            in.op2_carry_out = b(h1, 10, 10) != 0 || b(h2, 14, 12) >= 4u;
            return in;
        }

        // 11111: load/store single and 32-bit multiplies.
        if (b(h1, 10, 9) == 0u)
        {
            // 11111 00 S I size L Rn
            const bool sign = b(h1, 8, 8) != 0;
            const bool imm12 = b(h1, 7, 7) != 0;
            const unsigned size = b(h1, 6, 5);
            const bool load = b(h1, 4, 4) != 0;
            in.kind = Kind::LdSt;
            in.rn = (uint8_t)b(h1, 3, 0);
            in.rd = (uint8_t)b(h2, 15, 12);
            switch (size)
            {
            case 0u:
                if (load)
                    in.op = sign ? Op::Ldrsb : Op::Ldrb;
                else
                    in.op = sign ? Op::Undefined : Op::Strb;
                break;
            case 1u:
                if (load)
                    in.op = sign ? Op::Ldrsh : Op::Ldrh;
                else
                    in.op = sign ? Op::Undefined : Op::Strh;
                break;
            case 2u:
                in.op = load ? Op::Ldr : Op::Str;
                if (sign)
                    in.op = Op::Undefined;
                break;
            default:
                in.op = Op::Undefined;
                break;
            }
            if (in.op == Op::Undefined)
            {
                in.kind = Kind::Unallocated;
                return in;
            }
            if (imm12)
            {
                set_ldst_addr(in, true, true, false, b(h2, 11, 0), false);
            }
            else
            {
                const bool p = b(h2, 10, 10) != 0;
                const bool u = b(h2, 9, 9) != 0;
                const bool w = b(h2, 8, 8) != 0;
                set_ldst_addr(in, p, u, w, b(h2, 7, 0), false);
            }
            return in;
        }

        if (b(h1, 10, 9) == 1u)
        {
            const unsigned m = b(h1, 8, 4);
            in.kind = Kind::Mul;
            const unsigned tail = b(h2, 7, 4); // 0000 = mul/mla, 0001 = mls
            switch (m)
            {
            case 0x10u: // MUL / MLA / MLS
                if (tail > 1u)
                {
                    in.op = Op::Undefined;
                    in.kind = Kind::Unallocated;
                    return in;
                }
                in.rd = (uint8_t)b(h2, 11, 8);
                in.rn = (uint8_t)b(h1, 3, 0);
                in.rm = (uint8_t)b(h2, 3, 0);
                in.rs = (uint8_t)b(h2, 15, 12);
                if (in.rs == 15u)
                {
                    in.op = Op::Mul;
                    in.rs = 0;
                }
                else if (b(h2, 4, 4) != 0)
                {
                    in.op = Op::Mls;
                }
                else
                {
                    in.op = Op::Mla;
                }
                return in;
            case 0x18u: in.op = Op::SMull; break;
            case 0x1Au: in.op = Op::UMull; break;
            case 0x1Cu: in.op = Op::SMlal; break;
            case 0x1Eu: in.op = Op::UMlal; break;
            default:
                in.op = Op::Undefined;
                in.kind = Kind::Unallocated;
                return in;
            }
            in.rd = (uint8_t)b(h2, 15, 12);
            in.rdhi = (uint8_t)b(h2, 11, 8);
            in.rn = (uint8_t)b(h1, 3, 0);
            in.rm = (uint8_t)b(h2, 3, 0);
            return in;
        }

        return in; // coprocessor / reserved: undecoded in T32 form
    }

    // ------------------------------------------------------------------
    // 16-bit Thumb.
    // ------------------------------------------------------------------
    in.size = 2;
    const uint32_t h = hw1;

    switch (group16((uint16_t)h))
    {
    case 0x00:
    {
        // Shift by immediate.
        const unsigned type = b(h, 12, 11);
        const unsigned imm5 = b(h, 10, 6);
        in.kind = Kind::DataProc;
        in.rd = (uint8_t)b(h, 2, 0);
        in.rm = (uint8_t)b(h, 5, 3);
        in.s = true;
        if (type == 0u && imm5 == 0u)
        {
            in.op = Op::Mov; // lsl #0 == mov
            return in;
        }
        in.op = (type == 0u) ? Op::Lsl : (type == 1u) ? Op::Lsr : Op::Asr;
        in.shift_imm = (uint8_t)imm5;
        in.shift = (ShiftType)type;
        return in;
    }

    case 0x03: // add/sub register or 3-bit immediate
    {
        const bool imm_form = b(h, 10, 10) != 0;
        const bool is_sub = b(h, 9, 9) != 0;
        in.kind = Kind::DataProc;
        in.op = is_sub ? Op::Sub : Op::Add;
        in.rd = (uint8_t)b(h, 2, 0);
        in.rn = (uint8_t)b(h, 5, 3);
        in.s = true;
        if (imm_form)
        {
            in.op2_imm = true;
            in.imm = b(h, 8, 6);
        }
        else
        {
            in.rm = (uint8_t)b(h, 8, 6);
        }
        return in;
    }

    case 0x04:
    {
        // mov/cmp/add/sub rd, #imm8.
        static const Op kOps[4] = {Op::Mov, Op::Cmp, Op::Add, Op::Sub};
        in.kind = Kind::DataProc;
        in.op = kOps[b(h, 12, 11)];
        in.rd = (uint8_t)b(h, 10, 8);
        in.rn = in.rd;
        in.s = true;
        in.two_op = true;
        in.op2_imm = true;
        in.imm = h & 0xFFu;
        return in;
    }

    case 0x05:
    {
        // ALU operations (two-operand, always set flags).
        static const Op kAlu[16] = {
            Op::And, Op::Eor, Op::Lsl, Op::Lsr, Op::Asr, Op::Adc, Op::Sbc, Op::Ror,
            Op::Tst, Op::Rsb, Op::Cmp, Op::Cmn, Op::Orr, Op::Mul, Op::Bic, Op::Mvn,
        };
        const unsigned alu = b(h, 9, 6);
        const unsigned rs = b(h, 5, 3);
        in.kind = (alu == 13u) ? Kind::Mul : Kind::DataProc;
        in.op = kAlu[alu];
        in.rd = (uint8_t)b(h, 2, 0);
        in.s = true;
        in.two_op = true;
        if (in.op == Op::Lsl || in.op == Op::Lsr || in.op == Op::Asr || in.op == Op::Ror)
        {
            in.shift_by_reg = true;
            in.shift = (in.op == Op::Lsl)   ? ShiftType::Lsl
                       : (in.op == Op::Lsr) ? ShiftType::Lsr
                       : (in.op == Op::Asr) ? ShiftType::Asr
                                            : ShiftType::Ror;
            in.rm = in.rd;
            in.rs = (uint8_t)rs;
            return in;
        }
        if (in.op == Op::Mul)
        {
            in.rn = (uint8_t)rs;
            in.rm = in.rd;
            return in;
        }
        if (in.op == Op::Rsb) // neg rd, rs == rsb rd, rs, #0
        {
            in.rn = (uint8_t)rs;
            in.op2_imm = true;
            in.imm = 0;
            in.two_op = false;
            return in;
        }
        in.rn = in.rd;
        in.rm = (uint8_t)rs;
        return in;
    }

    case 0x06:
    {
        // hi-register add/cmp/mov and bx/blx.
        const unsigned hop = b(h, 9, 8);
        const uint8_t rd = (uint8_t)(b(h, 2, 0) | (b(h, 7, 7) << 3));
        const uint8_t rm = (uint8_t)(b(h, 5, 3) | (b(h, 6, 6) << 3));
        in.kind = Kind::DataProc;
        switch (hop)
        {
        case 0u:
            in.op = Op::Add;
            in.rd = rd;
            in.rn = rd;
            in.rm = rm;
            in.two_op = true;
            return in;
        case 1u:
            in.op = Op::Cmp;
            in.rn = rd;
            in.rm = rm;
            return in;
        case 2u:
            in.op = Op::Mov;
            in.rd = rd;
            in.rm = rm;
            return in;
        default:
            in.kind = Kind::Branch;
            in.op = Op::Bx;
            in.rm = rm;
            in.rs = (uint8_t)b(h, 7, 7); // 1 = link (BLX)
            return in;
        }
    }

    case 0x07: // ldr rd, [pc, #imm8*4]
        in.kind = Kind::LdSt;
        in.op = Op::Ldr;
        in.rd = (uint8_t)b(h, 10, 8);
        in.rn = 15;
        set_ldst_addr(in, true, true, false, (h & 0xFFu) << 2, false);
        return in;

    case 0x08:
    {
        // load/store with register offset: 0101 L B 0 Ro Rb Rd (word/byte) or
        // 0101 H S 1 Ro Rb Rd (signed forms). L/H = bit 11, B/S = bit 10,
        // the form selector is bit 9 (verified against llvm-mc encodings).
        in.kind = Kind::LdSt;
        in.rd = (uint8_t)b(h, 2, 0);
        in.rn = (uint8_t)b(h, 5, 3);
        in.rm = (uint8_t)b(h, 8, 6);
        if (b(h, 9, 9) == 0u)
        {
            const bool load = b(h, 11, 11) != 0;
            const bool byte = b(h, 10, 10) != 0;
            in.op = load ? (byte ? Op::Ldrb : Op::Ldr) : (byte ? Op::Strb : Op::Str);
        }
        else
        {
            const unsigned hs = (b(h, 11, 11) << 1) | b(h, 10, 10);
            static const Op kSign[4] = {Op::Strh, Op::Ldrsb, Op::Ldrh, Op::Ldrsh};
            in.op = kSign[hs];
        }
        set_ldst_addr(in, true, true, false, 0, true);
        return in;
    }

    case 0x09: // load/store word/byte with imm5 offset
    {
        in.kind = Kind::LdSt;
        const bool load = b(h, 11, 11) != 0;
        const bool byte = b(h, 12, 12) != 0;
        in.op = load ? (byte ? Op::Ldrb : Op::Ldr) : (byte ? Op::Strb : Op::Str);
        in.rd = (uint8_t)b(h, 2, 0);
        in.rn = (uint8_t)b(h, 5, 3);
        const unsigned imm5 = b(h, 10, 6);
        set_ldst_addr(in, true, true, false, byte ? imm5 : (imm5 << 2), false);
        return in;
    }

    case 0x0A: // ldrh/strh with imm5 offset
        in.kind = Kind::LdSt;
        in.op = b(h, 11, 11) != 0 ? Op::Ldrh : Op::Strh;
        in.rd = (uint8_t)b(h, 2, 0);
        in.rn = (uint8_t)b(h, 5, 3);
        set_ldst_addr(in, true, true, false, b(h, 10, 6) << 1, false);
        return in;

    case 0x0B: // sp-relative ldr/str
        in.kind = Kind::LdSt;
        in.op = b(h, 11, 11) != 0 ? Op::Ldr : Op::Str;
        in.rd = (uint8_t)b(h, 10, 8);
        in.rn = 13;
        set_ldst_addr(in, true, true, false, (h & 0xFFu) << 2, false);
        return in;

    case 0x0C: // add rd, pc/sp, #imm8*4 (adr / add sp)
    {
        const bool sp = b(h, 11, 11) != 0;
        in.kind = Kind::DataProc;
        in.rd = (uint8_t)b(h, 10, 8);
        in.rn = sp ? 13 : 15;
        in.op2_imm = true;
        in.imm = (h & 0xFFu) << 2;
        in.up = true;
        in.op = sp ? Op::Add : Op::Adr;
        return in;
    }

    case 0x0D:
    {
        // misc 1011 space.
        if (b(h, 15, 8) == 0xB0u) // add/sub sp, #imm7*4
        {
            in.kind = Kind::DataProc;
            in.op = b(h, 7, 7) != 0 ? Op::Sub : Op::Add;
            in.rd = 13;
            in.rn = 13;
            in.s = false;
            in.two_op = true;
            in.op2_imm = true;
            in.imm = (h & 0x7Fu) << 2;
            return in;
        }
        if (b(h, 15, 9) == 0x5Au) // push
        {
            in.kind = Kind::LdStMulti;
            in.op = Op::Stm;
            in.addr_mode = AddrMode::Db;
            in.rn = 13;
            in.w = true;
            in.reglist = (uint16_t)((h & 0xFFu) | (b(h, 8, 8) != 0 ? (1u << 14) : 0u));
            return in;
        }
        if (b(h, 15, 9) == 0x5Eu) // pop
        {
            in.kind = Kind::LdStMulti;
            in.op = Op::Ldm;
            in.addr_mode = AddrMode::Ia;
            in.rn = 13;
            in.w = true;
            in.reglist = (uint16_t)((h & 0xFFu) | (b(h, 8, 8) != 0 ? (1u << 15) : 0u));
            return in;
        }
        if ((h & 0xF500u) == 0xB100u) // cbz / cbnz
        {
            in.kind = Kind::Branch;
            in.op = b(h, 11, 11) != 0 ? Op::Cbnz : Op::Cbz;
            in.rm = (uint8_t)b(h, 2, 0);
            const uint32_t off = ((b(h, 9, 9) << 5) | b(h, 7, 3)) << 1;
            in.imm = (pc + 4) + off;
            return in;
        }
        if (b(h, 15, 8) == 0xBFu)
        {
            const unsigned low = h & 0xFFu;
            if (low == 0x00u || (low & 0x0Fu) == 0u)
            {
                in.op = Op::Nop; // nop and the wfe/wfi/sev/yield hint forms
                in.kind = Kind::Hint;
                return in;
            }
            in.op = Op::It;
            in.kind = Kind::Hint;
            in.imm = low; // firstcond << 4 | mask
            return in;
        }
        return in; // cps/setend/bkpt: undecoded (traps cleanly)
    }

    case 0x0E:
        // ldm/stm ia with writeback.
        in.kind = Kind::LdStMulti;
        in.op = b(h, 11, 11) != 0 ? Op::Ldm : Op::Stm;
        in.addr_mode = AddrMode::Ia;
        in.rn = (uint8_t)b(h, 10, 8);
        in.w = true;
        in.reglist = (uint16_t)(h & 0xFFu);
        return in;

    case 0x0F: // conditional branch / swi / udf
    {
        const unsigned cond = b(h, 11, 8);
        if (cond == 0xFu)
        {
            in.kind = Kind::Swi;
            in.op = Op::Swi;
            in.imm = h & 0xFFu;
            return in;
        }
        if (cond == 0xEu)
            return in; // udf
        in.kind = Kind::Branch;
        in.op = Op::B;
        in.cond = (Cond)cond;
        in.imm = (pc + 4) + (uint32_t)sext32((h & 0xFFu) << 1, 9);
        return in;
    }

    case 0x10: // unconditional b
        in.kind = Kind::Branch;
        in.op = Op::B;
        in.imm = (pc + 4) + (uint32_t)sext32((h & 0x7FFu) << 1, 12);
        return in;

    default:
        return in;
    }
}

} // namespace recomp
} // namespace psds
