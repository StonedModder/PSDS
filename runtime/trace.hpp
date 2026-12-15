/*
 * ps5-3ds - PSDS guest OS service layer: trace log.
 * Copyright (C) 2026 BlackBearReloaded
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * One line grammar for every execution trace the project keeps: the CPU
 * trace the recompiler will emit and the syscall/service trace this runtime
 * emits. The debug server diffs them by line, so both sides must speak the
 * exact same envelope (see runtime/README.md for the field spec):
 *
 *   <seq> <cycle> <tid> <kind> <event> <key=value>... -> <result>
 *
 *   seq    6-digit zero-padded decimal, strictly increasing per log
 *   cycle  12-digit zero-padded decimal virtual CPU cycle
 *   tid    "t" + 3-digit zero-padded thread id ("t000" is the entry thread)
 *   kind   cpu | svc | ipc | io
 *   event  [A-Za-z][A-Za-z0-9_.:]{0,47}   (':' carries service names)
 *   key    [A-Za-z][A-Za-z0-9_]{0,31}
 *   value  0x%08X | -?[0-9]+ | [A-Za-z0-9_:.+-]+   (one space around "=")
 *   result 0x%08X immediately after " -> "
 *
 * Field order inside one event is fixed by the emitter and never sorted;
 * logs are diffed line by line in emission order.
 */
#pragma once

#include <cstdint>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace psds::runtime
{

enum class TraceKind
{
    cpu,
    svc,
    ipc,
    io,
};

const char *trace_kind_name(TraceKind kind);

using TraceArgs = std::vector<std::pair<std::string, std::string>>;

// Formats one line exactly as described above. Pure: no log state touched.
std::string format_trace_line(std::uint64_t seq, std::uint64_t cycle,
                              std::uint32_t tid, TraceKind kind,
                              const std::string &event, const TraceArgs &args,
                              std::uint32_t result);

class TraceLog
{
  public:
    // Appends a formatted line and returns its sequence number. `tid` >= 0
    // stamps that thread id (use from concurrent guest threads); -1 uses
    // the log's current tid.
    std::uint64_t emit(TraceKind kind, const std::string &event,
                       const TraceArgs &args, std::uint32_t result,
                       std::int32_t tid = -1);

    // Virtual CPU cycle stamped into the next emitted line. Callers advance
    // it through the kernel clock; tests can pin it for exact comparisons.
    void set_cycle(std::uint64_t cycle);
    std::uint64_t cycle() const;

    // Thread id stamped into the next emitted lines (0-999).
    void set_tid(std::uint32_t tid);
    std::uint32_t tid() const;

    std::vector<std::string> lines() const;
    std::size_t size() const;
    std::string render() const; // all lines joined with "\n", trailing "\n"

  private:
    mutable std::mutex mutex_;
    std::uint64_t next_seq_{1};
    std::uint64_t cycle_{0};
    std::uint32_t tid_{0};
    std::vector<std::string> lines_;
};

} // namespace psds::runtime
