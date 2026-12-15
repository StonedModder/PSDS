/*
 * ps5-3ds - host tests: kernel SVC table semantics with fake threads.
 * Copyright (C) 2026 BlackBearReloaded
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <atomic>
#include <string>
#include <thread>
#include <vector>

#include "guest_fixture.hpp"
#include "harness.hpp"

using namespace psds::runtime;
using fixture::GuestFixture;
using fixture::StaticSlot;

TEST("create_thread validates priority and hands out handles",
     svc_create_thread_semantics)
{
    GuestFixture f;
    Kernel &kernel = f.os.kernel();

    u32 handle = 0;
    CHECK(kernel.create_thread(0x30, 0x00100000, 0, 0x00200000, 0, handle) ==
          OK);
    CHECK(handle != 0);
    CHECK(kernel.thread_priority(handle) == 0x30);

    u32 bad = 0;
    CHECK(kernel.create_thread(0x10, 0, 0, 0, 0, bad) ==
          err::invalid_priority);
    CHECK(kernel.create_thread(0x40, 0, 0, 0, 0, bad) ==
          err::invalid_priority);
}

TEST("unknown SVC numbers return a defined error", svc_unknown_number)
{
    GuestFixture f;
    SvcCall call;
    CHECK(f.os.kernel().call_svc(0x77, call) == err::invalid_svc);
    CHECK(call.out[0] == err::invalid_svc);
    // Known but absent calls are defined too (SignalAndWait is stubbed on
    // retail, 3dbrew "SVC").
    SvcCall signal_and_wait;
    CHECK(f.os.kernel().call_svc(0x26, signal_and_wait) == err::unimplemented);
}

TEST("ExitThread marks the thread exited and wakes joiners",
     svc_exit_thread_semantics)
{
    GuestFixture f;
    Kernel &kernel = f.os.kernel();
    u32 handle = 0;
    CHECK(kernel.create_thread(0x30, 0, 0, 0, 0, handle) == OK);
    CHECK(kernel.set_current_thread(handle) == OK);

    SvcCall exit_call;
    CHECK(kernel.call_svc(0x09, exit_call) == OK);
    CHECK(kernel.thread_state(handle) == ThreadState::exited);

    // A waiter on the thread handle observes the exit immediately.
    CHECK(kernel.wait_synchronization(handle, 0) == OK);
}

TEST("GetSystemTick follows the virtual clock", svc_system_tick)
{
    GuestFixture f;
    f.os.kernel().advance_ticks(1000);
    SvcCall call;
    CHECK(f.os.kernel().call_svc(0x28, call) == OK);
    CHECK(call.out[0] == 1000);
    CHECK(call.out[1] == 0);
}

TEST("SleepThread parks until the virtual clock advances",
     svc_sleep_thread_semantics)
{
    GuestFixture f;
    Kernel &kernel = f.os.kernel();
    u32 handle = 0;
    CHECK(kernel.create_thread(0x30, 0, 0, 0, 0, handle) == OK);

    std::atomic<bool> slept{false};
    CHECK(kernel.spawn(handle, [&slept](Kernel &k, KThread &) {
        SvcCall call;
        call.in[0] = 1'000'000; // 1 ms
        (void)k.call_svc(0x0A, call);
        slept.store(true);
    }) == OK);

    // Let the spawned thread reach the sleep before advancing time.
    for (int i = 0; i < 50 && !slept; ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    CHECK(!slept);
    kernel.advance_ticks(ns_to_ticks(2'000'000));
    kernel.join_all();
    CHECK(slept);
}

TEST("oneshot events wake one wait and clear themselves", evt_oneshot)
{
    GuestFixture f;
    Kernel &kernel = f.os.kernel();
    u32 handle = 0;
    CHECK(kernel.create_thread(0x30, 0, 0, 0, 0, handle) == OK);
    CHECK(kernel.set_current_thread(handle) == OK);

    SvcCall create;
    create.in[0] = reset_oneshot;
    CHECK(kernel.call_svc(0x17, create) == OK);
    const u32 event = static_cast<u32>(create.out[1]);
    CHECK(event != 0);

    CHECK(kernel.wait_synchronization(event, 0) == err::timeout);
    CHECK(kernel.signal_event(event) == OK);
    CHECK(kernel.wait_synchronization(event, 0) == OK);
    // Consumed: a second wait times out.
    CHECK(kernel.wait_synchronization(event, 0) == err::timeout);
}

TEST("sticky events stay signaled until cleared", evt_sticky)
{
    GuestFixture f;
    Kernel &kernel = f.os.kernel();
    u32 thread = 0;
    CHECK(kernel.create_thread(0x30, 0, 0, 0, 0, thread) == OK);
    CHECK(kernel.set_current_thread(thread) == OK);

    SvcCall create;
    create.in[0] = reset_sticky;
    CHECK(kernel.call_svc(0x17, create) == OK);
    const u32 event = static_cast<u32>(create.out[1]);
    CHECK(kernel.signal_event(event) == OK);
    CHECK(kernel.wait_synchronization(event, 0) == OK);
    CHECK(kernel.wait_synchronization(event, 0) == OK);
    CHECK(kernel.clear_event(event) == OK);
    CHECK(kernel.wait_synchronization(event, 0) == err::timeout);
}

TEST("mutexes track their owner", mutex_ownership)
{
    GuestFixture f;
    Kernel &kernel = f.os.kernel();
    u32 owner = 0;
    u32 other = 0;
    CHECK(kernel.create_thread(0x30, 0, 0, 0, 0, owner) == OK);
    CHECK(kernel.create_thread(0x31, 0, 0, 0, 0, other) == OK);

    CHECK(kernel.set_current_thread(owner) == OK);
    SvcCall create;
    CHECK(kernel.call_svc(0x13, create) == OK); // initial count 0 = free
    const u32 mutex = static_cast<u32>(create.out[1]);

    // Acquire via wait.
    CHECK(kernel.wait_synchronization(mutex, 0) == OK);
    // Release from a different thread: refused.
    CHECK(kernel.set_current_thread(other) == OK);
    SvcCall release;
    release.in[0] = mutex;
    CHECK(kernel.call_svc(0x14, release) == err::not_owner);
    // While owned, the mutex does not signal for anyone.
    CHECK(kernel.wait_synchronization(mutex, 0) == err::timeout);
    // The owner releases it and the other thread acquires.
    CHECK(kernel.set_current_thread(owner) == OK);
    CHECK(kernel.call_svc(0x14, release) == OK);
    CHECK(kernel.set_current_thread(other) == OK);
    CHECK(kernel.wait_synchronization(mutex, 0) == OK);
}

TEST("semaphores count up and down", semaphore_counts)
{
    GuestFixture f;
    Kernel &kernel = f.os.kernel();
    u32 thread = 0;
    CHECK(kernel.create_thread(0x30, 0, 0, 0, 0, thread) == OK);
    CHECK(kernel.set_current_thread(thread) == OK);

    SvcCall create;
    create.in[0] = 1; // initial count
    create.in[1] = 2; // maximum
    CHECK(kernel.call_svc(0x15, create) == OK);
    const u32 sem = static_cast<u32>(create.out[1]);

    CHECK(kernel.wait_synchronization(sem, 0) == OK);
    CHECK(kernel.wait_synchronization(sem, 0) == err::timeout);

    SvcCall release;
    release.in[0] = sem;
    release.in[1] = 3; // over the maximum: refused
    CHECK(kernel.call_svc(0x16, release) == err::invalid_reset_type);
    release.in[1] = 1;
    CHECK(kernel.call_svc(0x16, release) == OK);
    CHECK(kernel.wait_synchronization(sem, 0) == OK);
}

TEST("armed timers wake waiters when the clock expires", timer_wakes_waiter)
{
    GuestFixture f;
    Kernel &kernel = f.os.kernel();
    u32 thread = 0;
    CHECK(kernel.create_thread(0x30, 0, 0, 0, 0, thread) == OK);
    CHECK(kernel.set_current_thread(thread) == OK);

    SvcCall create;
    create.in[0] = reset_oneshot;
    CHECK(kernel.call_svc(0x1A, create) == OK);
    const u32 timer = static_cast<u32>(create.out[1]);

    SvcCall set;
    set.in[0] = timer;
    set.in[1] = 1'000'000; // 1 ms initial (low)
    set.in[2] = 0;         // no interval
    set.in[3] = 0;
    set.in[4] = 0;
    CHECK(kernel.call_svc(0x1B, set) == OK);

    CHECK(kernel.wait_synchronization(timer, 0) == err::timeout);
    kernel.advance_ticks(ns_to_ticks(2'000'000));
    CHECK(kernel.wait_synchronization(timer, 0) == OK);
    // One-shot with no interval disarms after firing.
    CHECK(kernel.wait_synchronization(timer, 0) == err::timeout);
}

TEST("WaitSynchronizationN returns the lowest signaled index",
     svc_wait_n_semantics)
{
    GuestFixture f;
    Kernel &kernel = f.os.kernel();
    u32 thread = 0;
    CHECK(kernel.create_thread(0x30, 0, 0, 0, 0, thread) == OK);
    CHECK(kernel.set_current_thread(thread) == OK);

    SvcCall create;
    create.in[0] = reset_sticky;
    CHECK(kernel.call_svc(0x17, create) == OK);
    const u32 first = static_cast<u32>(create.out[1]);
    CHECK(kernel.call_svc(0x17, create) == OK);
    const u32 second = static_cast<u32>(create.out[1]);

    CHECK(kernel.signal_event(second) == OK);
    s32 index = -1;
    CHECK(kernel.wait_synchronization_n({first, second}, false, 0, index) ==
          OK);
    CHECK(index == 1);

    CHECK(kernel.signal_event(first) == OK);
    CHECK(kernel.wait_synchronization_n({first, second}, false, 0, index) ==
          OK);
    CHECK(index == 0);

    // wait_all succeeds only when every object is signalled at once; the
    // all-wait index output stays -1 (PSDS-defined).
    CHECK(kernel.clear_event(second) == OK);
    CHECK(kernel.wait_synchronization_n({first, second}, true, 0, index) ==
          err::timeout); // only `first` is signalled
    CHECK(kernel.signal_event(second) == OK);
    CHECK(kernel.wait_synchronization_n({first, second}, true, 0, index) ==
          OK);
    CHECK(index == -1);
}

TEST("closing a handle twice reports a defined error",
     close_handle_semantics)
{
    GuestFixture f;
    Kernel &kernel = f.os.kernel();
    u32 thread = 0;
    CHECK(kernel.create_thread(0x30, 0, 0, 0, 0, thread) == OK);
    CHECK(kernel.set_current_thread(thread) == OK);

    SvcCall create;
    create.in[0] = reset_sticky;
    CHECK(kernel.call_svc(0x17, create) == OK);
    const u32 event = static_cast<u32>(create.out[1]);
    CHECK(kernel.close_handle(event) == OK);
    CHECK(kernel.close_handle(event) == err::invalid_handle);
    CHECK(kernel.signal_event(event) == err::invalid_handle);
}

TEST("DuplicateHandle shares the object", duplicate_handle)
{
    GuestFixture f;
    Kernel &kernel = f.os.kernel();
    u32 thread = 0;
    CHECK(kernel.create_thread(0x30, 0, 0, 0, 0, thread) == OK);
    CHECK(kernel.set_current_thread(thread) == OK);

    SvcCall create;
    create.in[0] = reset_sticky;
    CHECK(kernel.call_svc(0x17, create) == OK);
    const u32 event = static_cast<u32>(create.out[1]);

    SvcCall dup;
    dup.in[0] = event;
    CHECK(kernel.call_svc(0x27, dup) == OK);
    const u32 copy = static_cast<u32>(dup.out[1]);
    CHECK(copy != event);
    CHECK(kernel.signal_event(copy) == OK);
    CHECK(kernel.wait_synchronization(event, 0) == OK);
}

TEST("ConnectToPort and SendSyncRequest route through the SVC table",
     svc_connect_and_send)
{
    GuestFixture f;
    Kernel &kernel = f.os.kernel();
    u32 thread = 0;
    CHECK(kernel.create_thread(0x30, 0, 0, 0, 0, thread) == OK);
    CHECK(kernel.set_current_thread(thread) == OK);

    // ConnectToPort resolves kernel ports: the service manager port is the
    // one a title connects to.
    SvcCall connect;
    connect.name = "srv:";
    CHECK(kernel.call_svc(0x2D, connect) == OK);
    const u32 srv = static_cast<u32>(connect.out[1]);
    CHECK(srv != 0);

    // Service names are NOT ports any more: the shortcut is gone.
    SvcCall shortcut;
    shortcut.name = "ptm:u";
    CHECK(kernel.call_svc(0x2D, shortcut) == err::service_not_found);

    SvcCall unknown;
    unknown.name = "nope:U";
    CHECK(kernel.call_svc(0x2D, unknown) == err::service_not_found);

    // srv: RegisterClient + GetServiceHandle resolves "ptm:u" by name.
    std::vector<StaticSlot> none;
    IpcBuffer setup;
    setup.message = {ipc_header(0x0001, 0, 0)};
    setup.source = &f.guest;
    SvcCall setup_call;
    setup_call.in[0] = srv;
    setup_call.ipc = &setup;
    CHECK(kernel.call_svc(0x32, setup_call) == OK);

    std::vector<StaticSlot> name{{0, 8, {'p', 't', 'm', ':', 'u', 0, 0, 0}, 0}};
    const std::vector<u32> get_service =
        f.build(0x0005, {}, name);
    IpcBuffer resolve;
    resolve.message = get_service;
    resolve.source = &f.guest;
    SvcCall resolve_call;
    resolve_call.in[0] = srv;
    resolve_call.ipc = &resolve;
    CHECK(kernel.call_svc(0x32, resolve_call) == OK);
    const std::vector<u32> &reply = resolve.reply;
    // Response: header, result, handle descriptor, handle.
    CHECK(reply.size() == 4);
    CHECK(reply[1] == OK);
    const u32 ptm_session = reply[3];
    CHECK(ptm_session != 0);

    IpcBuffer buffer;
    buffer.message = {ipc_header(0x0007, 0, 0)}; // GetBatteryLevel
    buffer.source = &f.guest;
    SvcCall send;
    send.in[0] = ptm_session;
    send.ipc = &buffer;
    CHECK(kernel.call_svc(0x32, send) == OK);
    CHECK(buffer.reply.size() == 3); // header, result, battery
    CHECK(buffer.reply[1] == OK);
    CHECK(buffer.reply[2] == 3); // default battery level
}

TEST("the SVC trace records one line per call with the shared format",
     svc_trace_lines)
{
    GuestFixture f;
    Kernel &kernel = f.os.kernel();
    u32 thread = 0;
    CHECK(kernel.create_thread(0x30, 0, 0, 0, 0, thread) == OK);
    CHECK(kernel.set_current_thread(thread) == OK);
    SvcCall call;
    CHECK(kernel.call_svc(0x28, call) == OK);

    const auto lines = f.os.trace().lines();
    bool saw_tick = false;
    for (const auto &line : lines)
    {
        // 000001 000000000000 t000 svc Name ...
        CHECK(line.size() > 28);
        CHECK(line.substr(25, 3) == "svc");
        if (line.find("GetSystemTick") != std::string::npos)
            saw_tick = true;
    }
    CHECK(saw_tick);
}
