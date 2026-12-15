/*
 * PSDS recompiler - ARMv6K (A32) + Thumb / Thumb-2 (T32) instruction decoder.
 * Copyright (C) 2026 BlackBearReloaded
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Decodes one instruction into the typed IR in ir.h. Covers the instruction
 * classes 3DS code actually uses: data processing (immediate / register /
 * shifted, expanded immediates), multiply (32-bit and 64-bit result),
 * load/store single (byte/half/signed/double, all addressing modes),
 * load/store multiple (IA/IB/DA/DB, push/pop forms), branches (b/bl/bx/blx
 * register and immediate), SWI, conditional execution (every A32 instruction
 * plus Thumb conditional branches and IT blocks), Thumb-2 wide forms
 * (movw/movt, addw/subw, modified immediates, wide ldr/str/ldrd/strd, wide
 * ldm/stm, wide b/bl/blx, mla/mls/long multiplies), MRS/MSR, CLZ and the
 * coprocessor space (decoded to typed IR so traces show it; the interpreter
 * traps cleanly on it).
 *
 * Encodings were verified against llvm-mc (clang 20) output; the test suite
 * pins representative encodings for every accepted form.
 * C++17, no exceptions.
 */
#ifndef PSDS_RECOMPILER_DECODE_H
#define PSDS_RECOMPILER_DECODE_H

#include "ir.h"

namespace psds {
namespace recomp {

// True when a Thumb halfword begins a 32-bit (wide) instruction: bits 15-11 in
// {11101, 11110, 11111}.
bool thumb32_prefix(uint16_t hw1);

// Decode one A32 instruction word executing at `pc`.
Insn decode_arm(uint32_t word, uint32_t pc);

// Decode one T32 instruction starting at `pc`. `hw2` is the following
// halfword; it is only consulted for 32-bit forms.
Insn decode_thumb(uint16_t hw1, uint16_t hw2, uint32_t pc);

// A32 expanded immediate: ROR(imm8, 2*rot4). If `carry` is non-null it receives
// the shifter carry-out (unchanged when rot4 == 0).
uint32_t expand_imm_arm(uint32_t imm12, uint32_t* carry, uint32_t carry_in);

// T32 modified immediate (ThumbExpandImm), fields i:imm3:imm8 packed as
// imm12 = i:imm3:imm8 (12 bits).
uint32_t expand_imm_thumb(uint32_t imm12, uint32_t* carry, uint32_t carry_in);

} // namespace recomp
} // namespace psds

#endif // PSDS_RECOMPILER_DECODE_H
