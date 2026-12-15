/*
 * PSDS graphics - the GSP frame path: GX command queue, interrupt relay,
 * framebuffer swap and the first guest frame.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Models the GSP shared-memory flip path a guest uses to move frames
 * (3dbrew "GSP Shared Memory" and "GSP Services"):
 *
 *   - the per-client GX command queue at sharedMemBase + 0x800 + client*0x200
 *     (8-byte header + 15 command entries of 8 words), covering the 0x02
 *     MemoryFill, 0x03 DisplayTransfer, 0x04 TextureCopy and 0x05
 *     FlushCacheRegions commands ("framebuffer flush" = flushing the
 *     framebuffer's cache regions before the transfer);
 *   - the per-client interrupt relay queue at sharedMemBase + client*0x40
 *     delivering PSC0/PSC1/VBlank0/VBlank1/P3D/PData events with per-client
 *     masks, retail routing (VBlank to all clients, other events to the
 *     rendering-rights holder) and wakeups;
 *   - double-buffered framebuffers driven by SetBufferSwap (gsp::Gpu 0x0005),
 *     committed on the next vblank of that screen, with presented-frame
 *     readback as RGBA8.
 *
 * Provenance and gaps:
 *   - Queue header, command header and interrupt queue field layouts follow
 *     the 3dbrew tables verbatim (see the struct comments). The interrupt
 *     list numbering follows the older 3dbrew table / libctru-era guests
 *     (4 = P3D, 5 = PData); the current 3dbrew page lists the tail as
 *     4 = PPF, 5 = P3D, 6 = DMA. The drift is unresolved; PSDS keeps the
 *     numbering guests are built against and pins it with tests.
 *   - Retail GSP latches the shared-memory framebuffer info once GX command
 *     0x03/0x04 finishes and re-writes the LCD registers (toggling the active
 *     buffer) after every such command. PSDS defers SetBufferSwap to the next
 *     screen vblank, as this slice requires; the retail auto-toggle is a gap.
 *   - The GX command "exclusive" header bit is parsed but not modeled
 *     (synchronous execution has no busy state; retail bug of sticky busy
 *     flags is not reproduced).
 *   - Vertex fetch reads 4 scalars per attribute at (size+1) bytes each from
 *     the AttributeFormat records of the command processor state; integer
 *     attribute normalisation, DrawElements index fetch and full clipping
 *     are gaps.
 *   - DisplayTransfer flags follow the libctru GX_TRANSFER_* bit layout
 *     (bit0 flip vertical, bit1 output tiled 8x8 Morton, bits 8-11 input
 *     format, bits 12-15 output format). Scaling (bits 24-25) is rejected.
 */
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "command_processor.hpp"
#include "shader_interpreter.hpp"
#include "texture.hpp"

namespace psds::gsp
{

using pica::Vec4f;

// ------------------------------------------------------------- GX events

// Values written to the per-client interrupt list. See the header comment on
// the numbering drift between the 3dbrew revisions.
enum class Event : std::uint8_t
{
    Psc0 = 0,   // memory fill engine 0 finished
    Psc1 = 1,   // memory fill engine 1 finished
    Vblank0 = 2, // PDC0 / top screen vblank
    Vblank1 = 3, // PDC1 / bottom screen vblank
    P3d = 4,    // command list processing finished
    PData = 5,  // display/texture transfer finished
    Dma = 6,
};

constexpr unsigned EventCount = 7;

constexpr bool IsPdcEvent(Event e)
{
    return e == Event::Vblank0 || e == Event::Vblank1;
}

constexpr std::uint32_t EventBit(Event e)
{
    return 1u << static_cast<unsigned>(e);
}

inline constexpr std::uint32_t kAllEvents = 0x7Fu;

// -------------------------------------------------- colour / LCD formats

// Framebuffer and GX-transfer colour formats (libctru GSPGPU_FramebufferFormat
// and GX_TRANSFER_FORMAT). Note this numbering differs from texture::Format.
enum class ColorFormat : std::uint8_t
{
    RGBA8 = 0,
    BGR8 = 1,
    RGB565 = 2,
    RGBA5551 = 3,
    RGBA4 = 4,
};

std::size_t PixelSize(ColorFormat format);

// Decode one pixel at `src` into an RGBA8 texel. Returns false on an unknown
// format or a null pointer.
bool DecodeColorPixel(ColorFormat format, const std::uint8_t *src, texture::Texel &out);

// Encode an RGBA8 texel into `dst` in the given format.
bool EncodeColorPixel(ColorFormat format, const texture::Texel &in, std::uint8_t *dst);

// ---------------------------------------------------------- guest memory

// A flat, mapped region of guest memory (VRAM for the frame path). All
// addresses the GSP model touches are checked against it; unmapped accesses
// fail cleanly instead of crashing.
class Memory
{
  public:
    Memory(std::uint64_t base, std::size_t size);

    std::uint64_t base() const { return base_; }
    std::size_t size() const { return data_.size(); }

    bool Contains(std::uint64_t address, std::size_t length) const;
    bool Read(std::uint64_t address, void *dst, std::size_t length) const;
    bool Write(std::uint64_t address, const void *src, std::size_t length);
    bool Read32(std::uint64_t address, std::uint32_t &out) const;
    bool Write32(std::uint64_t address, std::uint32_t value);

  private:
    std::uint64_t base_;
    std::vector<std::uint8_t> data_;
};

// ------------------------------------------------------ GX command queue

// GX command identifiers (3dbrew "GSP Shared Memory", GX Command Queue).
enum GxCommandId : std::uint8_t
{
    kGxRequestDma = 0x00,           // retail-stubbed
    kGxProcessCommandList = 0x01,
    kGxMemoryFill = 0x02,
    kGxDisplayTransfer = 0x03,
    kGxTextureCopy = 0x04,
    kGxFlushCacheRegions = 0x05,
};

// A GX command entry: 8 words. Word 0 is the command header (byte 0 command
// ID, byte 1 unused, byte 2 bit0 = stop processing after this command,
// byte 3 bit0 = exclusive busy handling), words 1-7 are command parameters.
struct GxCommand
{
    std::uint8_t id = 0;
    bool stop_after = false;
    bool exclusive = false;
    std::array<std::uint32_t, 7> words{};
};

// Encode/decode the raw 8-word entry (the "command word format").
std::uint32_t EncodeGxHeader(const GxCommand &command);
GxCommand DecodeGxCommand(const std::uint32_t words[8]);

// The per-client command queue region (8-byte header + 15 x 32-byte entries).
// Header bytes: 0 = index of the command to process (incremented by GSP
// before handling), 1 = total commands pending (incremented by the guest on
// add, decremented by GSP before handling), 2 = status (0x1 halted, 0x80
// error), 3 = bit0 halt-until-reset-and-TriggerCmdReqQueue, 4-7 = result code
// of the last failed command.
class GxQueue
{
  public:
    static constexpr std::size_t kRegionSize = 0x200;
    static constexpr unsigned kCapacity = 15;

    // `region` must stay valid for the queue's lifetime (guest shared memory).
    explicit GxQueue(std::uint8_t *region, std::size_t size = kRegionSize);

    // Guest side. Writes into slot (index + total) % 15 and increments total.
    // Returns false without touching the queue when it is full (15 pending)
    // or halted: unprocessed commands are never overwritten.
    bool Enqueue(const GxCommand &command);

    // GSP side. Retires the head exactly like retail: the entry is copied
    // out, then index is incremented and total decremented "before handling".
    // Refuses while halted.
    bool Pop(GxCommand &out);

    // TriggerCmdReqQueue: clears the halted status bit and resumes
    // processing. A halt flag (byte 3 bit0) set by the guest keeps the queue
    // halted until the guest clears it and triggers again.
    void Trigger();
    void SetHaltRequested(bool requested);

    // GSP side bookkeeping after a failed command: error status bit + result
    // code in bytes 4-7, and the run stops.
    void Fail(std::uint32_t result);
    // GSP side: stop_after / halt flag means no further commands run.
    void Halt();

    std::uint8_t index() const;
    std::uint8_t total() const;
    std::uint8_t status() const;
    bool halted() const;
    bool halt_requested() const;
    std::uint32_t last_result() const;

  private:
    std::uint32_t *Entry(unsigned slot);
    const std::uint32_t *Entry(unsigned slot) const;
    std::uint8_t Header(unsigned offset) const;
    void SetHeader(unsigned offset, std::uint8_t value);

    std::uint8_t *region_;
    std::size_t size_;
};

// ------------------------------------------------------- interrupt relay

// The per-client interrupt relay queue at sharedMemBase + client*0x40:
//   byte 0x0 index ("offset from the count where to save incoming
//            interrupts"): PSDS reads this as the ring's oldest-unread slot,
//            so incoming events land at (index + count) % 52;
//   byte 0x1 count of queued events (max 0x20 for PDC, 0x34 for others);
//   byte 0x2 missed-other sticky flag (set to 1 on overflow past 0x34);
//   byte 0x3 flags (bit0 = skip PDC events);
//   word 0x4 missed PDC0 count, word 0x8 missed PDC1 count (incremented when
//            flags.bit0 is clear and count >= 0x20);
//   0xC-0x3F the interrupt list, one u8 event id per entry.
class InterruptRelay
{
  public:
    static constexpr std::size_t kClientRegionSize = 0x40;
    static constexpr unsigned kListSize = 0x34;
    static constexpr unsigned kPdcLimit = 0x20;
    static constexpr unsigned kMaxClients = 4;

    explicit InterruptRelay(std::uint8_t *region, std::size_t size);

    // Registration (retail: RegisterInterruptRelayQueue). The mask selects
    // which events the client wants; `rendering_rights` marks the client
    // retail routes non-PDC events to. Returns the client id (0-3) or -1
    // when the relay is full.
    int RegisterClient(std::uint32_t event_mask, bool rendering_rights = false);
    void SetEventMask(int client, std::uint32_t event_mask);
    // At most one client holds the rights; passing -1 clears them.
    void SetRenderingRights(int client);
    void SetSkipPdc(int client, bool skip);

    // GSP side: route one event. PDC events go to every registered client,
    // other events only to the rendering-rights holder; each client's mask
    // filters further. Queued events land in the shared-memory list and set
    // the client's wakeup; overflow bumps the missed counters instead. The
    // return value is the number of clients the event was accounted to.
    unsigned Deliver(Event event);

    // Guest side: drain one client's queue in FIFO order.
    std::vector<Event> Drain(int client);
    // Raw read of the oldest entry without consuming it.
    bool Peek(int client, Event &out) const;

    unsigned count(int client) const;
    std::uint32_t event_mask(int client) const;
    bool registered(int client) const;
    int rendering_rights_holder() const { return rights_; }

    // Overflow accounting (shared-memory view).
    bool missed_other(int client) const;
    std::uint32_t missed_pdc(int client, Event which) const;

    // Wakeups: set when an event is queued or accounted as missed for the
    // client; the guest clears after handling.
    bool wakeup_pending(int client) const;
    void ClearWakeup(int client);

    // Raw shared-memory region for layout assertions.
    const std::uint8_t *region(int client) const;

  private:
    std::uint8_t *Client(int id) const;
    void DeliverTo(int client, Event event);
    unsigned Capacity() const;

    std::uint8_t *region_;
    std::size_t size_;
    struct ClientState
    {
        bool registered = false;
        std::uint32_t event_mask = 0;
        bool wakeup = false;
    };
    std::array<ClientState, kMaxClients> clients_{};
    int rights_ = -1;
};

// ---------------------------------------------------- framebuffer state

// The SetBufferSwap payload (gsp::Gpu 0x0005 words 2-8), field names match
// the runtime's services.hpp copy.
struct FramebufferInfo
{
    std::uint32_t active_framebuf = 0;   // 0 = first buffer, 1 = second
    std::uint32_t framebuf0_addr = 0;
    std::uint32_t framebuf1_addr = 0;
    std::uint32_t framebuf_widthbytes = 0; // stride per row, bytes
    std::uint32_t format = 0;              // ColorFormat value
    std::uint32_t display_select = 0;
    std::uint32_t unk = 0;
};

// A rectangular pixel surface in guest memory. Rows run top-down with
// `stride` bytes per row (PSDS layout; the retail LCD orientation mapping is
// an open gap).
struct Surface
{
    std::uint64_t base = 0;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint32_t stride = 0;
    ColorFormat format = ColorFormat::RGBA8;

    std::uint64_t PixelAddress(std::uint32_t x, std::uint32_t y) const
    {
        return base + static_cast<std::uint64_t>(y) * stride + static_cast<std::uint64_t>(x) * PixelSize(format);
    }
};

// Read a whole surface into row-major RGBA8 texels.
bool ReadSurfaceRgba(const Memory &memory, const Surface &surface, std::vector<texture::Texel> &out);

// Double-buffered framebuffers per screen (0 = top, 1 = bottom). A
// SetBufferSwap is validated and latched as pending; the swap happens on the
// next vblank of that screen. Before that the previously presented buffer
// stays presented.
class Framebuffers
{
  public:
    static constexpr unsigned kScreens = 2;

    explicit Framebuffers(const Memory &memory) : memory_(memory) {}

    // Screen geometry (PSDS: top 240x320, bottom 320x240 by default).
    void ConfigureScreen(unsigned screen, std::uint32_t width, std::uint32_t height);
    std::uint32_t width(unsigned screen) const;
    std::uint32_t height(unsigned screen) const;

    // SetBufferSwap parameter handling. Rejects unknown screens, buffer
    // selectors and formats, strides smaller than one row, misaligned or
    // unmapped buffer addresses. Returns false and latches nothing on
    // invalid parameters.
    bool SetBufferSwap(unsigned screen, const FramebufferInfo &info);

    bool swap_pending(unsigned screen) const;
    const FramebufferInfo &pending(unsigned screen) const;

    // Vblank: commit the pending swap (if any) for this screen.
    bool SignalVblank(unsigned screen);

    // Current presented buffer description (valid after the first swap; the
    // addresses default to 0 until then).
    const FramebufferInfo &presented(unsigned screen) const;
    Surface presented_surface(unsigned screen) const;
    // The not-presented buffer of the pair (same geometry, other address).
    Surface back_surface(unsigned screen) const;

    // Presented frame as RGBA8, row-major width*height.
    bool ReadPresentedRgba(unsigned screen, std::vector<texture::Texel> &out) const;

    unsigned swaps_presented(unsigned screen) const { return swaps_[screen]; }

  private:
    Surface SurfaceFor(unsigned screen, const FramebufferInfo &info, std::uint32_t addr) const;

    const Memory &memory_;
    struct Screen
    {
        std::uint32_t width = 0;
        std::uint32_t height = 0;
        bool pending_set = false;
        FramebufferInfo pending{};
        bool presented_set = false;
        FramebufferInfo current{};
    };
    std::array<Screen, kScreens> screens_{};
    std::array<unsigned, kScreens> swaps_{};
};

// ------------------------------------------------- frame pipeline pieces

// One post-transform vertex of the guest draw: clip-space position (o0) and
// vertex colour (o1.x/y/z = RGB, o1.w = alpha).
struct RenderVertex
{
    Vec4f position{};
    Vec4f color{};
};

// Fetch the vertex arrays of every recorded draw from guest memory, run each
// vertex through the vertex shader carried in the PICA state (a passthrough
// of v0/v1 into o0/o1 when no shader code was transferred) and append the
// resulting vertex stream. Returns false on an unmapped fetch, an Elements
// draw or a shader run that does not reach END.
bool BuildVertexStream(const pica::VertexPipelineState &state, const Memory &memory,
                       std::vector<RenderVertex> &out);

// Rasterise one triangle into `target` with perspective-correct vertex colour
// interpolation. NDC x/y in [-1,1] map to the surface with +y up (top row is
// y = 0); pixels are sampled at their centres. Vertices with w <= 0 are
// rejected. Depth, stencil, blending and scissoring are not modeled.
void RasteriseTriangle(const RenderVertex &a, const RenderVertex &b, const RenderVertex &c,
                       Memory &memory, const Surface &target);

// The GX DisplayTransfer executor (libctru GX_TRANSFER_* flags): dims are
// width | (height << 16) for source and output. Copies in_dims pixels from
// `src` to `dst`, converting in-format (bits 8-11) to out-format (bits
// 12-15), with optional vertical flip (bit 0) and Morton 8x8 tiled output
// (bit 1). Scaling bits are rejected. Returns false when either address is
// unmapped or the formats are unknown.
bool RunDisplayTransfer(Memory &memory, std::uint64_t src, std::uint64_t dst, std::uint32_t in_dims,
                        std::uint32_t out_dims, std::uint32_t flags);

// ------------------------------------------------------------- frame path

// The GSP side of the flip path: shared memory + queues + relay + framebuffers
// + the GX command executor, driven by vblanks. One FramePath serves up to
// four clients (retail: one GSP thread per session).
class FramePath
{
  public:
    static constexpr std::size_t kSharedSize = 0x1000;
    static constexpr std::size_t kInterruptBase = 0x000;
    static constexpr std::size_t kFramebufferBase = 0x200;
    static constexpr std::size_t kGxQueueBase = 0x800;

    explicit FramePath(Memory &memory);

    Memory &memory() { return memory_; }
    InterruptRelay &relay() { return relay_; }
    GxQueue &queue(unsigned client);
    Framebuffers &framebuffers() { return framebuffers_; }

    // GSP side: retire and execute a client's queued commands until the
    // queue is empty or halted. Returns the number of commands executed.
    // A failing command records its result on the queue and stops the run;
    // stop_after commands halt the run after executing.
    unsigned ProcessGxCommands(unsigned client);

    // Execute one command; returns the GSP result code (0 = OK).
    std::uint32_t ExecuteGxCommand(const GxCommand &command);

    // Vblank: commit that screen's pending swap and relay the matching
    // vblank event (Vblank0 for screen 0, Vblank1 for screen 1).
    void SignalVblank(unsigned screen);

    // Observability for tests and tracing.
    unsigned display_transfers() const { return display_transfers_; }
    const std::array<std::uint32_t, 2> &memory_fills() const { return memory_fills_; }
    struct FlushRecord
    {
        std::uint64_t address = 0;
        std::uint32_t size = 0;
    };
    const std::vector<FlushRecord> &flushes() const { return flushes_; }
    std::uint32_t last_command_list_size() const { return command_list_size_; }

  private:
    Memory &memory_;
    std::array<std::uint8_t, kSharedSize> shared_{};
    InterruptRelay relay_;
    std::vector<GxQueue> queues_;
    Framebuffers framebuffers_;
    std::vector<FlushRecord> flushes_;
    unsigned display_transfers_ = 0;
    std::array<std::uint32_t, 2> memory_fills_{};
    std::uint32_t command_list_size_ = 0;
};

// GSP result codes (3dbrew "GSP Shared Memory").
inline constexpr std::uint32_t kGspOk = 0;
inline constexpr std::uint32_t kGspInvalidAddress = 0xE0E02BF5; // MemoryFill
inline constexpr std::uint32_t kGspNoRight = 0xD8202A06;        // FlushCacheRegions

} // namespace psds::gsp
