/*
 * PSDS recompiler - IR lowering and x86-64 code generation implementation.
 * Copyright (C) 2026 BlackBearReloaded
 * SPDX-License-Identifier: GPL-3.0-or-later
 * C++17, no exceptions.
 */
#include "codegen.hpp"

#include "decode.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sys/mman.h>
#include <unistd.h>

namespace psds {
namespace recomp {

const char* lir_op_name(LirOp op)
{
    switch (op)
    {
    case LirOp::Const: return "const";
    case LirOp::Move: return "move";
    case LirOp::GetReg: return "getreg";
    case LirOp::SetReg: return "setreg";
    case LirOp::GetCpsr: return "getcpsr";
    case LirOp::GetCarry: return "getcarry";
    case LirOp::GetOverflow: return "getoverflow";
    case LirOp::SetNzcv: return "setnzcv";
    case LirOp::Add: return "add";
    case LirOp::Sub: return "sub";
    case LirOp::And: return "and";
    case LirOp::Or: return "or";
    case LirOp::Eor: return "eor";
    case LirOp::Bic: return "bic";
    case LirOp::Orn: return "orn";
    case LirOp::Not: return "not";
    case LirOp::Neg: return "neg";
    case LirOp::Lsl: return "lsl";
    case LirOp::Lsr: return "lsr";
    case LirOp::Asr: return "asr";
    case LirOp::Ror: return "ror";
    case LirOp::Shifter: return "shifter";
    case LirOp::Mul: return "mul";
    case LirOp::Mla: return "mla";
    case LirOp::Mls: return "mls";
    case LirOp::UMull: return "umull";
    case LirOp::SMull: return "smull";
    case LirOp::UMlal: return "umlal";
    case LirOp::SMlal: return "smlal";
    case LirOp::Clz: return "clz";
    case LirOp::AddFlags: return "addflags";
    case LirOp::SubFlags: return "subflags";
    case LirOp::MakeFlags: return "makeflags";
    case LirOp::IsZero: return "iszero";
    case LirOp::Load: return "load";
    case LirOp::Store: return "store";
    case LirOp::Swi: return "swi";
    case LirOp::Enter: return "enter";
    case LirOp::SetItState: return "setitstate";
    case LirOp::ClearIt: return "clearit";
    case LirOp::SetThumb: return "setthumb";
    case LirOp::SetPc: return "setpc";
    case LirOp::JumpIndirect: return "jumpindirect";
    case LirOp::Exit: return "exit";
    case LirOp::Goto: return "goto";
    case LirOp::CondJump: return "condjump";
    case LirOp::Nop: return "nop";
    }
    return "?";
}

namespace
{

// ---------------------------------------------------------------------------
// Runtime helpers called from emitted code. Nothing here allocates (the
// optional trace log records exactly like the interpreter's).
// ---------------------------------------------------------------------------

void halt_set(JitState* s, Halt h, Op op, uint32_t pc)
{
    if (s->halt.halt != Halt::None)
        return;
    s->halt.halt = h;
    s->halt.pc = pc;
    s->halt.op = op;
    s->halt.steps = s->steps;
}

// Per-instruction preamble: Thumb IT patch + trace record + step count +
// pre-condition halts + condition evaluation. Mirrors Interpreter::step()
// exactly. Returns 0 = execute body, 1 = skip body, 2 = exit now.
extern "C" uint8_t jit_enter(JitState* s, uint32_t insn_id)
{
    const uint32_t pc = s->insn_pcs[insn_id];
    // Interpreter invariant: r15 == pc at every step boundary.
    s->cur_pc = pc;
    s->cpu.r[15] = pc;
    if (s->halt.halt != Halt::None || s->steps >= s->step_limit)
        return 2;

    Insn in = s->insns[insn_id]; // copy: the IT patch mutates cond/s
    if (s->it_len != 0 && in.op != Op::It)
    {
        in.cond = (Cond)s->it_cond[s->it_pos];
        if (in.size == 2 && in.op != Op::Cmp && in.op != Op::Cmn && in.op != Op::Tst &&
            in.op != Op::Teq)
            in.s = false;
        ++s->it_pos;
        if (s->it_pos >= s->it_len)
            s->it_len = 0;
    }
    if (s->trace != nullptr)
        s->trace->record(in, pc);
    ++s->steps;

    if (in.op == Op::Undefined)
    {
        halt_set(s, Halt::Undefined, in.op, pc);
        return 2;
    }
    if (in.kind == Kind::Coproc)
    {
        // Decoded for tracing. With a coprocessor hook attached (cp15/vfp via
        // coproc_hook) and the condition passing, the instruction executes as
        // a callout; otherwise it halts cleanly - mirroring interp.cpp.
        if (s->coproc_hook != nullptr && cond_pass(in.cond, s->cpu) &&
            s->coproc_hook(s->coproc_ctx, in, s->cpu))
        {
            s->cpu.r[15] = pc + in.size;
            return 1;
        }
        halt_set(s, Halt::Unimplemented, in.op, pc);
        s->cpu.r[15] = pc + in.size;
        return 2;
    }
    s->eff_s = in.s ? 1u : 0u;
    return cond_pass(in.cond, s->cpu) ? 0u : 1u;
}

// Guest memory reads: kind 0 = 8-bit, 1 = 16-bit, 2 = 32-bit. Returns the value
// in the low 32 bits and the ok flag in bit 32; on fault the halt record is
// filled exactly like the interpreter's load fault path.
extern "C" uint64_t jit_read(JitState* s, uint32_t addr, uint32_t kind, uint32_t op)
{
    MemResult res;
    switch (kind)
    {
    case 0: res = s->mem->read8(addr); break;
    case 1: res = s->mem->read16(addr); break;
    default: res = s->mem->read32(addr); break;
    }
    if (!res.ok)
    {
        s->halt.halt = Halt::MemFault;
        s->halt.pc = s->cur_pc;
        s->halt.fault = res.fault;
        s->halt.fault_addr = res.addr;
        s->halt.op = (Op)op;
        s->halt.steps = s->steps;
        return 0;
    }
    return (uint64_t)res.value | (1ull << 32);
}

extern "C" uint64_t jit_write(JitState* s, uint32_t addr, uint32_t value, uint32_t kind,
                              uint32_t op)
{
    MemResult res;
    switch (kind)
    {
    case 0: res = s->mem->write8(addr, value); break;
    case 1: res = s->mem->write16(addr, value); break;
    default: res = s->mem->write32(addr, value); break;
    }
    if (!res.ok)
    {
        s->halt.halt = Halt::MemFault;
        s->halt.pc = s->cur_pc;
        s->halt.fault = res.fault;
        s->halt.fault_addr = res.addr;
        s->halt.op = (Op)op;
        s->halt.steps = s->steps;
        return 0;
    }
    return 1ull << 32;
}

// SWI: matches Interpreter::execute() Kind::Swi. Returns 1 = hook continued.
extern "C" uint8_t jit_swi(JitState* s, uint32_t imm)
{
    s->halt.swi_imm = imm;
    if (s->svc_hook != nullptr && s->svc_hook(s->svc_ctx, s->cpu, imm))
        return 1;
    halt_set(s, Halt::Swi, Op::Swi, s->cur_pc);
    return 0;
}

// Register-specified shift unit (exact ARM semantics including amount >= 32
// and RRX). Returns value | carry << 32.
extern "C" uint64_t jit_shifter(uint32_t kind, uint32_t value, uint32_t amount,
                                uint32_t carry_in)
{
    uint32_t result = value;
    uint32_t carry = carry_in;
    if (amount != 0)
    {
        switch ((ShiftType)kind)
        {
        case ShiftType::Lsl:
            if (amount < 32u)
            {
                result = value << amount;
                carry = value >> (32u - amount);
            }
            else
            {
                result = 0;
                carry = amount == 32u ? (value & 1u) : 0u;
            }
            break;
        case ShiftType::Lsr:
            if (amount < 32u)
            {
                result = value >> amount;
                carry = value >> (amount - 1u);
            }
            else
            {
                result = 0;
                carry = amount == 32u ? (value >> 31) : 0u;
            }
            break;
        case ShiftType::Asr:
            if (amount < 32u)
            {
                result = (uint32_t)((int32_t)value >> amount);
                carry = value >> (amount - 1u);
            }
            else
            {
                result = (uint32_t)((int32_t)value >> 31);
                carry = value >> 31;
            }
            break;
        case ShiftType::Ror:
        {
            const unsigned a = amount & 31u;
            if (a == 0)
            {
                result = value;
                carry = value >> 31;
            }
            else
            {
                result = (value >> a) | (value << (32u - a));
                carry = value >> (a - 1u);
            }
            break;
        }
        }
    }
    return (uint64_t)result | ((uint64_t)carry << 32);
}

// Dynamic branch dispatch: resolve the target pc to its compiled host code.
// Returns nullptr for targets outside the compiled blocks (clean report).
extern "C" void* jit_lookup(JitState* s)
{
    const JitDispatch* d = s->dispatch;
    if (d == nullptr || d->count == 0)
        return nullptr;
    const uint32_t pc = s->cpu.r[15];
    const uint32_t mode = s->cpu.thumb() ? 1u : 0u;
    uint32_t lo = 0;
    uint32_t hi = d->count;
    while (lo < hi)
    {
        const uint32_t mid = lo + (hi - lo) / 2u;
        if (d->guest_pcs[mid] < pc)
            lo = mid + 1u;
        else
            hi = mid;
    }
    if (lo < d->count && d->guest_pcs[lo] == pc && d->modes[lo] == mode)
        return (void*)(d->code + d->host_offs[lo]);
    return nullptr;
}

// ---------------------------------------------------------------------------
// x86-64 assembler with disassembly recording.
// ---------------------------------------------------------------------------
enum XReg
{
    RAX = 0,
    RCX = 1,
    RDX = 2,
    RBX = 3,
    RSP = 4,
    RBP = 5,
    RSI = 6,
    RDI = 7,
    R8 = 8,
    R9 = 9,
    R10 = 10,
    R11 = 11,
    R12 = 12,
    R13 = 13,
    R14 = 14,
    R15 = 15,
};

enum XCond
{
    CC_E = 4,
    CC_NE = 5,
};

const unsigned kAsmTextCap = 200;

struct AsmLine
{
    uint32_t off;
    uint8_t len;
    uint8_t bytes[15];
    char text[kAsmTextCap];
};

class Asm
{
public:
    Asm(uint8_t* buf, size_t cap) : buf_(buf), cap_(cap) {}

    bool ok() const { return ok_; }
    size_t size() const { return pos_; }
    const std::vector<AsmLine>& lines() const { return lines_; }
    unsigned call_sites() const { return call_sites_; }
    unsigned misaligned_calls() const { return misaligned_calls_; }

    void comment(const char* text)
    {
        AsmLine l;
        l.off = (uint32_t)pos_;
        l.len = 0;
        l.text[0] = 0;
        std::snprintf(l.text, kAsmTextCap, "%.199s", text);
        lines_.push_back(l);
    }

    // --- stack / frame -----------------------------------------------------
    void push(int r)
    {
        uint8_t b[2];
        unsigned n = 0;
        if (r >= 8)
            b[n++] = 0x41;
        b[n++] = (uint8_t)(0x50 + (r & 7));
        rsp_mod_ = (rsp_mod_ + 8) % 16;
        char t[kAsmTextCap];
        std::snprintf(t, kAsmTextCap, "push %s", reg_name64(r));
        emit(b, n, t);
    }

    void pop_(int r)
    {
        uint8_t b[2];
        unsigned n = 0;
        if (r >= 8)
            b[n++] = 0x41;
        b[n++] = (uint8_t)(0x58 + (r & 7));
        rsp_mod_ = (rsp_mod_ + 8) % 16;
        char t[kAsmTextCap];
        std::snprintf(t, kAsmTextCap, "pop %s", reg_name64(r));
        emit(b, n, t);
    }

    void ret()
    {
        uint8_t b[1] = {0xC3};
        emit(b, 1, "ret");
    }

    // --- moves -------------------------------------------------------------
    void mov_rr64(int dst, int src)
    {
        uint8_t b[4];
        unsigned n = 0;
        b[n++] = rex(true, src >= 8, false, dst >= 8);
        b[n++] = 0x89;
        b[n++] = modrm_rr(src, dst);
        char t[kAsmTextCap];
        std::snprintf(t, kAsmTextCap, "mov %s, %s", reg_name64(dst), reg_name64(src));
        emit(b, n, t);
    }

    void mov_rr(int dst, int src) // 32-bit (zero-extends)
    {
        uint8_t b[4];
        unsigned n = 0;
        if (dst >= 8 || src >= 8)
            b[n++] = rex(false, dst >= 8, false, src >= 8);
        b[n++] = 0x8B;
        b[n++] = modrm_rr(dst, src);
        char t[kAsmTextCap];
        std::snprintf(t, kAsmTextCap, "mov %s, %s", reg_name(dst), reg_name(src));
        emit(b, n, t);
    }

    void mov_ri(int dst, uint32_t imm)
    {
        uint8_t b[10];
        unsigned n = 0;
        if (dst >= 8)
            b[n++] = 0x41;
        b[n++] = (uint8_t)(0xB8 + (dst & 7));
        std::memcpy(b + n, &imm, 4);
        n += 4;
        char t[kAsmTextCap];
        std::snprintf(t, kAsmTextCap, "mov %s, 0x%x", reg_name(dst), imm);
        emit(b, n, t);
    }

    void movabs(int dst, uint64_t imm)
    {
        uint8_t b[12];
        unsigned n = 0;
        b[n++] = rex(true, false, false, dst >= 8);
        b[n++] = (uint8_t)(0xB8 + (dst & 7));
        std::memcpy(b + n, &imm, 8);
        n += 8;
        char t[kAsmTextCap];
        std::snprintf(t, kAsmTextCap, "movabs %s, 0x%llx", reg_name64(dst),
                      (unsigned long long)imm);
        emit(b, n, t);
    }

    void mov_rm(int dst, int base, int32_t disp)
    {
        uint8_t b[16];
        unsigned n = 0;
        b[n++] = rex(false, dst >= 8, false, base >= 8);
        b[n++] = 0x8B;
        n += modrm_mem(b + n, dst, base);
        std::memcpy(b + n, &disp, 4);
        n += 4;
        char t[kAsmTextCap];
        std::snprintf(t, kAsmTextCap, "mov %s, [%s+0x%x]", reg_name(dst), reg_name64(base),
                      (unsigned)disp);
        emit(b, n, t);
    }

    void mov_mr(int base, int32_t disp, int src)
    {
        uint8_t b[16];
        unsigned n = 0;
        b[n++] = rex(false, src >= 8, false, base >= 8);
        b[n++] = 0x89;
        n += modrm_mem(b + n, src, base);
        std::memcpy(b + n, &disp, 4);
        n += 4;
        char t[kAsmTextCap];
        std::snprintf(t, kAsmTextCap, "mov [%s+0x%x], %s", reg_name64(base), (unsigned)disp,
                      reg_name(src));
        emit(b, n, t);
    }

    void mov_mr64(int base, int32_t disp, int src)
    {
        uint8_t b[16];
        unsigned n = 0;
        b[n++] = rex(true, src >= 8, false, base >= 8);
        b[n++] = 0x89;
        n += modrm_mem(b + n, src, base);
        std::memcpy(b + n, &disp, 4);
        n += 4;
        char t[kAsmTextCap];
        std::snprintf(t, kAsmTextCap, "mov [%s+0x%x], %s", reg_name64(base), (unsigned)disp,
                      reg_name64(src));
        emit(b, n, t);
    }

    void mov_mi32(int base, int32_t disp, uint32_t imm)
    {
        uint8_t b[16];
        unsigned n = 0;
        b[n++] = rex(false, false, false, base >= 8);
        b[n++] = 0xC7;
        n += modrm_mem(b + n, 0, base);
        std::memcpy(b + n, &disp, 4);
        n += 4;
        std::memcpy(b + n, &imm, 4);
        n += 4;
        char t[kAsmTextCap];
        std::snprintf(t, kAsmTextCap, "mov dword [%s+0x%x], 0x%x", reg_name64(base),
                      (unsigned)disp, imm);
        emit(b, n, t);
    }

    void mov_mi8(int base, int32_t disp, uint8_t imm)
    {
        uint8_t b[16];
        unsigned n = 0;
        b[n++] = rex(false, false, false, base >= 8);
        b[n++] = 0xC6;
        n += modrm_mem(b + n, 0, base);
        std::memcpy(b + n, &disp, 4);
        n += 4;
        b[n++] = imm;
        char t[kAsmTextCap];
        std::snprintf(t, kAsmTextCap, "mov byte [%s+0x%x], 0x%x", reg_name64(base),
                      (unsigned)disp, (unsigned)imm);
        emit(b, n, t);
    }

    void movzx8(int dst, int src)
    {
        uint8_t b[4];
        unsigned n = 0;
        if (dst >= 8)
            b[n++] = rex(false, dst >= 8, false, false);
        b[n++] = 0x0F;
        b[n++] = 0xB6;
        b[n++] = modrm_rr(dst, src);
        char t[kAsmTextCap];
        std::snprintf(t, kAsmTextCap, "movzx %s, %s", reg_name(dst), byte_reg_name(src));
        emit(b, n, t);
    }

    void setcc(int cc, int dst8)
    {
        uint8_t b[3] = {0x0F, (uint8_t)(0x90 + cc), modrm_rr(0, dst8)};
        char t[kAsmTextCap];
        std::snprintf(t, kAsmTextCap, "set%s %s", cc_name(cc), byte_reg_name(dst8));
        emit(b, 3, t);
    }

    // --- ALU (32-bit: dst = dst op src) ------------------------------------
    void alu_rr(int which, int dst, int src)
    {
        static const uint8_t opcodes[8] = {0x03, 0x0B, 0x13, 0x1B, 0x23, 0x2B, 0x33, 0x3B};
        static const char* names[8] = {"add", "or", "adc", "sbb", "and", "sub", "xor", "cmp"};
        uint8_t b[4];
        unsigned n = 0;
        if (dst >= 8 || src >= 8)
            b[n++] = rex(false, dst >= 8, false, src >= 8);
        b[n++] = opcodes[which];
        b[n++] = modrm_rr(dst, src);
        char t[kAsmTextCap];
        std::snprintf(t, kAsmTextCap, "%s %s, %s", names[which], reg_name(dst),
                      reg_name(src));
        emit(b, n, t);
    }

    void alu_rr64(int which, int dst, int src)
    {
        static const uint8_t opcodes[8] = {0x03, 0x0B, 0x13, 0x1B, 0x23, 0x2B, 0x33, 0x3B};
        static const char* names[8] = {"add", "or", "adc", "sbb", "and", "sub", "xor", "cmp"};
        uint8_t b[4];
        unsigned n = 0;
        b[n++] = rex(true, dst >= 8, false, src >= 8);
        b[n++] = opcodes[which];
        b[n++] = modrm_rr(dst, src);
        char t[kAsmTextCap];
        std::snprintf(t, kAsmTextCap, "%s %s, %s", names[which], reg_name64(dst),
                      reg_name64(src));
        emit(b, n, t);
    }

    void alu_ri32(int which, int dst, uint32_t imm)
    {
        static const char* names[8] = {"add", "or", "adc", "sbb", "and", "sub", "xor", "cmp"};
        uint8_t b[16];
        unsigned n = 0;
        if (dst >= 8)
            b[n++] = rex(false, false, false, true);
        b[n++] = 0x81;
        b[n++] = modrm_rr(which, dst);
        std::memcpy(b + n, &imm, 4);
        n += 4;
        char t[kAsmTextCap];
        std::snprintf(t, kAsmTextCap, "%s %s, 0x%x", names[which], reg_name(dst), imm);
        emit(b, n, t);
    }

    void alu_ri64(int which, int dst, uint32_t imm)
    {
        static const char* names[8] = {"add", "or", "adc", "sbb", "and", "sub", "xor", "cmp"};
        uint8_t b[16];
        unsigned n = 0;
        b[n++] = rex(true, false, false, dst >= 8);
        b[n++] = 0x81;
        b[n++] = modrm_rr(which, dst);
        std::memcpy(b + n, &imm, 4);
        n += 4;
        char t[kAsmTextCap];
        std::snprintf(t, kAsmTextCap, "%s %s, 0x%x", names[which], reg_name64(dst), imm);
        emit(b, n, t);
    }

    void test_rr(int a, int b) // 32-bit
    {
        uint8_t buf[4];
        unsigned n = 0;
        if (a >= 8 || b >= 8)
            buf[n++] = rex(false, b >= 8, false, a >= 8);
        buf[n++] = 0x85;
        buf[n++] = modrm_rr(b, a);
        char t[kAsmTextCap];
        std::snprintf(t, kAsmTextCap, "test %s, %s", reg_name(a), reg_name(b));
        emit(buf, n, t);
    }

    void test_rr64(int a, int b)
    {
        uint8_t buf[4];
        unsigned n = 0;
        buf[n++] = rex(true, b >= 8, false, a >= 8);
        buf[n++] = 0x85;
        buf[n++] = modrm_rr(b, a);
        char t[kAsmTextCap];
        std::snprintf(t, kAsmTextCap, "test %s, %s", reg_name64(a), reg_name64(b));
        emit(buf, n, t);
    }

    void test_al()
    {
        uint8_t b[2] = {0x84, 0xC0};
        emit(b, 2, "test al, al");
    }

    void cmp_al(uint8_t imm)
    {
        uint8_t b[2] = {0x3C, imm};
        char t[kAsmTextCap];
        std::snprintf(t, kAsmTextCap, "cmp al, 0x%x", (unsigned)imm);
        emit(b, 2, t);
    }

    void cmp_mi8(int base, int32_t disp, uint8_t imm)
    {
        uint8_t b[16];
        unsigned n = 0;
        b[n++] = rex(false, false, false, base >= 8);
        b[n++] = 0x80;
        n += modrm_mem(b + n, 7, base);
        std::memcpy(b + n, &disp, 4);
        n += 4;
        b[n++] = imm;
        char t[kAsmTextCap];
        std::snprintf(t, kAsmTextCap, "cmp byte [%s+0x%x], 0x%x", reg_name64(base),
                      (unsigned)disp, (unsigned)imm);
        emit(b, n, t);
    }

    void shift_ci(int which, int dst, uint8_t imm)
    {
        static const char* names[8] = {"rol", "ror", "rcl", "rcr", "shl", "shr", "sal", "sar"};
        uint8_t b[8];
        unsigned n = 0;
        if (dst >= 8)
            b[n++] = rex(false, false, false, true);
        b[n++] = 0xC1;
        b[n++] = modrm_rr(which, dst);
        b[n++] = imm;
        char t[kAsmTextCap];
        std::snprintf(t, kAsmTextCap, "%s %s, %u", names[which], reg_name(dst),
                      (unsigned)imm);
        emit(b, n, t);
    }

    void shift_ci64(int which, int dst, uint8_t imm)
    {
        static const char* names[8] = {"rol", "ror", "rcl", "rcr", "shl", "shr", "sal", "sar"};
        uint8_t b[8];
        unsigned n = 0;
        b[n++] = rex(true, false, false, dst >= 8);
        b[n++] = 0xC1;
        b[n++] = modrm_rr(which, dst);
        b[n++] = imm;
        char t[kAsmTextCap];
        std::snprintf(t, kAsmTextCap, "%s %s, %u", names[which], reg_name64(dst),
                      (unsigned)imm);
        emit(b, n, t);
    }

    void neg_(int dst)
    {
        uint8_t b[4];
        unsigned n = 0;
        if (dst >= 8)
            b[n++] = rex(false, false, false, true);
        b[n++] = 0xF7;
        b[n++] = modrm_rr(3, dst);
        char t[kAsmTextCap];
        std::snprintf(t, kAsmTextCap, "neg %s", reg_name(dst));
        emit(b, n, t);
    }

    void not_(int dst)
    {
        uint8_t b[4];
        unsigned n = 0;
        if (dst >= 8)
            b[n++] = rex(false, false, false, true);
        b[n++] = 0xF7;
        b[n++] = modrm_rr(2, dst);
        char t[kAsmTextCap];
        std::snprintf(t, kAsmTextCap, "not %s", reg_name(dst));
        emit(b, n, t);
    }

    void imul_rr(int dst, int src)
    {
        uint8_t b[4];
        unsigned n = 0;
        if (dst >= 8 || src >= 8)
            b[n++] = rex(false, dst >= 8, false, src >= 8);
        b[n++] = 0x0F;
        b[n++] = 0xAF;
        b[n++] = modrm_rr(dst, src);
        char t[kAsmTextCap];
        std::snprintf(t, kAsmTextCap, "imul %s, %s", reg_name(dst), reg_name(src));
        emit(b, n, t);
    }

    void imul_rr64(int dst, int src)
    {
        uint8_t b[4];
        unsigned n = 0;
        b[n++] = rex(true, dst >= 8, false, src >= 8);
        b[n++] = 0x0F;
        b[n++] = 0xAF;
        b[n++] = modrm_rr(dst, src);
        char t[kAsmTextCap];
        std::snprintf(t, kAsmTextCap, "imul %s, %s", reg_name64(dst), reg_name64(src));
        emit(b, n, t);
    }

    void movsxd(int dst, int src) // r64 = sign-extended r32
    {
        uint8_t b[4];
        unsigned n = 0;
        b[n++] = rex(true, dst >= 8, false, src >= 8);
        b[n++] = 0x63;
        b[n++] = modrm_rr(dst, src);
        char t[kAsmTextCap];
        std::snprintf(t, kAsmTextCap, "movsxd %s, %s", reg_name64(dst), reg_name(src));
        emit(b, n, t);
    }

    void bsr(int dst, int src)
    {
        uint8_t b[4];
        unsigned n = 0;
        if (dst >= 8 || src >= 8)
            b[n++] = rex(false, dst >= 8, false, src >= 8);
        b[n++] = 0x0F;
        b[n++] = 0xBD;
        b[n++] = modrm_rr(dst, src);
        char t[kAsmTextCap];
        std::snprintf(t, kAsmTextCap, "bsr %s, %s", reg_name(dst), reg_name(src));
        emit(b, n, t);
    }

    // --- control flow (rel32 with fixups) ---------------------------------
    size_t jmp()
    {
        return with_disp(0xE9, nullptr, 0, "jmp rel32");
    }

    size_t jcc(int cc)
    {
        char t[kAsmTextCap];
        std::snprintf(t, kAsmTextCap, "j%s rel32", cc_name(cc));
        uint8_t p = 0x0F;
        return with_disp(0x80 + cc, &p, 1, t);
    }

    void call_r(int r)
    {
        if ((rsp_mod_ % 16) != 0)
            ++misaligned_calls_;
        ++call_sites_;
        uint8_t b[3];
        unsigned n = 0;
        if (r >= 8)
            b[n++] = rex(false, false, false, true);
        b[n++] = 0xFF;
        b[n++] = modrm_rr(2, r);
        char t[kAsmTextCap];
        std::snprintf(t, kAsmTextCap, "call %s", reg_name64(r));
        emit(b, n, t);
    }

    void jmp_r(int r)
    {
        uint8_t b[3];
        unsigned n = 0;
        if (r >= 8)
            b[n++] = rex(false, false, false, true);
        b[n++] = 0xFF;
        b[n++] = modrm_rr(4, r);
        char t[kAsmTextCap];
        std::snprintf(t, kAsmTextCap, "jmp %s", reg_name64(r));
        emit(b, n, t);
    }

    // Patch a rel32 displacement recorded by jmp()/jcc() to land on `target`.
    void patch(size_t disp_at, size_t target)
    {
        const int32_t rel = (int32_t)(target - (disp_at + 4));
        if (buf_ != nullptr && disp_at + 4 <= cap_)
            std::memcpy(buf_ + disp_at, &rel, 4);
    }

private:
    uint8_t* buf_;
    size_t cap_;
    size_t pos_ = 0;
    bool ok_ = true;
    int rsp_mod_ = 8; // rsp % 16 at function entry (after the return address)
    unsigned call_sites_ = 0;
    unsigned misaligned_calls_ = 0;
    std::vector<AsmLine> lines_;

    void emit(const uint8_t* b, unsigned n, const char* text)
    {
        AsmLine l;
        l.off = (uint32_t)pos_;
        l.len = (uint8_t)(n > 15u ? 15u : n);
        for (unsigned i = 0; i < l.len; ++i)
            l.bytes[i] = b[i];
        l.text[0] = 0;
        std::snprintf(l.text, kAsmTextCap, "%.199s", text);
        lines_.push_back(l);
        append(b, n);
    }

    size_t with_disp(uint32_t opcode, const uint8_t* prefix, unsigned npre, const char* text)
    {
        uint8_t b[4];
        unsigned n = 0;
        for (unsigned i = 0; i < npre; ++i)
            b[n++] = prefix[i];
        b[n++] = (uint8_t)opcode;
        append(b, n);
        const size_t at = pos_;
        const uint8_t zeros[4] = {0, 0, 0, 0};
        append(zeros, 4);
        AsmLine l;
        l.off = (uint32_t)(at - n);
        l.len = (uint8_t)(n + 4);
        for (unsigned i = 0; i < n; ++i)
            l.bytes[i] = b[i];
        for (unsigned i = 0; i < 4; ++i)
            l.bytes[n + i] = 0;
        l.text[0] = 0;
        std::snprintf(l.text, kAsmTextCap, "%.199s", text);
        lines_.push_back(l);
        return at;
    }

    void append(const uint8_t* b, unsigned n)
    {
        if (buf_ != nullptr && pos_ + n <= cap_)
            std::memcpy(buf_ + pos_, b, n);
        else if (buf_ != nullptr)
            ok_ = false;
        pos_ += n;
    }

    static uint8_t rex(bool w, bool r, bool x, bool b)
    {
        return (uint8_t)(0x40 | (w ? 8 : 0) | (r ? 4 : 0) | (x ? 2 : 0) | (b ? 1 : 0));
    }

    static uint8_t modrm_rr(int reg, int rm)
    {
        return (uint8_t)(0xC0 | ((reg & 7) << 3) | (rm & 7));
    }

    // mod = 10 (disp32 follows); returns bytes written.
    static unsigned modrm_mem(uint8_t* out, int reg, int base)
    {
        out[0] = (uint8_t)(0x80 | ((reg & 7) << 3) | (base & 7));
        return 1;
    }

    static const char* reg_name(int r)
    {
        static const char* names[16] = {"eax", "ecx", "edx", "ebx", "esp", "ebp", "esi",
                                        "edi", "r8d", "r9d", "r10d", "r11d", "r12d",
                                        "r13d", "r14d", "r15d"};
        return names[r & 15];
    }

    static const char* reg_name64(int r)
    {
        static const char* names[16] = {"rax", "rcx", "rdx", "rbx", "rsp", "rbp", "rsi",
                                        "rdi", "r8", "r9", "r10", "r11", "r12", "r13",
                                        "r14", "r15"};
        return names[r & 15];
    }

    static const char* byte_reg_name(int r)
    {
        static const char* names[8] = {"al", "cl", "dl", "bl", "spl", "bpl", "sil", "dil"};
        return names[r & 7];
    }

    static const char* cc_name(int cc)
    {
        static const char* names[16] = {"o",  "no", "b",  "ae", "e",  "ne", "be", "a",
                                        "s",  "ns", "p",  "np", "l",  "ge", "le", "g"};
        return names[cc & 15];
    }
};

// JitState field offsets used by the emitter.
const int32_t kOffCpuR = (int32_t)offsetof(JitState, cpu) + (int32_t)offsetof(Cpu, r);
const int32_t kOffCpsr = (int32_t)offsetof(JitState, cpu) + (int32_t)offsetof(Cpu, cpsr);
const int32_t kOffSteps = (int32_t)offsetof(JitState, steps);
const int32_t kOffEffS = (int32_t)offsetof(JitState, eff_s);
const int32_t kOffItCond = (int32_t)offsetof(JitState, it_cond);
const int32_t kOffItLen = (int32_t)offsetof(JitState, it_len);
const int32_t kOffItPos = (int32_t)offsetof(JitState, it_pos);
const int32_t kOffUnresolved = (int32_t)offsetof(JitState, exit_unresolved);
const int32_t kOffSlots = (int32_t)offsetof(JitState, slots);
const int32_t kOffHaltHalt =
    (int32_t)offsetof(JitState, halt) + (int32_t)offsetof(RunResult, halt);
const int32_t kOffHaltPc =
    (int32_t)offsetof(JitState, halt) + (int32_t)offsetof(RunResult, pc);
const int32_t kOffHaltOp =
    (int32_t)offsetof(JitState, halt) + (int32_t)offsetof(RunResult, op);
const int32_t kOffHaltSteps =
    (int32_t)offsetof(JitState, halt) + (int32_t)offsetof(RunResult, steps);

int32_t slot_off(uint32_t v)
{
    return kOffSlots + (int32_t)(4u * v);
}

int32_t reg_off(unsigned r)
{
    return kOffCpuR + (int32_t)(4u * r);
}

// ---------------------------------------------------------------------------
// LIR builder for one guest instruction (SSA-ish values, block-local).
// ---------------------------------------------------------------------------
struct Lowerer
{
    std::vector<LirInst>* out = nullptr;
    uint32_t nv = 0;
    uint32_t pc = 0;
    bool thumb = false;

    uint32_t fresh() { return nv++; }

    uint32_t emit1(LirOp op, uint32_t dst, uint32_t a)
    {
        LirInst li;
        li.op = op;
        li.dst = dst;
        li.a = a;
        li.guest_pc = pc;
        out->push_back(li);
        return dst;
    }

    void emit0(LirOp op, uint32_t aux)
    {
        LirInst li;
        li.op = op;
        li.aux = aux;
        li.guest_pc = pc;
        out->push_back(li);
    }

    uint32_t imm(uint32_t value)
    {
        const uint32_t v = fresh();
        LirInst li;
        li.op = LirOp::Const;
        li.dst = v;
        li.imm = value;
        li.guest_pc = pc;
        out->push_back(li);
        return v;
    }

    // Raw guest register read (interpreter's cpu.r[] access: r15 == pc).
    uint32_t raw(unsigned r)
    {
        if (r == 15u)
            return imm(pc);
        const uint32_t v = fresh();
        LirInst li;
        li.op = LirOp::GetReg;
        li.dst = v;
        li.aux = r;
        li.guest_pc = pc;
        out->push_back(li);
        return v;
    }

    // Pipeline guest register read (read_reg(): r15 == pc+4 / pc+8).
    uint32_t pipe(unsigned r)
    {
        if (r == 15u)
            return imm(pc + (thumb ? 4u : 8u));
        return raw(r);
    }

    void setreg(unsigned r, uint32_t v)
    {
        LirInst li;
        li.op = LirOp::SetReg;
        li.a = v;
        li.aux = r;
        li.guest_pc = pc;
        out->push_back(li);
    }

    void setpc(uint32_t v) { emit1(LirOp::SetPc, kNoVal, v); }

    uint32_t carry()
    {
        const uint32_t v = fresh();
        LirInst li;
        li.op = LirOp::GetCarry;
        li.dst = v;
        li.guest_pc = pc;
        out->push_back(li);
        return v;
    }

    uint32_t oflag()
    {
        const uint32_t v = fresh();
        LirInst li;
        li.op = LirOp::GetOverflow;
        li.dst = v;
        li.guest_pc = pc;
        out->push_back(li);
        return v;
    }

    void setnzcv(uint32_t nibble)
    {
        LirInst li;
        li.op = LirOp::SetNzcv;
        li.a = nibble;
        li.aux = 1; // gated by the effective S bit
        li.guest_pc = pc;
        out->push_back(li);
    }

    uint32_t bin(LirOp op, uint32_t a, uint32_t b)
    {
        const uint32_t v = fresh();
        LirInst li;
        li.op = op;
        li.dst = v;
        li.a = a;
        li.b = b;
        li.guest_pc = pc;
        out->push_back(li);
        return v;
    }

    // Shift by a constant amount (the amount lives in `imm`).
    uint32_t sh(LirOp op, uint32_t value, unsigned amount)
    {
        const uint32_t v = fresh();
        LirInst li;
        li.op = op;
        li.dst = v;
        li.a = value;
        li.imm = amount;
        li.guest_pc = pc;
        out->push_back(li);
        return v;
    }

    uint32_t un(LirOp op, uint32_t a) { return emit1(op, fresh(), a); }

    uint32_t is_zero(uint32_t a) { return un(LirOp::IsZero, a); }

    // MakeFlags(n, z, c, v) -> NZCV nibble.
    uint32_t make_flags(uint32_t n, uint32_t z, uint32_t c, uint32_t v)
    {
        const uint32_t dst = fresh();
        LirInst li;
        li.op = LirOp::MakeFlags;
        li.dst = dst;
        li.a = n;
        li.b = z;
        li.c = c;
        li.d = v;
        li.guest_pc = pc;
        out->push_back(li);
        return dst;
    }

    // Standard flag set for a 32-bit result with shifter carry and old V.
    uint32_t flags_logic(uint32_t result, uint32_t shc)
    {
        return make_flags(sh(LirOp::Lsr, result, 31), is_zero(result), shc, oflag());
    }

    // Immediate shift with exact ARM shifter carry-out semantics.
    struct ShiftOut
    {
        uint32_t value;
        uint32_t carry;
    };

    ShiftOut shift_imm(uint32_t value, ShiftType st, unsigned amount, uint32_t carry_in)
    {
        ShiftOut r{value, carry_in};
        switch (st)
        {
        case ShiftType::Lsl:
            if (amount == 0)
                return r;
            r.value = sh(LirOp::Lsl, value, amount);
            r.carry = bin(LirOp::And, sh(LirOp::Lsr, value, 32u - amount), imm(1));
            return r;
        case ShiftType::Lsr:
            if (amount == 0)
                amount = 32;
            if (amount >= 32u)
            {
                r.value = imm(0);
                r.carry = bin(LirOp::And, sh(LirOp::Lsr, value, 31), imm(1));
            }
            else
            {
                r.value = sh(LirOp::Lsr, value, amount);
                r.carry = bin(LirOp::And, sh(LirOp::Lsr, value, amount - 1u), imm(1));
            }
            return r;
        case ShiftType::Asr:
            if (amount == 0)
                amount = 32;
            if (amount >= 32u)
            {
                r.value = sh(LirOp::Asr, value, 31);
                r.carry = bin(LirOp::And, sh(LirOp::Lsr, value, 31), imm(1));
            }
            else
            {
                r.value = sh(LirOp::Asr, value, amount);
                r.carry = bin(LirOp::And, sh(LirOp::Lsr, value, amount - 1u), imm(1));
            }
            return r;
        case ShiftType::Ror:
            if (amount == 0)
            {
                // RRX: value = carry_in << 31 | value >> 1, carry = value & 1.
                r.value = bin(LirOp::Or, sh(LirOp::Lsl, carry_in, 31),
                              sh(LirOp::Lsr, value, 1));
                r.carry = bin(LirOp::And, value, imm(1));
                return r;
            }
            r.value = sh(LirOp::Ror, value, amount);
            r.carry = bin(LirOp::And, sh(LirOp::Lsr, value, amount - 1u), imm(1));
            return r;
        }
        return r;
    }

    // Register-specified shift: exact semantics via the shifter callout.
    ShiftOut shift_reg(uint32_t value, ShiftType st, uint32_t amount, uint32_t carry_in)
    {
        LirInst li;
        li.op = LirOp::Shifter;
        li.dst = fresh();
        li.dst2 = fresh();
        li.a = value;
        li.b = amount;
        li.c = carry_in;
        li.aux = (uint32_t)st;
        li.guest_pc = pc;
        out->push_back(li);
        ShiftOut r{li.dst, li.dst2};
        return r;
    }
};

bool nv_ok(uint32_t nv)
{
    return nv <= kValueSlots;
}

} // namespace

// ---------------------------------------------------------------------------
// Lowering.
// ---------------------------------------------------------------------------
Codegen::Codegen() = default;

bool Codegen::lower(const GuestMemory& mem, uint32_t code_base, uint32_t code_size,
                    uint32_t entry, bool thumb)
{
    blocks_.clear();
    insns_.clear();
    insn_pcs_.clear();
    insn_modes_.clear();
    insn_block_.clear();
    entry_block_ = kNoBlock;
    error_.clear();
    lowered_ = emitted_ = false;
    code_base_ = code_base;
    code_size_ = code_size;
    emitted_size_ = 0;

    const uint32_t start = entry & ~1u;
    const bool entry_thumb = thumb || (entry & 1u) != 0;
    if (code_size == 0 || start < code_base || start >= code_base + code_size)
    {
        error_ = "entry outside the guest image";
        return false;
    }

    // ---- 1. discovery: worklist of (pc, mode, priority) -------------------
    // Edge claims have a priority: direct branch targets (2) beat fallthrough
    // continuations (1), so an interworking blx target wins over the spurious
    // fallthrough of the instruction before a mode switch. A target claim that
    // conflicts with any existing claim is a real ambiguity and errors out.
    std::vector<uint32_t> queue_pc;
    std::vector<uint8_t> queue_mode;
    std::vector<uint8_t> queue_prio;
    queue_pc.push_back(start);
    queue_mode.push_back(entry_thumb ? 1u : 0u);
    queue_prio.push_back(2);
    std::vector<uint32_t> seen_pc;
    std::vector<uint8_t> seen_mode;
    std::vector<uint8_t> seen_prio;

    auto lookup_seen = [&](uint32_t pc, bool mode, uint8_t prio) -> int {
        for (size_t i = 0; i < seen_pc.size(); ++i)
        {
            if (seen_pc[i] != pc)
                continue;
            if (seen_mode[i] == (mode ? 1u : 0u))
                return 1; // already decoded in this mode
            if (prio == 2u)
                return -1; // a direct-target claim conflicts: genuine ambiguity
            return 2;      // fallthrough claim loses to the existing mode
        }
        return 0;
    };

    while (!queue_pc.empty())
    {
        const uint32_t pc = queue_pc.back();
        const bool mode = queue_mode.back() != 0;
        const uint8_t prio = queue_prio.back();
        queue_pc.pop_back();
        queue_mode.pop_back();
        queue_prio.pop_back();
        if (pc < code_base || pc >= code_base + code_size)
            continue;
        const int seen = lookup_seen(pc, mode, prio);
        if (seen < 0)
        {
            error_ = "instruction mode conflict at guest pc";
            return false;
        }
        if (seen > 0)
            continue;
        seen_pc.push_back(pc);
        seen_mode.push_back(mode ? 1u : 0u);
        seen_prio.push_back(prio);

        Insn in;
        if (mode)
        {
            const MemResult h1 = mem.read16(pc);
            if (!h1.ok)
            {
                error_ = "code fetch fault during discovery";
                return false;
            }
            const uint16_t hw1 = (uint16_t)h1.value;
            if (thumb32_prefix(hw1))
            {
                const MemResult h2 = mem.read16(pc + 2);
                if (!h2.ok)
                {
                    error_ = "code fetch fault during discovery";
                    return false;
                }
                in = decode_thumb(hw1, (uint16_t)h2.value, pc);
            }
            else
            {
                in = decode_thumb(hw1, 0, pc);
            }
        }
        else
        {
            if ((pc & 3u) != 0)
            {
                error_ = "misaligned A32 code during discovery";
                return false;
            }
            const MemResult w = mem.read32(pc);
            if (!w.ok)
            {
                error_ = "code fetch fault during discovery";
                return false;
            }
            in = decode_arm(w.value, pc);
        }

        insns_.push_back(in);
        insn_pcs_.push_back(pc);
        insn_modes_.push_back(mode);

        // Fallthrough (call return points land here). Terminal instructions do
        // not fall through. Fallthrough claims are pushed first so that direct
        // branch targets (pushed after, popped first) win mode conflicts.
        // SWI and coprocessor instructions do fall through: their hooks may
        // continue execution.
        const bool unconditional_b = (in.op == Op::B && in.cond == Cond::Al);
        const bool terminal = unconditional_b || in.op == Op::Undefined;
        if (!terminal)
        {
            queue_pc.push_back(pc + in.size);
            queue_mode.push_back(mode ? 1u : 0u);
            queue_prio.push_back(1);
        }

        // Direct branch targets.
        switch (in.op)
        {
        case Op::B:
        case Op::Bl:
        case Op::Cbz:
        case Op::Cbnz:
            queue_pc.push_back(in.imm);
            queue_mode.push_back(mode ? 1u : 0u);
            queue_prio.push_back(2);
            break;
        case Op::BlxImm:
            queue_pc.push_back(in.imm);
            queue_mode.push_back(mode ? 0u : 1u);
            queue_prio.push_back(2);
            break;
        default:
            break;
        }
    }

    // ---- 2. block skeleton: one block per guest instruction ---------------
    const uint32_t n = (uint32_t)insns_.size();
    blocks_.resize(n);
    insn_block_.assign(n, kNoBlock);

    auto block_of = [&](uint32_t pc, bool mode) -> uint32_t {
        for (uint32_t i = 0; i < n; ++i)
        {
            if (insn_pcs_[i] == pc && insn_modes_[i] == (mode ? 1u : 0u))
                return i;
        }
        return kNoBlock;
    };

    for (uint32_t i = 0; i < n; ++i)
    {
        blocks_[i].guest_pc = insn_pcs_[i];
        blocks_[i].insn_id = i;
        insn_block_[i] = i;
    }
    entry_block_ = block_of(start, entry_thumb);
    if (entry_block_ == kNoBlock)
    {
        error_ = "entry block not discovered";
        return false;
    }

    // ---- 3. per-instruction lowering -------------------------------------
    for (uint32_t id = 0; id < n; ++id)
    {
        const Insn& in = insns_[id];
        const uint32_t pc = insn_pcs_[id];
        const bool th = insn_modes_[id] != 0;
        LirBlock& blk = blocks_[id];
        Lowerer lo;
        lo.out = &blk.insts;
        lo.pc = pc;
        lo.thumb = th;

        const uint32_t next_pc = pc + in.size;
        blk.guard_fail = block_of(next_pc, th);
        blk.guard_fail_pc = next_pc;

        // The preamble (Enter) always runs; undefined and coprocessor
        // instructions halt there, before any condition test - mirroring
        // Interpreter::step().
        const bool pre_halt = (in.op == Op::Undefined) || (in.kind == Kind::Coproc);
        blk.guarded = !pre_halt;
        blk.term.halt_kind = (uint32_t)Halt::None;
        {
            LirInst li;
            li.op = LirOp::Enter;
            li.dst = lo.fresh();
            li.aux = id;
            li.guest_pc = pc;
            blk.insts.push_back(li);
        }

        if (pre_halt)
        {
            if (in.kind == Kind::Coproc)
            {
                // A coprocessor hook (cp15/vfp) may execute the instruction and
                // continue at the fallthrough; without one it halts in the
                // preamble. Either way the body is empty.
                blk.term.kind = LirTermKind::Goto;
                blk.term.target = blk.guard_fail;
                blk.term.target_pc = next_pc;
                blk.term.clears_it = false;
            }
            else
            {
                blk.term.kind = LirTermKind::Exit;
                blk.term.halt_kind = (uint32_t)Halt::Undefined;
                blk.term.halt_op = (uint32_t)in.op;
                blk.term.halt_pc = pc;
            }
            continue;
        }

        // write_reg(): rd != 15 stores; rd == 15 is a control transfer.
        bool ended_dynamic = false;
        bool ended_exit = false;
        bool term_set = false;
        auto write_rd = [&](unsigned rd, uint32_t v, bool interworking) {
            if (rd != 15u)
            {
                lo.setreg(rd, v);
                return;
            }
            if (interworking)
            {
                LirInst li;
                li.op = LirOp::SetThumb;
                li.a = v;
                li.guest_pc = pc;
                blk.insts.push_back(li);
                lo.setpc(lo.bin(LirOp::And, v, lo.imm(~1u)));
            }
            else
            {
                lo.setpc(lo.bin(LirOp::And, v, lo.imm(th ? ~1u : ~3u)));
            }
            lo.emit0(LirOp::ClearIt, 0);
            ended_dynamic = true;
        };
        auto exit_halt = [&](Halt h, Op op) {
            blk.term.kind = LirTermKind::Exit;
            blk.term.halt_kind = (uint32_t)h;
            blk.term.halt_op = (uint32_t)op;
            blk.term.halt_pc = pc;
            ended_exit = true;
            term_set = true;
        };

        switch (in.kind)
        {
        case Kind::Swi:
        {
            LirInst li;
            li.op = LirOp::Swi;
            li.dst = lo.fresh();
            li.aux = in.imm;
            li.guest_pc = pc;
            blk.insts.push_back(li);
            break;
        }

        case Kind::Hint:
            if (in.op == Op::It)
            {
                // Interpreter's IT setup; every value is a constant here.
                const unsigned mask = in.imm & 0xFu;
                const unsigned first = (in.imm >> 4) & 0xFu;
                unsigned k = 4;
                while (k > 0 && ((mask >> (4u - k)) & 1u) == 0)
                    --k;
                if (k == 0)
                    k = 1;
                unsigned conds[4] = {first, 0, 0, 0};
                for (unsigned slot = 2; slot <= k; ++slot)
                {
                    const unsigned bit = (mask >> (5u - slot)) & 1u;
                    conds[slot - 1] = (first & 0xEu) | bit;
                }
                LirInst li;
                li.op = LirOp::SetItState;
                li.aux = k;
                li.imm = (conds[0] << 24) | (conds[1] << 16) | (conds[2] << 8) | conds[3];
                li.guest_pc = pc;
                blk.insts.push_back(li);
            }
            break;

        case Kind::Psr:
            if (in.op == Op::Mrs)
            {
                const uint32_t v = lo.fresh();
                LirInst li;
                li.op = LirOp::GetCpsr;
                li.dst = v;
                li.guest_pc = pc;
                blk.insts.push_back(li);
                lo.setreg(in.rd, v);
            }
            else if (in.op == Op::Msr)
            {
                const uint32_t value = in.op2_imm ? lo.imm(in.imm) : lo.raw(in.rm);
                if ((in.rn & 0x8u) != 0)
                {
                    // flags field only: cpsr = (cpsr & 0x0FFFFFFF) | (value & 0xF0000000)
                    const uint32_t masked = lo.bin(LirOp::And, value, lo.imm(0xF0000000u));
                    const uint32_t old = lo.fresh();
                    LirInst li;
                    li.op = LirOp::GetCpsr;
                    li.dst = old;
                    li.guest_pc = pc;
                    blk.insts.push_back(li);
                    const uint32_t kept = lo.bin(LirOp::And, old, lo.imm(0x0FFFFFFFu));
                    const uint32_t merged = lo.bin(LirOp::Or, kept, masked);
                    LirInst st;
                    st.op = LirOp::SetReg;
                    st.a = merged;
                    st.aux = 0x20u; // 0x20 marks the cpsr store
                    st.guest_pc = pc;
                    blk.insts.push_back(st);
                }
            }
            else
            {
                exit_halt(Halt::Unimplemented, in.op);
            }
            break;

        case Kind::DataProc:
        {
            // Standalone shifts (Thumb ALU lsl/lsr/asr/ror).
            if (in.op == Op::Lsl || in.op == Op::Lsr || in.op == Op::Asr || in.op == Op::Ror)
            {
                const uint32_t value = lo.raw(in.rm);
                Lowerer::ShiftOut sr =
                    in.shift_by_reg
                        ? lo.shift_reg(value, in.shift, lo.raw(in.rs), lo.carry())
                        : lo.shift_imm(value, in.shift, in.shift_imm, lo.carry());
                write_rd(in.rd, sr.value, false);
                if (in.s && !ended_dynamic)
                    lo.setnzcv(lo.flags_logic(sr.value, sr.carry));
                break;
            }
            if (in.op == Op::Adr)
            {
                const uint32_t base = th ? ((pc + 4) & ~3u) : (pc + 8);
                write_rd(in.rd, lo.imm(in.up ? (base + in.imm) : (base - in.imm)), false);
                break;
            }
            if (in.op == Op::Movt)
            {
                const uint32_t cur = lo.raw(in.rd);
                const uint32_t low = lo.bin(LirOp::And, cur, lo.imm(0xFFFFu));
                lo.setreg(in.rd, lo.bin(LirOp::Or, low, lo.imm(in.imm << 16)));
                break;
            }
            if (in.op == Op::Clz)
            {
                LirInst li;
                li.op = LirOp::Clz;
                li.dst = lo.fresh();
                li.a = lo.raw(in.rm);
                li.guest_pc = pc;
                blk.insts.push_back(li);
                lo.setreg(in.rd, li.dst);
                break;
            }

            // General data processing.
            uint32_t op2;
            uint32_t shc;
            if (in.op2_imm)
            {
                op2 = lo.imm(in.imm);
                shc = in.op2_carry_out ? lo.imm(in.imm >> 31) : lo.carry();
            }
            else
            {
                const uint32_t value = lo.pipe(in.rm);
                Lowerer::ShiftOut sr =
                    in.shift_by_reg
                        ? lo.shift_reg(value, in.shift, lo.pipe(in.rs), lo.carry())
                        : lo.shift_imm(value, in.shift, in.shift_imm, lo.carry());
                op2 = sr.value;
                shc = sr.carry;
            }
            const uint32_t a = lo.pipe(in.rn);
            uint32_t result = lo.imm(0);
            uint32_t flags = kNoVal;
            bool write = true;
            bool logic = false;

            switch (in.op)
            {
            case Op::And: result = lo.bin(LirOp::And, a, op2); logic = true; break;
            case Op::Eor: result = lo.bin(LirOp::Eor, a, op2); logic = true; break;
            case Op::Orr: result = lo.bin(LirOp::Or, a, op2); logic = true; break;
            case Op::Bic: result = lo.bin(LirOp::Bic, a, op2); logic = true; break;
            case Op::Mov: result = lo.emit1(LirOp::Move, lo.fresh(), op2); logic = true; break;
            case Op::Mvn: result = lo.un(LirOp::Not, op2); logic = true; break;
            case Op::Orn: result = lo.bin(LirOp::Orn, a, op2); logic = true; break;
            case Op::Tst:
                result = lo.bin(LirOp::And, a, op2);
                write = false;
                logic = true;
                break;
            case Op::Teq:
                result = lo.bin(LirOp::Eor, a, op2);
                write = false;
                logic = true;
                break;
            case Op::Cmp:
            case Op::Sub:
            case Op::Rsb:
            {
                const bool rev = (in.op == Op::Rsb);
                LirInst li;
                li.op = LirOp::SubFlags;
                li.dst = lo.fresh();
                li.dst2 = lo.fresh();
                li.a = rev ? op2 : a;
                li.b = rev ? a : op2;
                li.guest_pc = pc;
                blk.insts.push_back(li);
                result = li.dst;
                flags = li.dst2;
                if (in.op == Op::Cmp)
                    write = false;
                break;
            }
            case Op::Cmn:
            case Op::Add:
            case Op::Adc:
            case Op::Sbc:
            case Op::Rsc:
            {
                uint32_t x = a, y = op2;
                uint32_t cin = lo.imm(0);
                if (in.op == Op::Adc)
                    cin = lo.carry();
                else if (in.op == Op::Sbc)
                {
                    y = lo.un(LirOp::Not, op2);
                    cin = lo.carry();
                }
                else if (in.op == Op::Rsc)
                {
                    x = op2;
                    y = lo.un(LirOp::Not, a);
                    cin = lo.carry();
                }
                LirInst li;
                li.op = LirOp::AddFlags;
                li.dst = lo.fresh();
                li.dst2 = lo.fresh();
                li.a = x;
                li.b = y;
                li.c = cin;
                li.guest_pc = pc;
                blk.insts.push_back(li);
                result = li.dst;
                flags = li.dst2;
                if (in.op == Op::Cmn)
                    write = false;
                break;
            }
            default:
                exit_halt(Halt::Unimplemented, in.op);
                break;
            }

            if (!ended_exit && in.s)
            {
                if (in.rd == 15u)
                {
                    exit_halt(Halt::Unimplemented, in.op);
                }
                else if (logic)
                {
                    lo.setnzcv(lo.flags_logic(result, shc));
                }
                else
                {
                    lo.setnzcv(flags);
                }
            }
            if (!ended_exit && write)
                write_rd(in.rd, result, false);
            break;
        }

        case Kind::Mul:
        {
            switch (in.op)
            {
            case Op::Mul:
            {
                const uint32_t result = lo.bin(LirOp::Mul, lo.raw(in.rn), lo.raw(in.rm));
                write_rd(in.rd, result, false);
                if (in.s && !ended_dynamic)
                    lo.setnzcv(lo.flags_logic(result, lo.carry()));
                break;
            }
            case Op::Mla:
            {
                LirInst li;
                li.op = LirOp::Mla;
                li.dst = lo.fresh();
                li.a = lo.raw(in.rn);
                li.b = lo.raw(in.rm);
                li.c = lo.raw(in.rs);
                li.guest_pc = pc;
                blk.insts.push_back(li);
                write_rd(in.rd, li.dst, false);
                break;
            }
            case Op::Mls:
            {
                LirInst li;
                li.op = LirOp::Mls;
                li.dst = lo.fresh();
                li.a = lo.raw(in.rn);
                li.b = lo.raw(in.rm);
                li.c = lo.raw(in.rs);
                li.guest_pc = pc;
                blk.insts.push_back(li);
                write_rd(in.rd, li.dst, false);
                break;
            }
            case Op::UMull:
            case Op::UMlal:
            case Op::SMull:
            case Op::SMlal:
            {
                LirInst li;
                li.op = in.op == Op::UMull   ? LirOp::UMull
                        : in.op == Op::UMlal ? LirOp::UMlal
                        : in.op == Op::SMull ? LirOp::SMull
                                             : LirOp::SMlal;
                li.dst = lo.fresh();
                li.dst2 = lo.fresh();
                li.a = lo.raw(in.rn);
                li.b = lo.raw(in.rm);
                li.c = lo.raw(in.rd);
                li.d = lo.raw(in.rdhi);
                li.guest_pc = pc;
                blk.insts.push_back(li);
                lo.setreg(in.rd, li.dst);
                lo.setreg(in.rdhi, li.dst2);
                if (in.s)
                {
                    // N = bit 63 (bit 31 of hi), Z = 64-bit result == 0.
                    const uint32_t n = lo.sh(LirOp::Lsr, li.dst2, 31);
                    const uint32_t z = lo.is_zero(lo.bin(LirOp::Or, li.dst, li.dst2));
                    lo.setnzcv(lo.make_flags(n, z, lo.carry(), lo.oflag()));
                }
                break;
            }
            default:
                exit_halt(Halt::Unimplemented, in.op);
                break;
            }
            break;
        }

        case Kind::LdSt:
        {
            const uint32_t base = (in.rn == 15u)
                                      ? lo.imm(th ? ((pc + 4) & ~3u) : (pc + 8))
                                      : lo.raw(in.rn);
            uint32_t offset;
            if (in.reg_offset)
            {
                Lowerer::ShiftOut sr =
                    lo.shift_imm(lo.raw(in.rm), in.shift, in.shift_imm, lo.carry());
                offset = sr.value;
            }
            else
            {
                offset = lo.imm(in.imm);
            }
            const uint32_t adjusted = in.up ? lo.bin(LirOp::Add, base, offset)
                                            : lo.bin(LirOp::Sub, base, offset);
            const uint32_t addr = in.pre ? adjusted : base;
            const uint32_t wb_value = in.pre ? addr : adjusted;

            switch (in.op)
            {
            case Op::Ldr:
            case Op::Ldrb:
            case Op::Ldrh:
            case Op::Ldrsb:
            case Op::Ldrsh:
            {
                const uint32_t width = (in.op == Op::Ldrb || in.op == Op::Ldrsb)
                                           ? 0u
                                           : (in.op == Op::Ldrh || in.op == Op::Ldrsh)
                                                 ? 1u
                                                 : 2u;
                LirInst li;
                li.op = LirOp::Load;
                li.dst = lo.fresh();
                li.a = addr;
                li.aux = width;
                li.aux2 = (uint32_t)in.op;
                li.guest_pc = pc;
                blk.insts.push_back(li);
                uint32_t value = li.dst;
                if (in.op == Op::Ldrb)
                    value = lo.bin(LirOp::And, value, lo.imm(0xFFu));
                else if (in.op == Op::Ldrh)
                    value = lo.bin(LirOp::And, value, lo.imm(0xFFFFu));
                else if (in.op == Op::Ldrsb)
                    value = lo.sh(LirOp::Asr, lo.sh(LirOp::Lsl, value, 24), 24);
                else if (in.op == Op::Ldrsh)
                    value = lo.sh(LirOp::Asr, lo.sh(LirOp::Lsl, value, 16), 16);
                if (in.w && in.rn != 15u)
                    lo.setreg(in.rn, wb_value);
                write_rd(in.rd, value, true);
                break;
            }
            case Op::Str:
            case Op::Strb:
            case Op::Strh:
            {
                LirInst li;
                li.op = LirOp::Store;
                li.a = addr;
                li.b = lo.pipe(in.rd);
                li.aux = (in.op == Op::Strb) ? 0u : (in.op == Op::Strh) ? 1u : 2u;
                li.aux2 = (uint32_t)in.op;
                li.guest_pc = pc;
                blk.insts.push_back(li);
                if (in.w && in.rn != 15u)
                    lo.setreg(in.rn, wb_value);
                break;
            }
            case Op::Ldrd:
            {
                LirInst lo1;
                lo1.op = LirOp::Load;
                lo1.dst = lo.fresh();
                lo1.a = addr;
                lo1.aux = 2;
                lo1.aux2 = (uint32_t)Op::Ldrd;
                lo1.guest_pc = pc;
                blk.insts.push_back(lo1);
                LirInst hi1;
                hi1.op = LirOp::Load;
                hi1.dst = lo.fresh();
                hi1.a = lo.bin(LirOp::Add, addr, lo.imm(4));
                hi1.aux = 2;
                hi1.aux2 = (uint32_t)Op::Ldrd;
                hi1.guest_pc = pc;
                blk.insts.push_back(hi1);
                if (in.w && in.rn != 15u)
                    lo.setreg(in.rn, wb_value);
                lo.setreg(in.rd, lo1.dst);
                lo.setreg(in.rdhi, hi1.dst);
                break;
            }
            case Op::Strd:
            {
                LirInst lo1;
                lo1.op = LirOp::Store;
                lo1.a = addr;
                lo1.b = lo.raw(in.rd);
                lo1.aux = 2;
                lo1.aux2 = (uint32_t)Op::Strd;
                lo1.guest_pc = pc;
                blk.insts.push_back(lo1);
                LirInst hi1;
                hi1.op = LirOp::Store;
                hi1.a = lo.bin(LirOp::Add, addr, lo.imm(4));
                hi1.b = lo.raw(in.rdhi);
                hi1.aux = 2;
                hi1.aux2 = (uint32_t)Op::Strd;
                hi1.guest_pc = pc;
                blk.insts.push_back(hi1);
                if (in.w && in.rn != 15u)
                    lo.setreg(in.rn, wb_value);
                break;
            }
            default:
                exit_halt(Halt::Unimplemented, in.op);
                break;
            }
            break;
        }

        case Kind::LdStMulti:
        {
            if (in.reglist == 0 || in.rn == 15u)
            {
                exit_halt(Halt::Undefined, in.op);
                break;
            }
            unsigned count = 0;
            for (unsigned i = 0; i < 16; ++i)
                if ((in.reglist & (1u << i)) != 0)
                    ++count;
            const uint32_t base = lo.raw(in.rn);
            uint32_t addr;
            uint32_t new_base;
            switch (in.addr_mode)
            {
            case AddrMode::Ia:
                addr = base;
                new_base = lo.bin(LirOp::Add, base, lo.imm(4u * count));
                break;
            case AddrMode::Ib:
                addr = lo.bin(LirOp::Add, base, lo.imm(4));
                new_base = lo.bin(LirOp::Add, base, lo.imm(4u * count));
                break;
            case AddrMode::Da:
                addr = lo.bin(LirOp::Add, base, lo.imm(4u - 4u * count));
                new_base = lo.bin(LirOp::Add, base, lo.imm(0u - 4u * count));
                break;
            default:
                addr = lo.bin(LirOp::Add, base, lo.imm(0u - 4u * count));
                new_base = lo.bin(LirOp::Add, base, lo.imm(0u - 4u * count));
                break;
            }

            if (in.op == Op::Stm)
            {
                uint32_t cur = addr;
                for (unsigned i = 0; i < 16; ++i)
                {
                    if ((in.reglist & (1u << i)) == 0)
                        continue;
                    LirInst li;
                    li.op = LirOp::Store;
                    li.a = cur;
                    li.b = (i == in.rn) ? base : lo.raw(i);
                    li.aux = 2;
                    li.aux2 = (uint32_t)Op::Stm;
                    li.guest_pc = pc;
                    blk.insts.push_back(li);
                    cur = lo.bin(LirOp::Add, cur, lo.imm(4));
                }
                if (in.w)
                    lo.setreg(in.rn, new_base);
                break;
            }

            // LDM: the loaded value wins over writeback when the base is in the
            // list; a load to pc interworks but does not stop the remaining
            // loads (mirrors the interpreter).
            bool base_in_list = false;
            bool pc_loaded = false;
            uint32_t cur = addr;
            for (unsigned i = 0; i < 16; ++i)
            {
                if ((in.reglist & (1u << i)) == 0)
                    continue;
                LirInst li;
                li.op = LirOp::Load;
                li.dst = lo.fresh();
                li.a = cur;
                li.aux = 2;
                li.aux2 = (uint32_t)Op::Ldm;
                li.guest_pc = pc;
                blk.insts.push_back(li);
                cur = lo.bin(LirOp::Add, cur, lo.imm(4));
                if (i == in.rn)
                    base_in_list = true;
                if (i == 15u)
                {
                    LirInst st;
                    st.op = LirOp::SetThumb;
                    st.a = li.dst;
                    st.guest_pc = pc;
                    blk.insts.push_back(st);
                    lo.setpc(lo.bin(LirOp::And, li.dst, lo.imm(~1u)));
                    pc_loaded = true;
                }
                else
                {
                    lo.setreg(i, li.dst);
                }
            }
            if (in.w && !base_in_list)
                lo.setreg(in.rn, new_base);
            if (pc_loaded)
            {
                lo.emit0(LirOp::ClearIt, 0);
                ended_dynamic = true;
            }
            break;
        }

        case Kind::Branch:
        {
            if (in.op == Op::B)
            {
                blk.term.kind = LirTermKind::Goto;
                blk.term.target = block_of(in.imm, th);
                blk.term.target_pc = in.imm;
                blk.term.clears_it = true;
                term_set = true;
                break;
            }
            if (in.op == Op::Cbz || in.op == Op::Cbnz)
            {
                const uint32_t zero = lo.is_zero(lo.raw(in.rm));
                blk.term.kind = LirTermKind::CondJump;
                blk.term.cond =
                    (in.op == Op::Cbz) ? zero : lo.bin(LirOp::Eor, zero, lo.imm(1));
                blk.term.target = block_of(in.imm, th);
                blk.term.target_pc = in.imm;
                blk.term.fall = blk.guard_fail;
                blk.term.clears_it = true;
                term_set = true;
                break;
            }
            if (in.op == Op::Bl)
            {
                lo.setreg(14, lo.imm((pc + in.size) | (th ? 1u : 0u)));
                blk.term.kind = LirTermKind::Goto;
                blk.term.target = block_of(in.imm, th);
                blk.term.target_pc = in.imm;
                blk.term.clears_it = true;
                term_set = true;
                break;
            }
            if (in.op == Op::BlxImm)
            {
                lo.setreg(14, lo.imm((pc + in.size) | (th ? 1u : 0u)));
                LirInst st;
                st.op = LirOp::SetThumb;
                st.a = lo.imm(th ? 0u : 1u);
                st.guest_pc = pc;
                blk.insts.push_back(st);
                blk.term.kind = LirTermKind::Goto;
                blk.term.target = block_of(in.imm, !th);
                blk.term.target_pc = in.imm;
                blk.term.clears_it = true;
                term_set = true;
                break;
            }
            if (in.op == Op::Bx)
            {
                const uint32_t target = lo.pipe(in.rm);
                if (in.rs != 0)
                    lo.setreg(14, lo.imm((pc + in.size) | (th ? 1u : 0u)));
                write_rd(15, target, true);
                break;
            }
            exit_halt(Halt::Unimplemented, in.op);
            break;
        }

        case Kind::Unallocated:
            exit_halt(Halt::Unimplemented, in.op);
            break;

        case Kind::Coproc:
            break; // handled in the preamble
        }

        if (ended_dynamic)
        {
            blk.term.kind = LirTermKind::JumpIndirect;
            blk.term.clears_it = true;
            term_set = true;
        }
        if (!term_set)
        {
            blk.term.kind = LirTermKind::Goto;
            blk.term.target = blk.guard_fail;
            blk.term.target_pc = next_pc;
            blk.term.clears_it = false;
        }
        if (!nv_ok(lo.nv))
        {
            error_ = "LIR value slot overflow";
            return false;
        }
    }

    lowered_ = true;
    return true;
}

// ---------------------------------------------------------------------------
// Emission.
// ---------------------------------------------------------------------------
namespace
{

// Jump to a block, or produce the clean unresolved-target report when the
// target was never compiled (wiki C09: stop cleanly, never guess).
void emit_jump_to_block(Asm& a, uint32_t target, uint32_t target_pc,
                        std::vector<std::pair<size_t, uint32_t>>& block_fixups,
                        std::vector<size_t>& unresolved_fixups)
{
    if (target != kNoBlock)
    {
        block_fixups.push_back(std::make_pair(a.jmp(), target));
        return;
    }
    a.mov_mi32(R13, reg_off(15), target_pc);
    unresolved_fixups.push_back(a.jmp());
}

std::string build_dump(const std::vector<AsmLine>& lines, const Codegen::Stats& st,
                       uint32_t entry_pc, uint32_t code_base, uint32_t code_size,
                       bool entry_thumb)
{
    std::string out;
    char buf[256];
    std::snprintf(buf, sizeof buf,
                  "; psds x86-64 jit disassembly dump\n"
                  "; guest image 0x%08x..0x%08x %s, %u insns, %u blocks, %u host bytes\n"
                  "; entry guest 0x%08x %c\n",
                  code_base, code_base + code_size, entry_thumb ? "thumb" : "arm", st.insns,
                  st.blocks, st.host_bytes, entry_pc, entry_thumb ? 'T' : 'A');
    out += buf;
    for (size_t i = 0; i < lines.size(); ++i)
    {
        const AsmLine& l = lines[i];
        if (l.len == 0)
        {
            std::snprintf(buf, sizeof buf, "%s\n", l.text);
            out += buf;
            continue;
        }
        int n = std::snprintf(buf, sizeof buf, "%08x  ", l.off);
        for (unsigned b = 0; b < l.len; ++b)
            n += std::snprintf(buf + n, sizeof buf - (size_t)n, "%02x ", l.bytes[b]);
        for (unsigned b = l.len; b < 8; ++b)
            n += std::snprintf(buf + n, sizeof buf - (size_t)n, "   ");
        std::snprintf(buf + n, sizeof buf - (size_t)n, " %s\n", l.text);
        out += buf;
    }
    return out;
}

} // namespace

size_t Codegen::emit(uint8_t* buf, size_t cap)
{
    if (!lowered_)
    {
        error_ = "emit() before lower()";
        return 0;
    }
    Asm a(buf, cap);
    insn_host_off_.assign(insns_.size(), 0);

    std::vector<std::pair<size_t, uint32_t>> block_fixups; // (disp offset, block id)
    std::vector<size_t> epilogue_fixups;
    std::vector<size_t> unresolved_fixups;
    std::vector<size_t> dispatch_fixups;

    // --- prologue ---------------------------------------------------------
    a.push(RBP);
    a.mov_rr64(RBP, RSP);
    a.push(R13);
    a.push(R12); // keeps rsp 16-byte aligned at every call (SysV)
    a.mov_rr64(R13, RDI);
    const size_t entry_jmp = a.jmp();

    // --- blocks -----------------------------------------------------------
    for (uint32_t id = 0; id < blocks_.size(); ++id)
    {
        LirBlock& blk = blocks_[id];
        const uint32_t pc = blk.guest_pc;
        const Insn& in = insns_[blk.insn_id];
        blk.host_off = (uint32_t)a.size();
        insn_host_off_[blk.insn_id] = blk.host_off;

        // Guest-side mapping line for the debug server: the exact trace.h line
        // (so paths can be diffed line by line against a guest trace).
        {
            char g[96];
            char line[176];
            format_insn(in, g, sizeof g);
            std::snprintf(line, sizeof line, "; guest %08x %c %08x %s", pc,
                          insn_modes_[blk.insn_id] ? 'T' : 'A', in.raw, g);
            a.comment(line);
        }

        size_t guard_skip_disp = 0;
        bool has_guard_skip = false;

        for (size_t k = 0; k < blk.insts.size(); ++k)
        {
            const LirInst& li = blk.insts[k];
            switch (li.op)
            {
            case LirOp::Enter:
                a.mov_rr64(RDI, R13);
                a.mov_ri(RSI, li.aux);
                a.movabs(RAX, (uint64_t)(uintptr_t)&jit_enter);
                a.call_r(RAX);
                a.cmp_al(2);
                epilogue_fixups.push_back(a.jcc(CC_E));
                if (blk.guarded)
                {
                    a.test_al();
                    // al == 0 = condition passed (run the body); != 0 = skip.
                    guard_skip_disp = a.jcc(CC_NE);
                    has_guard_skip = true;
                }
                break;

            case LirOp::Const:
                a.mov_ri(RAX, li.imm);
                a.mov_mr(R13, slot_off(li.dst), RAX);
                break;

            case LirOp::Move:
            case LirOp::IsZero:
                a.mov_rm(RAX, R13, slot_off(li.a));
                if (li.op == LirOp::IsZero)
                {
                    a.test_rr(RAX, RAX);
                    a.setcc(CC_E, 0);
                    a.movzx8(RAX, 0);
                }
                a.mov_mr(R13, slot_off(li.dst), RAX);
                break;

            case LirOp::GetReg:
                a.mov_rm(RAX, R13, reg_off(li.aux));
                a.mov_mr(R13, slot_off(li.dst), RAX);
                break;

            case LirOp::SetReg:
                a.mov_rm(RAX, R13, slot_off(li.a));
                a.mov_mr(R13, (li.aux == 0x20u) ? kOffCpsr : reg_off(li.aux & 15u), RAX);
                break;

            case LirOp::GetCpsr:
                a.mov_rm(RAX, R13, kOffCpsr);
                a.mov_mr(R13, slot_off(li.dst), RAX);
                break;

            case LirOp::GetCarry:
                a.mov_rm(RAX, R13, kOffCpsr);
                a.shift_ci(5, RAX, 29); // shr 29
                a.alu_ri32(4, RAX, 1);  // and 1
                a.mov_mr(R13, slot_off(li.dst), RAX);
                break;

            case LirOp::GetOverflow:
                a.mov_rm(RAX, R13, kOffCpsr);
                a.shift_ci(5, RAX, 28);
                a.alu_ri32(4, RAX, 1);
                a.mov_mr(R13, slot_off(li.dst), RAX);
                break;

            case LirOp::SetNzcv:
            {
                // Gated by the effective S bit (Thumb IT suppression).
                size_t gate = 0;
                const bool gated = li.aux != 0;
                if (gated)
                {
                    a.cmp_mi8(R13, kOffEffS, 0);
                    gate = a.jcc(CC_E);
                }
                a.mov_rm(RAX, R13, slot_off(li.a));
                a.shift_ci(4, RAX, 28); // shl 28
                a.mov_rm(RCX, R13, kOffCpsr);
                a.alu_ri32(4, RCX, 0x0FFFFFFFu);
                a.alu_rr(1, RAX, RCX); // or
                a.mov_mr(R13, kOffCpsr, RAX);
                if (gated)
                    a.patch(gate, a.size());
                break;
            }

            case LirOp::MakeFlags:
                a.mov_rm(RAX, R13, slot_off(li.a)); // N
                a.shift_ci(4, RAX, 3);
                a.mov_rr(R8, RAX);
                a.mov_rm(RAX, R13, slot_off(li.b)); // Z
                a.shift_ci(4, RAX, 2);
                a.alu_rr(1, R8, RAX);
                a.mov_rm(RAX, R13, slot_off(li.c)); // C
                a.shift_ci(4, RAX, 1);
                a.alu_rr(1, R8, RAX);
                a.mov_rm(RAX, R13, slot_off(li.d)); // V
                a.alu_rr(1, R8, RAX);
                a.mov_rr(RAX, R8);
                a.mov_mr(R13, slot_off(li.dst), RAX);
                break;

            case LirOp::Add:
            case LirOp::Sub:
            case LirOp::And:
            case LirOp::Or:
            case LirOp::Eor:
            {
                const int w = li.op == LirOp::Add   ? 0
                              : li.op == LirOp::Or  ? 1
                              : li.op == LirOp::And ? 4
                              : li.op == LirOp::Sub ? 5
                                                    : 6;
                a.mov_rm(RAX, R13, slot_off(li.a));
                a.mov_rm(RCX, R13, slot_off(li.b));
                a.alu_rr(w, RAX, RCX);
                a.mov_mr(R13, slot_off(li.dst), RAX);
                break;
            }

            case LirOp::Bic:
            case LirOp::Orn:
                a.mov_rm(RAX, R13, slot_off(li.a));
                a.mov_rm(RCX, R13, slot_off(li.b));
                a.not_(RCX);
                a.alu_rr(li.op == LirOp::Bic ? 4 : 1, RAX, RCX);
                a.mov_mr(R13, slot_off(li.dst), RAX);
                break;

            case LirOp::Not:
            case LirOp::Neg:
                a.mov_rm(RAX, R13, slot_off(li.a));
                if (li.op == LirOp::Not)
                    a.not_(RAX);
                else
                    a.neg_(RAX);
                a.mov_mr(R13, slot_off(li.dst), RAX);
                break;

            case LirOp::Lsl:
            case LirOp::Lsr:
            case LirOp::Asr:
            case LirOp::Ror:
            {
                const int which = li.op == LirOp::Lsl   ? 4
                                  : li.op == LirOp::Lsr ? 5
                                  : li.op == LirOp::Asr ? 7
                                                        : 1;
                a.mov_rm(RAX, R13, slot_off(li.a));
                a.shift_ci(which, RAX, (uint8_t)li.imm);
                a.mov_mr(R13, slot_off(li.dst), RAX);
                break;
            }

            case LirOp::Shifter:
                a.mov_ri(RDI, li.aux);
                a.mov_rm(RSI, R13, slot_off(li.a));
                a.mov_rm(RDX, R13, slot_off(li.b));
                a.mov_rm(RCX, R13, slot_off(li.c));
                a.movabs(RAX, (uint64_t)(uintptr_t)&jit_shifter);
                a.call_r(RAX);
                a.mov_mr(R13, slot_off(li.dst), RAX);
                a.shift_ci64(5, RAX, 32); // shr 32 -> carry out
                a.mov_mr(R13, slot_off(li.dst2), RAX);
                break;

            case LirOp::Mul:
                a.mov_rm(RAX, R13, slot_off(li.a));
                a.mov_rm(RCX, R13, slot_off(li.b));
                a.imul_rr(RAX, RCX);
                a.mov_mr(R13, slot_off(li.dst), RAX);
                break;

            case LirOp::Mla:
                a.mov_rm(RAX, R13, slot_off(li.a));
                a.mov_rm(RCX, R13, slot_off(li.b));
                a.imul_rr(RAX, RCX);
                a.mov_rm(RDX, R13, slot_off(li.c));
                a.alu_rr(0, RAX, RDX);
                a.mov_mr(R13, slot_off(li.dst), RAX);
                break;

            case LirOp::Mls:
                a.mov_rm(RAX, R13, slot_off(li.a));
                a.mov_rm(RCX, R13, slot_off(li.b));
                a.imul_rr(RAX, RCX);
                a.mov_rm(RDX, R13, slot_off(li.c));
                a.alu_rr(5, RDX, RAX); // c - a*b
                a.mov_mr(R13, slot_off(li.dst), RDX);
                break;

            case LirOp::UMull:
            case LirOp::UMlal:
            case LirOp::SMull:
            case LirOp::SMlal:
                a.mov_rm(RAX, R13, slot_off(li.a));
                a.mov_rm(RCX, R13, slot_off(li.b));
                if (li.op == LirOp::SMull || li.op == LirOp::SMlal)
                {
                    a.movsxd(RAX, RAX);
                    a.movsxd(RCX, RCX);
                }
                a.imul_rr64(RAX, RCX);
                if (li.op == LirOp::UMlal || li.op == LirOp::SMlal)
                {
                    a.mov_rm(RDX, R13, slot_off(li.d));
                    a.shift_ci64(4, RDX, 32); // acc hi << 32
                    a.mov_rm(RCX, R13, slot_off(li.c));
                    a.alu_rr64(1, RDX, RCX); // | acc lo
                    a.alu_rr64(0, RAX, RDX); // + product
                }
                a.mov_mr(R13, slot_off(li.dst), RAX); // lo
                a.mov_rr64(RDX, RAX);
                a.shift_ci64(5, RDX, 32); // hi
                a.mov_mr(R13, slot_off(li.dst2), RDX);
                break;

            case LirOp::Clz:
                a.mov_rm(RAX, R13, slot_off(li.a));
                a.test_rr(RAX, RAX);
                {
                    const size_t to_zero = a.jcc(CC_E);
                    a.bsr(RCX, RAX);
                    a.mov_ri(RAX, 31);
                    a.alu_rr(5, RAX, RCX); // 31 - msb index
                    const size_t to_end = a.jmp();
                    a.patch(to_zero, a.size());
                    a.mov_ri(RAX, 32);
                    a.patch(to_end, a.size());
                }
                a.mov_mr(R13, slot_off(li.dst), RAX);
                break;

            case LirOp::AddFlags:
            case LirOp::SubFlags:
            {
                // dst = x + y + cin (SubFlags: x + ~y + 1); dst2 = NZCV nibble
                // with the exact ARM carry/overflow formulas of interp.cpp.
                a.mov_rm(R8, R13, slot_off(li.a));  // x
                a.mov_rm(R9, R13, slot_off(li.b));  // y
                a.mov_rr(R11, R9);                  // original y for V
                a.mov_rm(R10, R13, slot_off(li.c)); // carry in
                if (li.op == LirOp::SubFlags)
                {
                    a.not_(R9);
                    a.mov_ri(R10, 1);
                }
                a.alu_rr64(0, R8, R9);
                a.alu_rr64(0, R8, R10); // full in r8 (33 bits)
                a.mov_rr(RAX, R8);      // result
                a.mov_mr(R13, slot_off(li.dst), RAX);
                a.mov_rr(RDX, RAX);
                a.shift_ci(5, RDX, 31);
                a.shift_ci(4, RDX, 3); // N at bit 3
                a.test_rr(RAX, RAX);
                a.setcc(CC_E, 1);
                a.movzx8(RCX, 1);
                a.shift_ci(4, RCX, 2); // Z at bit 2
                a.alu_rr(1, RDX, RCX);
                a.shift_ci64(5, R8, 32); // C in r8
                a.shift_ci(4, R8, 1);    // C at bit 1
                a.alu_rr(1, RDX, R8);
                a.mov_rm(RCX, R13, slot_off(li.a)); // V = ((~(x^y) & (x^result)) >> 31) & 1 (add),
                a.mov_rr(R10, RCX);                 // ((x^y) & (x^result)) >> 31 & 1 (sub)
                a.alu_rr(6, R10, R11); // x ^ y
                if (li.op == LirOp::AddFlags)
                    a.not_(R10);
                a.alu_rr(6, RCX, RAX); // x ^ result
                a.alu_rr(4, R10, RCX);
                a.shift_ci(5, R10, 31); // V at bit 0
                a.alu_rr(1, RDX, R10);
                a.mov_mr(R13, slot_off(li.dst2), RDX);
                break;
            }

            case LirOp::Load:
                a.mov_rr64(RDI, R13);
                a.mov_rm(RSI, R13, slot_off(li.a));
                a.mov_ri(RDX, li.aux);
                a.mov_ri(RCX, li.aux2);
                a.movabs(RAX, (uint64_t)(uintptr_t)&jit_read);
                a.call_r(RAX);
                a.mov_mr(R13, slot_off(li.dst), RAX);
                a.shift_ci64(5, RAX, 32);
                a.test_rr(RAX, RAX);
                epilogue_fixups.push_back(a.jcc(CC_E)); // fault: halt record set
                break;

            case LirOp::Store:
                a.mov_rr64(RDI, R13);
                a.mov_rm(RSI, R13, slot_off(li.a));
                a.mov_rm(RDX, R13, slot_off(li.b));
                a.mov_ri(RCX, li.aux);
                a.mov_ri(R8, li.aux2);
                a.movabs(RAX, (uint64_t)(uintptr_t)&jit_write);
                a.call_r(RAX);
                a.shift_ci64(5, RAX, 32);
                a.test_rr(RAX, RAX);
                epilogue_fixups.push_back(a.jcc(CC_E));
                break;

            case LirOp::Swi:
                a.mov_rr64(RDI, R13);
                a.mov_ri(RSI, li.aux);
                a.movabs(RAX, (uint64_t)(uintptr_t)&jit_swi);
                a.call_r(RAX);
                a.test_al();
                epilogue_fixups.push_back(a.jcc(CC_E)); // hook declined: halted
                break;

            case LirOp::SetItState:
                a.mov_mi8(R13, kOffItCond + 0, (uint8_t)(li.imm >> 24));
                a.mov_mi8(R13, kOffItCond + 1, (uint8_t)(li.imm >> 16));
                a.mov_mi8(R13, kOffItCond + 2, (uint8_t)(li.imm >> 8));
                a.mov_mi8(R13, kOffItCond + 3, (uint8_t)li.imm);
                a.mov_mi8(R13, kOffItLen, (uint8_t)li.aux);
                a.mov_mi8(R13, kOffItPos, 0);
                break;

            case LirOp::ClearIt:
                a.mov_mi8(R13, kOffItLen, 0);
                a.mov_mi8(R13, kOffItPos, 0);
                break;

            case LirOp::SetThumb:
                a.mov_rm(RAX, R13, slot_off(li.a));
                a.alu_ri32(4, RAX, 1);
                a.shift_ci(4, RAX, 5);
                a.mov_rm(RCX, R13, kOffCpsr);
                a.alu_ri32(4, RCX, ~0x20u);
                a.alu_rr(1, RAX, RCX);
                a.mov_mr(R13, kOffCpsr, RAX);
                break;

            case LirOp::SetPc:
                a.mov_rm(RAX, R13, slot_off(li.a));
                a.mov_mr(R13, reg_off(15), RAX);
                break;

            case LirOp::Exit:
                a.mov_mi8(R13, kOffHaltHalt, (uint8_t)li.aux);
                a.mov_mi32(R13, kOffHaltPc, li.imm);
                a.mov_mi8(R13, kOffHaltOp, (uint8_t)li.aux2);
                a.mov_rm(RAX, R13, kOffSteps);
                a.mov_mr64(R13, kOffHaltSteps, RAX);
                epilogue_fixups.push_back(a.jmp());
                break;

            case LirOp::Nop:
            case LirOp::Goto:
            case LirOp::CondJump:
            case LirOp::JumpIndirect:
                break;
            }
        }

        // Terminator.
        switch (blk.term.kind)
        {
        case LirTermKind::Goto:
            if (blk.term.clears_it)
            {
                a.mov_mi8(R13, kOffItLen, 0);
                a.mov_mi8(R13, kOffItPos, 0);
            }
            emit_jump_to_block(a, blk.term.target, blk.term.target_pc, block_fixups,
                               unresolved_fixups);
            break;

        case LirTermKind::CondJump:
            a.mov_rm(RAX, R13, slot_off(blk.term.cond));
            a.test_rr(RAX, RAX);
            {
                const size_t skip = a.jcc(CC_E);
                if (blk.term.clears_it)
                {
                    a.mov_mi8(R13, kOffItLen, 0);
                    a.mov_mi8(R13, kOffItPos, 0);
                }
                emit_jump_to_block(a, blk.term.target, blk.term.target_pc, block_fixups,
                                   unresolved_fixups);
                a.patch(skip, a.size());
                emit_jump_to_block(a, blk.term.fall, blk.guard_fail_pc, block_fixups,
                                   unresolved_fixups);
            }
            break;

        case LirTermKind::JumpIndirect:
            dispatch_fixups.push_back(a.jmp());
            break;

        case LirTermKind::Exit:
            a.mov_mi8(R13, kOffHaltHalt, (uint8_t)blk.term.halt_kind);
            a.mov_mi32(R13, kOffHaltPc, blk.term.halt_pc);
            a.mov_mi8(R13, kOffHaltOp, (uint8_t)blk.term.halt_op);
            a.mov_rm(RAX, R13, kOffSteps);
            a.mov_mr64(R13, kOffHaltSteps, RAX);
            epilogue_fixups.push_back(a.jmp());
            break;
        }

        // Guard-fail edge: skipped body -> continue at the fallthrough pc.
        // Emitted after the terminator (unreachable by fallthrough).
        if (has_guard_skip)
        {
            const size_t stub = a.size();
            emit_jump_to_block(a, blk.guard_fail, blk.guard_fail_pc, block_fixups,
                               unresolved_fixups);
            a.patch(guard_skip_disp, stub);
        }
    }

    // --- dispatch stub ----------------------------------------------------
    const size_t dispatch_off = a.size();
    a.mov_rr64(RDI, R13);
    a.movabs(RAX, (uint64_t)(uintptr_t)&jit_lookup);
    a.call_r(RAX);
    a.test_rr64(RAX, RAX);
    const size_t to_unresolved = a.jcc(CC_E);
    a.jmp_r(RAX);

    // --- unresolved target report ----------------------------------------
    const size_t unresolved_off = a.size();
    a.mov_mi8(R13, kOffUnresolved, 1);
    epilogue_fixups.push_back(a.jmp());

    // --- epilogue ---------------------------------------------------------
    const size_t epilogue_off = a.size();
    a.pop_(R12);
    a.pop_(R13);
    a.pop_(RBP);
    a.ret();

    // --- fixup resolution -------------------------------------------------
    a.patch(entry_jmp, blocks_[entry_block_].host_off);
    for (size_t i = 0; i < block_fixups.size(); ++i)
        a.patch(block_fixups[i].first, blocks_[block_fixups[i].second].host_off);
    for (size_t i = 0; i < epilogue_fixups.size(); ++i)
        a.patch(epilogue_fixups[i], epilogue_off);
    for (size_t i = 0; i < unresolved_fixups.size(); ++i)
        a.patch(unresolved_fixups[i], unresolved_off);
    for (size_t i = 0; i < dispatch_fixups.size(); ++i)
        a.patch(dispatch_fixups[i], dispatch_off);
    a.patch(to_unresolved, unresolved_off);

    if (!a.ok())
    {
        error_ = "emitted code does not fit the caller-supplied buffer";
        return 0;
    }

    // --- dispatch table (host offsets; base pointer filled at run time) ---
    dispatch_pcs_.clear();
    dispatch_offs_.clear();
    dispatch_modes_.clear();
    std::vector<uint32_t> order(insns_.size());
    for (uint32_t i = 0; i < order.size(); ++i)
        order[i] = i;
    for (uint32_t i = 0; i < order.size(); ++i)
        for (uint32_t j = i + 1; j < order.size(); ++j)
            if (insn_pcs_[order[j]] < insn_pcs_[order[i]])
            {
                const uint32_t t = order[i];
                order[i] = order[j];
                order[j] = t;
            }
    for (uint32_t i = 0; i < order.size(); ++i)
    {
        dispatch_pcs_.push_back(insn_pcs_[order[i]]);
        dispatch_offs_.push_back(insn_host_off_[order[i]]);
        dispatch_modes_.push_back(insn_modes_[order[i]] ? 1u : 0u);
    }

    emitted_size_ = a.size();
    call_sites_ = a.call_sites();
    misaligned_calls_ = a.misaligned_calls();
    emitted_ = true;

    // Disassembly dump of the emitted bytes (debug server: guest <-> host map).
    if (buf != nullptr)
    {
        const Stats st = stats();
        dump_text_ = build_dump(a.lines(), st, insn_pcs_[entry_block_], code_base_,
                                code_size_, insn_modes_[entry_block_] != 0);
    }
    return emitted_size_;
}

Codegen::Stats Codegen::stats() const
{
    Stats st;
    st.insns = (uint32_t)insns_.size();
    st.blocks = (uint32_t)blocks_.size();
    for (size_t i = 0; i < blocks_.size(); ++i)
        st.lir_insts += (uint32_t)blocks_[i].insts.size();
    st.host_bytes = (uint32_t)emitted_size_;
    for (size_t i = 0; i < blocks_.size(); ++i)
    {
        const LirBlock& b = blocks_[i];
        if (b.guard_fail == kNoBlock)
            ++st.unresolved_sites;
        if (b.term.kind == LirTermKind::Goto && b.term.target == kNoBlock)
            ++st.unresolved_sites;
    }
    return st;
}

std::string Codegen::dump() const
{
    return dump_text_;
}

// ---------------------------------------------------------------------------
// Execution harness.
// ---------------------------------------------------------------------------
JitEngine::JitEngine()
{
    state_.trace = &trace;
}

JitEngine::~JitEngine()
{
    if (code_ != nullptr)
        munmap(code_, code_cap_);
}

bool JitEngine::compile(GuestMemory& mem, uint32_t code_base, uint32_t code_size,
                        uint32_t entry, bool thumb)
{
    error_.clear();
    if (!codegen_.lower(mem, code_base, code_size, entry, thumb))
    {
        error_ = codegen_.error();
        return false;
    }
    const size_t need = codegen_.emit(nullptr, 0);
    if (need == 0)
    {
        error_ = codegen_.error();
        return false;
    }
    const size_t page = (size_t)sysconf(_SC_PAGESIZE);
    code_cap_ = ((need + page - 1) / page) * page;
    void* p = mmap(nullptr, code_cap_, PROT_READ | PROT_WRITE,
                   MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (p == MAP_FAILED)
    {
        error_ = "mmap failed for the code buffer";
        code_cap_ = 0;
        return false;
    }
    code_ = (uint8_t*)p;
    if (codegen_.emit(code_, code_cap_) == 0)
    {
        error_ = codegen_.error();
        munmap(code_, code_cap_);
        code_ = nullptr;
        code_cap_ = 0;
        return false;
    }
    // W^X: the buffer was RW while emitting; flip to RX before it can run.
    if (mprotect(code_, code_cap_, PROT_READ | PROT_EXEC) != 0)
    {
        error_ = "mprotect(RX) failed for the code buffer";
        munmap(code_, code_cap_);
        code_ = nullptr;
        code_cap_ = 0;
        return false;
    }

    dispatch_pcs_ = codegen_.dispatch_pcs();
    dispatch_offs_ = codegen_.dispatch_offs();
    dispatch_modes_ = codegen_.dispatch_modes();
    dispatch_.code = code_;
    dispatch_.guest_pcs = dispatch_pcs_.data();
    dispatch_.host_offs = dispatch_offs_.data();
    dispatch_.modes = dispatch_modes_.data();
    dispatch_.count = (uint32_t)dispatch_pcs_.size();

    state_ = JitState();
    state_.trace = &trace;
    state_.mem = &mem;
    state_.insns = codegen_.insns().data();
    state_.insn_pcs = codegen_.insn_pcs().data();
    state_.dispatch = &dispatch_;
    return true;
}

void JitEngine::reset(uint32_t entry, uint32_t sp, bool thumb)
{
    state_.cpu = Cpu();
    state_.cpu.r[13] = sp;
    state_.cpu.r[15] = entry & ~1u;
    state_.cpu.set_thumb(thumb || (entry & 1u) != 0);
    state_.halt = RunResult();
    state_.steps = 0;
    state_.it_len = 0;
    state_.it_pos = 0;
    state_.exit_unresolved = 0;
    state_.eff_s = 0;
}

JitRunResult JitEngine::run(uint64_t max_steps)
{
    JitRunResult res;
    if (code_ == nullptr)
    {
        res.run.halt = Halt::None;
        return res;
    }
    state_.halt = RunResult();
    state_.exit_unresolved = 0;
    const uint64_t start = state_.steps;
    state_.step_limit = start + max_steps;

    JitEntryFn fn = nullptr;
    void* p = code_;
    std::memcpy(&fn, &p, sizeof fn);
    fn(&state_);

    res.run = state_.halt;
    res.run.steps = state_.steps - start;
    if (state_.exit_unresolved != 0)
    {
        res.unresolved = true;
        res.unresolved_pc = state_.cpu.r[15];
    }
    if (res.run.halt == Halt::None && !res.unresolved)
        res.run.halt = Halt::Running;
    return res;
}

} // namespace recomp
} // namespace psds
