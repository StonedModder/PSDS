/*
 * ps5-3ds - host tests: the guest memory model (ControlMemory/QueryMemory),
 * address arbiters, OutputDebugString and Break.
 * Copyright (C) 2026 BlackBearReloaded
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <atomic>
#include <thread>
#include <vector>

#include "guest_fixture.hpp"
#include "harness.hpp"

using namespace psds::runtime;
using fixture::GuestFixture;

TEST("QueryMemory reports the retail user-land regions", query_memory_regions)
{
    GuestFixture f;
    GuestMemoryMap &memory = f.os.kernel().memory();

    // ExeFS:/.code (3dbrew "Memory_layout": 0x00100000, 0x03F00000 max).
    const MemoryInfo code = memory.query(0x00100000);
    CHECK(code.base == 0x00100000);
    CHECK(code.size == 0x03F00000);
    CHECK(code.state == memstate::code);
    CHECK(code.perm == (memperm::read | memperm::execute));

    // IO registers and VRAM windows.
    const MemoryInfo io = memory.query(0x1EC00000);
    CHECK(io.base == 0x1EC00000);
    CHECK(io.size == 0x00400000);
    CHECK(io.state == memstate::io);
    CHECK(memory.query(0x1F000000).state == memstate::static_memory);

    // The main-thread stack sits at the top of the heap window (Locked).
    const MemoryInfo stack = memory.query(0x0FFFC000);
    CHECK(stack.base == 0x0FFFC000);
    CHECK(stack.size == 0x4000);
    CHECK(stack.state == memstate::locked);

    // The SVC wires it through: r2 = addr in, five words out.
    SvcCall call;
    call.in[2] = 0x1EC00000;
    CHECK(f.os.kernel().call_svc(0x02, call) == OK);
    CHECK(call.out[1] == 0x1EC00000);
    CHECK(call.out[4] == memstate::io);
    CHECK(call.out[5] == 0); // page flags, PSDS-fixed
}

TEST("ControlMemory allocates and frees heap memory", control_memory_heap)
{
    GuestFixture f;
    GuestMemoryMap &memory = f.os.kernel().memory();

    // MEMOP_ALLOC with RW permission: retail places heap blocks at the top
    // of the heap window.
    u32 out = 0;
    CHECK(memory.control(memop::alloc, 0x08000000, 0, 0x10000,
                         memperm::read | memperm::write, out) == OK);
    CHECK(out == 0x0BFF0000); // top-down placement
    const MemoryInfo block = memory.query(out);
    CHECK(block.base == out);
    CHECK(block.size == 0x10000);
    CHECK(block.state == memstate::private_memory);
    CHECK(block.perm == (memperm::read | memperm::write));

    // A second allocation lands just below the first.
    u32 second = 0;
    CHECK(memory.control(memop::alloc, 0x08000000, 0, 0x1000,
                         memperm::read | memperm::write, second) == OK);
    CHECK(second == 0x0BFEF000);

    // FREE gives the pages back to the free pool.
    CHECK(memory.control(memop::free, out, 0, 0x10000, 0, out) == OK);
    CHECK(memory.query(out).state == memstate::free);

    // Faults: misaligned addresses and sizes, execute permission, unknown
    // operations, freeing free memory.
    u32 ignored = 0;
    CHECK(memory.control(memop::alloc, 0x08000800, 0, 0x1000,
                         memperm::read | memperm::write, ignored) ==
          err::misaligned_address);
    CHECK(memory.control(memop::alloc, 0x08000000, 0, 0x800,
                         memperm::read | memperm::write, ignored) ==
          err::misaligned_size);
    CHECK(memory.control(memop::alloc, 0x08000000, 0, 0,
                         memperm::read | memperm::write, ignored) ==
          err::misaligned_size);
    CHECK(memory.control(memop::alloc, 0x08000000, 0, 0x1000,
                         memperm::read | memperm::write | memperm::execute,
                         ignored) == err::invalid_memory_op);
    CHECK(memory.control(0x77, 0x08000000, 0, 0x1000, memperm::read,
                         ignored) == err::invalid_memory_op);
    CHECK(memory.control(memop::free, 0x08000000, 0, 0x1000, 0, ignored) ==
          err::invalid_address); // never allocated

    // The SVC carries the same behavior (r0 op, r1-r4 args; r1 = out).
    SvcCall alloc;
    alloc.in[0] = memop::alloc;
    alloc.in[1] = 0x08000000;
    alloc.in[2] = 0;
    alloc.in[3] = 0x2000;
    alloc.in[4] = memperm::read | memperm::write;
    CHECK(f.os.kernel().call_svc(0x01, alloc) == OK);
    CHECK(alloc.out[1] == 0x0BFFE000); // above the 0x0BFEF000 block
}

TEST("ControlMemory linear allocations and mirror mappings",
     control_memory_mirrors)
{
    GuestFixture f;
    GuestMemoryMap &memory = f.os.kernel().memory();

    // MEMOP_ALLOC with MEMOP_LINEAR allocates in the linear window
    // (FCRAM+0 at 0x14000000); state CONTINUOUS per the retail kernel.
    u32 linear = 0;
    CHECK(memory.control(memop::alloc | memop::linear_flag, 0x14000000, 0,
                         0x2000, memperm::read | memperm::write,
                         linear) == OK);
    CHECK(linear == 0x14000000); // first-fit placement
    CHECK(memory.query(linear).state == memstate::continuous);

    // MEMOP_MAP mirrors a mapped source at a free target address: the
    // source becomes ALIASED, the mirror ALIAS (retail state layout).
    u32 heap = 0;
    CHECK(memory.control(memop::alloc, 0x08000000, 0, 0x3000,
                         memperm::read | memperm::write, heap) == OK);
    u32 mirror = 0;
    CHECK(memory.control(memop::map, 0x10000000, heap, 0x3000,
                         memperm::read | memperm::write, mirror) == OK);
    CHECK(mirror == 0x10000000);
    CHECK(memory.query(mirror).state == memstate::alias);
    CHECK(memory.query(heap).state == memstate::aliased);

    // MEMOP_UNMAP removes the mirror and restores the source state.
    u32 ignored = 0;
    CHECK(memory.control(memop::unmap, 0x10000000, heap, 0x3000, 0,
                         ignored) == OK);
    CHECK(memory.query(mirror).state == memstate::free);
    CHECK(memory.query(heap).state == memstate::private_memory);

    // MEMOP_PROT changes permissions on mapped memory only.
    CHECK(memory.control(memop::protect, heap, 0, 0x3000, memperm::read,
                         ignored) == OK);
    CHECK(memory.query(heap).perm == memperm::read);
    CHECK(memory.control(memop::protect, 0x12345000, 0, 0x1000,
                         memperm::read, ignored) ==
          err::invalid_memory_state);

    // Mirrors refuse overlapping ranges and non-private sources.
    CHECK(memory.control(memop::map, heap, heap, 0x1000,
                         memperm::read | memperm::write, ignored) ==
          err::invalid_address); // source and target overlap
    CHECK(memory.control(memop::map, 0x10000000, linear, 0x1000,
                         memperm::read | memperm::write, ignored) ==
          err::invalid_memory_state); // continuous is not private
}

TEST("ArbitrateAddress signals and wakes arbiter waiters", arbiter_signal_wait)
{
    GuestFixture f;
    Kernel &kernel = f.os.kernel();
    u32 arbiter = 0;
    SvcCall create;
    CHECK(kernel.call_svc(0x21, create) == OK);
    arbiter = static_cast<u32>(create.out[1]);
    CHECK(arbiter != 0);

    // The arbitration word lives in mapped memory.
    u32 out = 0;
    CHECK(kernel.memory().control(memop::alloc, 0x08000000, 0, 0x1000,
                                 memperm::read | memperm::write, out) == OK);
    const u32 addr = out + 0x100;
    CHECK(kernel.memory().write32(addr, 0));

    // DECREMENT_AND_WAIT_IF_LESS_THAN (type 2) with word 0 < 1: decrements
    // and waits. The waiter parks on the arbiter until a SIGNAL arrives.
    std::atomic<bool> waiter_done{false};
    std::atomic<Result> waiter_result{OK};
    u32 thread_handle = 0;
    CHECK(kernel.create_thread(0x30, 0, 0, 0, 0, thread_handle) == OK);
    CHECK(kernel.spawn(thread_handle,
                       [&, arbiter, addr](Kernel &k, KThread &) {
                           waiter_result.store(
                               k.arbitrate_address(arbiter, addr, 2, 1, -1));
                           waiter_done.store(true);
                       }) == OK);

    // The decrement lands before the wait: poll until it is visible.
    u32 word = 0;
    for (int i = 0; i < 100; ++i)
    {
        CHECK(kernel.memory().read32(addr, word));
        if (static_cast<s32>(word) == -1)
            break;
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    CHECK(static_cast<s32>(word) == -1); // decremented before waiting
    CHECK(!waiter_done.load());          // parked on the arbiter

    // SIGNAL (type 0) wakes up to `value` waiters on the address. Signal
    // in a loop so a waiter that registers late is still caught.
    for (int i = 0; i < 100 && !waiter_done.load(); ++i)
    {
        CHECK(kernel.arbitrate_address(arbiter, addr, 0, 1, -1) == OK);
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    kernel.join_all();
    CHECK(waiter_done.load());
    CHECK(waiter_result.load() == OK);

    // Timeout forms return err::timeout; invalid inputs are defined faults.
    CHECK(kernel.arbitrate_address(arbiter, addr, 3, 1, 0) == err::timeout);
    CHECK(kernel.arbitrate_address(arbiter, addr, 9, 1, 0) ==
          err::invalid_arbiter_type);
    CHECK(kernel.arbitrate_address(arbiter, addr + 1, 1, 1, -1) ==
          err::misaligned_address);
    CHECK(kernel.arbitrate_address(arbiter, 0x50000000, 1, 1, -1) ==
          err::invalid_address);
    SvcCall bad;
    bad.in[0] = 0x777;
    bad.in[1] = addr;
    bad.in[2] = 1;
    bad.in[3] = 1;
    CHECK(kernel.call_svc(0x22, bad) == err::invalid_handle);

    // A wait whose condition already holds returns immediately.
    CHECK(kernel.memory().write32(addr, 5));
    CHECK(kernel.arbitrate_address(arbiter, addr, 1, 3, -1) == OK);
}

TEST("OutputDebugString captures the guest string", output_debug_string)
{
    GuestFixture f;
    Kernel &kernel = f.os.kernel();
    SvcCall call;
    call.in[1] = 11;
    call.debug_string = "hello world";
    CHECK(kernel.call_svc(0x3D, call) == OK);
    CHECK(kernel.last_debug_string() == "hello world");

    // The trace carries the string through the shared line grammar
    // (the value charset allows '.', so spaces collapse to dots).
    bool logged = false;
    for (const auto &line : f.os.trace().lines())
        if (line.find("OutputDebugString") != std::string::npos &&
            line.find("hello.world") != std::string::npos)
            logged = true;
    CHECK(logged);

    // A negative length is refused (libctru requires positive).
    SvcCall bad;
    bad.in[1] = static_cast<std::uint64_t>(-1);
    CHECK(kernel.call_svc(0x3D, bad) == err::invalid_address);
}

TEST("Break stops the process with a recorded reason", break_stops_process)
{
    GuestFixture f;
    Kernel &kernel = f.os.kernel();
    u32 thread = 0;
    CHECK(kernel.create_thread(0x30, 0, 0, 0, 0, thread) == OK);
    CHECK(kernel.set_current_thread(thread) == OK);
    CHECK(!kernel.broken());

    SvcCall call;
    call.in[0] = 0xF00; // user break reason
    CHECK(kernel.call_svc(0x3C, call) == OK);
    CHECK(kernel.broken());
    CHECK(kernel.break_reason() == 0xF00);
    CHECK(kernel.thread_state(thread) == ThreadState::exited);
}
