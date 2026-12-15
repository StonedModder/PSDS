/*
 * ps5-3ds - host tests: trace log and the shared CPU/syscall trace format.
 * Copyright (C) 2026 BlackBearReloaded
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <stdexcept>
#include <string>
#include <vector>

#include "harness.hpp"
#include "trace.hpp"

using namespace psds::runtime;

namespace
{

// Splits one trace line into its space-separated fields.
std::vector<std::string> split(const std::string &line)
{
    std::vector<std::string> fields;
    std::string field;
    for (char c : line)
    {
        if (c == ' ')
        {
            fields.push_back(field);
            field.clear();
        }
        else
        {
            field.push_back(c);
        }
    }
    if (!field.empty())
        fields.push_back(field);
    return fields;
}

bool envelope_ok(const std::vector<std::string> &fields)
{
    if (fields.size() < 6)
        return false;
    if (fields[0].size() != 6 || fields[1].size() != 12)
        return false;
    if (fields[2].size() != 4 || fields[2][0] != 't')
        return false;
    const std::string &kind = fields[3];
    if (kind != "cpu" && kind != "svc" && kind != "ipc" && kind != "io")
        return false;
    if (fields[fields.size() - 2] != "->")
        return false;
    return fields.back().size() == 10 && fields.back().rfind("0x", 0) == 0;
}

} // namespace

TEST("formats one canonical line", trace_formats_canonical_line)
{
    const std::string line =
        format_trace_line(1, 0, 0, TraceKind::svc, "CreateThread",
                          {{"arg0", "0x00000030"}}, 0);
    CHECK(line == "000001 000000000000 t000 svc CreateThread arg0=0x00000030 -> "
                  "0x00000000");
}

TEST("cpu and svc lines share one envelope", trace_envelope_is_shared)
{
    const std::string cpu = format_trace_line(
        7, 1234, 2, TraceKind::cpu, "insn", {{"pc", "0x00100428"}}, 0xE3A00000u);
    const std::string svc = format_trace_line(
        8, 1235, 2, TraceKind::svc, "SendSyncRequest",
        {{"arg0", "0x0000000A"}}, 0);
    const auto cpu_fields = split(cpu);
    const auto svc_fields = split(svc);
    CHECK(envelope_ok(cpu_fields));
    CHECK(envelope_ok(svc_fields));
    // Same field positions for seq, cycle, tid, kind, event and result.
    CHECK(cpu_fields[0].size() == svc_fields[0].size());
    CHECK(cpu_fields[1].size() == svc_fields[1].size());
    CHECK(cpu_fields[2] == svc_fields[2]);
    CHECK(cpu_fields[3] == "cpu");
    CHECK(svc_fields[3] == "svc");
}

TEST("sequence numbers increase and render joins lines",
     trace_sequence_and_render)
{
    TraceLog log;
    log.emit(TraceKind::svc, "CreateThread", {}, 0);
    log.emit(TraceKind::svc, "ExitThread", {}, 0);
    const auto lines = log.lines();
    CHECK(lines.size() == 2);
    CHECK(lines[0].rfind("000001 ", 0) == 0);
    CHECK(lines[1].rfind("000002 ", 0) == 0);
    CHECK(log.render() == lines[0] + "\n" + lines[1] + "\n");
}

TEST("rejects malformed event tokens", trace_rejects_bad_event)
{
    bool threw = false;
    try
    {
        (void)format_trace_line(1, 0, 0, TraceKind::svc, "9bad", {}, 0);
    }
    catch (const std::invalid_argument &)
    {
        threw = true;
    }
    CHECK(threw);
}

TEST("rejects malformed keys and values", trace_rejects_bad_keys)
{
    bool bad_key = false;
    try
    {
        (void)format_trace_line(1, 0, 0, TraceKind::svc, "evt",
                                {{"9key", "1"}}, 0);
    }
    catch (const std::invalid_argument &)
    {
        bad_key = true;
    }
    CHECK(bad_key);
    bool bad_value = false;
    try
    {
        (void)format_trace_line(1, 0, 0, TraceKind::svc, "evt",
                                {{"key", "has space"}}, 0);
    }
    catch (const std::invalid_argument &)
    {
        bad_value = true;
    }
    CHECK(bad_value);
}

TEST("stamps cycle and per-call thread id", trace_stamps_cycle_and_tid)
{
    TraceLog log;
    log.set_cycle(4242);
    const std::uint64_t seq =
        log.emit(TraceKind::svc, "SleepThread", {}, 0, 7);
    CHECK(seq == 1);
    const auto lines = log.lines();
    CHECK(lines[0] == "000001 000000004242 t007 svc SleepThread -> 0x00000000");
}

TEST("io lines use the same format", trace_io_kind)
{
    TraceLog log;
    log.emit(TraceKind::io, "io.write32",
             {{"addr", "0x1EF00070"}, {"value", "0x00000008"}}, 0);
    const auto lines = log.lines();
    CHECK(lines[0] ==
          "000001 000000000000 t000 io io.write32 addr=0x1EF00070 "
          "value=0x00000008 -> 0x00000000");
}
