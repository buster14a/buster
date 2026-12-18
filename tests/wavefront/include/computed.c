// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Computed includes that name a header still compile (#5347): a macro to "x.h", to <x.h>, an angled name built
// from a macro, one from a function-like macro and one stringized.
#define COMPUTED_QUOTED "found.h"
#include COMPUTED_QUOTED
#define COMPUTED_ANGLED <found.h>
#include COMPUTED_ANGLED
#define COMPUTED_DIR next_b
#define COMPUTED_BUILT <COMPUTED_DIR/nx.h>
#include COMPUTED_BUILT
#define COMPUTED_FN(x) <x.h>
#include COMPUTED_FN(found)
#define COMPUTED_STR(x) #x
#define COMPUTED_XSTR(x) COMPUTED_STR(x)
#include COMPUTED_XSTR(found.h)
int computed_ok;
