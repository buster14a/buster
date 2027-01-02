// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Wavefront Engine: L1D/L2 tile-locked vertical SoA C compiler for AMD Zen 5.
#pragma once

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <buster/base.h>
#include <buster/isa.h>
#include <cpuid.h>
#include <elf.h>
#include <errno.h>
#include <fcntl.h>
#include <float.h>
#include <linux/futex.h>
#include <pthread.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/random.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/uio.h>
#include <sys/utsname.h>
#include <sys/vfs.h>
#include <time.h>
#include <unistd.h>
// The sanitizers' own, which os.h includes too: inside the attribute below their functions would become internal, and the fuzzer declares one as weak.
#if defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(leak_sanitizer)
#include <sanitizer/lsan_interface.h>
#endif
#if __has_feature(memory_sanitizer) || __has_feature(thread_sanitizer)
#include <sanitizer/linux_syscall_hooks.h>
#endif
#endif

// After every system header. What os.h declares stays inside the program, as if it were `static` (docs/modules.md, "Programs that are still one
// file").
#pragma clang attribute push(__attribute__((internal_linkage)), apply_to = any(function, variable(is_global)))
// The engine has names of its own for the system's calls (os_names.h) and leaves the base's unused.
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-function"
#include <buster/os.h>
#pragma clang diagnostic pop
#pragma clang attribute pop
// Its macros carry glibc's names.
#include <buster/compiler/os_names.h>
#include <buster/compiler/parameters.h>
#include <buster/compiler/type_target.h>

// The floating literal pool stores the ten bytes of a long double literal: the significand in f64_pool and the sign and
// exponent in f64_ld_hi.
#include <buster/compiler/number.h>

// Gate aid, off by default (wf_gates' ASan+UBSan build turns it on): a branch to a label that is never placed fails
// the compile, naming the function (wf_flush_and_patch_tile). Production builds pay nothing for it.
#ifndef BUSTER_WF_CHECK_LABELS
#define BUSTER_WF_CHECK_LABELS 0
#endif

// Another, off by default (its ASan+UBSan and MSan builds turn it on): every table that can grow and the tile start as small as a small unit's and
// grow by a sixteenth, from some size on by a quarter, so that they move often. What they leave is overwritten, so that a pointer kept across a move reads garbage, and 64 bytes behind
// each column may not be written: the process ends with the table's number if they were (wf_check_tables).
#ifndef BUSTER_WF_CHECK_TABLES
#define BUSTER_WF_CHECK_TABLES 0
#endif

// The same for the shapes of declarators that are read without wf_parse_decl_item_cold: each asks the reader too and ends the
// process if it says something else (wf_check_declarator).
#ifndef BUSTER_WF_CHECK_DECLARATORS
#define BUSTER_WF_CHECK_DECLARATORS BUSTER_WF_CHECK_LABELS
#endif

// Optimizing path seam (#5520, #5522 Opt-1): 0 in -O0 production builds (zero code/struct growth),
// 1 in buster-opt and wf_opt_test.
#ifndef BUSTER_WF_OPT
#define BUSTER_WF_OPT 0
#endif
#if BUSTER_WF_OPT
#include <buster/compiler/opt/state.h>
#endif
// Persistent warm daemon seam (#7276): 0 in strict 0C builds (buster-cc, buster-opt, buster-cxx, buster-wf -> +0 B),
// 1 in buster-wfd.
#ifndef BUSTER_WF_DAEMON
#define BUSTER_WF_DAEMON 0
#endif
#if BUSTER_WF_DAEMON
typedef struct WfDaemonWatch WfDaemonWatch;
#endif

// The C++ front end's text (#6135): 1 in buster-cxx, where the engine's lexer, interner and preprocessor read C++ and
// a tile goes to compiler/cxx/ instead of the lowering. 0 everywhere else: C's drivers then compile the same tokens as
// before, so that what stands under it can't change them.
#ifndef BUSTER_WF_CXX
#define BUSTER_WF_CXX 0
#endif
#if BUSTER_WF_CXX
#include <buster/compiler/cxx/state.h>
#endif

#define BUSTER_WF_HUGE_PAGE (UINT64_C(1) << 21)
#define BUSTER_WF_SLAB_BYTES (UINT64_C(256) << 20)
#define BUSTER_WF_SRC_PAD 256u
#define BUSTER_WF_CR_DONE UINT32_MAX // cur_cr_end when there is no lone carriage return up to the file's end
#ifndef BUSTER_WF_TILE_MAX
#define BUSTER_WF_TILE_MAX 262144u
#endif
// Parsing a deferred struct body (wf_stack_room_cold, #5443): the stack that may be in use before the limit is looked up,
// the soft limit then asked for, and what is kept free for the body itself.
#define BUSTER_WF_STACK_ROOM ((uintptr_t)512u << 10)
#define BUSTER_WF_STACK_RAISED ((uintptr_t)64u << 20)
#define BUSTER_WF_STACK_KEPT ((uintptr_t)4u << 20)
#define BUSTER_WF_TILE_PAD 64u
// The constants that can wait in nested constant expressions, and the bytes of one (WfConst).
#define BUSTER_WF_CONST_POOL 1024u
#define BUSTER_WF_CONST_BYTES 48u
#define BUSTER_WF_CONST_VAL_CAP 16u
#ifndef BUSTER_WF_MADV_POPULATE_WRITE
#define BUSTER_WF_MADV_POPULATE_WRITE 23
#endif
// On the 9700X, 64 KiB at a time took 0.141 M kernel cycles off Lua's lstrlib.c, 128 KiB 0.136 M, 256 KiB 0.143 M,
// and off a unit with <stdio.h> alone 0.038 M, 0.024 M and 0.025 M (#4961).
#define BUSTER_WF_VFS_POPULATE_STEP 65536u
// Where only what a huge page has no room for lies in small pages, as a rule little.
#define BUSTER_WF_FRONT_POPULATE_STEP 16384u

// Where a function lies in a driver whose link doesn't order them: BUSTER_WF_PLACED goes into its attributes. buster-cc is built with
// BUSTER_WF_ORDERED, which leaves each function in a section of its own, and app/cc.order orders those (wf_layout, tools/dev/layout.c).
#ifndef BUSTER_WF_ORDERED
#define BUSTER_WF_ORDERED 0
#endif
#if BUSTER_WF_ORDERED
#define BUSTER_WF_PLACED(name)
#define BUSTER_WF_PAGE_HEAD 64
#else
#define BUSTER_WF_PLACED(name) , section(name)
#define BUSTER_WF_PAGE_HEAD 4096
#endif

// Opt-in intra-page hot-section placement knob (#5237): 0 (default) leaves production binaries bit-for-bit identical
// with 4096-byte-aligned hot section heads. A positive plain integer N shifts .text.wf_hot_be*, .text.wf_hot_enc and
// .text.wf_hot_fe within their 4 KiB pages: module-level asm anchors each section at 4096 and emits (N & ~63) bytes
// of 0xcc padding before any hot function while head alignment drops to 64, and when (N & 63) != 0 each hot function
// takes (N & 63) pre-entry NOPs so non-64-byte shifts (16, 32, 48, 1040, ...) also vary addr[5:0] without collapsing
// inter-function 64-byte spacing or executing extra instructions.
#ifndef BUSTER_WF_HOT_PAD_BYTES
#define BUSTER_WF_HOT_PAD_BYTES 0
#endif
#if (BUSTER_WF_HOT_PAD_BYTES) < 0
#error "BUSTER_WF_HOT_PAD_BYTES must be non-negative"
#endif
#if (BUSTER_WF_HOT_PAD_BYTES) != 0
#define BUSTER_WF_HOT_PAD_STR_I(x) #x
#define BUSTER_WF_HOT_PAD_STR(x) BUSTER_WF_HOT_PAD_STR_I(x)
#define BUSTER_WF_HOT_HEAD_ALIGN 64
#if ((BUSTER_WF_HOT_PAD_BYTES) & 63) != 0
#define BUSTER_WF_HOT_SUBLINE __attribute__((patchable_function_entry((BUSTER_WF_HOT_PAD_BYTES) & 63, (BUSTER_WF_HOT_PAD_BYTES) & 63)))
#else
#define BUSTER_WF_HOT_SUBLINE
#endif
#if ((BUSTER_WF_HOT_PAD_BYTES) & ~63) != 0
#define BUSTER_WF_HOT_PAD_SPACE ".space ((" BUSTER_WF_HOT_PAD_STR(BUSTER_WF_HOT_PAD_BYTES) ") - ((" BUSTER_WF_HOT_PAD_STR(BUSTER_WF_HOT_PAD_BYTES) ") & 63)), 0xcc\n"
#else
#define BUSTER_WF_HOT_PAD_SPACE ""
#endif
#if !BUSTER_WF_ORDERED
__asm__(
    ".pushsection .text.wf_hot_be_head,\"ax\",@progbits\n"
    ".balign 4096\n"
    BUSTER_WF_HOT_PAD_SPACE
    ".popsection\n"
    ".pushsection .text.wf_hot_be_walk,\"ax\",@progbits\n"
    ".popsection\n"
    ".pushsection .text.wf_hot_be,\"ax\",@progbits\n"
    ".popsection\n"
    ".pushsection .text.wf_hot_enc,\"ax\",@progbits\n"
    ".balign 4096\n"
    BUSTER_WF_HOT_PAD_SPACE
    ".popsection\n"
    ".pushsection .text.wf_hot_fe,\"ax\",@progbits\n"
    ".balign 4096\n"
    BUSTER_WF_HOT_PAD_SPACE
    ".popsection\n"
);
#endif
#else
#define BUSTER_WF_HOT_HEAD_ALIGN BUSTER_WF_PAGE_HEAD
#define BUSTER_WF_HOT_SUBLINE
#endif

#if defined(__clang__) && defined(__x86_64__)
#define BUSTER_WF_PRESERVE_MOST __attribute__((noinline, preserve_most))
#define BUSTER_WF_PRESERVE_WARM __attribute__((noinline, preserve_most BUSTER_WF_PLACED(".text.wf_warm_be")))
#define BUSTER_WF_PRESERVE_WARM_HEAD __attribute__((noinline, preserve_most, aligned(BUSTER_WF_PAGE_HEAD) BUSTER_WF_PLACED(".text.wf_warm_be")))
#define BUSTER_WF_PRESERVE_WARM_OZ __attribute__((noinline, minsize BUSTER_WF_PLACED(".text.wf_warm_be")))
#define BUSTER_WF_PRESERVE_WARM_PM __attribute__((noinline, preserve_most, minsize BUSTER_WF_PLACED(".text.wf_warm_be")))
#define BUSTER_WF_PRESERVE_WARM_FE __attribute__((noinline, preserve_most BUSTER_WF_PLACED(".text.wf_warm_fe")))
// The three for .text.unlikely. have no `minsize`, whatever their names say: a few hundred of these functions do run, once a declaration or an
// expression of some kind, and took 0.2% to 0.8% more of the lowering's instructions with it. The file is 18 KB larger without.
#define BUSTER_WF_PRESERVE_COLD __attribute__((noinline, cold, preserve_most))
#define BUSTER_WF_PRESERVE_COLD_OZ __attribute__((noinline, cold, preserve_most))
#define BUSTER_WF_COLD_OZ __attribute__((noinline, cold))
#define BUSTER_WF_PRESERVE_FE_COLD __attribute__((noinline, cold, preserve_most BUSTER_WF_PLACED(".text.wf_cold")))
// What hardly any unit runs. Among the cold functions that every unit runs a few times, it would only move those.
#define BUSTER_WF_PRESERVE_RARE __attribute__((noinline, cold, preserve_most, minsize BUSTER_WF_PLACED(".text.wf_cold")))
#define BUSTER_WF_PRESERVE_TAIL_COLD __attribute__((noinline, cold, preserve_most BUSTER_WF_PLACED(".text.wf_cold_tail")))
#define BUSTER_WF_PRESERVE_END_COLD __attribute__((noinline, cold, preserve_most BUSTER_WF_PLACED(".text.wf_cold_end")))
#define BUSTER_WF_PRESERVE_END_COLD_OZ __attribute__((noinline, cold, preserve_most, minsize BUSTER_WF_PLACED(".text.wf_cold_end")))
#define BUSTER_WF_HOT_BE_PM __attribute__((noinline, minsize, aligned(64) BUSTER_WF_PLACED(".text.wf_hot_be"))) BUSTER_WF_HOT_SUBLINE
#define BUSTER_WF_HOT_BE_PM_CC __attribute__((noinline, minsize, aligned(64) BUSTER_WF_PLACED(".text.wf_hot_be"))) BUSTER_WF_HOT_SUBLINE
// Without `minsize` too, whatever the name says: its 35 functions had 0.1% to 0.2% more instructions with it, and as many or more L1I misses.
#define BUSTER_WF_WARM_OZ __attribute__((noinline BUSTER_WF_PLACED(".text.wf_warm_be")))
#define BUSTER_WF_UNLIKELY_OZ __attribute__((noinline, minsize BUSTER_WF_PLACED(".text.unlikely.")))
#define BUSTER_WF_PRESERVE_UNLIKELY __attribute__((noinline, preserve_most BUSTER_WF_PLACED(".text.unlikely.")))
#else
#define BUSTER_WF_PRESERVE_MOST __attribute__((noinline))
#define BUSTER_WF_PRESERVE_WARM __attribute__((noinline BUSTER_WF_PLACED(".text.wf_warm_be")))
#define BUSTER_WF_PRESERVE_WARM_HEAD __attribute__((noinline, aligned(BUSTER_WF_PAGE_HEAD) BUSTER_WF_PLACED(".text.wf_warm_be")))
#define BUSTER_WF_PRESERVE_WARM_OZ __attribute__((noinline BUSTER_WF_PLACED(".text.wf_warm_be")))
#define BUSTER_WF_PRESERVE_WARM_PM __attribute__((noinline BUSTER_WF_PLACED(".text.wf_warm_be")))
#define BUSTER_WF_PRESERVE_WARM_FE __attribute__((noinline BUSTER_WF_PLACED(".text.wf_warm_fe")))
#define BUSTER_WF_PRESERVE_COLD __attribute__((noinline, cold))
#define BUSTER_WF_PRESERVE_COLD_OZ __attribute__((noinline, cold))
#define BUSTER_WF_COLD_OZ __attribute__((noinline, cold))
#define BUSTER_WF_PRESERVE_FE_COLD __attribute__((noinline, cold BUSTER_WF_PLACED(".text.wf_cold")))
#define BUSTER_WF_PRESERVE_RARE __attribute__((noinline, cold BUSTER_WF_PLACED(".text.wf_cold")))
#define BUSTER_WF_PRESERVE_TAIL_COLD __attribute__((noinline, cold BUSTER_WF_PLACED(".text.wf_cold_tail")))
#define BUSTER_WF_PRESERVE_END_COLD __attribute__((noinline, cold BUSTER_WF_PLACED(".text.wf_cold_end")))
#define BUSTER_WF_PRESERVE_END_COLD_OZ __attribute__((noinline, cold BUSTER_WF_PLACED(".text.wf_cold_end")))
#define BUSTER_WF_HOT_BE_PM __attribute__((noinline, aligned(64) BUSTER_WF_PLACED(".text.wf_hot_be"))) BUSTER_WF_HOT_SUBLINE
#define BUSTER_WF_HOT_BE_PM_CC __attribute__((noinline, aligned(64) BUSTER_WF_PLACED(".text.wf_hot_be"))) BUSTER_WF_HOT_SUBLINE
#define BUSTER_WF_WARM_OZ __attribute__((noinline BUSTER_WF_PLACED(".text.wf_warm_be")))
#define BUSTER_WF_UNLIKELY_OZ __attribute__((noinline BUSTER_WF_PLACED(".text.unlikely.")))
#define BUSTER_WF_PRESERVE_UNLIKELY __attribute__((noinline BUSTER_WF_PLACED(".text.unlikely.")))
#endif
// A PRESERVE function saves each register that it uses for its caller, which is free where the function nearly never runs and keeps the caller from
// saving any. One that runs is better without: its caller knows what it changes (-enable-ipra) and has little to keep. The lowering's 160 functions
// that ran most had 0.6% of sqlite3.c's instructions in such saves and 1.4% of the RAD units'. These are for them, by section.
#define BUSTER_WF_NOINLINE __attribute__((noinline))
#define BUSTER_WF_TAIL_COLD __attribute__((noinline, cold BUSTER_WF_PLACED(".text.wf_cold_tail")))
#define BUSTER_WF_COLD_END_OZ __attribute__((noinline, cold, minsize BUSTER_WF_PLACED(".text.wf_cold_end")))
#define BUSTER_WF_UNLIKELY __attribute__((noinline BUSTER_WF_PLACED(".text.unlikely.")))
// For speed: `minsize` cost the walk over an expression 1.8% of the lowering's instructions on sqlite3.c, to save 140 bytes of 3,000.
#define BUSTER_WF_HOT_BE_FAST __attribute__((noinline, aligned(64) BUSTER_WF_PLACED(".text.wf_hot_be"))) BUSTER_WF_HOT_SUBLINE
#define BUSTER_WF_WARM __attribute__((noinline BUSTER_WF_PLACED(".text.wf_warm_be")))
#define BUSTER_WF_WARM_FE __attribute__((noinline BUSTER_WF_PLACED(".text.wf_warm_fe")))
#define BUSTER_WF_COLD __attribute__((noinline, cold))
#define BUSTER_WF_COLD_END __attribute__((noinline, cold BUSTER_WF_PLACED(".text.wf_cold_end")))
// Past the hot sections, so that they keep their places, but compiled as code that runs: for size, for speed, or preserving registers.
#define BUSTER_WF_END __attribute__((noinline BUSTER_WF_PLACED(".text.wf_cold_end")))
#if defined(__clang__) && defined(__x86_64__)
#define BUSTER_WF_END_OZ __attribute__((noinline, minsize BUSTER_WF_PLACED(".text.wf_cold_end")))
#define BUSTER_WF_PRESERVE_END __attribute__((noinline, preserve_most BUSTER_WF_PLACED(".text.wf_cold_end")))
#else
#define BUSTER_WF_END_OZ BUSTER_WF_END
#define BUSTER_WF_PRESERVE_END BUSTER_WF_END
#endif
#define BUSTER_WF_HOT_FE __attribute__((noinline, aligned(64) BUSTER_WF_PLACED(".text.wf_hot_fe"))) BUSTER_WF_HOT_SUBLINE
#define BUSTER_WF_HOT_BE __attribute__((noinline, minsize, aligned(64) BUSTER_WF_PLACED(".text.wf_hot_be"))) BUSTER_WF_HOT_SUBLINE
// wf_lower_function and then its walk stand in front of the rest, in sections of their own (lower.c has their order). The compiler puts the
// functions of one section in the order of its call graph's cycles, and a new call can make the page-aligned one the last.
#define BUSTER_WF_HOT_BE_HEAD __attribute__((noinline, minsize, aligned(BUSTER_WF_HOT_HEAD_ALIGN) BUSTER_WF_PLACED(".text.wf_hot_be_head"))) BUSTER_WF_HOT_SUBLINE
#define BUSTER_WF_HOT_BE_WALK __attribute__((noinline, aligned(64) BUSTER_WF_PLACED(".text.wf_hot_be_walk"))) BUSTER_WF_HOT_SUBLINE
#define BUSTER_WF_HOT_ENC __attribute__((noinline, aligned(BUSTER_WF_HOT_HEAD_ALIGN) BUSTER_WF_PLACED(".text.wf_hot_enc"))) BUSTER_WF_HOT_SUBLINE
#define BUSTER_WF_WARM_BE_HEAD __attribute__((noinline, aligned(BUSTER_WF_PAGE_HEAD) BUSTER_WF_PLACED(".text.wf_warm_be")))

// Length-Partitioned Open-Addressed T1 Interner (#5103, 9700X-tuned):
//   T1S: 1..8B 4-way SoA cache-line sets (64 B/set, 256 KB default = 16,384 slots, zero t1_gen).
//   T1M: 9..24B 2-way cache-line sets (64 B/set, 1 MB default = 32,768 slots; 2 MB unity = 65,536 slots).
//   T1L: direct-mapped 25..56B ZMM cache (128 KB default = 2,048 entries; 512 KB unity = 8,192 entries).
//   L2:  compact 256 KB 8-way AVX2 table exclusively for >24B identifiers (4,096 sets * 64 B, 32,768 slots).
#define BUSTER_WF_T1_UNITY_SHIFT 15u
#define BUSTER_WF_T1_GROW_PCT 75u

#define BUSTER_WF_VFS_BASE(eng) ((eng)->vfs_base)

#ifndef BUSTER_WF_L2_SETS
#define BUSTER_WF_L2_SETS 4096u
#endif
#define BUSTER_WF_L2_MASK (eng->l2_mask)

// L1D 16 KB active-macro bloom filter (2048 * 64 = 131,072 bits).
#define BUSTER_WF_BLOOM_WORDS 2048u
#define BUSTER_WF_BLOOM_MASK ((BUSTER_WF_BLOOM_WORDS * 64u) - 1u)

// 64 KB L2-resident direct-mapped struct-member cache (4096 * 16 B) + a 4-way L2 backing store, 512 KB (32,768 slots) at most to start with. A
// unit with more members than that lets it grow to 2 MB, twice what the largest number of fields needs, so that none is looked for in a list.
#define BUSTER_WF_MEMB_L1_SHIFT 12u
#define BUSTER_WF_MEMB_L1_SIZE (1u << BUSTER_WF_MEMB_L1_SHIFT)
#define BUSTER_WF_MEMB_START_SETS (1u << 13u)
#define BUSTER_WF_MEMB_SHIFT 15u
#define BUSTER_WF_MEMB_SETS (1u << BUSTER_WF_MEMB_SHIFT)
#define BUSTER_WF_MEMB_MASK (BUSTER_WF_MEMB_SETS - 1u)

// L2-resident 64 KB AoS MicroOp ring (8192 * 8 B = 65,536 B): eliminates mid-body ENCODE flushes & halves emitter stores!
#define BUSTER_WF_MOP_RING_CAP 8192u
#define BUSTER_WF_MOP_FLUSH_AT 6144u
#define BUSTER_WF_MOP_MID_FLUSH_AT (BUSTER_WF_MOP_RING_CAP - 256u)
#define BUSTER_WF_PROLOG_TRIM_MAX_MOPS (BUSTER_WF_MOP_MID_FLUSH_AT - BUSTER_WF_MOP_FLUSH_AT)
#define BUSTER_WF_MAX_FN_FIXUPS 512u
// The longest frame realignment stub wf_realign_frame_cold writes: 44 bytes and 14 per copied stack argument qword, up
// to 12.
#define BUSTER_WF_REALIGN_BYTES_MAX 212u

#if BUSTER_WF_CXX
#define BUSTER_WF_MAX_IDENTS 524288u // 45 of clang's headers with their tables have over 131,072
#else
#define BUSTER_WF_MAX_IDENTS 131072u
#endif
#define BUSTER_WF_MAX_MACROS 32768u
#define BUSTER_WF_MAX_STRUCTS 8192u
#define BUSTER_WF_MAX_ARRAYS 2048u
#define BUSTER_WF_MAX_SYMS 65536u
#define BUSTER_WF_MAX_RELOCS 524288u
#define BUSTER_WF_DATA_CAP (UINT32_C(16) << 20)
#define BUSTER_WF_DATA_RELOC_MAX (BUSTER_WF_DATA_CAP / 4u)
#define BUSTER_WF_DATA_RELOC_WORDS (BUSTER_WF_DATA_CAP / 8u)
#define BUSTER_WF_DATA_RELOC_LOOKS 65536u // that a unit makes before it pays for data_reloc_index: sqlite3.c makes 270,000
#define BUSTER_WF_MAX_I64_POOL 131072u
#define BUSTER_WF_MAX_ENUM_POOL BUSTER_WF_MAX_IDENTS
#define BUSTER_WF_F64_POOL_MAX (UINT32_C(1) << 24)
#define BUSTER_WF_MAX_LABELS 32768u
// Free labels a function of up to 4,096 tokens starts with. The always_inline bodies in it have labels too (#5830).
#define BUSTER_WF_FN_LABEL_ROOM 16384u
#define BUSTER_WF_MAX_RAW_RELOCS 512u
#define BUSTER_WF_RAW_RELOC_LBL_BASE BUSTER_WF_MAX_LABELS
#define BUSTER_WF_LABEL_OFF_CAP (BUSTER_WF_MAX_LABELS + BUSTER_WF_MAX_RAW_RELOCS)
#define BUSTER_WF_MAX_PATCHES 131072u
#define BUSTER_WF_MAX_LOCALS 512u
#define BUSTER_WF_MAX_UNDO 2048u
#define BUSTER_WF_MAX_TAG_UNDO 2048u
#define BUSTER_WF_MAX_HIDDEN (2u * BUSTER_WF_MAX_UNDO)
#define BUSTER_WF_MAX_CONTROL 512u
#define BUSTER_WF_MAX_QFN 512u
#define BUSTER_WF_MAX_QFN_PARAMS (2048u + BUSTER_WF_MAX_PARAMS)

// One byte per f64_pool entry: a double, a float, or an 80-bit long double (whose sign and exponent are in f64_ld_hi).
enum WfFloatLitKind
{
    WF_FLOAT_LIT_DOUBLE = 0u,
    WF_FLOAT_LIT_FLOAT = 1u,
    WF_FLOAT_LIT_LONG_DOUBLE = 2u,
    // A binary128 literal (`q`, `Q`, `f128` or `F128` suffix, #5600): its f64_pool entry indexes f128_lit_pool.
    WF_FLOAT_LIT_FLOAT128 = 3u,
};

// Dense 1-byte token kinds arranged for single-VPSHUFB classification and precedence lookup.
enum WfTokKind
{
    WF_TOK_EOF = 0,
    WF_TOK_IDENT = 1,
    WF_TOK_INT = 2,
    WF_TOK_STR = 3,
    WF_TOK_CHAR = 4,
    WF_TOK_INT64 = 5,
    WF_TOK_FLOAT = 6,
    WF_TOK_SPELL = 7,

    WF_TOK_LPAREN = 16,
    WF_TOK_RPAREN = 17,
    WF_TOK_LBRACE = 18,
    WF_TOK_RBRACE = 19,
    WF_TOK_LBRACKET = 20,
    WF_TOK_RBRACKET = 21,
    WF_TOK_SEMI = 22,
    WF_TOK_COMMA = 23,
    WF_TOK_COLON = 24,
    WF_TOK_QUESTION = 25,
    WF_TOK_DOT = 26,
    WF_TOK_ARROW = 27,
    WF_TOK_BITNOT = 28,
    WF_TOK_ASSIGN = 32,
    WF_TOK_ADD_ASSIGN = 33,
    WF_TOK_SUB_ASSIGN = 34,
    WF_TOK_MUL_ASSIGN = 35,
    WF_TOK_DIV_ASSIGN = 36,
    WF_TOK_MOD_ASSIGN = 37,
    WF_TOK_AND_ASSIGN = 38,
    WF_TOK_OR_ASSIGN = 39,
    WF_TOK_XOR_ASSIGN = 40,
    WF_TOK_SHL_ASSIGN = 41,
    WF_TOK_SHR_ASSIGN = 42,
    WF_TOK_LOR = 43,
    WF_TOK_LAND = 44,
    WF_TOK_BITOR = 45,
    WF_TOK_BITXOR = 46,
    WF_TOK_AMP = 47,
    WF_TOK_EQ = 48,
    WF_TOK_NE = 49,
    WF_TOK_LT = 50,
    WF_TOK_LE = 51,
    WF_TOK_GT = 52,
    WF_TOK_GE = 53,
    WF_TOK_SHL = 54,
    WF_TOK_SHR = 55,
    WF_TOK_PLUS = 56,
    WF_TOK_MINUS = 57,
    WF_TOK_STAR = 58,
    WF_TOK_SLASH = 59,
    WF_TOK_PERCENT = 60,
    WF_TOK_LNOT = 61,
    WF_TOK_DEC = 62,
    WF_TOK_INC = 63,

    WF_TOK_BINOP_FIRST = WF_TOK_ASSIGN,
    WF_TOK_BINOP_LAST = WF_TOK_PERCENT,

    // Canonical keyword tokens (aliases like __restrict/__inline/__const map directly, wf_kw_kind_for_eng).
    // WF_TOK_KW_FLOAT128 names the unsupported IEEE binary128 spellings __float128 and _Float128 so every
    // declaration, cast and sizeof sees them as type syntax and diagnoses them instead of reading a 1-byte object.
    WF_TOK_KW_BASE = 64,
    WF_TOK_KW_FLOAT128 = WF_TOK_KW_BASE,
    WF_TOK_KW_VOID = 65,
    WF_TOK_KW_FIRST = WF_TOK_KW_FLOAT128,
    WF_TOK_KW_CHAR = 66,
    WF_TOK_KW_SHORT = 67,
    WF_TOK_KW_INT = 68,
    WF_TOK_KW_LONG = 69,
    WF_TOK_KW_UNSIGNED = 70,
    WF_TOK_KW_SIGNED = 71,
    WF_TOK_KW_STRUCT = 72,
    WF_TOK_KW_UNION = 73,
    WF_TOK_KW_ENUM = 74,
    WF_TOK_KW_TYPEDEF = 75,
    WF_TOK_KW_STATIC = 76,
    WF_TOK_KW_EXTERN = 77,
    WF_TOK_KW_CONST = 78,
    WF_TOK_KW_VOLATILE = 79,
    WF_TOK_KW_INLINE = 80,
    WF_TOK_KW_RESTRICT = 81,
    WF_TOK_KW_RETURN = 82,
    WF_TOK_KW_IF = 83,
    WF_TOK_KW_ELSE = 84,
    WF_TOK_KW_WHILE = 85,
    WF_TOK_KW_FOR = 86,
    WF_TOK_KW_DO = 87,
    WF_TOK_KW_BREAK = 88,
    WF_TOK_KW_CONTINUE = 89,
    WF_TOK_KW_SWITCH = 90,
    WF_TOK_KW_CASE = 91,
    WF_TOK_KW_DEFAULT = 92,
    WF_TOK_KW_SIZEOF = 93,
    WF_TOK_KW_GOTO = 94,
    WF_TOK_KW_BOOL = 95,
    WF_TOK_KW_FLOAT = 96,
    WF_TOK_KW_DOUBLE = 97,
    WF_TOK_KW_AUTO = 98,
    WF_TOK_KW_REGISTER = 99,
    WF_TOK_KW_ALIGNOF = 100,
    WF_TOK_KW_GENERIC = 101,
    WF_TOK_KW_STATIC_ASSERT = 102,
    WF_TOK_KW_ATTRIBUTE = 103,
    WF_TOK_KW_EXTENSION = 104,
    WF_TOK_KW_ASM = 105,
    WF_TOK_KW_INT128 = 106,
    WF_TOK_KW_COMPLEX = 107,
    WF_TOK_KW_NORETURN = 108,
    WF_TOK_KW_THREAD_LOCAL = 109,
    WF_TOK_KW_ALIGNAS = 110,
    WF_TOK_KW_TYPEOF = 111,
    WF_TOK_KW_BUILTIN_VA_START = 112,
    WF_TOK_KW_BUILTIN_VA_ARG = 113,
    WF_TOK_KW_BUILTIN_VA_END = 114,
    WF_TOK_KW_BUILTIN_VA_COPY = 115,
    WF_TOK_KW_BUILTIN_OFFSETOF = 116,
    WF_TOK_KW_BUILTIN_CLZLL = 117,
    WF_TOK_KW_BUILTIN_CLZ = 118,
    WF_TOK_KW_BUILTIN_CTZ = 119,
    WF_TOK_KW_BUILTIN_CTZLL = 120,
    WF_TOK_KW_BUILTIN_INFF = 121,
    WF_TOK_KW_BUILTIN_INF = 122,
    WF_TOK_KW_BUILTIN_NANF = 123,
    WF_TOK_KW_BUILTIN_EXPECT = 124,
    WF_TOK_KW_BUILTIN_BSWAP16 = 125,
    WF_TOK_KW_BUILTIN_BSWAP32 = 126,
    WF_TOK_KW_BUILTIN_BSWAP64 = 127,
    WF_TOK_KW_ATOMIC_LOAD_N = 128,
    WF_TOK_KW_ATOMIC_STORE_N = 129,
    WF_TOK_KW_SYNC_SYNCHRONIZE = 130,
    WF_TOK_KW_BUILTIN_FLOOR = 131,
    WF_TOK_KW_BUILTIN_CEIL = 132,
    WF_TOK_KW_ATOMIC_EXCHANGE_N = 133,
    WF_TOK_KW_ATOMIC_CMPXCHG_N = 134,
    WF_TOK_KW_ATOMIC_ADD_FETCH = 135,
    WF_TOK_KW_ATOMIC_SUB_FETCH = 136,
    WF_TOK_KW_ATOMIC_FETCH_ADD = 137,
    WF_TOK_KW_ATOMIC_FETCH_SUB = 138,
    WF_TOK_KW_ATOMIC_FETCH_OR = 139,
    WF_TOK_KW_ATOMIC_FETCH_AND = 140,
    WF_TOK_KW_ATOMIC_FETCH_XOR = 141,
    // GNU's __real__ and __imag__ operators (#5562): keyword tokens in the keyword range so preprocessing keeps
    // stringizing, pasting and macro expansion treating them as identifiers, while expressions parse them as unary.
    WF_TOK_KW_REAL = 142,
    WF_TOK_KW_IMAG = 143,
    // Ordinary floating-point sign bit builtins (#5565): <math.h>'s signbit expands to these through its
    // type-generic selection. Recognizing them in the keyword range keeps macro stringizing and pasting treating
    // them as identifiers, while lowering evaluates the argument once and keeps clang's int result.
    WF_TOK_KW_BUILTIN_SIGNBIT = 144,
    WF_TOK_KW_BUILTIN_SIGNBITF = 145,
    WF_TOK_KW_BUILTIN_SIGNBITL = 146,
#if BUSTER_WF_CXX
    // C++'s keywords have the kinds of compiler/cxx/token.h, from the same first one on; C's names above mean nothing
    // there.
    WF_TOK_KW_LAST = CXX_TOK_KW_LAST,
    WF_TOK_MACRO_IDENT,
    WF_TOK_PP_PARAM,
    WF_TOK_PP_PASTE,
    WF_TOK_PP_STR,
    WF_TOK_PP_PLACEMARKER,
    WF_TOK_PP_EMPTY,
    WF_TOK_PP_NUMBER,
    WF_TOK_PRAGMA_PACK,
    WF_TOK_RAW_BYTES,
    WF_TOK_PRAGMA_OP,
    WF_TOK_STRAY,
    WF_TOK_PP_VA_OPT_OPEN,
    WF_TOK_PP_VA_OPT_CLOSE,
#else
    WF_TOK_KW_LAST = 146,
    WF_TOK_MACRO_IDENT = 147,
    WF_TOK_PP_PARAM = 148,
    WF_TOK_PP_PASTE = 149,
    WF_TOK_PP_STR = 150,
    WF_TOK_PP_PLACEMARKER = 151,
    WF_TOK_PP_EMPTY = 152,
    WF_TOK_PP_NUMBER = 153,
    WF_TOK_PRAGMA_PACK = 154,
    WF_TOK_RAW_BYTES = 155,
    WF_TOK_PRAGMA_OP = 156, // the _Pragma operator, a built-in macro's expansion until wf_pp_pragma_ops_cold (#5303)
    WF_TOK_STRAY = 157, // a stray '@', '`', '\\' or non-ASCII byte carried through macro arguments until it survives or is discarded/stringized (#5450), or the quote of a string its line leaves open (#5894)
    WF_TOK_PP_VA_OPT_OPEN = 158, // __VA_OPT__ opening marker in a stored macro body (#5599)
    WF_TOK_PP_VA_OPT_CLOSE = 159, // __VA_OPT__ closing marker in a stored macro body (#5599)
#endif
    WF_TOK_NUMBER_HEAD = 253, // a pp-number whose later pieces are still tokens, only inside wf_intern_tile (wf_number_tails_cold)
    WF_TOK_HASH = 254,
    WF_TOK_OTHER = 255,
};

// The bytes a leading UTF-8 byte order mark takes in source text p[0, len): 3 or 0 (#5608).
static inline uint32_t wf_source_bom_len(const uint8_t* p, uint64_t len)
{
    uint32_t result = 0u;
    if (p != NULL && len >= 3u && p[0] == 0xefu && p[1] == 0xbbu && p[2] == 0xbfu)
    {
        result = 3u;
    }
    return result;
}

// Whether a token of this kind has no meaning after macro expansion: a stray byte (#5450), or a macro body's '#' or '##'
// that no operand took (#5912).
static inline bool wf_tok_is_stray(uint8_t k)
{
    return k == WF_TOK_STRAY || k == WF_TOK_PP_STR || k == WF_TOK_PP_PASTE;
}

// A control byte that begins no C token (#5914), as to clang and gcc. NUL, tab, LF, VT, FF and CR are white space.
static inline bool wf_is_control_stray(uint8_t c)
{
    return (c != 0u && c < ' ' && (c < '\t' || c > '\r')) || c == 0x7fu;
}

// The diagnostic for a stray byte that begins no C token (#5450), or for a '#' or a '%:' that starts no directive
// (#5912). A '"' is a string literal its line leaves open (#5894).
static inline const char* wf_stray_reason(uint8_t c)
{
    const char* reason = "non-ASCII character outside a literal or comment is not supported";
    if (c == '@')
    {
        reason = "stray '@' in program";
    }
    else if (c == '`')
    {
        reason = "stray '`' in program";
    }
    else if (wf_is_control_stray(c))
    {
        reason = "stray control character in program";
    }
    else if (c == '\\')
    {
        reason = "stray '\\' in program";
    }
    else if (c == '#')
    {
        reason = "stray '#' in program";
    }
    else if (c == '%')
    {
        reason = "stray '%:' in program";
    }
    else if (c == '"')
    {
        reason = "missing terminating '\"' character";
    }
    return reason;
}

#if BUSTER_WF_CXX
#define BUSTER_WF_KW_COUNT BUSTER_CXX_WORD_COUNT
#else
#define BUSTER_WF_KW_COUNT 93u
#endif
// The GNU alternate spelling `asm` aliases WF_TOK_KW_ASM. It has a fixed identifier id after the baked predef
// names so baked and fresh engines agree without shifting any existing identifier id.
#define BUSTER_WF_ASM_KW_ID 323u
// `_Atomic` is C17's atomic type qualifier and type specifier. It aliases the auto storage-class token kind (which
// the fast warm parsers do not shortcut and attribute skippers do not consume) and is distinguished by this fixed
// identifier id after the baked predef names, so baked tables keep their ids and layout while non-atomic fast paths
// stay unchanged.
#define BUSTER_WF_ATOMIC_KW_ID 327u
// GNU `__auto_type` (#5576) is a built-in typedef name with this fixed identifier id after the baked predef names, so
// every statement and declaration dispatcher already takes it as a declaration's type at no cost to the hot paths;
// the type parsers then replace it with its initializer's type. Its typedef type is this marker, a void array that
// the fast type parsers refuse, so they hand it to the cold ones.
#define BUSTER_WF_AUTO_TYPE_KW_ID 368u
#define BUSTER_WF_TY_AUTO_MARK ((UINT32_C(1) << 21) | (UINT32_C(1) << 22))
// The other words that aren't macros and have a kind of their own (wf_ident_kinds) are the last of the predefined names, from this
// identifier id on in the order of wf_pp_seed_words_cold. So a name that is in no table is an identifier like any other.
#define BUSTER_WF_FIRST_WORD_ID 391u
#define BUSTER_WF_WORD_COUNT 12u
#define BUSTER_WF_TYPEOF_KW_ID (BUSTER_WF_FIRST_WORD_ID + 8u)

// A type's code: what its type word leaves out (docs/c-types-and-constants.md, "A type in the engine"). A level is a
// pointer's depth: level 0 is the type itself, level 1 what it points to and so on. An array is on its elements' level, as
// C qualifies them, and a function type on its return type's.
//
// A type in place has its qualifiers here: `volatile` and `const` on levels 0 to 3, a bit each, and `restrict`, which only
// a pointer takes, on levels 0 to 2; and the mark of a type that shares its word with another. Any other type has a row
// (WfTypeRow), and its code is BUSTER_WF_TYPE_ROW and the row's number. wf_type_in_place is the one test between the two.
typedef uint32_t WfTypeCode; // 15 bits, which tables keep in 16
#define BUSTER_WF_TYPE_VOLATILE 0x0001u // to 0x0008
#define BUSTER_WF_TYPE_CONST 0x0010u    // to 0x0080
#define BUSTER_WF_TYPE_CONST_ALL 0x00f0u // that of any level
// `signed char` rather than `char`, or `long long` rather than `long`, at the end of the pointers: the word says which.
#define BUSTER_WF_TYPE_MARK 0x0100u
#define BUSTER_WF_TYPE_RESTRICT 0x0200u // to 0x0800
#define BUSTER_WF_TYPE_ATOMIC 0x2000u   // among the qualifiers that wf_type_qualify adds, and in no code
#define BUSTER_WF_TYPE_ROW 0x4000u
#define BUSTER_WF_PLACE_FIELD_MARK UINT32_C(0x40000000) // in WfMemberCache.field_idx, whose high half goes into WfEngine.place_mark: BUSTER_WF_TYPE_ROW there
#define BUSTER_WF_TYPE_OWN (BUSTER_WF_TYPE_CONST | BUSTER_WF_TYPE_VOLATILE | BUSTER_WF_TYPE_RESTRICT)
#define BUSTER_WF_TYPE_BELOW 0x0ceeu // the qualifiers of levels 1 to 3, which are the target's from level 0 on
#define BUSTER_WF_TYPE_LAST 0x0888u  // the deepest level's, which have no place behind one more pointer
#define BUSTER_WF_TYPE_CODE_MASK 0x7fffu
#define BUSTER_WF_TYPE_NUMBER_MASK 0x3fffu
#define BUSTER_WF_MAX_TYPE_ROWS 16384u // numbers from 1 on
#define BUSTER_WF_MAX_VEC_TYPES 128u  // vector and complex types that are looked up before the others
#define BUSTER_WF_MAX_VECTOR 4096u     // bytes of a vector_size, which is also its alignment: as many as `aligned` takes
// ident_ty_extra has the code of an identifier's type, and in bit 15 whether link_log has an entry for it: the visibility,
// `weak` or an object's alignment that a declaration gave it (#5303, #5572, #6063).
#define BUSTER_WF_IDENT_LINK_BIT 0x8000u
// A parameter's identifier and its type's code in one word, as the parameter lists keep them. BUSTER_WF_TYPE_ROW is then the
// word's sign.
#define BUSTER_WF_PARAM_CODE_SHIFT 17u
#define BUSTER_WF_PARAM_ID_MASK 0x1ffffu
_Static_assert(BUSTER_WF_TYPE_ROW << BUSTER_WF_PARAM_CODE_SHIFT == UINT32_C(0x80000000), "a parameter's row is its word's sign");
#if !BUSTER_WF_CXX // C++ keeps no parameter lists yet
_Static_assert(BUSTER_WF_MAX_IDENTS <= BUSTER_WF_PARAM_ID_MASK + 1u, "a parameter's word holds any identifier");
#endif

// Packed 24-bit WfType (fits inside a single 64-bit WfVal register alongside reg/flags/disp32!):
//   bits [0:1]   size_log2 (0=1B, 1=2B, 2=4B, 3=8B)
//   bit  [2]     is_unsigned
//   bit  [3]     is_float (also preserved on scalar pointers to remember float*/double* pointee!)
//   bits [4:6]   ptr_depth (0..7)
//   bit  [7]     is_struct
//   bits [8:20]  struct_id (if is_struct=1, 13 bits = 1..8191 -> eng->structs[])
//   bits [8:18]  arr_id (if is_struct=0, 11 bits = 1..2047 -> eng->arr_info[])
//   bits [19:20] pointee_log2 (0..3 for scalar pointers when is_struct=0)
//   bit  [21]    is_void
//   bit  [22]    is_array
//   bit  [23]    pointee_unsigned
#define BUSTER_WF_TY_SIZE_MASK 0x03u
#define BUSTER_WF_TY_UNSIGNED 0x04u
#define BUSTER_WF_TY_FLOAT 0x08u
#define BUSTER_WF_TY_PTR_SHIFT 4u
#define BUSTER_WF_TY_PTR_MASK 0x70u
#define BUSTER_WF_TY_STRUCT 0x80u
#define BUSTER_WF_TY_ID_SHIFT 8u
#define BUSTER_WF_TY_ID_MASK 0x0007ff00u
#define BUSTER_WF_TY_SID_MASK 0x001fff00u
#define BUSTER_WF_TY_PELEM_SHIFT 19u
#define BUSTER_WF_TY_VOID (UINT32_C(1) << 21)
#define BUSTER_WF_TY_ARRAY (UINT32_C(1) << 22)
#define BUSTER_WF_TY_PUNSIGNED (UINT32_C(1) << 23)
// `_Atomic` qualifier for arithmetic types that aren't complex uses bit 17 of the type encoding, which lies inside
// the otherwise unused id field of scalar types; plain pointers to atomic scalars carry the same bit as their pointee
// marker. Array, struct and function-pointer encodings use the id field for their own ids, so the helpers below restrict
// the marker to scalar types and plain scalar pointers. An atomic pointer is a pointer to a struct number that stands for
// what it points to, with BUSTER_WF_TY_PUNSIGNED, which no other pointer to a struct number has (wf_ty_is_atomic_pointer),
// and an atomic struct, union, complex or vector type has a struct number of its own (wf_ty_is_atomic_record, #5754).
// Half-precision floating types (`_Float16` and `__bf16`, #6028) use bit 16 in the same scalar/plain-pointer id bits as
// BUSTER_WF_TY_ATOMIC, with size_log2 == 1 (2 bytes) and BUSTER_WF_TY_UNSIGNED distinguishing `__bf16` from `_Float16`.
// Keeping BUSTER_WF_TY_FLOAT clear avoids colliding with long double / binary128 predicates while letting headers'
// vector typedefs and deferred static inline functions parse without treating used values as integers.
#define BUSTER_WF_TY_HALF_FLOAT (UINT32_C(1) << 16)
#define BUSTER_WF_TY_ATOMIC (UINT32_C(1) << 17)
#define BUSTER_WF_TY_MASK 0x00ffffffu

static inline bool wf_tok_is_atomic_kw(uint8_t kind, uint32_t data)
{
    return kind == WF_TOK_KW_AUTO && data == BUSTER_WF_ATOMIC_KW_ID;
}

static inline uint32_t wf_ty_void(void)
{
    return BUSTER_WF_TY_VOID;
}

static inline __attribute__((always_inline)) uint32_t wf_ty_scalar(uint32_t size_log2, bool is_unsigned)
{
    return (size_log2 & 3u) | (is_unsigned ? BUSTER_WF_TY_UNSIGNED : 0u);
}

static inline __attribute__((always_inline)) uint32_t wf_ty_float(bool is_double)
{
    return (is_double ? 3u : 2u) | BUSTER_WF_TY_FLOAT;
}

static inline __attribute__((always_inline)) uint32_t wf_ty_ldouble(void)
{
    return 1u | BUSTER_WF_TY_FLOAT;
}

static inline __attribute__((always_inline)) bool wf_ty_is_ldouble(uint32_t t)
{
    return (t & (BUSTER_WF_TY_FLOAT | BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_STRUCT | 3u)) == (BUSTER_WF_TY_FLOAT | 1u);
}

// IEEE binary128 (__float128, _Float128) shares long double's 16-byte, 16-aligned storage, so it is long double's
// encoding with the UNSIGNED bit, which no floating type otherwise sets: every path that only stores, copies, lays out
// or addresses a long double serves it unchanged (wf_ty_is_ldouble is true for both), a pointer to it keeps the bit as
// PUNSIGNED, and the paths that compute (arithmetic, comparisons, conversions, calls) test wf_ty_is_float128 first and
// go through libgcc's soft-float routines and the XMM calling convention instead of x87 (#5600).
static inline __attribute__((always_inline)) uint32_t wf_ty_float128(void)
{
    return 1u | BUSTER_WF_TY_UNSIGNED | BUSTER_WF_TY_FLOAT;
}

static inline __attribute__((always_inline)) bool wf_ty_is_float128(uint32_t t)
{
    return (t & (BUSTER_WF_TY_FLOAT | BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_UNSIGNED | 3u)) ==
           (BUSTER_WF_TY_FLOAT | BUSTER_WF_TY_UNSIGNED | 1u);
}

// Both long double or both binary128: a value of one needs no conversion to the other's type.
static inline __attribute__((always_inline)) bool wf_ty_ldouble_same(uint32_t a, uint32_t b)
{
    return wf_ty_is_ldouble(a) && wf_ty_is_ldouble(b) &&
           ((a ^ b) & BUSTER_WF_TY_UNSIGNED) == 0u;
}

// The 80-bit x87 long double proper, not binary128.
static inline __attribute__((always_inline)) bool wf_ty_is_x87(uint32_t t)
{
    return (t & (BUSTER_WF_TY_FLOAT | BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_UNSIGNED | 3u)) ==
           (BUSTER_WF_TY_FLOAT | 1u);
}

static inline __attribute__((always_inline)) bool wf_ty_is_float(uint32_t t)
{
    return (t & (BUSTER_WF_TY_FLOAT | BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_STRUCT)) == BUSTER_WF_TY_FLOAT && (t & 3u) >= 2u;
}

static inline __attribute__((always_inline)) bool wf_ty_is_f64(uint32_t t)
{
    return (t & (BUSTER_WF_TY_FLOAT | BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_STRUCT | 3u)) == (BUSTER_WF_TY_FLOAT | 3u);
}

static inline __attribute__((always_inline)) uint32_t wf_ty_bool(void)
{
    return wf_ty_scalar(0u, true) | BUSTER_WF_TY_PUNSIGNED;
}

static inline __attribute__((always_inline)) bool wf_ty_is_bool(uint32_t t)
{
    return (t & (BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_PUNSIGNED)) == BUSTER_WF_TY_PUNSIGNED;
}

// A pointer or array whose element is _Bool. Every other pointer and array encoding sets BUSTER_WF_TY_UNSIGNED
// together with BUSTER_WF_TY_PUNSIGNED when the pointee is unsigned; clearing UNSIGNED while keeping PUNSIGNED marks
// a _Bool pointee without needing another type bit, and keeps it distinct from unsigned char pointers.
static inline __attribute__((always_inline)) bool wf_ty_is_bool_pointee(uint32_t t)
{
    return (t & BUSTER_WF_TY_PTR_MASK) != 0u &&
           (t & (BUSTER_WF_TY_UNSIGNED | BUSTER_WF_TY_PUNSIGNED)) == BUSTER_WF_TY_PUNSIGNED;
}

// Conversions without a cast that C doesn't have and that an option or `#pragma GCC diagnostic` allows, as with clang and gcc 14: between
// pointers to incompatible types, of which clang names those to two functions apart, and between a pointer and an integer.
#define BUSTER_WF_ALLOW_POINTERS 1u
#define BUSTER_WF_ALLOW_INTEGERS 2u
#define BUSTER_WF_ALLOW_FUNCTIONS 4u
#define BUSTER_WF_ALLOW_ALL 7u
// eng->pragma_pack has them above the packing, so that they go with a body wherever that does.
#define BUSTER_WF_PRAGMA_PACKING 31u
#define BUSTER_WF_PRAGMA_ALLOW_SHIFT 5u

// What the warning NAME, as in `-Wno-NAME`, says about them.
static inline uint32_t wf_warning_allows(const char* name, size_t length)
{
    static const struct
    {
        const char* name;
        uint32_t allows;
    } warnings[] = {
        { "incompatible-pointer-types", BUSTER_WF_ALLOW_POINTERS | BUSTER_WF_ALLOW_FUNCTIONS },
        { "incompatible-function-pointer-types", BUSTER_WF_ALLOW_FUNCTIONS },
        { "int-conversion", BUSTER_WF_ALLOW_INTEGERS },
        { "conversion", BUSTER_WF_ALLOW_INTEGERS },
        { "everything", BUSTER_WF_ALLOW_ALL },
    };
    uint32_t allows = 0u;
    for (uint32_t i = 0u; i < (uint32_t)(sizeof(warnings) / sizeof(warnings[0])) && allows == 0u; i += 1u)
    {
        allows = strlen(warnings[i].name) == length && memcmp(name, warnings[i].name, length) == 0 ? warnings[i].allows : 0u;
    }
    return allows;
}

// A one-level pointer to void: wf_ty_ptr leaves both UNSIGNED and PUNSIGNED clear only for a plain void pointee at
// depth one, with no pointee-size bits, struct, float, array or void/fnptr marker; bool*, char/fn/array/struct
// pointers all have a marker bit, and void** another depth. Its encoding is therefore exactly this constant.
#define BUSTER_WF_TY_VOID_POINTER (3u | (1u << BUSTER_WF_TY_PTR_SHIFT))
#define BUSTER_WF_TY_CHAR_POINTER (BUSTER_WF_TY_VOID_POINTER | BUSTER_WF_TY_UNSIGNED) // wf_ty_ptr's of `char`

static inline __attribute__((always_inline)) bool wf_ty_is_void_pointer(uint32_t t)
{
    return t == BUSTER_WF_TY_VOID_POINTER;
}

#define BUSTER_WF_TY_I128 (UINT32_C(1) << 18)
#define BUSTER_WF_TY_BITFIELD (UINT32_C(1) << 20)
#define BUSTER_WF_TY_COMPLEX_ARR BUSTER_WF_TY_VOID

static inline __attribute__((always_inline)) uint32_t wf_ty_i128(bool is_unsigned)
{
    return 3u | (is_unsigned ? BUSTER_WF_TY_UNSIGNED : 0u) | BUSTER_WF_TY_I128;
}

static inline __attribute__((always_inline)) bool wf_ty_is_i128(uint32_t t)
{
    return (t & (BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_BITFIELD | BUSTER_WF_TY_I128)) == BUSTER_WF_TY_I128;
}

// _Bool, char, short and their signed and unsigned forms: the integer types narrower than int. An argument of such a
// parameter type is extended to 32 bits by the caller, and a result of such a type is extended from al or ax by the
// caller, as clang and gcc do under the SysV x86-64 ABI (#5557, #5669).
static inline __attribute__((always_inline)) bool wf_ty_is_narrow_int(uint32_t t)
{
    const uint32_t other = BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_FLOAT | BUSTER_WF_TY_VOID | BUSTER_WF_TY_ARRAY | BUSTER_WF_TY_I128;
    return (t & other) == 0u && (t & 3u) < 2u;
}

static inline __attribute__((always_inline)) bool wf_ty_is_bitfield(uint32_t t)
{
    return (t & (BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_BITFIELD)) == BUSTER_WF_TY_BITFIELD;
}

static inline __attribute__((always_inline)) uint32_t wf_ty_make_bitfield(uint32_t base_ty, uint32_t bit_off, uint32_t bit_width)
{
    const uint32_t bw = bit_width > 0u ? (bit_width - 1u) : 0u;
    return (base_ty & (7u | BUSTER_WF_TY_PUNSIGNED)) | ((bit_off & 63u) << 8) | ((bw & 63u) << 14) | BUSTER_WF_TY_BITFIELD;
}

// A bit-field whose access covers fewer bytes than its type has, since the record may end with them (#6006) or another member
// stand beside them (#6255). It is a pair of offset and width that no other field has: 65 less the width, and an offset of 8
// or more that makes both together more than 64, where any other field's end inside a unit. The offset has the bytes, too:
//
//   1, 2 or 4      eight times as many, plus the field's first bit among them: 8 to 15, 16 to 31, 32 to 63
//   3, 5, 6 or 7   56, plus the first bit, at most 7: they are the field's own bytes. A field of 4 bytes with such an offset
//                  has too few bits to be taken for one, since it ends with the 32nd
static inline __attribute__((always_inline)) bool wf_ty_bf_is_narrow(uint32_t t)
{
    const uint32_t off = (t >> 8) & 63u;
    return off >= 8u && off + ((t >> 14) & 63u) + 1u > 64u;
}

static inline __attribute__((always_inline)) uint32_t wf_ty_bf_width(uint32_t t)
{
    const uint32_t width = ((t >> 14) & 63u) + 1u;
    return wf_ty_bf_is_narrow(t) ? 65u - width : width;
}

// What a narrow field's offset has besides the first bit: eight times its bytes, or 56.
static inline __attribute__((always_inline)) uint32_t wf_ty_bf_narrow_base(uint32_t t)
{
    const uint32_t off = (t >> 8) & 63u;
    return off + wf_ty_bf_width(t) > 64u ? 56u : 1u << (31u - (uint32_t)__builtin_clz(off));
}

// The field's first bit, counted from the byte that the member is stored at.
static inline __attribute__((always_inline)) uint32_t wf_ty_bf_off(uint32_t t)
{
    const uint32_t off = (t >> 8) & 63u;
    return wf_ty_bf_is_narrow(t) ? off - wf_ty_bf_narrow_base(t) : off;
}

// The type of a field of BIT_WIDTH bits from bit BIT_OFF on in BYTES bytes, fewer than BASE_TY has: 1, 2 or 4, or its own 3, 5,
// 6 or 7.
static inline __attribute__((always_inline)) uint32_t wf_ty_make_narrow_bitfield(uint32_t base_ty, uint32_t bytes, uint32_t bit_off, uint32_t bit_width)
{
    return wf_ty_make_bitfield(base_ty, ((bytes & (bytes - 1u)) == 0u ? 8u * bytes : 56u) + bit_off, 65u - bit_width);
}

// The type of a field that packing places BIT_OFF bits, at most 7, into its first byte.
static inline __attribute__((always_inline)) uint32_t wf_ty_make_packed_bitfield(uint32_t base_ty, uint32_t bit_off, uint32_t bit_width)
{
    const uint32_t bytes = (bit_off + bit_width + 7u) >> 3;
    return bytes < (1u << (base_ty & 3u)) ? wf_ty_make_narrow_bitfield(base_ty, bytes, bit_off, bit_width) : wf_ty_make_bitfield(base_ty, bit_off, bit_width);
}

// How many bytes an access of the field covers, from 1 to 8, one that crosses its unit's end (#5558) aside.
static inline __attribute__((always_inline)) uint32_t wf_ty_bf_bytes(uint32_t t)
{
    uint32_t result = 1u << (t & 3u);
    if (wf_ty_bf_is_narrow(t))
    {
        const uint32_t base = wf_ty_bf_narrow_base(t);
        result = base == 56u ? (wf_ty_bf_off(t) + wf_ty_bf_width(t) + 7u) >> 3 : base >> 3;
    }
    return result;
}

// How many bytes from the one that the member is stored at on the field takes, from 1 to 9: its access's, with the byte behind
// its unit that it may end in.
static inline uint32_t wf_ty_bf_size(uint32_t t)
{
    const uint32_t bytes = wf_ty_bf_bytes(t);
    const uint32_t own = (wf_ty_bf_off(t) + wf_ty_bf_width(t) + 7u) >> 3;
    return own > bytes ? own : bytes;
}

// The first of the parts, of 4, 2 and 1 bytes, that LEFT bytes are cut into, and so on for the rest: 3 are 2 and 1, 7 are 4, 2
// and 1.
static inline uint32_t wf_bitfield_part_log2(uint32_t left)
{
    return left >= 4u ? 2u : (left >= 2u ? 1u : 0u);
}

static inline __attribute__((always_inline)) uint32_t wf_ty_strip_bitfield(uint32_t t)
{
    return wf_ty_is_bitfield(t) ? (t & (7u | BUSTER_WF_TY_PUNSIGNED)) : t;
}

// The integer-promoted type of a bit-field value (C17 6.3.1.1p2): a field of at most 31 value bits fits in int and
// promotes to signed int; a 32-bit unsigned field stays unsigned int. Wider fields keep their base type.
static inline __attribute__((always_inline)) uint32_t wf_ty_promote_bitfield(uint32_t t)
{
    uint32_t result = wf_ty_strip_bitfield(t);
    if (BUSTER_UNLIKELY(wf_ty_is_bitfield(t)))
    {
        const uint32_t width = wf_ty_bf_width(t);
        if (width <= 32u)
        {
            result = wf_ty_scalar(2u, width == 32u && (result & BUSTER_WF_TY_UNSIGNED) != 0u);
        }
    }
    return result;
}

static inline __attribute__((always_inline)) uint32_t wf_ty_half_float(bool is_bf16)
{
    return 1u | (is_bf16 ? BUSTER_WF_TY_UNSIGNED : 0u) | BUSTER_WF_TY_HALF_FLOAT;
}

static inline __attribute__((always_inline)) bool wf_ty_is_half_float(uint32_t t)
{
    return (t & (BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_ARRAY | BUSTER_WF_TY_VOID |
                 BUSTER_WF_TY_BITFIELD | BUSTER_WF_TY_HALF_FLOAT)) == BUSTER_WF_TY_HALF_FLOAT;
}

static inline __attribute__((always_inline)) bool wf_ty_is_half_float_pointee_ptr(uint32_t t)
{
    return (t & BUSTER_WF_TY_PTR_MASK) != 0u && (t & BUSTER_WF_TY_HALF_FLOAT) != 0u &&
           (t & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_ARRAY | BUSTER_WF_TY_VOID)) == 0u;
}

static inline __attribute__((always_inline)) bool wf_ty_is_atomic(uint32_t t)
{
    return (t & BUSTER_WF_TY_ATOMIC) != 0u &&
           (t & (BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_ARRAY)) == 0u;
}

static inline __attribute__((always_inline)) uint32_t wf_ty_strip_atomic(uint32_t t)
{
    return wf_ty_is_atomic(t) ? (t & ~BUSTER_WF_TY_ATOMIC) : t;
}

static inline __attribute__((always_inline)) bool wf_ty_is_atomic_pointee_ptr(uint32_t t)
{
    return (t & BUSTER_WF_TY_PTR_MASK) != 0u && (t & BUSTER_WF_TY_ATOMIC) != 0u &&
           (t & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_ARRAY | BUSTER_WF_TY_VOID)) == 0u;
}

// An `_Atomic` __int128, long double or binary128, whose accesses are calls to libatomic.
static inline __attribute__((always_inline)) bool wf_ty_is_atomic_wide(uint32_t t)
{
    return wf_ty_is_atomic(t) && (wf_ty_is_i128(t) || wf_ty_is_ldouble(t));
}

// The pointer itself is `_Atomic`, not what it points to.
static inline __attribute__((always_inline)) bool wf_ty_is_atomic_pointer(uint32_t t)
{
    const uint32_t kind = BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_VOID | BUSTER_WF_TY_ARRAY | BUSTER_WF_TY_PUNSIGNED;
    return (t & kind) == ((1u << BUSTER_WF_TY_PTR_SHIFT) | BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_PUNSIGNED);
}

// A signature's word for a parameter: its type word with its code from level 1 on, since a parameter's own qualifiers
// aren't part of the function's type (C17 6.7.6.3p15). The code's nine bits take the eight above a type word and its array
// bit, which no parameter's type has once it is adjusted. A type with a row has a `void` that isn't a pointer, which no
// parameter is, with the row's number in the other bits. So two parameters with equal words have one type (#6008).
#define BUSTER_WF_PARAM_WORD_TY_MASK (BUSTER_WF_TY_MASK & ~BUSTER_WF_TY_ARRAY)
#define BUSTER_WF_PARAM_WORD_KEPT 0x18400000u  // `const` level 1 and `restrict` 1 and 2: as in the identifier word
#define BUSTER_WF_PARAM_WORD_MOVED 0xe7000000u // the others, from six bits below
#define BUSTER_WF_PARAM_WORD_SHIFT 6u
#define BUSTER_WF_PARAM_WORD_KIND (BUSTER_WF_TY_VOID | BUSTER_WF_TY_PTR_MASK)
_Static_assert((BUSTER_WF_PARAM_WORD_KEPT | BUSTER_WF_PARAM_WORD_MOVED) == ~BUSTER_WF_PARAM_WORD_TY_MASK &&
                   (BUSTER_WF_TYPE_BELOW | BUSTER_WF_TYPE_MARK) << BUSTER_WF_PARAM_CODE_SHIFT ==
                       (BUSTER_WF_PARAM_WORD_KEPT | BUSTER_WF_PARAM_WORD_MOVED >> BUSTER_WF_PARAM_WORD_SHIFT),
               "a parameter's word has all that a code in place has below level 0");

static inline __attribute__((always_inline)) bool wf_param_word_has_row(uint32_t word)
{
    return (word & BUSTER_WF_PARAM_WORD_KIND) == BUSTER_WF_TY_VOID;
}

// Function pointer types carry a descriptor index in bits [8:18] (eng->arr_info[]), with STRUCT as a marker no
// pointer-to-array representation has (it never sets STRUCT). The descriptor holds return type and signature.
static inline __attribute__((always_inline)) bool wf_ty_is_fnptr(uint32_t t)
{
    return (t & (BUSTER_WF_TY_VOID | BUSTER_WF_TY_ARRAY | BUSTER_WF_TY_STRUCT)) == (BUSTER_WF_TY_VOID | BUSTER_WF_TY_STRUCT) &&
           (t & BUSTER_WF_TY_PTR_MASK) != 0u;
}

static inline __attribute__((always_inline)) uint32_t wf_ty_fnptr_desc_id(uint32_t t)
{
    return wf_ty_is_fnptr(t) ? ((t & BUSTER_WF_TY_ID_MASK) >> BUSTER_WF_TY_ID_SHIFT) : 0u;
}

static inline __attribute__((always_inline)) uint32_t wf_ty_fnptr_word(uint32_t desc_id)
{
    return 3u | BUSTER_WF_TY_UNSIGNED | (1u << BUSTER_WF_TY_PTR_SHIFT) | BUSTER_WF_TY_STRUCT |
           ((desc_id & 0x7ffu) << BUSTER_WF_TY_ID_SHIFT) | BUSTER_WF_TY_VOID;
}

// A function type, as a typedef such as `typedef int F(int);` names it (#5598): the function pointer word with no
// pointer level, so a declarator's `*` (wf_ty_ptr) makes it exactly the direct function pointer `int (*)(int)`, and
// `F*` and `int (*)(int)` are the same type. Only a typedef binding and the type of `__typeof__(f)` or a type name such
// as `int(int)` (#6042) carry it; a parameter declared with it is adjusted to the pointer (wf_ty_adjust_param).
static inline __attribute__((always_inline)) bool wf_ty_is_fn_type(uint32_t t)
{
    return (t & (BUSTER_WF_TY_VOID | BUSTER_WF_TY_ARRAY | BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_PTR_MASK)) ==
           (BUSTER_WF_TY_VOID | BUSTER_WF_TY_STRUCT);
}

// Whether a value of type T can be called: a pointer to a function, not to a pointer to one, or the function itself.
static inline __attribute__((always_inline)) bool wf_ty_is_callable(uint32_t t)
{
    return wf_ty_is_fn_type(t) || (wf_ty_is_fnptr(t) && (t & (BUSTER_WF_TY_PTR_MASK | 3u)) == BUSTER_WF_TY_VOID_POINTER);
}

static inline __attribute__((always_inline)) uint32_t wf_ty_fn_type_of_fnptr(uint32_t fnptr)
{
    return wf_ty_is_fnptr(fnptr) && (fnptr & 3u) == 3u ? (fnptr & ~BUSTER_WF_TY_PTR_MASK) : fnptr;
}

// The array id of an array or of a pointer to an array (pointer depth one). A pointer to a pointer to an array keeps
// the id and the marker at depth two and more, but its pointee is a pointer, so it has no array id (#5589).
static inline __attribute__((always_inline)) uint32_t wf_ty_arr_id(uint32_t t)
{
    return (t & BUSTER_WF_TY_PTR_MASK) == (1u << BUSTER_WF_TY_PTR_SHIFT) && (t & BUSTER_WF_TY_STRUCT) == 0u &&
                   (t & (BUSTER_WF_TY_ARRAY | BUSTER_WF_TY_VOID)) != 0u
               ? ((t & BUSTER_WF_TY_ID_MASK) >> BUSTER_WF_TY_ID_SHIFT)
               : 0u;
}

static inline __attribute__((always_inline)) bool wf_ty_is_ptr_i128(uint32_t t)
{
    return ((t & BUSTER_WF_TY_PTR_MASK) >> BUSTER_WF_TY_PTR_SHIFT) == 1u &&
           (t & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_FLOAT)) == BUSTER_WF_TY_FLOAT &&
           ((t >> BUSTER_WF_TY_PELEM_SHIFT) & 3u) == 0u && wf_ty_arr_id(t) == 0u;
}

// A pointer to long double, or an array of them: 16-byte elements, which the 2-bit element size class cannot say
// (it reads as a 2-byte short's).
static inline __attribute__((always_inline)) bool wf_ty_is_ptr_ldouble(uint32_t t)
{
    return ((t & BUSTER_WF_TY_PTR_MASK) >> BUSTER_WF_TY_PTR_SHIFT) == 1u &&
           (t & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_FLOAT)) == BUSTER_WF_TY_FLOAT &&
           ((t >> BUSTER_WF_TY_PELEM_SHIFT) & 3u) == 1u;
}

// A pointer to, or an array of, 16-byte elements (__int128 or long double), which an index's SIB scale cannot reach.
// Most pointers fail the first test.
static inline __attribute__((always_inline)) bool wf_ty_is_ptr_wide(uint32_t t)
{
    return BUSTER_UNLIKELY((t & BUSTER_WF_TY_FLOAT) != 0u) && ((t & BUSTER_WF_TY_PTR_MASK) >> BUSTER_WF_TY_PTR_SHIFT) == 1u &&
           (t & BUSTER_WF_TY_STRUCT) == 0u && ((t >> BUSTER_WF_TY_PELEM_SHIFT) & 3u) <= 1u;
}


// A type (docs/c-types-and-constants.md, "Contract 1"): how a value of it is held, and what the word leaves out.
typedef struct WfType WfType;
struct WfType
{
    uint32_t word; // BUSTER_WF_TY_*
    WfTypeCode code; // BUSTER_WF_TYPE_*
};

static inline __attribute__((always_inline)) WfType wf_type_make(uint32_t word, uint32_t code)
{
    return (WfType){
        .word = word,
        .code = code,
    };
}

// A type as one number. The rare halves of the inline rules take a word and a code and return this: a WfType would have the
// common halves pack and unpack it, too.
static inline __attribute__((always_inline)) uint64_t wf_type_pack(WfType t)
{
    return ((uint64_t)t.code << 32u) | t.word;
}

static inline __attribute__((always_inline)) WfType wf_type_unpack(uint64_t t)
{
    return wf_type_make((uint32_t)t, (uint32_t)(t >> 32u));
}

// What a type's row is for.
typedef enum WfTypeRowKind
{
    WF_ROW_NONE,
    WF_ROW_ENUM,      // number: the row's own, and the enum's in the slot's info
    WF_ROW_POINTER,   // of: its target
    WF_ROW_ARRAY,     // of: its element. number: its arr_info entry
    WF_ROW_FUNCTION,  // of: what it returns, without its own qualifiers. number: its arr_info entry
    WF_ROW_ATOMIC,    // of: the pointer, struct or union that is atomic. A scalar's word says so itself
    WF_ROW_ALIGNED,   // of: the type with its natural alignment. number: this one's
    WF_ROW_QUALIFIED, // of: the type without its own qualifiers, which has a row or is one that has none in place
} WfTypeRowKind;

// A type that its word and code can't say. A row never changes, and the same content has the same number. QUALIFIED stands
// outermost, then ALIGNED, then the others: so each type has one spelling.
typedef struct WfTypeRow WfTypeRow;
struct WfTypeRow
{
    uint32_t word;       // the type's own; 0 for an enum, whose word its slot has
    uint32_t of_word;    // what it is made of
    uint16_t of_code;
    uint8_t kind;        // WfTypeRowKind
    uint8_t quals;       // QUALIFIED's: bit 0 `volatile`, bit 1 `const`, bit 2 `restrict`
    uint32_t number;
};
_Static_assert(sizeof(WfTypeRow) == 16u, "four rows in a cache line");

// An enum, by its row's number.
// In place of an enum's integer type while its body hasn't been read. 0 is char's word, which a packed one can have.
#define BUSTER_WF_ENUM_OPEN UINT32_MAX

typedef struct WfEnumInfo WfEnumInfo;
struct WfEnumInfo
{
    uint32_t word;      // its integer type's, or BUSTER_WF_ENUM_OPEN
    uint32_t struct_id; // of one that was used before its body, else 0 (#6225)
    uint32_t held_back; // of such a one: how many functions had been held back when its body came
};

// What a row's number stands for in the unit's table: the row, the enum if it is one's, and the next row of its hash. The
// 64 rows that most units stay below share a page with the hash's heads.
typedef struct WfTypeSlot WfTypeSlot;
struct WfTypeSlot
{
    WfTypeRow row;
    WfEnumInfo info;
    uint16_t next;
    uint16_t enum_align; // 1 and the logarithm of what an enum's `aligned` asks for in place of its integer type's alignment, or 0
};
_Static_assert(sizeof(WfTypeSlot) == 32u, "two slots in a cache line");
#define BUSTER_WF_TYPE_HEADS 1024u

// An entry of link_log: an identifier, and above it what its declarations gave it so far, which ident_link has too.
#define BUSTER_WF_LINK_LOG_VIS_SHIFT 20u
#define BUSTER_WF_LINK_LOG_WEAK (UINT32_C(1) << 22)
#define BUSTER_WF_LINK_LOG_KEEP (UINT32_C(1) << 23) // `used` and the like: a held-back function is emitted though nothing names it
#define BUSTER_WF_LINK_LOG_ALIGN_SHIFT 24u // the wf_align_code of an object, the largest that its declarations ask for (#6063)
#define BUSTER_WF_LINK_LOG_ALIGN (UINT32_C(15) << BUSTER_WF_LINK_LOG_ALIGN_SHIFT)
#define BUSTER_WF_LINK_LOG_COUNTED (UINT32_C(1) << 28) // an array with external linkage that got its size from its initializer
#define BUSTER_WF_LINK_LOG_VIS_SET (UINT32_C(1) << 29) // a declaration gave the name an explicit visibility (#6378)
#define BUSTER_WF_LINK_LOG_ALWAYS_INLINE (UINT32_C(1) << 30) // function declared always_inline even after body lowering clears the fast-expand bit (#6252)
#define BUSTER_WF_LINK_LOG_ID_MASK 0xfffffu
#define BUSTER_WF_LINK_LOG_CAP (6u * BUSTER_WF_MAX_IDENTS) // `weak`, `used`, a visibility, always_inline and a counted array, once each, and wf_note_object_align_cold's share

#define BUSTER_WF_MAX_REDECLARED 4096u
#define BUSTER_WF_PLACE_REGISTERS 512u // places for the first `register` parameters of a unit that `&` is checked for, a page: a power of two
#define BUSTER_WF_PLACE_WHOLES 64u // a power of two
#define BUSTER_WF_PLACE_MEMBERS 32768u // names with a place of their own in WfEngine.place_member: two that share one cost time and change no answer

// An object whose type a second declaration completed, or whose alignment it raised, while functions were held back: a body from before it
// is read with the first binding, code and alignment.
typedef struct WfRedeclared WfRedeclared;
struct WfRedeclared
{
    uint64_t before;
    uint64_t after;
    uint32_t id;
    uint32_t held_back; // how many functions had been held back by then
    WfTypeCode before_code;
    WfTypeCode after_code;
    uint8_t before_align; // wf_object_align_code
    uint8_t after_align;
};

// The unit's types with rows and what else belongs to its declarations: one allocation, which most units use two pages of.
typedef struct WfTypeTables WfTypeTables;
struct WfTypeTables
{
    uint16_t heads[BUSTER_WF_TYPE_HEADS]; // the last row of a hash; its slot has the one before it
    WfTypeSlot slots[BUSTER_WF_MAX_TYPE_ROWS];
    _Alignas(4096) WfRedeclared redeclared[BUSTER_WF_MAX_REDECLARED];
};

// The integer types by their conversion rank (C17 6.3.1.1p1), which isn't their size.
typedef enum WfRank
{
    WF_RANK_BOOL,
    WF_RANK_CHAR,
    WF_RANK_SHORT,
    WF_RANK_INT,
    WF_RANK_LONG,
    WF_RANK_LONG_LONG,
    WF_RANK_INT128,
} WfRank;

// Of the two integer types that have one size, the one that BUSTER_WF_TYPE_MARK marks: `long long`, or `long` where that
// has `int`'s size.
#define BUSTER_WF_RANK_MARKED (BUSTER_WF_TARGET_LONG_BYTES == 8u ? WF_RANK_LONG_LONG : WF_RANK_LONG)

// Whether `long` has `int`'s word and the mark. The readers that take one keyword for a type (wf_spec_quick) give a word alone,
// so they leave `long` to wf_read_specs then.
#define BUSTER_WF_LONG_IS_MARKED (BUSTER_WF_TARGET_LONG_BYTES == 4u)
// The last of `void`, `char`, `short`, `int` and `long`, by their kinds from `void`'s on, whose word alone is its type.
#define BUSTER_WF_LAST_PLAIN_KW (BUSTER_WF_LONG_IS_MARKED ? 3u : 4u)

// The type of `long double`: where it has `double`'s format it has its word too, and the mark.
static inline __attribute__((always_inline)) WfType wf_type_long_double(void)
{
    return BUSTER_WF_TARGET_LONG_DOUBLE_BYTES == 8u ? wf_type_make(wf_ty_float(true), BUSTER_WF_TYPE_MARK) : wf_type_make(wf_ty_ldouble(), 0u);
}

// The integer type of a rank, unqualified. A `char` is `signed char` or `unsigned char`, whichever plain `char` has the
// word of being plain `char`.
static inline __attribute__((always_inline)) WfType wf_type_int(WfRank rank, bool is_unsigned)
{
    WfType result = {
        .word = 0u,
        .code = rank == BUSTER_WF_RANK_MARKED ? BUSTER_WF_TYPE_MARK : 0u,
    };
    if (rank == WF_RANK_BOOL)
    {
        result.word = wf_ty_bool();
    }
    else if (rank == WF_RANK_INT128)
    {
        result.word = wf_ty_i128(is_unsigned);
    }
    else
    {
        const uint32_t size_log2 = rank == WF_RANK_LONG ? (BUSTER_WF_TARGET_LONG_BYTES == 8u ? 3u : 2u) : rank < WF_RANK_LONG ? (uint32_t)rank - 1u : 3u;
        result.word = wf_ty_scalar(size_log2, is_unsigned);
    }
    return result;
}

// Whether t's word is an integer type's: `_Bool` and __int128 among them, enums as their integer type, and no bit-field.
static inline bool wf_type_is_int(WfType t)
{
    return (t.word & (BUSTER_WF_TY_FLOAT | BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_ARRAY | BUSTER_WF_TY_VOID | BUSTER_WF_TY_BITFIELD)) == 0u;
}

// The rank of an integer type.
static inline WfRank wf_type_rank(WfType t)
{
    const uint32_t size_log2 = t.word & BUSTER_WF_TY_SIZE_MASK;
    const bool marked = (t.code & BUSTER_WF_TYPE_MARK) != 0u;
    WfRank rank = size_log2 == 3u ? WF_RANK_LONG_LONG : (WfRank)(size_log2 + 1u);
    if (wf_ty_is_bool(t.word))
    {
        rank = WF_RANK_BOOL;
    }
    else if (wf_ty_is_i128(t.word))
    {
        rank = WF_RANK_INT128;
    }
    else if (size_log2 == (BUSTER_WF_TARGET_LONG_BYTES == 8u ? 3u : 2u) && marked == (BUSTER_WF_RANK_MARKED == WF_RANK_LONG))
    {
        rank = WF_RANK_LONG;
    }
    return rank;
}

// What wf_ty_ptr gives when the word has no room for one more level (#6077): a pointer to struct number 0, which no type
// has. wf_ty_pointer_to puts the number there that stands for what it points to.
#define BUSTER_WF_TY_DEEP_POINTER (3u | BUSTER_WF_TY_UNSIGNED | (1u << BUSTER_WF_TY_PTR_SHIFT) | BUSTER_WF_TY_STRUCT)

BUSTER_WF_COLD_OZ BUSTER_MAYBE_UNUSED
static uint32_t wf_ty_ptr_slow_cold(uint32_t base)
{
    uint32_t result;
    const uint32_t depth_bits = base & BUSTER_WF_TY_PTR_MASK;
    if (BUSTER_LIKELY(depth_bits != 0u && depth_bits != BUSTER_WF_TY_PTR_MASK && (base & (BUSTER_WF_TY_VOID | BUSTER_WF_TY_ARRAY)) == 0u))
    {
        // A pointer to a pointer: nearly all that comes here, and one more level is all that its word changes.
        result = base + (1u << BUSTER_WF_TY_PTR_SHIFT);
    }
    else if (BUSTER_LIKELY(base == wf_ty_void()))
    {
        result = 3u | (1u << BUSTER_WF_TY_PTR_SHIFT);
    }
    else if ((base & (BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_ARRAY)) == BUSTER_WF_TY_PTR_MASK || (wf_ty_is_fnptr(base) && (base & 3u) == 0u))
    {
        result = BUSTER_WF_TY_DEEP_POINTER;
    }
    else if ((base & BUSTER_WF_TY_ARRAY) != 0u)
    {
        result = (base & ~BUSTER_WF_TY_ARRAY) | BUSTER_WF_TY_COMPLEX_ARR;
    }
    else if ((base & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_COMPLEX_ARR)) == BUSTER_WF_TY_COMPLEX_ARR &&
             (base & BUSTER_WF_TY_PTR_MASK) != 0u)
    {
        // A pointer to a pointer to an array, `T (**)[N]`: one more level, keeping the array id and marker, which
        // wf_ty_deref's depth step gives back (#5589).
        const uint32_t depth = ((base & BUSTER_WF_TY_PTR_MASK) >> BUSTER_WF_TY_PTR_SHIFT) + 1u;
        result = (base & ~BUSTER_WF_TY_PTR_MASK) | (depth << BUSTER_WF_TY_PTR_SHIFT);
    }
    else if (wf_ty_is_fn_type(base))
    {
        result = base | (1u << BUSTER_WF_TY_PTR_SHIFT);
    }
    else if (wf_ty_is_fnptr(base))
    {
        // Encode extra pointer indirection to a fnptr in bits [0:1] (3=direct fnptr, 2=fnptr*, 1=fnptr**, 0=fnptr***)
        // so `T* (*)(...)` (ptr_depth=2, lo=3) NEVER collides with `T (**)(...)` (ptr_depth=1, lo=2)!
        result = base - 1u;
    }
    else
    {
        const uint32_t depth = ((base & BUSTER_WF_TY_PTR_MASK) >> BUSTER_WF_TY_PTR_SHIFT) + 1u;
        const bool base_i128 = wf_ty_is_i128(base);
        const bool bool_pointee = wf_ty_is_bool(base) || wf_ty_is_bool_pointee(base);
        // `void`, `void *`, `void **` ... all leave UNSIGNED clear, so that `*p` is a `void *` for a `void **p`, not a `char *`.
        const bool void_pointee = base == wf_ty_void() || ((base & BUSTER_WF_TY_PTR_MASK) != 0u && (base & ~BUSTER_WF_TY_PTR_MASK) == 3u);
        const uint32_t plog = base_i128
                                  ? 0u
                                  : ((base & BUSTER_WF_TY_PTR_MASK) != 0u ? ((base >> BUSTER_WF_TY_PELEM_SHIFT) & 3u) : (base & 3u));
        const uint32_t punsigned = bool_pointee
                                       ? BUSTER_WF_TY_PUNSIGNED
                                       : ((base & BUSTER_WF_TY_PTR_MASK) != 0u
                                              ? (base & BUSTER_WF_TY_PUNSIGNED)
                                              : ((base & BUSTER_WF_TY_UNSIGNED) != 0u ? BUSTER_WF_TY_PUNSIGNED : 0u));
        const uint32_t sid_bits = (base & BUSTER_WF_TY_STRUCT) != 0u ? (base & BUSTER_WF_TY_SID_MASK) : 0u;
        const uint32_t pelem_bits = (base & BUSTER_WF_TY_STRUCT) != 0u ? 0u : (plog << BUSTER_WF_TY_PELEM_SHIFT);
        const uint32_t pfloat = base_i128 ? BUSTER_WF_TY_FLOAT : ((base & BUSTER_WF_TY_STRUCT) == 0u ? (base & BUSTER_WF_TY_FLOAT) : 0u);
        const bool atomic_pointee = wf_ty_is_atomic(base) || wf_ty_is_atomic_pointee_ptr(base);
        const bool half_pointee = wf_ty_is_half_float(base) || wf_ty_is_half_float_pointee_ptr(base);
        result = 3u | ((bool_pointee || void_pointee) ? 0u : BUSTER_WF_TY_UNSIGNED) | pfloat | (depth << BUSTER_WF_TY_PTR_SHIFT) |
                 (base & BUSTER_WF_TY_STRUCT) | sid_bits | pelem_bits | punsigned |
                 (atomic_pointee ? BUSTER_WF_TY_ATOMIC : 0u) | (half_pointee ? BUSTER_WF_TY_HALF_FLOAT : 0u);
    }
    return result;
}

static inline __attribute__((always_inline)) uint32_t wf_ty_ptr(uint32_t base, uint32_t pointee_size)
{
    uint32_t result;
    BUSTER_UNUSED(pointee_size);
    if (BUSTER_LIKELY((base & BUSTER_WF_TY_STRUCT) != 0u
                          ? (base & ~(BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_SID_MASK)) == 0u
                          : (base & ~(3u | BUSTER_WF_TY_UNSIGNED | BUSTER_WF_TY_FLOAT)) == 0u))
    {
        // Plain scalar, float, ldouble or struct/union target: one pointer level, no fnptr/array payload.
        const uint32_t low = base & (3u | BUSTER_WF_TY_UNSIGNED | BUSTER_WF_TY_FLOAT);
        result = 3u | BUSTER_WF_TY_UNSIGNED | (1u << BUSTER_WF_TY_PTR_SHIFT) | low |
                 ((low & 3u) << BUSTER_WF_TY_PELEM_SHIFT) |
                 ((low & BUSTER_WF_TY_UNSIGNED) != 0u ? BUSTER_WF_TY_PUNSIGNED : 0u) |
                 (base & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_SID_MASK));
    }
    else
    {
        result = wf_ty_ptr_slow_cold(base);
    }
    return result;
}

static inline __attribute__((always_inline)) uint32_t wf_ty_deref(uint32_t t)
{
    uint32_t result;
    if (wf_ty_is_fnptr(t) && (t & 3u) < 3u)
    {
        result = (t & ~3u) | ((t & 3u) + 1u);
    }
    else
    {
        const uint32_t depth = (t & BUSTER_WF_TY_PTR_MASK) >> BUSTER_WF_TY_PTR_SHIFT;
        uint32_t out = wf_ty_scalar(2u, false);
        if (depth > 1u)
        {
            out = (t & ~(BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_ARRAY)) | ((depth - 1u) << BUSTER_WF_TY_PTR_SHIFT);
        }
        else if (depth == 1u)
        {
            if ((t & BUSTER_WF_TY_STRUCT) != 0u)
            {
                out = (t & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_SID_MASK));
            }
            else if (wf_ty_is_bool_pointee(t))
            {
                out = wf_ty_bool();
            }
            else
            {
                const uint32_t plog = (t >> BUSTER_WF_TY_PELEM_SHIFT) & 3u;
                const bool puns = (t & BUSTER_WF_TY_PUNSIGNED) != 0u;
                if ((t & BUSTER_WF_TY_FLOAT) != 0u && plog == 0u)
                {
                    out = wf_ty_i128(puns);
                }
                else
                {
                    out = wf_ty_scalar(plog, puns) | (t & BUSTER_WF_TY_FLOAT);
                }
            }
            if (wf_ty_is_atomic_pointee_ptr(t))
            {
                out |= BUSTER_WF_TY_ATOMIC;
            }
            if (wf_ty_is_half_float_pointee_ptr(t))
            {
                out |= BUSTER_WF_TY_HALF_FLOAT;
            }
        }
        result = out;
    }
    return result;
}

static inline __attribute__((always_inline)) uint32_t wf_ty_size_log2(uint32_t t)
{
    return (t & BUSTER_WF_TY_PTR_MASK) != 0u ? 3u : (t & 3u);
}

static inline __attribute__((always_inline)) uint32_t wf_ty_common(uint32_t a, uint32_t b)
{
    uint32_t out = a;
    if ((a & BUSTER_WF_TY_PTR_MASK) != 0u)
    {
        out = a;
    }
    else if ((b & BUSTER_WF_TY_PTR_MASK) != 0u)
    {
        out = b;
    }
    else if (wf_ty_is_ldouble(a) || wf_ty_is_ldouble(b))
    {
        out = (wf_ty_is_float128(a) || wf_ty_is_float128(b)) ? wf_ty_float128() : wf_ty_ldouble();
    }
    else if (((a | b) & BUSTER_WF_TY_FLOAT) != 0u)
    {
        const bool is_d = wf_ty_is_f64(a) || wf_ty_is_f64(b);
        out = wf_ty_float(is_d);
    }
    else if (wf_ty_is_i128(a) || wf_ty_is_i128(b))
    {
        const bool uns = (wf_ty_is_i128(a) && (a & BUSTER_WF_TY_UNSIGNED) != 0u) ||
                         (wf_ty_is_i128(b) && (b & BUSTER_WF_TY_UNSIGNED) != 0u);
        out = wf_ty_i128(uns);
    }
    else
    {
        const uint32_t sa = a & 3u;
        const uint32_t sb = b & 3u;
        const uint32_t s = (sa > sb ? sa : sb);
        const uint32_t promo = s < 2u ? 2u : s;
        const bool uns = (promo == sa && (a & BUSTER_WF_TY_UNSIGNED) != 0u) ||
                         (promo == sb && (b & BUSTER_WF_TY_UNSIGNED) != 0u);
        out = wf_ty_scalar(promo, uns);
    }
    return out;
}

// Single-register 64-bit WfVal:
//   bits [0:3]   reg (0..15)
//   bit  [4]     WF_VAL_LVAL
//   bit  [5]     WF_VAL_IMM
//   bit  [6]     WF_VAL_STACK
//   bit  [7]     WF_VAL_FAST_LOCAL (set on pre-packed local reg/stack/enum WfBind entries -> 1-load ident!)
//   bits [8:31]  24-bit WfType
//   bits [32:63] int32_t disp / imm32
typedef uint64_t WfVal;
#define BUSTER_WF_VAL_LVAL UINT64_C(0x10)
#define BUSTER_WF_VAL_IMM UINT64_C(0x20)
#define BUSTER_WF_VAL_STACK UINT64_C(0x40)
#define BUSTER_WF_VAL_FAST_LOCAL UINT64_C(0x80)
#define BUSTER_WF_VAL_NULL (BUSTER_WF_VAL_IMM | (UINT64_C(2) << 8)) // the constant 0 of type int

// The log of the direct calls that -O0 has read (WfEngine.call_log, wf_calls_check_warm): the reader of a call leaves the values of its first arguments, as
// they were read, its function's binding and the number of arguments there, and compares nothing.
#define BUSTER_WF_CALLS 128u     // they are checked before another one is noted
#define BUSTER_WF_CALLS_MANY 64u // and behind a function that has left as many
typedef struct WfCallLog WfCallLog;
struct WfCallLog
{
    uint32_t count;
    bool wide; // whether an argument may be a wide string literal, whose type isn't in its value
    uint64_t fns[BUSTER_WF_CALLS + 8u] __attribute__((aligned(64)));
    uint64_t counts[BUSTER_WF_CALLS + 8u] __attribute__((aligned(64))); // of the arguments
    WfVal args[BUSTER_WF_CALLS + 8u][8] __attribute__((aligned(64)));   // the first six
};

static inline __attribute__((always_inline)) WfVal wf_val_pack(uint8_t reg, uint32_t flags, uint32_t type, int32_t disp)
{
    return ((uint64_t)(reg & 15u)) | ((uint64_t)(flags & 0xf0u)) |
           ((uint64_t)(type & BUSTER_WF_TY_MASK) << 8) | ((uint64_t)(uint32_t)disp << 32);
}

static inline __attribute__((always_inline)) uint8_t wf_val_reg(WfVal v)
{
    return (uint8_t)(v & 15u);
}
static inline __attribute__((always_inline)) bool wf_val_is_lval(WfVal v)
{
    return (v & BUSTER_WF_VAL_LVAL) != 0u;
}
static inline __attribute__((always_inline)) bool wf_val_is_imm(WfVal v)
{
    return (v & BUSTER_WF_VAL_IMM) != 0u;
}
static inline __attribute__((always_inline)) bool wf_val_is_stack(WfVal v)
{
    return (v & BUSTER_WF_VAL_STACK) != 0u;
}
static inline uint32_t wf_val_type(WfVal v)
{
    return (uint32_t)((v >> 8) & BUSTER_WF_TY_MASK);
}
static inline __attribute__((always_inline)) uint32_t wf_val_struct_id(WfVal v)
{
    return (uint32_t)(v >> (8u + BUSTER_WF_TY_ID_SHIFT)) & 0x1fffu;
}
static inline int32_t wf_val_disp(WfVal v)
{
    return (int32_t)(v >> 32);
}

// x86-64 physical registers (SysV ABI). Notice r12 (12, &7==4) is never allocated as a base register
// so [reg + disp32] never needs a SIB byte!
enum WfReg
{
    WF_REG_RAX = 0,
    WF_REG_RCX = 1,
    WF_REG_RDX = 2,
    WF_REG_RBX = 3,
    WF_REG_RSP = 4,
    WF_REG_RBP = 5,
    WF_REG_RSI = 6,
    WF_REG_RDI = 7,
    WF_REG_R8 = 8,
    WF_REG_R9 = 9,
    WF_REG_R10 = 10,
    WF_REG_R11 = 11,
    WF_REG_R12 = 12,
    WF_REG_R13 = 13,
    WF_REG_R14 = 14,
    WF_REG_R15 = 15,
};

// x86 condition codes (low 4 bits of 0x80+cc / 0x90+cc).
enum WfCond
{
    WF_CC_E = 0x4,
    WF_CC_NE = 0x5,
    WF_CC_B = 0x2,
    WF_CC_AE = 0x3,
    WF_CC_BE = 0x6,
    WF_CC_A = 0x7,
    WF_CC_L = 0xC,
    WF_CC_GE = 0xD,
    WF_CC_LE = 0xE,
    WF_CC_G = 0xF,
};

// Fixed-width MicroOp opcodes (every single opcode encodes to 0..8 bytes deterministically!).
enum WfMopOp
{
    WF_MOP_NOP = 0,
    WF_MOP_LABEL = 1,
    WF_MOP_RET = 2,
    WF_MOP_LEAVE_RET = 3,
    WF_MOP_PUSH_R = 4,
    WF_MOP_POP_R = 5,
    WF_MOP_MOV_RR = 6,
    WF_MOP_ADD_RR = 7,
    WF_MOP_SUB_RR = 8,
    WF_MOP_AND_RR = 9,
    WF_MOP_OR_RR = 10,
    WF_MOP_XOR_RR = 11,
    WF_MOP_CMP_RR = 12,
    WF_MOP_TEST_RR = 13,
    WF_MOP_IMUL_RR = 14,
    WF_MOP_NEG_R = 15,
    WF_MOP_NOT_R = 16,
    WF_MOP_SHL_CL = 17,
    WF_MOP_SHR_CL = 18,
    WF_MOP_SAR_CL = 19,
    WF_MOP_SHL_RI = 20,
    WF_MOP_SHR_RI = 21,
    WF_MOP_SAR_RI = 22,
    WF_MOP_MOV_RI32 = 23,
    WF_MOP_ADD_RI = 24,
    WF_MOP_SUB_RI = 25,
    WF_MOP_AND_RI = 26,
    WF_MOP_OR_RI = 27,
    WF_MOP_XOR_RI = 28,
    WF_MOP_CMP_RI = 29,
    WF_MOP_LOAD_DISP = 30,
    WF_MOP_LOAD_DISP8U = 31,
    WF_MOP_LOAD_DISP8S = 32,
    WF_MOP_LOAD_DISP16U = 33,
    WF_MOP_LOAD_DISP16S = 34,
    WF_MOP_LOAD_DISP32S = 35,
    WF_MOP_STORE_DISP = 36,
    WF_MOP_STORE_DISP8 = 37,
    WF_MOP_STORE_DISP16 = 38,
    WF_MOP_LEA_DISP = 39,
    WF_MOP_LEA_RIP = 40,
    WF_MOP_LOAD_RIP = 41,
    WF_MOP_MOVUPS_STORE = 42, // movups [base+disp], xmmD (0F 11; dst = the xmm register, sz = 2; #5287)
    WF_MOP_ADD_MEM = 43,
    WF_MOP_SUB_MEM = 44,
    WF_MOP_AND_MEM = 45,
    WF_MOP_OR_MEM = 46,
    WF_MOP_XOR_MEM = 47,
    WF_MOP_CMP_MEM = 48,
    WF_MOP_CDQ_IDIV = 49,
    WF_MOP_XOR_DIV = 50,
    WF_MOP_SETCC = 51,
    WF_MOP_JCC_REL32 = 52,
    WF_MOP_JMP_REL32 = 53,
    WF_MOP_CALL_REL32 = 54,
    WF_MOP_CALL_REG = 55,
    WF_MOP_MOVSXD_RR = 56,
    WF_MOP_LEA_SIB = 57,
    WF_MOP_ADD_MI8 = 58,
    WF_MOP_MOVZX8_RR = 59,
    WF_MOP_MOVSX8_RR = 60,
    WF_MOP_MOVZX16_RR = 61,
    WF_MOP_MOVSX16_RR = 62,
    WF_MOP_IMUL_RI = 63,
    WF_MOP_COUNT = 64,
};

#define BUSTER_WF_MOP_FLAG_RELOC 1u
#define BUSTER_WF_MOP_FLAG_BRANCH 2u
#define BUSTER_WF_MOP_FLAG_LABEL 4u
#define BUSTER_WF_MOP_FLAG_RAW 8u

// A WF_MOP_NOP, which makes no code, behind something that control doesn't come back from and that is no jump: a call of a
// `noreturn` function, `ud2`, or a jump to an address (#6319).
#define BUSTER_WF_MOP_NO_RETURN (UINT64_C(1) << 32)

static inline uint64_t wf_mop_pack(uint32_t op, uint32_t size_log2, uint32_t dst, uint32_t src, uint32_t aux, uint32_t flags, int32_t imm32)
{
    const uint32_t lo = (op & 0x3fu) | ((size_log2 & 3u) << 6) | ((dst & 0xfu) << 8) | ((src & 0xfu) << 12) |
                        ((aux & 0xfu) << 16) | ((flags & 0xfu) << 20);
    return (uint64_t)lo | ((uint64_t)(uint32_t)imm32 << 32);
}

// Single huge-page-backed contiguous slab (PROT_NONE + mprotect RW for src/tests/arena_resources.c compliance).
typedef struct WfSlab WfSlab;
struct WfSlab
{
    uint8_t* base;
    uint64_t size;
    uint64_t used;
    uint64_t persistent_end;
};

// The start of a mapping for one large table. That follows on the next cache line.
#define BUSTER_WF_OWN_MEMORY_BYTES (UINT64_C(16) << 20)
typedef struct WfOwnMemory WfOwnMemory;
struct WfOwnMemory
{
    WfOwnMemory* before; // the piece made before this one
    uint64_t bytes;
    uint64_t unused[6];
};

static inline bool wf_slab_init_ex(WfSlab* slab, uint64_t bytes, bool use_hugepages)
{
    const uint64_t align_unit = use_hugepages ? BUSTER_WF_HUGE_PAGE : UINT64_C(4096);
    const uint64_t rounded = (bytes + align_unit - 1u) & ~(align_unit - 1u);
    const uint64_t map_sz = rounded + (use_hugepages ? BUSTER_WF_HUGE_PAGE : UINT64_C(0));
    void* const raw = mmap(NULL, map_sz, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    bool ok = raw != MAP_FAILED;
    if (ok)
    {
        const uintptr_t aligned = use_hugepages
                                      ? (((uintptr_t)raw + BUSTER_WF_HUGE_PAGE - 1u) & ~(uintptr_t)(BUSTER_WF_HUGE_PAGE - 1u))
                                      : (uintptr_t)raw;
        (void)madvise((void*)aligned, rounded, use_hugepages ? MADV_HUGEPAGE : MADV_NOHUGEPAGE);
        slab->base = (uint8_t*)raw;
        slab->size = map_sz;
        slab->used = (uint64_t)(aligned - (uintptr_t)raw);
        slab->persistent_end = slab->used;
    }
    else
    {
        slab->base = NULL;
        slab->size = 0;
        slab->used = 0;
        slab->persistent_end = 0;
    }
    return ok;
}

static inline bool wf_slab_init(WfSlab* slab, uint64_t bytes)
{
    return wf_slab_init_ex(slab, bytes, true);
}

static inline void* wf_slab_alloc(WfSlab* slab, uint64_t bytes, uint64_t align)
{
    const uintptr_t mask = (uintptr_t)(align - 1u);
    void* result = NULL;
    if (slab->base != NULL)
    {
        const uintptr_t cur = (uintptr_t)slab->base + (uintptr_t)slab->used;
        const uintptr_t aligned = (cur + mask) & ~mask;
        const uint64_t start = (uint64_t)(aligned - (uintptr_t)slab->base);
        if (start >= slab->used && start <= slab->size && bytes <= slab->size - start)
        {
            result = (void*)aligned;
            slab->used = start + bytes;
        }
    }
    return result;
}

static inline void wf_slab_destroy(WfSlab* slab)
{
    if (slab->base != NULL)
    {
        (void)munmap(slab->base, slab->size);
    }
    slab->base = NULL;
    slab->size = 0;
    slab->used = 0;
    slab->persistent_end = 0;
}

// Tier-1 Short (1..8B): 4-way open-addressed SoA cache-line set (64 B = 1 Zen 5 cache line!).
// Empty slot iff k[w] == 0. Bit 7 of byte 0 (k[w] & 0x80) marks dyn_line macros (__LINE__/HAS_LINE),
// forcing hot vpcmpeqq to miss while preserving probe chains (zero tombstones!).
// dk[w] = (uint64_t)id | ((uint64_t)kind << 32) | ((uint64_t)len << 40).
typedef struct WfT1Set8 WfT1Set8;
struct WfT1Set8
{
    uint64_t k[4];
    uint64_t dk[4];
} __attribute__((aligned(64)));
_Static_assert(sizeof(WfT1Set8) == 64u, "WfT1Set8 must be 64 bytes");

// Tier-1 Medium (9..24B): 2-way open-addressed cache-line set (2 * 32 B = 64 B = 1 Zen 5 cache line!).
// Entry is live iff (gen & 0x7fffu) == eng->t1_gen; bit 15 (0x8000u) marks dyn_line macros (__LINE__/HAS_LINE).
typedef struct WfT1Entry WfT1Entry;
struct WfT1Entry
{
    uint64_t k0;
    uint64_t k1;
    uint64_t k2;
    uint32_t data;
    uint8_t kind;
    uint8_t len;
    uint16_t gen;
} __attribute__((aligned(32)));
_Static_assert(sizeof(WfT1Entry) == 32u, "WfT1Entry must be 32 bytes");

typedef struct WfT1Set WfT1Set;
struct WfT1Set
{
    WfT1Entry w[2];
} __attribute__((aligned(64)));
_Static_assert(sizeof(WfT1Set) == 64u, "WfT1Set must be 64 bytes");

// Tier-1 Long: 25..56B direct-mapped pre-baked cache-line entry (64 B = 1 Zen 5 cache line, 1 ZMM compare!).
#ifndef BUSTER_WF_T1L_SIZE
#define BUSTER_WF_T1L_SIZE 2048u
#endif
#define BUSTER_WF_T1L_UNITY_SIZE 8192u
#define BUSTER_WF_T1L_MASK (BUSTER_WF_T1L_SIZE - 1u)
typedef struct WfT1LongEntry WfT1LongEntry;
struct WfT1LongEntry
{
    uint8_t key[56];
    uint32_t data;
    uint8_t kind;
    uint8_t pad;
    uint16_t gen;
} __attribute__((aligned(64)));
_Static_assert(sizeof(WfT1LongEntry) == 64u, "WfT1LongEntry must be 64 bytes");

// L2 1 MB 8-way AVX2 identifier slot cache line (exactly 64 bytes: 20-bit id + 12-bit len in id_len[8]!).
typedef struct WfL2Set WfL2Set;
struct WfL2Set
{
    uint32_t hash[8];
    uint32_t id_len[8];
} __attribute__((aligned(64)));
_Static_assert(sizeof(WfL2Set) == 64u, "WfL2Set must be one 64B cache line");
_Static_assert(BUSTER_WF_MAX_IDENTS <= 524288u, "ident_id must fit in 19 bits for WfMemberCache full_key");

// 16 KB L1D direct-mapped struct-member cache entry (16 bytes; pre-baked WfVal + O(1) field_idx!).
typedef struct WfMemberCache WfMemberCache;
struct WfMemberCache
{
    uint32_t full_key;
    uint32_t field_idx; // with BUSTER_WF_PLACE_FIELD_MARK for one whose type mentions a `const`: wf_member_cache_field
    WfVal packed_val;
} __attribute__((aligned(16)));
_Static_assert(sizeof(WfMemberCache) == 16u, "WfMemberCache must be 16 bytes");

// The member's number in WfEngine.struct_fields.
static inline uint32_t wf_member_cache_field(const WfMemberCache* c)
{
    return c->field_idx & ~BUSTER_WF_PLACE_FIELD_MARK;
}

// 4-way flat global struct-member cache line (full_key = (sid<<19)|fid is unique; 1 SSE compare!).
typedef struct WfMemberSet WfMemberSet;
struct WfMemberSet
{
    uint32_t full_key[4];
    uint32_t byte_off[4];
    uint32_t field_type[4];
    uint32_t field_idx[4];
} __attribute__((aligned(64)));
_Static_assert(sizeof(WfMemberSet) == 64u, "WfMemberSet must be one 64B cache line");

// Pre-packed 64-bit binding entry (indexed by ident_id; 8 bytes):
//   bit 7 == 1 (BUSTER_WF_VAL_FAST_LOCAL): directly usable WfVal (local reg, local stack, or enum imm)!
//   bit 7 == 0: non-local symbol (bits [0:3]=WfSymKind, bits [8:31]=WfType).
enum WfSymKind
{
    WF_SYM_NONE = 0,
    WF_SYM_LOCAL_REG = 1,
    WF_SYM_LOCAL_STACK = 2,
    WF_SYM_GLOBAL_DATA = 3,
    WF_SYM_GLOBAL_RODATA = 4,
    WF_SYM_GLOBAL_BSS = 5,
    WF_SYM_FUNC = 6,
    WF_SYM_TYPEDEF = 7,
    WF_SYM_ENUM_CONST = 8,
    WF_SYM_TLS = 9,
    WF_SYM_VLA = 10, // an array of variable length (#5560): bits [32:63]=the frame slot that holds its address
    WF_SYM_LOCAL_ALIGNED = 11, // over-aligned local or parameter in a 16-aligned frame (#6098, #6624): [32:59]=top>>4, [60:63]=log2(align)
};

typedef uint64_t WfBind;

static inline WfBind wf_bind_local_reg(uint8_t reg, uint32_t type)
{
    return wf_val_pack(reg, BUSTER_WF_VAL_FAST_LOCAL, type, 0);
}

static inline WfBind wf_bind_local_stack(int32_t slot, uint32_t type)
{
    return wf_val_pack(WF_REG_RBP, BUSTER_WF_VAL_FAST_LOCAL | BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_STACK, type, slot);
}

static inline WfBind wf_bind_sym(uint8_t kind, uint32_t type)
{
    return ((uint64_t)(kind & 0xfu)) | ((uint64_t)(type & BUSTER_WF_TY_MASK) << 8);
}

static inline WfBind wf_bind_local_aligned(int32_t top, uint32_t align, uint32_t type)
{
    return wf_bind_sym(WF_SYM_LOCAL_ALIGNED, type) |
           (((uint64_t)(((uint32_t)top >> 4) & UINT32_C(0x0fffffff))) << 32) |
           ((uint64_t)(uint32_t)__builtin_ctz(align) << 60);
}

// Bit 55 of a function binding reads by bit 32 (needs_full). With bit 32 set it is BUSTER_WF_FUNC_GP_VAR_BIT, which only
// a variadic function, always needing the full paths, carries. With bit 32 clear it marks a direct call that converts
// (#5557, #5669, #5747): a _Bool, char or short result, or a char or short parameter among the first six
// (wf_bind_fn_narrow_mask). wf_eval_direct_call_hot leaves such a call to wf_eval_direct_call_narrow_cold, so the
// other calls pay one bit for it.
#define BUSTER_WF_FUNC_NARROW_BIT (UINT64_C(1) << 55)

static inline WfBind wf_bind_func(uint32_t ret_type, uint32_t sig_idx, bool needs_full, uint32_t p64_mask)
{
    return ((uint64_t)WF_SYM_FUNC) | ((uint64_t)(ret_type & BUSTER_WF_TY_MASK) << 8) |
           ((uint64_t)(needs_full ? 1u : 0u) << 32) | ((uint64_t)(sig_idx & 0xffffu) << 33) |
           ((uint64_t)(p64_mask & 0x3fu) << 49) |
           ((!needs_full && wf_ty_is_narrow_int(ret_type)) ? BUSTER_WF_FUNC_NARROW_BIT : 0u);
}

static inline uint32_t wf_bind_fn_sig(WfBind b)
{
    return (uint32_t)((b >> 33) & 0xffffu);
}

static inline WfBind wf_bind_fn_with_sig(WfBind b, uint32_t sig_idx)
{
    return (b & ~(UINT64_C(0xffff) << 33)) | ((uint64_t)(sig_idx & 0xffffu) << 33);
}

// Plain function designator signatures live in eng->fn_sig_ext_words and keep the binding's call signature
// empty: bits [33:48] hold 0x8000 | word offset, and bits [58:63] hold nparams - 1 (1..64).
// Call paths test any signature index against eng->fn_sig_count, so the marked value always reads as none.
#define BUSTER_WF_FUNC_PLAIN_SIG_BIT (UINT64_C(0x8000) << 33)

static inline WfBind wf_bind_func_plain_sig(uint32_t ret_type, uint32_t off, uint32_t nparams, uint32_t p64_mask)
{
    return wf_bind_func(ret_type, 0x8000u | (off & 0x7fffu), false, p64_mask) |
           ((uint64_t)((nparams - 1u) & 0x3fu) << 58);
}

static inline bool wf_bind_fn_has_plain_sig(WfBind b)
{
    return (b & BUSTER_WF_FUNC_PLAIN_SIG_BIT) != 0u;
}

static inline uint32_t wf_bind_fn_plain_off(WfBind b)
{
    return (uint32_t)((b >> 33) & 0x7fffu);
}

static inline uint32_t wf_bind_fn_plain_nparams(WfBind b)
{
    return (uint32_t)((b >> 58) & 0x3fu) + 1u;
}

// The signature number of a function without a prototype, `int f();` in a block or `int f() { ... }` (wf_bind_fn_is_open).
// No signature has it, so it reads as none, as the number 0 does, which `(void)` leaves.
#define BUSTER_WF_FUNC_OPEN_SIG 0x7fffu
// The same of a function whose first declaration is a definition with an empty list, `int f() { ... }`: a prototype behind it has to take
// no parameters (C17 6.7.6.3p15), though a call isn't checked (wf_keep_no_params_cold).
#define BUSTER_WF_FUNC_NO_PARAMS_SIG 0x7ffeu
// Sentinel signature number for a name that owns an `__attribute__((overloadable))` overload set (#6927):
// `needs_full` (bit 32) is also set so direct calls escape the hot path with zero cost on other units.
#define BUSTER_WF_FUNC_OVERLOAD_SIG 0x7ffdu

static inline bool wf_bind_fn_is_overload(WfBind b)
{
    return (b & 0x8fu) == WF_SYM_FUNC && wf_bind_fn_sig(b) == BUSTER_WF_FUNC_OVERLOAD_SIG;
}

static inline WfBind wf_bind_func_open(uint32_t ret_type)
{
    return wf_bind_func(ret_type, BUSTER_WF_FUNC_OPEN_SIG, false, 0u);
}

// The binding of a function without a signature, or with one of these two numbers, with the number SIG.
static inline WfBind wf_bind_func_renumbered(WfBind b, uint32_t sig)
{
    return (b & ~(UINT64_C(0xffff) << 33)) | ((uint64_t)sig << 33);
}

// Whether b is a function that takes no arguments, `f(void)`, whose return type needs no signature.
static inline bool wf_bind_fn_takes_none(WfBind b)
{
    return (b & (UINT64_C(0xf) | BUSTER_WF_VAL_FAST_LOCAL | (UINT64_C(0x1ffff) << 32))) == WF_SYM_FUNC;
}

static inline uint32_t wf_bind_fn_call_sig(WfBind b)
{
    return wf_bind_fn_has_plain_sig(b) ? 0u : wf_bind_fn_sig(b);
}

// A char or short parameter (not _Bool) among the first six: the direct call converts its argument by the signature
// (#5557).
static inline __attribute__((always_inline)) bool wf_ty_is_narrow_reg_param(uint32_t t)
{
    return wf_ty_is_narrow_int(t) && !wf_ty_is_bool(t);
}

// Bits [58:63] of a function binding without a plain signature mark the parameters among the first six that
// wf_ty_is_narrow_reg_param names; a plain signature has none (its parameters are int or pointers). Only a binding
// with BUSTER_WF_FUNC_NARROW_BIT is read for them.
#define BUSTER_WF_FUNC_NARROW_SHIFT 58u

static inline uint32_t wf_bind_fn_narrow_mask(WfBind b)
{
    return wf_bind_fn_has_plain_sig(b) ? 0u : (uint32_t)(b >> BUSTER_WF_FUNC_NARROW_SHIFT);
}

// Upper flags on WF_SYM_FUNC bindings (bits 55..57; bits 58..63 hold the plain signature's count or the narrow
// parameters):
//   bit 4:  a file-scope external declaration was not `inline` without `extern` (C17 6.7.4p7)
//   bit 5:  a declaration was `noreturn` (#6319): wf_eval_direct_call_hot marks what is behind its calls
//   bit 6:  a file-scope declaration was `always_inline` (#5830): wf_eval_direct_call_hot leaves its calls to
//           wf_eval_always_inline_call_cold
//   bit 55: with bit 32, variadic all-GP fast call (set by wf_bind_func_sig_cold); without, BUSTER_WF_FUNC_NARROW_BIT
//   bit 56: prior file-scope declaration had internal linkage (`static`, C17 6.2.2p4-5)
//   bit 57: prior file-scope `static` declaration also had `inline` (C17 6.7.4p6)
#define BUSTER_WF_FUNC_EXTDEF_BIT (UINT64_C(1) << 4)
#define BUSTER_WF_FUNC_GP_VAR_BIT (UINT64_C(1) << 55)
#define BUSTER_WF_FUNC_STATIC_BIT (UINT64_C(1) << 56)
#define BUSTER_WF_FUNC_INLINE_BIT (UINT64_C(1) << 57)
#define BUSTER_WF_FUNC_ALWAYS_INLINE_BIT (UINT64_C(1) << 6)
#define BUSTER_WF_FUNC_NORETURN_BIT (UINT64_C(1) << 5)
#define BUSTER_WF_FUNC_LINKAGE_MASK                                                                                 \
    (BUSTER_WF_FUNC_STATIC_BIT | BUSTER_WF_FUNC_INLINE_BIT | BUSTER_WF_FUNC_EXTDEF_BIT | BUSTER_WF_FUNC_ALWAYS_INLINE_BIT | \
     BUSTER_WF_FUNC_NORETURN_BIT)

static inline uint32_t wf_bind_fn_p64_mask(WfBind b)
{
    return (uint32_t)((b >> 49) & 0x3fu);
}

static inline bool wf_bind_fn_is_static(WfBind b)
{
    return (b & BUSTER_WF_FUNC_STATIC_BIT) != 0u;
}

static inline bool wf_bind_fn_is_static_inline(WfBind b)
{
    return (b & BUSTER_WF_FUNC_INLINE_BIT) != 0u;
}

static inline bool wf_bind_fn_needs_extdef(WfBind b)
{
    return (b & BUSTER_WF_FUNC_EXTDEF_BIT) != 0u;
}

static inline bool wf_bind_is_fast(WfBind b)
{
    return (b & BUSTER_WF_VAL_FAST_LOCAL) != 0u;
}
// A constant that fits a binding: an enumeration constant. A function's binding uses the flag for another purpose.
static inline bool wf_bind_is_imm(WfBind b)
{
    return (b & (BUSTER_WF_VAL_FAST_LOCAL | BUSTER_WF_VAL_IMM)) == (BUSTER_WF_VAL_FAST_LOCAL | BUSTER_WF_VAL_IMM);
}
static inline bool wf_bind_is_local_reg(WfBind b)
{
    return (b & (BUSTER_WF_VAL_FAST_LOCAL | BUSTER_WF_VAL_LVAL | BUSTER_WF_VAL_IMM)) == BUSTER_WF_VAL_FAST_LOCAL;
}
static inline bool wf_bind_is_local_stack(WfBind b)
{
    return (b & (BUSTER_WF_VAL_FAST_LOCAL | BUSTER_WF_VAL_STACK)) == (BUSTER_WF_VAL_FAST_LOCAL | BUSTER_WF_VAL_STACK);
}
// The binding with another type word.
static inline WfBind wf_bind_retyped(WfBind b, uint32_t word)
{
    return (b & ~((uint64_t)BUSTER_WF_TY_MASK << 8)) | ((uint64_t)(word & BUSTER_WF_TY_MASK) << 8);
}

static inline uint32_t wf_bind_sym_kind(WfBind b)
{
    return (uint32_t)(b & 0x8fu);
}

// The binding B, which another declaration of a name left, with what the binding NOW has besides a type: a function's linkage.
static inline WfBind wf_bind_linked_as(WfBind b, WfBind now)
{
    const uint64_t kept = wf_bind_sym_kind(now) == WF_SYM_FUNC ? BUSTER_WF_FUNC_LINKAGE_MASK : 0u;
    return (b & ~kept) | (now & kept);
}

// A 64-bit enumeration constant binding: its pool index is in bits [32:63] and its type in [8:31]. 32-bit enum
// constants stay packed as fast immediates instead. The index names an entry of eng->enum_const_pool.
static inline WfBind wf_bind_enum_const(uint32_t index, uint32_t type)
{
    return (uint64_t)WF_SYM_ENUM_CONST | ((uint64_t)(type & BUSTER_WF_TY_MASK) << 8) | ((uint64_t)index << 32);
}

static inline bool wf_bind_is_enum_const(WfBind b)
{
    return wf_bind_sym_kind(b) == WF_SYM_ENUM_CONST;
}

static inline uint32_t wf_bind_enum_index(WfBind b)
{
    return (uint32_t)(b >> 32);
}

// Packed fast immediates hold a sign-extended int32; unsigned enum constants with the high bit are pooled.
static inline int64_t wf_bind_fast_imm_i64(WfBind b)
{
    return (int64_t)wf_val_disp(b);
}

static inline uint64_t wf_bind_fast_imm_u64(WfBind b)
{
    return (uint64_t)(int64_t)wf_val_disp(b);
}

typedef struct WfUndo WfUndo;
struct WfUndo
{
    uint32_t ident_id;
    // The low four bits: the callee count to go back to. The next four: the wf_align_code that the new binding's own declaration asked
    // for (#6063). The high byte: the register that the binding's assembler name gives it (wf_local_asm_reg_cold).
    uint16_t prev_next_callee;
    uint16_t prev_code; // of the identifier's type, which leaves scope with the binding
    WfBind prev;
};

// What blocks declare with linkage, an entry for a name (C17 6.2.2p2): an `extern` object or a function, with the type that all of
// these declarations give it (C17 6.2.7p3). What the file declares isn't here.
typedef struct WfLinkedName WfLinkedName;
struct WfLinkedName
{
    uint32_t id;
    uint16_t code;     // of the type, as beside a binding
    uint16_t flags;    // BUSTER_WF_LINKED_*
    WfBind bind;
};
#define BUSTER_WF_LINKED_EXTERNAL 1u // a block's declaration stood where the file had no static one of the name
#define BUSTER_WF_LINKED_OPEN 2u     // one was `int f();`
#define BUSTER_WF_LINKED_EMPTY 4u    // the file has `int f() { ... }` and a prototype behind it with parameters
#define BUSTER_WF_LINKED_FILES 8u    // one may be the file's own: no name without linkage hid a static function there
#define BUSTER_WF_LINKED_FRONT 16u   // the file had not declared the name in front of one, which has parameters if it is a function

// What a declaration in a function changed: a row as it was, or one that is new, whose id was 0.
typedef struct WfLinkedChange WfLinkedChange;
struct WfLinkedChange
{
    WfLinkedName was;
    uint32_t row;
};
#define BUSTER_WF_MAX_LINKED_CHANGES 262144u

// Names in the order in which the file defines them, and the number of each one's first place, from 1 on, for those that are indexed.
#define BUSTER_WF_FEW_PLACES 16u
typedef struct WfPlaces WfPlaces;
struct WfPlaces
{
    uint32_t ids[BUSTER_WF_MAX_IDENTS];
    uint32_t number_of[BUSTER_WF_MAX_IDENTS];
};

// One row for each name, and where each name's is, plus one. Both are zero behind linked_count.
typedef struct WfLinkedNames WfLinkedNames;
struct WfLinkedNames
{
    WfLinkedName rows[BUSTER_WF_MAX_IDENTS];
    uint32_t row_of[BUSTER_WF_MAX_IDENTS];
    // The functions whose declarations have been noted, by their names, and the same in a list.
    uint8_t is_noted[BUSTER_WF_MAX_IDENTS];
    uint32_t noted[BUSTER_WF_MAX_IDENTS];
    WfLinkedChange changes[BUSTER_WF_MAX_LINKED_CHANGES];
};

// A function's body can be read more than once: expanded in its callers and then on its own, or by B1 and then by -O0's copy. Its
// declarations are noted by the first reading that comes to its end (wf_linked_begin, wf_linked_end). Each reading has struct types of its own.
typedef struct WfLinkedReading WfLinkedReading;
struct WfLinkedReading
{
    uint32_t fn;
    uint32_t mark;
    uint32_t noted; // how many functions had been noted
    bool outer_quiet;
};

#define BUSTER_WF_UNDO_ASM_REG_SHIFT 8u
#define BUSTER_WF_ASM_REG_OTHER 0xffu // a register that no statement but the empty one takes a variable in

typedef struct WfTagUndo WfTagUndo;
struct WfTagUndo
{
    uint32_t ident_id;
    uint32_t prev;
    uint32_t from;    // the token of the tag where the scope declared it, plus one; 0 for none
    uint32_t at;      // the same, or of its body once that was read
    uint16_t scope;   // wf_tag_scope_at's
    uint16_t defined; // whether this scope has read a body for the tag: a function that is read twice completes its list's tags twice
};

// A statement that is a scope and declares tags or enumerators without a block's braces (C17 6.8.4p3, 6.8.5p5): in its header, or in what it
// controls. They end behind it, at token end, and are the undo logs' entries from the two marks on.
typedef struct WfStatementNames WfStatementNames;
struct WfStatementNames
{
    uint32_t statement; // wf_scope_of_token_cold's low half
    uint32_t end;
    uint32_t undo_mark;
    uint32_t tag_mark;
};
#define BUSTER_WF_MAX_STATEMENT_NAMES 1024u // twice the control stack's frames

// A string literal in the initializer of a `const` object of a function, which is read twice: for the object, and for its value when a constant
// expression asks. It is one array with one address in both (C17 6.4.5p6).
typedef struct WfConstString WfConstString;
struct WfConstString
{
    uint32_t token; // its first one: adjacent ones behind it have an entry that nothing asks for
    uint32_t image; // where its bytes are in const_images
    uint32_t size;  // how many, with the terminator, or 0 while nothing has read its value
    uint32_t width; // of an element
    uint32_t base;  // that of its address, .rodata's or an object's of buster-opt, or 0 while it has none
    uint32_t at;    // its offset from there
};
#define BUSTER_WF_MAX_CONST_STRINGS 16384u

// Those of one declaration, from its first `const` object with an initializer on. The others behind it share them.
typedef struct WfConstStrings WfConstStrings;
struct WfConstStrings
{
    const struct WfTile* tile;
    uint32_t from;  // that initializer's first token
    uint32_t size;  // and how many there are up to the declaration's end
    uint32_t first; // its literals in const_strings
    uint32_t end;
    uint32_t used;  // how many const_strings has, with those of other initializers
};

// The rows of the two undo logs that wf_hide_rows_cold has put aside: how many, and where they began. With no_room there are none, the unit has
// failed, and the names are still bound, so the caller leaves the declaration as it is, unread.
typedef struct WfHiddenRows WfHiddenRows;
struct WfHiddenRows
{
    uint32_t names;
    uint32_t tags;
    uint32_t name_mark;
    uint32_t tag_mark;
    uint32_t consts;  // const_local_first
    WfConstStrings strings; // const_strings
    bool consts_wait; // const_locals_wait
    bool no_room;
};

// The same for whole scopes (wf_hide_scopes).
typedef struct WfHiddenScopes WfHiddenScopes;
struct WfHiddenScopes
{
    WfHiddenRows rows;
    uint32_t base;       // undo_base
    uint32_t statements; // statement_base
};

// A tag or an enumerator that the parameter list of a definition declares, whose scope is the list and the function's body
// (C17 6.2.1p4).
typedef struct WfListName WfListName;
struct WfListName
{
    WfBind value; // the enumerator's binding, or the tag's value
    uint32_t id;
    uint32_t fn;  // the function, or 0 while it isn't known, and once it was defined again
    bool is_tag;
    bool is_new;  // the tag meant nothing outside of the list
    bool is_defined; // the list has the tag's body, too
};

#define BUSTER_WF_MAX_LIST_NAMES 65536u

typedef struct WfObjSym WfObjSym;
struct WfObjSym
{
    uint32_t name_off;
    uint32_t value;
    uint32_t size;
    uint16_t shndx;
    uint8_t bind;
    uint8_t type; // STT_* (bits 0-3) and STV_* visibility (bits 4-5, #5303)
};

// The ELF symbol type and visibility share WfObjSym.type: STT_* fits in four bits, STV_* in two (#5303). The next bit says that an
// object at file scope had an initializer: one that is all zeros stands in .bss or .tbss, as an object without one does.
#define BUSTER_WF_SYM_TYPE_MASK 0x0fu
#define BUSTER_WF_SYM_VIS_SHIFT 4u
#define BUSTER_WF_SYM_VIS_MASK 0x30u
#define BUSTER_WF_SYM_HAS_VALUE 0x40u
static inline uint8_t wf_sym_type(const WfObjSym* s)
{
    return (uint8_t)(s->type & BUSTER_WF_SYM_TYPE_MASK);
}
static inline uint8_t wf_sym_vis(const WfObjSym* s)
{
    return (uint8_t)((s->type & BUSTER_WF_SYM_VIS_MASK) >> BUSTER_WF_SYM_VIS_SHIFT);
}
static inline uint8_t wf_sym_type_vis(uint8_t type, uint8_t vis)
{
    return (uint8_t)((type & BUSTER_WF_SYM_TYPE_MASK) | (vis << BUSTER_WF_SYM_VIS_SHIFT));
}
static inline void wf_sym_set_type(WfObjSym* s, uint8_t type)
{
    s->type = (uint8_t)((s->type & ~BUSTER_WF_SYM_TYPE_MASK) | (type & BUSTER_WF_SYM_TYPE_MASK));
}
static inline void wf_sym_set_vis(WfObjSym* s, uint8_t vis)
{
    s->type = (uint8_t)((s->type & ~BUSTER_WF_SYM_VIS_MASK) | ((vis & 3u) << BUSTER_WF_SYM_VIS_SHIFT));
}

typedef struct WfObjReloc WfObjReloc;
struct WfObjReloc
{
    uint32_t offset;
    uint32_t sym_idx;
    int32_t addend;
    uint32_t type;
};

// A compound literal of the constant expressions that are being read, which finds it by its `{`; and what the sections and tables held
// before it, for an expression whose value doesn't need it.
typedef struct WfConstLit WfConstLit;
struct WfConstLit
{
    uint32_t lbrace;
    uint32_t after; // the token behind its `}`, 0 while it is being initialized
    uint32_t ty;
    uint32_t off;   // in .data
    WfTypeCode code;
    uint32_t data_used;
    uint32_t data_align;
    uint32_t rodata_used;
    uint32_t relocs;
    uint32_t reloc_max;
    uint32_t labels;
    uint32_t notes;
};
#define BUSTER_WF_MAX_CONST_LITS 4096u

// An object with static storage whose value a constant expression can read: `const` itself, defined with an initializer and not weak
// there. Its symbol is in const_syms, and its bytes, relocations and union members (init_notes) are where the definition put them.
typedef struct WfConstObject WfConstObject;
struct WfConstObject
{
    uint32_t word;      // its type's
    uint32_t held_back; // how many functions had been held back by then: those see a declaration without a value
    uint32_t stored;    // the same of the optimizer's
};
#define BUSTER_WF_MAX_CONST_OBJECTS 65536u
// Where .data has a pointer of which the relocation doesn't say what it designates: one past an array's end, which has ELEMENTS, or
// nothing (0), as after a cast to another type.
typedef struct WfConstLeaf WfConstLeaf;
struct WfConstLeaf
{
    uint32_t off;
    uint32_t elements;
};
#define BUSTER_WF_MAX_CONST_LEAVES 32768u

// A `const` object of a function: its initializer, which is evaluated when a constant expression asks for its value, with the names as they
// were there. A block that defines a tag has those that wait evaluated first, since a type can become complete then.
typedef enum WfConstLocalState : uint8_t
{
    WF_CONST_LOCAL_WAITS,
    WF_CONST_LOCAL_ACTIVE,   // it is being evaluated, or needs one that is
    WF_CONST_LOCAL_VALUE,    // const_images has its bytes
    WF_CONST_LOCAL_NO_VALUE, // it has no initializer, or not a constant one
} WfConstLocalState;

typedef struct WfConstLocal WfConstLocal;
struct WfConstLocal
{
    const struct WfTile* tile;
    uint32_t id;
    uint32_t word;
    uint32_t init_s;       // its initializer's first token, 0 without one
    uint32_t init_e;       // the end of the declaration
    uint32_t image;        // where its bytes are in const_images
    uint32_t relocs;       // and its relocations in const_image_relocs, from this one
    uint32_t relocs_end;   // up to here
    uint32_t notes;        // what its initializer noted about unions, in const_image_notes: from this one
    uint32_t notes_end;
    WfConstStrings strings; // the string literals of its declaration
    WfConstStrings around;  // and what the engine's const_strings was before
    uint32_t base;         // that of its addresses if it is static, which only buster-opt notes here (BUSTER_WF_CE_SYM_IR), or 0
    uint16_t undo;         // its entry in the undo log
    uint16_t hidden;       // which const_local_level put that aside, or 0
    uint16_t tag_undo;     // the entries that the tags' log had
    uint8_t state;
};
#define BUSTER_WF_MAX_CONST_LOCALS 1024u
#define BUSTER_WF_MAX_CONST_NOT_NULL 1024u
#define BUSTER_WF_CONST_IMAGE_BYTES 262144u
#define BUSTER_WF_CONST_IMAGE_RELOCS 4096u
#define BUSTER_WF_CONST_IMAGE_NOTES 1024u
#define BUSTER_WF_CONST_LANE_BYTES 65536u

// Which member a union has, as an initializer that is being read left it (init_notes).
typedef struct WfInitNote WfInitNote;
struct WfInitNote
{
    int32_t base;
    uint32_t sid;
    uint32_t fi; // 0: no longer true
    uint32_t prev; // the number from 1 on of the one before it in the list, or 0
};

// Whether and how the unit has failed, for one who reads an expression that another reader may take (wf_failure_now).
typedef struct WfDiagErrSite WfDiagErrSite;
struct WfDiagErrSite
{
    const char* message;
    int32_t file_hdr;
    uint32_t report_off;
    uint32_t line;
    uint16_t rule;
    bool valid;
    uint8_t pad;
};

// Lazily mapped pending diagnostic buffer (NULL on every zero-diagnostic compile).
// Uses an open-addressed dedup hash table with backward-shift deletion for O(1) speculative rewind.
#define BUSTER_WF_DIAG_INIT_CAP 64u
#define BUSTER_WF_DIAG_MAX_CAP 65536u

typedef struct WfDiagMark WfDiagMark;
struct WfDiagMark
{
    uint32_t count;
    uint32_t overflow_count;
    WfDiagErrSite err;
};

typedef struct WfFailure WfFailure;
struct WfFailure
{
    WfDiagMark diag_mark;
    bool from_diag;
    const char* reason;
    bool failed;
    bool untyped;
    bool limit;
    uint8_t refused; // B1's
    uint8_t error;
};

// What a question about the tokens from AT on answered (compiler/lower_type_answers.c). HOW says what kind it is.
#define BUSTER_WF_TYPE_ANSWERS 2048u
#define BUSTER_WF_TYPE_BUCKET_BITS 9u
#define BUSTER_WF_TYPE_REASON_BYTES 4096u
#define BUSTER_WF_TYPE_NO_ANSWER UINT32_MAX
typedef struct WfTypeAnswer WfTypeAnswer;
struct WfTypeAnswer
{
    uint32_t at;
    uint32_t how;
    uint32_t slice; // of the buffer for bodies that wait, or 0 for the tokens of the file
    uint32_t limit; // it could not end behind this token
    uint32_t next;  // the token behind what was read
    uint32_t tag;   // the entry of tag_undo that the last tag declared in it has, plus one, with that tag's token, or 0
    uint32_t tag_at;
    uint32_t name; // the same for names, of the undo log
    uint32_t name_at;
    uint32_t record[4]; // a WfExprInfo, or a type name's WfType
    uint32_t before;    // the answer before it with the same hash
    WfFailure failure;  // what failed while it was read
    uint8_t from;       // BUSTER_WF_TYPE_*: how it was when it was asked
    uint8_t to;         // and behind it
};

// Where the answers are: in WfConstTables, and once that is full, in a mapping of their own (WfTypeLogPages).
typedef struct WfTypeLog WfTypeLog;
struct WfTypeLog
{
    uint32_t* last; // the last answer with each hash
    WfTypeAnswer* answers;
    char* reasons; // the messages that name something
    uint32_t bucket_bits;
    uint32_t answer_cap;
    uint32_t reason_cap;
};
#define BUSTER_WF_TYPE_UNDECIDED 0x01u // const_undecided
#define BUSTER_WF_TYPE_FAILED 0x02u
#define BUSTER_WF_TYPE_REGISTER 0x04u // each `&` asks for a `register` variable, which wf_place_ask_register_cold turns off while it looks: its answers have checked less

// What constant expressions read: one allocation, of which most units use no page.
// The records and enums that the function has got from its text, each by the token that it came from (wf_type_of_text_cold). A unit can't have more
// records than there is room for here.
#define BUSTER_WF_TEXT_TYPES 8192u
typedef struct WfTextTypes WfTextTypes;
struct WfTextTypes
{
    _Alignas(64) uint64_t keys[BUSTER_WF_TEXT_TYPES]; // the buffer's contents (wf_type_slice), and the token
    uint32_t numbers[BUSTER_WF_TEXT_TYPES];
    uint32_t count;
};

typedef struct WfConstTables WfConstTables;
struct WfConstTables
{
    // The first room of WfTypeLog. Few units need more than a page.
    _Alignas(4096) uint32_t type_last[UINT32_C(1) << BUSTER_WF_TYPE_BUCKET_BITS];
    WfTypeAnswer type_answers[BUSTER_WF_TYPE_ANSWERS];
    char type_reasons[BUSTER_WF_TYPE_REASON_BYTES];
    _Alignas(4096) WfConstLit const_lits[BUSTER_WF_MAX_CONST_LITS]; // of the expressions being read now, a stack
    _Alignas(4096) WfConstLeaf const_leaves[BUSTER_WF_MAX_CONST_LEAVES];
    _Alignas(4096) WfConstLocal const_locals[BUSTER_WF_MAX_CONST_LOCALS]; // of the function that is being lowered
    _Alignas(4096) WfConstString const_strings[BUSTER_WF_MAX_CONST_STRINGS];
    _Alignas(4096) uint8_t const_images[BUSTER_WF_CONST_IMAGE_BYTES];
    _Alignas(4096) WfObjReloc const_image_relocs[BUSTER_WF_CONST_IMAGE_RELOCS];
    WfInitNote const_image_notes[BUSTER_WF_CONST_IMAGE_NOTES];
    _Alignas(4096) uint8_t const_lanes[BUSTER_WF_CONST_LANE_BYTES]; // the vectors that an expression computes
    WfTextTypes text_types;
    _Alignas(4096) uint32_t const_not_null[BUSTER_WF_MAX_CONST_NOT_NULL]; // the names whose address a constant took for one that isn't null (#6163)
};

// An object at file scope that the end of the unit may have to place again (wf_place_late_objects_cold).
typedef struct WfLateObject WfLateObject;
struct WfLateObject
{
    uint32_t name_id;
    uint32_t align;   // the strongest alignment that its declarations ask for, or 0
    bool has_no_size; // when it was placed: its type was incomplete, or an array without a size
};
#define BUSTER_WF_MAX_LATE_OBJECTS 1024u

typedef struct WfRawReloc WfRawReloc;
struct WfRawReloc
{
    uint32_t disp_off;
    uint32_t sym_idx;
    int32_t addend;
    uint32_t type;
};

typedef struct WfBranchPatch WfBranchPatch;
struct WfBranchPatch
{
    uint32_t text_off;
    uint32_t label_id;
};

typedef struct WfFnSymFixup WfFnSymFixup;
struct WfFnSymFixup
{
    uint32_t sym_idx;
    uint32_t start_lbl;
    uint32_t end_lbl;
};

#define BUSTER_WF_STRUCT_HAS_OVERLAP 0x01u
#define BUSTER_WF_STRUCT_HAS_ANON 0x02u
// The struct is a union of several members, or has an anonymous one.
#define BUSTER_WF_STRUCT_HAS_UNION 0x80u
#define BUSTER_WF_STRUCT_MEMBERS_INDEXED 0x04u
// GNU C's transparent_union applies to it: an argument for it may be one of its members (#6261).
#define BUSTER_WF_STRUCT_TRANSPARENT 0x08u
#define BUSTER_WF_STRUCT_IS_UNION 0x10u
// What a pointer of more levels than a type's word has room for points to: a pointer, whose word is vec_elem_ty (#6077).
#define BUSTER_WF_STRUCT_IS_POINTER 0x40u
#define BUSTER_WF_STRUCT_IS_ENUM 0x20u // the number that an enum has until its body (#6225); its row's stands from bit 8 of vec_elem_ty on
// Both: what an `_Atomic` pointer points to. vec_elem_ty is the word of that pointer without `_Atomic` (#5754).
#define BUSTER_WF_STRUCT_STANDS_IN (BUSTER_WF_STRUCT_IS_POINTER | BUSTER_WF_STRUCT_IS_ENUM)

#define BUSTER_WF_STRUCT_LAZY UINT8_C(0x01)
// Half-precision containment kind stored in lazy_flags[2:1]: 0 = none, 1 = _Float16, 2 = __bf16 (#6028).
#define BUSTER_WF_STRUCT_HF_SHIFT 1u
#define BUSTER_WF_STRUCT_HF_MASK UINT8_C(0x06)

typedef struct WfStructInfo WfStructInfo;
struct WfStructInfo
{
    uint32_t size;
    uint32_t align;
    uint32_t first_field;
    uint32_t last_field;
    uint32_t vec_elem_ty;
    uint8_t complete; // bit 0 = complete, bit 1 = x87 16B long-double struct
    bool is_vector;
    uint8_t lazy_flags; // bit 0 = deferred body (BUSTER_WF_STRUCT_LAZY), bits 1..2 = half-float kind
    uint8_t overlap_flags;
};
_Static_assert(sizeof(WfStructInfo) == 24u, "WfStructInfo must stay 24 bytes to match wf_baked_struct1_raw");

static inline __attribute__((always_inline)) bool wf_si_is_lazy(const WfStructInfo* si)
{
    return (si->lazy_flags & BUSTER_WF_STRUCT_LAZY) != 0u;
}

enum WfMacroKind
{
    WF_MAC_NONE = 0,
    WF_MAC_EMPTY = 1,
    WF_MAC_SINGLE = 2,
    WF_MAC_OBJECT = 3,
    WF_MAC_FUNC = 4,
    WF_MAC_DYNAMIC = 5,
    WF_MAC_LAZY = 6,
};

#define BUSTER_WF_MAC_VARIADIC 0x01u
#define BUSTER_WF_MAC_GNU_VA 0x02u
#define BUSTER_WF_MAC_HAS_PASTE 0x04u
#define BUSTER_WF_MAC_HAS_INT 0x08u
#define BUSTER_WF_MAC_USES_PARAMS 0x10u
#define BUSTER_WF_MAC_ALWAYS_PLAIN 0x20u
#define BUSTER_WF_MAC_HAS_LINE 0x40u
#define BUSTER_WF_MAC_VA_OPT 0x80u

#define BUSTER_WF_PP_SPACE 0x01u
#define BUSTER_WF_PP_NO_EXPAND 0x02u
#define BUSTER_WF_PP_PARAM_STR 0x04u
#define BUSTER_WF_PP_PARAM_RAW 0x08u
#define BUSTER_WF_PP_PARAM_STR_EXP 0x10u
#define BUSTER_WF_PP_APART 0x20u // while a plan is made: a parenthesis that no name before it calls (wf_pp_plan_placed)
// While a plan is made, of a parameter (the bit is a parenthesis' above): it begins or ends an argument of several tokens that `##`
// takes. If nothing replaces it, `##` takes its neighbour.
#define BUSTER_WF_PP_PARAM_EDGE 0x20u
// While a plan is made, of a `##`: with its left operand begins, and with its right one ends, a chain that stands in an argument whose
// macros are replaced (wf_pp_plan_mark_pastes).
#define BUSTER_WF_PP_PASTE_OPENS 0x40u
#define BUSTER_WF_PP_PASTE_CLOSES 0x80u
// While a plan is made, of a parameter (the bit is a `##`'s above): it stands for `, ## __VA_ARGS__` or `, ## args` (wf_pp_plan_va_commas).
#define BUSTER_WF_PP_PARAM_VA_COMMA 0x40u

#define BUSTER_WF_MAX_DYN_LINE BUSTER_WF_TILE_MAX // each token can need its line (#6105)
#define BUSTER_WF_MAX_INC_DEPTH 64u
#if BUSTER_WF_CXX
#define BUSTER_WF_MAX_HDR_CACHE 4096u // Boost.Geometry reaches 2,600
#define BUSTER_WF_HDR_HT_SIZE 8192u
#define BUSTER_WF_PP_MAX_PARAMS 256u // [implimits]; nlohmann/json has a macro with 66
#define BUSTER_WF_PP_HS_CAP (32u << 20) // Boost.Spirit needs over 2 M, and PCL's lists of point types over 8 M
#define BUSTER_WF_PP_WORK_CAP (4u << 20)
#else
#define BUSTER_WF_MAX_HDR_CACHE 1024u
#define BUSTER_WF_HDR_HT_SIZE 2048u
#define BUSTER_WF_PP_MAX_PARAMS 128u // C17 5.2.4.1 asks for 127
#define BUSTER_WF_PP_HS_CAP 131072u
#define BUSTER_WF_PP_WORK_CAP 524288u
#endif
_Static_assert((BUSTER_WF_PP_MAX_PARAMS & (BUSTER_WF_PP_MAX_PARAMS - 1u)) == 0u && BUSTER_WF_PP_MAX_PARAMS % 64u == 0u, "a frame masks a parameter's number, and has a bit for each");
_Static_assert(BUSTER_WF_HDR_HT_SIZE == 2u * BUSTER_WF_MAX_HDR_CACHE, "the header tables stay at most half full");
#define BUSTER_WF_MAX_DEP_EXTRA 4096u
#define BUSTER_WF_DEP_SEEN_SLOTS 8192u
#define BUSTER_WF_MAX_VFS_HDRS 8192u
#define BUSTER_WF_VFS_HT_SIZE 16384u
#define BUSTER_WF_CUR_DIR_SLOTS 128u
#define BUSTER_WF_CUR_DIR_PATH_MAX 256u
#define BUSTER_WF_MAX_PUSH_MACROS 128u
#define BUSTER_WF_MAX_INC_DIRS 64u
#ifndef BUSTER_WF_DIR_BYTES_A_MISS
#define BUSTER_WF_DIR_BYTES_A_MISS 256u
#endif
#define BUSTER_WF_MAX_CLI_DEFS 256u
#define BUSTER_WF_VFS_ARENA_BASE (UINT32_C(96) << 20)
#define BUSTER_WF_SRC_ARENA_BYTES (UINT64_C(192) << 20)

#define BUSTER_WF_VFS_MODE_QUOTE_DIR 0u
#define BUSTER_WF_VFS_MODE_ANGLED 1u
#define BUSTER_WF_VFS_MODE_QUOTE_INC 2u
#define BUSTER_WF_VFS_MODE_NEXT 3u
#define BUSTER_WF_VFS_MODE_ABS 4u
#define BUSTER_WF_VFS_MODE_QUOTE_CANON 5u
#define BUSTER_WF_VFS_BASE_MASK 0x1fffu
#define BUSTER_WF_VFS_MODE_SHIFT 13u

typedef struct WfCurDirBloom WfCurDirBloom;
struct WfCurDirBloom
{
    uint64_t path_hash;
    uint64_t dev;
    uint64_t ino;
    uint32_t canon_id;
    int dfd;
    uint16_t path_len;
    uint8_t state;
    uint8_t misses;
    uint8_t opens;
    uint8_t pad0[3];
    uint64_t bloom[16];
};

typedef struct WfVfsEntry WfVfsEntry;
struct WfVfsEntry
{
    uint64_t dev;
    uint64_t ino;
    uint32_t src_start;
    uint32_t src_end;
    uint32_t path_off;
    uint32_t req_off;
    uint32_t req_hash;
    uint32_t cur_dir_off;
    uint32_t cur_dir_hash;
    uint32_t dir_idx;
    uint32_t guard_off;
    uint16_t path_len;
    uint16_t req_len;
    uint16_t cur_dir_len;
    uint16_t guard_len;
    uint16_t base_vidx_mode;
    bool req_angled;
    bool guard_checked;
};
_Static_assert(sizeof(WfVfsEntry) == 64u, "WfVfsEntry fits in one 64B cache line");

static inline uint16_t wf_vfs_pack_base_mode(uint32_t base_vidx, uint8_t key_mode)
{
    return (uint16_t)((base_vidx & BUSTER_WF_VFS_BASE_MASK) | ((uint32_t)key_mode << BUSTER_WF_VFS_MODE_SHIFT));
}

static inline uint32_t wf_vfs_base_vidx(const WfVfsEntry* ve)
{
    return (uint32_t)(ve->base_vidx_mode & BUSTER_WF_VFS_BASE_MASK);
}

static inline uint8_t wf_vfs_key_mode(const WfVfsEntry* ve)
{
    return (uint8_t)(ve->base_vidx_mode >> BUSTER_WF_VFS_MODE_SHIFT);
}

typedef struct WfMacro WfMacro;
struct WfMacro
{
    uint32_t ident_id;
    uint8_t mac_kind;
    uint8_t single_kind;
    uint8_t flags;
    uint8_t dyn_kind;
    uint32_t single_data;
    uint8_t single_len;
    uint8_t cached_mode;
    uint16_t param_count;
    uint32_t param_start;
    uint32_t tok_start;
    uint32_t tok_count;
    int64_t const_int_val;
    uint32_t cached_gen;
    uint16_t cached_need;
    uint8_t cached_has_flt;
    uint8_t cached_own; // the plan's text has the macro's own name
};

// How a condition evaluates the call of a function-like macro, kept for the macro's next call (wf_pp_if_learn_call_cold).
#define BUSTER_WF_IF_CALLS 8u
typedef struct WfIfCall WfIfCall;
struct WfIfCall
{
    uint32_t mid;       // the macro, 0 for none, and where its text is: another definition has another place
    uint32_t text;
    uint32_t bytes;     // of the text, in tokens
    uint8_t how;        // WfIfCallKind
    uint8_t params;
    uint8_t query;      // of a text that asks a query with its parameter: which one (wf_if_query_names)
    uint8_t count;      // of a text of numbers: its operators
    uint64_t order;     // the places of their two operands and
    uint64_t operators; // their tokens, eight bits each, in the order in which they are computed
    uint32_t data[8];   // the operands from left to right: a number, a parameter's place or a name
    uint8_t kinds[8];
};

// A #define that waits for its name's first use (wf_late_define). Its number is its place in late_defs, from 1 on.
typedef struct WfLateDef WfLateDef;
struct WfLateDef
{
    uint32_t hash; // the name's, as in defined_bloom
    uint32_t name; // where the name stands in src
    uint32_t end;  // the place behind the line
    uint32_t len;  // the name's bytes; 0 once the name was used or its macro undefined
};

#define BUSTER_WF_CF_FLT 1u
#define BUSTER_WF_CF_DYN 2u
#define BUSTER_WF_CF_PASTE 4u
#define BUSTER_WF_CF_STR 8u

typedef struct WfPpTok WfPpTok;
// The arguments of a macro expansion stream (wf_pp_expand_stream_cold), kept for running it again (#5378).
typedef struct WfPpStreamArgs WfPpStreamArgs;
struct WfPpStreamArgs
{
    const WfPpTok* in_toks;
    WfPpTok* out_toks;
    uint32_t* out_deferred_stk_cnt;
    uint32_t in_count;
    uint32_t out_cap;
    uint32_t counter; // pp_counter before the stream, given back for running it again
    bool allow_defer;
    bool eval_if;
};
struct WfPpTok
{
    uint8_t kind;
    uint8_t len;
    uint8_t flags;
    uint8_t hs_len;
    uint32_t data;
    uint32_t src_off;
    uint32_t hs_off;
};

typedef struct WfIncFrame WfIncFrame;
struct WfIncFrame
{
    uint32_t src_start;
    uint32_t src_end;
    uint32_t saved_pos;
    uint32_t line_off;
    int64_t line_num; // exact logical line; clamped only when __LINE__ is returned (#5527)
    uint32_t dir_idx;
    uint32_t file_path_off;
    uint32_t file_path_len;
    uint32_t virt_file_off;
    uint32_t virt_file_len;
    uint32_t quoted_file_off;
    uint32_t quoted_file_len;
    uint32_t quoted_file_virt_off;
    uint32_t quoted_file_virt_len;
    uint32_t quoted_fname_off;
    uint32_t quoted_fname_len;
    uint32_t quoted_fname_virt_off;
    uint32_t quoted_fname_virt_len;
    uint32_t ts_off;
    uint32_t ts_len;
    uint32_t include_level;
    uint32_t marker_depth;
    uint8_t marker_class; // 0 uses the include search, 1 a user line marker, 2 a system line marker
    uint32_t if_depth_base;
    int32_t hdr_idx;
    uint32_t cr_end; // its cur_cr_end while another file is read
};

// A continuation frame (#4961): an include frame with an empty range that stands for a header whose replay is part
// way through. Its next segment is replayed when the frame comes back to the top of the include stack.
typedef struct WfHdrCont WfHdrCont;
struct WfHdrCont
{
    uint32_t var_plus1; // 0: the frame at this depth is not a continuation; BUSTER_WF_CONT_COND: a conditional header's
    uint32_t next_ip;   // include points already performed
    int32_t hdr_idx;    // the header's own hdr_cache entry, for resuming it from source
    uint32_t if_base;   // pp_if_depth when the header's replay started
    uint32_t i64_base;  // where the variant's literals were copied
    uint32_t f64_base;
    bool seg_done;      // the segment before include point next_ip is replayed already
};

// The continuation of a conditional header (wf_cond_hdr_advance_cold): hdr_idx is its place in conds.
#define BUSTER_WF_CONT_COND UINT32_MAX

typedef struct WfHdrCacheEntry WfHdrCacheEntry;
struct WfHdrCacheEntry
{
    uint64_t dev;
    uint64_t ino;
    uint32_t src_start;
    uint32_t src_end;
    uint32_t path_off;
    uint32_t path_len;
    uint32_t req_off;
    uint32_t req_hash;
    uint16_t req_len;
    bool req_angled;
    bool pragma_once;
    bool guard_checked;
    // A system header for -MMD (#5301): found in a system directory, or entered from a system header, as clang decides.
    bool dep_sys;
    int16_t vfs_idx;
    uint32_t dir_idx;
    union
    {
        uint32_t guard_id;
        uint32_t guard_endif_pos;
    };
};
_Static_assert(sizeof(WfHdrCacheEntry) == 56u, "dep_sys fills a padding byte: the entry keeps its size");

// A file a depfile lists that the unit never entered (#5301): one `__has_include` found, or one skipped through the
// VFS because its guard was already defined. path_off is in the source arena, as hdr_cache's paths are.
typedef struct WfDepExtra WfDepExtra;
struct WfDepExtra
{
    uint32_t path_off;
    uint32_t path_len;
    uint8_t sys;    // a system header for -MMD
    uint8_t local;  // what of sys it holds itself (its directory), and the hdr_cache entry it was listed from (-1
    int16_t parent; // for none), whose sys it inherits: a recording makes sys relative to its includer (#5368)
};
_Static_assert(sizeof(WfDepExtra) == 12u, "a depfile entry stays 12 bytes");

// Allocated lazily from eng->slab only under dep_track (-MD/-MMD), shrinking WfEngine by ~151 KiB (#5349).
typedef struct WfDepBuf WfDepBuf;
struct WfDepBuf
{
    WfDepExtra extra[BUSTER_WF_MAX_DEP_EXTRA];
    uint32_t seen_off[BUSTER_WF_DEP_SEEN_SLOTS];
    uint32_t seen_gen[BUSTER_WF_DEP_SEEN_SLOTS];
    uint32_t seen_idx[BUSTER_WF_DEP_SEEN_SLOTS];
    bool local[BUSTER_WF_MAX_HDR_CACHE];
    int16_t parent[BUSTER_WF_MAX_HDR_CACHE];
};

typedef struct WfMacroSaved WfMacroSaved;
struct WfMacroSaved
{
    uint32_t ident_id;
    bool was_defined;
    bool was_macro;
    uint64_t def_hash;
    uint64_t raw_span;
    WfMacro saved;
};

// 32,768-token L2-resident SoA tile with precomputed Stage 3 structural bitmasks (O(1) tzcnt scans!).
#define BUSTER_WF_TILE_WORDS (BUSTER_WF_TILE_MAX / 64u)
#ifndef BUSTER_WF_INTERN_BLK
#define BUSTER_WF_INTERN_BLK 2048u
#endif
// wf_intern_tile's queues: the places of a block's tokens by their kind and length. A block has at most eng->intern_block tokens, fewer in a
// unit whose pages are of 4 KiB, and each queue begins behind the room that such a block needs in the one before it (wf_queue). So what
// a small unit writes is in three pages. The first queues are those that it writes to for every block.
typedef enum WfQueue
{
    WF_QUEUE_SHORT,  // names of at most 8 bytes
    WF_QUEUE_LENS,   // the lengths of those, a byte each, and in its second half those of the names in WF_QUEUE_MEDIUM
    WF_QUEUE_MEDIUM, // names of 9 to 24 bytes
    WF_QUEUE_DIGIT,  // numbers of one digit
    WF_QUEUE_REST,   // the other names and numbers, before they are sorted
    WF_QUEUE_CLASS,  // the classes of those, a byte each
    WF_QUEUE_KEYS,   // no queue: 64 names of 9 to 24 bytes, and where their sets are (wf_intern_t1m_batch)
    WF_QUEUE_KEYS_ROOM,
    WF_QUEUE_INT2,
    WF_QUEUE_INT3,
    WF_QUEUE_INT4P,
    WF_QUEUE_LONG, // names of more than 24 bytes, of two blocks
    WF_QUEUE_LONG_ROOM,
    WF_QUEUE_COUNT,
} WfQueue;
#define BUSTER_WF_INTERN_SMALL_BLK 512u
#define BUSTER_WF_INTERN_SLACK 128u // what a vector writes behind the last entry
typedef struct WfTileWork WfTileWork;
struct WfTileWork
{
    // The names of a group, their hashes and what else is made for a group at once.
    uint64_t group[64] __attribute__((aligned(64)));
    uint64_t short_keys[128] __attribute__((aligned(64))); // 64 names of at most 8 bytes, and where their sets are (wf_intern_t1s_batch)
    uint8_t queues[WF_QUEUE_COUNT * 2u * (BUSTER_WF_INTERN_BLK + BUSTER_WF_INTERN_SLACK)] __attribute__((aligned(64)));
    // What a batch of long names keeps.
    __m256i intern_m_key[128] __attribute__((aligned(64)));
    uint32_t intern_batch_off[128] __attribute__((aligned(64)));
    uint32_t intern_l2_hash[128] __attribute__((aligned(64)));
    uint8_t intern_l2_j[128] __attribute__((aligned(64)));
};

// What two stages need at different times shares its place, so that a small unit touches fewer pages. wf_intern_tile has emptied its
// queues before the tokens are expanded, and wf_structure_tile writes every word of the masks that it uses, with the one behind them.
typedef union WfTileBacking WfTileBacking;
union WfTileBacking
{
    WfTileWork queues;
    struct
    {
        uint64_t semis[BUSTER_WF_TILE_WORDS + 8u] __attribute__((aligned(64)));
        uint64_t ends[BUSTER_WF_TILE_WORDS + 8u] __attribute__((aligned(64)));
    };
};

// A unit that a process compiles alone starts with columns for few tokens, which stand in the page that its other tables have, and
// wf_tile_grow_cold makes them larger. The raw tokens' data has the place of const_stack at first. The lexer, the expansion and the
// scans of a vector each reach at most this far behind what a column has room for.
#define BUSTER_WF_TILE_SLACK 192u
#define BUSTER_WF_RAW_WINDOW 8192u
#define BUSTER_WF_RAW_SPACE (BUSTER_WF_RAW_WINDOW + BUSTER_WF_TILE_SLACK)

// The lazy tile's columns while few tokens are in it, as most held-back bodies and lists of parameters have few (wf_slice_cursor).
#define BUSTER_WF_SLICE_WINDOW 512u
#define BUSTER_WF_SLICE_ROOM (BUSTER_WF_SLICE_WINDOW - 128u) // where a slice in it can end
typedef struct WfTileSlices WfTileSlices;
struct WfTileSlices
{
    uint8_t kind[BUSTER_WF_SLICE_WINDOW] __attribute__((aligned(64)));
    uint8_t brace[BUSTER_WF_SLICE_WINDOW] __attribute__((aligned(64)));
    uint8_t paren[BUSTER_WF_SLICE_WINDOW] __attribute__((aligned(64)));
    uint32_t data[BUSTER_WF_SLICE_WINDOW] __attribute__((aligned(64)));
    uint64_t semis[BUSTER_WF_SLICE_WINDOW / 64u + 8u] __attribute__((aligned(64)));
    uint64_t ends[BUSTER_WF_SLICE_WINDOW / 64u + 8u] __attribute__((aligned(64)));
};

typedef struct WfTile WfTile;
struct WfTile
{
    uint32_t count;
    bool saw_char;
    bool saw_float;
    // What wf_parse_int_slow_ext left for wf_intern_tile to drop: 1 for the WF_TOK_OTHER tokens of a signed exponent, 2 for the
    // tokens behind a WF_TOK_NUMBER_HEAD, which wf_number_tails_cold marks first (#5913).
    uint8_t exp_hole;
    bool body_pragmas; // a pragma stands inside braces: set by wf_lower_tile (#6139)
    uint32_t dyn_line_count;
    uint8_t* kind;
    // Only the lexer, wf_intern_tile and the expansion read the lengths and the raw kinds. The scan of the structure ends their time: it
    // writes the depths of braces in the place of the ones and those of parentheses in that of the others.
    union
    {
        uint8_t* tok_len;
        uint8_t* brace_depth;
    };
    uint32_t* data;
    uint8_t* alt_kind;
    uint32_t* alt_data;
    union
    {
        uint8_t* buf1_kind;
        uint8_t* paren_depth;
    };
    uint32_t* buf1_data;
    uint64_t* semi_mask;
    uint64_t* top_end_mask;
    WfTileWork* work;
    uint32_t cap;     // how many tokens the columns have room for,
    uint32_t raw_cap; // and buf1_data
    uint32_t* base_data; // where data starts for each tile
    // Where the other columns are.
    uint8_t* tok_len_buf0;
    uint8_t* paren_buf0;
    uint8_t* kind_buf0;
    uint64_t* semi_buf0;
    uint64_t* end_buf0;
    WfTileBacking* backing;
    WfTileSlices* slices;
    // The tokens whose line is needed, in order, and where they stand in the source.
    uint32_t* dyn_line_idx;
    uint32_t* dyn_line_off;
};

#define BUSTER_WF_TILE_FULL (BUSTER_WF_TILE_MAX - BUSTER_WF_TILE_PAD)

// A tile with room for everything, in one piece. What few units touch comes last.
typedef struct WfTileMemory WfTileMemory;
struct WfTileMemory
{
    WfTile tile;
    WfTileSlices slices;
    WfTileBacking backing;
    uint8_t tok_len[BUSTER_WF_TILE_MAX + BUSTER_WF_TILE_PAD] __attribute__((aligned(64)));
    uint8_t paren[BUSTER_WF_TILE_MAX + BUSTER_WF_TILE_PAD] __attribute__((aligned(64)));
    uint8_t kind[BUSTER_WF_TILE_MAX + BUSTER_WF_TILE_PAD] __attribute__((aligned(64)));
    uint32_t data[BUSTER_WF_TILE_MAX + BUSTER_WF_TILE_PAD] __attribute__((aligned(64)));
    uint32_t dyn_line_idx[BUSTER_WF_MAX_DYN_LINE] __attribute__((aligned(64)));
    uint32_t dyn_line_off[BUSTER_WF_MAX_DYN_LINE] __attribute__((aligned(64)));
};

static inline void wf_tile_point(WfTile* tile, WfTileMemory* memory)
{
    tile->base_data = memory->data;
    tile->tok_len_buf0 = memory->tok_len;
    tile->paren_buf0 = memory->paren;
    tile->kind_buf0 = memory->kind;
    tile->semi_buf0 = memory->backing.semis;
    tile->end_buf0 = memory->backing.ends;
    tile->backing = &memory->backing;
    tile->slices = &memory->slices;
    tile->dyn_line_idx = memory->dyn_line_idx;
    tile->dyn_line_off = memory->dyn_line_off;
    tile->cap = BUSTER_WF_TILE_FULL;
    tile->raw_cap = BUSTER_WF_TILE_FULL;
}

static inline WfTile* wf_tile_of(WfTileMemory* memory)
{
    wf_tile_point(&memory->tile, memory);
    return &memory->tile;
}

typedef struct WfTimings WfTimings;
struct WfTimings
{
    uint64_t io_read_ns;
    uint64_t lex_ns;
    uint64_t intern_ns;
    uint64_t pp_ns;
    uint64_t struct_ns;
    uint64_t lower_ns;
    uint64_t encode_ns;
    uint64_t elf_write_ns;
    uint64_t total_tokens;
    uint64_t total_idents;
    uint64_t t0_hits;
    uint64_t l1_hits;
    uint64_t l2_hits;
    uint64_t total_mops;
    uint64_t total_text_bytes;
    uint64_t total_funcs;
};

// expr_sc_meta's entry of `&&` and `||`: the label that its branches go to, above it these, and from bit 32 on the place of the
// first branch in the micro-ops and the flush that place is from.
#define BUSTER_WF_SC_LABEL_MASK UINT32_C(0xffff)
#define BUSTER_WF_SC_BRANCHES (UINT64_C(1) << 16)  // an operand so far is no constant
#define BUSTER_WF_SC_DECIDED (UINT64_C(1) << 17)   // a constant operand decides the value: the ones behind it can't run (#6319)
#define BUSTER_WF_SC_OUTERMOST (UINT64_C(1) << 18) // and wf_dead_begin_cold began there
// That of a `?:` behind the `:` says whether the second operand is a null pointer constant.
#define BUSTER_WF_COND_NULL UINT64_C(0x20)
// That of a `?:` whose condition is known. Below bit 32 it is as any other's behind the `:`.
#define BUSTER_WF_COND_KNOWN (UINT64_C(1) << 63)
#define BUSTER_WF_COND_HOLDS (UINT64_C(1) << 62)
#define BUSTER_WF_COND_OUTERMOST (UINT64_C(1) << 61)

// The kinds of control frames, for a statement whose `}` or whose end does something. From 6 on, and 4, a `}` is left to cold
// code.
enum WfCtrlKind
{
    WF_CTRL_IF = 1,
    WF_CTRL_ELSE = 2,
    WF_CTRL_WHILE = 3,
    WF_CTRL_FOR = 4,
    WF_CTRL_BLOCK = 5,
    WF_CTRL_DO = 6,
    WF_CTRL_SWITCH = 7,
    WF_CTRL_KNOWN_IF = 8,    // the statement that an `if` whose condition is known to hold controls (#6319)
    WF_CTRL_LAST_ELSE = 9,   // an `else` after a statement whose end control doesn't get to
    WF_CTRL_ENDLESS = 10,    // a `while` whose condition is known to hold
};

// By kind, what a `break` and a `continue` leave.
#define BUSTER_WF_CTRL_LOOPS ((1u << WF_CTRL_WHILE) | (1u << WF_CTRL_FOR) | (1u << WF_CTRL_DO) | (1u << WF_CTRL_ENDLESS))
#define BUSTER_WF_CTRL_BREAKS (BUSTER_WF_CTRL_LOOPS | (1u << WF_CTRL_SWITCH))

// How many names of functions that only code that can't run names the engine has room for before it asks for more.
#define BUSTER_WF_DEAD_NAMES_FIRST 64u

// What leads out of a control frame's statement: to its end, by a `break` or a loop's condition, and to its next round.
#define BUSTER_WF_LEAVES_END 1u
#define BUSTER_WF_LEAVES_ROUND 2u

// A control frame's step_start holds the token index in bits [0:19] and the tag undo mark in bits [20:31].
#define BUSTER_WF_CTRL_STEP_BITS 20u
#define BUSTER_WF_CTRL_STEP_MASK ((UINT32_C(1) << BUSTER_WF_CTRL_STEP_BITS) - 1u)
#define BUSTER_WF_CTRL_TAG_SHIFT BUSTER_WF_CTRL_STEP_BITS
_Static_assert(BUSTER_WF_TILE_MAX <= (UINT32_C(1) << BUSTER_WF_CTRL_STEP_BITS), "control step token must fit");
_Static_assert(BUSTER_WF_MAX_TAG_UNDO <= UINT32_C(0xfff), "tag undo mark must fit in step_start high bits");

typedef struct WfCtrlFrame WfCtrlFrame;
struct WfCtrlFrame
{
    uint32_t step_start;
    uint32_t step_end;
    uint16_t lbl_head;
    uint16_t lbl_end;
    uint16_t undo_mark;
    uint8_t kind;
    uint8_t target_bdepth;
};
_Static_assert(sizeof(WfCtrlFrame) == 16u, "WfCtrlFrame must stay 16 bytes for 128-bit store");

static inline uint32_t wf_ctrl_step_start(const WfCtrlFrame* fr)
{
    return fr->step_start & BUSTER_WF_CTRL_STEP_MASK;
}

static inline uint32_t wf_ctrl_tag_mark(const WfCtrlFrame* fr)
{
    return fr->step_start >> BUSTER_WF_CTRL_TAG_SHIFT;
}
_Static_assert(BUSTER_WF_LABEL_OFF_CAP <= 65535u, "label_id must fit in uint16_t");

#define BUSTER_WF_MAX_GOTO_LABELS 512u
#define BUSTER_WF_MAX_LABEL_DATA_FIXUPS 1024u

// A statement expression being lowered: its block's tokens and the bytes pushed around it, which a jump out of it pops.
typedef struct WfStmtExprScope WfStmtExprScope;
struct WfStmtExprScope
{
    uint32_t start;
    uint32_t end;
    uint32_t push_bytes;
    uint32_t body_end; // of the text around it
    uint32_t ctrl_base; // first control frame owned by this statement expression (#6253)
    const WfStmtExprScope* outer;
};

// A subscript of a __builtin_offsetof that is not constant: its tokens and its element's size.
typedef struct WfOffsetofIndex WfOffsetofIndex;
struct WfOffsetofIndex
{
    uint32_t s;
    uint32_t e;
    uint32_t size;
};
#define BUSTER_WF_OFFSETOF_INDEXES 8u

typedef struct WfGotoLabel WfGotoLabel;
struct WfGotoLabel
{
    uint32_t ident_id;
    uint32_t label_id; // with BUSTER_WF_GOTO_LABEL_PLACED once a labeled statement places it
};
#define BUSTER_WF_GOTO_LABEL_PLACED UINT32_C(0x80000000)

typedef struct WfLabelDataFixup WfLabelDataFixup;
// A static initializer element that names labels (#5857), completed when its function's labels have offsets: the
// addend of the element's relocation for `&&a + add`, or the constant `&&a - &&b + add`, which has no relocation.
struct WfLabelDataFixup
{
    int64_t add;
    uint32_t data_off;
    uint32_t data_reloc_idx; // the relocation of an address, or UINT32_MAX for a difference
    uint16_t label_a;
    uint16_t label_b;
    uint8_t width;    // the element's bytes: 4 or 8
    bool is_unsigned; // a negative difference wraps
    bool is_tls;      // data_off is in .tdata and data_reloc_idx in its table
};
_Static_assert(sizeof(WfLabelDataFixup) == 24u, "WfLabelDataFixup must be 24 bytes");

// What a static initializer writes to: a section's bytes and its relocation table (#5850).
typedef struct WfInitSection WfInitSection;
struct WfInitSection
{
    uint8_t* sec;
    WfObjReloc* relocs;
    uint32_t used;
    uint32_t cap;
    uint32_t reloc_count;
    uint32_t reloc_cap;
    uint32_t reloc_max_off;
};

#define BUSTER_WF_MAX_SYM_ALIASES 256u
typedef struct WfSymAlias WfSymAlias;
struct WfSymAlias
{
    uint32_t alias_id;
    uint32_t target_id;
    uint8_t bind;
    uint8_t vis;
    // `ifunc("resolver")` (#5572): the alias is an STT_GNU_IFUNC symbol at the resolver's address.
    uint8_t is_ifunc;
    // A BUSTER_WF_ALIAS_* kind: what the alias was declared as (#5855).
    uint8_t kind;
};
#define BUSTER_WF_ALIAS_FUNC 0u
#define BUSTER_WF_ALIAS_OBJECT 1u
#define BUSTER_WF_ALIAS_TLS 2u

// Attributes that change linkage, layout or control flow (#5572).
// decl_link_attrs bits: which per-declaration attribute fields a declaration set.
#define BUSTER_WF_LINK_WEAK 0x01u
#define BUSTER_WF_LINK_VIS 0x02u
#define BUSTER_WF_LINK_CTOR 0x04u
#define BUSTER_WF_LINK_DTOR 0x08u
#define BUSTER_WF_LINK_SECTION 0x10u
#define BUSTER_WF_LINK_IFUNC 0x20u
// `noreturn` and `_Noreturn` (#6319), which change no linkage. A parameter's or a member's is not its function's.
#define BUSTER_WF_LINK_NORETURN 0x40u
// `always_inline` (#5830). It changes no linkage: wf_decl_inline_flag reads it as `inline` beside `static` alone.
#define BUSTER_WF_LINK_ALWAYS_INLINE 0x80u
// `target(...)` (#6793): changes per-function AVX / AVX-512F bare-vector return ABI.
#define BUSTER_WF_LINK_TARGET 0x100u
// `overloadable` and `unavailable` (#6927): Clang C function overloading and availability diagnostics.
#define BUSTER_WF_LINK_OVERLOADABLE 0x200u
#define BUSTER_WF_LINK_UNAVAILABLE 0x400u
#if BUSTER_WF_OPT
// What only the optimizer asks for: a function whose calls stay calls, a cold one, and one whose calls may return twice.
#define BUSTER_WF_LINK_NOINLINE 0x800u
#define BUSTER_WF_LINK_COLD 0x1000u
#define BUSTER_WF_LINK_RETURNS_TWICE 0x2000u
#define BUSTER_WF_LINK_SIDE_EFFECT_FREE 0x4000u // pure or const, for calls from _Foreach (#6126)
#endif
// Per-function target(...) AVX / AVX-512F state bits (#6793).
#define BUSTER_WF_TGT_AVX_ON 0x01u
#define BUSTER_WF_TGT_AVX512F_ON 0x02u
#define BUSTER_WF_TGT_AVX_OFF 0x04u
#define BUSTER_WF_TGT_AVX512F_OFF 0x08u
// decl_attr_vis for an explicit visibility("default"); hidden and protected keep their STV_* values.
#define BUSTER_WF_ATTR_VIS_DEFAULT 4u
// constructor/destructor without a priority: decl_*_prio and WfInitFn.prio hold the priority plus one.
#define BUSTER_WF_INIT_PRIO_NONE 65536u
#define BUSTER_WF_MAX_INIT_FNS 64u
#define BUSTER_WF_MAX_SEC_OBJS 256u
#define BUSTER_WF_MAX_CLEANUPS 512u // C17 5.2.4.1 has 511 identifiers in one block
// Declarations of one unit that gave a function `aligned` or raised its value (#5861).
#define BUSTER_WF_MAX_FN_ALIGNS 1024u

typedef struct WfInitFn WfInitFn;
struct WfInitFn
{
    uint32_t name_id;
    uint32_t prio;
    uint32_t is_fini;
};

// An object placed by `section("name")`: by_sym says whether id is its symbol (a static local) or its identifier.
typedef struct WfSecObj WfSecObj;
struct WfSecObj
{
    uint32_t id;
    uint32_t sec_id;
    uint32_t align;
    uint32_t by_sym;
};

// A variable with `cleanup(fn)`: its frame slot, the function, the brace depth of the block that declared it and the
// declaration's token.
typedef struct WfCleanup WfCleanup;
struct WfCleanup
{
    int32_t slot_off;
    uint32_t fn_id;
    uint16_t bdepth;
    uint16_t last_call; // stack height at the innermost cleanup function in this prefix, or 0
    uint32_t pos;
    uint32_t end; // of an array of variable length or cleanup variable in a `for`'s first clause: past the statement; else 0
    uint8_t align_log2; // nonzero for an indirect over-aligned local (#6098): slot_off is its slack top
};

// Per-function facts, built by lower_jumps.c. Only the names seen in this body have rows.
typedef struct WfJumpName WfJumpName;
struct WfJumpName
{
    uint32_t id;
    uint32_t first;
    uint32_t last;
    uint32_t address;
    uint32_t label; // first row of this name in targets, if defined
    uint32_t definitions;
    uint16_t cc_slot;
    uint16_t b1_slot;
    uint8_t placed; // which reading of this body placed the label
#if BUSTER_WF_OPT
    uint32_t whole;
#endif
};

typedef struct WfJumpNames WfJumpNames;
struct WfJumpNames
{
    uint32_t slot[BUSTER_WF_MAX_IDENTS];
    WfJumpName rows[BUSTER_WF_MAX_IDENTS];
};

// Labels in token order, and a range tree over them. For n labels, positions use [0,n) and the tree uses
// [1,2n) with leaves [n,2n). Even on invalid input each leaf costs two tokens (the name and the colon).
// The first and last direct origins suffice. A label with no jump gets first UINT32_MAX and last zero.
typedef struct WfJumpTarget WfJumpTarget;
struct WfJumpTarget
{
    uint32_t pos;
    uint32_t first;
    uint32_t last;
};

// The end of the enclosing block, the next case not hidden by a switch and, for an opening
// delimiter, for or switch, the token past the group or statement. The reverse walk also links
// the semicolon of a for clause to the closing parenthesis and that parenthesis to its for.
typedef struct WfJumpScope WfJumpScope;
struct WfJumpScope
{
    uint32_t end;
    uint32_t next_case;
    uint32_t past;
    union
    {
        uint32_t close;
        uint32_t loop;
        uint32_t peak; // pending ifs and dos in a cached for or switch
        uint32_t computed; // at a list's opening brace, the next indirect jump
    };
};

// Only a jump back to a label in this statement expression can see one of its objects again.
typedef struct WfJumpExpr WfJumpExpr;
struct WfJumpExpr
{
    uint32_t end;
    uint32_t back;
    bool placed;
};

// The scope that wf_scope_of_token_cold found for a token of a body, whose neighbours in one declaration have the same one. At 0 nothing is known.
typedef struct WfScopeNote WfScopeNote;
struct WfScopeNote
{
    uint32_t at;
    uint64_t scope;
};

typedef struct WfJumpFacts WfJumpFacts;
struct WfJumpFacts
{
    uint32_t start;
    uint32_t end;
    bool current;
    uint8_t reading;
    WfJumpNames* names;
    WfJumpName unavailable;
    uint32_t used;
    uint32_t back;
    uint32_t computed;
    uint32_t first;
    uint32_t last;
    bool placed;
    bool origins;
    bool cases;
    bool labeled;
    bool tree;
    bool scoped;
    uint32_t count;
    uint32_t first_addressed;
    uint32_t last_addressed;
    WfJumpTarget* targets;
    WfJumpScope* scopes;
    WfJumpExpr expr;
    const uint8_t* text; // the body's kinds, which the two notes are about: for names declared again, and for where they were declared before
    WfScopeNote scope_notes[2];
    uint32_t scope_steps; // of the walks to a scope's start, for wf_test_type_work
    uint32_t stmt_steps; // of the walks to a statement's end, and of the reader of statements that nobody evaluates, for the same
#if BUSTER_WF_OPT
    const uint8_t* stored;
    uint64_t* repeat; // bit t - 1 marks a token that B1's stack allocator could revisit
    bool repeats_known;
#endif
};

typedef struct WfSwitchCase WfSwitchCase;
struct WfSwitchCase
{
    int64_t val;
    int64_t hi;
    uint32_t label_id;
};

typedef struct WfSwitchCaseHi WfSwitchCaseHi;
struct WfSwitchCaseHi
{
    int64_t val_hi;
    int64_t hi_hi;
};

typedef struct WfSwitchFrame WfSwitchFrame;
struct WfSwitchFrame
{
    uint32_t case_start;
    uint32_t dispatch_lbl;
    uint32_t default_lbl;
    uint32_t end_lbl;
    int32_t sw_slot;
    uint32_t cond_ty;
};

// The rest of an open switch's frame (#6319). pad0 is no padding, which clang
// clears with overlapping loads and stores that wait for each other.
typedef struct WfSwitchKnown WfSwitchKnown;
struct WfSwitchKnown
{
    int64_t value; // the controlling expression's, if it is KNOWN
    uint32_t body; // the first token of the statement
    bool known;
    bool placed;   // the statement has the label that the known value chooses
    uint16_t pad0;
};
_Static_assert(sizeof(WfSwitchKnown) == 16u, "no padding");

#define BUSTER_WF_FIELD_CODE_SHIFT 16u
typedef struct WfStructField WfStructField;
struct WfStructField
{
    uint32_t field_id;
    uint32_t byte_off;
    uint32_t field_type;
    uint32_t next_field;
    // Bits [0:5]=bit_off, [6]=BUSTER_WF_FIELD_ENDS_MEMBER, [7]=BUSTER_WF_FIELD_IN_TWO_UNIONS, [8:15]=bit_width, [16:30]=the code of the
    // field's type, [31]=BUSTER_WF_FIELD_IN_UNION. A field that isn't a bit-field has the other BUSTER_WF_FIELD_* in the first six.
    uint32_t bf_meta;
};
// It is a member of a union, or in an anonymous record that is one, at any depth: a union holds one value.
#define BUSTER_WF_FIELD_IN_UNION UINT32_C(0x80000000)
// That union is inside another one.
#define BUSTER_WF_FIELD_IN_TWO_UNIONS 0x80u
// The next field starts another member of a union that it is in.
#define BUSTER_WF_FIELD_ENDS_MEMBER 0x40u

// The code of the field's type.
static inline uint32_t wf_field_code(const WfStructField* f)
{
    return f->bf_meta >> BUSTER_WF_FIELD_CODE_SHIFT & 0x7fffu;
}

static inline uint32_t wf_field_bit_off(const WfStructField* f)
{
    return f->bf_meta & 0x3fu;
}

static inline bool wf_field_in_union(const WfStructField* f)
{
    return (f->bf_meta & BUSTER_WF_FIELD_IN_UNION) != 0u;
}

// What the declaration of a member that isn't a bit-field says of its alignment, for _Alignof (#6063).
#define BUSTER_WF_FIELD_ALIGN 0x0fu   // the wf_align_code that it asked for
#define BUSTER_WF_FIELD_PACKED 0x10u  // it or its record is packed
#define BUSTER_WF_FIELD_ALIGNED 0x20u // the code above is the member's whole answer, by the anonymous record that it came from

typedef struct WfArrayInfo WfArrayInfo;
struct WfArrayInfo
{
    uint32_t total_bytes;
    uint32_t elem_stride; // array stride or function-type signature index
    uint32_t elem_type;   // array element type or function-type return type
    uint32_t elem_count;  // array element count, BUSTER_WF_FN_TYPE_MARK or a variable length (wf_count_varies)
};
#define BUSTER_WF_ARRAY_SLOTS 4096u // of arr_ht
// `int [0]`, whose size is known, as no `int []`'s is. Both have the count 0 in arr_info, and each has a number of its own.
#define BUSTER_WF_ARRAY_NONE 0x8000u
// Half-precision containment kind stored in arr_ht_slots[aid][13:12]: 0 = none, 1 = _Float16, 2 = __bf16 (#6028).
#define BUSTER_WF_ARRAY_HF_SHIFT 12u
#define BUSTER_WF_ARRAY_HF_MASK UINT16_C(0x3000)
#define BUSTER_WF_FN_TYPE_MARK UINT32_C(0x80000000)
#define BUSTER_WF_FN_NO_PROTOTYPE 1u // total_bytes of a function type that `int ()` declares; 0 for `int (void)`'s and any other

// The element count of an array type whose size is known only at run time (#5560). The rest of the bits are the distance
// below rbp of the frame slot that holds the array's size in bytes, or 1 while no code computes it: in a prototype, in an
// operand that is not evaluated and in a parameter list that waits for its function's entry. total_bytes is 0, and so is
// the elem_stride of an array of such arrays. As one of a declarator's dimensions, the slot holds the number of elements.
#define BUSTER_WF_VLA_UNKNOWN (BUSTER_WF_FN_TYPE_MARK | 1u)

static inline bool wf_count_varies(uint32_t count)
{
    return count > BUSTER_WF_FN_TYPE_MARK;
}

static inline uint32_t wf_count_of_slot(int32_t slot)
{
    return BUSTER_WF_FN_TYPE_MARK | (0u - (uint32_t)slot);
}

// The count of a declarator that says `[0]`, which GNU C has. An array type has the count 0 then, and a row.
#define BUSTER_WF_COUNT_NONE BUSTER_WF_FN_TYPE_MARK

// The slot of a variable count, or 0 for BUSTER_WF_VLA_UNKNOWN.
static inline int32_t wf_count_slot(uint32_t count)
{
    return count == BUSTER_WF_VLA_UNKNOWN ? 0 : (int32_t)(0u - (count & ~BUSTER_WF_FN_TYPE_MARK));
}

// How a type name, a declarator or its specifiers are read ("Evaluated, or only read" in docs/c-types-and-constants.md):
// for their type alone, with a variable size left at BUSTER_WF_VLA_UNKNOWN, or where the program reaches them, with the code
// that computes their sizes. It keeps the registers in live. In a parameter list any size may be variable, and may have a name that
// isn't declared, as the parameters before it are not bound until the function's entry. An object that has to have a fixed size
// takes one that is no constant expression's (C3). Evaluated code is the business of the walk's other emitters (C4).
typedef enum WfWalkMode
{
    WF_WALK_TYPE,
    WF_WALK_SIZES,
    WF_WALK_AGAIN, // for the type, with the code for what `__typeof__` evaluates once more for each further declarator of a list
} WfWalkMode;

typedef struct WfWalk WfWalk;
struct WfWalk
{
    WfWalkMode mode : 8;
    bool in_list;
    bool fixed; // the object declared has static storage or linkage
    uint32_t live;
};

static inline WfWalk wf_walk_type(void)
{
    return (WfWalk){ .mode = WF_WALK_TYPE };
}

static inline WfWalk wf_walk_sizes(uint32_t live)
{
    return (WfWalk){ .mode = WF_WALK_SIZES, .live = live };
}

// Bits [12:31] of a function's flags are one more than the offset in the lazy token store of its parameter list and the
// `)` behind it, if the function's entry has sizes in it to compute (C17 6.9.1p10).
#define BUSTER_WF_FN_VM_LIST_SHIFT 12u

#define BUSTER_WF_MAX_FN_SIGS 16384u
#define BUSTER_WF_SIG_INLINE_PARAMS 8u
_Static_assert(BUSTER_WF_MAX_FN_SIGS < 0x8000u, "plain function signature marker must exceed every fn_sigs index");
#define BUSTER_WF_PLAIN_SIG_MAX_PARAMS 64u // its binding has six bits for them; a longer list has a signature
_Static_assert(BUSTER_WF_MAX_PARAMS % 64u == 0u && BUSTER_WF_MAX_PARAMS < 256u,
               "WfParamMask has whole words, and a signature, a function's flags and a call's leaves have a byte for the count");
#define BUSTER_WF_FN_SIG_EXT_CAP 65536u
// Frames of the macro expander: one per macro invocation whose arguments are being prescanned, so the depth of
// nested invocations in arguments (#5378). The first are on the stack; deeper nesting runs the expansion again on an
// engine mapping. Long before its cap, nesting fills the expander's scratch (each pending level keeps its argument,
// about 2 * d * d tokens at depth d), which fails with a diagnostic.
#define BUSTER_WF_PP_EXP_FRAMES_LOCAL 16u
#define BUSTER_WF_PP_STREAM_FEW 512u // the tokens that the expander's own stack has room for, in each of its two buffers
#define BUSTER_WF_PP_EXP_FRAMES_CAP 4096u
#define BUSTER_WF_SIG_PLAN_MAX_PARAMS 13u
#define BUSTER_WF_SIG_META_VARIADIC UINT8_C(0x01)
#define BUSTER_WF_SIG_META_PLAN_MASK UINT8_C(0x06)
#define BUSTER_WF_SIG_META_PLAN_OK UINT8_C(0x02)
#define BUSTER_WF_SIG_META_PLAN_BAD UINT8_C(0x04)
#define BUSTER_WF_SIG_META_NFP_SHIFT 3u
#define BUSTER_WF_SIG_META_HALF_FLOAT UINT8_C(0x80) // a parameter is or has a half float
// Of a function without a prototype whose old-style definition was read: param_words has how many parameters that has, and
// then their words as an argument passes them, or, for BUSTER_WF_SIG_INLINE_PARAMS and more, where those stand in fn_sig_ext_words.
// It's the half floats' bit: only a signature with parameters has that one, and only one without has this (wf_fn_sig_is_old_style).
#define BUSTER_WF_SIG_META_OLD_STYLE BUSTER_WF_SIG_META_HALF_FLOAT
#define BUSTER_WF_NO_SIG_ROOM "function signature overflow allocation failed"

typedef struct WfFnSig WfFnSig;
struct WfFnSig
{
    uint32_t param_words[BUSTER_WF_SIG_INLINE_PARAMS]; // wf_param_word's
    uint16_t plan_arg[BUSTER_WF_SIG_PLAN_MAX_PARAMS];
    uint16_t ret_plan;
    uint16_t ext_off;
    uint8_t nparams;
    uint8_t abi_meta;
};
_Static_assert(sizeof(WfFnSig) == 64u, "WfFnSig must occupy one 64 B cache line");

static inline __attribute__((always_inline)) bool wf_fn_sig_is_variadic(const WfFnSig* sig)
{
    return (sig->abi_meta & BUSTER_WF_SIG_META_VARIADIC) != 0u;
}

static inline bool wf_fn_sig_is_old_style(const WfFnSig* sig)
{
    return sig->nparams == 0u && (sig->abi_meta & BUSTER_WF_SIG_META_OLD_STYLE) != 0u;
}

// The elements that the GNU ranges of one designator name, `[0 ... 3].x[1 ... 2] =`: the walk initializes the last one, where
// it also goes on, and the others are copies of it. cnt[i] elements, stride[i] bytes apart, for each range.
#define BUSTER_WF_INIT_RANGES 3u
#define BUSTER_WF_INIT_REPS 256u
typedef struct WfInitRep WfInitRep;
struct WfInitRep
{
    uint32_t cnt[BUSTER_WF_INIT_RANGES];
    uint32_t stride[BUSTER_WF_INIT_RANGES];
    uint32_t n;
    bool stale; // some of the others may have been initialized before
    uint32_t relocs; // the element's own relocations and notes come after the first ones, as in a frame
    uint32_t notes;
};

// An aggregate whose members the walk through an initializer is giving values (wf_init_next), or a scalar in braces of its own, as an
// array of one element. An earlier value for the same subobject is replaced whole (C17 6.7.9p19), so a frame knows which of its bytes
// had one: seen_lo to seen_hi before its last designator, and from run_lo to where it is now since then. Offsets are from base_off, and
// seen_hi is 0 when there are none.
#define BUSTER_WF_INIT_BEHIND UINT32_MAX
typedef struct WfInitFrame WfInitFrame;
struct WfInitFrame
{
    uint32_t ty;
    int32_t base_off;
    uint32_t cur_fi; // the next member, 0 behind the last one, or BUSTER_WF_INIT_BEHIND: the one behind last_fi, not looked up yet
    uint32_t idx;
    uint32_t count;
    uint32_t stride;
    uint32_t elem_ty;
    uint32_t seen_lo;
    uint32_t seen_hi;
    uint32_t run_lo;
    uint32_t run_hi; // where the member last_fi ends, with BUSTER_WF_INIT_BEHIND
    uint32_t last_fi; // the field that its last designator named
    uint8_t trailing_rparen;
    bool is_struct;
    bool is_array;
    bool has_brace;
    bool each; // the elements of its range had values before, and what gets none keeps its own: each value goes to all of them
    uint32_t rep; // the elements to copy this one to when it ends, or with `each` its values: eng->init_reps[rep - 1], or none when 0
    // What it holds came after the first `relocs` relocations of its section and the first `notes` notes, so that taking a
    // value back looks at no others: a table that replaces a value in each element takes linear time.
    uint32_t relocs;
    uint32_t notes;
};

// A designator named field fi in the struct sid that lies at base: the last one in a union says which member has the
// union's value (wf_init_union_switch_cold). Only structs with overlapping fields are noted.
// They are kept for as long as the initializer is read: a table of 2^22, mapped at the first note, that fails the compile
// when it is full. The notes about the same 64 bytes, and those a multiple of 4 MiB away, are a list, the last one first,
// so that a new value for some bytes finds what was noted about them (#6254).
#define BUSTER_WF_INIT_NOTES (UINT32_C(1) << 22)
#define BUSTER_WF_INIT_NOTE_BLOCK 64u
#define BUSTER_WF_INIT_NOTE_HEADS 65536u
typedef struct WfInitNotes WfInitNotes;
struct WfInitNotes
{
    uint32_t heads[BUSTER_WF_INIT_NOTE_HEADS]; // each list's last one, from 1 on, or 0
    WfInitNote at[BUSTER_WF_INIT_NOTES];
};

// What the walk through an initializer reads its values for.
typedef enum WfInitUse
{
    WF_INIT_COUNT, // to know how many elements they give an array without a size
    WF_INIT_STATIC, // bytes and relocations in the image of .data or .tdata
    WF_INIT_AUTO, // stores into a slot of the function's frame, whose bytes are 0
    WF_INIT_IR, // the same in buster-opt's IR (WfB1Init)
    WF_INIT_TYPES, // to check them, for an object that nobody makes
} WfInitUse;

// One initializer being read by wf_init_next. Its frames are eng->init_stack->frames from `first` up to eng->init_frame_top, where a
// walk that starts inside this one begins.
#define BUSTER_WF_INIT_NOTHING_LEFT UINT32_MAX
typedef struct WfInitWalk WfInitWalk;
struct WfInitWalk
{
    uint32_t first;
    uint32_t reps; // init_rep_count where it began
    uint32_t ty; // the object's type
    int32_t base; // and where it starts
    uint32_t end; // how far a static object's values reach from there
    uint32_t most; // the elements of an array that its values have reached, up to its last designator and at its end: those can have no bytes
    uint32_t raw_at; // the rest of a run of packed bytes, in eng->raw_byte_buf
    uint32_t raw_left;
    union
    {
        uint32_t relocs;   // data_reloc_from for a static object's value, while a compound literal in it is initialized
        uint32_t declared; // of a count: the first token whose tags and enumerators it hasn't declared (wf_declare_ahead_cold)
    };
    uint32_t left_at; // the value in this tile for which an element of an array without a size was opened last, or none (wf_init_elide_cold)
    uint8_t use; // WfInitUse
    bool fresh; // nothing has been read: the next value is the object's own
    bool open; // the object is a static array without a size, whose bytes are cleared when a value first reaches them
};

// What wf_init_next has found.
typedef enum WfInitKind
{
    WF_INIT_VALUE, // the expression at s, for a scalar or for a structure or vector as a whole; e is its end or 0
    WF_INIT_TEXT, // the pieces [s, e) of a string literal, for an array of characters
    WF_INIT_BYTES, // `count` integers of a run of packed bytes, for scalars side by side
} WfInitKind;

typedef struct WfInitItem WfInitItem;
struct WfInitItem
{
    WfInitRep rep; // in a range `off` is its last element, and these are the others
    int32_t off;
    uint32_t ty;
    uint32_t s;
    uint32_t e;
    uint32_t count;
    const uint8_t* bytes;
    uint8_t kind; // WfInitKind
    bool stale; // the subobject may have had a value before
    bool named; // by a designator
    bool whole; // the object itself
};

typedef enum WfStreamState
{
    WF_STREAM_NONE = 0u,
    WF_STREAM_INIT,
    WF_STREAM_AFTER,
    WF_STREAM_NEXT,
} WfStreamState;

typedef struct WfStreamInit WfStreamInit;
struct WfStreamInit
{
    bool active;
    uint8_t state; // WfStreamState
    bool unsized_brace;
    bool known; // an earlier declaration has bound cur_name
    uint8_t sbind;
    uint32_t cur_name;
    uint32_t gty;
    WfType element;
    WfType spec; // base type from the declaration's specifiers, kept across declarators (#6458)
    uint32_t decl_flags;
    uint32_t spec_req_align;
    uint32_t spec_alignas;
    uint32_t spec_words;
    uint32_t spec_attr_align;
    uint32_t spec_alias;
    uint32_t spec_section_id;
    uint32_t spec_ctor_prio;
    uint32_t spec_dtor_prio;
    uint32_t spec_ifunc_id;
    uint16_t spec_link_attrs;
    uint16_t spec_target_idx;
    uint8_t spec_attr_vis;
    uint8_t spec_target_bits;
    bool spec_is_weak;
    bool spec_is_inline;
    bool spec_is_gnu_inline;
    bool spec_keep_fn;
    uint32_t min_sz;
    uint32_t first_reloc; // data_reloc_count at the initializer's start
    uint32_t home; // where the object belongs when it is built apart
    uint32_t lit_align; // strongest alignment of any compound literal placed for this object
    bool apart; // built in .data's free bytes, away from the literals it names (wf_stream_init_part_cold)
    WfInitWalk walk; // its frames stay on eng->init_stack from tile to tile
};

// A compound literal of a constant expression, `(T){...}`, reserved in .data at `aoff` and waiting for its own initializer
// (wf_eval_global_scalar_cold). When that has run, wf_end_global_lit_cold says where it ends, and the expression is read again (#5443).
typedef struct WfGlobalLit WfGlobalLit;
struct WfGlobalLit
{
    uint32_t aoff;
    uint32_t cty;
    uint32_t number;          // in const_lits
    uint32_t outer_reloc_max; // data_reloc_max_off of the object that names it, put back when the literal ends
    bool in_tls; // the object that names it is in .tdata
};

// One static initializer in progress on wf_init_global_run_cold's stack (#5443): the declaration's own, or a compound
// literal one of its values named. A literal's initializer runs to its end before that value goes on, so the literals
// take their .data and relocations in the order of a depth-first walk.
typedef enum WfGInitState
{
    WF_GINIT_START, // nothing read yet
    WF_GINIT_ITEMS, // between two values
    WF_GINIT_VALUE, // in the value `item`, one of whose literals has just been initialized
} WfGInitState;

typedef struct WfGInitLevel WfGInitLevel;
struct WfGInitLevel
{
    WfInitWalk walk;
    WfInitItem item;
    WfGlobalLit lit;
    uint32_t lits; // the first of const_lits that belongs to `item`
    // Where the level started, so that wf_ginit_restart_cold can read it again: its first token and what the sections
    // and tables held. reserved_end is where the bytes set aside for the object end, and the literals it names start.
    uint32_t start_p;
    uint32_t reserved_end;
    uint32_t start_rodata;
    uint32_t start_relocs;
    uint32_t start_reloc_max;
    uint32_t start_labels;
    uint32_t lit_align; // strongest alignment of any compound literal placed for this level
    uint8_t state;
    bool started; // the start above is recorded: not a stream's
    bool restarted;
    bool overlaid;            // a literal was placed on bytes of it that had no room reserved, which its end takes back
};

// Each literal opens a parenthesis, so the tile's nesting cap (#5373) bounds a declaration's levels to about 256; a
// local static's initializer can start inside another's (a type name that flushes the queued functions), hence the room.
#define BUSTER_WF_GINIT_MAX_LEVELS 1024u

// The aggregates that all initializers in progress may have open at once: braces nest up to 255 deep, and types whose braces are left out
// as deep as the program defines them.
#define BUSTER_WF_INIT_FRAMES 4096u
// A statement or block that is open while statements are read that nobody evaluates (compiler/lower_unread.c).
enum
{
    WF_UNREAD_BLOCK, // `{`, which only its `}` ends
    WF_UNREAD_THEN,  // an `if`'s first statement, behind which an `else` can stand
    WF_UNREAD_TAIL,  // what `else`, `while`, `for` or `switch` control: both end together
    WF_UNREAD_DO,    // a `do`'s, behind which its `while` stands
};

#define BUSTER_WF_UNREAD_FRAMES 4096u
typedef struct WfUnreadFrame WfUnreadFrame;
struct WfUnreadFrame
{
    uint32_t kind;
    uint32_t binds; // the names in front of it, as WfNames has them
    uint32_t tags;
    uint32_t inner_binds; // and in front of the statement that it controls
    uint32_t inner_tags;
};

typedef struct WfInitStack WfInitStack;
struct WfInitStack
{
    WfGInitLevel levels[BUSTER_WF_GINIT_MAX_LEVELS];
    WfInitFrame frames[BUSTER_WF_INIT_FRAMES];
};

// Flat engine-resident expression stacks (eliminates 768 B per-call frames and shrinks L1D working set!).
#define BUSTER_WF_EXPR_STACK_CAP 512u
#define BUSTER_WF_CAST_STACK_CAP 128u

typedef struct WfPhase2State WfPhase2State;
struct WfPhase2State
{
    uint32_t start_count;
    uint32_t src_base;
    uint32_t count;
    uint32_t out_n;
    uint32_t dl_cursor;
    uint32_t last_soff;
    uint32_t defer_stk_cnt;
    uint32_t defer_raw_pos;
    uint32_t half;
    uint32_t seg_cap;
    uint32_t saved_cap;
    uint32_t out_cap; // of the tile, 0 once the output has spilled
    const uint8_t* src_k;
    const uint32_t* src_d;
    WfPpTok* seg_in;
    WfPpTok* exp_out;
    uint8_t* out_k;
    uint32_t* out_d;
    bool is_eof;
    bool defer_raw;
    bool inited;
};

typedef struct WfFnJob WfFnJob;
struct WfFnJob
{
    uint32_t name_id;
    uint32_t ret_ty;
    uint32_t fn_flags;
    uint32_t body_start;
    uint32_t body_end;
    uint32_t p_off;
    uint8_t nparams;
    uint8_t is_variadic;
    uint8_t is_weak;
    uint8_t is_extension : 1; // Pedantic suppression at the declaration (#6493).
    uint8_t keep : 1; // `used`, `constructor` or `destructor`: lowered where it stands in a unity unit too
    uint32_t tags_known; // WfEngine's
    uint32_t protos_known; // WfEngine's (#6732)
    uint32_t places_known; // WfEngine's
    WfParamMask kr_promoted_mask; // an old-style definition's float parameters that arrive as double, and _Bool ones that arrive as int
};

// A name that the file declared while a function's body waited to be read. The first FNS of the queued functions and the first HELD of the held-back ones stand in front of it and
// don't see it (C17 6.2.1p7).
typedef struct WfLateName WfLateName;
struct WfLateName
{
    WfBind bind; // what it is, while a body that doesn't see it is read
    uint32_t proto;  // its number in fn_proto_idx, as BIND
};
#define BUSTER_WF_LATE_FNS_BITS 10u
_Static_assert(BUSTER_WF_MAX_QFN < 1u << BUSTER_WF_LATE_FNS_BITS, "the number of queued functions fits");

#define BUSTER_WF_ATTR_MEMOS 32u
#define BUSTER_WF_TAIL_MEMOS 64u

// An `__attribute__((...))` of up to 32 tokens and what it does to a file-scope function or typedef (#5928).
typedef struct WfAttrMemo WfAttrMemo;
struct WfAttrMemo
{
    uint32_t data[32] __attribute__((aligned(64)));
    uint8_t kind[32];
    uint32_t kind_mask; // the list's tokens
    uint32_t data_mask; // the ones a value belongs to
    uint32_t gen;
    uint8_t len;
    uint8_t effect; // WF_AMEMO_*
    uint8_t vis;
    uint8_t per_unit; // 1 for a list with a value of this unit alone: which of attr_memo_gen gen is about
    uint8_t target_bits;
    uint16_t target_idx;
};

#define BUSTER_WF_PHRASE_MEMOS 256u

// What a phrase declares.
enum WfPhraseUse
{
    WF_PHRASE_OTHER = 0u,
    WF_PHRASE_FUNCTION = 1u,
    WF_PHRASE_TYPEDEF = 2u,
    WF_PHRASE_OBJECT = 3u, // an `extern` one
};

// The tokens of a declaration up to its first `(` or its `;`, such as `extern const char * f (` or `typedef size_t n ;`,
// and what they say of its name (#5928). Positions count from that last token.
// A C library's headers have some 400 of them.
typedef struct WfPhraseMemo WfPhraseMemo;
struct WfPhraseMemo
{
    uint64_t kinds;       // up to eight token kinds, 0 behind them
    uint64_t first_bind;  // what is bound to the first name among or behind them
    uint64_t bind[2];     // the binding of a function or typedef; the second is for a function without parameters
    uint32_t ty;          // the type, or a function's return type
    uint32_t around;      // the last token and the three behind it, where around_mask is set, must be these
    uint32_t around_mask;
    uint32_t name_at;     // the declared name
    uint32_t fn_mask;     // all ones for a function
    uint16_t kept[2];     // all ones if the function waits for its parameters to be read, by bind's index
    uint16_t first_ex;    // ident_ty_extra of the first name
    uint16_t code;        // the declared name's
    uint8_t params_at;    // a function's first parameter token
    uint8_t use;          // WF_PHRASE_*
} __attribute__((aligned(64)));

#define BUSTER_WF_INL_PREFIXES 64u

// A `static inline` prefix cached within a single wf_fs_phrase_run call (#6506).
typedef struct WfFsInlPrefix WfFsInlPrefix;
struct WfFsInlPrefix
{
    uint64_t bind[2];
    uint32_t gen;
    uint32_t ref_p;
    uint32_t kind_mask;
    uint32_t data_mask;
    uint32_t ty;
    uint16_t kept1;
    uint16_t code;
    uint16_t target_idx;
    uint8_t plen;
    uint8_t made_inline;
    uint8_t target_bits;
};

// 128-bit x86-64 target feature set and parsed __attribute__((target(...))) spec (#6252).
typedef struct WfTargetMask WfTargetMask;
struct WfTargetMask
{
    uint64_t lo;
    uint64_t hi;
};

typedef struct WfTargetSpec WfTargetSpec;
struct WfTargetSpec
{
    WfTargetMask on;
    WfTargetMask off;
    WfTargetMask explicit_on;
    uint8_t vec_bits;
};

// Per-instruction .eh_frame events (#6568, M5 of #6180): populated only for functions that differ from the ordinary
// single-trailing-`leave; ret` frame (realigned frames, -O0 rbx borrows, and -O2 mid/multi/no-ret or borrowed regs).
enum WfEhEvKind
{
    WF_EH_EV_NONE = 0,
    WF_EH_EV_REG_AT_RSP = 1,  // DW_CFA_expression reg, [DW_OP_breg7 0]
    WF_EH_EV_REG_IN_REG = 2,  // DW_CFA_register reg, src_reg
    WF_EH_EV_REG_RESTORE = 3, // DW_CFA_restore reg
    WF_EH_EV_RET_MID = 4,     // -O2 ret followed by more bytes: remember_state + ret CFI; +1: restore_state
    WF_EH_EV_RET_END = 5,     // -O2 ret at fn_end - 1: ret CFI
    WF_EH_EV_NO_END_RET = 6,  // -O2 function without trailing `leave; ret` at fn_end - 1
};

typedef struct WfEhEvent WfEhEvent;
struct WfEhEvent
{
    uint32_t text_off;
    uint8_t kind;
    uint8_t reg;
    uint8_t src_reg;
    uint8_t pad;
};

typedef struct WfEhPending WfEhPending;
struct WfEhPending
{
    uint32_t label_id;
    uint8_t kind;
    uint8_t reg;
    uint8_t src_reg;
    uint8_t pad;
};

// How far the object goes: its sections, their alignments, its symbols and its relocations. wf_obj_rewind takes it back there.
typedef struct WfObjMark WfObjMark;
struct WfObjMark
{
    uint32_t text_used;
    uint32_t rodata_used;
    uint32_t data_used;
    uint32_t bss_used;
    uint32_t tdata_used;
    uint32_t tbss_used;
    uint32_t text_align;
    uint32_t rodata_align;
    uint32_t data_align;
    uint32_t bss_align;
    uint32_t tdata_align;
    uint32_t tbss_align;
    uint32_t reloc_count;
    uint32_t data_reloc_count;
    uint32_t data_reloc_max_off;
    uint32_t other_used;
    uint32_t other_reloc_count;
    uint32_t other_reloc_max_off;
    uint32_t sym_count;
    uint32_t local_sym_count;
    uint32_t tls_reloc_count;
    uint32_t sec_obj_count;
    uint32_t realign_fn_count;
    uint32_t eh_event_count;
    uint16_t raw_reloc_count;
};

// Where code that can't run begins (compiler/lower_dead_code.c, #6319).
typedef struct WfDeadMark WfDeadMark;
struct WfDeadMark
{
    WfObjMark obj;
    uint64_t last_mop;       // the micro-op before it
    uint32_t mop_count;
    uint32_t flush_gen;
    uint32_t label;          // of its first byte, for when a flush encodes some of it
    uint32_t label_data_fixup_count;
    uint32_t eh_pending_count;
    int32_t fn_next_slot;
    uint32_t fn_local_align;
    uint8_t fn_peak_callee;
};

// Static-initializer string-literal storage reuse pool (#6591): deduplicates identical decoded string literals
// (same element width, full byte length including embedded NULs and terminator, and decoded bytes) in .rodata.
// Small units (< 64 literals and < 2 KiB .rodata) stay in deferred mode (append-only raw_off/raw_lw log, zero
// hashing/probing/slab faults) and lazily backfill into the slab Swiss table upon reaching the threshold.
#define BUSTER_WF_RO_STR_DEFER 64u
#define BUSTER_WF_RO_STR_ACTIVATE_BYTES 2048u
#define BUSTER_WF_RO_STR_SLAB_CAP 4096u
#define BUSTER_WF_RO_STR_SLAB_ENTS 3072u
#define BUSTER_WF_RO_STR_SLAB_BYTES (BUSTER_WF_RO_STR_SLAB_CAP + BUSTER_WF_RO_STR_SLAB_CAP * sizeof(uint16_t) + BUSTER_WF_RO_STR_SLAB_ENTS * sizeof(WfRoStrEntry))
#define BUSTER_WF_RO_STR_MAX_HT_CAP (UINT32_C(1) << 22)
#define BUSTER_WF_RO_STR_SRC_SLOTS 16u

typedef struct WfRoStrEntry WfRoStrEntry;
struct WfRoStrEntry
{
    uint32_t ro_off;
    uint32_t len_width; // (total_len << 2) | (width >> 1): width 1=>0, 2=>1, 4=>2
    uint32_t ht_pos;
};

typedef struct WfRoStrSrcSlot WfRoStrSrcSlot;
struct WfRoStrSrcSlot
{
    uint32_t gen;
    uint32_t src_off;
    uint32_t ro_off;
    uint32_t len_width;
};

typedef struct WfRoStrPool WfRoStrPool;
struct WfRoStrPool
{
    uint32_t gen;
    uint32_t count;
    uint32_t ent_cap;
    uint32_t ht_cap;
    uint32_t ht_used;
    uint32_t ht_tomb;
    uint32_t min_off;
    bool use_ht;
    bool ht_mapped;
    uint8_t pad[2];
    uint8_t* slab_ctrl;
    WfRoStrEntry* entries;
    uint8_t* ht_ctrl;
    uint16_t* ht_slot16;
    uint32_t* ht_slot32;
    size_t map_bytes;
    uint32_t raw_off[BUSTER_WF_RO_STR_DEFER];
    uint32_t raw_lw[BUSTER_WF_RO_STR_DEFER];
    WfRoStrSrcSlot src_cache[BUSTER_WF_RO_STR_SRC_SLOTS];
};

// WfEngine.in_doubt: a name isn't enough to tell an input from an output. It is called like one or is no ordinary path, or it was
// opened and is a symbolic link, or it didn't open. The names have to be read first.
#define BUSTER_WF_IN_DOUBT 1u
#define BUSTER_WF_IN_NAMES_UNREAD 2u
// There are inputs that weren't opened yet, so that one may still be a link (#6541).
#define BUSTER_WF_IN_LINKS_UNKNOWN 4u
#define BUSTER_WF_IN_LOOKS 32u // how many existing files a run looks into before it asks its inputs

// What a driver is about to write over an existing file.
typedef struct WfOutput WfOutput;
struct WfOutput
{
    const char* path;
    uint64_t size;
};

#define BUSTER_WF_ATOMIC_FNS 14u // of libatomic, that the compiler's own code calls (compiler/lower_atomic.c)

typedef struct WfLexRun WfLexRun;
struct WfLexRun
{
    uint32_t token; // its first one's number in the tile
    uint32_t place; // where it starts in the source
};

// The runs of text without a directive in them that the lexer's last call read (wf_pp_place_of).
#define BUSTER_WF_MAX_LEX_RUNS 64u

// Where the tile's tokens come from the unit's own file and not from a header: [from, to) for each stretch between two `#include`s. The last one
// goes on over the headers behind it if there are more.
#define BUSTER_WF_OWN_TEXTS 16u
typedef struct WfOwnText WfOwnText;
struct WfOwnText
{
    bool known; // or all of it counts as the unit's own
    uint32_t count;
    uint32_t from[BUSTER_WF_OWN_TEXTS];
    uint32_t to[BUSTER_WF_OWN_TEXTS];
};

// C language edition, orthogonal to pp_strict_ansi (strict ISO vs GNU extensions).
// Zero selects the default edition (C17, so GNU17 when !pp_strict_ansi).
typedef enum WfCStd
{
    WF_C_STD_DEFAULT = 0u,
    WF_C_STD_90 = 1u, // ISO/IEC 9899:1990 (C89/C90): no __STDC_VERSION__
    WF_C_STD_95 = 2u, // ISO/IEC 9899:1990/AMD1:1995 (iso9899:199409): 199409L
    WF_C_STD_99 = 3u, // ISO/IEC 9899:1999: 199901L
    WF_C_STD_11 = 4u, // ISO/IEC 9899:2011: 201112L
    WF_C_STD_17 = 5u, // ISO/IEC 9899:2018: 201710L
    WF_C_STD_23 = 6u, // ISO/IEC 9899:2024: 202311L
} WfCStd;

// Whole-compiler persistent state (all large buffers live in WfSlab; hot ring stays in L1D).
typedef struct WfMemoryMap WfMemoryMap;
typedef struct WfEngine WfEngine;
struct WfEngine
{
    // 64-byte L1D hot header (offset 0..63 -> 0-byte / 1-byte disp8 addressing across ALL hot kernels!)
    uint32_t mop_count;
    uint16_t expr_stk_top;
    uint16_t expr_cast_top;
    WfTile* tile;
    WfBind* binds;
    WfMemberCache* member_l1;
    uint8_t* src;
    uint32_t label_count;
    uint32_t undo_count;
    uint8_t fn_next_callee;
    uint8_t fn_used_callee;
    uint8_t fn_nat;
    uint8_t fn_pad0;
    int32_t fn_next_slot;
    WfT1Set* t1_sets;

    // 64 KB AoS MicroOp ring starting at offset +0x40 (1-byte disp8, single 8-byte store per micro-op!) + L1D expr/control stacks
    union
    {
        uint64_t mops[BUSTER_WF_MOP_RING_CAP + 16u] __attribute__((aligned(64)));
        WfTileWork tile_queues;
    };
    // From here on by how much of it a unit writes to, as each 4 KiB page of a unit without an #include costs about 2,100 cycles on the
    // 9700X (#4961). First what most units write to whole: the small fields, with the arrays of few entries. They take 7 KiB, and
    // the function's symbols that wait for their addresses, which wf_fn_fixup counts from the end, stand right before them. A new
    // small field goes here, never behind an array. cli_defines, which few units have, lets them start a page.
    const char* cli_defines[BUSTER_WF_MAX_CLI_DEFS];
    WfFnSymFixup fn_fixups[BUSTER_WF_MAX_FN_FIXUPS];
    uint64_t expr_io[6];
    uint32_t expr_os; // the next free entry of expr_ostk, for the helpers of the walk that expr_io speaks to
    uint32_t expr_end;
    uint32_t expr_cond_false_lbl;
    uint64_t lane_checks; // tokens of operators with a scalar beside a vector that may be no constant which its lanes hold (wf_check_lanes_cold)
    const uint8_t* tok_kind;
    const uint32_t* tok_data;
    // The bits of a pointer's word with which the walks leave an assignment to it to wf_expr_binop_io_cold: BUSTER_WF_TY_ARRAY, and
    // BUSTER_WF_TY_STRUCT, too, once the unit has an `_Atomic` type that wf_has_atomic_objects is about (#5754).
    uint32_t ptr_assign_cold;
    uint32_t expr_outer_live;
    uint32_t expr_ol_top;
    uint32_t expr_ol_stk[32];
    uint32_t call_leaf_top;
    const uint32_t* cur_param_ids;
    const uint32_t* cur_param_types;
    uint32_t fn_body_end;
    uint32_t fn_ret_type;
    uint32_t fn_epilogue_label;
    uint32_t flush_gen;
    uint32_t text_used;

    // Per-tile branch/label/function-symbol tables (allocated in demand-paged slab to shrink cold WfEngine footprint!)
    uint32_t* label_off;
    WfBranchPatch* patches;
    uint32_t patch_count;
    uint32_t fn_fixup_count;

    // Cold per-function ctrl/goto/switch/variadic/sret state (the arrays are with the large ones at the end)
    uint32_t goto_label_count;
    uint32_t label_data_fixup_count;
    uint32_t label_data_end; // past every element in label_data_fixups, while there are any
    uint32_t sym_alias_count;
    uint32_t decl_alias_target_id;
    uint32_t decl_attr_align;
    bool decl_is_weak;
    bool decl_is_inline;
    bool decl_is_gnu_inline;
    // `used`, `constructor` or `destructor`: the function is emitted though nothing in the unit names it.
    bool decl_keep_fn;
    bool emitting_deferred;
    // A unity unit (three `#include "x.c"` lines in its first 64 KiB) emits a plain static function only once
    // something names it, as it does a static inline one in every unit (#4961).
    bool lazy_static_fns;
    bool unity_checked;
    bool tile_data_packed; // current tile's data[] came from wf_inl_expand_data_cold (stripped punctuators carry 0)
    uint32_t unit_text_start;
    uint32_t unit_text_len;
    uint32_t keep_fn_count; // the functions with BUSTER_WF_LINK_LOG_KEEP
    WfSwitchCase* switch_cases;
    uint32_t switch_case_count;
    uint32_t switch_depth;
    uint32_t qfn_count;
    uint32_t qfn_pused;
    WfFnJob* qfn;
    uint32_t* qfn_pids;
    uint32_t* qfn_ptys;
    bool fn_is_variadic;
    // A return is followed by other code even at the end of the text being lowered: in main, and in a statement expression.
    bool fn_return_jumps;
    uint8_t fn_n_gp_params;
    uint8_t fn_n_fp_params;
    uint8_t fn_peak_callee;
    uint16_t fn_nparams; // of cur_param_ids, for the function being lowered
    int32_t fn_va_save_slot;
    int32_t fn_sret_slot;
    uint32_t fn_sret_size;
    uint32_t va_list_type;

    // Persistent L2 tables & source cursors
    WfSlab hot_slab;
    WfSlab slab;
    uint64_t src_len;
    uint64_t src_mapped_len;
    uint64_t lex_pos;
    uint32_t t1s_shift;
    uint32_t t1s_mask;
    uint32_t t1s_used;
    uint32_t t1s_grow_limit;
    uint64_t t1s_heap_bytes;
    bool t1s_heap;
    WfT1Set8* t1s_sets;
    uint32_t t1_shift;
    uint32_t t1_mask;
    uint32_t t1_used;
    uint32_t t1_grow_limit;
    uint64_t t1_heap_bytes;
    bool t1_heap;
    uint8_t id_lazy_mode;
    uint16_t t1_gen;
    uint32_t t1l_mask;
    WfT1LongEntry* t1_long;
    WfL2Set* l2_idents;
    WfMemberSet* members;
    uint32_t* ident_str_off;
    uint16_t* ident_str_len;
    uint32_t* ident_sym_idx;
    uint32_t* ident_asm_off;
    uint32_t* tag_struct_id;
    WfStructInfo* structs;
    WfStructField* struct_fields;
    uint32_t struct_field_count;
    uint32_t struct_field_cap;
    WfArrayInfo* arr_info;
    uint32_t arr_count;
    WfFnSig* fn_sigs;
    uint32_t fn_sig_count;
    uint64_t* i64_pool;
    uint32_t* i64_type;
    uint8_t* i64_is_ll; // BUSTER_WF_I64_LL or BUSTER_WF_I64_BASE_UNSIGNED, or 0
    uint32_t i64_count;
    uint64_t* f64_pool;
    uint8_t* f64_kind;
    uint32_t f64_count;
    uint16_t* ident_ty_extra; // the type's code, and BUSTER_WF_IDENT_LINK_BIT
    WfMacro* macros;
    struct WfMacFast* mac_fast;
    uint16_t* macro_of_ident;
    uint8_t* str_pool;
    uint32_t str_pool_used;
    uint32_t str_pool_cap;
    uint32_t asm_str_top;
    uint32_t asm_rename_gen;
    uint32_t ident_count;
    uint32_t struct_count;
    uint32_t macro_count;
    bool has_macros;
    bool has_defines;
    bool names_in_src; // an identifier's name stays where src first has it: this process compiles one file
    bool late_on; // this unit's #defines wait for their names (wf_late_define)
    WfLateDef* late_defs;
    uint32_t* late_rows; // rows of 16 words that find a waiting #define: the upper half of its hash, and its number
    uint32_t late_row_mask;
    uint32_t late_count;
    uint32_t late_cap;
    uint32_t late_live; // how many still wait
    uint32_t intern_block; // how many tokens the interner takes at a time
    uint8_t pp_if_stack[64];
    uint32_t pp_if_depth;
    WfIfCall pp_if_calls[BUSTER_WF_IF_CALLS];

    // Emitted ELF sections in slab (text lives IN-PLACE at elf_out + 64 -> zero memcpy!)
    uint8_t* text;
    uint32_t text_cap;
    uint8_t* rodata;
    uint32_t rodata_used;
    uint32_t rodata_cap;
    uint8_t* data_sec;
    uint32_t data_used;
    uint32_t data_left; // how far behind data_used something was written that was given up: the next unit of a batch has to find zeros there
    uint32_t data_cap;
    uint32_t bss_used;
    uint8_t* tdata;
    uint32_t tdata_used;
    uint32_t tdata_cap;
    uint32_t tbss_used;
    bool decl_is_tls;
    bool decl_is_packed;
    bool elf_direct_data;  // File consumer permits writev from section slabs.
    bool bss_has_gaps;     // An object left the place in .bss or .tbss that an earlier declaration gave it (wf_close_bss_gaps_cold).
    uint32_t elf_data_off; // Zero for a contiguous object in elf_out.
    uint8_t* elf_out;
    uint32_t elf_out_cap;
    uint32_t elf_out_size;

    WfObjSym* syms;
    uint32_t* sym_remap;
    uint32_t sym_count;
    uint32_t local_sym_count;
    WfObjReloc* relocs;
    uint32_t reloc_count;
    WfObjReloc* data_relocs;
    uint32_t data_reloc_count;
    uint32_t data_reloc_max_off;
    uint32_t data_reloc_from; // an initializer's frame: no relocation before this one is about its bytes

    // Lexer cross-tile brace/paren carry & status
    uint8_t carry_brace;
    uint8_t carry_paren;
    bool failed;
    uint8_t trace_on;
    // Fits in existing 4 B padding before fail_reason (#5488): zero field-offset shift.
    uint16_t raw_reloc_count;
    bool fail_untyped; // the failure is only that the typer has no type for something, which may be right (wf_fail_untyped_cold)
    bool fail_stays; // it is in a body or a prototype, which was read for an expression and isn't read again (wf_failure_take_back)
    bool fail_limit; // it is no error in the unit, but something that the engine doesn't have (wf_fail_limit_cold)
    const char* fail_reason;
    WfTimings stats;

    // Wave M2.4 C17 Preprocessor state (strictly cold tail, zero hot L1D offset shift!)
    uint8_t* src_arena;
    uint64_t src_arena_cap;
    uint32_t src_arena_used;
    uint32_t src_piece; // where the piece starts that ends there: 0, or farther up in the static front, with other things between
    uint32_t src_spare; // the last of these pieces, of this look at the text or an earlier one, or 0
    uint32_t src_spare_bytes;
    uint32_t src_map_limit;
    uint32_t cur_src_start;
    uint32_t cur_src_end;
    // Below it the current file has no lone '\r' left (#6654): 0 before the first '\r' is met.
    uint32_t cur_cr_end;
    uint32_t lex_start_count;
    bool lex_stopped_at_dir;
    // A #if/#elif read __COUNTER__ while text before it waited unexpanded (#5317): the read was undone and the lex
    // stops at its '#'. pp_elif_resume: the directive there is an #elif met while skipping, evaluated when lexing resumes.
    bool pp_if_counter_stop;
    bool pp_elif_resume;
    bool pp_deferred_macro;
    bool pp_stream_saw_dynamic;
    bool pp_stream_open; // the last expansion ended in a call that its tokens open and don't close
    bool pp_stream_saw_paste;
    bool pp_stream_few;  // the expansion has the room for few tokens only,
    bool pp_stream_full; // and has filled it
    uint32_t pp_deferred_pos;
    uint32_t pp_counter;
    uint32_t pp_macro_gen;
    uint32_t line_ident_id;
    uint32_t file_ident_id;
    uint32_t counter_ident_id;
    uint32_t date_ident_id;
    uint32_t time_ident_id;
    uint32_t base_file_ident_id;
    uint32_t va_args_ident_id;
    uint32_t defined_ident_id;
    uint32_t has_builtin_id;
    uint32_t has_attribute_id;
    uint32_t has_feature_id;
    uint32_t has_extension_id;
    uint32_t has_include_id;
    uint32_t has_include_next_id;
    bool pp_strict_ansi;
    uint8_t pp_c_std; // WfCStd
    bool target_cx16;
    bool pp_inhibit_warnings;
    bool pp_nostdinc;
    bool pp_sys_dirs_inited;
    bool pp_base_seeded;
    bool pp_predefs_seeded;
    uint32_t pp_tok_cap;
    uint32_t pp_tok_used;
    uint8_t* pp_tok_kind;
    uint8_t* pp_tok_len;
    uint8_t* pp_tok_flags;
    uint32_t* pp_tok_data;
    uint32_t pp_param_cap;
    uint32_t pp_param_used;
    uint32_t* pp_param_ids;
    uint32_t* pp_hs_memory; // with room for BUSTER_WF_PP_HS_CAP
    uint32_t* pp_hs_pool;   // the one in use
    uint32_t pp_hs_cap;
    uint32_t pp_hs_used;
    uint32_t* macro_ident_id;
    const void* snap_arenas_ptr;
    uint32_t pp_dep_capture_cnt;
    uint8_t pp_dep_capture_on;
    WfPpTok* pp_work_in;
    WfPpTok* pp_work_out;
    uint32_t pp_work_cap;
    WfPpTok* pp_spill;
    uint32_t pp_spill_cap;
    uint32_t pp_spill_head;
    uint32_t pp_spill_tail;
    uint32_t pp_spill_defer_off;
    uint32_t inc_depth;
    WfHdrCacheEntry* hdr_cache;
    uint32_t hdr_cache_count;
    uint32_t pp_macro_sp;
    uint16_t inc_dir_misses[BUSTER_WF_MAX_INC_DIRS];
    uint16_t inc_dir_list_at[BUSTER_WF_MAX_INC_DIRS]; // after how many misses the directory is listed, 0 before its size is known
    bool inc_dir_has_bloom[BUSTER_WF_MAX_INC_DIRS];
    bool inc_dir_empty[BUSTER_WF_MAX_INC_DIRS];
    uint32_t inc_dir_count;
    uint32_t inc_sys_start;
    // The driver's directories come in gcc's search order (#5301): inc_quote_count `-iquote` directories, which
    // only `#include "..."` searches, then `-I`, then inc_isystem_count `-isystem` directories, then
    // inc_after_count `-idirafter` directories. wf_pp_init_sys_dirs_cold puts the system directories between the
    // `-isystem` and `-idirafter` ones, and inc_sys_start at the first `-isystem` directory.
    uint32_t inc_quote_count;
    uint32_t inc_isystem_count;
    uint32_t inc_after_count;
    uint32_t cli_define_count;
    uint32_t cli_undef_count;
    const char* cli_includes[16];
    uint32_t cli_include_count;

    // Deferred static inline function pool (allocated lazily on first static inline; eliminates lowering unused header inlines!)
    void* inl_defs;
    uint32_t* inl_names; // whose they are: a scan over all of them looks at nothing else
    uint32_t inl_def_count;
    uint32_t inl_def_cap;
    uint32_t* inl_param_ids;
    uint32_t* inl_param_types;
    uint32_t inl_param_used;
    uint32_t inl_param_cap;
    uint8_t* inl_kind;
    uint32_t* inl_data;
    uint32_t inl_tok_used;
    uint32_t inl_data_used;
    uint32_t inl_tok_cap;
    uint32_t inl_kind_cap; // as large, but none in a unity unit, whose kinds stand in front of each body's data
    uint32_t vec_type_count;
    uint8_t pragma_pack; // BUSTER_WF_PRAGMA_PACKING, and what conversions are allowed above it
    uint8_t pragma_pack_sp;
    uint8_t pragma_pack_stk[16];
    uint16_t stream_init_lead; // tokens wf_stream_init_continue_cold left open at the next tile's front (#5453)
    // Initializers in progress, mapped at the first one: the levels [0, ginit_top) of static ones (wf_init_global_run_cold), and the frames
    // [0, init_frame_top) of all.
    WfInitStack* init_stack;
    WfUnreadFrame* unread; // made for the first one
    uint32_t unread_count;
    // `__attribute__((overloadable))` and `__attribute__((unavailable))` (compiler/lower_overload.c, #6927), mapped on first use.
    struct WfOverloadTable* overloads;
    uint32_t const_scope_gen;
    uint8_t const_val_count; // of const_vals
    bool has_overloads;
    bool ov_named; // wf_ov_is_named's answer as long as there are ov_named_at names
    uint32_t ov_named_at;
    uint32_t ov_visible_limit;
    uint32_t ginit_top;
    uint32_t init_frame_top;

    // Sparse dirty-set trackers for O(touched) warm reset across multi-TU batches (the sets are at the end)
    uint32_t t1s_dirty_count;
    uint32_t l2_dirty_count;
    uint32_t memb_dirty_count;

    // Persistent zero-copy cross-TU header VFS cache (survives wf_engine_reset_warm!).
    WfVfsEntry* vfs_entries;
    uint16_t* vfs_ht;
    uint32_t vfs_count;
    uint64_t vfs_cr_done[BUSTER_WF_MAX_VFS_HDRS / 64u]; // whose text has no lone '\r' at all (#6654)
    uint32_t vfs_used;
    // Header descriptors left open for the kernel to close at exit, and how many may be (wf_hdr_fd_done).
    uint32_t hdr_fd_kept;
    uint32_t hdr_fd_keep;
    bool hdr_fd_checked;
    // Where a header's bytes arrive by read() into 4 KiB pages, the arena is mapped ahead of them in
    // BUSTER_WF_VFS_POPULATE_STEP stretches (wf_vfs_arena_alloc_cold); `vfs_populated` is how far.
    uint32_t vfs_populated;
    bool vfs_populate;
    uint64_t vfs_inc_hash;
    uint64_t* macro_def_hash;
    uint64_t* macro_raw_span; // (after_name | (raw_len << 32)) saved when a lazy macro materializes (#6618)
    uint32_t macro_raw_span_max;
    bool pp_allow_redef; // true only while seeding built-in predefs and CLI -D defines (#6618)
    struct WfPredefSnap* predef_snap;
    struct WfHdrReplayPool* hdr_pool;
    struct WfHdrRecorder* hdr_rec;
    const struct WfHdrVariant* hdr_replay_var;
    uint32_t warm_reset_count;
    uint32_t tile_target;
    bool pipe_mode;
    bool pipe_active;
    struct WfEngine* pipe_front; // in the pipe's lowering thread, the front end's engine, which alone has the tables of names (wf_lower_name_cold)
    pthread_mutex_t* pipe_lock; // the front end holds it while it makes a tile
    uint32_t cur_fn_body_start;
    struct WfCensus* census;
    struct WfRecorder* rec;
    struct WfPerfStages* perf_stages;
    uint32_t* fn_sig_ext_words; // of parameters, as WfFnSig.param_words
    uint32_t fn_sig_ext_used;
    uint32_t fn_sig_ext_cap;
    uint8_t* src_arena_raw;
    uint64_t src_arena_map_sz;
    uint32_t* ident_mac_ver;
    uint64_t* pp_plan_dep_bits; // of the identifiers
    uint32_t ident_word_cap;    // its words
    struct WfPlanDep* pp_plan_deps;
    uint32_t* macro_pdep;
    uint32_t pp_plan_dep_cap;
    uint32_t pp_plan_dep_used;
    bool pp_plans_noted; // this unit has plans that depend on names (pp_plan_dep_bits)
    struct WfPpTmpl* pp_tmpls;
    uint32_t pp_tmpl_cap;
    uint32_t pp_tmpl_used;
    uint32_t* pp_bc;
    uint32_t pp_bc_cap;
    uint32_t pp_bc_used;
    struct WfMacFast* mac_fast_id;
    WfPhase2State pp_p2_state;
    bool hdr_rec_active;
    bool batch_mode;
    // A driver writes a depfile from hdr_cache and dep_extra, which then must hold every file the unit lists: under
    // dep_track variants keep the files their guard effects would not recreate, and replays add them (#5368).
    bool dep_track;
    bool pp_has_line_macros;
    bool pp_has_split_parens; // a macro whose own parentheses don't match has been read (wf_pp_parens_split); it stays set, as hdr_pool's plans stay
    bool pp_baked_lazy;
    bool is_unity;
    struct WfRawBytes* raw_bytes;
    uint32_t raw_bytes_count;
    uint32_t raw_bytes_cap;
    uint8_t* raw_byte_buf;
    uint32_t raw_byte_buf_used;
    uint32_t raw_byte_buf_cap;
    bool raw_byte_thp_done;
    bool lex_in_raw_init;
    bool lex_raw_need_comma;
    bool in_tile_lazy;
    bool has_in_tile_lazy;
    bool multi_tile;
    bool inl_has_nonstatic;
    bool inl_has_c99;
    bool fn_defined_again; // a function's definition stood behind another declaration of it
    bool has_half_float_typedef;
    bool fn_has_typedefs;        // a block of the function being lowered has bound a typedef
    uint32_t undo_base;          // the first entry of undo whose token stands in eng->tile: an expanded body has a tile of its own
    uint32_t ctrl_sp;            // the depth of the active control stack in -O0 walks (#6253)
    uint32_t ctrl_floor;         // and its floor
    uint32_t half_float_first; // the structures that hold a half-precision type are among the half_float_span from this number on
    uint32_t half_float_span;
    struct WfLazyStruct* lazy_structs;
    struct WfLazyProto* lazy_protos;
    uint16_t* fn_proto_idx;
    uint8_t* lazy_tok_k;
    uint32_t* lazy_tok_d;
    WfTile* lazy_tile;
    WfTileMemory* tile_memory; // tile's and lazy_tile's
    WfTileMemory* lazy_tile_memory;
    uint8_t* tile_raw;         // of tile's second data buffer
    uint8_t* tile_block;       // the columns that the tile of a unit compiled alone starts with
    WfTileSlices* lazy_slices; // and its lazy tile's
    uint8_t* elf_window;       // where a small object is made
    uint32_t elf_window_cap;   // 0 if the unit starts in elf_slab_out
    uint8_t* ro_str_memory;
    // The undo logs' rows that wf_hide_scopes hides, with what their names mean there in `prev`. Text that is read without those
    // scopes can declare names of its own, and need more text that is read so. So these are stacks, with BUSTER_WF_MAX_HIDDEN rows at most.
    WfUndo* hidden_names;
    uint32_t* hidden_at; // undo_at of each name
    WfTagUndo* hidden_tags;
    uint32_t hidden_name_count;
    uint32_t hidden_name_cap;
    uint32_t hidden_tag_count;
    uint32_t hidden_tag_cap;
    uint16_t* arr_ht;
    uint16_t* arr_ht_slots; // by an array's number: its place in arr_ht, and BUSTER_WF_ARRAY_NONE
    uint32_t lazy_proto_count;
    uint32_t protos_checked; // up to this one of lazy_protos, wf_check_stored_protos has looked for names that a list has twice
    uint32_t lazy_tok_used;
    uint32_t lazy_tok_cap;
    uint32_t lazy_tile_used;
    bool batch_ident_persist;
    bool batch_has_dyn_line_override;
    bool has_asm_renames;
    uint32_t batch_ident_epoch;
    uint32_t* sym_dirty_ids;
    uint32_t sym_dirty_count;
    uint32_t* tag_dirty_ids;
    uint32_t tag_dirty_count;
    uint32_t* bind_dirty_ids;
    uint32_t bind_dirty_count;
    uint32_t* ty_extra_dirty_ids;
    uint32_t ty_extra_dirty_count;
    uint32_t* asm_dirty_ids;
    uint32_t asm_dirty_count;
#define BUSTER_WF_CH_MAX 16u
#define BUSTER_WF_CH_ITEMS_MAX 256u
#define BUSTER_WF_CH_CONDS_MAX 256u
#define BUSTER_WF_CH_DU_MAX 16u
#define BUSTER_WF_CH_SPAN 0u
#define BUSTER_WF_CH_COND 1u

    uint32_t cond_ran_mask;
    uint8_t cond_active_cidx;
    uint8_t cond_active_inc_depth;
    uint16_t cond_ran_du_def_mask[BUSTER_WF_CH_MAX];

#define BUSTER_WF_SDE_UNCHECKED 0u
#define BUSTER_WF_SDE_ABSENT 1u
#define BUSTER_WF_SDE_VALID 2u
#define BUSTER_WF_SDE_INVALID 3u

    char* const* envp;
    uint64_t sde_epoch;
    uint8_t sde_state;

    // The time that __DATE__ and __TIME__ have in this unit, once one of them was expanded.
    WfLocalTime pp_unit_time;
    bool pp_has_unit_time;
    // A _Pragma expanded (#5303): its WF_TOK_PRAGMA_OP ( string ) waits in the tile for wf_pp_pragma_ops_cold.
    bool pp_pragma_pending;
    // A batch opens its sources through these cached directory descriptors (#4961): see wf_open_source_cold.
    uint32_t src_dir_next;
    int src_dir_fd[8];
    uint16_t src_dir_len[8];
    // Header text starts after any shared tables at vfs_floor. It skips
    // [vfs_hole_start, vfs_hole_end) for the second tile buffer in a large
    // unit or the ELF scratch in a batch (see wf_engine_init_ex).
    uint32_t vfs_floor;
    uint32_t vfs_dirty; // up to where text of dropped headers may be
    uint32_t vfs_hole_start;
    uint32_t vfs_hole_end;
    // Counted as vfs_used is: from where on the text lies in huge pages again, UINT32_MAX if it doesn't, and in the static front where the page
    // behind the engine starts and where the front ends.
    uint32_t front_huge;
    uint32_t front_behind;
    uint32_t front_end;
    uint64_t vfs_inc_print;

    // Direct ftruncate + mmap(MAP_SHARED) ELF output emission (#5105).
    uint8_t* elf_slab_out;
    uint8_t* elf_map;
    const char* elf_map_path;
    uint32_t elf_map_cap;
    uint32_t elf_map_mapped_end;
    uint32_t elf_map_file_size;
    uint32_t elf_map_pop_end;
    int elf_map_fd;
    bool elf_map_built;
    bool elf_map_keep_alive;
    bool elf_map_oversized;
    uint8_t unity_pop_stage;
    uint32_t unity_rodata_populated;
    uint16_t* hdr_ino_ht;
    uint16_t* hdr_ino_slots;
    uint16_t* hdr_ang_ht;
    uint16_t* hdr_ang_slots;
    uint32_t hdr_ang_count;
    uint32_t hdr_cap;
    uint32_t vfs_ht_mask; // of vfs_ht and vfs_ino_ht
    uint16_t* vfs_ino_ht;
    WfCurDirBloom* cur_dir_blooms;
    char* cur_dir_paths;
    uint32_t cur_dir_mask;
    uint32_t cur_dir_count;
    uint32_t snap_mac_hwm;
    uint32_t snap_id_hwm;
    bool snap_mac_dirty;
    uint8_t snap_dirty_id_cnt;
    uint8_t snap_dirty_mid_cnt;
    uint32_t macro_waits; // at most so many macros of headers wait for their first use (demand.c), and the tables of macros keep room for them
    WfSlab grow_slab;
    WfOwnMemory* own_memory; // the last piece of it (wf_grow_alloc_cold)
    uint32_t ident_cap;
    uint32_t macro_cap;
    uint32_t reloc_cap;
    uint32_t data_reloc_cap;
    uint32_t patch_cap;
    uint32_t sym_cap;
    uint32_t struct_cap;
    uint32_t fn_sig_cap;
    uint32_t lazy_proto_cap;
    uint32_t i64_cap;
    uint32_t f64_cap;
    uint32_t arr_cap;
    uint32_t switch_case_cap;
    uint32_t enum_const_cap;
    uint32_t qfn_cap;
    uint32_t qfn_param_cap;
    uint32_t vfs_cap;
    bool grow_in_front; // tables grow in the memory of the header text
    bool use_dense_huge;
    // Active local tag bindings on tag_undo; sits in use_dense_huge's padding next to ctrl[0].
    uint16_t tag_undo_count;
    // Entries at the end of expr_sc_meta: the addresses that wait in the frame (#5852).
    uint16_t expr_waits;

    uint64_t hdr_vfs_seen[16];
    uint64_t hdr_vfs_po[16];
    uint16_t snap_dirty_mids[64];
    // The files a depfile lists beyond hdr_cache, kept only under dep_track (#5301, wf_dep_note_cold).
    uint32_t dep_extra_count;
    // The path offsets a unit's replays already added to dep_extra (#5368): an open-addressed set whose slots count
    // only under the current dep_seen_epoch, so a unit starts empty without clearing it.
    uint32_t dep_seen_epoch;
    WfDepBuf* dep;
    // wf_warp_inactive_if's seen-#else bits (#5294): bit n for the group n levels into the skip, and pp_skip_deep for
    // groups nested 64 or more levels, mapped on first use. Kept here so the skip's block loop keeps its registers.
    uint64_t pp_skip_else;
    uint64_t* pp_skip_deep;
    // Cold #5247 batch output dirfd & canonical cur_dir state.
    uint32_t out_dir_next;
    int out_dir_fd[8];
    uint16_t out_dir_len[8];
    uint8_t out_dir_eexist[8];
    uint8_t out_cwd_eexist;
    uint32_t cur_dir_canon_next;
    bool cur_dir_has_dotdot;
    // Macro expansion nested past the expander's first BUSTER_WF_PP_EXP_FRAMES_LOCAL frames (#5378): the current
    // stream's arguments, to run it again, and BUSTER_WF_PP_EXP_FRAMES_CAP frames to run it on, mapped on first use and
    // unmapped by wf_engine_destroy. At the end, so that no other member moves.
    WfPpStreamArgs pp_stream_args;
    struct WfPpExpFrame* pp_exp_frames;
    // Names `#pragma weak` made weak before any declaration of theirs (#5303); wf_build_elf binds their global
    // symbols STB_WEAK.
#define BUSTER_WF_MAX_PRAGMA_WEAK 64u
// A WF_TOK_PRAGMA_PACK whose code has this bit is a #pragma weak, with NAME's ident id below it.
#define BUSTER_WF_PRAGMA_WEAK_BIT 0x80000000u
// A WF_TOK_PRAGMA_PACK whose code has this bit is #pragma GCC visibility push/pop (#5303): op in bits 16-17
// (1 push, 2 pop), visibility in bits 0-1.
#define BUSTER_WF_PRAGMA_VIS_BIT 0x40000000u
#define BUSTER_WF_PRAGMA_VIS_PUSH 1u
#define BUSTER_WF_PRAGMA_VIS_POP 2u
// One whose code has this bit is `#pragma GCC diagnostic`, with the BUSTER_WF_ALLOW_* from there on below it (lower_pragma.c).
#define BUSTER_WF_PRAGMA_ALLOW_BIT 0x10000000u
// One whose code has this bit is in a body whose pragmas have taken effect (wf_take_body_pragmas_cold): below it is pragma_pack from there on.
#define BUSTER_WF_PRAGMA_STATE_BIT 0x08000000u
// A WF_TOK_PRAGMA_PACK whose code has this bit is #pragma STDC FP_CONTRACT|FENV_ACCESS|CX_LIMITED_RANGE (#6124, #6796).
#define BUSTER_WF_PRAGMA_OPT_STDC_BIT 0x20000000u
#define BUSTER_WF_OPT_STDC_FP_CONTRACT 1u
#define BUSTER_WF_OPT_STDC_FENV_ACCESS 2u
#define BUSTER_WF_OPT_STDC_CX_LIMITED 3u
#define BUSTER_WF_OPT_STDC_VAL_DEFAULT 0u
#define BUSTER_WF_OPT_STDC_VAL_ON 1u
#define BUSTER_WF_OPT_STDC_VAL_OFF 2u
    uint32_t pragma_weak_count;
    // Bit d: the switch at depth d has a case value outside int32_t, which cmp's sign-extended imm32 cannot hold
    // (#5495).
    uint16_t switch_wide;
    // Where each i64/f64 pool entry's literal is spelled in eng->src, for `#` and `##` (#5448): the offset in the low
    // half, and in the high half warm_reset_count + 1 of the unit that wrote it, so an entry written by an earlier unit,
    // a copy or an entry with no spelling (0) is not read.
    uint64_t* i64_src;
    uint64_t* f64_src;
    bool batch_large; // a batch of BUSTER_WF_BATCH_LARGE units or more: the tables of the header replay start larger
    // `#pragma GCC visibility` state (#5303): current STV_* for global declarations/definitions, its push stack.
    uint8_t pragma_visibility;
    uint8_t pragma_visibility_sp;
    uint8_t pragma_visibility_stk[16];
    uint8_t pragma_fenv_access; // `#pragma STDC FENV_ACCESS` state (0 = OFF/DEFAULT, 1 = ON; #6796)
    // A stray byte token was lexed into a macro argument or replacement list (#5450), or a macro body has a '#' that is
    // no operator (#5912), so tiles need the cold scan before lowering. False for nearly every valid unit, keeping the
    // check to one predicted branch per tile.
    bool saw_stray;
    // Nonzero while lowering a function body (file-scope declarations and lazy file-scope struct materialization
    // see zero): local enumeration constants and tags then shadow outer bindings through the undo log.
    uint16_t local_scope_depth;
    // Buffered raw-byte relocations (#5488)
    // and non-TLS units never fault the raw_relocs[] pages.
    WfObjReloc* tls_relocs;
    uint32_t tls_reloc_count;
    uint32_t tls_reloc_cap;
    WfParamMask cur_param_kr_promoted_mask;
    uint32_t late_object_count;
    // Per-parameter explicit `aligned(...)` codes recorded on function definitions (#6624). Empty for ordinary units.
    struct WfParamAlign* param_aligns;
    uint32_t param_align_count;
    uint32_t param_align_cap;
#if BUSTER_WF_OPT
    // Opt-only context pointer (strictly absent from -O0 WfEngine -> +0 B in -O0 structs, #5522 Opt-1.3).
    WfOptCtx* opt;
    uint8_t* b1_refused; // while B1 reads a function: whether it refused something, which ends its walks; else NULL
    uint8_t b1_error; // whose words the error that it found has (WfB1Error)
#endif
#if BUSTER_WF_DAEMON
    WfDaemonWatch* daemon_watch;
#endif
    // Lowering-only 64-bit enumeration constant values, separate from the front-end's literal i64_pool so a
    // pipelined front end never shares its writes with lowering (#5585).
    uint64_t* enum_const_pool;
    uint32_t enum_const_count;
    // Sign and exponent (raw bits 8..9) of each long double floating literal in f64_pool.
    uint16_t* f64_ld_hi;
    // Current function's implicit `__func__`/`__FUNCTION__`/`__PRETTY_FUNCTION__` array object, created lazily on
    // first use in the body so functions that never name it emit nothing.
    uint32_t cur_fn_name_id;
    uint32_t cur_fn_name_sym;
    uint32_t cur_fn_name_ty;
    // Values of binary128 literals, append-only so a literal's f64_pool index stays valid in every copy of its token
    // (macro expansions, header recordings); grown on the first one (#5600).
    WfF128* f128_lit_pool;
    uint32_t f128_lit_count;
    uint32_t f128_lit_cap;
    uint32_t init_rep_count;
    WfLinkedNames* linked; // mapped by the first name
    uint32_t linked_count;
    uint32_t linked_noted;
    uint32_t linked_readings; // those that are open
    uint32_t linked_changes;  // of the open readings
    bool linked_quiet;        // the innermost one's function has been noted before
    WfInitNotes* init_notes;
    uint32_t init_note_count;
    uint32_t init_note_from; // the first note of the initializer being read
    uint32_t init_self_id;
    uint32_t init_self_ty;
    uint32_t init_self_off;
    bool init_self_local;
    // Requested alignment (#5571). decl_req_align is the largest `_Alignas` or
    // `aligned` value among a declaration's specifiers and declarators; each consumer clears it before it parses a
    // declaration's specifiers. An aligned typedef's alignment is the type's (wf_type_alignment). fn_local_align is the largest alignment above 16 a local of the function being
    // lowered needs (0 for none: the function then realigns its frame, which clears it). The section alignments are
    // the largest an object placed in each section asked for (16 when smaller), and realign_fn_count counts the
    // unit's realigned functions, so that .eh_frame looks for none in a unit without them.
    uint32_t decl_req_align;
    uint32_t decl_spec_req; // what the specifiers at file scope ask for, where decl_req_align isn't 0: for each of their declarators
    uint32_t decl_alignas;  // largest nonzero `_Alignas(...)` on the current declaration (C17 6.7.5p4)
    uint32_t decl_spec_alignas;
    uint32_t decl_spec_words; // WfSpecWord bits of the current file-scope declaration's specifiers
    bool decl_has_alignas;  // whether the current attribute run contained `_Alignas(...)` (including `_Alignas(0)`)
    uint32_t fn_local_align;
    // Of the function being lowered (#6029): the eightbytes its named parameters take on the stack, padding included,
    // and, when there are any, the largest alignment above 16 among those parameters (0 for none; stale without them).
    uint32_t fn_n_stack_params;
    uint32_t fn_param_align;
    uint32_t rodata_align;
    uint32_t data_align;
    uint32_t bss_align;
    uint32_t tdata_align;
    uint32_t tbss_align;
    uint32_t realign_fn_count;
    // Attributes that change linkage, layout or control flow (#5572). The decl_*
    // fields are per declaration and reset with decl_is_weak; decl_link_attrs says which of them a declaration's
    // attributes set, so the declarator hook (wf_note_decl_link) is one predicted branch for every other declaration.
    // decl_link_attrs isn't first: clang reads a byte at a multiple of 4 with a load of 4, which is shorter, and that waits for the
    // stores that have just reset each byte (#6319).
    uint8_t decl_attr_mode;
    uint8_t decl_attr_vis;
    uint16_t decl_link_attrs;
    uint8_t decl_target_bits;
    uint8_t cur_fn_target_bits;
    bool decl_is_transparent;
    uint32_t decl_section_id;
    uint32_t decl_ctor_prio;
    uint32_t decl_dtor_prio;
    uint32_t decl_cleanup_fn;
    uint32_t decl_ifunc_id;
    // Per unit: declarations that made an identifier weak (bit 15 of ident_ty_extra), constructor and destructor
    // functions, and objects placed in named sections.
    uint32_t attr_weak_count;
    uint32_t init_fn_count;
    uint32_t sec_obj_count;
    // Per function: variables with the cleanup attribute and arrays of variable length whose scope is open, innermost last
    // (#5572, #5560), the first of them in the function whose body is being lowered (an always_inline one's follow its
    // caller's), and the frame slot that keeps a return value across the calls.
    uint32_t cleanup_count;
    uint32_t cleanup_base;
    // For the jumps out of a statement expression (#6051): 0 and NULL between functions, so only a unit's start sets them.
    uint32_t push_bytes; // what wf_call_save_regs_cold has pushed and not popped yet
    const struct WfStmtExprScope* stmt_expr; // the innermost statement expression being lowered
    int32_t cleanup_save_slot;
    bool cleanup_fn_active;
    bool list_declares; // the last names in list_names are those that a parameter list declared
    uint32_t fn_again_at; // the `(` of the definition that wf_declare_fn_by_tokens left to wf_declare_read_fn_cold
    WfListName* list_names; // mapped by the first list that has one
    uint32_t list_names_kept; // those of definitions
    uint16_t list_scope; // of the parameter list being read, as wf_tag_scope_at has it, or 0
    // The statements around the current token that declare names, the innermost last. Those before statement_base are of the function that
    // this one is expanded in. While there is one, a tag is bound too, so tag_undo_count asks for both.
    uint32_t statement_base;
    uint32_t statement_count;
    uint32_t list_name_count; // and with those of the last list outside of every function
    uint32_t sizeof_vla; // the type of variable size that wf_eval_sizeof_size_cold's operand has, or 0
    // Per unit (#5861): one entry for each declaration that gave a function `aligned` or raised its value, so that the
    // largest entry of a name is its alignment; and the largest alignment a function in .text asked for.
    uint32_t fn_align_count;
    uint32_t text_align;
    // The section data_sec and data_relocs do not name (#5850): .tdata, except while a thread-local object's
    // initializer is being evaluated (wf_tls_init_swap_cold), when it is .data. Its relocation table is allocated by the
    // first relocation.
    WfInitSection init_other;
    // What attribute lists do, by their tokens (compiler/lower_decl_phrase.c, #5928). An entry holds while its gen is one
    // more than attr_memo_gen's: the first counts the times that identifiers' numbers were given anew, the second the
    // units.
    uint32_t attr_memo_gen[2];
    // The unit's types that have rows, from number 1 on. They belong to a unit, as numbers of structs do, and so does what
    // the declarations gave the identifiers in link_log.
    WfTypeTables* types;
    uint32_t atomic_fn_syms[BUSTER_WF_ATOMIC_FNS]; // the symbols of libatomic's functions (wf_atomic_symbol, #5754)
    WfConstTables* constants;
    uint32_t type_row_count;
    uint32_t stand_in_count; // the struct numbers that stand for another type: BUSTER_WF_STRUCT_IS_ENUM, BUSTER_WF_STRUCT_IS_POINTER
    uint32_t late_clock; // while the body of held-back function n is read, n + 1; else 0
    // While a function that was queued or held back is read, what the file had declared before it (wf_tags_known), else 0. While a stored
    // prototype is, its number in lazy_protos, else 0.
    uint32_t tags_known;
    uint32_t late_proto;
    uint32_t protos_known; // lazy_proto_count + 1 where a queued or held-back function stood, else 0 (#6732)
    uint32_t places_known; // the same for place_count
    uint32_t link_log_count;
    uint32_t link_log_cap;
    uint32_t* link_log;
    uint16_t* ident_link; // of an identifier whose ident_ty_extra says so
    uint32_t redeclared_count;
    uint32_t const_lit_count;
    uint32_t const_object_count;
    uint32_t const_object_cap;
    uint32_t* const_syms;
    WfConstObject* const_objects;
    uint32_t const_leaf_count;
    uint32_t const_local_count; // each goes with its scope
    uint32_t const_local_first; // those before were there when rows went aside, and stay until these are back (wf_hide_rows_cold)
    uint32_t const_local_level; // how many times rows are aside now
    WfConstStrings const_strings;  // of the `const` object of a function that was noted last, or that is being evaluated
    uint32_t const_strings_placed; // none of the tables' const_strings has a place in .rodata from here on
    uint32_t const_image_used;
    uint32_t const_image_reloc_count;
    uint32_t const_image_note_count;
    uint32_t const_lane_used;
    uint32_t const_not_null_count; // one more than there is room for if some are missing
    uint32_t const_wanted[16]; // const_locals that the initializer being evaluated needs, from 0 on
    uint32_t const_wanted_count;
    bool const_resolving;      // an initializer is being evaluated for a constant expression
    bool const_undecided;      // a __builtin_constant_p that counts was 0, which an optimizer could still find to be 1
    uint8_t const_asking;      // the calls of __builtin_constant_p around the operand that is being read apart (wf_ce_asks_apart_cold)
    bool const_locals_wait;    // one of const_locals may still have to be
    bool const_unsure;         // the evaluator of integers met what it doesn't check the type of (wf_const_by_integers_cold)
    bool const_image_open;     // a `const` object of a function is evaluated, whose bytes no section keeps
    bool init_keeps_notes;     // the object being initialized is one whose value can be read, so its notes stay
    WfTypeCode code_before; // the code that wf_declare_ty_extra replaced
    uint32_t defs_end;      // behind the last of this tile's tokens that defined a tag or an enumerator (wf_defines_first)
    // The last '#' that wf_hash_starts_line_cold lexed up to: a place outside comments and literals, from which its next
    // look goes on (#5912). A source arena offset, 0 for none; reset with each unit.
    uint32_t lex_hash_pos;
    // The unit's always_inline functions (compiler/lower_always_inline.c, #5830), mapped by the first call of one. The
    // state holds for the unit whose number it has.
    struct WfAlwaysInline* always_inline;
    uint32_t always_inline_unit;
    // Which of data_relocs lies in each 8 bytes of data_sec, for a value that replaces an earlier one (#6254): its number
    // from 1 on. It has those numbered above data_reloc_index_lo, up to data_reloc_index_hi, and none when they are equal;
    // other entries are left over. In use once the unit's searches have looked at BUSTER_WF_DATA_RELOC_LOOKS relocations, which
    // data_reloc_looks counts.
    uint32_t* data_reloc_index;
    uint32_t data_reloc_looks;
    uint32_t data_reloc_index_lo;
    uint32_t data_reloc_index_hi;
    // Where the stack stood when the engine was initialized, on the thread that lowers, and how much of it may be in use
    // when a deferred struct body is parsed (wf_stack_room_cold, #5443).
    uintptr_t stack_base;
    uintptr_t stack_room;
    // How often the unit's code has taken the address of a function that it had not defined yet, or of any in the optimizer
    // (#6106): 0 says that wf_outside_addresses_cold has nothing to do for functions.
    uint32_t outside_fns;
    uint32_t outside_fns_seen; // how many of those wf_mark_null_tests has looked at (#6423)
    uint32_t null_tests;       // and marked, for wf_settle_null_tests
    // Code that can't run (compiler/lower_dead_code.c, #6319).
    WfDeadMark dead_mark;
    bool dead;               // the code from dead_mark on is taken back
    uint32_t fn_dead_mops;   // the function's micro-ops that were
    uint32_t walk_base;      // the control frames that a walk over statements leaves alone: the sentinel, and those around dead ones
    uint32_t stmt_p;         // where the expression statement that is being read starts, else UINT32_MAX or before the last `;`
    uint32_t no_return_p;    // behind its `;`, which wf_end_no_return_cold hid from the statement's reader, or 0
    uint64_t last_mop;       // the last micro-op before the last flush
    uint16_t decl_own_link;  // decl_link_attrs that only the declarator before the comma has: wf_next_declarator
    uint16_t decl_target_idx; // interned target(...) spec index for current declarator (#6252)
    uint16_t cur_fn_target_idx; // interned target(...) spec index for active caller body (#6252)
    uint32_t cur_fn_target_name_id; // caller function name for nested always_inline target diagnostics (#6252)
    uint8_t* fn_target_bits; // per-ident target(...) AVX/AVX-512F bits, lazily mapped on first use (#6793)
    uint16_t* fn_target_idx; // per-ident interned target(...) spec index, lazily mapped with fn_target_bits (#6252)
    uint32_t fn_target_max;
    WfTargetSpec* target_specs; // deduplicated target(...) specs across engine lifetime (#6252)
    uint32_t target_spec_count;
    uint32_t target_spec_cap;
    WfTargetMask tu_target_mask; // unit baseline target features from -march= / -m<isa> (#6252)
    uint32_t* dead_names;    // functions that code taken back named: wf_note_dead_name_cold
    uint32_t dead_name_count;
    uint32_t dead_name_cap;
    WfSwitchCaseHi* switch_cases_hi; // lazy 2048-entry high 64-bit halves for __int128 switches (#6239)
    void* b1_switch_i128_cases; // lazy 2048-entry B1 case pool for __int128 switches (#6239)
    // The operands that wait in the integer constants being read (wf_eval_const_expr_named_cold), WfConsts: one stack for an
    // expression and those inside its types, `sizeof(int[sizeof(int[...` among them, whose readers call one another.
    uint32_t const_waiting;
    uint32_t inl_prefix_gen;
    // The files that the driver was given to compile, which no output may replace (wf_may_write_over), and the one that is
    // being compiled.
    char* const* in_files;
    const char* in_file;
    uint64_t* in_ids; // wf_file_id of each, made when an output first has a reason to ask
    uint32_t in_file_count;
    uint8_t in_looks; // how often wf_is_elf_file_cold was asked
    uint8_t in_doubt; // BUSTER_WF_IN_* bits: 0 if their names, as far as they have been opened, tell them from any output
    bool in_stream; // the source that was read last is a pipe or the like, whose text can't be read again (#6517)
    // Main tile pointer for zero-copy in-tile lazy reads (#6506). Written once at init.
    WfTile* main_tile;
    WfTile own_tile; // main_tile and lazy_tile of a unit that a process compiles alone
    WfTile own_lazy_tile;
    uint32_t dirty_sink; // the slot behind its lists of names to clear, which nothing clears
    // Extra per-instruction .eh_frame events (#6568, M5 of #6180). Allocated when the first comes.
    WfEhEvent* eh_events;
    uint32_t eh_event_count;
    uint32_t eh_event_cap;
    WfEhPending* eh_pending;
    uint32_t eh_pending_count;
    uint32_t eh_pending_cap;
    uint32_t l2_mask;
    uint32_t l2_used;
    uint32_t memb_rshift;
    uint32_t member_l1_shift; // from a hash to its entry of member_l1
    uint32_t memb_mask;
    uint32_t memb_used;
    uint32_t memb_grow_limit;
    uint32_t label_off_cap;
    void* memb_heap_raw;
    uint64_t memb_heap_sz;
    const WfMemoryMap* memory_map; // what tables there are (tables.c)
    void* elf_scratch; // the queued mops' place, for a WfElfScratch: no code waits any more when the object is written
    uint32_t vfs_base;
    uint32_t src_head_end; // where the main file's text and the strings behind it have to end in src
    bool static_front;
    WfJumpFacts jumps;
    // Headers on demand in a batch (demand.c). wf_compile_unit sets dm_items and dm_full.
    bool demand_off; // their declarations always come in full (--no-demand)
    bool dm_items;   // the index has their declarations, for this unit or a later one
    bool dm_full;    // none of them waits in this unit
    bool dm_bloom_full; // defined_bloom has every bit
    uint32_t dm_path;   // the path of hdr_replay_var's header in src, UINT32_MAX when it isn't known
    uint32_t dm_edge;   // the edge that hdr_replay_var stands for, + 1 (demand.c)
    uint32_t dm_fill; // the tile's tokens before the ones that are being lexed
    struct WfDemand* dm;
    uint32_t late_name_count; // of late_names. A table's are in the first 256 KiB, and here is room.
    uint32_t late_name_cap;
    uint32_t addr_taken_ids[64 + 16] __attribute__((aligned(64))); // whole rows of 16 are written, the last one with names too many
    WfSwitchFrame switch_stack[16];
    // Static-initializer string-literal storage reuse pool (#6591).
    WfRoStrPool ro_str;
    // Then arrays that a small unit writes to only at the start, a page or less for each start. call_leaf_vals puts three starts into one page.
    WfIncFrame inc_stack[BUSTER_WF_MAX_INC_DEPTH];
    WfVal call_leaf_vals[128 + 4]; // wf_call_plain_values writes four at a time
    WfCallLog call_log;
    WfStreamInit stream_init;
    uint32_t expr_ostk[BUSTER_WF_EXPR_STACK_CAP] __attribute__((aligned(64)));
    uint64_t is_macro_bits[BUSTER_WF_MAX_IDENTS / 64u] __attribute__((aligned(64)));
    WfCtrlFrame ctrl[BUSTER_WF_MAX_CONTROL];
    WfVal expr_vstk[BUSTER_WF_EXPR_STACK_CAP] __attribute__((aligned(64)));
    uint64_t defined_bloom[512] __attribute__((aligned(64)));
    uint64_t named_bloom[512] __attribute__((aligned(64))); // the same of all identifiers and waiting #defines, where they wait (wf_name_is_new)
    uint64_t is_defined_bits[BUSTER_WF_MAX_IDENTS / 64u] __attribute__((aligned(64)));
    uint32_t expr_cast_tys[BUSTER_WF_CAST_STACK_CAP] __attribute__((aligned(64)));
    uint32_t param_ids_ext[BUSTER_WF_MAX_PARAMS];
    uint32_t param_types_ext[BUSTER_WF_MAX_PARAMS];
    uint32_t pp_dep_capture_mids[64];
    const char* inc_dirs[BUSTER_WF_MAX_INC_DIRS];
    int inc_dir_fds[BUSTER_WF_MAX_INC_DIRS];
    const char* cli_undefs[64];
    char sys_inc_buf[8][128];
    uint32_t vec_type_cache[BUSTER_WF_MAX_VEC_TYPES];
    uint32_t vec_type_key[BUSTER_WF_MAX_VEC_TYPES]; // wf_lanes_key of each
    uint64_t member_l1_dirty[BUSTER_WF_MEMB_L1_SIZE / 64u];
    uint16_t snap_dirty_ids[128];
    // The runs of text without a directive in them that the lexer's last call read (wf_pp_place_of, #6213).
    WfLexRun lex_runs[BUSTER_WF_MAX_LEX_RUNS];
    uint32_t lex_run_count;
    WfOwnText own_text; // written for each unit, so it stands where the lexer has just written
    char fail_text[576]; // a failure that names its input (a header not found); fail_reason points here
    uint32_t pragma_weak_ids[BUSTER_WF_MAX_PRAGMA_WEAK];
    // Stable parameter scratch for definitions whose parameter list is parsed before `{` (K&R definitions,
    // #5614) or returns a function pointer: a flush of queued functions cannot clobber it.
    uint32_t def_param_ids[BUSTER_WF_MAX_PARAMS];
    uint32_t def_param_types[BUSTER_WF_MAX_PARAMS];
    WfInitFn init_fns[BUSTER_WF_MAX_INIT_FNS];
    uint32_t dead_names_first[BUSTER_WF_DEAD_NAMES_FIRST]; // enough for most units, which then need no new page
    WfSwitchKnown switch_known[16]; // by switch_stack's index
    uint8_t ctrl_leaves[BUSTER_WF_MAX_CONTROL]; // by control frame: BUSTER_WF_LEAVES_* of the jumps in its statement
    WfHdrCont inc_cont[BUSTER_WF_MAX_INC_DEPTH];
    uint32_t inc_cont_top; // the unit used none behind this one
    uint64_t inc_dir_bloom[BUSTER_WF_MAX_INC_DIRS][16];
    uint64_t inc_dir_absent[BUSTER_WF_MAX_INC_DIRS]; // a first part of headers' paths that isn't there (wf_pp_path_part)
    uint64_t inc_dir_missed[BUSTER_WF_MAX_INC_DIRS]; // the first part of the last header missed there, UINT64_MAX when one was found to exist
    // The names behind waiting functions: the table's columns, where there is room.
    WfLateName* late_names; // in the file's order
    uint32_t* late_ids;     // whose names they are
    uint32_t* late_behind;  // HELD above BUSTER_WF_LATE_FNS_BITS bits for FNS
    uint32_t* late_hidden;  // the rows that the body being read hides
    uint32_t* late_least;   // of each 64 of late_ids, the least, while the held-back bodies are read. It has a byte for each row.
    WfAttrMemo attr_memos[BUSTER_WF_ATTR_MEMOS];
    WfAttrMemo tail_memos[BUSTER_WF_TAIL_MEMOS]; // the same for all the lists behind a function's parameters
    WfPhraseMemo phrase_memos[BUSTER_WF_PHRASE_MEMOS]; // what the tokens before a declared name mean, in any unit
    uint16_t l2_dirty_sets[4096];
    uint16_t memb_dirty_sets[2048];
    // Tile-local `static inline` prefix cache for wf_fs_inline_run (compiler/lower_decl_phrase.c, #6506).
    WfFsInlPrefix inl_prefixes[BUSTER_WF_INL_PREFIXES];
    uint64_t expr_sc_meta[BUSTER_WF_EXPR_STACK_CAP] __attribute__((aligned(64)));
    // For each value of expr_vstk that is the first operand of a `&&`, `||` or `?:`, the token behind that operator (wf_val_folded_cold).
    uint64_t expr_at[BUSTER_WF_EXPR_STACK_CAP + 1u];
    WfGotoLabel goto_labels[BUSTER_WF_MAX_GOTO_LABELS];
    uint32_t ctrl_cont_lbl[BUSTER_WF_MAX_CONTROL];
    WfSymAlias sym_aliases[BUSTER_WF_MAX_SYM_ALIASES];
    // The data of raw tokens (tile->buf1_data) is dead before the lowering can come to a constant expression. Nothing else may be kept there.
    union
    {
        _Alignas(16) uint8_t const_stack[BUSTER_WF_CONST_POOL * BUSTER_WF_CONST_BYTES];
        _Alignas(64) uint32_t raw_payload[BUSTER_WF_RAW_SPACE];
    };
    // How far these are in use differs, but a unit with headers, whose first 2 MiB are one huge page, has all of them there. undo is the
    // first of which it has only the start there (BUSTER_WF_ENGINE_HOT_BYTES), and few units need what comes behind it.
    uint32_t undo_at[BUSTER_WF_MAX_UNDO]; // by an entry of undo: one more than the token that declared the name (wf_declare_local), 0 for none
    WfUndo undo[BUSTER_WF_MAX_UNDO];
    WfLabelDataFixup label_data_fixups[BUSTER_WF_MAX_LABEL_DATA_FIXUPS];
    // Local struct/union/enum tag bindings and their lexical scopes.
    WfTagUndo tag_undo[BUSTER_WF_MAX_TAG_UNDO];
    // Objects that were declared before their type was complete, arrays without a size, and what asks for an alignment above 16.
    WfLateObject late_objects[BUSTER_WF_MAX_LATE_OBJECTS];
    WfCleanup cleanups[BUSTER_WF_MAX_CLEANUPS];
    WfStatementNames statements[BUSTER_WF_MAX_STATEMENT_NAMES];
    uint16_t cleanup_ctrl_sp[BUSTER_WF_MAX_CLEANUPS]; // by cleanup: ctrl_sp and the bytes pushed where it was declared (#6253)
    uint32_t cleanup_push_bytes[BUSTER_WF_MAX_CLEANUPS];
    // The object whose static initializer is being evaluated in data_sec, which its own initializer may name before
    // its binding and symbol exist (`static const S s = { &s.f[1] }`, #5577): its identifier (0 for none), type,
    // offset in data_sec, and whether it is a static local, which has no symbol until its initializer is done.
    WfInitRep init_reps[BUSTER_WF_INIT_REPS]; // of the frames and scalars being initialized, the innermost last
    WfRawReloc raw_relocs[BUSTER_WF_MAX_RAW_RELOCS];
    uint32_t fn_align_vals[BUSTER_WF_MAX_FN_ALIGNS];
    uint32_t fn_align_ids[BUSTER_WF_MAX_FN_ALIGNS];
    WfSecObj sec_objs[BUSTER_WF_MAX_SEC_OBJS];
    uint16_t t1s_dirty_sets[2048];
    WfMacroSaved pp_macro_stack[BUSTER_WF_MAX_PUSH_MACROS];
    uint64_t cond_ran_du_hash[BUSTER_WF_CH_MAX][BUSTER_WF_CH_DU_MAX];
    char src_dir_path[8][256];
    char out_dir_path[8][256];
    // Constants that no 32-bit immediate holds, for -O0's dead code (#6454).
    struct
    {
        WfVal val;
        uint32_t mop_end;
        uint32_t flush_gen;
        uint32_t scope_gen;
        uint8_t is_temp_slot;
        _Alignas(16) uint8_t c_bytes[BUSTER_WF_CONST_BYTES];
    } const_vals[BUSTER_WF_CONST_VAL_CAP];
    // Questions about types that are being answered, one inside the other (wf_type_asked).
    struct WfTypeWalk* type_walk; // the stacks of the outermost, which those inside it use, too
    uint32_t type_depth;
    WfTypeLog type_log;
    void* type_log_pages; // its mapping, or NULL
    uint32_t type_answer_count;
    uint32_t type_reason_bytes;
    uint32_t type_questions; // begun so far. These and the next four are for wf_test_type_work, too
    uint32_t type_walks;     // of wf_type_walk_expr: the operands of these, a call's arguments and subscripts
    uint32_t type_lookups;   // for answers
    uint32_t type_probes;    // answers that these looked at
    uint32_t type_kept;      // answers
    uint32_t type_slices;    // how often the buffer for bodies that wait has got other tokens
    // The names whose definitions have a place, in the text's order: `int f() { ... }` (wf_note_place_cold). The first
    // BUSTER_WF_FEW_PLACES are here, and with more of them all are in places.
    uint32_t place_count;
    uint32_t places_indexed; // of those in places
    uint32_t few_places[BUSTER_WF_FEW_PLACES];
    WfPlaces* places; // mapped when it is needed
    uint32_t const_depth;    // readings of constant expressions inside one another, by wf_ce_expr_cold
    // The conversions without a cast that are allowed (BUSTER_WF_ALLOW_*): by the command line, and by `#pragma GCC diagnostic` as the preprocessor has
    // it, with what its pushes keep.
#define BUSTER_WF_PP_ALLOWED_DEPTH 64u
    uint8_t allowed_conversions;
    uint8_t pp_allowed;
    uint8_t pp_allowed_stk[BUSTER_WF_PP_ALLOWED_DEPTH];
    uint32_t pp_allowed_sp;
    // Shared diagnostic policy and lazy pending-warning buffer (#6493). At the tail so no hot field moves.
    struct WfDiagBuf* diag_buf;
    struct WfDiagSrcMap* diag_src;
    uint8_t diag_pedantic;
    uint8_t diag_uneval_depth;
    bool fail_from_diag;
    bool diag_decl_extension;
    bool diag_fn_extension;
    bool diag_fail_alloc;
    uint32_t diag_fn_floor; // enclosing function body's '{' + 1, or 0 at file scope
    // Which operand a store changes (compiler/lower_place.c). At the tail so no hot field moves.
    // What the statement has had so far that a store or a `&` asks about: the codes of its names' and members' types taken together, and BUSTER_WF_PLACE_ODD to _REGISTER.
    uint32_t place_mark;
    uint32_t place_start; // place_mark where a statement begins: whether a declaration of the function had a `register`
    uint32_t place_value_end; // how far the walk had read when it applied the last cast or sign: a `&` that it applies there takes that value's address
    uint32_t place_end;      // how far the walk has read where it applies a prefix operator or a cast
    // The parameters with it of functions that have a body: a set of their names behind their functions', and of each such function's name alone (wf_place_register_slot).
    uint64_t* place_register_set;
    uint32_t place_register_cap; // a power of two, or 0
    uint32_t place_register_count;
    uint32_t place_fn;        // the function whose body is being read, one that -O0 expands included
    // The members with a `const` in their types.
    bool place_own;        // whether one of them is `const` itself: nothing else of a member counts in `x->y = 1`, and most units have none
    bool place_marked;     // whether place_member has any
    uint32_t place_whole[BUSTER_WF_PLACE_WHOLES]; // structs and unions that are known to have no `const` member, by the last bits of their numbers
    uint32_t place_fields; // so many of struct_fields have been looked at for it
    uint32_t place_member[BUSTER_WF_PLACE_MEMBERS / 16u] __attribute__((aligned(64))); // BUSTER_WF_PLACE_OWN and _BELOW, two bits for each name (wf_place_member_bits)
    // The names behind waiting functions (late_names), at the tail so that no other field moves.
    uint32_t late_watch __attribute__((aligned(64))); // the names up to this identifier are noted when they are declared: all while functions are queued, else those up to held_ident, and none of a body's
    uint32_t late_name_moves; // how often rows have got other places, or the names of a unit began
    uint32_t held_ident; // the last identifier, by number, in the held-back functions: they are numbered as they appear, so what appears behind those bodies has a higher number
    uint32_t last_held;  // the last identifier, by number, in the function that was held back last
#if BUSTER_WF_CXX
    CxxUnit cxx;
#endif
};

// The I-th entry of fn_fixups. They stand in descending order, so that the first are next to the small fields.
static inline WfFnSymFixup* wf_fn_fixup(WfEngine* eng, uint32_t i)
{
    return &eng->fn_fixups[BUSTER_WF_MAX_FN_FIXUPS - 1u - i];
}

// The C17 type of a floating literal in the f64 pool: double, float, or long double.
static inline uint32_t wf_f64_literal_type(const WfEngine* eng, uint32_t fid)
{
    uint32_t result = wf_ty_float(true);
    if (fid < eng->f64_count)
    {
        const uint8_t kind = eng->f64_kind[fid];
        if (kind == WF_FLOAT_LIT_FLOAT)
        {
            result = wf_ty_float(false);
        }
        else if (kind == WF_FLOAT_LIT_LONG_DOUBLE)
        {
            result = wf_ty_ldouble();
        }
        else if (kind == WF_FLOAT_LIT_FLOAT128)
        {
            result = wf_ty_float128();
        }
    }
    return result;
}

// The value of a binary128 literal.
static inline WfF128 wf_f64_literal_float128(const WfEngine* eng, uint32_t fid)
{
    WfF128 result = { 0 };
    if (fid < eng->f64_count && eng->f64_kind[fid] == WF_FLOAT_LIT_FLOAT128 && eng->f64_pool[fid] < eng->f128_lit_count)
    {
        result = eng->f128_lit_pool[eng->f64_pool[fid]];
    }
    return result;
}

// Whether a floating literal holds positive zero, for a braced zero initializer.
static inline bool wf_f64_literal_is_zero(const WfEngine* eng, uint32_t fid)
{
    bool zero = false;
    if (fid < eng->f64_count)
    {
        const uint8_t kind = eng->f64_kind[fid];
        if (kind == WF_FLOAT_LIT_LONG_DOUBLE)
        {
            zero = eng->f64_pool[fid] == 0u && eng->f64_ld_hi[fid] == 0u;
        }
        else if (kind == WF_FLOAT_LIT_FLOAT128)
        {
            const WfF128 q = wf_f64_literal_float128(eng, fid);
            uint64_t w[2];
            memcpy(w, &q, 16u);
            zero = (w[0] | w[1]) == 0u;
        }
        else if (kind == WF_FLOAT_LIT_FLOAT)
        {
            zero = (uint32_t)eng->f64_pool[fid] == 0u;
        }
        else
        {
            zero = eng->f64_pool[fid] == 0u;
        }
    }
    return zero;
}

static inline WfF80 wf_f64_literal_ldouble(const WfEngine* eng, uint32_t fid)
{
    WfF80 result = { 0 };
    if (fid < eng->f64_count)
    {
        result = wf_ldouble_join(eng->f64_pool[fid], eng->f64_ld_hi[fid]);
    }
    return result;
}

BUSTER_WF_PRESERVE_COLD static uint32_t wf_ty_fnptr_sig_cold(WfEngine* eng, uint32_t ret_ty, uint32_t sig_idx);
BUSTER_WF_PRESERVE_COLD static uint32_t wf_ty_fnptr_from_params_cold(
    WfEngine* eng, uint32_t ret_ty, const uint32_t* pwords, uint32_t nparams, bool is_variadic, bool is_open);
BUSTER_WF_PRESERVE_COLD static uint32_t wf_ty_fnptr_fn_bind_cold(WfEngine* eng, uint32_t id, WfBind bind);
BUSTER_WF_PRESERVE_COLD static uint32_t wf_parse_fnptr_type_cold(
    WfEngine* eng, uint32_t ret_ty, uint32_t lp, uint32_t limit, uint32_t* out_next);

#if BUSTER_WF_OPT
static inline void wf_opt_bind_changes(WfEngine* eng, uint32_t id, WfBind val);
static inline void wf_opt_name_changes(WfEngine* eng, uint32_t id);
static inline void wf_opt_proto_changes(WfEngine* eng, uint32_t id, uint16_t val);
static inline void wf_opt_struct_completes(WfEngine* eng, uint32_t sid, uint32_t tag);
static uint32_t wf_opt_later_tag_cold(WfEngine* eng, uint32_t id);
static bool wf_opt_keeps_sig(const WfEngine* eng, uint32_t id, uint32_t sig, uint32_t nparams, bool is_variadic);
static uint32_t wf_opt_names_for(WfEngine* eng, uint32_t fi);
static uint32_t wf_opt_names_in_body(WfEngine* eng, uint32_t fi);
static void wf_opt_own_names(WfEngine* eng, const uint8_t* kinds, const uint32_t* datas, uint32_t n);
static inline bool wf_opt_struct_is_late(const WfEngine* eng, uint32_t sid);
static void wf_opt_store_names(WfEngine* eng);
static void wf_opt_note_attributes(WfEngine* eng, uint32_t id, uint32_t link);
static inline bool wf_opt_changes_later(const WfEngine* eng, uint32_t id);
static inline uint32_t wf_opt_stored_functions(const WfEngine* eng);
static inline uint32_t wf_opt_reading_function(const WfEngine* eng);
static inline bool wf_opt_should_capture(const WfEngine* eng);
BUSTER_WF_COLD static void wf_opt_seed_predefs_cold(WfEngine* eng, WfOptPredefKey key);
BUSTER_WF_COLD static uint32_t wf_opt_wide_class_cold(WfEngine* eng, uint32_t sid, bool* in_array);
BUSTER_WF_COLD static void wf_opt_apply_pragma_stdc_cold(WfEngine* eng, uint32_t code);
BUSTER_WF_COLD static bool wf_opt_rename_fn_cold(WfEngine* eng, uint32_t old_id, uint32_t new_id);
static bool wf_opt_capture_fn_cold(
    WfEngine* eng, uint32_t name_id, uint32_t wf_ret_ty, uint32_t wf_fn_flags,
    const uint32_t* pids, const uint32_t* ptys, uint32_t nparams, bool is_variadic,
    bool is_weak, uint32_t decl_flags, bool keep_fn, uint32_t body_start, uint32_t body_end,
    bool is_deferred_inline, bool params_lazy, uint32_t lazy_param_off, uint32_t lazy_param_len,
    bool c99_inline_only, bool kr_definition, WfParamMask kr_promoted_mask);
#endif

static inline uint8_t wf_c_std_effective(uint8_t c_std)
{
    return c_std == WF_C_STD_DEFAULT ? WF_C_STD_17 : c_std;
}

// Trigraphs (C17 5.2.1.1) are replaced in strict ISO modes prior to C23, and removed in C23.
static inline bool wf_pp_trigraphs_enabled(const WfEngine* eng)
{
    return eng->pp_strict_ansi && wf_c_std_effective(eng->pp_c_std) < WF_C_STD_23;
}

// Records that pool entry id of arr (eng->i64_src or eng->f64_src) is spelled at eng->src[off] (#5448).
static inline void wf_lit_src_put(const WfEngine* eng, uint64_t* arr, uint32_t id, uint32_t off)
{
    arr[id] = ((uint64_t)(eng->warm_reset_count + 1u) << 32) | (uint64_t)off;
}

// off when the n bytes at text are also the bytes at eng->src[off], which then spells that literal; else UINT32_MAX.
// A directive's tokens may be lexed from a copy of the line (#5448).
static inline uint32_t wf_lit_src_at(const WfEngine* eng, const uint8_t* text, uint32_t off, uint32_t n)
{
    const bool same = (uint64_t)off + n <= eng->src_arena_cap && memcmp(text, eng->src + off, n) == 0;
    return same ? off : UINT32_MAX;
}

// Whether pool entry id of arr has a spelling this unit recorded; stores its offset to *off.
static inline bool wf_lit_src_get(const WfEngine* eng, const uint64_t* arr, uint32_t id, uint32_t* off)
{
    const uint64_t v = arr[id];
    *off = (uint32_t)v;
    return (uint32_t)(v >> 32) == eng->warm_reset_count + 1u;
}

static inline __attribute__((always_inline)) void wf_note_snap_id(WfEngine* eng, uint32_t id)
{
    if (BUSTER_UNLIKELY(id != 0u && id <= eng->snap_id_hwm))
    {
        if (BUSTER_LIKELY(!eng->snap_mac_dirty && id < 65535u && eng->snap_dirty_id_cnt < 128u))
        {
            eng->snap_dirty_ids[eng->snap_dirty_id_cnt++] = (uint16_t)id;
        }
        else
        {
            eng->snap_mac_dirty = true;
        }
    }
}

static inline __attribute__((always_inline)) void wf_note_snap_mid(WfEngine* eng, uint32_t mid)
{
    if (BUSTER_UNLIKELY(mid != 0u && mid <= eng->snap_mac_hwm))
    {
        if (BUSTER_LIKELY(!eng->snap_mac_dirty && mid < 65535u && eng->snap_dirty_mid_cnt < 64u))
        {
            eng->snap_dirty_mids[eng->snap_dirty_mid_cnt++] = (uint16_t)mid;
        }
        else
        {
            eng->snap_mac_dirty = true;
        }
    }
}

static inline __attribute__((always_inline)) void wf_note_mac_mut(WfEngine* eng, uint32_t mid, uint32_t id)
{
    wf_note_snap_mid(eng, mid);
    wf_note_snap_id(eng, id);
}

static inline uint32_t wf_ino_hash(uint64_t dev, uint64_t ino)
{
    const uint64_t x = (ino ^ (dev * UINT64_C(0x9e3779b97f4a7c15))) * UINT64_C(0xbf58476d1ce4e5b9);
    return (uint32_t)(x ^ (x >> 32));
}

static inline int32_t wf_hdr_ino_find(const WfEngine* eng, uint64_t dev, uint64_t ino)
{
    int32_t hit = -1;
    const uint16_t* const ht = eng->hdr_ino_ht;
    const WfHdrCacheEntry* const hc = eng->hdr_cache;
    uint32_t slot = wf_ino_hash(dev, ino) & (BUSTER_WF_HDR_HT_SIZE - 1u);
    for (uint32_t pr = 0u; pr < BUSTER_WF_HDR_HT_SIZE; pr += 1u)
    {
        const uint16_t e = ht[slot];
        if (e == 0u)
        {
            break;
        }
        const uint32_t idx = (uint32_t)(e - 1u);
        if (hc[idx].dev == dev && hc[idx].ino == ino)
        {
            hit = (int32_t)idx;
            break;
        }
        slot = (slot + 1u) & (BUSTER_WF_HDR_HT_SIZE - 1u);
    }
    return hit;
}

static inline void wf_hdr_ino_put(WfEngine* eng, uint32_t cidx, uint64_t dev, uint64_t ino)
{
    uint16_t* const ht = eng->hdr_ino_ht;
    uint32_t slot = wf_ino_hash(dev, ino) & (BUSTER_WF_HDR_HT_SIZE - 1u);
    while (ht[slot] != 0u)
    {
        slot = (slot + 1u) & (BUSTER_WF_HDR_HT_SIZE - 1u);
    }
    ht[slot] = (uint16_t)(cidx + 1u);
    eng->hdr_ino_slots[cidx] = (uint16_t)slot;
}

static inline int32_t wf_hdr_ang_find(const WfEngine* eng, const char* name, uint32_t nlen, uint32_t nhash)
{
    int32_t hit = -1;
    const uint16_t* const ht = eng->hdr_ang_ht;
    const WfHdrCacheEntry* const hc = eng->hdr_cache;
    const uint8_t* const sa = eng->src_arena;
    uint32_t slot = nhash & (BUSTER_WF_HDR_HT_SIZE - 1u);
    for (uint32_t pr = 0u; pr < BUSTER_WF_HDR_HT_SIZE; pr += 1u)
    {
        const uint16_t e = ht[slot];
        if (e == 0u)
        {
            break;
        }
        const uint32_t idx = (uint32_t)(e - 1u);
        const WfHdrCacheEntry* const ce = &hc[idx];
        if (ce->req_angled && ce->req_hash == nhash && (uint32_t)ce->req_len == nlen &&
            memcmp(sa + ce->req_off, name, nlen) == 0)
        {
            hit = (int32_t)idx;
            break;
        }
        slot = (slot + 1u) & (BUSTER_WF_HDR_HT_SIZE - 1u);
    }
    return hit;
}

static inline void wf_hdr_ang_put(WfEngine* eng, uint32_t cidx, uint32_t nhash)
{
    if (BUSTER_LIKELY(eng->hdr_ang_count < eng->hdr_cap))
    {
        uint16_t* const ht = eng->hdr_ang_ht;
        uint32_t slot = nhash & (BUSTER_WF_HDR_HT_SIZE - 1u);
        while (ht[slot] != 0u)
        {
            slot = (slot + 1u) & (BUSTER_WF_HDR_HT_SIZE - 1u);
        }
        ht[slot] = (uint16_t)(cidx + 1u);
        eng->hdr_ang_slots[eng->hdr_ang_count++] = (uint16_t)slot;
    }
}

static inline void wf_hdr_ht_clear(WfEngine* eng)
{
    const uint32_t hc = eng->hdr_cache_count;
    if (hc > 0u)
    {
        uint16_t* const ht = eng->hdr_ino_ht;
        const uint16_t* const sl = eng->hdr_ino_slots;
        for (uint32_t i = 0u; i < hc; i += 1u)
        {
            ht[sl[i]] = 0u;
        }
    }
    const uint32_t ac = eng->hdr_ang_count;
    if (ac > 0u)
    {
        uint16_t* const ht = eng->hdr_ang_ht;
        const uint16_t* const sl = eng->hdr_ang_slots;
        for (uint32_t i = 0u; i < ac; i += 1u)
        {
            ht[sl[i]] = 0u;
        }
    }
    eng->hdr_ang_count = 0u;
}

static inline int32_t wf_vfs_ino_find(const WfEngine* eng, uint64_t dev, uint64_t ino)
{
    int32_t hit = -1;
    const uint16_t* const ht = eng->vfs_ino_ht;
    const WfVfsEntry* const ve = eng->vfs_entries;
    const uint32_t mask = eng->vfs_ht_mask;
    uint32_t slot = wf_ino_hash(dev, ino) & mask;
    for (uint32_t pr = 0u; pr <= mask; pr += 1u)
    {
        const uint16_t e = ht[slot];
        if (e == 0u)
        {
            break;
        }
        const uint32_t idx = (uint32_t)(e - 1u);
        if (ve[idx].dev == dev && ve[idx].ino == ino)
        {
            hit = (int32_t)idx;
            break;
        }
        slot = (slot + 1u) & mask;
    }
    return hit;
}

static inline void wf_vfs_ino_put(WfEngine* eng, uint32_t vidx, uint64_t dev, uint64_t ino)
{
    uint16_t* const ht = eng->vfs_ino_ht;
    const WfVfsEntry* const ve = eng->vfs_entries;
    const uint32_t mask = eng->vfs_ht_mask;
    uint32_t slot = wf_ino_hash(dev, ino) & mask;
    bool exists = false;
    for (uint32_t pr = 0u; pr <= mask; pr += 1u)
    {
        const uint16_t e = ht[slot];
        if (e == 0u)
        {
            break;
        }
        const uint32_t idx = (uint32_t)(e - 1u);
        if (ve[idx].dev == dev && ve[idx].ino == ino)
        {
            exists = true;
            break;
        }
        slot = (slot + 1u) & mask;
    }
    if (!exists)
    {
        ht[slot] = (uint16_t)(vidx + 1u);
    }
}

static inline void wf_set_ident_sym_idx(WfEngine* eng, uint32_t id, uint32_t sym_idx)
{
    uint32_t* const syms = eng->ident_sym_idx;
    if (BUSTER_UNLIKELY(eng->sym_dirty_count <= 2048u))
    {
        if (BUSTER_LIKELY(syms[id] == 0u))
        {
            if (BUSTER_LIKELY(sym_idx != 0u))
            {
                const uint32_t cnt = eng->sym_dirty_count;
                if (BUSTER_LIKELY(cnt < 2048u))
                {
                    eng->sym_dirty_ids[cnt] = id;
                    eng->sym_dirty_count = cnt + 1u;
                }
                else
                {
                    eng->sym_dirty_count = 2049u;
                }
            }
        }
    }
    syms[id] = sym_idx;
}

// struct/union/enum tags share tag_struct_id[]: a struct's tag is its struct id, a union's sets bit 30 as well, and an
// enumeration's sets bit 31 and has the enum's number below. In the bits between, a tag of the file has how many prototypes had been stored
// when it was declared. Local lexical scopes live on tag_undo.
#define BUSTER_WF_TAG_ENUM_BIT UINT32_C(0x80000000)
#define BUSTER_WF_TAG_UNION_BIT UINT32_C(0x40000000)
#define BUSTER_WF_TAG_KIND_MASK (BUSTER_WF_TAG_ENUM_BIT | BUSTER_WF_TAG_UNION_BIT)
#define BUSTER_WF_TAG_SID_MASK UINT32_C(0x1fff)
#define BUSTER_WF_TAG_PROTOS_SHIFT 14u
#define BUSTER_WF_TAG_PROTOS_MASK UINT32_C(0x3fffc000)
_Static_assert(BUSTER_WF_TYPE_NUMBER_MASK < 1u << BUSTER_WF_TAG_PROTOS_SHIFT, "an enum's number stays below the prototypes");

// How many structs and rows of types there are, the rows in the high half: a tag with a higher number is declared behind this. Never 0.
static inline uint32_t wf_tags_known(const WfEngine* eng)
{
    return eng->struct_count | eng->type_row_count << 16;
}

// One more than lazy_proto_count where the current function stood: a lazy prototype with a higher or equal index is behind it (#6732).
static inline uint32_t wf_protos_known(const WfEngine* eng)
{
    return eng->protos_known != 0u ? eng->protos_known : eng->lazy_proto_count + 1u;
}

// The same for place_count.
static inline uint32_t wf_places_known(const WfEngine* eng)
{
    return eng->places_known != 0u ? eng->places_known : eng->place_count + 1u;
}

static inline bool wf_proto_is_known(const WfEngine* eng, uint16_t pidx)
{
    return pidx != 0u && (eng->protos_known == 0u || (uint32_t)pidx < eng->protos_known);
}

static inline uint32_t wf_tag_pack_record(uint32_t sid, bool is_union)
{
    return (sid & BUSTER_WF_TAG_SID_MASK) | (is_union ? BUSTER_WF_TAG_UNION_BIT : 0u);
}

// The struct id of the tag whose value is val, or 0 unless that is a union's, if IS_UNION, or a struct's.
static inline __attribute__((always_inline)) uint32_t wf_tag_record_sid(uint32_t val, bool is_union)
{
    const uint32_t sid = (val & ~BUSTER_WF_TAG_PROTOS_MASK) ^ ((uint32_t)is_union << 30);
    return sid <= BUSTER_WF_TAG_SID_MASK ? sid : 0u;
}

static inline uint32_t wf_tag_pack_enum(uint32_t number)
{
    return BUSTER_WF_TAG_ENUM_BIT | number;
}

static inline uint32_t wf_tag_struct_sid_value(uint32_t val)
{
    return (val & BUSTER_WF_TAG_ENUM_BIT) != 0u ? 0u : val & BUSTER_WF_TAG_SID_MASK;
}

static inline uint32_t wf_tag_struct_sid(const WfEngine* eng, uint32_t tid)
{
    return wf_tag_struct_sid_value(eng->tag_struct_id[tid]);
}

// The number of the enum whose tag has val, or 0 for any other tag.
static inline uint32_t wf_tag_enum_number(uint32_t val)
{
    return (val & BUSTER_WF_TAG_ENUM_BIT) != 0u ? val & BUSTER_WF_TYPE_NUMBER_MASK : 0u;
}

// The file declares the tag tid.
static inline void wf_set_tag_struct_id(WfEngine* eng, uint32_t tid, uint32_t tag)
{
    uint32_t* const tags = eng->tag_struct_id;
    const uint32_t val = tag | (eng->lazy_proto_count < 0xffffu ? eng->lazy_proto_count : 0xffffu) << BUSTER_WF_TAG_PROTOS_SHIFT;
    if (BUSTER_UNLIKELY(eng->tag_dirty_count <= 1024u))
    {
        if (BUSTER_LIKELY(tags[tid] == 0u))
        {
            if (BUSTER_LIKELY(val != 0u))
            {
                const uint32_t cnt = eng->tag_dirty_count;
                if (BUSTER_LIKELY(cnt < 1024u))
                {
                    eng->tag_dirty_ids[cnt] = tid;
                    eng->tag_dirty_count = cnt + 1u;
                }
                else
                {
                    eng->tag_dirty_count = 1025u;
                }
            }
        }
    }
#if BUSTER_WF_OPT
    if (tags[tid] != val)
    {
        wf_opt_name_changes(eng, tid);
    }
#endif
    tags[tid] = val;
}

BUSTER_WF_PRESERVE_WARM_FE static void wf_note_late_name_warm(WfEngine* eng, uint32_t id);
BUSTER_WF_COLD_OZ static void wf_place_late_name_cold(WfEngine* eng, uint32_t proto);

// The name ID gets a binding, its first one if IS_NEW.
static inline __attribute__((always_inline)) void wf_note_late_name(WfEngine* eng, uint32_t id, bool is_new)
{
    if (BUSTER_UNLIKELY(id <= eng->late_watch) && is_new)
    {
        wf_note_late_name_warm(eng, id);
    }
}

static inline void wf_set_bind(WfEngine* eng, uint32_t id, WfBind val)
{
    WfBind* const binds = eng->binds;
    wf_note_late_name(eng, id, binds[id] == 0u && val != 0u);
    if (BUSTER_UNLIKELY(eng->bind_dirty_count <= 4096u))
    {
        if (BUSTER_LIKELY(binds[id] == 0u))
        {
            if (BUSTER_LIKELY(val != 0u))
            {
                const uint32_t cnt = eng->bind_dirty_count;
                if (BUSTER_LIKELY(cnt < 4096u))
                {
                    eng->bind_dirty_ids[cnt] = id;
                    eng->bind_dirty_count = cnt + 1u;
                }
                else
                {
                    eng->bind_dirty_count = 4097u;
                }
            }
        }
    }
#if BUSTER_WF_OPT
    wf_opt_bind_changes(eng, id, val);
#endif
    binds[id] = val;
}

// Rewrites a binding whose earlier value is already journaled by this declaration; adds no dirty/undo work.
static inline void wf_update_bind_quiet(WfEngine* eng, uint32_t id, WfBind val)
{
#if BUSTER_WF_OPT
    wf_opt_bind_changes(eng, id, val);
#endif
    eng->binds[id] = val;
}

static inline __attribute__((always_inline)) void wf_set_bind_inline(WfEngine* eng, uint32_t id, WfBind val)
{
    WfBind* const binds = eng->binds;
    wf_note_late_name(eng, id, binds[id] == 0u && val != 0u);
    if (BUSTER_UNLIKELY(eng->bind_dirty_count <= 4096u))
    {
        if (BUSTER_LIKELY(binds[id] == 0u))
        {
            if (BUSTER_LIKELY(val != 0u))
            {
                const uint32_t cnt = eng->bind_dirty_count;
                if (BUSTER_LIKELY(cnt < 4096u))
                {
                    eng->bind_dirty_ids[cnt] = id;
                    eng->bind_dirty_count = cnt + 1u;
                }
                else
                {
                    eng->bind_dirty_count = 4097u;
                }
            }
        }
    }
#if BUSTER_WF_OPT
    wf_opt_bind_changes(eng, id, val);
#endif
    binds[id] = val;
}

static inline void wf_set_ty_extra_full(WfEngine* eng, uint32_t id, uint16_t val)
{
    uint16_t* const ty_extra = eng->ident_ty_extra;
    if (BUSTER_UNLIKELY(eng->ty_extra_dirty_count <= 4096u))
    {
        if (BUSTER_LIKELY(ty_extra[id] == 0u))
        {
            if (BUSTER_LIKELY(val != 0u))
            {
                const uint32_t cnt = eng->ty_extra_dirty_count;
                if (BUSTER_LIKELY(cnt < 4096u))
                {
                    eng->ty_extra_dirty_ids[cnt] = id;
                    eng->ty_extra_dirty_count = cnt + 1u;
                }
                else
                {
                    eng->ty_extra_dirty_count = 4097u;
                }
            }
        }
    }
#if BUSTER_WF_OPT
    if (((ty_extra[id] ^ val) & BUSTER_WF_TYPE_CODE_MASK) != 0u)
    {
        wf_opt_name_changes(eng, id);
    }
#endif
    ty_extra[id] = val;
}

BUSTER_WF_PRESERVE_COLD static void wf_fail_cold(WfEngine* eng, const char* reason);

// The code of identifier id's type.
static inline __attribute__((always_inline)) WfTypeCode wf_ident_code(const WfEngine* eng, uint32_t id)
{
    return eng->ident_ty_extra[id] & BUSTER_WF_TYPE_CODE_MASK;
}

BUSTER_WF_PRESERVE_COLD static WfTypeCode wf_type_own_quals_cold(const WfEngine* eng, WfTypeCode code);

// Whether the row of a type with this code can have qualifiers or an alignment that its word doesn't have. An enum's, the most
// common, a pointer's, a function's and an atomic type's have neither.
static inline __attribute__((always_inline)) bool wf_type_row_is_layered(const WfEngine* eng, uint32_t code)
{
    const uint32_t kind = eng->types->slots[code & BUSTER_WF_TYPE_NUMBER_MASK].row.kind;
    return (((1u << WF_ROW_ARRAY) | (1u << WF_ROW_ALIGNED) | (1u << WF_ROW_QUALIFIED)) >> kind & 1u) != 0u;
}

// The own qualifiers of the type with this code, BUSTER_WF_TYPE_*: an array's are its elements'.
static inline __attribute__((always_inline)) WfTypeCode wf_type_own_quals(const WfEngine* eng, uint32_t code)
{
    WfTypeCode quals = code & BUSTER_WF_TYPE_OWN;
    if (BUSTER_UNLIKELY((code & BUSTER_WF_TYPE_ROW) != 0u))
    {
        quals = wf_type_row_is_layered(eng, code) ? wf_type_own_quals_cold(eng, (WfTypeCode)code) : 0u;
    }
    return quals;
}

// A parameter's identifier word: id, or 0, and its type's code.
static inline __attribute__((always_inline)) uint32_t wf_param_pack(uint32_t id, WfTypeCode code)
{
    return id | ((uint32_t)code << BUSTER_WF_PARAM_CODE_SHIFT);
}

BUSTER_WF_PRESERVE_COLD static uint32_t wf_param_word_row_cold(WfEngine* eng, WfType t);
BUSTER_WF_PRESERVE_COLD static WfType wf_param_word_of_row_cold(const WfEngine* eng, uint32_t word);

static inline __attribute__((always_inline)) uint32_t wf_param_word_in_place(WfType t)
{
    const uint32_t ident = (uint32_t)t.code << BUSTER_WF_PARAM_CODE_SHIFT;
    return (t.word & BUSTER_WF_PARAM_WORD_TY_MASK) | (ident & BUSTER_WF_PARAM_WORD_KEPT) | ((ident << BUSTER_WF_PARAM_WORD_SHIFT) & BUSTER_WF_PARAM_WORD_MOVED);
}

// The word of a parameter of type t.
static inline uint32_t wf_param_word(WfEngine* eng, WfType t)
{
    return BUSTER_UNLIKELY((t.code & BUSTER_WF_TYPE_ROW) != 0u) ? wf_param_word_row_cold(eng, t) : wf_param_word_in_place(t);
}

// The type word of the parameter that word stands for.
static inline __attribute__((always_inline)) uint32_t wf_param_word_type(const WfEngine* eng, uint32_t word)
{
    return BUSTER_UNLIKELY(wf_param_word_has_row(word)) ? wf_param_word_of_row_cold(eng, word).word : word & BUSTER_WF_PARAM_WORD_TY_MASK;
}

// The type of the parameter that word stands for, without its own qualifiers.
static inline WfType wf_param_word_full(const WfEngine* eng, uint32_t word)
{
    const uint32_t ident = (word & BUSTER_WF_PARAM_WORD_KEPT) | ((word & BUSTER_WF_PARAM_WORD_MOVED) >> BUSTER_WF_PARAM_WORD_SHIFT);
    return BUSTER_UNLIKELY(wf_param_word_has_row(word)) ? wf_param_word_of_row_cold(eng, word)
                                                        : wf_type_make(word & BUSTER_WF_PARAM_WORD_TY_MASK, ident >> BUSTER_WF_PARAM_CODE_SHIFT);
}

// Writes the words of the n parameters with types tys and identifier words idents (wf_param_pack).
static inline void wf_param_words(WfEngine* eng, uint32_t* words, const uint32_t* tys, const uint32_t* idents, uint32_t n)
{
    const __m512i ty_mask = _mm512_set1_epi32((int)BUSTER_WF_PARAM_WORD_TY_MASK);
    const __m512i kept = _mm512_set1_epi32((int)BUSTER_WF_PARAM_WORD_KEPT);
    const __m512i moved = _mm512_set1_epi32((int)BUSTER_WF_PARAM_WORD_MOVED);
    for (uint32_t i = 0u; i < n; i += 16u)
    {
        const __mmask16 in = (__mmask16)_bzhi_u32(0xffffu, n - i < 16u ? n - i : 16u);
        const __m512i ty = _mm512_maskz_loadu_epi32(in, tys + i);
        const __m512i ident = _mm512_maskz_loadu_epi32(in, idents + i);
        const __m512i above = _mm512_and_si512(_mm512_slli_epi32(ident, BUSTER_WF_PARAM_WORD_SHIFT), moved);
        const __m512i word = _mm512_or_si512(_mm512_and_si512(ty, ty_mask), _mm512_ternarylogic_epi32(above, ident, kept, 0xf8));
        _mm512_mask_storeu_epi32(words + i, in, word);
        // Few parameters have a row: one at a time.
        for (uint32_t left = _mm512_movepi32_mask(ident); BUSTER_UNLIKELY(left != 0u); left &= left - 1u)
        {
            const uint32_t at = i + _tzcnt_u32(left);
            words[at] = wf_param_word_row_cold(eng, wf_type_make(tys[at], idents[at] >> BUSTER_WF_PARAM_CODE_SHIFT));
        }
    }
}

// Sets what a file-scope declaration gives the identifier. wf_bind_push does it for a local one.
static inline void wf_set_ty_extra(WfEngine* eng, uint32_t id, WfTypeCode code)
{
    wf_set_ty_extra_full(eng, id, (uint16_t)((eng->ident_ty_extra[id] & BUSTER_WF_IDENT_LINK_BIT) | code));
}

// Gives the object id, which is declared at file scope, its declarator's code and keeps the one it had for wf_declare_again_cold.
static inline void wf_declare_ty_extra(WfEngine* eng, uint32_t id, WfTypeCode code)
{
    const WfTypeCode before = wf_ident_code(eng, id);
    eng->code_before = before;
    if (BUSTER_UNLIKELY((before | code) != 0u))
    {
        wf_set_ty_extra(eng, id, code);
    }
}

// What an identifier's declarations gave it, with an entry's bits.
static inline uint32_t wf_ident_link(const WfEngine* eng, uint32_t id)
{
    return BUSTER_UNLIKELY((eng->ident_ty_extra[id] & BUSTER_WF_IDENT_LINK_BIT) != 0u) ? (uint32_t)eng->ident_link[id] << BUSTER_WF_LINK_LOG_VIS_SHIFT : 0u;
}

static inline uint8_t wf_ident_vis_get(const WfEngine* eng, uint32_t id)
{
    return (uint8_t)((wf_ident_link(eng, id) >> BUSTER_WF_LINK_LOG_VIS_SHIFT) & 3u);
}

// Room for one more in link_log (compiler/memory.c).
BUSTER_WF_PRESERVE_COLD static bool wf_grow_link_log_cold(WfEngine* eng);

// Appends an entry with bits, BUSTER_WF_LINK_LOG_WEAK, BUSTER_WF_LINK_LOG_KEEP, a visibility or an alignment, and what id has of the others.
BUSTER_WF_PRESERVE_COLD
static void wf_note_ident_link(WfEngine* eng, uint32_t id, uint32_t bits)
{
    const uint32_t kept = (bits & BUSTER_WF_LINK_LOG_ALIGN) != 0u ? ~BUSTER_WF_LINK_LOG_ALIGN : UINT32_MAX;
    const uint32_t all = (wf_ident_link(eng, id) & kept) | bits;
    if (BUSTER_LIKELY(eng->link_log_count < eng->link_log_cap) || wf_grow_link_log_cold(eng))
    {
        eng->link_log[eng->link_log_count] = id | all;
        eng->link_log_count += 1u;
        eng->ident_link[id] = (uint16_t)(all >> BUSTER_WF_LINK_LOG_VIS_SHIFT);
        wf_set_ty_extra_full(eng, id, (uint16_t)(eng->ident_ty_extra[id] | BUSTER_WF_IDENT_LINK_BIT));
    }
    else
    {
        wf_fail_cold(eng, "too many names with a visibility, an alignment or the weak or used attribute");
    }
}

// An alignment as its log2 plus 1, and 0 for none.
static inline uint32_t wf_align_code(uint32_t align)
{
    return 32u - _lzcnt_u32(align);
}

// What the declarations of the object id at file scope ask for with `_Alignas` and `aligned`, as a wf_align_code.
static inline uint32_t wf_object_align_code(const WfEngine* eng, uint32_t id)
{
    return (wf_ident_link(eng, id) & BUSTER_WF_LINK_LOG_ALIGN) >> BUSTER_WF_LINK_LOG_ALIGN_SHIFT;
}

// Gives the object id, whose alignment link_log has, another one for a while: the one that an earlier body sees.
static inline void wf_set_object_align_code(WfEngine* eng, uint32_t id, uint32_t code)
{
    if (BUSTER_UNLIKELY(code != wf_object_align_code(eng, id)))
    {
        const uint32_t link = (wf_ident_link(eng, id) & ~BUSTER_WF_LINK_LOG_ALIGN) | (code << BUSTER_WF_LINK_LOG_ALIGN_SHIFT);
        eng->ident_link[id] = (uint16_t)(link >> BUSTER_WF_LINK_LOG_VIS_SHIFT);
    }
}

// The first explicit visibility (from a pragma or attribute) that a declaration gives an identifier stays its own (#5303, #6378).
static inline void wf_note_ident_vis(WfEngine* eng, uint32_t id, uint8_t evis)
{
    if (evis != 0u && id != 0u && id < BUSTER_WF_MAX_IDENTS &&
        (wf_ident_link(eng, id) & BUSTER_WF_LINK_LOG_VIS_SET) == 0u)
    {
        const uint32_t stv = evis == BUSTER_WF_ATTR_VIS_DEFAULT ? (uint32_t)STV_DEFAULT : (uint32_t)evis;
        wf_note_ident_link(eng, id, (stv << BUSTER_WF_LINK_LOG_VIS_SHIFT) | BUSTER_WF_LINK_LOG_VIS_SET);
    }
}

// `noreturn` at token p, DEPTH parentheses deep if it is what a declaration at file scope says of its function (#6319).
static inline void wf_note_noreturn(WfEngine* eng, uint32_t p, uint8_t depth)
{
    const WfTile* const tile = eng->tile;
    eng->decl_link_attrs |= tile->paren_depth[p] == depth && tile->brace_depth[p] == 0u ? BUSTER_WF_LINK_NORETURN : 0u;
}

// Clears the per-declaration attribute fields of #5572 (see decl_link_attrs).
static inline void wf_reset_decl_link_attrs(WfEngine* eng)
{
    eng->decl_link_attrs = 0u;
    eng->decl_target_bits = 0u;
    eng->decl_target_idx = 0u;
    eng->decl_attr_vis = 0u;
    eng->decl_attr_mode = 0u;
    eng->decl_is_transparent = false;
    eng->decl_section_id = 0u;
    eng->decl_ctor_prio = 0u;
    eng->decl_dtor_prio = 0u;
    eng->decl_cleanup_fn = 0u;
    eng->decl_ifunc_id = 0u;
}

// Combines target(...) AVX / AVX-512F bits in left-to-right order (#6793).
static inline uint8_t wf_target_bits_merge(uint8_t base, uint8_t add)
{
    uint8_t out = base;
    if ((add & BUSTER_WF_TGT_AVX_ON) != 0u)
    {
        out = (uint8_t)((out & ~BUSTER_WF_TGT_AVX_OFF) | BUSTER_WF_TGT_AVX_ON);
    }
    else if ((add & BUSTER_WF_TGT_AVX_OFF) != 0u)
    {
        out = (uint8_t)((out & ~BUSTER_WF_TGT_AVX_ON) | BUSTER_WF_TGT_AVX_OFF);
    }
    if ((add & BUSTER_WF_TGT_AVX512F_ON) != 0u)
    {
        out = (uint8_t)((out & ~BUSTER_WF_TGT_AVX512F_OFF) | BUSTER_WF_TGT_AVX512F_ON);
    }
    else if ((add & BUSTER_WF_TGT_AVX512F_OFF) != 0u)
    {
        out = (uint8_t)((out & ~BUSTER_WF_TGT_AVX512F_ON) | BUSTER_WF_TGT_AVX512F_OFF);
    }
    return out;
}

// Per-function target(...) AVX / AVX-512F bits recorded for identifier id, or 0 (#6793).
static inline __attribute__((always_inline)) uint8_t wf_fn_target_of(const WfEngine* eng, uint32_t id)
{
    return BUSTER_UNLIKELY(eng->fn_target_max != 0u && id <= eng->fn_target_max) ? eng->fn_target_bits[id] : 0u;
}

// Per-function interned target(...) spec index recorded for identifier id, or 0 (#6252).
static inline __attribute__((always_inline)) uint16_t wf_fn_target_idx_of(const WfEngine* eng, uint32_t id)
{
    return BUSTER_UNLIKELY(eng->fn_target_max != 0u && id <= eng->fn_target_max) ? eng->fn_target_idx[id] : 0u;
}

// Effective bare-vector return ISA mask (BUSTER_WF_TGT_AVX_ON / BUSTER_WF_TGT_AVX512F_ON) for a function with target_bits (#6793).
static inline uint8_t wf_fn_vec_ret_mask(const WfEngine* eng, uint8_t target_bits)
{
#if BUSTER_WF_OPT
    const uint64_t isa = eng->opt != NULL ? eng->opt->cfg.isa_mask : 0u;
    uint8_t mask = ((isa & BUSTER_WF_ISA_AVX) != 0u ? BUSTER_WF_TGT_AVX_ON : 0u) |
                   ((isa & BUSTER_WF_ISA_AVX512F) != 0u ? BUSTER_WF_TGT_AVX512F_ON : 0u);
#else
    (void)eng;
    uint8_t mask = 0u;
#endif
    if (BUSTER_UNLIKELY(target_bits != 0u))
    {
        if ((target_bits & BUSTER_WF_TGT_AVX_ON) != 0u)
        {
            mask |= BUSTER_WF_TGT_AVX_ON;
        }
        else if ((target_bits & BUSTER_WF_TGT_AVX_OFF) != 0u)
        {
            mask = 0u;
        }
        if ((target_bits & BUSTER_WF_TGT_AVX512F_ON) != 0u)
        {
            mask |= BUSTER_WF_TGT_AVX_ON | BUSTER_WF_TGT_AVX512F_ON;
        }
        else if ((target_bits & BUSTER_WF_TGT_AVX512F_OFF) != 0u)
        {
            mask &= (uint8_t)~BUSTER_WF_TGT_AVX512F_ON;
        }
    }
    return mask;
}

// Forgets a unit's code that can't run, in which the engine still is if the unit failed there.
static inline void wf_reset_dead_code(WfEngine* eng)
{
    eng->dead = false;
    eng->walk_base = 1u;
    eng->ctrl_sp = 1u;
    eng->ctrl_floor = 0u;
    eng->no_return_p = 0u;
    eng->dead_name_count = 0u;
}

// The explicit visibility a declaration carries: its own `visibility` attribute, else the active `#pragma GCC visibility`
// (0 if neither; BUSTER_WF_ATTR_VIS_DEFAULT for an explicit default) (#5572, #6378).
static inline uint8_t wf_decl_vis_explicit(const WfEngine* eng)
{
    return (eng->decl_link_attrs & BUSTER_WF_LINK_VIS) == 0u ? eng->pragma_visibility : eng->decl_attr_vis;
}

// The visibility a declaration gives its name: its own `visibility` attribute, else the
// `#pragma GCC visibility` in effect (#5572).
static inline uint8_t wf_decl_vis(const WfEngine* eng)
{
    const uint8_t ev = wf_decl_vis_explicit(eng);
    return ev == BUSTER_WF_ATTR_VIS_DEFAULT ? (uint8_t)STV_DEFAULT : ev;
}

static inline void wf_set_asm_off(WfEngine* eng, uint32_t id, uint32_t off)
{
    uint32_t* const asm_off = eng->ident_asm_off;
    if (BUSTER_UNLIKELY(eng->asm_dirty_count <= 1024u))
    {
        if (BUSTER_LIKELY(asm_off[id] == 0u))
        {
            if (BUSTER_LIKELY(off != 0u))
            {
                const uint32_t cnt = eng->asm_dirty_count;
                if (BUSTER_LIKELY(cnt < 1024u))
                {
                    eng->asm_dirty_ids[cnt] = id;
                    eng->asm_dirty_count = cnt + 1u;
                }
                else
                {
                    eng->asm_dirty_count = 1025u;
                }
            }
        }
    }
    if (asm_off[id] != off)
    {
        eng->asm_rename_gen += 1u;
    }
    asm_off[id] = off;
}

static inline __attribute__((always_inline)) void wf_set_fn_proto_idx(WfEngine* eng, uint32_t id, uint16_t val)
{
#if BUSTER_WF_OPT
    if (eng->fn_proto_idx[id] != val)
    {
        wf_opt_proto_changes(eng, id, val);
    }
#endif
    eng->fn_proto_idx[id] = val;
}

typedef struct WfLazyStruct WfLazyStruct;
struct WfLazyStruct
{
    uint32_t tok_off;
    uint32_t tok_len;
    uint16_t attr_align;
    uint16_t post_align;
    uint8_t pragma_pack;
    bool is_union;
    bool is_packed;
};

typedef struct WfLazyProto WfLazyProto;
struct WfLazyProto
{
    uint32_t tok_off;
    uint32_t tok_len;
    uint32_t ret_type;
    uint32_t name_id;
};

typedef struct WfRawBytes WfRawBytes;
struct WfRawBytes
{
    uint32_t offset;
    uint32_t length;
};

typedef struct WfPlanDep WfPlanDep;
struct WfPlanDep
{
    uint32_t id;
    uint32_t ver;
};

#define BUSTER_WF_TMPL_FLT 0x01u
#define BUSTER_WF_TMPL_DYN 0x02u
#define BUSTER_WF_TMPL_PASTE 0x04u
#define BUSTER_WF_TMPL_STR 0x08u
#define BUSTER_WF_TMPL_VARIADIC 0x10u
#define BUSTER_WF_TMPL_NESTED_PARAM 0x20u
#define BUSTER_WF_TMPL_PARAM_CALL 0x40u
#define BUSTER_WF_TMPL_CALL_OBJ 0x80u

#define BUSTER_WF_BC_OP_SHIFT 28u
#define BUSTER_WF_BC_LIT 0u
#define BUSTER_WF_BC_ARG_EXP 1u
#define BUSTER_WF_BC_ARG_RAW 2u
#define BUSTER_WF_BC_STR_RAW 3u
#define BUSTER_WF_BC_STR_EXP 4u
#define BUSTER_WF_BC_DYN 5u
#define BUSTER_WF_BC_PASTE 6u
#define BUSTER_WF_BC_CALL_OBJ 7u
// GNU's `, ## __VA_ARGS__` (or `, ## args`) without another `##` beside it, with the parameter's number (wf_pp_exec_va_comma, #6980).
#define BUSTER_WF_BC_VA_COMMA 8u
// A paste's payload is the number of its operands, which come next, and that of the names behind them (at BUSTER_WF_BC_PASTE_HIDES):
// the macros written out around the paste, which what it makes can't call again.
#define BUSTER_WF_BC_PASTE_HIDES 8u
// Of an operand: with it ends a paste that stands in an argument whose macros are replaced, so what that made may not name a macro.
// Of the paste: one of its operands has this.
#define BUSTER_WF_BC_PASTE_IN_ARG (1u << 27)
// Of an operand behind others: such a paste begins with it, and is made before it joins what is in front of it.
#define BUSTER_WF_BC_PASTE_OPENS (1u << 26)
// Of a parameter as an operand, and of its paste: the plan ends if nothing replaces it (BUSTER_WF_PP_PARAM_EDGE).
#define BUSTER_WF_BC_PASTE_FILLED (1u << 24)
#define BUSTER_WF_BC_PASTE_OPERAND ((1u << 24) - 1u)

static inline uint32_t wf_bc_make(uint32_t op, uint32_t payload)
{
    return (op << BUSTER_WF_BC_OP_SHIFT) | (payload & UINT32_C(0x0fffffff));
}

typedef struct WfPpTmpl WfPpTmpl;
struct WfPpTmpl
{
    uint32_t bc_off;
    uint32_t lit_off;
    uint16_t bc_len;
    uint16_t lit_len;
    uint16_t exp_pmask;
    uint8_t param_count;
    uint8_t flags;
    uint64_t params; // the parameters among the first 64 tokens
    uint64_t dep_bloom;
};
_Static_assert(sizeof(WfPpTmpl) == 32u, "WfPpTmpl must be 32 bytes");

typedef struct WfMacFast WfMacFast;
struct WfMacFast
{
    uint8_t fast_tag;  // 0=slow, 1=EMPTY, 2=SINGLE_PLAIN, 3=SINGLE_ID, 4=FUNC_EMPTY, 5=FUNC_D1B_PLAIN, 6=OBJ_PLAIN_OR_FLAT, 7=FUNC_1P_PREF, 8=FUNC_PLAIN (wf_pp_call_plain)
    uint8_t tok_kind;  // tag 2/3/7: single/prefix kind; tag 5/6: (tok_count & 0x7fu) | (has_flt ? 0x80u : 0u); tag 8: has_flt<<7
    uint16_t aux;      // tag 2/3: single_len; tag 5/6/7/8: (uint16_t)cached_gen (valid iff mac_gen < 65535u && aux == (uint16_t)mac_gen)
    uint32_t tok_data; // tag 2/3/7: single/prefix data; tag 5/6: tok_start/param_start; tag 8: tmpl_idx in eng->pp_tmpls[]
};
_Static_assert(sizeof(WfMacFast) == 8u, "WfMacFast must be 8 bytes");

static inline __attribute__((always_inline)) void wf_pp_mac_fast_id_clear_slot(WfEngine* eng, uint32_t id)
{
    if (BUSTER_LIKELY(id < BUSTER_WF_MAX_IDENTS && eng->mac_fast_id != NULL))
    {
        eng->mac_fast_id[id].fast_tag = 0u;
    }
}

static inline __attribute__((always_inline)) void wf_pp_set_mac_fast(
    WfEngine* eng, uint32_t mid, uint32_t id, WfMacFast mf)
{
    if (BUSTER_LIKELY(mid != 0u && mid < BUSTER_WF_MAX_MACROS))
    {
        wf_note_mac_mut(eng, mid, id);
        eng->mac_fast[mid] = mf;
        if (BUSTER_LIKELY(id != 0u && id < BUSTER_WF_MAX_IDENTS && eng->mac_fast_id != NULL))
        {
            eng->mac_fast_id[id] = mf;
        }
    }
}

// What a call of function-like macro m must have between its parentheses (#6198), in a byte: 0x7f for nothing, below it the
// number of commas outside inner parentheses, and with 0x80 the least number of them, for a variadic macro. Numbers past 127
// count as 127.
#define BUSTER_WF_PP_ARITY_NONE 0x7fu
#define BUSTER_WF_PP_ARITY_LEAST 0x80u
static inline uint32_t wf_pp_mac_arity(const WfMacro* m)
{
    const bool variadic = (m->flags & BUSTER_WF_MAC_VARIADIC) != 0u;
    const uint32_t fixed = (uint32_t)m->param_count - (variadic && m->param_count != 0u ? 1u : 0u);
    const uint32_t commas = fixed != 0u ? fixed - 1u : 0u;
    const uint32_t least = BUSTER_WF_PP_ARITY_LEAST | (commas < 127u ? commas : 127u);
    const uint32_t exact = fixed == 0u ? BUSTER_WF_PP_ARITY_NONE : commas;
    return variadic || commas >= 127u ? least : exact;
}

// WfMacFast.tok_data of a tag 4 or 5: the macro's arity above the place of its tokens, which is below pp_tok_cap's limit.
#define BUSTER_WF_PP_FAST_ARITY_SHIFT 24u
#define BUSTER_WF_PP_FAST_PLACE_MASK ((1u << BUSTER_WF_PP_FAST_ARITY_SHIFT) - 1u)

static inline __attribute__((always_inline)) void wf_pp_sync_mac_fast_raw(WfEngine* eng, uint32_t mid, const WfMacro* m)
{
    const uint32_t id = m->ident_id;
    uint64_t mf64 = 0u;
    if (m->mac_kind == WF_MAC_EMPTY)
    {
        mf64 = 1u;
    }
    else if (m->mac_kind == WF_MAC_SINGLE)
    {
        const uint64_t tag = (m->flags & BUSTER_WF_MAC_ALWAYS_PLAIN) != 0u ? 2u : 3u;
        mf64 = tag | ((uint64_t)m->single_kind << 8) | ((uint64_t)m->single_len << 16) | ((uint64_t)m->single_data << 32);
    }
    else if (m->mac_kind == WF_MAC_FUNC && m->tok_count == 0u)
    {
        mf64 = 4u | ((uint64_t)wf_pp_mac_arity(m) << (32u + BUSTER_WF_PP_FAST_ARITY_SHIFT));
    }
    memcpy(&eng->mac_fast[mid], &mf64, sizeof(mf64));
    if (BUSTER_LIKELY(id != 0u && id < BUSTER_WF_MAX_IDENTS && eng->mac_fast_id != NULL))
    {
        memcpy(&eng->mac_fast_id[id], &mf64, sizeof(mf64));
    }
}

static inline __attribute__((always_inline)) void wf_pp_sync_mac_fast(WfEngine* eng, uint32_t mid, const WfMacro* m)
{
    if (!BUSTER_UNLIKELY(mid == 0u || mid >= BUSTER_WF_MAX_MACROS))
    {
        wf_note_mac_mut(eng, mid, m->ident_id);
        wf_pp_sync_mac_fast_raw(eng, mid, m);
    }
}

static inline __attribute__((always_inline)) void wf_pp_bump_macro_ver(WfEngine* eng, uint32_t id)
{
    if (BUSTER_LIKELY((eng->pp_plans_noted || eng->hdr_pool == NULL) && id < BUSTER_WF_MAX_IDENTS))
    {
        eng->ident_mac_ver[id] += 1u;
        if (BUSTER_UNLIKELY(eng->pp_plans_noted && ((eng->pp_plan_dep_bits[id >> 6] >> (id & 63u)) & 1u) != 0u))
        {
            eng->pp_macro_gen += 1u;
        }
    }
}

#define BUSTER_WF_INIT_ALREADY_ZERO 1u
#define BUSTER_WF_INIT_SMALL_UNIT 2u
#define BUSTER_WF_INIT_MEDIUM_UNIT 4u
#define BUSTER_WF_INIT_LARGE_SINGLE 8u
#define BUSTER_WF_INIT_UNITY 16u
#define BUSTER_WF_INIT_DIRECT_ELF 32u
#define BUSTER_WF_INIT_BATCH 64u
#define BUSTER_WF_INIT_UNITY_LARGE 128u // with BUSTER_WF_INIT_UNITY
#define BUSTER_WF_INIT_BATCH_LARGE 1024u // with BUSTER_WF_INIT_BATCH
#define BUSTER_WF_INIT_LARGE_4M 256u
#define BUSTER_WF_INIT_STATIC_FRONT 512u
#ifdef MAP_FIXED_NOREPLACE
#define BUSTER_WF_MAP_FIXED_NOREPLACE MAP_FIXED_NOREPLACE
#else
#define BUSTER_WF_MAP_FIXED_NOREPLACE 0x100000
#endif
#define BUSTER_WF_MMAP_ELF_MIN_BYTES 65536u
#define BUSTER_WF_MMAP_POP_CHUNK 524288u
#define BUSTER_WF_TMPFS_MAGIC UINT64_C(0x01021994)
#ifndef BUSTER_WF_MADV_POPULATE_WRITE
#define BUSTER_WF_MADV_POPULATE_WRITE 23
#endif

#define BUSTER_WF_PSNAP_MAX_IDENTS 1024u
#define BUSTER_WF_PSNAP_MAX_MACROS 512u
#define BUSTER_WF_PSNAP_MAX_STR 16384u
#define BUSTER_WF_PSNAP_MAX_TOKS 1024u
#define BUSTER_WF_PSNAP_MAX_PARAMS 128u
#define BUSTER_WF_PSNAP_MAX_LITS 64u

typedef struct WfPredefSnap WfPredefSnap;
struct WfPredefSnap
{
    bool valid;
    bool has_macros;
    bool has_defines;
    uint64_t cfg_hash;
    uint32_t ident_count;
    uint32_t str_pool_used;
    uint32_t macro_count;
    uint32_t pp_tok_used;
    uint32_t pp_param_used;
    uint32_t i64_count;
    uint32_t f64_count;
    uint32_t pp_macro_gen;
    uint32_t va_list_type;
    uint32_t va_args_ident_id;
    uint32_t defined_ident_id;
    uint32_t has_builtin_id;
    uint32_t has_attribute_id;
    uint32_t has_feature_id;
    uint32_t has_extension_id;
    uint32_t has_include_id;
    uint32_t has_include_next_id;
    uint32_t line_ident_id;
    uint32_t file_ident_id;
    uint32_t counter_ident_id;
    uint32_t date_ident_id;
    uint32_t time_ident_id;
    uint32_t base_file_ident_id;
    uint16_t id_ht[2048] __attribute__((aligned(64)));
    uint8_t str_pool[BUSTER_WF_PSNAP_MAX_STR];
    uint32_t ident_str_off[BUSTER_WF_PSNAP_MAX_IDENTS];
    uint16_t ident_str_len[BUSTER_WF_PSNAP_MAX_IDENTS];
    WfBind binds[BUSTER_WF_PSNAP_MAX_IDENTS];
    WfMacro macros[BUSTER_WF_PSNAP_MAX_MACROS];
    WfMacFast mac_fast[BUSTER_WF_PSNAP_MAX_MACROS];
    uint64_t macro_def_hash[BUSTER_WF_PSNAP_MAX_MACROS];
    uint32_t macro_ident_id[BUSTER_WF_PSNAP_MAX_MACROS];
    uint16_t macro_of_ident[BUSTER_WF_PSNAP_MAX_IDENTS];
    WfMacFast mac_fast_id[BUSTER_WF_PSNAP_MAX_IDENTS];
    uint64_t is_macro_bits[BUSTER_WF_PSNAP_MAX_IDENTS / 64u];
    uint64_t is_defined_bits[BUSTER_WF_PSNAP_MAX_IDENTS / 64u];
    uint64_t defined_bloom[512];
    uint8_t pp_tok_kind[BUSTER_WF_PSNAP_MAX_TOKS];
    uint8_t pp_tok_len[BUSTER_WF_PSNAP_MAX_TOKS];
    uint8_t pp_tok_flags[BUSTER_WF_PSNAP_MAX_TOKS];
    uint32_t pp_tok_data[BUSTER_WF_PSNAP_MAX_TOKS];
    uint32_t pp_param_ids[BUSTER_WF_PSNAP_MAX_PARAMS];
    uint64_t i64_pool[BUSTER_WF_PSNAP_MAX_LITS];
    uint32_t i64_type[BUSTER_WF_PSNAP_MAX_LITS];
    uint8_t i64_is_ll[BUSTER_WF_PSNAP_MAX_LITS];
    uint64_t f64_pool[BUSTER_WF_PSNAP_MAX_LITS];
    uint8_t f64_kind[BUSTER_WF_PSNAP_MAX_LITS];
    WfStructInfo struct1;
    WfArrayInfo arr1;
    uint32_t nz_bind_cnt;
    uint32_t nz_bind_ids[64];
    WfBind nz_bind_vals[64];
    uint16_t f64_ld_hi[BUSTER_WF_PSNAP_MAX_LITS];
};

// What a batch keeps of the headers that it read: recordings of their tokens and macros, and what a recording needs of
// the state before it. They name identifiers by number, so they last as long as the numbers do.
#define BUSTER_WF_HR_MAX_VARS 4096u
#define BUSTER_WF_HR_INO_HT 4096u
#define BUSTER_WF_HR_MAX_TOKS (4u << 20)
#define BUSTER_WF_HR_MAX_NEEDS (1u << 20)
#define BUSTER_WF_HR_MAX_MAC_EFFS 524288u
#define BUSTER_WF_HR_MAX_HDR_EFFS 32768u
#define BUSTER_WF_HR_MAX_DEP_FILES 32768u
#define BUSTER_WF_HR_MAX_I64 131072u
#define BUSTER_WF_HR_MAX_F64 32768u
#define BUSTER_WF_HR_MAX_IPS 32768u
#define BUSTER_WF_HR_IP_IF_SNAP 8u
// What a recorder has room for at first. Its arrays grow in the pool's arena, up to a million tokens, as the headers of a graphics or
// a platform interface need.
#define BUSTER_WF_HR_REC_TOKS 2048u
#define BUSTER_WF_HR_REC_NEEDS 64u
#define BUSTER_WF_HR_REC_MACS 128u
#define BUSTER_WF_HR_REC_LITS 16u
#define BUSTER_WF_HR_REC_MAX_TOKS (1u << 20)
// The rows of identifiers inside the huge pages, for a batch and a large one.
#define BUSTER_WF_HR_ROWS 8192u
#define BUSTER_WF_HR_ROWS_LARGE 16384u

// Batch-persistent parsed macro, compiled template, and pre-baked header macro replay pool capacities.

// Where a segment of a recording ends in each of its tables, or how much of them the recording has.
typedef struct WfHdrEnds WfHdrEnds;
struct WfHdrEnds
{
    uint32_t tok;
    uint32_t mac;
    uint32_t need;
    uint32_t exact;
    uint32_t plain;
};

// #4961 compositional replay: a recording keeps each #include in its header's own text as an include point instead
// of the child's tokens, so its variant does not depend on its children's state. At replay the directive is run
// again from a continuation frame, and each segment after it is checked against the macro state the child left.
typedef struct WfHdrIncPoint WfHdrIncPoint;
struct WfHdrIncPoint
{
    uint32_t q;        // the directive's argument and the end of its line, in the shared source arena
    uint32_t next;
    uint32_t line_off; // the frame's line anchor at the directive, for resuming the header from source
    int64_t line_num;
    WfHdrEnds end;     // the recording's counts before the include
    uint8_t is_next;
    uint8_t rel_if_depth;
    uint8_t if_snap[BUSTER_WF_HR_IP_IF_SNAP];
    uint16_t cached_vidx_plus1;// 0 = uncached, else (vidx + 1) in eng->vfs_entries (#5490 M4a)
    uint32_t cached_nhash;     // wf_pp_hash_name(name, nlen) for wf_hdr_ang_put
    uint32_t parent_path_off;  // cur->file_path_off when cached (validated for quoted includes)
    uint64_t vfs_inc_hash;     // eng->vfs_inc_hash when cached (invalidates on include-dir change)
    uint32_t dx_start;         // depfiles (#5368): the unit's dep_extra count when the child starts and when the recording
    uint32_t dx_resume;        // resumes, so the child's files stay out of the variant, and the variant's dep files up to
    uint32_t df_end;           // this include point: its segment's end in them
    uint8_t cached_is_angled;  // 1 if literal <...>, 0 if literal "..."
    uint8_t cached_pad;
    uint16_t dm_seg;           // the segment after this include point in the index of demand.c: its number + 1, 0 = untried
};

// What a header does to a macro.
typedef struct WfHdrMacEff WfHdrMacEff;
struct WfHdrMacEff
{
    uint32_t id;
    uint32_t val_a;
    uint32_t val_b;
    uint8_t eff_kind; // 0 = undef, 1 = def empty, 2 = def int(val_b), 3 = def lazy(vfs_off=val_a, len=val_b)
    uint8_t pad[3];
    uint64_t def_hash;
};

typedef struct WfHdrGuardEff WfHdrGuardEff;
struct WfHdrGuardEff
{
    uint64_t dev;
    uint64_t ino;
    uint32_t vfs_idx;
    uint8_t pragma_once;
    uint8_t sys; // hdr_cache's dep_sys relative to the recording's includer (wf_hdr_rec_rel_sys, #5368)
    uint8_t pad[2];
};

// eng->i64_is_ll: the constant has an LL suffix.
#define BUSTER_WF_I64_LL 1u
// ... or it is an unsigned int without a U suffix, for its base and value alone. `#if` has it as an intmax_t (C17 6.10.1p4).
#define BUSTER_WF_I64_BASE_UNSIGNED 2u

typedef struct WfHdrI64Lit WfHdrI64Lit;
struct WfHdrI64Lit
{
    uint64_t val;
    uint32_t ty;
    uint8_t is_ll;
    uint8_t pad[3];
};

typedef struct WfHdrF64Lit WfHdrF64Lit;
struct WfHdrF64Lit
{
    uint64_t bits;
    uint8_t kind; // WfFloatLitKind; same offset as the former is_f32 byte
    uint8_t pad0;
    uint16_t ld_hi; // long double sign and exponent bits; zero for double and float
    uint8_t pad[4];
};
_Static_assert(sizeof(WfHdrF64Lit) == 16u, "WfHdrF64Lit stays 16 bytes for the header cache format");

typedef struct WfHdrVariant WfHdrVariant;
struct WfHdrVariant
{
    uint64_t dev;
    uint64_t ino;
    uint32_t dir_idx;
    uint32_t file_off; // the header's path where its text has `__FILE__`, 0 where it doesn't
    WfHdrEnds start; // in the pool's tables
    WfHdrEnds count;
    uint32_t hdr_start;
    uint32_t hdr_count;
    uint32_t i64_start;
    uint32_t i64_count;
    uint32_t f64_start;
    uint32_t f64_count;
    uint32_t ip_start;
    uint32_t ip_count;
    uint16_t next_var; // 0 = end, else (index + 1)
    uint8_t has_float;
    uint8_t used_inc_next;
    uint16_t dm_seg0;    // its first segment in the index of demand.c: the number + 1, 0 = untried
    bool once;           // its header has #pragma once
    uint8_t if_peak;     // maximum active #if levels opened inside this recording (relative to entry)
};

typedef struct WfHdrInoSlot WfHdrInoSlot;
struct WfHdrInoSlot
{
    uint64_t dev;
    uint64_t ino;
    uint16_t head_var; // 0 = empty, else (index + 1)
    uint16_t var_count;
    uint8_t cond_state; // 0 = untried, 255 = ineligible, 1..BUSTER_WF_CH_MAX = conds[cond_state - 1]
    bool noted;         // some unit read it inside a declaration (wf_hdr_rec_only_note_cold)
    uint8_t pad[2];
};

typedef struct WfCondItem WfCondItem;
struct WfCondItem
{
    uint32_t src_start;
    uint32_t src_end;
    uint8_t kind;
    uint8_t pad[3];
};

typedef struct WfCondGuard WfCondGuard;
struct WfCondGuard
{
    uint16_t pos_word;
    uint16_t neg_word;
    uint8_t pos_shift;
    uint8_t neg_shift;
    uint8_t item_slot;
    uint8_t pad;
};
_Static_assert(sizeof(WfCondGuard) == 8u, "WfCondGuard must pack 8 guards per 64B cache line");
_Static_assert((BUSTER_WF_MAX_IDENTS >> 6) <= 65535u, "WfCondGuard word indices must fit in uint16_t");

typedef struct WfCondHeader WfCondHeader;
struct WfCondHeader
{
    uint16_t item_count;
    uint16_t cond_count;
    uint8_t du_count;
    uint8_t max_if_depth;
    uint8_t pad[2];
    uint32_t du_ids[BUSTER_WF_CH_DU_MAX];
    uint64_t span_mask[4];
    WfCondItem items[BUSTER_WF_CH_ITEMS_MAX];
    WfCondGuard guards[BUSTER_WF_CH_CONDS_MAX] __attribute__((aligned(64)));
    uint32_t pos_id[BUSTER_WF_CH_CONDS_MAX];
    uint32_t neg_id[BUSTER_WF_CH_CONDS_MAX];
    uint16_t item_var[BUSTER_WF_CH_ITEMS_MAX]; // each item's recording that held last (demand.c): its number + 1
};

typedef struct WfBakedBit WfBakedBit;
struct WfBakedBit
{
    uint64_t m;
    uint32_t w;
    uint32_t pad;
};

// Where the words of a set that is being made have one word of the identifiers' bits: in set number no at place at.
typedef struct WfHdrWordAt WfHdrWordAt;
struct WfHdrWordAt
{
    uint32_t no;
    uint32_t at;
};

// Macros of one word of is_defined_bits that a segment needs defined, and undefined.
typedef struct WfHdrNeed WfHdrNeed;
struct WfHdrNeed
{
    uint64_t defined;
    uint64_t undefined;
    uint32_t w;
    uint32_t pad;
};

typedef struct WfBatchDep WfBatchDep;
struct WfBatchDep
{
    uint64_t dh;
    uint32_t id;
    uint32_t pad;
};

// What the segment that is being recorded has noted of an identifier, in the pool's notes below the segment's number.
#define BUSTER_WF_HDR_NOTE_OWN 1u   // the segment defined or undefined it itself: from there on it needs nothing
#define BUSTER_WF_HDR_NOTE_NEED 4u  // whether it is defined
#define BUSTER_WF_HDR_NOTE_EXACT 8u // its definition
#define BUSTER_WF_HDR_NOTE_BITS 4u

// ... and of 64 identifiers, a word of their bits.
typedef struct WfHdrSegWord WfHdrSegWord;
struct WfHdrSegWord
{
    uint64_t own;   // the segment defined or undefined them itself
    uint64_t met;   // the names among the tokens of run number run
    uint32_t run;
    uint32_t no;    // the segment's number: own, plain and need are its
    uint32_t plain; // the word of the recorder's plain that has them, counted from 1 over the recording, or 0
    uint32_t need;  // that of its needs
};

#define BUSTER_WF_HR_REC_STACK (BUSTER_WF_MAX_INC_DEPTH + 1u)

typedef struct WfHdrRecorder WfHdrRecorder;
struct WfHdrRecorder
{
    bool aborted;
    bool has_float;
    bool used_inc_next;
    uint8_t if_peak;
    uint64_t dev;
    uint64_t ino;
    uint32_t dir_idx;
    uint32_t file_off;
    uint32_t inc_depth;
    uint32_t if_depth_base;
    uint32_t allowed_sp; // pp_allowed_sp at the header's start
    uint32_t hdr_cache_base;
    uint32_t seg_no;   // the number of the segment that is being recorded, among all
    uint32_t number;   // the recording's, among all
    WfHdrEnds n;
    uint32_t i64_count;
    uint32_t f64_count;
    uint32_t ip_count;
    uint32_t tok_cap;  // of tok_kind and tok_data; 0 before the recorder's first use
    uint32_t mac_cap;
    uint32_t need_cap;
    uint32_t exact_cap;
    uint32_t plain_cap;
    uint32_t i64_cap;
    uint32_t f64_cap;
    uint32_t ip_cap;
    uint8_t* tok_kind;
    uint32_t* tok_data; // of a literal its place among the recording's
    WfHdrMacEff* macs;
    WfHdrNeed* needs;
    WfBatchDep* exact;  // macros that it needs with one definition
    WfBakedBit* plain;  // names, keywords too, that must not be macros
    WfHdrI64Lit* i64s;
    WfHdrF64Lit* f64s;
    WfHdrIncPoint* ips;
    uint32_t suspend_depth; // non-zero while a child of the header runs: its frame's depth
    bool part;               // it records a part of a header, whose frame is already there (demand.c)
    uint32_t dep_extra_base; // dep_extra_count when the recording started (#5368)
    int32_t dep_includer;    // the hdr_cache entry of the header that included the recorded one, -1 for the main file
};

// A macro of an earlier unit of the batch, as its text was read and its plan made: both are in the pools still (wf_pp_keep_macro).
#define BUSTER_WF_PP_KEPT UINT32_C(0xfffffffe) // cached_gen of a plan that isn't known to be right in this unit
typedef struct WfPpKept WfPpKept;
struct WfPpKept
{
    uint64_t def_hash;
    WfMacFast fast;
    uint32_t pdep; // the names that the plan depends on (macro_pdep)
    bool split;    // its text has half a pair of parentheses
    WfMacro mac;
};

#define BUSTER_WF_BATCH_LARGE 256u
// What the recordings and their index (demand.c) know of an identifier, by its number.
typedef struct WfHdrIdent WfHdrIdent;
struct WfHdrIdent
{
    uint32_t head;      // the items that declare it: an entry in the index's refs or, with the top bit, the only item
    uint32_t seen;      // the unit that followed the name
    uint32_t in_item;   // the last run over identifiers that met it (WfDemand.mark)
    uint32_t told;      // told_no when the segment that is being related declared the tag, and one more when it defined the name
    uint32_t mentioned; // the segments that mention it, a list in the index's mentioners
    uint32_t own;       // twice the unit whose own text declares it, and one more when that doesn't only mention a tag
    uint32_t mac_eff;   // of a macro that waits its definition, in the pool's macs
    uint32_t mac_seg;   // the segment that defined it first, + 1; the top bit: another gives it another text
    uint32_t note;      // a recording's segment and what it noted (BUSTER_WF_HDR_NOTE_*)
    uint8_t tag_kinds;  // as a tag: 1 a struct's, 2 a union's, 4 an enum's
    uint8_t attr;       // as an attribute: 1 harmless, 2 it keeps a declaration from waiting, 3 visibility, 4 the whole segment
    uint16_t kept;      // the number + 1 of its macro in the pool's `kept`
};
_Static_assert(sizeof(WfHdrIdent) == 40u, "a batch's rows of identifiers fill the end of its first huge pages");

typedef struct WfHdrReplayPool WfHdrReplayPool;
struct WfHdrReplayPool
{
    void* map_raw;
    uint64_t map_sz;
    uint32_t var_count;
    WfHdrEnds used;
    uint32_t hdr_used;
    uint32_t i64_used;
    uint32_t f64_used;
    uint32_t rec_depth;
    uint32_t cond_count;
    uint32_t ip_used;
    uint32_t kept_count;
    uint32_t kept_defs_used;
    uint32_t dep_file_used;
    uint64_t arena_used;  // up to where the identifiers' rows start, at rows_at
    uint64_t rows_at;
    uint64_t behind_used; // behind the rows, up to arena_cap
    uint64_t arena_cap;
    uint32_t var_cap;
    uint32_t cond_cap;
    uint32_t tok_cap;
    uint32_t mac_cap;
    uint32_t need_cap;
    uint32_t exact_cap;
    uint32_t plain_cap;
    uint32_t hdr_cap;
    uint32_t i64_cap;
    uint32_t f64_cap;
    uint32_t ip_cap;
    uint32_t kept_cap;
    uint32_t kept_defs_cap;
    uint32_t dep_file_cap;
    WfCondHeader* conds;
    WfHdrRecorder* rec_stack;
    uint8_t* tok_kind;
    uint32_t* tok_data;
    WfHdrMacEff* macs;
    WfHdrNeed* needs;
    WfBatchDep* exact;
    WfBakedBit* plain;
    WfHdrIdent* idents; // BUSTER_WF_MAX_IDENTS rows, across the end of the huge pages
    uint32_t seg_no; // of the last segment that a recording started
    WfHdrGuardEff* hdrs;
    WfHdrI64Lit* i64s;
    WfHdrF64Lit* f64s;
    WfHdrIncPoint* ips;
    WfPpKept* kept;
    uint64_t* kept_defs;
    uint32_t* var_dep_file_start;
    uint32_t* var_dep_file_count;
    WfDepExtra* dep_files;
    WfHdrVariant* vars;
    WfHdrSegWord* seg_words; // BUSTER_WF_MAX_IDENTS / 64
    uint32_t seg_run;        // of the runs over tokens that seg_words counts
    WfHdrInoSlot ino_ht[BUSTER_WF_HR_INO_HT];
};
_Static_assert(sizeof(WfHdrReplayPool) <= BUSTER_WF_HUGE_PAGE, "WfHdrReplayPool fixed prefix must fit in 1 THP");

#define BUSTER_WF_INL_VARIADIC 0x01u
#define BUSTER_WF_INL_PARAMS_LAZY 0x02u
#define BUSTER_WF_INL_DATA_PACKED 0x04u
#define BUSTER_WF_INL_C99_ONLY 0x08u
#define BUSTER_WF_INL_KR_PROMOTED 0x10u // an old-style definition with a float or _Bool parameter that arrives promoted (#5882)
#define BUSTER_WF_INL_ALWAYS 0x20u   // `always_inline` (#5830)
#define BUSTER_WF_INL_GNU 0x80u      // `gnu_inline`: not a definition that another one may not stand beside
#define BUSTER_WF_INL_IN_TILE 0x40u  // body and parameter tokens stay zero-copy in eng->main_tile (#6506)
#define BUSTER_WF_LAZY_IN_TILE_BIT UINT32_C(0x80000000)
#define BUSTER_WF_LAZY_OFF_MASK UINT32_C(0x7fffffff)

typedef struct WfDeferredInline WfDeferredInline;
struct WfDeferredInline
{
    uint32_t name_id;
    uint32_t ret_ty;
    uint32_t fn_flags;
    uint32_t nparams;
    uint32_t param_off;
    uint32_t tok_off;
    uint32_t data_off;
    uint32_t tok_count;
    uint32_t body_src_off; // source byte offset of the body's opening '{'
    uint8_t inl_flags;
    bool emitted;
    uint8_t fenv_access : 1; // `#pragma STDC FENV_ACCESS` at the definition (#6796)
    uint8_t vis : 3; // `#pragma GCC visibility` at the definition (#6378)
    uint8_t is_extension : 1;
    uint8_t pad_vis : 3;
    uint8_t pack; // `#pragma pack` at the definition: the body's own records are laid out under it
    uint32_t tags_known; // WfEngine's
    uint32_t protos_known; // WfEngine's (#6732)
    uint32_t places_known; // WfEngine's
    uint32_t ov_limit; // overload candidate count at definition time (#6927)
    uint32_t last_name; // the last identifier, by number, in the body, or one behind it
};

#if BUSTER_WF_OPT
#define BUSTER_WF_B1_INVALID 255u // *b1_refused where the function has an error

// Whose words an error has that B1 found, so that both drivers say the same.
enum WfB1Error
{
    WF_B1_ERROR_ASKS,   // those of -O0's copy of the reader; if it finds none, the function has none
    WF_B1_ERROR_HOLDS,  // that copy's or, where it finds none, B1's: it has no such check
    WF_B1_ERROR_STANDS, // B1's: that copy can't come to it again, only to a later one
};
#endif

BUSTER_WF_PRESERVE_COLD
static void wf_fail_cold(WfEngine* eng, const char* reason)
{
#if BUSTER_WF_OPT
    // -O0's copy of the reader reads a function that B1 refused, and finds its errors.
    const bool counts = !eng->failed && (eng->b1_refused == NULL || *eng->b1_refused == 0u);
#else
    const bool counts = !eng->failed;
#endif
    if (counts)
    {
        eng->failed = true;
        eng->fail_limit = false;
        eng->fail_reason = reason;
#if BUSTER_WF_OPT
        if (eng->b1_refused != NULL)
        {
            *eng->b1_refused = BUSTER_WF_B1_INVALID;
            // Nothing parses a struct or a prototype again.
            eng->b1_error = eng->tile == eng->lazy_tile ? WF_B1_ERROR_STANDS : WF_B1_ERROR_ASKS;
        }
#endif
    }
}

// Fails for what is right and isn't supported. In a structure's body that nothing uses it doesn't matter (wf_read_body_here_cold).
BUSTER_WF_PRESERVE_COLD
static void wf_fail_limit_cold(WfEngine* eng, const char* reason)
{
    const bool was_failed = eng->failed;
    wf_fail_cold(eng, reason);
    eng->fail_limit = eng->fail_limit || (eng->failed && !was_failed);
}

BUSTER_WF_COLD
static WfDepBuf* wf_dep_ensure_cold(WfEngine* eng)
{
    if (eng->dep == NULL)
    {
        eng->dep = (WfDepBuf*)wf_slab_alloc(&eng->slab, sizeof(WfDepBuf), 64u);
        if (eng->dep == NULL)
        {
            wf_fail_cold(eng, "dependency buffer allocation failed");
        }
    }
    return eng->dep;
}

// Bit 10 of a function's flags notes a leading GNU `__extension__` on its definition (#6493), surviving optimizer
// capture inside `wf_fn_flags` without adding a cross-area opt_state hook.
#define BUSTER_WF_FN_EXTENSION_BIT (UINT32_C(1) << 10)

// Pedantic diagnostic policy (separate from language edition, GNU/ISO strict_ansi, and --opt-strict; #6493).
typedef enum WfDiagPedantic
{
    WF_DIAG_PEDANTIC_NONE = 0u,
    WF_DIAG_PEDANTIC_WARN = 1u,
    WF_DIAG_PEDANTIC_ERROR = 2u,
} WfDiagPedantic;

// Broad diagnostic category so severity policy is decided once in cold code.
typedef enum WfDiagClass
{
    WF_DIAG_CLASS_INVALID_C = 0u,
    WF_DIAG_CLASS_EXTENSION = 1u,
    WF_DIAG_CLASS_UNSUPPORTED = 2u,
    WF_DIAG_CLASS_INTERNAL = 3u,
} WfDiagClass;

// Stable diagnostic rule identifiers for shared policy, deduplication, and tests.
typedef enum WfDiagRule
{
    WF_DIAG_RULE_NONE = 0u,
    WF_DIAG_RULE_SIZEOF_VOID = 1u,
} WfDiagRule;

// Resolved diagnostic action applied once by wf_diag_report_cold.
typedef enum WfDiagSeverity
{
    WF_DIAG_SEV_IGNORE = 0u,
    WF_DIAG_SEV_WARN = 1u,
    WF_DIAG_SEV_ERROR = 2u,
} WfDiagSeverity;

typedef struct WfDiagFinding WfDiagFinding;
struct WfDiagFinding
{
    uint32_t tok;
    uint32_t prior_tok;
    const char* message;
    uint16_t rule;
    uint8_t cls;
    uint8_t pad;
};

typedef struct WfDiagMsg WfDiagMsg;
struct WfDiagMsg
{
    const char* message;
    int32_t file_hdr;      // -1 for main input file, >= 0 for eng->diag_src->spans[file_hdr]
    uint32_t report_off;   // eng->src byte offset of reported site
    uint32_t spell_off;    // eng->src byte offset of token spelling (part of dedup identity)
    uint32_t ctx_prev_off; // nearest preceding punctuator src_off (distinguishes repeated macro calls)
    uint32_t ctx_next_off; // nearest following punctuator src_off
    uint32_t file_rank;    // deterministic order key (0 for main file, 1 + file_hdr for headers)
    uint16_t rule;
    uint8_t severity;
    uint8_t pad;
};

typedef struct WfDiagBuf WfDiagBuf;
struct WfDiagBuf
{
    WfDiagMsg* msgs;
    uint32_t* ht;
    uint32_t count;
    uint32_t cap;
    uint32_t cap_limit;
    uint32_t ht_mask;
    uint32_t overflow_count;
    size_t msgs_map_bytes;
    size_t ht_map_bytes;
    WfDiagErrSite err;
};

// Lazily mapped immutable per-occurrence header source map for a unit (NULL when diag_pedantic == 0 or no headers).
// Each span freezes [src_start, src_end), occurrence path, and user/system classification so late reads and
// mixed user/system includes of one physical file never share or mutate one classification (#6493).
#define BUSTER_WF_DIAG_SRC_INIT_CAP 64u
#define BUSTER_WF_DIAG_SRC_MAX_CAP 65536u

typedef struct WfDiagSrcSpan WfDiagSrcSpan;
struct WfDiagSrcSpan
{
    uint64_t dev;
    uint64_t ino;
    uint32_t src_start;
    uint32_t src_end;
    uint32_t path_off;
    uint32_t path_len;
    int32_t parent_span;
    bool is_sys;
    bool local_sys;
    uint8_t pad[2];
};

typedef struct WfDiagSrcMap WfDiagSrcMap;
struct WfDiagSrcMap
{
    WfDiagSrcSpan* spans;
    uint32_t count;
    uint32_t cap;
    uint32_t cap_limit;
    size_t spans_map_bytes;
    int32_t frame_span[BUSTER_WF_MAX_INC_DEPTH];
    bool has_mixed;
    uint8_t pad[7];
};

static inline uint32_t wf_diag_msg_hash(const WfDiagMsg* m)
{
    uint64_t h = (uint64_t)m->rule * UINT64_C(0x9e3779b97f4a7c15);
    h = (h ^ (uint64_t)(uint32_t)m->file_hdr) * UINT64_C(0xbf58476d1ce4e5b9);
    h = (h ^ (uint64_t)m->report_off) * UINT64_C(0x94d049bb133111eb);
    h = (h ^ (uint64_t)m->spell_off) * UINT64_C(0x9e3779b97f4a7c15);
    h = (h ^ (uint64_t)m->ctx_prev_off) * UINT64_C(0xbf58476d1ce4e5b9);
    h = (h ^ (uint64_t)m->ctx_next_off) * UINT64_C(0x94d049bb133111eb);
    return (uint32_t)(h ^ (h >> 32));
}

static inline bool wf_diag_msg_same_key(const WfDiagMsg* a, const WfDiagMsg* b)
{
    return a->rule == b->rule && a->file_hdr == b->file_hdr && a->report_off == b->report_off &&
           a->spell_off == b->spell_off && a->ctx_prev_off == b->ctx_prev_off && a->ctx_next_off == b->ctx_next_off;
}

BUSTER_WF_COLD
static WfDiagBuf* wf_diag_buf_ensure_cold(WfEngine* eng)
{
    WfDiagBuf* buf = eng->diag_buf;
    if (buf == NULL && !eng->diag_fail_alloc)
    {
        void* const raw = mmap(NULL, sizeof(WfDiagBuf), PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (raw != MAP_FAILED)
        {
            const uint32_t cap = BUSTER_WF_DIAG_INIT_CAP;
            const uint32_t ht_cap = cap * 4u;
            const size_t msgs_bytes = (size_t)cap * sizeof(WfDiagMsg);
            const size_t ht_bytes = (size_t)ht_cap * sizeof(uint32_t);
            void* const mraw = mmap(NULL, msgs_bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
            void* const hraw = mmap(NULL, ht_bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
            if (mraw != MAP_FAILED && hraw != MAP_FAILED)
            {
                buf = (WfDiagBuf*)raw;
                buf->msgs = (WfDiagMsg*)mraw;
                buf->ht = (uint32_t*)hraw;
                buf->cap = cap;
                buf->ht_mask = ht_cap - 1u;
                buf->msgs_map_bytes = msgs_bytes;
                buf->ht_map_bytes = ht_bytes;
                eng->diag_buf = buf;
            }
            else
            {
                if (mraw != MAP_FAILED)
                {
                    (void)munmap(mraw, msgs_bytes);
                }
                if (hraw != MAP_FAILED)
                {
                    (void)munmap(hraw, ht_bytes);
                }
                (void)munmap(raw, sizeof(WfDiagBuf));
            }
        }
    }
    return buf;
}

BUSTER_WF_COLD
static bool wf_diag_buf_grow_cold(const WfEngine* eng, WfDiagBuf* buf, const char** out_reason)
{
    bool ok = false;
    const char* reason = "diagnostic buffer capacity exceeded";
    const uint32_t max_cap = buf->cap_limit != 0u && buf->cap_limit < BUSTER_WF_DIAG_MAX_CAP
                                 ? buf->cap_limit
                                 : BUSTER_WF_DIAG_MAX_CAP;
    if (buf->cap < max_cap)
    {
        reason = "diagnostic buffer allocation failed";
        if (!eng->diag_fail_alloc)
        {
            const uint32_t ncap = buf->cap * 2u;
            const uint32_t nht_cap = ncap * 4u;
            const size_t nmsgs_bytes = (size_t)ncap * sizeof(WfDiagMsg);
            const size_t nht_bytes = (size_t)nht_cap * sizeof(uint32_t);
            void* const mraw = mmap(NULL, nmsgs_bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
            void* const hraw = mmap(NULL, nht_bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
            if (mraw != MAP_FAILED && hraw != MAP_FAILED)
            {
                WfDiagMsg* const nmsgs = (WfDiagMsg*)mraw;
                uint32_t* const nht = (uint32_t*)hraw;
                const uint32_t nmask = nht_cap - 1u;
                memcpy(nmsgs, buf->msgs, (size_t)buf->count * sizeof(WfDiagMsg));
                for (uint32_t i = 0u; i < buf->count; i += 1u)
                {
                    uint32_t slot = wf_diag_msg_hash(&nmsgs[i]) & nmask;
                    while (nht[slot] != 0u)
                    {
                        slot = (slot + 1u) & nmask;
                    }
                    nht[slot] = i + 1u;
                }
                (void)munmap(buf->msgs, buf->msgs_map_bytes);
                (void)munmap(buf->ht, buf->ht_map_bytes);
                buf->msgs = nmsgs;
                buf->ht = nht;
                buf->cap = ncap;
                buf->ht_mask = nmask;
                buf->msgs_map_bytes = nmsgs_bytes;
                buf->ht_map_bytes = nht_bytes;
                ok = true;
            }
            else
            {
                if (mraw != MAP_FAILED)
                {
                    (void)munmap(mraw, nmsgs_bytes);
                }
                if (hraw != MAP_FAILED)
                {
                    (void)munmap(hraw, nht_bytes);
                }
            }
        }
    }
    if (!ok && out_reason != NULL)
    {
        *out_reason = reason;
    }
    return ok;
}

BUSTER_WF_COLD
static WfDiagSrcMap* wf_diag_src_ensure_cold(WfEngine* eng)
{
    WfDiagSrcMap* sm = eng->diag_src;
    if (sm == NULL)
    {
        if (!eng->diag_fail_alloc)
        {
            void* const raw = mmap(NULL, sizeof(WfDiagSrcMap), PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
            if (raw != MAP_FAILED)
            {
                const uint32_t cap = BUSTER_WF_DIAG_SRC_INIT_CAP;
                const size_t bytes = (size_t)cap * sizeof(WfDiagSrcSpan);
                void* const sraw = mmap(NULL, bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
                if (sraw != MAP_FAILED)
                {
                    sm = (WfDiagSrcMap*)raw;
                    sm->spans = (WfDiagSrcSpan*)sraw;
                    sm->cap = cap;
                    sm->spans_map_bytes = bytes;
                    for (uint32_t i = 0u; i < BUSTER_WF_MAX_INC_DEPTH; i += 1u)
                    {
                        sm->frame_span[i] = -1;
                    }
                    eng->diag_src = sm;
                }
                else
                {
                    (void)munmap(raw, sizeof(WfDiagSrcMap));
                }
            }
        }
        if (sm == NULL)
        {
            eng->fail_from_diag = true;
            wf_fail_cold(eng, "diagnostic source map allocation failed");
        }
    }
    return sm;
}

BUSTER_WF_COLD
static int32_t wf_diag_src_add_cold(WfEngine* eng, const WfDiagSrcSpan* span)
{
    int32_t idx = -1;
    WfDiagSrcMap* const sm = wf_diag_src_ensure_cold(eng);
    if (sm != NULL)
    {
        const uint32_t max_cap = sm->cap_limit != 0u && sm->cap_limit < BUSTER_WF_DIAG_SRC_MAX_CAP
                                     ? sm->cap_limit
                                     : BUSTER_WF_DIAG_SRC_MAX_CAP;
        if (sm->count >= max_cap)
        {
            eng->fail_from_diag = true;
            wf_fail_cold(eng, "diagnostic source map capacity exceeded");
        }
        else
        {
            bool room = sm->count < sm->cap;
            if (!room)
            {
                if (!eng->diag_fail_alloc && sm->cap < BUSTER_WF_DIAG_SRC_MAX_CAP)
                {
                    const uint32_t ncap = sm->cap * 2u;
                    const size_t nbytes = (size_t)ncap * sizeof(WfDiagSrcSpan);
                    void* const nraw = mmap(NULL, nbytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
                    if (nraw != MAP_FAILED)
                    {
                        memcpy(nraw, sm->spans, (size_t)sm->count * sizeof(WfDiagSrcSpan));
                        (void)munmap(sm->spans, sm->spans_map_bytes);
                        sm->spans = (WfDiagSrcSpan*)nraw;
                        sm->cap = ncap;
                        sm->spans_map_bytes = nbytes;
                        room = true;
                    }
                }
                if (!room)
                {
                    eng->fail_from_diag = true;
                    wf_fail_cold(eng, "diagnostic source map allocation failed");
                }
            }
            if (room)
            {
                idx = (int32_t)sm->count;
                sm->spans[sm->count] = *span;
                sm->count += 1u;
            }
        }
    }
    return idx;
}

static inline WfDiagMark wf_diag_mark(const WfEngine* eng)
{
    WfDiagMark m = { 0 };
    const WfDiagBuf* const buf = eng->diag_buf;
    if (BUSTER_UNLIKELY(buf != NULL))
    {
        m.count = buf->count;
        m.overflow_count = buf->overflow_count;
        m.err = buf->err;
    }
    return m;
}

BUSTER_WF_COLD
static void wf_diag_rewind_cold(WfEngine* eng, uint32_t mark_count)
{
    WfDiagBuf* const buf = eng->diag_buf;
    if (buf != NULL && mark_count < buf->count)
    {
        const uint32_t mask = buf->ht_mask;
        while (buf->count > mark_count)
        {
            buf->count -= 1u;
            const uint32_t target = buf->count + 1u;
            const WfDiagMsg* const m = &buf->msgs[buf->count];
            uint32_t slot = wf_diag_msg_hash(m) & mask;
            bool found = false;
            for (uint32_t pr = 0u; !found && pr <= mask; pr += 1u)
            {
                const uint32_t e = buf->ht[slot];
                if (e == 0u)
                {
                    break;
                }
                if (e == target)
                {
                    found = true;
                    break;
                }
                slot = (slot + 1u) & mask;
            }
            if (found)
            {
                uint32_t hole = slot;
                uint32_t cur = (hole + 1u) & mask;
                while (buf->ht[cur] != 0u)
                {
                    const uint32_t entry = buf->ht[cur];
                    const uint32_t home = wf_diag_msg_hash(&buf->msgs[entry - 1u]) & mask;
                    const uint32_t dist_cur = (cur - home) & mask;
                    const uint32_t dist_hole = (hole - home) & mask;
                    if (dist_hole < dist_cur)
                    {
                        buf->ht[hole] = entry;
                        hole = cur;
                    }
                    cur = (cur + 1u) & mask;
                }
                buf->ht[hole] = 0u;
            }
        }
    }
}

static inline void wf_diag_rewind(WfEngine* eng, WfDiagMark mark)
{
    WfDiagBuf* const buf = eng->diag_buf;
    if (BUSTER_UNLIKELY(buf != NULL))
    {
        if (mark.count < buf->count)
        {
            wf_diag_rewind_cold(eng, mark.count);
        }
        buf->overflow_count = mark.overflow_count;
        buf->err = mark.err;
    }
}

BUSTER_WF_COLD
static void wf_diag_reset_cold(WfEngine* eng)
{
    WfDiagBuf* const buf = eng->diag_buf;
    if (buf != NULL)
    {
        if (buf->count != 0u && buf->ht != NULL)
        {
            memset(buf->ht, 0, (size_t)(buf->ht_mask + 1u) * sizeof(uint32_t));
        }
        buf->count = 0u;
        buf->cap_limit = 0u;
        buf->overflow_count = 0u;
        buf->err.valid = false;
    }
    WfDiagSrcMap* const sm = eng->diag_src;
    if (sm != NULL)
    {
        sm->count = 0u;
        sm->cap_limit = 0u;
        sm->has_mixed = false;
        for (uint32_t i = 0u; i < BUSTER_WF_MAX_INC_DEPTH; i += 1u)
        {
            sm->frame_span[i] = -1;
        }
    }
}

static inline void wf_diag_reset(WfEngine* eng)
{
    eng->diag_uneval_depth = 0u;
    eng->fail_from_diag = false;
    eng->diag_decl_extension = false;
    eng->diag_fn_extension = false;
    eng->diag_fail_alloc = false;
    eng->diag_fn_floor = 0u;
    if (BUSTER_UNLIKELY(eng->diag_buf != NULL || eng->diag_src != NULL))
    {
        wf_diag_reset_cold(eng);
    }
}

BUSTER_WF_COLD
static void wf_diag_destroy_cold(WfEngine* eng)
{
    WfDiagBuf* const buf = eng->diag_buf;
    if (buf != NULL)
    {
        if (buf->msgs != NULL)
        {
            (void)munmap(buf->msgs, buf->msgs_map_bytes);
        }
        if (buf->ht != NULL)
        {
            (void)munmap(buf->ht, buf->ht_map_bytes);
        }
        (void)munmap(buf, sizeof(WfDiagBuf));
        eng->diag_buf = NULL;
    }
    WfDiagSrcMap* const sm = eng->diag_src;
    if (sm != NULL)
    {
        if (sm->spans != NULL)
        {
            (void)munmap(sm->spans, sm->spans_map_bytes);
        }
        (void)munmap(sm, sizeof(WfDiagSrcMap));
        eng->diag_src = NULL;
    }
}

static inline void wf_diag_destroy(WfEngine* eng)
{
    if (BUSTER_UNLIKELY(eng->diag_buf != NULL || eng->diag_src != NULL))
    {
        wf_diag_destroy_cold(eng);
    }
}

// IEEE binary128 (__float128/_Float128) has no supported representation or operation lowering in the
// wavefront engine. Refuse a use rather than compiling the spelling as a 1-byte object (#5600).
static inline void wf_fail_binary128(WfEngine* eng)
{
    wf_fail_cold(eng, "__float128 and _Float128 (IEEE binary128) are not supported");
}

// Layout limits (#5311): every type and object is below 2^31 bytes, a function's frame below %rbp is below 2^31
// bytes and .bss and .tbss each end at or below 2^32 - 16 bytes, so their 16-byte alignment cannot wrap. The records hold sizes and offsets in 32 bits, so layout
// computes them in 64 bits and a compile that reaches a limit stops here instead of wrapping.
#define BUSTER_WF_OBJ_LIMIT (UINT64_C(1) << 31)
#define BUSTER_WF_SECTION_LIMIT (UINT64_C(1) << 32)

static inline __attribute__((always_inline)) uint32_t wf_checked_size(WfEngine* eng, uint64_t bytes)
{
    uint32_t result = (uint32_t)bytes;
    if (BUSTER_UNLIKELY(bytes >= BUSTER_WF_OBJ_LIMIT))
    {
        wf_fail_cold(eng, "type or object size reaches 2^31 bytes");
        result = 0u;
    }
    return result;
}

// An array dimension from a constant expression: 0 for none or a non-positive value, refused from 2^31.
static inline __attribute__((always_inline)) uint32_t wf_array_dim(WfEngine* eng, int64_t dim)
{
    uint32_t result = 0u;
    if (BUSTER_UNLIKELY(dim < 0))
    {
        // C17 6.7.6.2p1. GNU C has arrays of no elements.
        wf_fail_cold(eng, "an array has a negative size");
    }
    else if (dim > 0)
    {
        if (BUSTER_UNLIKELY((uint64_t)dim >= BUSTER_WF_OBJ_LIMIT))
        {
            wf_fail_cold(eng, "array dimension reaches 2^31");
        }
        else
        {
            result = (uint32_t)dim;
        }
    }
    return result;
}

// The end of an object placed at `off` in .bss or .tbss, refused past 2^32 - 16 bytes.
static inline __attribute__((always_inline)) uint32_t wf_section_end(WfEngine* eng, uint32_t off, uint32_t size)
{
    const uint64_t end = (uint64_t)off + size;
    uint32_t result = (uint32_t)end;
    if (BUSTER_UNLIKELY(end > BUSTER_WF_SECTION_LIMIT - 16u))
    {
        wf_fail_cold(eng, ".bss or .tbss passes 2^32 - 16 bytes");
        result = off;
    }
    return result;
}

// Moves the frame's next slot down by `bytes`; refuses a frame that reaches 2^31 bytes below %rbp.
static inline __attribute__((always_inline)) int32_t wf_frame_sub(WfEngine* eng, uint32_t bytes)
{
    const int64_t next = (int64_t)eng->fn_next_slot - (int64_t)bytes;
    int32_t result = (int32_t)next;
    if (BUSTER_UNLIKELY(next <= -(int64_t)BUSTER_WF_OBJ_LIMIT + 16 || next > 0))
    {
        wf_fail_cold(eng, "local frame reaches 2^31 bytes");
        result = eng->fn_next_slot;
    }
    eng->fn_next_slot = result;
    return result;
}

// Fails with `'NAME' SUFFIX`, kept in the engine's own text buffer: an input that couldn't be read is
// named, as the drivers name the source file they couldn't open (#5316).
BUSTER_WF_PRESERVE_COLD
static void wf_fail_named_cold(WfEngine* eng, const char* name, const char* suffix)
{
    if (!eng->failed)
    {
        const uint32_t cap = (uint32_t)sizeof(eng->fail_text);
        const size_t name_len = strlen(name);
        const size_t suffix_len = strlen(suffix);
        const uint32_t nl = name_len < (size_t)(cap - 4u) ? (uint32_t)name_len : cap - 4u;
        const uint32_t room = cap - 3u - nl;
        const uint32_t sl = suffix_len < (size_t)room ? (uint32_t)suffix_len : room;
        eng->fail_text[0] = '\'';
        memcpy(eng->fail_text + 1u, name, nl);
        eng->fail_text[1u + nl] = '\'';
        memcpy(eng->fail_text + 2u + nl, suffix, sl);
        eng->fail_text[2u + nl + sl] = '\0';
        wf_fail_cold(eng, eng->fail_text);
    }
}

// Copies a failure reason from another engine, taking its text along when the reason lives in that
// engine's buffer: the pipe's frontend engine is unmapped before the driver prints the reason.
BUSTER_WF_PRESERVE_COLD
static void wf_fail_adopt_cold(WfEngine* eng, const WfEngine* from, const char* reason)
{
    if (reason == from->fail_text)
    {
        memcpy(eng->fail_text, from->fail_text, sizeof(eng->fail_text));
        eng->fail_reason = eng->fail_text;
    }
    else
    {
        eng->fail_reason = reason;
    }
}

// Parameter idx's word (wf_param_word).
static inline __attribute__((always_inline)) uint32_t wf_fn_sig_param_word(const WfEngine* eng, const WfFnSig* sig, uint32_t idx)
{
    uint32_t result;
    if (BUSTER_LIKELY(idx < BUSTER_WF_SIG_INLINE_PARAMS))
    {
        result = sig->param_words[idx];
    }
    else
    {
        const uint32_t eidx = (uint32_t)sig->ext_off + (idx - BUSTER_WF_SIG_INLINE_PARAMS);
        result = eidx < eng->fn_sig_ext_used ? eng->fn_sig_ext_words[eidx] : 2u;
    }
    return result;
}

static inline __attribute__((always_inline)) uint32_t wf_fn_sig_param_type(const WfEngine* eng, const WfFnSig* sig, uint32_t idx)
{
    return wf_param_word_type(eng, wf_fn_sig_param_word(eng, sig, idx));
}

// Room for NEED words in fn_sig_ext_words, of which a signature's ext_off reaches 65,536 (compiler/memory.c).
BUSTER_WF_PRESERVE_COLD static bool wf_grow_fn_sig_ext_cold(WfEngine* eng, uint32_t need);

// O(1) half-precision containment kind of type word T (#6028): 0 = none, 1 = _Float16, 2 = __bf16.
// Propagated at type creation into WfStructInfo.lazy_flags, arr_ht_slots, and WfFnSig.abi_meta so checks never walk types.
BUSTER_WF_PRESERVE_END_COLD_OZ
static uint32_t wf_ty_hf_kind_slow_cold(const WfEngine* eng, uint32_t t)
{
    uint32_t kind = 0u;
    if (wf_ty_is_half_float(t))
    {
        kind = (t & BUSTER_WF_TY_UNSIGNED) != 0u ? 2u : 1u;
    }
    else if (wf_ty_is_half_float_pointee_ptr(t))
    {
        kind = (t & BUSTER_WF_TY_PUNSIGNED) != 0u ? 2u : 1u;
    }
    else if (wf_ty_is_fnptr(t) || wf_ty_is_fn_type(t) ||
             ((t & BUSTER_WF_TY_STRUCT) == 0u && (t & (BUSTER_WF_TY_ARRAY | BUSTER_WF_TY_VOID)) != 0u && (t & BUSTER_WF_TY_PTR_MASK) != 0u))
    {
        const uint32_t aid = (t & BUSTER_WF_TY_ID_MASK) >> BUSTER_WF_TY_ID_SHIFT;
        if (aid != 0u && aid <= eng->arr_count)
        {
            kind = (uint32_t)((eng->arr_ht_slots[aid] & BUSTER_WF_ARRAY_HF_MASK) >> BUSTER_WF_ARRAY_HF_SHIFT);
        }
    }
    else if ((t & BUSTER_WF_TY_STRUCT) != 0u)
    {
        const uint32_t sid = (t & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT;
        if (sid != 0u && sid <= eng->struct_count)
        {
            kind = (uint32_t)((eng->structs[sid].lazy_flags & BUSTER_WF_STRUCT_HF_MASK) >> BUSTER_WF_STRUCT_HF_SHIFT);
        }
    }
    return kind;
}

// The bits that a type word has some of if a half-precision type can be in it: the type's own, and those of the types that hold others.
#define BUSTER_WF_TY_HF_HOLDERS (BUSTER_WF_TY_HALF_FLOAT | BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_ARRAY | BUSTER_WF_TY_VOID)

// Whether T is a structure, or a pointer to one, whose row says that none of the FLAGS of WfStructInfo.lazy_flags is set. One header with a
// half-precision typedef, as every SSE2 header is, has each type in the unit asked about, and nearly all that get past the word are these.
static inline __attribute__((always_inline)) bool wf_ty_is_record_without(const WfEngine* eng, uint32_t t, uint32_t flags)
{
    const uint32_t sid = (t & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT;
    return (t & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_ARRAY | BUSTER_WF_TY_VOID)) == BUSTER_WF_TY_STRUCT && sid <= eng->struct_count &&
           (eng->structs[sid].lazy_flags & flags) == 0u;
}

// Whether a half-precision type can be in T. The system headers' few vectors of them come one behind the other, so that a structure's number says
// no for all of a unit's own, and a type is asked about without a branch on what it is.
static inline __attribute__((always_inline)) bool wf_ty_may_hold_half_float(const WfEngine* eng, uint32_t t)
{
    const uint32_t is_struct = 0u - ((t / BUSTER_WF_TY_STRUCT) & 1u);
    const uint32_t sid = ((t & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT) & is_struct;
    // An array or a function has a number; `void` alone has none.
    const bool numbered = ((uint32_t)((t & (BUSTER_WF_TY_ARRAY | BUSTER_WF_TY_VOID)) != 0u) & (uint32_t)((t & BUSTER_WF_TY_ID_MASK) != 0u)) != 0u;
    return ((uint32_t)numbered | (t & BUSTER_WF_TY_HALF_FLOAT & ~is_struct) | (uint32_t)(sid - eng->half_float_first < eng->half_float_span)) != 0u;
}

static inline __attribute__((always_inline)) uint32_t wf_ty_hf_kind(const WfEngine* eng, uint32_t t)
{
    uint32_t kind = 0u;
    if (BUSTER_UNLIKELY(wf_ty_may_hold_half_float(eng, t)))
    {
        kind = wf_ty_hf_kind_slow_cold(eng, t);
    }
    return kind;
}

BUSTER_WF_COLD
static uint32_t wf_fn_sig_hf_kind_cold(const WfEngine* eng, const WfFnSig* sig)
{
    uint32_t kind = 0u;
    if ((sig->abi_meta & BUSTER_WF_SIG_META_HALF_FLOAT) != 0u)
    {
        for (uint32_t pi = 0u; pi < sig->nparams && kind == 0u; pi += 1u)
        {
            kind = wf_ty_hf_kind(eng, wf_fn_sig_param_type(eng, sig, pi));
        }
    }
    return kind;
}

BUSTER_WF_PRESERVE_COLD
static void wf_fn_sig_set_params_cold(WfEngine* eng, WfFnSig* sig, const uint32_t* param_words, uint32_t nparams, bool is_variadic)
{
    bool done = false;
    if (BUSTER_UNLIKELY(nparams > BUSTER_WF_MAX_PARAMS))
    {
        wf_fail_cold(eng, "function parameter count exceeds BUSTER_WF_MAX_PARAMS");
        nparams = BUSTER_WF_MAX_PARAMS;
    }
    sig->nparams = (uint8_t)nparams;
    uint8_t meta = is_variadic ? BUSTER_WF_SIG_META_VARIADIC : 0u;
    if (BUSTER_UNLIKELY(eng->has_half_float_typedef))
    {
        for (uint32_t i = 0u; i < nparams; i += 1u)
        {
            if (wf_ty_hf_kind(eng, wf_param_word_type(eng, param_words[i])) != 0u)
            {
                meta |= BUSTER_WF_SIG_META_HALF_FLOAT;
                break;
            }
        }
    }
    sig->abi_meta = meta;
    sig->ret_plan = 0u;
    sig->ext_off = 0u;
    const uint32_t n_in = nparams < BUSTER_WF_SIG_INLINE_PARAMS ? nparams : BUSTER_WF_SIG_INLINE_PARAMS;
    for (uint32_t i = 0u; i < n_in; i += 1u)
    {
        sig->param_words[i] = param_words[i];
    }
    if (BUSTER_UNLIKELY(nparams > BUSTER_WF_SIG_INLINE_PARAMS))
    {
        const uint32_t extra = nparams - BUSTER_WF_SIG_INLINE_PARAMS;
        if (eng->fn_sig_ext_used + extra > eng->fn_sig_ext_cap && !wf_grow_fn_sig_ext_cold(eng, eng->fn_sig_ext_used + extra))
        {
            wf_fail_cold(eng, BUSTER_WF_NO_SIG_ROOM);
            done = true;
        }
        if (!done)
        {
            sig->ext_off = (uint16_t)eng->fn_sig_ext_used;
            memcpy(eng->fn_sig_ext_words + eng->fn_sig_ext_used, param_words + BUSTER_WF_SIG_INLINE_PARAMS, (size_t)extra * sizeof(uint32_t));
            eng->fn_sig_ext_used += extra;
        }
    }
}

// Bit 31 in ident_str_off[id] selects a zero-copy slice inside eng->src instead of eng->str_pool;
// bit 31 in WfObjSym.name_off stores ident_id directly so wf_build_elf avoids strlen().
#define BUSTER_WF_IDENT_SRC_BIT UINT32_C(0x80000000)

static inline __attribute__((always_inline)) const uint8_t* wf_ident_ptr(const WfEngine* eng, uint32_t id)
{
    const uint32_t off = eng->ident_str_off[id];
    const uint8_t* const base = (off & BUSTER_WF_IDENT_SRC_BIT) != 0u ? eng->src : eng->str_pool;
    return base + (off & ~BUSTER_WF_IDENT_SRC_BIT);
}

static inline bool wf_ident_is_main(const WfEngine* eng, uint32_t id)
{
    return eng->ident_str_len[id] == 4u && memcmp(wf_ident_ptr(eng, id), "main", 4u) == 0;
}

// Fails for the name ID, which nothing declares. If it is one of the implementation's (C17 7.1.3), the engine lacks something: `_Float16 x;` isn't
// supported, and `Float x;` is wrong.
BUSTER_WF_PRESERVE_COLD
static void wf_fail_name_cold(WfEngine* eng, const char* reason, uint32_t id)
{
    const uint8_t* const name = wf_ident_ptr(eng, id);
    const bool reserved = eng->ident_str_len[id] > 1u && name[0] == '_' && (name[1] == '_' || (name[1] >= 'A' && name[1] <= 'Z'));
    if (reserved)
    {
        wf_fail_limit_cold(eng, reason);
    }
    else
    {
        wf_fail_cold(eng, reason);
    }
}

// wf_fail_named_cold for identifier `id`, whose text has no terminator of its own.
BUSTER_WF_PRESERVE_COLD
static void wf_fail_ident_cold(WfEngine* eng, uint32_t id, const char* suffix)
{
    char name[64];
    const uint32_t len = eng->ident_str_len[id];
    const uint32_t n = len < sizeof(name) - 1u ? len : (uint32_t)sizeof(name) - 1u;
    memcpy(name, wf_ident_ptr(eng, id), n);
    name[n] = '\0';
    wf_fail_named_cold(eng, name, suffix);
}

// Compact inline fixed-width byte store for 1..8 B values (exact [0, len) bounds, ASan/UBSan/MSan safe).
static inline void wf_store_u64_le8(uint8_t* restrict dst, uint64_t val, uint32_t len)
{
    if (len == 8u)
    {
        memcpy(dst, &val, 8u);
    }
    else if (len >= 4u)
    {
        const uint32_t lo = (uint32_t)val;
        const uint32_t hi = (uint32_t)(val >> ((len - 4u) * 8u));
        memcpy(dst, &lo, 4u);
        memcpy(dst + len - 4u, &hi, 4u);
    }
    else if (len >= 2u)
    {
        const uint16_t lo = (uint16_t)val;
        memcpy(dst, &lo, 2u);
        dst[len - 1u] = (uint8_t)(val >> ((len - 1u) * 8u));
    }
    else if (len == 1u)
    {
        dst[0] = (uint8_t)val;
    }
}

// Compact GPR-only inline copy for <= 16 B non-overlapping spans (exact [0, len) bounds, zero masked-store STLF stalls).
static inline void wf_copy_small_16(uint8_t* restrict dst, const uint8_t* restrict src, uint32_t len)
{
    if (BUSTER_LIKELY(len <= 16u))
    {
        if (len >= 8u)
        {
            uint64_t lo;
            uint64_t hi;
            memcpy(&lo, src, 8u);
            memcpy(&hi, src + len - 8u, 8u);
            memcpy(dst, &lo, 8u);
            memcpy(dst + len - 8u, &hi, 8u);
        }
        else if (len >= 4u)
        {
            uint32_t lo;
            uint32_t hi;
            memcpy(&lo, src, 4u);
            memcpy(&hi, src + len - 4u, 4u);
            memcpy(dst, &lo, 4u);
            memcpy(dst + len - 4u, &hi, 4u);
        }
        else if (len >= 2u)
        {
            uint16_t lo;
            memcpy(&lo, src, 2u);
            memcpy(dst, &lo, 2u);
            dst[len - 1u] = src[len - 1u];
        }
        else if (len == 1u)
        {
            dst[0] = src[0];
        }
    }
    else
    {
        memcpy(dst, src, len);
    }
}

// Inline fixed-width byte copy for 9..128 B non-overlapping spans (exact [0, len) bounds, zero memmove calls).
static inline void wf_copy_small_9_128(uint8_t* restrict dst, const uint8_t* restrict src, uint32_t len)
{
    if (len >= 64u)
    {
        const __m512i lo = _mm512_loadu_si512((const void*)src);
        const __m512i hi = _mm512_loadu_si512((const void*)(src + len - 64u));
        _mm512_storeu_si512((void*)dst, lo);
        _mm512_storeu_si512((void*)(dst + len - 64u), hi);
    }
    else if (len >= 32u)
    {
        const __m256i lo = _mm256_loadu_si256((const __m256i*)src);
        const __m256i hi = _mm256_loadu_si256((const __m256i*)(src + len - 32u));
        _mm256_storeu_si256((__m256i*)dst, lo);
        _mm256_storeu_si256((__m256i*)(dst + len - 32u), hi);
    }
    else if (len >= 16u)
    {
        const __m128i lo = _mm_loadu_si128((const __m128i*)src);
        const __m128i hi = _mm_loadu_si128((const __m128i*)(src + len - 16u));
        _mm_storeu_si128((__m128i*)dst, lo);
        _mm_storeu_si128((__m128i*)(dst + len - 16u), hi);
    }
    else
    {
        uint64_t lo;
        uint64_t hi;
        memcpy(&lo, src, 8u);
        memcpy(&hi, src + len - 8u, 8u);
        memcpy(dst, &lo, 8u);
        memcpy(dst + len - 8u, &hi, 8u);
    }
}

// ---------------------------------------------------------------------------
// M0 Instrumentation: Per-Stage Non-Multiplexed Perf, Census, and .wfr Recorder
// ---------------------------------------------------------------------------

typedef enum WfStageId
{
    WF_STG_READ = 0,
    WF_STG_LEX = 1,
    WF_STG_INTERN = 2,
    WF_STG_PP = 3,
    WF_STG_STRUCT = 4,
    WF_STG_FILE_SCOPE = 5,
    WF_STG_FUNC_BODY = 6,
    WF_STG_ENCODE = 7,
    WF_STG_ELF_WRITE = 8,
    WF_STG_COUNT = 9,
} WfStageId;

#define BUSTER_WF_PERF_MAX_EVENTS 4u

typedef struct WfPerfStages WfPerfStages;
struct WfPerfStages
{
    int fds[BUSTER_WF_PERF_MAX_EVENTS];
    uint32_t num_events;
    uint32_t cur_stage;
    bool active;
    uint64_t prev_val[BUSTER_WF_PERF_MAX_EVENTS];
    uint64_t prev_enabled;
    uint64_t prev_running;
    uint64_t stage_val[WF_STG_COUNT][BUSTER_WF_PERF_MAX_EVENTS];
    uint64_t stage_enabled[WF_STG_COUNT];
    uint64_t stage_running[WF_STG_COUNT];
    uint64_t transitions;
};

typedef enum WfCensusStmtKind
{
    WF_CSTMT_EXPR = 0,
    WF_CSTMT_DECL = 1,
    WF_CSTMT_IF = 2,
    WF_CSTMT_ELSE = 3,
    WF_CSTMT_WHILE = 4,
    WF_CSTMT_FOR = 5,
    WF_CSTMT_DO = 6,
    WF_CSTMT_SWITCH = 7,
    WF_CSTMT_CASE = 8,
    WF_CSTMT_RETURN = 9,
    WF_CSTMT_BREAK = 10,
    WF_CSTMT_CONTINUE = 11,
    WF_CSTMT_GOTO = 12,
    WF_CSTMT_LABEL = 13,
    WF_CSTMT_BLOCK = 14,
    WF_CSTMT_EMPTY = 15,
    WF_CSTMT_ASM = 16,
    WF_CSTMT_OTHER = 17,
    WF_CSTMT_COUNT = 18,
} WfCensusStmtKind;

typedef enum WfCensusForm
{
    WF_CFORM_IMM = 0,
    WF_CFORM_HOME = 1,
    WF_CFORM_FRAME = 2,
    WF_CFORM_GLOBAL = 3,
    WF_CFORM_MEM = 4,
    WF_CFORM_TEMP = 5,
    WF_CFORM_NONE = 6,
    WF_CFORM_COLD = 7,
    WF_CFORM_COUNT = 8,
} WfCensusForm;

typedef enum WfCensusTyCls
{
    WF_CTY_I8 = 0,
    WF_CTY_U8 = 1,
    WF_CTY_I16 = 2,
    WF_CTY_U16 = 3,
    WF_CTY_I32 = 4,
    WF_CTY_U32 = 5,
    WF_CTY_I64 = 6,
    WF_CTY_U64 = 7,
    WF_CTY_PTR = 8,
    WF_CTY_F32 = 9,
    WF_CTY_F64 = 10,
    WF_CTY_STRUCT = 11,
    WF_CTY_I128 = 12,
    WF_CTY_LDOUBLE = 13,
    WF_CTY_VEC = 14,
    WF_CTY_VOID_OTHER = 15,
    WF_CTY_COUNT = 16,
} WfCensusTyCls;

typedef enum WfCensusMacPlan
{
    WF_CMAC_EMPTY = 0,
    WF_CMAC_SINGLE = 1,
    WF_CMAC_OBJ_PLAIN = 2,
    WF_CMAC_OBJ_FLAT = 3,
    WF_CMAC_FUNC_EMPTY = 4,
    WF_CMAC_FUNC_WRAP_EMPTY = 5,
    WF_CMAC_FUNC_1P_BURST = 6,
    WF_CMAC_FUNC_D1B = 7,
    WF_CMAC_FUNC_D2_PLAIN = 8,
    WF_CMAC_FUNC_D2_FLAT7 = 9,
    WF_CMAC_FUNC_D2_FLAT8 = 10,
    WF_CMAC_FUNC_D2_PASTE9 = 11,
    WF_CMAC_DYNAMIC = 12,
    WF_CMAC_SLOW_PROSSER = 13,
    WF_CMAC_HDR_REPLAY = 14,
    WF_CMAC_COUNT = 15,
} WfCensusMacPlan;

typedef enum WfCensusDirKind
{
    WF_CDIR_INCLUDE = 0,
    WF_CDIR_INCLUDE_NEXT = 1,
    WF_CDIR_DEFINE = 2,
    WF_CDIR_UNDEF = 3,
    WF_CDIR_IF = 4,
    WF_CDIR_IFDEF = 5,
    WF_CDIR_IFNDEF = 6,
    WF_CDIR_ELIF = 7,
    WF_CDIR_ELSE = 8,
    WF_CDIR_ENDIF = 9,
    WF_CDIR_PRAGMA = 10,
    WF_CDIR_OTHER = 11,
    WF_CDIR_COUNT = 12,
} WfCensusDirKind;

// C3 (#5715): every lowerer arm that consumes tokens without emitting either records its inert tokens here or fails. The
// trace build counts tokens and invocations by arm; a gate matches the corpora's counts against the reviewed list.
typedef enum WfCensusSkipArm
{
    WF_CSKIP_FILE_SEMI = 0,
    WF_CSKIP_FILE_EXTENSION,
    WF_CSKIP_FILE_STATIC_ASSERT,
    WF_CSKIP_FILE_PRAGMA_PACK,
    WF_CSKIP_FILE_BAD_TYPE,
    WF_CSKIP_FILE_UNPARSED_DECL,
    WF_CSKIP_FILE_DECL_TAIL,
    WF_CSKIP_FILE_TYPEDEF_STALL,
    WF_CSKIP_STMT_SEMI,
    WF_CSKIP_STMT_ASSERT_VOID0,
    WF_CSKIP_STMT_EXTENSION,
    WF_CSKIP_STMT_STATIC_ASSERT,
    WF_CSKIP_STMT_PRAGMA_PACK,
    WF_CSKIP_STMT_EXPR_STALL,
    WF_CSKIP_LOCAL_BAD_TYPE,
    WF_CSKIP_LOCAL_DECL_STALL,
    WF_CSKIP_LOCAL_TYPEDEF_STALL,
    WF_CSKIP_STRUCT_SEMI,
    WF_CSKIP_STRUCT_BAD_TYPE,
    WF_CSKIP_STRUCT_MEMBER_STALL,
    WF_CSKIP_STRUCT_NESTED_STALL,
    WF_CSKIP_ENUM_STALL,
    WF_CSKIP_KR_PARAM_STALL,
    WF_CSKIP_CALL_ARG_STALL,
    WF_CSKIP_EXTENSION_TOK,
    WF_CSKIP_ATTR_TOK,
    WF_CSKIP_ASM_TOK,
    WF_CSKIP_INIT_EXCESS,
    WF_CSKIP_COUNT,
} WfCensusSkipArm;

typedef enum WfRecEvKind
{
    WF_REV_LEAF = 0,
    WF_REV_BINOP = 1,
    WF_REV_UNARY = 2,
    WF_REV_ASSIGN = 3,
    WF_REV_CALL = 4,
    WF_REV_MEMBER = 5,
    WF_REV_INDEX = 6,
    WF_REV_CAST = 7,
    WF_REV_SC_AND = 8,
    WF_REV_SC_OR = 9,
    WF_REV_TERNARY = 10,
    WF_REV_IF = 11,
    WF_REV_ELSE = 12,
    WF_REV_WHILE = 13,
    WF_REV_FOR = 14,
    WF_REV_FOR_STEP = 15,
    WF_REV_DO = 16,
    WF_REV_SWITCH = 17,
    WF_REV_CASE = 18,
    WF_REV_RETURN = 19,
    WF_REV_BREAK = 20,
    WF_REV_CONTINUE = 21,
    WF_REV_GOTO = 22,
    WF_REV_LABEL = 23,
    WF_REV_DECL = 24,
    WF_REV_BLOCK_END = 25,
    WF_REV_COLD = 26,
    WF_REV_COUNT = 27,
} WfRecEvKind;

typedef enum WfCfgEvKind WfCfgEvKind;
enum WfCfgEvKind
{
    WF_CFG_EV_LABEL_ALIAS = 1,
    WF_CFG_EV_LABEL_SPLIT = 2,
    WF_CFG_EV_JMP = 3,
    WF_CFG_EV_JCC = 4,
    WF_CFG_EV_RET = 5,
    WF_CFG_EV_IND_JMP = 6,
};

typedef struct WfCfgEv WfCfgEv;
struct WfCfgEv
{
    uint32_t lbl;
    uint8_t op;
    uint8_t pad[3];
};

typedef struct WfCensus WfCensus;
struct WfCensus
{
    uint64_t units;
    uint64_t src_bytes;
    uint64_t toks_expanded;
    uint64_t toks_file_scope;
    uint64_t toks_func_body;
    uint64_t funcs_total;
    uint64_t fn_len_hist[8]; // <=32, <=64, <=128, <=256, <=512, <=1024, <=4096, >4096

    uint64_t stmt_by_kind[WF_CSTMT_COUNT];
    uint64_t stmt_len_hist[8]; // 1..4, 5..8, 9..16, 17..32, 33..64, 65..128, 129..256, 257+
    uint64_t stmt_le64_count;
    uint64_t stmt_le64_toks;
    uint64_t stmt_all_toks;

    uint64_t rec_total;
    uint64_t rec_cold;
    uint64_t rec_by_ev[WF_REV_COUNT];
    uint64_t rec_by_tok_op[160];
    uint64_t rec_by_forms[WF_CFORM_COUNT][WF_CFORM_COUNT];
    uint64_t rec_by_ty[WF_CTY_COUNT];

    uint64_t call_by_arity[8]; // 0, 1, 2, 3, 4, 5, 6, 7+
    uint64_t call_direct;
    uint64_t call_indirect;
    uint64_t call_sret;
    uint64_t call_arg_forms[WF_CFORM_COUNT];

    uint64_t memb_dot;
    uint64_t memb_arrow;
    uint64_t memb_bf_load;
    uint64_t memb_bf_store;
    uint64_t memb_off_zero;
    uint64_t memb_off_disp8;
    uint64_t memb_off_disp32;

    uint64_t mac_stops[WF_CMAC_COUNT];
    uint64_t mac_toks_out;

    uint64_t dir_lines[WF_CDIR_COUNT];
    uint64_t skip_group_bytes;
    uint64_t skip_group_lines;
    uint64_t skip_toks[WF_CSKIP_COUNT];
    uint64_t skip_hits[WF_CSKIP_COUNT];
    // Where wf_test_seed_skip plants a silent `p += 1`: before the seed_skip-th statement or `}` read from here, 0 for
    // none. seeded_kind is the kind of the token it dropped.
    uint32_t seed_skip;
    uint8_t seeded_kind;

    uint64_t data_reloc_seen; // the relocations looked at for an earlier one at an offset (#6179)
    uint64_t data_reloc_indexed; // the searches that data_reloc_index answered (#6254), none with data_reloc_scan
    bool data_reloc_scan;
    // Work on jumps and re-entry, including functions lowered more than once (#6582, #6585).
    uint64_t jump_windows;
    uint64_t jump_origins;
    uint64_t jump_names;
    uint64_t jump_grammar;
    uint64_t jump_scope_tokens;
    uint64_t jump_steps;
    uint64_t jump_lists;
    uint64_t jump_copies;
    uint64_t redecl_updates; // binding updates in deferred-inline redeclaration rewind/restore (#6584)
    uint64_t const_strings; // the string literals that the declarations of functions' `const` objects were searched for (#7010),
    uint64_t const_string_windows; // and the vectors of 64 tokens that this took
    uint64_t member_steps; // the members that a list of them was read for: to find one, or to give all a place in eng->members (#6592)
    uint64_t fs_fn_decl;
    uint64_t fs_fn_def;
    uint64_t fs_fn_used;
    uint64_t fs_var_decl;
    uint64_t fs_var_def;
    uint64_t fs_var_used;
    uint64_t fs_struct_decl;
    uint64_t fs_struct_def;
    uint64_t fs_struct_used;
    uint64_t fs_typedef_decl;
    uint64_t fs_typedef_used;
    uint64_t fs_enum_const;

    uint64_t fn_locals_hist[8]; // 0, 1..5, 6..10, 11..20, 21..50, 51..100, 101..256, 257+
    uint64_t locals_total;
    uint64_t locals_shadow;
    uint64_t locals_home;
    uint64_t locals_frame;
    uint64_t params_total;

    uint64_t idiom_stmt_expr;
    uint64_t idiom_comp_lit;
    uint64_t idiom_switch;
    uint64_t idiom_case_range;
    uint64_t idiom_goto;
    uint64_t idiom_computed_goto;
    uint64_t idiom_inline_asm;
    uint64_t idiom_va_arg;
    uint64_t idiom_i128;
    uint64_t idiom_ldouble;
    uint64_t idiom_vec;
    uint64_t idiom_static_local;
    uint64_t idiom_local_type;
    uint64_t idiom_atomic;
    uint64_t idiom_bf_assign;

    // #5521 M0.3 CFG acyclicity, irreducibility, backward-goto & true-leaf census (trace-only; zero buster-cc cost).
    uint64_t fn_with_struct_loop;
    uint64_t fn_with_fwd_goto;
    uint64_t fn_with_bwd_goto;
    uint64_t fn_bwd_goto_no_struct_loop;
    uint64_t fn_with_computed_goto;
    uint64_t fn_irreducible_goto_duff;
    uint64_t fn_acyclic;
    uint64_t fn_cfg_unresolved_ind;
    uint64_t fn_cfg_incomplete;
    uint64_t fn_leaf_true;
    uint64_t fn_leaf_explicit_only;
    uint64_t fn_acyclic_leaf;
    uint64_t fn_total_mops;
    uint64_t cur_fn_explicit_calls;
    uint64_t cur_fn_implicit_calls;
    const char* cur_unit_name;
    void* fn_tsv_fp;
    // Per-function exact lowered control-flow event capture (#5521 M0.3, #5535/#5536 review fixes; trace-only).
    WfCfgEv* cfg_evs;
    uint32_t cfg_ev_count;
    uint32_t cfg_ev_cap;
    uint32_t cfg_mop_cursor;
    uint8_t cfg_in_func;
    uint8_t cfg_had_non_label;
    uint8_t cfg_oom;
    // The mop recorder of buster-wf --dump-mops (#5525, src/tests/compiler/mops.c), told of each batch of mops before it is
    // encoded, of each tile's end while its labels and function fixups still stand, and of a flushed prologue's frame size.
    void (*mop_sink)(struct WfEngine* eng, uint32_t event, uint32_t label, uint32_t value);
};

// WfCensus.mop_sink's events: VALUE mops are about to be encoded; the tile is done; the prologue of the function that starts
// at LABEL was encoded before its frame's size, VALUE, was known.
#define BUSTER_WF_MOP_SINK_BATCH 0u
#define BUSTER_WF_MOP_SINK_TILE 1u
#define BUSTER_WF_MOP_SINK_FRAME 2u

#define BUSTER_WF_REC_MAGIC UINT32_C(0x31524657) // "WFR1"
// A reader takes the version it was written for and refuses any other: the records are the structures below as they stand.
// Change it with any of them. Version 4 (#6202) has the types that have rows in a section of their own, and the code of
// each symbol's, member's and parameter's type. Version 5 has room for 128 parameters in a function.
#define BUSTER_WF_REC_VERSION 5u

typedef struct WfRecFileHeader WfRecFileHeader;
struct WfRecFileHeader
{
    uint32_t magic;
    uint32_t version;
    uint32_t n_units;
    uint32_t n_funcs;
    uint32_t n_syms;
    uint32_t n_structs;
    uint32_t n_fields;
    uint32_t n_toks;
    uint32_t n_events;
    uint32_t n_i64s;
    uint32_t n_f64s;
    uint32_t n_idents;
    uint32_t n_types;
};

typedef struct WfRecSym WfRecSym;
struct WfRecSym
{
    uint32_t unit_id;
    uint32_t ident_id;
    uint32_t ty;
    uint32_t aux; // sym_idx or struct_id or fn_sig_idx
    int64_t val;  // enum value or const_val
    uint8_t kind; // WfBindKind
    uint8_t pad[3];
    uint32_t code; // its type's, BUSTER_WF_TYPE_*: a row is WfRecType.number of the same unit
};

_Static_assert(sizeof(WfRecSym) == 32u && offsetof(WfRecSym, code) == 28u, "WfRecSym is part of BUSTER_WF_REC_VERSION's format");

typedef struct WfRecStruct WfRecStruct;
struct WfRecStruct
{
    uint32_t unit_id;
    uint32_t sid;
    uint32_t size;
    uint32_t align;
    uint32_t first_field;
    uint32_t field_count;
    uint8_t is_union;
    uint8_t is_vector;
    uint16_t pad;
};

typedef struct WfRecField WfRecField;
struct WfRecField
{
    uint32_t ident_id;
    uint32_t byte_off;
    uint32_t ty;
    uint8_t bf_pos;
    uint8_t bf_width;
    uint16_t code; // its type's
};

// A type that has a row, and for an enum its integer type's word, BUSTER_WF_ENUM_OPEN if the unit doesn't complete it.
typedef struct WfRecType WfRecType;
struct WfRecType
{
    uint32_t unit_id;
    uint32_t number;
    WfTypeRow row;
    uint32_t enum_word;
};

typedef struct WfRecFunc WfRecFunc;
struct WfRecFunc
{
    uint32_t unit_id;
    uint32_t fn_id;
    uint32_t ret_ty;
    uint32_t tok_start;
    uint32_t tok_count;
    uint32_t ev_start;
    uint32_t ev_count;
    uint32_t mop_count;
    uint32_t frame_size;
    uint32_t i64_base;
    uint32_t f64_base;
    uint16_t nparams;
    uint16_t nlocals;
    uint32_t flags; // bit0=variadic, bit1=sret, bit2=has_cold
    uint32_t param_ids[BUSTER_WF_MAX_PARAMS];
    uint32_t param_tys[BUSTER_WF_MAX_PARAMS];
    uint16_t param_codes[BUSTER_WF_MAX_PARAMS]; // their types'
};

typedef struct WfRecTok WfRecTok;
struct WfRecTok
{
    uint8_t kind;
    uint8_t tok_len;
    uint8_t bdepth;
    uint8_t pdepth;
    uint32_t data;
};
_Static_assert(sizeof(WfRecTok) == 8u, "WfRecTok must be 8 bytes");

typedef struct WfRecEvent WfRecEvent;
struct WfRecEvent
{
    uint8_t ev_kind;    // WfRecEvKind
    uint8_t op_tok;     // WF_TOK_* operator
    uint8_t res_ty_cls; // WfCensusTyCls
    uint8_t lhs_form;   // WfCensusForm
    uint8_t rhs_form;   // WfCensusForm
    uint8_t lhs_ty_cls; // WfCensusTyCls
    uint8_t rhs_ty_cls; // WfCensusTyCls
    uint8_t flags;      // bit0=cold, bit1=call, bit2=branch, bit3=lval
    uint32_t tok_rel;   // offset relative to function body start
    uint32_t aux;       // arity / member_off / label_id / slot
};
_Static_assert(sizeof(WfRecEvent) == 16u, "WfRecEvent must be 16 bytes");

typedef struct WfRecorder WfRecorder;
struct WfRecorder
{
    uint32_t cur_unit;
    uint32_t cur_func_idx;
    bool in_func;
    uint32_t cur_i64_base;
    uint32_t cur_f64_base;
    uint32_t max_ident_id;

    WfRecSym* syms;
    uint32_t sym_count;
    uint32_t sym_cap;

    WfRecStruct* structs;
    uint32_t struct_count;
    uint32_t struct_cap;

    WfRecField* fields;
    uint32_t field_count;
    uint32_t field_cap;

    WfRecType* types;
    uint32_t type_count;
    uint32_t type_cap;

    WfRecFunc* funcs;
    uint32_t func_count;
    uint32_t func_cap;

    WfRecTok* toks;
    uint32_t tok_count;
    uint32_t tok_cap;

    WfRecEvent* events;
    uint32_t ev_count;
    uint32_t ev_cap;

    int64_t* i64s;
    uint32_t i64_count;
    uint32_t i64_cap;

    double* f64s;
    uint32_t f64_count;
    uint32_t f64_cap;
};

#ifndef BUSTER_WF_ENABLE_TRACE
#define BUSTER_WF_ENABLE_TRACE 1
#endif

#if BUSTER_WF_ENABLE_TRACE
BUSTER_WF_PRESERVE_COLD static void wf_perf_switch_cold(WfEngine* eng, uint32_t new_stage);
BUSTER_WF_PRESERVE_COLD static void wf_rec_event_cold(
    WfEngine* eng, uint8_t ev_kind, uint8_t op_tok, uint32_t res_ty,
    uint64_t lhs_val, uint64_t rhs_val, uint8_t flags, uint32_t tok_pos, uint32_t aux);
BUSTER_WF_PRESERVE_COLD static void wf_rec_func_begin_cold(
    WfEngine* eng, uint32_t fn_id, uint32_t ret_ty, uint32_t body_start, uint32_t body_end,
    uint32_t nparams, const uint32_t* param_ids, const uint32_t* param_tys, bool is_var, bool is_sret);
BUSTER_WF_PRESERVE_COLD static void wf_rec_func_end_cold(WfEngine* eng, uint32_t nlocals, uint32_t frame_size, uint32_t mop_delta);
BUSTER_WF_PRESERVE_COLD static void wf_census_func_scan_cold(
    WfEngine* eng, uint32_t fn_id, uint32_t body_start, uint32_t body_end,
    uint32_t nlocals, uint32_t nparams, uint32_t mop_delta);
BUSTER_WF_PRESERVE_COLD static void wf_census_drain_mops_cold(WfEngine* eng);
BUSTER_WF_PRESERVE_COLD static void wf_census_note_ind_jmp_cold(WfEngine* eng);
BUSTER_WF_PRESERVE_COLD static void wf_census_note_switch_table_cold(WfEngine* eng);
BUSTER_WF_PRESERVE_COLD static void wf_census_release_cold(WfCensus* c);
BUSTER_WF_PRESERVE_COLD static void wf_census_call_args_cold(
    WfEngine* eng, const uint32_t* arg_s, const uint32_t* arg_e, uint32_t nargs);
BUSTER_WF_PRESERVE_COLD static void wf_census_bind_local_cold(WfEngine* eng, uint64_t prev, uint64_t nb);

static inline void wf_census_note_call(WfEngine* eng, bool is_implicit)
{
    if (BUSTER_UNLIKELY(eng->census != NULL))
    {
        if (is_implicit)
        {
            eng->census->cur_fn_implicit_calls += 1u;
        }
        else
        {
            eng->census->cur_fn_explicit_calls += 1u;
        }
    }
}
#define BUSTER_WF_CENSUS_NOTE_CALL(eng, is_implicit) wf_census_note_call((eng), (is_implicit))
#define BUSTER_WF_CENSUS_NOTE_IND_JMP(eng) do { if (BUSTER_UNLIKELY((eng)->census != NULL && (eng)->census->cfg_in_func != 0u)) { wf_census_note_ind_jmp_cold((eng)); } } while (0)
#define BUSTER_WF_CENSUS_NOTE_SWITCH_TABLE(eng) do { if (BUSTER_UNLIKELY((eng)->census != NULL && (eng)->census->cfg_in_func != 0u)) { wf_census_note_switch_table_cold((eng)); } } while (0)
#else
#define BUSTER_WF_CENSUS_NOTE_CALL(eng, is_implicit) ((void)0)
#define BUSTER_WF_CENSUS_NOTE_IND_JMP(eng) ((void)0)
#define BUSTER_WF_CENSUS_NOTE_SWITCH_TABLE(eng) ((void)0)
#endif

static inline bool wf_trace_active(const WfEngine* eng)
{
#if BUSTER_WF_ENABLE_TRACE
    return BUSTER_UNLIKELY(eng->trace_on != 0u);
#else
    BUSTER_UNUSED(eng);
    return false;
#endif
}

static inline uint32_t wf_perf_push(WfEngine* eng, uint32_t new_stage)
{
    uint32_t result = WF_STG_COUNT;
#if BUSTER_WF_ENABLE_TRACE
    if (BUSTER_UNLIKELY(eng->perf_stages != NULL))
    {
        result = eng->perf_stages->cur_stage;
        if (result != new_stage)
        {
            wf_perf_switch_cold(eng, new_stage);
        }
    }
#else
    BUSTER_UNUSED(eng);
    BUSTER_UNUSED(new_stage);
#endif
    return result;
}

static inline void wf_perf_pop(WfEngine* eng, uint32_t prev_stage)
{
#if BUSTER_WF_ENABLE_TRACE
    if (BUSTER_UNLIKELY(eng->perf_stages != NULL))
    {
        if (eng->perf_stages->cur_stage != prev_stage)
        {
            wf_perf_switch_cold(eng, prev_stage);
        }
    }
#else
    BUSTER_UNUSED(eng);
    BUSTER_UNUSED(prev_stage);
#endif
}

static inline void wf_census_mac_stop(WfEngine* eng, uint32_t plan_kind, uint32_t toks_out)
{
#if BUSTER_WF_ENABLE_TRACE
    if (BUSTER_UNLIKELY(eng->census != NULL))
    {
        eng->census->mac_stops[plan_kind] += 1u;
        eng->census->mac_toks_out += toks_out;
    }
#else
    BUSTER_UNUSED(eng);
    BUSTER_UNUSED(plan_kind);
    BUSTER_UNUSED(toks_out);
#endif
}

static inline void wf_census_dir(WfEngine* eng, uint32_t dir_kind)
{
#if BUSTER_WF_ENABLE_TRACE
    if (BUSTER_UNLIKELY(eng->census != NULL))
    {
        eng->census->dir_lines[dir_kind] += 1u;
    }
#else
    BUSTER_UNUSED(eng);
    BUSTER_UNUSED(dir_kind);
#endif
}

static inline void wf_census_skip(WfEngine* eng, uint32_t arm, uint32_t toks)
{
#if BUSTER_WF_ENABLE_TRACE
    if (BUSTER_UNLIKELY(eng->census != NULL && toks != 0u))
    {
        eng->census->skip_toks[arm] += toks;
        eng->census->skip_hits[arm] += 1u;
    }
#else
    BUSTER_UNUSED(eng);
    BUSTER_UNUSED(arm);
    BUSTER_UNUSED(toks);
#endif
}

static inline void wf_trace_ev(
    WfEngine* eng, uint8_t ev_kind, uint8_t op_tok, uint32_t res_ty,
    uint64_t lhs_val, uint64_t rhs_val, uint8_t flags, uint32_t tok_pos, uint32_t aux)
{
#if BUSTER_WF_ENABLE_TRACE
    if (BUSTER_UNLIKELY(eng->trace_on != 0u))
    {
        wf_rec_event_cold(eng, ev_kind, op_tok, res_ty, lhs_val, rhs_val, flags, tok_pos, aux);
    }
#else
    BUSTER_UNUSED(eng);
    BUSTER_UNUSED(ev_kind);
    BUSTER_UNUSED(op_tok);
    BUSTER_UNUSED(res_ty);
    BUSTER_UNUSED(lhs_val);
    BUSTER_UNUSED(rhs_val);
    BUSTER_UNUSED(flags);
    BUSTER_UNUSED(tok_pos);
    BUSTER_UNUSED(aux);
#endif
}
