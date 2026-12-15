/*
 * PSDS graphics - host tests for the PICA200 command processor.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Hand-built display lists (parameter word, command header word, extra
 * parameter words) pin: header field decoding, byte-enable masks,
 * consecutive vs. repeated-register writes, the float1.7.16 uniform
 * packing, the int/bool uniform registers, the code and operand-descriptor
 * transfer FIFOs, attribute configuration, fixed attributes, draw
 * triggers, GPUREG_FINALIZE and the deterministic write trace.
 *
 * Build and run with
 * `make -C tests/graphics -f Makefile.graphics run`.
 */

#include "test_harness.hpp"

#include "command_processor.hpp"
#include "fixed24.hpp"
#include "pica_regs.hpp"

#include <vector>

using namespace psds::pica;

namespace
{

// Append one (parameter, header) command with `extra` further parameters.
void Cmd(std::vector<std::uint32_t> &buf, std::uint32_t param, std::uint16_t id,
         std::uint8_t mask = 0xF, std::uint8_t extra = 0, bool consecutive = false)
{
    buf.push_back(param);
    buf.push_back(EncodeCommandHeader(id, mask, extra, consecutive));
}

void CmdParams(std::vector<std::uint32_t> &buf, std::uint32_t first_param, std::uint16_t id,
               std::uint8_t mask, bool consecutive, std::initializer_list<std::uint32_t> extras)
{
    Cmd(buf, first_param, id, mask, (std::uint8_t)extras.size(), consecutive);
    for (std::uint32_t value : extras)
        buf.push_back(value);
}

void Run(const std::vector<std::uint32_t> &buf, VertexPipelineState &state)
{
    CommandProcessor proc;
    proc.Process(buf.data(), buf.size(), state);
}

void test_command_header_fields()
{
    begin("command-header-fields-decode");
    const CommandHeader h = DecodeCommandHeader(EncodeCommandHeader(0x02C1, 0x5, 0x22, true));
    CHECK_EQ(h.id, 0x02C1);
    CHECK_EQ(h.param_mask, 0x5);
    CHECK_EQ(h.extra_params, 0x22);
    CHECK(h.consecutive);
    const CommandHeader h2 = DecodeCommandHeader(0x00000107); // mask 0, no extras
    CHECK_EQ(h2.id, 0x0107);
    CHECK_EQ(h2.param_mask, 0);
    CHECK_EQ(h2.extra_params, 0);
    CHECK(!h2.consecutive);
    // 3dbrew example header: 0x802F011C -> id 0x011C, mask 0xF, 2 extras, consecutive.
    const CommandHeader h3 = DecodeCommandHeader(0x802F011C);
    CHECK_EQ(h3.id, 0x011C);
    CHECK_EQ(h3.param_mask, 0xF);
    CHECK_EQ(h3.extra_params, 2);
    CHECK(h3.consecutive);
}

void test_parameter_masking()
{
    begin("byte-mask-writes-merge-bytes");
    std::vector<std::uint32_t> buf;
    Cmd(buf, 0x11223344, REG_NUMVERTICES, 0x5);
    Cmd(buf, 0xAABBCCDD, REG_NUMVERTICES, 0xA);
    VertexPipelineState state;
    Run(buf, state);
    // byte 0 and 2 from the first write, bytes 1 and 3 from the second.
    CHECK_EQ(state.num_vertices, 0xAA22CC44u);
}

void test_consecutive_writes()
{
    begin("consecutive-mode-writes-sequential-registers");
    std::vector<std::uint32_t> buf;
    CmdParams(buf, 0x11, REG_VSH_INTUNIFORM_I0, 0xF, true, {0x22, 0x33});
    VertexPipelineState state;
    Run(buf, state);
    CHECK_EQ(state.int_uniforms[0][0], 0x11);
    CHECK_EQ(state.int_uniforms[1][0], 0x22);
    CHECK_EQ(state.int_uniforms[2][0], 0x33);

    begin("extra-parameters-write-the-same-register-without-consecutive");
    std::vector<std::uint32_t> buf2;
    CmdParams(buf2, 0x11, REG_NUMVERTICES, 0xF, false, {0x22, 0x33});
    VertexPipelineState state2;
    Run(buf2, state2);
    CHECK_EQ(state2.num_vertices, 0x33); // last write wins
    CHECK_EQ(state2.trace.size(), 3u);
    CHECK_EQ(state2.trace[0].reg, REG_NUMVERTICES);
    CHECK_EQ(state2.trace[1].reg, REG_NUMVERTICES);
    CHECK_EQ(state2.trace[2].reg, REG_NUMVERTICES);
}

void test_float_uniforms()
{
    begin("float-uniform-f24-packing-round-trips");
    std::vector<std::uint32_t> buf;
    Cmd(buf, 7, REG_VSH_FLOATUNIFORM_INDEX); // target c7, float1.7.16 mode
    const PackedVec24 packed = PackVec24(1.0f, 2.0f, 3.0f, 4.0f);
    CmdParams(buf, packed.words[0], REG_VSH_FLOATUNIFORM_DATA0, 0xF, true,
              {packed.words[1], packed.words[2]});
    // A second uniform flows into c8 through the FIFO's auto-increment.
    const PackedVec24 packed2 = PackVec24(-1.5f, 0.25f, 100.0f, -2.0f);
    CmdParams(buf, packed2.words[0], REG_VSH_FLOATUNIFORM_DATA0, 0xF, true,
              {packed2.words[1], packed2.words[2]});
    VertexPipelineState state;
    Run(buf, state);
    CHECK_CLOSE(state.float_uniforms[7].x, 1.0, 1e-6);
    CHECK_CLOSE(state.float_uniforms[7].y, 2.0, 1e-6);
    CHECK_CLOSE(state.float_uniforms[7].z, 3.0, 1e-6);
    CHECK_CLOSE(state.float_uniforms[7].w, 4.0, 1e-6);
    CHECK_CLOSE(state.float_uniforms[8].x, -1.5, 1e-6);
    CHECK_CLOSE(state.float_uniforms[8].y, 0.25, 1e-6);
    CHECK_CLOSE(state.float_uniforms[8].z, 100.0, 1e-6);
    CHECK_CLOSE(state.float_uniforms[8].w, -2.0, 1e-6);
    CHECK_CLOSE(state.float_uniforms[6].x, 0.0, 0.0);

    begin("float24-round-trips-exactly-representable-values");
    // -2^-10 is exact in float1.7.16 (16 explicit mantissa bits).
    const float values[4] = {1.0f, -0.5f, 64.0f, -0.0009765625f};
    float back[4];
    UnpackVec24(PackVec24(values[0], values[1], values[2], values[3]), back);
    CHECK_CLOSE(back[0], 1.0, 0.0);
    CHECK_CLOSE(back[1], -0.5, 0.0);
    CHECK_CLOSE(back[2], 64.0, 0.0);
    CHECK_CLOSE(back[3], -0.0009765625, 0.0);
    // Values needing more than 16 mantissa bits truncate (hardware behaviour).
    UnpackVec24(PackVec24(-1e-3f, 0, 0, 0), back);
    CHECK_CLOSE(back[0], -1e-3, 1e-7);

    begin("float-uniform-f32-mode-takes-four-words");
    std::vector<std::uint32_t> buf2;
    Cmd(buf2, 0x80000000u | 5u, REG_VSH_FLOATUNIFORM_INDEX); // float32 mode, target c5
    const float one = 1.0f, two = 2.0f, three = 3.0f, four = 4.0f;
    std::uint32_t w1, w2, w3, w4;
    __builtin_memcpy(&w1, &four, 4);   // W first
    __builtin_memcpy(&w2, &three, 4);  // then Z
    __builtin_memcpy(&w3, &two, 4);    // then Y
    __builtin_memcpy(&w4, &one, 4);    // X last
    CmdParams(buf2, w1, REG_VSH_FLOATUNIFORM_DATA0, 0xF, true, {w2, w3, w4});
    VertexPipelineState state2;
    Run(buf2, state2);
    CHECK_CLOSE(state2.float_uniforms[5].x, 1.0, 0.0);
    CHECK_CLOSE(state2.float_uniforms[5].y, 2.0, 0.0);
    CHECK_CLOSE(state2.float_uniforms[5].z, 3.0, 0.0);
    CHECK_CLOSE(state2.float_uniforms[5].w, 4.0, 0.0);
}

void test_int_and_bool_uniforms()
{
    begin("int-uniforms-unpack-bytes");
    std::vector<std::uint32_t> buf;
    Cmd(buf, 0x04030201u, REG_VSH_INTUNIFORM_I0 + 1);
    VertexPipelineState state;
    Run(buf, state);
    CHECK_EQ(state.int_uniforms[1][0], 1);
    CHECK_EQ(state.int_uniforms[1][1], 2);
    CHECK_EQ(state.int_uniforms[1][2], 3);
    CHECK_EQ(state.int_uniforms[1][3], 4);

    begin("bool-uniforms-map-bits");
    std::vector<std::uint32_t> buf2;
    Cmd(buf2, (1u << 0) | (1u << 3) | (1u << 9), REG_VSH_BOOLUNIFORM);
    VertexPipelineState state2;
    Run(buf2, state2);
    CHECK(state2.bool_uniforms[0]);
    CHECK(!state2.bool_uniforms[1]);
    CHECK(state2.bool_uniforms[3]);
    CHECK(state2.bool_uniforms[9]);
    CHECK(!state2.bool_uniforms[15]);
}

void test_transfers()
{
    begin("code-transfer-fifo-writes-words");
    std::vector<std::uint32_t> buf;
    Cmd(buf, 2, REG_VSH_CODETRANSFER_INDEX);
    CmdParams(buf, 0xAA000001u, REG_VSH_CODETRANSFER_DATA0, 0xF, true,
              {0xAA000002u, 0xAA000003u});
    Cmd(buf, 1, REG_VSH_CODETRANSFER_END);
    VertexPipelineState state;
    Run(buf, state);
    CHECK_EQ(state.shader_code.size(), 5u);
    CHECK_EQ(state.shader_code[2], 0xAA000001u);
    CHECK_EQ(state.shader_code[3], 0xAA000002u);
    CHECK_EQ(state.shader_code[4], 0xAA000003u);
    CHECK_EQ(state.shader_code[0], 0u);
    CHECK(state.code_transfer_done);

    begin("opdesc-transfer-fifo-writes-words");
    std::vector<std::uint32_t> buf2;
    Cmd(buf2, 1, REG_VSH_OPDESCS_INDEX);
    CmdParams(buf2, 0x1B, REG_VSH_OPDESCS_DATA0, 0xF, true, {0x1234});
    VertexPipelineState state2;
    Run(buf2, state2);
    CHECK_EQ(state2.opdescs.size(), 3u);
    CHECK_EQ(state2.opdescs[1], 0x1Bu);
    CHECK_EQ(state2.opdescs[2], 0x1234u);

    begin("entry-point-and-outmap-mask-are-captured");
    std::vector<std::uint32_t> buf3;
    Cmd(buf3, 0x7FFF0005u, REG_VSH_ENTRYPOINT);
    Cmd(buf3, 0x00000003u, REG_VSH_OUTMAP_MASK);
    Cmd(buf3, 2u, REG_VSH_NUM_ATTR);
    VertexPipelineState state3;
    Run(buf3, state3);
    CHECK_EQ(state3.entry_point, 5u);
    CHECK_EQ(state3.outmap_mask, 3u);
    CHECK_EQ(state3.num_input_attributes, 3u);
}

void test_attribute_config()
{
    begin("attribute-format-registers-decode-types-and-sizes");
    std::vector<std::uint32_t> buf;
    // attr0: FLOAT (3) + 32-bit (3) = 0xF; attr1: SHORT (2) + 16-bit (1) = 0x6.
    Cmd(buf, 0xFu | (0x6u << 4), REG_ATTRIBBUFFERS_FORMAT_LOW);
    // attr8: UBYTE (1) + 8-bit (0) = 0x1; fixed mask 0x123; total count 4.
    Cmd(buf, 0x1u | (0x123u << 16) | (3u << 28), REG_ATTRIBBUFFERS_FORMAT_HIGH);
    VertexPipelineState state;
    Run(buf, state);
    CHECK_EQ(state.attrib_formats[0].type, ATTR_FLOAT);
    CHECK_EQ(state.attrib_formats[0].size, 3);
    CHECK_EQ(state.attrib_formats[1].type, ATTR_SHORT);
    CHECK_EQ(state.attrib_formats[1].size, 1);
    CHECK_EQ(state.attrib_formats[8].type, ATTR_UBYTE);
    CHECK_EQ(state.attrib_formats[8].size, 0);
    CHECK_EQ(state.fixed_attrib_mask, 0x123u);
    CHECK_EQ(AttributeTypeBits(state.attrib_formats[0].size), 32u);
    CHECK_EQ(AttributeTypeBits(state.attrib_formats[1].size), 16u);

    begin("attribute-buffer-config-decodes-components-and-padding");
    std::vector<std::uint32_t> buf2;
    Cmd(buf2, 0x100, REG_ATTRIBBUFFER0_OFFSET + 3); // buffer 1 offset
    // components 0-7 = {0,1,2,12,13,14,15,7}
    const std::uint32_t c1 = (0u << 0) | (1u << 4) | (2u << 8) | (12u << 12) | (13u << 16) |
                             (14u << 20) | (15u << 24) | (7u << 28);
    Cmd(buf2, c1, REG_ATTRIBBUFFER0_CONFIG1 + 3);
    // components 8-11 = {8,9,10,11}, bytes per vertex 24, 12 components
    const std::uint32_t c2 = (8u << 0) | (9u << 4) | (10u << 8) | (11u << 12) | (24u << 16) |
                             (12u << 28);
    Cmd(buf2, c2, REG_ATTRIBBUFFER0_CONFIG2 + 3);
    VertexPipelineState state2;
    Run(buf2, state2);
    const AttributeBufferConfig &buffer = state2.attrib_buffers[1];
    CHECK_EQ(buffer.offset, 0x100u);
    CHECK_EQ(buffer.components[0], 0);
    CHECK_EQ(buffer.components[3], 12); // 4-byte padding
    CHECK_EQ(buffer.components[4], 13); // 8-byte padding
    CHECK_EQ(buffer.components[6], 15); // 16-byte padding
    CHECK_EQ(buffer.components[11], 11);
    CHECK_EQ(buffer.bytes_per_vertex, 24u);
    CHECK_EQ(buffer.num_components, 12);
}

void test_fixed_attributes()
{
    begin("fixed-attribute-data-unpacks-like-uniforms");
    std::vector<std::uint32_t> buf;
    Cmd(buf, 3, REG_FIXEDATTRIB_INDEX);
    const PackedVec24 packed = PackVec24(0.5f, -1.0f, 2.0f, 1.0f);
    CmdParams(buf, packed.words[0], REG_FIXEDATTRIB_DATA0, 0xF, false, {});
    CmdParams(buf, packed.words[1], REG_FIXEDATTRIB_DATA1, 0xF, false, {});
    CmdParams(buf, packed.words[2], REG_FIXEDATTRIB_DATA2, 0xF, false, {});
    VertexPipelineState state;
    Run(buf, state);
    CHECK_CLOSE(state.fixed_attribs[3].x, 0.5, 1e-6);
    CHECK_CLOSE(state.fixed_attribs[3].y, -1.0, 1e-6);
    CHECK_CLOSE(state.fixed_attribs[3].z, 2.0, 1e-6);
    CHECK_CLOSE(state.fixed_attribs[3].w, 1.0, 1e-6);
    CHECK_CLOSE(state.fixed_attribs[2].x, 0.0, 0.0); // untouched
}

void test_draws()
{
    begin("drawarrays-records-count-offset-and-mode");
    std::vector<std::uint32_t> buf;
    Cmd(buf, (2u << 8) | 15u, REG_PRIMITIVE_CONFIG); // triangle fan
    Cmd(buf, 42, REG_NUMVERTICES);
    Cmd(buf, 7, REG_VERTEX_OFFSET);
    Cmd(buf, 1, REG_DRAWARRAYS);
    VertexPipelineState state;
    Run(buf, state);
    CHECK_EQ(state.draws.size(), 1u);
    CHECK(state.draws[0].kind == DrawCall::Kind::Arrays);
    CHECK_EQ(state.draws[0].count, 42u);
    CHECK_EQ(state.draws[0].offset, 7u);
    CHECK_EQ(state.draws[0].primitive_mode, PRIMITIVE_TRIANGLE_FAN);

    begin("drawelements-records-index-info");
    std::vector<std::uint32_t> buf2;
    Cmd(buf2, 0x800000AAu, REG_INDEXBUFFER_CONFIG); // u16 indices at 0xAA
    Cmd(buf2, 30, REG_NUMVERTICES);
    Cmd(buf2, 1, REG_DRAWELEMENTS);
    VertexPipelineState state2;
    Run(buf2, state2);
    CHECK_EQ(state2.draws.size(), 1u);
    CHECK(state2.draws[0].kind == DrawCall::Kind::Elements);
    CHECK(state2.draws[0].index_u16);
    CHECK_EQ(state2.draws[0].index_offset, 0xAAu);
    CHECK_EQ(state2.draws[0].count, 30u);
}

void test_finalize_and_trace()
{
    begin("finalize-stops-command-processing");
    std::vector<std::uint32_t> buf;
    Cmd(buf, 5, REG_NUMVERTICES);
    Cmd(buf, 0x12345678u, REG_FINALIZE);
    Cmd(buf, 9, REG_NUMVERTICES); // must be ignored
    VertexPipelineState state;
    Run(buf, state);
    CHECK(state.finalized);
    CHECK_EQ(state.num_vertices, 5u);
    CHECK_EQ(state.trace.size(), 2u);

    begin("write-trace-is-deterministic");
    std::vector<std::uint32_t> buf2;
    Cmd(buf2, 0x11, REG_VSH_INTUNIFORM_I0);
    Cmd(buf2, 0x22, REG_VSH_INTUNIFORM_I0 + 1, 0x3);
    VertexPipelineState state2;
    Run(buf2, state2);
    CHECK_EQ(state2.trace.size(), 2u);
    CHECK_EQ(state2.trace[0].reg, REG_VSH_INTUNIFORM_I0);
    CHECK_EQ(state2.trace[0].param, 0x11u);
    CHECK_EQ(state2.trace[0].mask, 0xF);
    CHECK_EQ(state2.trace[1].reg, REG_VSH_INTUNIFORM_I0 + 1);
    CHECK_EQ(state2.trace[1].param, 0x22u);
    CHECK_EQ(state2.trace[1].mask, 0x3);

    begin("unknown-registers-only-land-in-the-raw-file");
    std::vector<std::uint32_t> buf3;
    Cmd(buf3, 0xDEADBEEFu, 0x02E0);
    VertexPipelineState state3;
    CommandProcessor proc;
    proc.Process(buf3.data(), buf3.size(), state3);
    CHECK_EQ(proc.ReadRegister(0x02E0), 0xDEADBEEFu);
    CHECK_EQ(state3.trace.size(), 1u);
    CHECK_EQ(state3.draws.size(), 0u);
}

} // namespace

int main()
{
    test_command_header_fields();
    test_parameter_masking();
    test_consecutive_writes();
    test_float_uniforms();
    test_int_and_bool_uniforms();
    test_transfers();
    test_attribute_config();
    test_fixed_attributes();
    test_draws();
    test_finalize_and_trace();
    return finish();
}
