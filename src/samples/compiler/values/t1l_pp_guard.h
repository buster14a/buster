// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Include-guarded header with a 40-byte guard identifier (>24B T1L path, #5322).
#ifndef BUSTER_WF_T1L_TEST_INCLUDE_GUARD_40B_H
#define BUSTER_WF_T1L_TEST_INCLUDE_GUARD_40B_H

#define BUSTER_T1L_GUARDED_CONST_IDENTIFIER_38B 42

static int buster_t1l_guarded_helper_func_34b(int x)
{
    return x + BUSTER_T1L_GUARDED_CONST_IDENTIFIER_38B;
}

#endif
