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
 *
 * Archive ids follow the published table on 3dbrew "Filesystem services"
 * (Archives section); the id plus its binary lowpath (where the id requires
 * one) selects the mount, so extdata and system-save archives resolve the
 * way a real title resolves them.
 */
#pragma once

#include <cstdint>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <vector>

#include "ipc.hpp"
#include "result.hpp"

namespace psds::runtime
{

using FileId = std::uint64_t;
using DirId = std::uint64_t;

// Open flags. Retail FS:OpenFile OpenFlags only define bits 0-2 (Read,
// Write, Create, 3dbrew "Common Types"); the extra PSDS bits below refine
// open-with-create semantics without new command ids.
inline constexpr u32 fs_open_read = 0x00000001;
inline constexpr u32 fs_open_write = 0x00000002;
inline constexpr u32 fs_open_create = 0x00000004;
inline constexpr u32 fs_open_truncate = 0x00000008;
inline constexpr u32 fs_open_exclusive = 0x00000010;
inline constexpr u32 fs_open_append = 0x00000020;

inline constexpr std::size_t fs_max_path = 255;

// One directory listing entry (the mount-level view; the service layer packs
// these into the retail 0x228-byte DirectoryEntry blob, 3dbrew "Common
// Types").
struct DirEntry
{
    std::string name;
    std::uint64_t size{0};
    bool is_directory{false};
};

// Path policy shared by every mount: relative, no "." / ".." segments, no
// embedded NUL, at most fs_max_path bytes, leading '/' optional and
// stripped, duplicate separators collapsed. Returns err::invalid_path on
// refusal. Never touches the mount on refusal.
Result fs_normalize_path(const std::string &in, std::string &out);
// Same policy for directory paths; additionally accepts "" and "/" for the
// archive root (normalized to "").
Result fs_normalize_dir_path(const std::string &in, std::string &out);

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

    // File/directory creation and rename (FS:CreateFile/CreateDirectory/
    // RenameFile/RenameDirectory). `create_file` preallocates `size` bytes.
    // `rename` works for files and directories alike.
    virtual Result create_file(const std::string &path, std::uint64_t size) = 0;
    virtual Result create_directory(const std::string &path) = 0;
    virtual Result remove_directory(const std::string &path, bool recursive) = 0;
    virtual Result rename(const std::string &from, const std::string &to) = 0;

    // Directory handles (FS:OpenDirectory / FSDir:Read / FSDir:Close).
    // "" is the archive root. read_dir returns one immediate child per call
    // and reports has_entry=false after the last one.
    virtual Result open_dir(const std::string &path, DirId &out) = 0;
    virtual Result read_dir(DirId dir, DirEntry &out, bool &has_entry) = 0;
    virtual Result close_dir(DirId dir) = 0;
};

// In-memory mount: the host-testable stand-in for a real save/romfs mount.
// Files are keyed by normalized path; directories are either implied by
// path prefixes or created explicitly, and listings are snapshot at open.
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
    Result create_file(const std::string &path, std::uint64_t size) override;
    Result create_directory(const std::string &path) override;
    Result remove_directory(const std::string &path, bool recursive) override;
    Result rename(const std::string &from, const std::string &to) override;
    Result open_dir(const std::string &path, DirId &out) override;
    Result read_dir(DirId dir, DirEntry &out, bool &has_entry) override;
    Result close_dir(DirId dir) override;

  private:
    struct Open
    {
        std::string path;
        std::uint64_t cursor{0};
    };
    struct OpenDir
    {
        std::vector<DirEntry> entries;
        std::size_t index{0};
    };

    Result lookup(FileId file, Open *&out);
    bool is_directory(const std::string &path) const;
    void touch_parents(const std::string &path);

    mutable std::mutex mutex_;
    std::map<std::string, std::vector<u8>> files_;
    std::set<std::string> dirs_;
    std::map<FileId, Open> open_;
    std::map<DirId, OpenDir> open_dirs_;
    FileId next_id_{1};
    DirId next_dir_id_{1};
};

// The published archive id table (3dbrew "Filesystem services", Archives
// section). `binary_lowpath` marks the ids whose OpenArchive lowpath is a
// binary path (meaning per archive; for extdata/system-save it carries the
// save id, see Vfs::open_archive).
struct ArchiveIdInfo
{
    std::uint32_t id;
    const char *name;
    bool binary_lowpath;
};

const std::vector<ArchiveIdInfo> &archive_id_table();
const ArchiveIdInfo *find_archive_id(std::uint32_t id);

// Archive registry: archive id + binary-lowpath key -> mount, with
// VFS-level file handles that survive archive close only until every file
// is closed (closing an archive with open files is refused).
class Vfs
{
  public:
    // Empty-lowpath archives (SaveData, SDMC, SelfNCCH, ...).
    void register_mount(std::uint32_t archive_id, VfsMount &mount);
    // Binary-lowpath archives keyed by the id the lowpath selects: the
    // ext save id for ExtSaveData/Shared ExtSaveData (ids 6/7), the save id
    // for SystemSaveData (id 8), a PSDS-defined u64 for the rest.
    void register_mount(std::uint32_t archive_id, std::uint64_t binary_key,
                        VfsMount &mount);

    // Empty-lowpath convenience (calls open_archive with no binary words).
    Result open_archive(std::uint32_t archive_id, u64 &out_archive);
    // Full form: parses the binary lowpath per the archive-id table
    // (3dbrew 4.2.1: extdata = DataAccessPath + ext save id lo/hi words,
    // system save = DataAccessPath + save id word).
    Result open_archive(std::uint32_t archive_id,
                        const std::vector<u32> &binary_lowpath,
                        u64 &out_archive);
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

    // Create / rename / directory operations (FS:CreateFile, FS:CreateDirectory,
    // FS:DeleteDirectory, FS:DeleteDirectoryRecursively, FS:RenameFile,
    // FS:RenameDirectory, FS:OpenDirectory).
    Result create_file(u64 archive, const std::string &path,
                       std::uint64_t size);
    Result create_directory(u64 archive, const std::string &path);
    Result delete_directory(u64 archive, const std::string &path,
                            bool recursive);
    Result rename(u64 archive, const std::string &from, const std::string &to);
    Result open_dir(u64 archive, const std::string &path, u64 &out_dir);
    Result read_dir(u64 dir, DirEntry &out, bool &has_entry);
    Result close_dir(u64 dir);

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
    struct DirHandleEntry
    {
        u64 archive_handle{0};
        VfsMount *mount{nullptr};
        DirId mount_dir{0};
    };

    Result find_file(u64 file, FileEntry &out);
    Result mount_of(u64 archive, VfsMount *&out);
    static std::uint64_t lowpath_key(std::uint32_t archive_id,
                                    const std::vector<u32> &binary_lowpath,
                                    Result &error);

    std::mutex mutex_;
    std::map<std::pair<std::uint32_t, std::uint64_t>, VfsMount *> mounts_;
    std::map<u64, ArchiveEntry> archives_;
    std::map<u64, FileEntry> files_;
    std::map<u64, DirHandleEntry> dirs_;
    u64 next_archive_{0x100};
    u64 next_file_{0x200};
    u64 next_dir_{0x300};
};

} // namespace psds::runtime
