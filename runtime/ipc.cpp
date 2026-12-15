/*
 * ps5-3ds - PSDS guest OS service layer: IPC marshalling.
 * Copyright (C) 2026 BlackBearReloaded
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "ipc.hpp"

namespace psds::runtime
{

namespace
{

// Sanity ceiling for a single static buffer; anything larger is a bug or an
// attack, and is rejected before an allocation happens.
constexpr u32 max_static_buffer = 0x10000;

bool is_static_desc(u32 desc) { return (desc & 0xFu) == 0x2u; }

bool is_handle_desc(u32 desc)
{
    return (desc & 0x3Fu) == 0 && (desc >> 26) != 0;
}

} // namespace

const StaticBuffer *IpcRequest::static_buffer(u8 id) const
{
    for (const auto &buffer : statics)
        if (buffer.id == id)
            return &buffer;
    return nullptr;
}

std::string IpcRequest::static_text(u8 id) const
{
    const StaticBuffer *buffer = static_buffer(id);
    if (buffer == nullptr)
        return {};
    std::string out;
    for (u8 byte : buffer->data)
    {
        if (byte == 0)
            break;
        out.push_back(static_cast<char>(byte));
    }
    return out;
}

DecodedRequest decode_request(const std::vector<u32> &message,
                              const IpcBufferSource &source)
{
    DecodedRequest decoded;
    if (message.empty())
    {
        decoded.error = err::invalid_header;
        return decoded;
    }

    const u32 header = message[0];
    const u8 normal = ipc_normal_count(header);
    const u8 xlat = ipc_xlat_count(header);
    if (message.size() != 1u + normal + xlat)
    {
        decoded.error = err::invalid_header;
        return decoded;
    }

    IpcRequest &request = decoded.request;
    request.header = header;
    request.command_id = ipc_command_id(header);
    request.words = message;

    std::size_t at = 1u + normal; // first translate word
    const std::size_t end = message.size();
    while (at < end)
    {
        const u32 desc = message[at];
        if (is_static_desc(desc))
        {
            if (at + 2 > end)
            {
                decoded.error = err::invalid_descriptor;
                return decoded;
            }
            StaticBuffer buffer;
            buffer.size = desc >> 14;
            buffer.id = static_cast<u8>((desc >> 8) & 0xFu);
            buffer.pointer = message[at + 1];
            if (buffer.size > max_static_buffer ||
                !source.read_guest(buffer.pointer, buffer.size, buffer.data))
            {
                decoded.error = err::invalid_descriptor;
                return decoded;
            }
            request.statics.push_back(std::move(buffer));
            at += 2;
        }
        else if (is_handle_desc(desc))
        {
            const std::size_t count = desc >> 26;
            if (at + 1 + count > end)
            {
                decoded.error = err::invalid_descriptor;
                return decoded;
            }
            for (std::size_t i = 0; i < count; ++i)
                request.handles.push_back(message[at + 1 + i]);
            at += 1 + count;
        }
        else
        {
            decoded.error = err::invalid_descriptor;
            return decoded;
        }
    }
    return decoded;
}

std::vector<u32> encode_response(const IpcResponse &response)
{
    std::vector<u32> message;
    const u8 xlat =
        response.handles.empty() ? 0 : static_cast<u8>(1 + response.handles.size());
    message.push_back(ipc_header(response.command_id,
                                 static_cast<u8>(response.words.size()), xlat));
    for (u32 word : response.words)
        message.push_back(word);
    if (!response.handles.empty())
    {
        message.push_back(
            ipc_handle_desc(static_cast<u8>(response.handles.size())));
        for (u32 handle : response.handles)
            message.push_back(handle);
    }
    return message;
}

Result write_response_buffers(const IpcRequest &request, IpcResponse &response,
                              const IpcBufferSource &source)
{
    for (const auto &out : response.statics)
    {
        const StaticBuffer *target = request.static_buffer(out.id);
        if (target == nullptr || out.data.size() > target->size)
            return err::invalid_descriptor;
        if (!source.write_guest(target->pointer, out.data.data(),
                                static_cast<u32>(out.data.size())))
            return err::invalid_descriptor;
    }
    return OK;
}

} // namespace psds::runtime
