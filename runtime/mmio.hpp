/*
 * ps5-3ds - PSDS guest OS service layer: memory-mapped I/O.
 * Copyright (C) 2026 BlackBearReloaded
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Handlers for the register regions a game touches at startup and during
 * play. Bases follow the published maps (3dbrew "LCD Registers", "IO
 * Registers", "HID Shared Memory"; GBATEK timers), in the ARM11 user
 * virtual alias form a guest program actually uses:
 *
 *   LCD register block   0x1ED02000  (physical 0x10202000)
 *     +0x000 parallax barrier enable   +0x008 LCD status
 *     +0x00C clock disable             +0x014 LCD reset
 *     +0x200 top screen config 0x600   +0xA00 bottom screen config 0x600
 *       config +0x00 flags   +0x04 fill color (bit24 = solid fill on)
 *       config +0x40 backlight level   +0x44 backlight interval (bit16 = LCD on)
 *
 *   GPU framebuffer regs 0x1EF00000  (physical 0x1EB00000), per screen
 *   (0 = top, 1 = bottom at +0x100):
 *     +0x70 format (low u16)  +0x78 display select  +0x90 stride bytes
 *     +0x80 / +0x84 framebuffer 0/1 addresses (provisional, README gaps)
 *
 *   HID shared page       0x1E000000, 0x2B0 bytes (see HidSharedPage)
 *   Timer block           0x10003000, 4 timers (see TimerDevice)
 *
 * Unmapped addresses never crash: reads return 0 and report false, writes
 * are dropped and report false. Every access can be traced through the
 * shared trace format (kind "io").
 */
#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "ipc.hpp"
#include "result.hpp"
#include "trace.hpp"

namespace psds::runtime
{

inline constexpr u32 io_lcd_base = 0x1ED02000;
inline constexpr u32 io_lcd_size = 0x3240;
inline constexpr u32 io_gpu_fb_base = 0x1EF00000;
inline constexpr u32 io_gpu_fb_size = 0x1000;
inline constexpr u32 io_hid_page_base = 0x1E000000;
inline constexpr u32 io_hid_page_size = 0x2B0;
inline constexpr u32 io_timer_base = 0x10003000;
inline constexpr u32 io_timer_size = 0x20;

class IoDevice
{
  public:
    virtual ~IoDevice() = default;
    virtual bool read32(u32 offset, u32 &out) = 0;
    virtual bool write32(u32 offset, u32 value) = 0;
    virtual bool read16(u32 offset, u16 &out)
    {
        u32 word = 0;
        if (!read32(offset & ~3u, word))
            return false;
        out = static_cast<u16>(word >> ((offset & 2u) * 8));
        return true;
    }
    virtual bool write16(u32 offset, u16 value)
    {
        u32 word = 0;
        const u32 aligned = offset & ~3u;
        if (!read32(aligned, word))
            return false;
        const unsigned shift = (offset & 2u) * 8;
        word = (word & ~(0xFFFFu << shift)) | (static_cast<u32>(value) << shift);
        return write32(aligned, word);
    }
};

// Register map with tracing and a defined answer for unhandled addresses.
class IoMap
{
  public:
    explicit IoMap(TraceLog *trace = nullptr) : trace_(trace) {}

    void map(u32 base, u32 size, IoDevice &device);

    bool read32(u32 address, u32 &out);
    bool write32(u32 address, u32 value);
    bool read16(u32 address, u16 &out);
    bool write16(u32 address, u16 value);

  private:
    struct Region
    {
        u32 base{0};
        u32 size{0};
        IoDevice *device{nullptr};
    };

    Region *find(u32 address);
    void trace_access(const char *op, u32 address, u32 value, Result result);

    TraceLog *trace_;
    std::vector<Region> regions_;
};

// LCD register block. Only the documented control fields have semantics;
// every other offset is store-and-echo ("generic" in the R01 vocabulary).
class LcdDevice final : public IoDevice
{
  public:
    bool read32(u32 offset, u32 &out) override;
    bool write32(u32 offset, u32 value) override;

    // Screen 0 = top, 1 = bottom.
    bool screen_enabled(unsigned screen) const;
    bool fill_active(unsigned screen) const;
    u32 fill_color(unsigned screen) const;
    u32 backlight_level(unsigned screen) const;

  private:
    std::array<u32, 0x3240 / 4> regs_{};
};

// GPU framebuffer registers behind GSPGPU:SetBufferSwap / WriteHWRegs.
struct FramebufferInfo
{
    u32 active_framebuf{0};   // 0 = first buffer, 1 = second
    u32 framebuf0_addr{0};
    u32 framebuf1_addr{0};
    u32 framebuf_widthbytes{0};
    u32 format{0};
    u32 display_select{0};
    u32 unk{0};
};

class GpuFramebufferRegs final : public IoDevice
{
  public:
    bool read32(u32 offset, u32 &out) override;
    bool write32(u32 offset, u32 value) override;

    // Applies a SetBufferSwap payload: screen 0 (top) or 1 (bottom).
    void set_buffer_swap(unsigned screen, const FramebufferInfo &info);
    const FramebufferInfo &info(unsigned screen) const;

    // Hardware register values (post-write view).
    u32 reg(unsigned screen, u32 offset) const;

  private:
    std::array<u32, 0x1000 / 4> regs_{};
    std::array<FramebufferInfo, 2> info_{};
};

// HID shared page: the layout from 3dbrew "HID Shared Memory".
//   pad section 0x000: ticks(8) prev(8) index(4) pad:4 slider(4) current(4)
//                    raw circle(4) pad:4 then 8 entries of 0x10 at 0x28
//                    entry: current(4) pressed(4) released(4) x(2) y(2)
//   touch section 0xA8: ticks(8) prev(8) index(4) pad:4 raw entry(8) at 0x18
//                    then 8 entries of 8 at 0x20: x(2) y(2) valid(4)
//   accel section 0x108 (0x50 bytes): ticks(8) prev(8) index(4) pad:4
//                    current raw entry(6) at 0x18 then 8 entries of 6
//                    at 0x20: s16 x, s16 y, s16 z
//   gyro section 0x158 (0xE0 bytes): ticks(8) prev(8) index(4) pad:4
//                    current raw entry(6) at 0x18 then 32 entries of 6 at
//                    0x20: s16 x/roll, then for array entries s16 z/yaw
//                    at +2 and s16 y/pitch at +4 (the array reorders the
//                    last two axes vs the +0x18 raw entry, per 3dbrew)
//   debug pad 0x238: ticks(8) prev(8) index(4) pad:4 then 8 entries of 0x10
//   The HID module is the only writer: guest writes are dropped and
//   report false. Touch validity byte at entry +4: 0x0 = no data,
//   0x1 = contact (3dbrew layout; retail behavior verified).
class HidSharedPage final : public IoDevice
{
  public:
    // Button bits of the PAD state word (3dbrew "HID Shared Memory").
    static constexpr u32 key_a = 1u << 0;
    static constexpr u32 key_b = 1u << 1;
    static constexpr u32 key_select = 1u << 2;
    static constexpr u32 key_start = 1u << 3;
    static constexpr u32 key_right = 1u << 4;
    static constexpr u32 key_left = 1u << 5;
    static constexpr u32 key_up = 1u << 6;
    static constexpr u32 key_down = 1u << 7;
    static constexpr u32 key_r = 1u << 8;
    static constexpr u32 key_l = 1u << 9;
    static constexpr u32 key_x = 1u << 10;
    static constexpr u32 key_y = 1u << 11;

    // One input report: buttons held, circle pad (-156..156 per axis) and
    // an optional touch point in pixel coordinates.
    struct Report
    {
        u32 buttons{0};
        std::int16_t circle_x{0};
        std::int16_t circle_y{0};
        bool touch{false};
        u16 touch_x{0};
        u16 touch_y{0};
    };

    // One accelerometer + gyroscope sample. PSDS unit convention (retail
    // raw scales unverified): accel is milli-g per axis (1000 = 1g) and
    // gyro is raw device counts per axis (README "HID" gap).
    struct MotionSample
    {
        std::int16_t accel_x{0};
        std::int16_t accel_y{0};
        std::int16_t accel_z{0};
        std::int16_t gyro_roll{0};
        std::int16_t gyro_pitch{0};
        std::int16_t gyro_yaw{0};
    };

    explicit HidSharedPage(std::function<std::uint64_t()> clock = nullptr);

    bool read32(u32 offset, u32 &out) override;
    bool write32(u32 offset, u32 value) override; // always false, see above

    // Publishes one report into the ring (pad and touch sections); advances
    // the entry index and stamps the tick counters from the clock.
    void push_report(const Report &report);
    void set_slider(float value);
    void set_debug_pad(u32 buttons);

    // Motion sections: push_accel/push_gyro write one sample into the real
    // 0x108/0x158 sections. A caller-supplied source lets the host feed
    // plausible motion from its own sensor/fixture: push_motion() samples
    // it (a zero sample when no source is set).
    void set_motion_source(std::function<MotionSample()> source);
    void push_motion();
    void push_accel(std::int16_t x, std::int16_t y, std::int16_t z);
    void push_gyro(std::int16_t roll, std::int16_t pitch, std::int16_t yaw);

    const u8 *bytes() const { return data_.data(); }
    std::size_t size() const { return data_.size(); }
    u32 pad_index() const;
    u32 touch_index() const;
    u32 accel_index() const;
    u32 gyro_index() const;

  private:
    void write_bytes(u32 offset, const void *src, u32 size);
    u32 read_u32(u32 offset) const;
    u64 read_u64(u32 offset) const;
    void advance_section(u32 section, u32 index);

    std::array<u8, io_hid_page_size> data_{};
    std::function<std::uint64_t()> clock_;
    std::function<MotionSample()> motion_source_;
    u32 pad_index_{0};
    u32 touch_index_{0};
    u32 accel_index_{0};
    u32 gyro_index_{0};
};

// Timer block (GBATEK-style counters). Four timers of 8 bytes at
// base + 8*n: +0 counter (u16, read), +2 reload (u16), +4 control (u16:
// bit7 enable, bit6 IRQ enable, bits 0-2 prescaler shift). The counter
// follows the virtual clock; on overflow it re-loads `reload`.
class TimerDevice final : public IoDevice
{
  public:
    explicit TimerDevice(std::function<std::uint64_t()> clock = nullptr)
        : clock_(std::move(clock))
    {
    }

    bool read32(u32 offset, u32 &out) override;
    bool write32(u32 offset, u32 value) override;
    bool read16(u32 offset, u16 &out) override;
    bool write16(u32 offset, u16 value) override;

    // Recompute counters from the clock. Called on read and by tests.
    void sync();
    u16 counter(unsigned timer) const;
    bool enabled(unsigned timer) const;
    unsigned overflow_count(unsigned timer) const;

  private:
    struct Timer
    {
        u16 counter{0};
        u16 reload{0};
        u16 control{0};
        u32 overflows{0};
        std::uint64_t last_sync{0};
    };

    std::array<Timer, 4> timers_{};
    std::function<std::uint64_t()> clock_;
};

} // namespace psds::runtime
