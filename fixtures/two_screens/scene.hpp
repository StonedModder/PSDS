#pragma once

#include "protocol.hpp"

class TwoScreens final : public debug::Application {
    std::string rgb = std::string(debug::image_bytes, 0);
    int x = 160, y = 120;
    unsigned accent = 0;
    debug::Metrics stats;
    void audio(bool active);
    void draw(std::uint64_t frame);
public:
    TwoScreens() { draw(0); }
    void tick(std::uint64_t frame, debug::Input input) override;
    debug::Metrics metrics() const override { return stats; }
    std::string_view pixels() const override { return rgb; }
};