/*
 * ps5-3ds - PSDS guest OS service layer: kernel SVC table.
 * Copyright (C) 2026 BlackBearReloaded
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The SVC surface a game uses at startup and during play (wiki/21 K02-K04,
 * 3dbrew "SVC" / "Kernel ABI"). Numbers and signatures follow the 3dbrew
 * table where implemented; unknown numbers return err::invalid_svc and
 * known-but-absent calls return err::unimplemented - nothing crashes.
 *
 * Threads here are fake guest threads: logical objects with priorities and
 * handles, driven either by a host thread (Kernel::spawn) or by the test
 * driver itself (Kernel::set_current). Blocking calls (SleepThread,
 * WaitSynchronization, SendSyncRequest) block against the VIRTUAL clock and
 * the object state - tests advance time explicitly with
 * Kernel::advance_ticks, so no wall-clock waiting is ever required.
 */
#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "ipc.hpp"
#include "result.hpp"
#include "services.hpp"
#include "trace.hpp"

namespace psds::runtime
{

// 3DS ARM11 clock, the tick rate of svcGetSystemTick.
inline constexpr std::uint64_t kernel_tick_hz = 268111856;

constexpr std::uint64_t ns_to_ticks(std::int64_t nanoseconds)
{
    return nanoseconds <= 0
               ? 0
               : static_cast<std::uint64_t>(nanoseconds) * kernel_tick_hz /
                     1000000000ull;
}

enum class HandleType
{
    none,
    thread,
    event,
    mutex_handle,
    semaphore,
    timer,
    session,
    shared_memory,
};

// Reset types (libctru ResetType / 3dbrew timer-reset description).
inline constexpr u32 reset_oneshot = 0;
inline constexpr u32 reset_sticky = 1;
inline constexpr u32 reset_pulse = 2;

enum class ThreadState
{
    ready,
    sleeping,
    waiting,
    running,
    exited,
};

struct KThread
{
    u32 id{0};
    s32 priority{0x30};
    s32 processor{0};
    u32 entry{0};
    u32 arg{0};
    u32 stack_top{0};
    ThreadState state{ThreadState::ready};
    std::uint64_t wake_tick{0};
};

struct KEvent
{
    std::string name;
    u32 reset_type{reset_oneshot};
    bool signaled{false};
};

struct KMutex
{
    std::string name;
    u32 owner{0}; // thread id, 0 = unowned
};

struct KSemaphore
{
    std::string name;
    s32 count{0};
    s32 maximum{0};
};

struct KTimer
{
    std::string name;
    u32 reset_type{reset_oneshot};
    bool armed{false};
    std::uint64_t expiry_tick{0};
    std::uint64_t interval_ticks{0};
};

struct KSession
{
    std::shared_ptr<Session> session;
};

struct KSharedMemory
{
    std::string name;
    u32 size{0};
};

// The message buffer SendSyncRequest carries: raw words in, raw words out.
struct IpcBuffer
{
    std::vector<u32> message;
    std::vector<u32> reply;
    const IpcBufferSource *source{nullptr};
};

// One SVC invocation: inputs mirror the Kernel_ABI register order
// (r0-r3, extended where the call has more arguments), outputs mirror
// r0-r1. Extra payloads ride along in `name` and `ipc`.
struct SvcCall
{
    std::uint64_t in[6]{};
    std::uint64_t out[2]{};
    std::string name;             // ConnectToPort port name
    IpcBuffer *ipc{nullptr};      // SendSyncRequest message
    std::vector<u32> handles;     // WaitSynchronizationN handle list
};

class Kernel : public ServiceHandleMint
{
  public:
    explicit Kernel(TraceLog &trace) : trace_(trace) {}
    ~Kernel() override;

    // The manager is wired after construction (it needs this kernel as its
    // handle mint).
    void attach_services(ServiceManager &services);

    // ---- handle table (ServiceHandleMint) -----------------------------
    u32 mint_shared_memory(const char *name, u32 size) override;
    u32 mint_event(const char *name) override;
    u32 mint_session(std::shared_ptr<Service> service) override;
    void release_session(u32 handle) override;

    // ---- SVC dispatch -------------------------------------------------
    // Routes through the table, emits one "svc" trace line per call and
    // fills call.out[0] with the result.
    Result call_svc(u32 number, SvcCall &call);
    const char *svc_name(u32 number) const;
    CmdStatus svc_status(u32 number) const;

    // ---- fake-thread control -----------------------------------------
    // Creates the thread object; returns its handle. Body runs on spawn.
    Result create_thread(u32 priority, u32 entry, u32 arg, u32 stack_top,
                         s32 processor, u32 &out_handle);
    // Runs the thread body on a host thread with the virtual clock.
    Result spawn(u32 handle, std::function<void(Kernel &, KThread &)> body);
    // Makes `handle` the current thread for SVC calls made by the driver.
    Result set_current_thread(u32 handle);
    u32 current_thread() const;
    ThreadState thread_state(u32 handle) const;
    s32 thread_priority(u32 handle) const;
    void join_all(); // joins every spawned host thread

    // ---- virtual clock ------------------------------------------------
    std::uint64_t ticks() const;
    // Advances time, wakes expired sleeps/timers and re-evaluates waits.
    void advance_ticks(std::uint64_t ticks);

    // ---- typed conveniences (tests and glue) --------------------------
    Result close_handle(u32 handle);
    Result signal_event(u32 handle);
    Result clear_event(u32 handle);
    Result wait_synchronization(u32 handle, std::int64_t timeout_ns);
    Result wait_synchronization_n(const std::vector<u32> &handles, bool wait_all,
                                  std::int64_t timeout_ns, s32 &out_index);
    Result send_sync_request(u32 handle, IpcBuffer &buffer);
    Result connect_to_port(const std::string &name, u32 &out_handle);
    // Serves queued service requests (the real sysmodule side).
    std::size_t pump_services();

  private:
    struct KObject
    {
        HandleType type{HandleType::none};
        std::string name;
        // Cleared by close_handle: waiters wake with err::cancelled.
        std::shared_ptr<std::atomic<bool>> alive;
        std::shared_ptr<KThread> thread;
        std::shared_ptr<KEvent> event;
        std::shared_ptr<KMutex> mutex;
        std::shared_ptr<KSemaphore> semaphore;
        std::shared_ptr<KTimer> timer;
        std::shared_ptr<KSession> session;
        std::shared_ptr<KSharedMemory> shared_memory;
    };

    Result svc_create_thread(SvcCall &call);
    Result svc_exit_thread(SvcCall &call);
    Result svc_sleep_thread(SvcCall &call);
    Result svc_get_thread_priority(SvcCall &call);
    Result svc_set_thread_priority(SvcCall &call);
    Result svc_create_mutex(SvcCall &call);
    Result svc_release_mutex(SvcCall &call);
    Result svc_create_semaphore(SvcCall &call);
    Result svc_release_semaphore(SvcCall &call);
    Result svc_create_event(SvcCall &call);
    Result svc_signal_event(SvcCall &call);
    Result svc_clear_event(SvcCall &call);
    Result svc_create_timer(SvcCall &call);
    Result svc_set_timer(SvcCall &call);
    Result svc_close_handle(SvcCall &call);
    Result svc_wait_one(SvcCall &call);
    Result svc_wait_many(SvcCall &call);
    Result svc_duplicate_handle(SvcCall &call);
    Result svc_get_system_tick(SvcCall &call);
    Result svc_connect_to_port(SvcCall &call);
    Result svc_send_sync_request(SvcCall &call);

    u32 add_object(KObject object);
    bool object_for(u32 handle, HandleType type, KObject &out) const;
    std::shared_ptr<KThread> thread_of(u32 handle) const;
    std::shared_ptr<KThread> current_locked() const;
    // Wait primitives, all under state_mutex_.
    Result wait_one(const KObject &object, std::int64_t timeout_ns);
    Result wait_many(const std::vector<KObject> &objects, bool wait_all,
                     std::int64_t timeout_ns, s32 &out_index);
    bool consume_locked(KObject &object, bool &rearm);
    std::uint64_t deadline_for(std::int64_t timeout_ns) const;
    Result park_until(std::uint64_t wake_tick);

    TraceLog &trace_;
    ServiceManager *services_{nullptr};

    mutable std::mutex state_mutex_;
    std::condition_variable wake_;
    std::map<u32, KObject> handles_;
    std::shared_ptr<KThread> current_;
    std::uint64_t ticks_{0};
    u32 next_handle_{1};
    u32 next_thread_id_{1};

    std::vector<std::thread> host_threads_;
    std::mutex host_mutex_;
};

// Assembles the whole guest OS service layer: trace log, virtual FS with a
// caller-supplied mount set, MMIO map, services and kernel. Tests build one
// of these and talk to it.
class GuestOs
{
  public:
    GuestOs();

    TraceLog &trace() { return trace_; }
    Vfs &fs() { return fs_; }
    IoMap &io() { return io_; }
    HidSharedPage &hid() { return hid_; }
    GpuFramebufferRegs &fb() { return fb_; }
    LcdDevice &lcd() { return lcd_; }
    TimerDevice &timer() { return timer_; }
    ServiceManager &services() { return *services_; }
    Kernel &kernel() { return kernel_; }

  private:
    TraceLog trace_;
    Vfs fs_;
    HidSharedPage hid_;
    GpuFramebufferRegs fb_;
    LcdDevice lcd_;
    TimerDevice timer_;
    IoMap io_;
    Kernel kernel_;
    std::unique_ptr<ServiceManager> services_;
};

} // namespace psds::runtime
