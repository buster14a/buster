// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
#include <stdio.h>
#include <string.h>

int sad_few(int at);
int sad_many(int at);
static unsigned long sum;

void sad_texts(const char* a, const char* b, const char* c, const char* d, const char* e, const char* f, int g)
{
    sum = sum * 31u + strlen(a) + 2u * strlen(b) + 3u * strlen(c) + 4u * strlen(d) + 5u * strlen(e) + 6u * strlen(f) + (unsigned)g + (unsigned char)f[5];
}

void sad_sum(int a, int b, int c, int d, int e, int f, int g)
{
    sum = sum * 31u + (unsigned)(a + 2 * b + 3 * c + 4 * d + 5 * e + 6 * f + 7 * g);
}

int main(void)
{
    const int few = sad_few(3);
    printf("%d %lu\n", few, sum);
    const int many = sad_many(5);
    printf("%d %lu\n", many, sum);
    printf("%d %lu\n", sad_many(0), sum);
    return 0;
}
