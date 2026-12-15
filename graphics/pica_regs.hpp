/*
 * PSDS graphics - PICA200 register map and GPU command header layout.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Sources: 3dbrew "GPU/Internal_Registers" (command header: bits 0-15
 * command ID, 16-19 parameter mask, 20-27 extra parameter count, 31
 * consecutive writing mode) and the register list tables of the same page.
 * A command word sequence is: first parameter word, then the header word,
 * then zero or more extra parameter words.
 */
#pragma once

#include <cstdint>

namespace psds::pica
{

// ---------------------------------------------------------------- commands

struct CommandHeader
{
    std::uint16_t id = 0;          // bits 0-15: register (command) ID
    std::uint8_t param_mask = 0;   // bits 16-19: byte enable mask, bit N gates byte N
    std::uint8_t extra_params = 0; // bits 20-27: number of parameter words after the header
    bool consecutive = false;      // bit 31: increment the register ID after each parameter
};

constexpr CommandHeader DecodeCommandHeader(std::uint32_t word)
{
    CommandHeader h;
    h.id = static_cast<std::uint16_t>(word & 0xFFFFu);
    h.param_mask = static_cast<std::uint8_t>((word >> 16) & 0xFu);
    h.extra_params = static_cast<std::uint8_t>((word >> 20) & 0xFFu);
    h.consecutive = ((word >> 31) & 1u) != 0;
    return h;
}

constexpr std::uint32_t EncodeCommandHeader(std::uint16_t id, std::uint8_t mask, std::uint8_t extra,
                                            bool consecutive)
{
    return (static_cast<std::uint32_t>(id) & 0xFFFFu) | ((static_cast<std::uint32_t>(mask) & 0xFu) << 16) |
           ((static_cast<std::uint32_t>(extra) & 0xFFu) << 20) |
           (consecutive ? 0x80000000u : 0u);
}

// ----------------------------------------------------------- register IDs

enum RegisterId : std::uint16_t
{
    REG_FINALIZE = 0x0010, // any write ends command processing of the buffer

    // Geometry pipeline (vertex array / draw setup).
    REG_ATTRIBBUFFERS_LOC = 0x0200,
    REG_ATTRIBBUFFERS_FORMAT_LOW = 0x0201,
    REG_ATTRIBBUFFERS_FORMAT_HIGH = 0x0202,
    REG_ATTRIBBUFFER0_OFFSET = 0x0203, // then 3 registers per buffer: OFFSET, CONFIG1, CONFIG2
    REG_ATTRIBBUFFER0_CONFIG1 = 0x0204,
    REG_ATTRIBBUFFER0_CONFIG2 = 0x0205,
    REG_INDEXBUFFER_CONFIG = 0x0227,
    REG_NUMVERTICES = 0x0228,
    REG_GEOSTAGE_CONFIG = 0x0229,
    REG_VERTEX_OFFSET = 0x022A,
    REG_POST_VERTEX_CACHE_NUM = 0x022D,
    REG_DRAWARRAYS = 0x022E,
    REG_DRAWELEMENTS = 0x022F,
    REG_VTX_FUNC = 0x0231,
    REG_FIXEDATTRIB_INDEX = 0x0232,
    REG_FIXEDATTRIB_DATA0 = 0x0233, // DATA0, DATA1, DATA2 (see fixed24.hpp)
    REG_FIXEDATTRIB_DATA1 = 0x0234,
    REG_FIXEDATTRIB_DATA2 = 0x0235,
    REG_VSH_NUM_ATTR = 0x0242,
    REG_VSH_COM_MODE = 0x0244,
    REG_START_DRAW_FUNC0 = 0x0245,
    REG_PRIMITIVE_CONFIG = 0x025E,
    REG_RESTART_PRIMITIVE = 0x025F,

    // Vertex shader unit (the geometry unit mirrors these at -0x30).
    REG_VSH_BOOLUNIFORM = 0x02B0,
    REG_VSH_INTUNIFORM_I0 = 0x02B1,
    REG_VSH_INPUTBUFFER_CONFIG = 0x02B9,
    REG_VSH_ENTRYPOINT = 0x02BA,
    REG_VSH_ATTRIBUTES_PERMUTATION_LOW = 0x02BB,
    REG_VSH_ATTRIBUTES_PERMUTATION_HIGH = 0x02BC,
    REG_VSH_OUTMAP_MASK = 0x02BD,
    REG_VSH_CODETRANSFER_END = 0x02BF,
    REG_VSH_FLOATUNIFORM_INDEX = 0x02C0,
    REG_VSH_FLOATUNIFORM_DATA0 = 0x02C1, // 8 aliased FIFO ports
    REG_VSH_CODETRANSFER_INDEX = 0x02CB,
    REG_VSH_CODETRANSFER_DATA0 = 0x02CC, // 8 aliased FIFO ports
    REG_VSH_OPDESCS_INDEX = 0x02D5,
    REG_VSH_OPDESCS_DATA0 = 0x02D6, // 8 aliased FIFO ports
};

// GPUREG_PRIMITIVE_CONFIG bits 8-9.
enum PrimitiveMode : std::uint32_t
{
    PRIMITIVE_TRIANGLES = 0,
    PRIMITIVE_TRIANGLE_STRIP = 1,
    PRIMITIVE_TRIANGLE_FAN = 2,
    PRIMITIVE_GEOMETRY = 3,
};

// GPUREG_ATTRIBBUFFERS_FORMAT_LOW[i] attribute types (2 bits).
enum AttributeType : std::uint8_t
{
    ATTR_BYTE = 0,
    ATTR_UBYTE = 1,
    ATTR_SHORT = 2,
    ATTR_FLOAT = 3,
};

// The size field (2 bits) selects 8 / 16 / 24 / 32 bits per component.
constexpr unsigned AttributeTypeBits(std::uint8_t size_field)
{
    return 8u * (static_cast<unsigned>(size_field) + 1u);
}

} // namespace psds::pica
