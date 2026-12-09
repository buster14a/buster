// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Names marked unused (#4673), which clang and the full pipeline keep quiet under -Wall: a block's object never named and
// one only set, a block's typedef, a static function marked on its declaration, a static object, through a macro.
#define MARKED __attribute__((unused))
static int helper(int x) __attribute__((unused));
static int helper(int x) { return x; }
MARKED static int table = 3;
int marked(int x)
{
    int never MARKED = x;
    int set MARKED;
    set = x;
    typedef int Local MARKED;
    return x;
}
