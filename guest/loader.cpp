/*
 * ps5-3ds - PSDS guest loader implementation.
 * Copyright (C) 2026 BlackBearReloaded
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * See loader.hpp for the contract. Layouts per 3dbrew (NCSD, NCCH, ExeFS,
 * Extended Header); the compressed-.code codec is the backward LZSS whose
 * footer ctrtool's lzss.c and Azahar's ncch_container.cpp decode, ported
 * byte-for-byte (bounds-checked, values-not-crashes style).
 */
#include "loader.hpp"

#include "kernel.hpp"
#include "result.hpp"
#include "services.hpp"

#include <cstring>

namespace psds
{
namespace guest
{

namespace
{

std::uint32_t rd32(const std::uint8_t* p)
{
    return std::uint32_t(p[0]) | (std::uint32_t(p[1]) << 8) |
           (std::uint32_t(p[2]) << 16) | (std::uint32_t(p[3]) << 24);
}

bool read_at(const ReadFn& read, std::uint64_t off, void* dst, std::size_t n)
{
    return read(off, dst, n);
}

// A guest string payload for the SVC dispatch: NUL-terminated ASCII,
// bounded so a bad pointer can never run away.
bool guest_string(recomp::GuestMemory* mem, std::uint32_t addr, std::size_t max_len,
                  std::string& out)
{
    if (mem == nullptr)
        return false;
    out.clear();
    for (std::size_t i = 0; i < max_len; ++i)
    {
        const recomp::MemResult r = mem->read8(addr + std::uint32_t(i));
        if (!r.ok)
            return false;
        if (r.value == 0)
            return !out.empty();
        if (r.value < 0x20 || r.value > 0x7E)
            return false;
        out.push_back(char(r.value));
    }
    return true;
}

std::uint64_t svc_timeout(runtime::SvcCall& call, unsigned lo)
{
    return call.in[lo] | (call.in[lo + 1] << 32);
}

void clamp_timeout(runtime::SvcCall& call, unsigned lo)
{
    if (static_cast<std::int64_t>(svc_timeout(call, lo)) < 0)
    {
        call.in[lo] = 0;
        call.in[lo + 1] = 0;
    }
}

// Result registers a dispatched SVC fills (r0..rN-1), mirroring the runtime
// kernel's documented SvcCall convention (out[0] = Result; selected calls
// publish more). Registers past the arity are preserved like retail.
unsigned svc_out_regs(std::uint32_t imm)
{
    switch (imm)
    {
    case 0x02: return 6; // QueryMemory: r1..r5 base/size/perm/state/flags
    case 0x01: case 0x08: case 0x0B: case 0x11: case 0x13: case 0x15:
    case 0x16: case 0x17: case 0x1A: case 0x21: case 0x25: case 0x27:
    case 0x28: case 0x29: case 0x2A: case 0x2B: case 0x2C: case 0x2D:
        return 2; // result plus one output word
    default:
        return 1; // result only
    }
}

} // namespace

const char* parse_error_name(ParseError e)
{
    switch (e)
    {
    case ParseError::none: return "none";
    case ParseError::short_read: return "short read";
    case ParseError::bad_ncsd: return "bad NCSD";
    case ParseError::bad_ncch: return "bad NCCH";
    case ParseError::bad_exheader: return "bad extended header";
    case ParseError::bad_exefs: return "bad ExeFS";
    case ParseError::no_code: return "no .code section";
    case ParseError::bad_code: return "bad .code section";
    }
    return "unknown";
}

// -----------------------------------------------------------------------
// Container parsing
// -----------------------------------------------------------------------

ParseError parse_ncsd(const ReadFn& read, std::uint64_t file_size, NcsdLayout& out)
{
    std::uint8_t header[kMediaUnit];
    if (!read_at(read, 0, header, sizeof(header)))
        return ParseError::short_read;
    if (std::memcmp(header + 0x100, "NCSD", 4) != 0)
        return ParseError::bad_ncsd;
    out.media_size = rd32(header + 0x104);
    if (out.media_size == 0 || std::uint64_t(out.media_size) * kMediaUnit != file_size)
        return ParseError::bad_ncsd;
    if (rd32(header + 0x108) == 0 && rd32(header + 0x10C) == 0)
        return ParseError::bad_ncsd; // media id is never zero

    // Partition table: eight (offset, size) pairs in media units, ascending
    // and non-overlapping (3dbrew "NCSD"; same rules as builder/preflight).
    std::uint32_t last = 32; // the header is the first 32 units
    for (unsigned i = 0; i < 8; ++i)
    {
        const std::uint8_t* entry = header + 0x120 + i * 8;
        const std::uint32_t start = rd32(entry);
        const std::uint32_t length = rd32(entry + 4);
        if (length == 0)
        {
            if (start != 0)
                return ParseError::bad_ncsd;
            continue;
        }
        if (last > start || std::uint64_t(start) + length > out.media_size)
            return ParseError::bad_ncsd;
        if (out.partitions == 0)
        {
            out.partition_offset = start;
            out.partition_size = length;
        }
        ++out.partitions;
        last = start + length;
    }
    if (out.partitions == 0 || out.partition_offset == 0)
        return ParseError::bad_ncsd;
    return ParseError::none;
}

ParseError parse_ncch(const ReadFn& read, std::uint64_t base, std::uint64_t size,
                      NcchLayout& out)
{
    out.offset = base;
    std::uint8_t header[0x200];
    if (!read_at(read, base, header, sizeof(header)))
        return ParseError::short_read;
    if (std::memcmp(header + 0x100, "NCCH", 4) != 0)
        return ParseError::bad_ncch;
    out.media_size = rd32(header + 0x104);
    if (out.media_size == 0 || std::uint64_t(out.media_size) * kMediaUnit != size)
        return ParseError::bad_ncch;
    if ((header[0x18D] & 2) == 0) // content form: executable
        return ParseError::bad_ncch;
    out.exheader_size = rd32(header + 0x180);
    if (out.exheader_size != 0x400 && out.exheader_size != 0x800)
        return ParseError::bad_ncch;

    // Plain/logo/ExeFS/RomFS regions in media units: non-overlapping, in
    // range, past the extended header. Header order is not physical order
    // (this dump puts the logo before the plain region), so check them
    // sorted; the ExeFS region is the required one (offset 0x1A0).
    struct Region
    {
        std::uint32_t start;
        std::uint32_t length;
    };
    Region regions[4];
    for (unsigned i = 0; i < 4; ++i)
    {
        const std::uint8_t* entry = header + (i < 2 ? 0x190 + i * 8
                                                    : (i == 2 ? 0x1A0 : 0x1B0));
        regions[i] = {rd32(entry), rd32(entry + 4)};
        if (regions[i].length == 0 && (regions[i].start != 0 || i == 2))
            return ParseError::bad_ncch;
    }
    for (unsigned i = 0; i < 2; ++i) // ExeFS/RomFS hash sizes fit their region
    {
        const std::uint8_t* entry = header + (i == 0 ? 0x1A4 : 0x1B4);
        if (rd32(entry + 4) > rd32(entry))
            return ParseError::bad_ncch;
    }
    std::uint32_t last = 1 + out.exheader_size / kMediaUnit;
    for (unsigned round = 0; round < 4; ++round)
    {
        std::size_t pick = 4;
        for (unsigned i = 0; i < 4; ++i)
            if (regions[i].length != 0 && (pick == 4 || regions[i].start < regions[pick].start))
                pick = i;
        if (pick == 4)
            break;
        if (last > regions[pick].start ||
            std::uint64_t(regions[pick].start) + regions[pick].length > out.media_size)
            return ParseError::bad_ncch;
        last = regions[pick].start + regions[pick].length;
        regions[pick].length = 0; // handled
    }
    out.exefs_offset = rd32(header + 0x1A0);
    out.exefs_size = rd32(header + 0x1A4);
    out.romfs_offset = rd32(header + 0x1B0);
    out.romfs_size = rd32(header + 0x1B4);
    if (out.exefs_size == 0)
        return ParseError::bad_ncch;

    // Extended header: System Control Info (3dbrew "NCCH/Extended Header",
    // libctru exheader.h field order).
    std::uint8_t exheader[0x200];
    if (!read_at(read, base + 0x200, exheader, sizeof(exheader)))
        return ParseError::short_read;
    Codeset& cs = out.codeset;
    cs.compressed = (exheader[0x0D] & 1) != 0;
    cs.text.address = rd32(exheader + 0x10);
    cs.text.pages = rd32(exheader + 0x14);
    cs.text.size = rd32(exheader + 0x18);
    cs.stack_size = rd32(exheader + 0x1C);
    cs.ro.address = rd32(exheader + 0x20);
    cs.ro.pages = rd32(exheader + 0x24);
    cs.ro.size = rd32(exheader + 0x28);
    cs.data.address = rd32(exheader + 0x30);
    cs.data.pages = rd32(exheader + 0x34);
    cs.data.size = rd32(exheader + 0x38);
    cs.bss_size = rd32(exheader + 0x3C);
    if (cs.text.address == 0 || cs.text.pages == 0 || cs.text.size == 0 ||
        cs.text.size > cs.text.pages * 0x1000 || cs.ro.size > cs.ro.pages * 0x1000 ||
        cs.data.size > cs.data.pages * 0x1000)
        return ParseError::bad_exheader;

    // ExeFS: 0x200-byte header, eight (name[8], offset, size) entries with
    // offsets past the header (3dbrew "ExeFS"). Find .code.
    std::uint8_t exefs[0x200];
    const std::uint64_t exefs_base =
        base + std::uint64_t(out.exefs_offset) * kMediaUnit;
    if (!read_at(read, exefs_base, exefs, sizeof(exefs)))
        return ParseError::short_read;
    const std::uint64_t exefs_span = std::uint64_t(out.exefs_size) * kMediaUnit;
    for (unsigned i = 0; i < 8; ++i)
    {
        const std::uint8_t* entry = exefs + i * 16;
        if (entry[0] == 0)
            continue;
        ExeFsFile file;
        std::memcpy(file.name, entry, 8);
        file.name[8] = 0;
        file.offset = rd32(entry + 8);
        file.size = rd32(entry + 12);
        if (std::uint64_t(file.offset) + file.size + 0x200 > exefs_span)
            return ParseError::bad_exefs;
        out.exefs.push_back(file);
        if (std::strcmp(file.name, ".code") == 0)
        {
            out.code_offset = file.offset;
            out.code_size = file.size;
        }
    }
    if (out.exefs.empty())
        return ParseError::bad_exefs;
    if (out.code_size == 0)
        return ParseError::no_code;
    return ParseError::none;
}

// -----------------------------------------------------------------------
// Compressed .code: backward LZSS with an 8-byte footer
// -----------------------------------------------------------------------

std::size_t blz_decompressed_size(const std::uint8_t* src, std::size_t size)
{
    if (size < 8)
        return 0;
    const std::uint32_t top_bottom = rd32(src + size - 8);
    const std::uint32_t increment = rd32(src + size - 4);
    const std::uint32_t top = top_bottom >> 24;
    const std::uint32_t bottom = top_bottom & 0xFFFFFF;
    if (bottom > size || top > size)
        return 0;
    return size + increment;
}

bool blz_decompress(const std::uint8_t* src, std::size_t size,
                    std::vector<std::uint8_t>& out)
{
    const std::size_t total = blz_decompressed_size(src, size);
    if (total == 0 || total < size)
        return false;
    const std::uint32_t top_bottom = rd32(src + size - 8);
    const std::uint32_t top = top_bottom >> 24;
    const std::uint32_t bottom = top_bottom & 0xFFFFFF;
    out.assign(total, 0);
    std::memcpy(out.data(), src, size); // the uncompressed prefix survives

    std::size_t index = size - top;
    const std::size_t stop = size - bottom;
    std::size_t pos = total;
    while (index > stop)
    {
        std::uint8_t control = src[--index];
        for (unsigned i = 0; i < 8; ++i)
        {
            if (index <= stop || index == 0 || pos == 0)
                break;
            if (control & 0x80)
            {
                if (index < 2)
                    return false;
                index -= 2;
                const std::uint32_t word =
                    std::uint32_t(src[index]) | (std::uint32_t(src[index + 1]) << 8);
                const std::size_t length = ((word >> 12) & 15) + 3;
                const std::size_t offset = (word & 0x0FFF) + 2;
                if (pos < length)
                    return false;
                for (std::size_t j = 0; j < length; ++j)
                {
                    if (pos + offset >= total)
                        return false;
                    const std::uint8_t data = out[pos + offset];
                    out[--pos] = data;
                }
            }
            else
            {
                if (pos < 1)
                    return false;
                out[--pos] = src[--index];
            }
            control = std::uint8_t(control << 1);
        }
    }
    return true;
}

ParseError read_code(const ReadFn& read, const NcchLayout& ncch, CodeImage& out)
{
    const std::uint64_t offset = ncch.offset +
                                 std::uint64_t(ncch.exefs_offset) * kMediaUnit +
                                 0x200 + ncch.code_offset;
    out.raw_size = ncch.code_size;
    out.bytes.resize(ncch.code_size);
    if (!read_at(read, offset, out.bytes.data(), out.bytes.size()))
    {
        out.bytes.clear();
        return ParseError::short_read;
    }
    out.was_compressed = ncch.codeset.compressed;
    if (out.was_compressed)
    {
        std::vector<std::uint8_t> plain;
        if (!blz_decompress(out.bytes.data(), out.bytes.size(), plain))
        {
            out.bytes.clear();
            return ParseError::bad_code;
        }
        out.bytes.swap(plain);
    }
    // The decompressed image must fill the codeset's page counts exactly
    // (text + ro + data pages, the layout every ExeFS .code is padded to).
    if (out.bytes.size() != ncch.codeset.image_size())
    {
        out.bytes.clear();
        return ParseError::bad_code;
    }
    return ParseError::none;
}

// -----------------------------------------------------------------------
// Loading: code at its declared base, stack, argv, main thread
// -----------------------------------------------------------------------

namespace
{

// The application stack top of the guest memory model (recompiler/mem.h).
constexpr std::uint32_t kStackTop = 0x08000000u;
// The argv block: [argv array][argc][argv pointer], just below the top.
constexpr std::uint32_t kArgvBlock = 16;

// Load page by page so a segment may span the model's code-window boundary
// (an access may not cross a region boundary; pages always fit one region).
bool load_span(recomp::GuestMemory& mem, std::uint32_t addr, const std::uint8_t* src,
               std::uint32_t size)
{
    std::uint32_t done = 0;
    while (done < size)
    {
        const std::uint32_t chunk = size - done > 0x1000 ? 0x1000 : size - done;
        if (mem.load(addr + done, src + done, chunk) != recomp::Fault::None)
            return false;
        done += chunk;
    }
    return true;
}

} // namespace

LoadReport load_codeset(recomp::GuestMemory& mem, const Codeset& cs,
                        const std::uint8_t* code, std::size_t code_size,
                        runtime::Kernel* kernel)
{
    LoadReport rep;
    rep.entrypoint = cs.entrypoint();
    if (code == nullptr || code_size != cs.image_size())
    {
        rep.error = ParseError::bad_code;
        return rep;
    }

    const std::uint32_t text_bytes = cs.text.pages * 0x1000;
    const std::uint32_t ro_bytes = cs.ro.pages * 0x1000;
    const std::uint32_t data_bytes = cs.data.pages * 0x1000;
    rep.text_bytes = cs.text.size;
    rep.ro_bytes = cs.ro.size;
    rep.data_bytes = cs.data.size;
    rep.bss_bytes = cs.bss_size;

    // Text/ro/data at their declared addresses (the .code is text+ro+data
    // concatenated page-aligned, which is exactly their declared layout).
    if (!load_span(mem, cs.text.address, code, text_bytes) ||
        (ro_bytes && !load_span(mem, cs.ro.address, code + text_bytes, ro_bytes)) ||
        (data_bytes && !load_span(mem, cs.data.address, code + text_bytes + ro_bytes,
                                 data_bytes)))
    {
        rep.error = ParseError::bad_code;
        return rep;
    }

    // .bss is not stored in .code: zero it from the end of .data's bytes.
    const std::uint32_t bss_at = cs.data.address + cs.data.size;
    if (cs.bss_size)
    {
        std::vector<std::uint8_t> zeros(cs.bss_size, 0);
        if (!load_span(mem, bss_at, zeros.data(), cs.bss_size))
        {
            rep.error = ParseError::bad_code;
            return rep;
        }
    }

    // Retail maps .data/.bss rw- inside the code area; declare the window
    // so the guest's own writes (starting with the CRT0 bss clear) work.
    if (mem.set_data_window(cs.data.address, cs.data.size + cs.bss_size) !=
        recomp::Fault::None)
    {
        rep.error = ParseError::bad_code;
        return rep;
    }

    // Stack + argv block: an empty argv (argc = 0, argv[0] = NULL) in the
    // words just below the stack top; r0 = argc, r1 = argv for the entry.
    rep.sp = kStackTop - kArgvBlock;
    rep.argv = rep.sp;
    rep.argc = 0;
    const std::uint32_t words[4] = {0, 0, 0, rep.argv};
    if (mem.load(rep.sp, words, sizeof(words)) != recomp::Fault::None)
    {
        rep.error = ParseError::bad_code;
        return rep;
    }

    if (kernel != nullptr)
    {
        std::uint32_t handle = 0;
        // The entry runs as the main thread at the retail default priority.
        if (kernel->create_thread(0x30, cs.entrypoint(), 0, kStackTop, 0, handle) !=
                runtime::OK ||
            kernel->set_current_thread(handle) != runtime::OK)
        {
            rep.error = ParseError::bad_code;
            return rep;
        }
    }

    rep.ok = true;
    return rep;
}

// -----------------------------------------------------------------------
// SVC bridge + run
// -----------------------------------------------------------------------

void apply_boot_state(recomp::Interpreter& interp, const LoadReport& boot,
                      bool thumb)
{
    interp.reset(boot.entrypoint, boot.sp, thumb);
    interp.cpu.r[0] = boot.argc;
    interp.cpu.r[1] = boot.argv;
}

bool svc_hook(void* ctx, recomp::Cpu& cpu, std::uint32_t imm)
{
    SvcBridge* bridge = static_cast<SvcBridge*>(ctx);
    if (bridge == nullptr || bridge->kernel == nullptr)
        return false;
    runtime::Kernel& kernel = *bridge->kernel;

    runtime::SvcCall call;
    for (unsigned i = 0; i < 6; ++i)
        call.in[i] = cpu.r[i];

    // Guest-memory payloads ride along in the call (the kernel documents
    // that the SVC glue copies them):
    //   0x2D ConnectToPort:  r0 = Handle* out, r1 = const char* name (retail)
    //   0x3D OutputDebugString: r0 = const char*, r1 = length (retail)
    if (imm == 0x2D)
    {
        std::string name;
        if (!guest_string(bridge->mem, cpu.r[1], 11, name) &&
            !guest_string(bridge->mem, cpu.r[0], 11, name))
            name.clear();
        call.name = name;
    }
    else if (imm == 0x3D && bridge->mem != nullptr)
    {
        const std::size_t len =
            cpu.r[1] > 4096 ? 4096 : std::size_t(cpu.r[1]);
        for (std::size_t i = 0; i < len; ++i)
        {
            const recomp::MemResult r = bridge->mem->read8(cpu.r[0] + std::uint32_t(i));
            if (!r.ok)
                break;
            call.debug_string.push_back(char(r.value));
        }
    }

    // A blocking call with an infinite timeout would park the (single
    // thread) kernel forever: poll instead, the guest sees err::timeout.
    if (imm == 0x0A)
        clamp_timeout(call, 0);
    else if (imm == 0x24 || imm == 0x25)
        clamp_timeout(call, 2);

    const runtime::Result result = kernel.call_svc(imm, call);
    const unsigned out_regs = svc_out_regs(imm);
    for (unsigned i = 0; i < out_regs && i < 6; ++i)
        cpu.r[i] = std::uint32_t(call.out[i]);

    ++bridge->calls;
    if (!bridge->seen)
    {
        bridge->seen = true;
        bridge->first_number = imm;
        bridge->first_result = std::uint32_t(call.out[0]);
    }

    // Dispatch policy: stop where the runtime stops having an answer.
    bool cont = true;
    if (imm == 0x03) // ExitProcess: the process is done
        cont = false;
    if (kernel.svc_status(imm) == runtime::CmdStatus::unavailable ||
        result == runtime::err::invalid_svc || result == runtime::err::unimplemented)
        cont = false;
    if (!cont)
    {
        bridge->stopped = true;
        bridge->stop_number = imm;
        bridge->stop_result = result;
    }
    return cont;
}

void install_hooks(recomp::Interpreter& interp, runtime::Kernel& kernel,
                   SvcBridge& bridge, CoprocModel& model)
{
    bridge.kernel = &kernel;
    bridge.mem = &interp.mem;
    interp.set_svc(svc_hook, &bridge);
    model.target.cp15 = &model.cp15;
    model.target.vfp = &model.vfp;
    model.target.mem = &interp.mem;
    interp.set_coproc(recomp::coproc_hook, &model.target);
}

namespace
{

// Rewrite one trace line's pc column (and branch targets) to offsets from
// the entrypoint, so the report carries no load addresses.
std::string offset_line(const std::string& line, std::uint32_t entry)
{
    if (line.size() < 9)
        return line;
    const std::uint32_t base = entry & ~1u;
    std::uint32_t pc = 0;
    for (unsigned i = 0; i < 8; ++i)
    {
        const char c = line[i];
        pc <<= 4;
        if (c >= '0' && c <= '9')
            pc |= std::uint32_t(c - '0');
        else if (c >= 'a' && c <= 'f')
            pc |= std::uint32_t(c - 'a' + 10);
        else
            return line;
    }
    char head[32];
    std::snprintf(head, sizeof(head), "+0x%05x ", pc - base);

    std::string tail = line.substr(9);
    // Branch forms spell the absolute target as the last token; fold those
    // into offsets too.
    const std::size_t space = tail.find_last_of(' ');
    if (space != std::string::npos && tail.size() - space == 11 &&
        tail.compare(space + 1, 2, "0x") == 0)
    {
        std::uint32_t target = 0;
        bool hex = true;
        for (unsigned i = 0; i < 8; ++i)
        {
            const char c = tail[space + 3 + i];
            target <<= 4;
            if (c >= '0' && c <= '9')
                target |= std::uint32_t(c - '0');
            else if (c >= 'a' && c <= 'f')
                target |= std::uint32_t(c - 'a' + 10);
            else
                hex = false;
        }
        // The mnemonic is the third token ("<A|T> <raw> <mnemonic> ...").
        const std::size_t after_flag = tail.find(' ');
        const std::size_t after_raw =
            after_flag == std::string::npos ? std::string::npos
                                            : tail.find(' ', after_flag + 1);
        const std::string mnemonic =
            after_raw == std::string::npos
                ? std::string()
                : tail.substr(after_raw + 1, tail.find(' ', after_raw + 1) -
                                                 after_raw - 1);
        if (hex && !mnemonic.empty() && mnemonic[0] == 'b' && target >= base &&
            target - base < 0x02000000u)
        {
            char off[16];
            std::snprintf(off, sizeof(off), "+0x%05x", target - base);
            tail.replace(space + 1, 10, off);
        }
    }
    return head + tail;
}

} // namespace

RunReport run(recomp::Interpreter& interp, SvcBridge& bridge, std::uint32_t entry,
              std::uint64_t budget, std::size_t head_lines)
{
    RunReport rep;
    interp.trace.clear();
    interp.trace.enable(true);
    for (std::uint64_t i = 0; i < budget && !interp.halted(); ++i)
    {
        if (i == head_lines)
            interp.trace.enable(false); // keep memory bounded on long runs
        interp.step();
    }
    rep.steps = interp.steps();

    std::string text = interp.trace.text();
    std::size_t start = 0;
    while (rep.head.size() < head_lines && start < text.size())
    {
        const std::size_t end = text.find('\n', start);
        if (end == std::string::npos)
            break;
        rep.head.push_back(offset_line(text.substr(start, end - start), entry));
        start = end + 1;
    }

    const recomp::RunResult& halt = interp.halt_info();
    rep.halt = halt.halt;
    rep.stop_pc = halt.pc;
    rep.stop_offset = halt.pc - (entry & ~1u);
    rep.swi_imm = halt.swi_imm;
    rep.fault = halt.fault;
    rep.fault_addr = halt.fault_addr;

    rep.first_svc_seen = bridge.seen;
    rep.first_svc = bridge.first_number;
    rep.first_svc_result = bridge.first_result;
    rep.svc_calls = bridge.calls;
    rep.blocked = bridge.stopped;
    rep.blocking_svc = bridge.stop_number;
    rep.blocking_result = bridge.stop_result;
    return rep;
}

} // namespace guest
} // namespace psds
