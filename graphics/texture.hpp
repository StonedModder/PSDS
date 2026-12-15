/*
 * PSDS graphics - PICA200 texture format decode.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Formats per GPUREG_TEXUNITi_TYPE (3dbrew "GPU/Internal_Registers"):
 * RGBA8, RGB8, RGBA5551, RGB565, RGBA4, LA8 (IA8), HILO8, L8 (I8), A8 and
 * ETC1 (4x4 block compression, Khronos ETC1 modifier tables and pixel-index
 * mapping). Decodes to row-major RGBA8 texels a rasteriser can sample.
 *
 * Layouts: Linear (texels in row-major order) and Morton8x8 (PICA texture
 * tiling: 8x8-texel tiles in row-major tile order, texels within a tile in
 * Z-order). ETC1 is decoded in block-raster order (tiles of 4x4 blocks in
 * row-major block order); Morton applies to the uncompressed formats.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace psds::texture
{

enum class Format : std::uint8_t
{
    RGBA8 = 0x0,
    RGB8 = 0x1,
    RGBA5551 = 0x2,
    RGB565 = 0x3,
    RGBA4 = 0x4,
    LA8 = 0x5,
    HILO8 = 0x6,
    L8 = 0x7,
    A8 = 0x8,
    ETC1 = 0xC,
};

enum class Layout : std::uint8_t
{
    Linear,
    Morton8x8,
};

struct Texel
{
    std::uint8_t r = 0;
    std::uint8_t g = 0;
    std::uint8_t b = 0;
    std::uint8_t a = 255;
};

bool operator==(const Texel &a, const Texel &b);

// Bytes per texel for the uncompressed formats (0 for ETC1).
std::size_t TexelSize(Format format);

// Byte offset of texel (x, y) in the source image for the given layout.
// Returns (size_t)-1 for positions outside the image.
std::size_t TexelOffset(Format format, Layout layout, std::uint32_t width, std::uint32_t height,
                        std::uint32_t x, std::uint32_t y);

// Decode a single uncompressed texel from `data` (already positioned at the
// texel's first byte). Formats below return:
//   RGBA8/RGB8: direct bytes (RGB8 gets a = 255)
//   RGBA5551:   u16 LE, bits 15-11 R, 10-6 G, 5-1 B, 0 A
//   RGB565:     u16 LE, bits 15-11 R, 10-5 G, 4-0 B
//   RGBA4:      u16 LE, bits 15-12 R, 11-8 G, 7-4 B, 3-0 A
//   LA8:        byte 0 luminance -> r=g=b, byte 1 alpha
//   HILO8:      byte 0 -> r, byte 1 -> g, b = 0, a = 255
//   L8:         luminance -> r=g=b, a = 255
//   A8:         alpha only, r = g = b = 0
Texel DecodeTexel(Format format, const std::uint8_t *data);

// Decode one ETC1 4x4 block (8 bytes) into 16 row-major texels.
void DecodeEtc1Block(const std::uint8_t block[8], Texel out[16]);

// Decode a whole image into row-major RGBA8 texels.
// Returns false (and leaves `out` empty) on invalid arguments.
bool DecodeImage(Format format, Layout layout, const std::uint8_t *data, std::size_t size,
                 std::uint32_t width, std::uint32_t height, std::vector<Texel> &out);

} // namespace psds::texture
