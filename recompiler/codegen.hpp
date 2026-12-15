/*
 * PSDS recompiler - IR lowering and x86-64 code generation (the backend).
 * Copyright (C) 2026 BlackBearReloaded
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Takes the typed IR (ir.h) produced by the decoder and turns it into native
 * x86-64 code that runs the guest program with the exact semantics of the IR
 * interpreter (interp.cpp). Three stages:
 *
 *   1. lower()   - decode/discover the guest image and lower every instruction
 *                  to a simple SSA-ish LIR: basic blocks, values defined once,
 *                  phi-free - data flow across blocks is reconciled with
 *                  explicit moves through the canonical guest register file
 *                  (GetReg/SetReg/Move), never with phi nodes.
 *   2. emit()    - x86-64 emission of the LIR into a caller-supplied buffer.
 *                  Prologue/epilogue, 16-byte stack alignment at every call and
 *                  the SysV call ABI are tracked by the assembler. Guest
 *                  register file, CPSR and Thumb IT state live in `JitState`;
 *                  no allocation happens inside emitted code.
 *   3. JitEngine - execution harness: lowers + emits into an RW buffer, flips
 *                  it to RX (W^X) and runs the result natively.
 *
 * Every instruction's code records its bytes and a disassembly line, so dump()
 * reports the emitted bytes mapped to guest pc + guest disassembly: the debug
 * server can compare host paths against the guest trace (trace.h).
 *
 * What is emitted natively: data processing (including exact shifter carry-out
 * for immediate shifts), multiply (32-bit and 64-bit result), the address
 * arithmetic of loads/stores, branch control flow, guest call/return (BL/BX/
 * interworking), flag (NZCV) updates with exact ARM carry/overflow semantics.
 * What is a callout into the runtime (never an allocation): guest memory
 * accesses (faults are values, exactly as in the memory model), register-
 * specified shifts (exact ARM amount >= 32 / RRX edge semantics), SWI hook
 * dispatch, the per-instruction fetch preamble (Thumb IT state, trace record,
 * condition evaluation) and dynamic branch dispatch.
 *
 * What cannot be jitted at all: coprocessor space (CP15/MRC/MCR/LDC/STC/CDP),
 * VFP/NEON - the decoder models them for tracing and both the interpreter and
 * the JIT stop cleanly with Halt::Unimplemented. An unresolved dynamic jump
 * (a target outside the compiled blocks) stops cleanly with a local report
 * instead of guessing: JitRunResult::unresolved.
 *
 * C++17, no exceptions.
 */
#ifndef PSDS_RECOMPILER_CODEGEN_H
#define PSDS_RECOMPILER_CODEGEN_H

#include "interp.h"
#include "ir.h"
#include "mem.h"
#include "trace.h"

#include <cstdint>
#include <string>
#include <vector>

namespace psds {
namespace recomp {

// ---------------------------------------------------------------------------
// LIR: simple SSA-ish intermediate with basic blocks.
//
// Each LirInst defines at most two values (dst / dst2, e.g. result + flags
// nibble) and every value id is defined exactly once - SSA-ish. Values are
// block-local: nothing is live across a block boundary, so blocks need no phi
// nodes; data flow that crosses blocks is reconciled by explicit moves
// (GetReg/SetReg/Move) through the canonical guest register file and CPSR in
// JitState. Each LirBlock lowers exactly one guest instruction: the predicated
// entry (Enter) forms a small diamond (guard-fail edge skips the body), and the
// terminator carries the guest control flow (fallthrough, taken branch,
// dynamic dispatch or clean halt).
// ---------------------------------------------------------------------------
constexpr uint32_t kNoVal = 0xFFFFFFFFu;   // "no value" operand
constexpr uint32_t kNoBlock = 0xFFFFFFFFu; // "no successor" block id
constexpr unsigned kValueSlots = 64;       // value slots per block in JitState

enum class LirOp : uint8_t
{
    Const = 0,  // dst = imm
    Move,       // dst = a                        (explicit move)
    GetReg,     // dst = guest r[aux]             (explicit move in)
    SetReg,     // guest r[aux] = a               (explicit move out; aux 15 = raw pc)
    GetCpsr,    // dst = cpsr
    GetCarry,   // dst = cpsr.C ? 1 : 0
    GetOverflow,// dst = cpsr.V ? 1 : 0
    SetNzcv,    // cpsr.NZCV = a                  (a = N<<3|Z<<2|C<<1|V)
    Add,        // dst = a + b
    Sub,        // dst = a - b
    And,        // dst = a & b
    Or,         // dst = a | b
    Eor,        // dst = a ^ b
    Bic,        // dst = a & ~b
    Orn,        // dst = a | ~b
    Not,        // dst = ~a
    Neg,        // dst = -a
    Lsl,        // dst = a << aux                 (aux = 1..31)
    Lsr,        // dst = a >> aux                 (logical)
    Asr,        // dst = a >> aux                 (arithmetic)
    Ror,        // dst = rotate_right(a, aux)
    Shifter,    // dst,dst2 = reg-specified shift callout: aux = ShiftType,
                // a = value, b = amount, c = carry in; dst2 = carry out
    Mul,        // dst = a * b
    Mla,        // dst = a * b + c
    Mls,        // dst = c - a * b
    UMull,      // dst:dst2 = unsigned a*b
    SMull,      // dst:dst2 = signed a*b
    UMlal,      // dst:dst2 = unsigned a*b + (d<<32|c)
    SMlal,      // dst:dst2 = signed   a*b + (d<<32|c)
    Clz,        // dst = count leading zeros of a
    AddFlags,   // dst = a + b + c; dst2 = NZCV nibble (ARM add/adc carry+overflow)
    SubFlags,   // dst = a + ~b + 1; dst2 = NZCV nibble (ARM sub/cmp borrow)
    MakeFlags,  // dst = nibble: N=a, Z=b, C=c, V=d (each 0/1)
    IsZero,     // dst = (a == 0)
    Load,       // dst = guest memory [a] (aux = width: 0=8,1=16,2=32); fault -> exit
    Store,      // guest memory [a] = b (aux = width); fault -> exit
    Swi,        // aux = imm; helper runs the SVC hook; halted -> exit
    Enter,      // dst = per-instruction preamble result (aux = insn id):
                // 0 = execute, 1 = skip body (cond failed), 2 = exit (budget/halt)
    SetItState, // set Thumb IT state: aux = it_len, imm = conds[0..3] (bytes 24..0)
    ClearIt,    // clear Thumb IT state
    SetThumb,   // cpsr.T = a & 1
    SetPc,      // guest r15 = a  (raw store: branch target / interpreter pc)
    JumpIndirect, // dynamic branch: jump to the dispatch stub
    Exit,       // clean halt with aux = Halt, aux2 = Op, imm = pc
    Goto,       // unconditional transfer
    CondJump,   // conditional transfer on value a
    Nop,
};

const char* lir_op_name(LirOp op);

struct LirInst
{
    LirOp op = LirOp::Nop;
    uint32_t dst = kNoVal;  // primary result value id
    uint32_t dst2 = kNoVal; // secondary result (flags nibble / hi word / carry)
    uint32_t a = kNoVal;    // operand values
    uint32_t b = kNoVal;
    uint32_t c = kNoVal;
    uint32_t d = kNoVal;
    uint32_t aux = 0;  // guest register / insn id / width / shift kind
    uint32_t aux2 = 0; // second small field (Op for Exit)
    uint32_t imm = 0;  // immediate / pc
    uint32_t guest_pc = 0;
};

enum class LirTermKind : uint8_t
{
    Goto = 0,     // fallthrough or taken branch (clears_it says which)
    CondJump,     // value `cond` != 0 -> target, else fall
    JumpIndirect, // dynamic branch through the dispatch stub (clears_it)
    Exit,         // clean static halt
};

struct LirTerm
{
    LirTermKind kind = LirTermKind::Goto;
    uint32_t target = kNoBlock; // Goto / CondJump taken (kNoBlock = unresolved)
    uint32_t fall = kNoBlock;   // CondJump not-taken
    uint32_t cond = kNoVal;     // CondJump condition value
    uint32_t target_pc = 0;     // guest pc of `target` (for unresolved reports)
    bool clears_it = false;     // branch semantics: clear Thumb IT state
    // Exit: clean halt record (Halt kind / Op / guest pc).
    uint32_t halt_kind = 0;
    uint32_t halt_op = 0;
    uint32_t halt_pc = 0;
};

struct LirBlock
{
    uint32_t guest_pc = 0;
    uint32_t insn_id = 0;
    bool guarded = false;        // predicated entry (Enter + cond jump)
    uint32_t guard_fail = kNoBlock; // successor when the condition fails
    uint32_t guard_fail_pc = 0;  // guest pc of guard_fail (for unresolved)
    std::vector<LirInst> insts;
    LirTerm term;
    uint32_t host_off = 0; // filled by emit()
};

// ---------------------------------------------------------------------------
// Runtime state for jitted code. Canonical guest state (registers, CPSR) lives
// here; emitted code never allocates.
// ---------------------------------------------------------------------------
struct JitDispatch
{
    const uint8_t* code = nullptr;   // host code base (set by the engine)
    const uint32_t* guest_pcs = nullptr; // sorted guest pcs
    const uint32_t* modes = nullptr;     // 0 = A32, 1 = Thumb, per entry
    const uint32_t* host_offs = nullptr; // host offsets of the per-insn code
    uint32_t count = 0;
};

struct JitState
{
    Cpu cpu; // guest registers + cpsr (interpreter-identical layout)
    GuestMemory* mem = nullptr;
    uint64_t steps = 0;
    uint64_t step_limit = ~0ull;
    uint32_t cur_pc = 0;
    uint8_t eff_s = 0; // effective S bit after the Thumb IT patch
    uint8_t it_cond[4] = {0, 0, 0, 0};
    uint8_t it_len = 0;
    uint8_t it_pos = 0;
    uint8_t exit_unresolved = 0;
    SvcHook svc_hook = nullptr;
    void* svc_ctx = nullptr;
    CoprocHook coproc_hook = nullptr;
    void* coproc_ctx = nullptr;
    TraceLog* trace = nullptr;
    const Insn* insns = nullptr;
    const uint32_t* insn_pcs = nullptr;
    const JitDispatch* dispatch = nullptr;
    RunResult halt = {};
    uint32_t slots[kValueSlots] = {0}; // SSA value slots (block-local)
};

// Host entry of emitted code: runs until halt / budget / unresolved target.
typedef uint64_t (*JitEntryFn)(JitState* state);

// ---------------------------------------------------------------------------
// Codegen: discovery + lowering + x86-64 emission.
// ---------------------------------------------------------------------------
class Codegen
{
public:
    Codegen();

    // Decode and lower the guest image [code_base, code_base+code_size) found
    // in `mem`. `entry` is the first instruction (bit 0 or `thumb` selects the
    // instruction set). Basic blocks are discovered from the entry: direct
    // branch targets, call return points and fallthroughs; dynamic branch
    // targets are recorded as unresolved and resolved by the dispatch table at
    // run time. Returns false and sets error() on failure.
    bool lower(const GuestMemory& mem, uint32_t code_base, uint32_t code_size,
               uint32_t entry, bool thumb);

    // Emit x86-64 code for the lowered function into a caller-supplied buffer.
    // Returns the number of bytes written (or needed when buf == nullptr), or
    // 0 on error. With buf == nullptr the call is a measurement pass and
    // nothing is written. Prologue/epilogue, SysV alignment at every call and
    // rel32 fixups are handled internally.
    size_t emit(uint8_t* buf, size_t cap);

    size_t code_size() const { return emitted_size_; } // host bytes emitted
    const std::string& error() const { return error_; }
    bool lowered() const { return lowered_; }
    bool emitted() const { return emitted_; }

    // LIR access for tests and tooling.
    const std::vector<LirBlock>& blocks() const { return blocks_; }
    const std::vector<Insn>& insns() const { return insns_; }
    const std::vector<uint32_t>& insn_pcs() const { return insn_pcs_; }
    const std::vector<bool>& insn_modes() const { return insn_modes_; }
    const std::vector<uint32_t>& insn_host_offs() const { return insn_host_off_; }
    uint32_t entry_block() const { return entry_block_; }

    // SysV call-site accounting of the last emit(): every call must see a
    // 16-byte-aligned stack. Both should hold; tests assert it.
    unsigned call_sites() const { return call_sites_; }
    unsigned misaligned_calls() const { return misaligned_calls_; }

    // Dispatch table pieces (sorted by guest pc; host offsets are relative to
    // the emitted code base).
    const std::vector<uint32_t>& dispatch_pcs() const { return dispatch_pcs_; }
    const std::vector<uint32_t>& dispatch_offs() const { return dispatch_offs_; }
    const std::vector<uint32_t>& dispatch_modes() const { return dispatch_modes_; }

    // Disassembly dump of the emitted bytes: per-block guest trace line
    // (same format as trace.h) followed by the host instructions with their
    // offsets and bytes, so the debug server can compare paths.
    std::string dump() const;

    // Coverage stats for reports.
    struct Stats
    {
        uint32_t insns = 0;
        uint32_t blocks = 0;
        uint32_t lir_insts = 0;
        uint32_t host_bytes = 0;
        uint32_t unresolved_sites = 0;
    };
    Stats stats() const;

private:
    bool lowered_ = false;
    bool emitted_ = false;
    std::string error_;
    std::vector<LirBlock> blocks_;
    std::vector<Insn> insns_;
    std::vector<uint32_t> insn_pcs_;
    std::vector<bool> insn_modes_;
    std::vector<uint32_t> insn_block_; // insn id -> block id
    uint32_t entry_block_ = kNoBlock;
    uint32_t code_base_ = 0;
    uint32_t code_size_ = 0;
    size_t emitted_size_ = 0;
    unsigned call_sites_ = 0;
    unsigned misaligned_calls_ = 0;

    // Emission bookkeeping (valid after emit()).
    std::vector<uint32_t> insn_host_off_; // insn id -> host offset
    std::vector<uint32_t> dispatch_pcs_;  // sorted dispatch keys
    std::vector<uint32_t> dispatch_offs_;
    std::vector<uint32_t> dispatch_modes_;
    std::string dump_text_;
};

// ---------------------------------------------------------------------------
// Execution harness: compiles a guest program and runs it natively.
// ---------------------------------------------------------------------------
struct JitRunResult
{
    RunResult run;                // interpreter-shaped result
    bool unresolved = false;      // dynamic branch left the compiled blocks
    uint32_t unresolved_pc = 0;   // its target - clean local report (wiki C09)
};

class JitEngine
{
public:
    JitEngine();
    ~JitEngine();
    JitEngine(const JitEngine&) = delete;
    JitEngine& operator=(const JitEngine&) = delete;

    // Lower + emit [code_base, code_base+code_size) into an RW buffer and flip
    // it to RX before it can run (W^X). Returns false with error() on failure.
    // `mem` stays the guest memory for the run (guest loads/stores go there).
    bool compile(GuestMemory& mem, uint32_t code_base, uint32_t code_size,
                 uint32_t entry, bool thumb);

    // Start state, matching Interpreter::reset (bit 0 of entry = Thumb).
    void reset(uint32_t entry, uint32_t sp, bool thumb);
    void set_svc(SvcHook hook, void* ctx) { state_.svc_hook = hook; state_.svc_ctx = ctx; }
    // Optional coprocessor model (cp15.hpp's coproc_hook adapter); without one
    // coprocessor instructions halt cleanly, exactly like the interpreter.
    void set_coproc(CoprocHook hook, void* ctx)
    {
        state_.coproc_hook = hook;
        state_.coproc_ctx = ctx;
    }

    // The W^X code buffer (RX after compile) for tests/tools.
    const void* code_ptr() const { return code_; }
    size_t code_cap() const { return code_cap_; }

    // Run until halt, `max_steps` instructions or an unresolved target.
    JitRunResult run(uint64_t max_steps);

    JitState& state() { return state_; }
    const JitState& state() const { return state_; }
    TraceLog trace;
    const std::string& error() const { return error_; }
    std::string dump() const { return codegen_.dump(); }
    const Codegen& codegen() const { return codegen_; }

private:
    Codegen codegen_;
    JitState state_;
    std::string error_;
    uint8_t* code_ = nullptr;   // RW->RX mmap'd buffer
    size_t code_cap_ = 0;
    JitDispatch dispatch_;
    std::vector<uint32_t> dispatch_pcs_;
    std::vector<uint32_t> dispatch_offs_;
    std::vector<uint32_t> dispatch_modes_;
};

} // namespace recomp
} // namespace psds

#endif // PSDS_RECOMPILER_CODEGEN_H
