/* SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception */
/* Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md. */
/* Additions to lld's own layout for buster-cc (drivers.flags). The first fills the last page of the initialised data. The kernel clears what is
   behind the data in that page, which takes a fault and a copy of the page in every process, and an ordinary compile never uses the page. */
SECTIONS { .wf_data_end : { BYTE(0); . = ALIGN(4096); } } INSERT BEFORE .bss;
/* The code starts on 64 KiB, which is what the kernel maps at one fault: the functions that every process runs come first (cc.order). */
SECTIONS { .wf_text_front : { . = ALIGN(65536); } } INSERT BEFORE .text;
/* What glibc's start writes and nothing changes afterwards comes first among the data, on pages of its own, and wf_cc_protect (cc_start.c) makes
   them read-only. `-z relro` does the same with a segment of its own, for which every process pays. */
SECTIONS { .wf_protected : { wf_cc_protected = .; } } INSERT BEFORE .tdata;
SECTIONS { .wf_protected_end : { . = ALIGN(4096); wf_cc_protected_end = .; } .data : { } } INSERT AFTER .got;
ASSERT(wf_cc_protected % 4096 == 0 && ADDR(.init_array) >= wf_cc_protected && ADDR(.data.rel.ro) >= wf_cc_protected &&
       ADDR(.got) + SIZEOF(.got) <= wf_cc_protected_end && ADDR(.data) >= wf_cc_protected_end && ADDR(.got.plt) >= wf_cc_protected_end,
       "buster-cc's protected pages hold something else")
