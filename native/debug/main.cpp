#include "protocol.hpp"
#include "scene.hpp"

#include <cerrno>
#include <iostream>
#include <poll.h>
#include <unistd.h>

int main() {
    TwoScreens scene;
    debug::Session session(scene);
    pollfd input{STDIN_FILENO, POLLIN, 0};
    std::string line;
    for (;;) {
        int ready = poll(&input, 1, session.running() ? 8 : -1);
        if (ready < 0 && errno == EINTR) continue;
        if (ready < 0) return 1;
        session.update();
        if (!ready) continue;
        char chunk[512];
        auto size = read(input.fd, chunk, sizeof chunk);
        if (size < 0 && errno == EINTR) continue;
        if (size <= 0) return size < 0 ? 1 : 0;
        for (char byte : std::string_view(chunk, size)) {
            if (byte != '\n') {
                if (line.size() + 1 < debug::line_limit) line += byte;
                continue;
            }
            std::cout << session.request(line) << std::flush;
            if (!std::cout) return 1;
            line.clear();
        }
    }
}
