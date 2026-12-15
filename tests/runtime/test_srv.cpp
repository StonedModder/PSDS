/*
 * ps5-3ds - host tests: the retail srv: port model (3dbrew "Services").
 * Guests resolve services by name through srv:GetServiceHandle instead of
 * connecting to service names directly.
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

TEST("srv: resolves services by name through GetServiceHandle",
     srv_get_service_handle)
{
    GuestFixture f;
    Kernel &kernel = f.os.kernel();
    u32 srv = 0;
    CHECK(kernel.connect_to_port("srv:", srv) == OK);

    std::vector<StaticSlot> none;
    // A title registers as a client first (retail requirement).
    CHECK(f.dispatch_handle(srv, 0x0001, {}, none).error == OK);

    std::vector<StaticSlot> name{{0, 8, raw("hid:USER"), 0}};
    const auto resolved = f.dispatch_handle(srv, 0x0005, {}, name);
    CHECK(resolved.error == OK);
    CHECK(resolved.handles.size() == 1);
    const u32 hid_session = resolved.handles[0];
    CHECK(hid_session != 0);

    // The resolved handle talks to hid:USER.
    const auto volume = f.dispatch_handle(hid_session, 0x0017, {}, none);
    CHECK(volume.error == OK);
    CHECK(volume.words[0] == 0x3F);

    // Unknown names report the service-not-found error.
    std::vector<StaticSlot> bad{{0, 8, raw("nope:U"), 0}};
    CHECK(f.dispatch_handle(srv, 0x0005, {}, bad).error ==
          err::service_not_found);

    // IsServiceRegistered answers without minting handles.
    std::vector<StaticSlot> fs_name{{0, 8, raw("fs:USER"), 0}};
    const auto is_fs = f.dispatch_handle(srv, 0x000E, {}, fs_name);
    CHECK(is_fs.words[0] == 1);
    std::vector<StaticSlot> missing{{0, 8, raw("nope:U"), 0}};
    CHECK(f.dispatch_handle(srv, 0x000E, {}, missing).words[0] == 0);
}

TEST("GetServiceHandle before RegisterClient is refused",
     srv_register_client_gate)
{
    GuestFixture f;
    Kernel &kernel = f.os.kernel();
    u32 srv = 0;
    CHECK(kernel.connect_to_port("srv:", srv) == OK);

    std::vector<StaticSlot> none;
    std::vector<StaticSlot> name{{0, 8, raw("ptm:u"), 0}};
    CHECK(f.dispatch_handle(srv, 0x0005, {}, name).error ==
          err::client_not_registered);
    // The registration itself is always accepted.
    CHECK(f.dispatch_handle(srv, 0x0001, {}, none).error == OK);
    CHECK(f.dispatch_handle(srv, 0x0005, {}, name).error == OK);
}

TEST("RegisterPort and GetPort move handles by name", srv_port_registry)
{
    GuestFixture f;
    Kernel &kernel = f.os.kernel();
    u32 srv = 0;
    CHECK(kernel.connect_to_port("srv:", srv) == OK);
    std::vector<StaticSlot> none;
    CHECK(f.dispatch_handle(srv, 0x0001, {}, none).error == OK);

    // Mint a handle to park under a port name: an event works fine.
    SvcCall create;
    create.in[0] = reset_sticky;
    CHECK(kernel.call_svc(0x17, create) == OK);
    const u32 event = static_cast<u32>(create.out[1]);

    std::vector<StaticSlot> name{{0, 12, raw("demo:port"), 0}};
    CHECK(f.dispatch_handle(srv, 0x0006, {event}, name).error == OK);

    const auto fetched = f.dispatch_handle(srv, 0x0008, {}, name);
    CHECK(fetched.error == OK);
    CHECK(fetched.handles.size() == 1);
    CHECK(fetched.handles[0] == event);

    // UnregisterPort removes it; a fetch then fails with a defined error.
    CHECK(f.dispatch_handle(srv, 0x0007, {}, name).error == OK);
    CHECK(f.dispatch_handle(srv, 0x0008, {}, name).error ==
          err::service_not_found);
    CHECK(f.dispatch_handle(srv, 0x0007, {}, name).error ==
          err::service_not_found);

    // Unknown ports are refused up front.
    std::vector<StaticSlot> missing{{0, 8, raw("no:port"), 0}};
    CHECK(f.dispatch_handle(srv, 0x0008, {}, missing).error ==
          err::service_not_found);
}

TEST("ConnectToPort no longer resolves service names", srv_ports_not_services)
{
    GuestFixture f;
    Kernel &kernel = f.os.kernel();
    u32 handle = 0;
    CHECK(kernel.connect_to_port("ptm:u", handle) == err::service_not_found);
    CHECK(kernel.connect_to_port("gsp::Gpu", handle) == err::service_not_found);
    CHECK(kernel.connect_to_port("srv:", handle) == OK);
}

TEST("caller-served services are defined refusals on srv:",
     srv_unavailable_commands)
{
    GuestFixture f;
    Kernel &kernel = f.os.kernel();
    u32 srv = 0;
    CHECK(kernel.connect_to_port("srv:", srv) == OK);
    std::vector<StaticSlot> none;
    // RegisterService/UnregisterService need the caller-serving model
    // (KServerPort/ReplyAndReceive), which PSDS does not model yet.
    CHECK(f.dispatch_handle(srv, 0x0003, {}, none).error == err::unimplemented);
    CHECK(f.dispatch_handle(srv, 0x0004, {}, none).error == err::unimplemented);
    // Generic commands accept with zero effect.
    CHECK(f.dispatch_handle(srv, 0x0002, {}, none).error == OK);
    CHECK(f.dispatch_handle(srv, 0x000B, {}, none).error == OK);
}
