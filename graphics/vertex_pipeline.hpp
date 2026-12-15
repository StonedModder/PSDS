/*
 * PSDS graphics - the vertex pipeline state a PICA200 command list builds up.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#pragma once

#include <array>
#include <cstdint>
#include <vector>

#include "pica_regs.hpp"

namespace psds::pica
{

struct Vec4f
{
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    float w = 0.0f;
};

struct AttributeFormat
{
    std::uint8_t type = 0; // AttributeType
    std::uint8_t size = 0; // 0..3 -> 8/16/24/32 bits per component
};

// One vertex array: which attributes (or 12..15 padding) make up a vertex.
struct AttributeBufferConfig
{
    std::uint32_t offset = 0;         // from GPUREG_ATTRIBBUFFERS_LOC
    std::array<std::uint8_t, 12> components{};
    std::uint32_t bytes_per_vertex = 0;
    std::uint8_t num_components = 0;
};

struct DrawCall
{
    enum class Kind : std::uint8_t
    {
        Arrays,
        Elements,
    };
    Kind kind = Kind::Arrays;
    std::uint32_t count = 0;          // GPUREG_NUMVERTICES
    std::uint32_t offset = 0;         // GPUREG_VERTEX_OFFSET
    std::uint32_t primitive_mode = 0; // GPUREG_PRIMITIVE_CONFIG bits 8-9
    std::uint32_t index_offset = 0;   // GPUREG_INDEXBUFFER_CONFIG bits 0-27 (Elements only)
    bool index_u16 = false;           // bit 31 of GPUREG_INDEXBUFFER_CONFIG
};

// A deterministic record of every register write the command processor
// performed, in buffer order.
struct RegisterWrite
{
    std::uint16_t reg = 0;
    std::uint32_t param = 0;
    std::uint8_t mask = 0;
};

struct VertexPipelineState
{
    // --- shader unit ---
    std::vector<std::uint32_t> shader_code;
    std::vector<std::uint32_t> opdescs;
    std::uint32_t entry_point = 0;
    std::uint32_t outmap_mask = 0;
    std::uint32_t inputbuffer_config = 0;
    std::uint32_t num_input_attributes = 0; // GPUREG_VSH_NUM_ATTR + 1
    std::uint64_t attribute_permutation = 0;
    std::array<Vec4f, 96> float_uniforms{};
    std::array<std::array<int, 4>, 4> int_uniforms{};
    std::array<bool, 16> bool_uniforms{};
    bool code_transfer_done = false;

    // --- vertex input ---
    std::uint32_t attrib_buffers_loc = 0;
    std::array<AttributeFormat, 12> attrib_formats{};
    std::array<AttributeBufferConfig, 12> attrib_buffers{};
    std::uint32_t fixed_attrib_mask = 0;
    std::array<Vec4f, 12> fixed_attribs{};

    // --- draw setup ---
    std::uint32_t primitive_mode = 0;
    std::uint32_t num_vertices = 0;
    std::uint32_t vertex_offset = 0;
    std::uint32_t index_buffer_config = 0;

    // --- results ---
    std::vector<DrawCall> draws;
    bool finalized = false;
    std::vector<RegisterWrite> trace;
};

} // namespace psds::pica
