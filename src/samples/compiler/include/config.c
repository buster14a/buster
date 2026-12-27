// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// A generated header (#5316): without gen/ on the search path config.h is missing and the compile fails,
// where it used to compile the #else branch; with -Igen it defines fast_path.
#include "config.h"
#ifdef HAVE_FAST_PATH
int fast_path;
#else
int slow_path;
#endif
