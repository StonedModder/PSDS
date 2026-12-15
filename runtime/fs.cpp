/*
 * ps5-3ds - PSDS guest OS service layer: virtual filesystem.
 * Copyright (C) 2026 BlackBearReloaded
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "fs.hpp"

#include <algorithm>
#include <cstring>

namespace psds::runtime
{

namespace
{

// Prefix helper for directory semantics ("saves" owns "saves/x", not
// "saves2/x").
bool under_prefix(const std::string &path, const std::string &prefix)
{
    if (prefix.empty())
        return true;
    return path.size() > prefix.size() && path.compare(0, prefix.size(),
                                                       prefix) == 0 &&
           path[prefix.size()] == '/';
}

} // namespace

Result fs_normalize_path(const std::string &in, std::string &out)
{
    if (in.empty() || in.size() > fs_max_path)
        return err::invalid_path;
    if (in.find('\0') != std::string::npos)
        return err::invalid_path;

    std::vector<std::string> segments;
    std::string segment;
    for (std::size_t i = 0; i <= in.size(); ++i)
    {
        const char c = i < in.size() ? in[i] : '/';
        if (c != '/')
        {
            segment.push_back(c);
            continue;
        }
        if (!segment.empty())
        {
            if (segment == "..")
                return err::invalid_path;
            if (segment != ".")
                segments.push_back(segment);
            segment.clear();
        }
    }

    out.clear();
    for (std::size_t i = 0; i < segments.size(); ++i)
    {
        if (i != 0)
            out.push_back('/');
        out += segments[i];
    }
    if (out.empty())
        return err::invalid_path;
    return OK;
}

Result fs_normalize_dir_path(const std::string &in, std::string &out)
{
    if (in.empty() || in == "/")
    {
        out.clear();
        return OK;
    }
    return fs_normalize_path(in, out);
}

// -----------------------------------------------------------------------
// InMemoryMount
// -----------------------------------------------------------------------

void InMemoryMount::seed(const std::string &path, const std::vector<u8> &bytes)
{
    std::lock_guard<std::mutex> lock(mutex_);
    files_[path] = bytes;
    touch_parents(path);
}

bool InMemoryMount::contains(const std::string &path) const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return files_.count(path) != 0;
}

std::vector<u8> InMemoryMount::contents(const std::string &path) const
{
    std::lock_guard<std::mutex> lock(mutex_);
    const auto at = files_.find(path);
    return at == files_.end() ? std::vector<u8>{} : at->second;
}

std::size_t InMemoryMount::file_count() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return files_.size();
}

void InMemoryMount::touch_parents(const std::string &path)
{
    std::size_t at = path.find('/');
    while (at != std::string::npos)
    {
        dirs_.insert(path.substr(0, at));
        at = path.find('/', at + 1);
    }
}

bool InMemoryMount::is_directory(const std::string &path) const
{
    if (path.empty())
        return true;
    if (dirs_.count(path) != 0)
        return true;
    for (const auto &entry : files_)
        if (under_prefix(entry.first, path))
            return true;
    return false;
}

Result InMemoryMount::open(const std::string &path, u32 flags, FileId &out)
{
    std::string clean;
    const Result normalized = fs_normalize_path(path, clean);
    if (normalized != OK)
        return normalized;

    std::lock_guard<std::mutex> lock(mutex_);
    auto at = files_.find(clean);
    const bool exists = at != files_.end();
    if (is_directory(clean))
        return err::access_denied;
    if ((flags & fs_open_exclusive) != 0 && exists)
        return err::already_exists;
    if (!exists && (flags & fs_open_create) == 0)
        return err::not_found;
    if (!exists)
        files_[clean] = std::vector<u8>{};
    if ((flags & fs_open_truncate) != 0)
        files_[clean].clear();
    if ((flags & (fs_open_read | fs_open_write)) == 0)
        return err::access_denied;

    Open handle;
    handle.path = clean;
    handle.cursor = (flags & fs_open_append) != 0 ? files_[clean].size() : 0;
    out = next_id_++;
    open_[out] = handle;
    return OK;
}

Result InMemoryMount::lookup(FileId file, Open *&out)
{
    const auto at = open_.find(file);
    if (at == open_.end())
        return err::invalid_handle;
    out = &at->second;
    return OK;
}

Result InMemoryMount::close(FileId file)
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (open_.erase(file) == 0)
        return err::invalid_handle;
    return OK;
}

Result InMemoryMount::seek(FileId file, std::uint64_t offset)
{
    std::lock_guard<std::mutex> lock(mutex_);
    Open *handle = nullptr;
    const Result found = lookup(file, handle);
    if (found != OK)
        return found;
    if (offset > files_[handle->path].size())
        return err::out_of_bounds;
    handle->cursor = offset;
    return OK;
}

Result InMemoryMount::read(FileId file, void *dst, u32 size, u32 &out_read)
{
    out_read = 0;
    if (dst == nullptr && size != 0)
        return err::invalid_path;
    std::lock_guard<std::mutex> lock(mutex_);
    Open *handle = nullptr;
    const Result found = lookup(file, handle);
    if (found != OK)
        return found;
    const std::vector<u8> &data = files_[handle->path];
    const std::uint64_t remaining = data.size() - handle->cursor;
    const std::uint64_t count = std::min<std::uint64_t>(remaining, size);
    if (count != 0)
        std::memcpy(dst, data.data() + handle->cursor,
                    static_cast<std::size_t>(count));
    handle->cursor += count;
    out_read = static_cast<u32>(count);
    return OK;
}

Result InMemoryMount::write(FileId file, const void *src, u32 size,
                            u32 &out_written)
{
    out_written = 0;
    if (src == nullptr && size != 0)
        return err::invalid_path;
    std::lock_guard<std::mutex> lock(mutex_);
    Open *handle = nullptr;
    const Result found = lookup(file, handle);
    if (found != OK)
        return found;
    std::vector<u8> &data = files_[handle->path];
    if (handle->cursor + size > data.size())
        data.resize(static_cast<std::size_t>(handle->cursor + size));
    if (size != 0)
        std::memcpy(data.data() + handle->cursor, src, size);
    handle->cursor += size;
    out_written = size;
    return OK;
}

Result InMemoryMount::size(FileId file, std::uint64_t &out)
{
    std::lock_guard<std::mutex> lock(mutex_);
    Open *handle = nullptr;
    const Result found = lookup(file, handle);
    if (found != OK)
        return found;
    out = files_[handle->path].size();
    return OK;
}

Result InMemoryMount::resize(FileId file, std::uint64_t size)
{
    std::lock_guard<std::mutex> lock(mutex_);
    Open *handle = nullptr;
    const Result found = lookup(file, handle);
    if (found != OK)
        return found;
    files_[handle->path].resize(static_cast<std::size_t>(size));
    return OK;
}

Result InMemoryMount::remove(const std::string &path)
{
    std::string clean;
    const Result normalized = fs_normalize_path(path, clean);
    if (normalized != OK)
        return normalized;
    std::lock_guard<std::mutex> lock(mutex_);
    if (is_directory(clean))
        return err::access_denied;
    if (files_.erase(clean) == 0)
        return err::not_found;
    return OK;
}

Result InMemoryMount::flush(FileId file)
{
    std::lock_guard<std::mutex> lock(mutex_);
    Open *handle = nullptr;
    return lookup(file, handle);
}

Result InMemoryMount::create_file(const std::string &path, std::uint64_t size)
{
    std::string clean;
    const Result normalized = fs_normalize_path(path, clean);
    if (normalized != OK)
        return normalized;
    std::lock_guard<std::mutex> lock(mutex_);
    if (files_.count(clean) != 0 || is_directory(clean))
        return err::already_exists;
    files_[clean].assign(static_cast<std::size_t>(size), 0);
    touch_parents(clean);
    return OK;
}

Result InMemoryMount::create_directory(const std::string &path)
{
    std::string clean;
    const Result normalized = fs_normalize_path(path, clean);
    if (normalized != OK)
        return normalized;
    std::lock_guard<std::mutex> lock(mutex_);
    if (files_.count(clean) != 0 || is_directory(clean))
        return err::already_exists;
    dirs_.insert(clean);
    touch_parents(clean);
    return OK;
}

Result InMemoryMount::remove_directory(const std::string &path, bool recursive)
{
    std::string clean;
    const Result normalized = fs_normalize_dir_path(path, clean);
    if (normalized != OK)
        return normalized;
    std::lock_guard<std::mutex> lock(mutex_);
    if (!is_directory(clean))
        return err::not_found;

    bool empty = true;
    for (const auto &entry : files_)
        if (under_prefix(entry.first, clean))
        {
            empty = false;
            break;
        }
    for (const auto &dir : dirs_)
        if (dir != clean && under_prefix(dir, clean))
        {
            empty = false;
            break;
        }
    if (!empty && !recursive)
        return err::directory_not_empty;

    for (auto at = files_.begin(); at != files_.end();)
        at = under_prefix(at->first, clean) ? files_.erase(at) : std::next(at);
    for (auto at = dirs_.begin(); at != dirs_.end();)
        at = (under_prefix(*at, clean) || *at == clean) ? dirs_.erase(at)
                                                       : std::next(at);
    return OK;
}

Result InMemoryMount::rename(const std::string &from, const std::string &to)
{
    std::string clean_from;
    std::string clean_to;
    Result state = fs_normalize_path(from, clean_from);
    if (state != OK)
        return state;
    state = fs_normalize_path(to, clean_to);
    if (state != OK)
        return state;

    std::lock_guard<std::mutex> lock(mutex_);
    const bool from_is_dir = is_directory(clean_from);
    const bool from_is_file = files_.count(clean_from) != 0;
    if (!from_is_file && !from_is_dir)
        return err::not_found;
    if (files_.count(clean_to) != 0 || is_directory(clean_to))
        return err::already_exists;

    if (from_is_file)
    {
        files_[clean_to] = std::move(files_[clean_from]);
        files_.erase(clean_from);
    }
    else
    {
        std::map<std::string, std::vector<u8>> moved;
        for (auto at = files_.begin(); at != files_.end();)
        {
            if (under_prefix(at->first, clean_from))
            {
                moved[clean_to + at->first.substr(clean_from.size())] =
                    std::move(at->second);
                at = files_.erase(at);
            }
            else
                ++at;
        }
        for (auto &entry : moved)
            files_[entry.first] = std::move(entry.second);
        std::set<std::string> moved_dirs;
        for (auto at = dirs_.begin(); at != dirs_.end();)
        {
            if (*at == clean_from || under_prefix(*at, clean_from))
            {
                moved_dirs.insert(clean_to + at->substr(clean_from.size()));
                at = dirs_.erase(at);
            }
            else
                ++at;
        }
        for (const auto &dir : moved_dirs)
            dirs_.insert(dir);
        dirs_.insert(clean_to);
    }
    touch_parents(clean_to);

    // Open file handles follow the move so a rename under an open file stays
    // well-defined.
    for (auto &handle : open_)
        if (handle.second.path == clean_from)
            handle.second.path = clean_to;
        else if (under_prefix(handle.second.path, clean_from))
            handle.second.path =
                clean_to + handle.second.path.substr(clean_from.size());
    return OK;
}

Result InMemoryMount::open_dir(const std::string &path, DirId &out)
{
    std::string clean;
    const Result normalized = fs_normalize_dir_path(path, clean);
    if (normalized != OK)
        return normalized;
    std::lock_guard<std::mutex> lock(mutex_);
    if (!is_directory(clean))
        return err::not_found;

    OpenDir handle;
    std::set<std::string> names;
    std::map<std::string, DirEntry> entries;
    for (const auto &entry : files_)
    {
        if (!under_prefix(entry.first, clean))
            continue;
        const std::string rest = entry.first.substr(
            clean.empty() ? 0 : clean.size() + 1);
        const std::size_t slash = rest.find('/');
        if (slash == std::string::npos)
        {
            DirEntry item;
            item.name = rest;
            item.size = entry.second.size();
            item.is_directory = false;
            entries[item.name] = item;
            names.insert(item.name);
        }
        else
        {
            const std::string name = rest.substr(0, slash);
            if (names.count(name) == 0 || entries[name].is_directory)
            {
                DirEntry item;
                item.name = name;
                item.size = 0;
                item.is_directory = true;
                entries[item.name] = item;
            }
            names.insert(name);
        }
    }
    for (const auto &dir : dirs_)
    {
        if (!under_prefix(dir, clean))
            continue;
        const std::string rest =
            dir.substr(clean.empty() ? 0 : clean.size() + 1);
        const std::size_t slash = rest.find('/');
        const std::string name =
            slash == std::string::npos ? rest : rest.substr(0, slash);
        if (name.empty())
            continue;
        DirEntry item;
        item.name = name;
        item.size = 0;
        item.is_directory = true;
        entries[item.name] = item;
    }
    for (const auto &entry : entries)
        handle.entries.push_back(entry.second);

    out = next_dir_id_++;
    open_dirs_[out] = std::move(handle);
    return OK;
}

Result InMemoryMount::read_dir(DirId dir, DirEntry &out, bool &has_entry)
{
    std::lock_guard<std::mutex> lock(mutex_);
    const auto at = open_dirs_.find(dir);
    if (at == open_dirs_.end())
        return err::invalid_handle;
    if (at->second.index >= at->second.entries.size())
    {
        has_entry = false;
        return OK;
    }
    out = at->second.entries[at->second.index++];
    has_entry = true;
    return OK;
}

Result InMemoryMount::close_dir(DirId dir)
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (open_dirs_.erase(dir) == 0)
        return err::invalid_handle;
    return OK;
}

// -----------------------------------------------------------------------
// Archive id table (3dbrew "Filesystem services", Archives section)
// -----------------------------------------------------------------------

const std::vector<ArchiveIdInfo> &archive_id_table()
{
    static const std::vector<ArchiveIdInfo> table = {
        {0x00000003, "SelfNCCH", false},
        {0x00000004, "SaveData", false},
        {0x00000006, "ExtSaveData", true},
        {0x00000007, "SharedExtSaveData", true},
        {0x00000008, "SystemSaveData", true},
        {0x00000009, "SDMC", false},
        {0x0000000A, "SDMCWriteOnly", false},
        {0x12345678, "BossExtSaveData", true},
        {0x12345679, "CardSpiFs", false},
        {0x1234567B, "ExtSaveDataFSPXI", true},
        {0x1234567C, "SystemSaveDataFSPXI", true},
        {0x1234567D, "NandRw", false},
        {0x1234567E, "NandRo", false},
        {0x1234567F, "NandRoWriteFs", false},
        {0x12345680, "ExtdataTransfer", true},
        {0x12345681, "SystemSaveDataTransfer", true},
        {0x12345682, "UnknownSpider", true},
        {0x2345678A, "TitleAccess", true},
        {0x2345678B, "TitleAccessLow", true},
        {0x2345678C, "TitleDatabase", true},
        {0x2345678D, "NandDatabase", false},
        {0x2345678E, "ProgramAccess", true},
        {0x567890AB, "NandCtrFs", false},
        {0x567890AC, "TwlPhoto", false},
        {0x567890AD, "TwlSound", false},
        {0x567890AE, "NandTwlFs", false},
        {0x567890AF, "NandWFs", false},
        {0x567890B0, "IdStorage", false},
        {0x567890B1, "GamecardSaveDataCheck", true},
        {0x567890B2, "UserSaveDataCheck", true},
        {0x567890B3, "AgbSaveData", false},
        {0x567890B4, "UserSaveDataCheckEx", true},
    };
    return table;
}

const ArchiveIdInfo *find_archive_id(std::uint32_t id)
{
    for (const auto &entry : archive_id_table())
        if (entry.id == id)
            return &entry;
    return nullptr;
}

// -----------------------------------------------------------------------
// Vfs
// -----------------------------------------------------------------------

void Vfs::register_mount(std::uint32_t archive_id, VfsMount &mount)
{
    std::lock_guard<std::mutex> lock(mutex_);
    mounts_[{archive_id, 0}] = &mount;
}

void Vfs::register_mount(std::uint32_t archive_id, std::uint64_t binary_key,
                         VfsMount &mount)
{
    std::lock_guard<std::mutex> lock(mutex_);
    mounts_[{archive_id, binary_key}] = &mount;
}

std::uint64_t Vfs::lowpath_key(std::uint32_t archive_id,
                               const std::vector<u32> &binary_lowpath,
                               Result &error)
{
    error = OK;
    const ArchiveIdInfo *info = find_archive_id(archive_id);
    if (info == nullptr)
    {
        error = err::not_found;
        return 0;
    }
    if (!info->binary_lowpath)
        return 0;
    if (binary_lowpath.empty())
    {
        error = err::invalid_descriptor;
        return 0;
    }
    switch (archive_id)
    {
    case 0x00000006: // ExtSaveData
    case 0x00000007: // Shared ExtSaveData
    case 0x12345678: // Boss extdata
    case 0x1234567B:
    case 0x12345680:
        // 3dbrew 4.2.1: DataAccessPath word, then ext save id lo/hi words.
        if (binary_lowpath.size() < 3)
        {
            error = err::invalid_descriptor;
            return 0;
        }
        return static_cast<std::uint64_t>(binary_lowpath[1]) |
               (static_cast<std::uint64_t>(binary_lowpath[2]) << 32);
    case 0x00000008: // SystemSaveData
    case 0x1234567C:
    case 0x12345681:
        // DataAccessPath word, then the save id (low word).
        if (binary_lowpath.size() < 2)
        {
            error = err::invalid_descriptor;
            return 0;
        }
        return binary_lowpath[1];
    default:
        // Other binary-lowpath ids carry per-archive structures; PSDS keys
        // them by the first u64 of the payload (README "Known gaps").
        return static_cast<std::uint64_t>(binary_lowpath[0]) |
               (binary_lowpath.size() > 1
                    ? (static_cast<std::uint64_t>(binary_lowpath[1]) << 32)
                    : 0);
    }
}

Result Vfs::open_archive(std::uint32_t archive_id, u64 &out_archive)
{
    return open_archive(archive_id, {}, out_archive);
}

Result Vfs::open_archive(std::uint32_t archive_id,
                         const std::vector<u32> &binary_lowpath,
                         u64 &out_archive)
{
    Result key_error = OK;
    const std::uint64_t key = lowpath_key(archive_id, binary_lowpath,
                                          key_error);
    if (key_error != OK)
        return key_error;

    std::lock_guard<std::mutex> lock(mutex_);
    const auto mount = mounts_.find({archive_id, key});
    if (mount == mounts_.end())
        return err::not_found;
    out_archive = next_archive_++;
    archives_[out_archive] = ArchiveEntry{mount->second};
    return OK;
}

Result Vfs::close_archive(u64 archive)
{
    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto &file : files_)
        if (file.second.archive_handle == archive)
            return err::access_denied; // files still open on this archive
    for (const auto &dir : dirs_)
        if (dir.second.archive_handle == archive)
            return err::access_denied; // directories still open
    if (archives_.erase(archive) == 0)
        return err::invalid_handle;
    return OK;
}

Result Vfs::mount_of(u64 archive, VfsMount *&out)
{
    const auto at = archives_.find(archive);
    if (at == archives_.end())
        return err::invalid_handle;
    out = at->second.mount;
    return OK;
}

Result Vfs::open_file(u64 archive, const std::string &path, u32 flags,
                      u64 &out_file)
{
    std::string clean;
    const Result normalized = fs_normalize_path(path, clean);
    if (normalized != OK)
        return normalized;

    VfsMount *mount = nullptr;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const Result found = mount_of(archive, mount);
        if (found != OK)
            return found;
    }

    FileId mount_file = 0;
    const Result opened = mount->open(clean, flags, mount_file);
    if (opened != OK)
        return opened;

    std::lock_guard<std::mutex> lock(mutex_);
    out_file = next_file_++;
    files_[out_file] = FileEntry{archive, mount, mount_file};
    return OK;
}

Result Vfs::open_file_direct(std::uint32_t archive_id, const std::string &path,
                             u32 flags, u64 &out_file)
{
    u64 archive = 0;
    const Result opened = open_archive(archive_id, archive);
    if (opened != OK)
        return opened;
    const Result file = open_file(archive, path, flags, out_file);
    if (file != OK)
    {
        close_archive(archive);
        return file;
    }
    // A directly-opened file keeps its archive entry alive until the caller
    // closes the file and then the archive, exactly like the two-step flow.
    return OK;
}

Result Vfs::find_file(u64 file, FileEntry &out)
{
    const auto at = files_.find(file);
    if (at == files_.end())
        return err::invalid_handle;
    out = at->second;
    return OK;
}

Result Vfs::close_file(u64 file)
{
    VfsMount *mount = nullptr;
    FileId mount_file = 0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto at = files_.find(file);
        if (at == files_.end())
            return err::invalid_handle;
        mount = at->second.mount;
        mount_file = at->second.mount_file;
        files_.erase(at);
    }
    return mount->close(mount_file);
}

Result Vfs::seek(u64 file, std::uint64_t offset)
{
    FileEntry entry;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const Result found = find_file(file, entry);
        if (found != OK)
            return found;
    }
    return entry.mount->seek(entry.mount_file, offset);
}

Result Vfs::read(u64 file, void *dst, u32 size, u32 &out_read)
{
    FileEntry entry;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const Result found = find_file(file, entry);
        if (found != OK)
            return found;
    }
    return entry.mount->read(entry.mount_file, dst, size, out_read);
}

Result Vfs::write(u64 file, const void *src, u32 size, u32 &out_written)
{
    FileEntry entry;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const Result found = find_file(file, entry);
        if (found != OK)
            return found;
    }
    return entry.mount->write(entry.mount_file, src, size, out_written);
}

Result Vfs::file_size(u64 file, std::uint64_t &out)
{
    FileEntry entry;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const Result found = find_file(file, entry);
        if (found != OK)
            return found;
    }
    return entry.mount->size(entry.mount_file, out);
}

Result Vfs::resize(u64 file, std::uint64_t size)
{
    FileEntry entry;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const Result found = find_file(file, entry);
        if (found != OK)
            return found;
    }
    return entry.mount->resize(entry.mount_file, size);
}

Result Vfs::remove(u64 archive, const std::string &path)
{
    std::string clean;
    const Result normalized = fs_normalize_path(path, clean);
    if (normalized != OK)
        return normalized;
    VfsMount *mount = nullptr;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const Result found = mount_of(archive, mount);
        if (found != OK)
            return found;
    }
    return mount->remove(clean);
}

Result Vfs::flush(u64 file)
{
    FileEntry entry;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const Result found = find_file(file, entry);
        if (found != OK)
            return found;
    }
    return entry.mount->flush(entry.mount_file);
}

Result Vfs::create_file(u64 archive, const std::string &path,
                        std::uint64_t size)
{
    std::string clean;
    const Result normalized = fs_normalize_path(path, clean);
    if (normalized != OK)
        return normalized;
    VfsMount *mount = nullptr;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const Result found = mount_of(archive, mount);
        if (found != OK)
            return found;
    }
    return mount->create_file(clean, size);
}

Result Vfs::create_directory(u64 archive, const std::string &path)
{
    std::string clean;
    const Result normalized = fs_normalize_path(path, clean);
    if (normalized != OK)
        return normalized;
    VfsMount *mount = nullptr;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const Result found = mount_of(archive, mount);
        if (found != OK)
            return found;
    }
    return mount->create_directory(clean);
}

Result Vfs::delete_directory(u64 archive, const std::string &path,
                             bool recursive)
{
    std::string clean;
    const Result normalized = fs_normalize_dir_path(path, clean);
    if (normalized != OK)
        return normalized;
    VfsMount *mount = nullptr;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const Result found = mount_of(archive, mount);
        if (found != OK)
            return found;
    }
    return mount->remove_directory(clean, recursive);
}

Result Vfs::rename(u64 archive, const std::string &from, const std::string &to)
{
    std::string clean_from;
    std::string clean_to;
    Result state = fs_normalize_path(from, clean_from);
    if (state != OK)
        return state;
    state = fs_normalize_path(to, clean_to);
    if (state != OK)
        return state;
    VfsMount *mount = nullptr;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const Result found = mount_of(archive, mount);
        if (found != OK)
            return found;
    }
    return mount->rename(clean_from, clean_to);
}

Result Vfs::open_dir(u64 archive, const std::string &path, u64 &out_dir)
{
    std::string clean;
    const Result normalized = fs_normalize_dir_path(path, clean);
    if (normalized != OK)
        return normalized;

    VfsMount *mount = nullptr;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const Result found = mount_of(archive, mount);
        if (found != OK)
            return found;
    }

    DirId mount_dir = 0;
    const Result opened = mount->open_dir(clean, mount_dir);
    if (opened != OK)
        return opened;

    std::lock_guard<std::mutex> lock(mutex_);
    out_dir = next_dir_++;
    dirs_[out_dir] = DirHandleEntry{archive, mount, mount_dir};
    return OK;
}

Result Vfs::read_dir(u64 dir, DirEntry &out, bool &has_entry)
{
    DirHandleEntry entry;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto at = dirs_.find(dir);
        if (at == dirs_.end())
            return err::invalid_handle;
        entry = at->second;
    }
    return entry.mount->read_dir(entry.mount_dir, out, has_entry);
}

Result Vfs::close_dir(u64 dir)
{
    DirHandleEntry entry;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto at = dirs_.find(dir);
        if (at == dirs_.end())
            return err::invalid_handle;
        entry = at->second;
        dirs_.erase(at);
    }
    return entry.mount->close_dir(entry.mount_dir);
}

} // namespace psds::runtime
