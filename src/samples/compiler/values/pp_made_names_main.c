// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Checks what pp_made_names.c's macros become.
#include <stdio.h>

extern const int pp_made_names_first[5];
extern const int pp_made_names_second[5];
extern const int pp_made_names_third[5];
extern const int pp_made_names_fourth[4];
extern const int pp_made_names_chain[4];
extern const int pp_made_names_own[3];

static int check(const char* name, const int* have, const int* want, int count)
{
    int bad = 0;
    for (int i = 0; i < count; i += 1)
    {
        if (have[i] != want[i])
        {
            printf("%s[%d]: %d, not %d\n", name, i, have[i], want[i]);
            bad = 1;
        }
    }
    return bad;
}

int main(void)
{
    static const int plain[5] = { 1, 1, 1, 11, 2 };
    static const int changed[5] = { 5, 5, 5, 15, 1 };
    static const int called[4] = { 21, 28, 35, 11 };
    static const int chain[4] = { 2, 2, 100, 14 };
    static const int own[3] = { 2, 2, 1 };
    int bad = check("first", pp_made_names_first, plain, 5);
    bad |= check("second", pp_made_names_second, changed, 5);
    bad |= check("third", pp_made_names_third, plain, 5);
    bad |= check("fourth", pp_made_names_fourth, called, 4);
    bad |= check("chain", pp_made_names_chain, chain, 4);
    bad |= check("own", pp_made_names_own, own, 3);
    return bad;
}
