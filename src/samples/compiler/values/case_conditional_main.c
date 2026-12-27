// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints the values of case_conditional.c's functions; the values suite builds this with clang.
#include <stdio.h>

int cc_second(int i);
int cc_first(int i);
int cc_nested(int i);
int cc_parentheses(int i);
int cc_ranges(int i);
int cc_omitted(int i);
int cc_constants(int i);
int cc_deep(int i);
int cc_labels(int i);
int cc_places(int i);

int main(void)
{
    static const struct
    {
        const char* name;
        int (*function)(int);
    } functions[] = {
        {"cc_second", cc_second},
        {"cc_first", cc_first},
        {"cc_nested", cc_nested},
        {"cc_parentheses", cc_parentheses},
        {"cc_ranges", cc_ranges},
        {"cc_omitted", cc_omitted},
        {"cc_constants", cc_constants},
        {"cc_deep", cc_deep},
        {"cc_labels", cc_labels},
        {"cc_places", cc_places},
    };
    for (unsigned k = 0; k < sizeof(functions) / sizeof(functions[0]); k += 1)
    {
        printf("%s:", functions[k].name);
        for (int i = -9; i <= 20; i += 1)
        {
            printf(" %d", functions[k].function(i));
        }
        printf("\n");
    }
    return 0;
}
