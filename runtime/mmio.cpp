/*
 * ps5-3ds - PSDS guest OS service layer: memory-mapped I/O.
 * Copyright (C) 2026 BlackBearReloaded
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "mmio.hpp"

#include <cstdio>
#include <cstring>

namespace psds::runtime
{

namespace
{

std::string hex8(u32 value)
{
    char buffer[11];
    std::snprintf(buffer, sizeof(buffer), "0x%08X", value);
    return buffer;
}

} // namespace

// -----------------------------------------------------------------------
// IoMap
// -----------------------------------------------------------------------

void IoMap::map(u32 base, u32 size, IoDevice &device)
{
    regions_.push_back(Region{base, size, &device});
}

IoMap::Region *IoMap::find(u32 address)
{
    for (auto &region : regions_)
        if (address >= region.base && address < region.base + region.size)
            return &region;
    return nullptr;
}

void IoMap::trace_access(const char *op, u32 address, u32 value, Result result)
{
    if (trace_ == nullptr)
        return;
    trace_->emit(TraceKind::io, op,
                 {{"addr", hex8(address)}, {"value", hex8(value)}}, result);
}

bool IoMap::read32(u32 address, u32 &out)
{
    out = 0;
    Region *region = find(address);
    const bool ok = region != nullptr && (address & 3u) == 0 &&
                    region->device->read32(address - region->base, out);
    trace_access("io.read32", address, out, ok ? OK : err::invalid_address);
    return ok;
}

bool IoMap::write32(u32 address, u32 value)
{
    Region *region = find(address);
    const bool ok = region != nullptr && (address & 3u) == 0 &&
                    region->device->write32(address - region->base, value);
    trace_access("io.write32", address, value, ok ? OK : err::invalid_address);
    return ok;
}

bool IoMap::read16(u32 address, u16 &out)
{
    out = 0;
    Region *region = find(address);
    const bool ok = region != nullptr && (address & 1u) == 0 &&
                    region->device->read16(address - region->base, out);
    trace_access("io.read16", address, out, ok ? OK : err::invalid_address);
    return ok;
}

bool IoMap::write16(u32 address, u16 value)
{
    Region *region = find(address);
    const bool ok = region != nullptr && (address & 1u) == 0 &&
                    region->device->write16(address - region->base, value);
    trace_access("io.write16", address, value, ok ? OK : err::invalid_address);
    return ok;
}

// -----------------------------------------------------------------------
// LcdDevice
// -----------------------------------------------------------------------

bool LcdDevice::read32(u32 offset, u32 &out)
{
    if (offset + 4 > io_lcd_size || (offset & 3u) != 0)
        return false;
    out = regs_[offset / 4];
    return true;
}

bool LcdDevice::write32(u32 offset, u32 value)
{
    if (offset + 4 > io_lcd_size || (offset & 3u) != 0)
        return false;
    regs_[offset / 4] = value;
    return true;
}

namespace
{
constexpr u32 lcd_config(unsigned screen) { return screen == 0 ? 0x200u : 0xA00u; }
} // namespace

bool LcdDevice::screen_enabled(unsigned screen) const
{
    return ((regs_[(lcd_config(screen) + 0x44) / 4] >> 16) & 1u) != 0;
}

bool LcdDevice::fill_active(unsigned screen) const
{
    return ((regs_[(lcd_config(screen) + 0x04) / 4] >> 24) & 1u) != 0;
}

u32 LcdDevice::fill_color(unsigned screen) const
{
    return regs_[(lcd_config(screen) + 0x04) / 4] & 0x00FFFFFFu;
}

u32 LcdDevice::backlight_level(unsigned screen) const
{
    return regs_[(lcd_config(screen) + 0x40) / 4] & 0x3FFu;
}

// -----------------------------------------------------------------------
// GpuFramebufferRegs
// -----------------------------------------------------------------------

bool GpuFramebufferRegs::read32(u32 offset, u32 &out)
{
    if (offset + 4 > io_gpu_fb_size || (offset & 3u) != 0)
        return false;
    out = regs_[offset / 4];
    return true;
}

bool GpuFramebufferRegs::write32(u32 offset, u32 value)
{
    if (offset + 4 > io_gpu_fb_size || (offset & 3u) != 0)
        return false;
    regs_[offset / 4] = value;
    return true;
}

void GpuFramebufferRegs::set_buffer_swap(unsigned screen,
                                         const FramebufferInfo &info)
{
    const u32 base = screen * 0x100u;
    info_[screen] = info;
    write32(base + 0x70, info.format & 0xFFFFu);
    write32(base + 0x78, info.display_select);
    write32(base + 0x80, info.framebuf0_addr);
    write32(base + 0x84, info.framebuf1_addr);
    write32(base + 0x90, info.framebuf_widthbytes);
}

const FramebufferInfo &GpuFramebufferRegs::info(unsigned screen) const
{
    return info_[screen];
}

u32 GpuFramebufferRegs::reg(unsigned screen, u32 offset) const
{
    return regs_[(screen * 0x100u + offset) / 4];
}

// -----------------------------------------------------------------------
// HidSharedPage
// -----------------------------------------------------------------------

namespace
{
constexpr u32 hid_pad_section = 0x000;
constexpr u32 hid_touch_section = 0xA8;
constexpr u32 hid_accel_section = 0x108;
constexpr u32 hid_gyro_section = 0x158;
constexpr u32 hid_debug_section = 0x238;
constexpr u32 hid_pad_entries = 0x28;
constexpr u32 hid_touch_entries = 0x20;
constexpr u32 hid_accel_entries = 0x20;
constexpr u32 hid_gyro_entries = 0x20;
constexpr u32 hid_debug_entries = 0x18;
constexpr u32 touch_contact = 1; // validity byte: 0 = no data, 1 = contact
} // namespace

HidSharedPage::HidSharedPage(std::function<std::uint64_t()> clock)
    : clock_(std::move(clock))
{
    // A never-touched page reads all-zero per section (3dbrew: touch
    // entries are all-zero while the screen is not being touched).
    std::memset(data_.data(), 0, data_.size());
}

void HidSharedPage::write_bytes(u32 offset, const void *src, u32 size)
{
    if (offset + size <= data_.size())
        std::memcpy(data_.data() + offset, src, size);
}

u32 HidSharedPage::read_u32(u32 offset) const
{
    u32 value = 0;
    std::memcpy(&value, data_.data() + offset, 4);
    return value;
}

u64 HidSharedPage::read_u64(u32 offset) const
{
    u64 value = 0;
    std::memcpy(&value, data_.data() + offset, 8);
    return value;
}

bool HidSharedPage::read32(u32 offset, u32 &out)
{
    if (offset + 4 > data_.size() || (offset & 3u) != 0)
        return false;
    out = read_u32(offset);
    return true;
}

bool HidSharedPage::write32(u32, u32)
{
    // The HID module owns this page; guest writes are dropped by design.
    return false;
}

void HidSharedPage::push_report(const Report &report)
{
    const u64 now = clock_ != nullptr ? clock_() : 0;

    // --- pad section -------------------------------------------------
    const u64 previous_tick = read_u64(hid_pad_section);
    write_bytes(hid_pad_section + 8, &previous_tick, 8);
    write_bytes(hid_pad_section, &now, 8);

    const u32 held = report.buttons;
    const u32 before = read_u32(hid_pad_section + 0x1C);
    const u32 pressed = held & ~before;
    const u32 released = before & ~held;
    write_bytes(hid_pad_section + 0x10, &pad_index_, 4);
    write_bytes(hid_pad_section + 0x1C, &held, 4);
    const u32 raw_circle =
        (static_cast<u32>(static_cast<u16>(report.circle_x))) |
        (static_cast<u32>(static_cast<u16>(report.circle_y)) << 16);
    write_bytes(hid_pad_section + 0x20, &raw_circle, 4);

    const u32 entry = hid_pad_section + hid_pad_entries + pad_index_ * 0x10;
    write_bytes(entry, &held, 4);
    write_bytes(entry + 4, &pressed, 4);
    write_bytes(entry + 8, &released, 4);
    write_bytes(entry + 12, &report.circle_x, 2);
    write_bytes(entry + 14, &report.circle_y, 2);
    pad_index_ = (pad_index_ + 1) % 8;

    // --- touch section ----------------------------------------------
    const u64 previous_touch_tick = read_u64(hid_touch_section);
    write_bytes(hid_touch_section + 8, &previous_touch_tick, 8);
    write_bytes(hid_touch_section, &now, 8);
    write_bytes(hid_touch_section + 0x10, &touch_index_, 4);

    u16 x = report.touch ? report.touch_x : 0;
    u16 y = report.touch ? report.touch_y : 0;
    // Retail entry layout: the u8 at +4 is 0x0 for "no data", 0x1 for an
    // actual contact (3dbrew "HID Shared Memory"); entries read all-zero
    // while the screen is untouched.
    const u32 valid = report.touch ? touch_contact : 0;
    const u32 raw_entry = hid_touch_section + 0x18;
    write_bytes(raw_entry, &x, 2);
    write_bytes(raw_entry + 2, &y, 2);
    write_bytes(raw_entry + 4, &valid, 4);

    const u32 touch_entry =
        hid_touch_section + hid_touch_entries + touch_index_ * 8;
    write_bytes(touch_entry, &x, 2);
    write_bytes(touch_entry + 2, &y, 2);
    write_bytes(touch_entry + 4, &valid, 4);
    touch_index_ = (touch_index_ + 1) % 8;
}

void HidSharedPage::advance_section(u32 section, u32 index)
{
    // Every section leads with the same header: current tick, previous
    // tick, entry index (3dbrew "HID Shared Memory").
    const u64 now = clock_ != nullptr ? clock_() : 0;
    const u64 previous = read_u64(section);
    write_bytes(section + 8, &previous, 8);
    write_bytes(section, &now, 8);
    write_bytes(section + 0x10, &index, 4);
}

void HidSharedPage::set_motion_source(std::function<MotionSample()> source)
{
    motion_source_ = std::move(source);
}

void HidSharedPage::push_motion()
{
    const MotionSample sample =
        motion_source_ != nullptr ? motion_source_() : MotionSample{};
    push_accel(sample.accel_x, sample.accel_y, sample.accel_z);
    push_gyro(sample.gyro_roll, sample.gyro_pitch, sample.gyro_yaw);
}

void HidSharedPage::push_accel(std::int16_t x, std::int16_t y, std::int16_t z)
{
    advance_section(hid_accel_section, accel_index_);
    // Current raw entry at +0x18: x, y, z (6 bytes).
    write_bytes(hid_accel_section + 0x18, &x, 2);
    write_bytes(hid_accel_section + 0x1A, &y, 2);
    write_bytes(hid_accel_section + 0x1C, &z, 2);
    // Ring entry: same axis order (8 entries of 6 bytes at +0x20).
    const u32 entry =
        hid_accel_section + hid_accel_entries + accel_index_ * 6;
    write_bytes(entry, &x, 2);
    write_bytes(entry + 2, &y, 2);
    write_bytes(entry + 4, &z, 2);
    accel_index_ = (accel_index_ + 1) % 8;
}

void HidSharedPage::push_gyro(std::int16_t roll, std::int16_t pitch,
                              std::int16_t yaw)
{
    advance_section(hid_gyro_section, gyro_index_);
    // Current raw entry at +0x18 keeps roll, pitch, yaw in that order.
    write_bytes(hid_gyro_section + 0x18, &roll, 2);
    write_bytes(hid_gyro_section + 0x1A, &pitch, 2);
    write_bytes(hid_gyro_section + 0x1C, &yaw, 2);
    // Ring entries reorder the last two axes: roll, yaw, pitch (3dbrew).
    const u32 entry = hid_gyro_section + hid_gyro_entries + gyro_index_ * 6;
    write_bytes(entry, &roll, 2);
    write_bytes(entry + 2, &yaw, 2);
    write_bytes(entry + 4, &pitch, 2);
    gyro_index_ = (gyro_index_ + 1) % 32;
}

void HidSharedPage::set_slider(float value)
{
    write_bytes(hid_pad_section + 0x18, &value, 4);
}

void HidSharedPage::set_debug_pad(u32 buttons)
{
    const u64 now = clock_ != nullptr ? clock_() : 0;
    write_bytes(hid_debug_section, &now, 8);
    const u16 held = static_cast<u16>(buttons & 0xFFFFu);
    const u16 before = static_cast<u16>(read_u32(hid_debug_section + hid_debug_entries) & 0xFFFFu);
    const u16 pressed = static_cast<u16>(held & ~before);
    const u16 released = static_cast<u16>(before & ~held);
    const u32 entry = hid_debug_section + hid_debug_entries;
    write_bytes(entry, &held, 2);
    write_bytes(entry + 2, &pressed, 2);
    write_bytes(entry + 4, &released, 2);
}

u32 HidSharedPage::pad_index() const { return read_u32(hid_pad_section + 0x10); }

u32 HidSharedPage::touch_index() const
{
    return read_u32(hid_touch_section + 0x10);
}

u32 HidSharedPage::accel_index() const
{
    return read_u32(hid_accel_section + 0x10);
}

u32 HidSharedPage::gyro_index() const
{
    return read_u32(hid_gyro_section + 0x10);
}

// -----------------------------------------------------------------------
// TimerDevice
// -----------------------------------------------------------------------

void TimerDevice::sync()
{
    const u64 now = clock_ != nullptr ? clock_() : 0;
    for (auto &timer : timers_)
    {
        if ((timer.control & 0x80u) == 0)
        {
            timer.last_sync = now;
            continue;
        }
        const unsigned shift = timer.control & 0x7u;
        const u64 units = (now - timer.last_sync) >> shift;
        timer.last_sync = now;
        if (units == 0)
            continue;

        const u32 cycle = 0x10000u - timer.reload;
        const u64 value = static_cast<u64>(timer.counter) + units;
        if (value < 0x10000u)
        {
            timer.counter = static_cast<u16>(value);
            continue;
        }
        timer.overflows += 1u + static_cast<u32>((value - 0x10000u) / cycle);
        const u64 into = (value - 0x10000u) % cycle;
        timer.counter = static_cast<u16>(timer.reload + into);
    }
}

bool TimerDevice::read16(u32 offset, u16 &out)
{
    out = 0;
    if (offset + 2 > io_timer_size || (offset & 1u) != 0)
        return false;
    sync();
    const unsigned which = offset / 8;
    const u32 within = offset % 8;
    Timer &timer = timers_[which];
    switch (within)
    {
    case 0:
        out = timer.counter;
        return true;
    case 2:
        out = timer.reload;
        return true;
    case 4:
        out = timer.control;
        return true;
    default:
        return false;
    }
}

bool TimerDevice::write16(u32 offset, u16 value)
{
    if (offset + 2 > io_timer_size || (offset & 1u) != 0)
        return false;
    sync();
    const unsigned which = offset / 8;
    const u32 within = offset % 8;
    Timer &timer = timers_[which];
    switch (within)
    {
    case 0:
        timer.counter = value;
        return true;
    case 2:
        timer.reload = value;
        return true;
    case 4:
        // Enabling loads the counter from the reload value (GBATEK timer
        // behavior).
        if ((timer.control & 0x80u) == 0 && (value & 0x80u) != 0)
            timer.counter = timer.reload;
        timer.control = value;
        return true;
    default:
        return false;
    }
}

bool TimerDevice::read32(u32 offset, u32 &out)
{
    out = 0;
    u16 low = 0;
    u16 high = 0;
    if (!read16(offset, low) || !read16(offset + 2, high))
        return false;
    out = static_cast<u32>(low) | (static_cast<u32>(high) << 16);
    return true;
}

bool TimerDevice::write32(u32 offset, u32 value)
{
    return write16(offset, static_cast<u16>(value)) &&
           write16(offset + 2, static_cast<u16>(value >> 16));
}

u16 TimerDevice::counter(unsigned timer) const
{
    return timers_[timer].counter;
}

bool TimerDevice::enabled(unsigned timer) const
{
    return (timers_[timer].control & 0x80u) != 0;
}

unsigned TimerDevice::overflow_count(unsigned timer) const
{
    return timers_[timer].overflows;
}

} // namespace psds::runtime