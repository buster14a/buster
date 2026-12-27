// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The functions whose place in the page and the cache line a timing depends on: wf_bench --check-placements holds a
// comparison's placements to them, and src/buster/tools/ci/same-code.c says which of them a change moved.
#pragma once

// Of every wavefront driver: five in the page-aligned hot sections, which BUSTER_WF_HOT_PAD_BYTES moves, and two of the
// preprocessor's warm ones, which tools/dev/pad.c's WF_PAD_BYTES moves. One unpadded link of #5564 read 1.03 on
// sqlite3.c after only those two had moved by 16 bytes (#5237).
#define BUSTER_WF_HOT_ENGINE                                                                                                   \
    "wf_eval_expr", "wf_lower_function_body_fast", "wf_lex_tile_core", "wf_pp_expand_raw_to_tile", "wf_encode_flush",          \
        "wf_handle_directive", "wf_warp_inactive_if"

// B1's, which only buster-opt has: its code comes after the hot sections, where none of the others speaks for it.
#define BUSTER_WF_HOT_OPTIMIZER "wf_opt_ssa_finalize"

// buster-ld's: the relocations, the output's patches, its counts and its chunks, which every link needs, then resolution,
// parsing and debug information, which only some inputs have much of (profiles of #5955 and #5842 on the 9700X).
#define BUSTER_WF_HOT_LINKER                                                                                                   \
    "foreign_link_relocations_range_checked", "executable_patch_range", "executable_count", "executable_chunks",               \
        "foreign_resolve_records", "foreign_parse", "executable_debug_apply_cursor", "foreign_debug_strings_merge_1t"

// buster-cxx's, for the index of the declarations of a unit with libstdc++'s headers (a profile of #6269 on the 9700X): the
// lexer, the conditions and macros, and the table of names. It has C's lowering too, and never calls it.
#define BUSTER_WF_HOT_CXX                                                                                                      \
    "wf_lex_tile_core", "wf_warp_inactive_if", "wf_pp_expand_stream_local", "wf_try_eval_if_flat", "wf_handle_directive",      \
        "wf_pp_expand_raw_to_tile", "cxx_link_or_fail"

// buster-ldc's: all that it does is one function.
#define BUSTER_WF_HOT_CLIENT "buster_ldc_entry"
