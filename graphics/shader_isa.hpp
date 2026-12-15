/*
 * PSDS graphics - PICA200 shader instruction set decode.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Sources: 3dbrew "GPU/Shader Instruction Set" (instruction formats 1,
 * 1i, 1u, 1c, 2, 3, 4, 5, 5i; operand descriptor layout; register and
 * relative-addressing rules). Opcode values 0x2E-0x2F (CMP) share the
 * format-1c layout and differ only in bit 26, so the decoder matches the
 * five-bit field at bits 27-31 for them.
 */
#pragma once

#include <array>
#include <cstdint>

namespace psds::pica
{

using Vec4 = std::array<float, 4>;

enum class Op : std::uint32_t
{
    ADD = 0x00,
    DP3 = 0x01,
    DP4 = 0x02,
    DPH = 0x03,
    DST = 0x04,
    EX2 = 0x05,
    LG2 = 0x06,
    LITP = 0x07,
    MUL = 0x08,
    SGE = 0x09,
    SLT = 0x0A,
    FLR = 0x0B,
    MAX = 0x0C,
    MIN = 0x0D,
    RCP = 0x0E,
    RSQ = 0x0F,
    MOVA = 0x12,
    MOV = 0x13,
    DPHI = 0x18,
    DSTI = 0x19,
    SGEI = 0x1A,
    SLTI = 0x1B,
    BREAK = 0x20,
    NOP = 0x21,
    END = 0x22,
    BREAKC = 0x23,
    CALL = 0x24,
    CALLC = 0x25,
    CALLU = 0x26,
    IFU = 0x27,
    IFC = 0x28,
    LOOP = 0x29,
    EMIT = 0x2A,
    SETEMIT = 0x2B,
    JMPC = 0x2C,
    JMPU = 0x2D,
    CMP = 0x2E, // 0x2E/0x2F
    MADI = 0x30, // 0x30-0x37
    MAD = 0x38,  // 0x38-0x3F
    UNKNOWN = 0xFFFFFFFFu,
};

enum class Format : std::uint8_t
{
    None,
    F1,   // ADD..SLT, MOV, MOVA... (opcode bits 26-31, 7-bit SRC1)
    F1i,  // inverted: 7-bit SRC2
    F1u,  // unary
    F1c,  // CMP
    F2,   // BREAKC, CALL, CALLC, IFC, JMPC
    F3,   // CALLU, IFU, LOOP, JMPU
    F4,   // SETEMIT
    F5,   // MAD
    F5i,  // MADI
};

struct Instruction
{
    Format format = Format::None;
    Op op = Op::UNKNOWN;

    std::uint32_t dst = 0;
    std::uint32_t src1 = 0;
    std::uint32_t src2 = 0;
    std::uint32_t src3 = 0;
    std::uint32_t idx = 0;   // address register index for the relative source
    std::uint32_t desc = 0;  // operand descriptor index

    // flow control (formats 2/3)
    std::uint32_t num = 0;
    std::uint32_t target = 0;
    std::uint32_t cond_op = 0;
    bool ref_x = false;
    bool ref_y = false;
    std::uint32_t int_id = 0; // bool or int constant ID

    // comparison (format 1c)
    std::uint32_t cmp_x = 0;
    std::uint32_t cmp_y = 0;
};

Instruction DecodeInstruction(std::uint32_t word);

struct OperandDescriptor
{
    std::uint8_t dst_mask = 0xF;
    bool src1_negate = false;
    bool src2_negate = false;
    bool src3_negate = false;
    std::uint8_t src1_swizzle = 0x1B; // .xyzw
    std::uint8_t src2_swizzle = 0x1B;
    std::uint8_t src3_swizzle = 0x1B;
};

OperandDescriptor DecodeOperandDescriptor(std::uint32_t word);

// Swizzle: the 8-bit selector holds 4 two-bit input-component choices;
// component 0 (x) sits in bits 6-7 and component 3 (w) in bits 0-1
// (3dbrew: ".xyzw" = 0x1B, ".yyyy" = 0x55). Output component i reads the
// input component selected at bits 2*(3-i).
constexpr int SwizzleComponent(std::uint8_t swizzle, int out_component)
{
    return (swizzle >> (2 * (3 - out_component))) & 3;
}

constexpr float SelectComponent(const Vec4 &v, std::uint8_t swizzle, int out_component)
{
    return v[SwizzleComponent(swizzle, out_component)];
}

// ------------------------------------------------------------- register map
// DST raw values: 0x00-0x0F o0-o15, 0x10-0x1F r0-r15.
// SRC raw values: 0x00-0x0F v0-v15, 0x10-0x1F r0-r15, 0x20-0x7F c0-c95.

constexpr unsigned SrcRegisterCount()
{
    return 0x80;
}
constexpr unsigned DstRegisterCount()
{
    return 0x20;
}

} // namespace psds::pica
