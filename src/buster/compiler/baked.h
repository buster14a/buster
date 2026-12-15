// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// BUSTER_BAKED puts a variable in the executable's buster_baked section (#590): the state the initializers write
// (x86_encoder_initialize's table for x86_encode, x86_semantics_initialize's and x86_disassembler_initialize's), which
// build.sh has the linked executable write into its own file (bake-tables, baked.c), so that a command starts with it
// built rather than building it. The section is data with file bytes: a process reads its pages from the page cache,
// shared with every other process, as they are touched, and an executable that isn't baked (a PIE, or one linked
// without build.sh) builds them as before. Where lld's start order script gives it a segment of its own
// (cmake/BusterStartOrder.cmake), the bake makes that segment read-only (#2886, baked.c's bake_seal), which the kernel
// can then map by huge pages: a link reads none of them, and every other command makes their pages writable as it
// starts (main.c's main_baked_writable). BUSTER_BAKED is for the state main.c's units share
// (x86_64_encoder.c's BUSTER_X86_SHARED). A unit of its own (a benchmark's) keeps its copies in .bss.
#ifndef BUSTER_BAKED_H
#define BUSTER_BAKED_H
#if defined(BUSTER_UNIT)
#define BUSTER_BAKED __attribute__((section("buster_baked")))
#else
#define BUSTER_BAKED
#endif
#endif
