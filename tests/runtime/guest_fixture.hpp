/*
 * ps5-3ds - host tests: shared fixture for the guest OS service layer.
 * Copyright (C) 2026 BlackBearReloaded
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * FakeGuest is the in-memory guest address space used for IPC buffer
 * translation; GuestFixture wires a full GuestOs and speaks raw IPC
 * messages to it, exactly as a recompiled guest would.
 */
#pragma once

#include <algorithm>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "kernel.hpp"

namespace fixture
{

using namespace psds::runtime; // NOLINT: test fixture namespace

class FakeGuest final : public IpcBufferSource
{
  public:
    void put(u32 pointer, const std::vector<u8> &raw) { mem[pointer] = raw; }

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

// One static buffer slot in a request; `pointer` is assigned when built.
struct StaticSlot
{
    u8 id{0};
    u32 size{0};
    std::vector<u8> data;
    u32 pointer{0};
};

struct Reply
{
    Result error{OK};
    std::vector<u32> words; // payload after the result word
    std::vector<u32> handles;

    u64 word64(std::size_t index) const
    {
        if (index + 1 >= words.size())
            return 0;
        return static_cast<u64>(words[index]) |
               (static_cast<u64>(words[index + 1]) << 32);
    }
};

class GuestFixture
{
  public:
    GuestOs os;
    FakeGuest guest;

    // Builds a raw request message with the given normal words and static
    // buffers, translating buffers through the fake guest.
    std::vector<u32> build(u16 command, const std::vector<u32> &normal,
                           std::vector<StaticSlot> &slots,
                           const std::vector<u32> &handles = {})
    {
        std::vector<u32> message;
        u8 xlat = static_cast<u8>(2 * slots.size());
        if (!handles.empty())
            xlat = static_cast<u8>(xlat + 1 + handles.size());
        message.push_back(ipc_header(command,
                                     static_cast<u8>(normal.size()), xlat));
        for (u32 word : normal)
            message.push_back(word);
        for (auto &slot : slots)
        {
            slot.pointer = next_pointer_;
            next_pointer_ += (slot.size + 32u) & ~15u;
            guest.put(slot.pointer, pad(slot.data, slot.size));
            message.push_back(ipc_static_buffer_desc(slot.size, slot.id));
            message.push_back(slot.pointer);
        }
        if (!handles.empty())
        {
            message.push_back(
                ipc_handle_desc(static_cast<u8>(handles.size())));
            for (u32 handle : handles)
                message.push_back(handle);
        }
        return message;
    }

    Reply dispatch(const std::shared_ptr<Session> &session, u16 command,
                   const std::vector<u32> &normal,
                   std::vector<StaticSlot> &slots,
                   const std::vector<u32> &handles = {})
    {
        const std::vector<u32> message = build(command, normal, slots, handles);
        return dispatch_raw(session, message);
    }

    Reply dispatch_raw(const std::shared_ptr<Session> &session,
                       const std::vector<u32> &message)
    {
        std::vector<u32> raw;
        const Result error =
            os.services().call(session, message, guest, raw);
        return parse(raw, error);
    }

    // Sends through the kernel SVC path on an existing handle (service or
    // file session handle).
    Reply dispatch_handle(u32 handle, u16 command,
                          const std::vector<u32> &normal,
                          std::vector<StaticSlot> &slots)
    {
        IpcBuffer buffer;
        buffer.message = build(command, normal, slots);
        buffer.source = &guest;
        const Result error = os.kernel().send_sync_request(handle, buffer);
        return parse(buffer.reply, error);
    }

    Reply parse(const std::vector<u32> &raw, Result error)
    {
        Reply reply;
        reply.error = error;
        if (raw.size() >= 2)
        {
            // words: header, result, payload..., [handle desc, handles...]
            // `normal` counts the result word too.
            const std::size_t normal = ipc_normal_count(raw[0]);
            const u8 xlat = ipc_xlat_count(raw[0]);
            for (std::size_t i = 2; i <= normal && i < raw.size(); ++i)
                reply.words.push_back(raw[i]);
            if (xlat != 0)
            {
                for (std::size_t i = normal + 2; i < raw.size(); ++i)
                    reply.handles.push_back(raw[i]);
            }
        }
        return reply;
    }

    std::shared_ptr<Session> connect(const std::string &name)
    {
        return os.services().connect(name);
    }

  private:
    static std::vector<u8> pad(const std::vector<u8> &data, u32 size)
    {
        std::vector<u8> out(size, 0);
        for (std::size_t i = 0; i < data.size() && i < size; ++i)
            out[i] = data[i];
        return out;
    }

    u32 next_pointer_{0x00100000};
};

} // namespace fixture
