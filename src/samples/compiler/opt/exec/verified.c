// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Functions that --opt-verify rejected (#5524), each valid C. wf_gates compiles this with --opt-strict --opt-verify, asks for
// every function to be optimized and verified, and compares what it prints with clang's code.

int printf(const char* format, ...);

int global;
int other;

// The inner loop's step can't be reached and jumps into that loop, so the function counts as irreducible, and there the
// allocator gave a register to the address of `local`, which no operation makes: its store uses the frame. The outer loop
// never ends, so main doesn't enter it.
long dead_step(int spin)
{
    long result = 7;
    if (spin)
    {
        for (;;)
        {
            for (; 0; 1)
            {
                unsigned local = 0;
                &local;
                return 9;
            }
        }
    }
    return result;
}

// Loops with two entries, whose variables take constants and addresses of locals on some edges.
int two_entries(int n, int k)
{
    int x = 7;
    if (n > 3)
    {
        goto inside;
    }
    x = 5;
    for (;;)
    {
        x += k;
        if (x > 100)
        {
            return x;
        }
    inside:
        x += 3;
        k ^= 1;
        x = k == 77 ? 11 : x;
    }
}

int two_entries_addresses(int n)
{
    int array[4] = { 1, 2, 3, 4 };
    int* p = array;
    int result = 0;
    int i = 0;
    if (n == 2)
    {
        goto inside;
    }
    for (; i < n; i += 1)
    {
        p = (i & 1) != 0 ? &array[1] : array;
        *p = i;
    inside:
        result += (p == array) + (p == &array[1]) * 2 + *p;
        p = &global;
    }
    return result + array[0] + array[1];
}

double two_entries_double(int n)
{
    double d = 1.5;
    int i = 0;
    if (n > 2)
    {
        goto inside;
    }
    for (; i < 9; i += 1)
    {
        d = 2.25;
    inside:
        d *= 1.25;
        d = n == i ? 0.5 : d;
    }
    return d;
}

// One value as both operands: the operation reads it in a register and has it as its displacement.
int constant_twice(int* array)
{
    int v = 1;
    global = v + v;
    other = v + v * 4 + array[v];
    return v;
}

struct __attribute__((packed)) Split
{
    unsigned char low : 5;
    signed char split : 7;
    unsigned char high : 4;
};

int split_field(struct Split* s, int x)
{
    s->split = (signed char)x;
    s->split -= 100;
    return s->split * 1000 + s->low * 10 + s->high;
}

// A call without a prototype whose arguments aren't what the definition takes: undefined, so it never runs.
int old_style(n, p, q)
int n;
int *p, q;
{
    int result = n;
    if (n < 0)
    {
        result = old_style(0, 0, 0) + old_style(1);
    }
    else if (p != 0)
    {
        result += *p * q;
    }
    return result;
}

// A shift by as many bits as a value has, or more, is undefined, so these never run. Each count is the only value of its variable.
long far_shifts(int n, int x, long y)
{
    unsigned far = 4294967293u;
    unsigned long further = 0x700000001ul;
    for (int i = 0; i < n; i += 1)
    {
        if (i > 99)
        {
            x = (x << far) ^ (int)((unsigned)x >> far) ^ (x >> far);
            y = (y << further) ^ (long)((unsigned long)y >> further) ^ (y >> further);
        }
        x += i;
    }
    return x + y;
}

// The inner label sees value before its initializer finishes. The later label has to
// mark it again or the optimizer assumes that the definition dominates the read (#6582).
int after_expression(int skip, int x)
{
    if (skip)
    {
        goto after;
    }
    int value = ({
    inner:;
        x + 3;
    });
after:
    return skip ? 4 : value;
}

int main(void)
{
    int array[2] = { 5, 6 };
    struct Split s = { 3, 0, 9 };
    printf("%ld\n", dead_step(0));
    printf("%d %d\n", after_expression(0, 5), after_expression(1, 7));
    for (int i = 0; i < 6; i += 1)
    {
        printf("%d %d %.17g %d\n", two_entries(i, i + 1), two_entries_addresses(i), two_entries_double(i), split_field(&s, i * 17));
    }
    printf("%d %d %d\n", constant_twice(array), global, other);
    printf("%d %d %ld\n", old_style(3, array, 4), old_style(5, (int*)0, 6), far_shifts(5, 7, 9));
    return 0;
}
