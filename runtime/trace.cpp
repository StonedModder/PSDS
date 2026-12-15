/*
 * ps5-3ds - PSDS guest OS service layer: trace log.
 * Copyright (C) 2026 BlackBearReloaded
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "trace.hpp"

#include <cstdio>
#include <stdexcept>

namespace psds::runtime
{

namespace
{

bool is_event_token(const std::string &s)
{
    if (s.empty() || s.size() > 48)
        return false;
    const auto head = [](char c) {
        return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
    };
    const auto body = [&head](char c) {
        return head(c) || (c >= '0' && c <= '9') || c == '_' || c == '.' ||
               c == ':';
    };
    if (!head(s[0]))
        return false;
    for (char c : s)
        if (!body(c))
            return false;
    return true;
}

bool is_key_token(const std::string &s)
{
    if (s.empty() || s.size() > 32)
        return false;
    const auto head = [](char c) {
        return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
    };
    const auto body = [&head](char c) {
        return head(c) || (c >= '0' && c <= '9') || c == '_';
    };
    if (!head(s[0]))
        return false;
    for (char c : s)
        if (!body(c))
            return false;
    return true;
}

bool is_value_token(const std::string &s)
{
    if (s.empty() || s.size() > 32)
        return false;
    for (char c : s)
    {
        const bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                        (c >= '0' && c <= '9') || c == '_' || c == ':' ||
                        c == '.' || c == '+' || c == '-' || c == '/';
        if (!ok)
            return false;
    }
    return true;
}

} // namespace

const char *trace_kind_name(TraceKind kind)
{
    switch (kind)
    {
    case TraceKind::cpu:
        return "cpu";
    case TraceKind::svc:
        return "svc";
    case TraceKind::ipc:
        return "ipc";
    case TraceKind::io:
        return "io";
    }
    return "cpu";
}

std::string format_trace_line(std::uint64_t seq, std::uint64_t cycle,
                              std::uint32_t tid, TraceKind kind,
                              const std::string &event, const TraceArgs &args,
                              std::uint32_t result)
{
    if (!is_event_token(event))
        throw std::invalid_argument("trace event token: " + event);
    if (tid > 999)
        throw std::invalid_argument("trace tid out of range");

    char head[64];
    std::snprintf(head, sizeof(head), "%06llu %012llu t%03u %s ",
                  static_cast<unsigned long long>(seq),
                  static_cast<unsigned long long>(cycle), tid,
                  trace_kind_name(kind));
    std::string line(head);
    line += event;
    for (const auto &arg : args)
    {
        if (!is_key_token(arg.first))
            throw std::invalid_argument("trace key token: " + arg.first);
        if (!is_value_token(arg.second))
            throw std::invalid_argument("trace value token: " + arg.second);
        line += ' ';
        line += arg.first;
        line += '=';
        line += arg.second;
    }
    char tail[24];
    std::snprintf(tail, sizeof(tail), " -> 0x%08X", result);
    line += tail;
    return line;
}

std::uint64_t TraceLog::emit(TraceKind kind, const std::string &event,
                             const TraceArgs &args, std::uint32_t result,
                             std::int32_t tid)
{
    std::lock_guard<std::mutex> lock(mutex_);
    const std::uint64_t seq = next_seq_++;
    const std::uint32_t stamped =
        tid >= 0 ? static_cast<std::uint32_t>(tid) : tid_;
    lines_.push_back(format_trace_line(seq, cycle_, stamped, kind, event, args,
                                       result));
    return seq;
}

void TraceLog::set_cycle(std::uint64_t cycle)
{
    std::lock_guard<std::mutex> lock(mutex_);
    cycle_ = cycle;
}

std::uint64_t TraceLog::cycle() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return cycle_;
}

void TraceLog::set_tid(std::uint32_t tid)
{
    if (tid > 999)
        throw std::invalid_argument("trace tid out of range");
    std::lock_guard<std::mutex> lock(mutex_);
    tid_ = tid;
}

std::uint32_t TraceLog::tid() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return tid_;
}

std::vector<std::string> TraceLog::lines() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return lines_;
}

std::size_t TraceLog::size() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return lines_.size();
}

std::string TraceLog::render() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    std::string out;
    for (const auto &line : lines_)
    {
        out += line;
        out += '\n';
    }
    return out;
}

} // namespace psds::runtime
