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
    address_arbiter,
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

// Address arbiter (svcCreateAddressArbiter 0x21 / svcArbitrateAddress 0x22).
// Waiters park until ArbitrateAddress SIGNAL wakes them or their timeout
// expires; the arbitration wait is the "WaitSynchronizationArbiter" side of
// the contract (there is no separate retail SVC by that name — verified
// against the 3dbrew SVC table).
struct KAddressArbiter
{
    struct Waiter
    {
        u32 thread_id{0};
        u32 addr{0};
        bool signaled{false};
    };
    std::vector<Waiter> waiters;
};

// -----------------------------------------------------------------------
// Guest memory map (ControlMemory / QueryMemory, wiki/21 K01)
// -----------------------------------------------------------------------

// MemoryPermission / MemoryOperation / MemoryState values follow libctru's
// svc.h (which matches the retail kernel).
namespace memperm
{
inline constexpr u32 read = 1;
inline constexpr u32 write = 2;
inline constexpr u32 execute = 4;
} // namespace memperm

namespace memop
{
inline constexpr u32 free = 1;
inline constexpr u32 reserve = 2;
inline constexpr u32 alloc = 3;
inline constexpr u32 map = 4;
inline constexpr u32 unmap = 5;
inline constexpr u32 protect = 6;
inline constexpr u32 op_mask = 0xFF;
inline constexpr u32 region_app = 0x100;
inline constexpr u32 region_system = 0x200;
inline constexpr u32 region_base = 0x300;
inline constexpr u32 region_mask = 0xF00;
inline constexpr u32 linear_flag = 0x10000;
} // namespace memop

namespace memstate
{
inline constexpr u32 free = 0;
inline constexpr u32 reserved = 1;
inline constexpr u32 io = 2;
inline constexpr u32 static_memory = 3;
inline constexpr u32 code = 4;
inline constexpr u32 private_memory = 5;
inline constexpr u32 shared = 6;
inline constexpr u32 continuous = 7;
inline constexpr u32 aliased = 8;
inline constexpr u32 alias = 9;
inline constexpr u32 aliascode = 10;
inline constexpr u32 locked = 11;
} // namespace memstate

// QueryMemory output: the region descriptor covering an address. Adjacent
// regions with identical state/permission report as one region, exactly
// like the retail kernel's VMA view.
struct MemoryInfo
{
    u32 base{0};
    u32 size{0};
    u32 perm{0};
    u32 state{memstate::free};
};

// The guest address space a recompiled title sees (3dbrew "Memory_layout",
// ARM11 user-land table, default Old3DS memory mode 0). Regions start in
// their retail boot state and ControlMemory commits/reserves/frees them.
class GuestMemoryMap
{
  public:
    GuestMemoryMap();

    MemoryInfo query(u32 addr) const;
    // ControlMemory (SVC 0x01): returns the resulting address in out_addr.
    Result control(u32 operation, u32 addr0, u32 addr1, u32 size, u32 perm,
                   u32 &out_addr);

    // Sparse word storage for guest data words (arbitration values); only
    // valid inside mapped regions.
    bool read32(u32 addr, u32 &out) const;
    bool write32(u32 addr, u32 value);
    bool mapped(u32 addr) const;

    std::size_t region_count() const { return regions_.size(); }
    MemoryInfo region_at(std::size_t index) const;

  private:
    struct Region
    {
        u32 base{0};
        u32 size{0};
        u32 perm{0};
        u32 state{memstate::free};
        u32 saved_state{0};      // for ALIASED sources: state before ALIAS
        u32 mirror_source{0};    // for mirrors: base of the source region
        u32 mirror_count{0};     // for sources: number of live mirrors
    };

    std::vector<Region>::iterator find(u32 addr);
    std::vector<Region>::const_iterator find(u32 addr) const;
    // Splits regions so [addr, addr+size) is a run of whole regions; the
    // iterators span that run.
    Result split_range(u32 addr, u32 size,
                       std::vector<Region>::iterator &begin,
                       std::vector<Region>::iterator &end);

    std::vector<Region> regions_; // sorted, non-overlapping, page granular
    std::map<u32, u32> words_;    // sparse backing store, default 0
    u32 heap_end_{0};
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
// r0-r5 (QueryMemory publishes five). Extra payloads ride along in `name`,
// `debug_string` and `ipc`.
struct SvcCall
{
    std::uint64_t in[6]{};
    std::uint64_t out[8]{};
    std::string name;             // ConnectToPort port name
    std::string debug_string;     // OutputDebugString payload (glue-copied)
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
    // Ports only ("srv:" and kernel ports); service names resolve through
    // srv: GetServiceHandle, not here.
    Result connect_to_port(const std::string &name, u32 &out_handle);
    // Serves queued service requests (the real sysmodule side).
    std::size_t pump_services();

    // ---- memory model (ControlMemory / QueryMemory) -------------------
    GuestMemoryMap &memory() { return memory_; }
    const GuestMemoryMap &memory() const { return memory_; }

    // ---- address arbiters --------------------------------------------
    Result create_address_arbiter(u32 &out_handle);
    Result arbitrate_address(u32 arbiter, u32 addr, u32 type, s32 value,
                             std::int64_t timeout_ns);
    // The arbiter-side wait ("WaitSynchronizationArbiter"): blocks while
    // *(s32*)addr < value until a SIGNAL addresses it. Types 3/4 carry the
    // timeout; 1/2 wait forever.
    Result wait_synchronization_arbiter(u32 arbiter, u32 addr, u32 type,
                                        s32 value, std::int64_t timeout_ns);

    // ---- OutputDebugString / Break -----------------------------------
    // Debug strings ride in call.debug_string (the SVC glue copies guest
    // memory); negative lengths are refused.
    const std::string &last_debug_string() const { return last_debug_string_; }
    bool broken() const { return broken_; }
    u32 break_reason() const { return break_reason_; }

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
        std::shared_ptr<KAddressArbiter> arbiter;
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
    Result svc_control_memory(SvcCall &call);
    Result svc_query_memory(SvcCall &call);
    Result svc_create_address_arbiter(SvcCall &call);
    Result svc_arbitrate_address(SvcCall &call);
    Result svc_output_debug_string(SvcCall &call);
    Result svc_break(SvcCall &call);

    u32 add_object(KObject object);
    bool object_for(u32 handle, HandleType type, KObject &out) const;
    std::shared_ptr<KThread> thread_of(u32 handle) const;
    std::shared_ptr<KThread> current_locked() const;
    // Wait primitives, all under state_mutex_.
    Result wait_one(const KObject &object, std::int64_t timeout_ns);
    Result wait_many(const std::vector<KObject> &objects, bool wait_all,
                     std::int64_t timeout_ns, s32 &out_index);
    bool consume_locked(KObject &object, bool &rearm);
    // Non-consuming readiness probe (waitAll checks every object before
    // consuming any of them).
    bool ready_locked(const KObject &object) const;
    std::uint64_t deadline_for(std::int64_t timeout_ns) const;
    Result park_until(std::uint64_t wake_tick);
    void stop_all_threads_locked();

    TraceLog &trace_;
    ServiceManager *services_{nullptr};

    mutable std::mutex state_mutex_;
    std::condition_variable wake_;
    std::map<u32, KObject> handles_;
    std::shared_ptr<KThread> current_;
    std::uint64_t ticks_{0};
    u32 next_handle_{1};
    u32 next_thread_id_{1};
    GuestMemoryMap memory_;
    std::string last_debug_string_;
    bool broken_{false};
    u32 break_reason_{0};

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
