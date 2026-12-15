/*
 * PSDS graphics - the first real guest frame through the pipeline.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * End-to-end: a hand-assembled PICA display list runs through the command
 * processor, the vertex fetch produces a vertex stream through the vertex
 * shader, a coloured triangle is rasterised into a VRAM render target, the
 * guest queues a framebuffer flush and a display transfer through the GSP
 * shared-memory GX command queue, SetBufferSwap flips the double-buffered
 * framebuffer on the next vblank, and the presented frame is read back as
 * RGBA8 and checked pixel by pixel.
 *
 * Expected colours are computed by hand from the barycentric coordinates
 * (screen vertices (0,32), (32,32), (0,0) of a 32x32 surface; pixels are
 * sampled at their centres).
 *
 * Build and run with
 * `make -C tests/graphics -f Makefile.graphics run`.
 */

#include "test_harness.hpp"

#include "command_processor.hpp"
#include "frame.hpp"
#include "fixed24.hpp"
#include "pica_regs.hpp"

#include <vector>

using namespace psds;
using namespace psds::gsp;

namespace
{

// ------------------------------------------------------- guest geometry

constexpr std::uint32_t kVram = 0x18000000u;
constexpr std::uint32_t kVertexData = kVram;         // 3 vertices x 32 bytes
constexpr std::uint32_t kRenderTarget = kVram + 0x1000; // 32x32 RGBA8
constexpr std::uint32_t kFramebuf0 = kVram + 0x2000;
constexpr std::uint32_t kFramebuf1 = kVram + 0x3000;
constexpr std::uint32_t kFrameSize = 32 * 32 * 4;

// ------------------------------------------------------- display list

// Append one (parameter, header) command with `extra` further parameters.
void Cmd(std::vector<std::uint32_t> &buf, std::uint32_t param, std::uint16_t id,
         std::uint8_t mask = 0xF, std::uint8_t extra = 0, bool consecutive = false)
{
    buf.push_back(param);
    buf.push_back(pica::EncodeCommandHeader(id, mask, extra, consecutive));
}

void CmdParams(std::vector<std::uint32_t> &buf, std::uint32_t first_param, std::uint16_t id,
               std::uint8_t mask, bool consecutive, std::initializer_list<std::uint32_t> extras)
{
    Cmd(buf, first_param, id, mask, (std::uint8_t)extras.size(), consecutive);
    for (std::uint32_t value : extras)
        buf.push_back(value);
}

// Operand descriptor: dst mask 0-3, src1 negate 4, src1 swizzle 5-12, ...
std::uint32_t Desc(std::uint8_t mask)
{
    return mask | (0x1Bu << 5) | (0x1Bu << 14) | (0x1Bu << 23);
}

// Format 1u (unary): DESC 0-6, SRC1 12-18, IDX_1 19-20, DST 21-25, op 26-31.
std::uint32_t F1u(std::uint32_t op, std::uint32_t dst, std::uint32_t src1, std::uint32_t desc)
{
    return desc | (src1 << 12) | (dst << 21) | (op << 26);
}

void WriteVertices(Memory &memory)
{
    // v0 red, v1 green, v2 blue; position NDC (x, y, 0, 1), colour 0..255.
    const float vertices[3][8] = {
        {-1.0f, -1.0f, 0.0f, 1.0f, 255.0f, 0.0f, 0.0f, 255.0f},
        {1.0f, -1.0f, 0.0f, 1.0f, 0.0f, 255.0f, 0.0f, 255.0f},
        {-1.0f, 1.0f, 0.0f, 1.0f, 0.0f, 0.0f, 255.0f, 255.0f},
    };
    for (unsigned i = 0; i < 3; ++i)
        memory.Write(kVertexData + i * 32, vertices[i], 32);
}

// The guest's command buffer: vertex shader "MOV o0, v0 / MOV o1, v1 / END",
// vertex array setup (two float4 attributes), one DrawArrays of 3 vertices.
std::vector<std::uint32_t> BuildDisplayList()
{
    std::vector<std::uint32_t> buf;
    // Operand descriptor 0: full destination mask, identity swizzles.
    Cmd(buf, 0, pica::REG_VSH_OPDESCS_INDEX);
    Cmd(buf, Desc(0xF), pica::REG_VSH_OPDESCS_DATA0);
    // Shader code: MOV o0, v0 ; MOV o1, v1 ; END (descriptor 0).
    Cmd(buf, 0, pica::REG_VSH_CODETRANSFER_INDEX);
    CmdParams(buf, F1u(0x13, 0, 0, 0), pica::REG_VSH_CODETRANSFER_DATA0, 0xF, true,
              {F1u(0x13, 1, 1, 0), 0x22u << 26});
    Cmd(buf, 1, pica::REG_VSH_CODETRANSFER_END);
    Cmd(buf, 0, pica::REG_VSH_ENTRYPOINT);
    Cmd(buf, 0x3, pica::REG_VSH_OUTMAP_MASK); // o0 position, o1 colour
    Cmd(buf, 0x3, pica::REG_VSH_INPUTBUFFER_CONFIG);
    Cmd(buf, 1, pica::REG_VSH_NUM_ATTR); // two input attributes
    // Vertex arrays: base VA, both attributes float32 x4, 32 bytes per
    // vertex, slot 0 -> attribute 0 (position), slot 1 -> attribute 1.
    Cmd(buf, kVertexData, pica::REG_ATTRIBBUFFERS_LOC);
    Cmd(buf, 0xFF, pica::REG_ATTRIBBUFFERS_FORMAT_LOW);
    Cmd(buf, 0, pica::REG_ATTRIBBUFFER0_OFFSET);
    Cmd(buf, 0x00000010, pica::REG_ATTRIBBUFFER0_CONFIG1);
    Cmd(buf, (32u << 16) | (2u << 28), pica::REG_ATTRIBBUFFER0_CONFIG2);
    // DrawArrays: 3 triangle vertices.
    Cmd(buf, 0, pica::REG_PRIMITIVE_CONFIG); // PRIMITIVE_TRIANGLES
    Cmd(buf, 3, pica::REG_NUMVERTICES);
    Cmd(buf, 0, pica::REG_VERTEX_OFFSET);
    Cmd(buf, 1, pica::REG_DRAWARRAYS);
    Cmd(buf, 0, pica::REG_FINALIZE);
    return buf;
}

void RunDisplayList(Memory &memory, pica::VertexPipelineState &state,
                    std::vector<RenderVertex> &stream)
{
    WriteVertices(memory);
    const std::vector<std::uint32_t> list = BuildDisplayList();
    pica::CommandProcessor processor;
    processor.Process(list.data(), list.size(), state);
    BuildVertexStream(state, memory, stream);
}

// --------------------------------------------------------------- tests

void test_display_list_to_vertex_stream()
{
    begin("pica-display-list-produces-the-vertex-stream");
    Memory memory(kVram, 0x10000);
    pica::VertexPipelineState state;
    std::vector<RenderVertex> stream;
    RunDisplayList(memory, state, stream);

    // The command processor folded the list into one draw of 3 vertices
    // with the transferred shader attached.
    CHECK_EQ(state.draws.size(), 1u);
    CHECK_EQ(state.draws[0].count, 3u);
    CHECK_EQ(state.draws[0].primitive_mode, 0u);
    CHECK_EQ(state.shader_code.size(), 3u);
    CHECK_EQ(state.opdescs.size(), 1u);
    CHECK_EQ(state.num_input_attributes, 2u);

    // The vertex fetch ran each vertex through the shader (a passthrough
    // into o0/o1) and produced the stream.
    CHECK_EQ(stream.size(), 3u);
    CHECK_CLOSE(stream[0].position.x, -1.0, 0.0);
    CHECK_CLOSE(stream[0].position.y, -1.0, 0.0);
    CHECK_CLOSE(stream[0].position.w, 1.0, 0.0);
    CHECK_CLOSE(stream[0].color.x, 255.0, 0.0);
    CHECK_CLOSE(stream[0].color.y, 0.0, 0.0);
    CHECK_CLOSE(stream[1].position.x, 1.0, 0.0);
    CHECK_CLOSE(stream[1].color.y, 255.0, 0.0);
    CHECK_CLOSE(stream[2].position.y, 1.0, 0.0);
    CHECK_CLOSE(stream[2].color.z, 255.0, 0.0);
}

void test_first_guest_frame()
{
    begin("first-guest-frame-presents-through-the-gsp-flip-path");
    Memory memory(kVram, 0x10000);
    pica::VertexPipelineState state;
    std::vector<RenderVertex> stream;
    RunDisplayList(memory, state, stream);
    CHECK_EQ(stream.size(), 3u);

    // GSP side: one client with rendering rights watches every event.
    FramePath path(memory);
    const int client = path.relay().RegisterClient(kAllEvents, true);
    path.framebuffers().ConfigureScreen(0, 32, 32);

    // Clear the render target with a queued MemoryFill (dispatches PSC0).
    GxCommand fill;
    fill.id = kGxMemoryFill;
    fill.words[0] = kRenderTarget;
    fill.words[1] = 0xFFFFFFFF; // opaque white
    fill.words[2] = kRenderTarget + kFrameSize;
    CHECK(path.queue(client).Enqueue(fill));
    CHECK_EQ(path.ProcessGxCommands(client), 1u);

    // Rasterise the triangle into the render target.
    Surface target;
    target.base = kRenderTarget;
    target.width = 32;
    target.height = 32;
    target.stride = 128;
    target.format = ColorFormat::RGBA8;
    RasteriseTriangle(stream[0], stream[1], stream[2], memory, target);

    // The guest flushes the framebuffer's cache regions and queues the
    // display transfer to the second display buffer.
    GxCommand flush;
    flush.id = kGxFlushCacheRegions;
    flush.words[0] = kRenderTarget;
    flush.words[1] = kFrameSize;
    GxCommand transfer;
    transfer.id = kGxDisplayTransfer;
    transfer.words[0] = kRenderTarget;
    transfer.words[1] = kFramebuf1;
    transfer.words[2] = 32 | (32 << 16); // source dims
    transfer.words[3] = 32 | (32 << 16); // output dims
    transfer.words[4] = 0;               // RGBA8 -> RGBA8
    CHECK(path.queue(client).Enqueue(flush));
    CHECK(path.queue(client).Enqueue(transfer));
    CHECK_EQ(path.ProcessGxCommands(client), 2u);
    CHECK_EQ(path.flushes().size(), 1u);
    CHECK_EQ(path.flushes()[0].address, kRenderTarget);
    CHECK_EQ(path.display_transfers(), 1u);

    // SetBufferSwap selects buffer 1; nothing is presented until vblank.
    FramebufferInfo info;
    info.active_framebuf = 1;
    info.framebuf0_addr = kFramebuf0;
    info.framebuf1_addr = kFramebuf1;
    info.framebuf_widthbytes = 128;
    info.format = 0; // RGBA8
    CHECK(path.framebuffers().SetBufferSwap(0, info));
    std::vector<texture::Texel> pixels;
    CHECK(!path.framebuffers().ReadPresentedRgba(0, pixels)); // not yet

    // The next vblank commits the swap and presents the frame.
    path.SignalVblank(0);
    CHECK(path.framebuffers().ReadPresentedRgba(0, pixels));
    CHECK_EQ(pixels.size(), 1024u);
    CHECK_EQ(path.framebuffers().swaps_presented(0), 1u);

    // The flip path queued its events in order: PSC0 (fill), PData
    // (transfer), VBlank0 (the swap).
    std::vector<Event> events = path.relay().Drain(client);
    CHECK_EQ(events.size(), 3u);
    CHECK_EQ(static_cast<unsigned>(events[0]), static_cast<unsigned>(Event::Psc0));
    CHECK_EQ(static_cast<unsigned>(events[1]), static_cast<unsigned>(Event::PData));
    CHECK_EQ(static_cast<unsigned>(events[2]), static_cast<unsigned>(Event::Vblank0));

    // Presented pixels (32x32, screen vertices (0,32) red, (32,32) green,
    // (0,0) blue, sampled at pixel centres):
    const auto at = [&pixels](unsigned x, unsigned y) { return pixels[y * 32 + x]; };

    // Outside the triangle: the MemoryFill's opaque white survives.
    CHECK_EQ(at(31, 0).r, 255);
    CHECK_EQ(at(31, 0).g, 255);
    CHECK_EQ(at(31, 0).b, 255);
    CHECK_EQ(at(31, 0).a, 255);
    CHECK_EQ(at(1, 0).b, 255);

    // Near the red vertex (0,32): 31/32 red + 1/64 green + 1/64 blue
    // (pixel centre sits half a pixel off both edges).
    CHECK_CLOSE(at(0, 31).r, 247.0, 2.0);
    CHECK_CLOSE(at(0, 31).g, 4.0, 2.0);
    CHECK_CLOSE(at(0, 31).b, 4.0, 2.0);
    CHECK_EQ(at(0, 31).a, 255);

    // Interior: 1/32 red + 16.5/32 green + 14.5/32 blue.
    CHECK_CLOSE(at(16, 17).r, 8.0, 2.0);
    CHECK_CLOSE(at(16, 17).g, 131.0, 2.0);
    CHECK_CLOSE(at(16, 17).b, 116.0, 2.0);

    // Near the green vertex (32,32): 1/32 red + 30.5/32 green + 1/64 blue.
    CHECK_CLOSE(at(30, 31).r, 8.0, 2.0);
    CHECK_CLOSE(at(30, 31).g, 243.0, 2.0);
    CHECK_CLOSE(at(30, 31).b, 4.0, 2.0);
}

void test_second_frame_flips_back()
{
    begin("second-guest-frame-flips-to-the-other-buffer");
    Memory memory(kVram, 0x10000);
    pica::VertexPipelineState state;
    std::vector<RenderVertex> stream;
    RunDisplayList(memory, state, stream);
    FramePath path(memory);
    const int client = path.relay().RegisterClient(kAllEvents, true);
    path.framebuffers().ConfigureScreen(0, 32, 32);

    Surface target;
    target.base = kRenderTarget;
    target.width = 32;
    target.height = 32;
    target.stride = 128;
    target.format = ColorFormat::RGBA8;
    RasteriseTriangle(stream[0], stream[1], stream[2], memory, target);

    // Frame 1 presents buffer 1, frame 2 presents buffer 0.
    FramebufferInfo info;
    info.framebuf0_addr = kFramebuf0;
    info.framebuf1_addr = kFramebuf1;
    info.framebuf_widthbytes = 128;
    info.format = 0;
    info.active_framebuf = 1;
    CHECK(path.framebuffers().SetBufferSwap(0, info));
    path.SignalVblank(0);
    info.active_framebuf = 0;
    CHECK(path.framebuffers().SetBufferSwap(0, info));
    // The second swap waits for the next vblank: the old frame stays up.
    std::vector<texture::Texel> pixels;
    CHECK(path.framebuffers().ReadPresentedRgba(0, pixels));
    CHECK_EQ(path.framebuffers().presented(0).active_framebuf, 1u);
    path.SignalVblank(0);
    CHECK_EQ(path.framebuffers().presented(0).active_framebuf, 0u);
    CHECK_EQ(path.framebuffers().swaps_presented(0), 2u);

    // Buffer 0 was never rendered into, so the presented frame reads back
    // as the zero-filled region: the double-buffer pair is intact.
    CHECK(path.framebuffers().ReadPresentedRgba(0, pixels));
    CHECK_EQ(pixels[0].r, 0);
    CHECK_EQ(pixels[0].a, 0);
    (void)client;
}

} // namespace

int main()
{
    test_display_list_to_vertex_stream();
    test_first_guest_frame();
    test_second_frame_flips_back();
    return finish();
}
