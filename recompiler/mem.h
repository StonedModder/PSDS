/*
 * PSDS recompiler - 3DS guest memory model (32-bit guest address space on the
 * 64-bit host).
 * Copyright (C) 2026 BlackBearReloaded
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Region map follows the 3DS user-mode layout (bases per 3dbrew/Citra):
 *
 *   0x00000000-0x000FFFFF  null guard (unmapped - catches null derefs)
 *   0x00100000-0x004FFFFF  code + data (r-x; host loader may write)
 *   0x00500000-0x07DFFFFF  code continuation (r-x) - retail ExeFS code sets
 *                          exceed the first window (text/ro/data/bss of a
 *                          real title run to ~0x00700000); same rules apply
 *   0x07F00000-0x07FFFFFF  application stack (rw, grows down, top 0x08000000)
 *   0x08000000-0x087FFFFF  heap (rw, grows up)
 *   0x14000000-0x147FFFFF  linear heap / FCRAM alias (rw)
 *   0x1EC00000-0x1EFFFFFF  I/O registers (rw device)
 *   0x1F000000-0x1F5FFFFF  VRAM (rw)
 *   0x1FF00000-0x1FF7FFFF  DSP RAM (rw)
 *   0x1FF80000-0x1FFFFFFF  shared memory (rw)
 *
 * Access rules:
 *   - 8-bit anywhere mapped, 16-bit must be 2-byte aligned, 32-bit 4-byte
 *     aligned (misalignment reports Fault::Misaligned - a value, never a
 *     crash). Real ARM11 word loads rotate when CP15 SCTLR.A is clear; CP15
 *     is not modelled here, so alignment is strict. See recompiler/README.md.
 *   - Out-of-range or unaligned access returns a fault value.
 *   - Writes to the code region fault (Fault::ReadOnly); the host loader
 *     (load()) bypasses that for setup. A loaded codeset declares its
 *     guest-writable .data/.bss window with set_data_window() - retail maps
 *     those rw- inside the code area and real code writes them immediately
 *     (the CRT0 bss clear).
 *   - An access may not cross a region boundary (treated as unmapped).
 * C++17, no exceptions.
 */
#ifndef PSDS_RECOMPILER_MEM_H
#define PSDS_RECOMPILER_MEM_H

#include <cstdint>
#include <cstddef>

namespace psds {
namespace recomp {

enum class Fault : uint8_t
{
    None = 0,
    Unmapped,  // address outside every region, or spanning a boundary
    ReadOnly,  // write to the code region
    Misaligned // 16-bit on odd, 32-bit on non-multiple-of-4
};

enum class RegionKind : uint8_t
{
    Unmapped = 0,
    Guard,
    Code,
    Stack,
    Heap,
    Linear,
    Io,
    Vram,
    Dsp,
    Shared,
};

// Result of a guest access. Faults are values: `ok` is false and `fault`
// says why; `value` is 0 on a failed read. Nothing here throws or aborts.
struct MemResult
{
    bool ok = true;
    uint32_t value = 0;
    Fault fault = Fault::None;
    uint32_t addr = 0;
};

class GuestMemory
{
public:
    GuestMemory();
    ~GuestMemory();
    GuestMemory(const GuestMemory&) = delete;
    GuestMemory& operator=(const GuestMemory&) = delete;

    MemResult read8(uint32_t addr) const;
    MemResult read16(uint32_t addr) const;
    MemResult read32(uint32_t addr) const;

    MemResult write8(uint32_t addr, uint32_t value);
    MemResult write16(uint32_t addr, uint32_t value);
    MemResult write32(uint32_t addr, uint32_t value);

    // Host-side loader: writes into any mapped region including Code.
    // Returns Fault::None or the refusal reason.
    Fault load(uint32_t addr, const void* data, size_t size);

    // Host-side loader: declare the guest-writable .data/.bss window of the
    // loaded codeset (retail maps those rw- inside the code area). Writes
    // outside the window keep their read-only behaviour. Must lie inside one
    // mapped region; Fault::Unmapped/Misaligned otherwise.
    Fault set_data_window(uint32_t addr, uint32_t size);

    // Region lookup (Unmapped for the guard region and below/above the map).
    RegionKind region(uint32_t addr) const;

    // True when [addr, addr+size) lies inside one writable mapped region.
    static bool is_mapped(uint32_t addr, uint32_t size);

    // Stats for the debug server.
    uint64_t reads() const { return reads_; }
    uint64_t writes() const { return writes_; }
    uint64_t faults() const { return faults_; }

private:
    struct Region
    {
        uint32_t base;
        uint32_t size;
        RegionKind kind;
        bool writable;
        uint8_t* data;
    };

    static const unsigned kRegionCount = 10;
    Region regions_[kRegionCount];
    uint32_t data_base_ = 0; // declared writable .data/.bss window
    uint32_t data_size_ = 0;
    mutable uint64_t reads_ = 0;
    mutable uint64_t writes_ = 0;
    mutable uint64_t faults_ = 0;

    const Region* find(uint32_t addr) const;
    bool in_data_window(uint32_t addr, uint32_t size) const;
    MemResult access(uint32_t addr, uint32_t size, bool write, uint32_t value);
};

const char* fault_name(Fault f);
const char* region_name(RegionKind k);

} // namespace recomp
} // namespace psds

#endif // PSDS_RECOMPILER_MEM_H
