/*
 * ps5-3ds - host proof of the GamePad second-screen composition.
 * Copyright (C) 2026 BlackBearReloaded
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Compiles the exact logic from <ps5-baseline>/native/pad_screen.cpp and pins
 * what the 854x480 pad frame shows:
 *   - the empty state: background, PSDS wordmark, placeholder box, the
 *     "No game selected" message and the bottom touch-hint strip,
 *   - the selected state: art contain-fit into its box (nearest neighbour,
 *     letterboxed), the large centred title, and the same chrome,
 *   - nothing is ever drawn outside the left/right margins of the content,
 *   - the frame follows the Selection struct alone: same state, same pixels.
 *
 * `make -C tests/native -f Makefile.padscreen run`.
 */
#include "pad_screen.hpp"

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace
{
using namespace psds::padscreen;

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

using Frame = std::vector<std::uint8_t>;

Frame new_frame()
{
    return Frame(kFrameBytes, 0);
}

Colour at(const Frame &frame, int x, int y)
{
    const std::uint8_t *pixel =
        frame.data() + (std::size_t(y) * kWidth + std::size_t(x)) * kBytesPerPixel;
    return Colour{pixel[0], pixel[1], pixel[2]};
}

bool same(Colour a, Colour b)
{
    return a.r == b.r && a.g == b.g && a.b == b.b;
}

// How many pixels of `colour` sit in [x0,x1) x [y0,y1), and their x span.
struct Span
{
    int count = 0;
    int min_x = 0;
    int max_x = 0;
};

Span scan(const Frame &frame, Colour colour, int x0, int y0, int x1, int y1)
{
    Span span;
    for (int y = y0; y < y1; y++)
        for (int x = x0; x < x1; x++)
            if (same(at(frame, x, y), colour))
            {
                if (span.count == 0)
                    span.min_x = x;
                span.max_x = x;
                span.count++;
            }
    return span;
}

bool margins_hold(const Frame &frame)
{
    for (int y = 0; y < kHintStripY; y++)
        for (int x = 0; x < kMargin; x++)
        {
            if (!same(at(frame, x, y), kColourBackground))
                return false;
            if (!same(at(frame, kWidth - 1 - x, y), kColourBackground))
                return false;
        }
    return true;
}

// ---------------------------------------------------------------------------

void test_empty_state_draws_chrome_and_message()
{
    Selection state; // has_game false, no title, no art
    Frame frame = new_frame();
    render(state, frame.data());

    CHECK(same(at(frame, 0, 0), kColourBackground));
    CHECK(same(at(frame, kWidth - 1, kHeight - 1), kColourStrip));

    // The touch-hint strip: rule on top, hints inside.
    CHECK(same(at(frame, 400, kHintStripY), kColourStripRule));
    CHECK(same(at(frame, 400, kHintStripY + 1), kColourStripRule));
    CHECK(same(at(frame, 400, kHintStripY + kHintRuleHeight), kColourStrip));
    const Span tap = scan(frame, kColourHintTap, 0, kHintStripY + kHintRuleHeight, kWidth, kHeight);
    const Span hold =
        scan(frame, kColourHintHold, 0, kHintStripY + kHintRuleHeight, kWidth, kHeight);
    CHECK(tap.count > 0);
    CHECK(tap.min_x == kHintTapX);
    CHECK(tap.max_x < kHintTapX + text_width(kHintTapText, kHintScale) + kHintScale);
    CHECK(hold.count > 0);
    CHECK(hold.max_x == kHintHoldRight - 1); // "hold to open" hugs the right edge

    // The small PSDS wordmark, and only there.
    const Span mark =
        scan(frame, kColourWordmark, 0, kWordmarkY, kWidth, kWordmarkY + 7 * kWordmarkScale);
    CHECK(mark.count > 0);
    CHECK(mark.min_x == kWordmarkX);
    CHECK(mark.max_x < kWordmarkX + text_width(kWordmarkText, kWordmarkScale) + kWordmarkScale);

    // The empty message replaces the title, centred at scale 3.
    const Span message = scan(frame, kColourEmpty, 0, kTitleY, kWidth, kHeight);
    CHECK(message.count > 0);
    CHECK(message.min_x == (kWidth - text_width(kEmptyMessage, 3)) / 2);
    CHECK(message.max_x < kWidth - kMargin);

    // The art box falls back to the bordered placeholder.
    CHECK(same(at(frame, kArtX + 60, kArtY), kColourPlaceholder));
    CHECK(same(at(frame, kArtX, kArtY + 60), kColourPlaceholder));
    CHECK(same(at(frame, kArtX + 60, kArtY + 60), kColourPlaceholderFill));

    CHECK(margins_hold(frame));
}

void test_selected_state_scales_art_and_title()
{
    // 4x4 art with one distinct colour per cell.
    std::vector<std::uint32_t> pixels(16);
    for (int j = 0; j < 4; j++)
        for (int i = 0; i < 4; i++)
            pixels[std::size_t(j) * 4 + i] =
                0xFF000000u | (std::uint32_t(40 + 20 * j) << 16) | (std::uint32_t(200 - 30 * i) << 8) |
                std::uint32_t(10 + 60 * i);

    Selection state;
    state.has_game = true;
    state.title = "Zelda";
    state.art = Art{4, 4, pixels.data()};

    Frame frame = new_frame();
    render(state, frame.data());

    // Every cell lands at its centre: nearest-neighbour mapping is pinned.
    for (int j = 0; j < 4; j++)
        for (int i = 0; i < 4; i++)
        {
            const std::uint32_t pixel = pixels[std::size_t(j) * 4 + i];
            const Colour want{std::uint8_t(pixel), std::uint8_t(pixel >> 8),
                              std::uint8_t(pixel >> 16)};
            const int x = kArtX + (2 * i + 1) * kArtW / 8;
            const int y = kArtY + (2 * j + 1) * kArtH / 8;
            CHECK(same(at(frame, x, y), want));
        }

    // Outside the art box is untouched background.
    CHECK(same(at(frame, kArtX - 1, kArtY + kArtH / 2), kColourBackground));
    CHECK(same(at(frame, kArtX + kArtW, kArtY + kArtH / 2), kColourBackground));

    // The title is large (kTitleScale), centred, and nothing else is.
    const Span title =
        scan(frame, kColourTitle, 0, kTitleY, kWidth, kTitleY + 7 * kTitleScale);
    const int width = text_width("Zelda", kTitleScale);
    CHECK(title.count > 0);
    CHECK(title.min_x == (kWidth - width) / 2);
    CHECK(title.max_x == (kWidth - width) / 2 + width - 1);

    // The empty message must not appear once a game is selected.
    CHECK(scan(frame, kColourEmpty, 0, kTitleY, kWidth, kHeight).count == 0);

    CHECK(margins_hold(frame));
}

void test_art_letterboxes_and_pillarboxes()
{
    std::vector<std::uint32_t> wide(4, 0xFFFF00FFu); // 4x1, solid magenta
    Selection state;
    state.has_game = true;
    state.title = "W";
    state.art = Art{4, 1, wide.data()};
    Frame frame = new_frame();
    render(state, frame.data());

    // 4:1 in a square box: 320 wide, 80 tall, centred vertically at +120.
    CHECK(same(at(frame, kArtX + 160, kArtY + 118), kColourBackground));
    CHECK(same(at(frame, kArtX + 160, kArtY + 120), Colour{255, 0, 255}));
    CHECK(same(at(frame, kArtX + 160, kArtY + 199), Colour{255, 0, 255}));
    CHECK(same(at(frame, kArtX + 160, kArtY + 201), kColourBackground));

    std::vector<std::uint32_t> tall(4, 0xFF00FF00u); // 1x4, solid green
    state.art = Art{1, 4, tall.data()};
    frame = new_frame();
    render(state, frame.data());

    // 1:4 in a square box: 80 wide, 320 tall, centred horizontally at +120.
    CHECK(same(at(frame, kArtX + 118, kArtY + 160), kColourBackground));
    CHECK(same(at(frame, kArtX + 120, kArtY + 160), Colour{0, 255, 0}));
    CHECK(same(at(frame, kArtX + 199, kArtY + 160), Colour{0, 255, 0}));
    CHECK(same(at(frame, kArtX + 201, kArtY + 160), kColourBackground));
}

void test_long_titles_shrink_and_truncate_inside_the_margins()
{
    Selection state;
    state.has_game = true;
    Frame frame = new_frame();

    std::string wide(40, 'X'); // needs to shrink below kTitleScale
    state.title = wide.c_str();
    render(state, frame.data());
    CHECK(scan(frame, kColourTitle, 0, kTitleY, kWidth, kHeight).count > 0);
    CHECK(margins_hold(frame));

    std::string absurd(200, 'X'); // even scale 1 cannot fit: ellipsis
    state.title = absurd.c_str();
    frame = new_frame();
    render(state, frame.data());
    CHECK(scan(frame, kColourTitle, 0, kTitleY, kWidth, kHeight).count > 0);
    CHECK(margins_hold(frame));
}

void test_frame_follows_the_selection_struct()
{
    Frame empty = new_frame();
    render(Selection{}, empty.data());

    Selection zelda;
    zelda.has_game = true;
    zelda.title = "Zelda";
    Frame a = new_frame();
    Frame b = new_frame();
    render(zelda, a.data());
    render(zelda, b.data());

    CHECK(std::memcmp(a.data(), b.data(), kFrameBytes) == 0); // pure composition
    CHECK(std::memcmp(a.data(), empty.data(), kFrameBytes) != 0);

    // Selected but nothing to show: no empty message, just placeholder art.
    Selection blank;
    blank.has_game = true;
    blank.title = "";
    Frame frame = new_frame();
    render(blank, frame.data());
    CHECK(scan(frame, kColourEmpty, 0, kTitleY, kWidth, kHeight).count == 0);
    CHECK(same(at(frame, kArtX + 60, kArtY + 60), kColourPlaceholderFill));
}

void test_text_metrics()
{
    CHECK(text_width("", 2) == 0);
    CHECK(text_width("A", 1) == 5);
    CHECK(text_width("AB", 1) == 11);
    CHECK(text_width("PSDS", 2) == 46);
    CHECK(text_width("i", 3) == 15);
}
} // namespace

int main()
{
    run("empty state draws chrome, message and hints", test_empty_state_draws_chrome_and_message);
    run("selected state scales art and title", test_selected_state_scales_art_and_title);
    run("art letterboxes and pillarboxes", test_art_letterboxes_and_pillarboxes);
    run("long titles shrink and truncate inside the margins",
        test_long_titles_shrink_and_truncate_inside_the_margins);
    run("frame follows the selection struct", test_frame_follows_the_selection_struct);
    run("text metrics", test_text_metrics);
    if (failures != 0)
    {
        std::printf("# %d checks failed\n", failures);
        return 1;
    }
    std::printf("# all %d tests passed\n", current);
    return 0;
}
