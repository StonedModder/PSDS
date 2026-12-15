/*
 * PSDS recompiler - host tests for the x86-64 codegen backend (wiki C05-C11).
 * Copyright (C) 2026 BlackBearReloaded
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Proves, on the host, that the backend (recompiler/codegen.{hpp,cpp}) lowers
 * the typed IR to the SSA-ish LIR, emits working x86-64 and produces results
 * IDENTICAL to the IR interpreter:
 *
 *   1. LIR structure: basic blocks per guest instruction, SSA-ish values
 *      defined once, explicit moves (GetReg/SetReg/Move) at the block
 *      boundaries instead of phi nodes, resolved successors;
 *   2. emission: prologue/epilogue bytes, 16-byte stack alignment at every
 *      call site (SysV), caller-supplied buffer contract, measurement pass;
 *   3. W^X: the engine's code buffer is RX (checked in /proc/self/maps) and a
 *      manual RW-buffer + mprotect flow runs natively;
 *   4. JIT-vs-interpreter parity on all 37 guest programs from
 *      guest_programs.inc plus 15 new ones with loops and calls
 *      (guest_programs_jit.inc): halt reason, every register, CPSR, step
 *      count and the full instruction trace must match exactly;
 *   5. failure modes: memory faults, undefined instructions, coprocessor
 *      use, step budgets and SVC hooks all behave like the interpreter;
 *      an unresolved dynamic jump stops cleanly with a local report;
 *   6. the disassembly dump of the emitted bytes carries the guest trace
 *      lines so the debug server can compare paths.
 *
 * Build and run: make -C tests/recompiler -f Makefile.recompiler run
 * C++17, no exceptions.
 */
#include "codegen.hpp"
#include "decode.h"
#include "interp.h"
#include "ir.h"
#include "mem.h"
#include "trace.h"

#include <cstdio>
#include <cstring>
#include <string>
#include <sys/mman.h>
#include <unistd.h>

namespace
{
using namespace psds::recomp;

int failures = 0;
int checks = 0;
int tests = 0;
const char* current = "";

void begin(const char* name)
{
    current = name;
    ++tests;
}

void fail(const char* file, int line, const char* expr)
{
    ++failures;
    std::printf("FAIL %s (%s:%d): %s\n", current, file, line, expr);
}

void fail_value(const char* file, int line, const char* expr, unsigned long long got,
                unsigned long long want)
{
    ++failures;
    std::printf("FAIL %s (%s:%d): %s got 0x%llx want 0x%llx\n", current, file, line, expr,
                got, want);
}

#define CHECK(expr)                                                                                \
    do                                                                                             \
    {                                                                                              \
        ++checks;                                                                                  \
        if (!(expr))                                                                               \
            fail(__FILE__, __LINE__, #expr);                                                       \
    } while (false)

#define CHECK_EQ(got, want)                                                                        \
    do                                                                                             \
    {                                                                                              \
        ++checks;                                                                                  \
        const unsigned long long eq_got = (unsigned long long)(got);                               \
        const unsigned long long eq_want = (unsigned long long)(want);                              \
        if (eq_got != eq_want)                                                                     \
            fail_value(__FILE__, __LINE__, #got " == " #want, eq_got, eq_want);                    \
    } while (false)

// ---------------------------------------------------------------------------
// Shared setup: guest programs load at the 3DS code base, sp at the top of the
// application stack, heap preloaded with 10,20,...,80.
// ---------------------------------------------------------------------------
#include "guest_programs.inc"
#include "guest_programs_jit.inc"

const uint32_t CODE_BASE = 0x00100000u;
const uint32_t STACK_TOP = 0x08000000u;
const uint32_t HEAP = 0x08000000u;

void preload_heap(GuestMemory& mem)
{
    for (unsigned i = 0; i < 8; ++i)
        mem.write32(HEAP + 4u * i, 10u * (i + 1u));
}

void standard_regs(Cpu& cpu)
{
    cpu.r[1] = HEAP;
    cpu.r[2] = HEAP + 0x100u;
    cpu.r[3] = 0x11111111u;
    cpu.r[4] = 0x22222222u;
    cpu.r[5] = 0x33333333u;
    cpu.r[6] = 0x44444444u;
    cpu.r[7] = 0x55555555u;
}

bool swi_stop(void*, Cpu&, uint32_t) { return false; }

struct CountHook
{
    unsigned limit = 3;
    unsigned seen = 0;
};

bool swi_count(void* ctx, Cpu&, uint32_t)
{
    CountHook* h = static_cast<CountHook*>(ctx);
    ++h->seen;
    return h->seen < h->limit;
}

// Per-run hook state reset so both engines see identical hook behavior.
void count_reset(void* ctx)
{
    static_cast<CountHook*>(ctx)->seen = 0;
}

// Minimal coprocessor model stand-in (cp15/vfp adapters hook like this).
bool coproc_count(void* ctx, const Insn&, Cpu& cpu)
{
    ++*static_cast<unsigned*>(ctx);
    cpu.r[0] = 0x41069415u; // pretend it read the main ID register
    return true;
}

// ---------------------------------------------------------------------------
// JIT-vs-interpreter parity on one program.
// ---------------------------------------------------------------------------
void parity_one(const GuestProgramInfo& p, SvcHook hook = swi_stop, void* hook_ctx = nullptr,
                uint64_t budget = 100000, void (*hook_reset)(void*) = nullptr)
{
    if (hook_reset != nullptr)
        hook_reset(hook_ctx);
    Interpreter in;
    CHECK(in.mem.load(CODE_BASE, p.code, p.size) == Fault::None);
    in.reset(CODE_BASE, STACK_TOP, p.thumb);
    standard_regs(in.cpu);
    preload_heap(in.mem);
    in.set_svc(hook, hook_ctx);
    in.trace.enable(true);
    const RunResult ri = in.run(budget);

    GuestMemory mem;
    CHECK(mem.load(CODE_BASE, p.code, p.size) == Fault::None);
    preload_heap(mem);
    JitEngine jit;
    if (!jit.compile(mem, CODE_BASE, p.size, CODE_BASE, p.thumb))
    {
        fail(__FILE__, __LINE__, jit.error().c_str());
        return;
    }
    jit.reset(CODE_BASE, STACK_TOP, p.thumb);
    standard_regs(jit.state().cpu);
    if (hook_reset != nullptr)
        hook_reset(hook_ctx);
    jit.set_svc(hook, hook_ctx);
    jit.trace.enable(true);
    const JitRunResult rj = jit.run(budget);

    CHECK(ri.halt == rj.run.halt);
    CHECK_EQ(ri.steps, rj.run.steps);
    CHECK_EQ(ri.pc, rj.run.pc);
    CHECK_EQ(ri.swi_imm, rj.run.swi_imm);
    CHECK(ri.fault == rj.run.fault);
    CHECK_EQ(ri.fault_addr, rj.run.fault_addr);
    CHECK(ri.op == rj.run.op);
    CHECK(!rj.unresolved);
    for (unsigned r = 0; r < 16; ++r)
        CHECK_EQ(in.cpu.r[r], jit.state().cpu.r[r]);
    CHECK_EQ(in.cpu.cpsr, jit.state().cpu.cpsr);
    CHECK(in.trace.text() == jit.trace.text());
}

// Run one program on both engines with a custom initial register file.
struct InitReg
{
    unsigned reg;
    uint32_t value;
};

struct RunPair
{
    RunResult interp;
    RunResult jit;
    Cpu interp_cpu;
    Cpu jit_cpu;
    bool compile_ok = false;
};

RunPair run_pair(const GuestProgramInfo& p, const InitReg* init, unsigned n_init,
                 SvcHook hook = swi_stop, void* hook_ctx = nullptr, uint64_t budget = 100000,
                 void (*hook_reset)(void*) = nullptr)
{
    RunPair out;
    if (hook_reset != nullptr)
        hook_reset(hook_ctx);
    Interpreter in;
    in.mem.load(CODE_BASE, p.code, p.size);
    in.reset(CODE_BASE, STACK_TOP, p.thumb);
    preload_heap(in.mem);
    for (unsigned i = 0; i < n_init; ++i)
        in.cpu.r[init[i].reg] = init[i].value;
    in.set_svc(hook, hook_ctx);
    out.interp = in.run(budget);
    out.interp_cpu = in.cpu;

    GuestMemory mem;
    mem.load(CODE_BASE, p.code, p.size);
    preload_heap(mem);
    JitEngine jit;
    if (!jit.compile(mem, CODE_BASE, p.size, CODE_BASE, p.thumb))
        return out;
    out.compile_ok = true;
    jit.reset(CODE_BASE, STACK_TOP, p.thumb);
    for (unsigned i = 0; i < n_init; ++i)
        jit.state().cpu.r[init[i].reg] = init[i].value;
    if (hook_reset != nullptr)
        hook_reset(hook_ctx);
    jit.set_svc(hook, hook_ctx);
    const JitRunResult rj = jit.run(budget);
    out.jit = rj.run;
    out.jit_cpu = jit.state().cpu;
    return out;
}

void expect_prog(const char* name, const InitReg* init, unsigned n_init,
                 const InitReg* expect, unsigned n_expect)
{
    const GuestProgramInfo* p = nullptr;
    for (unsigned i = 0; i < kJitGuestProgramCount; ++i)
        if (std::strcmp(kJitGuestPrograms[i].name, name) == 0)
            p = &kJitGuestPrograms[i];
    if (p == nullptr)
    {
        fail(__FILE__, __LINE__, name);
        return;
    }
    const RunPair rp = run_pair(*p, init, n_init);
    CHECK(rp.compile_ok);
    CHECK(rp.interp.halt == rp.jit.halt);
    CHECK_EQ(rp.interp.steps, rp.jit.steps);
    for (unsigned i = 0; i < n_expect; ++i)
        CHECK_EQ(rp.jit_cpu.r[expect[i].reg], expect[i].value);
}

// ---------------------------------------------------------------------------
// 1. LIR structure.
// ---------------------------------------------------------------------------
const GuestProgramInfo* find_prog(const char* name)
{
    for (unsigned i = 0; i < kGuestProgramCount; ++i)
        if (std::strcmp(kGuestPrograms[i].name, name) == 0)
            return &kGuestPrograms[i];
    for (unsigned i = 0; i < kJitGuestProgramCount; ++i)
        if (std::strcmp(kJitGuestPrograms[i].name, name) == 0)
            return &kJitGuestPrograms[i];
    return nullptr;
}

void test_lir_structure()
{
    begin("lir: blocks, SSA-ish values, explicit moves, no phis");
    const GuestProgramInfo* p = find_prog("sum_loop");
    GuestMemory mem;
    mem.load(CODE_BASE, p->code, p->size);
    Codegen cg;
    CHECK(cg.lower(mem, CODE_BASE, p->size, CODE_BASE, p->thumb));
    CHECK_EQ(cg.insns().size(), 8u);
    CHECK_EQ(cg.blocks().size(), 8u);
    CHECK(cg.entry_block() != kNoBlock);

    unsigned moves = 0;
    unsigned vals_defined_twice = 0;
    for (size_t b = 0; b < cg.blocks().size(); ++b)
    {
        const LirBlock& blk = cg.blocks()[b];
        CHECK(!blk.insts.empty());
        CHECK(blk.insts[0].op == LirOp::Enter);
        bool defined[kValueSlots] = {false};
        for (size_t k = 0; k < blk.insts.size(); ++k)
        {
            const LirInst& li = blk.insts[k];
            if (li.op == LirOp::Move || li.op == LirOp::GetReg || li.op == LirOp::SetReg)
                ++moves;
            if (li.dst != kNoVal)
            {
                if (li.dst < kValueSlots && defined[li.dst])
                    ++vals_defined_twice;
                if (li.dst < kValueSlots)
                    defined[li.dst] = true;
            }
            if (li.dst2 != kNoVal && li.dst2 < kValueSlots)
            {
                if (defined[li.dst2])
                    ++vals_defined_twice;
                defined[li.dst2] = true;
            }
        }
        if (blk.term.kind == LirTermKind::Goto || blk.term.kind == LirTermKind::CondJump)
            CHECK(blk.term.target != kNoBlock || blk.term.target_pc != 0);
    }
    // Values are defined once per block (SSA-ish) and data flow crosses
    // blocks through explicit moves - there is no phi construct at all.
    CHECK_EQ(vals_defined_twice, 0u);
    CHECK(moves > 8);
    CHECK(cg.stats().lir_insts > 20);
}

void test_lir_op_coverage()
{
    begin("lir: every interpreter op class lowers (coverage)");
    GuestMemory mem;
    mem.load(CODE_BASE, kJitGuestPrograms[0].code, kJitGuestPrograms[0].size);
    bool seen[64] = {false};
    for (unsigned pi = 0; pi < kGuestProgramCount + kJitGuestProgramCount; ++pi)
    {
        const GuestProgramInfo& p =
            pi < kGuestProgramCount ? kGuestPrograms[pi] : kJitGuestPrograms[pi - kGuestProgramCount];
        GuestMemory m;
        m.load(CODE_BASE, p.code, p.size);
        Codegen cg;
        if (!cg.lower(m, CODE_BASE, p.size, CODE_BASE, p.thumb))
        {
            fail(__FILE__, __LINE__, cg.error().c_str());
            continue;
        }
        for (size_t b = 0; b < cg.blocks().size(); ++b)
        {
            const LirBlock& blk = cg.blocks()[b];
            for (size_t k = 0; k < blk.insts.size(); ++k)
                seen[(unsigned)cg.blocks()[b].insts[k].op] = true;
            if (blk.term.kind == LirTermKind::CondJump)
                seen[(unsigned)LirOp::CondJump] = true;
            if (blk.term.kind == LirTermKind::JumpIndirect)
                seen[(unsigned)LirOp::JumpIndirect] = true;
            if (blk.term.kind == LirTermKind::Exit)
                seen[(unsigned)LirOp::Exit] = true;
        }
    }
    // data processing, multiply, loads/stores, branches, calls, flags
    CHECK(seen[(unsigned)LirOp::Add]);
    CHECK(seen[(unsigned)LirOp::Sub]);
    CHECK(seen[(unsigned)LirOp::And]);
    CHECK(seen[(unsigned)LirOp::Or]);
    CHECK(seen[(unsigned)LirOp::Eor]);
    CHECK(seen[(unsigned)LirOp::Bic]);
    CHECK(seen[(unsigned)LirOp::Orn]);
    CHECK(seen[(unsigned)LirOp::Not]);
    CHECK(seen[(unsigned)LirOp::Lsl]);
    CHECK(seen[(unsigned)LirOp::Lsr]);
    CHECK(seen[(unsigned)LirOp::Asr]);
    CHECK(seen[(unsigned)LirOp::Ror]);
    CHECK(seen[(unsigned)LirOp::Shifter]);  // register-specified shift
    CHECK(seen[(unsigned)LirOp::Mul]);
    CHECK(seen[(unsigned)LirOp::Mla]);
    CHECK(seen[(unsigned)LirOp::Mls]);
    CHECK(seen[(unsigned)LirOp::UMull]);
    CHECK(seen[(unsigned)LirOp::SMull]);
    CHECK(seen[(unsigned)LirOp::UMlal]);
    CHECK(seen[(unsigned)LirOp::SMlal]);
    CHECK(seen[(unsigned)LirOp::Clz]);
    CHECK(seen[(unsigned)LirOp::AddFlags]);
    CHECK(seen[(unsigned)LirOp::SubFlags]);
    CHECK(seen[(unsigned)LirOp::MakeFlags]);
    CHECK(seen[(unsigned)LirOp::Load]);
    CHECK(seen[(unsigned)LirOp::Store]);
    CHECK(seen[(unsigned)LirOp::Swi]);
    CHECK(seen[(unsigned)LirOp::SetItState]);
    CHECK(seen[(unsigned)LirOp::ClearIt]);
    CHECK(seen[(unsigned)LirOp::SetThumb]);
    CHECK(seen[(unsigned)LirOp::SetPc]);
    CHECK(seen[(unsigned)LirOp::CondJump]); // cbz/cbnz
    CHECK(seen[(unsigned)LirOp::JumpIndirect]); // bx/blx reg, loads to pc
}

// ---------------------------------------------------------------------------
// 2. Emission: frame, SysV alignment, caller-supplied buffer.
// ---------------------------------------------------------------------------
void test_emit_frame_and_abi()
{
    begin("emit: prologue/epilogue bytes and SysV call alignment");
    const GuestProgramInfo* p = find_prog("sum_loop");
    GuestMemory mem;
    mem.load(CODE_BASE, p->code, p->size);
    Codegen cg;
    CHECK(cg.lower(mem, CODE_BASE, p->size, CODE_BASE, p->thumb));
    const size_t need = cg.emit(nullptr, 0);
    CHECK(need > 100);
    CHECK_EQ(cg.emit(nullptr, 0), need); // measurement is repeatable

    std::vector<uint8_t> buf(need + 16, 0);
    CHECK_EQ(cg.emit(buf.data(), buf.size()), need);
    // Prologue: push rbp; mov rbp, rsp; ... and a ret at the very end.
    CHECK_EQ(buf[0], 0x55u);
    CHECK_EQ(buf[need - 1], 0xC3u);
    // Every call site saw a 16-byte-aligned stack (SysV requirement).
    CHECK(cg.call_sites() > 0);
    CHECK_EQ(cg.misaligned_calls(), 0u);

    begin("emit: undersized caller buffer fails cleanly");
    std::vector<uint8_t> small(need - 1, 0);
    CHECK_EQ(cg.emit(small.data(), small.size()), 0u);
    CHECK(!cg.error().empty());
}

void test_wx_buffer()
{
    begin("wx: engine buffer is RX after compile (W^X)");
    const GuestProgramInfo* p = find_prog("trace_prog");
    GuestMemory mem;
    mem.load(CODE_BASE, p->code, p->size);
    JitEngine jit;
    CHECK(jit.compile(mem, CODE_BASE, p->size, CODE_BASE, p->thumb));
    const uintptr_t lo = (uintptr_t)jit.code_ptr();
    const uintptr_t hi = lo + jit.code_cap();
    FILE* f = std::fopen("/proc/self/maps", "r");
    CHECK(f != nullptr);
    bool found = false;
    char line[512];
    while (f != nullptr && std::fgets(line, sizeof line, f))
    {
        unsigned long a = 0, b = 0;
        char perms[8] = {0};
        if (std::sscanf(line, "%lx-%lx %7s", &a, &b, perms) == 3 && (uintptr_t)a <= lo &&
            hi <= (uintptr_t)b)
        {
            found = true;
            CHECK(std::strcmp(perms, "r-xp") == 0);
            break;
        }
    }
    if (f != nullptr)
        std::fclose(f);
    CHECK(found);
}

void test_caller_supplied_buffer_run()
{
    begin("harness: manual RW buffer + mprotect(RX) runs natively");
    const GuestProgramInfo* p = find_prog("sum_loop");
    GuestMemory mem;
    mem.load(CODE_BASE, p->code, p->size);
    Codegen cg;
    CHECK(cg.lower(mem, CODE_BASE, p->size, CODE_BASE, p->thumb));
    const size_t need = cg.emit(nullptr, 0);
    const size_t page = (size_t)sysconf(_SC_PAGESIZE);
    const size_t cap = ((need + page - 1) / page) * page;
    void* buf = mmap(nullptr, cap, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    CHECK(buf != MAP_FAILED);
    CHECK_EQ(cg.emit((uint8_t*)buf, cap), need);
    CHECK_EQ(mprotect(buf, cap, PROT_READ | PROT_EXEC), 0); // flip to RX

    JitState st;
    st.mem = &mem;
    st.insns = cg.insns().data();
    st.insn_pcs = cg.insn_pcs().data();
    JitDispatch dispatch;
    std::vector<uint32_t> pcs = cg.dispatch_pcs();
    std::vector<uint32_t> offs = cg.dispatch_offs();
    std::vector<uint32_t> modes = cg.dispatch_modes();
    dispatch.code = (const uint8_t*)buf;
    dispatch.guest_pcs = pcs.data();
    dispatch.host_offs = offs.data();
    dispatch.modes = modes.data();
    dispatch.count = (uint32_t)pcs.size();
    st.dispatch = &dispatch;
    st.cpu.r[13] = STACK_TOP;
    st.cpu.r[15] = CODE_BASE;
    st.cpu.set_thumb(true);
    TraceLog trace;
    st.trace = &trace;

    JitEntryFn fn = nullptr;
    std::memcpy(&fn, &buf, sizeof fn);
    fn(&st);
    CHECK(st.halt.halt == Halt::Swi);
    CHECK_EQ(st.cpu.r[0], 55u);
    CHECK_EQ(st.cpu.r[1], 11u);
    CHECK_EQ(st.cpu.r[15], CODE_BASE + 0xEu);
    munmap(buf, cap);
}

// ---------------------------------------------------------------------------
// 4. JIT-vs-interpreter parity on every guest program.
// ---------------------------------------------------------------------------
void test_parity_all_programs()
{
    for (unsigned i = 0; i < kGuestProgramCount; ++i)
    {
        char name[128];
        std::snprintf(name, sizeof name, "parity: %s (37-program set)", kGuestPrograms[i].name);
        begin(name);
        parity_one(kGuestPrograms[i]);
    }
    for (unsigned i = 0; i < kJitGuestProgramCount; ++i)
    {
        char name[128];
        std::snprintf(name, sizeof name, "parity: %s (15 new loop/call programs)",
                      kJitGuestPrograms[i].name);
        begin(name);
        parity_one(kJitGuestPrograms[i]);
    }
}

// ---------------------------------------------------------------------------
// Expected results for the 15 new programs (on the JIT itself).
// ---------------------------------------------------------------------------
void test_expected_new_programs()
{
    begin("expected: jit_sum_nested r0 = 35");
    {
        const InitReg exp[1] = {{0, 35u}};
        expect_prog("jit_sum_nested", nullptr, 0, exp, 1);
    }
    begin("expected: jit_call_chain r0 = 20");
    {
        const InitReg exp[1] = {{0, 20u}};
        expect_prog("jit_call_chain", nullptr, 0, exp, 1);
    }
    begin("expected: jit_rec_tri r0 = 21");
    {
        const InitReg exp[1] = {{0, 21u}};
        expect_prog("jit_rec_tri", nullptr, 0, exp, 1);
    }
    begin("expected: jit_loop_mem r0 = 6");
    {
        const InitReg init[1] = {{1, HEAP}};
        const InitReg exp[1] = {{0, 6u}};
        expect_prog("jit_loop_mem", init, 1, exp, 1);
    }
    begin("expected: jit_call_in_loop r4 = 55, r0 = 25");
    {
        const InitReg exp[2] = {{4, 55u}, {0, 25u}};
        expect_prog("jit_call_in_loop", nullptr, 0, exp, 2);
    }
    begin("expected: jit_shift_loop reg-shift + flag chain");
    {
        // The loop sums 2+4+8+16 = 30 and adds -1 << 30; the tail then runs a
        // mvn/orn/tst/teq/adc/sbc chain (loop sum is parked in r5).
        const InitReg exp[6] = {{0, 1u},
                                {2, 3u},
                                {3, 1u},
                                {5, 0xC000001Eu},
                                {6, 0xC0000000u},
                                {7, 0xFFFFFFFFu}};
        expect_prog("jit_shift_loop", nullptr, 0, exp, 6);
    }
    begin("expected: jit_arm_call_thumb r0 = 6, r2 = 0xFFFFFFFF");
    {
        const InitReg exp[2] = {{0, 6u}, {2, 0xFFFFFFFFu}};
        expect_prog("jit_arm_call_thumb", nullptr, 0, exp, 2);
    }
    begin("expected: jit_it_loop r0 = 15 (IT predication per iteration)");
    {
        const InitReg exp[1] = {{0, 15u}};
        expect_prog("jit_it_loop", nullptr, 0, exp, 1);
    }
    begin("expected: jit_fact_rec r0 = 720");
    {
        const InitReg exp[1] = {{0, 720u}};
        expect_prog("jit_fact_rec", nullptr, 0, exp, 1);
    }
    begin("expected: jit_long_mul smlal/umlal accumulation");
    {
        const InitReg exp[4] = {{4, 0xFFFFFFF2u}, {5, 0xFFFFFFFFu}, {2, 14u}, {3, 0u}};
        expect_prog("jit_long_mul", nullptr, 0, exp, 4);
    }
    begin("expected: jit_cbz_mix r0 = 37");
    {
        const InitReg exp[1] = {{0, 37u}};
        expect_prog("jit_cbz_mix", nullptr, 0, exp, 1);
    }
    begin("expected: jit_svc_loop r0 = 3 with a 3-svc hook");
    {
        const GuestProgramInfo* p = find_prog("jit_svc_loop");
        CountHook h;
        h.limit = 3;
        const InitReg exp[1] = {{0, 3u}};
        const RunPair rp = run_pair(*p, nullptr, 0, swi_count, &h, 100000, count_reset);
        CHECK(rp.compile_ok);
        CHECK(rp.interp.halt == Halt::Swi);
        CHECK(rp.jit.halt == Halt::Swi);
        CHECK_EQ(h.seen, 3u);
        CHECK_EQ(rp.jit_cpu.r[0], exp[0].value);
        CHECK_EQ(rp.jit_cpu.r[0], rp.interp_cpu.r[0]);
    }
    begin("expected: jit_memcpy_fn r0 = 120 (calls + memory)");
    {
        const GuestProgramInfo* p = find_prog("jit_memcpy_fn");
        // src = HEAP (10,20,30 via the standard preload), dst = HEAP+64.
        const InitReg init[2] = {{0, HEAP}, {1, HEAP + 64u}};
        const InitReg exp[1] = {{0, 120u}};
        const RunPair rp = run_pair(*p, init, 2);
        CHECK(rp.compile_ok);
        CHECK_EQ(rp.jit_cpu.r[0], 120u);
        CHECK_EQ(rp.jit_cpu.r[0], rp.interp_cpu.r[0]);
        (void)exp;
    }
    begin("expected: jit_wide_loop r0 = 2200, r3 = 1000");
    {
        const InitReg init[1] = {{1, HEAP}};
        const InitReg exp[2] = {{0, 2200u}, {3, 1000u}};
        expect_prog("jit_wide_loop", init, 1, exp, 2);
    }
    begin("expected: jit_mutual_rec r0 = 1 (pop {pc} return chain)");
    {
        const InitReg exp[1] = {{0, 1u}};
        expect_prog("jit_mutual_rec", nullptr, 0, exp, 1);
    }
}

// ---------------------------------------------------------------------------
// 5. Failure modes: identical halt records; unresolved jumps stop cleanly.
// ---------------------------------------------------------------------------
void test_fault_and_limit_parity()
{
    begin("parity: load through the null guard (MemFault Unmapped)");
    {
        const GuestProgramInfo* p = find_prog("fault_prog");
        const InitReg init[1] = {{1, 0u}};
        const RunPair rp = run_pair(*p, init, 1);
        CHECK(rp.compile_ok);
        CHECK(rp.interp.halt == Halt::MemFault);
        CHECK(rp.jit.halt == Halt::MemFault);
        CHECK(rp.jit.fault == Fault::Unmapped);
        CHECK_EQ(rp.jit.fault_addr, 0u);
        CHECK_EQ(rp.jit.pc, CODE_BASE);
        CHECK_EQ(rp.jit.steps, rp.interp.steps);
    }
    begin("parity: unaligned load (MemFault Misaligned)");
    {
        const GuestProgramInfo* p = find_prog("fault_prog");
        const InitReg init[1] = {{1, HEAP + 2u}};
        const RunPair rp = run_pair(*p, init, 1);
        CHECK(rp.compile_ok);
        CHECK(rp.jit.halt == Halt::MemFault);
        CHECK(rp.jit.fault == Fault::Misaligned);
        CHECK_EQ(rp.jit.fault_addr, HEAP + 2u);
    }
    begin("parity: undecoded instruction halts like the interpreter");
    {
        const uint16_t code[2] = {0xB672u, 0xDF00u}; // cpsie i (unmodelled), svc
        Interpreter in;
        in.mem.load(CODE_BASE, code, sizeof code);
        in.reset(CODE_BASE, STACK_TOP, true);
        const RunResult ri = in.run(10);

        GuestMemory mem;
        mem.load(CODE_BASE, code, sizeof code);
        JitEngine jit;
        CHECK(jit.compile(mem, CODE_BASE, sizeof code, CODE_BASE, true));
        jit.reset(CODE_BASE, STACK_TOP, true);
        const JitRunResult rj = jit.run(10);
        CHECK(ri.halt == Halt::Undefined);
        CHECK(rj.run.halt == Halt::Undefined);
        CHECK_EQ(rj.run.pc, CODE_BASE);
        CHECK_EQ(rj.run.steps, ri.steps);
        CHECK_EQ(jit.state().cpu.r[15], CODE_BASE); // pc not advanced
    }
    begin("parity: coprocessor use halts as unimplemented (not jittable)");
    {
        const uint32_t code[2] = {0xEE110F10u, 0xEF000000u}; // mrc p15, ...; svc
        Interpreter in;
        in.mem.load(CODE_BASE, code, sizeof code);
        in.reset(CODE_BASE, STACK_TOP, false);
        const RunResult ri = in.run(10);

        GuestMemory mem;
        mem.load(CODE_BASE, code, sizeof code);
        JitEngine jit;
        CHECK(jit.compile(mem, CODE_BASE, sizeof code, CODE_BASE, false));
        jit.reset(CODE_BASE, STACK_TOP, false);
        const JitRunResult rj = jit.run(10);
        CHECK(ri.halt == Halt::Unimplemented);
        CHECK(rj.run.halt == Halt::Unimplemented);
        CHECK(rj.run.op == Op::Mrc);
        CHECK_EQ(rj.run.pc, CODE_BASE);
        CHECK_EQ(jit.state().cpu.r[15], CODE_BASE + 4u); // advanced, like the interpreter
    }
    begin("parity: step budget stops a non-terminating loop");
    {
        const uint16_t code[1] = {0xE7FEu}; // b .
        Interpreter in;
        in.mem.load(CODE_BASE, code, sizeof code);
        in.reset(CODE_BASE, STACK_TOP, true);
        const RunResult ri = in.run(50);

        GuestMemory mem;
        mem.load(CODE_BASE, code, sizeof code);
        JitEngine jit;
        CHECK(jit.compile(mem, CODE_BASE, sizeof code, CODE_BASE, true));
        jit.reset(CODE_BASE, STACK_TOP, true);
        const JitRunResult rj = jit.run(50);
        CHECK(ri.halt == Halt::Running);
        CHECK(rj.run.halt == Halt::Running);
        CHECK_EQ(rj.run.steps, 50u);
        CHECK_EQ(jit.state().steps, 50u);
        CHECK_EQ(rj.run.steps, ri.steps);
    }
    begin("parity: SVC hook continues or stops identically");
    {
        const GuestProgramInfo* p = find_prog("jit_svc_loop");
        CountHook h1;
        h1.limit = 2; // continue twice, stop on the third svc
        const RunPair rp = run_pair(*p, nullptr, 0, swi_count, &h1, 100000, count_reset);
        CHECK(rp.compile_ok);
        CHECK(rp.interp.halt == Halt::Swi);
        CHECK(rp.jit.halt == Halt::Swi);
        CHECK_EQ(rp.jit.steps, rp.interp.steps);
        CHECK_EQ(rp.jit_cpu.r[0], rp.interp_cpu.r[0]);
    }
    begin("parity: coprocessor hook executes as a callout (cp15/vfp path)");
    {
        const uint32_t code[2] = {0xEE110F10u, 0xEF000000u}; // mrc p15, ...; svc
        unsigned n1 = 0, n2 = 0;
        Interpreter in;
        in.mem.load(CODE_BASE, code, sizeof code);
        in.reset(CODE_BASE, STACK_TOP, false);
        in.set_coproc(coproc_count, &n1);
        const RunResult ri = in.run(10);

        GuestMemory mem;
        mem.load(CODE_BASE, code, sizeof code);
        JitEngine jit;
        CHECK(jit.compile(mem, CODE_BASE, sizeof code, CODE_BASE, false));
        jit.reset(CODE_BASE, STACK_TOP, false);
        jit.set_coproc(coproc_count, &n2);
        const JitRunResult rj = jit.run(10);
        CHECK(ri.halt == Halt::Swi);
        CHECK(rj.run.halt == Halt::Swi);
        CHECK_EQ(n1, 1u);
        CHECK_EQ(n2, 1u);
        CHECK_EQ(rj.run.steps, ri.steps);
        CHECK_EQ(jit.state().cpu.r[0], in.cpu.r[0]);
        CHECK_EQ(jit.state().cpu.r[0], 0x41069415u);
    }
    begin("unresolved: dynamic jump outside the compiled blocks stops cleanly");
    {
        const uint16_t code[2] = {0x4708u, 0xDF00u}; // bx r1; svc
        GuestMemory mem;
        mem.load(CODE_BASE, code, sizeof code);
        JitEngine jit;
        CHECK(jit.compile(mem, CODE_BASE, sizeof code, CODE_BASE, true));
        jit.reset(CODE_BASE, STACK_TOP, true);
        jit.state().cpu.r[1] = 0x12345678u;
        const JitRunResult rj = jit.run(10);
        CHECK(rj.unresolved);
        CHECK_EQ(rj.unresolved_pc, 0x12345678u);
        CHECK_EQ(rj.run.steps, 1u); // stopped at the jump, no guessed result
    }
}

// ---------------------------------------------------------------------------
// 6. Disassembly dump of the emitted bytes (debug server path compare).
// ---------------------------------------------------------------------------
void test_disassembly_dump()
{
    begin("dump: emitted bytes with guest trace lines for path compare");
    const GuestProgramInfo* p = find_prog("trace_prog");
    GuestMemory mem;
    mem.load(CODE_BASE, p->code, p->size);
    JitEngine jit;
    CHECK(jit.compile(mem, CODE_BASE, p->size, CODE_BASE, p->thumb));
    jit.reset(CODE_BASE, STACK_TOP, p->thumb);
    jit.trace.enable(true);
    const JitRunResult rj = jit.run(100);
    CHECK(rj.run.halt == Halt::Swi);

    const std::string dump = jit.dump();
    CHECK(!dump.empty());
    CHECK(dump.find("; psds x86-64 jit disassembly dump") == 0);
    CHECK(dump.find("push rbp") != std::string::npos);
    CHECK(dump.find("ret") != std::string::npos);
    CHECK(dump.find("call rax") != std::string::npos);

    // Every executed guest trace line must appear in the dump, so the debug
    // server can compare host paths against a guest trace line by line.
    std::string trace = jit.trace.text();
    size_t pos = 0;
    unsigned lines = 0;
    while (pos < trace.size())
    {
        const size_t nl = trace.find('\n', pos);
        const std::string line = trace.substr(pos, nl - pos);
        if (!line.empty())
        {
            ++lines;
            CHECK(dump.find(line) != std::string::npos);
        }
        if (nl == std::string::npos)
            break;
        pos = nl + 1;
    }
    CHECK_EQ(lines, 4u);

    // The host offsets recorded in the dump are monotonic and cover the
    // buffer; the recorded bytes tile [0, code_size) exactly.
    unsigned covered = 0;
    unsigned prev = 0;
    bool monotonic = true;
    pos = 0;
    while ((pos = dump.find('\n', pos)) != std::string::npos)
    {
        const size_t start = pos + 1;
        unsigned off = 0;
        if (std::sscanf(dump.c_str() + start, "%x", &off) == 1 && dump[start] != ';')
        {
            if (off < prev)
                monotonic = false;
            prev = off;
            // count the bytes of the line (up to 8 hex pairs)
            const std::string line = dump.substr(start, dump.find('\n', start) - start);
            unsigned nbytes = 0;
            for (size_t i = 10; i + 2 <= line.size() && i < 10 + 45; i += 3)
            {
                if (line[i] == ' ')
                    break;
                ++nbytes;
            }
            covered += nbytes;
        }
        pos = start;
    }
    CHECK(monotonic);
    CHECK_EQ(covered, jit.codegen().code_size());

    begin("dump: dispatch table covers every guest instruction");
    const Codegen& cg = jit.codegen();
    CHECK_EQ(cg.dispatch_pcs().size(), cg.insns().size());
    for (unsigned i = 0; i < cg.dispatch_pcs().size(); ++i)
        CHECK(cg.dispatch_offs()[i] < cg.code_size());
}

} // namespace

int main()
{
    test_lir_structure();
    test_lir_op_coverage();
    test_emit_frame_and_abi();
    test_wx_buffer();
    test_caller_supplied_buffer_run();
    test_parity_all_programs();
    test_expected_new_programs();
    test_fault_and_limit_parity();
    test_disassembly_dump();

    std::printf("\ncodegen tests: %d tests, %d checks, %d failures\n", tests, checks,
                failures);
    std::printf("guest programs compared: %u (37 + 15)\n",
                kGuestProgramCount + kJitGuestProgramCount);
    return failures == 0 ? 0 : 1;
}
