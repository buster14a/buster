// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Arguments for parameters of a transparent union, GNU C's type for bind, connect and accept (#6261): a member of the union goes where the
// union would, in a register or on the stack, to functions of this unit and of the harness, inlined or not. gcc passes the bits of the
// member that has the argument's type. clang converts a number to the first member instead, so it gets those unions written out, which
// all are in the two functions whose names begin with floats: wf_equiv has another text for clang.
#include "transparent_union.h"

#ifdef __clang__
#define WORD_F(x) ((Word){ .f = (x) })
#define LONG_D(x) ((Long){ .d = (x) })
#else
#define WORD_F(x) (x)
#define LONG_D(x) (x)
#endif

static int numbers[4] = { 3, 4, 5, 6 };

static long address(int x, float f, double d, int* p)
{
    struct Address a = { x, { 7, 8 } };
    return tu_family(x, &a, sizeof(a));
}

static long address_in_loop(int x, float f, double d, int* p)
{
    long sum = 0;
    for (int i = 0; i < 3; i += 1)
    {
        struct Address a = { x + i, { 7, 8 } };
        sum = sum * 3 + tu_family(i, (struct Address*)&a, sizeof(a));
    }
    return sum;
}

// As RAD's code calls accept again after a signal.
static long address_again(int x, float f, double d, int* p)
{
    struct Address a = { -x, { 7, 8 } };
    int tries = 0;
    return ({ __typeof__(tu_family(x, &a, 1)) r; do { r = tu_family(x, &a, 1); a.family += 100; tries += 1; } while (r < 200); r; }) * 10 + tries;
}

static long pointers(int x, float f, double d, int* p)
{
    register int* q = p;
    return tu_number(p, 1) + tu_number(numbers, 2) * 3 + tu_number(&numbers[1], tu_one(3)) * 5 + tu_number(x > 2 ? p + 1 : numbers + 2, 1) * 7 + tu_number(q++, 1) * 11 + tu_number(q, 1) * 13;
}

static long null_and_void(int x, float f, double d, int* p)
{
    void* any = p;
    return tu_number(0, 7) + tu_number((void*)0, 5) * 3 + tu_number(any, 1) * 5 + tu_number((char*)p + 4, 1) * 7 + tu_number(x > 2 ? 0 : p, 1) * 11;
}

static long texts(int x, float f, double d, int* p)
{
    char buffer[8] = "hey";
    const char* t = "xyz";
    return tu_text(1, "abc") + tu_text(2, buffer) * 3 + tu_text(3, &buffer[1]) * 5 + tu_text(4, t++) * 7 + tu_text(5, t) * 11;
}

static long nested(int x, float f, double d, int* p)
{
    return tu_number(p, (int)tu_number(p + 1, (int)tu_number(p + 2, x)));
}

static long on_stack(int x, float f, double d, int* p)
{
    return tu_on_stack(1, 2, 3, 4, 5, 6, p, numbers) + tu_on_stack(1, 2, 3, 4, 5, x, numbers + x % 3, 0) * 3;
}

static long words(int x, float f, double d, int* p)
{
    return tu_word(x, 3) + tu_word(-x, 5) * 3 + tu_word('a', x + 1) * 5;
}

static long longs(int x, float f, double d, int* p)
{
    return tu_long((long)x, 1, 9L) + tu_long(1L << 40, 2, -7L) * 3 + tu_long((void*)8192, x, (void*)4096) * 5;
}

static long by_pointer(int x, float f, double d, int* p)
{
    long (*number)(Pointer, int) = tu_number;
    long (*const table[2])(Word, Word) = { tu_word, tu_word };
    return number(p, x) + (*number)(numbers, 1) * 3 + table[x & 1](x, 4) * 5;
}

static struct Two two(long x)
{
    return (struct Two){ x, x * 5 };
}

static long wides(int x, float f, double d, int* p)
{
    __int128 whole = ((__int128)x << 70) + 11;
    struct Two pairs[2] = { { x, 6 }, { -9, x } };
    return tu_wide(x, whole, pairs[1]) + tu_wide(3, pairs[x & 1], (__int128)-5) * 3 + tu_wide(5, two(x), whole * 3) * 5 +
           tu_wide_on_stack(1, 2, 3, 4, 5, whole, x, pairs[0]) * 7 + tu_wide_on_stack(5, 4, 3, 2, 1, two(8), 9, (__int128)x) * 11;
}

static long eights(int x, float f, double d, int* p)
{
    struct Pair pair = { x, 7 };
    return tu_eight(pair, 1, (long)x) + tu_eight((struct Pair){ 2, x }, 3, pair) * 3 + tu_eight(1L << 33, x, ({ pair.a += 1; pair; })) * 5;
}

static int call(union Eight u, int x)
{
    return u.function(x);
}

static long functions(int x, float f, double d, int* p)
{
    int (*one)(int) = tu_one;
    return call(tu_one, x) + call(&tu_one, 5) * 3 + call(one, 7) * 5 + call(*one, x + 1) * 7;
}

static long unions(int x, float f, double d, int* p)
{
    Pointer u;
    u.number = p;
    return tu_number(u, 1) + tu_number((Pointer){ .number = numbers }, 2) * 3 + tu_text(1, (Pointer){ .text = "u" }) * 5;
}

static long variadic(int x, float f, double d, int* p)
{
    return tu_variadic(p, x, d, numbers) + tu_variadic(numbers, 2, 2.5, p) * 3;
}

static int small(Pointer u, int k)
{
    return u.number[k];
}

static inline __attribute__((always_inline)) int always(Pointer u, Word v)
{
    return u.text[0] * 3 + v.i;
}

static float floating(Word u)
{
    return u.f;
}

static long inlined(int x, float f, double d, int* p)
{
    return small(p, 1) + small(numbers, x & 3) * 3 + always("b", x) * 5 + always((char*)p, 6) * 7;
}

long tu_take(int x, Pointer u, Word v, Long w)
{
    return x + (u.any != 0 ? *u.number * 3 : 1) + v.i * 5L + w.l * 7;
}

static long to_itself(int x, float f, double d, int* p)
{
    return tu_take(1, p, x, 5L) + tu_take(2, 0, 7, (void*)4096) * 3;
}

static long floats(int x, float f, double d, int* p)
{
    long (*const table[2])(Word, Word) = { tu_word, tu_word };
    const long words = tu_word(x, WORD_F(f)) + tu_word(WORD_F(2.5f), WORD_F(f + 1)) * 5 + table[x & 1](x, WORD_F(f)) * 7;
    const long longs = tu_long((long)x, 1, LONG_D(d)) + tu_long(LONG_D(2.5), 2, -7L) * 3 + tu_long(LONG_D(d * 2), x, (void*)4096) * 5;
    return words + longs * 3 + tu_take(2, 0, WORD_F(f), LONG_D(d)) * 9;
}

static long floats_inlined(int x, float f, double d, int* p)
{
    return always((char*)p, WORD_F(f)) + (long)(floating(WORD_F(f)) * 100) * 11;
}

long (*const tu_cases[])(int x, float f, double d, int* p) = { address, address_in_loop, address_again, pointers, null_and_void, texts, nested, on_stack, words, longs, wides, eights, functions, by_pointer, unions, variadic, inlined, to_itself, floats, floats_inlined };
const int tu_case_count = sizeof(tu_cases) / sizeof(tu_cases[0]);
