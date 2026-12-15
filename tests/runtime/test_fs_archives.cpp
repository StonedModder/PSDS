/*
 * ps5-3ds - host tests: FS:USER over IPC — directory sessions, file and
 * directory mutations, and extdata archives resolved from the published
 * binary lowpath format (3dbrew "Filesystem services" 4.2.1).
 * Copyright (C) 2026 BlackBearReloaded
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <cstring>
#include <string>
#include <vector>

#include "guest_fixture.hpp"
#include "harness.hpp"

using namespace psds::runtime;
using fixture::GuestFixture;
using fixture::StaticSlot;

namespace
{

std::vector<u8> raw(const std::string &text)
{
    std::vector<u8> out(text.begin(), text.end());
    out.push_back(0);
    return out;
}

std::vector<u32> archive_words(u64 archive)
{
    return {static_cast<u32>(archive & 0xFFFFFFFFu),
            static_cast<u32>(archive >> 32)};
}

std::string utf16_name(const std::vector<u8> &blob, std::size_t entry)
{
    std::string name;
    const std::size_t base = entry * 0x228;
    for (std::size_t i = 0; i < 0x20C / 2; ++i)
    {
        const u8 lo = blob[base + i * 2];
        const u8 hi = blob[base + i * 2 + 1];
        if (lo == 0 && hi == 0)
            break;
        name.push_back(static_cast<char>(lo));
    }
    return name;
}

u32 entry_attr(const std::vector<u8> &blob, std::size_t entry)
{
    u32 attr = 0;
    std::memcpy(&attr, blob.data() + entry * 0x228 + 0x21C, 4);
    return attr;
}

u64 entry_size(const std::vector<u8> &blob, std::size_t entry)
{
    u64 size = 0;
    std::memcpy(&size, blob.data() + entry * 0x228 + 0x220, 8);
    return size;
}

} // namespace

TEST("FS:USER directory sessions read retail DirectoryEntry blobs",
     fs_service_directory)
{
    GuestFixture f;
    InMemoryMount save;
    save.seed("saves/a.dat", std::vector<u8>{'a'});
    f.os.fs().register_mount(4, save);
    auto session = f.connect("fs:USER");
    std::vector<StaticSlot> none;

    const auto archive = f.dispatch(session, 0x080C, {4, 3, 5}, none);
    CHECK(archive.error == OK);
    const u64 archive_handle = archive.word64(0);

    std::vector<u32> open_words = archive_words(archive_handle);
    std::vector<StaticSlot> path{{0, 16, raw("saves"), 0}};
    const auto opened =
        f.dispatch(session, 0x080B, open_words, path); // OpenDirectory
    CHECK(opened.error == OK);
    const u32 dir_handle = opened.words[0];
    CHECK(dir_handle != 0);

    // Read 8 entries into a buffer that fits one DirectoryEntry (0x228).
    std::vector<StaticSlot> out{{0, 0x300, {}, 0}};
    const auto read = f.dispatch_handle(dir_handle, 0x0801, {8}, out);
    CHECK(read.error == OK);
    CHECK(read.words[0] == 1); // one entry
    const std::vector<u8> &blob = f.guest.mem[out[0].pointer];
    CHECK(utf16_name(blob, 0) == "a.dat");
    CHECK((entry_attr(blob, 0) & 0xFF) == 0); // not a directory
    CHECK(entry_size(blob, 0) == 1);

    // Close is defined; further reads on the released session fail.
    CHECK(f.dispatch_handle(dir_handle, 0x0802, {}, out).error == OK);
    CHECK(f.dispatch_handle(dir_handle, 0x0801, {8}, out).error ==
          err::invalid_handle);
}

TEST("FS:USER creates, renames and deletes through IPC",
     fs_service_mutations)
{
    GuestFixture f;
    InMemoryMount save;
    f.os.fs().register_mount(4, save);
    auto session = f.connect("fs:USER");
    std::vector<StaticSlot> none;

    const auto archive = f.dispatch(session, 0x080C, {4, 3, 5}, none);
    const u64 archive_handle = archive.word64(0);
    std::vector<u32> words = archive_words(archive_handle);

    // CreateDirectory + CreateFile (size rides as words 3-4).
    std::vector<StaticSlot> dir_path{{0, 16, raw("slot"), 0}};
    CHECK(f.dispatch(session, 0x0809, words, dir_path).error == OK);

    std::vector<u32> create_words = words;
    create_words.push_back(6); // size low
    create_words.push_back(0); // size high
    std::vector<StaticSlot> file_path{{0, 16, raw("slot/data.sav"), 0}};
    CHECK(f.dispatch(session, 0x0808, create_words, file_path).error == OK);
    CHECK(save.contains("slot/data.sav"));
    CHECK(save.contents("slot/data.sav").size() == 6);

    // RenameFile: static 0 = old, static 1 = new.
    std::vector<StaticSlot> rename{{0, 16, raw("slot/data.sav"), 0},
                                   {1, 16, raw("slot/keep.sav"), 0}};
    CHECK(f.dispatch(session, 0x0805, words, rename).error == OK);
    CHECK(save.contains("slot/keep.sav"));
    CHECK(!save.contains("slot/data.sav"));

    // DeleteFile.
    std::vector<StaticSlot> victim{{0, 16, raw("slot/keep.sav"), 0}};
    CHECK(f.dispatch(session, 0x0804, words, victim).error == OK);
    CHECK(!save.contains("slot/keep.sav"));

    // DeleteDirectory (empty now) and DeleteDirectoryRecursively.
    CHECK(f.dispatch(session, 0x0806, words, dir_path).error == OK);
    CHECK(f.dispatch(session, 0x0809, words, dir_path).error == OK);
    std::vector<StaticSlot> inner{{0, 16, raw("slot/inner.dat"), 0}};
    CHECK(f.dispatch(session, 0x0808, create_words, inner).error == OK);
    CHECK(f.dispatch(session, 0x0806, words, dir_path).error ==
          err::directory_not_empty);
    CHECK(f.dispatch(session, 0x0807, words, dir_path).error == OK);
    CHECK(!save.contains("slot/inner.dat"));

    // Bad paths still die before the mount sees them.
    std::vector<StaticSlot> bad{{0, 16, raw("../etc"), 0}};
    CHECK(f.dispatch(session, 0x0809, words, bad).error == err::invalid_path);
}

TEST("FS OpenArchive resolves extdata by the binary lowpath",
     fs_service_extdata)
{
    GuestFixture f;
    InMemoryMount extdata;
    extdata.seed("icon.png", {'p', 'n', 'g'});
    f.os.fs().register_mount(0x00000006, 0x0000000123456789ull, extdata);
    auto session = f.connect("fs:USER");

    // Binary lowpath words: DataAccessPath, ext save id lo, ext save id hi.
    std::vector<u8> lowpath_bytes(12, 0);
    const u32 words[3] = {0, 0x23456789, 0x00000001};
    std::memcpy(lowpath_bytes.data(), words, 12);
    std::vector<StaticSlot> binary{{0, 12, lowpath_bytes, 0}};
    const auto archive = f.dispatch(session, 0x080C, {6, 2, 12}, binary);
    CHECK(archive.error == OK);
    const u64 archive_handle = archive.word64(0);

    std::vector<u32> open_words = archive_words(archive_handle);
    std::vector<StaticSlot> path{{0, 16, raw("icon.png"), 0}};
    const auto opened =
        f.dispatch(session, 0x0802,
                   {open_words[0], open_words[1], 3, 16, fs_open_read, 0},
                   path);
    CHECK(opened.error == OK);
    std::vector<StaticSlot> out{{0, 4, {}, 0}};
    const auto read = f.dispatch_handle(opened.words[0], 0x0802, {0, 0, 4}, out);
    CHECK(read.words[0] == 3);

    // Wrong ext save id: the archive does not resolve.
    std::vector<u8> wrong_bytes(12, 0);
    const u32 wrong[3] = {0, 0x55, 0};
    std::memcpy(wrong_bytes.data(), wrong, 12);
    std::vector<StaticSlot> wrong_slot{{0, 12, wrong_bytes, 0}};
    CHECK(f.dispatch(session, 0x080C, {6, 2, 12}, wrong_slot).error ==
          err::not_found);

    // A binary-lowpath archive opened without one is malformed.
    std::vector<StaticSlot> empty;
    CHECK(f.dispatch(session, 0x080C, {6, 2, 0}, empty).error ==
          err::invalid_descriptor);
}
