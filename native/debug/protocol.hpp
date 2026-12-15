#pragma once

#include <chrono>
#include <cstdint>
#include <deque>
#include <string>
#include <string_view>

namespace debug {
constexpr unsigned line_limit = 96; // includes LF
struct Input {
    std::string_view button;
    unsigned x = 0, y = 0;
    bool touch = false;
    bool active() const { return touch || !button.empty(); }
};

constexpr unsigned image_bytes = (400 + 320) * 240 * 3;

struct Metrics {
    std::uint64_t audio_frames = 0, render_us = 0;
    int peak_l = 0, peak_r = 0;
};

// Called synchronously on the app thread. Input is valid for this tick only.
struct Application {
    virtual ~Application() = default;
    virtual void tick(std::uint64_t frame, Input input) = 0;
    virtual Metrics metrics() const = 0;
    virtual std::string_view pixels() const = 0;
};

class Session {
    Application &app;
    void advance(std::uint64_t count, Input input = {});
    std::uint64_t frame = 0, actions = 0;
    struct Event { std::uint64_t frame; const char *code; };
    std::deque<Event> history;
    void record(std::uint64_t at, const char *code);
    std::string events() const;
    bool paused = true;
    using Clock = std::chrono::steady_clock;
    Clock::time_point epoch;
    std::uint64_t epoch_frame = 0;
    std::string header(std::string_view line);
    std::string state() const;
public:
    explicit Session(Application &application) : app(application) {}
    bool running() const { return !paused; }
    void update();
    // Request excludes LF. Reply includes LF and any binary body.
    std::string request(std::string_view line);
};
} // namespace debug
