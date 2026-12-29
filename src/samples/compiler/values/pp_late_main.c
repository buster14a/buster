// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints pp_late.c's values.
#include <stdio.h>

extern const int pp_late_again[4];
extern const int pp_late_conditions[5];
extern int pp_late_texts(int k);
extern const char* const pp_late_spelled[3];
extern const int pp_late_pushed;
extern const int pp_late_popped;
extern const int pp_late_kept[2];
extern const int pp_late_own[6];
extern long pp_late_keyword(void);
extern const int pp_late_lengths[6];

static void print_all(const char* name, const int* values, int count)
{
    printf("%s", name);
    for (int i = 0; i < count; i += 1)
    {
        printf(" %d", values[i]);
    }
    printf("\n");
}

int main(void)
{
    print_all("again", pp_late_again, 4);
    print_all("conditions", pp_late_conditions, 5);
    for (int k = 0; k < 7; k += 1)
    {
        printf("text %d: %d\n", k, pp_late_texts(k));
    }
    printf("%s, %s, %s\n", pp_late_spelled[0], pp_late_spelled[1], pp_late_spelled[2]);
    printf("pushed %d, popped %d\n", pp_late_pushed, pp_late_popped);
    print_all("kept", pp_late_kept, 2);
    print_all("own", pp_late_own, 6);
    printf("keyword %ld\n", pp_late_keyword());
    print_all("lengths", pp_late_lengths, 6);
    return 0;
}
