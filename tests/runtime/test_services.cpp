/*
 * ps5-3ds - host tests: service dispatch (APT/GSP/HID/FS/PTM/SOC) and the
 * defined-error default handler.
 * Copyright (C) 2026 BlackBearReloaded
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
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

} // namespace

TEST("unknown service names and commands return defined errors",
     svc_default_handler_defined)
{
    GuestFixture f;
    CHECK(f.connect("does:not:exist") == nullptr);

    auto session = f.connect("APT:U");
    CHECK(session != nullptr);
    std::vector<StaticSlot> none;
    const auto reply = f.dispatch(session, 0x7FFF, {0}, none);
    CHECK(reply.error == err::invalid_command);

    // Known but unavailable command: err::unimplemented, never a crash.
    auto hid = f.connect("hid:USER");
    const auto stubbed = f.dispatch(hid, 0x0001, {0}, none);
    CHECK(stubbed.error == err::unimplemented);
}

TEST("the command table records response states per command",
     svc_command_table_states)
{
    GuestFixture f;
    const auto rows = f.os.services().table();
    CHECK(rows.size() > 60);
    bool saw_implemented = false;
    bool saw_partial = false;
    bool saw_generic = false;
    bool saw_unavailable = false;
    for (const auto &row : rows)
    {
        saw_implemented |= row.status == CmdStatus::implemented;
        saw_partial |= row.status == CmdStatus::partial;
        saw_generic |= row.status == CmdStatus::generic;
        saw_unavailable |= row.status == CmdStatus::unavailable;
    }
    CHECK(saw_implemented);
    CHECK(saw_partial);
    CHECK(saw_generic);
    CHECK(saw_unavailable);

    bool saw_open_file = false;
    for (const auto &row : rows)
        if (row.service == "fs:USER" && row.command_id == 0x0802 &&
            row.command == "OpenFile" && row.status == CmdStatus::implemented)
            saw_open_file = true;
    CHECK(saw_open_file);
}

TEST("APT startup flow: lock, initialize, enable, finalize",
     apt_startup_flow)
{
    GuestFixture f;
    auto session = f.connect("APT:U");
    std::vector<StaticSlot> none;

    const auto lock = f.dispatch(session, 0x0001, {0}, none);
    CHECK(lock.error == OK);
    CHECK(lock.words.size() == 2);
    CHECK(lock.handles.size() == 1); // lock handle

    CHECK(f.dispatch(session, 0x0002, {0x300, 0}, none).error == OK);
    CHECK(f.dispatch(session, 0x0003, {0}, none).error == OK);
    const auto registered = f.dispatch(session, 0x0009, {0x105}, none);
    CHECK(registered.error == OK);
    CHECK(registered.words[0] == 1);
    const auto count = f.dispatch(session, 0x0008, {}, none);
    CHECK(count.words[0] == 1);
    CHECK(f.dispatch(session, 0x0004, {}, none).error == OK);
}

TEST("APT sleep and wake deliver parameters to the guest",
     apt_sleep_wake)
{
    GuestFixture f;
    auto session = f.connect("APT:U");
    std::vector<StaticSlot> none;
    CHECK(f.dispatch(session, 0x0002, {0x300, 0}, none).error == OK);

    // Console sleeps: a DSP_SLEEP parameter is queued for the game.
    auto apt = std::static_pointer_cast<AptService>(session->service);
    apt->sleep_console();
    CHECK(apt->sleeping());

    StaticSlot out{0, 256, {}, 0};
    std::vector<StaticSlot> out_slots{out};
    const auto received = f.dispatch(session, 0x000D, {0x300}, out_slots);
    CHECK(received.error == OK);
    CHECK(received.words.size() == 3);
    CHECK(received.words[0] == 0x105); // source: HOME menu
    CHECK(received.words[1] == 8);     // COMMAND_DSP_SLEEP

    apt->wake_console();
    const auto wake = f.dispatch(session, 0x000D, {0x300}, out_slots);
    CHECK(wake.error == OK);
    CHECK(wake.words[1] == 9); // COMMAND_DSP_WAKEUP
    CHECK(!apt->sleeping());

    // Empty inbox: defined error.
    CHECK(f.dispatch(session, 0x000D, {0x300}, out_slots).error ==
          err::not_found);
}

TEST("APT CPU time limit is validated", apt_cpu_time_limit)
{
    GuestFixture f;
    auto session = f.connect("APT:U");
    std::vector<StaticSlot> none;
    CHECK(f.dispatch(session, 0x004F, {1, 80}, none).error == OK);
    const auto read = f.dispatch(session, 0x0050, {}, none);
    CHECK(read.words[0] == 1);
    CHECK(read.words[1] == 80);
    CHECK(f.dispatch(session, 0x004F, {2, 80}, none).error ==
          err::invalid_command);
    CHECK(f.dispatch(session, 0x004F, {1, 95}, none).error ==
          err::invalid_command);
}

TEST("GSP SetBufferSwap flips through the MMIO map", gsp_set_buffer_swap)
{
    GuestFixture f;
    auto session = f.connect("gsp::Gpu");
    std::vector<StaticSlot> none;
    const auto reply = f.dispatch(
        session, 0x0005,
        {0, 1, 0x18000000, 0x18046500, 960, 8, 1, 0}, none);
    CHECK(reply.error == OK);
    CHECK(f.os.fb().reg(0, 0x70) == 8);
    CHECK(f.os.fb().reg(0, 0x78) == 1);
    CHECK(f.os.fb().reg(0, 0x80) == 0x18000000);

    // The same registers are visible through the MMIO window.
    u32 value = 0;
    CHECK(f.os.io().read32(0x1EF00070, value));
    CHECK(value == 8);

    auto gsp = std::static_pointer_cast<GspService>(session->service);
    CHECK(gsp->flips(0) == 1);
    CHECK(f.dispatch(session, 0x0005, {2}, none).error ==
          err::invalid_command); // only two screens
}

TEST("GSP hardware register writes reach devices", gsp_hw_regs)
{
    GuestFixture f;
    auto session = f.connect("gsp::Gpu");

    // LCD fill color register via WriteHWRegs.
    std::vector<StaticSlot> data{{0, 4, {0x00, 0x88, 0xFF, 0x01}, 0}};
    const auto write = f.dispatch(session, 0x0001,
                                  {0x1ED02204, 4}, data);
    CHECK(write.error == OK);
    CHECK(f.os.lcd().fill_active(0));
    CHECK(f.os.lcd().fill_color(0) == 0x00FF8800);

    std::vector<StaticSlot> out{{0, 4, {}, 0}};
    const auto read = f.dispatch(session, 0x0004, {0x1ED02204, 4}, out);
    CHECK(read.error == OK);
    CHECK(f.guest.mem[out[0].pointer] ==
          std::vector<u8>({0x00, 0x88, 0xFF, 0x01}));

    // Off-device addresses are refused before anything is written.
    const auto bad = f.dispatch(session, 0x0001, {0x90000000, 4}, data);
    CHECK(bad.error == err::invalid_address);
}

TEST("retail-stubbed GSP commands return success without effect",
     gsp_retail_stubs)
{
    GuestFixture f;
    auto session = f.connect("gsp::Gpu");
    std::vector<StaticSlot> none;
    CHECK(f.dispatch(session, 0x0006, {0}, none).error == OK); // SetCommandList
    CHECK(f.dispatch(session, 0x0007, {0}, none).error == OK); // RequestDma
    CHECK(f.dispatch(session, 0x000B, {1}, none).error == OK); // SetLcdForceBlack
    auto gsp = std::static_pointer_cast<GspService>(session->service);
    CHECK(gsp->lcd_force_black());
}

TEST("HID GetIPCHandles hands out the shared page and events",
     hid_ipc_handles)
{
    GuestFixture f;
    auto session = f.connect("hid:USER");
    std::vector<StaticSlot> none;
    const auto reply = f.dispatch(session, 0x000A, {}, none);
    CHECK(reply.error == OK);
    CHECK(reply.handles.size() == 5); // shared mem + 4 events

    CHECK(f.dispatch(session, 0x0011, {}, none).error == OK);
    auto hid = std::static_pointer_cast<HidService>(session->service);
    CHECK(hid->accelerometer_enabled());
    CHECK(f.dispatch(session, 0x0017, {}, none).words[0] == 0x3F);
    hid->set_sound_volume(0x12);
    CHECK(f.dispatch(session, 0x000A, {}, none).handles.size() == 5);
    CHECK(f.dispatch(session, 0x0017, {}, none).words[0] == 0x12);
}

TEST("FS open/read/write/seek/close through IPC on an in-memory mount",
     fs_service_round_trip)
{
    GuestFixture f;
    InMemoryMount save;
    save.seed("counter.dat", {'0', '0', '0', '0'});
    f.os.fs().register_mount(4, save);
    auto session = f.connect("fs:USER");
    std::vector<StaticSlot> none;

    const auto archive =
        f.dispatch(session, 0x080C, {4, 3, 5}, none); // id, type, size
    CHECK(archive.error == OK);
    const u64 archive_handle = archive.word64(0);

    std::vector<StaticSlot> path{{0, 16, raw("counter.dat"), 0}};
    const auto opened = f.dispatch(session, 0x0802,
                                   {static_cast<u32>(archive_handle & 0xFFFFFFFFu),
                                    static_cast<u32>(archive_handle >> 32),
                                    3, 12, fs_open_read | fs_open_write, 0},
                                   path);
    CHECK(opened.error == OK);
    const u32 file_handle = opened.words[0];

    // Read 4 bytes at offset 0 through the file session handle.
    std::vector<StaticSlot> out{{0, 4, {}, 0}};
    const auto read = f.dispatch_handle(file_handle, 0x0802, {0, 0, 4}, out);
    CHECK(read.error == OK);
    CHECK(read.words[0] == 4);
    CHECK(f.guest.mem[out[0].pointer] ==
          std::vector<u8>({'0', '0', '0', '0'}));

    // Write "99" at offset 2 with flush.
    std::vector<StaticSlot> in{{0, 2, {'9', '9'}, 0}};
    const auto write = f.dispatch_handle(file_handle, 0x0803,
                                         {1, 2, 0, 2}, in);
    CHECK(write.error == OK);
    CHECK(write.words[0] == 2);
    {
        const std::vector<u8> stored = save.contents("counter.dat");
        CHECK(std::string(stored.begin(), stored.end()) == "0099");
    }

    const auto size = f.dispatch_handle(file_handle, 0x0804, {}, out);
    CHECK(size.word64(0) == 4);

    CHECK(f.dispatch_handle(file_handle, 0x0808, {}, out).error == OK);
    CHECK(f.dispatch_handle(file_handle, 0x0804, {}, out).error ==
          err::invalid_handle); // released session, defined error
}

TEST("FS OpenFileDirectly opens a file without an explicit archive step",
     fs_open_directly)
{
    GuestFixture f;
    InMemoryMount save;
    save.seed("slot1.dat", {'a', 'b', 'c'});
    f.os.fs().register_mount(4, save);
    auto session = f.connect("fs:USER");

    std::vector<StaticSlot> slots{{0, 16, raw("slot1.dat"), 0},
                                  {8, 4, {}, 0}};
    const auto opened = f.dispatch(
        session, 0x0803,
        {0, 4, 3, 4, 3, 10, fs_open_read, 0}, slots);
    CHECK(opened.error == OK);
    std::vector<StaticSlot> out{{0, 4, {}, 0}};
    const auto read = f.dispatch_handle(opened.words[0], 0x0802, {0, 0, 4}, out);
    CHECK(read.words[0] == 3);
}

TEST("FS bad paths are refused before the mount sees them", fs_bad_path)
{
    GuestFixture f;
    InMemoryMount save;
    f.os.fs().register_mount(4, save);
    auto session = f.connect("fs:USER");
    std::vector<StaticSlot> none;
    const auto archive = f.dispatch(session, 0x080C, {4, 3, 5}, none);
    const u64 archive_handle = archive.word64(0);
    std::vector<StaticSlot> path{{0, 16, raw("../etc/passwd"), 0}};
    const auto opened =
        f.dispatch(session, 0x0802,
                   {static_cast<u32>(archive_handle & 0xFFFFFFFFu),
                    static_cast<u32>(archive_handle >> 32), 3, 15,
                    fs_open_read, 0},
                   path);
    CHECK(opened.error == err::invalid_path);
}

TEST("GTS/PTM time, battery and shell state", ptm_time_battery)
{
    GuestFixture f;
    auto session = f.connect("ptm:u");
    std::vector<StaticSlot> none;
    auto ptm = std::static_pointer_cast<TimeBatteryService>(session->service);
    ptm->set_battery_level(5);
    ptm->set_shell_state(true);
    ptm->set_system_time(1700000000ull);

    CHECK(f.dispatch(session, 0x0007, {}, none).words[0] == 5);
    CHECK(f.dispatch(session, 0x0006, {}, none).words[0] == 1);

    // Time queries live on ptm:gets (published 0x0401 GetSystemTime) and
    // ptm:sets (0x0001 SetSystemTime). The old PROVISIONAL 0x0002/0x0003
    // slots are the ptm:u SetRtcAlarm/GetRtcAlarm commands.
    auto gets = f.connect("ptm:gets");
    const auto time = f.dispatch(gets, 0x0401, {}, none);
    CHECK(time.word64(0) == 1700000000ull);

    auto sets = f.connect("ptm:sets");
    CHECK(f.dispatch(sets, 0x0001, {2000000000u, 0}, none).error == OK);
    CHECK(f.dispatch(gets, 0x0401, {}, none).word64(0) == 2000000000ull);
    // ptm:sets carries SetSystemTime and nothing else.
    CHECK(f.dispatch(sets, 0x0007, {}, none).error == err::invalid_command);

    // The rtc alarm pair round-trips on ptm:u.
    CHECK(f.dispatch(session, 0x0002, {42, 0}, none).error == OK);
    CHECK(f.dispatch(session, 0x0003, {}, none).word64(0) == 42);

    // The "gts" alias reaches the same shared state.
    auto gts = f.connect("gts");
    CHECK(f.dispatch(gts, 0x0007, {}, none).words[0] == 5);
    CHECK(f.dispatch(gts, 0x0401, {}, none).word64(0) == 2000000000ull);
}

TEST("SOC sockets talk over the in-memory loopback", soc_loopback)
{
    GuestFixture f;
    auto session = f.connect("soc:U");
    std::vector<StaticSlot> none;
    CHECK(f.dispatch(session, 0x0001, {0x2000}, none).error == OK);

    const auto server = f.dispatch(session, 0x0002, {2, 1, 0}, none);
    CHECK(server.words[0] >= 1);
    const u32 server_fd = server.words[0];
    const auto client = f.dispatch(session, 0x0002, {2, 1, 0}, none);
    const u32 client_fd = client.words[0];
    CHECK(client_fd != server_fd);

    // sockaddr: size, family, port (big-endian) at bytes 2-3.
    std::vector<StaticSlot> addr{{0, 8, {8, 2, 0x04, 0xD2}, 0}}; // port 1234
    CHECK(f.dispatch(session, 0x0005, {server_fd, 8}, addr).words[0] == 0);
    CHECK(f.dispatch(session, 0x0003, {server_fd, 1}, none).words[0] == 0);
    CHECK(f.dispatch(session, 0x0006, {client_fd, 8}, addr).words[0] == 0);
    const auto accepted = f.dispatch(session, 0x0004, {server_fd}, none);
    CHECK(accepted.words[0] >= 1);
    const u32 accepted_fd = accepted.words[0];

    std::vector<StaticSlot> msg{{0, 4, {'p', 'i', 'n', 'g'}, 0}};
    CHECK(f.dispatch(session, 0x000A, {accepted_fd, 0, 4}, msg).words[0] == 4);
    std::vector<StaticSlot> out{{0, 16, {}, 0}};
    const auto got = f.dispatch(session, 0x0008, {client_fd, 0, 16}, out);
    CHECK(got.words[0] == 4);
    CHECK(f.guest.mem[out[0].pointer][0] == 'p');

    // Closing both ends cleans the loopback up without errors.
    CHECK(f.dispatch(session, 0x000B, {client_fd}, none).words[0] == 0);
    CHECK(f.dispatch(session, 0x000B, {accepted_fd}, none).words[0] == 0);
    CHECK(f.dispatch(session, 0x000B, {server_fd}, none).words[0] == 0);
    CHECK(f.dispatch(session, 0x000B, {server_fd}, none).words[0] ==
          static_cast<u32>(-9)); // EBADF
}

TEST("SOC unsupported commands answer with defined errors",
     soc_unsupported_defined)
{
    GuestFixture f;
    auto session = f.connect("soc:P");
    std::vector<StaticSlot> none;
    CHECK(f.dispatch(session, 0x000D, {0}, none).error == err::unimplemented);
    CHECK(f.dispatch(session, 0x0016, {}, none).words[0] == 0x7F000001);
}
