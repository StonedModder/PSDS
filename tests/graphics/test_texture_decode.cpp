/*
 * PSDS graphics - host tests for PICA200 texture decode.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Each format is pinned by a golden decode: the expected RGBA8 texels are
 * hand-computed from the format definition (5->8 expansion is (c<<3)|(c>>2),
 * 4->8 is (c<<4)|c, 4-bit nibble expansion repeats the nibble). The ETC1
 * goldens come from the Khronos modifier tables and pixel-index mapping.
 *
 * Build and run with
 * `make -C tests/graphics -f Makefile.graphics run`.
 */

#include "test_harness.hpp"

#include "texture.hpp"

#include <vector>

using namespace psds::texture;

namespace
{

bool TexelIs(const Texel &t, int r, int g, int b, int a)
{
    return t.r == r && t.g == g && t.b == b && t.a == a;
}

Texel DecodeOne(Format format, std::initializer_list<std::uint8_t> bytes)
{
    std::vector<std::uint8_t> data(bytes);
    return DecodeTexel(format, data.data());
}

void test_uncompressed_formats()
{
    begin("rgba8-and-rgb8-pass-through");
    const Texel t0 = DecodeOne(Format::RGBA8, {0x11, 0x22, 0x33, 0x44});
    CHECK(TexelIs(t0, 0x11, 0x22, 0x33, 0x44));
    const Texel t1 = DecodeOne(Format::RGB8, {0x12, 0x34, 0x56});
    CHECK(TexelIs(t1, 0x12, 0x34, 0x56, 255));

    begin("rgb565-expands-565-components");
    // 5->8 is (c<<3)|(c>>2), 6->8 is (c<<2)|(c>>4).
    CHECK(TexelIs(DecodeOne(Format::RGB565, {0x00, 0xF8}), 255, 0, 0, 255));   // 0xF800
    CHECK(TexelIs(DecodeOne(Format::RGB565, {0xE0, 0x07}), 0, 255, 0, 255));   // 0x07E0
    CHECK(TexelIs(DecodeOne(Format::RGB565, {0x1F, 0x00}), 0, 0, 255, 255));   // 0x001F
    // 0x1234: r=2 -> 16, g=17 -> 69, b=20 -> 165
    CHECK(TexelIs(DecodeOne(Format::RGB565, {0x34, 0x12}), 16, 69, 165, 255));

    begin("rgba5551-expands-and-splits-alpha");
    // 0x8410: r=16 -> 132, g=16 -> 132, b=8 -> 66, a=0
    CHECK(TexelIs(DecodeOne(Format::RGBA5551, {0x10, 0x84}), 132, 132, 66, 0));
    // 0xABCD: r=21 -> 173, g=15 -> 123, b=6 -> 49, a=1
    CHECK(TexelIs(DecodeOne(Format::RGBA5551, {0xCD, 0xAB}), 173, 123, 49, 255));
    CHECK(TexelIs(DecodeOne(Format::RGBA5551, {0xFF, 0xFF}), 255, 255, 255, 255));
    CHECK(TexelIs(DecodeOne(Format::RGBA5551, {0x01, 0x00}), 0, 0, 0, 255));
    CHECK(TexelIs(DecodeOne(Format::RGBA5551, {0x00, 0x00}), 0, 0, 0, 0));

    begin("rgba4-expands-nibbles");
    // 0x1234: r=1 -> 0x11, g=2 -> 0x22, b=3 -> 0x33, a=4 -> 0x44
    CHECK(TexelIs(DecodeOne(Format::RGBA4, {0x34, 0x12}), 0x11, 0x22, 0x33, 0x44));
    CHECK(TexelIs(DecodeOne(Format::RGBA4, {0x0F, 0xF0}), 255, 0, 0, 255));

    begin("la8-and-l8-luminance-formats");
    CHECK(TexelIs(DecodeOne(Format::LA8, {0x12, 0x34}), 0x12, 0x12, 0x12, 0x34));
    CHECK(TexelIs(DecodeOne(Format::L8, {0x80}), 128, 128, 128, 255));

    begin("a8-and-hilo8-keep-alpha-and-hilo");
    CHECK(TexelIs(DecodeOne(Format::A8, {0x80}), 0, 0, 0, 128));
    CHECK(TexelIs(DecodeOne(Format::HILO8, {0x12, 0x34}), 0x12, 0x34, 0, 255));
}

void test_morton_layout()
{
    begin("morton8x8-layout-de-tiles-textures");
    // 8x8 RGBA8 image where texel (x,y) should decode to (x, y, x+y, 255).
    std::vector<std::uint8_t> data(8 * 8 * 4, 0);
    for (std::uint32_t y = 0; y < 8; ++y)
    {
        for (std::uint32_t x = 0; x < 8; ++x)
        {
            const std::size_t offset = TexelOffset(Format::RGBA8, Layout::Morton8x8, 8, 8, x, y);
            data[offset + 0] = (std::uint8_t)x;
            data[offset + 1] = (std::uint8_t)y;
            data[offset + 2] = (std::uint8_t)(x + y);
            data[offset + 3] = 255;
        }
    }
    std::vector<Texel> out;
    CHECK(DecodeImage(Format::RGBA8, Layout::Morton8x8, data.data(), data.size(), 8, 8, out));
    CHECK_EQ(out.size(), 64u);
    bool all_match = true;
    for (std::uint32_t y = 0; y < 8; ++y)
    {
        for (std::uint32_t x = 0; x < 8; ++x)
        {
            all_match = all_match && TexelIs(out[y * 8 + x], x, y, x + y, 255);
        }
    }
    CHECK(all_match);

    // The same bytes read linearly come out shuffled: linear (0,1) lands on
    // the texel morton-placed at offset 8, which is (0,2).
    std::vector<Texel> linear;
    CHECK(DecodeImage(Format::RGBA8, Layout::Linear, data.data(), data.size(), 8, 8, linear));
    CHECK(TexelIs(linear[0 * 8 + 0], 0, 0, 0, 255));
    CHECK(TexelIs(linear[1 * 8 + 0], 0, 2, 2, 255));
}

// ETC1 goldens (see graphics/texture.cpp for the bit layout).
constexpr std::uint8_t kEtc1BlockA[8] = {0x80, 0x40, 0x20, 0x00, 0x00, 0x00, 0x00, 0x00};
constexpr std::uint8_t kEtc1BlockB[8] = {0x80, 0x40, 0x20, 0x4A, 0x00, 0x0C, 0x00, 0x0A};
constexpr std::uint8_t kEtc1BlockC[8] = {0xF0, 0xF0, 0xF0, 0x4D, 0x00, 0x00, 0xFF, 0xFF};
constexpr std::uint8_t kEtc1BlockD[8] = {0xA3, 0x56, 0x29, 0x02, 0x00, 0x00, 0x00, 0x00};

void test_etc1()
{
    {
        begin("etc1-individual-block-golden");
        // base1 = (8,4,2) 4-bit -> (136,68,34), base2 = (0,0,0), table 0
        // ({+2,+8,-2,-8}), all pixel indices 00 (+2), flip 0 (left/right).
        Texel block[16];
        DecodeEtc1Block(kEtc1BlockA, block);
        CHECK(TexelIs(block[0], 138, 70, 36, 255));  // (0,0) left subblock
        CHECK(TexelIs(block[1 * 4 + 1], 138, 70, 36, 255));
        CHECK(TexelIs(block[0 * 4 + 2], 2, 2, 2, 255)); // (2,0) right subblock
        CHECK(TexelIs(block[3 * 4 + 3], 2, 2, 2, 255)); // (3,3)
    }
    {
        begin("etc1-pixel-index-mapping-golden");
        // Differential base (16,8,4) -> (132,66,33), table 2 ({+9,+29,-9,-29}),
        // flip 0. Column 0 uses all four pixel indices:
        // (msb,lsb) 00 -> +9, 01 -> +29, 10 -> -9, 11 -> -29.
        Texel block[16];
        DecodeEtc1Block(kEtc1BlockB, block);
        CHECK(TexelIs(block[0 * 4 + 0], 141, 75, 42, 255));  // a: +9
        CHECK(TexelIs(block[1 * 4 + 0], 161, 95, 62, 255));  // b: +29
        CHECK(TexelIs(block[2 * 4 + 0], 123, 57, 24, 255));  // c: -9
        CHECK(TexelIs(block[3 * 4 + 0], 103, 37, 4, 255));   // d: -29
        CHECK(TexelIs(block[0 * 4 + 3], 141, 75, 42, 255));  // other columns: +9
    }
    {
        begin("etc1-flip-splits-rows-and-clamps");
        // Individual, flip 1: subblock 1 = rows 0-1 (base 255 + 29, clamped),
        // subblock 2 = rows 2-3 (base 0 + 42).
        Texel block[16];
        DecodeEtc1Block(kEtc1BlockC, block);
        CHECK(TexelIs(block[0 * 4 + 0], 255, 255, 255, 255));
        CHECK(TexelIs(block[1 * 4 + 3], 255, 255, 255, 255));
        CHECK(TexelIs(block[2 * 4 + 0], 42, 42, 42, 255));
        CHECK(TexelIs(block[3 * 4 + 3], 42, 42, 42, 255));
    }
    {
        begin("etc1-differential-block-golden");
        // base1 (20,10,5) -> (165,82,41), diffs (+3,-2,+1) -> base2 (23,8,6)
        // -> (189,66,49); table 0, all indices 00 (+2), flip 0.
        Texel block[16];
        DecodeEtc1Block(kEtc1BlockD, block);
        CHECK(TexelIs(block[0], 167, 84, 43, 255));        // (0,0) subblock 1
        CHECK(TexelIs(block[1 * 4 + 1], 167, 84, 43, 255));
        CHECK(TexelIs(block[0 * 4 + 2], 191, 68, 51, 255)); // (2,0) subblock 2
        CHECK(TexelIs(block[3 * 4 + 3], 191, 68, 51, 255));
    }
    {
        begin("etc1-image-decode-in-block-raster-order");
        // 8x4 image: block A at (0,0), block D at (1,0).
        std::vector<std::uint8_t> data(std::begin(kEtc1BlockA), std::end(kEtc1BlockA));
        data.insert(data.end(), std::begin(kEtc1BlockD), std::end(kEtc1BlockD));
        std::vector<Texel> out;
        CHECK(DecodeImage(Format::ETC1, Layout::Linear, data.data(), data.size(), 8, 4, out));
        CHECK_EQ(out.size(), 32u);
        CHECK(TexelIs(out[0], 138, 70, 36, 255));        // (0,0) from block A
        CHECK(TexelIs(out[3 * 8 + 3], 2, 2, 2, 255));    // (3,3) from block A
        CHECK(TexelIs(out[0 * 8 + 4], 167, 84, 43, 255)); // (4,0) from block D
        CHECK(TexelIs(out[3 * 8 + 7], 191, 68, 51, 255)); // (7,3) from block D
    }
}

} // namespace

int main()
{
    test_uncompressed_formats();
    test_morton_layout();
    test_etc1();
    return finish();
}
