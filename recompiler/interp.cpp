/*
 * PSDS recompiler - IR interpreter implementation.
 * Copyright (C) 2026 BlackBearReloaded
 * SPDX-License-Identifier: GPL-3.0-or-later
 * C++17, no exceptions.
 */
#include "interp.h"

#include "decode.h"

namespace psds {
namespace recomp {
namespace {

struct ShiftResult
{
    uint32_t value;
    uint32_t carry;
};

ShiftResult shift_imm_value(uint32_t value, ShiftType type, unsigned amount, uint32_t carry_in)
{
    ShiftResult r{value, carry_in};
    switch (type)
    {
    case ShiftType::Lsl:
        if (amount == 0)
            return r;
        r.value = value << amount;
        r.carry = value >> (32u - amount);
        return r;
    case ShiftType::Lsr:
        if (amount == 0)
            amount = 32; // lsr #0 encodes lsr #32
        r.value = amount >= 32u ? 0u : (value >> amount);
        r.carry = amount >= 32u ? (value >> 31) : (value >> (amount - 1u));
        return r;
    case ShiftType::Asr:
        if (amount == 0)
            amount = 32; // asr #0 encodes asr #32
        r.value = amount >= 32u ? (uint32_t)((int32_t)value >> 31)
                                : (uint32_t)((int32_t)value >> amount);
        r.carry = amount >= 32u ? (value >> 31) : (value >> (amount - 1u));
        return r;
    case ShiftType::Ror:
        if (amount == 0)
        {
            // rrx
            r.value = (carry_in << 31) | (value >> 1);
            r.carry = value & 1u;
            return r;
        }
        r.value = (value >> amount) | (value << (32u - amount));
        r.carry = value >> (amount - 1u);
        return r;
    }
    return r;
}

ShiftResult shift_reg_value(uint32_t value, ShiftType type, uint32_t amount, uint32_t carry_in)
{
    ShiftResult r{value, carry_in};
    if (amount == 0)
        return r; // register-specified shift of 0: result and carry unchanged
    switch (type)
    {
    case ShiftType::Lsl:
        if (amount < 32u)
        {
            r.value = value << amount;
            r.carry = value >> (32u - amount);
        }
        else
        {
            r.value = 0;
            r.carry = amount == 32u ? (value & 1u) : 0u;
        }
        return r;
    case ShiftType::Lsr:
        if (amount < 32u)
        {
            r.value = value >> amount;
            r.carry = value >> (amount - 1u);
        }
        else
        {
            r.value = 0;
            r.carry = amount == 32u ? (value >> 31) : 0u;
        }
        return r;
    case ShiftType::Asr:
        if (amount < 32u)
        {
            r.value = (uint32_t)((int32_t)value >> amount);
            r.carry = value >> (amount - 1u);
        }
        else
        {
            r.value = (uint32_t)((int32_t)value >> 31);
            r.carry = value >> 31;
        }
        return r;
    case ShiftType::Ror:
    {
        const unsigned a = amount & 31u;
        if (a == 0)
        {
            r.value = value;
            r.carry = value >> 31;
        }
        else
        {
            r.value = (value >> a) | (value << (32u - a));
            r.carry = value >> (a - 1u);
        }
        return r;
    }
    }
    return r;
}

uint32_t clz32(uint32_t v)
{
    if (v == 0)
        return 32;
    uint32_t n = 0;
    while ((v & 0x80000000u) == 0)
    {
        v <<= 1;
        ++n;
    }
    return n;
}

} // namespace

const char* halt_name(Halt h)
{
    switch (h)
    {
    case Halt::None: return "none";
    case Halt::Running: return "step-limit";
    case Halt::Swi: return "swi";
    case Halt::MemFault: return "mem-fault";
    case Halt::Undefined: return "undefined";
    case Halt::Unimplemented: return "unimplemented";
    }
    return "none";
}

bool cond_pass(Cond cond, const Cpu& cpu)
{
    switch (cond)
    {
    case Cond::Eq: return cpu.flag_z();
    case Cond::Ne: return !cpu.flag_z();
    case Cond::Cs: return cpu.flag_c();
    case Cond::Cc: return !cpu.flag_c();
    case Cond::Mi: return cpu.flag_n();
    case Cond::Pl: return !cpu.flag_n();
    case Cond::Vs: return cpu.flag_v();
    case Cond::Vc: return !cpu.flag_v();
    case Cond::Hi: return cpu.flag_c() && !cpu.flag_z();
    case Cond::Ls: return !cpu.flag_c() || cpu.flag_z();
    case Cond::Ge: return cpu.flag_n() == cpu.flag_v();
    case Cond::Lt: return cpu.flag_n() != cpu.flag_v();
    case Cond::Gt: return !cpu.flag_z() && cpu.flag_n() == cpu.flag_v();
    case Cond::Le: return cpu.flag_z() || cpu.flag_n() != cpu.flag_v();
    case Cond::Al: return true;
    case Cond::Nv: return false;
    }
    return false;
}

void Interpreter::reset(uint32_t entry, uint32_t sp, bool thumb)
{
    cpu = Cpu();
    cpu.r[13] = sp;
    cpu.r[15] = entry & ~1u;
    cpu.set_thumb(thumb || (entry & 1u) != 0);
    halt_ = RunResult();
    steps_ = 0;
    clear_it();
}

void Interpreter::clear_it()
{
    it_len_ = 0;
    it_pos_ = 0;
}

void Interpreter::set_halt(Halt h, const Insn& in, uint32_t pc)
{
    if (halt_.halt != Halt::None)
        return;
    halt_.halt = h;
    halt_.pc = pc;
    halt_.op = in.op;
    halt_.steps = steps_;
}

uint32_t Interpreter::read_reg(unsigned rn, uint32_t pc, bool thumb, bool pipeline) const
{
    if (rn == 15u)
        return pc + (thumb ? 4u : 8u);
    (void)pipeline;
    return cpu.r[rn];
}

void Interpreter::write_reg(unsigned rd, uint32_t value, bool interworking)
{
    if (rd == 15u)
    {
        branched_ = true;
        clear_it();
        if (interworking)
        {
            cpu.set_thumb((value & 1u) != 0);
            cpu.r[15] = value & ~1u;
        }
        else
        {
            cpu.r[15] = value & (cpu.thumb() ? ~1u : ~3u);
        }
        return;
    }
    cpu.r[rd] = value;
}

void Interpreter::step()
{
    if (halt_.halt != Halt::None)
        return;
    const uint32_t pc = cpu.r[15];
    const bool thumb = cpu.thumb();
    branched_ = false;

    // Fetch.
    Insn in;
    if (thumb)
    {
        const MemResult h1 = mem.read16(pc);
        if (!h1.ok)
        {
            halt_.halt = Halt::MemFault;
            halt_.pc = pc;
            halt_.fault = h1.fault;
            halt_.fault_addr = pc;
            halt_.steps = steps_;
            return;
        }
        const uint16_t hw1 = (uint16_t)h1.value;
        if (thumb32_prefix(hw1))
        {
            const MemResult h2 = mem.read16(pc + 2);
            if (!h2.ok)
            {
                halt_.halt = Halt::MemFault;
                halt_.pc = pc;
                halt_.fault = h2.fault;
                halt_.fault_addr = pc + 2;
                halt_.steps = steps_;
                return;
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
            halt_.halt = Halt::MemFault;
            halt_.pc = pc;
            halt_.fault = Fault::Misaligned;
            halt_.fault_addr = pc;
            halt_.steps = steps_;
            return;
        }
        const MemResult w = mem.read32(pc);
        if (!w.ok)
        {
            halt_.halt = Halt::MemFault;
            halt_.pc = pc;
            halt_.fault = w.fault;
            halt_.fault_addr = pc;
            halt_.steps = steps_;
            return;
        }
        in = decode_arm(w.value, pc);
    }

    // Thumb IT block: slot conditions override the (absent) cond field.
    // 16-bit Thumb data-processing encodings always carry S=1 in the
    // encoding, but inside an IT block they do NOT update APSR — except
    // CMP/CMN/TST/TEQ, which have no non-flag-setting form. 32-bit
    // Thumb forms keep their explicit S bit.
    if (it_len_ != 0 && in.op != Op::It)
    {
        in.cond = (Cond)it_cond_[it_pos_];
        if (in.size == 2 && in.op != Op::Cmp && in.op != Op::Cmn &&
            in.op != Op::Tst && in.op != Op::Teq)
            in.s = false;
        ++it_pos_;
        if (it_pos_ >= it_len_)
            clear_it();
    }

    trace.record(in, pc);
    ++steps_;

    if (in.op == Op::Undefined)
    {
        set_halt(Halt::Undefined, in, pc);
        return;
    }
    if (in.kind == Kind::Coproc)
    {
        // Decoded for tracing. With a coprocessor hook attached (cp15/vfp via
        // coproc_hook) and the condition passing, the instruction executes;
        // otherwise it halts cleanly. See recompiler/README.md.
        if (coproc_hook_ && cond_pass(in.cond, cpu) && coproc_hook_(coproc_ctx_, in, cpu))
        {
            cpu.r[15] = pc + in.size;
            return;
        }
        set_halt(Halt::Unimplemented, in, pc);
        cpu.r[15] = pc + in.size;
        return;
    }
    if (!cond_pass(in.cond, cpu))
    {
        cpu.r[15] = pc + in.size;
        return;
    }

    execute(in, pc);

    if (!branched_ && halt_.halt == Halt::None)
        cpu.r[15] = pc + in.size;
}

RunResult Interpreter::run(uint64_t max_steps)
{
    const uint64_t start = steps_;
    while (halt_.halt == Halt::None && steps_ - start < max_steps)
        step();
    RunResult res = halt_;
    res.steps = steps_ - start;
    if (res.halt == Halt::None)
        res.halt = Halt::Running;
    return res;
}

void Interpreter::execute(const Insn& in, uint32_t pc)
{
    const bool thumb = cpu.thumb();

    switch (in.kind)
    {
    case Kind::Swi:
    {
        halt_.swi_imm = in.imm;
        if (svc_hook_ != nullptr && svc_hook_(svc_ctx_, cpu, in.imm))
            return;
        set_halt(Halt::Swi, in, pc);
        return;
    }

    case Kind::Hint:
        if (in.op == Op::It)
        {
            const unsigned mask = in.imm & 0xFu;
            const unsigned first = (in.imm >> 4) & 0xFu;
            unsigned k = 4;
            while (k > 0 && ((mask >> (4u - k)) & 1u) == 0)
                --k;
            if (k == 0)
                k = 1;
            it_len_ = (uint8_t)k;
            it_pos_ = 0;
            it_cond_[0] = (uint8_t)first;
            for (unsigned slot = 2; slot <= k; ++slot)
            {
                // Slot j (2..k) is encoded in bit (5-j); bit (4-k) is the
                // end marker. The bit is that slot's condition bit 0.
                const unsigned bit = (mask >> (5u - slot)) & 1u;
                it_cond_[slot - 1] = (uint8_t)((first & 0xEu) | bit);
            }
        }
        return;

    case Kind::Psr:
        if (in.op == Op::Mrs)
        {
            cpu.r[in.rd] = cpu.cpsr;
            return;
        }
        if (in.op == Op::Msr)
        {
            const uint32_t value = in.op2_imm ? in.imm : cpu.r[in.rm];
            if ((in.rn & 0x8u) != 0) // f: flags only (mode/SPSR writes not modelled)
                cpu.cpsr = (cpu.cpsr & 0x0FFFFFFFu) | (value & 0xF0000000u);
            return;
        }
        set_halt(Halt::Unimplemented, in, pc);
        return;

    case Kind::DataProc:
    {
        // Standalone shifts (Thumb ALU lsl/lsr/asr/ror with register amount).
        if (in.op == Op::Lsl || in.op == Op::Lsr || in.op == Op::Asr || in.op == Op::Ror)
        {
            const uint32_t value = cpu.r[in.rm];
            const ShiftType st = in.shift;
            uint32_t result;
            uint32_t carry;
            if (in.shift_by_reg)
            {
                const ShiftResult sr =
                    shift_reg_value(value, st, cpu.r[in.rs], cpu.flag_c());
                result = sr.value;
                carry = sr.carry;
            }
            else
            {
                const ShiftResult sr = shift_imm_value(value, st, in.shift_imm, cpu.flag_c());
                result = sr.value;
                carry = sr.carry;
            }
            write_reg(in.rd, result, false);
            // Outside IT, 16-bit Thumb shifts always set flags (decoder
            // sets in.s); inside IT the S bit was cleared above.
            if (in.s && !branched_)
                cpu.set_nzcv((result >> 31) != 0, result == 0, carry != 0, cpu.flag_v());
            return;
        }

        if (in.op == Op::Adr)
        {
            const uint32_t base = thumb ? ((pc + 4) & ~3u) : (pc + 8);
            write_reg(in.rd, in.up ? (base + in.imm) : (base - in.imm), false);
            return;
        }

        if (in.op == Op::Movt)
        {
            cpu.r[in.rd] = (cpu.r[in.rd] & 0xFFFFu) | (in.imm << 16);
            return;
        }

        if (in.op == Op::Clz)
        {
            cpu.r[in.rd] = clz32(cpu.r[in.rm]);
            return;
        }

        // General data processing.
        uint32_t op2;
        uint32_t shifter_carry;
        if (in.op2_imm)
        {
            op2 = in.imm;
            shifter_carry = in.op2_carry_out ? (in.imm >> 31) : cpu.flag_c();
        }
        else
        {
            const uint32_t value = read_reg(in.rm, pc, thumb, true);
            const ShiftResult sr =
                in.shift_by_reg
                    ? shift_reg_value(value, in.shift, read_reg(in.rs, pc, thumb, true),
                                      cpu.flag_c())
                    : shift_imm_value(value, in.shift, in.shift_imm, cpu.flag_c());
            op2 = sr.value;
            shifter_carry = sr.carry;
        }
        const uint32_t a = read_reg(in.rn, pc, thumb, true);

        uint32_t result = 0;
        uint32_t carry = shifter_carry;
        uint32_t overflow = cpu.flag_v() ? 1u : 0u;
        bool write = true;
        bool arith = false;

        switch (in.op)
        {
        case Op::And: result = a & op2; break;
        case Op::Eor: result = a ^ op2; break;
        case Op::Orr: result = a | op2; break;
        case Op::Bic: result = a & ~op2; break;
        case Op::Mov: result = op2; break;
        case Op::Mvn: result = ~op2; break;
        case Op::Orn: result = a | ~op2; break;
        case Op::Tst: result = a & op2; write = false; break;
        case Op::Teq: result = a ^ op2; write = false; break;
        case Op::Cmp:
        case Op::Sub:
        case Op::Rsb:
        {
            arith = true;
            const bool rev = (in.op == Op::Rsb);
            const uint32_t x = rev ? op2 : a;
            const uint32_t y = rev ? a : op2;
            const uint64_t full = (uint64_t)x + (uint64_t)(~y) + 1u;
            result = (uint32_t)full;
            carry = (uint32_t)(full >> 32);
            overflow = (((x ^ y) & (x ^ result)) >> 31) & 1u;
            if (in.op != Op::Cmp)
                write = true;
            else
                write = false;
            break;
        }
        case Op::Cmn:
        case Op::Add:
        case Op::Adc:
        case Op::Sbc:
        case Op::Rsc:
        {
            arith = true;
            uint32_t x = a, y = op2, cin = 0;
            if (in.op == Op::Adc)
                cin = cpu.flag_c() ? 1u : 0u;
            else if (in.op == Op::Sbc)
            {
                y = ~op2;
                cin = cpu.flag_c() ? 1u : 0u;
            }
            else if (in.op == Op::Rsc)
            {
                x = op2;
                y = ~a;
                cin = cpu.flag_c() ? 1u : 0u;
            }
            const uint64_t full = (uint64_t)x + (uint64_t)y + cin;
            result = (uint32_t)full;
            carry = (uint32_t)(full >> 32);
            overflow = ((~(x ^ y) & (x ^ result)) >> 31) & 1u;
            if (in.op == Op::Cmn)
                write = false;
            break;
        }
        default:
            set_halt(Halt::Unimplemented, in, pc);
            return;
        }

        if (in.s)
        {
            if (in.rd == 15u)
            {
                set_halt(Halt::Unimplemented, in, pc); // exception return needs SPSR
                return;
            }
            cpu.set_nzcv((result >> 31) != 0, result == 0, carry != 0, overflow != 0);
            (void)arith;
        }
        if (write)
            write_reg(in.rd, result, false);
        return;
    }

    case Kind::Mul:
    {
        switch (in.op)
        {
        case Op::Mul:
        {
            const uint32_t result = cpu.r[in.rn] * cpu.r[in.rm];
            write_reg(in.rd, result, false);
            if (in.s && !branched_)
                cpu.set_nzcv((result >> 31) != 0, result == 0, cpu.flag_c(), cpu.flag_v());
            return;
        }
        case Op::Mla:
        {
            const uint32_t result = cpu.r[in.rn] * cpu.r[in.rm] + cpu.r[in.rs];
            write_reg(in.rd, result, false);
            return;
        }
        case Op::Mls:
        {
            const uint32_t result = cpu.r[in.rs] - cpu.r[in.rn] * cpu.r[in.rm];
            write_reg(in.rd, result, false);
            return;
        }
        case Op::UMull: case Op::UMlal:
        {
            const uint64_t prod =
                (uint64_t)cpu.r[in.rn] * (uint64_t)cpu.r[in.rm];
            uint64_t result = prod;
            if (in.op == Op::UMlal)
                result += ((uint64_t)cpu.r[in.rdhi] << 32) | cpu.r[in.rd];
            cpu.r[in.rd] = (uint32_t)result;
            cpu.r[in.rdhi] = (uint32_t)(result >> 32);
            if (in.s)
                cpu.set_nzcv((result >> 63) != 0, result == 0, cpu.flag_c(), cpu.flag_v());
            return;
        }
        case Op::SMull: case Op::SMlal:
        {
            const int64_t prod = (int64_t)(int32_t)cpu.r[in.rn] * (int64_t)(int32_t)cpu.r[in.rm];
            int64_t result = prod;
            if (in.op == Op::SMlal)
                result += (int64_t)(((uint64_t)cpu.r[in.rdhi] << 32) | cpu.r[in.rd]);
            cpu.r[in.rd] = (uint32_t)result;
            cpu.r[in.rdhi] = (uint32_t)((uint64_t)result >> 32);
            if (in.s)
                cpu.set_nzcv(result < 0, result == 0, cpu.flag_c(), cpu.flag_v());
            return;
        }
        default:
            set_halt(Halt::Unimplemented, in, pc);
            return;
        }
    }

    case Kind::LdSt:
    {
        // Effective address. A base of PC reads as aligned pc+4 / pc+8.
        const uint32_t base = (in.rn == 15u) ? (thumb ? ((pc + 4) & ~3u) : (pc + 8))
                                             : cpu.r[in.rn];
        uint32_t offset = in.imm;
        if (in.reg_offset)
        {
            const ShiftResult sr = shift_imm_value(cpu.r[in.rm], in.shift, in.shift_imm,
                                                   cpu.flag_c());
            offset = sr.value;
        }
        const uint32_t adjusted = in.up ? (base + offset) : (base - offset);
        const uint32_t addr = in.pre ? adjusted : base;
        const uint32_t wb_value = in.pre ? addr : adjusted;

        switch (in.op)
        {
        case Op::Ldr: case Op::Ldrb: case Op::Ldrh: case Op::Ldrsb: case Op::Ldrsh:
        {
            MemResult res;
            if (in.op == Op::Ldrb || in.op == Op::Ldrsb)
                res = mem.read8(addr);
            else if (in.op == Op::Ldrh || in.op == Op::Ldrsh)
                res = mem.read16(addr);
            else
                res = mem.read32(addr);
            if (!res.ok)
            {
                halt_.halt = Halt::MemFault;
                halt_.pc = pc;
                halt_.fault = res.fault;
                halt_.fault_addr = res.addr;
                halt_.op = in.op;
                halt_.steps = steps_;
                return;
            }
            uint32_t value = res.value;
            if (in.op == Op::Ldrb)
                value &= 0xFFu;
            else if (in.op == Op::Ldrh)
                value &= 0xFFFFu;
            else if (in.op == Op::Ldrsb)
                value = (uint32_t)(int32_t)(int8_t)value;
            else if (in.op == Op::Ldrsh)
                value = (uint32_t)(int32_t)(int16_t)value;
            if (in.w && in.rn != 15u)
                cpu.r[in.rn] = wb_value;
            write_reg(in.rd, value, true); // loads to pc interwork on v5+
            return;
        }

        case Op::Str: case Op::Strb: case Op::Strh:
        {
            const uint32_t value = read_reg(in.rd, pc, thumb, true);
            MemResult res;
            if (in.op == Op::Strb)
                res = mem.write8(addr, value);
            else if (in.op == Op::Strh)
                res = mem.write16(addr, value);
            else
                res = mem.write32(addr, value);
            if (!res.ok)
            {
                halt_.halt = Halt::MemFault;
                halt_.pc = pc;
                halt_.fault = res.fault;
                halt_.fault_addr = res.addr;
                halt_.op = in.op;
                halt_.steps = steps_;
                return;
            }
            if (in.w && in.rn != 15u)
                cpu.r[in.rn] = wb_value;
            return;
        }

        case Op::Ldrd:
        {
            const MemResult lo = mem.read32(addr);
            const MemResult hi = mem.read32(addr + 4);
            if (!lo.ok || !hi.ok)
            {
                const MemResult& bad = lo.ok ? hi : lo;
                halt_.halt = Halt::MemFault;
                halt_.pc = pc;
                halt_.fault = bad.fault;
                halt_.fault_addr = bad.addr;
                halt_.op = in.op;
                halt_.steps = steps_;
                return;
            }
            if (in.w && in.rn != 15u)
                cpu.r[in.rn] = wb_value;
            cpu.r[in.rd] = lo.value;
            cpu.r[in.rdhi] = hi.value;
            return;
        }

        case Op::Strd:
        {
            const MemResult lo = mem.write32(addr, cpu.r[in.rd]);
            const MemResult hi = mem.write32(addr + 4, cpu.r[in.rdhi]);
            if (!lo.ok || !hi.ok)
            {
                const MemResult& bad = lo.ok ? hi : lo;
                halt_.halt = Halt::MemFault;
                halt_.pc = pc;
                halt_.fault = bad.fault;
                halt_.fault_addr = bad.addr;
                halt_.op = in.op;
                halt_.steps = steps_;
                return;
            }
            if (in.w && in.rn != 15u)
                cpu.r[in.rn] = wb_value;
            return;
        }

        default:
            set_halt(Halt::Unimplemented, in, pc);
            return;
        }
    }

    case Kind::LdStMulti:
    {
        if (in.reglist == 0 || in.rn == 15u)
        {
            set_halt(Halt::Undefined, in, pc);
            return;
        }
        unsigned count = 0;
        for (unsigned i = 0; i < 16; ++i)
            if ((in.reglist & (1u << i)) != 0)
                ++count;

        const uint32_t base = cpu.r[in.rn];
        uint32_t addr;
        uint32_t new_base;
        switch (in.addr_mode)
        {
        case AddrMode::Ia: addr = base; new_base = base + 4u * count; break;
        case AddrMode::Ib: addr = base + 4u; new_base = base + 4u * count; break;
        case AddrMode::Da: addr = base - 4u * count + 4u; new_base = base - 4u * count; break;
        default: addr = base - 4u * count; new_base = base - 4u * count; break;
        }

        if (in.op == Op::Stm)
        {
            for (unsigned i = 0; i < 16; ++i)
            {
                if ((in.reglist & (1u << i)) == 0)
                    continue;
                // Base in the list stores the pre-writeback value.
                const uint32_t value = (i == in.rn) ? base : cpu.r[i];
                const MemResult res = mem.write32(addr, value);
                if (!res.ok)
                {
                    halt_.halt = Halt::MemFault;
                    halt_.pc = pc;
                    halt_.fault = res.fault;
                    halt_.fault_addr = res.addr;
                    halt_.op = in.op;
                    halt_.steps = steps_;
                    return;
                }
                addr += 4;
            }
            if (in.w)
                cpu.r[in.rn] = new_base;
            return;
        }

        // LDM: the loaded value wins over writeback when the base is in the list.
        bool base_in_list = false;
        for (unsigned i = 0; i < 16; ++i)
        {
            if ((in.reglist & (1u << i)) == 0)
                continue;
            const MemResult res = mem.read32(addr);
            if (!res.ok)
            {
                halt_.halt = Halt::MemFault;
                halt_.pc = pc;
                halt_.fault = res.fault;
                halt_.fault_addr = res.addr;
                halt_.op = in.op;
                halt_.steps = steps_;
                return;
            }
            addr += 4;
            if (i == in.rn)
                base_in_list = true;
            if (i == 15u)
                write_reg(15, res.value, true); // pc load interworks
            else
                cpu.r[i] = res.value;
        }
        if (in.w && !base_in_list)
            cpu.r[in.rn] = new_base;
        return;
    }

    case Kind::Branch:
    {
        if (in.op == Op::B)
        {
            clear_it();
            branched_ = true;
            cpu.r[15] = in.imm;
            return;
        }
        if (in.op == Op::Cbz || in.op == Op::Cbnz)
        {
            const bool zero = cpu.r[in.rm] == 0;
            if (zero == (in.op == Op::Cbz))
            {
                clear_it();
                branched_ = true;
                cpu.r[15] = in.imm;
            }
            return;
        }
        if (in.op == Op::Bl)
        {
            clear_it();
            branched_ = true;
            cpu.r[14] = (pc + in.size) | (thumb ? 1u : 0u);
            cpu.r[15] = in.imm;
            return;
        }
        if (in.op == Op::BlxImm)
        {
            clear_it();
            branched_ = true;
            cpu.r[14] = (pc + in.size) | (thumb ? 1u : 0u);
            cpu.set_thumb(!thumb); // BLX always switches instruction set
            cpu.r[15] = in.imm;
            return;
        }
        if (in.op == Op::Bx)
        {
            const uint32_t target = read_reg(in.rm, pc, thumb, true);
            if (in.rs != 0) // BLX (register)
                cpu.r[14] = (pc + in.size) | (thumb ? 1u : 0u);
            clear_it();
            write_reg(15, target, true);
            return;
        }
        set_halt(Halt::Unimplemented, in, pc);
        return;
    }

    case Kind::Unallocated:
    case Kind::Coproc:
        set_halt(Halt::Unimplemented, in, pc);
        return;
    }
}

} // namespace recomp
} // namespace psds
