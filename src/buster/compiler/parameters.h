// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// How many parameters a function may have, and a set of them, for the engine and for opt/state.h, which is read without it too.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define BUSTER_WF_MAX_PARAMS 128u // C17 5.2.4.1 asks for 127

// A bit for each parameter of a function.
typedef struct WfParamMask WfParamMask;
struct WfParamMask
{
    uint64_t word[BUSTER_WF_MAX_PARAMS / 64u];
};

static inline bool wf_param_mask_has(const WfParamMask* mask, uint32_t a)
{
    return (mask->word[a / 64u] >> (a % 64u) & 1u) != 0u;
}
