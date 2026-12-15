/*
 * ps5-3ds - host proof of the PSDS /data/PSDS storage layer.
 * Copyright (C) 2026 BlackBearReloaded
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Compiles the exact logic from <ps5-baseline>/native/storage.cpp against a
 * mock syscall table and proves:
 *   - /data/PSDS/ and library/ art/ saves/ screenshots/ are created,
 *   - a file can be written, read back and deleted,
 *   - paths with ".." or absolute escapes are refused before any syscall,
 *   - an unavailable escape (sandbox intact) reports clean errors, no crash.
 * Also pins the resident /download0/elevate_proc flow, the 127.0.0.1:9021
 * helper exchange and the frozen 24-byte "ELV1" wire ABI from PShare.
 */
#include "storage.hpp"

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace
{
using namespace ps5::storage;

// ---------------------------------------------------------------------------
// Mock filesystem + transport
// ---------------------------------------------------------------------------

struct OpenFile
{
    std::string path;
    std::string data;
    unsigned long long offset{0};
};

struct Mock
{
    std::map<std::string, std::string> files;
    std::set<std::string> dirs;
    std::map<int, OpenFile> open_files;
    int next_fd{100};

    std::vector<std::string> mkdir_calls;
    unsigned open_calls{0};
    unsigned unlink_calls{0};
    unsigned rename_calls{0};
    unsigned list_calls{0};
    unsigned probe_opens{0};
    unsigned prepare_calls{0};
    unsigned sleeps{0};
    unsigned socket_calls{0};
    unsigned closes{0};

    std::string request_body;
    std::string result_body;
    bool marker_present{false};
    bool marker_claimed{false};

    // knobs
    int probe_open_failures{-1}; // -1 = fail every probe open
    int probe_list_failures{0};  // -1 = fail every /data listing
    bool corrupt_probe_read{false};
    bool prepare_ok{true};
    bool net_available{false};
    bool connect_fails{false};
    std::vector<std::uint8_t> replies;
    std::size_t received{0};
    std::vector<std::uint8_t> sent;
    std::uint16_t connected_port{0};

    std::function<int(const char *path)> on_open_fail; // errno to fail with
    std::function<int(const char *path)> on_mkdir_fail;
    std::function<int(const char *path)> on_unlink_fail;
    std::function<long long(int fd, unsigned long long length)> on_write_fail;

    void reset()
    {
        *this = Mock{};
    }

    static bool is_probe(const char *path)
    {
        return std::strncmp(path, "/data/.psds_probe_", 18) == 0;
    }
};

Mock mock;

int mock_open(const char *path, int flags, unsigned mode)
{
    (void)mode;
    ++mock.open_calls;
    if (mock.on_open_fail)
    {
        const int failure = mock.on_open_fail(path);
        if (failure != 0)
        {
            errno = failure;
            return -1;
        }
    }
    if (Mock::is_probe(path))
    {
        ++mock.probe_opens;
        if (mock.probe_open_failures < 0 ||
            static_cast<int>(mock.probe_opens) <= mock.probe_open_failures)
        {
            errno = EACCES;
            return -1;
        }
    }
    if ((flags & O_CREAT) != 0)
    {
        const auto existing = mock.files.find(path);
        if ((flags & O_EXCL) != 0 && existing != mock.files.end())
        {
            errno = EEXIST;
            return -1;
        }
        mock.files.emplace(path, std::string{});
    }
    else if (mock.files.count(path) == 0)
    {
        errno = ENOENT;
        return -1;
    }
    const int fd = mock.next_fd++;
    mock.open_files[fd] = {path, mock.files[path], 0};
    return fd;
}

long long mock_read(int fd, void *buffer, unsigned long long length)
{
    auto &file = mock.open_files.at(fd);
    const auto remaining = file.data.size() - file.offset;
    const auto count = remaining < length ? remaining : length;
    std::memcpy(buffer, file.data.data() + file.offset, count);
    file.offset += count;
    if (mock.corrupt_probe_read && Mock::is_probe(file.path.c_str()) && count != 0)
        static_cast<char *>(buffer)[0] = 'X';
    return static_cast<long long>(count);
}

long long mock_write(int fd, const void *buffer, unsigned long long length)
{
    if (mock.on_write_fail)
    {
        const long long forced = mock.on_write_fail(fd, length);
        if (forced != 0)
            return forced;
    }
    auto &file = mock.open_files.at(fd);
    const auto *bytes = static_cast<const char *>(buffer);
    file.data.append(bytes, static_cast<std::size_t>(length));
    file.offset = file.data.size();
    mock.files[file.path] = file.data;
    if (file.path == "/download0/lapy_owned_result")
        mock.result_body.append(bytes, static_cast<std::size_t>(length));
    if (file.path.rfind("/download0/.elevate_proc.", 0) == 0)
        mock.request_body.append(bytes, static_cast<std::size_t>(length));
    return static_cast<long long>(length);
}

long long mock_lseek(int fd, long long offset, int whence)
{
    if (whence != 0 || offset != 0)
    {
        errno = EINVAL;
        return -1;
    }
    mock.open_files.at(fd).offset = 0;
    return 0;
}

int mock_close(int fd)
{
    ++mock.closes;
    mock.open_files.erase(fd);
    return 0;
}

int mock_mkdir(const char *path, unsigned mode)
{
    (void)mode;
    mock.mkdir_calls.emplace_back(path);
    if (mock.on_mkdir_fail)
    {
        const int failure = mock.on_mkdir_fail(path);
        if (failure != 0)
        {
            errno = failure;
            return -1;
        }
    }
    if (mock.dirs.count(path) != 0 || mock.files.count(path) != 0)
    {
        errno = EEXIST;
        return -1;
    }
    mock.dirs.emplace(path);
    return 0;
}

int mock_unlink(const char *path)
{
    ++mock.unlink_calls;
    if (mock.on_unlink_fail)
    {
        const int failure = mock.on_unlink_fail(path);
        if (failure != 0)
        {
            errno = failure;
            return -1;
        }
    }
    if (std::strcmp(path, "/download0/elevate_proc") == 0)
    {
        // A resident daemon may have claimed the marker already.
        if (!mock.marker_present)
        {
            errno = ENOENT;
            return -1;
        }
        mock.marker_present = false;
        return 0;
    }
    if (mock.files.erase(path) != 0)
        return 0;
    errno = ENOENT;
    return -1;
}

int mock_rename(const char *from, const char *to)
{
    ++mock.rename_calls;
    const auto entry = mock.files.find(from);
    if (entry == mock.files.end())
    {
        errno = ENOENT;
        return -1;
    }
    mock.files[to] = entry->second;
    mock.files.erase(entry);
    if (std::strcmp(to, "/download0/elevate_proc") == 0)
        mock.marker_present = !mock.marker_claimed;
    return 0;
}

void *mock_opendir(const char *path)
{
    ++mock.list_calls;
    (void)path;
    if (mock.probe_list_failures < 0 ||
        static_cast<int>(mock.list_calls) <= mock.probe_list_failures)
    {
        errno = EPERM;
        return nullptr;
    }
    return &mock;
}

int mock_closedir(void *)
{
    return 0;
}

int mock_usleep(unsigned)
{
    ++mock.sleeps;
    return 0;
}

int mock_net_socket(const char *, int, int, int)
{
    ++mock.socket_calls;
    return 20;
}

int mock_net_connect(int, const void *address, unsigned length)
{
    if (length != 16)
    {
        errno = EINVAL;
        return -1;
    }
    const auto *bytes = static_cast<const std::uint8_t *>(address);
    mock.connected_port = static_cast<std::uint16_t>((bytes[2] << 8) | bytes[3]);
    if (mock.connect_fails)
    {
        errno = ECONNREFUSED;
        return -1;
    }
    return 0;
}

int mock_net_send(int, const void *buffer, unsigned long long length, int)
{
    const auto count = length < 7 ? length : 7;
    const auto *bytes = static_cast<const std::uint8_t *>(buffer);
    mock.sent.insert(mock.sent.end(), bytes, bytes + count);
    return static_cast<int>(count);
}

int mock_net_recv(int, void *buffer, unsigned long long length, int)
{
    const auto remaining = mock.replies.size() - mock.received;
    if (remaining == 0)
    {
        errno = EAGAIN;
        return -1;
    }
    auto count = length < 3 ? length : 3;
    if (count > remaining)
        count = remaining;
    std::memcpy(buffer, mock.replies.data() + mock.received, count);
    mock.received += count;
    return static_cast<int>(count);
}

int mock_net_setsockopt(int, int, int, const void *, unsigned)
{
    return 0;
}

int mock_net_socket_close(int)
{
    ++mock.closes;
    return 0;
}

Sys mock_sys()
{
    Sys sys{};
    sys.getpid_ = []() -> pid_t
    {
        return 4242;
    };
    sys.geteuid_ = []() -> uid_t
    {
        return 1000;
    };
    sys.seteuid_ = [](uid_t) -> int
    {
        ++mock.prepare_calls;
        if (!mock.prepare_ok)
        {
            errno = EPERM;
            return -1;
        }
        return 0;
    };
    sys.open_ = mock_open;
    sys.read_ = mock_read;
    sys.write_ = mock_write;
    sys.lseek_ = mock_lseek;
    sys.close_ = mock_close;
    sys.fchmod_ = [](int, unsigned) -> int
    {
        return 0;
    };
    sys.mkdir_ = mock_mkdir;
    sys.unlink_ = mock_unlink;
    sys.rename_ = mock_rename;
    sys.opendir_ = mock_opendir;
    sys.closedir_ = mock_closedir;
    sys.usleep_ = mock_usleep;
    if (mock.net_available)
    {
        sys.net_socket_ = mock_net_socket;
        sys.net_connect_ = mock_net_connect;
        sys.net_send_ = mock_net_send;
        sys.net_recv_ = mock_net_recv;
        sys.net_setsockopt_ = mock_net_setsockopt;
        sys.net_socket_close_ = mock_net_socket_close;
    }
    return sys;
}

// ---------------------------------------------------------------------------
// Harness
// ---------------------------------------------------------------------------

int failures = 0;
int current = 0;
const char *current_name = "";

bool check(bool condition, const char *expression, int line)
{
    if (!condition)
    {
        std::printf("not ok %d - %s (%s:%d): %s\n", current, current_name, __FILE__,
                    line, expression);
        ++failures;
    }
    return condition;
}

#define CHECK(expr)                                                                    \
    do                                                                                 \
    {                                                                                  \
        if (!check((expr), #expr, __LINE__))                                           \
            return;                                                                    \
    } while (0)

using Test = void (*)();

void run(const char *name, Test test)
{
    ++current;
    current_name = name;
    const int before = failures;
    mock.reset();
    test();
    if (failures == before)
        std::printf("ok %d - %s\n", current, name);
}

// ---------------------------------------------------------------------------
// Path policy
// ---------------------------------------------------------------------------

void test_joins_safe_relative_paths()
{
    char out[max_path];
    CHECK(join_under_root("saves/game.dat", out, sizeof(out)));
    CHECK(std::strcmp(out, "/data/PSDS/saves/game.dat") == 0);
    CHECK(join_under_root("art", out, sizeof(out)));
    CHECK(std::strcmp(out, "/data/PSDS/art") == 0);
    CHECK(join_under_root("library/a//b/./c.bin", out, sizeof(out)));
    CHECK(std::strcmp(out, "/data/PSDS/library/a/b/c.bin") == 0);
    CHECK(join_under_root("saves/", out, sizeof(out)));
    CHECK(std::strcmp(out, "/data/PSDS/saves") == 0);
}

void test_refuses_dotdot_segments()
{
    char out[max_path];
    CHECK(!join_under_root("..", out, sizeof(out)));
    CHECK(!join_under_root("../saves", out, sizeof(out)));
    CHECK(!join_under_root("saves/../../etc/passwd", out, sizeof(out)));
    CHECK(!join_under_root("saves/..", out, sizeof(out)));
    CHECK(!join_under_root("a/../b", out, sizeof(out)));
}

void test_refuses_absolute_and_empty()
{
    char out[max_path];
    CHECK(!join_under_root("", out, sizeof(out)));
    CHECK(!join_under_root(".", out, sizeof(out)));
    CHECK(!join_under_root("/data/PSDS/saves/x", out, sizeof(out)));
    CHECK(!join_under_root("/etc/passwd", out, sizeof(out)));
    const std::string_view with_nul{"saves/x\0y", 9};
    CHECK(!join_under_root(with_nul, out, sizeof(out)));
    const std::string over(max_relative + 1, 'a');
    CHECK(!join_under_root(over, out, sizeof(out)));
    CHECK(out[0] == '\0'); // refused joins never leave partial output
}

// ---------------------------------------------------------------------------
// Layout and file operations
// ---------------------------------------------------------------------------

void test_ensure_layout_creates_root_and_subdirs()
{
    const Result result = ensure_layout(mock_sys());
    CHECK(result.ok());
    CHECK(mock.mkdir_calls.size() == 5);
    CHECK(mock.mkdir_calls[0] == "/data/PSDS");
    CHECK(mock.mkdir_calls[1] == "/data/PSDS/library");
    CHECK(mock.mkdir_calls[2] == "/data/PSDS/art");
    CHECK(mock.mkdir_calls[3] == "/data/PSDS/saves");
    CHECK(mock.mkdir_calls[4] == "/data/PSDS/screenshots");
}

void test_ensure_layout_is_idempotent()
{
    mock.on_mkdir_fail = [](const char *) -> int
    {
        return EEXIST;
    };
    const Result result = ensure_layout(mock_sys());
    CHECK(result.ok());
    CHECK(mock.mkdir_calls.size() == 5);
}

void test_ensure_layout_reports_escape_unavailable()
{
    for (const int refusal : {EACCES, EPERM, ENOENT, EROFS})
    {
        mock.reset();
        mock.on_mkdir_fail = [refusal](const char *) -> int
        {
            return refusal;
        };
        const Result result = ensure_layout(mock_sys());
        CHECK(result.status == Status::escape_unavailable);
        CHECK(result.sys_errno == refusal);
        CHECK(!result.ok());
    }
}

void test_ensure_layout_reports_subdir_failures_as_io_error()
{
    mock.on_mkdir_fail = [](const char *path) -> int
    {
        return std::strcmp(path, "/data/PSDS") == 0 ? 0 : EACCES;
    };
    const Result result = ensure_layout(mock_sys());
    CHECK(result.status == Status::io_error);
    CHECK(result.sys_errno == EACCES);
}

void test_make_dir_creates_nested_folder()
{
    const Result result = make_dir(mock_sys(), "art/thumbs");
    CHECK(result.ok());
    CHECK(mock.dirs.count("/data/PSDS/art/thumbs") == 1);
    mock.on_mkdir_fail = [](const char *) -> int
    {
        return EEXIST;
    };
    const Result again = make_dir(mock_sys(), "art/thumbs");
    CHECK(again.status == Status::already_exists);
}

void test_write_read_delete_round_trip()
{
    const Sys sys = mock_sys();
    const char payload[] = "PSDS save data";
    Result result = write_file(sys, "saves/slot1.dat", payload, sizeof(payload) - 1);
    CHECK(result.ok());
    CHECK(mock.files.count("/data/PSDS/saves/slot1.dat") == 1);

    char buffer[64];
    ReadResult read = read_file(sys, "saves/slot1.dat", buffer, sizeof(buffer));
    CHECK(read.ok());
    CHECK(read.size == sizeof(payload) - 1);
    CHECK(std::memcmp(buffer, payload, read.size) == 0);

    result = delete_file(sys, "saves/slot1.dat");
    CHECK(result.ok());
    CHECK(mock.files.count("/data/PSDS/saves/slot1.dat") == 0);

    read = read_file(sys, "saves/slot1.dat", buffer, sizeof(buffer));
    CHECK(read.status == Status::not_found);
    const Result missing = delete_file(sys, "saves/slot1.dat");
    CHECK(missing.status == Status::not_found);
}

void test_write_replaces_existing_file()
{
    const Sys sys = mock_sys();
    CHECK(write_file(sys, "library/index.txt", "first", 5).ok());
    CHECK(write_file(sys, "library/index.txt", "second", 6).ok());
    char buffer[16];
    const ReadResult read = read_file(sys, "library/index.txt", buffer, sizeof(buffer));
    CHECK(read.ok() && read.size == 6);
    CHECK(std::memcmp(buffer, "second", 6) == 0);
}

void test_refused_paths_issue_no_syscalls()
{
    const Sys sys = mock_sys();
    const unsigned before = mock.open_calls + mock.unlink_calls +
                            static_cast<unsigned>(mock.mkdir_calls.size());
    CHECK(write_file(sys, "saves/../../escape.txt", "x", 1).status ==
          Status::invalid_path);
    CHECK(write_file(sys, "/data/PSDS/../../etc/passwd", "x", 1).status ==
          Status::invalid_path);
    CHECK(write_file(sys, "/etc/passwd", "x", 1).status == Status::invalid_path);
    CHECK(make_dir(sys, "../outside").status == Status::invalid_path);
    CHECK(delete_file(sys, "..").status == Status::invalid_path);
    char buffer[4];
    CHECK(read_file(sys, "../escape", buffer, sizeof(buffer)).status ==
          Status::invalid_path);
    const unsigned after = mock.open_calls + mock.unlink_calls +
                           static_cast<unsigned>(mock.mkdir_calls.size());
    CHECK(after == before);
    CHECK(mock.files.empty()); // nothing escaped the root
}

void test_write_rejects_null_data()
{
    const Sys sys = mock_sys();
    CHECK(write_file(sys, "saves/x", nullptr, 4).status == Status::invalid_path);
    CHECK(read_file(sys, "saves/x", nullptr, 4).status == Status::invalid_path);
}

void test_partial_write_never_corrupts_the_target()
{
    const Sys sys = mock_sys();
    CHECK(write_file(sys, "saves/slot2.dat", "original", 8).ok());
    mock.on_write_fail = [](int, unsigned long long length) -> long long
    {
        (void)length;
        errno = EIO;
        return -1;
    };
    const Result result = write_file(sys, "saves/slot2.dat", "replacement", 11);
    CHECK(result.status == Status::io_error);
    mock.on_write_fail = nullptr;
    char buffer[16];
    const ReadResult read = read_file(sys, "saves/slot2.dat", buffer, sizeof(buffer));
    CHECK(read.ok() && read.size == 8);
    CHECK(std::memcmp(buffer, "original", 8) == 0);
    for (const auto &entry : mock.files)
        CHECK(entry.first.find(".psdstmp-") == std::string::npos);
}

void test_read_reports_truncation()
{
    const Sys sys = mock_sys();
    CHECK(write_file(sys, "art/palette.bin", "0123456789", 10).ok());
    char buffer[4];
    const ReadResult read = read_file(sys, "art/palette.bin", buffer, sizeof(buffer));
    CHECK(read.status == Status::io_error);
    CHECK(read.size == 0);
    char exact[10];
    CHECK(read_file(sys, "art/palette.bin", exact, sizeof(exact)).ok());
}

void test_file_ops_report_escape_unavailable()
{
    const Sys sys = mock_sys();
    mock.on_open_fail = [](const char *) -> int
    {
        return EACCES;
    };
    mock.on_unlink_fail = [](const char *) -> int
    {
        return EACCES;
    };
    CHECK(write_file(sys, "saves/x", "x", 1).status == Status::escape_unavailable);
    char buffer[4];
    CHECK(read_file(sys, "saves/x", buffer, sizeof(buffer)).status ==
          Status::escape_unavailable);
    CHECK(delete_file(sys, "saves/x").status == Status::escape_unavailable);
}

// ---------------------------------------------------------------------------
// Escape proof and requests
// ---------------------------------------------------------------------------

void test_probe_passes_with_full_data_access()
{
    mock.probe_open_failures = 0;
    const Probe probe = probe_data(mock_sys());
    CHECK(probe.available && !probe.proof_failed);
    CHECK(mock.files.empty()); // the probe file is removed again
}

void test_probe_distinguishes_sandbox_and_fake_mounts()
{
    mock.probe_open_failures = -1;
    Probe probe = probe_data(mock_sys());
    CHECK(!probe.available && !probe.proof_failed);
    CHECK(probe.sys_errno == EACCES);

    mock.reset();
    mock.probe_open_failures = 0;
    mock.probe_list_failures = -1; // ShadowMountPlus 1.7: writes but will not list
    probe = probe_data(mock_sys());
    CHECK(!probe.available && !probe.proof_failed);
    CHECK(probe.sys_errno == EPERM);
}

void test_probe_flags_corrupt_round_trip()
{
    mock.probe_open_failures = 0;
    mock.corrupt_probe_read = true;
    const Probe probe = probe_data(mock_sys());
    CHECK(!probe.available && probe.proof_failed);
}

void test_escape_available_needs_no_request()
{
    mock.probe_open_failures = 0;
    const EscapeReport report = request_escape(mock_sys(), nullptr);
    CHECK(report.ok());
    CHECK(std::strcmp(report.path, "existing") == 0);
    CHECK(mock.prepare_calls == 0 && mock.socket_calls == 0);
    CHECK(mock.request_body.empty());
}

void test_escape_resident_success()
{
    mock.probe_open_failures = 1; // first probe fails, the resident wait succeeds
    const EscapeReport report = request_escape(mock_sys(), nullptr);
    CHECK(report.ok());
    CHECK(std::strcmp(report.path, "resident") == 0);
    CHECK(mock.prepare_calls == 1);
    CHECK(mock.socket_calls == 0);
    CHECK(mock.request_body == "{\"PID\":4242}\n");
    CHECK(mock.result_body == "DATA_OK=1 OPEN_ERRNO=0\n");
    CHECK(mock.marker_present); // consumed later by the resident daemon
}

void test_escape_resident_claimed_waits_out()
{
    mock.probe_open_failures = -1;
    mock.marker_claimed = true;
    const EscapeReport report = request_escape(mock_sys(), nullptr);
    CHECK(report.status == EscapeStatus::timeout);
    CHECK(std::strcmp(report.path, "resident") == 0);
    CHECK(mock.socket_calls == 0); // a claimed request never spawns a helper
}

void test_escape_helper_streams_and_exchanges()
{
    mock.probe_open_failures = 51; // existing + resident(30) + grace(20) fail
    mock.net_available = true;
    mock.files["/app0/psds-helper.elf"] = "ELF!";

    WireMessage prepare{};
    prepare.pid = 4242;
    prepare.kind = WireKind::prepare;
    WireMessage response{};
    response.pid = 4242;
    response.kind = WireKind::response;
    const auto *prepare_bytes = reinterpret_cast<const std::uint8_t *>(&prepare);
    const auto *response_bytes = reinterpret_cast<const std::uint8_t *>(&response);
    mock.replies.insert(mock.replies.end(), prepare_bytes,
                        prepare_bytes + sizeof(prepare));
    mock.replies.insert(mock.replies.end(), response_bytes,
                        response_bytes + sizeof(response));

    const EscapeReport report = request_escape(mock_sys(), "/app0/psds-helper.elf");
    CHECK(report.ok());
    CHECK(std::strcmp(report.path, "helper") == 0);
    CHECK(mock.socket_calls == 1);
    CHECK(mock.connected_port == 9021);

    // The helper file is streamed first, then the 24-byte request and the
    // 24-byte prepared message (PShare's wire order).
    CHECK(mock.sent.size() == 4 + 2 * sizeof(WireMessage));
    CHECK(std::memcmp(mock.sent.data(), "ELF!", 4) == 0);
    WireMessage request{};
    request.pid = 4242;
    CHECK(std::memcmp(mock.sent.data() + 4, &request, sizeof(request)) == 0);
    const auto &sent_prepared =
        *reinterpret_cast<const WireMessage *>(mock.sent.data() + 4 + sizeof(request));
    CHECK(sent_prepared.kind == WireKind::prepared);
}

void test_escape_helper_rejection_is_relayed()
{
    mock.probe_open_failures = -1;
    mock.net_available = true;
    mock.files["/app0/psds-helper.elf"] = "ELF!";
    WireMessage response{};
    response.pid = 4242;
    response.kind = WireKind::response;
    response.status = WireStatus::target_mismatch;
    const auto *bytes = reinterpret_cast<const std::uint8_t *>(&response);
    mock.replies.insert(mock.replies.end(), bytes, bytes + sizeof(response));

    const EscapeReport report = request_escape(mock_sys(), "/app0/psds-helper.elf");
    CHECK(report.status == EscapeStatus::target_mismatch);
}

void test_escape_prepare_failure_stops_before_request()
{
    mock.probe_open_failures = -1;
    mock.prepare_ok = false;
    const EscapeReport report = request_escape(mock_sys(), nullptr);
    CHECK(report.status == EscapeStatus::prepare_failed);
    CHECK(mock.request_body.empty());
    CHECK(mock.socket_calls == 0);
}

void test_escape_corrupt_proof_stops_before_request()
{
    mock.probe_open_failures = 0;
    mock.corrupt_probe_read = true;
    const EscapeReport report = request_escape(mock_sys(), nullptr);
    CHECK(report.status == EscapeStatus::apply_failed);
    CHECK(mock.request_body.empty());
    CHECK(mock.socket_calls == 0);
}

void test_escape_without_helper_reports_cleanly()
{
    mock.probe_open_failures = -1;
    const EscapeReport report = request_escape(mock_sys(), nullptr);
    CHECK(report.status == EscapeStatus::invalid_request);
    CHECK(std::strcmp(report.path, "helper") == 0);
    CHECK(mock.socket_calls == 0);
}

void test_wire_message_matches_the_frozen_abi()
{
    WireMessage request{};
    request.pid = 4242;
    const std::uint8_t golden[24] = {'E', 'L', 'V', '1', 1,    0,    24, 0,
                                     1,   0,   0,   0,   1,    0,    0,  0,
                                     0x92, 0x10, 0,  0,   0,    0,    0,  0};
    CHECK(sizeof(WireMessage) == 24);
    CHECK(std::memcmp(&request, golden, sizeof(golden)) == 0);
}

// ---------------------------------------------------------------------------
// Entry point and end-to-end: sandbox intact
// ---------------------------------------------------------------------------

void test_prepare_builds_layout_when_available()
{
    mock.probe_open_failures = 0;
    const PrepareResult outcome = prepare(mock_sys(), nullptr);
    CHECK(outcome.ok());
    CHECK(outcome.escape.ok());
    CHECK(outcome.layout.ok());
    CHECK(mock.mkdir_calls.size() == 5);
    CHECK(std::strcmp(base_dir(), "/data/PSDS") == 0);
}

void test_sandbox_intact_degrades_cleanly()
{
    mock.on_open_fail = [](const char *) -> int
    {
        return EACCES;
    };
    mock.on_mkdir_fail = [](const char *) -> int
    {
        return EACCES;
    };
    mock.on_unlink_fail = [](const char *) -> int
    {
        return EACCES;
    };
    const Sys sys = mock_sys(); // no net transport bound

    const Result layout = ensure_layout(sys);
    CHECK(layout.status == Status::escape_unavailable);
    CHECK(write_file(sys, "saves/x", "x", 1).status == Status::escape_unavailable);
    char buffer[4];
    CHECK(read_file(sys, "saves/x", buffer, sizeof(buffer)).status ==
          Status::escape_unavailable);
    CHECK(delete_file(sys, "saves/x").status == Status::escape_unavailable);

    const PrepareResult outcome = prepare(sys, "/app0/psds-helper.elf");
    CHECK(!outcome.ok());
    CHECK(outcome.escape.status == EscapeStatus::unavailable);
    CHECK(outcome.layout.status == Status::escape_unavailable);
    CHECK(std::strcmp(outcome.escape.path, "helper") == 0);
}
} // namespace

int main()
{
    run("joins safe relative paths", test_joins_safe_relative_paths);
    run("refuses .. segments", test_refuses_dotdot_segments);
    run("refuses absolute and empty paths", test_refuses_absolute_and_empty);
    run("ensure_layout creates root and subdirs", test_ensure_layout_creates_root_and_subdirs);
    run("ensure_layout is idempotent", test_ensure_layout_is_idempotent);
    run("ensure_layout reports escape_unavailable", test_ensure_layout_reports_escape_unavailable);
    run("ensure_layout reports subdir failures as io_error",
        test_ensure_layout_reports_subdir_failures_as_io_error);
    run("make_dir creates nested folder", test_make_dir_creates_nested_folder);
    run("write/read/delete round trip", test_write_read_delete_round_trip);
    run("write replaces existing file", test_write_replaces_existing_file);
    run("refused paths issue no syscalls", test_refused_paths_issue_no_syscalls);
    run("write rejects null data", test_write_rejects_null_data);
    run("partial write never corrupts the target", test_partial_write_never_corrupts_the_target);
    run("read reports truncation", test_read_reports_truncation);
    run("file ops report escape_unavailable", test_file_ops_report_escape_unavailable);
    run("probe passes with full /data access", test_probe_passes_with_full_data_access);
    run("probe distinguishes sandbox and fake mounts",
        test_probe_distinguishes_sandbox_and_fake_mounts);
    run("probe flags corrupt round trip", test_probe_flags_corrupt_round_trip);
    run("escape available needs no request", test_escape_available_needs_no_request);
    run("escape resident success", test_escape_resident_success);
    run("escape resident claimed waits out", test_escape_resident_claimed_waits_out);
    run("escape helper streams and exchanges", test_escape_helper_streams_and_exchanges);
    run("escape helper rejection is relayed", test_escape_helper_rejection_is_relayed);
    run("escape prepare failure stops before request",
        test_escape_prepare_failure_stops_before_request);
    run("escape corrupt proof stops before request",
        test_escape_corrupt_proof_stops_before_request);
    run("escape without helper reports cleanly", test_escape_without_helper_reports_cleanly);
    run("wire message matches the frozen ABI", test_wire_message_matches_the_frozen_abi);
    run("prepare builds layout when available", test_prepare_builds_layout_when_available);
    run("sandbox intact degrades cleanly", test_sandbox_intact_degrades_cleanly);

    if (failures != 0)
    {
        std::printf("# %d of %d checks failed\n", failures, current);
        return 1;
    }
    std::printf("# all %d tests passed\n", current);
    return 0;
}
