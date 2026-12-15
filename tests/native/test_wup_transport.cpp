// Behavioural contract for the GamePad transport, shared with the Python
// reference: every vector here also appears in tests/pad/test_transport_wup.py.
// Part of psds. SPDX-License-Identifier: GPL-3.0-or-later
//
// Standalone: clang++ -std=c++20 -I<checkout>/native test_wup_transport.cpp \
//             <checkout>/native/wup_transport.cpp -o test_wup_transport

#include "wup_transport.hpp"

#include <cstdio>
#include <cstring>

using namespace psds::pad;

namespace
{
int failures = 0;
int zeroes[4] = {0, 0, 0, 0};

void check(bool ok, const char *what)
{
    if (!ok)
    {
        std::printf("FAIL %s\n", what);
        failures++;
    }
}

void put16(std::uint8_t *out, std::uint16_t value)
{
    out[0] = std::uint8_t(value);
    out[1] = std::uint8_t(value >> 8);
}

// One 136-byte 'I' packet, built the way the pad sends it.
int input_packet(std::uint8_t *out, std::uint16_t buttons = 0, std::uint8_t side = 0,
                 int stick_value = STICK_CENTER, std::uint8_t battery = 150,
                 std::uint8_t power_flags = 0, std::uint8_t flags = 0,
                 int touches = 0, std::uint16_t touch_x = 0, std::uint16_t touch_y = 0)
{
    std::memset(out, 0, 136);
    out[0] = 'I';
    out[1] = flags;
    out[8 + 2] = std::uint8_t(buttons >> 8);
    out[8 + 3] = std::uint8_t(buttons);
    out[8 + 4] = power_flags;
    out[8 + 5] = battery;
    for (int i = 0; i < 4; i++)
        put16(out + 8 + 6 + 2 * i, std::uint16_t(stick_value));
    out[8 + 0x50] = side;
    for (int i = 0; i < touches && i < 10; i++)
    {
        put16(out + 8 + 36 + 4 * i, touch_x);
        put16(out + 8 + 38 + 4 * i, touch_y);
    }
    return 136;
}

void test_buttons_and_side()
{
    std::uint8_t packet[136];
    Input in;

    input_packet(packet, 0b1010'0101'0101'1111);
    check(decode_input(packet, 136, WUP_WIDTH, WUP_HEIGHT, zeroes, in), "decode buttons");
    check(in.buttons == (0b1010'0101'0101'1111 & ~1), "SYNC bit dropped, rest kept");

    input_packet(packet, 0, 0xE0);
    int center[4] = {0, 0, 0, 0};
    decode_input(packet, 136, WUP_WIDTH, WUP_HEIGHT, center, in);
    check((in.buttons & 0xFF) == 0, "side bits stay out of the low word");
    check(in.side == 0xE0, "side byte kept (L3/R3/TV)");
}

void test_sticks()
{
    std::uint8_t packet[136];
    Input in;
    int center[4] = {0, 0, 0, 0};

    input_packet(packet, 0, 0, STICK_CENTER + 0x100);
    decode_input(packet, 136, WUP_WIDTH, WUP_HEIGHT, center, in);
    check(in.lx == 0x100 && in.ly == 0x100, "sticks read from 0x800");

    // Rest offsets are learned at connect, so a pad sitting 0x40 high reads 0.
    std::memset(packet, 0, sizeof(packet));
    input_packet(packet, 0, 0, STICK_CENTER + 0x40);
    Input raw;
    decode_input(packet, 136, WUP_WIDTH, WUP_HEIGHT, center, raw);
    int learned[4];
    for (int i = 0; i < 4; i++)
    {
        const int value = (raw.report[6 + 2 * i] | (raw.report[7 + 2 * i] << 8)) - STICK_CENTER;
        learned[i] = value > -STICK_CALM && value < STICK_CALM ? value : 0;
    }
    decode_input(packet, 136, WUP_WIDTH, WUP_HEIGHT, learned, in);
    check(in.lx == 0 && in.ry == 0, "rest offset subtracted");
}

void test_touch()
{
    std::uint8_t packet[136];
    Input in;
    int center[4] = {0, 0, 0, 0};

    // Validity needs bit 15 on both axes.
    input_packet(packet, 0, 0, STICK_CENTER, 150, 0, 0, 1, 0x8001, 0x1234);
    decode_input(packet, 136, WUP_WIDTH, WUP_HEIGHT, center, in);
    check(!in.touched, "x valid alone is not a touch");

    input_packet(packet, 0, 0, STICK_CENTER, 150, 0, 0, 1,
                 std::uint16_t(TOUCH_X_MIN | TOUCH_VALID), std::uint16_t(TOUCH_Y_MAX | TOUCH_VALID));
    decode_input(packet, 136, WUP_WIDTH, WUP_HEIGHT, center, in);
    check(in.touched && in.tx == 0 && in.ty == 0, "raw top-left maps to 0,0");

    input_packet(packet, 0, 0, STICK_CENTER, 150, 0, 0, 1,
                 std::uint16_t(TOUCH_X_MAX | TOUCH_VALID), std::uint16_t(TOUCH_Y_MIN | TOUCH_VALID));
    decode_input(packet, 136, WUP_WIDTH, WUP_HEIGHT, center, in);
    check(in.tx == WUP_WIDTH - 1 && in.ty == WUP_HEIGHT - 1, "raw bottom-right maps to the far corner");
}

void test_battery()
{
    std::uint8_t packet[136];
    Input in;
    int center[4] = {0, 0, 0, 0};
    const int raw[4] = {0, 136, 158, 147};
    const int want[4] = {-1, 0, 100, 50};
    for (int i = 0; i < 4; i++)
    {
        input_packet(packet, 0, 0, STICK_CENTER, std::uint8_t(raw[i]));
        decode_input(packet, 136, WUP_WIDTH, WUP_HEIGHT, center, in);
        check(in.battery == want[i], "battery scale");
    }

    input_packet(packet, 0, 0, STICK_CENTER, 150, 0x40);
    decode_input(packet, 136, WUP_WIDTH, WUP_HEIGHT, center, in);
    check(in.charging && in.battery == 9, "charging readings come down by twelve");
}

void test_flags()
{
    std::uint8_t packet[136];
    Input in;
    int center[4] = {0, 0, 0, 0};
    input_packet(packet, 0, 0, STICK_CENTER, 150, 0, 0b1011);
    decode_input(packet, 136, WUP_WIDTH, WUP_HEIGHT, center, in);
    check(in.keyframe && in.frames_waiting == 5, "keyframe and frames waiting");
}

void test_resend()
{
    std::uint8_t packet[4 + 16] = {'N', 2, 0, 0};
    packet[4 + 0] = 7;              // frame 7
    packet[8 + 0] = 3;              // packet 3
    packet[4 + 8] = 8;              // frame 8
    packet[8 + 8] = 0xFF;           // packet 0xffff: the whole frame
    packet[8 + 9] = 0xFF;
    Resend out[4];
    const int got = decode_resend(packet, sizeof(packet), out, 4);
    check(got == 2, "both resend entries read");
    check(out[0].frame == 7 && out[0].packet == 3, "entry one");
    check(out[1].frame == 8 && out[1].packet == 0xFFFF, "0xffff asks for the whole frame");
    check(decode_resend(packet, 6, out, 4) == -1, "short resend rejected");
}

void test_hello()
{
    std::uint8_t hello[32];
    build_hello(hello, "PSDS", 1, 3, 0);
    check(hello[0] == 'H' && hello[1] == 3, "hello tag");
    check(hello[2] == 1, "want bits");
    check(hello[3] == 3, "backlight");
    check(std::memcmp(hello + 8, "PSDS", 4) == 0 && hello[12] == 0, "name at offset eight");
}

void test_video_packet()
{
    std::uint8_t data[100];
    std::memset(data, 0xAA, sizeof(data));
    std::uint8_t packet[16 + VIDEO_PAYLOAD];
    const int length = build_video_packet(packet, 5, 1400, 2800, data, sizeof(data), true);
    check(length == 16 + 100, "video packet length");
    check(packet[0] == 'V' && packet[1] == 1, "video tag and keyframe");
    check(packet[4] == 5 && packet[5] == 0, "frame little-endian");
    check(packet[8] == 0x78 && packet[9] == 0x05, "offset 1400 little-endian");
    check(packet[12] == 0xF0 && packet[13] == 0x0A, "total 2800 little-endian");
    check(packet[16] == 0xAA && packet[16 + 99] == 0xAA, "payload follows the header");
}

void test_rejects_other_packets()
{
    std::uint8_t packet[136] = {'V', 0};
    Input in;
    check(!decode_input(packet, 136, WUP_WIDTH, WUP_HEIGHT, zeroes, in), "a video packet is not input");
    check(!decode_input(packet, 32, WUP_WIDTH, WUP_HEIGHT, nullptr, in), "short packet rejected");
}
} // namespace

int main()
{
    test_buttons_and_side();
    test_sticks();
    test_touch();
    test_battery();
    test_flags();
    test_resend();
    test_hello();
    test_video_packet();
    test_rejects_other_packets();
    if (failures == 0)
        std::printf("ok all vectors match the Python reference\n");
    return failures == 0 ? 0 : 1;
}
