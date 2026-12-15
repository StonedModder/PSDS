/*
 * ps5-3ds - host tests: virtual filesystem with an in-memory mount.
 * Copyright (C) 2026 BlackBearReloaded
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <string>
#include <vector>

#include "fs.hpp"
#include "harness.hpp"

using namespace psds::runtime;

namespace
{

std::vector<u8> bytes(const std::string &text)
{
    return std::vector<u8>(text.begin(), text.end());
}

std::string text(const std::vector<u8> &raw)
{
    return std::string(raw.begin(), raw.end());
}

} // namespace

TEST("normalizes safe relative paths", fs_normalizes_paths)
{
    std::string out;
    CHECK(fs_normalize_path("saves/game.dat", out) == OK);
    CHECK(out == "saves/game.dat");
    CHECK(fs_normalize_path("/saves//game.dat", out) == OK);
    CHECK(out == "saves/game.dat");
    CHECK(fs_normalize_path("saves/./game.dat", out) == OK);
    CHECK(out == "saves/game.dat");
    CHECK(fs_normalize_path("saves/", out) == OK);
    CHECK(out == "saves");
}

TEST("refuses .. segments and escapes", fs_refuses_escapes)
{
    std::string out;
    CHECK(fs_normalize_path("..", out) == err::invalid_path);
    CHECK(fs_normalize_path("../etc/passwd", out) == err::invalid_path);
    CHECK(fs_normalize_path("saves/../../etc", out) == err::invalid_path);
    CHECK(fs_normalize_path("a/../b", out) == err::invalid_path);
}

TEST("refuses empty, embedded NUL and over-long paths", fs_refuses_bad_paths)
{
    std::string out;
    CHECK(fs_normalize_path("", out) == err::invalid_path);
    std::string with_nul("save");
    with_nul.push_back('\0');
    with_nul += "x";
    CHECK(fs_normalize_path(with_nul, out) == err::invalid_path);
    CHECK(fs_normalize_path(std::string(fs_max_path + 1, 'x'), out) ==
          err::invalid_path);
}

TEST("open read write seek round trip", fs_round_trip)
{
    InMemoryMount mount;
    FileId file = 0;
    CHECK(mount.open("save.dat", fs_open_read | fs_open_write | fs_open_create,
                     file) == OK);
    u32 wrote = 0;
    CHECK(mount.write(file, "hello", 5, wrote) == OK);
    CHECK(wrote == 5);
    CHECK(mount.seek(file, 0) == OK);
    char buffer[8] = {};
    u32 got = 0;
    CHECK(mount.read(file, buffer, 8, got) == OK);
    CHECK(got == 5);
    CHECK(std::string(buffer, 5) == "hello");
    CHECK(mount.close(file) == OK);
    CHECK(mount.contains("save.dat"));
}

TEST("partial reads report fewer bytes at EOF", fs_partial_read)
{
    InMemoryMount mount;
    mount.seed("data.bin", bytes("abc"));
    FileId file = 0;
    CHECK(mount.open("data.bin", fs_open_read, file) == OK);
    char buffer[8] = {};
    u32 got = 0;
    CHECK(mount.read(file, buffer, 8, got) == OK);
    CHECK(got == 3);
    CHECK(mount.read(file, buffer, 8, got) == OK);
    CHECK(got == 0);
}

TEST("seek past EOF is refused", fs_seek_bounds)
{
    InMemoryMount mount;
    mount.seed("data.bin", bytes("abc"));
    FileId file = 0;
    CHECK(mount.open("data.bin", fs_open_read, file) == OK);
    CHECK(mount.seek(file, 3) == OK);
    CHECK(mount.seek(file, 4) == err::out_of_bounds);
}

TEST("create exclusive and truncate flags", fs_open_flags)
{
    InMemoryMount mount;
    FileId file = 0;
    CHECK(mount.open("x", fs_open_read, file) == err::not_found);
    CHECK(mount.open("x", fs_open_read | fs_open_write | fs_open_create, file) ==
          OK);
    CHECK(mount.close(file) == OK);
    FileId other = 0;
    CHECK(mount.open("x", fs_open_read | fs_open_create | fs_open_exclusive,
                     other) == err::already_exists);
    mount.seed("y", bytes("old"));
    CHECK(mount.open("y", fs_open_write | fs_open_truncate, file) == OK);
    std::uint64_t size = 1;
    CHECK(mount.size(file, size) == OK);
    CHECK(size == 0);
}

TEST("vfs archives wrap the caller-supplied mount", fs_vfs_archives)
{
    InMemoryMount save;
    save.seed("counter.dat", bytes("0000"));
    Vfs vfs;
    vfs.register_mount(4, save); // archive id 4 = save data slot

    u64 archive = 0;
    CHECK(vfs.open_archive(99, archive) == err::not_found);
    CHECK(vfs.open_archive(4, archive) == OK);

    u64 file = 0;
    CHECK(vfs.open_file(archive, "counter.dat", fs_open_read | fs_open_write,
                        file) == OK);
    CHECK(vfs.seek(file, 2) == OK);
    u32 wrote = 0;
    CHECK(vfs.write(file, "99", 2, wrote) == OK);
    CHECK(text(save.contents("counter.dat")) == "0099");
    CHECK(vfs.close_file(file) == OK);
    CHECK(vfs.close_archive(archive) == OK);
}

TEST("archives with open files cannot be closed", fs_archive_close_guard)
{
    InMemoryMount save;
    Vfs vfs;
    vfs.register_mount(4, save);
    u64 archive = 0;
    CHECK(vfs.open_archive(4, archive) == OK);
    u64 file = 0;
    CHECK(vfs.open_file(archive, "new.dat", fs_open_write | fs_open_create,
                        file) == OK);
    CHECK(vfs.close_archive(archive) == err::access_denied);
    CHECK(vfs.close_file(file) == OK);
    CHECK(vfs.close_archive(archive) == OK);
}

TEST("operations on closed files return defined errors", fs_closed_handle)
{
    InMemoryMount save;
    Vfs vfs;
    vfs.register_mount(4, save);
    u64 archive = 0;
    CHECK(vfs.open_archive(4, archive) == OK);
    u64 file = 0;
    CHECK(vfs.open_file(archive, "f", fs_open_read | fs_open_write |
                                          fs_open_create,
                        file) == OK);
    CHECK(vfs.close_file(file) == OK);
    char buffer[4];
    u32 got = 0;
    CHECK(vfs.read(file, buffer, 4, got) == err::invalid_handle);
    CHECK(vfs.close_file(file) == err::invalid_handle);
}

TEST("remove deletes and reports misses", fs_remove)
{
    InMemoryMount save;
    save.seed("gone.dat", bytes("x"));
    Vfs vfs;
    vfs.register_mount(4, save);
    u64 archive = 0;
    CHECK(vfs.open_archive(4, archive) == OK);
    CHECK(vfs.remove(archive, "gone.dat") == OK);
    CHECK(!save.contains("gone.dat"));
    CHECK(vfs.remove(archive, "gone.dat") == err::not_found);
    CHECK(vfs.remove(archive, "../gone.dat") == err::invalid_path);
}
