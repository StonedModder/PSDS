/*
 * ps5-3ds - PSDS guest OS service layer: Result codes.
 * Copyright (C) 2026 BlackBearReloaded
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * 3DS Result encoding (3dbrew "Error codes"): bit 31 = error flag,
 * bits 27-29 = level, bits 21-24 = module, bits 0-10 = description.
 * Zero is the one universally agreed success value.
 *
 * The non-zero values below are PSDS-internal codes built on that layout.
 * They are deterministic and well-defined, but they are NOT verified to be
 * bit-identical with retail codes; where a retail value is known it is named
 * in the comment next to the constant.
 */
#pragma once

#include <cstdint>

namespace psds::runtime
{

using Result = std::uint32_t;

inline constexpr Result OK = 0;

// Build a Result from the 3DS encoding fields.
constexpr Result make_result(unsigned level, unsigned module,
                             unsigned description)
{
    return (1u << 31) | ((level & 0x7u) << 27) | ((module & 0xFu) << 21) |
           (description & 0x7FFu);
}

constexpr bool is_error(Result r) { return (r & 0x80000000u) != 0; }

// PSDS module IDs (the low nibble of the module field). Guest OS slice.
inline constexpr unsigned mod_kernel = 0x1u; // SVC / handle table
inline constexpr unsigned mod_srv = 0x2u;    // service manager
inline constexpr unsigned mod_fs = 0x3u;     // virtual filesystem
inline constexpr unsigned mod_ipc = 0x4u;    // IPC marshalling

namespace err
{

// SVC / handle table
inline constexpr Result invalid_handle =
    make_result(4, mod_kernel, 0x001); // bad or stale handle
inline constexpr Result invalid_address =
    make_result(4, mod_kernel, 0x002); // pointer rejected before use
inline constexpr Result invalid_priority =
    make_result(4, mod_kernel, 0x003); // thread priority out of range
inline constexpr Result invalid_reset_type =
    make_result(4, mod_kernel, 0x004); // event/timer reset type
inline constexpr Result timeout =
    make_result(4, mod_kernel, 0x005); // wait timed out
inline constexpr Result not_owner =
    make_result(4, mod_kernel, 0x006); // ReleaseMutex on foreign mutex
inline constexpr Result invalid_svc =
    make_result(4, mod_kernel, 0x007); // SVC number has no handler
inline constexpr Result cancelled =
    make_result(4, mod_kernel, 0x008); // wait cancelled by object teardown
inline constexpr Result thread_exited =
    make_result(4, mod_kernel, 0x009); // target thread already exited
inline constexpr Result invalid_memory_op =
    make_result(4, mod_kernel, 0x00A); // ControlMemory operation or
                                      // permission set not usable here
inline constexpr Result invalid_memory_state =
    make_result(4, mod_kernel, 0x00B); // operation refused by the region's
                                      // current MemoryState
inline constexpr Result out_of_memory =
    make_result(4, mod_kernel, 0x00C); // ControlMemory allocation exhausted
                                      // its region window
inline constexpr Result misaligned_address =
    make_result(4, mod_kernel, 0x00D); // ControlMemory/arbiter address is not
                                      // on its required boundary
inline constexpr Result misaligned_size =
    make_result(4, mod_kernel, 0x00E); // size is not a non-zero multiple of
                                      // the 0x1000 page
inline constexpr Result invalid_arbiter_type =
    make_result(4, mod_kernel, 0x00F); // ArbitrateAddress type outside 0-4

// service manager / dispatch
inline constexpr Result service_not_found =
    make_result(4, mod_srv, 0x001); // retail srv: reports 0xD8E007F7 ("not
                                    // found") for an unknown port; ours is a
                                    // PSDS code with the same role
inline constexpr Result invalid_command =
    make_result(6, mod_srv, 0x002); // command id not in the service table
inline constexpr Result unimplemented =
    make_result(6, mod_srv, 0x003); // known command, handler is a stub
inline constexpr Result invalid_session =
    make_result(4, mod_srv, 0x004); // SendSyncRequest on a dead session
inline constexpr Result queue_full =
    make_result(4, mod_srv, 0x005); // request queue refused the message
inline constexpr Result client_not_registered =
    make_result(4, mod_srv, 0x006); // srv: command used before RegisterClient

// IPC marshalling
inline constexpr Result invalid_header =
    make_result(4, mod_ipc, 0x001); // malformed command header
inline constexpr Result invalid_descriptor =
    make_result(4, mod_ipc, 0x002); // translate descriptor rejected

// filesystem
inline constexpr Result not_found =
    make_result(4, mod_fs, 0x001); // no such path in the mount
inline constexpr Result already_exists =
    make_result(4, mod_fs, 0x002); // O_EXCL collision
inline constexpr Result invalid_path =
    make_result(4, mod_fs, 0x003); // "..", absolute, empty or embedded NUL
inline constexpr Result access_denied =
    make_result(4, mod_fs, 0x004); // flags vs file mode
inline constexpr Result out_of_bounds =
    make_result(4, mod_fs, 0x005); // offset beyond the file
inline constexpr Result io_error =
    make_result(4, mod_fs, 0x006); // mount failed mid-operation
inline constexpr Result directory_not_empty =
    make_result(4, mod_fs, 0x007); // DeleteDirectory on a non-empty dir

} // namespace err

} // namespace psds::runtime
