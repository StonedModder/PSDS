#include "scene.hpp"

#include <algorithm>
#include <array>
#include <cstdlib>

namespace {
using Color = std::array<unsigned char, 3>;
struct Surface {
    char *data;
    int width;
    void rect(int x, int y, int w, int h, Color color) {
        for (int row = std::max(0, y); row < std::min(240, y+h); ++row) {
            for (int col = std::max(0, x); col < std::min(width, x+w); ++col) {
                auto dest = data + (row * width + col) * 3;
                std::copy(color.begin(), color.end(), dest);
            }
        }
    }
};
} // namespace

void TwoScreens::tick(std::uint64_t frame, debug::Input input) {
    accent = 0;
    if (input.touch) {
        x = input.x;
        y = input.y;
        accent = 1;
    } else if (input.active()) {
        if (input.button == "LEFT") x = (x + 318) % 320;
        if (input.button == "RIGHT") x = (x + 2) % 320;
        if (input.button == "UP") y = (y + 238) % 240;
        if (input.button == "DOWN") y = (y + 2) % 240;
        accent = 2 + input.button.front() + 17 * input.button.size();
    }
    audio(input.active());
    draw(frame);
}

// 48 kHz stereo diagnostic triangles, 480 Hz left and 750 Hz right.
// No audio device: meter the generated block, not host playback.
void TwoScreens::audio(bool active) {
    struct Pair { std::int16_t l, r; };
    std::array<Pair, 800> block;
    for (auto &sample : block) {
        int left = static_cast<int>(stats.audio_frames % 100);
        int right = static_cast<int>(stats.audio_frames % 64);
        sample.l = (std::abs(left - 50) - 25) * (active ? 800 : 400);
        sample.r = (std::abs(right - 32) - 16) * 500;
        ++stats.audio_frames;
    }
    stats.peak_l = stats.peak_r = 0;
    for (auto sample : block) {
        stats.peak_l = std::max(stats.peak_l, std::abs(sample.l));
        stats.peak_r = std::max(stats.peak_r, std::abs(sample.r));
    }
}

void TwoScreens::draw(std::uint64_t frame) {
    using namespace std::chrono;
    auto start = steady_clock::now();
    Surface sky{rgb.data(), 400}, map{rgb.data() + 400*240*3, 320};
    Color glow{static_cast<unsigned char>(70 + accent), 216, 248};
    constexpr Color gold{255, 225, 96};
    // Drifting star field and a beacon steered from the map below.
    for (int i = 0; i < 24; ++i)
        sky.rect(0, i*10, 400, 10, {12, 22, static_cast<unsigned char>(40 + i*3)});
    for (int i = 0; i < 90; ++i)
        sky.rect((i*137 + frame) % 400, i*i*13 % 239, 2, 2, {154, 180, 220});
    for (int i = -10; i <= 10; ++i) {
        int radius = 10 - std::abs(i);
        sky.rect(x*5/4 - radius, y+i, 2*radius+1, 1, glow);
    }
    sky.rect(x*5/4 - 2, y-2, 5, 5, gold);

    map.rect(0, 0, 320, 240, {8, 42, 51});
    for (int i = 0; i < 320; i += 20) map.rect(i, 0, 1, 240, {17, 76, 82});
    for (int j = 0; j < 240; j += 20) map.rect(0, j, 320, 1, {17, 76, 82});
    map.rect(frame % 320, 0, 2, 240, {23, 135, 126});
    map.rect(0, y, 320, 1, glow);
    map.rect(x, 0, 1, 240, glow);
    map.rect(x-3, y-3, 7, 7, gold);
    stats.render_us = duration_cast<microseconds>(steady_clock::now() - start).count();
}
