/*
 * PSDS GamePad pairing and status model - host tests.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Compile-time contract with the Python reference (ps5-3ds/pad/):
 *
 *     tests/native/test_pad_status.cpp
 *     + ps5-baseline/native/pad_status.cpp
 *     + ps5-baseline/native/wup_transport.cpp (decoded input reports only)
 *
 * Pins the pairing flow (start -> show code -> confirm token -> remember),
 * every failure (expired, denied, replayed confirm, rotated/forgotten token,
 * cross-app token, over the pad limit), the per-pad records and snapshots
 * fed from a decoded wup 'I' input report, and the exact pixels of the shared
 * status chip. The HMAC token vector is computed by pad/transport.py
 * issue_token() over a pad-local secret — there is no global secret to pin.
 * Build and run with `make -C tests/native -f Makefile.padstatus`.
 */

#include "pad_status.hpp"
#include "wup_transport.hpp"

#include <cctype>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace
{
using namespace psds::pad_status;

int failures = 0;
int checks = 0;
int tests = 0;
const char *current = "";

void begin(const char *name)
{
    current = name;
    ++tests;
}

void fail(const char *file, int line, const char *expr)
{
    ++failures;
    std::printf("FAIL %s (%s:%d): %s\n", current, file, line, expr);
}

void fail_value(const char *file, int line, const char *expr, long long got, long long want)
{
    ++failures;
    std::printf("FAIL %s (%s:%d): %s got %lld want %lld\n", current, file, line, expr, got, want);
}

void fail_text(const char *file, int line, const char *expr, const char *got, const char *want)
{
    ++failures;
    std::printf("FAIL %s (%s:%d): %s got \"%s\" want \"%s\"\n", current, file, line, expr, got,
                want);
}

#define CHECK(expr)                                                                                \
    do                                                                                             \
    {                                                                                              \
        ++checks;                                                                                  \
        if (!(expr))                                                                               \
            fail(__FILE__, __LINE__, #expr);                                                       \
    } while (false)

#define CHECK_INT(got, want)                                                                       \
    do                                                                                             \
    {                                                                                              \
        ++checks;                                                                                  \
        const long long check_got = static_cast<long long>(got);                                   \
        const long long check_want = static_cast<long long>(want);                                 \
        if (check_got != check_want)                                                               \
            fail_value(__FILE__, __LINE__, #got " == " #want, check_got, check_want);              \
    } while (false)

#define CHECK_STR(got, want)                                                                       \
    do                                                                                             \
    {                                                                                              \
        ++checks;                                                                                  \
        const char *check_got = (got);                                                             \
        const char *check_want = (want);                                                           \
        if (std::strcmp(check_got, check_want) != 0)                                               \
            fail_text(__FILE__, __LINE__, #got " == " #want, check_got, check_want);               \
    } while (false)

// --- fixtures ---------------------------------------------------------------
// pad/transport.py issue_token(): hmac.new(device_secret,
//     f"{app_id}\0{pad_id}\0{code}", sha256).hexdigest() with
// device_secret = bytes(range(32)). This is the token the reference mints.
const char *kReferenceToken =
    "f747a77277b4f4adf8c04b5b944de45ed54fb5b80e30f4239473e5c8dc1989be";

std::uint8_t g_secret[32] = {0};
bool g_seeded = false;

const std::uint8_t *secret32()
{
    if (!g_seeded)
    {
        for (int i = 0; i < 32; i++)
            g_secret[i] = static_cast<std::uint8_t>(i);
        g_seeded = true;
    }
    return g_secret;
}

void feed_input(PadStatus &model, const char *id, const std::uint8_t *packet,
                std::uint64_t now_ms)
{
    const int center[4] = {0, 0, 0, 0};
    psds::pad::Input in;
    CHECK(psds::pad::decode_input(packet, 136, 854, 480, center, in));
    CHECK(model.note_input(id, in.battery, in.charging, now_ms) == Status::ok);
}

bool is_six_digits(const char *text)
{
    for (int i = 0; i < kCodeLen; i++)
        if (!std::isdigit(static_cast<unsigned char>(text[i])))
            return false;
    return text[kCodeLen] == '\0';
}

bool is_hex64(const char *text)
{
    for (int i = 0; i < kTokenHexLen; i++)
        if (!std::isxdigit(static_cast<unsigned char>(text[i])))
            return false;
    return text[kTokenHexLen] == '\0';
}

// --- fixed strings ----------------------------------------------------------

void test_status_strings_match_reference()
{
    begin("status_str words match pad.errors");
    CHECK_STR(status_str(Status::ok), "ok");
    CHECK_STR(status_str(Status::invalid), "invalid");
    CHECK_STR(status_str(Status::not_found), "not_found");
    CHECK_STR(status_str(Status::busy), "busy");
    CHECK_STR(status_str(Status::denied), "denied");
    CHECK_STR(status_str(Status::expired), "expired");
    CHECK_STR(status_str(Status::incompatible), "incompatible");
    CHECK_STR(status_str(Status::io), "io");
    CHECK_STR(status_str(Status::closed), "closed");
    CHECK_STR(status_str(Status::no_memory), "no_memory");
    CHECK_STR(status_str(Status::already), "already");
    CHECK_STR(status_str(Status::cancelled), "cancelled");
}

void test_state_labels()
{
    begin("state_label words are render-ready");
    CHECK_STR(state_label(PairState::none), "NO PAD");
    CHECK_STR(state_label(PairState::waiting_for_code), "ENTER CODE");
    CHECK_STR(state_label(PairState::confirming), "CHECKING");
    CHECK_STR(state_label(PairState::paired), "PAIRED");
    CHECK_STR(state_label(PairState::expired), "EXPIRED");
    CHECK_STR(state_label(PairState::denied), "DENIED");
}

// --- pairing state machine --------------------------------------------------

void test_pairing_happy_path()
{
    begin("pairing happy path: start -> show code -> confirm -> remember");
    PadStatus model("demo.app");
    CHECK(model.valid());
    CHECK_STR(model.app_id(), "demo.app");
    CHECK(model.note_pad("pad-a", "GamePad", secret32(), 1000) == Status::ok);
    CHECK(model.state("pad-a") == PairState::none);

    CHECK(model.begin_with_code("pad-a", 1000, "123456") == Status::ok);
    CHECK(model.state("pad-a") == PairState::waiting_for_code);
    CHECK_STR(model.code(), "123456"); // the digits shown on the console

    CHECK(model.confirm("123456", 1500) == Status::ok);
    CHECK(model.state("pad-a") == PairState::confirming);
    CHECK(is_hex64(model.token()));
    CHECK(model.remembered("pad-a") == false);

    CHECK(model.remember("pad-a", model.token()) == Status::ok);
    CHECK(model.state("pad-a") == PairState::paired);
    CHECK(model.remembered("pad-a"));
    CHECK(model.use_token("pad-a", model.token()) == Status::ok);
    CHECK(model.remember("pad-a", model.token()) == Status::already);

    const Snapshot snap = model.snapshot("pad-a", 1500);
    CHECK(snap.is_connected);
    CHECK_INT(snap.state, static_cast<int>(PairState::paired));
    CHECK_STR(snap.state_label, "PAIRED");
    CHECK_STR(snap.label, "GamePad");
}

void test_begin_generates_six_digit_code()
{
    begin("begin() mints a 6-digit code and confirms with it");
    PadStatus model("demo.app");
    CHECK(model.note_pad("pad-a", "GamePad", secret32(), 0) == Status::ok);
    CHECK(model.begin("pad-a", 0) == Status::ok);
    CHECK(is_six_digits(model.code()));
    CHECK(model.confirm(model.code(), 10) == Status::ok);
    CHECK(is_hex64(model.token()));
    // A fresh challenge gets fresh digits.
    CHECK(model.begin("pad-a", 20) == Status::ok);
    CHECK(is_six_digits(model.code()));
}

void test_token_matches_python_reference()
{
    begin("token is HMAC-SHA256(secret, app\\0pad\\0code) as in pad/transport.py");
    PadStatus model("demo.app");
    CHECK(model.note_pad("pad-a", "GamePad", secret32(), 0) == Status::ok);
    CHECK(model.begin_with_code("pad-a", 0, "123456") == Status::ok);
    CHECK(model.confirm("123456", 0) == Status::ok);
    CHECK_STR(model.token(), kReferenceToken);
}

void test_wrong_code_denied_retry_allowed()
{
    begin("wrong code is denied, no token, retry stays open until deadline");
    PadStatus model("demo.app");
    CHECK(model.note_pad("pad-a", "GamePad", secret32(), 0) == Status::ok);
    CHECK(model.begin_with_code("pad-a", 0, "123456") == Status::ok);
    CHECK(model.confirm("000000", 100) == Status::denied);
    CHECK_STR(model.token(), "");
    CHECK(model.state("pad-a") == PairState::denied);
    // The reference keeps the challenge usable after a wrong code.
    CHECK(model.confirm("123456", 200) == Status::ok);
    CHECK(is_hex64(model.token()));
}

void test_expired_challenge_denies()
{
    begin("expired challenge denies and consumes itself");
    PadStatus model("demo.app");
    CHECK(model.note_pad("pad-a", "GamePad", secret32(), 0) == Status::ok);
    CHECK(model.begin_with_code("pad-a", 0, "123456") == Status::ok);
    const std::uint64_t after = kPairingTimeoutMs + 1;
    CHECK(model.confirm("123456", after) == Status::expired);
    CHECK_STR(model.token(), "");
    CHECK(model.state("pad-a") == PairState::expired);
    // The challenge is single-use: the correct code arrives too late.
    CHECK(model.confirm("123456", after + 1) == Status::invalid);
}

void test_poll_flips_expired_without_confirm()
{
    begin("poll() expires a stale challenge for the screens");
    PadStatus model("demo.app");
    CHECK(model.note_pad("pad-a", "GamePad", secret32(), 0) == Status::ok);
    CHECK(model.begin_with_code("pad-a", 0, "123456") == Status::ok);
    CHECK(model.poll(kPairingTimeoutMs) == Status::ok); // still inside the window
    CHECK(model.state("pad-a") == PairState::waiting_for_code);
    CHECK(model.poll(kPairingTimeoutMs + 1) == Status::expired);
    CHECK(model.state("pad-a") == PairState::expired);
    CHECK_STR(model.code(), "");
}

void test_replayed_confirm_mints_no_second_token()
{
    begin("replayed confirm is invalid and mints nothing");
    PadStatus model("demo.app");
    CHECK(model.note_pad("pad-a", "GamePad", secret32(), 0) == Status::ok);
    CHECK(model.begin_with_code("pad-a", 0, "123456") == Status::ok);
    CHECK(model.confirm("123456", 10) == Status::ok);
    const std::string first = model.token();
    CHECK(model.confirm("123456", 20) == Status::invalid); // replay
    CHECK(model.confirm(model.code(), 30) == Status::invalid);
    CHECK_STR(model.token(), first.c_str());
}

void test_rotated_token_denied()
{
    begin("re-pairing rotates the token; the replayed one is denied");
    PadStatus model("demo.app");
    CHECK(model.note_pad("pad-a", "GamePad", secret32(), 0) == Status::ok);
    CHECK(model.begin_with_code("pad-a", 0, "123456") == Status::ok);
    CHECK(model.confirm("123456", 0) == Status::ok);
    const std::string old_token = model.token();
    CHECK(model.remember("pad-a", old_token.c_str()) == Status::ok);

    CHECK(model.begin_with_code("pad-a", 100, "654321") == Status::ok);
    CHECK(model.confirm("654321", 100) == Status::ok);
    const std::string new_token = model.token();
    CHECK(old_token != new_token);
    CHECK(model.remember("pad-a", new_token.c_str()) == Status::ok);
    CHECK(model.use_token("pad-a", old_token.c_str()) == Status::denied);
    CHECK(model.use_token("pad-a", new_token.c_str()) == Status::ok);
}

void test_forgotten_token_denied()
{
    begin("forget revokes; the replayed token is denied afterwards");
    PadStatus model("demo.app");
    CHECK(model.note_pad("pad-a", "GamePad", secret32(), 0) == Status::ok);
    CHECK(model.begin_with_code("pad-a", 0, "123456") == Status::ok);
    CHECK(model.confirm("123456", 0) == Status::ok);
    const std::string token = model.token();
    CHECK(model.remember("pad-a", token.c_str()) == Status::ok);
    CHECK(model.forget("pad-a") == Status::ok);
    CHECK(model.state("pad-a") == PairState::none);
    CHECK(model.use_token("pad-a", token.c_str()) == Status::denied);
    CHECK(model.forget("pad-a") == Status::not_found);
}

void test_cross_app_tokens_denied()
{
    begin("tokens do not cross apps");
    PadStatus app_a("app.a");
    PadStatus app_b("app.b");
    CHECK(app_a.note_pad("pad-a", "GamePad", secret32(), 0) == Status::ok);
    CHECK(app_b.note_pad("pad-a", "GamePad", secret32(), 0) == Status::ok);
    CHECK(app_a.begin_with_code("pad-a", 0, "123456") == Status::ok);
    CHECK(app_a.confirm("123456", 0) == Status::ok);
    const std::string token_a = app_a.token();
    CHECK(app_a.remember("pad-a", token_a.c_str()) == Status::ok);
    CHECK(app_a.use_token("pad-a", token_a.c_str()) == Status::ok);

    // app.b never paired this pad: app.a's token must not open it, remembered
    // or not.
    CHECK(app_b.use_token("pad-a", token_a.c_str()) == Status::denied);
    CHECK(app_b.begin_with_code("pad-a", 0, "123456") == Status::ok);
    CHECK(app_b.confirm("123456", 0) == Status::ok);
    const std::string token_b = app_b.token();
    CHECK(token_a != token_b); // HMAC binds app_id; no shared global secret
    CHECK(app_b.remember("pad-a", token_b.c_str()) == Status::ok);
    CHECK(app_b.use_token("pad-a", token_b.c_str()) == Status::ok);
    CHECK(app_a.use_token("pad-a", token_b.c_str()) == Status::denied);
}

void test_pad_limit_refused()
{
    begin("over the pad limit (4) is refused as busy");
    PadStatus model("demo.app");
    for (int i = 0; i < kMaxPads; i++)
    {
        char id[8] = "pad-0";
        id[4] = static_cast<char>('0' + i);
        char code[7] = "00000";
        code[5] = static_cast<char>('0' + i);
        CHECK(model.note_pad(id, "GamePad", secret32(), 0) == Status::ok);
        CHECK(model.begin_with_code(id, 0, code) == Status::ok);
        CHECK(model.confirm(code, 0) == Status::ok);
        CHECK(model.remember(id, model.token()) == Status::ok);
    }
    CHECK(model.pad_count() == kMaxPads);

    // A fifth pad can be discovered but neither paired nor remembered.
    CHECK(model.note_pad("pad-9", "GamePad", secret32(), 0) == Status::ok);
    CHECK(model.begin_with_code("pad-9", 0, "999999") == Status::busy);
    CHECK_STR(model.code(), "");
    CHECK(model.state("pad-9") == PairState::none);
    CHECK(model.remember("pad-9", kReferenceToken) == Status::busy);

    // Re-pairing an already-remembered pad stays allowed at the cap.
    CHECK(model.begin_with_code("pad-0", 0, "000001") == Status::ok);
    CHECK(model.confirm("000001", 0) == Status::ok);
    CHECK(model.remember("pad-0", model.token()) == Status::ok);
}

void test_flow_argument_validation()
{
    begin("flow rejects bad arguments without changing state");
    PadStatus model("demo.app");
    CHECK(model.note_pad("pad-a", "GamePad", secret32(), 0) == Status::ok);
    CHECK(model.begin_with_code("pad-missing", 0, "123456") == Status::not_found);
    CHECK(model.begin_with_code("pad-a", 0, "12345") == Status::invalid);   // 5 digits
    CHECK(model.begin_with_code("pad-a", 0, "12345a") == Status::invalid);  // not digits
    CHECK(model.begin_with_code("pad-a", 0, nullptr) == Status::invalid);
    CHECK(model.begin_with_code("", 0, "123456") == Status::invalid);
    CHECK(model.confirm("123456", 0) == Status::invalid); // no live challenge
    CHECK(model.begin_with_code("pad-a", 0, "123456") == Status::ok);
    CHECK(model.confirm("12345", 0) == Status::invalid);   // malformed code
    CHECK(model.confirm(nullptr, 0) == Status::invalid);
    CHECK(model.state("pad-a") == PairState::waiting_for_code); // still live
    CHECK(model.confirm("123456", 0) == Status::ok);

    CHECK(model.use_token("pad-missing", kReferenceToken) == Status::not_found);
    CHECK(model.use_token("pad-a", "not-a-token") == Status::denied);
    CHECK(model.remember("pad-a", "xyz") == Status::invalid);
    CHECK(model.note_pad(nullptr, "x", secret32(), 0) == Status::invalid);
    CHECK(model.note_pad("pad-b", "x", nullptr, 0) == Status::invalid);
    CHECK(model.note_input("pad-missing", 50, false, 0) == Status::not_found);
}

void test_cancel_clears_challenge()
{
    begin("cancel drops the challenge; confirm is invalid after");
    PadStatus model("demo.app");
    CHECK(model.note_pad("pad-a", "GamePad", secret32(), 0) == Status::ok);
    CHECK(model.begin_with_code("pad-a", 0, "123456") == Status::ok);
    model.cancel();
    CHECK_STR(model.code(), "");
    CHECK(model.state("pad-a") == PairState::none);
    CHECK(model.confirm("123456", 0) == Status::invalid);
    CHECK_STR(model.token(), "");
}

void test_no_secrets_in_snapshot_or_error_strings()
{
    begin("snapshots and error strings never carry code/token/secret");
    PadStatus model("demo.app");
    CHECK(model.note_pad("pad-a", "GamePad", secret32(), 0) == Status::ok);
    CHECK(model.begin_with_code("pad-a", 0, "123456") == Status::ok);
    const std::string code = model.code(); // shown on the console, then consumed
    CHECK(model.confirm("123456", 0) == Status::ok);
    const std::string token = model.token();
    CHECK(model.remember("pad-a", token.c_str()) == Status::ok);

    const Snapshot snap = model.snapshot("pad-a", 10);
    const std::string label = snap.label;
    const std::string state_text = snap.state_label;
    CHECK(label.find(code) == std::string::npos);
    CHECK(label.find(token) == std::string::npos);
    CHECK(state_text.find(code) == std::string::npos);
    CHECK(state_text.find(token) == std::string::npos);
    CHECK_STR(snap.label, "GamePad");

    for (int s = 0; s <= 11; s++)
    {
        const std::string word = status_str(static_cast<Status>(s));
        CHECK(word.find(code) == std::string::npos);
        CHECK(word.find(token) == std::string::npos);
    }
    for (int s = 0; s <= 5; s++)
    {
        const std::string word = state_label(static_cast<PairState>(s));
        CHECK(word.find(code) == std::string::npos);
        CHECK(word.find(token) == std::string::npos);
    }
}

// --- per-pad records and snapshots ------------------------------------------

void test_pad_records_fields()
{
    begin("per-pad records: id, name, battery, charging, last seen");
    PadStatus model("demo.app");
    CHECK(model.note_pad("pad-a", "GamePad", secret32(), 1000) == Status::ok);
    CHECK(model.note_pad("pad-b", "Second", secret32(), 1200) == Status::ok);
    CHECK_INT(model.pad_count(), 2);
    const PadRecord &first = model.pad(0);
    CHECK_STR(first.id, "pad-a");
    CHECK_STR(first.name, "GamePad");
    CHECK_INT(first.battery, -1);
    CHECK(!first.charging);
    CHECK_INT(first.last_seen_ms, 1000);
    CHECK_INT(model.pad(1).last_seen_ms, 1200);

    CHECK(model.note_input("pad-a", 77, true, 1500) == Status::ok);
    CHECK_INT(model.pad(0).battery, 77);
    CHECK(model.pad(0).charging);
    CHECK_INT(model.pad(0).last_seen_ms, 1500);

    // Refreshing a known pad keeps the record and updates last-seen.
    CHECK(model.note_pad("pad-a", "GamePad", secret32(), 1600) == Status::ok);
    CHECK_INT(model.pad_count(), 2);
    CHECK_INT(model.pad(0).last_seen_ms, 1600);

    // Names are truncated to the reference's PSDS_PAD_NAME_MAX.
    CHECK(model.note_pad("pad-c", "012345678901234567890123456789", secret32(), 0) == Status::ok);
    CHECK_INT(std::strlen(model.pad(2).name), 24);
}

void test_snapshot_from_decoded_input_report()
{
    begin("snapshot values come from a decoded wup input report");
    PadStatus model("demo.app");
    CHECK(model.note_pad("pad-a", "GamePad", secret32(), 0) == Status::ok);

    // Report A: raw battery 147, no charge bit -> 50 per cent.
    std::uint8_t packet[136] = {0};
    packet[0] = 'I';
    packet[8 + 5] = 147;
    feed_input(model, "pad-a", packet, 1000);
    Snapshot snap = model.snapshot("pad-a", 1000);
    CHECK_INT(snap.battery_per_cent, 50);
    CHECK(!snap.charging);
    CHECK(snap.is_connected);

    // Report B: charge bit set (plugged + charging), raw battery 158 -> the
    // 12-unit charge offset makes it 45 per cent (wup_transport.cpp math).
    packet[8 + 4] = 0x41;
    packet[8 + 5] = 158;
    feed_input(model, "pad-a", packet, 2000);
    snap = model.snapshot("pad-a", 2000);
    CHECK_INT(snap.battery_per_cent, 45);
    CHECK(snap.charging);

    // Report C: raw battery 0 -> unknown.
    packet[8 + 4] = 0x00;
    packet[8 + 5] = 0;
    feed_input(model, "pad-a", packet, 3000);
    snap = model.snapshot("pad-a", 3000);
    CHECK_INT(snap.battery_per_cent, -1);

    // Values are clamped to the 0..100 contract range.
    CHECK(model.note_input("pad-a", 250, false, 3100) == Status::ok);
    CHECK_INT(model.snapshot("pad-a", 3100).battery_per_cent, 100);
    CHECK(model.note_input("pad-a", -9, false, 3200) == Status::ok);
    CHECK_INT(model.snapshot("pad-a", 3200).battery_per_cent, -1);
}

void test_snapshot_connectivity_window()
{
    begin("is_connected tracks the last-seen window");
    PadStatus model("demo.app");
    CHECK(model.note_pad("pad-a", "GamePad", secret32(), 1000) == Status::ok);
    CHECK(model.snapshot("pad-a", 1000).is_connected);
    CHECK(model.snapshot("pad-a", 1000 + kConnectedAfterMs).is_connected);
    CHECK(!model.snapshot("pad-a", 1000 + kConnectedAfterMs + 1).is_connected);
    // A report revives it; a slightly behind clock is not "gone".
    CHECK(model.note_input("pad-a", 80, false, 5000) == Status::ok);
    CHECK(model.snapshot("pad-a", 5001).is_connected);
    CHECK(model.snapshot("pad-a", 4999).is_connected);
}

void test_snapshot_defaults_for_unknown_pad()
{
    begin("unknown pads snapshot to a safe default");
    PadStatus model("demo.app");
    const Snapshot snap = model.snapshot("pad-ghost", 0);
    CHECK(!snap.is_connected);
    CHECK_INT(snap.battery_per_cent, -1);
    CHECK(!snap.charging);
    CHECK_INT(snap.state, static_cast<int>(PairState::none));
    CHECK_STR(snap.state_label, "NO PAD");
    CHECK_STR(snap.label, "");
}

// --- status chip drawing ----------------------------------------------------

constexpr int kBufW = 320;
constexpr int kBufH = 80;
const Pixel kSentinel = pack(1, 2, 3);

std::vector<Pixel> make_frame()
{
    return std::vector<Pixel>(static_cast<std::size_t>(kBufW) * kBufH, kSentinel);
}

Pixel at(const std::vector<Pixel> &frame, int x, int y)
{
    return frame[static_cast<std::size_t>(y) * kBufW + x];
}

// Independent copies of the expected 5x7 glyph rows (the drawing helper must
// match these pixels exactly).
const char *kGlyph1[7] = {"..#..", ".##..", "..#..", "..#..", "..#..", "..#..", ".###."};
const char *kGlyph2[7] = {".###.", "#...#", "....#", "...#.", "..#..", ".#...", "#####"};
const char *kGlyphDash[7] = {".....", ".....", ".....", "#####", ".....", ".....", "....."};
const char *kGlyphP[7] = {"####.", "#...#", "#...#", "####.", "#....", "#....", "#...."};
const char *kDotFilled[7] = {"..#..", ".###.", "#####", ".###.", "..#..", ".....", "....."};
const char *kDotRim[7] = {"..#..", ".#.#.", "#...#", ".#.#.", "..#..", ".....", "....."};

void expect_glyph(const std::vector<Pixel> &frame, int x, int y, const char *rows[7], Pixel colour)
{
    for (int row = 0; row < 7; row++)
        for (int col = 0; col < 5; col++)
        {
            const Pixel want = rows[row][col] == '#' ? colour : kChipBackground;
            ++checks;
            const Pixel got = at(frame, x + col, y + row);
            if (got != want)
                fail_value(__FILE__, __LINE__, "glyph pixel", static_cast<long long>(got),
                           static_cast<long long>(want));
        }
}

void test_chip_background_and_no_spill()
{
    begin("chip draws its rectangle only and clips at the frame");
    std::vector<Pixel> frame = make_frame();
    Snapshot snap{};
    snap.state = PairState::paired;
    snap.is_connected = true;
    snap.battery_per_cent = 50;
    std::memcpy(snap.label, "PAD 1", 6);
    draw_chip(frame.data(), kBufW, kBufH, 10, 10, snap, 1);

    bool inside = true;
    bool outside = true;
    for (int y = 0; y < kBufH; y++)
        for (int x = 0; x < kBufW; x++)
        {
            const bool in_rect = x >= 10 && x < 10 + kChipWidth && y >= 10 && y < 10 + kChipHeight;
            if (in_rect && at(frame, x, y) == kSentinel)
                inside = false;
            if (!in_rect && at(frame, x, y) != kSentinel)
                outside = false;
        }
    CHECK(inside);  // every chip pixel was painted (background at worst)
    CHECK(outside); // nothing leaked outside the chip rectangle

    // A chip that hangs off the frame is clipped, never wrapped.
    std::vector<Pixel> clipped = make_frame();
    draw_chip(clipped.data(), kBufW, kBufH, kBufW - 4, kBufH - 2, snap, 1);
    CHECK(at(clipped, 0, 0) == kSentinel);
    CHECK(at(clipped, kBufW - 1, kBufH - 1) == kChipBackground);
    CHECK(at(clipped, 0, kBufH - 1) == kSentinel);
}

void test_chip_dot_states()
{
    begin("the status dot carries the pair state and connectivity");
    struct Case
    {
        PairState state;
        Pixel colour;
    };
    const Case cases[] = {
        {PairState::none, kChipDotNone},
        {PairState::waiting_for_code, kChipDotActive},
        {PairState::confirming, kChipDotActive},
        {PairState::paired, kChipDotPaired},
        {PairState::expired, kChipDotFailed},
        {PairState::denied, kChipDotFailed},
    };
    for (const Case &one : cases)
    {
        Snapshot snap{};
        snap.state = one.state;
        snap.is_connected = true;
        std::vector<Pixel> frame = make_frame();
        draw_chip(frame.data(), kBufW, kBufH, 0, 0, snap, 1);
        expect_glyph(frame, kChipDotX, kChipDotY, kDotFilled, one.colour);

        // Disconnected pads show a hollow dot.
        snap.is_connected = false;
        frame = make_frame();
        draw_chip(frame.data(), kBufW, kBufH, 0, 0, snap, 1);
        expect_glyph(frame, kChipDotX, kChipDotY, kDotRim, one.colour);
        CHECK(at(frame, kChipDotX + 2, kChipDotY + 2) == kChipBackground);
    }
}

void test_chip_battery_glyph_and_fill()
{
    begin("battery glyph: shell, fill width, charging colour");
    Snapshot snap{};
    snap.state = PairState::paired;
    snap.is_connected = true;
    snap.battery_per_cent = 50;
    std::vector<Pixel> frame = make_frame();
    draw_chip(frame.data(), kBufW, kBufH, 0, 0, snap, 1);

    // Shell: outline and nub.
    for (int col = 0; col < 13; col++)
    {
        CHECK(at(frame, kChipBatteryX + col, kChipBatteryY) == kChipShell);
        CHECK(at(frame, kChipBatteryX + col, kChipBatteryY + 6) == kChipShell);
    }
    for (int row = 0; row < 7; row++)
    {
        CHECK(at(frame, kChipBatteryX, kChipBatteryY + row) == kChipShell);
        CHECK(at(frame, kChipBatteryX + 12, kChipBatteryY + row) == kChipShell);
    }
    CHECK(at(frame, kChipBatteryX + 13, kChipBatteryY + 2) == kChipShell);
    CHECK(at(frame, kChipBatteryX + 14, kChipBatteryY + 4) == kChipShell);

    // 50 per cent of the 11-pixel interior fills 6 pixels.
    for (int col = 1; col <= 6; col++)
        CHECK(at(frame, kChipBatteryX + col, kChipBatteryY + 3) == kChipFill);
    for (int col = 7; col <= 11; col++)
        CHECK(at(frame, kChipBatteryX + col, kChipBatteryY + 3) == kChipBackground);

    // Charging fills green; unknown leaves the shell empty; 100 fills it.
    snap.charging = true;
    frame = make_frame();
    draw_chip(frame.data(), kBufW, kBufH, 0, 0, snap, 1);
    CHECK(at(frame, kChipBatteryX + 1, kChipBatteryY + 1) == kChipFillCharging);

    snap.charging = false;
    snap.battery_per_cent = -1;
    frame = make_frame();
    draw_chip(frame.data(), kBufW, kBufH, 0, 0, snap, 1);
    for (int row = 1; row <= 5; row++)
        for (int col = 1; col <= 11; col++)
            CHECK(at(frame, kChipBatteryX + col, kChipBatteryY + row) == kChipBackground);

    snap.battery_per_cent = 100;
    frame = make_frame();
    draw_chip(frame.data(), kBufW, kBufH, 0, 0, snap, 1);
    for (int row = 1; row <= 5; row++)
        for (int col = 1; col <= 11; col++)
            CHECK(at(frame, kChipBatteryX + col, kChipBatteryY + row) == kChipFill);
}

void test_chip_percent_glyphs()
{
    begin("per cent digits are the expected 5x7 pixels");
    Snapshot snap{};
    snap.state = PairState::paired;
    snap.is_connected = true;
    snap.battery_per_cent = 12;
    std::vector<Pixel> frame = make_frame();
    draw_chip(frame.data(), kBufW, kBufH, 0, 0, snap, 1);
    expect_glyph(frame, kChipPercentX, kChipPercentY, kGlyph1, kChipText);
    expect_glyph(frame, kChipPercentX + 6, kChipPercentY, kGlyph2, kChipText);

    // Unknown battery renders "--%".
    snap.battery_per_cent = -1;
    frame = make_frame();
    draw_chip(frame.data(), kBufW, kBufH, 0, 0, snap, 1);
    expect_glyph(frame, kChipPercentX, kChipPercentY, kGlyphDash, kChipText);
    expect_glyph(frame, kChipPercentX + 6, kChipPercentY, kGlyphDash, kChipText);
}

void test_chip_label_text()
{
    begin("label text draws and truncates to the chip");
    Snapshot snap{};
    snap.state = PairState::paired;
    snap.is_connected = true;
    snap.battery_per_cent = 100;
    std::memcpy(snap.label, "PAD 1", 6);
    std::vector<Pixel> frame = make_frame();
    draw_chip(frame.data(), kBufW, kBufH, 0, 0, snap, 1);
    expect_glyph(frame, kChipLabelX, kChipLabelY, kGlyphP, kChipText);

    // A 24-character name stops at kChipLabelChars glyphs.
    for (int i = 0; i < 24; i++)
        snap.label[i] = static_cast<char>('A' + i);
    snap.label[24] = '\0';
    frame = make_frame();
    draw_chip(frame.data(), kBufW, kBufH, 0, 0, snap, 1);
    CHECK(at(frame, kChipLabelX + 10 * 6, kChipLabelY) == kChipBackground);
    CHECK(at(frame, kChipLabelX + 10 * 6, kChipLabelY + 6) == kChipBackground);
    CHECK(at(frame, kChipLabelX + 9 * 6 + 4, kChipLabelY) != kChipBackground); // 10th glyph drew
}

void test_chip_scale_doubles_geometry()
{
    begin("scale 2 doubles the chip pixel-for-pixel");
    Snapshot snap{};
    snap.state = PairState::paired;
    snap.is_connected = true;
    snap.battery_per_cent = 100;
    std::memcpy(snap.label, "PAD 1", 6);
    std::vector<Pixel> frame = make_frame();
    draw_chip(frame.data(), kBufW, kBufH, 2, 2, snap, 2);

    // Chip rectangle scales; the pixel past the edge is untouched.
    CHECK(at(frame, 2 + 2 * kChipWidth - 1, 2 + 2 * kChipHeight - 1) == kChipBackground);
    CHECK(at(frame, 2 + 2 * kChipWidth, 2) == kSentinel);
    CHECK(at(frame, 2, 2 + 2 * kChipHeight) == kSentinel);

    // The 'P' glyph is drawn as 2x2 blocks of the same art.
    for (int row = 0; row < 7; row++)
        for (int col = 0; col < 5; col++)
        {
            const Pixel want = kGlyphP[row][col] == '#' ? kChipText : kChipBackground;
            for (int dy = 0; dy < 2; dy++)
                for (int dx = 0; dx < 2; dx++)
                {
                    ++checks;
                    const Pixel got = at(frame, 2 + (kChipLabelX + col) * 2 + dx,
                                         2 + (kChipLabelY + row) * 2 + dy);
                    if (got != want)
                        fail_value(__FILE__, __LINE__, "scaled glyph pixel",
                                   static_cast<long long>(got), static_cast<long long>(want));
                }
        }

    // The dot centre block is a 2x2 patch of the state colour.
    CHECK(at(frame, 2 + (kChipDotX + 2) * 2, 2 + (kChipDotY + 2) * 2) == kChipDotPaired);
    CHECK(at(frame, 2 + (kChipDotX + 2) * 2 + 1, 2 + (kChipDotY + 2) * 2 + 1) == kChipDotPaired);
}
} // namespace

int main()
{
    test_status_strings_match_reference();
    test_state_labels();
    test_pairing_happy_path();
    test_begin_generates_six_digit_code();
    test_token_matches_python_reference();
    test_wrong_code_denied_retry_allowed();
    test_expired_challenge_denies();
    test_poll_flips_expired_without_confirm();
    test_replayed_confirm_mints_no_second_token();
    test_rotated_token_denied();
    test_forgotten_token_denied();
    test_cross_app_tokens_denied();
    test_pad_limit_refused();
    test_flow_argument_validation();
    test_cancel_clears_challenge();
    test_no_secrets_in_snapshot_or_error_strings();
    test_pad_records_fields();
    test_snapshot_from_decoded_input_report();
    test_snapshot_connectivity_window();
    test_snapshot_defaults_for_unknown_pad();
    test_chip_background_and_no_spill();
    test_chip_dot_states();
    test_chip_battery_glyph_and_fill();
    test_chip_percent_glyphs();
    test_chip_label_text();
    test_chip_scale_doubles_geometry();

    std::printf("%d tests, %d checks, %d failures\n", tests, checks, failures);
    return failures == 0 ? 0 : 1;
}
