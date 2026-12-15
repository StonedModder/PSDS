/*
 * ps5-3ds - host proof of the GamePad video packet path.
 * Copyright (C) 2026 BlackBearReloaded
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Compiles the exact logic from <ps5-baseline>/native/wup_video.cpp (and the
 * wire primitives in wup_transport.cpp it builds on) and pins:
 *   - 'V' packet framing against known vectors (frame 5, offset 1400,
 *     total 2800: the same vectors tests/pad/test_transport_wup.py checks),
 *   - resend handling from 'N' requests, including 0xffff = whole frame,
 *   - the raw/test-pattern encoder behind the Encoder seam,
 *   - PadStatus populated from a decoded input report.
 *
 * `make -C tests/native -f Makefile.padscreen run`.
 */
#include "wup_video.hpp"

#include <cstdio>
#include <cstring>
#include <vector>

namespace
{
using namespace psds::video;

int failures = 0;
int current = 0;
const char *current_name = "";

void fail(const char *what, int line)
{
    std::printf("not ok %d - %s (%s:%d): %s\n", current, current_name, __FILE__, line, what);
    failures++;
}

#define CHECK(expr)                                                                            \
    do                                                                                         \
    {                                                                                          \
        if (!(expr))                                                                           \
            fail(#expr, __LINE__);                                                             \
    } while (0)

using Test = void (*)();

void run(const char *name, Test test)
{
    ++current;
    current_name = name;
    const int before = failures;
    test();
    if (failures == before)
        std::printf("ok %d - %s\n", current, name);
}

// A deterministic stand-in for x264: exactly `total` bytes of pattern.
class FakeEncoder final : public Encoder
{
  public:
    int total = 2800;
    std::uint8_t fill = 0xA5;
    int calls = 0;

    int encode(const std::uint8_t * /*rgb*/, bool /*keyframe*/, std::uint8_t *out,
               int capacity) override
    {
        calls++;
        if (capacity < total)
            return -1;
        for (int i = 0; i < total; i++)
            out[i] = std::uint8_t(fill + i);
        return total;
    }
};

// Two retained frames is enough for most tests.
struct Rig
{
    FakeEncoder encoder;
    std::vector<std::uint8_t> store[2];
    FrameSlot slots[2];
    VideoSession session;

    explicit Rig(int slot_count = 2, int slot_capacity = 64 * 1024)
        : session(encoder, slots, slot_count)
    {
        for (int i = 0; i < 2; i++)
        {
            store[i] = std::vector<std::uint8_t>(std::size_t(slot_capacity), 0);
            slots[i] = FrameSlot{store[i].data(), slot_capacity};
        }
    }
};

bool same_packet(const Packet &a, const Packet &b)
{
    return a.size == b.size && std::memcmp(a.bytes, b.bytes, std::size_t(a.size)) == 0;
}

// One 136-byte 'I' packet built the way the pad sends it (same layout as
// tests/native/test_wup_transport.cpp).
void input_packet(std::uint8_t *out, std::uint8_t battery, std::uint8_t power_flags)
{
    std::memset(out, 0, 136);
    out[0] = 'I';
    for (int i = 0; i < 4; i++)
    {
        out[8 + 6 + 2 * i] = 0x00;
        out[8 + 7 + 2 * i] = 0x08; // sticks at rest
    }
    out[8 + 4] = power_flags;
    out[8 + 5] = battery;
}

// ---------------------------------------------------------------------------

void test_video_packets_carry_their_offsets()
{
    Rig rig;
    Packet out[8];
    static std::uint8_t rgb[kFrameBytes] = {0};
    // Frames 0..4 are pushed and dropped; the sixth push is frame 5.
    for (int i = 0; i < 5; i++)
        CHECK(rig.session.push_frame(rgb, false, out, 8) == 2);
    CHECK(rig.session.push_frame(rgb, true, out, 8) == 2);
    CHECK(rig.session.last_frame() == 5);
    CHECK(rig.session.frames_pushed() == 6);

    // First slice: header then 1400 bytes.
    CHECK(out[0].size == 16 + psds::pad::VIDEO_PAYLOAD);
    CHECK(out[0].bytes[0] == 'V');
    CHECK(out[0].bytes[1] == 1);
    CHECK(out[0].bytes[2] == 0 && out[0].bytes[3] == 0);
    CHECK(out[0].frame() == 5);
    CHECK(out[0].offset() == 0);
    CHECK(out[0].total() == 2800);
    CHECK(out[0].payload_size() == psds::pad::VIDEO_PAYLOAD);

    // Second slice: the same frame, 1400 bytes further in. Byte-exact golden:
    // offset 1400 is 0x578 little-endian, total 2800 is 0xAF0.
    CHECK(out[1].bytes[0] == 'V' && out[1].bytes[1] == 1);
    CHECK(out[1].frame() == 5);
    CHECK(out[1].offset() == 1400);
    CHECK(out[1].bytes[8] == 0x78 && out[1].bytes[9] == 0x05);
    CHECK(out[1].bytes[12] == 0xF0 && out[1].bytes[13] == 0x0A);
    CHECK(out[1].total() == 2800);
    CHECK(out[1].payload_size() == psds::pad::VIDEO_PAYLOAD);

    // The slices are the encoder's bytes, cut at 1400.
    CHECK(out[0].payload()[0] == 0xA5);
    CHECK(out[0].payload()[psds::pad::VIDEO_PAYLOAD - 1] == std::uint8_t(0xA5 + 1399));
    CHECK(out[1].payload()[0] == std::uint8_t(0xA5 + 1400));
    CHECK(out[1].payload()[psds::pad::VIDEO_PAYLOAD - 1] == std::uint8_t(0xA5 + 2799));
}

void test_tail_slice_is_short()
{
    Rig rig;
    rig.encoder.total = 2900;
    Packet out[8];
    static std::uint8_t rgb[kFrameBytes] = {0};
    CHECK(rig.session.push_frame(rgb, false, out, 8) == 3);
    CHECK(out[0].offset() == 0 && out[0].size == 16 + psds::pad::VIDEO_PAYLOAD);
    CHECK(out[1].offset() == 1400 && out[1].size == 16 + psds::pad::VIDEO_PAYLOAD);
    CHECK(out[2].offset() == 2800);
    CHECK(out[2].payload_size() == 100);
    CHECK(out[2].size == 16 + 100);
    for (int i = 0; i < 3; i++)
        CHECK(out[i].total() == 2900);
}

void test_keyframe_flag_rides_byte_one()
{
    Rig rig;
    Packet out[8];
    static std::uint8_t rgb[kFrameBytes] = {0};
    CHECK(rig.session.push_frame(rgb, false, out, 8) == 2);
    CHECK(out[0].bytes[1] == 0 && !out[0].keyframe());
    CHECK(rig.session.push_frame(rgb, true, out, 8) == 2);
    CHECK(out[0].bytes[1] == 1 && out[0].keyframe());
}

void test_resend_reemits_a_missing_packet()
{
    Rig rig;
    Packet original[8];
    static std::uint8_t rgb[kFrameBytes] = {0};
    CHECK(rig.session.push_frame(rgb, true, original, 8) == 2);

    psds::pad::Resend want{0, 1};
    Packet out[8];
    CHECK(rig.session.handle_resend(&want, 1, out, 8) == 1);
    CHECK(same_packet(out[0], original[1]));

    // A nonsense index for a two-packet frame is skipped, not invented.
    psds::pad::Resend beyond{0, 2};
    CHECK(rig.session.handle_resend(&beyond, 1, out, 8) == 0);

    // A frame that was never sent is skipped too.
    psds::pad::Resend unknown{99, 0xffff};
    CHECK(rig.session.handle_resend(&unknown, 1, out, 8) == 0);
}

void test_whole_frame_resend_uses_0xffff()
{
    Rig rig;
    Packet original[8];
    static std::uint8_t rgb[kFrameBytes] = {0};
    CHECK(rig.session.push_frame(rgb, true, original, 8) == 2);

    psds::pad::Resend want{0, 0xffff};
    Packet out[8];
    CHECK(rig.session.handle_resend(&want, 1, out, 8) == 2);
    CHECK(same_packet(out[0], original[0]));
    CHECK(same_packet(out[1], original[1]));

    // Even one entry at a time only takes what fits; the pad re-asks.
    CHECK(rig.session.handle_resend(&want, 1, out, 1) == 1);
}

void test_resend_datagrams_parse_like_the_reference()
{
    Rig rig;
    static std::uint8_t rgb[kFrameBytes] = {0};
    Packet original[8];
    CHECK(rig.session.push_frame(rgb, true, original, 8) == 2);

    // 'N' with two entries: (frame 0, packet 1) and (frame 0, whole frame).
    std::uint8_t request[4 + 16] = {0};
    request[0] = 'N';
    request[1] = 2;
    request[4 + 0] = 0;                  // frame 0
    request[4 + 4] = 1;                  // packet 1
    request[4 + 8] = 0;                  // frame 0
    request[4 + 12] = 0xFF;              // packet 0xffff = whole frame
    request[4 + 13] = 0xFF;
    Packet out[8];
    CHECK(rig.session.handle_resend(request, int(sizeof(request)), out, 8) == 3);
    CHECK(same_packet(out[0], original[1]));
    CHECK(same_packet(out[1], original[0]));
    CHECK(same_packet(out[2], original[1]));

    // Malformed datagrams are refused outright.
    CHECK(rig.session.handle_resend(request, 2, out, 8) == -1); // short for two entries
    request[0] = 'X';
    CHECK(rig.session.handle_resend(request, int(sizeof(request)), out, 8) == -1);
}

void test_frames_age_out_of_the_resend_window()
{
    Rig rig(2); // two slots: only the last two frames survive
    static std::uint8_t rgb[kFrameBytes] = {0};
    Packet out[8];
    for (int i = 0; i < 3; i++)
        CHECK(rig.session.push_frame(rgb, true, out, 8) == 2);
    CHECK(rig.session.retained_frames() == 2);

    psds::pad::Resend old{0, 0xffff};
    CHECK(rig.session.handle_resend(&old, 1, out, 8) == 0); // frame 0 aged out
    psds::pad::Resend kept{2, 0xffff};
    CHECK(rig.session.handle_resend(&kept, 1, out, 8) == 2);

    CHECK(rig.session.push_frame(rgb, true, out, 8) == 2); // frame 3
    CHECK(rig.session.handle_resend(&kept, 1, out, 8) == 2);   // frame 2 is still in
    psds::pad::Resend gone{1, 0xffff};
    CHECK(rig.session.handle_resend(&gone, 1, out, 8) == 0);   // frame 1 aged out
    psds::pad::Resend newest{3, 0};
    CHECK(rig.session.handle_resend(&newest, 1, out, 8) == 1);
}

void test_raw_encoder_and_test_pattern()
{
    std::vector<std::uint8_t> a(kFrameBytes), b(kFrameBytes), c(kFrameBytes), out(kFrameBytes);
    fill_test_pattern(a.data(), 0);
    fill_test_pattern(b.data(), 0);
    fill_test_pattern(c.data(), 1);
    CHECK(std::memcmp(a.data(), b.data(), a.size()) == 0); // deterministic
    CHECK(std::memcmp(a.data(), c.data(), a.size()) != 0); // changes per frame

    RawEncoder encoder;
    CHECK(encoder.encode(a.data(), true, out.data(), int(out.size())) == kFrameBytes);
    CHECK(std::memcmp(a.data(), out.data(), a.size()) == 0); // raw passes through
    CHECK(encoder.encode(a.data(), true, out.data(), kFrameBytes - 1) == -1);
}

void test_status_comes_from_a_decoded_input_report()
{
    std::uint8_t packet[136];
    psds::pad::Input report;
    const int zeroes[4] = {0, 0, 0, 0};

    input_packet(packet, 150, 0);
    CHECK(psds::pad::decode_input(packet, 136, psds::pad::WUP_WIDTH, psds::pad::WUP_HEIGHT,
                                  zeroes, report));
    PadStatus status = status_from_input(report);
    CHECK(status.connected);
    CHECK(status.battery == 63); // 150 raw -> 63 per cent
    CHECK(!status.charging);

    input_packet(packet, 150, 0x40); // charging: the raw shifts down 12
    CHECK(psds::pad::decode_input(packet, 136, psds::pad::WUP_WIDTH, psds::pad::WUP_HEIGHT,
                                  zeroes, report));
    status = status_from_input(report);
    CHECK(status.connected);
    CHECK(status.battery == 9);
    CHECK(status.charging);

    input_packet(packet, 0, 0); // the pad reports no battery at all
    CHECK(psds::pad::decode_input(packet, 136, psds::pad::WUP_WIDTH, psds::pad::WUP_HEIGHT,
                                  zeroes, report));
    CHECK(status_from_input(report).battery == -1);

    // The session carries it for the shell to draw.
    Rig rig;
    CHECK(!rig.session.status().connected);
    CHECK(rig.session.status().battery == -1);
    input_packet(packet, 150, 0x40);
    CHECK(psds::pad::decode_input(packet, 136, psds::pad::WUP_WIDTH, psds::pad::WUP_HEIGHT,
                                  zeroes, report));
    rig.session.note_input(report);
    CHECK(rig.session.status().connected);
    CHECK(rig.session.status().battery == 9);
    CHECK(rig.session.status().charging);
    rig.session.note_disconnected();
    CHECK(!rig.session.status().connected);
    CHECK(rig.session.status().battery == -1);
    CHECK(!rig.session.status().charging);
}
} // namespace

int main()
{
    run("video packets carry their offsets", test_video_packets_carry_their_offsets);
    run("tail slice is short", test_tail_slice_is_short);
    run("keyframe flag rides byte one", test_keyframe_flag_rides_byte_one);
    run("resend re-emits a missing packet", test_resend_reemits_a_missing_packet);
    run("whole frame resend uses 0xffff", test_whole_frame_resend_uses_0xffff);
    run("resend datagrams parse like the reference", test_resend_datagrams_parse_like_the_reference);
    run("frames age out of the resend window", test_frames_age_out_of_the_resend_window);
    run("raw encoder and test pattern", test_raw_encoder_and_test_pattern);
    run("status comes from a decoded input report", test_status_comes_from_a_decoded_input_report);
    if (failures != 0)
    {
        std::printf("# %d checks failed\n", failures);
        return 1;
    }
    std::printf("# all %d tests passed\n", current);
    return 0;
}
