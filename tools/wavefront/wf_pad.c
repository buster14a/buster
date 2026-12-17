// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Code placement for wavefront measurements (#4961): linked FIRST, this object's .text precedes the
// compiler's own, so WF_PAD_BYTES moves every function of the production driver by that amount.
// (A pad in a named section of the same unit lands after its functions and moves nothing.)
#ifndef WF_PAD_BYTES
#define WF_PAD_BYTES 0
#endif
#define BUSTER_WF_PAD_STR_I(x) #x
#define BUSTER_WF_PAD_STR(x) BUSTER_WF_PAD_STR_I(x)

__asm__(
    ".text\n"
    ".globl wf_text_pad\n"
    "wf_text_pad:\n"
    ".space " BUSTER_WF_PAD_STR(WF_PAD_BYTES) ", 0xcc\n"
);
