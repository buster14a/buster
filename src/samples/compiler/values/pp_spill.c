// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #5717. Four ordinary replacement lists put 262144 null statements before the deferred name.
// The name spills at the default tile target. A small target cuts the input between expansions.
static int add(int x)
{
    return x + 100;
}

#define add(x) ((x) + 1)
#define S16 ;;;;;;;;;;;;;;;;
#define S256 S16 S16 S16 S16 S16 S16 S16 S16 S16 S16 S16 S16 S16 S16 S16 S16
#define S4096 S256 S256 S256 S256 S256 S256 S256 S256 S256 S256 S256 S256 S256 S256 S256 S256
#define PAD S4096 S4096 S4096 S4096 S4096 S4096 S4096 S4096 S4096 S4096 S4096 S4096 S4096 S4096 S4096 S4096

#include "pp_spill.h"
        (41);
}

static inline void pad4(void) { PAD }
static inline void pad5(void) { PAD }
static inline void pad6(void) { PAD }
static inline void pad7(void) { PAD }

int pp_spill(void)
{
    return from_header() + add
#if 1
        (42);
#endif
}
