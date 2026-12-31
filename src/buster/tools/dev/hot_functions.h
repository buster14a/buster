// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The functions whose place in the page and the cache line a timing depends on: wf_bench --check-placements holds a
// comparison's placements to them, and src/buster/tools/ci/same-code.c says which of them a change moved.
#pragma once

// Of buster-cc and buster-wf: five in the page-aligned hot sections, which BUSTER_WF_HOT_PAD_BYTES moves, and two of the
// preprocessor's warm ones, which tools/dev/pad.c's WF_PAD_BYTES moves. One unpadded link of #5564 read 1.03 on
// sqlite3.c after only those two had moved by 16 bytes (#5237).
#define BUSTER_WF_HOT_ENGINE                                                                                                   \
    "wf_eval_expr", "wf_lower_function_body_fast", "wf_lex_tile_core", "wf_pp_expand_raw_to_tile", "wf_encode_flush",          \
        "wf_handle_directive", "wf_warp_inactive_if"

// buster-opt's. It compiles the walks over expressions and bodies once for -O0's code and once for B1's IR, and picks one in a wrapper that has
// the name of buster-cc's: wf_eval_expr is 84 bytes there and wf_lower_function_body_fast 35. So the walks stand here and not the wrappers (#7174).
// The last one speaks for B1's code behind its walks. All three of B1's come after the hot sections.
#define BUSTER_WF_HOT_OPTIMIZER                                                                                                \
    "wf_eval_expr_base", "wf_lower_function_body_base", "wf_lex_tile_core", "wf_pp_expand_raw_to_tile", "wf_encode_flush",     \
        "wf_handle_directive", "wf_warp_inactive_if", "wf_sink_walk_expr", "wf_sink_walk_body", "wf_opt_ssa_finalize"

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
