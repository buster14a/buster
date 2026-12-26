// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
#include <limits.h>
#include <stdio.h>

typedef unsigned long Function(long x, long y);
extern Function* const overflow_functions[];
extern const int overflow_count;
extern int overflow_types[3];
struct bits
{
    int a : 7;
    unsigned b : 20;
    _Bool c;
};
int overflow_once(struct bits* s, int* array);

int main(void)
{
    static const long edges[] = {
        0, 1, -1, 2, -2, 5, -5, 127, 128, -128, -129, 255, 256, 32767, 32768, -32768, 65535, 65536, 46341, 65537, INT_MAX, INT_MIN, UINT_MAX,
        4294967296, 3037000500, -3037000500, 6148914691236517205, LONG_MAX, LONG_MAX - 1, LONG_MIN, LONG_MIN + 1, 0x7fffffff80000000,
    };
    const int count = (int)(sizeof(edges) / sizeof(edges[0]));
    for (int f = 0; f < overflow_count; f += 1)
    {
        unsigned long h = 0;
        for (int i = 0; i < count; i += 1)
        {
            for (int k = 0; k < count; k += 1)
            {
                h = h * 1000003 + overflow_functions[f](edges[i], edges[k]);
            }
        }
        printf("%d %lx\n", f, h);
    }
    int array[4] = { 0, 0, INT_MAX, 9 };
    struct bits s = { -64, 1048575, 1 };
    for (int k = 0; k < 2; k += 1)
    {
        const int r = overflow_once(&s, array);
        printf("%d %d %d %d %d\n", r, array[0], array[1], array[2], array[3]);
        array[2] = 3;
    }
    printf("%d %d %d\n", overflow_types[0], overflow_types[1], overflow_types[2]);
    return 0;
}
