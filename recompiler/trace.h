/*
 * PSDS recompiler - instruction trace output.
 * Copyright (C) 2026 BlackBearReloaded
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * One line per executed instruction:
 *
 *   00100004 T 1c40     adds r0, r0, #0x1
 *   00100008 A e3a00001 mov r0, #0x1
 *
 *   <pc> <A|T> <raw hex> <decoded form and operands>
 *
 * The format is stable so the debug server can diff it against real emulator
 * traces later. T32 wide instructions show both halfwords in `raw`
 * (low halfword first).
 * C++17, no exceptions.
 */
#ifndef PSDS_RECOMPILER_TRACE_H
#define PSDS_RECOMPILER_TRACE_H

#include <cstdint>
#include <string>

namespace psds {
namespace recomp {

struct Insn;

class TraceLog
{
public:
    void enable(bool on) { enabled_ = on; }
    bool enabled() const { return enabled_; }

    // Appends one formatted line. No-op when tracing is disabled.
    void record(const Insn& insn, uint32_t pc);

    const std::string& text() const { return text_; }
    uint64_t count() const { return count_; }
    void clear();

private:
    bool enabled_ = false;
    uint64_t count_ = 0;
    std::string text_;
};

} // namespace recomp
} // namespace psds

#endif // PSDS_RECOMPILER_TRACE_H
