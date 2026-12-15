/*
 * PSDS graphics - PICA200 command processor implementation.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "command_processor.hpp"

#include "fixed24.hpp"

namespace psds::pica
{

namespace
{
std::uint32_t MergeMasked(std::uint32_t old_value, std::uint32_t param, std::uint8_t mask)
{
    std::uint32_t result = old_value;
    for (int byte = 0; byte < 4; ++byte)
    {
        if (mask & (1u << byte))
        {
            const std::uint32_t m = 0xFFu << (8 * byte);
            result = (result & ~m) | (param & m);
        }
    }
    return result;
}
} // namespace

std::uint32_t CommandProcessor::ReadRegister(std::uint16_t reg) const
{
    auto it = regs_.find(reg);
    return it == regs_.end() ? 0u : it->second;
}

void CommandProcessor::Process(const std::uint32_t *words, std::size_t count,
                               VertexPipelineState &state)
{
    std::size_t pos = 0;
    while (pos + 1 < count)
    {
        if (state.finalized)
            return;
        // Command word order: first parameter word, then the header word,
        // then `extra_params` further parameter words.
        const std::uint32_t first_param = words[pos];
        const CommandHeader header = DecodeCommandHeader(words[pos + 1]);
        pos += 2;
        const std::size_t total_params = 1u + header.extra_params;
        if (pos + header.extra_params > count)
            return; // truncated buffer: stop, ignore the partial command
        std::uint16_t reg = header.id;
        for (std::size_t i = 0; i < total_params; ++i)
        {
            const std::uint32_t param = (i == 0) ? first_param : words[pos + i - 1];
            WriteRegister(reg, param, header.param_mask, state);
            if (state.finalized)
                return;
            if (header.consecutive)
                reg = static_cast<std::uint16_t>(reg + 1);
        }
        pos += header.extra_params;
    }
}

void CommandProcessor::WriteRegister(std::uint16_t reg, std::uint32_t param, std::uint8_t mask,
                                     VertexPipelineState &state)
{
    state.trace.push_back(RegisterWrite{reg, param, mask});
    const std::uint32_t value = MergeMasked(ReadRegister(reg), param, mask);
    regs_[reg] = value;
    ApplyRegister(reg, value, state);
}

void CommandProcessor::ApplyRegister(std::uint16_t reg, std::uint32_t value,
                                     VertexPipelineState &state)
{
    using namespace pica;

    switch (reg)
    {
    case REG_FINALIZE:
        state.finalized = true;
        return;

        // ------------------------------------------------- shader unit

    case REG_VSH_BOOLUNIFORM:
        for (int i = 0; i < 16; ++i)
            state.bool_uniforms[i] = ((value >> i) & 1u) != 0;
        return;

    case REG_VSH_INTUNIFORM_I0:
    case REG_VSH_INTUNIFORM_I0 + 1:
    case REG_VSH_INTUNIFORM_I0 + 2:
    case REG_VSH_INTUNIFORM_I0 + 3: {
        auto &dst = state.int_uniforms[reg - REG_VSH_INTUNIFORM_I0];
        for (int i = 0; i < 4; ++i)
            dst[i] = static_cast<int>((value >> (8 * i)) & 0xFFu);
        return;
    }

    case REG_VSH_INPUTBUFFER_CONFIG:
        state.inputbuffer_config = value;
        return;

    case REG_VSH_ENTRYPOINT:
        state.entry_point = value & 0xFFFFu;
        return;

    case REG_VSH_ATTRIBUTES_PERMUTATION_LOW:
        state.attribute_permutation =
            (state.attribute_permutation & 0xFFFFFFFF00000000ull) | value;
        return;

    case REG_VSH_ATTRIBUTES_PERMUTATION_HIGH:
        state.attribute_permutation =
            (state.attribute_permutation & 0xFFFFFFFFull) | (static_cast<std::uint64_t>(value) << 32);
        return;

    case REG_VSH_OUTMAP_MASK:
        state.outmap_mask = value & 0xFFFFu;
        return;

    case REG_VSH_CODETRANSFER_END:
        state.code_transfer_done = value != 0;
        return;

    case REG_VSH_FLOATUNIFORM_INDEX:
        uniform_cursor_ = static_cast<int>(value & 0xFFu);
        uniform_float32_mode_ = ((value >> 31) & 1u) != 0;
        uniform_word_count_ = 0;
        return;

    case REG_VSH_CODETRANSFER_INDEX:
        code_cursor_ = value & 0xFFFu;
        return;

    case REG_VSH_OPDESCS_INDEX:
        opdesc_cursor_ = value & 0xFFFu;
        return;

    case REG_FIXEDATTRIB_INDEX:
        fixed_cursor_ = static_cast<int>(value & 0xFu);
        return;

        // --------------------------------------------- vertex input state

    case REG_ATTRIBBUFFERS_LOC:
        state.attrib_buffers_loc = value & 0x1FFFFFFEu;
        return;

    case REG_ATTRIBBUFFERS_FORMAT_LOW:
    case REG_ATTRIBBUFFERS_FORMAT_HIGH: {
        // 4 bits per attribute: type in bits 0-1, size in bits 2-3.
        const unsigned base = (reg == REG_ATTRIBBUFFERS_FORMAT_LOW) ? 0u : 8u;
        const unsigned count = (reg == REG_ATTRIBBUFFERS_FORMAT_LOW) ? 8u : 4u;
        for (unsigned i = 0; i < count; ++i)
        {
            auto &fmt = state.attrib_formats[base + i];
            fmt.type = static_cast<std::uint8_t>((value >> (4 * i)) & 0x3u);
            fmt.size = static_cast<std::uint8_t>((value >> (4 * i + 2)) & 0x3u);
        }
        if (reg == REG_ATTRIBBUFFERS_FORMAT_HIGH)
            state.fixed_attrib_mask = (value >> 16) & 0xFFFu;
        return;
    }

    case REG_PRIMITIVE_CONFIG:
        state.primitive_mode = (value >> 8) & 0x3u;
        return;

    case REG_NUMVERTICES:
        state.num_vertices = value;
        return;

    case REG_VERTEX_OFFSET:
        state.vertex_offset = value;
        return;

    case REG_INDEXBUFFER_CONFIG:
        state.index_buffer_config = value;
        return;

    case REG_VSH_NUM_ATTR:
        state.num_input_attributes = (value & 0xFu) + 1u;
        return;

    case REG_DRAWARRAYS:
        if (value != 0)
        {
            DrawCall draw;
            draw.kind = DrawCall::Kind::Arrays;
            draw.count = state.num_vertices;
            draw.offset = state.vertex_offset;
            draw.primitive_mode = state.primitive_mode;
            state.draws.push_back(draw);
        }
        return;

    case REG_DRAWELEMENTS:
        if (value != 0)
        {
            DrawCall draw;
            draw.kind = DrawCall::Kind::Elements;
            draw.count = state.num_vertices;
            draw.offset = state.vertex_offset;
            draw.primitive_mode = state.primitive_mode;
            draw.index_offset = state.index_buffer_config & 0x0FFFFFFFu;
            draw.index_u16 = ((state.index_buffer_config >> 31) & 1u) != 0;
            state.draws.push_back(draw);
        }
        return;

    default:
        break;
    }

    // ------------------------------------------------- transfer FIFOs

    if (reg >= REG_VSH_FLOATUNIFORM_DATA0 && reg < REG_VSH_FLOATUNIFORM_DATA0 + 8)
    {
        uniform_words_[uniform_word_count_++] = value;
        const int needed = uniform_float32_mode_ ? 4 : 3;
        if (uniform_word_count_ == needed)
        {
            Vec4f &dst = state.float_uniforms[uniform_cursor_ & 0x7F];
            if (uniform_float32_mode_)
            {
                // Four float32 words, components in reverse order W,Z,Y,X.
                float out[4];
                for (int i = 0; i < 4; ++i)
                {
                    const std::uint32_t bits = uniform_words_[i];
                    __builtin_memcpy(&out[i], &bits, sizeof out[i]);
                }
                dst.w = out[0];
                dst.z = out[1];
                dst.y = out[2];
                dst.x = out[3];
            }
            else
            {
                PackedVec24 packed{{uniform_words_[0], uniform_words_[1], uniform_words_[2]}};
                float out[4];
                UnpackVec24(packed, out);
                dst.x = out[0];
                dst.y = out[1];
                dst.z = out[2];
                dst.w = out[3];
            }
            uniform_cursor_ = (uniform_cursor_ + 1) & 0x7F;
            uniform_word_count_ = 0;
        }
        return;
    }

    if (reg >= REG_VSH_CODETRANSFER_DATA0 && reg < REG_VSH_CODETRANSFER_DATA0 + 8)
    {
        if (state.shader_code.size() <= code_cursor_)
            state.shader_code.resize(code_cursor_ + 1);
        state.shader_code[code_cursor_] = value;
        code_cursor_ = (code_cursor_ + 1) & 0xFFFu;
        return;
    }

    if (reg >= REG_VSH_OPDESCS_DATA0 && reg < REG_VSH_OPDESCS_DATA0 + 8)
    {
        if (state.opdescs.size() <= opdesc_cursor_)
            state.opdescs.resize(opdesc_cursor_ + 1);
        state.opdescs[opdesc_cursor_] = value;
        opdesc_cursor_ = (opdesc_cursor_ + 1) & 0xFFFu;
        return;
    }

    if (reg >= REG_FIXEDATTRIB_DATA0 && reg <= REG_FIXEDATTRIB_DATA2)
    {
        if (fixed_cursor_ >= 0 && fixed_cursor_ < 12)
        {
            const int slot = reg - REG_FIXEDATTRIB_DATA0;
            fixed_words_[slot] = value;
            fixed_word_count_ |= 1 << slot;
            if (fixed_word_count_ == 0x7)
            {
                PackedVec24 packed{{fixed_words_[0], fixed_words_[1], fixed_words_[2]}};
                float out[4];
                UnpackVec24(packed, out);
                Vec4f &dst = state.fixed_attribs[fixed_cursor_];
                dst.x = out[0];
                dst.y = out[1];
                dst.z = out[2];
                dst.w = out[3];
                fixed_word_count_ = 0;
            }
        }
        return;
    }

    // Per-buffer vertex array configuration: three registers per buffer.
    if (reg >= REG_ATTRIBBUFFER0_OFFSET && reg < REG_ATTRIBBUFFER0_OFFSET + 12 * 3)
    {
        const unsigned index = (reg - REG_ATTRIBBUFFER0_OFFSET) / 3;
        const unsigned which = (reg - REG_ATTRIBBUFFER0_OFFSET) % 3;
        auto &buffer = state.attrib_buffers[index];
        if (which == 0)
        {
            buffer.offset = value & 0x0FFFFFFFu;
        }
        else if (which == 1)
        {
            for (int i = 0; i < 8; ++i)
                buffer.components[i] = static_cast<std::uint8_t>((value >> (4 * i)) & 0xFu);
        }
        else
        {
            for (int i = 0; i < 4; ++i)
                buffer.components[8 + i] = static_cast<std::uint8_t>((value >> (4 * i)) & 0xFu);
            buffer.bytes_per_vertex = (value >> 16) & 0xFFu;
            buffer.num_components = static_cast<std::uint8_t>((value >> 28) & 0xFu);
        }
        return;
    }

    // Unmodeled register: kept in the raw file and the trace only.
}

} // namespace psds::pica
