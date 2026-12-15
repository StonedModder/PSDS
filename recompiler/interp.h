/*
 * PSDS recompiler - guest CPU state and IR interpreter.
 * Copyright (C) 2026 BlackBearReloaded
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Executes decoded IR (ir.h) against the guest memory model (mem.h). Enough
 * of ARMv6K + Thumb to run hand-written test programs: data processing with
 * full flag semantics, multiply, all modelled load/store forms, ldm/stm,
 * branches with interworking, conditional execution (including Thumb IT
 * blocks), SWI (hook or halt), MRS/MSR and CLZ. Every failure mode (bad
 * memory access, undecoded instruction, coprocessor use) halts cleanly with a
 * structured reason instead of crashing.
 * C++17, no exceptions.
 */
#ifndef PSDS_RECOMPILER_INTERP_H
#define PSDS_RECOMPILER_INTERP_H

#include "ir.h"
#include "mem.h"
#include "trace.h"

#include <cstdint>

namespace psds {
namespace recomp {

enum class Halt : uint8_t
{
    None = 0,
    Running,     // run() stopped at the instruction budget
    Swi,         // svc with no hook (or hook declined)
    MemFault,    // guest access faulted
    Undefined,   // instruction not decodable in the covered set
    Unimplemented, // decoded but not modelled (coprocessor, SPSR writes)
};

const char* halt_name(Halt h);

struct RunResult
{
    Halt halt = Halt::None;
    uint32_t pc = 0;        // pc where execution stopped
    uint32_t swi_imm = 0;   // for Halt::Swi
    Fault fault = Fault::None; // for Halt::MemFault
    uint32_t fault_addr = 0;
    Op op = Op::Undefined;  // instruction that caused the halt
    uint64_t steps = 0;
};

struct Cpu
{
    uint32_t r[16] = {0};
    uint32_t cpsr = 0x10; // USR mode, ARM state

    static constexpr uint32_t CPSR_N = 0x80000000u;
    static constexpr uint32_t CPSR_Z = 0x40000000u;
    static constexpr uint32_t CPSR_C = 0x20000000u;
    static constexpr uint32_t CPSR_V = 0x10000000u;
    static constexpr uint32_t CPSR_T = 0x00000020u;

    bool flag_n() const { return (cpsr & CPSR_N) != 0; }
    bool flag_z() const { return (cpsr & CPSR_Z) != 0; }
    bool flag_c() const { return (cpsr & CPSR_C) != 0; }
    bool flag_v() const { return (cpsr & CPSR_V) != 0; }
    bool thumb() const { return (cpsr & CPSR_T) != 0; }
    void set_thumb(bool t) { cpsr = t ? (cpsr | CPSR_T) : (cpsr & ~CPSR_T); }

    void set_nzcv(bool n, bool z, bool c, bool v)
    {
        cpsr &= ~(CPSR_N | CPSR_Z | CPSR_C | CPSR_V);
        if (n)
            cpsr |= CPSR_N;
        if (z)
            cpsr |= CPSR_Z;
        if (c)
            cpsr |= CPSR_C;
        if (v)
            cpsr |= CPSR_V;
    }
};

// Condition check against CPSR flags.
bool cond_pass(Cond cond, const Cpu& cpu);

// SVC hook: return true to continue execution after the svc, false to halt
// with Halt::Swi.
typedef bool (*SvcHook)(void* ctx, Cpu& cpu, uint32_t imm);

// Coprocessor hook: called for Kind::Coproc instructions with the decoded
// Insn and the CPU state (see cp15.hpp's coproc_hook adapter for a CP15/VFP
// implementation). Return true when the instruction was handled; false keeps
// the default behaviour (clean halt with Halt::Unimplemented).
typedef bool (*CoprocHook)(void* ctx, const Insn& in, Cpu& cpu);

class Interpreter
{
public:
    Cpu cpu;
    GuestMemory mem;
    TraceLog trace;

    // Start state: pc = entry (bit 0 set = Thumb), sp in r13.
    void reset(uint32_t entry, uint32_t sp, bool thumb);

    void set_svc(SvcHook hook, void* ctx)
    {
        svc_hook_ = hook;
        svc_ctx_ = ctx;
    }

    // Optional coprocessor model (CP15/VFP). Without one, coprocessor
    // instructions halt cleanly as Unimplemented.
    void set_coproc(CoprocHook hook, void* ctx)
    {
        coproc_hook_ = hook;
        coproc_ctx_ = ctx;
    }

    // Execute exactly one instruction (or record a halt).
    void step();

    // Run until halt or `max_steps` instructions. Never blocks.
    RunResult run(uint64_t max_steps);

    const RunResult& halt_info() const { return halt_; }
    uint64_t steps() const { return steps_; }
    bool halted() const { return halt_.halt != Halt::None; }

private:
    RunResult halt_ = {};
    uint64_t steps_ = 0;
    SvcHook svc_hook_ = nullptr;
    void* svc_ctx_ = nullptr;
    CoprocHook coproc_hook_ = nullptr;
    void* coproc_ctx_ = nullptr;

    // Thumb IT block state.
    uint8_t it_cond_[4] = {0};
    uint8_t it_len_ = 0;
    uint8_t it_pos_ = 0;

    void set_halt(Halt h, const Insn& in, uint32_t pc);
    void execute(const Insn& in, uint32_t pc);
    void write_reg(unsigned rd, uint32_t value, bool interworking);
    uint32_t read_reg(unsigned rn, uint32_t pc, bool thumb, bool pipeline) const;
    void clear_it();
    bool branched_ = false;
};

} // namespace recomp
} // namespace psds

#endif // PSDS_RECOMPILER_INTERP_H
