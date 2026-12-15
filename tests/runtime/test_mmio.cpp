/*
 * ps5-3ds - host tests: MMIO map (LCD, GPU framebuffer regs, HID page, timer).
 * Copyright (C) 2026 BlackBearReloaded
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <cstring>
#include <string>

#include "harness.hpp"
#include "mmio.hpp"

using namespace psds::runtime;

namespace
{

std::uint64_t fake_clock_value = 0;
std::uint64_t fake_clock() { return fake_clock_value; }

u32 read_u32_at(const std::vector<u8> &data, u32 offset)
{
    u32 value = 0;
    std::memcpy(&value, data.data() + offset, 4);
    return value;
}

} // namespace

TEST("unmapped access reports failure without crashing", io_unmapped_defined)
{
    IoMap io;
    u32 value = 0xDEADBEEF;
    CHECK(!io.read32(0x90000000, value));
    CHECK(value == 0);
    CHECK(!io.write32(0x90000000, 1));
}

TEST("accesses trace through the shared format", io_traces_access)
{
    TraceLog log;
    IoMap io(&log);
    LcdDevice lcd;
    io.map(io_lcd_base, io_lcd_size, lcd);
    CHECK(io.write32(io_lcd_base, 1));
    const auto lines = log.lines();
    CHECK(lines.size() == 1);
    CHECK(lines[0].rfind("000001 000000000000 t000 io io.write32 addr=0x1ED02000", 0) ==
          0);
    CHECK(lines[0].find("-> 0x00000000") != std::string::npos);
}

TEST("LCD fill color and backlight fields", lcd_control_fields)
{
    LcdDevice lcd;
    // Fill color 0x00FF8800 with the enable bit (24) for the top screen.
    CHECK(lcd.write32(0x200 + 0x04, 0x01FF8800));
    CHECK(lcd.fill_active(0));
    CHECK(lcd.fill_color(0) == 0x00FF8800);
    CHECK(!lcd.fill_active(1));

    CHECK(lcd.write32(0x200 + 0x40, 0x2A5)); // backlight level
    CHECK(lcd.backlight_level(0) == 0x2A5);

    CHECK(lcd.write32(0x200 + 0x44, 0x00010000)); // bit16 = LCD enabled
    CHECK(lcd.screen_enabled(0));
    CHECK(lcd.write32(0xA00 + 0x44, 0));
    CHECK(!lcd.screen_enabled(1));
}

TEST("SetBufferSwap drives the GPU framebuffer registers",
     gpu_set_buffer_swap)
{
    GpuFramebufferRegs fb;
    FramebufferInfo info;
    info.active_framebuf = 1;
    info.framebuf0_addr = 0x18000000;
    info.framebuf1_addr = 0x18046500;
    info.framebuf_widthbytes = 960;
    info.format = 8; // RGB8
    info.display_select = 1;
    fb.set_buffer_swap(0, info);
    CHECK(fb.reg(0, 0x70) == 8);
    CHECK(fb.reg(0, 0x78) == 1);
    CHECK(fb.reg(0, 0x80) == 0x18000000);
    CHECK(fb.reg(0, 0x84) == 0x18046500);
    CHECK(fb.reg(0, 0x90) == 960);
    CHECK(fb.info(0).active_framebuf == 1);
}

TEST("HID pad reports fill the shared page ring", hid_pad_report)
{
    fake_clock_value = 100;
    HidSharedPage hid(fake_clock);
    HidSharedPage::Report report;
    report.buttons = HidSharedPage::key_a | HidSharedPage::key_start;
    report.circle_x = 40;
    report.circle_y = -20;
    hid.push_report(report);

    std::vector<u8> data(hid.bytes(), hid.bytes() + hid.size());
    CHECK(read_u32_at(data, 0x1C) == (HidSharedPage::key_a | HidSharedPage::key_start));
    CHECK(read_u32_at(data, 0x10) == 0); // entry 0 was the last updated
    // Entry 0 at 0x28: held, pressed, released, circle x, circle y.
    CHECK(read_u32_at(data, 0x28) == (HidSharedPage::key_a | HidSharedPage::key_start));
    CHECK(read_u32_at(data, 0x2C) == (HidSharedPage::key_a | HidSharedPage::key_start));
    CHECK(read_u32_at(data, 0x30) == 0);
    std::int16_t x = 0;
    std::memcpy(&x, data.data() + 0x34, 2);
    std::int16_t y = 0;
    std::memcpy(&y, data.data() + 0x36, 2);
    CHECK(x == 40);
    CHECK(y == -20);
}

TEST("pressed and released deltas track transitions", hid_deltas)
{
    fake_clock_value = 1;
    HidSharedPage hid(fake_clock);
    HidSharedPage::Report first;
    first.buttons = HidSharedPage::key_b;
    hid.push_report(first);
    HidSharedPage::Report second;
    second.buttons = HidSharedPage::key_x;
    hid.push_report(second);

    std::vector<u8> data(hid.bytes(), hid.bytes() + hid.size());
    // Entry 1 at 0x38.
    CHECK(read_u32_at(data, 0x38) == HidSharedPage::key_x);
    CHECK(read_u32_at(data, 0x3C) == HidSharedPage::key_x);          // pressed
    CHECK(read_u32_at(data, 0x40) == HidSharedPage::key_b);          // released
}

TEST("touch entries follow the validity convention", hid_touch_entry)
{
    fake_clock_value = 5;
    HidSharedPage hid(fake_clock);
    HidSharedPage::Report report;
    report.touch = true;
    report.touch_x = 120;
    report.touch_y = 80;
    hid.push_report(report);

    std::vector<u8> data(hid.bytes(), hid.bytes() + hid.size());
    // Touch entry 0 at 0xA8 + 0x20 = 0xC8.
    u16 x = 0;
    std::memcpy(&x, data.data() + 0xC8, 2);
    u16 y = 0;
    std::memcpy(&y, data.data() + 0xCA, 2);
    CHECK(x == 120);
    CHECK(y == 80);
    CHECK(read_u32_at(data, 0xCC) == 0); // 0 = valid contact

    HidSharedPage::Report release;
    hid.push_report(release);
    std::vector<u8> after(hid.bytes(), hid.bytes() + hid.size());
    CHECK(read_u32_at(after, 0xD4) == 0xFFFFFFFFu); // no contact
}

TEST("guest writes to the HID page are dropped", hid_read_only)
{
    HidSharedPage hid;
    CHECK(!hid.write32(0x1C, 0xFFFFFFFF));
    std::vector<u8> data(hid.bytes(), hid.bytes() + hid.size());
    CHECK(read_u32_at(data, 0x1C) == 0);
}

TEST("timers follow the virtual clock and reload on overflow",
     timer_clock_and_overflow)
{
    fake_clock_value = 0;
    TimerDevice timer(fake_clock);
    // Timer 0: reload 0xFFF0, prescaler 1:1 (bits 0-2 = 0), enabled.
    CHECK(timer.write16(0x02, 0xFFF0));
    CHECK(timer.write16(0x04, 0x80));
    CHECK(timer.enabled(0));

    fake_clock_value = 8; // 0xFFF0 + 8 = 0xFFF8, no overflow
    timer.sync();
    CHECK(timer.counter(0) == 0xFFF8);
    CHECK(timer.overflow_count(0) == 0);

    fake_clock_value = 20; // crosses 0x10000 -> reload 0xFFF0 + 4
    timer.sync();
    CHECK(timer.counter(0) == 0xFFF4);
    CHECK(timer.overflow_count(0) == 1);

    // Disabled timers freeze.
    CHECK(timer.write16(0x04, 0x00));
    fake_clock_value = 100;
    timer.sync();
    CHECK(timer.counter(0) == 0xFFF4);
}
