/*
 * PSDS recompiler - guest memory model implementation.
 * Copyright (C) 2026 BlackBearReloaded
 * SPDX-License-Identifier: GPL-3.0-or-later
 * C++17, no exceptions.
 */
#include "mem.h"

#include <cstring>

namespace psds {
namespace recomp {

namespace
{
struct RegionSpec
{
    uint32_t base;
    uint32_t size;
    RegionKind kind;
    bool writable;
};

// See mem.h for the map. The guard region exists so region() can name it; it
// has no backing and every access to it faults.
const RegionSpec kMap[] = {
    {0x00000000u, 0x00100000u, RegionKind::Guard, false},
    {0x00100000u, 0x00400000u, RegionKind::Code, false},
    {0x00500000u, 0x07900000u, RegionKind::Code, false}, // retail code sets
    {0x07F00000u, 0x00100000u, RegionKind::Stack, true},
    {0x08000000u, 0x00800000u, RegionKind::Heap, true},
    {0x14000000u, 0x00800000u, RegionKind::Linear, true},
    {0x1EC00000u, 0x00400000u, RegionKind::Io, true},
    {0x1F000000u, 0x00600000u, RegionKind::Vram, true},
    {0x1FF00000u, 0x00080000u, RegionKind::Dsp, true},
    {0x1FF80000u, 0x00080000u, RegionKind::Shared, true},
};
} // namespace

GuestMemory::GuestMemory()
{
    for (unsigned i = 0; i < kRegionCount; ++i)
    {
        regions_[i].base = kMap[i].base;
        regions_[i].size = kMap[i].size;
        regions_[i].kind = kMap[i].kind;
        regions_[i].writable = kMap[i].writable;
        regions_[i].data =
            (kMap[i].kind == RegionKind::Guard) ? nullptr : new uint8_t[kMap[i].size]();
    }
}

GuestMemory::~GuestMemory()
{
    for (unsigned i = 0; i < kRegionCount; ++i)
        delete[] regions_[i].data;
}

const GuestMemory::Region* GuestMemory::find(uint32_t addr) const
{
    for (unsigned i = 0; i < kRegionCount; ++i)
    {
        const Region& r = regions_[i];
        if (addr - r.base < r.size)
            return &r;
    }
    return nullptr;
}

RegionKind GuestMemory::region(uint32_t addr) const
{
    const Region* r = find(addr);
    return r ? r->kind : RegionKind::Unmapped;
}

bool GuestMemory::is_mapped(uint32_t addr, uint32_t size)
{
    if (size == 0)
        return false;
    for (unsigned i = 0; i < kRegionCount; ++i)
    {
        const RegionSpec& r = kMap[i];
        if (r.kind == RegionKind::Guard)
            continue;
        if (addr - r.base < r.size && (addr + size - 1) - r.base < r.size)
            return true;
    }
    return false;
}

MemResult GuestMemory::access(uint32_t addr, uint32_t size, bool write, uint32_t value)
{
    MemResult res;
    res.addr = addr;
    if (size == 2 && (addr & 1u) != 0)
    {
        res.ok = false;
        res.fault = Fault::Misaligned;
        ++faults_;
        return res;
    }
    if (size == 4 && (addr & 3u) != 0)
    {
        res.ok = false;
        res.fault = Fault::Misaligned;
        ++faults_;
        return res;
    }

    const Region* r = find(addr);
    if (r == nullptr || r->data == nullptr || (addr + size - 1) - r->base >= r->size)
    {
        res.ok = false;
        res.fault = Fault::Unmapped;
        ++faults_;
        return res;
    }
    if (write && !r->writable && !in_data_window(addr, size))
    {
        res.ok = false;
        res.fault = Fault::ReadOnly;
        ++faults_;
        return res;
    }

    uint8_t* p = r->data + (addr - r->base);
    if (write)
    {
        ++writes_;
        if (size == 1)
            p[0] = (uint8_t)value;
        else if (size == 2)
        {
            p[0] = (uint8_t)value;
            p[1] = (uint8_t)(value >> 8);
        }
        else
        {
            p[0] = (uint8_t)value;
            p[1] = (uint8_t)(value >> 8);
            p[2] = (uint8_t)(value >> 16);
            p[3] = (uint8_t)(value >> 24);
        }
    }
    else
    {
        ++reads_;
        if (size == 1)
            res.value = p[0];
        else if (size == 2)
            res.value = (uint32_t)p[0] | ((uint32_t)p[1] << 8);
        else
            res.value = (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
                        ((uint32_t)p[3] << 24);
    }
    return res;
}

MemResult GuestMemory::read8(uint32_t addr) const
{
    return const_cast<GuestMemory*>(this)->access(addr, 1, false, 0);
}

MemResult GuestMemory::read16(uint32_t addr) const
{
    return const_cast<GuestMemory*>(this)->access(addr, 2, false, 0);
}

MemResult GuestMemory::read32(uint32_t addr) const
{
    return const_cast<GuestMemory*>(this)->access(addr, 4, false, 0);
}

MemResult GuestMemory::write8(uint32_t addr, uint32_t value)
{
    return access(addr, 1, true, value);
}

MemResult GuestMemory::write16(uint32_t addr, uint32_t value)
{
    return access(addr, 2, true, value);
}

MemResult GuestMemory::write32(uint32_t addr, uint32_t value)
{
    return access(addr, 4, true, value);
}

Fault GuestMemory::load(uint32_t addr, const void* data, size_t size)
{
    if (size == 0)
        return Fault::None;
    const Region* r = find(addr);
    if (r == nullptr || r->data == nullptr)
        return Fault::Unmapped;
    if ((addr - r->base) + size > r->size)
        return Fault::Unmapped;
    std::memcpy(r->data + (addr - r->base), data, size);
    return Fault::None;
}

Fault GuestMemory::set_data_window(uint32_t addr, uint32_t size)
{
    if (size == 0)
        return Fault::Misaligned;
    const Region* r = find(addr);
    if (r == nullptr || r->data == nullptr)
        return Fault::Unmapped;
    if ((addr - r->base) + size > r->size)
        return Fault::Unmapped;
    data_base_ = addr;
    data_size_ = size;
    return Fault::None;
}

bool GuestMemory::in_data_window(uint32_t addr, uint32_t size) const
{
    return size != 0 && addr - data_base_ < data_size_ &&
           (addr + size - 1) - data_base_ < data_size_;
}

const char* fault_name(Fault f)
{
    switch (f)
    {
    case Fault::None: return "none";
    case Fault::Unmapped: return "unmapped";
    case Fault::ReadOnly: return "read-only";
    case Fault::Misaligned: return "misaligned";
    }
    return "none";
}

const char* region_name(RegionKind k)
{
    switch (k)
    {
    case RegionKind::Unmapped: return "unmapped";
    case RegionKind::Guard: return "guard";
    case RegionKind::Code: return "code";
    case RegionKind::Stack: return "stack";
    case RegionKind::Heap: return "heap";
    case RegionKind::Linear: return "linear";
    case RegionKind::Io: return "io";
    case RegionKind::Vram: return "vram";
    case RegionKind::Dsp: return "dsp";
    case RegionKind::Shared: return "shared";
    }
    return "unmapped";
}

} // namespace recomp
} // namespace psds
