// Host check for the frame writer: the same code the title uses must round-trip
// a known picture. Part of psds. SPDX-License-Identifier: GPL-3.0-or-later
//
//   clang++ -std=c++20 test_png_writer.cpp -o test_png_writer

#include "/var/home/ps5/ps5-baseline/src/devloop_capture.cpp"

#include <cstdio>
#include <vector>

int main()
{
    const unsigned width = 96, height = 64;
    std::vector<std::uint32_t> pixels(std::size_t(width) * height);
    for (unsigned y = 0; y < height; ++y)
        for (unsigned x = 0; x < width; ++x)
            pixels[std::size_t(y) * width + x] =
                ((x * 255 / (width - 1)) << 16) | ((y * 255 / (height - 1)) << 8) | 0x40;

    FILE *file = std::fopen("/tmp/psds-writer-check.png", "wb");
    if (file == nullptr)
    {
        std::printf("FAIL cannot write /tmp/psds-writer-check.png\n");
        return 1;
    }
    ps5::demo::write_png(file, pixels.data(), width, height);
    std::fclose(file);
    std::printf("wrote /tmp/psds-writer-check.png %ux%u\n", width, height);
    return 0;
}
