// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// -Wpedantic (#4648): a directive between a macro's arguments (-Wembedded-directive); the -Wall variant leaves.
#define SAME(x) x
int embedded(void)
{
    return SAME(
#ifdef EMBEDDED_UNDEFINED
        1
#else
        2
#endif
    );
}
