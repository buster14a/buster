// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// buster#4252: __alignof__ of a file-scope array its declarations aligned past its type, as x86_target_forms.c's tables
// and the static assertions that ask of them: the largest any declaration asked, an attribute's or _Alignas's, by the
// name alone or in parentheses. run's values are clang -O0's.
extern const unsigned short slots[8] __attribute__((aligned(64), visibility("hidden")));
extern const unsigned short slots[8] __attribute__((aligned(16)));
extern _Alignas(32) long requirements[4] __attribute__((visibility("hidden")));
extern long requirements[4] __attribute__((aligned(16)));
static long counts[4] __attribute__((aligned(128)));
_Static_assert(__alignof__(slots) >= 64 && __alignof__ (requirements) == 32, "the tables' cache-line alignment");
const unsigned short slots[8] __attribute__((aligned(64))) = { 1, 2, 3, 4, 5, 6, 7, 8 };
_Alignas(32) long requirements[4] = { 10, 20, 30, 40 };
long run(long x)
{
    counts[x & 3] = x;
    const long aligned = (long)__alignof__(slots) * 10000 + (long)__alignof__(requirements) * 100 + (long)__alignof__ counts;
    return aligned * 1000 + slots[x & 7] * 10 + requirements[x & 3] + counts[x & 3] + (long)((unsigned long)slots % 64u) + (long)((unsigned long)counts % 128u);
}
