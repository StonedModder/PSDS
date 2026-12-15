/*
 * PSDS graphics - PICA200 command processor.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Consumes a GPU display-list command buffer (pairs of parameter word +
 * command header word followed by extra parameter words, per 3dbrew
 * "GPU/Internal_Registers") and folds it into a VertexPipelineState.
 * Covers the vertex-pipeline registers (shader code / operand descriptor /
 * uniform transfers with float1.7.16 packing, attribute formats, fixed
 * attributes, draw triggers) plus GPUREG_FINALIZE. Unknown registers are
 * kept in the raw register file and the write trace but have no semantic
 * effect.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <map>

#include "vertex_pipeline.hpp"

namespace psds::pica
{

class CommandProcessor
{
public:
    // Process one command buffer. Stops early on GPUREG_FINALIZE (writes
    // after it are ignored, matching the documented stop behaviour).
    void Process(const std::uint32_t *words, std::size_t count, VertexPipelineState &state);

    // Raw register file (masked writes land here first). Useful for tests
    // and for downstream consumers that read unmodeled registers.
    std::uint32_t ReadRegister(std::uint16_t reg) const;

private:
    void WriteRegister(std::uint16_t reg, std::uint32_t param, std::uint8_t mask,
                       VertexPipelineState &state);
    void ApplyRegister(std::uint16_t reg, std::uint32_t value, VertexPipelineState &state);

    std::map<std::uint16_t, std::uint32_t> regs_;

    // Transfer FIFO cursors and staging buffers.
    int uniform_cursor_ = 0;
    bool uniform_float32_mode_ = false;
    int uniform_word_count_ = 0;
    std::uint32_t uniform_words_[4] = {0, 0, 0, 0};
    std::uint32_t code_cursor_ = 0;
    std::uint32_t opdesc_cursor_ = 0;
    int fixed_cursor_ = 0;
    int fixed_word_count_ = 0;
    std::uint32_t fixed_words_[3] = {0, 0, 0};
};

} // namespace psds::pica
