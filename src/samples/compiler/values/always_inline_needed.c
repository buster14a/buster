// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// always_inline.c with functions that nothing defines (C17 6.7.4p7), so that all their calls must be expanded (#5830).
#define AI_NEEDED 1
#include "always_inline.c"
