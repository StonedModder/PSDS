/*
 * PSDS graphics - the GSP frame path: GX command queue, interrupt relay,
 * framebuffer swap and the first guest frame.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Implementation notes on the open interpretation points:
 *
 *   - Interrupt list read cursor: 3dbrew describes byte 0 as the "offset from
 *     the count where to save incoming interrupts". PSDS treats it as the ring's
 *     oldest-unread slot, so incoming events land at (index + count) % 52 and
 *     a guest drain advances it. The field description matches that save
 *     position; the drain cursor is the PSDS reading of it.
 *   - Wakeups are set when an event is queued for a client, a missed-PDC
 *     counter is bumped, or the missed-other flag flips to 1. Events filtered
 *     out by the client mask or skipped by the skip-PDC flag wake nobody.
 *   - The GX "exclusive" header bit is parsed but has no effect (see the
 *     header comment). Unknown command IDs return kGspInvalidAddress as a
 *     stand-in: 3dbrew documents no result code for them.
 *   - MemoryFill event dispatch follows the documented quirk: with both
 *     buffers set only PSC0 is dispatched; one buffer dispatches its own PSC.
 */
#include "frame.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace psds::gsp
{

// -------------------------------------------------- colour / LCD formats

std::size_t PixelSize(ColorFormat format)
{
    switch (format)
    {
    case ColorFormat::RGBA8:
        return 4;
    case ColorFormat::BGR8:
        return 3;
    case ColorFormat::RGB565:
    case ColorFormat::RGBA5551:
    case ColorFormat::RGBA4:
        return 2;
    }
    return 0;
}

namespace
{

std::uint16_t LoadU16(const std::uint8_t *src)
{
    return static_cast<std::uint16_t>(src[0] | (src[1] << 8));
}

void StoreU16(std::uint8_t *dst, std::uint16_t value)
{
    dst[0] = static_cast<std::uint8_t>(value & 0xFF);
    dst[1] = static_cast<std::uint8_t>(value >> 8);
}

std::uint8_t Expand5(std::uint32_t v)
{
    return static_cast<std::uint8_t>((v << 3) | (v >> 2));
}

std::uint8_t Expand6(std::uint32_t v)
{
    return static_cast<std::uint8_t>((v << 2) | (v >> 4));
}

std::uint8_t Expand4(std::uint32_t v)
{
    return static_cast<std::uint8_t>((v << 4) | v);
}

// Rounding shrink to `bits` significant bits, clamped at 255.
std::uint32_t Shrink(float value, std::uint32_t bits)
{
    const float clamped = value < 0.0f ? 0.0f : (value > 255.0f ? 255.0f : value);
    const std::uint32_t scaled = static_cast<std::uint32_t>(clamped + 0.5f);
    return scaled >> (8 - bits);
}

} // namespace

bool DecodeColorPixel(ColorFormat format, const std::uint8_t *src, texture::Texel &out)
{
    if (src == nullptr)
        return false;
    switch (format)
    {
    case ColorFormat::RGBA8:
        out.r = src[0];
        out.g = src[1];
        out.b = src[2];
        out.a = src[3];
        return true;
    case ColorFormat::BGR8:
        out.b = src[0];
        out.g = src[1];
        out.r = src[2];
        out.a = 255;
        return true;
    case ColorFormat::RGB565: {
        const std::uint16_t v = LoadU16(src);
        out.r = Expand5((v >> 11) & 0x1F);
        out.g = Expand6((v >> 5) & 0x3F);
        out.b = Expand5(v & 0x1F);
        out.a = 255;
        return true;
    }
    case ColorFormat::RGBA5551: {
        const std::uint16_t v = LoadU16(src);
        out.r = Expand5((v >> 11) & 0x1F);
        out.g = Expand5((v >> 6) & 0x1F);
        out.b = Expand5((v >> 1) & 0x1F);
        out.a = (v & 1) ? 255 : 0;
        return true;
    }
    case ColorFormat::RGBA4: {
        const std::uint16_t v = LoadU16(src);
        out.r = Expand4((v >> 12) & 0xF);
        out.g = Expand4((v >> 8) & 0xF);
        out.b = Expand4((v >> 4) & 0xF);
        out.a = Expand4(v & 0xF);
        return true;
    }
    }
    return false;
}

bool EncodeColorPixel(ColorFormat format, const texture::Texel &in, std::uint8_t *dst)
{
    if (dst == nullptr)
        return false;
    switch (format)
    {
    case ColorFormat::RGBA8:
        dst[0] = in.r;
        dst[1] = in.g;
        dst[2] = in.b;
        dst[3] = in.a;
        return true;
    case ColorFormat::BGR8:
        dst[0] = in.b;
        dst[1] = in.g;
        dst[2] = in.r;
        return true;
    case ColorFormat::RGB565: {
        const std::uint16_t v = static_cast<std::uint16_t>((Shrink(in.r, 5) << 11) |
                                                           (Shrink(in.g, 6) << 5) | Shrink(in.b, 5));
        StoreU16(dst, v);
        return true;
    }
    case ColorFormat::RGBA5551: {
        const std::uint16_t v = static_cast<std::uint16_t>(
            (Shrink(in.r, 5) << 11) | (Shrink(in.g, 5) << 6) | (Shrink(in.b, 5) << 1) |
            (in.a >= 128 ? 1 : 0));
        StoreU16(dst, v);
        return true;
    }
    case ColorFormat::RGBA4: {
        const std::uint16_t v = static_cast<std::uint16_t>(
            (Shrink(in.r, 4) << 12) | (Shrink(in.g, 4) << 8) | (Shrink(in.b, 4) << 4) |
            Shrink(in.a, 4));
        StoreU16(dst, v);
        return true;
    }
    }
    return false;
}

// ---------------------------------------------------------- guest memory

Memory::Memory(std::uint64_t base, std::size_t size) : base_(base), data_(size, 0) {}

bool Memory::Contains(std::uint64_t address, std::size_t length) const
{
    if (address < base_)
        return false;
    const std::uint64_t offset = address - base_;
    return offset + length >= offset && offset + length <= data_.size();
}

bool Memory::Read(std::uint64_t address, void *dst, std::size_t length) const
{
    if (dst == nullptr || !Contains(address, length))
        return false;
    std::memcpy(dst, data_.data() + (address - base_), length);
    return true;
}

bool Memory::Write(std::uint64_t address, const void *src, std::size_t length)
{
    if (src == nullptr || !Contains(address, length))
        return false;
    std::memcpy(data_.data() + (address - base_), src, length);
    return true;
}

bool Memory::Read32(std::uint64_t address, std::uint32_t &out) const
{
    return Read(address, &out, sizeof out);
}

bool Memory::Write32(std::uint64_t address, std::uint32_t value)
{
    return Write(address, &value, sizeof value);
}

// ------------------------------------------------------ GX command queue

std::uint32_t EncodeGxHeader(const GxCommand &command)
{
    // Byte 0 command ID, byte 1 unused, byte 2 bit0 stop-after, byte 3
    // bit0 exclusive.
    return static_cast<std::uint32_t>(command.id) | (command.stop_after ? 1u << 16 : 0u) |
           (command.exclusive ? 1u << 24 : 0u);
}

GxCommand DecodeGxCommand(const std::uint32_t words[8])
{
    GxCommand command;
    command.id = static_cast<std::uint8_t>(words[0] & 0xFFu);
    command.stop_after = ((words[0] >> 16) & 1u) != 0;
    command.exclusive = ((words[0] >> 24) & 1u) != 0;
    for (unsigned i = 0; i < 7; ++i)
        command.words[i] = words[i + 1];
    return command;
}

namespace
{
constexpr unsigned kQueueHeaderSize = 8;
constexpr unsigned kEntryWords = 8;
constexpr std::uint8_t kStatusHalted = 0x1;
constexpr std::uint8_t kStatusError = 0x80;
} // namespace

GxQueue::GxQueue(std::uint8_t *region, std::size_t size) : region_(region), size_(size) {}

std::uint32_t *GxQueue::Entry(unsigned slot)
{
    const std::size_t offset = kQueueHeaderSize + slot * kEntryWords * 4;
    if (slot >= kCapacity || offset + kEntryWords * 4 > size_)
        return nullptr;
    return reinterpret_cast<std::uint32_t *>(region_ + offset);
}

const std::uint32_t *GxQueue::Entry(unsigned slot) const
{
    const std::size_t offset = kQueueHeaderSize + slot * kEntryWords * 4;
    if (slot >= kCapacity || offset + kEntryWords * 4 > size_)
        return nullptr;
    return reinterpret_cast<const std::uint32_t *>(region_ + offset);
}

std::uint8_t GxQueue::Header(unsigned offset) const
{
    return region_[offset];
}

void GxQueue::SetHeader(unsigned offset, std::uint8_t value)
{
    region_[offset] = value;
}

std::uint8_t GxQueue::index() const
{
    return Header(0);
}

std::uint8_t GxQueue::total() const
{
    return Header(1);
}

std::uint8_t GxQueue::status() const
{
    return Header(2);
}

bool GxQueue::halt_requested() const
{
    return (Header(3) & 1u) != 0;
}

bool GxQueue::halted() const
{
    return (status() & kStatusHalted) != 0 || halt_requested();
}

std::uint32_t GxQueue::last_result() const
{
    std::uint32_t result = 0;
    std::memcpy(&result, region_ + 4, sizeof result);
    return result;
}

bool GxQueue::Enqueue(const GxCommand &command)
{
    if (halted() || total() >= kCapacity)
        return false; // full: unprocessed commands are never overwritten
    const unsigned slot = (static_cast<unsigned>(index()) + total()) % kCapacity;
    std::uint32_t *entry = Entry(slot);
    if (entry == nullptr)
        return false;
    std::uint32_t words[kEntryWords];
    words[0] = EncodeGxHeader(command);
    for (unsigned i = 0; i < 7; ++i)
        words[i + 1] = command.words[i];
    std::memcpy(entry, words, sizeof words);
    SetHeader(1, static_cast<std::uint8_t>(total() + 1));
    return true;
}

bool GxQueue::Pop(GxCommand &out)
{
    if (halted() || total() == 0)
        return false;
    // Retail order: index increments and total decrements before handling.
    const std::uint32_t *entry = Entry(index() % kCapacity);
    if (entry == nullptr)
        return false;
    std::uint32_t words[kEntryWords];
    std::memcpy(words, entry, sizeof words);
    out = DecodeGxCommand(words);
    SetHeader(0, static_cast<std::uint8_t>((index() + 1) % kCapacity));
    SetHeader(1, static_cast<std::uint8_t>(total() - 1));
    return true;
}

void GxQueue::Trigger()
{
    // TriggerCmdReqQueue resumes processing, but only once the guest has
    // reset the halt flag (byte 3 bit0).
    if (!halt_requested())
        SetHeader(2, static_cast<std::uint8_t>(status() & ~kStatusHalted));
}

void GxQueue::SetHaltRequested(bool requested)
{
    SetHeader(3, static_cast<std::uint8_t>(requested ? 1 : 0));
}

void GxQueue::Fail(std::uint32_t result)
{
    SetHeader(2, static_cast<std::uint8_t>(status() | kStatusError | kStatusHalted));
    std::memcpy(region_ + 4, &result, sizeof result);
}

void GxQueue::Halt()
{
    SetHeader(2, static_cast<std::uint8_t>(status() | kStatusHalted));
}

// ------------------------------------------------------- interrupt relay

namespace
{
constexpr unsigned kIrqIndexOffset = 0x0;
constexpr unsigned kIrqCountOffset = 0x1;
constexpr unsigned kIrqMissedOtherOffset = 0x2;
constexpr unsigned kIrqFlagsOffset = 0x3;
constexpr unsigned kIrqMissedPdc0Offset = 0x4;
constexpr unsigned kIrqMissedPdc1Offset = 0x8;
constexpr unsigned kIrqListOffset = 0xC;
} // namespace

InterruptRelay::InterruptRelay(std::uint8_t *region, std::size_t size)
    : region_(region), size_(size)
{
}

unsigned InterruptRelay::Capacity() const
{
    const unsigned by_region = static_cast<unsigned>(size_ / kClientRegionSize);
    return by_region < kMaxClients ? by_region : kMaxClients;
}

std::uint8_t *InterruptRelay::Client(int id) const
{
    return region_ + static_cast<std::size_t>(id) * kClientRegionSize;
}

int InterruptRelay::RegisterClient(std::uint32_t event_mask, bool rendering_rights)
{
    for (int id = 0; id < static_cast<int>(Capacity()); ++id)
    {
        if (clients_[id].registered)
            continue;
        clients_[id].registered = true;
        clients_[id].event_mask = event_mask;
        clients_[id].wakeup = false;
        std::memset(Client(id), 0, kClientRegionSize);
        if (rendering_rights)
            SetRenderingRights(id);
        return id;
    }
    return -1;
}

void InterruptRelay::SetEventMask(int client, std::uint32_t event_mask)
{
    if (registered(client))
        clients_[client].event_mask = event_mask;
}

void InterruptRelay::SetRenderingRights(int client)
{
    rights_ = registered(client) ? client : -1;
}

void InterruptRelay::SetSkipPdc(int client, bool skip)
{
    if (!registered(client))
        return;
    Client(client)[kIrqFlagsOffset] = static_cast<std::uint8_t>(skip ? 1 : 0);
}

void InterruptRelay::DeliverTo(int client, Event event)
{
    std::uint8_t *region = Client(client);
    std::uint8_t &count = region[kIrqCountOffset];
    const unsigned id = static_cast<unsigned>(event);
    const unsigned write_slot =
        kIrqListOffset + (region[kIrqIndexOffset] + count) % kListSize;
    if (IsPdcEvent(event))
    {
        // PDC events share the 0x20 headroom; overflow is counted per screen
        // and only accounted while PDC skipping is off.
        if (count < kPdcLimit)
        {
            region[write_slot] = static_cast<std::uint8_t>(id);
            ++count;
            clients_[client].wakeup = true;
        }
        else if ((region[kIrqFlagsOffset] & 1u) == 0)
        {
            const unsigned which =
                (event == Event::Vblank0) ? kIrqMissedPdc0Offset : kIrqMissedPdc1Offset;
            std::uint32_t missed = 0;
            std::memcpy(&missed, region + which, sizeof missed);
            ++missed;
            std::memcpy(region + which, &missed, sizeof missed);
            clients_[client].wakeup = true;
        }
        return;
    }
    if (count < kListSize)
    {
        region[write_slot] = static_cast<std::uint8_t>(id);
        ++count;
        clients_[client].wakeup = true;
    }
    else if (region[kIrqMissedOtherOffset] == 0)
    {
        region[kIrqMissedOtherOffset] = 1;
        clients_[client].wakeup = true;
    }
}

unsigned InterruptRelay::Deliver(Event event)
{
    unsigned delivered = 0;
    for (int id = 0; id < static_cast<int>(kMaxClients); ++id)
    {
        if (!clients_[id].registered)
            continue;
        if ((clients_[id].event_mask & EventBit(event)) == 0)
            continue;
        // Retail routing: PDC events reach every process, everything else
        // only the process with rendering rights.
        if (!IsPdcEvent(event) && id != rights_)
            continue;
        DeliverTo(id, event);
        ++delivered;
    }
    return delivered;
}

std::vector<Event> InterruptRelay::Drain(int client)
{
    std::vector<Event> out;
    if (!registered(client))
        return out;
    std::uint8_t *region = Client(client);
    std::uint8_t &count = region[kIrqCountOffset];
    std::uint8_t &index = region[kIrqIndexOffset];
    for (unsigned i = 0; i < count; ++i)
        out.push_back(static_cast<Event>(region[kIrqListOffset + (index + i) % kListSize]));
    index = static_cast<std::uint8_t>((index + count) % kListSize);
    count = 0;
    return out;
}

bool InterruptRelay::Peek(int client, Event &out) const
{
    if (!registered(client))
        return false;
    const std::uint8_t *region = Client(client);
    if (region[kIrqCountOffset] == 0)
        return false;
    out = static_cast<Event>(region[kIrqListOffset + region[kIrqIndexOffset]]);
    return true;
}

unsigned InterruptRelay::count(int client) const
{
    return registered(client) ? Client(client)[kIrqCountOffset] : 0;
}

std::uint32_t InterruptRelay::event_mask(int client) const
{
    return registered(client) ? clients_[client].event_mask : 0;
}

bool InterruptRelay::registered(int client) const
{
    return client >= 0 && client < static_cast<int>(kMaxClients) && clients_[client].registered;
}

bool InterruptRelay::missed_other(int client) const
{
    return registered(client) && Client(client)[kIrqMissedOtherOffset] != 0;
}

std::uint32_t InterruptRelay::missed_pdc(int client, Event which) const
{
    if (!registered(client) || !IsPdcEvent(which))
        return 0;
    const unsigned offset =
        (which == Event::Vblank0) ? kIrqMissedPdc0Offset : kIrqMissedPdc1Offset;
    std::uint32_t missed = 0;
    std::memcpy(&missed, Client(client) + offset, sizeof missed);
    return missed;
}

bool InterruptRelay::wakeup_pending(int client) const
{
    return registered(client) && clients_[client].wakeup;
}

void InterruptRelay::ClearWakeup(int client)
{
    if (registered(client))
        clients_[client].wakeup = false;
}

const std::uint8_t *InterruptRelay::region(int client) const
{
    return registered(client) ? Client(client) : nullptr;
}

// ---------------------------------------------------- framebuffer state

bool ReadSurfaceRgba(const Memory &memory, const Surface &surface, std::vector<texture::Texel> &out)
{
    out.clear();
    const std::size_t pixel = PixelSize(surface.format);
    if (pixel == 0 || surface.width == 0 || surface.height == 0 ||
        surface.stride < surface.width * pixel)
        return false;
    if (!memory.Contains(surface.base, static_cast<std::size_t>(surface.stride) * surface.height))
        return false;
    out.resize(static_cast<std::size_t>(surface.width) * surface.height);
    std::uint8_t buf[4];
    for (std::uint32_t y = 0; y < surface.height; ++y)
    {
        for (std::uint32_t x = 0; x < surface.width; ++x)
        {
            if (!memory.Read(surface.PixelAddress(x, y), buf, pixel))
                return false;
            DecodeColorPixel(surface.format, buf,
                             out[static_cast<std::size_t>(y) * surface.width + x]);
        }
    }
    return true;
}

void Framebuffers::ConfigureScreen(unsigned screen, std::uint32_t width, std::uint32_t height)
{
    if (screen >= kScreens)
        return;
    screens_[screen].width = width;
    screens_[screen].height = height;
}

std::uint32_t Framebuffers::width(unsigned screen) const
{
    return screen < kScreens ? screens_[screen].width : 0;
}

std::uint32_t Framebuffers::height(unsigned screen) const
{
    return screen < kScreens ? screens_[screen].height : 0;
}

bool Framebuffers::SetBufferSwap(unsigned screen, const FramebufferInfo &info)
{
    if (screen >= kScreens)
        return false;
    const Screen &s = screens_[screen];
    if (s.width == 0 || s.height == 0)
        return false;
    if (info.active_framebuf > 1 || info.format > static_cast<std::uint32_t>(ColorFormat::RGBA4))
        return false;
    const std::size_t pixel = PixelSize(static_cast<ColorFormat>(info.format));
    if (info.framebuf_widthbytes < s.width * pixel)
        return false;
    const std::uint64_t row_bytes = static_cast<std::uint64_t>(info.framebuf_widthbytes) * s.height;
    for (std::uint32_t addr : {info.framebuf0_addr, info.framebuf1_addr})
    {
        if (addr == 0 || (addr & 7u) != 0)
            return false;
        if (!memory_.Contains(addr, row_bytes))
            return false;
    }
    screens_[screen].pending = info;
    screens_[screen].pending_set = true;
    return true;
}

bool Framebuffers::swap_pending(unsigned screen) const
{
    return screen < kScreens && screens_[screen].pending_set;
}

const FramebufferInfo &Framebuffers::pending(unsigned screen) const
{
    return screens_[screen % kScreens].pending;
}

bool Framebuffers::SignalVblank(unsigned screen)
{
    if (screen >= kScreens)
        return false;
    Screen &s = screens_[screen];
    if (!s.pending_set)
        return false;
    s.current = s.pending;
    s.presented_set = true;
    s.pending_set = false;
    ++swaps_[screen];
    return true;
}

const FramebufferInfo &Framebuffers::presented(unsigned screen) const
{
    return screens_[screen % kScreens].current;
}

Surface Framebuffers::SurfaceFor(unsigned screen, const FramebufferInfo &info,
                                 std::uint32_t addr) const
{
    Surface surface;
    surface.base = addr;
    surface.width = screens_[screen % kScreens].width;
    surface.height = screens_[screen % kScreens].height;
    surface.stride = info.framebuf_widthbytes;
    surface.format = static_cast<ColorFormat>(info.format);
    return surface;
}

Surface Framebuffers::presented_surface(unsigned screen) const
{
    const Screen &s = screens_[screen % kScreens];
    const std::uint32_t addr =
        s.current.active_framebuf == 0 ? s.current.framebuf0_addr : s.current.framebuf1_addr;
    return SurfaceFor(screen, s.current, addr);
}

Surface Framebuffers::back_surface(unsigned screen) const
{
    const Screen &s = screens_[screen % kScreens];
    const std::uint32_t addr =
        s.current.active_framebuf == 0 ? s.current.framebuf1_addr : s.current.framebuf0_addr;
    return SurfaceFor(screen, s.current, addr);
}

bool Framebuffers::ReadPresentedRgba(unsigned screen, std::vector<texture::Texel> &out) const
{
    if (screen >= kScreens || !screens_[screen].presented_set)
        return false;
    return ReadSurfaceRgba(memory_, presented_surface(screen), out);
}

// ------------------------------------------------- frame pipeline pieces

namespace
{

float DecodeScalar(std::uint8_t type, std::uint8_t size_field, const std::uint8_t *src)
{
    const unsigned width = static_cast<unsigned>(size_field) + 1;
    if (type == pica::ATTR_FLOAT && width == 4)
    {
        float value = 0.0f;
        std::memcpy(&value, src, sizeof value);
        return value;
    }
    std::uint32_t raw = 0;
    for (unsigned i = 0; i < width; ++i)
        raw |= static_cast<std::uint32_t>(src[i]) << (8 * i);
    if ((type == pica::ATTR_BYTE || type == pica::ATTR_SHORT) && width < 4)
    {
        const std::uint32_t sign = 1u << (8 * width - 1);
        if ((raw & sign) != 0)
            raw |= ~((1u << (8 * width)) - 1u);
    }
    return static_cast<float>(static_cast<std::int32_t>(raw));
}

pica::Vec4 ToVec4(const Vec4f &v)
{
    return pica::Vec4{v.x, v.y, v.z, v.w};
}

// Morton 8x8 tile index for (x, y); matches texture::TexelOffset's
// Morton8x8 layout (tiles row-major, Z-order within a tile).
std::size_t MortonIndex(std::uint32_t width, std::uint32_t height, std::uint32_t x, std::uint32_t y)
{
    if (x >= width || y >= height)
        return static_cast<std::size_t>(-1);
    const std::uint32_t tiles_x = (width + 7) / 8;
    const std::uint32_t tile = (y / 8) * tiles_x + (x / 8);
    std::uint32_t z = 0;
    for (unsigned i = 0; i < 3; ++i)
        z |= (((x >> i) & 1u) << (2 * i)) | (((y >> i) & 1u) << (2 * i + 1));
    return static_cast<std::size_t>(tile) * 64 + z;
}

} // namespace

bool BuildVertexStream(const pica::VertexPipelineState &state, const Memory &memory,
                       std::vector<RenderVertex> &out)
{
    pica::ShaderProgram program;
    const bool have_shader = !state.shader_code.empty();
    if (have_shader)
    {
        program.code = state.shader_code;
        program.opdescs = state.opdescs;
        program.entry = state.entry_point;
    }

    for (const pica::DrawCall &draw : state.draws)
    {
        if (draw.kind != pica::DrawCall::Kind::Arrays)
            return false; // DrawElements index fetch is not modeled yet
        const pica::AttributeBufferConfig &buffer = state.attrib_buffers[0];
        for (std::uint32_t i = 0; i < draw.count; ++i)
        {
            const std::uint64_t vertex_addr =
                state.attrib_buffers_loc + buffer.offset +
                static_cast<std::uint64_t>(draw.offset + i) * buffer.bytes_per_vertex;
            pica::ShaderRegisters regs;
            // Fixed attributes first: masked slots never touch the buffer.
            for (unsigned attr = 0; attr < 12; ++attr)
            {
                if ((state.fixed_attrib_mask & (1u << attr)) != 0)
                    regs.v[attr] = ToVec4(state.fixed_attribs[attr]);
            }
            std::uint64_t cursor = vertex_addr;
            for (unsigned slot = 0; slot < buffer.num_components; ++slot)
            {
                const std::uint8_t attr = buffer.components[slot] & 0xF;
                if (attr >= 12)
                    continue; // padding slot: consumes no bytes (PSDS rule)
                if ((state.fixed_attrib_mask & (1u << attr)) != 0)
                    continue;
                const pica::AttributeFormat &fmt = state.attrib_formats[attr];
                const unsigned scalar_bytes = static_cast<unsigned>(fmt.size) + 1;
                std::uint8_t raw[4][4] = {};
                if (!memory.Read(cursor, raw, 4 * scalar_bytes))
                    return false;
                pica::Vec4 value{};
                for (unsigned c = 0; c < 4; ++c)
                    value[c] = DecodeScalar(fmt.type, fmt.size, raw[c]);
                regs.v[attr] = value;
                cursor += 4 * scalar_bytes;
            }

            pica::Vec4 position{};
            pica::Vec4 color{};
            if (have_shader)
            {
                for (unsigned c = 0; c < 96; ++c)
                    regs.c[c] = ToVec4(state.float_uniforms[c]);
                regs.i = state.int_uniforms;
                regs.b = state.bool_uniforms;
                const pica::RunResult result = pica::RunShader(program, regs);
                if (!result.ok)
                    return false;
                position = regs.o[0];
                color = regs.o[1];
            }
            else
            {
                position = regs.v[0];
                color = regs.v[1];
            }
            RenderVertex vertex;
            vertex.position = {position[0], position[1], position[2], position[3]};
            vertex.color = {color[0], color[1], color[2], color[3]};
            out.push_back(vertex);
        }
    }
    return true;
}

void RasteriseTriangle(const RenderVertex &a, const RenderVertex &b, const RenderVertex &c,
                       Memory &memory, const Surface &target)
{
    if (target.width == 0 || target.height == 0)
        return;
    if (a.position.w <= 0.0f || b.position.w <= 0.0f || c.position.w <= 0.0f)
        return;

    // NDC (-1..1, +y up) to surface pixels (row 0 is the top).
    const auto project = [&target](const Vec4f &p, float &sx, float &sy) {
        const float inv_w = 1.0f / p.w;
        const float nx = p.x * inv_w;
        const float ny = p.y * inv_w;
        sx = (nx * 0.5f + 0.5f) * target.width;
        sy = (1.0f - (ny * 0.5f + 0.5f)) * target.height;
    };
    float x[3], y[3];
    project(a.position, x[0], y[0]);
    project(b.position, x[1], y[1]);
    project(c.position, x[2], y[2]);

    const float area = (x[1] - x[0]) * (y[2] - y[0]) - (y[1] - y[0]) * (x[2] - x[0]);
    if (area == 0.0f)
        return;
    const float inv_w[3] = {1.0f / a.position.w, 1.0f / b.position.w, 1.0f / c.position.w};

    float min_x = x[0], max_x = x[0], min_y = y[0], max_y = y[0];
    for (int i = 1; i < 3; ++i)
    {
        min_x = std::fmin(min_x, x[i]);
        max_x = std::fmax(max_x, x[i]);
        min_y = std::fmin(min_y, y[i]);
        max_y = std::fmax(max_y, y[i]);
    }

    const int x0 = std::max(0, static_cast<int>(std::floor(min_x)));
    const int y0 = std::max(0, static_cast<int>(std::floor(min_y)));
    const int x1 = std::min(static_cast<int>(target.width), static_cast<int>(std::ceil(max_x)));
    const int y1 = std::min(static_cast<int>(target.height), static_cast<int>(std::ceil(max_y)));

    for (int py = y0; py < y1; ++py)
    {
        for (int px = x0; px < x1; ++px)
        {
            const float cx = px + 0.5f;
            const float cy = py + 0.5f;
            // Barycentrics via edge functions; dividing by the signed area
            // normalises either winding.
            const float l2 = ((x[1] - x[0]) * (cy - y[0]) - (y[1] - y[0]) * (cx - x[0])) / area;
            const float l0 = ((x[2] - x[1]) * (cy - y[1]) - (y[2] - y[1]) * (cx - x[1])) / area;
            const float l1 = 1.0f - l0 - l2;
            if (l0 < 0.0f || l1 < 0.0f || l2 < 0.0f)
                continue;
            // Perspective-correct weights.
            float w0 = l0 * inv_w[0];
            float w1 = l1 * inv_w[1];
            float w2 = l2 * inv_w[2];
            const float wsum = w0 + w1 + w2;
            w0 /= wsum;
            w1 /= wsum;
            w2 /= wsum;
            const float rgb[3] = {
                w0 * a.color.x + w1 * b.color.x + w2 * c.color.x,
                w0 * a.color.y + w1 * b.color.y + w2 * c.color.y,
                w0 * a.color.z + w1 * b.color.z + w2 * c.color.z,
            };
            const float alpha = w0 * a.color.w + w1 * b.color.w + w2 * c.color.w;
            texture::Texel texel;
            texel.r = static_cast<std::uint8_t>(rgb[0] + 0.5f);
            texel.g = static_cast<std::uint8_t>(rgb[1] + 0.5f);
            texel.b = static_cast<std::uint8_t>(rgb[2] + 0.5f);
            texel.a = static_cast<std::uint8_t>(alpha + 0.5f);
            std::uint8_t buf[4];
            EncodeColorPixel(target.format, texel, buf);
            memory.Write(target.PixelAddress(static_cast<std::uint32_t>(px),
                                             static_cast<std::uint32_t>(py)),
                         buf, PixelSize(target.format));
        }
    }
}

bool RunDisplayTransfer(Memory &memory, std::uint64_t src, std::uint64_t dst, std::uint32_t in_dims,
                        std::uint32_t out_dims, std::uint32_t flags)
{
    const std::uint32_t in_w = in_dims & 0xFFFFu;
    const std::uint32_t in_h = in_dims >> 16;
    const std::uint32_t out_w = out_dims & 0xFFFFu;
    const std::uint32_t out_h = out_dims >> 16;
    if (in_w == 0 || in_h == 0 || out_w == 0 || out_h == 0)
        return false;
    if (in_w != out_w || in_h != out_h)
        return false; // scaled transfers are not modeled (wiki G05 gap)
    if (((flags >> 24) & 3u) != 0)
        return false; // scaling mode unsupported
    const ColorFormat in_format = static_cast<ColorFormat>((flags >> 8) & 0xFu);
    const ColorFormat out_format = static_cast<ColorFormat>((flags >> 12) & 0xFu);
    const std::size_t in_pixel = PixelSize(in_format);
    const std::size_t out_pixel = PixelSize(out_format);
    if (in_pixel == 0 || out_pixel == 0)
        return false;
    const bool flip = (flags & 1u) != 0;
    const bool tiled = ((flags >> 1) & 1u) != 0;
    if (!memory.Contains(src, static_cast<std::size_t>(in_pixel) * in_w * in_h))
        return false;
    if (!memory.Contains(dst, static_cast<std::size_t>(out_pixel) * in_w * in_h))
        return false;

    std::uint8_t raw[4];
    std::uint8_t encoded[4];
    for (std::uint32_t y = 0; y < in_h; ++y)
    {
        for (std::uint32_t x = 0; x < in_w; ++x)
        {
            const std::uint64_t src_addr =
                src + (static_cast<std::uint64_t>(y) * in_w + x) * in_pixel;
            if (!memory.Read(src_addr, raw, in_pixel))
                return false;
            texture::Texel texel;
            DecodeColorPixel(in_format, raw, texel);
            EncodeColorPixel(out_format, texel, encoded);
            std::uint64_t dst_addr;
            if (tiled)
            {
                const std::size_t index = MortonIndex(in_w, in_h, x, y);
                if (index == static_cast<std::size_t>(-1))
                    return false;
                dst_addr = dst + static_cast<std::uint64_t>(index) * out_pixel;
            }
            else
            {
                const std::uint32_t row = flip ? (in_h - 1 - y) : y;
                dst_addr = dst + (static_cast<std::uint64_t>(row) * in_w + x) * out_pixel;
            }
            if (!memory.Write(dst_addr, encoded, out_pixel))
                return false;
        }
    }
    return true;
}

// ------------------------------------------------------------- frame path

FramePath::FramePath(Memory &memory)
    : memory_(memory),
      relay_(shared_.data() + kInterruptBase, 4 * InterruptRelay::kClientRegionSize),
      framebuffers_(memory)
{
    for (unsigned client = 0; client < InterruptRelay::kMaxClients; ++client)
        queues_.emplace_back(shared_.data() + kGxQueueBase + client * GxQueue::kRegionSize);
}

GxQueue &FramePath::queue(unsigned client)
{
    return queues_[client % queues_.size()];
}

unsigned FramePath::ProcessGxCommands(unsigned client)
{
    GxQueue &target = queue(client);
    unsigned executed = 0;
    GxCommand command;
    while (target.Pop(command))
    {
        const std::uint32_t result = ExecuteGxCommand(command);
        ++executed;
        if (result != kGspOk)
        {
            target.Fail(result);
            break;
        }
        if (command.stop_after)
        {
            target.Halt();
            break;
        }
    }
    return executed;
}

std::uint32_t FramePath::ExecuteGxCommand(const GxCommand &command)
{
    switch (command.id)
    {
    case kGxRequestDma:
        // Retail-stubbed: GSP accepts the command and does nothing.
        return kGspOk;

    case kGxProcessCommandList: {
        // Without rendering rights the command does nothing (3dbrew).
        if (relay_.rendering_rights_holder() < 0)
            return kGspOk;
        command_list_size_ = command.words[1];
        relay_.Deliver(Event::P3d);
        return kGspOk;
    }

    case kGxMemoryFill: {
        const bool active[2] = {command.words[0] != 0, command.words[3] != 0};
        if (!active[0] && !active[1])
            return kGspOk;
        for (int i = 0; i < 2; ++i)
        {
            if (!active[i])
                continue;
            const std::uint32_t start = command.words[i * 3];
            const std::uint32_t end = command.words[i * 3 + 2];
            if ((start & 7u) != 0 || (end & 7u) != 0 || start >= end ||
                !memory_.Contains(start, end - start))
                return kGspInvalidAddress;
        }
        for (int i = 0; i < 2; ++i)
        {
            if (!active[i])
                continue;
            const std::uint32_t start = command.words[i * 3];
            const std::uint32_t value = command.words[i * 3 + 1];
            const std::uint32_t end = command.words[i * 3 + 2];
            for (std::uint32_t at = start; at + 4 <= end; at += 4)
                memory_.Write32(at, value);
            ++memory_fills_[i];
        }
        // 3dbrew quirk: with both buffers set only PSC0 is dispatched.
        relay_.Deliver(active[0] ? Event::Psc0 : Event::Psc1);
        return kGspOk;
    }

    case kGxDisplayTransfer: {
        const std::uint32_t src = command.words[0];
        const std::uint32_t dst = command.words[1];
        const std::uint32_t in_dims = command.words[2];
        const std::uint32_t out_dims = command.words[3];
        const std::uint32_t flags = command.words[4];
        // Retail performs no error checking; on invalid parameters the
        // completion interrupt never fires (3dbrew "Bugs"), which is the
        // observable failure mode.
        if (RunDisplayTransfer(memory_, src, dst, in_dims, out_dims, flags))
        {
            ++display_transfers_;
            relay_.Deliver(Event::PData);
        }
        return kGspOk;
    }

    case kGxTextureCopy: {
        const std::uint32_t src = command.words[0];
        const std::uint32_t dst = command.words[1];
        std::uint32_t remaining = command.words[2];
        const std::uint32_t src_line = command.words[3] & 0xFFFFu;
        const std::uint32_t src_gap = command.words[3] >> 16;
        const std::uint32_t dst_line = command.words[4] & 0xFFFFu;
        const std::uint32_t dst_gap = command.words[4] >> 16;
        if (src_line == 0 || dst_line == 0)
            return kGspOk;
        std::uint64_t src_at = src;
        std::uint64_t dst_at = dst;
        std::vector<std::uint8_t> line_buffer(src_line);
        while (remaining > 0)
        {
            const std::uint32_t chunk = remaining < src_line ? remaining : src_line;
            if (!memory_.Read(src_at, line_buffer.data(), chunk) ||
                !memory_.Write(dst_at, line_buffer.data(), chunk))
                return kGspOk; // invalid parameters never complete
            src_at += src_line + src_gap;
            dst_at += dst_line + dst_gap;
            remaining -= chunk;
        }
        relay_.Deliver(Event::PData);
        return kGspOk;
    }

    case kGxFlushCacheRegions: {
        // 3dbrew: without rendering rights GSP_NO_RIGHT is returned; size-0
        // buffers are skipped and stop the walk over later buffers.
        if (relay_.rendering_rights_holder() < 0)
            return kGspNoRight;
        for (unsigned i = 0; i < 3; ++i)
        {
            const std::uint32_t address = command.words[i * 2];
            const std::uint32_t size = command.words[i * 2 + 1];
            if (size == 0)
                break;
            flushes_.push_back(FlushRecord{address, size});
        }
        return kGspOk;
    }

    default:
        // No result code is documented for unknown command IDs; the invalid
        // address code stands in (PSDS convention).
        return kGspInvalidAddress;
    }
}

void FramePath::SignalVblank(unsigned screen)
{
    if (screen >= Framebuffers::kScreens)
        return;
    framebuffers_.SignalVblank(screen);
    relay_.Deliver(screen == 0 ? Event::Vblank0 : Event::Vblank1);
}

} // namespace psds::gsp
