// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// A unity unit: its three `#include "x.c"` lines make wavefront keep each plain static function back until
// something names it, as it does a static inline one in every unit (#4961).

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>

// Only functions that nothing names call this one. It has no definition, so emitting any of them fails the link.
int un_never_defined(int x);

#include "unity_a.c"
#include "unity_b.c"
#include "unity_c.c"
