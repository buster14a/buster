/* SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception */
/* Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md. */
/* Additions to lld's own layout for buster-cc (drivers.flags). The first fills the last page of the initialised data. The kernel clears what is
   behind the data in that page, which takes a fault and a copy of the page in every process, and an ordinary compile never uses the page. */
SECTIONS { .wf_data_end : { BYTE(0); . = ALIGN(4096); } } INSERT BEFORE .bss;
/* The code starts on 64 KiB, which is what the kernel maps at one fault: the functions that every process runs come first (cc.order). */
SECTIONS { .wf_text_front : { . = ALIGN(65536); } } INSERT BEFORE .text;
