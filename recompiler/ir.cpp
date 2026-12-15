/*
 * PSDS recompiler - IR disassembly text (used for instruction trace output).
 * Copyright (C) 2026 BlackBearReloaded
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The output format is deliberately stable: one instruction renders as
 *   <mnemonic>{cond}{s} <operands>
 * e.g. "ldrneh r0, [r1, #-2]!", "stmdb sp!, {r3, lr}", "bl 0x00100004".
 * C++17, no exceptions.
 */
#include "ir.h"

#include <cstdarg>
#include <cstdio>
#include <cstring>

namespace psds {
namespace recomp {
namespace {

const char* const kRegNames[16] = {
    "r0", "r1", "r2", "r3", "r4", "r5", "r6", "r7",
    "r8", "r9", "r10", "r11", "r12", "sp", "lr", "pc",
};

const char* const kCondNames[16] = {
    "eq", "ne", "cs", "cc", "mi", "pl", "vs", "vc",
    "hi", "ls", "ge", "lt", "gt", "le", "", "nv",
};

const char* const kShiftNames[4] = {"lsl", "lsr", "asr", "ror"};

const char* const kModeNames[4] = {"ia", "ib", "da", "db"};

const char* reg_name(unsigned n) { return kRegNames[n & 15u]; }

// Small bounded string builder: snprintf appends, never overflows.
struct Fmt
{
    char* buf;
    unsigned cap;
    unsigned len;

    Fmt(char* b, unsigned c) : buf(b), cap(c), len(0)
    {
        if (cap > 0)
            buf[0] = '\0';
    }

    void add(const char* text)
    {
        if (cap == 0 || len >= cap - 1)
            return;
        int n = std::snprintf(buf + len, cap - len, "%s", text);
        if (n > 0)
            len += (unsigned)n;
        if (len > cap - 1)
            len = cap - 1;
    }

    void addf(const char* fmt, ...) __attribute__((format(printf, 2, 3)))
    {
        if (cap == 0 || len >= cap - 1)
            return;
        va_list ap;
        va_start(ap, fmt);
        int n = std::vsnprintf(buf + len, cap - len, fmt, ap);
        va_end(ap);
        if (n > 0)
            len += (unsigned)n;
        if (len > cap - 1)
            len = cap - 1;
    }
};

void format_shift(Fmt& f, const Insn& in, bool with_comma)
{
    if (in.shift == ShiftType::Lsl && in.shift_imm == 0 && !in.shift_by_reg)
        return; // no shift
    if (in.shift == ShiftType::Ror && in.shift_imm == 0 && !in.shift_by_reg)
    {
        f.add(with_comma ? ", rrx" : "rrx");
        return;
    }
    f.add(with_comma ? ", " : " ");
    f.add(kShiftNames[(unsigned)in.shift & 3u]);
    if (in.shift_by_reg)
        f.addf(" %s", reg_name(in.rs));
    else if ((in.shift == ShiftType::Lsr || in.shift == ShiftType::Asr) && in.shift_imm == 0)
        f.add(" #32"); // encoded as 0
    else
        f.addf(" #%u", (unsigned)in.shift_imm);
}

void format_op2(Fmt& f, const Insn& in)
{
    if (in.op2_imm)
    {
        f.addf("#0x%x", in.imm);
        return;
    }
    f.add(reg_name(in.rm));
    format_shift(f, in, true);
}

void format_reglist(Fmt& f, uint16_t list)
{
    f.add("{");
    bool first = true;
    for (unsigned i = 0; i < 16; ++i)
    {
        if ((list & (1u << i)) == 0)
            continue;
        if (!first)
            f.add(", ");
        f.add(reg_name(i));
        first = false;
    }
    f.add("}");
}

void format_ldst_addr(Fmt& f, const Insn& in, bool two_regs)
{
    // [Rn, #off] / [Rn, #off]! / [Rn], #off / [Rn, Rm, lsl #n]
    f.addf("[%s", reg_name(in.rn));
    if (in.pre)
    {
        if (in.reg_offset)
        {
            f.add(", ");
            f.add(reg_name(in.rm));
            format_shift(f, in, true);
        }
        else if (in.imm != 0 || two_regs)
        {
            f.addf(", #%s0x%x", in.up ? "" : "-", in.imm);
        }
        f.add("]");
        if (in.w)
            f.add("!");
    }
    else
    {
        f.add("], ");
        if (in.reg_offset)
        {
            f.add(reg_name(in.rm));
        }
        else
        {
            f.addf("#%s0x%x", in.up ? "" : "-", in.imm);
        }
    }
}

} // namespace

const char* op_name(Op op)
{
    switch (op)
    {
    case Op::Undefined: return "udf";
    case Op::And: return "and";
    case Op::Eor: return "eor";
    case Op::Sub: return "sub";
    case Op::Rsb: return "rsb";
    case Op::Add: return "add";
    case Op::Adc: return "adc";
    case Op::Sbc: return "sbc";
    case Op::Rsc: return "rsc";
    case Op::Tst: return "tst";
    case Op::Teq: return "teq";
    case Op::Cmp: return "cmp";
    case Op::Cmn: return "cmn";
    case Op::Orr: return "orr";
    case Op::Mov: return "mov";
    case Op::Bic: return "bic";
    case Op::Mvn: return "mvn";
    case Op::Orn: return "orn";
    case Op::Movt: return "movt";
    case Op::Lsl: return "lsl";
    case Op::Lsr: return "lsr";
    case Op::Asr: return "asr";
    case Op::Ror: return "ror";
    case Op::Adr: return "adr";
    case Op::Mul: return "mul";
    case Op::Mla: return "mla";
    case Op::Mls: return "mls";
    case Op::SMull: return "smull";
    case Op::SMlal: return "smlal";
    case Op::UMull: return "umull";
    case Op::UMlal: return "umlal";
    case Op::Ldr: return "ldr";
    case Op::Ldrb: return "ldrb";
    case Op::Ldrh: return "ldrh";
    case Op::Ldrsb: return "ldrsb";
    case Op::Ldrsh: return "ldrsh";
    case Op::Str: return "str";
    case Op::Strb: return "strb";
    case Op::Strh: return "strh";
    case Op::Ldrd: return "ldrd";
    case Op::Strd: return "strd";
    case Op::Ldm: return "ldm";
    case Op::Stm: return "stm";
    case Op::B: return "b";
    case Op::Bl: return "bl";
    case Op::Bx: return "bx";
    case Op::BlxImm: return "blx";
    case Op::Cbz: return "cbz";
    case Op::Cbnz: return "cbnz";
    case Op::Swi: return "svc";
    case Op::Mrs: return "mrs";
    case Op::Msr: return "msr";
    case Op::Clz: return "clz";
    case Op::Nop: return "nop";
    case Op::It: return "it";
    case Op::Cdp: return "cdp";
    case Op::Mcr: return "mcr";
    case Op::Mrc: return "mrc";
    case Op::Ldc: return "ldc";
    case Op::Stc: return "stc";
    }
    return "udf";
}

const char* kind_name(Kind kind)
{
    switch (kind)
    {
    case Kind::Unallocated: return "Unallocated";
    case Kind::DataProc: return "DataProc";
    case Kind::Mul: return "Mul";
    case Kind::LdSt: return "LdSt";
    case Kind::LdStMulti: return "LdStMulti";
    case Kind::Branch: return "Branch";
    case Kind::Swi: return "Swi";
    case Kind::Psr: return "Psr";
    case Kind::Hint: return "Hint";
    case Kind::Coproc: return "Coproc";
    }
    return "Unallocated";
}

void format_insn(const Insn& in, char* buf, unsigned cap)
{
    Fmt f(buf, cap);
    const bool writes_flags = in.s;
    f.add(op_name(in.op));
    f.add(kCondNames[(unsigned)in.cond & 15u]);
    if (writes_flags && in.op != Op::It && in.op != Op::Swi)
        f.add("s");

    switch (in.op)
    {
    case Op::And: case Op::Eor: case Op::Sub: case Op::Rsb: case Op::Add:
    case Op::Adc: case Op::Sbc: case Op::Rsc: case Op::Orr: case Op::Bic:
        if (in.two_op)
            f.addf(" %s, ", reg_name(in.rd));
        else
            f.addf(" %s, %s, ", reg_name(in.rd), reg_name(in.rn));
        format_op2(f, in);
        break;

    case Op::Tst: case Op::Teq: case Op::Cmp: case Op::Cmn:
        f.addf(" %s, ", reg_name(in.rn));
        format_op2(f, in);
        break;

    case Op::Mov: case Op::Mvn: case Op::Orn:
        f.addf(" %s, ", reg_name(in.rd));
        format_op2(f, in);
        break;

    case Op::Movt:
        f.addf(" %s, #0x%x", reg_name(in.rd), in.imm);
        break;

    case Op::Clz:
        f.addf(" %s, %s", reg_name(in.rd), reg_name(in.rm));
        break;

    case Op::Lsl: case Op::Lsr: case Op::Asr: case Op::Ror:
        if (in.shift_by_reg)
        {
            if (in.rm == in.rd)
                f.addf(" %s, %s", reg_name(in.rd), reg_name(in.rs));
            else
                f.addf(" %s, %s, %s", reg_name(in.rd), reg_name(in.rm), reg_name(in.rs));
        }
        else
        {
            if ((in.shift == ShiftType::Lsr || in.shift == ShiftType::Asr) &&
                in.shift_imm == 0)
                f.addf(" %s, %s, #32", reg_name(in.rd), reg_name(in.rm));
            else
                f.addf(" %s, %s, #%u", reg_name(in.rd), reg_name(in.rm),
                       (unsigned)in.shift_imm);
        }
        break;

    case Op::Adr:
        f.addf(" %s, #%s0x%x", reg_name(in.rd), in.up ? "" : "-", in.imm);
        break;

    case Op::Mul:
        if (in.thumb && in.size == 2)
            f.addf(" %s, %s", reg_name(in.rd), reg_name(in.rn)); // Thumb 2-operand
        else
            f.addf(" %s, %s, %s", reg_name(in.rd), reg_name(in.rn), reg_name(in.rm));
        break;

    case Op::Mla: case Op::Mls:
        f.addf(" %s, %s, %s, %s", reg_name(in.rd), reg_name(in.rn), reg_name(in.rm),
               reg_name(in.rs));
        break;

    case Op::SMull: case Op::SMlal: case Op::UMull: case Op::UMlal:
        f.addf(" %s, %s, %s, %s", reg_name(in.rd), reg_name(in.rdhi), reg_name(in.rn),
               reg_name(in.rm));
        break;

    case Op::Ldr: case Op::Ldrb: case Op::Ldrh: case Op::Ldrsb: case Op::Ldrsh:
    case Op::Str: case Op::Strb: case Op::Strh:
        f.addf(" %s, ", reg_name(in.rd));
        format_ldst_addr(f, in, false);
        break;

    case Op::Ldrd: case Op::Strd:
        f.addf(" %s, %s, ", reg_name(in.rd), reg_name(in.rdhi));
        format_ldst_addr(f, in, true);
        break;

    case Op::Ldm: case Op::Stm:
        f.addf("%s %s%s, ", kModeNames[(unsigned)in.addr_mode & 3u], reg_name(in.rn),
               in.w ? "!" : "");
        format_reglist(f, in.reglist);
        break;

    case Op::B: case Op::Bl:
        f.addf(" 0x%08x", in.imm);
        break;

    case Op::Cbz: case Op::Cbnz:
        f.addf(" %s, 0x%08x", reg_name(in.rm), in.imm);
        break;

    case Op::BlxImm:
        f.addf(" 0x%08x", in.imm);
        break;

    case Op::Bx:
        f.addf(" %s", reg_name(in.rm));
        break;

    case Op::Swi:
        f.addf(" #0x%x", in.imm);
        break;

    case Op::Mrs:
        f.addf(" %s, cpsr", reg_name(in.rd));
        break;

    case Op::Msr:
    {
        f.add(" cpsr_");
        unsigned mask = in.rn; // field mask lives in rn for msr
        if ((mask & 8u) != 0)
            f.add("f");
        if ((mask & 4u) != 0)
            f.add("s");
        if ((mask & 2u) != 0)
            f.add("x");
        if ((mask & 1u) != 0)
            f.add("c");
        if (in.op2_imm)
            f.addf(", #0x%x", in.imm);
        else
            f.addf(", %s", reg_name(in.rm));
        break;
    }

    case Op::It:
    {
        // imm = firstcond << 4 | mask.
        unsigned mask = in.imm & 0xfu;
        unsigned first = (in.imm >> 4) & 0xfu;
        unsigned k = 4;
        while (k > 0 && ((mask >> (4 - k)) & 1u) == 0)
            --k;
        if (k == 0)
            k = 1;
        f.add(" ");
        f.add("t"); // first slot is always the 'then' form
        for (unsigned slot = 2; slot <= k; ++slot)
        {
            unsigned bit = (mask >> (5u - slot)) & 1u;
            f.add(bit == ((first & 1u)) ? "t" : "e");
        }
        f.addf(" %s", kCondNames[first & 15u]);
        break;
    }

    case Op::Cdp:
        f.addf(" p%u, #%u, c%u, c%u, c%u, #%u", (unsigned)in.cp, (unsigned)in.opc1,
               (unsigned)in.crn, (unsigned)in.rd, (unsigned)in.crm, (unsigned)in.opc2);
        break;

    case Op::Mcr: case Op::Mrc:
        f.addf(" p%u, #%u, %s, c%u, c%u, #%u", (unsigned)in.cp, (unsigned)in.opc1,
               reg_name(in.rd), (unsigned)in.crn, (unsigned)in.crm, (unsigned)in.opc2);
        break;

    case Op::Ldc: case Op::Stc:
        f.addf(" p%u, c%u, [%s]", (unsigned)in.cp, (unsigned)in.crn, reg_name(in.rn));
        break;

    case Op::Nop:
    case Op::Undefined:
        break;
    }
}

} // namespace recomp
} // namespace psds
