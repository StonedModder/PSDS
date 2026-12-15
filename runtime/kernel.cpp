/*
 * ps5-3ds - PSDS guest OS service layer: kernel SVC table.
 * Copyright (C) 2026 BlackBearReloaded
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "kernel.hpp"

#include <chrono>
#include <cstdio>

namespace psds::runtime
{

namespace
{

// Safety bound for host waits: the virtual clock only moves when a test or
// the guest driver advances it, so a wait that never gets its clock tick
// must fail loudly instead of hanging the process.
constexpr std::chrono::milliseconds wall_guard{5000};

std::string hex8(std::uint64_t value)
{
    char buffer[19];
    std::snprintf(buffer, sizeof(buffer), "0x%08llX",
                  static_cast<unsigned long long>(value & 0xFFFFFFFFull));
    return buffer;
}

struct SvcSpec
{
    u32 number;
    const char *name;
    CmdStatus status;
};

// 3dbrew "SVC" table: numbers and signatures per the Kernel ABI page.
const std::vector<SvcSpec> &svc_table()
{
    static const std::vector<SvcSpec> table = {
        {0x01, "ControlMemory", CmdStatus::unavailable},   // K01 slice
        {0x02, "QueryMemory", CmdStatus::unavailable},     // K01 slice
        {0x03, "ExitProcess", CmdStatus::implemented},
        {0x08, "CreateThread", CmdStatus::implemented},
        {0x09, "ExitThread", CmdStatus::implemented},
        {0x0A, "SleepThread", CmdStatus::implemented},
        {0x0B, "GetThreadPriority", CmdStatus::implemented},
        {0x0C, "SetThreadPriority", CmdStatus::implemented},
        {0x11, "GetCurrentProcessorNumber", CmdStatus::generic},
        {0x13, "CreateMutex", CmdStatus::implemented},
        {0x14, "ReleaseMutex", CmdStatus::implemented},
        {0x15, "CreateSemaphore", CmdStatus::implemented},
        {0x16, "ReleaseSemaphore", CmdStatus::implemented},
        {0x17, "CreateEvent", CmdStatus::implemented},
        {0x18, "SignalEvent", CmdStatus::implemented},
        {0x19, "ClearEvent", CmdStatus::implemented},
        {0x1A, "CreateTimer", CmdStatus::implemented},
        {0x1B, "SetTimer", CmdStatus::implemented},
        {0x23, "CloseHandle", CmdStatus::implemented},
        {0x24, "WaitSynchronization1", CmdStatus::implemented},
        {0x25, "WaitSynchronizationN", CmdStatus::partial}, // wait_all = error
        {0x26, "SignalAndWait", CmdStatus::unavailable},     // retail stub
        {0x27, "DuplicateHandle", CmdStatus::implemented},
        {0x28, "GetSystemTick", CmdStatus::implemented},
        {0x29, "GetHandleInfo", CmdStatus::generic},
        {0x2A, "GetSystemInfo", CmdStatus::generic},
        {0x2B, "GetProcessInfo", CmdStatus::generic},
        {0x2C, "GetThreadInfo", CmdStatus::generic},
        {0x2D, "ConnectToPort", CmdStatus::implemented},
        {0x32, "SendSyncRequest", CmdStatus::implemented},
    };
    return table;
}

} // namespace

Kernel::~Kernel()
{
    join_all();
}

void Kernel::attach_services(ServiceManager &services)
{
    services_ = &services;
}

// -----------------------------------------------------------------------
// Handle table / ServiceHandleMint
// -----------------------------------------------------------------------

u32 Kernel::add_object(KObject object)
{
    object.alive = std::make_shared<std::atomic<bool>>(true);
    std::lock_guard<std::mutex> lock(state_mutex_);
    const u32 handle = next_handle_++;
    handles_[handle] = std::move(object);
    return handle;
}

bool Kernel::object_for(u32 handle, HandleType type, KObject &out) const
{
    std::lock_guard<std::mutex> lock(state_mutex_);
    const auto at = handles_.find(handle);
    if (at == handles_.end() || (type != HandleType::none && at->second.type != type))
        return false;
    out = at->second;
    return true;
}

std::shared_ptr<KThread> Kernel::thread_of(u32 handle) const
{
    KObject object;
    if (!object_for(handle, HandleType::thread, object))
        return nullptr;
    return object.thread;
}

std::shared_ptr<KThread> Kernel::current_locked() const { return current_; }

u32 Kernel::mint_shared_memory(const char *name, u32 size)
{
    KObject object;
    object.type = HandleType::shared_memory;
    object.name = name;
    object.shared_memory = std::make_shared<KSharedMemory>();
    object.shared_memory->name = name;
    object.shared_memory->size = size;
    return add_object(std::move(object));
}

u32 Kernel::mint_event(const char *name)
{
    KObject object;
    object.type = HandleType::event;
    object.name = name;
    object.event = std::make_shared<KEvent>();
    object.event->name = name;
    object.event->reset_type = reset_oneshot;
    return add_object(std::move(object));
}

u32 Kernel::mint_session(std::shared_ptr<Service> service)
{
    if (services_ == nullptr)
        return 0;
    KObject object;
    object.type = HandleType::session;
    object.name = service->name();
    object.session = std::make_shared<KSession>();
    object.session->session = services_->open_session(std::move(service));
    return add_object(std::move(object));
}

void Kernel::release_session(u32 handle)
{
    KObject object;
    if (!object_for(handle, HandleType::session, object))
        return;
    if (services_ != nullptr)
        services_->close_session(object.session->session->id);
    close_handle(handle);
}

// -----------------------------------------------------------------------
// SVC dispatch
// -----------------------------------------------------------------------

const char *Kernel::svc_name(u32 number) const
{
    for (const auto &spec : svc_table())
        if (spec.number == number)
            return spec.name;
    return "UnknownSVC";
}

CmdStatus Kernel::svc_status(u32 number) const
{
    for (const auto &spec : svc_table())
        if (spec.number == number)
            return spec.status;
    return CmdStatus::unavailable;
}

Result Kernel::call_svc(u32 number, SvcCall &call)
{
    call.out[0] = 0;
    call.out[1] = 0;

    const SvcSpec *spec = nullptr;
    for (const auto &entry : svc_table())
        if (entry.number == number)
            spec = &entry;

    Result result = err::invalid_svc;
    if (spec == nullptr)
    {
        trace_.emit(TraceKind::svc, "UnknownSVC",
                    {{"num", hex8(number)}}, result,
                    current_ != nullptr ? static_cast<std::int32_t>(current_->id)
                                        : 0);
        call.out[0] = result;
        return result;
    }

    switch (number)
    {
    case 0x01: // ControlMemory
    case 0x02: // QueryMemory
    case 0x26: // SignalAndWait (retail stub)
        result = err::unimplemented;
        break;
    case 0x03: // ExitProcess
    {
        std::lock_guard<std::mutex> lock(state_mutex_);
        for (auto &entry : handles_)
            if (entry.second.type == HandleType::thread &&
                entry.second.thread->state != ThreadState::exited)
                entry.second.thread->state = ThreadState::exited;
        wake_.notify_all();
        result = OK;
        break;
    }
    case 0x08:
        result = svc_create_thread(call);
        break;
    case 0x09:
        result = svc_exit_thread(call);
        break;
    case 0x0A:
        result = svc_sleep_thread(call);
        break;
    case 0x0B:
        result = svc_get_thread_priority(call);
        break;
    case 0x0C:
        result = svc_set_thread_priority(call);
        break;
    case 0x11: // GetCurrentProcessorNumber (generic)
        call.out[1] = current_ != nullptr
                          ? static_cast<std::uint64_t>(current_->processor)
                          : 0;
        result = OK;
        break;
    case 0x13:
        result = svc_create_mutex(call);
        break;
    case 0x14:
        result = svc_release_mutex(call);
        break;
    case 0x15:
        result = svc_create_semaphore(call);
        break;
    case 0x16:
        result = svc_release_semaphore(call);
        break;
    case 0x17:
        result = svc_create_event(call);
        break;
    case 0x18:
        result = svc_signal_event(call);
        break;
    case 0x19:
        result = svc_clear_event(call);
        break;
    case 0x1A:
        result = svc_create_timer(call);
        break;
    case 0x1B:
        result = svc_set_timer(call);
        break;
    case 0x23:
        result = svc_close_handle(call);
        break;
    case 0x24:
        result = svc_wait_one(call);
        break;
    case 0x25:
        result = svc_wait_many(call);
        break;
    case 0x27:
        result = svc_duplicate_handle(call);
        break;
    case 0x28:
        result = svc_get_system_tick(call);
        break;
    case 0x29: // GetHandleInfo (generic)
    case 0x2A: // GetSystemInfo (generic)
    case 0x2B: // GetProcessInfo (generic)
    case 0x2C: // GetThreadInfo (generic)
        call.out[1] = 0;
        result = OK;
        break;
    case 0x2D:
        result = svc_connect_to_port(call);
        break;
    case 0x32:
        result = svc_send_sync_request(call);
        break;
    default:
        result = err::invalid_svc;
        break;
    }

    if (number != 0x28) // GetSystemTick returns ticks, not a Result
        call.out[0] = result;

    TraceArgs args{{"arg0", hex8(call.in[0])},
                   {"arg1", hex8(call.in[1])},
                   {"arg2", hex8(call.in[2])},
                   {"arg3", hex8(call.in[3])}};
    if (!call.name.empty())
        args.emplace_back("name", call.name);
    const std::uint32_t logged =
        number == 0x28 ? static_cast<std::uint32_t>(call.out[0] & 0xFFFFFFFFull)
                       : result;
    trace_.emit(TraceKind::svc, spec->name, args, logged,
                current_ != nullptr ? static_cast<std::int32_t>(current_->id) : 0);
    return result;
}

// -----------------------------------------------------------------------
// Fake threads and the virtual clock
// -----------------------------------------------------------------------

Result Kernel::create_thread(u32 priority, u32 entry, u32 arg, u32 stack_top,
                             s32 processor, u32 &out_handle)
{
    if (priority < 0x18 || priority > 0x3F)
        return err::invalid_priority;
    KObject object;
    object.type = HandleType::thread;
    object.thread = std::make_shared<KThread>();
    {
        std::lock_guard<std::mutex> lock(state_mutex_);
        object.thread->id = next_thread_id_++;
    }
    object.thread->priority = static_cast<s32>(priority);
    object.thread->entry = entry;
    object.thread->arg = arg;
    object.thread->stack_top = stack_top;
    object.thread->processor = processor;
    out_handle = add_object(std::move(object));
    return OK;
}

Result Kernel::spawn(u32 handle, std::function<void(Kernel &, KThread &)> body)
{
    KObject object;
    if (!object_for(handle, HandleType::thread, object))
        return err::invalid_handle;
    std::lock_guard<std::mutex> lock(host_mutex_);
    host_threads_.emplace_back([this, object, body = std::move(body)]() {
        {
            std::lock_guard<std::mutex> guard(state_mutex_);
            current_ = object.thread;
            object.thread->state = ThreadState::running;
            trace_.set_tid(object.thread->id);
        }
        body(*this, *object.thread);
        {
            std::lock_guard<std::mutex> guard(state_mutex_);
            object.thread->state = ThreadState::exited;
            current_.reset();
        }
        wake_.notify_all();
    });
    return OK;
}

void Kernel::join_all()
{
    std::vector<std::thread> threads;
    {
        std::lock_guard<std::mutex> lock(host_mutex_);
        threads.swap(host_threads_);
    }
    for (auto &thread : threads)
        if (thread.joinable())
            thread.join();
}

Result Kernel::set_current_thread(u32 handle)
{
    auto thread = thread_of(handle);
    if (thread == nullptr)
        return err::invalid_handle;
    std::lock_guard<std::mutex> lock(state_mutex_);
    current_ = thread;
    if (thread->state == ThreadState::ready)
        thread->state = ThreadState::running;
    return OK;
}

u32 Kernel::current_thread() const
{
    std::lock_guard<std::mutex> lock(state_mutex_);
    return current_ != nullptr ? current_->id : 0;
}

ThreadState Kernel::thread_state(u32 handle) const
{
    auto thread = thread_of(handle);
    return thread != nullptr ? thread->state : ThreadState::exited;
}

s32 Kernel::thread_priority(u32 handle) const
{
    auto thread = thread_of(handle);
    return thread != nullptr ? thread->priority : -1;
}

std::uint64_t Kernel::ticks() const
{
    std::lock_guard<std::mutex> lock(state_mutex_);
    return ticks_;
}

void Kernel::advance_ticks(std::uint64_t amount)
{
    {
        std::lock_guard<std::mutex> lock(state_mutex_);
        ticks_ += amount;
    }
    wake_.notify_all();
}

std::uint64_t Kernel::deadline_for(std::int64_t timeout_ns) const
{
    return ticks_ + ns_to_ticks(timeout_ns);
}

Result Kernel::park_until(std::uint64_t wake_tick)
{
    std::unique_lock<std::mutex> lock(state_mutex_);
    const auto start = std::chrono::steady_clock::now();
    for (;;)
    {
        if (ticks_ >= wake_tick)
            return OK;
        if (std::chrono::steady_clock::now() - start > wall_guard)
            return err::timeout;
        wake_.wait_for(lock, std::chrono::milliseconds(20));
    }
}

bool Kernel::consume_locked(KObject &object, bool &rearm)
{
    rearm = false;
    switch (object.type)
    {
    case HandleType::event:
        if (!object.event->signaled)
            return false;
        if (object.event->reset_type != reset_sticky)
            object.event->signaled = false;
        return true;
    case HandleType::timer:
        if (!object.timer->armed || object.timer->expiry_tick > ticks_)
            return false;
        if (object.timer->interval_ticks > 0)
        {
            object.timer->expiry_tick += object.timer->interval_ticks;
            rearm = true;
        }
        else
        {
            object.timer->armed = false;
        }
        return true;
    case HandleType::mutex_handle:
        if (object.mutex->owner != 0)
            return false;
        object.mutex->owner =
            current_ != nullptr ? current_->id : 0xFFFFFFFFu;
        return true;
    case HandleType::semaphore:
        if (object.semaphore->count <= 0)
            return false;
        --object.semaphore->count;
        return true;
    case HandleType::thread:
        return object.thread->state == ThreadState::exited;
    default:
        return false;
    }
}

Result Kernel::wait_one(const KObject &object, std::int64_t timeout_ns)
{
    std::unique_lock<std::mutex> lock(state_mutex_);
    KObject copy = object;
    const std::uint64_t deadline =
        timeout_ns > 0 ? deadline_for(timeout_ns) : 0;
    const auto start = std::chrono::steady_clock::now();
    for (;;)
    {
        if (copy.alive != nullptr && !copy.alive->load())
            return err::cancelled;
        bool rearm = false;
        if (consume_locked(copy, rearm))
            return OK;
        if (timeout_ns == 0)
            return err::timeout;
        if (timeout_ns > 0 && ticks_ >= deadline)
            return err::timeout;
        if (std::chrono::steady_clock::now() - start > wall_guard)
            return err::timeout;
        wake_.wait_for(lock, std::chrono::milliseconds(20));
    }
}

Result Kernel::wait_many(const std::vector<KObject> &objects, bool wait_all,
                         std::int64_t timeout_ns, s32 &out_index)
{
    out_index = -1;
    if (wait_all)
        return err::unimplemented; // documented: wait_all not modelled yet
    if (objects.empty())
        return err::invalid_handle;

    std::unique_lock<std::mutex> lock(state_mutex_);
    std::vector<KObject> copies = objects;
    const std::uint64_t deadline =
        timeout_ns > 0 ? deadline_for(timeout_ns) : 0;
    const auto start = std::chrono::steady_clock::now();
    for (;;)
    {
        for (std::size_t i = 0; i < copies.size(); ++i)
        {
            if (copies[i].alive != nullptr && !copies[i].alive->load())
                return err::cancelled;
            bool rearm = false;
            if (consume_locked(copies[i], rearm))
            {
                out_index = static_cast<s32>(i);
                return OK;
            }
        }
        if (timeout_ns == 0)
            return err::timeout;
        if (timeout_ns > 0 && ticks_ >= deadline)
            return err::timeout;
        if (std::chrono::steady_clock::now() - start > wall_guard)
            return err::timeout;
        wake_.wait_for(lock, std::chrono::milliseconds(20));
    }
}

// -----------------------------------------------------------------------
// Typed conveniences
// -----------------------------------------------------------------------

Result Kernel::close_handle(u32 handle)
{
    std::lock_guard<std::mutex> lock(state_mutex_);
    const auto at = handles_.find(handle);
    if (at == handles_.end())
        return err::invalid_handle;
    if (at->second.alive != nullptr)
        at->second.alive->store(false);
    handles_.erase(at);
    wake_.notify_all();
    return OK;
}

Result Kernel::signal_event(u32 handle)
{
    KObject object;
    if (!object_for(handle, HandleType::event, object))
        return err::invalid_handle;
    {
        std::lock_guard<std::mutex> lock(state_mutex_);
        object.event->signaled = true;
    }
    wake_.notify_all();
    return OK;
}

Result Kernel::clear_event(u32 handle)
{
    KObject object;
    if (!object_for(handle, HandleType::event, object))
        return err::invalid_handle;
    std::lock_guard<std::mutex> lock(state_mutex_);
    object.event->signaled = false;
    return OK;
}

Result Kernel::wait_synchronization(u32 handle, std::int64_t timeout_ns)
{
    KObject object;
    if (!object_for(handle, HandleType::none, object))
        return err::invalid_handle;
    return wait_one(object, timeout_ns);
}

Result Kernel::wait_synchronization_n(const std::vector<u32> &handles,
                                      bool wait_all, std::int64_t timeout_ns,
                                      s32 &out_index)
{
    std::vector<KObject> objects;
    for (u32 handle : handles)
    {
        KObject object;
        if (!object_for(handle, HandleType::none, object))
            return err::invalid_handle;
        objects.push_back(std::move(object));
    }
    return wait_many(objects, wait_all, timeout_ns, out_index);
}

Result Kernel::send_sync_request(u32 handle, IpcBuffer &buffer)
{
    KObject object;
    if (!object_for(handle, HandleType::session, object))
        return err::invalid_handle;
    if (services_ == nullptr || buffer.source == nullptr)
        return err::invalid_session;

    auto request = services_->submit(object.session->session, buffer.message,
                                     *buffer.source);
    // Serve the queue inline so a single-threaded guest driver never
    // deadlocks; a concurrent service pump may beat us to it, which is fine.
    services_->pump();

    const auto start = std::chrono::steady_clock::now();
    while (!request->finished())
    {
        if (std::chrono::steady_clock::now() - start > wall_guard)
            return err::timeout;
        request->wait();
    }
    buffer.reply = request->reply;
    return request->error != OK ? request->error : OK;
}

Result Kernel::connect_to_port(const std::string &name, u32 &out_handle)
{
    if (services_ == nullptr)
        return err::invalid_session;
    auto session = services_->connect(name);
    if (session == nullptr)
        return err::service_not_found;
    KObject object;
    object.type = HandleType::session;
    object.name = name;
    object.session = std::make_shared<KSession>();
    object.session->session = std::move(session);
    out_handle = add_object(std::move(object));
    return OK;
}

std::size_t Kernel::pump_services()
{
    return services_ != nullptr ? services_->pump() : 0;
}

// -----------------------------------------------------------------------
// SVC handlers
// -----------------------------------------------------------------------

Result Kernel::svc_create_thread(SvcCall &call)
{
    // Kernel ABI: r0 priority, r1 entry, r2 arg, r3 stack_top, r4 processor.
    u32 handle = 0;
    const Result result =
        create_thread(static_cast<u32>(call.in[0]),
                      static_cast<u32>(call.in[1]), static_cast<u32>(call.in[2]),
                      static_cast<u32>(call.in[3]), static_cast<s32>(call.in[4]),
                      handle);
    if (result == OK)
        call.out[1] = handle;
    return result;
}

Result Kernel::svc_exit_thread(SvcCall &)
{
    std::lock_guard<std::mutex> lock(state_mutex_);
    if (current_ == nullptr)
        return err::invalid_handle;
    current_->state = ThreadState::exited;
    wake_.notify_all();
    return OK;
}

Result Kernel::svc_sleep_thread(SvcCall &call)
{
    const std::int64_t nanoseconds = static_cast<std::int64_t>(
        call.in[0] | (call.in[1] << 32));
    if (nanoseconds <= 0)
        return OK; // yield
    std::uint64_t wake_tick = 0;
    {
        std::lock_guard<std::mutex> lock(state_mutex_);
        if (current_ != nullptr)
            current_->state = ThreadState::sleeping;
        wake_tick = ticks_ + ns_to_ticks(nanoseconds);
    }
    const Result result = park_until(wake_tick);
    std::lock_guard<std::mutex> lock(state_mutex_);
    if (current_ != nullptr && current_->state == ThreadState::sleeping)
        current_->state = ThreadState::running;
    return result;
}

Result Kernel::svc_get_thread_priority(SvcCall &call)
{
    // Kernel ABI: r1 = handle, r1 out = priority.
    auto thread = thread_of(static_cast<u32>(call.in[1]));
    if (thread == nullptr)
        return err::invalid_handle;
    call.out[1] = static_cast<std::uint64_t>(thread->priority);
    return OK;
}

Result Kernel::svc_set_thread_priority(SvcCall &call)
{
    auto thread = thread_of(static_cast<u32>(call.in[0]));
    if (thread == nullptr)
        return err::invalid_handle;
    const auto priority = static_cast<u32>(call.in[1]);
    if (priority < 0x18 || priority > 0x3F)
        return err::invalid_priority;
    std::lock_guard<std::mutex> lock(state_mutex_);
    thread->priority = static_cast<s32>(priority);
    wake_.notify_all();
    return OK;
}

Result Kernel::svc_create_mutex(SvcCall &call)
{
    KObject object;
    object.type = HandleType::mutex_handle;
    object.mutex = std::make_shared<KMutex>();
    object.mutex->name = "mutex";
    object.mutex->owner = call.in[0] != 0
                              ? (current_ != nullptr ? current_->id
                                                     : 0xFFFFFFFFu)
                              : 0;
    call.out[1] = add_object(std::move(object));
    return OK;
}

Result Kernel::svc_release_mutex(SvcCall &call)
{
    KObject object;
    if (!object_for(static_cast<u32>(call.in[0]), HandleType::mutex_handle,
                    object))
        return err::invalid_handle;
    std::lock_guard<std::mutex> lock(state_mutex_);
    const u32 self = current_ != nullptr ? current_->id : 0xFFFFFFFFu;
    if (object.mutex->owner != self)
        return err::not_owner;
    object.mutex->owner = 0;
    wake_.notify_all();
    return OK;
}

Result Kernel::svc_create_semaphore(SvcCall &call)
{
    const auto initial = static_cast<s32>(call.in[0]);
    const auto maximum = static_cast<s32>(call.in[1]);
    if (initial < 0 || (maximum != 0 && initial > maximum))
        return err::invalid_reset_type;
    KObject object;
    object.type = HandleType::semaphore;
    object.semaphore = std::make_shared<KSemaphore>();
    object.semaphore->name = "semaphore";
    object.semaphore->count = initial;
    object.semaphore->maximum = maximum;
    call.out[1] = add_object(std::move(object));
    return OK;
}

Result Kernel::svc_release_semaphore(SvcCall &call)
{
    KObject object;
    if (!object_for(static_cast<u32>(call.in[0]), HandleType::semaphore,
                    object))
        return err::invalid_handle;
    const auto release = static_cast<s32>(call.in[1]);
    if (release <= 0)
        return err::invalid_reset_type;
    std::lock_guard<std::mutex> lock(state_mutex_);
    const s32 before = object.semaphore->count;
    if (object.semaphore->maximum != 0 &&
        before + release > object.semaphore->maximum)
        return err::invalid_reset_type;
    object.semaphore->count = before + release;
    call.out[1] = static_cast<std::uint64_t>(before);
    wake_.notify_all();
    return OK;
}

Result Kernel::svc_create_event(SvcCall &call)
{
    const auto reset_type = static_cast<u32>(call.in[0]);
    if (reset_type > reset_pulse)
        return err::invalid_reset_type;
    KObject object;
    object.type = HandleType::event;
    object.event = std::make_shared<KEvent>();
    object.event->name = "event";
    object.event->reset_type = reset_type;
    call.out[1] = add_object(std::move(object));
    return OK;
}

Result Kernel::svc_signal_event(SvcCall &call) { return signal_event(static_cast<u32>(call.in[0])); }

Result Kernel::svc_clear_event(SvcCall &call) { return clear_event(static_cast<u32>(call.in[0])); }

Result Kernel::svc_create_timer(SvcCall &call)
{
    const auto reset_type = static_cast<u32>(call.in[0]);
    if (reset_type > reset_pulse)
        return err::invalid_reset_type;
    KObject object;
    object.type = HandleType::timer;
    object.timer = std::make_shared<KTimer>();
    object.timer->name = "timer";
    object.timer->reset_type = reset_type;
    call.out[1] = add_object(std::move(object));
    return OK;
}

Result Kernel::svc_set_timer(SvcCall &call)
{
    // Kernel ABI: handle, initial_low, interval_low, initial_high,
    // interval_high (all timer values in nanoseconds).
    KObject object;
    if (!object_for(static_cast<u32>(call.in[0]), HandleType::timer, object))
        return err::invalid_handle;
    const std::uint64_t initial =
        (call.in[1] & 0xFFFFFFFFull) | ((call.in[3] & 0xFFFFFFFFull) << 32);
    const std::uint64_t interval =
        (call.in[2] & 0xFFFFFFFFull) | ((call.in[4] & 0xFFFFFFFFull) << 32);
    std::lock_guard<std::mutex> lock(state_mutex_);
    object.timer->interval_ticks = ns_to_ticks(static_cast<std::int64_t>(interval));
    object.timer->expiry_tick =
        ticks_ + ns_to_ticks(static_cast<std::int64_t>(initial));
    object.timer->armed = true;
    wake_.notify_all();
    return OK;
}

Result Kernel::svc_close_handle(SvcCall &call)
{
    return close_handle(static_cast<u32>(call.in[0]));
}

Result Kernel::svc_wait_one(SvcCall &call)
{
    // Kernel ABI: r0 handle, r2-r3 s64 timeout (-1 = infinite).
    const std::int64_t timeout_ns = static_cast<std::int64_t>(
        call.in[2] | (call.in[3] << 32));
    return wait_synchronization(static_cast<u32>(call.in[0]), timeout_ns);
}

Result Kernel::svc_wait_many(SvcCall &call)
{
    // PSDS contract: r0 count, r1 wait_all flag, r2-r3 timeout; handles
    // ride in call.handles (the recompiler glue copies the guest array).
    const std::int64_t timeout_ns = static_cast<std::int64_t>(
        call.in[2] | (call.in[3] << 32));
    s32 index = -1;
    const Result result =
        wait_synchronization_n(call.handles, call.in[1] != 0, timeout_ns, index);
    if (result == OK)
        call.out[1] = static_cast<std::uint64_t>(static_cast<std::uint32_t>(index));
    return result;
}

Result Kernel::svc_duplicate_handle(SvcCall &call)
{
    KObject object;
    if (!object_for(static_cast<u32>(call.in[0]), HandleType::none, object))
        return err::invalid_handle;
    std::lock_guard<std::mutex> lock(state_mutex_);
    const u32 handle = next_handle_++;
    handles_[handle] = object; // shares the object, keeps alive flag
    call.out[1] = handle;
    return OK;
}

Result Kernel::svc_get_system_tick(SvcCall &call)
{
    call.out[0] = ticks() & 0xFFFFFFFFull;
    call.out[1] = ticks() >> 32;
    return OK;
}

Result Kernel::svc_connect_to_port(SvcCall &call)
{
    u32 handle = 0;
    const Result result = connect_to_port(call.name, handle);
    if (result == OK)
        call.out[1] = handle;
    return result;
}

Result Kernel::svc_send_sync_request(SvcCall &call)
{
    if (call.ipc == nullptr)
        return err::invalid_address;
    IpcBuffer buffer;
    buffer.message = call.ipc->message;
    buffer.source = call.ipc->source;
    const Result result =
        send_sync_request(static_cast<u32>(call.in[0]), buffer);
    call.ipc->reply = buffer.reply;
    return result;
}

// -----------------------------------------------------------------------
// GuestOs assembly
// -----------------------------------------------------------------------

GuestOs::GuestOs()
    : hid_([this] { return kernel_.ticks(); }),
      timer_([this] { return kernel_.ticks(); }), io_(&trace_), kernel_(trace_)
{
    io_.map(io_hid_page_base, io_hid_page_size, hid_);
    io_.map(io_gpu_fb_base, io_gpu_fb_size, fb_);
    io_.map(io_lcd_base, io_lcd_size, lcd_);
    io_.map(io_timer_base, io_timer_size, timer_);

    ServiceHost host{trace_, fs_, hid_, fb_, lcd_, io_, kernel_};
    services_ = make_service_manager(host);
    kernel_.attach_services(*services_);
}

} // namespace psds::runtime
