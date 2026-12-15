#include "protocol.hpp"

#include <charconv>

namespace debug {
static bool number(std::string_view field, unsigned limit, unsigned &value) {
    if (field.empty()) return false;
    auto end = field.data() + field.size();
    auto parsed = std::from_chars(field.data(), end, value);
    return parsed.ec == std::errc{} && parsed.ptr == end && value <= limit;
}

std::string Session::state() const {
    return std::string(R"({"ok":true,"paused":)") + (paused ? "true" : "false") +
           R"(,"frame":)" + std::to_string(frame) +
           R"(,"actions":)" + std::to_string(actions) + R"(,"button":null,"touch":null})";
}

static std::string_view take(std::string_view &rest) {
    auto space = rest.find(' ');
    if (space == rest.npos) return {};
    auto field = rest.substr(0, space);
    rest.remove_prefix(space + 1);
    return field;
}

static bool parse_input(std::string_view line, Input &input, unsigned &ticks) {
    auto op = take(line);
    if (op == "PRESS") {
        constexpr std::string_view keys[] = {"A", "B", "X", "Y", "L", "R",
            "START", "SELECT", "UP", "DOWN", "LEFT", "RIGHT"};
        auto name = take(line);
        for (auto key : keys) if (key == name) input.button = key;
        if (input.button.empty()) return false;
    } else if (op == "TOUCH") {
        if (!number(take(line), 319, input.x) || !number(take(line), 239, input.y))
            return false;
        input.touch = true;
    } else if (op != "STEP") {
        return false;
    }
    return number(line, input.active() ? 120 : 600, ticks) && ticks;
}

void Session::record(std::uint64_t at, const char *code) {
    if (history.size() == 24) history.pop_front();
    history.push_back({at, code});
}

std::string Session::events() const {
    std::string result = R"({"ok":true,"events":[)";
    for (const auto &event : history) {
        if (result.back() != '[') result += ',';
        result += R"({"frame":)" + std::to_string(event.frame) +
                  R"(,"code":")" + event.code + R"("})";
    }
    return result + "]}";
}

void Session::advance(std::uint64_t count, Input input) {
    for (std::uint64_t i = 0; i < count; ++i) app.tick(++frame, input);
}

void Session::update() {
    if (paused) return;
    using Ticks = std::chrono::duration<std::uint64_t, std::ratio<1, 60>>;
    auto elapsed = std::chrono::duration_cast<Ticks>(Clock::now() - epoch);
    advance(epoch_frame + elapsed.count() - frame);
}

std::string Session::request(std::string_view line) {
    update();
    if (line == "CAPTURE") {
        auto pixels = app.pixels();
        if (pixels.size() != image_bytes) return R"({"ok":false,"error":"busy"})" "\n";
        std::string reply = R"({"ok":true,"frame":)" + std::to_string(frame) +
                            R"(,"bytes":)" + std::to_string(image_bytes) + "}\n";
        reply.append(pixels);
        return reply;
    }
    return header(line) + '\n';
}

std::string Session::header(std::string_view line) {
    if (line == "PAUSE") {
        if (!paused) record(frame, "pause");
        paused = true;
        return state();
    }
    if (line == "RESUME") {
        if (paused) {
            record(frame, "resume");
            epoch_frame = frame;
            epoch = Clock::now();
            paused = false;
        }
        return state();
    }
    if (line == "HELLO")
        return R"({"ok":true,"protocol":1,"app":"ps5-3ds","target":"host","build":"fixture-1","scene":"two-screens"})";
    if (line == "STATUS") return state();
    if (line == "STATS") {
        auto stats = app.metrics();
        return R"({"ok":true,"frame":)" + std::to_string(frame) +
               R"(,"audio_frames":)" + std::to_string(stats.audio_frames) +
               R"(,"peak_l":)" + std::to_string(stats.peak_l) +
               R"(,"peak_r":)" + std::to_string(stats.peak_r) +
               R"(,"underruns":null,"dropped":null,"render_us":)" +
               std::to_string(stats.render_us) + "}";
    }
    if (line == "EVENTS") return events();
    unsigned ticks;
    Input input;
    if (line.size() < line_limit && parse_input(line, input, ticks)) {
        if (!paused) return R"({"ok":false,"error":"running"})";
        if (input.active()) {
            ++actions;
            record(frame + 1, input.touch ? "touch" : "press");
        }
        advance(ticks, input);
        record(frame, input.active() ? "release" : "step");
        return state();
    }
    return R"({"ok":false,"error":"invalid"})";
}
} // namespace debug
