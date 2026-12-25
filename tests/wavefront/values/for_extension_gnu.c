// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// `__extension__` in front of the declaration that starts a `for`, which gcc takes and clang refuses. for_scope.c has it in front of an
// expression there. What it declares is the loop's own: it hides the function's names, and they are back behind the loop.
int printf(const char* format, ...);

typedef long Count;
typedef struct Pair Pair;
struct Pair
{
    short a;
    char b;
};
int width = 7;

static long plain(void)
{
    long sum = 0;
    int i = 100;
    for (__extension__ int i = 0; i < 4; i++)
    {
        sum += i;
    }
    for (__extension__ unsigned char c = 250; c > 5; c++)
        sum += c;
    for (__extension__ __extension__ long long wide = 1LL << 40, step = wide / 2; wide; wide -= step)
        sum += sizeof wide + (wide == step);
    return sum + i;
}

static long named(void)
{
    long sum = 0;
    Count n = 1000;
    for (__extension__ Count n = 3; n > 0; n--)
    {
        sum += n;
    }
    for (__extension__ const Count limit = 5, *p = &limit; n > 996 && *p == limit; n--)
        sum += *p;
    for (__extension__ Pair pair = { 1, 2 }; pair.a < 4; pair.a++)
        sum += pair.a * pair.b;
    for (__extension__ struct { int x[2]; } own = { { 1, 2 } }; own.x[0] < 3; own.x[0] += own.x[1])
        sum += own.x[0];
    return sum * 10000 + n;
}

static long nested(int width)
{
    long sum = 0;
    for (__extension__ int width = 0; width < 3; width++)
        for (__extension__ Count width = 10; width < 12; width++)
        {
            if (width == 11)
                for (__extension__ register int width = 5; width < 9; width += 2)
                    sum += width;
            sum += 100 * width;
        }
    return sum * 10 + width;
}

int main(void)
{
    printf("%ld %ld %ld %d\n", plain(), named(), nested(3), width);
    return 0;
}
