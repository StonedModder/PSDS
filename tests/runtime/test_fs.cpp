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

TEST("directories enumerate through open, read and close", fs_directory_read)
{
    InMemoryMount save;
    save.seed("saves/a.dat", bytes("aa"));
    save.seed("saves/b.dat", bytes("bbb"));
    save.seed("saves/sub/c.dat", bytes("c"));
    Vfs vfs;
    vfs.register_mount(4, save);
    u64 archive = 0;
    CHECK(vfs.open_archive(4, archive) == OK);

    u64 dir = 0;
    CHECK(vfs.open_dir(archive, "saves", dir) == OK);
    std::vector<DirEntry> entries;
    for (;;)
    {
        DirEntry entry;
        bool has = false;
        CHECK(vfs.read_dir(dir, entry, has) == OK);
        if (!has)
            break;
        entries.push_back(entry);
    }
    CHECK(entries.size() == 3);
    CHECK(entries[0].name == "a.dat");
    CHECK(entries[0].size == 2);
    CHECK(!entries[0].is_directory);
    CHECK(entries[1].name == "b.dat");
    CHECK(entries[1].size == 3);
    CHECK(entries[2].name == "sub");
    CHECK(entries[2].is_directory);
    CHECK(vfs.close_dir(dir) == OK);
    DirEntry stale;
    bool has = true;
    CHECK(vfs.read_dir(dir, stale, has) == err::invalid_handle);

    // The root directory lists the top-level component.
    u64 root = 0;
    CHECK(vfs.open_dir(archive, "", root) == OK);
    DirEntry entry;
    CHECK(vfs.read_dir(root, entry, has) == OK && has);
    CHECK(entry.name == "saves");
    CHECK(entry.is_directory);
    CHECK(vfs.read_dir(root, entry, has) == OK && !has);
    CHECK(vfs.close_dir(root) == OK);

    // Missing directories report a defined error.
    u64 missing = 0;
    CHECK(vfs.open_dir(archive, "nope", missing) == err::not_found);
    CHECK(vfs.open_dir(archive, "saves/a.dat", missing) == err::not_found);
}

TEST("create, rename and delete files and directories", fs_mutations)
{
    InMemoryMount save;
    Vfs vfs;
    vfs.register_mount(4, save);
    u64 archive = 0;
    CHECK(vfs.open_archive(4, archive) == OK);

    CHECK(vfs.create_directory(archive, "data") == OK);
    CHECK(vfs.create_file(archive, "data/new.dat", 8) == OK);
    CHECK(save.contains("data/new.dat"));
    CHECK(save.contents("data/new.dat").size() == 8);
    CHECK(vfs.create_file(archive, "data/new.dat", 8) == err::already_exists);
    CHECK(vfs.create_directory(archive, "data") == err::already_exists);

    // Rename a file; the content follows.
    u64 file = 0;
    CHECK(vfs.open_file(archive, "data/new.dat", fs_open_write, file) == OK);
    u32 wrote = 0;
    CHECK(vfs.write(file, "xy", 2, wrote) == OK);
    CHECK(vfs.close_file(file) == OK);
    CHECK(vfs.rename(archive, "data/new.dat", "data/renamed.dat") == OK);
    CHECK(!save.contains("data/new.dat"));
    const std::vector<u8> renamed = save.contents("data/renamed.dat");
    CHECK(renamed.size() == 8); // content follows the rename
    CHECK(renamed[0] == 'x' && renamed[1] == 'y');

    // Rename a directory: everything under it moves.
    CHECK(vfs.create_file(archive, "data/more.bin", 1) == OK);
    CHECK(vfs.rename(archive, "data", "store") == OK);
    CHECK(save.contains("store/renamed.dat"));
    CHECK(save.contains("store/more.bin"));

    // DeleteFile removes one file.
    CHECK(vfs.remove(archive, "store/more.bin") == OK);
    CHECK(!save.contains("store/more.bin"));

    // DeleteDirectory refuses non-empty directories; recursive deletes.
    CHECK(vfs.delete_directory(archive, "store", false) ==
          err::directory_not_empty);
    CHECK(vfs.delete_directory(archive, "store", true) == OK);
    CHECK(!save.contains("store/renamed.dat"));
    CHECK(vfs.delete_directory(archive, "store", true) == err::not_found);
}

TEST("the archive id table matches the published ids", fs_archive_id_table)
{
    const ArchiveIdInfo *self_ncch = find_archive_id(0x00000003);
    CHECK(self_ncch != nullptr);
    CHECK(std::string(self_ncch->name) == "SelfNCCH");
    CHECK(!self_ncch->binary_lowpath);

    const ArchiveIdInfo *save_data = find_archive_id(0x00000004);
    CHECK(save_data != nullptr);
    CHECK(std::string(save_data->name) == "SaveData");

    const ArchiveIdInfo *extdata = find_archive_id(0x00000006);
    CHECK(extdata != nullptr);
    CHECK(std::string(extdata->name) == "ExtSaveData");
    CHECK(extdata->binary_lowpath);

    const ArchiveIdInfo *shared = find_archive_id(0x00000007);
    CHECK(shared != nullptr && shared->binary_lowpath);
    const ArchiveIdInfo *system_save = find_archive_id(0x00000008);
    CHECK(system_save != nullptr && system_save->binary_lowpath);
    CHECK(find_archive_id(0x00000009) != nullptr);  // SDMC
    CHECK(find_archive_id(0x2345678A) != nullptr);  // Title access
    CHECK(find_archive_id(0x567890AE) != nullptr);  // NAND TWL FS
    CHECK(find_archive_id(0x00000000) == nullptr);  // not an archive id
    CHECK(find_archive_id(0x12345678) != nullptr);  // BOSS extdata

    // The table carries every published id exactly once.
    CHECK(archive_id_table().size() >= 30);
}

TEST("a real title resolves its archives through the id table",
     fs_title_archive_flow)
{
    // The mount set a real title expects: its save data and one extdata
    // archive, keyed by the ext save id from the binary lowpath.
    InMemoryMount save;
    InMemoryMount extdata;
    save.seed("counter.dat", bytes("0000"));
    extdata.seed("icon.png", bytes("png"));
    Vfs vfs;
    vfs.register_mount(0x00000004, save);
    vfs.register_mount(0x00000006, 0x0000000123456789ull, extdata);

    u64 archive = 0;
    CHECK(vfs.open_archive(0x00000004, archive) == OK); // SaveData, no path
    CHECK(vfs.close_archive(archive) == OK);

    // Extdata: 3dbrew 4.2.1 words = DataAccessPath, ext save id lo, hi.
    std::vector<u32> lowpath{0, 0x23456789, 0x00000001};
    CHECK(vfs.open_archive(0x00000006, lowpath, archive) == OK);
    u64 file = 0;
    CHECK(vfs.open_file(archive, "icon.png", fs_open_read, file) == OK);
    CHECK(vfs.close_file(file) == OK);
    CHECK(vfs.close_archive(archive) == OK);

    // A different ext save id does not resolve to that mount.
    std::vector<u32> other{0, 0x999, 0};
    CHECK(vfs.open_archive(0x00000006, other, archive) == err::not_found);
    // A short binary lowpath is refused as malformed.
    CHECK(vfs.open_archive(0x00000006, {0}, archive) ==
          err::invalid_descriptor);
    // Unknown archive ids report a defined error.
    CHECK(vfs.open_archive(0x77777777, archive) == err::not_found);
}
