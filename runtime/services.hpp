/*
 * ps5-3ds - PSDS guest OS service layer: service dispatch.
 * Copyright (C) 2026 BlackBearReloaded
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The service surface the guest expects at startup and during play
 * (wiki/21 "System services", R01-R05). Every service is a command table:
 * each command id has a name and one of four response states
 * (implemented / partial / generic / unavailable), dispatch is by IPC
 * command id, and anything not in the table returns a defined error
 * instead of crashing:
 *
 *   unknown service name  -> err::service_not_found
 *   unknown command id    -> err::invalid_command
 *   stubbed command       -> err::unimplemented
 *   malformed message     -> err::invalid_header / err::invalid_descriptor
 *
 * Command ids follow the published 3dbrew service pages where cited in
 * the per-service comments; ids marked PROVISIONAL in this header are our
 * own wire contract until they are verified (see README "Known gaps").
 *
 * Requests travel through a thread-safe queue: producers submit a message
 * and block (host threads) or park (fake threads) until a consumer pumps
 * the queue and completes the reply.
 */
#pragma once

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "fs.hpp"
#include "ipc.hpp"
#include "mmio.hpp"
#include "result.hpp"
#include "trace.hpp"

namespace psds::runtime
{

// R01 response states for a command in a service table.
enum class CmdStatus
{
    implemented,
    partial,
    generic,     // accepted, fixed/zero effect (retail-stub equivalence)
    unavailable, // known but refused with err::unimplemented
};

const char *cmd_status_name(CmdStatus status);

struct CmdSpec
{
    u16 id;
    const char *name;
    CmdStatus status;
};

const CmdSpec *find_command(const std::vector<CmdSpec> &table, u16 id);

class Service;

// Handles are minted by the kernel; services ask for what they hand out.
class ServiceHandleMint
{
  public:
    virtual ~ServiceHandleMint() = default;
    virtual u32 mint_shared_memory(const char *name, u32 size) = 0;
    virtual u32 mint_event(const char *name) = 0;
    // Session handles for per-object command surfaces (FS file handles).
    virtual u32 mint_session(std::shared_ptr<Service> service) = 0;
    virtual void release_session(u32 handle) = 0;
};

// Everything a service may touch. Wired once by the guest OS assembly.
struct ServiceHost
{
    TraceLog &trace;
    Vfs &fs;
    HidSharedPage &hid;
    GpuFramebufferRegs &fb;
    LcdDevice &lcd;
    IoMap &io;
    ServiceHandleMint &handles;
};

class Service
{
  public:
    virtual ~Service() = default;
    virtual const char *name() const = 0;
    virtual const std::vector<CmdSpec> &commands() const = 0;
    // Dispatch one command. The request has already passed decoding. The
    // handler pushes payload words only; the manager prepends the result
    // code as word 1 of the response.
    virtual Result dispatch(const IpcRequest &request, IpcResponse &response);
};

// -----------------------------------------------------------------------
// Thread-safe request queue
// -----------------------------------------------------------------------

struct Session;

struct RequestMessage
{
    std::shared_ptr<Session> session;
    std::vector<u32> message;
    const IpcBufferSource *source{nullptr};
    std::vector<u32> reply;
    Result error{OK};

    bool done{false};
    mutable std::mutex mutex;
    std::condition_variable wake;

    void complete(std::vector<u32> words, Result result);
    // Blocks until complete() is called from any thread.
    void wait();
    bool finished() const;
};

class RequestQueue
{
  public:
    // Producer side: enqueue without blocking.
    void submit(std::shared_ptr<RequestMessage> message);
    // Consumer side: take one queued message, waiting up to `timeout`.
    std::shared_ptr<RequestMessage> take(std::chrono::milliseconds timeout);
    std::size_t pending() const;

  private:
    mutable std::mutex mutex_;
    std::condition_variable ready_;
    std::deque<std::shared_ptr<RequestMessage>> messages_;
};

// -----------------------------------------------------------------------
// Sessions and the manager
// -----------------------------------------------------------------------

struct Session
{
    u64 id{0};
    std::string name;
    std::shared_ptr<Service> service;
};

struct TableRow
{
    std::string service;
    u16 command_id;
    std::string command;
    CmdStatus status;
};

class ServiceManager
{
  public:
    explicit ServiceManager(ServiceHost host) : host_(host) {}

    void register_service(const std::string &name,
                          std::shared_ptr<Service> service);
    // Fails with err::service_not_found for unregistered names.
    std::shared_ptr<Session> connect(const std::string &name);
    // The registered service object for a name (srv: GetServiceHandle).
    std::shared_ptr<Service> lookup(const std::string &name) const;
    // Session for a service that exists only per handle (FS file sessions).
    std::shared_ptr<Session> open_session(std::shared_ptr<Service> service);
    void close_session(u64 session_id);

    // Queue a request and wait for the reply. Thread-safe; can be called
    // from host threads while another thread pumps.
    Result call(std::shared_ptr<Session> session, const std::vector<u32> &message,
                const IpcBufferSource &source, std::vector<u32> &reply);

    // Non-blocking submit used by the kernel's SendSyncRequest path: the
    // fake thread parks on the message and the scheduler pumps.
    std::shared_ptr<RequestMessage> submit(std::shared_ptr<Session> session,
                                           const std::vector<u32> &message,
                                           const IpcBufferSource &source);
    // Serve every queued request. Returns how many were served.
    std::size_t pump();
    std::size_t pump_one(std::chrono::milliseconds timeout);

    // R01 introspection: every registered service and command.
    std::vector<TableRow> table() const;
    std::vector<std::string> service_names() const;

  private:
    Result dispatch_locked(Session &session, const IpcRequest &request,
                           IpcResponse &response);
    void pump_message(RequestMessage &request);

    ServiceHost host_;
    mutable std::mutex mutex_;
    std::map<std::string, std::shared_ptr<Service>> services_;
    std::map<u64, std::shared_ptr<Session>> sessions_;
    RequestQueue queue_;
    u64 next_session_{1};
};

// -----------------------------------------------------------------------
// Concrete services
// -----------------------------------------------------------------------

// APT: lifecycle, applet events, sleep/wake (3dbrew "NS and APT Services").
// ids 0x0001-0x000D are the published table entries.
class AptService final : public Service
{
  public:
    explicit AptService(ServiceHost host) : host_(host) {}

    const char *name() const override { return "APT:U"; }
    const std::vector<CmdSpec> &commands() const override;
    Result dispatch(const IpcRequest &request, IpcResponse &response) override;

    // Host-side console lifecycle: queue DSP_SLEEP / DSP_WAKEUP parameters
    // and an InquireNotification entry (3dbrew command codes 8 / 9).
    void sleep_console();
    void wake_console();
    bool sleeping() const { return sleeping_; }
    void set_home_button_state(bool down) { power_button_ = down; }
    u32 cpu_time_limit() const { return cpu_limit_; }
    bool initialized() const { return initialized_; }

  private:
    struct Parameter
    {
        u32 source{0};
        u32 command{0};
        std::vector<u8> payload;
    };

    void sleep_console_locked();
    void wake_console_locked();

    ServiceHost host_;
    bool initialized_{false};
    bool enabled_{false};
    bool sleeping_{false};
    bool power_button_{false};
    u32 last_signaled_applet_{0x105}; // HOME menu applet id
    u32 cpu_limit_{30};               // percent, retail default
    std::deque<Parameter> inbox_;
    std::deque<std::string> notifications_;
    std::mutex mutex_;
};

// GSP: framebuffer flipping, GPU register access (3dbrew "GSP Services").
// ids follow the gsp::Gpu command table, including the published 0x0015
// TryAcquireRight / 0x0016 AcquireRight / 0x0017 ReleaseRight trio.
class GspService final : public Service
{
  public:
    explicit GspService(ServiceHost host) : host_(host) {}

    const char *name() const override { return "gsp::Gpu"; }
    const std::vector<CmdSpec> &commands() const override;
    Result dispatch(const IpcRequest &request, IpcResponse &response) override;

    bool has_right() const { return right_; }
    bool lcd_force_black() const { return force_black_; }
    u32 flips(unsigned screen) const { return flips_[screen]; }

  private:
    ServiceHost host_;
    bool right_{false};
    bool force_black_{false};
    std::array<u32, 2> flips_{};
    std::mutex mutex_;
};

// HID: input reports through the shared page (3dbrew "HID Services").
class HidService final : public Service
{
  public:
    explicit HidService(ServiceHost host) : host_(host) {}

    const char *name() const override { return "hid:USER"; }
    const std::vector<CmdSpec> &commands() const override;
    Result dispatch(const IpcRequest &request, IpcResponse &response) override;

    void set_sound_volume(u32 volume) { volume_ = volume; }
    u32 sound_volume() const { return volume_; }
    bool accelerometer_enabled() const { return accel_; }
    bool gyroscope_enabled() const { return gyro_; }

  private:
    ServiceHost host_;
    u32 volume_{0x3F};
    bool accel_{false};
    bool gyro_{false};
    u32 shared_handle_{0};
    std::array<u32, 4> event_handles_{};
    std::mutex mutex_;
};

// FS: archives, files, directories and the per-file / per-directory
// pseudo-services (3dbrew "Filesystem services"). Command ids follow the
// published FS:USER / file / directory tables; CloseArchive 0x080E is the
// published 0x080E0080 header (verified).
class FsService final : public Service
{
  public:
    explicit FsService(ServiceHost host) : host_(host) {}

    const char *name() const override { return "fs:USER"; }
    const std::vector<CmdSpec> &commands() const override;
    Result dispatch(const IpcRequest &request, IpcResponse &response) override;

  private:
    ServiceHost host_;
};

// Per-open-file command surface, reached with SendSyncRequest on the file
// handle exactly like a service session (3dbrew FSFile table).
class FileService final : public Service
{
  public:
    FileService(ServiceHost host, u64 file) : host_(host), file_(file) {}

    // Called right after the kernel mints the session handle this file is
    // reached through (FS:OpenFile / FS:OpenFileDirectly).
    void bind_session(u32 handle) { session_handle_ = handle; }
    const char *name() const override { return "fs:file"; }
    const std::vector<CmdSpec> &commands() const override;
    Result dispatch(const IpcRequest &request, IpcResponse &response) override;

  private:
    ServiceHost host_;
    u64 file_{0};
    u32 session_handle_{0};
};

// Per-open-directory command surface (3dbrew directory session table:
// Read 0x0801, Close 0x0802, Set/GetPriority 0x0803/0x0804). Read returns
// retail 0x228-byte DirectoryEntry blobs.
class DirectoryService final : public Service
{
  public:
    DirectoryService(ServiceHost host, u64 dir) : host_(host), dir_(dir) {}

    void bind_session(u32 handle) { session_handle_ = handle; }
    const char *name() const override { return "fs:dir"; }
    const std::vector<CmdSpec> &commands() const override;
    Result dispatch(const IpcRequest &request, IpcResponse &response) override;

  private:
    ServiceHost host_;
    u64 dir_{0};
    u32 session_handle_{0};
};

// srv: — the retail service manager port (3dbrew "Services", "Service
// Manager Port \"srv:\""). Guests ConnectToPort("srv:"), RegisterClient,
// then resolve services by name with GetServiceHandle; RegisterPort/
// GetPort move arbitrary handles under a name. The command ids 0x0001-0x000E
// are the published table.
class SrvService final : public Service
{
  public:
    SrvService(ServiceHost host, ServiceManager &manager)
        : host_(host), manager_(manager)
    {
    }

    const char *name() const override { return "srv:"; }
    const std::vector<CmdSpec> &commands() const override;
    Result dispatch(const IpcRequest &request, IpcResponse &response) override;

    bool client_registered() const { return registered_; }

  private:
    ServiceHost host_;
    ServiceManager &manager_;
    bool registered_{false};
    std::map<std::string, u32> ports_;
    std::mutex mutex_;
};

// GTS/PTM: time and battery. The retail shape is ptm:u (battery, shell,
// alarms), ptm:gets (common commands + 0x0401 GetSystemTime) and ptm:sets
// (0x0001 SetSystemTime only) — 3dbrew "PTM Services". The three services
// share one PtmState; the ids previously carried as PROVISIONAL 0x0002/
// 0x0003 were the ptm:u SetRtcAlarm/GetRtcAlarm slots and are resolved.
struct PtmState
{
    u32 battery{3}; // 0-5, the libctru range
    bool shell_closed{false};
    u64 time_seconds{0};
    u64 rtc_alarm{0};
    bool has_alarm{false};
    std::mutex mutex;
};
using PtmStatePtr = std::shared_ptr<PtmState>;

class TimeBatteryService final : public Service
{
  public:
    TimeBatteryService(ServiceHost host, PtmStatePtr state)
        : host_(host), state_(std::move(state))
    {
    }

    const char *name() const override { return "ptm:u"; }
    const std::vector<CmdSpec> &commands() const override;
    Result dispatch(const IpcRequest &request, IpcResponse &response) override;

    void set_battery_level(u32 level);
    void set_shell_state(bool closed);
    void set_system_time(u64 seconds);
    u32 battery_level() const;

  private:
    ServiceHost host_;
    PtmStatePtr state_;
};

// ptm:gets / ptm:sets / gts alias (shared state with ptm:u).
class PtMTimeService final : public Service
{
  public:
    PtMTimeService(ServiceHost host, PtmStatePtr state, bool setter)
        : host_(host), state_(std::move(state)), setter_(setter)
    {
    }

    const char *name() const override
    {
        return setter_ ? "ptm:sets" : "ptm:gets";
    }
    const std::vector<CmdSpec> &commands() const override;
    Result dispatch(const IpcRequest &request, IpcResponse &response) override;

  private:
    ServiceHost host_;
    PtmStatePtr state_;
    bool setter_{false};
};

// SOC: sockets over an in-memory loopback (3dbrew "Socket Services",
// soc:U command table). Sockets are host-testable: bind/listen/connect/
// send/recv all work between two ends of the same runtime, no network.
class SocService final : public Service
{
  public:
    explicit SocService(ServiceHost host) : host_(host) {}

    const char *name() const override { return "soc:U"; }
    const std::vector<CmdSpec> &commands() const override;
    Result dispatch(const IpcRequest &request, IpcResponse &response) override;

  private:
    struct Sock
    {
        int domain{2}; // AF_INET
        int type{1};   // SOCK_STREAM
        bool listening{false};
        bool closed{false};
        u16 port{0};
        u32 peer{0}; // fd of the connected peer, 0 = none
        std::deque<std::vector<u8>> rx;
        std::deque<u32> pending_accepts;
    };

    Sock *lookup(u32 fd);
    std::int32_t do_socket(int domain, int type, int protocol);
    std::int32_t do_bind(u32 fd, u16 port);
    std::int32_t do_listen(u32 fd, u32 backlog);
    std::int32_t do_accept(u32 fd);
    std::int32_t do_connect(u32 fd, u16 port);
    std::int32_t do_send(u32 fd, const std::vector<u8> &data);
    std::int32_t do_recv(u32 fd, u32 length, std::vector<u8> &out);
    std::int32_t do_close(u32 fd);

    ServiceHost host_;
    std::map<u32, Sock> sockets_;
    std::map<u16, u32> listeners_; // port -> listening fd
    u32 next_fd_{1};
    bool initialized_{false};
    std::mutex mutex_;
};

// Builds the full guest service set on one host and registers the names a
// title looks up at startup.
std::unique_ptr<ServiceManager> make_service_manager(ServiceHost host);

} // namespace psds::runtime
