/*
 * ps5-3ds - PSDS guest OS service layer: service dispatch.
 * Copyright (C) 2026 BlackBearReloaded
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "services.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace psds::runtime
{

namespace
{

std::string hex16(u16 value)
{
    char buffer[7];
    std::snprintf(buffer, sizeof(buffer), "0x%04X", value);
    return buffer;
}

} // namespace

const char *cmd_status_name(CmdStatus status)
{
    switch (status)
    {
    case CmdStatus::implemented:
        return "implemented";
    case CmdStatus::partial:
        return "partial";
    case CmdStatus::generic:
        return "generic";
    case CmdStatus::unavailable:
        return "unavailable";
    }
    return "unavailable";
}

const CmdSpec *find_command(const std::vector<CmdSpec> &table, u16 id)
{
    for (const auto &entry : table)
        if (entry.id == id)
            return &entry;
    return nullptr;
}

Result Service::dispatch(const IpcRequest &request, IpcResponse &)
{
    const CmdSpec *spec = find_command(commands(), request.command_id);
    if (spec == nullptr)
        return err::invalid_command;
    if (spec->status == CmdStatus::unavailable)
        return err::unimplemented;
    // generic: accepted, fixed zero effect (see README "generic commands").
    return OK;
}

// -----------------------------------------------------------------------
// Request queue
// -----------------------------------------------------------------------

void RequestMessage::complete(std::vector<u32> words, Result result)
{
    std::lock_guard<std::mutex> lock(mutex);
    reply = std::move(words);
    error = result;
    done = true;
    wake.notify_all();
}

void RequestMessage::wait()
{
    std::unique_lock<std::mutex> lock(mutex);
    wake.wait(lock, [this] { return done; });
}

bool RequestMessage::finished() const
{
    std::lock_guard<std::mutex> lock(mutex);
    return done;
}

void RequestQueue::submit(std::shared_ptr<RequestMessage> message)
{
    std::lock_guard<std::mutex> lock(mutex_);
    messages_.push_back(std::move(message));
    ready_.notify_all();
}

std::shared_ptr<RequestMessage> RequestQueue::take(std::chrono::milliseconds timeout)
{
    std::unique_lock<std::mutex> lock(mutex_);
    if (timeout.count() <= 0)
    {
        if (messages_.empty())
            return nullptr;
    }
    else if (!ready_.wait_for(lock, timeout,
                             [this] { return !messages_.empty(); }))
    {
        return nullptr;
    }
    auto message = messages_.front();
    messages_.pop_front();
    return message;
}

std::size_t RequestQueue::pending() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return messages_.size();
}

// -----------------------------------------------------------------------
// ServiceManager
// -----------------------------------------------------------------------

void ServiceManager::register_service(const std::string &name,
                                      std::shared_ptr<Service> service)
{
    std::lock_guard<std::mutex> lock(mutex_);
    services_[name] = std::move(service);
}

std::shared_ptr<Session> ServiceManager::connect(const std::string &name)
{
    std::shared_ptr<Service> service;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto at = services_.find(name);
        if (at == services_.end())
            return nullptr; // err::service_not_found at the call site
        service = at->second;
    }
    return open_session(std::move(service));
}

std::shared_ptr<Service> ServiceManager::lookup(const std::string &name) const
{
    std::lock_guard<std::mutex> lock(mutex_);
    const auto at = services_.find(name);
    return at == services_.end() ? nullptr : at->second;
}

std::shared_ptr<Session> ServiceManager::open_session(std::shared_ptr<Service> service)
{
    std::lock_guard<std::mutex> lock(mutex_);
    auto session = std::make_shared<Session>();
    session->id = next_session_++;
    session->name = service->name();
    session->service = std::move(service);
    sessions_[session->id] = session;
    return session;
}

void ServiceManager::close_session(u64 session_id)
{
    std::lock_guard<std::mutex> lock(mutex_);
    sessions_.erase(session_id);
}

Result ServiceManager::dispatch_locked(Session &session, const IpcRequest &request,
                                       IpcResponse &response)
{
    response.command_id = request.command_id;
    response.words.clear();
    response.statics.clear();
    response.handles.clear();

    const Result result = session.service->dispatch(request, response);
    response.words.insert(response.words.begin(), result);

    const CmdSpec *spec = find_command(session.service->commands(), request.command_id);
    const std::string command_name = spec != nullptr ? spec->name : "unknown";
    const CmdStatus status =
        spec != nullptr ? spec->status : CmdStatus::unavailable;
    const std::string event =
        std::string(session.service->name()) + "." + command_name;
    host_.trace.emit(TraceKind::ipc, event,
                     {{"service", session.service->name()},
                      {"cmd", hex16(request.command_id)},
                      {"status", cmd_status_name(status)}},
                     result);
    return result;
}

std::shared_ptr<RequestMessage>
ServiceManager::submit(std::shared_ptr<Session> session,
                       const std::vector<u32> &message,
                       const IpcBufferSource &source)
{
    auto request = std::make_shared<RequestMessage>();
    request->session = std::move(session);
    request->message = message;
    request->source = &source;
    queue_.submit(request);
    return request;
}

std::size_t ServiceManager::pump()
{
    std::size_t served = 0;
    while (auto request = queue_.take(std::chrono::milliseconds(0)))
    {
        pump_message(*request);
        ++served;
    }
    return served;
}

std::size_t ServiceManager::pump_one(std::chrono::milliseconds timeout)
{
    auto request = queue_.take(timeout);
    if (request == nullptr)
        return 0;
    pump_message(*request);
    return 1;
}

Result ServiceManager::call(std::shared_ptr<Session> session,
                            const std::vector<u32> &message,
                            const IpcBufferSource &source,
                            std::vector<u32> &reply)
{
    auto request = submit(std::move(session), message, source);
    pump();           // serve this message and anything else queued
    request->wait();  // in case another thread's pump took it
    reply = request->reply;
    return request->error;
}

std::vector<TableRow> ServiceManager::table() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<TableRow> rows;
    std::vector<Service *> seen;
    for (const auto &entry : services_)
    {
        Service *service = entry.second.get();
        if (std::find(seen.begin(), seen.end(), service) != seen.end())
            continue;
        seen.push_back(service);
        for (const auto &spec : service->commands())
            rows.push_back(TableRow{service->name(), spec.id, spec.name,
                                    spec.status});
    }
    return rows;
}

std::vector<std::string> ServiceManager::service_names() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<std::string> names;
    for (const auto &entry : services_)
        names.push_back(entry.first);
    return names;
}

void ServiceManager::pump_message(RequestMessage &request)
{
    if (request.session == nullptr || request.source == nullptr)
    {
        request.complete({}, err::invalid_session);
        return;
    }

    // The session may have been closed while the message waited in the
    // queue: a dead session gets a defined error, never a crash.
    bool alive = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        alive = sessions_.count(request.session->id) != 0;
    }
    if (!alive)
    {
        request.complete({}, err::invalid_session);
        return;
    }

    DecodedRequest decoded = decode_request(request.message, *request.source);
    if (decoded.error != OK)
    {
        std::vector<u32> reply{ipc_header(0, 1, 0), decoded.error};
        request.complete(std::move(reply), decoded.error);
        return;
    }

    IpcResponse response;
    const Result result =
        dispatch_locked(*request.session, decoded.request, response);
    Result write_back = write_response_buffers(decoded.request, response,
                                               *request.source);
    if (write_back != OK && result == OK)
    {
        response.words[0] = write_back;
        write_back = OK;
    }
    request.complete(encode_response(response), result);
}


// -----------------------------------------------------------------------
// AptService
// -----------------------------------------------------------------------

const std::vector<CmdSpec> &AptService::commands() const
{
    // 3dbrew "NS and APT Services" command headers, command id in the high
    // half of each published header.
    static const std::vector<CmdSpec> table = {
        {0x0001, "GetLockHandle", CmdStatus::implemented},
        {0x0002, "Initialize", CmdStatus::implemented},
        {0x0003, "Enable", CmdStatus::implemented},
        {0x0004, "Finalize", CmdStatus::implemented},
        {0x0005, "GetAppletManInfo", CmdStatus::generic},
        {0x0006, "GetAppletInfo", CmdStatus::generic},
        {0x0007, "GetLastSignaledAppletId", CmdStatus::implemented},
        {0x0008, "CountRegisteredApplet", CmdStatus::implemented},
        {0x0009, "IsRegistered", CmdStatus::implemented},
        {0x000A, "GetAttribute", CmdStatus::implemented},
        {0x000B, "InquireNotification", CmdStatus::implemented},
        {0x000C, "SendParameter", CmdStatus::implemented},
        {0x000D, "ReceiveParameter", CmdStatus::implemented},
        {0x003F, "ReplySleepNotificationComplete", CmdStatus::implemented},
        {0x0042, "SleepSystem", CmdStatus::implemented},
        // Retail NS treats this as a stub that always returns 0.
        {0x0043, "NotifyToWait", CmdStatus::generic},
        {0x0044, "GetSharedFont", CmdStatus::unavailable},
        {0x0045, "GetWirelessRebootInfo", CmdStatus::generic},
        {0x004F, "SetApplicationCpuTimeLimit", CmdStatus::implemented},
        {0x0050, "GetApplicationCpuTimeLimit", CmdStatus::implemented},
        {0x0051, "GetStartupArgument", CmdStatus::generic},
    };
    return table;
}

void AptService::sleep_console()
{
    std::lock_guard<std::mutex> lock(mutex_);
    sleep_console_locked();
}

void AptService::wake_console()
{
    std::lock_guard<std::mutex> lock(mutex_);
    wake_console_locked();
}

void AptService::sleep_console_locked()
{
    sleeping_ = true;
    notifications_.push_back("sleep");
    inbox_.push_back(Parameter{0x105, 8, {}}); // COMMAND_DSP_SLEEP
}

void AptService::wake_console_locked()
{
    sleeping_ = false;
    notifications_.push_back("wake");
    inbox_.push_back(Parameter{0x105, 9, {}}); // COMMAND_DSP_WAKEUP
}

Result AptService::dispatch(const IpcRequest &request, IpcResponse &response)
{
    std::lock_guard<std::mutex> lock(mutex_);
    switch (request.command_id)
    {
    case 0x0001: // GetLockHandle: word 1 = flags
    {
        const u32 state = (power_button_ ? 1u : 0u) | (sleeping_ ? 2u : 0u);
        response.push(0);      // AppletAttr
        response.push(state);  // bit0 power button, bit1 order to close
        response.handles.push_back(host_.handles.mint_event("apt:lock"));
        return OK;
    }
    case 0x0002: // Initialize: words 1-2 = app id, flags
        initialized_ = true;
        return OK;
    case 0x0003: // Enable: word 1 = event mask
        enabled_ = true;
        return OK;
    case 0x0004: // Finalize
        initialized_ = false;
        enabled_ = false;
        return OK;
    case 0x0007: // GetLastSignaledAppletId
        response.push(last_signaled_applet_);
        return OK;
    case 0x0008: // CountRegisteredApplet
        response.push(1);
        return OK;
    case 0x0009: // IsRegistered: word 1 = app id
        response.push(request.normal(0) == 0x105 ? 1u : 0u);
        return OK;
    case 0x000A: // GetAttribute
        response.push(0); // AppletAttr
        return OK;
    case 0x000B: // InquireNotification: word 1 = app id
    {
        u32 command = 0;
        if (!notifications_.empty())
        {
            const std::string note = notifications_.front();
            notifications_.pop_front();
            command = note == "sleep" ? 8u : 9u;
        }
        response.push(request.normal(0));
        response.push(command);
        return OK;
    }
    case 0x000C: // SendParameter: words 1-4 = src, dst, command, size
    {
        Parameter parameter;
        parameter.source = request.normal(0);
        parameter.command = request.normal(2);
        if (const StaticBuffer *payload = request.static_buffer(0))
            parameter.payload = payload->data;
        inbox_.push_back(std::move(parameter));
        return OK;
    }
    case 0x000D: // ReceiveParameter: word 1 = app id
    {
        if (inbox_.empty())
            return err::not_found;
        Parameter parameter = std::move(inbox_.front());
        inbox_.pop_front();
        response.push(parameter.source);
        response.push(parameter.command);
        response.push(static_cast<u32>(parameter.payload.size()));
        response.statics.push_back(StaticBuffer{0, 0, 0, std::move(parameter.payload)});
        return OK;
    }
    case 0x003F: // ReplySleepNotificationComplete
        notifications_.clear();
        return OK;
    case 0x0042: // SleepSystem: word 1 = flags
        sleep_console_locked();
        return OK;
    case 0x004F: // SetApplicationCpuTimeLimit: words 1-2 = 1, percent
        if (request.normal(0) != 1 || request.normal(1) < 5 ||
            request.normal(1) > 89)
            return err::invalid_command;
        cpu_limit_ = request.normal(1);
        return OK;
    case 0x0050: // GetApplicationCpuTimeLimit
        response.push(1);
        response.push(cpu_limit_);
        return OK;
    default:
        return Service::dispatch(request, response);
    }
}

// -----------------------------------------------------------------------
// GspService
// -----------------------------------------------------------------------

const std::vector<CmdSpec> &GspService::commands() const
{
    // 3dbrew "GSP Services", gsp::Gpu table. 0x0006/0x0007 are stubbed on
    // retail too, so "generic" is the honest retail-parity state. The
    // AcquireRight pairing (0x0015/0x0016/0x0017) is the published table.
    static const std::vector<CmdSpec> table = {
        {0x0001, "WriteHWRegs", CmdStatus::implemented},
        {0x0002, "WriteHWRegsWithMask", CmdStatus::implemented},
        {0x0003, "WriteHWRegRepeat", CmdStatus::unavailable},
        {0x0004, "ReadHWRegs", CmdStatus::implemented},
        {0x0005, "SetBufferSwap", CmdStatus::implemented},
        {0x0006, "SetCommandList", CmdStatus::generic}, // retail stub
        {0x0007, "RequestDma", CmdStatus::generic},      // retail stub
        {0x0008, "FlushDataCache", CmdStatus::generic},
        {0x0009, "InvalidateDataCache", CmdStatus::generic},
        {0x000B, "SetLcdForceBlack", CmdStatus::implemented},
        {0x0010, "SetAxiConfigQoSMode", CmdStatus::generic},
        {0x0015, "TryAcquireRight", CmdStatus::implemented},
        {0x0016, "AcquireRight", CmdStatus::implemented},
        {0x0017, "ReleaseRight", CmdStatus::implemented},
        {0x0018, "ImportDisplayCaptureInfo", CmdStatus::generic},
        {0x001C, "SetLedForceOff", CmdStatus::generic},
    };
    return table;
}

Result GspService::dispatch(const IpcRequest &request, IpcResponse &response)
{
    std::lock_guard<std::mutex> lock(mutex_);
    switch (request.command_id)
    {
    case 0x0001: // WriteHWRegs: words 1-2 = address, size; static 0 = data
    {
        const StaticBuffer *data = request.static_buffer(0);
        const u32 address = request.normal(0);
        const u32 size = request.normal(1);
        if (data == nullptr || data->data.size() != size)
            return err::invalid_descriptor;
        for (u32 at = 0; at + 4 <= size; at += 4)
        {
            u32 value = 0;
            std::memcpy(&value, data->data.data() + at, 4);
            if (!host_.io.write32(address + at, value))
                return err::invalid_address;
        }
        return OK;
    }
    case 0x0002: // WriteHWRegsWithMask: statics 0 = values, 1 = mask
    {
        const StaticBuffer *data = request.static_buffer(0);
        const StaticBuffer *mask = request.static_buffer(1);
        const u32 address = request.normal(0);
        const u32 size = request.normal(1);
        if (data == nullptr || mask == nullptr || data->data.size() != size ||
            mask->data.size() != size)
            return err::invalid_descriptor;
        for (u32 at = 0; at + 4 <= size; at += 4)
        {
            u32 value = 0;
            u32 bits = 0;
            u32 keep = 0;
            std::memcpy(&value, data->data.data() + at, 4);
            std::memcpy(&keep, mask->data.data() + at, 4);
            if (!host_.io.read32(address + at, bits) ||
                !host_.io.write32(address + at, (bits & ~keep) | (value & keep)))
                return err::invalid_address;
        }
        return OK;
    }
    case 0x0004: // ReadHWRegs: words 1-2 = address, size; static 0 = out
    {
        const u32 address = request.normal(0);
        const u32 size = request.normal(1);
        std::vector<u8> out(size);
        for (u32 at = 0; at + 4 <= size; at += 4)
        {
            u32 value = 0;
            if (!host_.io.read32(address + at, value))
                return err::invalid_address;
            std::memcpy(out.data() + at, &value, 4);
        }
        response.statics.push_back(StaticBuffer{0, 0, 0, std::move(out)});
        return OK;
    }
    case 0x0005: // SetBufferSwap: words 1-8 = screen + framebuffer info
    {
        const u32 screen = request.normal(0);
        if (screen > 1)
            return err::invalid_command;
        FramebufferInfo info;
        info.active_framebuf = request.normal(1);
        info.framebuf0_addr = request.normal(2);
        info.framebuf1_addr = request.normal(3);
        info.framebuf_widthbytes = request.normal(4);
        info.format = request.normal(5);
        info.display_select = request.normal(6);
        info.unk = request.normal(7);
        host_.fb.set_buffer_swap(screen, info);
        ++flips_[screen];
        return OK;
    }
    case 0x000B: // SetLcdForceBlack: word 1 = flags
        force_black_ = request.normal(0) != 0;
        return OK;
    case 0x0015: // TryAcquireRight: word 1 = flags; refuses when held
        if (right_)
            return err::access_denied;
        right_ = true;
        return OK;
    case 0x0016: // AcquireRight: word 1 = flags (blocks on retail until the
                 // right is free; PSDS acquires unconditionally)
        right_ = true;
        return OK;
    case 0x0017: // ReleaseRight
        right_ = false;
        return OK;
    default:
        return Service::dispatch(request, response);
    }
}

// -----------------------------------------------------------------------
// HidService
// -----------------------------------------------------------------------

const std::vector<CmdSpec> &HidService::commands() const
{
    // 3dbrew "HID Services" hid:USER table.
    static const std::vector<CmdSpec> table = {
        {0x0001, "CalibrateTouchScreen", CmdStatus::unavailable}, // hid:SPVR
        {0x0002, "UpdateTouchConfig", CmdStatus::unavailable},    // hid:SPVR
        {0x000A, "GetIPCHandles", CmdStatus::implemented},
        {0x000B, "StartAnalogStickCalibration", CmdStatus::unavailable},
        {0x000C, "StopAnalogStickCalibration", CmdStatus::unavailable},
        {0x000D, "SetAnalogStickCalibrateParam", CmdStatus::unavailable},
        {0x000E, "GetAnalogStickCalibrateParam", CmdStatus::unavailable},
        {0x0011, "EnableAccelerometer", CmdStatus::implemented},
        {0x0012, "DisableAccelerometer", CmdStatus::implemented},
        {0x0013, "EnableGyroscopeLow", CmdStatus::implemented},
        {0x0014, "DisableGyroscopeLow", CmdStatus::implemented},
        {0x0015, "GetGyroscopeLowRawToDpsCoefficient", CmdStatus::generic},
        {0x0016, "GetGyroscopeLowCalibrateParam", CmdStatus::generic},
        {0x0017, "GetSoundVolume", CmdStatus::implemented},
    };
    return table;
}

Result HidService::dispatch(const IpcRequest &request, IpcResponse &response)
{
    std::lock_guard<std::mutex> lock(mutex_);
    switch (request.command_id)
    {
    case 0x000A: // GetIPCHandles
    {
        if (shared_handle_ == 0)
        {
            shared_handle_ =
                host_.handles.mint_shared_memory("hid:USER", io_hid_page_size);
            event_handles_ = {
                host_.handles.mint_event("hid:pad"),
                host_.handles.mint_event("hid:touch"),
                host_.handles.mint_event("hid:accel"),
                host_.handles.mint_event("hid:gyro"),
            };
        }
        response.handles.push_back(shared_handle_);
        for (u32 handle : event_handles_)
            response.handles.push_back(handle);
        return OK;
    }
    case 0x0011:
        accel_ = true;
        return OK;
    case 0x0012:
        accel_ = false;
        return OK;
    case 0x0013:
        gyro_ = true;
        return OK;
    case 0x0014:
        gyro_ = false;
        return OK;
    case 0x0017: // GetSoundVolume
        response.push(volume_);
        return OK;
    default:
        return Service::dispatch(request, response);
    }
}

// -----------------------------------------------------------------------
// FsService and FileService
// -----------------------------------------------------------------------

const std::vector<CmdSpec> &FsService::commands() const
{
    // 3dbrew "Filesystem services", FS:USER table (command id = high half of
    // each published header). CloseArchive 0x080E is the published
    // 0x080E0080 header — the earlier PROVISIONAL marker is resolved.
    static const std::vector<CmdSpec> table = {
        {0x0801, "Initialize", CmdStatus::implemented},
        {0x0802, "OpenFile", CmdStatus::implemented},
        {0x0803, "OpenFileDirectly", CmdStatus::implemented},
        {0x0804, "DeleteFile", CmdStatus::implemented},
        {0x0805, "RenameFile", CmdStatus::implemented},
        {0x0806, "DeleteDirectory", CmdStatus::implemented},
        {0x0807, "DeleteDirectoryRecursively", CmdStatus::implemented},
        {0x0808, "CreateFile", CmdStatus::implemented},
        {0x0809, "CreateDirectory", CmdStatus::implemented},
        {0x080A, "RenameDirectory", CmdStatus::implemented},
        {0x080B, "OpenDirectory", CmdStatus::implemented},
        {0x080C, "OpenArchive", CmdStatus::implemented},
        // Retail commit/flush of archive state; PSDS accepts it as a
        // writeback no-op (the memory mount is always durable).
        {0x080D, "ControlArchive", CmdStatus::generic},
        {0x080E, "CloseArchive", CmdStatus::implemented},
        {0x0812, "GetFreeBytes", CmdStatus::generic},
        {0x0845, "GetFormatInfo", CmdStatus::unavailable},
    };
    return table;
}

namespace
{

// Packs one retail DirectoryEntry (3dbrew "Common Types": 0x228 bytes —
// UTF-16 name at 0x000, 8.3 short name at 0x20C, extension at 0x216,
// constant 1 at 0x21A, Attributes word at 0x21C, u64 size at 0x220).
std::vector<u8> encode_directory_entry(const DirEntry &entry)
{
    constexpr std::size_t kEntrySize = 0x228;
    std::vector<u8> blob(kEntrySize, 0);
    const std::size_t chars =
        std::min<std::size_t>(entry.name.size(), (0x20C / 2) - 1);
    for (std::size_t i = 0; i < chars; ++i)
    {
        blob[i * 2] = static_cast<u8>(entry.name[i]);
        blob[i * 2 + 1] = 0;
    }
    blob[0x21A] = 1;
    // Attributes: one u8 per flag (Is Directory, Is Hidden, Is Archive,
    // Is Read-Only) packed little-endian into the word at 0x21C.
    blob[0x21C] = entry.is_directory ? 1 : 0;
    const u64 size = entry.size;
    std::memcpy(blob.data() + 0x220, &size, 8);
    return blob;
}

// Shared OpenDirectory plumbing for FS:OpenDirectory.
Result open_directory_session(ServiceHost &host, u64 dir, u64 &out_handle)
{
    auto service = std::make_shared<DirectoryService>(host, dir);
    const u32 handle = host.handles.mint_session(service);
    if (handle == 0)
        return err::invalid_session;
    service->bind_session(handle);
    out_handle = handle;
    return OK;
}

} // namespace

Result FsService::dispatch(const IpcRequest &request, IpcResponse &response)
{
    switch (request.command_id)
    {
    case 0x0801: // Initialize: word 1 = transaction
        return OK;
    case 0x0802: // OpenFile: words 1-2 archive, 3 type, 4 size, 5 flags,
                 // 6 attributes; static 0 = path
    {
        const u64 archive = request.normal64(0);
        const u32 flags = request.normal(4);
        u64 file = 0;
        const Result opened =
            host_.fs.open_file(archive, request.static_text(0), flags, file);
        if (opened != OK)
            return opened;
        auto service = std::make_shared<FileService>(host_, file);
        const u32 handle = host_.handles.mint_session(service);
        service->bind_session(handle);
        response.push64(handle);
        return OK;
    }
    case 0x0803: // OpenFileDirectly: words 1-8; static 8 = archive path,
                 // static 0 = file path
    {
        const u32 archive_id = request.normal(1);
        const u32 flags = request.normal(6);
        u64 file = 0;
        const Result opened = host_.fs.open_file_direct(
            archive_id, request.static_text(0), flags, file);
        if (opened != OK)
            return opened;
        auto service = std::make_shared<FileService>(host_, file);
        const u32 handle = host_.handles.mint_session(service);
        service->bind_session(handle);
        response.push64(handle);
        return OK;
    }
    case 0x0804: // DeleteFile: words 1-2 archive; static 0 = path
        return host_.fs.remove(request.normal64(0), request.static_text(0));
    case 0x0805: // RenameFile: words 1-2 archive; static 0 = old, 1 = new
        return host_.fs.rename(request.normal64(0), request.static_text(0),
                               request.static_text(1));
    case 0x0806: // DeleteDirectory: words 1-2 archive; static 0 = path
        return host_.fs.delete_directory(request.normal64(0),
                                         request.static_text(0), false);
    case 0x0807: // DeleteDirectoryRecursively
        return host_.fs.delete_directory(request.normal64(0),
                                         request.static_text(0), true);
    case 0x0808: // CreateFile: words 1-2 archive, 3-4 size; static 0 = path
        return host_.fs.create_file(request.normal64(0),
                                    request.static_text(0),
                                    request.normal64(2));
    case 0x0809: // CreateDirectory: words 1-2 archive; static 0 = path
        return host_.fs.create_directory(request.normal64(0),
                                         request.static_text(0));
    case 0x080A: // RenameDirectory: words 1-2 archive; static 0/1 = paths
        return host_.fs.rename(request.normal64(0), request.static_text(0),
                               request.static_text(1));
    case 0x080B: // OpenDirectory: words 1-2 archive; static 0 = path
    {
        u64 dir = 0;
        const Result opened = host_.fs.open_dir(request.normal64(0),
                                                request.static_text(0), dir);
        if (opened != OK)
            return opened;
        u64 handle = 0;
        const Result bound = open_directory_session(host_, dir, handle);
        if (bound != OK)
        {
            host_.fs.close_dir(dir);
            return bound;
        }
        response.push64(handle);
        return OK;
    }
    case 0x080C: // OpenArchive: words 1-3 = archive id, type, size; static 0
                 // = binary lowpath (archive-dependent, 3dbrew 4.2.1)
    {
        std::vector<u32> lowpath;
        if (const StaticBuffer *binary = request.static_buffer(0))
            for (std::size_t at = 0; at + 4 <= binary->data.size(); at += 4)
            {
                u32 word = 0;
                std::memcpy(&word, binary->data.data() + at, 4);
                lowpath.push_back(word);
            }
        u64 archive = 0;
        const Result opened =
            host_.fs.open_archive(request.normal(0), lowpath, archive);
        if (opened != OK)
            return opened;
        response.push64(archive);
        return OK;
    }
    case 0x080E: // CloseArchive: words 1-2 = archive handle
        return host_.fs.close_archive(request.normal64(0));
    default:
        return Service::dispatch(request, response);
    }
}

const std::vector<CmdSpec> &FileService::commands() const
{
    // 3dbrew FSFile table.
    static const std::vector<CmdSpec> table = {
        {0x0801, "OpenSubFile", CmdStatus::unavailable},
        {0x0802, "Read", CmdStatus::implemented},
        {0x0803, "Write", CmdStatus::implemented},
        {0x0804, "GetSize", CmdStatus::implemented},
        {0x0805, "SetSize", CmdStatus::implemented},
        {0x0806, "GetAttributes", CmdStatus::generic},
        {0x0807, "SetAttributes", CmdStatus::generic},
        {0x0808, "Close", CmdStatus::implemented},
        {0x0809, "Flush", CmdStatus::implemented},
        {0x080A, "SetPriority", CmdStatus::generic},
        {0x080B, "GetPriority", CmdStatus::generic},
        {0x080C, "OpenLinkFile", CmdStatus::unavailable},
    };
    return table;
}

Result FileService::dispatch(const IpcRequest &request, IpcResponse &response)
{
    switch (request.command_id)
    {
    case 0x0802: // Read: words 1-2 = offset, 3 = size; static 0 = out
    {
        const u64 offset = request.normal64(0);
        const u32 size = request.normal(2);
        Result state = host_.fs.seek(file_, offset);
        if (state != OK)
            return state;
        std::vector<u8> buffer(size);
        u32 got = 0;
        state = host_.fs.read(file_, buffer.data(), size, got);
        if (state != OK)
            return state;
        buffer.resize(got);
        response.statics.push_back(StaticBuffer{0, 0, 0, std::move(buffer)});
        response.push(got);
        return OK;
    }
    case 0x0803: // Write: words 1 = flush flag, 2-3 = offset, 4 = size;
                 // static 0 = data
    {
        const u32 flush_flag = request.normal(0);
        const u64 offset = request.normal64(1);
        const u32 size = request.normal(3);
        const StaticBuffer *data = request.static_buffer(0);
        if (data == nullptr || data->data.size() != size)
            return err::invalid_descriptor;
        Result state = host_.fs.seek(file_, offset);
        if (state != OK)
            return state;
        u32 wrote = 0;
        state = host_.fs.write(file_, data->data.data(), size, wrote);
        if (state != OK)
            return state;
        if (flush_flag != 0)
            host_.fs.flush(file_);
        response.push(wrote);
        return OK;
    }
    case 0x0804: // GetSize
    {
        u64 size = 0;
        const Result state = host_.fs.file_size(file_, size);
        if (state != OK)
            return state;
        response.push64(size);
        return OK;
    }
    case 0x0805: // SetSize: words 1-2 = size
        return host_.fs.resize(file_, request.normal64(0));
    case 0x0808: // Close
    {
        const Result state = host_.fs.close_file(file_);
        host_.handles.release_session(session_handle_);
        return state;
    }
    case 0x0809: // Flush
        return host_.fs.flush(file_);
    default:
        return Service::dispatch(request, response);
    }
}

// -----------------------------------------------------------------------
// DirectoryService (FSDir session)
// -----------------------------------------------------------------------

const std::vector<CmdSpec> &DirectoryService::commands() const
{
    // 3dbrew directory session table.
    static const std::vector<CmdSpec> table = {
        {0x0801, "Read", CmdStatus::implemented},
        {0x0802, "Close", CmdStatus::implemented},
        {0x0803, "SetPriority", CmdStatus::generic},
        {0x0804, "GetPriority", CmdStatus::generic},
    };
    return table;
}

Result DirectoryService::dispatch(const IpcRequest &request,
                                  IpcResponse &response)
{
    switch (request.command_id)
    {
    case 0x0801: // Read: word 1 = max entries; static 0 = out buffer
    {
        const u32 max = request.normal(0);
        std::vector<u8> blob;
        u32 count = 0;
        while (count < max)
        {
            DirEntry entry;
            bool has_entry = false;
            const Result state = host_.fs.read_dir(dir_, entry, has_entry);
            if (state != OK)
                return state;
            if (!has_entry)
                break;
            const std::vector<u8> encoded = encode_directory_entry(entry);
            blob.insert(blob.end(), encoded.begin(), encoded.end());
            ++count;
        }
        response.statics.push_back(StaticBuffer{0, 0, 0, std::move(blob)});
        response.push(count);
        return OK;
    }
    case 0x0802: // Close
    {
        const Result state = host_.fs.close_dir(dir_);
        host_.handles.release_session(session_handle_);
        return state;
    }
    default:
        return Service::dispatch(request, response);
    }
}

// -----------------------------------------------------------------------
// SrvService (the retail service manager port)
// -----------------------------------------------------------------------

const std::vector<CmdSpec> &SrvService::commands() const
{
    // 3dbrew "Services", Service Manager Port "srv:" table.
    static const std::vector<CmdSpec> table = {
        {0x0001, "RegisterClient", CmdStatus::implemented},
        {0x0002, "EnableNotification", CmdStatus::generic},
        {0x0003, "RegisterService", CmdStatus::unavailable}, // caller-served
        {0x0004, "UnregisterService", CmdStatus::unavailable},
        {0x0005, "GetServiceHandle", CmdStatus::implemented},
        {0x0006, "RegisterPort", CmdStatus::implemented},
        {0x0007, "UnregisterPort", CmdStatus::implemented},
        {0x0008, "GetPort", CmdStatus::implemented},
        {0x0009, "Subscribe", CmdStatus::generic},
        {0x000A, "Unsubscribe", CmdStatus::generic},
        {0x000B, "ReceiveNotification", CmdStatus::generic},
        {0x000C, "PublishToSubscriber", CmdStatus::generic},
        {0x000D, "PublishAndGetSubscriber", CmdStatus::generic},
        {0x000E, "IsServiceRegistered", CmdStatus::implemented},
    };
    return table;
}

Result SrvService::dispatch(const IpcRequest &request, IpcResponse &response)
{
    std::lock_guard<std::mutex> lock(mutex_);
    switch (request.command_id)
    {
    case 0x0001: // RegisterClient
        registered_ = true;
        return OK;
    case 0x0005: // GetServiceHandle: static 0 = service name
    {
        if (!registered_)
            return err::client_not_registered;
        const std::string service_name = request.static_text(0);
        std::shared_ptr<Service> service = manager_.lookup(service_name);
        if (service == nullptr)
            return err::service_not_found;
        // Retail hands out a fresh session to the named service's
        // (anonymous) port; the kernel mints the session handle.
        const u32 handle = host_.handles.mint_session(service);
        if (handle == 0)
            return err::invalid_session;
        response.handles.push_back(handle);
        return OK;
    }
    case 0x0006: // RegisterPort: word 1 = handle; static 0 = port name
    {
        if (!registered_)
            return err::client_not_registered;
        const std::string port = request.static_text(0);
        if (port.empty())
            return err::invalid_command;
        ports_[port] = request.normal(0);
        return OK;
    }
    case 0x0007: // UnregisterPort: static 0 = port name
        if (ports_.erase(request.static_text(0)) == 0)
            return err::service_not_found;
        return OK;
    case 0x0008: // GetPort: static 0 = port name
    {
        if (!registered_)
            return err::client_not_registered;
        const auto at = ports_.find(request.static_text(0));
        if (at == ports_.end())
            return err::service_not_found;
        response.handles.push_back(at->second);
        return OK;
    }
    case 0x000E: // IsServiceRegistered: static 0 = service name
        response.push(manager_.lookup(request.static_text(0)) != nullptr
                          ? 1u
                          : 0u);
        return OK;
    default:
        return Service::dispatch(request, response);
    }
}

// -----------------------------------------------------------------------
// TimeBatteryService (GTS/PTM)
// -----------------------------------------------------------------------

void TimeBatteryService::set_battery_level(u32 level)
{
    std::lock_guard<std::mutex> lock(state_->mutex);
    state_->battery = level;
}

void TimeBatteryService::set_shell_state(bool closed)
{
    std::lock_guard<std::mutex> lock(state_->mutex);
    state_->shell_closed = closed;
}

void TimeBatteryService::set_system_time(u64 seconds)
{
    std::lock_guard<std::mutex> lock(state_->mutex);
    state_->time_seconds = seconds;
}

u32 TimeBatteryService::battery_level() const
{
    std::lock_guard<std::mutex> lock(state_->mutex);
    return state_->battery;
}

const std::vector<CmdSpec> &TimeBatteryService::commands() const
{
    // 3dbrew "PTM Services" ptm:u table (the common commands every PTM
    // service except ptm:sets carries). The old PROVISIONAL 0x0002/0x0003
    // Get/SetSystemTime ids were these SetRtcAlarm/GetRtcAlarm slots —
    // resolved against the published table; time queries live on ptm:gets.
    static const std::vector<CmdSpec> table = {
        // Registered but never fires: alarm delivery is a no-op (README).
        {0x0001, "RegisterAlarmClient", CmdStatus::partial},
        {0x0002, "SetRtcAlarm", CmdStatus::partial}, // stored, never armed
        {0x0003, "GetRtcAlarm", CmdStatus::implemented},
        {0x0004, "CancelRtcAlarm", CmdStatus::implemented},
        {0x0005, "GetAdapterState", CmdStatus::generic},
        {0x0006, "GetShellState", CmdStatus::implemented},
        {0x0007, "GetBatteryLevel", CmdStatus::implemented},
        {0x0008, "GetBatteryChargeState", CmdStatus::generic},
    };
    return table;
}

Result TimeBatteryService::dispatch(const IpcRequest &request,
                                    IpcResponse &response)
{
    std::lock_guard<std::mutex> lock(state_->mutex);
    switch (request.command_id)
    {
    case 0x0001: // RegisterAlarmClient
        return OK;
    case 0x0002: // SetRtcAlarm: words 1-2 = seconds (stored, not armed)
        state_->rtc_alarm = request.normal64(0);
        state_->has_alarm = true;
        return OK;
    case 0x0003: // GetRtcAlarm
        if (!state_->has_alarm)
            return err::not_found;
        response.push64(state_->rtc_alarm);
        return OK;
    case 0x0004: // CancelRtcAlarm
        state_->has_alarm = false;
        return OK;
    case 0x0006: // GetShellState
        response.push(state_->shell_closed ? 1u : 0u);
        return OK;
    case 0x0007: // GetBatteryLevel
        response.push(state_->battery);
        return OK;
    default:
        return Service::dispatch(request, response);
    }
}

const std::vector<CmdSpec> &PtMTimeService::commands() const
{
    // 3dbrew "PTM Services": ptm:gets carries the common ptm:u commands
    // plus 0x0401 GetSystemTime; ptm:sets carries 0x0001 SetSystemTime and
    // nothing else ("available for all PTM services, except the
    // SetSystemTime service").
    if (setter_)
    {
        static const std::vector<CmdSpec> table = {
            {0x0001, "SetSystemTime", CmdStatus::implemented},
        };
        return table;
    }
    static const std::vector<CmdSpec> table = {
        {0x0001, "RegisterAlarmClient", CmdStatus::partial},
        {0x0002, "SetRtcAlarm", CmdStatus::partial},
        {0x0003, "GetRtcAlarm", CmdStatus::implemented},
        {0x0004, "CancelRtcAlarm", CmdStatus::implemented},
        {0x0005, "GetAdapterState", CmdStatus::generic},
        {0x0006, "GetShellState", CmdStatus::implemented},
        {0x0007, "GetBatteryLevel", CmdStatus::implemented},
        {0x0008, "GetBatteryChargeState", CmdStatus::generic},
        {0x0401, "GetSystemTime", CmdStatus::implemented},
    };
    return table;
}

Result PtMTimeService::dispatch(const IpcRequest &request,
                                IpcResponse &response)
{
    std::lock_guard<std::mutex> lock(state_->mutex);
    if (setter_)
    {
        if (request.command_id == 0x0001) // SetSystemTime: words 1-2
        {
            state_->time_seconds = request.normal64(0);
            return OK;
        }
        return Service::dispatch(request, response);
    }
    switch (request.command_id)
    {
    case 0x0001: // RegisterAlarmClient
        return OK;
    case 0x0003: // GetRtcAlarm
        if (!state_->has_alarm)
            return err::not_found;
        response.push64(state_->rtc_alarm);
        return OK;
    case 0x0004: // CancelRtcAlarm
        state_->has_alarm = false;
        return OK;
    case 0x0006: // GetShellState
        response.push(state_->shell_closed ? 1u : 0u);
        return OK;
    case 0x0007: // GetBatteryLevel
        response.push(state_->battery);
        return OK;
    case 0x0401: // GetSystemTime
        response.push64(state_->time_seconds);
        return OK;
    default:
        return Service::dispatch(request, response);
    }
}

// -----------------------------------------------------------------------
// SocService
// -----------------------------------------------------------------------

const std::vector<CmdSpec> &SocService::commands() const
{
    // 3dbrew "Socket Services" soc:U table.
    static const std::vector<CmdSpec> table = {
        {0x0001, "InitializeSockets", CmdStatus::implemented},
        {0x0002, "socket", CmdStatus::implemented},
        {0x0003, "listen", CmdStatus::implemented},
        {0x0004, "accept", CmdStatus::implemented},
        {0x0005, "bind", CmdStatus::implemented},
        {0x0006, "connect", CmdStatus::implemented},
        {0x0007, "recvfrom_other", CmdStatus::unavailable},
        {0x0008, "recvfrom", CmdStatus::implemented},
        {0x0009, "sendto_other", CmdStatus::unavailable},
        {0x000A, "sendto", CmdStatus::implemented},
        {0x000B, "close", CmdStatus::implemented},
        {0x000C, "shutdown", CmdStatus::implemented},
        {0x000D, "gethostbyname", CmdStatus::unavailable},
        {0x000E, "gethostbyaddr", CmdStatus::unavailable},
        {0x000F, "getaddrinfo", CmdStatus::unavailable},
        {0x0010, "getnameinfo", CmdStatus::unavailable},
        {0x0011, "getsockopt", CmdStatus::generic},
        {0x0012, "setsockopt", CmdStatus::generic},
        {0x0013, "fcntl", CmdStatus::generic},
        {0x0014, "poll", CmdStatus::unavailable},
        {0x0015, "sockatmark", CmdStatus::generic},
        {0x0016, "gethostid", CmdStatus::implemented},
        {0x0017, "getsockname", CmdStatus::generic},
        {0x0018, "getpeername", CmdStatus::generic},
        {0x0019, "ShutdownSockets", CmdStatus::implemented},
        {0x001A, "GetNetworkOpt", CmdStatus::unavailable},
        {0x001B, "ICMPSocket", CmdStatus::unavailable},
        {0x001C, "ICMPPing", CmdStatus::unavailable},
        {0x001D, "ICMPCancel", CmdStatus::unavailable},
        {0x001E, "ICMPClose", CmdStatus::unavailable},
        {0x001F, "GetResolverInfo", CmdStatus::unavailable},
        {0x0020, "SendToMultiple", CmdStatus::unavailable},
        {0x0021, "CloseSockets", CmdStatus::unavailable},
        {0x0023, "AddGlobalSocket", CmdStatus::unavailable},
    };
    return table;
}

namespace
{
// Negative POSIX-style errors on the soc return word (matches the shape of
// the retail handlers, exact values PSDS-defined).
constexpr std::int32_t soc_ebadf = -9;
constexpr std::int32_t soc_eagain = -11;
constexpr std::int32_t soc_einval = -22;
constexpr std::int32_t soc_enotconn = -107;
constexpr std::int32_t soc_econnrefused = -111;
constexpr std::int32_t soc_eaddrinuse = -98;
} // namespace

SocService::Sock *SocService::lookup(u32 fd)
{
    const auto at = sockets_.find(fd);
    if (at == sockets_.end() || at->second.closed)
        return nullptr;
    return &at->second;
}

std::int32_t SocService::do_socket(int domain, int type, int protocol)
{
    if (domain != 2 || (type != 1 && type != 2) || protocol != 0)
        return soc_einval;
    const u32 fd = next_fd_++;
    Sock sock;
    sock.domain = domain;
    sock.type = type;
    sockets_[fd] = sock;
    return static_cast<std::int32_t>(fd);
}

std::int32_t SocService::do_bind(u32 fd, u16 port)
{
    Sock *sock = lookup(fd);
    if (sock == nullptr)
        return soc_ebadf;
    if (port == 0)
        return soc_einval;
    for (const auto &entry : sockets_)
        if (entry.second.port == port && !entry.second.closed)
            return soc_eaddrinuse;
    sock->port = port;
    return 0;
}

std::int32_t SocService::do_listen(u32 fd, u32)
{
    Sock *sock = lookup(fd);
    if (sock == nullptr)
        return soc_ebadf;
    if (sock->port == 0)
        return soc_einval;
    if (listeners_.count(sock->port) != 0)
        return soc_eaddrinuse;
    listeners_[sock->port] = fd;
    sock->listening = true;
    return 0;
}

std::int32_t SocService::do_connect(u32 fd, u16 port)
{
    Sock *sock = lookup(fd);
    if (sock == nullptr)
        return soc_ebadf;
    const auto listener = listeners_.find(port);
    if (listener == listeners_.end())
        return soc_econnrefused;
    Sock *server = lookup(listener->second);
    if (server == nullptr)
        return soc_econnrefused;
    const u32 peer_fd = next_fd_++;
    Sock peer;
    peer.type = sock->type;
    sockets_[peer_fd] = peer;
    server->pending_accepts.push_back(peer_fd);
    sock->peer = peer_fd;
    sockets_[peer_fd].peer = fd;
    return 0;
}

std::int32_t SocService::do_accept(u32 fd)
{
    Sock *sock = lookup(fd);
    if (sock == nullptr)
        return soc_ebadf;
    if (!sock->listening)
        return soc_einval;
    if (sock->pending_accepts.empty())
        return soc_eagain;
    const u32 accepted = sock->pending_accepts.front();
    sock->pending_accepts.pop_front();
    return static_cast<std::int32_t>(accepted);
}

std::int32_t SocService::do_send(u32 fd, const std::vector<u8> &data)
{
    Sock *sock = lookup(fd);
    if (sock == nullptr)
        return soc_ebadf;
    if (sock->peer == 0)
        return soc_enotconn;
    Sock *peer = lookup(sock->peer);
    if (peer == nullptr)
        return soc_enotconn;
    peer->rx.push_back(data);
    return static_cast<std::int32_t>(data.size());
}

std::int32_t SocService::do_recv(u32 fd, u32 length, std::vector<u8> &out)
{
    Sock *sock = lookup(fd);
    if (sock == nullptr)
        return soc_ebadf;
    if (sock->rx.empty())
        return 0; // non-blocking: empty queue reads as zero bytes
    std::vector<u8> chunk = std::move(sock->rx.front());
    sock->rx.pop_front();
    if (chunk.size() > length)
    {
        std::vector<u8> rest(chunk.begin() + length, chunk.end());
        chunk.resize(length);
        sock->rx.push_front(std::move(rest));
    }
    out = std::move(chunk);
    return static_cast<std::int32_t>(out.size());
}

std::int32_t SocService::do_close(u32 fd)
{
    Sock *sock = lookup(fd);
    if (sock == nullptr)
        return soc_ebadf;
    if (sock->listening)
        listeners_.erase(sock->port);
    if (sock->peer != 0)
    {
        const auto peer = sockets_.find(sock->peer);
        if (peer != sockets_.end())
            peer->second.peer = 0;
    }
    sockets_.erase(fd);
    return 0;
}

Result SocService::dispatch(const IpcRequest &request, IpcResponse &response)
{
    std::lock_guard<std::mutex> lock(mutex_);
    switch (request.command_id)
    {
    case 0x0001: // InitializeSockets: word 1 = work buffer size
        initialized_ = true;
        response.push(request.normal(0)); // buffer offset reported as the size
        return OK;
    case 0x0002: // socket: words 1-3 = domain, type, protocol
        response.push(static_cast<u32>(
            do_socket(static_cast<int>(request.normal(0)),
                      static_cast<int>(request.normal(1)),
                      static_cast<int>(request.normal(2)))));
        return OK;
    case 0x0003: // listen: words 1-2 = fd, backlog
        response.push(static_cast<u32>(
            do_listen(request.normal(0), request.normal(1))));
        return OK;
    case 0x0004: // accept: word 1 = fd
        response.push(static_cast<u32>(do_accept(request.normal(0))));
        return OK;
    case 0x0005: // bind: words 1-2 = fd, addr length; static 0 = sockaddr
    {
        const StaticBuffer *address = request.static_buffer(0);
        if (address == nullptr || address->data.size() < 4)
            return err::invalid_descriptor;
        const u16 port = static_cast<u16>((address->data[2] << 8) |
                                         address->data[3]);
        response.push(static_cast<u32>(do_bind(request.normal(0), port)));
        return OK;
    }
    case 0x0006: // connect: words 1-2 = fd, addr length; static 0 = sockaddr
    {
        const StaticBuffer *address = request.static_buffer(0);
        if (address == nullptr || address->data.size() < 4)
            return err::invalid_descriptor;
        const u16 port = static_cast<u16>((address->data[2] << 8) |
                                         address->data[3]);
        response.push(static_cast<u32>(do_connect(request.normal(0), port)));
        return OK;
    }
    case 0x0008: // recvfrom: words 1-3 = fd, flags, length; static 0 = out
    {
        std::vector<u8> out;
        const std::int32_t got =
            do_recv(request.normal(0), request.normal(2), out);
        if (got > 0)
            response.statics.push_back(
                StaticBuffer{0, 0, 0, std::move(out)});
        response.push(static_cast<u32>(got));
        return OK;
    }
    case 0x000A: // sendto: words 1-3 = fd, flags, length; static 0 = data
    {
        const StaticBuffer *data = request.static_buffer(0);
        if (data == nullptr)
            return err::invalid_descriptor;
        response.push(static_cast<u32>(do_send(request.normal(0), data->data)));
        return OK;
    }
    case 0x000B: // close: word 1 = fd
        response.push(static_cast<u32>(do_close(request.normal(0))));
        return OK;
    case 0x000C: // shutdown: words 1-2 = fd, how
    {
        Sock *sock = lookup(request.normal(0));
        response.push(sock == nullptr ? static_cast<u32>(soc_ebadf) : 0u);
        return OK;
    }
    case 0x0016: // gethostid
        response.push(0x7F000001u); // 127.0.0.1
        return OK;
    case 0x0019: // ShutdownSockets
        sockets_.clear();
        listeners_.clear();
        initialized_ = false;
        return OK;
    default:
        return Service::dispatch(request, response);
    }
}

// -----------------------------------------------------------------------
// Assembly
// -----------------------------------------------------------------------

std::unique_ptr<ServiceManager> make_service_manager(ServiceHost host)
{
    auto manager = std::make_unique<ServiceManager>(host);
    auto apt = std::make_shared<AptService>(host);
    auto gsp = std::make_shared<GspService>(host);
    auto hid = std::make_shared<HidService>(host);
    auto fs = std::make_shared<FsService>(host);
    auto ptm_state = std::make_shared<PtmState>();
    auto ptm = std::make_shared<TimeBatteryService>(host, ptm_state);
    auto ptm_gets = std::make_shared<PtMTimeService>(host, ptm_state, false);
    auto ptm_sets = std::make_shared<PtMTimeService>(host, ptm_state, true);
    auto soc = std::make_shared<SocService>(host);
    // srv: resolves every other service by name (GetServiceHandle), so it
    // needs the manager it lives in.
    auto srv = std::make_shared<SrvService>(host, *manager);

    // Names a title looks up through the service manager at startup.
    manager->register_service("srv:", srv);
    manager->register_service("APT:U", apt);
    manager->register_service("APT:A", apt);
    manager->register_service("gsp::Gpu", gsp);
    manager->register_service("hid:USER", hid);
    manager->register_service("fs:USER", fs);
    manager->register_service("ptm:u", ptm);
    manager->register_service("ptm:gets", ptm_gets);
    manager->register_service("ptm:sets", ptm_sets);
    manager->register_service("gts", ptm_gets);
    manager->register_service("soc:U", soc);
    manager->register_service("soc:P", soc);
    return manager;
}

} // namespace psds::runtime
