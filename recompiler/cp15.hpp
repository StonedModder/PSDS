/*
 * PSDS recompiler - CP15 system-control coprocessor and the ARMv6
 * short-descriptor MMU walk.
 * Copyright (C) 2026 BlackBearReloaded
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * CP15 (coprocessor 15) is the register file a 3DS binary touches around
 * startup and on every kernel hand-off: SCTLR (MMU/caches on/off), TTBR0/
 * TTBR1/TTBCR (page-table roots), DACR (domains), DFSR/IFSR/FAR (fault
 * status and fault address), cache and TLB maintenance (c7/c8) and the
 * thread ID registers (c13). This module implements MCR/MRC read/write
 * semantics for exactly that set and *reports* every other access as a
 * structured trap - it never crashes or silently ignores one.
 *
 * The MMU performs the real two-level walk over the guest memory map
 * (mem.h): first-level 4KB descriptor table -> 1MB section or coarse
 * second-level table -> 4KB small page, with ARMv6 domain checks (DACR
 * manager/client/no-access) and AP permission checks (privileged vs user,
 * read/write/execute, XN). Faults come back as values: the fault address,
 * the ARMv6 short-descriptor FSR encoding (FS[3:0] + WnR at bit 11) and a
 * status enum whose values are the FS encodings. CP15's translate() copies
 * those into FAR and DFSR/IFSR (data vs instruction side).
 *
 * The decode hook: the decoder (decode.h) already decodes the coprocessor
 * space into Kind::Coproc Insn values with cp/crn/crm/opc1/opc2/rd/raw
 * fields; coproc_execute() consumes exactly that shape for MCR/MRC p15,
 * so the existing decode path plugs straight in (see also the optional
 * Interpreter::set_coproc hook). Everything this module cannot execute -
 * unknown registers, read of write-only ops, writes from USR mode - returns
 * a Cp15Op report instead of guessing.
 *
 * Register map modelled (CRn, opc1, CRm, opc2) -> register:
 *   c0,0,c0,0  MIDR      read-only   ARM11 MPCore id
 *   c0,0,c0,5  MPIDR     read-only   core affinity
 *   c1,0,c0,0  SCTLR     rw  M/A/C/Z/I/V/U honoured, RES1 bits read as one
 *   c2,0,c0,0  TTBR0     rw  (walk root; L1 base = bits[31:14-N])
 *   c2,0,c0,1  TTBR1     rw
 *   c2,0,c0,2  TTBCR     rw  (N = bits[2:0] selects TTBR0/TTBR1 split)
 *   c3,0,c0,0  DACR      rw  (2 bits per domain)
 *   c5,0,c0,0  DFSR      rw  (data fault status; WnR at bit 11)
 *   c5,0,c0,1  IFSR      rw  (instruction fault status)
 *   c6,0,c0,0  FAR       rw  (fault address register)
 *   c7,*       cache ops write-only (ICIALLU/ICIMVAU/DCIALL/DCIMVAC/
 *               DCCMVAU/DCCIMVAC/ISB/DSB/DMB/BPIALL; counted, no-ops on
 *               this uncached memory model)
 *   c8,*       TLB ops   write-only (ITLBIALL/DTLBIALL/TLBIALL + by-MVA;
 *               they invalidate the walk's translation cache)
 *   c13,0,c0,0 CONTEXTIDR rw
 *   c13,0,c0,2 TPIDRURW  rw  (user-mode writable)
 *   c13,0,c0,3 TPIDRURO  read-only (user writes rejected)
 *   c13,0,c0,4 TPIDRPRW  rw  (privileged only)
 *
 * Privilege: MCR/MRC to system registers from USR mode (CPSR mode 0x10) is
 * rejected with Cp15Status::Privileged except TPIDRURW/TPIDRURO reads, which
 * are the user-visible thread ID registers. MRC with Rd=15 sets the CPSR
 * NZCV flags from bits 31:28 of the value, as the hardware does.
 * C++17, no exceptions.
 */
#ifndef PSDS_RECOMPILER_CP15_HPP
#define PSDS_RECOMPILER_CP15_HPP

#include "ir.h"
#include "mem.h"

#include <cstdint>

namespace psds {
namespace recomp {

struct Cpu;
class Vfp;

// ---------------------------------------------------------------------------
// MMU: two-level short-descriptor walk over the guest memory map.
// ---------------------------------------------------------------------------

// Fault status values are the ARMv6 short-descriptor FS[3:0] encodings
// (translation/domain/permission, section vs page).
enum class MmuFault : uint8_t
{
    None = 0,
    TranslationSection = 0x5,
    TranslationPage = 0x7,
    DomainSection = 0x9,
    DomainPage = 0xB,
    PermissionSection = 0xD,
    PermissionPage = 0xF,
};

enum class AccessKind : uint8_t
{
    Read = 0,
    Write,
    Execute
};

// Result of a translation. Faults are values: `ok` is false, `fsr` holds the
// FSR encoding (FS[3:0] | WnR<<11) and `far` the faulting virtual address.
// Nothing here throws or aborts.
struct WalkResult
{
    bool ok = true;
    uint32_t addr = 0; // translated address on success
    uint32_t far = 0;  // fault address (the input VA) on fault
    uint32_t fsr = 0;  // ARMv6 FSR value on fault
    MmuFault fault = MmuFault::None;
    uint8_t ap = 0;    // resolved AP[2:0] (filled on any completed walk)
    uint8_t domain = 0;
    bool xn = false;
    const char* detail = "";
};

class Mmu
{
public:
    // `mem` is non-owning; page-table entries are read through it. With a
    // null memory every walk faults as a translation fault (reported).
    explicit Mmu(GuestMemory* mem = nullptr);

    // Refresh the walk configuration (called by Cp15 on TTBR/TTBCR/DACR/
    // SCTLR writes). A config change invalidates cached translations.
    void set_config(uint32_t ttbr0, uint32_t ttbr1, uint32_t ttbcr, uint32_t dacr,
                    bool enabled);

    // Translate one virtual address. `user` selects AP privilege level
    // (false = privileged). Fills FAR/FSR consumers via WalkResult.
    WalkResult translate(uint32_t va, AccessKind access, bool user);

    // TLB maintenance (CP15 c8). The model caches resolved pages in a small
    // fully-associative table; these ops invalidate it like the hardware.
    void invalidate_tlb();
    void invalidate_tlb_mva(uint32_t va);

    bool enabled() const { return enabled_; }
    uint64_t walks() const { return walks_; }
    uint64_t tlb_hits() const { return tlb_hits_; }
    uint64_t tlb_flushes() const { return tlb_flushes_; }

private:
    static const unsigned kTlbEntries = 8;

    struct TlbEntry
    {
        bool valid = false;
        uint32_t va_page = 0;
        uint32_t pa_page = 0;
        uint8_t ap = 0; // resolved 3-bit AP of the successful walk
        uint8_t domain = 0;
        bool xn = false;
    };

    GuestMemory* mem_ = nullptr;
    uint32_t ttbr0_ = 0;
    uint32_t ttbr1_ = 0;
    uint32_t ttbcr_ = 0;
    uint32_t dacr_ = 0xFFFFFFFFu;
    bool enabled_ = false;

    TlbEntry tlb_[kTlbEntries];
    unsigned tlb_next_ = 0;
    uint64_t walks_ = 0;
    uint64_t tlb_hits_ = 0;
    uint64_t tlb_flushes_ = 0;

    WalkResult walk(uint32_t va, AccessKind access, bool user);
    bool check_permission(uint8_t ap, bool xn, AccessKind access, bool user,
                          MmuFault* fault) const;
};

const char* mmu_fault_name(MmuFault f);

// ---------------------------------------------------------------------------
// CP15 register file + MCR/MRC dispatch.
// ---------------------------------------------------------------------------

enum class Cp15Status : uint8_t
{
    Ok = 0,
    ReadOnly,      // MCR to MIDR/MPIDR/TPIDRURO
    WriteOnly,     // MRC from a cache/TLB maintenance op
    Privileged,    // access from USR mode to a privileged register
    Unimplemented  // register/op outside the modelled set (trapped, reported)
};

// One decoded coprocessor access and what happened to it. `value` carries
// the read result (MRC) or the written value (MCR).
struct Cp15Op
{
    Cp15Status status = Cp15Status::Ok;
    bool read = false;
    uint8_t crn = 0;
    uint8_t crm = 0;
    uint8_t opc1 = 0;
    uint8_t opc2 = 0;
    uint8_t rd = 0;
    uint32_t value = 0;
    const char* reg = "";    // register or op name, "" when unknown
    const char* detail = "";
};

class Cp15
{
public:
    explicit Cp15(GuestMemory* mem = nullptr);

    // MCR/MRC by raw register fields (the decode path's crn/crm/opc1/opc2).
    // `rd` is the ARM register: MRC writes the result there (rd == 15 sets
    // NZCV flags instead), MCR reads the source value from it.
    Cp15Op mrc(uint8_t crn, uint8_t crm, uint8_t opc1, uint8_t opc2, uint8_t rd,
               Cpu& cpu);
    Cp15Op mcr(uint8_t crn, uint8_t crm, uint8_t opc1, uint8_t opc2, uint8_t rd,
               Cpu& cpu);

    // MMU translate with fault registers populated: on a fault the result
    // carries fsr/far and DFSR (data side) or IFSR (execute side) + FAR are
    // updated exactly like the hardware fault registers.
    WalkResult translate(uint32_t va, AccessKind access, bool user);

    Mmu& mmu() { return mmu_; }
    const Mmu& mmu() const { return mmu_; }

    // Direct register views (tests and the debug server).
    uint32_t sctlr() const { return sctlr_; }
    uint32_t ttbr0() const { return ttbr0_; }
    uint32_t ttbr1() const { return ttbr1_; }
    uint32_t ttbcr() const { return ttbcr_; }
    uint32_t dacr() const { return dacr_; }
    uint32_t dfsr() const { return dfsr_; }
    uint32_t ifsr() const { return ifsr_; }
    uint32_t far() const { return far_; }
    uint32_t tpidrurw() const { return tpidrurw_; }
    uint32_t tpidruro() const { return tpidruro_; }
    uint32_t tpidrprw() const { return tpidrprw_; }
    uint32_t contextidr() const { return contextidr_; }
    uint64_t cache_ops() const { return cache_ops_; }
    uint64_t tlb_ops() const { return tlb_ops_; }
    uint64_t traps() const { return traps_; }

    // SCTLR bits the model honours (others are stored but inert).
    static constexpr uint32_t SCTLR_M = 0x00000001u;  // MMU enable
    static constexpr uint32_t SCTLR_A = 0x00000002u;  // alignment check
    static constexpr uint32_t SCTLR_C = 0x00000004u;  // data cache
    static constexpr uint32_t SCTLR_Z = 0x00000800u;  // branch prediction
    static constexpr uint32_t SCTLR_I = 0x00001000u;  // instruction cache
    static constexpr uint32_t SCTLR_V = 0x00002000u;  // high vectors
    static constexpr uint32_t SCTLR_U = 0x00400000u;  // unaligned access

    static constexpr uint32_t MIDR_VALUE = 0x410FB022u;  // ARM11 MPCore r0p2
    static constexpr uint32_t MPIDR_VALUE = 0x80000000u; // one core, U bit set

private:
    Mmu mmu_; // owns the walk state (and the guest memory pointer)

    uint32_t sctlr_ = 0x00000078u; // reset: RES1 bits [6:3] only
    uint32_t ttbr0_ = 0;
    uint32_t ttbr1_ = 0;
    uint32_t ttbcr_ = 0;
    uint32_t dacr_ = 0xFFFFFFFFu;
    uint32_t dfsr_ = 0;
    uint32_t ifsr_ = 0;
    uint32_t far_ = 0;
    uint32_t contextidr_ = 0;
    uint32_t tpidrurw_ = 0;
    uint32_t tpidruro_ = 0;
    uint32_t tpidrprw_ = 0;

    uint64_t cache_ops_ = 0;
    uint64_t tlb_ops_ = 0;
    uint64_t traps_ = 0;

    void sync_mmu();
    Cp15Op trap(Cp15Op op);
};

const char* cp15_status_name(Cp15Status s);

// ---------------------------------------------------------------------------
// Decode-path hook: dispatch one decoded coprocessor instruction.
// ---------------------------------------------------------------------------

// Outcome of dispatching a Kind::Coproc Insn. `handled` is false when the
// instruction was trapped and reported (never a crash) - the interpreter's
// default clean halt applies then.
struct CoprocReport
{
    bool handled = false;
    Op op = Op::Undefined;
    uint8_t cp = 0;
    uint8_t crn = 0;
    uint8_t crm = 0;
    uint8_t opc1 = 0;
    uint8_t opc2 = 0;
    uint8_t rd = 0;
    const char* module = ""; // "cp15", "vfp", "" when nothing handled it
    const char* detail = "";
};

// Execute one decoded coprocessor insn (MCR/MRC/LDC/STC/CDP from decode.h).
// cp=15 routes to `cp15`, cp=10/cp=11 (VFP) routes to `vfp`; anything else is
// reported in `rep` with handled = false. Returns rep->handled.
bool coproc_execute(const Insn& in, Cpu& cpu, Cp15* cp15, Vfp* vfp, GuestMemory* mem,
                    CoprocReport* rep = nullptr);

// Bundle for the Interpreter::set_coproc hook adapter (coproc_hook below).
struct CoprocTarget
{
    Cp15* cp15 = nullptr;
    Vfp* vfp = nullptr;
    GuestMemory* mem = nullptr;
    CoprocReport last = {};
};

// Adapter with the Interpreter::set_coproc signature: ctx is a CoprocTarget*.
bool coproc_hook(void* ctx, const Insn& in, Cpu& cpu);

} // namespace recomp
} // namespace psds

#endif // PSDS_RECOMPILER_CP15_HPP