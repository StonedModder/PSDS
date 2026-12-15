/*
 * PSDS recompiler - CP15 register file and ARMv6 short-descriptor MMU walk.
 * Copyright (C) 2026 BlackBearReloaded
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * See cp15.hpp for the register map and fault semantics. Walk encodings
 * (descriptor formats, AP values, FS status codes) follow the ARMv6 ARM
 * short-descriptor format; the MCR/MRC encodings were verified against
 * llvm-mc (clang 20) and are pinned in tests/recompiler/test_cp15.cpp.
 * C++17, no exceptions.
 */
#include "cp15.hpp"

#include "interp.h" // Cpu (register/flag access for MCR/MRC)
#include "vfp.hpp"

namespace psds {
namespace recomp {

namespace {

// SCTLR: writable bits the model stores; RES1 bits [6:3] read as one.
constexpr uint32_t kSctlrWritable = 0x00403807u;
constexpr uint32_t kSctlrRes1 = 0x00000078u;

uint32_t bits(uint32_t v, unsigned hi, unsigned lo)
{
    return (v >> lo) & ((1u << (hi - lo + 1)) - 1u);
}

// Cache maintenance ops (CRn=7). Maintenance is a no-op on this uncached
// memory model but is recognised, counted and never a crash.
struct MaintenanceOp
{
    uint8_t crn;
    uint8_t crm;
    uint8_t opc2;
    const char* name;
    bool tlb;      // TLB op (invalidates the walk's translation cache)
    bool by_mva;   // takes an MVA in the Rd value
};

const MaintenanceOp kMaintenanceOps[] = {
    {7, 5, 0, "ICIALLU", false, false},  {7, 5, 1, "ICIMVAU", false, true},
    {7, 5, 4, "ISB", false, false},      {7, 5, 6, "BPIALL", false, false},
    {7, 6, 0, "DCIALL", false, false},   {7, 6, 1, "DCIMVAC", false, true},
    {7, 10, 1, "DCCMVAU", false, true},  {7, 10, 2, "DCCSW", false, false},
    {7, 10, 4, "DSB", false, false},     {7, 10, 5, "DMB", false, false},
    {7, 14, 1, "DCCIMVAC", false, true}, {7, 14, 2, "DCCISW", false, false},
    {8, 5, 0, "ITLBIALL", true, false},  {8, 5, 1, "ITLBIMVA", true, true},
    {8, 6, 0, "DTLBIALL", true, false},  {8, 6, 1, "DTLBIMVA", true, true},
    {8, 7, 0, "TLBIALL", true, false},   {8, 7, 1, "TLBIMVA", true, true},
};

const MaintenanceOp* find_maintenance(uint8_t crn, uint8_t crm, uint8_t opc2)
{
    for (const MaintenanceOp& op : kMaintenanceOps)
        if (op.crn == crn && op.crm == crm && op.opc2 == opc2)
            return &op;
    return nullptr;
}

} // namespace

// ---------------------------------------------------------------------------
// MMU
// ---------------------------------------------------------------------------

Mmu::Mmu(GuestMemory* mem) : mem_(mem)
{
}

void Mmu::set_config(uint32_t ttbr0, uint32_t ttbr1, uint32_t ttbcr, uint32_t dacr,
                     bool enabled)
{
    if (ttbr0 == ttbr0_ && ttbr1 == ttbr1_ && ttbcr == ttbcr_ && dacr == dacr_ &&
        enabled == enabled_)
        return;
    ttbr0_ = ttbr0;
    ttbr1_ = ttbr1;
    ttbcr_ = ttbcr;
    dacr_ = dacr;
    enabled_ = enabled;
    invalidate_tlb(); // stale translations must not survive a config change
}

void Mmu::invalidate_tlb()
{
    for (TlbEntry& e : tlb_)
        e.valid = false;
    ++tlb_flushes_;
}

void Mmu::invalidate_tlb_mva(uint32_t va)
{
    const uint32_t page = va & 0xFFFFF000u;
    for (TlbEntry& e : tlb_)
        if (e.valid && e.va_page == page)
            e.valid = false;
    ++tlb_flushes_;
}

bool Mmu::check_permission(uint8_t ap, bool xn, AccessKind access, bool user,
                           MmuFault* fault) const
{
    (void)fault;
    if (access == AccessKind::Execute && xn)
        return false;
    const bool write = access == AccessKind::Write;
    switch (ap)
    {
    case 0: // no access
    case 4: // reserved: model as no access
    case 6:
        return false;
    case 1: // privileged RW
        return !user;
    case 2: // privileged RW, user RO
        return !write || !user;
    case 3: // full RW
        return true;
    case 5: // privileged RO
        return !user && !write;
    case 7: // RO for both
        return !write;
    default:
        return false;
    }
}

WalkResult Mmu::translate(uint32_t va, AccessKind access, bool user)
{
    if (!enabled_)
    {
        WalkResult r;
        r.addr = va; // MMU off: flat map, no faults from the walk
        return r;
    }

    const uint32_t page = va & 0xFFFFF000u;
    for (const TlbEntry& e : tlb_)
    {
        if (e.valid && e.va_page == page)
        {
            ++tlb_hits_;
            WalkResult r;
            r.far = va;
            // Re-check the cached permission bits against the current DACR
            // domain field (config changes flush the cache anyway).
            const uint8_t dac = (uint8_t)((dacr_ >> (2u * e.domain)) & 3u);
            if (dac == 0)
            {
                r.ok = false;
                r.fault = MmuFault::DomainPage;
                r.fsr = (uint32_t)r.fault | (access == AccessKind::Write ? (1u << 11) : 0u);
                r.detail = "cached translation: domain fault";
                return r;
            }
            if (dac == 1 && !check_permission(e.ap, e.xn, access, user, nullptr))
            {
                r.ok = false;
                r.fault = MmuFault::PermissionPage;
                r.fsr = (uint32_t)r.fault | (access == AccessKind::Write ? (1u << 11) : 0u);
                r.detail = "cached translation: permission fault";
                return r;
            }
            if (dac != 1 && access == AccessKind::Execute && e.xn)
            {
                r.ok = false;
                r.fault = MmuFault::PermissionPage;
                r.fsr = (uint32_t)r.fault;
                r.detail = "cached translation: execute-never page";
                return r;
            }
            r.addr = e.pa_page | (va & 0xFFFu);
            return r;
        }
    }

    WalkResult r = walk(va, access, user);
    if (r.ok)
    {
        // Cache the resolved 4KB page for later walks.
        TlbEntry& e = tlb_[tlb_next_];
        tlb_next_ = (tlb_next_ + 1) % kTlbEntries;
        e.valid = true;
        e.va_page = page;
        e.pa_page = r.addr & 0xFFFFF000u;
        e.ap = r.ap;
        e.domain = r.domain;
        e.xn = r.xn;
    }
    return r;
}

WalkResult Mmu::walk(uint32_t va, AccessKind access, bool user)
{
    ++walks_;
    WalkResult r;
    r.far = va;

    if (!mem_)
    {
        r.ok = false;
        r.fault = MmuFault::TranslationSection;
        r.fsr = (uint32_t)r.fault | (access == AccessKind::Write ? (1u << 11) : 0u);
        r.detail = "no guest memory for page-table walks";
        return r;
    }

    // First-level lookup: TTBR1 for the high VA split when TTBCR.N != 0.
    const unsigned n = ttbcr_ & 7u;
    const uint32_t ttbr = (n != 0 && bits(va, 31, 32 - n) != 0) ? ttbr1_ : ttbr0_;
    const uint32_t l1_base = ttbr & (0xFFFFFFFFu << (14u - n));
    const unsigned idx_bits = 12u - n;
    const uint32_t l1_index = (va >> 20) & ((1u << idx_bits) - 1u);

    const MemResult l1m = mem_->read32(l1_base + (l1_index << 2));
    if (!l1m.ok)
    {
        r.ok = false;
        r.fault = MmuFault::TranslationSection;
        r.fsr = (uint32_t)r.fault | (access == AccessKind::Write ? (1u << 11) : 0u);
        r.detail = "first-level descriptor read fault";
        return r;
    }
    const uint32_t l1 = l1m.value;
    const uint8_t domain = (uint8_t)((l1 >> 5) & 0xFu);
    uint32_t pa = 0;
    uint8_t ap = 0;
    bool xn = false;
    bool section = false;

    const unsigned l1_type = l1 & 3u;
    if (l1_type == 2u) // 1MB section
    {
        section = true;
        pa = (l1 & 0xFFF00000u) | (va & 0xFFFFFu);
        ap = (uint8_t)((((l1 >> 15) & 1u) << 2) | ((l1 >> 10) & 3u)); // APX:AP
        xn = (l1 & (1u << 4)) != 0u;
    }
    else if (l1_type == 1u) // coarse second-level table -> 4KB small pages
    {
        const uint32_t l2_base = l1 & 0xFFFFFC00u;
        const uint32_t l2_addr = l2_base + (((va >> 12) & 0xFFu) << 2);
        const MemResult l2m = mem_->read32(l2_addr);
        if (!l2m.ok)
        {
            r.ok = false;
            r.fault = MmuFault::TranslationPage;
            r.fsr = (uint32_t)r.fault | (access == AccessKind::Write ? (1u << 11) : 0u);
            r.detail = "second-level descriptor read fault";
            return r;
        }
        const uint32_t l2 = l2m.value;
        const unsigned l2_type = l2 & 3u;
        if (l2_type == 0u)
        {
            r.ok = false;
            r.fault = MmuFault::TranslationPage;
            r.fsr = (uint32_t)r.fault | (access == AccessKind::Write ? (1u << 11) : 0u);
            r.detail = "second-level descriptor invalid";
            return r;
        }
        // Short-descriptor second level: 0b1X is a small page where bit 0 is
        // XN; 0b01 is a large page (not modelled).
        if ((l2 & 2u) == 0u)
        {
            r.ok = false;
            r.fault = MmuFault::TranslationPage;
            r.fsr = (uint32_t)r.fault | (access == AccessKind::Write ? (1u << 11) : 0u);
            r.detail = "page type not modelled (small pages only)";
            return r;
        }
        pa = (l2 & 0xFFFFF000u) | (va & 0xFFFu);
        ap = (uint8_t)((((l2 >> 9) & 1u) << 2) | ((l2 >> 4) & 3u)); // APX:AP
        xn = (l2 & 1u) != 0u;
    }
    else // 0b00 invalid, 0b11 fine table (not modelled)
    {
        r.ok = false;
        r.fault = MmuFault::TranslationSection;
        r.fsr = (uint32_t)r.fault | (access == AccessKind::Write ? (1u << 11) : 0u);
        r.detail = l1_type == 0u ? "first-level descriptor invalid"
                                 : "page type not modelled (fine tables)";
        return r;
    }

    // Domain check (DACR: 00 no access, 01 client, 10/11 manager).
    const uint8_t dac = (uint8_t)((dacr_ >> (2u * domain)) & 3u);
    if (dac == 0)
    {
        r.ok = false;
        r.fault = section ? MmuFault::DomainSection : MmuFault::DomainPage;
        r.fsr = (uint32_t)r.fault | (access == AccessKind::Write ? (1u << 11) : 0u);
        r.detail = "domain not accessible (DACR = 0b00)";
        return r;
    }

    // Permission check (client domains check AP; manager domains skip AP but
    // XN still blocks execute).
    const bool ap_enforced = (dac == 1u);
    const bool perm_ok = ap_enforced
                             ? check_permission(ap, xn, access, user, nullptr)
                             : !(xn && access == AccessKind::Execute);
    if (!perm_ok)
    {
        r.ok = false;
        r.fault = section ? MmuFault::PermissionSection : MmuFault::PermissionPage;
        r.fsr = (uint32_t)r.fault | (access == AccessKind::Write ? (1u << 11) : 0u);
        r.detail = ap_enforced ? "AP permission denied" : "execute-never page";
        return r;
    }

    r.addr = pa;
    r.ap = ap;
    r.domain = domain;
    r.xn = xn;
    return r;
}

const char* mmu_fault_name(MmuFault f)
{
    switch (f)
    {
    case MmuFault::None:
        return "none";
    case MmuFault::TranslationSection:
        return "translation-section";
    case MmuFault::TranslationPage:
        return "translation-page";
    case MmuFault::DomainSection:
        return "domain-section";
    case MmuFault::DomainPage:
        return "domain-page";
    case MmuFault::PermissionSection:
        return "permission-section";
    case MmuFault::PermissionPage:
        return "permission-page";
    }
    return "none";
}

// ---------------------------------------------------------------------------
// CP15
// ---------------------------------------------------------------------------

Cp15::Cp15(GuestMemory* mem) : mmu_(mem)
{
    sync_mmu();
}

void Cp15::sync_mmu()
{
    mmu_.set_config(ttbr0_, ttbr1_, ttbcr_, dacr_, (sctlr_ & SCTLR_M) != 0u);
}

Cp15Op Cp15::trap(Cp15Op op)
{
    ++traps_;
    return op;
}

const char* cp15_status_name(Cp15Status s)
{
    switch (s)
    {
    case Cp15Status::Ok:
        return "ok";
    case Cp15Status::ReadOnly:
        return "read-only";
    case Cp15Status::WriteOnly:
        return "write-only";
    case Cp15Status::Privileged:
        return "privileged";
    case Cp15Status::Unimplemented:
        return "unimplemented";
    }
    return "ok";
}

Cp15Op Cp15::mrc(uint8_t crn, uint8_t crm, uint8_t opc1, uint8_t opc2, uint8_t rd,
                 Cpu& cpu)
{
    Cp15Op op;
    op.read = true;
    op.crn = crn;
    op.crm = crm;
    op.opc1 = opc1;
    op.opc2 = opc2;
    op.rd = rd;

    // On success the value lands where the hardware puts it: Rd, or the CPSR
    // NZCV flags when Rd == 15.
    const auto deliver = [&cpu](Cp15Op result) {
        if (result.status == Cp15Status::Ok)
        {
            if (result.rd == 15u)
                cpu.set_nzcv((result.value & 0x80000000u) != 0, (result.value & 0x40000000u) != 0,
                             (result.value & 0x20000000u) != 0, (result.value & 0x10000000u) != 0);
            else
                cpu.r[result.rd & 0xFu] = result.value;
        }
        return result;
    };

    const bool user = ((cpu.cpsr & 0x1Fu) == 0x10u); // USR mode
    // User mode sees only the thread ID registers it owns.
    const bool user_ok = (crn == 13 && opc1 == 0 && crm == 0 && (opc2 == 2 || opc2 == 3));
    if (user && !user_ok)
    {
        op.status = Cp15Status::Privileged;
        op.detail = "MRC from USR mode to a privileged register";
        return trap(op);
    }

    switch (crn)
    {
    case 0:
        if (opc1 == 0 && crm == 0 && opc2 == 0)
        {
            op.reg = "MIDR";
            op.value = MIDR_VALUE;
            return deliver(op);
        }
        if (opc1 == 0 && crm == 0 && opc2 == 5)
        {
            op.reg = "MPIDR";
            op.value = MPIDR_VALUE;
            return deliver(op);
        }
        break;
    case 1:
        if (opc1 == 0 && crm == 0 && opc2 == 0)
        {
            op.reg = "SCTLR";
            op.value = sctlr_;
            return deliver(op);
        }
        break;
    case 2:
        if (opc1 == 0 && crm == 0 && opc2 == 0)
        {
            op.reg = "TTBR0";
            op.value = ttbr0_;
            return deliver(op);
        }
        if (opc1 == 0 && crm == 0 && opc2 == 1)
        {
            op.reg = "TTBR1";
            op.value = ttbr1_;
            return deliver(op);
        }
        if (opc1 == 0 && crm == 0 && opc2 == 2)
        {
            op.reg = "TTBCR";
            op.value = ttbcr_;
            return deliver(op);
        }
        break;
    case 3:
        if (opc1 == 0 && crm == 0 && opc2 == 0)
        {
            op.reg = "DACR";
            op.value = dacr_;
            return deliver(op);
        }
        break;
    case 5:
        if (opc1 == 0 && crm == 0 && opc2 == 0)
        {
            op.reg = "DFSR";
            op.value = dfsr_;
            return deliver(op);
        }
        if (opc1 == 0 && crm == 0 && opc2 == 1)
        {
            op.reg = "IFSR";
            op.value = ifsr_;
            return deliver(op);
        }
        break;
    case 6:
        if (opc1 == 0 && crm == 0 && opc2 == 0)
        {
            op.reg = "FAR";
            op.value = far_;
            return deliver(op);
        }
        break;
    case 13:
        if (opc1 == 0 && crm == 0 && opc2 == 0)
        {
            op.reg = "CONTEXTIDR";
            op.value = contextidr_;
            return deliver(op);
        }
        if (opc1 == 0 && crm == 0 && opc2 == 2)
        {
            op.reg = "TPIDRURW";
            op.value = tpidrurw_;
            return deliver(op);
        }
        if (opc1 == 0 && crm == 0 && opc2 == 3)
        {
            op.reg = "TPIDRURO";
            op.value = tpidruro_;
            return deliver(op);
        }
        if (opc1 == 0 && crm == 0 && opc2 == 4)
        {
            op.reg = "TPIDRPRW";
            op.value = tpidrprw_;
            return deliver(op);
        }
        break;
    default:
        break;
    }

    if (opc1 == 0 && (crn == 7 || crn == 8) && find_maintenance(crn, crm, opc2))
    {
        op.reg = find_maintenance(crn, crm, opc2)->name;
        op.status = Cp15Status::WriteOnly;
        op.detail = "maintenance op is write-only (MCR)";
        return trap(op);
    }

    op.status = Cp15Status::Unimplemented;
    op.detail = "register not modelled";
    return trap(op);
}

Cp15Op Cp15::mcr(uint8_t crn, uint8_t crm, uint8_t opc1, uint8_t opc2, uint8_t rd,
                 Cpu& cpu)
{
    Cp15Op op;
    op.read = false;
    op.crn = crn;
    op.crm = crm;
    op.opc1 = opc1;
    op.opc2 = opc2;
    op.rd = rd;
    op.value = cpu.r[rd & 0xFu];

    const bool user = ((cpu.cpsr & 0x1Fu) == 0x10u); // USR mode
    const bool user_ok = (crn == 13 && opc1 == 0 && crm == 0 && opc2 == 2);
    if (user && !user_ok)
    {
        op.status = Cp15Status::Privileged;
        op.detail = "MCR from USR mode to a privileged register";
        return trap(op);
    }

    switch (crn)
    {
    case 0:
        if (opc1 == 0 && crm == 0 && (opc2 == 0 || opc2 == 5))
        {
            op.reg = opc2 == 0 ? "MIDR" : "MPIDR";
            op.status = Cp15Status::ReadOnly;
            op.detail = "ID register is read-only";
            return trap(op);
        }
        break;
    case 1:
        if (opc1 == 0 && crm == 0 && opc2 == 0)
        {
            op.reg = "SCTLR";
            sctlr_ = (op.value & kSctlrWritable) | kSctlrRes1;
            op.value = sctlr_;
            sync_mmu();
            return op;
        }
        break;
    case 2:
        if (opc1 == 0 && crm == 0 && opc2 == 0)
        {
            op.reg = "TTBR0";
            ttbr0_ = op.value;
            sync_mmu();
            return op;
        }
        if (opc1 == 0 && crm == 0 && opc2 == 1)
        {
            op.reg = "TTBR1";
            ttbr1_ = op.value;
            sync_mmu();
            return op;
        }
        if (opc1 == 0 && crm == 0 && opc2 == 2)
        {
            op.reg = "TTBCR";
            ttbcr_ = op.value & 7u;
            op.value = ttbcr_;
            sync_mmu();
            return op;
        }
        break;
    case 3:
        if (opc1 == 0 && crm == 0 && opc2 == 0)
        {
            op.reg = "DACR";
            dacr_ = op.value;
            sync_mmu();
            return op;
        }
        break;
    case 5:
        if (opc1 == 0 && crm == 0 && opc2 == 0)
        {
            op.reg = "DFSR";
            dfsr_ = op.value & 0x00000FFFu;
            op.value = dfsr_;
            return op;
        }
        if (opc1 == 0 && crm == 0 && opc2 == 1)
        {
            op.reg = "IFSR";
            ifsr_ = op.value & 0x00000FFFu;
            op.value = ifsr_;
            return op;
        }
        break;
    case 6:
        if (opc1 == 0 && crm == 0 && opc2 == 0)
        {
            op.reg = "FAR";
            far_ = op.value;
            return op;
        }
        break;
    case 7:
    case 8:
        if (opc1 == 0)
        {
            const MaintenanceOp* mop = find_maintenance(crn, crm, opc2);
            if (mop)
            {
                op.reg = mop->name;
                if (mop->tlb)
                {
                    ++tlb_ops_;
                    if (mop->by_mva)
                        mmu_.invalidate_tlb_mva(op.value);
                    else
                        mmu_.invalidate_tlb();
                }
                else
                {
                    ++cache_ops_; // uncached model: maintenance is a counted no-op
                }
                return op;
            }
        }
        break;
    case 13:
        if (opc1 == 0 && crm == 0 && opc2 == 0)
        {
            op.reg = "CONTEXTIDR";
            contextidr_ = op.value;
            return op;
        }
        if (opc1 == 0 && crm == 0 && opc2 == 2)
        {
            op.reg = "TPIDRURW";
            tpidrurw_ = op.value;
            return op;
        }
        if (opc1 == 0 && crm == 0 && opc2 == 3)
        {
            op.reg = "TPIDRURO";
            op.status = Cp15Status::ReadOnly;
            op.detail = "TPIDRURO is read-only";
            return trap(op);
        }
        if (opc1 == 0 && crm == 0 && opc2 == 4)
        {
            op.reg = "TPIDRPRW";
            tpidrprw_ = op.value;
            return op;
        }
        break;
    default:
        break;
    }

    op.status = Cp15Status::Unimplemented;
    op.detail = "register not modelled";
    return trap(op);
}

WalkResult Cp15::translate(uint32_t va, AccessKind access, bool user)
{
    WalkResult r = mmu_.translate(va, access, user);
    if (!r.ok)
    {
        // Fault registers mirror the hardware: FAR gets the faulting VA and
        // DFSR (data side) or IFSR (execute side) gets the status word.
        far_ = r.far;
        if (access == AccessKind::Execute)
            ifsr_ = r.fsr;
        else
            dfsr_ = r.fsr;
    }
    return r;
}

// ---------------------------------------------------------------------------
// Decode-path hook
// ---------------------------------------------------------------------------

bool coproc_execute(const Insn& in, Cpu& cpu, Cp15* cp15, Vfp* vfp, GuestMemory* mem,
                    CoprocReport* rep)
{
    CoprocReport scratch;
    if (!rep)
        rep = &scratch;
    rep->handled = false;
    rep->op = in.op;
    rep->cp = in.cp;
    rep->crn = in.crn;
    rep->crm = in.crm;
    rep->opc1 = in.opc1;
    rep->opc2 = in.opc2;
    rep->rd = in.rd;
    rep->module = "";
    rep->detail = "";

    if (in.kind != Kind::Coproc)
    {
        rep->detail = "not a coprocessor instruction";
        return false;
    }

    if (in.cp == 15)
    {
        rep->module = "cp15";
        if (!cp15)
        {
            rep->detail = "no CP15 model attached";
            return false;
        }
        if (in.op != Op::Mcr && in.op != Op::Mrc)
        {
            rep->detail = "CP15: only MCR/MRC are executed (LDC/STC/CDP trapped)";
            return false;
        }
        Cp15Op op = (in.op == Op::Mrc)
                        ? cp15->mrc(in.crn, in.crm, in.opc1, in.opc2, in.rd, cpu)
                        : cp15->mcr(in.crn, in.crm, in.opc1, in.opc2, in.rd, cpu);
        rep->detail = op.reg[0] ? op.reg : op.detail;
        rep->handled = op.status == Cp15Status::Ok;
        if (!rep->handled && !rep->detail[0])
            rep->detail = cp15_status_name(op.status);
        return rep->handled;
    }

    if (in.cp == 10 || in.cp == 11)
    {
        rep->module = "vfp";
        if (!vfp)
        {
            rep->detail = "no VFP model attached";
            return false;
        }
        VfpOp op = vfp->execute(in, cpu, mem);
        rep->detail = op.op[0] ? op.op : op.detail;
        rep->handled = op.status == VfpStatus::Ok;
        if (!rep->handled && !rep->detail[0])
            rep->detail = vfp_status_name(op.status);
        return rep->handled;
    }

    rep->detail = "coprocessor not modelled";
    return false;
}

bool coproc_hook(void* ctx, const Insn& in, Cpu& cpu)
{
    if (!ctx)
        return false;
    CoprocTarget* t = static_cast<CoprocTarget*>(ctx);
    t->last = CoprocReport{};
    return coproc_execute(in, cpu, t->cp15, t->vfp, t->mem, &t->last);
}

} // namespace recomp
} // namespace psds