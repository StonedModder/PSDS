/*
 * PSDS graphics - PICA200 vertex shader interpreter implementation.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Control flow mirrors the reference emulator behaviour (Azahar
 * shader_interpreter.cpp, itself matching hardware): scopes are closed
 * against old_pc + 1 (so a JMP at the end of a scope is never taken), the
 * CALL stack is checked first and may pop several entries, then IF and
 * LOOP each pop at most one entry with LOOP winning the final PC. LOOP
 * decrements its downcounter (INT.x+1 iterations total), adds INT.z to aL
 * after every iteration (including the last and breaks), and restores the
 * pre-LOOP aL when a nested loop scope is popped. (Where Azahar saves the
 * post-assignment aL as "previous" we save the true pre-LOOP value.)
 */
#include "shader_interpreter.hpp"

#include <cmath>

namespace psds::pica
{

namespace
{

struct CallFrame
{
    std::uint32_t end = 0; // first PC past the called region
    std::uint32_t ret = 0; // return address (instruction after the CALL)
};

struct IfFrame
{
    std::uint32_t else_address = 0; // first PC of the else block
    std::uint32_t end_address = 0;  // PC after both blocks
};

struct LoopFrame
{
    std::uint32_t entry_address = 0;
    std::uint32_t end_address = 0; // first PC past the loop body
    unsigned downcounter = 0;
    unsigned address_increment = 0;
    int previous_aL = 0;
};

// Source fetch with relative addressing (3dbrew "Relative addressing"):
// offsets apply to constant registers only; |offset| outside the signed
// byte range leaves the index unchanged; the summed index is masked by
// 0x7F and values >= 96 read (1,1,1,1).
Vec4 FetchSource(const ShaderRegisters &state, std::uint32_t src, std::uint32_t idx)
{
    if (src < 0x20)
    {
        // v0-v15 / r0-r15: the address register is ignored (reads as zero).
        if (src < 0x10)
            return state.v[src];
        return state.r[src - 0x10];
    }
    const int base = static_cast<int>(src - 0x20);
    int offset = 0;
    if (idx == 1)
        offset = state.a0x;
    else if (idx == 2)
        offset = state.a0y;
    else if (idx == 3)
        offset = state.aL;
    if (offset < -128 || offset > 127)
        offset = 0;
    const int index = (base + offset) & 0x7F;
    if (index >= 96)
        return Vec4{1.0f, 1.0f, 1.0f, 1.0f};
    return state.c[index];
}

Vec4 FetchSwizzled(const ShaderRegisters &state, std::uint32_t src, std::uint32_t idx,
                   std::uint8_t swizzle, bool negate)
{
    const Vec4 raw = FetchSource(state, src, idx);
    Vec4 out;
    for (int comp = 0; comp < 4; ++comp)
    {
        float value = SelectComponent(raw, swizzle, comp);
        out[comp] = negate ? -value : value;
    }
    return out;
}

bool EvaluateCondition(const ShaderRegisters &state, std::uint32_t cond_op, bool ref_x, bool ref_y)
{
    const bool test_x = state.cmp_x == ref_x;
    const bool test_y = state.cmp_y == ref_y;
    switch (cond_op)
    {
    case 0:
        return test_x || test_y;
    case 1:
        return test_x && test_y;
    case 2:
        return test_x;
    default:
        return test_y;
    }
}

bool CompareValue(float a, float b, std::uint32_t op)
{
    switch (op)
    {
    case 0:
        return a == b;
    case 1:
        return a != b;
    case 2:
        return a < b;
    case 3:
        return a <= b;
    case 4:
        return a > b;
    case 5:
        return a >= b;
    case 6:
        return a != b; // LG: ordered and not equal
    default:
        return true; // OR: ordered (non-NaN) compare always passes
    }
}

void WriteDestination(ShaderRegisters &state, std::uint32_t dst, const Vec4 &value,
                      std::uint8_t mask)
{
    Vec4 *target = nullptr;
    if (dst < 0x10)
        target = &state.o[dst];
    else if (dst < 0x20)
        target = &state.r[dst - 0x10];
    else
        return; // out-of-range destination: ignored
    for (int comp = 0; comp < 4; ++comp)
    {
        if (mask & (8u >> comp))
            (*target)[comp] = value[comp];
    }
}

} // namespace

RunResult RunShader(const ShaderProgram &program, ShaderRegisters &state, std::uint32_t max_steps)
{
    RunResult result;
    std::vector<CallFrame> call_stack;
    std::vector<IfFrame> if_stack;
    std::vector<LoopFrame> loop_stack;
    std::uint32_t pc = program.entry;

    auto fail = [&](std::uint32_t at)
    {
        result.ok = false;
        result.pc = at;
        return result;
    };

    while (result.steps < max_steps)
    {
        if (pc >= program.code.size())
            return fail(pc);
        const std::uint32_t old_pc = pc;
        const Instruction inst = DecodeInstruction(program.code[pc]);
        ++result.steps;
        pc = old_pc + 1; // sequential successor; jumps overwrite below

        OperandDescriptor desc;
        bool have_desc = false;
        auto get_desc = [&]() -> const OperandDescriptor &
        {
            if (!have_desc)
            {
                if (inst.desc < program.opdescs.size())
                    desc = DecodeOperandDescriptor(program.opdescs[inst.desc]);
                have_desc = true;
            }
            return desc;
        };

        bool is_break = false;

        switch (inst.op)
        {
        case Op::NOP:
            break;

        case Op::END:
            result.ok = true;
            result.pc = old_pc;
            return result;

        case Op::MOVA: {
            const OperandDescriptor &d = get_desc();
            const Vec4 src = FetchSwizzled(state, inst.src1, inst.idx, d.src1_swizzle, d.src1_negate);
            if (d.dst_mask & 0x8u)
                state.a0x = static_cast<int>(src[0]); // truncating cast
            if (d.dst_mask & 0x4u)
                state.a0y = static_cast<int>(src[1]);
            break;
        }

        case Op::CMP: {
            const OperandDescriptor &d = get_desc();
            const Vec4 s1 = FetchSwizzled(state, inst.src1, inst.idx, d.src1_swizzle, d.src1_negate);
            const Vec4 s2 = FetchSwizzled(state, inst.src2, 0, d.src2_swizzle, d.src2_negate);
            state.cmp_x = CompareValue(s1[0], s2[0], inst.cmp_x);
            state.cmp_y = CompareValue(s1[1], s2[1], inst.cmp_y);
            break;
        }

        case Op::MOV:
        case Op::ADD:
        case Op::MUL:
        case Op::DP3:
        case Op::DP4:
        case Op::DPH:
        case Op::DST:
        case Op::SGE:
        case Op::SLT:
        case Op::FLR:
        case Op::MAX:
        case Op::MIN:
        case Op::RCP:
        case Op::RSQ:
        case Op::EX2:
        case Op::LG2:
        case Op::LITP:
        case Op::DPHI:
        case Op::DSTI:
        case Op::SGEI:
        case Op::SLTI:
        case Op::MAD:
        case Op::MADI: {
            const OperandDescriptor &d = get_desc();
            // Source widths: F1/F5 give SRC1 the 7-bit field (the only one
            // that can reach the constant registers), F1i/F5i give it to
            // SRC2 / SRC3 respectively.
            std::uint32_t src1 = inst.src1, idx1 = inst.idx;
            std::uint32_t src2 = inst.src2, idx2 = 0;
            std::uint32_t src3 = inst.src3, idx3 = 0;
            if (inst.format == Format::F1i)
            {
                idx2 = inst.idx;
                idx1 = 0;
            }
            else if (inst.format == Format::F5)
            {
                idx2 = inst.idx;
            }
            else if (inst.format == Format::F5i)
            {
                idx3 = inst.idx;
            }

            const Vec4 s1 = FetchSwizzled(state, src1, idx1, d.src1_swizzle, d.src1_negate);
            const Vec4 s2 = FetchSwizzled(state, src2, idx2, d.src2_swizzle, d.src2_negate);
            const Vec4 s3 = FetchSwizzled(state, src3, idx3, d.src3_swizzle, d.src3_negate);
            Vec4 out{};

            auto dot = [](const Vec4 &a, const Vec4 &b, int comps)
            {
                float sum = 0.0f;
                for (int i = 0; i < comps; ++i)
                    sum += a[i] * b[i];
                return sum;
            };

            switch (inst.op)
            {
            case Op::MOV:
                out = s1;
                break;
            case Op::ADD:
                for (int i = 0; i < 4; ++i)
                    out[i] = s1[i] + s2[i];
                break;
            case Op::MUL:
                for (int i = 0; i < 4; ++i)
                    out[i] = s1[i] * s2[i];
                break;
            case Op::DP3: {
                const float value = dot(s1, s2, 3);
                out = Vec4{value, value, value, value};
                break;
            }
            case Op::DP4:
            case Op::DPHI: {
                const float value = dot(s1, s2, 4);
                out = Vec4{value, value, value, value};
                break;
            }
            case Op::DPH: {
                // SRC1 is made homogeneous: (s1.xyz, 1.0) . s2
                const float value = s1[0] * s2[0] + s1[1] * s2[1] + s1[2] * s2[2] + s2[3];
                out = Vec4{value, value, value, value};
                break;
            }
            case Op::DST:
                out = Vec4{1.0f, s1[1] * s2[1], s1[2], s2[3]};
                break;
            case Op::DSTI: // DST with sources swapped
                out = Vec4{1.0f, s2[1] * s1[1], s2[2], s1[3]};
                break;
            case Op::SGE:
            case Op::SGEI:
                for (int i = 0; i < 4; ++i)
                    out[i] = s1[i] >= s2[i] ? 1.0f : 0.0f;
                break;
            case Op::SLT:
            case Op::SLTI:
                for (int i = 0; i < 4; ++i)
                    out[i] = s1[i] < s2[i] ? 1.0f : 0.0f;
                break;
            case Op::FLR:
                for (int i = 0; i < 4; ++i)
                    out[i] = std::floor(s1[i]);
                break;
            case Op::MAX:
                for (int i = 0; i < 4; ++i)
                    out[i] = s1[i] >= s2[i] ? s1[i] : s2[i];
                break;
            case Op::MIN:
                for (int i = 0; i < 4; ++i)
                    out[i] = s1[i] <= s2[i] ? s1[i] : s2[i];
                break;
            case Op::RCP: {
                const float value = 1.0f / s1[0];
                out = Vec4{value, value, value, value};
                break;
            }
            case Op::RSQ: {
                const float value = 1.0f / std::sqrt(s1[0]);
                out = Vec4{value, value, value, value};
                break;
            }
            case Op::EX2: {
                const float value = std::exp2(s1[0]);
                out = Vec4{value, value, value, value};
                break;
            }
            case Op::LG2: {
                const float value = std::log2(s1[0]);
                out = Vec4{value, value, value, value};
                break;
            }
            case Op::LITP: {
                float y = s1[1];
                if (y > 127.9961f)
                    y = 127.9961f;
                if (y < -127.9961f)
                    y = -127.9961f;
                out = Vec4{s1[0] > 0.0f ? s1[0] : 0.0f, y, 0.0f, s1[3] > 0.0f ? s1[3] : 0.0f};
                state.cmp_x = s1[0] >= 0.0f;
                state.cmp_y = s1[3] >= 0.0f;
                break;
            }
            case Op::MAD:
            case Op::MADI:
                // DST[i] = SRC1[i] * SRC2[i] + SRC3[i] (not fused: the
                // intermediate is rounded on hardware).
                for (int i = 0; i < 4; ++i)
                    out[i] = s1[i] * s2[i] + s3[i];
                break;
            default:
                break;
            }
            WriteDestination(state, inst.dst, out, d.dst_mask);
            break;
        }

        // ------------------------------------------------ flow control

        case Op::JMPC:
            if (EvaluateCondition(state, inst.cond_op, inst.ref_x, inst.ref_y))
                pc = inst.target;
            break;

        case Op::JMPU: {
            const bool on = inst.int_id < state.b.size() && state.b[inst.int_id];
            // NUM bit 0 inverts the test (jump if the boolean is false).
            if (on == ((inst.num & 1u) == 0))
                pc = inst.target;
            break;
        }

        case Op::CALL:
        case Op::CALLC:
        case Op::CALLU: {
            bool take = true;
            if (inst.op == Op::CALLC)
                take = EvaluateCondition(state, inst.cond_op, inst.ref_x, inst.ref_y);
            else if (inst.op == Op::CALLU)
                take = inst.int_id < state.b.size() && state.b[inst.int_id];
            if (take)
            {
                if (call_stack.size() >= 4)
                    call_stack.erase(call_stack.begin()); // overflow discards the oldest entry
                call_stack.push_back(CallFrame{inst.target + inst.num, old_pc + 1});
                pc = inst.target;
            }
            break;
        }

        case Op::IFC:
        case Op::IFU: {
            bool on;
            if (inst.op == Op::IFU)
                on = inst.int_id < state.b.size() && state.b[inst.int_id];
            else
                on = EvaluateCondition(state, inst.cond_op, inst.ref_x, inst.ref_y);
            if (on)
            {
                // if-body runs until the else address, then skips to the end.
                if (if_stack.size() >= 8)
                    if_stack.erase(if_stack.begin());
                if_stack.push_back(IfFrame{inst.target, inst.target + inst.num});
            }
            else
            {
                pc = inst.target; // else block runs, then falls through to the end
            }
            break;
        }

        case Op::LOOP: {
            LoopFrame frame;
            frame.entry_address = old_pc + 1;
            frame.end_address = inst.target + 1;
            const auto &iu = state.i[inst.int_id < 4 ? inst.int_id : 0];
            frame.downcounter = static_cast<unsigned>(iu[0] & 0xFF);
            frame.address_increment = static_cast<unsigned>(iu[2] & 0xFF);
            frame.previous_aL = state.aL;
            if (loop_stack.size() >= 4)
                loop_stack.erase(loop_stack.begin());
            loop_stack.push_back(frame);
            state.aL = iu[1] & 0xFF;
            break;
        }

        case Op::BREAK:
            is_break = true;
            break;

        case Op::BREAKC:
            if (EvaluateCondition(state, inst.cond_op, inst.ref_x, inst.ref_y))
                is_break = true;
            break;

        case Op::EMIT:
        case Op::SETEMIT:
            // Geometry-shader-only; vertex shaders never emit.
            break;

        default:
            return fail(old_pc); // unimplemented opcode
        }

        // Scope-close checks (reference order: CALL, then IF, then LOOP).
        // All comparisons use the sequential successor of the executed
        // instruction, so a JMP at the end of a scope is never taken.
        std::uint32_t check = old_pc + 1;
        for (int i = 0; i < 4; ++i)
        {
            if (call_stack.empty() || call_stack.back().end != check)
                break;
            // Hardware quirk: when four CALL scopes close at once the last
            // pop misses its PC update.
            if (i < 3)
            {
                pc = call_stack.back().ret;
                check = pc;
            }
            call_stack.pop_back();
        }

        if (!if_stack.empty() && if_stack.back().else_address == old_pc + 1)
        {
            pc = if_stack.back().end_address;
            if_stack.pop_back();
        }

        if (is_break && loop_stack.empty())
            return fail(old_pc); // BREAK outside LOOP: the hardware hangs, we fail loudly

        if (!loop_stack.empty() &&
            (loop_stack.back().end_address == old_pc + 1 || is_break))
        {
            LoopFrame &frame = loop_stack.back();
            state.aL += static_cast<int>(frame.address_increment);
            const bool again = !is_break && frame.downcounter-- != 0;
            if (again)
            {
                pc = frame.entry_address;
            }
            else
            {
                pc = frame.end_address;
                const int previous_aL = frame.previous_aL;
                loop_stack.pop_back();
                // Restore the pre-LOOP aL only when a surrounding LOOP remains.
                if (!loop_stack.empty())
                    state.aL = previous_aL;
            }
        }
    }

    return fail(pc); // step budget exhausted (runaway loop guard)
}

} // namespace psds::pica
