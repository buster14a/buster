// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The functions whose place in the page and the cache line a timing depends on: wf_bench --check-placements holds a
// comparison's placements to them, and tools/ci/same-code.c says which of them a change moved.
#pragma once

// Of every wavefront driver: five in the page-aligned hot sections, which BUSTER_WF_HOT_PAD_BYTES moves, and two of the
// preprocessor's warm ones, which wf_pad.c's WF_PAD_BYTES moves. One unpadded link of #5564 read 1.03 on sqlite3.c after
// only those two had moved by 16 bytes (#5237).
#define BUSTER_WF_HOT_ENGINE                                                                                                   \
    "wf_eval_expr", "wf_lower_function_body_fast", "wf_lex_tile_core", "wf_pp_expand_raw_to_tile", "wf_encode_flush",          \
        "wf_handle_directive", "wf_warp_inactive_if"

// B1's, which only buster-wf-opt has: its code comes after the hot sections, where none of the others speaks for it.
#define BUSTER_WF_HOT_OPTIMIZER "wf_opt_ssa_finalize"
