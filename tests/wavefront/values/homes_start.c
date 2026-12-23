// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Loops over more variables than there are registers, half of which start in pairs from one constant and some as copies of a
// parameter (#5601). In front of the loop, one block fills registers with the copies and spill slots with the constants, and the
// register that brings a constant to its slot must be none of those that it has just filled. In the last two loops the blocks
// inside do that, with addresses of local arrays. homes_start_main.c prints the results; the values suite builds it with clang.
#define PAIR(T, a, b, start) T a, b; a = b = start;
#define PAIRS(T, one, step)                                                                                                  \
    PAIR(T, a0, a1, one) PAIR(T, a2, a3, one + step) PAIR(T, a4, a5, one + 2 * step) PAIR(T, a6, a7, one + 3 * step)         \
    PAIR(T, a8, a9, one + 4 * step) PAIR(T, b0, b1, one + 5 * step) PAIR(T, b2, b3, one + 6 * step)                          \
    PAIR(T, b4, b5, one + 7 * step) PAIR(T, b6, b7, one + 8 * step) PAIR(T, b8, b9, one + 9 * step)
#define TURN                                                                                                                 \
    a0 = a0 + a1; a1 = a1 - a2; a2 = a2 + a3; a3 = a3 - a4; a4 = a4 + a5; a5 = a5 - a6; a6 = a6 + a7; a7 = a7 - a8;          \
    a8 = a8 + a9; a9 = a9 - b0; b0 = b0 + b1; b1 = b1 - b2; b2 = b2 + b3; b3 = b3 - b4; b4 = b4 + b5; b5 = b5 - b6;          \
    b6 = b6 + b7; b7 = b7 - b8; b8 = b8 + b9; b9 = b9 - a0;
#define SUM                                                                                                                  \
    3 * a0 + 5 * a1 + 7 * a2 + 11 * a3 + 13 * a4 + 17 * a5 + 19 * a6 + 23 * a7 + 29 * a8 + 31 * a9 + 37 * b0 + 41 * b1 +     \
        43 * b2 + 47 * b3 + 53 * b4 + 59 * b5 + 61 * b6 + 67 * b7 + 71 * b8 + 73 * b9
#define DEFINE_START(name, T, one, step)                                                                                     \
    T hs_##name##_one(T p, T q, long n)                                                                                      \
    {                                                                                                                        \
        T x = p;                                                                                                             \
        PAIRS(T, one, step)                                                                                                  \
        for (long i = 0; i < n; i += 1)                                                                                      \
        {                                                                                                                    \
            x = x - q;                                                                                                       \
            TURN                                                                                                             \
        }                                                                                                                    \
        return x + p + SUM;                                                                                                  \
    }                                                                                                                        \
    T hs_##name##_four(T p, T q, long n)                                                                                     \
    {                                                                                                                        \
        T w = p, x = p, y = p, z = p;                                                                                        \
        PAIRS(T, one, step)                                                                                                  \
        for (long i = 0; i < n; i += 1)                                                                                      \
        {                                                                                                                    \
            w = w - q;                                                                                                       \
            x = x + w;                                                                                                       \
            y = y - x;                                                                                                       \
            z = z + y;                                                                                                       \
            TURN                                                                                                             \
        }                                                                                                                    \
        return w + 2 * x + 4 * y + 8 * z + SUM;                                                                              \
    }
DEFINE_START(double, double, 1.5, 0.25)
DEFINE_START(float, float, 1.5f, 0.25f)
DEFINE_START(long, unsigned long, 0x123456789abcdUL, 0x1000200030004UL)
DEFINE_START(int, unsigned, 0x12345678u, 0x1020304u)

// The same with a switch on a constant in the loop, which has neither a slot nor, among so many variables, a register.
unsigned long hs_constant_switch(unsigned long p, unsigned long q, long n)
{
    PAIRS(unsigned long, 1, 0x1000200030004UL)
    for (long i = 0; i < n; i += 1)
    {
        TURN
        switch (5 & 7)
        {
            case 2: a0 = a1; break;
            case 5: a1 = a1 + p; break;
            case 6: a2 = q;
            default: a3 = a3 - q; break;
        }
    }
    return SUM;
}

// A variable that each turn leaves for the next one: it is read above its only write, and has no value before.
unsigned long hs_last(const int* p, long n)
{
    unsigned last;
    unsigned long total = 0;
    for (long i = 0; i < n; i += 1)
    {
        const unsigned a = (unsigned)p[i & 3], b = a * 3 + 1, c = a ^ b, d = b * c, e = d - a, f = c + e;
        const unsigned g = f ^ d, h = g * 5, j = h - e, k = j ^ f;
        if (i != 0)
        {
            total = total * 7 + last;
        }
        total += (unsigned long)(a ^ k) + b * j + c * h + d * g + e + f;
        last = k + b;
    }
    return total;
}

// One branch copies some variables and points another into the frame.
long hs_frame_branch(int n, const int* a)
{
    const int here[2] = { 5, 6 };
    int b = n + 1, c = n + 17, d = n + 5, e = n + 9, f = n + 2, g = n + 2, h = n + 16;
    int j = n + 13, k = n + 2, l = n + 13, m = n + 4, o = n + 7, q = n + 11;
    const int *x = a, *y = a, *z = a;
    long s = 0;
    for (int i = 0; i < n; i++)
    {
        if (k < d + i * 5)
        {
            k = g;
            x = y;
            z = here;
        }
        else
        {
            f = j;
            o = m;
            x = y;
            q = c;
        }
        s = s * 31 + *x + *y + *z + k + c + g + b + q + f + e + l + d + m + h + o;
    }
    return s;
}

// The loop itself points one into the frame, and a branch another.
long hs_frame_turn(int n, const int* a)
{
    const int here[2] = { 5, 6 };
    const int there[3] = { 7, 8, 9 };
    int b = n + 16, c = n + 1, d = n + 13, e = n + 15, f = n + 6, g = n + 13;
    int h = n + 4, j = n + 5, k = n + 15, l = n + 1, m = n + 5;
    const int *v = a, *w = a, *x = a, *y = a, *z = a + 1;
    long s = 0;
    for (int i = 0; i < n; i++)
    {
        y = here;
        x = z;
        if (b != l + i * 5)
        {
            e = f;
            v = w;
            h = c;
            k = l;
        }
        else
        {
            m = e;
            x = there;
        }
        s = s * 31 + *v + *w + *x + *y + *z + m + j + l + c + k + d + h + e + b + f + g;
    }
    return s;
}
