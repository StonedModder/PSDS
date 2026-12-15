/*
 * PSDS graphics - host tests for the GSP frame path (graphics/frame.cpp).
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Sections, matching the slice:
 *   1) the GSP shared-memory GX command queue: ring semantics, the command
 *      word format, framebuffer-flush (FlushCacheRegions) and display-transfer
 *      queueing, wraparound, full-queue and the retail header accounting;
 *   2) the interrupt relay: vblank0/vblank1/p3d/pdata events queued to
 *      registered clients with per-client masks, retail routing, wakeups and
 *      the documented overflow accounting;
 *   3) framebuffer management: double-buffered regions, SetBufferSwap
 *      parameter handling, the swap on the next vblank and RGBA8 readback.
 *
 * The end-to-end first guest frame lives in test_first_frame.cpp.
 *
 * Build and run with
 * `make -C tests/graphics -f Makefile.graphics run`.
 */

#include "test_harness.hpp"

#include "frame.hpp"
#include "texture.hpp"

#include <array>
#include <cstring>
#include <vector>

using namespace psds;
using namespace psds::gsp;

namespace
{

GxCommand MakeCommand(std::uint8_t id, std::uint32_t w0 = 0, std::uint32_t w1 = 0,
                      std::uint32_t w2 = 0)
{
    GxCommand command;
    command.id = id;
    command.words[0] = w0;
    command.words[1] = w1;
    command.words[2] = w2;
    return command;
}

GxCommand FlushCommand(std::uint32_t address, std::uint32_t size)
{
    return MakeCommand(kGxFlushCacheRegions, address, size);
}

GxCommand TransferCommand(std::uint32_t src, std::uint32_t dst, std::uint32_t dims,
                          std::uint32_t flags = 0)
{
    GxCommand command = MakeCommand(kGxDisplayTransfer, src, dst, dims);
    command.words[3] = dims;
    command.words[4] = flags;
    return command;
}

// --------------------------------------------------- 1) GX command queue

void test_command_word_format()
{
    begin("gx-command-word-format-round-trips");
    GxCommand command;
    command.id = 0x03;
    command.stop_after = true;
    command.exclusive = true;
    command.words = {0x11111111, 0x22222222, 0x33333333, 0x44444444,
                     0x55555555, 0x66666666, 0x77777777};
    const std::uint32_t header = EncodeGxHeader(command);
    // 3dbrew layout: byte 0 command ID, byte 1 unused, byte 2 bit0 stop,
    // byte 3 bit0 exclusive.
    CHECK_EQ(header & 0xFF, 0x03);
    CHECK_EQ((header >> 8) & 0xFF, 0x00);
    CHECK_EQ((header >> 16) & 0xFF, 0x01);
    CHECK_EQ((header >> 24) & 0xFF, 0x01);

    std::uint32_t words[8] = {header, 0, 0, 0, 0, 0, 0, 0};
    for (unsigned i = 0; i < 7; ++i)
        words[i + 1] = command.words[i];
    const GxCommand back = DecodeGxCommand(words);
    CHECK_EQ(back.id, 0x03);
    CHECK(back.stop_after);
    CHECK(back.exclusive);
    CHECK_EQ(back.words[6], 0x77777777u);
}

void test_queue_fifo_and_command_kinds()
{
    begin("gx-queue-keeps-framebuffer-flush-then-display-transfer-in-order");
    std::array<std::uint8_t, GxQueue::kRegionSize> region{};
    GxQueue queue(region.data(), region.size());
    CHECK(queue.Enqueue(FlushCommand(0x18001000, 0x400)));
    CHECK(queue.Enqueue(TransferCommand(0x18001000, 0x18002000, 32 | (32 << 16))));
    CHECK_EQ(queue.total(), 2);

    GxCommand got;
    CHECK(queue.Pop(got));
    CHECK_EQ(got.id, kGxFlushCacheRegions);
    CHECK_EQ(got.words[0], 0x18001000u);
    CHECK_EQ(got.words[1], 0x400u);
    CHECK(queue.Pop(got));
    CHECK_EQ(got.id, kGxDisplayTransfer);
    CHECK_EQ(got.words[0], 0x18001000u);
    CHECK_EQ(got.words[1], 0x18002000u);
    CHECK_EQ(got.words[2], 32u | (32u << 16));
    CHECK_EQ(got.words[3], 32u | (32u << 16));
    CHECK(!queue.Pop(got));
    CHECK_EQ(queue.total(), 0);
}

void test_queue_region_layout()
{
    begin("gx-queue-entry-bytes-match-the-shared-memory-layout");
    std::array<std::uint8_t, GxQueue::kRegionSize> region{};
    GxQueue queue(region.data(), region.size());
    GxCommand command = MakeCommand(kGxMemoryFill, 0xAAAAAAAA, 0xBBBBBBBB, 0xCCCCCCCC);
    CHECK(queue.Enqueue(command));
    // Header is 8 bytes; the first entry is 8 words at +8 (3dbrew layout).
    std::uint32_t entry[8];
    std::memcpy(entry, region.data() + 8, sizeof entry);
    CHECK_EQ(entry[0], EncodeGxHeader(command));
    CHECK_EQ(entry[1], 0xAAAAAAAAu);
    CHECK_EQ(entry[3], 0xCCCCCCCCu);
    CHECK_EQ(region[0], 0); // index
    CHECK_EQ(region[1], 1); // total
    // A second entry lands at +8+32.
    CHECK(queue.Enqueue(MakeCommand(kGxTextureCopy)));
    std::memcpy(entry, region.data() + 8 + 32, sizeof entry);
    CHECK_EQ(entry[0] & 0xFF, kGxTextureCopy);
}

void test_queue_wraparound()
{
    begin("gx-queue-wraparound-preserves-fifo-order");
    std::array<std::uint8_t, GxQueue::kRegionSize> region{};
    GxQueue queue(region.data(), region.size());
    GxCommand got;
    std::uint32_t expected_next = 0;
    std::uint32_t next_tag = 0;
    for (int round = 0; round < 4; ++round)
    {
        for (unsigned i = 0; i < 9; ++i)
            CHECK(queue.Enqueue(MakeCommand(kGxRequestDma, next_tag++)));
        for (unsigned i = 0; i < 9; ++i)
        {
            CHECK(queue.Pop(got));
            CHECK_EQ(got.words[0], expected_next++);
        }
    }
    CHECK_EQ(expected_next, 36u);
    CHECK_EQ(queue.index(), 36u % GxQueue::kCapacity);
}

void test_queue_full_behaviour()
{
    begin("gx-queue-full-rejects-new-commands-and-keeps-pending");
    std::array<std::uint8_t, GxQueue::kRegionSize> region{};
    GxQueue queue(region.data(), region.size());
    for (unsigned i = 0; i < GxQueue::kCapacity; ++i)
        CHECK(queue.Enqueue(MakeCommand(kGxRequestDma, i)));
    CHECK_EQ(queue.total(), GxQueue::kCapacity);
    // 16th command is refused; unprocessed commands are never overwritten.
    CHECK(!queue.Enqueue(MakeCommand(kGxRequestDma, 999)));
    CHECK_EQ(queue.total(), GxQueue::kCapacity);
    GxCommand got;
    for (unsigned i = 0; i < GxQueue::kCapacity; ++i)
    {
        CHECK(queue.Pop(got));
        CHECK_EQ(got.words[0], i);
    }
    CHECK(!queue.Pop(got));
    // Space is available again after retiring commands.
    CHECK(queue.Enqueue(MakeCommand(kGxRequestDma, 42)));
}

void test_queue_header_accounting()
{
    begin("gx-queue-retail-header-accounting");
    std::array<std::uint8_t, GxQueue::kRegionSize> region{};
    GxQueue queue(region.data(), region.size());
    CHECK_EQ(queue.index(), 0);
    CHECK_EQ(queue.total(), 0);
    CHECK(queue.Enqueue(MakeCommand(kGxRequestDma)));
    CHECK(queue.Enqueue(MakeCommand(kGxRequestDma)));
    GxCommand got;
    CHECK(queue.Pop(got));
    // Retail order: GSP increments the index and decrements the total
    // before handling the command.
    CHECK_EQ(queue.index(), 1);
    CHECK_EQ(queue.total(), 1);
    queue.Fail(kGspInvalidAddress);
    CHECK((queue.status() & 0x80) != 0); // error bit
    CHECK(queue.halted());
    CHECK_EQ(queue.last_result(), kGspInvalidAddress);
    CHECK(!queue.Pop(got)); // halted
    queue.Trigger();
    CHECK(!queue.halted());
    CHECK((queue.status() & 0x80) != 0); // the error record stays
    CHECK(queue.Pop(got));
}

void test_queue_stop_after_and_halt_flag()
{
    begin("gx-queue-stop-after-and-halt-flag-gate-processing");
    Memory memory(0x18000000, 0x10000);
    FramePath path(memory);
    GxQueue &queue = path.queue(0);
    GxCommand first = MakeCommand(kGxRequestDma);
    first.stop_after = true;
    CHECK(queue.Enqueue(first));
    CHECK(queue.Enqueue(MakeCommand(kGxRequestDma)));
    CHECK_EQ(path.ProcessGxCommands(0), 1u);
    CHECK(queue.halted());
    CHECK_EQ(queue.total(), 1); // the second command is still pending
    queue.Trigger();
    CHECK_EQ(path.ProcessGxCommands(0), 1u);
    CHECK_EQ(queue.total(), 0);

    // Halt flag: processing stops until the guest resets the flag and
    // calls TriggerCmdReqQueue.
    CHECK(queue.Enqueue(MakeCommand(kGxRequestDma)));
    queue.SetHaltRequested(true);
    CHECK_EQ(path.ProcessGxCommands(0), 0u);
    CHECK(queue.halted());
    CHECK_EQ(queue.total(), 1);
    queue.SetHaltRequested(false);
    queue.Trigger();
    CHECK_EQ(path.ProcessGxCommands(0), 1u);

    // stop_after + halt flag together: trigger alone must not resume.
    GxCommand packed = MakeCommand(kGxRequestDma);
    packed.stop_after = true;
    CHECK(queue.Enqueue(packed));
    CHECK(queue.Enqueue(MakeCommand(kGxRequestDma)));
    CHECK_EQ(path.ProcessGxCommands(0), 1u);
    queue.SetHaltRequested(true);
    queue.Trigger();
    CHECK_EQ(path.ProcessGxCommands(0), 0u); // flag still set
    queue.SetHaltRequested(false);
    queue.Trigger();
    CHECK_EQ(path.ProcessGxCommands(0), 1u);
}

void test_framebuffer_flush_command()
{
    begin("gx-flush-cache-regions-requires-rights-and-records-buffers");
    Memory memory(0x18000000, 0x10000);
    FramePath path(memory);

    // Without rendering rights the flush fails with the documented code.
    int observer = path.relay().RegisterClient(kAllEvents, false);
    GxCommand flush = FlushCommand(0x18001000, 0x400);
    flush.words[2] = 0x18002000; // buffer 1 address
    flush.words[3] = 0x400;      // buffer 1 size
    flush.words[4] = 0x18003000; // buffer 2 address
    flush.words[5] = 0x400;      // buffer 2 size
    CHECK_EQ(path.ExecuteGxCommand(flush), kGspNoRight);
    CHECK_EQ(path.flushes().size(), 0u);

    int holder = path.relay().RegisterClient(kAllEvents, true);
    CHECK_EQ(holder, 1);
    CHECK_EQ(path.ExecuteGxCommand(flush), kGspOk);
    CHECK_EQ(path.flushes().size(), 3u); // all three buffers recorded
    CHECK_EQ(path.flushes()[0].address, 0x18001000u);
    CHECK_EQ(path.flushes()[2].size, 0x400u);

    // A size-0 buffer is skipped and stops the walk over later buffers.
    GxCommand partial = FlushCommand(0x18004000, 0x100);
    partial.words[3] = 0; // buffer 1 size 0
    partial.words[4] = 0x18005000;
    partial.words[5] = 0x100;
    CHECK_EQ(path.ExecuteGxCommand(partial), kGspOk);
    CHECK_EQ(path.flushes().size(), 4u); // buffer 1 and 2 not processed
    (void)observer;
}

void test_error_and_unknown_commands()
{
    begin("gx-errors-stop-the-run-and-unknown-ids-fail");
    Memory memory(0x18000000, 0x10000);
    FramePath path(memory);
    GxQueue &queue = path.queue(0);
    // Misaligned MemoryFill start -> GSP_INVALID_ADDRESS, run stops.
    CHECK(queue.Enqueue(MakeCommand(kGxMemoryFill, 0x18000004, 0, 0x18000100)));
    CHECK(queue.Enqueue(MakeCommand(kGxRequestDma)));
    CHECK_EQ(path.ProcessGxCommands(0), 1u);
    CHECK_EQ(queue.last_result(), kGspInvalidAddress);
    CHECK(queue.halted());
    CHECK_EQ(queue.total(), 1); // the follow-up command was not executed
    queue.Trigger();
    CHECK_EQ(path.ProcessGxCommands(0), 1u);
    // Unknown command IDs fail (no documented result code; PSDS stand-in).
    GxCommand unknown = MakeCommand(0x7F);
    CHECK_EQ(path.ExecuteGxCommand(unknown), kGspInvalidAddress);
}

// --------------------------------------------------- 2) interrupt relay

void test_interrupt_list_layout()
{
    begin("interrupt-queue-shared-memory-layout");
    std::array<std::uint8_t, 4 * InterruptRelay::kClientRegionSize> region{};
    InterruptRelay relay(region.data(), region.size());
    int client = relay.RegisterClient(kAllEvents, true);
    CHECK_EQ(client, 0);
    relay.Deliver(Event::Vblank0);
    relay.Deliver(Event::P3d);
    const std::uint8_t *block = relay.region(client);
    CHECK_EQ(block[0x0], 0); // read cursor
    CHECK_EQ(block[0x1], 2); // count
    CHECK_EQ(block[0xC], static_cast<unsigned>(Event::Vblank0));
    CHECK_EQ(block[0xD], static_cast<unsigned>(Event::P3d));
    CHECK_EQ(relay.count(client), 2);
}

void test_interrupt_masks()
{
    begin("interrupt-masks-filter-per-client");
    std::array<std::uint8_t, 4 * InterruptRelay::kClientRegionSize> region{};
    InterruptRelay relay(region.data(), region.size());
    int vblank_only = relay.RegisterClient(EventBit(Event::Vblank0) | EventBit(Event::Vblank1), false);
    int transfer_only = relay.RegisterClient(EventBit(Event::P3d) | EventBit(Event::PData), true);
    CHECK_EQ(relay.event_mask(vblank_only), EventBit(Event::Vblank0) | EventBit(Event::Vblank1));

    relay.Deliver(Event::Vblank0);
    relay.Deliver(Event::P3d);
    relay.Deliver(Event::Vblank1);
    relay.Deliver(Event::PData);

    std::vector<Event> got = relay.Drain(vblank_only);
    CHECK_EQ(got.size(), 2u);
    CHECK_EQ(static_cast<unsigned>(got[0]), static_cast<unsigned>(Event::Vblank0));
    CHECK_EQ(static_cast<unsigned>(got[1]), static_cast<unsigned>(Event::Vblank1));
    got = relay.Drain(transfer_only);
    CHECK_EQ(got.size(), 2u);
    CHECK_EQ(static_cast<unsigned>(got[0]), static_cast<unsigned>(Event::P3d));
    CHECK_EQ(static_cast<unsigned>(got[1]), static_cast<unsigned>(Event::PData));
}

void test_interrupt_routing()
{
    begin("interrupt-routing-vblank-to-all-others-to-rights-holder");
    std::array<std::uint8_t, 4 * InterruptRelay::kClientRegionSize> region{};
    InterruptRelay relay(region.data(), region.size());
    int holder = relay.RegisterClient(kAllEvents, true);
    int other = relay.RegisterClient(kAllEvents, false);

    // PDC events reach every process.
    CHECK_EQ(relay.Deliver(Event::Vblank0), 2u);
    CHECK_EQ(relay.count(holder), 1);
    CHECK_EQ(relay.count(other), 1);
    relay.Drain(holder);
    relay.Drain(other);
    // Everything else only the rendering-rights holder.
    CHECK_EQ(relay.Deliver(Event::P3d), 1u);
    CHECK_EQ(relay.Deliver(Event::PData), 1u);
    CHECK_EQ(relay.count(holder), 2);
    CHECK_EQ(relay.count(other), 0);
    // Rights can move between clients.
    relay.SetRenderingRights(other);
    CHECK_EQ(relay.Deliver(Event::PData), 1u);
    CHECK_EQ(relay.count(other), 1);
}

void test_interrupt_wakeups()
{
    begin("interrupt-wakeups-set-on-queued-and-missed-events");
    std::array<std::uint8_t, 4 * InterruptRelay::kClientRegionSize> region{};
    InterruptRelay relay(region.data(), region.size());
    int client = relay.RegisterClient(EventBit(Event::PData), true);
    CHECK(!relay.wakeup_pending(client));
    relay.Deliver(Event::Vblank0); // masked out: no wakeup
    CHECK(!relay.wakeup_pending(client));
    relay.Deliver(Event::PData); // queued: wakeup
    CHECK(relay.wakeup_pending(client));
    relay.ClearWakeup(client);
    CHECK(!relay.wakeup_pending(client));
    Event peeked;
    CHECK(relay.Peek(client, peeked));
    CHECK_EQ(static_cast<unsigned>(peeked), static_cast<unsigned>(Event::PData));
    std::vector<Event> got = relay.Drain(client);
    CHECK_EQ(got.size(), 1u);
    CHECK(!relay.Peek(client, peeked));
}

void test_interrupt_overflow_accounting()
{
    begin("interrupt-overflow-uses-the-documented-counters");
    std::array<std::uint8_t, 4 * InterruptRelay::kClientRegionSize> region{};
    InterruptRelay relay(region.data(), region.size());
    int client = relay.RegisterClient(kAllEvents, true);

    // Non-PDC events queue up to 0x34; overflow sets the sticky flag once.
    for (unsigned i = 0; i < InterruptRelay::kListSize; ++i)
        relay.Deliver(Event::P3d);
    CHECK_EQ(relay.count(client), InterruptRelay::kListSize);
    relay.ClearWakeup(client);
    relay.Deliver(Event::PData); // 53rd: missed, flag set, wakeup
    CHECK(relay.missed_other(client));
    CHECK(relay.wakeup_pending(client));
    CHECK_EQ(relay.count(client), InterruptRelay::kListSize);
    relay.ClearWakeup(client);
    relay.Deliver(Event::PData); // further misses leave the flag at 1
    CHECK(relay.missed_other(client));

    // PDC events share the ring but overflow into their own counters at 0x20.
    std::array<std::uint8_t, 4 * InterruptRelay::kClientRegionSize> region2{};
    InterruptRelay relay2(region2.data(), region2.size());
    int fresh = relay2.RegisterClient(kAllEvents, false);
    for (unsigned i = 0; i < InterruptRelay::kPdcLimit; ++i)
        relay2.Deliver(Event::Vblank0);
    CHECK_EQ(relay2.count(fresh), InterruptRelay::kPdcLimit);
    relay2.Deliver(Event::Vblank0);
    relay2.Deliver(Event::Vblank1);
    CHECK_EQ(relay2.count(fresh), InterruptRelay::kPdcLimit);
    CHECK_EQ(relay2.missed_pdc(fresh, Event::Vblank0), 1u);
    CHECK_EQ(relay2.missed_pdc(fresh, Event::Vblank1), 1u);

    // skip-PDC drops vblanks silently (no queueing, no counters).
    relay2.SetSkipPdc(fresh, true);
    relay2.ClearWakeup(fresh);
    relay2.Deliver(Event::Vblank0);
    CHECK_EQ(relay2.count(fresh), InterruptRelay::kPdcLimit);
    CHECK_EQ(relay2.missed_pdc(fresh, Event::Vblank0), 1u);
    CHECK(!relay2.wakeup_pending(fresh));
}

void test_interrupt_drain_wraps()
{
    begin("interrupt-drain-wraps-the-52-entry-list");
    std::array<std::uint8_t, 4 * InterruptRelay::kClientRegionSize> region{};
    InterruptRelay relay(region.data(), region.size());
    int client = relay.RegisterClient(kAllEvents, true);
    for (int round = 0; round < 4; ++round)
    {
        relay.Deliver(Event::P3d);
        relay.Deliver(Event::PData);
        std::vector<Event> got = relay.Drain(client);
        CHECK_EQ(got.size(), 2u);
        CHECK_EQ(static_cast<unsigned>(got[0]), static_cast<unsigned>(Event::P3d));
        CHECK_EQ(static_cast<unsigned>(got[1]), static_cast<unsigned>(Event::PData));
    }
    // 8 entries consumed of 52: the read cursor moved on without reset.
    const std::uint8_t *block = relay.region(client);
    CHECK_EQ(block[0x0], 8);
    CHECK_EQ(block[0x1], 0);
}

// ------------------------------------------------- 3) framebuffer state

constexpr std::uint32_t kVram = 0x18000000u;

FramebufferInfo MakeInfo(std::uint32_t active, std::uint32_t fb0, std::uint32_t fb1,
                         std::uint32_t stride, std::uint32_t format)
{
    FramebufferInfo info;
    info.active_framebuf = active;
    info.framebuf0_addr = fb0;
    info.framebuf1_addr = fb1;
    info.framebuf_widthbytes = stride;
    info.format = format;
    return info;
}

void test_setbufferswap_validation()
{
    begin("setbufferswap-validates-every-parameter");
    Memory memory(kVram, 0x10000);
    Framebuffers fb(memory);
    fb.ConfigureScreen(0, 32, 32);
    const FramebufferInfo good = MakeInfo(0, kVram, kVram + 0x1000, 128, 0);
    CHECK(fb.SetBufferSwap(0, good));
    CHECK(fb.swap_pending(0));

    CHECK(!fb.SetBufferSwap(1, good));                     // screen 1 not configured
    CHECK(!fb.SetBufferSwap(2, good));                     // unknown screen
    FramebufferInfo bad = MakeInfo(2, kVram, kVram + 0x1000, 128, 0);
    CHECK(!fb.SetBufferSwap(0, bad));                      // active_framebuf 2
    bad = MakeInfo(0, kVram, kVram + 0x1000, 128, 5);
    CHECK(!fb.SetBufferSwap(0, bad));                      // unknown format
    bad = MakeInfo(0, kVram, kVram + 0x1000, 64, 0);
    CHECK(!fb.SetBufferSwap(0, bad));                      // stride < one row
    bad = MakeInfo(0, kVram + 4, kVram + 0x1000, 128, 0);
    CHECK(!fb.SetBufferSwap(0, bad));                      // misaligned address
    bad = MakeInfo(0, 0, kVram + 0x1000, 128, 0);
    CHECK(!fb.SetBufferSwap(0, bad));                      // null address
    bad = MakeInfo(0, 0x20000000u, kVram + 0x1000, 128, 0);
    CHECK(!fb.SetBufferSwap(0, bad));                      // unmapped address
    // A rejected swap must not clobber the pending one.
    CHECK_EQ(fb.pending(0).active_framebuf, 0u);
    CHECK(fb.swap_pending(0));
}

void test_swap_on_next_vblank()
{
    begin("swap-happens-on-the-next-vblank");
    Memory memory(kVram, 0x10000);
    Framebuffers fb(memory);
    fb.ConfigureScreen(0, 4, 2);
    std::vector<texture::Texel> pixels;
    CHECK(!fb.ReadPresentedRgba(0, pixels)); // nothing presented yet

    const FramebufferInfo info = MakeInfo(1, kVram, kVram + 0x1000, 16, 0);
    CHECK(fb.SetBufferSwap(0, info));
    CHECK(fb.swap_pending(0));
    CHECK_EQ(fb.presented(0).framebuf0_addr, 0u); // still nothing presented

    // Fill the buffer that is about to be presented.
    std::uint8_t pattern[4] = {1, 2, 3, 4};
    for (unsigned y = 0; y < 2; ++y)
        for (unsigned x = 0; x < 4; ++x)
            memory.Write(kVram + 0x1000 + y * 16 + x * 4, pattern, 4);

    CHECK(fb.SignalVblank(0));
    CHECK(!fb.swap_pending(0));
    CHECK_EQ(fb.presented(0).active_framebuf, 1u);
    CHECK_EQ(fb.presented(0).framebuf1_addr, kVram + 0x1000);
    CHECK(fb.ReadPresentedRgba(0, pixels));
    CHECK_EQ(pixels.size(), 8u);
    CHECK_EQ(pixels[0].r, 1);
    CHECK_EQ(pixels[0].a, 4);
    CHECK_EQ(fb.swaps_presented(0), 1u);

    // Vblank without a pending swap changes nothing.
    CHECK(!fb.SignalVblank(0));
    CHECK_EQ(fb.swaps_presented(0), 1u);
}

void test_double_buffered_presentation()
{
    begin("double-buffered-regions-swap-presentation");
    Memory memory(kVram, 0x10000);
    Framebuffers fb(memory);
    fb.ConfigureScreen(0, 2, 2);
    const std::uint32_t fb0 = kVram;
    const std::uint32_t fb1 = kVram + 0x1000;

    texture::Texel red{255, 0, 0, 255};
    texture::Texel green{0, 255, 0, 255};
    std::uint8_t buf[4];
    for (unsigned i = 0; i < 4; ++i)
    {
        EncodeColorPixel(ColorFormat::RGBA8, red, buf);
        memory.Write(fb0 + i * 4, buf, 4);
        EncodeColorPixel(ColorFormat::RGBA8, green, buf);
        memory.Write(fb1 + i * 4, buf, 4);
    }

    // Frame A on buffer 0.
    CHECK(fb.SetBufferSwap(0, MakeInfo(0, fb0, fb1, 8, 0)));
    CHECK(fb.SignalVblank(0));
    std::vector<texture::Texel> pixels;
    CHECK(fb.ReadPresentedRgba(0, pixels));
    CHECK_EQ(pixels[0].r, 255);
    CHECK_EQ(pixels[0].g, 0);

    // Frame B on buffer 1: the swap presents B and the old buffer is back.
    CHECK(fb.SetBufferSwap(0, MakeInfo(1, fb0, fb1, 8, 0)));
    CHECK(fb.SignalVblank(0));
    CHECK(fb.ReadPresentedRgba(0, pixels));
    CHECK_EQ(pixels[0].r, 0);
    CHECK_EQ(pixels[0].g, 255);
    CHECK_EQ(fb.back_surface(0).base, static_cast<std::uint64_t>(fb0));
    CHECK_EQ(fb.swaps_presented(0), 2u);
    // Both buffers stay mapped VRAM regions; readback of the back buffer
    // still shows frame A.
    std::vector<texture::Texel> back;
    CHECK(ReadSurfaceRgba(memory, fb.back_surface(0), back));
    CHECK_EQ(back[0].r, 255);
}

void test_readback_rgba8()
{
    begin("presented-frame-reads-back-as-rgba8");
    Memory memory(kVram, 0x10000);
    Framebuffers fb(memory);
    fb.ConfigureScreen(1, 4, 2);
    // RGB565 with a padded stride: 4 pixels x 2 bytes = 8 real bytes per
    // row, 16 allocated; the padding must not disturb readback.
    const std::uint16_t row[4] = {0xF800, 0x07E0, 0x001F, 0x0000};
    for (unsigned y = 0; y < 2; ++y)
    {
        memory.Write(kVram + y * 16, row, sizeof row);
        const std::uint16_t junk = 0xDEAD;
        memory.Write(kVram + y * 16 + 8, &junk, sizeof junk);
    }
    CHECK(fb.SetBufferSwap(1, MakeInfo(0, kVram, kVram + 0x1000, 16, 2)));
    CHECK(fb.SignalVblank(1));
    std::vector<texture::Texel> pixels;
    CHECK(fb.ReadPresentedRgba(1, pixels));
    CHECK_EQ(pixels.size(), 8u);
    CHECK_EQ(pixels[0].r, 255);
    CHECK_EQ(pixels[0].g, 0);
    CHECK_EQ(pixels[0].b, 0);
    CHECK_EQ(pixels[0].a, 255);
    CHECK_EQ(pixels[1].g, 255);
    CHECK_EQ(pixels[2].b, 255);
    CHECK_EQ(pixels[3].r, 0);
    CHECK_EQ(pixels[4].r, 255); // row 1 reads past the padding
}

void test_color_formats()
{
    begin("color-format-conversion-round-trips");
    texture::Texel texel{0x12, 0x34, 0x56, 0xFF};
    std::uint8_t buf[4];
    // RGBA8 and BGR8 byte order.
    CHECK(EncodeColorPixel(ColorFormat::RGBA8, texel, buf));
    CHECK_EQ(buf[0], 0x12);
    CHECK_EQ(buf[2], 0x56);
    texture::Texel back;
    CHECK(DecodeColorPixel(ColorFormat::RGBA8, buf, back));
    CHECK_EQ(back.g, 0x34);
    CHECK(EncodeColorPixel(ColorFormat::BGR8, texel, buf));
    CHECK_EQ(buf[0], 0x56);
    CHECK_EQ(buf[2], 0x12);
    CHECK(DecodeColorPixel(ColorFormat::BGR8, buf, back));
    CHECK_EQ(back.r, 0x12);
    CHECK_EQ(back.a, 255);
    // RGBA5551 keeps the 5-bit components and the alpha bit exactly.
    texture::Texel sharp{0xF8, 0xF8, 0xF8, 255};
    CHECK(EncodeColorPixel(ColorFormat::RGBA5551, sharp, buf));
    CHECK(DecodeColorPixel(ColorFormat::RGBA5551, buf, back));
    CHECK_EQ(back.r, 255);
    CHECK_EQ(back.a, 255);
    texture::Texel clear_alpha{0xF8, 0, 0, 127};
    CHECK(EncodeColorPixel(ColorFormat::RGBA5551, clear_alpha, buf));
    CHECK(DecodeColorPixel(ColorFormat::RGBA5551, buf, back));
    CHECK_EQ(back.a, 0);
    // RGB565 pure primaries survive exactly.
    const texture::Texel primaries[3] = {{255, 0, 0, 255}, {0, 255, 0, 255}, {0, 0, 255, 255}};
    for (const texture::Texel &primary : primaries)
    {
        CHECK(EncodeColorPixel(ColorFormat::RGB565, primary, buf));
        CHECK(DecodeColorPixel(ColorFormat::RGB565, buf, back));
        CHECK_EQ(back.r, primary.r);
        CHECK_EQ(back.g, primary.g);
        CHECK_EQ(back.b, primary.b);
    }
    // RGBA4 expands nibbles by replication.
    texture::Texel nibble{0x11, 0x22, 0x33, 0x44};
    CHECK(EncodeColorPixel(ColorFormat::RGBA4, nibble, buf));
    CHECK(DecodeColorPixel(ColorFormat::RGBA4, buf, back));
    CHECK_EQ(back.r, 0x11);
    CHECK_EQ(back.g, 0x22);
    CHECK_EQ(back.a, 0x44);
}

void test_display_transfer()
{
    begin("display-transfer-converts-flips-and-tiles");
    Memory memory(kVram, 0x10000);
    const std::uint32_t src = kVram;
    const std::uint32_t dst = kVram + 0x1000;

    // 8x8 RGBA8 source with a per-pixel pattern.
    std::vector<texture::Texel> source(64);
    std::uint8_t raw[4];
    for (unsigned y = 0; y < 8; ++y)
    {
        for (unsigned x = 0; x < 8; ++x)
        {
            texture::Texel &texel = source[y * 8 + x];
            texel.r = static_cast<std::uint8_t>(x * 8);
            texel.g = static_cast<std::uint8_t>(y * 8);
            texel.b = 7;
            texel.a = 255;
            EncodeColorPixel(ColorFormat::RGBA8, texel, raw);
            memory.Write(src + (y * 8 + x) * 4, raw, 4);
        }
    }

    // RGBA8 -> RGB565 with vertical flip: dst row 0 = src row 7.
    const std::uint32_t flags = (0u << 8) | (2u << 12) | 1u;
    CHECK(RunDisplayTransfer(memory, src, dst, 8 | (8 << 16), 8 | (8 << 16), flags));
    texture::Texel got;
    memory.Read(dst, raw, 2);
    DecodeColorPixel(ColorFormat::RGB565, raw, got);
    CHECK_EQ(got.g, 7 * 8); // source row 7
    memory.Read(dst + 7 * 8 * 2, raw, 2);
    DecodeColorPixel(ColorFormat::RGB565, raw, got);
    CHECK_EQ(got.g, 0); // source row 0

    // RGBA8 -> RGBA8 tiled: the Morton 8x8 layout must match the texture
    // module's Morton decode (cross-checked against the tested decoder).
    CHECK(RunDisplayTransfer(memory, src, dst, 8 | (8 << 16), 8 | (8 << 16), 2u));
    std::vector<texture::Texel> decoded;
    std::vector<std::uint8_t> tiled(64 * 4);
    memory.Read(dst, tiled.data(), tiled.size());
    CHECK(texture::DecodeImage(texture::Format::RGBA8, texture::Layout::Morton8x8, tiled.data(),
                               tiled.size(), 8, 8, decoded));
    CHECK_EQ(decoded.size(), 64u);
    for (unsigned i = 0; i < 64; ++i)
        CHECK(decoded[i] == source[i]);

    // Scaled transfers and scaling flags are rejected (wiki G05 gap).
    CHECK(!RunDisplayTransfer(memory, src, dst, 8 | (8 << 16), 4 | (4 << 16), 0));
    CHECK(!RunDisplayTransfer(memory, src, dst, 8 | (8 << 16), 8 | (8 << 16), 1u << 24));
    CHECK(!RunDisplayTransfer(memory, 0x20000000u, dst, 8 | (8 << 16), 8 | (8 << 16), 0));
}

void test_solid_triangle_exact()
{
    begin("solid-triangle-rasterises-with-exact-colours");
    Memory memory(kVram, 0x10000);
    Surface target;
    target.base = kVram;
    target.width = 8;
    target.height = 8;
    target.stride = 32;
    target.format = ColorFormat::RGBA8;

    RenderVertex a, b, c;
    // Lower-left half of the surface (screen corners (0,8), (8,8), (0,0)).
    a.position = {-1.0f, -1.0f, 0.0f, 1.0f};
    b.position = {1.0f, -1.0f, 0.0f, 1.0f};
    c.position = {-1.0f, 1.0f, 0.0f, 1.0f};
    a.color = b.color = c.color = {10.0f, 20.0f, 30.0f, 255.0f};
    RasteriseTriangle(a, b, c, memory, target);

    std::vector<texture::Texel> pixels;
    CHECK(ReadSurfaceRgba(memory, target, pixels));
    CHECK_EQ(pixels.size(), 64u);
    // Inside the hypotenuse (px < py): exact colour.
    CHECK_EQ(pixels[7 * 8 + 0].r, 10);
    CHECK_EQ(pixels[7 * 8 + 0].g, 20);
    CHECK_EQ(pixels[7 * 8 + 0].b, 30);
    CHECK_EQ(pixels[7 * 8 + 0].a, 255);
    CHECK_EQ(pixels[6 * 8 + 2].b, 30);
    // Outside: untouched surface.
    CHECK_EQ(pixels[0 * 8 + 7].r, 0);
    CHECK_EQ(pixels[0 * 8 + 7].a, 0);
    CHECK_EQ(pixels[3 * 8 + 6].b, 0);
}

} // namespace

int main()
{
    test_command_word_format();
    test_queue_fifo_and_command_kinds();
    test_queue_region_layout();
    test_queue_wraparound();
    test_queue_full_behaviour();
    test_queue_header_accounting();
    test_queue_stop_after_and_halt_flag();
    test_framebuffer_flush_command();
    test_error_and_unknown_commands();
    test_interrupt_list_layout();
    test_interrupt_masks();
    test_interrupt_routing();
    test_interrupt_wakeups();
    test_interrupt_overflow_accounting();
    test_interrupt_drain_wraps();
    test_setbufferswap_validation();
    test_swap_on_next_vblank();
    test_double_buffered_presentation();
    test_readback_rgba8();
    test_color_formats();
    test_display_transfer();
    test_solid_triangle_exact();
    return finish();
}
