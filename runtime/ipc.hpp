/*
 * ps5-3ds - PSDS guest OS service layer: IPC marshalling.
 * Copyright (C) 2026 BlackBearReloaded
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * 3DS IPC command structure (3dbrew "IPC"): one command header word,
 * then normal words, then translate descriptors with their operand words.
 *
 *   header = (command_id << 16) | ((normal & 0x3F) << 6) | (xlat & 0x3F)
 *
 *   `normal` counts parameter words; `xlat` counts translate WORDS
 *   (each descriptor plus its operand words). Pinned by the published
 *   headers: GSPGPU:SetBufferSwap 0x00050200 = 8 normal words
 *   (screen + 7 framebuffer words, no translation), FS:OpenFile
 *   0x080201C2 = 7 normal + 2 translate words (static descriptor + pointer),
 *   APT:GetLockHandle 0x00010040 = 1 normal word.
 *
 *   Static buffer descriptor: (size << 14) | (buffer_id << 8) | 0x2,
 *   followed by one guest pointer word. The buffer id selects one of the
 *   per-thread static buffers (0-15). This packing is taken from the
 *   FS:OpenFile / FS:OpenFileDirectly request pages on 3dbrew.
 *
 *   Handle descriptor: (count << 26), followed by `count` handle words.
 *   This matches the 0x04000000 translate word observed on the IRRST:GetHandles
 *   response page; verify against retail HID GetIPCHandles before claiming
 *   bit-parity (see README "Known gaps").
 *
 * Any other descriptor, a count that runs past the message, or a static
 * buffer whose guest pointer/length does not resolve is rejected before the
 * request reaches a service (the bad-pointer rule from wiki/21 K03).
 */
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "result.hpp"

namespace psds::runtime
{

using u8 = std::uint8_t;
using u16 = std::uint16_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;
using s32 = std::int32_t;

// (command_id << 16) | (normal << 6) | xlat -- the 3DS header packing.
constexpr u32 ipc_header(u16 command_id, u8 normal, u8 xlat)
{
    return (static_cast<u32>(command_id) << 16) |
           ((static_cast<u32>(normal) & 0x3Fu) << 6) | (xlat & 0x3Fu);
}

constexpr u16 ipc_command_id(u32 header) { return static_cast<u16>(header >> 16); }
constexpr u8 ipc_normal_count(u32 header) { return static_cast<u8>((header >> 6) & 0x3Fu); }
constexpr u8 ipc_xlat_count(u32 header) { return static_cast<u8>(header & 0x3Fu); }

constexpr u32 ipc_static_buffer_desc(u32 size, u8 buffer_id)
{
    return (size << 14) | ((static_cast<u32>(buffer_id) & 0xFu) << 8) | 0x2u;
}

constexpr u32 ipc_handle_desc(u8 count)
{
    return static_cast<u32>(count) << 26;
}

// Guest memory access for buffer translation. The memory model (K01) will
// supply the real one; tests supply an in-memory guest. Resolutions must be
// all-or-nothing: a rejected pointer copies nothing.
class IpcBufferSource
{
  public:
    virtual ~IpcBufferSource() = default;
    virtual bool read_guest(u32 pointer, u32 size,
                            std::vector<u8> &out) const = 0;
    virtual bool write_guest(u32 pointer, const u8 *data, u32 size) const = 0;
};

struct StaticBuffer
{
    u8 id{0};
    u32 pointer{0}; // guest pointer the buffer travels through
    u32 size{0};    // capacity declared by the descriptor
    std::vector<u8> data;
};

// One decoded request. `words` keeps every raw word of the message so a
// service can read normal parameters by index; `statics` and `handles` hold
// the translated side of the message.
struct IpcRequest
{
    u32 header{0};
    u16 command_id{0};
    std::vector<u32> words; // raw message including the header word
    std::vector<StaticBuffer> statics;
    std::vector<u32> handles;

    u32 normal(u8 index) const
    {
        const std::size_t at = 1u + index;
        return at < words.size() ? words[at] : 0u;
    }
    u64 normal64(u8 index) const
    {
        return static_cast<u64>(normal(index)) |
               (static_cast<u64>(normal(static_cast<u8>(index + 1))) << 32);
    }
    // First static buffer with the given id, or nullptr.
    const StaticBuffer *static_buffer(u8 id) const;
    // Static buffer data as a std::string (path text), stops at a NUL.
    std::string static_text(u8 id) const;
};

// One response under construction. The dispatcher wraps `words` with a
// response header carrying the same command id; the first word after the
// header must be the result code.
struct IpcResponse
{
    u16 command_id{0};
    std::vector<u32> words; // result code first, then payload words
    std::vector<StaticBuffer> statics; // written back via the buffer source
    std::vector<u32> handles;          // wrapped in a handle descriptor

    void push(u32 value) { words.push_back(value); }
    void push64(u64 value)
    {
        words.push_back(static_cast<u32>(value));
        words.push_back(static_cast<u32>(value >> 32));
    }
    Result result() const { return words.empty() ? OK : words[0]; }
};

// Decode a raw message. Rejects malformed headers and unresolvable
// descriptors; on failure the returned request carries the error in
// `error` and must not be dispatched.
struct DecodedRequest
{
    IpcRequest request;
    Result error{OK};
};

DecodedRequest decode_request(const std::vector<u32> &message,
                              const IpcBufferSource &source);

// Encode a response back into raw words: header, then result and payload,
// then a handle descriptor if handles are present. Static buffers travel
// through the buffer source instead of the word stream.
std::vector<u32> encode_response(const IpcResponse &response);

// Write response static buffers back to the guest pointers recorded on the
// matching request static buffers. Rejects a response buffer that exceeds
// the declared capacity or has no matching request buffer.
Result write_response_buffers(const IpcRequest &request, IpcResponse &response,
                              const IpcBufferSource &source);

} // namespace psds::runtime