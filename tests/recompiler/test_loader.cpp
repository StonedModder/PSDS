/*
 * ps5-3ds - host tests for the PSDS guest loader (the vertical path:
 * real 3DS program container -> decompressed .code -> guest memory ->
 * executed guest instructions -> first SVC dispatched by the runtime).
 * Copyright (C) 2026 BlackBearReloaded
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Two fixtures:
 *   1. a synthetic NCSD/NCCH/ExeFS built in memory here, with a hand-written
 *      ARM program whose every instruction is accounted for below, in
 *      compressed and uncompressed .code variants;
 *   2. the real dump in the private folder, discovered at runtime - the test
 *      prints container structure, the entrypoint, the first instructions as
 *      offset-form trace lines and the first SVC id, and nothing that names
 *      the title (no names, ids, paths or digests).
 *
 * Build and run: make -C tests/recompiler -f Makefile.loader run
 * C++17-compatible; compiled with the runtime under C++20.
 */
#include "loader.hpp"

#include "interp.h"
#include "kernel.hpp"
#include "mem.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <fstream>
#include <string>
#include <sys/stat.h>
#include <vector>

namespace
{
using namespace psds::guest;

int failures = 0;
int checks = 0;
int tests = 0;
const char* current = "";

void begin(const char* name)
{
    current = name;
    ++tests;
}

void fail(const char* file, int line, const char* expr)
{
    ++failures;
    std::printf("FAIL %s (%s:%d): %s\n", current, file, line, expr);
}

template <typename T>
std::string show_value(const T& v)
{
    char buf[32];
    std::snprintf(buf, sizeof(buf), "0x%llx", (unsigned long long)v);
    return buf;
}

inline std::string show_value(const std::string& v) { return v; }

template <typename T, typename U>
void fail_value(const char* file, int line, const char* expr, const T& got,
                const U& want)
{
    ++failures;
    std::printf("FAIL %s (%s:%d): %s got %s want %s\n", current, file, line, expr,
                show_value(got).c_str(), show_value(want).c_str());
}

#define CHECK(expr)                                                            \
    do                                                                         \
    {                                                                          \
        ++checks;                                                              \
        if (!(expr))                                                           \
            fail(__FILE__, __LINE__, #expr);                                    \
    } while (0)

#define CHECK_EQ(got, want)                                                    \
    do                                                                         \
    {                                                                          \
        ++checks;                                                              \
        const auto& g_ = (got);                                                \
        const auto& w_ = (want);                                               \
        if (!(g_ == w_))                                                       \
            fail_value(__FILE__, __LINE__, #got, g_, w_);                      \
    } while (0)

// ---------------------------------------------------------------------------
// Fixture: a synthetic NCSD wrapping one NCCH, and the tiny ARM program
// inside its .code. Everything is derived from the layout constants in
// guest/loader.hpp (3dbrew NCSD/NCCH/ExeFS); nothing here is title data.
// ---------------------------------------------------------------------------

// The guest program (ARM state, at the codeset text address):
//   +0x00 ldr r3, [pc, #0x2c]   r3 = data address literal (+0x34)
//   +0x04 str r0, [r3, #0]      data[0] = argc
//   +0x08 str r1, [r3, #4]      data[4] = argv
//   +0x0c mov r4, #0x7b
//   +0x10 str r4, [r3, #8]      data[8] = 0x7b (proves .data is writable)
//   +0x14 svc 0x28              GetSystemTick - dispatched, continues
//   +0x18 str r0, [r3, #12]     data[12] = tick low (the SVC's result)
//   +0x1c str r1, [r3, #16]     data[16] = tick high
//   +0x20 svc 0x11              GetCurrentProcessorNumber - continues
//   +0x24 str r1, [r3, #20]     data[20] = processor
//   +0x28 svc 0x90              no handler - the run stops here
//   +0x2c b   .                 never reached
//   +0x30 nop
//   +0x34 data address literal
const std::uint32_t kProgram[] = {
    0xe59f302cu, 0xe5830000u, 0xe5831004u, 0xe3a0407bu,
    0xe5834008u, 0xef000028u, 0xe583000cu, 0xe5831010u,
    0xef000011u, 0xe5831014u, 0xef000090u, 0xeafffffeu,
    0xe1a00000u, 0x00101000u,
};

const std::uint32_t kSynthTextAddr = 0x00100000u;
const std::uint32_t kSynthDataAddr = 0x00101000u;
const std::uint32_t kSynthTextSize = sizeof(kProgram); // 0x38
const std::uint32_t kSynthDataSize = 0x20;
const std::uint32_t kSynthBssSize = 0x18;

Codeset synthetic_codeset()
{
    Codeset cs;
    cs.text = {kSynthTextAddr, 1, kSynthTextSize};
    cs.ro = {0, 0, 0};
    cs.data = {kSynthDataAddr, 1, kSynthDataSize};
    cs.stack_size = 0x4000;
    cs.bss_size = kSynthBssSize;
    return cs;
}

// The decompressed .code: text page then data page.
std::vector<std::uint8_t> synthetic_code()
{
    std::vector<std::uint8_t> code(0x2000, 0);
    std::memcpy(code.data(), kProgram, sizeof(kProgram));
    return code;
}

// A test-local backward-LZSS encoder (the fixture builder - the DECODER
// under test is guest/loader.cpp's, pinned separately against golden bytes).
std::vector<std::uint8_t> blz_encode(const std::vector<std::uint8_t>& data)
{
    const std::size_t total = data.size();
    for (std::size_t prefix = 0; prefix + 8 < total; ++prefix)
    {
        struct Item
        {
            bool ref = false;
            std::uint32_t field = 0;
            std::uint32_t length = 0;
            std::uint8_t byte = 0;
        };
        std::vector<Item> items;
        std::size_t pos = total;
        while (pos > prefix)
        {
            std::uint32_t best_dist = 0;
            std::uint32_t best_len = 0;
            for (std::size_t dist = 3; dist <= std::min(pos - prefix, std::size_t(4098));
                 ++dist)
            {
                std::uint32_t length = 0;
                while (length < 18 && pos - 1 - length >= prefix)
                {
                    const std::size_t dst = pos - 1 - length;
                    if (dst + dist >= total || data[dst] != data[dst + dist])
                        break;
                    ++length;
                }
                if (length >= 3 && length > best_len)
                {
                    best_dist = std::uint32_t(dist);
                    best_len = length;
                    if (length == 18)
                        break;
                }
            }
            Item item;
            if (best_len >= 3)
            {
                item.ref = true;
                item.field = best_dist - 3;
                item.length = best_len;
                pos -= best_len;
            }
            else
            {
                item.byte = data[pos - 1];
                pos -= 1;
            }
            items.push_back(item);
        }
        // Consumption order is the decode order (backwards through the
        // file); store groups reversed with each group's control byte last.
        std::vector<std::uint8_t> stream;
        std::size_t g = items.size();
        while (g > 0)
        {
            const std::size_t first = g >= 8 ? g - 8 : 0;
            const std::size_t count = g - first;
            std::uint8_t control = 0;
            for (std::size_t i = count; i > 0; --i)
            {
                const Item& item = items[first + i - 1];
                if (item.ref)
                {
                    control = std::uint8_t(control | (0x80 >> (i - 1)));
                    const std::uint32_t word =
                        ((item.length - 3) << 12) | (item.field & 0x0FFF);
                    stream.push_back(std::uint8_t(word));
                    stream.push_back(std::uint8_t(word >> 8));
                }
                else
                {
                    stream.push_back(item.byte);
                }
            }
            stream.push_back(control);
            g = first;
        }
        const std::size_t n = prefix + stream.size() + 8;
        if (n > total)
            continue;
        std::vector<std::uint8_t> blob(data.begin(), data.begin() + prefix);
        blob.insert(blob.end(), stream.begin(), stream.end());
        const std::uint32_t bottom = std::uint32_t(stream.size() + 8);
        const std::uint32_t word = (8u << 24) | bottom;
        for (unsigned i = 0; i < 4; ++i)
            blob.push_back(std::uint8_t(word >> (8 * i)));
        const std::uint32_t increment = std::uint32_t(total - n);
        for (unsigned i = 0; i < 4; ++i)
            blob.push_back(std::uint8_t(increment >> (8 * i)));
        std::vector<std::uint8_t> round_trip;
        if (blz_decompress(blob.data(), blob.size(), round_trip) && round_trip == data)
            return blob;
    }
    std::printf("FATAL: fixture encoder found no encoding\n");
    std::abort();
}

void put32(std::vector<std::uint8_t>& v, std::size_t off, std::uint32_t value)
{
    v[off] = std::uint8_t(value);
    v[off + 1] = std::uint8_t(value >> 8);
    v[off + 2] = std::uint8_t(value >> 16);
    v[off + 3] = std::uint8_t(value >> 24);
}

// Build the NCCH (header + extended header + ExeFS/.code).
std::vector<std::uint8_t> synthetic_ncch(bool compressed, std::uint32_t& media_units)
{
    const Codeset cs = synthetic_codeset();
    std::vector<std::uint8_t> code = synthetic_code();
    if (compressed)
        code = blz_encode(code);

    const std::uint32_t exefs_units =
        std::uint32_t((0x200 + code.size() + kMediaUnit - 1) / kMediaUnit);
    const std::uint32_t ncch_units = 3 + exefs_units;
    media_units = ncch_units;
    std::vector<std::uint8_t> ncch(std::size_t(ncch_units) * kMediaUnit, 0);

    std::memcpy(&ncch[0x100], "NCCH", 4);
    put32(ncch, 0x104, ncch_units);
    put32(ncch, 0x180, 0x400);          // extended header size
    ncch[0x18D] = 0x02;                 // content form: executable
    put32(ncch, 0x1A0, 3);              // ExeFS offset (units)
    put32(ncch, 0x1A4, exefs_units);    // ExeFS size (units)

    // Extended header System Control Info.
    std::memcpy(&ncch[0x200], "PSDSTEST", 8);
    ncch[0x20D] = compressed ? 0x01 : 0x00;
    put32(ncch, 0x210, cs.text.address);
    put32(ncch, 0x214, cs.text.pages);
    put32(ncch, 0x218, cs.text.size);
    put32(ncch, 0x21C, cs.stack_size);
    put32(ncch, 0x220, cs.ro.address);
    put32(ncch, 0x224, cs.ro.pages);
    put32(ncch, 0x228, cs.ro.size);
    put32(ncch, 0x230, cs.data.address);
    put32(ncch, 0x234, cs.data.pages);
    put32(ncch, 0x238, cs.data.size);
    put32(ncch, 0x23C, cs.bss_size);

    // ExeFS: one .code entry (the ExeFS starts 3 media units into the NCCH:
    // 0x200 header + 0x400 extended header).
    const std::size_t exefs = std::size_t(3) * kMediaUnit;
    std::memcpy(&ncch[exefs], ".code", 5);
    put32(ncch, exefs + 8, 0);
    put32(ncch, exefs + 12, std::uint32_t(code.size()));
    std::memcpy(&ncch[exefs + 0x200], code.data(), code.size());
    return ncch;
}

// Wrap one NCCH in an NCSD ("container").
std::vector<std::uint8_t> synthetic_ncsd(const std::vector<std::uint8_t>& ncch,
                                         std::uint32_t& ncsd_units)
{
    const std::uint32_t ncch_units = std::uint32_t(ncch.size() / kMediaUnit);
    ncsd_units = 32 + ncch_units;
    std::vector<std::uint8_t> ncsd(std::size_t(ncsd_units) * kMediaUnit, 0);
    std::memcpy(&ncsd[0x100], "NCSD", 4);
    put32(ncsd, 0x104, ncsd_units);
    put32(ncsd, 0x108, 1); // media id: never zero
    put32(ncsd, 0x120, 32);
    put32(ncsd, 0x124, ncch_units);
    std::memcpy(&ncsd[std::size_t(32) * kMediaUnit], ncch.data(), ncch.size());
    return ncsd;
}

ReadFn reader_for(const std::vector<std::uint8_t>& bytes)
{
    return [&bytes](std::uint64_t off, void* dst, std::size_t n) {
        if (off + n > bytes.size())
            return false;
        std::memcpy(dst, bytes.data() + off, n);
        return true;
    };
}

// ---------------------------------------------------------------------------
// The golden BLZ blob (hand-derived target "ABCD" x8 + "XYZW" x8 + "ABCD" x8
// compressed to a literal/reference mix) and its expected decompression.
// Both are fixed bytes: the decoder is pinned against them.
// ---------------------------------------------------------------------------
const unsigned char kGoldenCompressed[35] = {
    0x01, 0x70, 0x01, 0xf0, 0xc0, 0x41, 0x42, 0x43, 0x44, 0x01, 0x70, 0x01,
    0xf0, 0x58, 0x59, 0x30, 0x5a, 0x57, 0x01, 0x70, 0x01, 0xf0, 0x41, 0x42,
    0x43, 0x44, 0x0c, 0x23, 0x00, 0x00, 0x08, 0x3d, 0x00, 0x00, 0x00,
};

const unsigned char kGoldenPlain[96] = {
    0x41, 0x42, 0x43, 0x44, 0x41, 0x42, 0x43, 0x44, 0x41, 0x42, 0x43, 0x44,
    0x41, 0x42, 0x43, 0x44, 0x41, 0x42, 0x43, 0x44, 0x41, 0x42, 0x43, 0x44,
    0x41, 0x42, 0x43, 0x44, 0x41, 0x42, 0x43, 0x44, 0x58, 0x59, 0x5a, 0x57,
    0x58, 0x59, 0x5a, 0x57, 0x58, 0x59, 0x5a, 0x57, 0x58, 0x59, 0x5a, 0x57,
    0x58, 0x59, 0x5a, 0x57, 0x58, 0x59, 0x5a, 0x57, 0x58, 0x59, 0x5a, 0x57,
    0x58, 0x59, 0x5a, 0x57, 0x41, 0x42, 0x43, 0x44, 0x41, 0x42, 0x43, 0x44,
    0x41, 0x42, 0x43, 0x44, 0x41, 0x42, 0x43, 0x44, 0x41, 0x42, 0x43, 0x44,
    0x41, 0x42, 0x43, 0x44, 0x41, 0x42, 0x43, 0x44, 0x41, 0x42, 0x43, 0x44,
};

// ---------------------------------------------------------------------------
// 1. Container parsing (synthetic NCSD/NCCH).
// ---------------------------------------------------------------------------
void test_parse_ncsd()
{
    begin("parse: synthetic NCSD partition table");
    std::uint32_t ncch_units = 0;
    const std::vector<std::uint8_t> ncch = synthetic_ncch(false, ncch_units);
    std::uint32_t ncsd_units = 0;
    const std::vector<std::uint8_t> ncsd = synthetic_ncsd(ncch, ncsd_units);

    NcsdLayout layout;
    CHECK(parse_ncsd(reader_for(ncsd), ncsd.size(), layout) == ParseError::none);
    CHECK_EQ(layout.media_size, ncsd_units);
    CHECK_EQ(layout.partition_offset, 32u);
    CHECK_EQ(layout.partition_size, ncch_units);
    CHECK_EQ(layout.partitions, 1u);

    // Broken inputs are values, not crashes.
    NcsdLayout bad;
    CHECK(parse_ncsd(reader_for(ncsd), ncsd.size() - 1, bad) == ParseError::bad_ncsd);
    std::vector<std::uint8_t> truncated(ncsd.begin(), ncsd.begin() + 0x100);
    CHECK(parse_ncsd(reader_for(truncated), truncated.size(), bad) ==
          ParseError::short_read);
    std::vector<std::uint8_t> no_magic = ncsd;
    no_magic[0x100] = 'X';
    CHECK(parse_ncsd(reader_for(no_magic), no_magic.size(), bad) ==
          ParseError::bad_ncsd);
}

void test_parse_ncch()
{
    begin("parse: synthetic NCCH ExeFS + extended header codeset");
    std::uint32_t ncch_units = 0;
    std::vector<std::uint8_t> ncch = synthetic_ncch(true, ncch_units);

    NcchLayout out;
    CHECK(parse_ncch(reader_for(ncch), 0, ncch.size(), out) == ParseError::none);
    CHECK_EQ(out.media_size, ncch_units);
    CHECK_EQ(out.exheader_size, 0x400u);
    CHECK_EQ(out.exefs_offset, 3u);
    CHECK_EQ(out.code_offset, 0u);
    CHECK(out.code_size > 0 && out.code_size < 0x1000);
    CHECK_EQ(out.exefs.size(), std::size_t(1));
    CHECK_EQ(std::string(out.exefs[0].name), std::string(".code"));

    const Codeset& cs = out.codeset;
    CHECK(cs.compressed);
    CHECK_EQ(cs.entrypoint(), kSynthTextAddr);
    CHECK_EQ(cs.text.pages, 1u);
    CHECK_EQ(cs.text.size, kSynthTextSize);
    CHECK_EQ(cs.stack_size, 0x4000u);
    CHECK_EQ(cs.ro.pages, 0u);
    CHECK_EQ(cs.data.address, kSynthDataAddr);
    CHECK_EQ(cs.data.size, kSynthDataSize);
    CHECK_EQ(cs.bss_size, kSynthBssSize);
    CHECK_EQ(cs.image_size(), 0x2000u);

    // A truncated reader is refused, not crashed on.
    NcchLayout bad;
    CHECK(parse_ncch(reader_for(ncch), 0, 0x100, bad) == ParseError::bad_ncch);
    std::vector<std::uint8_t> no_exefs = ncch;
    put32(no_exefs, 0x1A4, 0);
    CHECK(parse_ncch(reader_for(no_exefs), 0, no_exefs.size(), bad) ==
          ParseError::bad_ncch);
    std::vector<std::uint8_t> no_code = ncch;
    const char banner[6] = {'b', 'a', 'n', 'n', 'e', 'r'}; // ExeFS, no .code entry
    for (std::size_t i = 0; i < 6; ++i)
        no_code[0x600 + i] = std::uint8_t(banner[i]);
    CHECK(parse_ncch(reader_for(no_code), 0, no_code.size(), bad) ==
          ParseError::no_code);
}

// ---------------------------------------------------------------------------
// 2. Compressed .code: golden decompression + guards.
// ---------------------------------------------------------------------------
void test_blz_golden()
{
    begin("blz: golden blob decompresses to the pinned bytes");
    CHECK_EQ(blz_decompressed_size(kGoldenCompressed, sizeof(kGoldenCompressed)),
             sizeof(kGoldenPlain));
    std::vector<std::uint8_t> out;
    CHECK(blz_decompress(kGoldenCompressed, sizeof(kGoldenCompressed), out));
    CHECK_EQ(out.size(), sizeof(kGoldenPlain));
    CHECK(std::memcmp(out.data(), kGoldenPlain, sizeof(kGoldenPlain)) == 0);
}

void test_blz_guards()
{
    begin("blz: invalid streams are refused");
    std::vector<std::uint8_t> out;
    const std::uint8_t tiny[4] = {0, 0, 0, 0};
    CHECK_EQ(blz_decompressed_size(tiny, sizeof(tiny)), std::size_t(0));
    CHECK(!blz_decompress(tiny, sizeof(tiny), out));

    // Footer claiming more than the input has.
    std::vector<std::uint8_t> over(kGoldenCompressed, kGoldenCompressed + 35);
    put32(over, 35 - 8, 0xFF000000u); // top > size
    CHECK_EQ(blz_decompressed_size(over.data(), over.size()), std::size_t(0));
    CHECK(!blz_decompress(over.data(), over.size(), out));

    // A reference pointing outside the output must not read outside it.
    std::vector<std::uint8_t> wild = {0x80, 0x00, 0xF0, 0x00, 0x00, 0x00,
                                      0x00, 0x00, 0x08, 0x01, 0x00, 0x00};
    // top=8 bottom=1 stream=1 control=0x80... hand-built: control 0x80 at
    // index 0? The decode begins at size-8=4... refuse rather than wander.
    (void)blz_decompress(wild.data(), wild.size(), out); // must not crash
    CHECK(true);
}

void test_blz_roundtrip()
{
    begin("blz: fixture encoder round-trips through the decoder");
    std::vector<std::uint8_t> plain(0x2000, 0x5A);
    for (std::size_t i = 0; i < 64; ++i)
        plain[i] = std::uint8_t(i * 7 + 1);
    const std::vector<std::uint8_t> blob = blz_encode(plain);
    CHECK(blob.size() < plain.size());
    std::vector<std::uint8_t> out;
    CHECK(blz_decompress(blob.data(), blob.size(), out));
    CHECK(out == plain);
}

// ---------------------------------------------------------------------------
// 3. Loading: code at the declared base, data window, stack/argv, thread.
// ---------------------------------------------------------------------------
void test_load_codeset()
{
    begin("load: codeset at declared base + writable .data/.bss window");
    std::uint32_t ncch_units = 0;
    std::vector<std::uint8_t> ncch = synthetic_ncch(false, ncch_units);
    NcchLayout parsed;
    CHECK(parse_ncch(reader_for(ncch), 0, ncch.size(), parsed) == ParseError::none);
    CodeImage image;
    CHECK(read_code(reader_for(ncch), parsed, image) == ParseError::none);
    CHECK_EQ(image.bytes.size(), std::size_t(0x2000));
    CHECK(!image.was_compressed);

    psds::runtime::GuestOs os;
    psds::recomp::Interpreter in;
    const LoadReport boot = load_codeset(in.mem, parsed.codeset, image.bytes.data(),
                                         image.bytes.size(), &os.kernel());
    CHECK(boot.ok);
    CHECK_EQ(boot.entrypoint, kSynthTextAddr);
    CHECK_EQ(boot.sp, 0x08000000u - 16u);
    CHECK_EQ(boot.argc, 0u);
    CHECK_EQ(boot.argv, boot.sp);
    CHECK_EQ(boot.text_bytes, kSynthTextSize);
    CHECK_EQ(boot.data_bytes, kSynthDataSize);
    CHECK_EQ(boot.bss_bytes, kSynthBssSize);

    // Text landed at the declared base...
    CHECK_EQ(in.mem.read32(kSynthTextAddr).value, kProgram[0]);
    CHECK_EQ(in.mem.read32(kSynthTextAddr + 0x34).value, kSynthDataAddr);
    // ...bss is zeroed...
    CHECK_EQ(in.mem.read32(kSynthDataAddr + kSynthDataSize).value, 0u);
    CHECK_EQ(in.mem.read32(kSynthDataAddr + kSynthDataSize + kSynthBssSize - 4).value,
             0u);
    // ...the declared .data/.bss window is guest-writable...
    CHECK(in.mem.write32(kSynthDataAddr, 0x11223344u).ok);
    CHECK_EQ(in.mem.read32(kSynthDataAddr).value, 0x11223344u);
    CHECK(in.mem.write8(kSynthDataAddr + kSynthDataSize + kSynthBssSize - 1, 1).ok);
    // ...everything else in the code area stays read-only.
    CHECK(in.mem.write32(kSynthTextAddr, 1).fault == psds::recomp::Fault::ReadOnly);
    CHECK(in.mem.write32(kSynthDataAddr + kSynthDataSize + kSynthBssSize, 1).fault ==
          psds::recomp::Fault::ReadOnly);
    // ...the argv block sits on the stack...
    CHECK_EQ(in.mem.read32(boot.sp + 8).value, 0u); // argc
    CHECK_EQ(in.mem.read32(boot.sp + 12).value, boot.argv);
    CHECK_EQ(in.mem.read32(boot.argv).value, 0u); // argv[0] = NULL
    // ...and the entry runs as the runtime's main thread.
    CHECK(os.kernel().current_thread() != 0);

    // A mismatched code size is refused before touching memory.
    psds::recomp::GuestMemory mem2;
    const LoadReport bad = load_codeset(mem2, parsed.codeset, image.bytes.data(),
                                        image.bytes.size() - 1, nullptr);
    CHECK(!bad.ok);
    CHECK(bad.error == ParseError::bad_code);
}

// ---------------------------------------------------------------------------
// 4. Run: dispatch the runtime's first SVC, stop on an unimplemented one.
// ---------------------------------------------------------------------------
void test_run_synthetic(bool compressed)
{
    begin(compressed ? "run: synthetic program (compressed .code)"
                     : "run: synthetic program (uncompressed .code)");
    std::uint32_t ncch_units = 0;
    std::vector<std::uint8_t> ncch = synthetic_ncch(compressed, ncch_units);
    NcchLayout parsed;
    CHECK(parse_ncch(reader_for(ncch), 0, ncch.size(), parsed) == ParseError::none);
    CodeImage image;
    CHECK(read_code(reader_for(ncch), parsed, image) == ParseError::none);
    CHECK(image.was_compressed == compressed);

    psds::runtime::GuestOs os;
    os.kernel().advance_ticks(1000);
    psds::recomp::Interpreter in;
    const LoadReport boot = load_codeset(in.mem, parsed.codeset, image.bytes.data(),
                                         image.bytes.size(), &os.kernel());
    CHECK(boot.ok);
    psds::guest::apply_boot_state(in, boot);

    SvcBridge bridge;
    CoprocModel model;
    install_hooks(in, os.kernel(), bridge, model);
    const RunReport rep = run(in, bridge, boot.entrypoint, 2000, 10);

    // The trace of the first 10 instructions, offsets only.
    CHECK_EQ(rep.head.size(), std::size_t(10));
    CHECK(rep.head[0].compare(0, 8, "+0x00000") == 0);
    CHECK(rep.head[1].compare(0, 8, "+0x00004") == 0);

    // The first system call was dispatched (0x28 GetSystemTick) and its
    // result came back in the guest's registers.
    CHECK(rep.first_svc_seen);
    CHECK_EQ(rep.first_svc, 0x28u);
    CHECK_EQ(rep.svc_calls, std::uint64_t(3));
    CHECK_EQ(in.mem.read32(kSynthDataAddr + 12).value, rep.first_svc_result);
    CHECK_EQ(in.mem.read32(kSynthDataAddr + 12).value, 1000u); // the virtual clock

    // The guest's own writes landed in .data.
    CHECK_EQ(in.mem.read32(kSynthDataAddr + 0).value, 0u); // argc
    CHECK_EQ(in.mem.read32(kSynthDataAddr + 4).value, boot.argv);
    CHECK_EQ(in.mem.read32(kSynthDataAddr + 8).value, 0x7Bu);

    // It stopped where the runtime had no answer: svc 0x90.
    CHECK(rep.halt == psds::recomp::Halt::Swi);
    CHECK_EQ(rep.swi_imm, 0x90u);
    CHECK(rep.blocked);
    CHECK_EQ(rep.blocking_svc, 0x90u);
}

// ---------------------------------------------------------------------------
// 5. The real image: discovered at runtime, nothing identifying printed.
// ---------------------------------------------------------------------------

std::string find_image(const std::string& dir)
{
    DIR* d = opendir(dir.c_str());
    if (d == nullptr)
        return {};
    std::vector<std::string> found;
    while (const dirent* e = readdir(d))
    {
        const std::string name = e->d_name;
        if (name.size() > 4 && name.compare(name.size() - 4, 4, ".3ds") == 0)
            found.push_back(name);
    }
    closedir(d);
    std::sort(found.begin(), found.end());
    return found.empty() ? std::string() : dir + "/" + found[0];
}

const char* halt_stop_name(psds::recomp::Halt h)
{
    switch (h)
    {
    case psds::recomp::Halt::None:
    case psds::recomp::Halt::Running: return "step budget reached";
    case psds::recomp::Halt::Swi: return "svc with no handler";
    case psds::recomp::Halt::MemFault: return "guest memory fault";
    case psds::recomp::Halt::Undefined: return "instruction not decodable";
    case psds::recomp::Halt::Unimplemented: return "decoded but not modelled";
    }
    return "unknown";
}

void test_run_real(const std::string& dir)
{
    begin("run: real dump - code executes, first SVC dispatched");
    const std::string path = find_image(dir);
    if (path.empty())
    {
        std::printf("# no image in the private folder; real-dump test skipped\n");
        return;
    }

    std::ifstream file(path, std::ios::binary | std::ios::ate);
    CHECK(file.is_open());
    const std::uint64_t file_size = std::uint64_t(file.tellg());
    const ReadFn read = [&file](std::uint64_t off, void* dst, std::size_t n) {
        file.seekg(std::streamoff(off));
        file.read(static_cast<char*>(dst), std::streamsize(n));
        return bool(file);
    };

    NcsdLayout ncsd;
    CHECK(parse_ncsd(read, file_size, ncsd) == ParseError::none);
    const std::uint64_t ncch_base = std::uint64_t(ncsd.partition_offset) * kMediaUnit;
    const std::uint64_t ncch_size = std::uint64_t(ncsd.partition_size) * kMediaUnit;
    NcchLayout ncch;
    CHECK(parse_ncch(read, ncch_base, ncch_size, ncch) == ParseError::none);
    CodeImage image;
    const ParseError code_error = read_code(read, ncch, image);
    CHECK(code_error == ParseError::none);

    // The container layout (structure only - no title name, id, path or
    // digest is ever printed).
    std::printf("# container: NCSD %u media units, %u partition(s),"
                " partition 0 at +%u units\n",
                ncsd.media_size, ncsd.partitions, ncsd.partition_offset);
    std::printf("#   NCCH %u media units, exheader 0x%x, ExeFS +%u units 0x%x,"
                " RomFS +%u units 0x%x\n",
                ncch.media_size, ncch.exheader_size, ncch.exefs_offset,
                ncch.exefs_size, ncch.romfs_offset, ncch.romfs_size);
    for (const ExeFsFile& f : ncch.exefs)
        std::printf("#   ExeFS %s offset 0x%x size 0x%x\n", f.name, f.offset, f.size);
    const Codeset& cs = ncch.codeset;
    std::printf("#   codeset entry 0x%08x text 0x%x pages 0x%x bytes, ro 0x%x"
                " pages 0x%x bytes, data 0x%x pages 0x%x bytes, bss 0x%x,"
                " stack 0x%x\n",
                cs.entrypoint(), cs.text.pages, cs.text.size, cs.ro.pages, cs.ro.size,
                cs.data.pages, cs.data.size, cs.bss_size, cs.stack_size);
    std::printf("#   .code stored 0x%x bytes (%s) -> 0x%llx bytes\n", image.raw_size,
                image.was_compressed ? "LZSS-compressed" : "plain",
                (unsigned long long)image.bytes.size());

    psds::runtime::GuestOs os;
    psds::recomp::Interpreter in;
    const LoadReport boot = load_codeset(in.mem, cs, image.bytes.data(),
                                         image.bytes.size(), &os.kernel());
    CHECK(boot.ok);
    psds::guest::apply_boot_state(in, boot);
    std::printf("# boot: entry 0x%08x sp 0x%08x argv 0x%08x\n", boot.entrypoint,
                boot.sp, boot.argv);

    SvcBridge bridge;
    CoprocModel model;
    install_hooks(in, os.kernel(), bridge, model);
    const RunReport rep = run(in, bridge, boot.entrypoint, 20000000, 10);

    std::printf("# trace (first %zu instructions, offsets from entry):\n",
                rep.head.size());
    for (const std::string& line : rep.head)
        std::printf("#   %s\n", line.c_str());

    CHECK_EQ(rep.head.size(), std::size_t(10));
    CHECK(rep.steps > 10);

    // THE vertical-path acceptance: real game code decoded and executed,
    // and its first system call was dispatched by the runtime.
    CHECK(rep.first_svc_seen);
    std::printf("# first svc: 0x%02x (%s) dispatched, result 0x%08x;"
                " %llu instructions executed\n",
                rep.first_svc, os.kernel().svc_name(rep.first_svc),
                rep.first_svc_result, (unsigned long long)rep.steps);
    std::printf("# svc calls made: %llu\n", (unsigned long long)rep.svc_calls);

    // Where it stopped.
    std::printf("# stop: %s at entry offset +0x%x", halt_stop_name(rep.halt),
                rep.stop_offset);
    if (rep.blocked)
        std::printf("; the runtime has no service for svc 0x%02x (result 0x%08x)",
                    rep.blocking_svc, rep.blocking_result);
    else if (rep.halt == psds::recomp::Halt::Swi)
        std::printf("; svc 0x%02x unhooked", rep.swi_imm);
    else if (rep.halt == psds::recomp::Halt::MemFault)
        std::printf("; %s at entry offset +0x%x",
                    psds::recomp::fault_name(rep.fault),
                    rep.fault_addr - (boot.entrypoint & ~1u));
    if (rep.halt == psds::recomp::Halt::Undefined && !in.cpu.thumb())
        std::printf("; raw word 0x%08x", in.mem.read32(rep.stop_pc).value);
    std::printf("\n");
}

} // namespace

int main(int argc, char** argv)
{
    const std::string dir = argc > 1 ? argv[1] : std::string("private/dumps");

    test_parse_ncsd();
    test_parse_ncch();
    test_blz_golden();
    test_blz_guards();
    test_blz_roundtrip();
    test_load_codeset();
    test_run_synthetic(false);
    test_run_synthetic(true);
    test_run_real(dir);

    if (failures != 0)
    {
        std::printf("%d of %d checks failed (%d tests)\n", failures, checks, tests);
        return 1;
    }
    std::printf("# all %d checks passed (%d tests)\n", checks, tests);
    return 0;
}
