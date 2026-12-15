/*
 * ps5-3ds - PSDS guest OS service layer: virtual filesystem.
 * Copyright (C) 2026 BlackBearReloaded
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The guest FS layer (wiki/21 R05) speaks open/read/write/seek against
 * archives. An archive is backed by a caller-supplied VfsMount: the shipping
 * target mounts real save/romfs storage, tests mount InMemoryMount. The
 * service layer only enforces the path policy and the handle bookkeeping;
 * all storage semantics live in the mount.
 */
#pragma once

#include <cstdint>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#include "ipc.hpp"
#include "result.hpp"

namespace psds::runtime
{

using FileId = std::uint64_t;

// Open flags, the subset of 3dbrew FS:OpenFile flags we honor.
inline constexpr u32 fs_open_read = 0x00000001;
inline constexpr u32 fs_open_write = 0x00000002;
inline constexpr u32 fs_open_create = 0x00000004;
inline constexpr u32 fs_open_truncate = 0x00000008;
inline constexpr u32 fs_open_exclusive = 0x00000010;
inline constexpr u32 fs_open_append = 0x00000020;

inline constexpr std::size_t fs_max_path = 255;

// Path policy shared by every mount: relative, no "." / ".." segments, no
// embedded NUL, at most fs_max_path bytes, leading '/' optional and
// stripped, duplicate separators collapsed. Returns err::invalid_path on
// refusal. Never touches the mount on refusal.
Result fs_normalize_path(const std::string &in, std::string &out);

class VfsMount
{
  public:
    virtual ~VfsMount() = default;

    virtual Result open(const std::string &path, u32 flags, FileId &out) = 0;
    virtual Result close(FileId file) = 0;
    // Absolute cursor move. Returns err::out_of_bounds for offsets past EOF.
    virtual Result seek(FileId file, std::uint64_t offset) = 0;
    // Read/write at the cursor; partial reads at EOF are success.
    virtual Result read(FileId file, void *dst, u32 size, u32 &out_read) = 0;
    virtual Result write(FileId file, const void *src, u32 size,
                         u32 &out_written) = 0;
    virtual Result size(FileId file, std::uint64_t &out) = 0;
    virtual Result resize(FileId file, std::uint64_t size) = 0;
    virtual Result remove(const std::string &path) = 0;
    // Writeback hook; the memory mount treats it as already durable.
    virtual Result flush(FileId file) = 0;
};

// In-memory mount: the host-testable stand-in for a real save/romfs mount.
class InMemoryMount final : public VfsMount
{
  public:
    // Seeding and inspection helpers (outside the VfsMount contract).
    void seed(const std::string &path, const std::vector<u8> &bytes);
    bool contains(const std::string &path) const;
    std::vector<u8> contents(const std::string &path) const;
    std::size_t file_count() const;

    // VfsMount
    Result open(const std::string &path, u32 flags, FileId &out) override;
    Result close(FileId file) override;
    Result seek(FileId file, std::uint64_t offset) override;
    Result read(FileId file, void *dst, u32 size, u32 &out_read) override;
    Result write(FileId file, const void *src, u32 size,
                 u32 &out_written) override;
    Result size(FileId file, std::uint64_t &out) override;
    Result resize(FileId file, std::uint64_t size) override;
    Result remove(const std::string &path) override;
    Result flush(FileId file) override;

  private:
    struct Open
    {
        std::string path;
        std::uint64_t cursor{0};
    };

    Result lookup(FileId file, Open *&out);

    mutable std::mutex mutex_;
    std::map<std::string, std::vector<u8>> files_;
    std::map<FileId, Open> open_;
    FileId next_id_{1};
};

// Archive registry: archive id -> mount, with VFS-level file handles that
// survive archive close only until every file is closed (closing an archive
// with open files is refused).
class Vfs
{
  public:
    void register_mount(std::uint32_t archive_id, VfsMount &mount);

    Result open_archive(std::uint32_t archive_id, u64 &out_archive);
    Result close_archive(u64 archive);
    Result open_file(u64 archive, const std::string &path, u32 flags,
                     u64 &out_file);
    Result open_file_direct(std::uint32_t archive_id, const std::string &path,
                            u32 flags, u64 &out_file);

    Result close_file(u64 file);
    Result seek(u64 file, std::uint64_t offset);
    Result read(u64 file, void *dst, u32 size, u32 &out_read);
    Result write(u64 file, const void *src, u32 size, u32 &out_written);
    Result file_size(u64 file, std::uint64_t &out);
    Result resize(u64 file, std::uint64_t size);
    Result remove(u64 archive, const std::string &path);
    Result flush(u64 file);

  private:
    struct ArchiveEntry
    {
        VfsMount *mount{nullptr};
    };
    struct FileEntry
    {
        u64 archive_handle{0};
        VfsMount *mount{nullptr};
        FileId mount_file{0};
    };

    Result find_file(u64 file, FileEntry &out);

    std::mutex mutex_;
    std::map<std::uint32_t, VfsMount *> mounts_;
    std::map<u64, ArchiveEntry> archives_;
    std::map<u64, FileEntry> files_;
    u64 next_archive_{0x100};
    u64 next_file_{0x200};
};

} // namespace psds::runtime
