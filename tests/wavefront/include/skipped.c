// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// An #include in a skipped group is not resolved (#5316).
#if 0
#include <missing.h>
#elif 0
#include "missing.h"
#else
int skipped_ok;
#endif
#ifdef NOT_DEFINED_ANYWHERE
#include_next <missing.h>
#endif
