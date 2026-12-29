// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Code placement for wavefront measurements (#4961): linked FIRST, this object's .text precedes the
// compiler's own, so WF_PAD_BYTES moves ordinary .text and non-page-aligned warm sections by that amount.
// In buster-cc, app/cc.ld starts this group on a new page after the hot code and before any cold code (#6775).
// Page-aligned hot sections (.text.wf_hot_be, .text.wf_hot_enc) and the following .text.wf_hot_fe keep their
// low 12 address bits under WF_PAD_BYTES alone; compile the driver with -DBUSTER_WF_HOT_PAD_BYTES=N
// (compiler/engine.h, #5237) to perturb hot sections within their 4 KiB pages. A sweep passes the same N to both:
// 0 528 1056 1584 2112 2640 3168 3696 (docs/commands/wavefront-timing.md, "Code placement").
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
