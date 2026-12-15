/*
 * ps5-3ds - host tests: thread-safe request queues under real concurrency.
 * Copyright (C) 2026 BlackBearReloaded
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <atomic>
#include <thread>
#include <vector>

#include "guest_fixture.hpp"
#include "harness.hpp"

using namespace psds::runtime;

TEST("the request queue serves producers and consumers on host threads",
     queue_thread_safety)
{
    RequestQueue queue;
    std::atomic<int> served{0};
    std::vector<std::thread> workers;
    for (int w = 0; w < 2; ++w)
        workers.emplace_back([&queue, &served] {
            for (;;)
            {
                auto message = queue.take(std::chrono::milliseconds(50));
                if (message == nullptr)
                    return;
                message->complete({0x00000000, 0x00000000}, OK);
                ++served;
            }
        });

    std::vector<std::thread> producers;
    for (int p = 0; p < 4; ++p)
        producers.emplace_back([&queue] {
            for (int i = 0; i < 25; ++i)
            {
                auto message = std::make_shared<RequestMessage>();
                message->message = {ipc_header(0x0001, 0, 0)};
                queue.submit(message);
                message->wait();
            }
        });

    for (auto &thread : producers)
        thread.join();
    for (auto &thread : workers)
        thread.join();
    CHECK(served.load() == 100);
}

TEST("concurrent service calls all get their own replies",
     concurrent_service_calls)
{
    fixture::GuestFixture f;
    auto ptm = f.connect("ptm:u");
    auto soc = f.connect("soc:U");
    CHECK(ptm != nullptr);
    CHECK(soc != nullptr);

    std::atomic<int> successes{0};
    std::vector<std::thread> threads;
    for (int t = 0; t < 8; ++t)
        threads.emplace_back([&f, ptm, soc, &successes] {
            for (int i = 0; i < 25; ++i)
            {
                std::vector<fixture::StaticSlot> none;
                std::vector<u32> reply;
                Result error = OK;
                u32 expected = 0;
                if (i % 2 == 0)
                {
                    // ptm:u GetBatteryLevel (default level 3)
                    error = f.os.services().call(
                        ptm, {ipc_header(0x0007, 0, 0)}, f.guest, reply);
                    expected = 3;
                }
                else
                {
                    // soc:U gethostid (127.0.0.1)
                    error = f.os.services().call(
                        soc, {ipc_header(0x0016, 0, 0)}, f.guest, reply);
                    expected = 0x7F000001;
                }
                if (error == OK && reply.size() >= 3 && reply[2] == expected)
                    ++successes;
            }
        });
    for (auto &thread : threads)
        thread.join();
    CHECK(successes.load() == 200);
}

TEST("fake threads sending through the kernel share one request queue",
     concurrent_kernel_send)
{
    fixture::GuestFixture f;
    Kernel &kernel = f.os.kernel();
    u32 session = 0;
    CHECK(kernel.connect_to_port("ptm:u", session) == OK);

    std::atomic<int> done{0};
    for (int t = 0; t < 4; ++t)
    {
        u32 thread_handle = 0;
        CHECK(kernel.create_thread(0x30, 0, 0, 0, 0, thread_handle) == OK);
        CHECK(kernel.spawn(thread_handle,
                           [session, &done](Kernel &k, KThread &) {
                               for (int i = 0; i < 10; ++i)
                               {
                                   IpcBuffer buffer;
                                   buffer.message = {ipc_header(0x0007, 0, 0)};
                                   buffer.source = nullptr; // no guest here
                                   SvcCall call;
                                   call.in[0] = session;
                                   call.ipc = &buffer;
                                   const Result error =
                                       k.call_svc(0x32, call);
                                   // Defined error, no deadlock, no crash.
                                   if (error == err::invalid_session)
                                       ++done;
                               }
                           }) == OK);
    }
    kernel.join_all();
    CHECK(done.load() == 40);
}

TEST("trace lines from concurrent threads stay well-formed",
     concurrent_trace_lines)
{
    TraceLog log;
    std::vector<std::thread> threads;
    for (int t = 0; t < 4; ++t)
        threads.emplace_back([&log, t] {
            for (int i = 0; i < 50; ++i)
                log.emit(TraceKind::svc, "GetSystemTick", {}, 0, t);
        });
    for (auto &thread : threads)
        thread.join();

    const auto lines = log.lines();
    CHECK(lines.size() == 200);
    for (std::size_t i = 0; i < lines.size(); ++i)
    {
        const std::string expected =
            std::to_string(1000001 + i).substr(1); // 6-digit zero pad
        CHECK(lines[i].size() > 28);
        CHECK(lines[i].substr(0, 6) == expected);
    }
}
