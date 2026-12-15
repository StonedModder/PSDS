/*
 * ps5-3ds - host tests: IPC marshalling and bad-pointer rejection.
 * Copyright (C) 2026 BlackBearReloaded
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <algorithm>
#include <map>
#include <string>
#include <vector>

#include "harness.hpp"
#include "ipc.hpp"

using namespace psds::runtime;

namespace
{

// Flat guest memory for buffer translation in tests.
class FakeGuest final : public IpcBufferSource
{
  public:
    void put(u32 pointer, const std::vector<u8> &bytes) { mem[pointer] = bytes; }

    bool read_guest(u32 pointer, u32 size, std::vector<u8> &out) const override
    {
        const auto at = mem.find(pointer);
        if (at == mem.end() || at->second.size() < size)
            return false;
        out.assign(at->second.begin(), at->second.begin() + size);
        return true;
    }

    bool write_guest(u32 pointer, const u8 *data, u32 size) const override
    {
        const auto at = mem.find(pointer);
        if (at == mem.end() || at->second.size() < size)
            return false;
        std::copy(data, data + size, at->second.begin());
        return true;
    }

    mutable std::map<u32, std::vector<u8>> mem;
};

} // namespace

TEST("header packing matches the published command headers",
     ipc_header_packing)
{
    // GSPGPU:SetBufferSwap 0x00050200: 8 normal words, no translation.
    CHECK(ipc_command_id(0x00050200) == 0x0005);
    CHECK(ipc_normal_count(0x00050200) == 8);
    CHECK(ipc_xlat_count(0x00050200) == 0);
    CHECK(ipc_header(0x0005, 8, 0) == 0x00050200);

    // FS:OpenFile 0x080201C2: 7 normal words, 2 translate words.
    CHECK(ipc_header(0x0802, 7, 2) == 0x080201C2);
    CHECK(ipc_normal_count(0x080201C2) == 7);
    CHECK(ipc_xlat_count(0x080201C2) == 2);

    // APT:GetLockHandle 0x00010040: 1 normal word.
    CHECK(ipc_header(0x0001, 1, 0) == 0x00010040);
}

TEST("static buffer descriptor packing", ipc_static_desc_packing)
{
    // FS:OpenFile uses (PathSize << 14) | 2 for buffer id 0 and
    // (PathSize << 14) | 0x802 for buffer id 8.
    CHECK(ipc_static_buffer_desc(20, 0) == ((20u << 14) | 2u));
    CHECK(ipc_static_buffer_desc(20, 8) == ((20u << 14) | 0x802u));
}

TEST("decode resolves static buffers from the guest",
     ipc_decode_static_buffer)
{
    FakeGuest guest;
    guest.put(0x1000, {'s', 'a', 'v', 'e', 0, 0, 0, 0});
    std::vector<u32> message{
        ipc_header(0x0802, 7, 2),
        0xAAAAAAAA, 0xBBBBBBBB, // archive handle
        0,                      // path type
        5,                      // path size
        1,                      // open flags
        0,                      // attributes
        0,                      // (unused alignment word)
        ipc_static_buffer_desc(8, 0),
        0x1000,
    };
    const DecodedRequest decoded = decode_request(message, guest);
    CHECK(decoded.error == OK);
    CHECK(decoded.request.command_id == 0x0802);
    CHECK(decoded.request.statics.size() == 1);
    CHECK(decoded.request.static_text(0) == "save");
    CHECK(decoded.request.normal64(0) == 0xBBBBBBBBAAAAAAAAull);
}

TEST("rejects a message whose word count contradicts the header",
     ipc_decode_bad_count)
{
    FakeGuest guest;
    const DecodedRequest decoded =
        decode_request({ipc_header(0x0802, 7, 2), 1, 2}, guest);
    CHECK(decoded.error == err::invalid_header);
}

TEST("rejects a bad guest pointer before dispatch", ipc_decode_bad_pointer)
{
    FakeGuest guest;
    guest.put(0x1000, {1, 2, 3, 4}); // 4 bytes only, request wants 8
    const std::vector<u32> message{
        ipc_header(0x0802, 7, 2), 0, 0, 0, 5, 1, 0, 0,
        ipc_static_buffer_desc(8, 0), 0x1000,
    };
    const DecodedRequest decoded = decode_request(message, guest);
    CHECK(decoded.error == err::invalid_descriptor);
    CHECK(decoded.request.statics.empty());
}

TEST("rejects unknown translate descriptors", ipc_decode_unknown_desc)
{
    FakeGuest guest;
    const std::vector<u32> message{
        ipc_header(0x0002, 1, 1), 7, 0x12345678, // descriptor with low bits 8
    };
    const DecodedRequest decoded = decode_request(message, guest);
    CHECK(decoded.error == err::invalid_descriptor);
}

TEST("handle descriptors decode and responses re-encode them",
     ipc_handle_descriptor)
{
    FakeGuest guest;
    const std::vector<u32> message{
        ipc_header(0x000A, 0, 2), ipc_handle_desc(1), 0x2A,
    };
    const DecodedRequest decoded = decode_request(message, guest);
    CHECK(decoded.error == OK);
    CHECK(decoded.request.handles.size() == 1);
    CHECK(decoded.request.handles[0] == 0x2A);

    IpcResponse response;
    response.command_id = 0x000A;
    response.words = {0x00000000};
    response.handles = {0x11, 0x22};
    const std::vector<u32> encoded = encode_response(response);
    CHECK(encoded[0] == ipc_header(0x000A, 1, 3));
    CHECK(encoded[1] == 0x00000000);
    CHECK(encoded[2] == ipc_handle_desc(2));
    CHECK(encoded[3] == 0x11);
    CHECK(encoded[4] == 0x22);
}

TEST("response buffers write back through the request pointer",
     ipc_write_back)
{
    FakeGuest guest;
    guest.put(0x2000, {0, 0, 0, 0, 0, 0, 0, 0});
    const std::vector<u32> message{
        ipc_header(0x0802, 3, 2), 0, 8, 0,
        ipc_static_buffer_desc(8, 0), 0x2000,
    };
    DecodedRequest decoded = decode_request(message, guest);
    CHECK(decoded.error == OK);

    IpcResponse response;
    response.command_id = 0x0802;
    response.words = {0x00000000, 4};
    response.statics.push_back(StaticBuffer{0, 0, 0, {1, 2, 3, 4}});
    CHECK(write_response_buffers(decoded.request, response, guest) == OK);
    CHECK(guest.mem[0x2000] == std::vector<u8>({1, 2, 3, 4, 0, 0, 0, 0}));
}

TEST("write-back refuses to overflow the declared buffer", ipc_write_back_bound)
{
    FakeGuest guest;
    guest.put(0x2000, {0, 0, 0, 0});
    const std::vector<u32> message{
        ipc_header(0x0802, 3, 2), 0, 4, 0,
        ipc_static_buffer_desc(4, 0), 0x2000,
    };
    DecodedRequest decoded = decode_request(message, guest);
    IpcResponse response;
    response.command_id = 0x0802;
    response.words = {0x00000000};
    response.statics.push_back(StaticBuffer{0, 0, 0, {1, 2, 3, 4, 5}});
    CHECK(write_response_buffers(decoded.request, response, guest) ==
          err::invalid_descriptor);
}
