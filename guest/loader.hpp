/*
 * ps5-3ds - PSDS guest loader: parse a real 3DS program container, load the
 * program's own code into guest memory, wire the runtime's SVC dispatch and
 * run the entry point under a budget.
 * Copyright (C) 2026 BlackBearReloaded
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Container layouts follow 3dbrew (NCSD, NCCH, ExeFS, Extended Header),
 * cross-checked against ctrtool's lzss.c and Azahar's ncch_container.cpp for
 * the compressed-.code path. Nothing here knows any path, title name or id:
 * every byte comes through a caller-supplied ReadFn, and the report structs
 * carry container structure only.
 *
 * The pieces it drives are the existing ones: recompiler/mem (GuestMemory),
 * decode/interp/trace (execution + per-instruction trace), cp15/vfp (the
 * coprocessor model) and runtime/kernel (the SVC table and service dispatch).
 *
 * C++17-compatible; compiled with the runtime under C++20.
 */
#ifndef PSDS_GUEST_LOADER_H
#define PSDS_GUEST_LOADER_H

#include "cp15.hpp"
#include "interp.h"
#include "mem.h"
#include "trace.h"
#include "vfp.hpp"

#include <cstdint>
#include <cstddef>
#include <functional>
#include <string>
#include <vector>

namespace psds
{
namespace runtime
{
class Kernel;
}

namespace guest
{

// Caller-supplied byte reader (a file, a buffer, a network stream...).
// Returns false on a short read. The loader never names a file itself.
using ReadFn = std::function<bool(std::uint64_t, void*, std::size_t)>;

inline constexpr std::uint32_t kMediaUnit = 0x200;

// -----------------------------------------------------------------------
// (1) NCSD / NCCH / ExeFS / ExHeader parsing
// -----------------------------------------------------------------------

// One CodeSetInfo entry of the extended header (address, max pages, bytes).
struct CodeSegment
{
    std::uint32_t address = 0;
    std::uint32_t pages = 0;
    std::uint32_t size = 0;
};

// The extended header's entrypoint/stack/codeset.
struct Codeset
{
    CodeSegment text;
    CodeSegment ro;
    CodeSegment data;
    std::uint32_t stack_size = 0;
    std::uint32_t bss_size = 0;
    bool compressed = false; // ExHeader flags bit 0: .code is LZSS-compressed

    std::uint32_t entrypoint() const { return text.address; }
    // Decompressed .code size the pages describe (text + ro + data).
    std::uint64_t image_size() const
    {
        return (std::uint64_t(text.pages) + ro.pages + data.pages) * 0x1000;
    }
};

struct NcsdLayout
{
    std::uint32_t media_size = 0;       // total image, in media units
    std::uint32_t partition_offset = 0; // partition 0 (the NCCH), in units
    std::uint32_t partition_size = 0;
    unsigned partitions = 0;            // non-empty partitions
};

struct ExeFsFile
{
    char name[9] = {0};
    std::uint32_t offset = 0; // within the ExeFS, past its 0x200 header
    std::uint32_t size = 0;
};

struct NcchLayout
{
    std::uint64_t offset = 0;      // byte offset of the NCCH inside the image
    std::uint32_t media_size = 0;  // NCCH size in media units
    std::uint32_t exheader_size = 0;
    std::uint32_t exefs_offset = 0; // media units from the NCCH start
    std::uint32_t exefs_size = 0;
    std::uint32_t romfs_offset = 0;
    std::uint32_t romfs_size = 0;
    Codeset codeset;
    std::vector<ExeFsFile> exefs;
    std::uint32_t code_offset = 0; // .code: offset inside the ExeFS
    std::uint32_t code_size = 0;
};

enum class ParseError : std::uint8_t
{
    none = 0,
    short_read,
    bad_ncsd,
    bad_ncch,
    bad_exheader,
    bad_exefs,
    no_code,
    bad_code,
};

const char* parse_error_name(ParseError e);

// NCSD ("container") check: magic, unit arithmetic, partition table.
ParseError parse_ncsd(const ReadFn& read, std::uint64_t file_size, NcsdLayout& out);

// NCCH at byte offset `base` spanning `size` bytes: extended header
// (entrypoint/stack/codeset) and the ExeFS file table (.code location).
ParseError parse_ncch(const ReadFn& read, std::uint64_t base, std::uint64_t size,
                      NcchLayout& out);

// -----------------------------------------------------------------------
// (2) Compressed .code ("BLZ": backward LZSS with an 8-byte footer)
// -----------------------------------------------------------------------

// Decompressed size from the footer, 0 when the blob is not decodable.
std::size_t blz_decompressed_size(const std::uint8_t* src, std::size_t size);

// Decompress `src` into `out` (resized to the decompressed size). The blob
// keeps an uncompressed prefix; the LZ stream decodes backwards from its
// footer. False on any out-of-range stream data (nothing is left partial).
bool blz_decompress(const std::uint8_t* src, std::size_t size,
                    std::vector<std::uint8_t>& out);

// Read the .code file and decompress it when the extended header says so.
struct CodeImage
{
    std::vector<std::uint8_t> bytes;
    bool was_compressed = false;
    std::uint32_t raw_size = 0; // size as stored
};
ParseError read_code(const ReadFn& read, const NcchLayout& ncch, CodeImage& out);

// -----------------------------------------------------------------------
// (3) Load + boot state: code at its declared base, stack, argv, threads
// -----------------------------------------------------------------------

struct LoadReport
{
    bool ok = false;
    ParseError error = ParseError::none;
    std::uint32_t entrypoint = 0; // text address (ARM state)
    std::uint32_t sp = 0;         // stack pointer handed to the entry
    std::uint32_t argc = 0;
    std::uint32_t argv = 0;       // guest address of the argv array
    std::uint32_t text_bytes = 0;
    std::uint32_t ro_bytes = 0;
    std::uint32_t data_bytes = 0;
    std::uint32_t bss_bytes = 0;
};

// Load text/ro/data/bss at their declared addresses, declare the writable
// .data/.bss window, and build the argv block on the stack (argc + argv
// words just below the stack top; r0 = argc, r1 = argv for the entry).
// When `kernel` is given, the main thread (the one the entry runs as) is
// created and made current so SVC dispatch has a thread to attribute.
LoadReport load_codeset(recomp::GuestMemory& mem, const Codeset& cs,
                        const std::uint8_t* code, std::size_t code_size,
                        runtime::Kernel* kernel);

// Put the loaded program's boot state on the CPU: entry point, stack
// pointer and the argc/argv registers the entry starts with (r0 = argc,
// r1 = argv as set up by load_codeset).
void apply_boot_state(recomp::Interpreter& interp, const LoadReport& boot,
                      bool thumb = false);

// -----------------------------------------------------------------------
// (4) Run: the runtime's SVC hooks + a step-budgeted execution
// -----------------------------------------------------------------------

// The SVC bridge state: maps guest registers to the runtime's SvcCall,
// dispatches through Kernel::call_svc, and records the first call made and
// the call that ended the run. Policy (documented, deterministic): the run
// stops at ExitProcess and at any SVC the runtime cannot service (unknown
// number, known-but-unimplemented); error Results of implemented calls are
// normal control flow and execution continues.
struct SvcBridge
{
    runtime::Kernel* kernel = nullptr;
    recomp::GuestMemory* mem = nullptr; // for guest-memory string payloads

    std::uint64_t calls = 0;
    bool seen = false;
    std::uint32_t first_number = 0;
    std::uint32_t first_result = 0;
    bool stopped = false;
    std::uint32_t stop_number = 0;
    std::uint32_t stop_result = 0;
};

// Interpreter::set_svc hook entry (ctx is an SvcBridge*).
bool svc_hook(void* ctx, recomp::Cpu& cpu, std::uint32_t imm);

// Install the runtime's SVC hooks (and the CP15/VFP coprocessor model) on
// the interpreter. `model` must outlive the interpreter's run.
struct CoprocModel
{
    recomp::Cp15 cp15;
    recomp::Vfp vfp;
    recomp::CoprocTarget target;
};
void install_hooks(recomp::Interpreter& interp, runtime::Kernel& kernel,
                   SvcBridge& bridge, CoprocModel& model);

struct RunReport
{
    std::vector<std::string> head; // first trace lines, pc as entry offsets
    std::uint64_t steps = 0;
    recomp::Halt halt = recomp::Halt::None;
    std::uint32_t stop_pc = 0;
    std::uint32_t stop_offset = 0;
    std::uint32_t swi_imm = 0;
    recomp::Fault fault = recomp::Fault::None;
    std::uint32_t fault_addr = 0;
    bool first_svc_seen = false;
    std::uint32_t first_svc = 0;
    std::uint32_t first_svc_result = 0;
    std::uint64_t svc_calls = 0;
    bool blocked = false;          // stopped at an SVC the runtime refused
    std::uint32_t blocking_svc = 0;
    std::uint32_t blocking_result = 0;
};

// Execute from the entry point under `budget` instructions. The first
// `head_lines` instructions are traced (exactly that many lines are kept;
// tracing is then disabled so a long run stays bounded). The trace's pc
// column becomes an entrypoint-relative offset so the report carries no
// load addresses.
RunReport run(recomp::Interpreter& interp, SvcBridge& bridge, std::uint32_t entry,
              std::uint64_t budget, std::size_t head_lines);

} // namespace guest
} // namespace psds

#endif // PSDS_GUEST_LOADER_H
