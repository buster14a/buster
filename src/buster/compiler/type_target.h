// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// What the target decides about C's types and constants: x86-64 Linux (docs/c-types-and-constants.md, "What the target
// and the host decide"). Constants, since the engine is built for one target; the names are docs/targets.md's.
#pragma once

#if defined(BUSTER_WF_TEST_WINDOWS_X64) && BUSTER_WF_TEST_WINDOWS_X64
// Windows x64's types, for wf_gates' `target` suite alone, which asks a build with them for types and never for code.
#define BUSTER_WF_TARGET_LONG_BYTES 4u
#define BUSTER_WF_TARGET_LONG_DOUBLE_BYTES 8u
#define BUSTER_WF_TARGET_SIZE_T wf_type_int(WF_RANK_LONG_LONG, true)
#define BUSTER_WF_TARGET_PTRDIFF_T wf_type_int(WF_RANK_LONG_LONG, false)
#define BUSTER_WF_TARGET_UINTMAX_T wf_type_int(WF_RANK_LONG_LONG, true)
#define BUSTER_WF_TARGET_INTMAX_T wf_type_int(WF_RANK_LONG_LONG, false)
#define BUSTER_WF_TARGET_WCHAR_T wf_type_int(WF_RANK_SHORT, true)
#define BUSTER_WF_TARGET_LONG_DOUBLE WF_REAL_F64
#else
#define BUSTER_WF_TARGET_LONG_BYTES 8u
#define BUSTER_WF_TARGET_LONG_DOUBLE_BYTES 16u
// The types of `sizeof` and of `p - q`, and those that `#if` computes in (6.10.1p4).
#define BUSTER_WF_TARGET_SIZE_T wf_type_int(WF_RANK_LONG, true)
#define BUSTER_WF_TARGET_PTRDIFF_T wf_type_int(WF_RANK_LONG, false)
#define BUSTER_WF_TARGET_UINTMAX_T wf_type_int(WF_RANK_LONG, true)
#define BUSTER_WF_TARGET_INTMAX_T wf_type_int(WF_RANK_LONG, false)
#define BUSTER_WF_TARGET_WCHAR_T wf_type_int(WF_RANK_INT, false)
// The format of `long double`, a WfRealFormat.
#define BUSTER_WF_TARGET_LONG_DOUBLE WF_REAL_F80
#endif
// Native widths (bytes) for ABI integer modes on x86-64: machine word, pointer and stack-unwinder word are 8 bytes.
// On x86-64 Linux (LP64) they map to `long` / `unsigned long` by the underlying typedef's signedness; on x86-64
// Windows (LLP64) `long` is 4 bytes while these remain 8 bytes (`long long` / `unsigned long long`).
#define BUSTER_WF_TARGET_WORD_BYTES 8u
#define BUSTER_WF_TARGET_POINTER_BYTES 8u
#define BUSTER_WF_TARGET_UNWIND_WORD_BYTES 8u
#define BUSTER_WF_TARGET_CHAR_UNSIGNED 0u

// x86-64 System V DWARF register numbers and address size for .eh_frame and debug info (#6568, #6265).
#define BUSTER_WF_TARGET_DWARF_ADDR_SIZE 8u
#define BUSTER_WF_TARGET_DWARF_RBX 3u
#define BUSTER_WF_TARGET_DWARF_RBP 6u
#define BUSTER_WF_TARGET_DWARF_RSP 7u
#define BUSTER_WF_TARGET_DWARF_R9 9u
#define BUSTER_WF_TARGET_DWARF_R12 12u
#define BUSTER_WF_TARGET_DWARF_R13 13u
#define BUSTER_WF_TARGET_DWARF_R14 14u
#define BUSTER_WF_TARGET_DWARF_R15 15u
#define BUSTER_WF_TARGET_DWARF_RA 16u
