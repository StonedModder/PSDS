/*
 * PSDS graphics - PICA200 shader instruction decode.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "shader_isa.hpp"

namespace psds::pica
{

Instruction DecodeInstruction(std::uint32_t word)
{
    Instruction inst;
    const std::uint32_t opcode6 = word >> 26;

    if (opcode6 >= 0x38) // MAD (format 5, opcode bits 29-31 = 0x7)
    {
        inst.format = Format::F5;
        inst.op = Op::MAD;
        inst.desc = word & 0x1Fu;
        inst.src3 = (word >> 5) & 0x1Fu;
        inst.src2 = (word >> 10) & 0x7Fu;
        inst.src1 = (word >> 17) & 0x1Fu;
        inst.idx = (word >> 22) & 0x3u;
        inst.dst = (word >> 24) & 0x1Fu;
        return inst;
    }
    if (opcode6 >= 0x30) // MADI (format 5i, opcode bits 29-31 = 0x6)
    {
        inst.format = Format::F5i;
        inst.op = Op::MADI;
        inst.desc = word & 0x1Fu;
        inst.src3 = (word >> 5) & 0x7Fu;
        inst.src2 = (word >> 12) & 0x1Fu;
        inst.src1 = (word >> 17) & 0x1Fu;
        inst.idx = (word >> 22) & 0x3u;
        inst.dst = (word >> 24) & 0x1Fu;
        return inst;
    }
    if (((word >> 27) & 0x1Fu) == 0x17u) // CMP (format 1c, opcodes 0x2E-0x2F)
    {
        inst.format = Format::F1c;
        inst.op = Op::CMP;
        inst.desc = word & 0x7Fu;
        inst.src2 = (word >> 7) & 0x1Fu;
        inst.src1 = (word >> 12) & 0x7Fu;
        inst.idx = (word >> 19) & 0x3u;
        inst.cmp_y = (word >> 21) & 0x7u;
        inst.cmp_x = (word >> 24) & 0x7u;
        return inst;
    }

    switch (opcode6)
    {
    case 0x20: // BREAK
    case 0x21: // NOP
    case 0x22: // END
    case 0x2A: // EMIT
        inst.format = Format::None;
        inst.op = static_cast<Op>(opcode6);
        return inst;

    case 0x23: // BREAKC
    case 0x24: // CALL
    case 0x25: // CALLC
    case 0x28: // IFC
    case 0x2C: // JMPC
        inst.format = Format::F2;
        inst.op = static_cast<Op>(opcode6);
        inst.num = word & 0xFFu;
        inst.target = (word >> 10) & 0xFFFu;
        inst.cond_op = (word >> 22) & 0x3u;
        inst.ref_y = ((word >> 24) & 1u) != 0;
        inst.ref_x = ((word >> 25) & 1u) != 0;
        return inst;

    case 0x26: // CALLU
    case 0x27: // IFU
    case 0x29: // LOOP
    case 0x2D: // JMPU
        inst.format = Format::F3;
        inst.op = static_cast<Op>(opcode6);
        inst.num = word & 0xFFu;
        inst.target = (word >> 10) & 0xFFFu;
        inst.int_id = (word >> 22) & 0xFu;
        return inst;

    case 0x2B: // SETEMIT
        inst.format = Format::F4;
        inst.op = Op::SETEMIT;
        return inst;

    default:
        break;
    }

    // Format 1 / 1i / 1u arithmetic.
    inst.desc = word & 0x7Fu;
    inst.dst = (word >> 21) & 0x1Fu;
    inst.idx = (word >> 19) & 0x3u;
    switch (opcode6)
    {
    case 0x05: // EX2
    case 0x06: // LG2
    case 0x07: // LITP
    case 0x0B: // FLR
    case 0x0E: // RCP
    case 0x0F: // RSQ
    case 0x12: // MOVA
    case 0x13: // MOV
        inst.format = Format::F1u;
        inst.src1 = (word >> 12) & 0x7Fu;
        break;
    case 0x18: // DPHI
    case 0x19: // DSTI
    case 0x1A: // SGEI
    case 0x1B: // SLTI
        inst.format = Format::F1i;
        inst.src2 = (word >> 7) & 0x7Fu;
        inst.src1 = (word >> 12) & 0x1Fu;
        break;
    default: // ADD, DP3, DP4, DPH, DST, MUL, SGE, SLT, MAX, MIN
        inst.format = Format::F1;
        inst.src2 = (word >> 7) & 0x1Fu;
        inst.src1 = (word >> 12) & 0x7Fu;
        break;
    }
    inst.op = static_cast<Op>(opcode6);
    return inst;
}

OperandDescriptor DecodeOperandDescriptor(std::uint32_t word)
{
    OperandDescriptor d;
    d.dst_mask = static_cast<std::uint8_t>(word & 0xFu);
    d.src1_negate = ((word >> 4) & 1u) != 0;
    d.src1_swizzle = static_cast<std::uint8_t>((word >> 5) & 0xFFu);
    d.src2_negate = ((word >> 13) & 1u) != 0;
    d.src2_swizzle = static_cast<std::uint8_t>((word >> 14) & 0xFFu);
    d.src3_negate = ((word >> 22) & 1u) != 0;
    d.src3_swizzle = static_cast<std::uint8_t>((word >> 23) & 0xFFu);
    return d;
}

} // namespace psds::pica
