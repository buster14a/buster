// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Case labels whose value has a `?:` in it (#6079). The optimizer ended the label at the first `:`, so the case had the value
// of a part of the expression, and the rest, a name and a `:`, became a label of its own. GNU C's `c ?: b` did so in both
// compilers, whose evaluator of integer constants didn't read it, in a case label or elsewhere. case_conditional_main.c
// prints each function's value for -9 to 20.

enum { A = 1, B, C, Z = 0, M = -4 };

int cc_second(int i)
{
    switch (i) { case 0 ? A : B: return 9; }
    return 4;
}

int cc_first(int i)
{
    switch (i) { case 1 ? A : B: return 9; case 1 ? C : 7: return 8; }
    return 4;
}

int cc_nested(int i)
{
    int r = 0;
    switch (i)
    {
        case 0 ? A : 0 ? B : C: r += 1; break;
        case 1 ? 0 ? A : B : C: r += 2; break;
        case 1 ? 1 ? 0 ? 5 : 6 : A : B: r += 3; break;
        case 0 ? 0 ? A : B : 1 ? M : C: r += 4; break;
        default: r += 5;
    }
    return r;
}

int cc_parentheses(int i)
{
    int r = 0;
    switch (i)
    {
        case (0 ? A : B): r += 1; break;
        case (0 ? 1 : 0) ? A : C: r += 2; break;
        case 0 ? (A) : (int)(1 ? 5 : B): r += 3; break;
        case 1 ? -(0 ? A : C) : Z: r += 4; break;
        case sizeof(char[1 ? 7 : 2]) == 7 ? 8 : 9: r += 5; break;
    }
    return r;
}

// GNU C's ranges, with a `?:` at either end or at both.
int cc_ranges(int i)
{
    int r = 0;
    switch (i)
    {
        case 0 ? A : -8 ... M: r += 1; break;
        case Z ... 0 ? A : B: r += 2; break;
        case 1 ? 5 : A ... 0 ? B : 7: r += 3; break;
        case 1 ? 12 : A ... 0 ? 9 : 11: r += 4; break;
    }
    return r;
}

int cc_omitted(int i)
{
    int r = 0;
    switch (i)
    {
        case 2 ?: A: r += 1; break;
        case 0 ?: C: r += 2; break;
        case 1 - 1 ?: 2 + 2 ?: 9: r += 3; break;
        case 0 ? A : 0 ?: 5: r += 4; break;
        case (0 ?: A) + 5: r += 5; break;
        case Z ?: -8 ... M ?: 7: r += 6; break;
        case 1 ? Z ?: 12 : B ... 0 ?: 14: r += 7; break;
    }
    return r;
}

enum { OR_FIVE = 0 ?: 5, OR_SUM = 1 + 1 ?: 5, OR_LAST = 0 * 2 ?: 0 ?: 4, OR_WIDE = (0 ?: 5000000000) / 1000 };
struct { int bits : 0 ?: 3; int rest; } or_bits;
_Static_assert((-1 ?: 0u) > 0, "the type is both operands'");
_Static_assert((-1 ?: 0) < 0, "the type is int");
_Alignas(0 ?: 64) char or_aligned[3];
int or_array[8 ?: 3] = {[0 ?: 6] = 4};
int or_static = 3 - 3 ?: 1 + 1;

int cc_constants(int i)
{
    static int local = 7 ?: 1;
    int sized[0 ?: 3];
    or_bits.bits = 3 + (i & 1);
    switch (i)
    {
        case 0: return OR_FIVE;
        case 1: return OR_SUM;
        case 2: return OR_LAST;
        case 3: return (int)OR_WIDE;
        case 4: return or_bits.bits;
        case 5: return or_bits.bits;
        case 6: return (int)((unsigned long)or_aligned % 64);
        case 7: return (int)sizeof(or_array) * 100 + or_array[6];
        case 8: return or_static;
        case 9: return local;
        case 10: return (int)sizeof(sized);
    }
    return -1;
}

// The names after a `:` in the labels are labels of the function too.
int cc_labels(int i)
{
    int r = i;
    switch (i)
    {
        case 1 ? A : B: goto B;
        case 0 ? B : C: goto C;
        case 1 ? B : C: r += 40;
        A: r += 5; break;
        default: if (i == 10) goto A;
    }
    r += 100;
B:
    r += 200;
C:
    return r;
}

// Fall through, a default in the middle, and a switch in a case and in a loop.
int cc_places(int i)
{
    int r = 0;
    for (int k = 0; k < 3; k += 1)
    {
        switch (i + k)
        {
            case 0 ? A : B: r = r * 3 + 1;
            default: r += 7; break;
            case 1 ? 6 : A: case 0 ? A : 9: r += 11;
            case 0 ? 3 : 4:
                switch (k) { case 0 ? A : Z: r += 13; break; case 1 ? B : A: r += 17; continue; }
                r += 19;
        }
        r += 23;
    }
    return r;
}
