/*
 * PSDS graphics - PICA200 24-bit float ("float1.7.16") values and the
 * three-word vector packing used by the float-uniform and fixed-attribute
 * transfer registers.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Sources: 3dbrew "GPU/Internal_Registers" (GPUREG_SH_FLOATUNIFORM_DATAi,
 * GPUREG_FIXEDATTRIB_DATAi) and "GPU/Shader Instruction Set" (internal
 * floating point format: 1 sign bit, 7 exponent bits, 16 mantissa bits,
 * no subnormals, no negative zero).
 *
 * A 4-component vector of 24-bit values X,Y,Z,W is transferred as three
 * 32-bit words; the words are the big-endian concatenation
 * W[23:0] Z[23:0] Y[23:0] X[23:0] split into three 32-bit slices, sent
 * most-significant slice first:
 *
 *   word0 = (W << 8) | (Z >> 16)                 // Z[23:16] | W[23:0]
 *   word1 = ((Z & 0xFFFF) << 16) | (Y >> 8)      // Y[23:8] | Z[15:0]
 *   word2 = ((Y & 0xFF) << 24) | X               // X[23:0] | Y[7:0]
 *
 * (3dbrew renders the same layout as the letter strings ZZWWWWWW /
 * YYYYZZZZZ / XXXXXXYY read least-significant nibble first; the
 * GPUREG_FIXEDATTRIB_DATAi bit tables are unambiguous and are what this
 * packing follows.)
 */
#pragma once

#include <cstdint>

namespace psds::pica
{

// float1.7.16: bit 23 sign, bits 22-16 exponent (bias 63), bits 15-0 mantissa.
// Exponent field 0 is zero; subnormal results are flushed to zero.

constexpr std::uint32_t PackFloat24(float value)
{
    // Sufficient for the values the tests and hosts use (finite, exactly
    // representable); callers round-tripping arbitrary floats accept the
    // 16-bit mantissa truncation the hardware performs.
    std::uint32_t bits;
    __builtin_memcpy(&bits, &value, sizeof bits);
    const std::uint32_t sign = (bits >> 31) & 1u;
    const std::int32_t exp = static_cast<std::int32_t>((bits >> 23) & 0xFFu) - 127;
    const std::uint32_t mant = bits & 0x7FFFFFu;
    if (((bits >> 23) & 0xFFu) == 0xFFu || exp > 63)
        return (sign << 23) | (0x7Fu << 16) | 0xFFFFu; // overflow to "max", saturate-style
    if (exp < -63)
        return sign << 23; // flushed to (negative) zero
    const std::uint32_t mant16 = mant >> 7; // 23 -> 16 mantissa bits (truncate like hardware)
    return (sign << 23) | (static_cast<std::uint32_t>(exp + 63) << 16) | mant16;
}

constexpr float UnpackFloat24(std::uint32_t packed)
{
    const std::uint32_t sign = (packed >> 23) & 1u;
    const std::uint32_t exp_field = (packed >> 16) & 0x7Fu;
    const std::uint32_t mant16 = packed & 0xFFFFu;
    std::uint32_t bits;
    if (exp_field == 0)
    {
        bits = sign << 31; // +/- zero (the hardware has no -0, but keep the sign bit here)
    }
    else
    {
        const std::int32_t exp = static_cast<std::int32_t>(exp_field) - 63;
        bits = (sign << 31) | (static_cast<std::uint32_t>(exp + 127) << 23) | (mant16 << 7);
    }
    float out;
    __builtin_memcpy(&out, &bits, sizeof out);
    return out;
}

struct PackedVec24
{
    std::uint32_t words[3];
};

// Pack four float24 values (x,y,z,w) into the three transfer words.
constexpr PackedVec24 PackVec24(float x, float y, float z, float w)
{
    const std::uint32_t X = PackFloat24(x) & 0xFFFFFFu;
    const std::uint32_t Y = PackFloat24(y) & 0xFFFFFFu;
    const std::uint32_t Z = PackFloat24(z) & 0xFFFFFFu;
    const std::uint32_t W = PackFloat24(w) & 0xFFFFFFu;
    return PackedVec24{{(W << 8) | (Z >> 16), ((Z & 0xFFFFu) << 16) | (Y >> 8),
                        ((Y & 0xFFu) << 24) | X}};
}

constexpr void UnpackVec24(const PackedVec24 &packed, float out[4])
{
    const std::uint32_t w0 = packed.words[0];
    const std::uint32_t w1 = packed.words[1];
    const std::uint32_t w2 = packed.words[2];
    const std::uint32_t X = w2 & 0xFFFFFFu;
    const std::uint32_t Y = ((w2 >> 24) & 0xFFu) | ((w1 & 0xFFFFu) << 8);
    const std::uint32_t Z = ((w1 >> 16) & 0xFFFFu) | ((w0 & 0xFFu) << 16);
    const std::uint32_t W = (w0 >> 8) & 0xFFFFFFu;
    out[0] = UnpackFloat24(X);
    out[1] = UnpackFloat24(Y);
    out[2] = UnpackFloat24(Z);
    out[3] = UnpackFloat24(W);
}

} // namespace psds::pica
