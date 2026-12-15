/*
 * PSDS graphics - PICA200 vertex shader interpreter.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Executes the shader ISA subset games rely on (arithmetic ops, CMP
 * conditionals with IFC/CALLC/JMPC/BREAKC, LOOP with the aL counter,
 * CALL/CALLC/CALLU with implicit return at DST+NUM) over the hardware
 * register file (v0-v15, o0-o15, r0-r15, c0-c95, i0-i3, b0-b15, a0.x/a0.y,
 * aL). Control flow follows 3dbrew "GPU/Shader Instruction Set": CALL runs
 * [DST, DST+NUM) then returns to the instruction after the call; IFC/IFU
 * run the if-body [pc+1, DST) and join at DST+NUM when the condition holds,
 * and jump to DST (the else block [DST, DST+NUM)) otherwise; LOOP runs
 * [pc+1, DST] for INT.x+1 iterations starting at aL = INT.y, stepping by
 * INT.z (y/z read as signed bytes so descending loops work).
 *
 * Math runs in host floats; the hardware's float1.7.16 rounding is only
 * modeled at the uniform-transfer boundary (fixed24.hpp).
 */
#pragma once

#include <array>
#include <cstdint>
#include <vector>

#include "shader_isa.hpp"

namespace psds::pica
{

struct ShaderProgram
{
    std::vector<std::uint32_t> code;
    std::vector<std::uint32_t> opdescs;
    std::uint32_t entry = 0;
};

struct ShaderRegisters
{
    std::array<Vec4, 16> v{};  // input attributes (read only)
    std::array<Vec4, 16> o{};  // outputs (write only)
    std::array<Vec4, 16> r{};  // temporaries
    std::array<Vec4, 96> c{};  // float uniforms (read only)
    std::array<std::array<int, 4>, 4> i{}; // integer uniforms (read only)
    std::array<bool, 16> b{};  // boolean uniforms (read only)

    int a0x = 0;
    int a0y = 0;
    int aL = 0;
    bool cmp_x = false;
    bool cmp_y = false;
};

struct RunResult
{
    bool ok = false;       // END reached within the step budget
    std::uint32_t steps = 0;
    std::uint32_t pc = 0;  // where execution stopped
};

// Runs the program to its END instruction. Fails (ok = false) if the step
// budget is exhausted, the PC leaves the code array, or BREAK/BREAKC is
// executed outside a LOOP.
RunResult RunShader(const ShaderProgram &program, ShaderRegisters &regs,
                    std::uint32_t max_steps = 100000);

} // namespace psds::pica
