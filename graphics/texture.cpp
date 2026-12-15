/*
 * PSDS graphics - PICA200 texture format decode implementation.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "texture.hpp"

namespace psds::texture
{

bool operator==(const Texel &a, const Texel &b)
{
    return a.r == b.r && a.g == b.g && a.b == b.b && a.a == b.a;
}

std::size_t TexelSize(Format format)
{
    switch (format)
    {
    case Format::RGBA8:
        return 4;
    case Format::RGB8:
        return 3;
    case Format::RGBA5551:
    case Format::RGB565:
    case Format::RGBA4:
    case Format::LA8:
    case Format::HILO8:
        return 2;
    case Format::L8:
    case Format::A8:
        return 1;
    case Format::ETC1:
        return 0; // block-based
    }
    return 0;
}

namespace
{
// 3-bit Morton interleave for texel coordinates inside an 8x8 tile:
// x bits land at even bit positions, y bits at odd positions.
std::uint32_t Morton8x8Offset(std::uint32_t lx, std::uint32_t ly)
{
    std::uint32_t offset = 0;
    for (int bit = 0; bit < 3; ++bit)
    {
        offset |= ((lx >> bit) & 1u) << (2 * bit);
        offset |= ((ly >> bit) & 1u) << (2 * bit + 1);
    }
    return offset;
}
} // namespace

std::size_t TexelOffset(Format format, Layout layout, std::uint32_t width, std::uint32_t height,
                        std::uint32_t x, std::uint32_t y)
{
    if (x >= width || y >= height)
        return static_cast<std::size_t>(-1);
    const std::size_t bpp = TexelSize(format);
    if (layout == Layout::Linear)
        return (static_cast<std::size_t>(y) * width + x) * bpp;
    // Morton8x8: 8x8-texel tiles laid out in row-major tile order.
    const std::uint32_t tiles_per_row = (width + 7u) / 8u;
    const std::uint32_t tile_x = x / 8u;
    const std::uint32_t tile_y = y / 8u;
    const std::uint32_t tile = tile_y * tiles_per_row + tile_x;
    const std::uint32_t texel = Morton8x8Offset(x % 8u, y % 8u);
    return (static_cast<std::size_t>(tile) * 64u + texel) * bpp;
}

Texel DecodeTexel(Format format, const std::uint8_t *data)
{
    // 5->8 and 6->8 expansion replicates the top bits into the gap
    // ((c<<3)|(c>>2), (c<<2)|(c>>4)), the classic fixed-function expansion
    // (also used for the 4->8 nibble case below).
    const auto expand5 = [](std::uint32_t c) { return static_cast<std::uint8_t>((c << 3) | (c >> 2)); };
    const auto expand6 = [](std::uint32_t c) { return static_cast<std::uint8_t>((c << 2) | (c >> 4)); };
    Texel t;
    switch (format)
    {
    case Format::RGBA8:
        t.r = data[0];
        t.g = data[1];
        t.b = data[2];
        t.a = data[3];
        return t;
    case Format::RGB8:
        t.r = data[0];
        t.g = data[1];
        t.b = data[2];
        t.a = 255;
        return t;
    case Format::RGBA5551: {
        const std::uint16_t v = static_cast<std::uint16_t>(data[0] | (data[1] << 8));
        t.r = expand5((v >> 11) & 0x1Fu);
        t.g = expand5((v >> 6) & 0x1Fu);
        t.b = expand5((v >> 1) & 0x1Fu);
        t.a = (v & 1u) ? 255u : 0u;
        return t;
    }
    case Format::RGB565: {
        const std::uint16_t v = static_cast<std::uint16_t>(data[0] | (data[1] << 8));
        t.r = expand5((v >> 11) & 0x1Fu);
        t.g = expand6((v >> 5) & 0x3Fu);
        t.b = expand5(v & 0x1Fu);
        t.a = 255;
        return t;
    }
    case Format::RGBA4: {
        const std::uint16_t v = static_cast<std::uint16_t>(data[0] | (data[1] << 8));
        const auto expand = [](std::uint8_t n) -> std::uint8_t
        { return static_cast<std::uint8_t>((n << 4) | n); };
        t.r = expand(static_cast<std::uint8_t>((v >> 12) & 0xFu));
        t.g = expand(static_cast<std::uint8_t>((v >> 8) & 0xFu));
        t.b = expand(static_cast<std::uint8_t>((v >> 4) & 0xFu));
        t.a = expand(static_cast<std::uint8_t>(v & 0xFu));
        return t;
    }
    case Format::LA8:
        t.r = t.g = t.b = data[0];
        t.a = data[1];
        return t;
    case Format::HILO8:
        t.r = data[0];
        t.g = data[1];
        t.b = 0;
        t.a = 255;
        return t;
    case Format::L8:
        t.r = t.g = t.b = data[0];
        t.a = 255;
        return t;
    case Format::A8:
        t.r = t.g = t.b = 0;
        t.a = data[0];
        return t;
    case Format::ETC1:
        break; // block-based, handled separately
    }
    return t;
}

namespace
{
// ETC1 intensity modifier sets (Khronos Data Format spec, table 3.17.2).
// Row order is {+a, +b, -a, -b} so the pixel index (msb << 1 | lsb) maps
// 00 -> +a, 01 -> +b, 10 -> -a, 11 -> -b per table 3.17.3.
constexpr int kModifierTable[8][4] = {
    {2, 8, -2, -8},        {5, 17, -5, -17},      {9, 29, -9, -29},     {13, 42, -13, -42},
    {18, 60, -18, -60},    {24, 80, -24, -80},    {33, 106, -33, -106}, {47, 183, -47, -183},
};

std::uint8_t Clamp255(int value)
{
    return static_cast<std::uint8_t>(value < 0 ? 0 : (value > 255 ? 255 : value));
}

std::uint8_t Expand5(std::uint32_t value)
{
    return static_cast<std::uint8_t>((value << 3) | (value >> 2));
}

std::uint8_t Expand4(std::uint32_t value)
{
    return static_cast<std::uint8_t>((value << 4) | value);
}
} // namespace

void DecodeEtc1Block(const std::uint8_t block[8], Texel out[16])
{
    // The 64-bit block is the big-endian integer of bytes q0..q7.
    const std::uint32_t high = (static_cast<std::uint32_t>(block[0]) << 24) |
                               (static_cast<std::uint32_t>(block[1]) << 16) |
                               (static_cast<std::uint32_t>(block[2]) << 8) | block[3];
    const std::uint32_t low = (static_cast<std::uint32_t>(block[4]) << 24) |
                              (static_cast<std::uint32_t>(block[5]) << 16) |
                              (static_cast<std::uint32_t>(block[6]) << 8) | block[7];

    const bool diff = ((high >> 1) & 1u) != 0;
    const bool flip = (high & 1u) != 0;

    int base1[3];
    int base2[3];
    if (diff)
    {
        // 3-bit signed differentials added to the 5-bit base of subblock 1.
        auto extend3 = [](std::uint32_t v)
        { return v >= 4u ? static_cast<int>(v) - 8 : static_cast<int>(v); };
        const int r1 = static_cast<int>((high >> 27) & 0x1Fu);
        const int g1 = static_cast<int>((high >> 19) & 0x1Fu);
        const int b1 = static_cast<int>((high >> 11) & 0x1Fu);
        base1[0] = Expand5(static_cast<std::uint32_t>(r1));
        base1[1] = Expand5(static_cast<std::uint32_t>(g1));
        base1[2] = Expand5(static_cast<std::uint32_t>(b1));
        base2[0] = Expand5(static_cast<std::uint32_t>(r1 + extend3((high >> 24) & 0x7u)));
        base2[1] = Expand5(static_cast<std::uint32_t>(g1 + extend3((high >> 16) & 0x7u)));
        base2[2] = Expand5(static_cast<std::uint32_t>(b1 + extend3((high >> 8) & 0x7u)));
    }
    else
    {
        base1[0] = Expand4((high >> 28) & 0xFu);
        base1[1] = Expand4((high >> 20) & 0xFu);
        base1[2] = Expand4((high >> 12) & 0xFu);
        base2[0] = Expand4((high >> 24) & 0xFu);
        base2[1] = Expand4((high >> 16) & 0xFu);
        base2[2] = Expand4((high >> 8) & 0xFu);
    }

    const int table1 = static_cast<int>((high >> 5) & 0x7u);
    const int table2 = static_cast<int>((high >> 2) & 0x7u);

    for (int y = 0; y < 4; ++y)
    {
        for (int x = 0; x < 4; ++x)
        {
            // Pixel letter index is column-major (a..p = x*4 + y).
            const int p = x * 4 + y;
            const int msb = static_cast<int>((low >> (16 + p)) & 1u);
            const int lsb = static_cast<int>((low >> p) & 1u);
            const int index = (msb << 1) | lsb;
            const bool second = flip ? (y >= 2) : (x >= 2);
            const int *table = kModifierTable[second ? table2 : table1];
            const int *base = second ? base2 : base1;
            const int modifier = table[index];
            Texel &t = out[y * 4 + x];
            t.r = Clamp255(base[0] + modifier);
            t.g = Clamp255(base[1] + modifier);
            t.b = Clamp255(base[2] + modifier);
            t.a = 255;
        }
    }
}

bool DecodeImage(Format format, Layout layout, const std::uint8_t *data, std::size_t size,
                 std::uint32_t width, std::uint32_t height, std::vector<Texel> &out)
{
    out.clear();
    if (data == nullptr || width == 0 || height == 0)
        return false;

    out.assign(static_cast<std::size_t>(width) * height, Texel{});

    if (format == Format::ETC1)
    {
        if (layout != Layout::Linear)
            return false; // ETC1 streams are block-raster; tiling is the caller's concern
        const std::uint32_t blocks_x = (width + 3u) / 4u;
        const std::uint32_t blocks_y = (height + 3u) / 4u;
        const std::size_t needed = static_cast<std::size_t>(blocks_x) * blocks_y * 8u;
        if (size < needed)
            return false;
        std::vector<Texel> block(16);
        for (std::uint32_t by = 0; by < blocks_y; ++by)
        {
            for (std::uint32_t bx = 0; bx < blocks_x; ++bx)
            {
                const std::uint8_t *src =
                    data + (static_cast<std::size_t>(by) * blocks_x + bx) * 8u;
                DecodeEtc1Block(src, block.data());
                for (std::uint32_t y = 0; y < 4 && by * 4u + y < height; ++y)
                {
                    for (std::uint32_t x = 0; x < 4 && bx * 4u + x < width; ++x)
                    {
                        out[(by * 4u + y) * width + (bx * 4u + x)] = block[y * 4 + x];
                    }
                }
            }
        }
        return true;
    }

    const std::size_t bpp = TexelSize(format);
    for (std::uint32_t y = 0; y < height; ++y)
    {
        for (std::uint32_t x = 0; x < width; ++x)
        {
            const std::size_t offset = TexelOffset(format, layout, width, height, x, y);
            if (offset + bpp > size)
                return false;
            out[static_cast<std::size_t>(y) * width + x] = DecodeTexel(format, data + offset);
        }
    }
    return true;
}

} // namespace psds::texture
