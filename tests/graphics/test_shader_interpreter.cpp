/*
 * PSDS graphics - host tests for the PICA200 vertex shader interpreter.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Every shader below is hand-assembled: the encoder helpers lay out the
 * documented bit fields (3dbrew "GPU/Shader Instruction Set") one shift at
 * a time, so the encodings are visible and pinned by the decode test. The
 * expected outputs are computed by hand from the ISA semantics.
 *
 * Build and run with
 * `make -C tests/graphics -f Makefile.graphics run`.
 */

#include "test_harness.hpp"

#include "shader_interpreter.hpp"

#include <array>

using namespace psds::pica;

namespace
{

// ------------------------------------------------------- hand assembly

// Operand descriptor: dst mask 0-3, src1 negate 4, src1 swizzle 5-12,
// src2 negate 13, src2 swizzle 14-21, src3 negate 22, src3 swizzle 23-30.
std::uint32_t Desc(std::uint8_t mask, bool n1 = false, std::uint8_t s1 = 0x1B, bool n2 = false,
                   std::uint8_t s2 = 0x1B, bool n3 = false, std::uint8_t s3 = 0x1B)
{
    return mask | (std::uint32_t(n1) << 4) | (std::uint32_t(s1) << 5) |
           (std::uint32_t(n2) << 13) | (std::uint32_t(s2) << 14) | (std::uint32_t(n3) << 22) |
           (std::uint32_t(s3) << 23);
}

// Format 1: DESC 0-6, SRC2 7-11, SRC1 12-18, IDX_1 19-20, DST 21-25, opcode 26-31.
std::uint32_t F1(std::uint32_t op, std::uint32_t dst, std::uint32_t src1, std::uint32_t src2,
                 std::uint32_t idx1, std::uint32_t desc)
{
    return desc | (src2 << 7) | (src1 << 12) | (idx1 << 19) | (dst << 21) | (op << 26);
}

// Format 1u (unary): DESC 0-6, SRC1 12-18, IDX_1 19-20, DST 21-25, opcode 26-31.
std::uint32_t F1u(std::uint32_t op, std::uint32_t dst, std::uint32_t src1, std::uint32_t idx1,
                  std::uint32_t desc)
{
    return desc | (src1 << 12) | (idx1 << 19) | (dst << 21) | (op << 26);
}

// Format 1c (CMP): DESC 0-6, SRC2 7-11, SRC1 12-18, IDX_1 19-20, CMPY 21-23,
// CMPX 24-26, opcode 27-31 (0x2E-0x2F).
std::uint32_t CMP1c(std::uint32_t src1, std::uint32_t src2, std::uint32_t idx1, std::uint32_t cmpx,
                    std::uint32_t cmpy, std::uint32_t desc)
{
    return desc | (src2 << 7) | (src1 << 12) | (idx1 << 19) | (cmpy << 21) | (cmpx << 24) |
           (0x2Eu << 26);
}

// Format 2 (flow with CMP conditions): NUM 0-7, DST 10-21, CONDOP 22-23,
// REFY 24, REFX 25, opcode 26-31.
std::uint32_t F2(std::uint32_t op, std::uint32_t target, std::uint32_t num, std::uint32_t condop,
                 bool refx, bool refy)
{
    return num | (target << 10) | (condop << 22) | (std::uint32_t(refy) << 24) |
           (std::uint32_t(refx) << 25) | (op << 26);
}

// Format 3 (flow with constants): NUM 0-7, DST 10-21, ID 22-25, opcode 26-31.
std::uint32_t F3(std::uint32_t op, std::uint32_t target, std::uint32_t num, std::uint32_t id)
{
    return num | (target << 10) | (id << 22) | (op << 26);
}

// Format 5 (MAD): DESC 0-4, SRC3 5-9, SRC2 10-16, SRC1 17-21, IDX_2 22-23,
// DST 24-28, opcode 29-31 (0x7).
std::uint32_t MAD5(std::uint32_t dst, std::uint32_t src1, std::uint32_t src2, std::uint32_t src3,
                   std::uint32_t idx2, std::uint32_t desc)
{
    return desc | (src3 << 5) | (src2 << 10) | (src1 << 17) | (idx2 << 22) | (dst << 24) |
           (7u << 29);
}

constexpr std::uint32_t OpMov = 0x13;
constexpr std::uint32_t OpAdd = 0x00;
constexpr std::uint32_t OpMul = 0x08;
constexpr std::uint32_t OpDp4 = 0x02;
constexpr std::uint32_t OpFlr = 0x0B;
constexpr std::uint32_t OpMova = 0x12;

constexpr std::uint8_t SwzXyzw = 0x1B;
constexpr std::uint8_t SwzXxxx = 0x00;
constexpr std::uint8_t SwzYyyy = 0x55;
constexpr std::uint8_t SwzWzyx = 0xE4;

constexpr std::uint32_t EndWord()
{
    return 0x22u << 26;
}
constexpr std::uint32_t NopWord()
{
    return 0x21u << 26;
}

ShaderProgram MakeProgram(std::vector<std::uint32_t> code,
                          std::vector<std::uint32_t> opdescs = {Desc(0xF)})
{
    ShaderProgram program;
    program.code = std::move(code);
    program.opdescs = std::move(opdescs);
    program.entry = 0;
    return program;
}

bool Near(float got, float want)
{
    return std::fabs(got - want) <= 1e-6;
}

// ------------------------------------------------------------- tests

void test_decode()
{
    begin("instruction-decode-matches-the-field-layout");
    const Instruction i = DecodeInstruction(F1(OpDp4, 3, 0x25, 0x12, 1, 7));
    CHECK(i.format == Format::F1);
    CHECK(i.op == Op::DP4);
    CHECK_EQ(i.dst, 3);
    CHECK_EQ(i.src1, 0x25);
    CHECK_EQ(i.src2, 0x12);
    CHECK_EQ(i.idx, 1);
    CHECK_EQ(i.desc, 7);

    const Instruction im = DecodeInstruction(MAD5(0x11, 0x13, 0x27, 0x14, 3, 5));
    CHECK(im.format == Format::F5);
    CHECK(im.op == Op::MAD);
    CHECK_EQ(im.dst, 0x11);
    CHECK_EQ(im.src1, 0x13);
    CHECK_EQ(im.src2, 0x27);
    CHECK_EQ(im.src3, 0x14);
    CHECK_EQ(im.idx, 3);
    CHECK_EQ(im.desc, 5);

    const Instruction i2 = DecodeInstruction(F2(0x28, 9, 4, 1, true, false));
    CHECK(i2.format == Format::F2);
    CHECK(i2.op == Op::IFC);
    CHECK_EQ(i2.target, 9);
    CHECK_EQ(i2.num, 4);
    CHECK_EQ(i2.cond_op, 1);
    CHECK(i2.ref_x);
    CHECK(!i2.ref_y);

    const Instruction i3 = DecodeInstruction(F3(0x29, 6, 0, 2));
    CHECK(i3.format == Format::F3);
    CHECK(i3.op == Op::LOOP);
    CHECK_EQ(i3.target, 6);
    CHECK_EQ(i3.int_id, 2);

    const OperandDescriptor d =
        DecodeOperandDescriptor(Desc(0b0111, true, SwzWzyx, false, SwzYyyy, true, SwzXxxx));
    CHECK_EQ(d.dst_mask, 0b0111);
    CHECK(d.src1_negate);
    CHECK_EQ(d.src1_swizzle, SwzWzyx);
    CHECK(!d.src2_negate);
    CHECK_EQ(d.src2_swizzle, SwzYyyy);
    CHECK(d.src3_negate);
    CHECK_EQ(d.src3_swizzle, SwzXxxx);
}

void test_arithmetic()
{
    {
        begin("mov-applies-swizzle-negation-and-mask");
        ShaderRegisters st;
        st.v[0] = Vec4{1, 2, 3, 4};
        // mov r0.xyz, -v0.wzyx  ->  (-4,-3,-2,-1) written through mask xyz
        const auto program = MakeProgram(
            {F1u(OpMov, 0x10, 0x00, 0, 0), EndWord()},
            {Desc(0b1110, true, SwzWzyx), Desc(0xF)});
        const RunResult res = RunShader(program, st);
        CHECK(res.ok);
        CHECK(Near(st.r[0][0], -4));
        CHECK(Near(st.r[0][1], -3));
        CHECK(Near(st.r[0][2], -2));
        CHECK(Near(st.r[0][3], 0));
    }
    {
        begin("dp4-broadcasts-the-dot-product");
        ShaderRegisters st;
        st.v[0] = Vec4{1, 2, 3, 4};
        st.c[0] = Vec4{0.5f, 0.5f, 0.5f, 0.5f};
        // dp4 o0.x, c0, v0  ->  0.5*(1+2+3+4) = 5 in every enabled component
        const auto program = MakeProgram(
            {F1(OpDp4, 0x00, 0x20, 0x00, 0, 0), EndWord()},
            {Desc(0b1000), Desc(0xF)});
        CHECK(RunShader(program, st).ok);
        CHECK(Near(st.o[0][0], 5));
        CHECK(Near(st.o[0][1], 0));
    }
    {
        begin("mad-combines-three-sources");
        ShaderRegisters st;
        st.v[0] = Vec4{1, 2, 3, 4};
        st.v[1] = Vec4{10, 20, 30, 40};
        st.c[1] = Vec4{2, 2, 2, 2};
        // mad o0.x, v0.xxxx, c1.yyyy, v1.xxxx  ->  1*2 + 10 = 12
        const auto program = MakeProgram(
            {MAD5(0x00, 0x00, 0x21, 0x01, 0, 0), EndWord()},
            {Desc(0b1000, false, SwzXxxx, false, SwzYyyy, false, SwzXxxx), Desc(0xF)});
        CHECK(RunShader(program, st).ok);
        CHECK(Near(st.o[0][0], 12));
    }
    {
        begin("flr-floors-each-component");
        ShaderRegisters st;
        st.r[1] = Vec4{-1.5f, 2.7f, -0.25f, 3.0f};
        const auto program = MakeProgram(
            {F1u(OpFlr, 0x00, 0x11, 0, 0), EndWord()},
            {Desc(0xF), Desc(0xF)});
        CHECK(RunShader(program, st).ok);
        CHECK(Near(st.o[0][0], -2));
        CHECK(Near(st.o[0][1], 2));
        CHECK(Near(st.o[0][2], -1));
        CHECK(Near(st.o[0][3], 3));
    }
    {
        begin("mul-scales-componentwise");
        ShaderRegisters st;
        st.v[0] = Vec4{1, 2, 3, 4};
        // mul o0, v0, v0.yyyy  ->  (2,4,6,8)
        const auto program = MakeProgram(
            {F1(OpMul, 0x00, 0x00, 0x00, 0, 0), EndWord()},
            {Desc(0xF, false, SwzXyzw, false, SwzYyyy), Desc(0xF)});
        CHECK(RunShader(program, st).ok);
        CHECK(Near(st.o[0][0], 2));
        CHECK(Near(st.o[0][1], 4));
        CHECK(Near(st.o[0][2], 6));
        CHECK(Near(st.o[0][3], 8));
    }
}

void test_address_registers()
{
    {
        begin("mova-truncates-into-address-registers");
        ShaderRegisters st;
        st.r[0] = Vec4{1.9f, -1.2f, 5.5f, 0};
        const auto program = MakeProgram(
            {F1u(OpMova, 0x10, 0x10, 0, 0), EndWord()},
            {Desc(0b1100, false, SwzXyzw), Desc(0xF)});
        CHECK(RunShader(program, st).ok);
        CHECK_EQ(st.a0x, 1);  // truncates toward zero
        CHECK_EQ(st.a0y, -1); // -1.2 -> -1
    }
    {
        begin("relative-addressing-offsets-constants");
        ShaderRegisters st;
        st.r[0] = Vec4{1.9f, -1.2f, 0, 0};
        st.r[2] = Vec4{1, 1, 1, 1};
        st.c[4] = Vec4{3, 3, 3, 3};
        st.c[8] = Vec4{1, 1, 1, 1};
        st.c[9] = Vec4{2, 2, 2, 2};
        // mo va a0.xy, r0; dp4 o0.x, c8[a0.x=1] (=c9), r2 -> 8;
        //                dp4 o0.y, c5[a0.y=-1] (=c4), r2 -> 12
        const auto program = MakeProgram(
            {F1u(OpMova, 0x10, 0x10, 0, 0), F1(OpDp4, 0x00, 0x28, 0x12, 1, 1),
             F1(OpDp4, 0x00, 0x25, 0x12, 2, 2), EndWord()},
            {Desc(0b1100, false, SwzXyzw), Desc(0b1000), Desc(0b0100), Desc(0xF)});
        CHECK(RunShader(program, st).ok);
        CHECK(Near(st.o[0][0], 8));
        CHECK(Near(st.o[0][1], 12));
    }
    {
        begin("relative-addressing-handles-out-of-range-offsets");
        ShaderRegisters st;
        st.r[2] = Vec4{1, 1, 1, 1};
        st.c[5] = Vec4{4, 4, 4, 4};
        st.a0x = 200; // outside the signed byte range: offset ignored
        st.a0y = 88;  // (8 + 88) & 0x7F = 96 >= 96: reads (1,1,1,1)
        const auto program = MakeProgram(
            {F1(OpDp4, 0x00, 0x25, 0x12, 1, 0), F1(OpDp4, 0x00, 0x28, 0x12, 2, 1), EndWord()},
            {Desc(0b1000), Desc(0b0100), Desc(0xF)});
        CHECK(RunShader(program, st).ok);
        CHECK(Near(st.o[0][0], 16)); // c5, not c205
        CHECK(Near(st.o[0][1], 4));  // all ones, not c96
    }
    {
        begin("relative-addressing-masks-the-index-with-0x7f");
        ShaderRegisters st;
        st.r[2] = Vec4{1, 1, 1, 1};
        st.c[41] = Vec4{7, 7, 7, 7};
        st.c[95] = Vec4{9, 9, 9, 9};
        st.a0x = 87;  // (8 + 87) & 0x7F = 95 -> c95 -> 36
        st.a0y = -95; // (8 - 95) & 0x7F = 41 -> c41 -> 28
        const auto program = MakeProgram(
            {F1(OpDp4, 0x00, 0x28, 0x12, 1, 0), F1(OpDp4, 0x00, 0x28, 0x12, 2, 1), EndWord()},
            {Desc(0b1000), Desc(0b0100), Desc(0xF)});
        CHECK(RunShader(program, st).ok);
        CHECK(Near(st.o[0][0], 36));
        CHECK(Near(st.o[0][1], 28));
    }
    {
        begin("address-registers-are-ignored-for-input-attributes");
        ShaderRegisters st;
        st.a0x = 3;
        st.v[3] = Vec4{7, 8, 9, 10};
        const auto program = MakeProgram(
            {F1u(OpMov, 0x00, 0x03, 1, 0), EndWord()},
            {Desc(0xF), Desc(0xF)});
        CHECK(RunShader(program, st).ok);
        CHECK(Near(st.o[0][0], 7));
        CHECK(Near(st.o[0][1], 8));
        CHECK(Near(st.o[0][2], 9));
        CHECK(Near(st.o[0][3], 10));
    }
}

void test_conditionals()
{
    // cmp v0.x < r0.x sets cmp.x; cmp v0.y > r0.y sets cmp.y.
    // ifc (cond = cmp.x == 1): body at 2, else at 3, join at 4.
    const auto make_ifc_program = []
    {
        return MakeProgram({CMP1c(0x00, 0x10, 0, 2, 4, 0), F2(0x28, 3, 1, 2, true, false),
                            F1u(OpMov, 0x00, 0x00, 0, 1), F1u(OpMov, 0x00, 0x10, 0, 1),
                            F1u(OpMov, 0x01, 0x01, 0, 1), EndWord()},
                           {Desc(0xF), Desc(0xF)});
    };
    {
        begin("cmp-and-ifc-take-the-if-branch");
        ShaderRegisters st;
        st.v[0] = Vec4{1, 5, 0, 0};
        st.r[0] = Vec4{2, 3, 0, 0};
        st.v[1] = Vec4{11, 12, 13, 14};
        CHECK(RunShader(make_ifc_program(), st).ok);
        CHECK(st.cmp_x); // 1 < 2
        CHECK(st.cmp_y); // 5 > 3
        CHECK(Near(st.o[0][0], 1)); // if-body ran: o0 = v0
        CHECK(Near(st.o[0][1], 5));
        CHECK(Near(st.o[1][0], 11)); // join ran
    }
    {
        begin("cmp-and-ifc-take-the-else-branch");
        ShaderRegisters st;
        st.v[0] = Vec4{5, 1, 0, 0};
        st.r[0] = Vec4{2, 3, 0, 0};
        st.v[1] = Vec4{11, 12, 13, 14};
        CHECK(RunShader(make_ifc_program(), st).ok);
        CHECK(!st.cmp_x); // 5 < 2 is false
        CHECK(!st.cmp_y); // 1 > 3 is false
        CHECK(Near(st.o[0][0], 2)); // else ran: o0 = r0
        CHECK(Near(st.o[0][1], 3));
        CHECK(Near(st.o[1][0], 11));
    }

    // ifu b2 / callu b2 with the subroutine at 8 (after the END at 6).
    const auto make_bool_program = []
    {
        return MakeProgram({F3(0x27, 2, 2, 2), F1u(OpMov, 0x00, 0x00, 0, 1),
                            F1u(OpMov, 0x00, 0x10, 0, 1), NopWord(), F3(0x26, 8, 1, 2),
                            F1u(OpMov, 0x01, 0x01, 0, 1), EndWord(), NopWord(),
                            F1u(OpMov, 0x10, 0x00, 0, 1), EndWord()},
                           {Desc(0xF), Desc(0xF)});
    };
    {
        begin("ifu-and-callu-follow-boolean-uniforms");
        ShaderRegisters st;
        st.b[2] = true;
        st.v[0] = Vec4{1, 2, 3, 4};
        st.v[1] = Vec4{5, 6, 7, 8};
        st.r[0] = Vec4{9, 9, 9, 9};
        CHECK(RunShader(make_bool_program(), st).ok);
        CHECK(Near(st.o[0][0], 1)); // if-body: o0 = v0
        CHECK(Near(st.r[0][0], 1)); // subroutine ran: r0 = v0
        CHECK(Near(st.o[1][0], 5)); // code after the call ran
    }
    {
        begin("ifu-else-branch-and-skipped-call");
        ShaderRegisters st;
        st.b[2] = false;
        st.v[0] = Vec4{1, 2, 3, 4};
        st.v[1] = Vec4{5, 6, 7, 8};
        st.r[0] = Vec4{9, 9, 9, 9};
        CHECK(RunShader(make_bool_program(), st).ok);
        CHECK(Near(st.o[0][0], 9)); // else: o0 = r0
        CHECK(Near(st.r[0][0], 9)); // callu skipped: r0 untouched
        CHECK(Near(st.o[1][0], 5));
    }
}

void test_loops()
{
    {
        begin("loop-counts-with-al");
        ShaderRegisters st;
        st.i[0] = {2, 1, 2, 0}; // x+1 = 3 iterations, aL = 1, step 2
        st.c[2] = Vec4{0, 0, 0, 0};
        st.c[3] = Vec4{1, 2, 3, 4};
        st.c[5] = Vec4{5, 6, 7, 8};
        st.c[7] = Vec4{9, 10, 11, 12};
        st.c[6] = Vec4{0, 0, 0, 0};
        // r0 = 0; loop: r0.x += c[2 + aL].x  (aL = 1, 3, 5)  ->  1 + 5 + 9 = 15
        const auto program = MakeProgram(
            {F1u(OpMov, 0x10, 0x26, 0, 0), F3(0x29, 2, 0, 0),
             F1(OpAdd, 0x10, 0x22, 0x10, 3, 1), F1u(OpMov, 0x00, 0x10, 0, 2), EndWord()},
            {Desc(0xF), Desc(0b1000, false, SwzXxxx, false, SwzXxxx), Desc(0xF)});
        CHECK(RunShader(program, st).ok);
        CHECK(Near(st.o[0][0], 15));
        CHECK_EQ(st.aL, 7); // 1 + 3*2: incremented after the final iteration too
    }
    {
        begin("breakc-exits-a-loop-early");
        ShaderRegisters st;
        st.i[0] = {9, 0, 1, 0}; // 10 iterations, aL = 0, step 1
        st.c[0] = Vec4{1, 1, 1, 1};
        st.c[6] = Vec4{0, 0, 0, 0};
        st.r[1] = Vec4{3, 3, 3, 3};
        // r0 = 0; loop: r0.x += 1; cmp r0.x > 3; breakc when cmp.x;
        // the 4th iteration sees r0.x = 4 and breaks.
        const auto program = MakeProgram(
            {F1u(OpMov, 0x10, 0x26, 0, 0), F3(0x29, 4, 0, 0),
             F1(OpAdd, 0x10, 0x20, 0x10, 0, 1), CMP1c(0x10, 0x11, 0, 4, 0, 2),
             F2(0x23, 0, 0, 2, true, false), F1u(OpMov, 0x00, 0x10, 0, 3), EndWord()},
            {Desc(0xF), Desc(0b1000, false, SwzXxxx, false, SwzXxxx), Desc(0xF), Desc(0xF)});
        CHECK(RunShader(program, st).ok);
        CHECK(Near(st.o[0][0], 4));
        CHECK_EQ(st.aL, 4); // incremented on the breaking iteration too
    }
    {
        begin("break-outside-a-loop-fails");
        ShaderRegisters st;
        const auto program = MakeProgram({F2(0x20, 0, 0, 0, false, false), EndWord()},
                                         {Desc(0xF)});
        const RunResult res = RunShader(program, st);
        CHECK(!res.ok);
    }
}

void test_calls()
{
    {
        begin("call-runs-region-and-returns");
        ShaderRegisters st;
        st.v[0] = Vec4{1, 2, 3, 4};
        st.v[1] = Vec4{5, 6, 7, 8};
        // main: mov o0, v0; call [5,7); mov o1, v1; end
        // proc at 5: mov r0, v0; add r0, r0, v0
        const auto program = MakeProgram(
            {F1u(OpMov, 0x00, 0x00, 0, 0), F2(0x24, 5, 2, 0, false, false),
             F1u(OpMov, 0x01, 0x01, 0, 0), EndWord(), NopWord(),
             F1u(OpMov, 0x10, 0x00, 0, 0), F1(OpAdd, 0x10, 0x10, 0x00, 0, 1), EndWord()},
            {Desc(0xF), Desc(0xF)});
        CHECK(RunShader(program, st).ok);
        CHECK(Near(st.o[0][0], 1));  // before the call
        CHECK(Near(st.o[1][0], 5));  // after the call: the return landed
        CHECK(Near(st.r[0][0], 2));  // r0 = v0 + v0
        CHECK(Near(st.r[0][3], 8));
    }
    {
        begin("nested-calls-return-in-order");
        ShaderRegisters st;
        st.v[0] = Vec4{1, 2, 3, 4};
        st.v[1] = Vec4{5, 6, 7, 8};
        st.v[2] = Vec4{9, 10, 11, 12};
        // main: call A[4,6); mov o1, v1; end
        // A:    call B[7,8); mov o2, v2
        // B:    mov r0, v0
        const auto program = MakeProgram(
            {F2(0x24, 4, 2, 0, false, false), F1u(OpMov, 0x01, 0x01, 0, 0), EndWord(), NopWord(),
             F2(0x24, 7, 1, 0, false, false), F1u(OpMov, 0x02, 0x02, 0, 0), NopWord(),
             F1u(OpMov, 0x10, 0x00, 0, 0), EndWord()},
            {Desc(0xF)});
        CHECK(RunShader(program, st).ok);
        CHECK(Near(st.r[0][0], 1));   // innermost ran
        CHECK(Near(st.o[2][0], 9));   // middle returned and continued
        CHECK(Near(st.o[1][0], 5));   // outermost returned and continued
    }
    {
        begin("callu-skips-when-the-boolean-is-clear");
        ShaderRegisters st;
        st.v[0] = Vec4{1, 2, 3, 4};
        st.r[0] = Vec4{7, 7, 7, 7};
        const auto program = MakeProgram(
            {F3(0x26, 5, 1, 3), F1u(OpMov, 0x00, 0x10, 0, 0), EndWord(), NopWord(), NopWord(),
             F1u(OpMov, 0x10, 0x00, 0, 0), EndWord()},
            {Desc(0xF)});
        CHECK(RunShader(program, st).ok);
        CHECK(Near(st.o[0][0], 7)); // o0 = r0, the call did not run
        CHECK(Near(st.r[0][0], 7));
    }
}

void test_jumps_and_guards()
{
    {
        begin("jmpu-inverts-with-num-bit-0");
        ShaderRegisters st;
        st.b[0] = false;
        st.r[0] = Vec4{7, 7, 7, 7};
        st.v[1] = Vec4{5, 6, 7, 8};
        // jmpu (inverted) taken because b0 is false: the two moves are skipped.
        const auto program = MakeProgram(
            {F3(0x2D, 3, 1, 0), F1u(OpMov, 0x00, 0x10, 0, 0), F1u(OpMov, 0x00, 0x10, 0, 0),
             F1u(OpMov, 0x01, 0x01, 0, 0), EndWord()},
            {Desc(0xF)});
        CHECK(RunShader(program, st).ok);
        CHECK(Near(st.o[0][0], 0)); // skipped
        CHECK(Near(st.o[1][0], 5)); // landed
    }
    {
        begin("jmpu-falls-through-when-the-boolean-matches");
        ShaderRegisters st;
        st.b[0] = false;
        st.r[0] = Vec4{7, 7, 7, 7};
        const auto program = MakeProgram(
            {F3(0x2D, 3, 0, 0), F1u(OpMov, 0x00, 0x10, 0, 0), F1u(OpMov, 0x00, 0x10, 0, 0),
             F1u(OpMov, 0x01, 0x10, 0, 0), EndWord()},
            {Desc(0xF)});
        CHECK(RunShader(program, st).ok);
        CHECK(Near(st.o[0][0], 7)); // not taken: the move ran
    }
    {
        begin("runaway-loops-hit-the-step-budget");
        ShaderRegisters st;
        st.v[0] = Vec4{1, 1, 1, 1};
        st.r[0] = Vec4{1, 1, 1, 1};
        // cmp v0.x == r0.x (always true), then jmpc back to 0 forever.
        const auto program = MakeProgram(
            {CMP1c(0x00, 0x10, 0, 0, 0, 0), F2(0x2C, 0, 0, 2, true, false), EndWord()},
            {Desc(0xF)});
        const RunResult res = RunShader(program, st, 50);
        CHECK(!res.ok);
        CHECK_EQ(res.steps, 50);
    }
}

} // namespace

int main()
{
    test_decode();
    test_arithmetic();
    test_address_registers();
    test_conditionals();
    test_loops();
    test_calls();
    test_jumps_and_guards();
    return finish();
}
