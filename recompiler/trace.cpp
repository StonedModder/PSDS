/*
 * PSDS recompiler - trace output implementation.
 * Copyright (C) 2026 BlackBearReloaded
 * SPDX-License-Identifier: GPL-3.0-or-later
 * C++17, no exceptions.
 */
#include "trace.h"

#include "ir.h"

#include <cstdio>

namespace psds {
namespace recomp {

void TraceLog::record(const Insn& insn, uint32_t pc)
{
    if (!enabled_)
        return;
    char form[96];
    format_insn(insn, form, sizeof(form));
    char line[160];
    std::snprintf(line, sizeof(line), "%08x %c %08x %s\n", pc, insn.thumb ? 'T' : 'A',
                  insn.raw, form);
    text_ += line;
    ++count_;
}

void TraceLog::clear()
{
    text_.clear();
    count_ = 0;
}

} // namespace recomp
} // namespace psds
