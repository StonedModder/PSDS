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

// -----------------------------------------------------------------------
// InMemoryMount
// -----------------------------------------------------------------------

void InMemoryMount::seed(const std::string &path, const std::vector<u8> &bytes)
{
    std::lock_guard<std::mutex> lock(mutex_);
    files_[path] = bytes;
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

Result InMemoryMount::open(const std::string &path, u32 flags, FileId &out)
{
    std::string clean;
    const Result normalized = fs_normalize_path(path, clean);
    if (normalized != OK)
        return normalized;

    std::lock_guard<std::mutex> lock(mutex_);
    auto at = files_.find(clean);
    const bool exists = at != files_.end();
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

// -----------------------------------------------------------------------
// Vfs
// -----------------------------------------------------------------------

void Vfs::register_mount(std::uint32_t archive_id, VfsMount &mount)
{
    std::lock_guard<std::mutex> lock(mutex_);
    mounts_[archive_id] = &mount;
}

Result Vfs::open_archive(std::uint32_t archive_id, u64 &out_archive)
{
    std::lock_guard<std::mutex> lock(mutex_);
    const auto mount = mounts_.find(archive_id);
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
    if (archives_.erase(archive) == 0)
        return err::invalid_handle;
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
        const auto at = archives_.find(archive);
        if (at == archives_.end())
            return err::invalid_handle;
        mount = at->second.mount;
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
        const auto at = archives_.find(archive);
        if (at == archives_.end())
            return err::invalid_handle;
        mount = at->second.mount;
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

} // namespace psds::runtime
