// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// GNU C's arrays of no elements in initializers (#6495): `[0]` takes no value, so what its braces hold and its strings are
// dropped, as gcc and clang do, and the members behind it keep theirs. The values once went over those members.
// A flexible array member, `[]`, grows a static object. init_none_main.c prints the bytes for comparison with clang.

#include <stdint.h>

typedef struct NaMiddle NaMiddle;
struct NaMiddle
{
    int32_t n;
    int32_t none[0];
    int32_t behind;
};

typedef struct NaLast NaLast;
struct NaLast
{
    int32_t n;
    int32_t none[0];
};

typedef struct NaText NaText;
struct NaText
{
    char n;
    char none[0];
    char behind[6];
};

typedef struct NaRows NaRows;
struct NaRows
{
    NaLast row[2];
    int32_t guard;
};

typedef struct NaDeep NaDeep;
struct NaDeep
{
    int32_t n;
    int32_t none[0][3];
    struct
    {
        int32_t a;
        int32_t b;
    } empty[0];
    int32_t behind[2];
};

typedef struct NaOpen NaOpen;
struct NaOpen
{
    int32_t n;
    int32_t values[];
};

typedef struct NaOpenText NaOpenText;
struct NaOpenText
{
    int32_t n;
    char values[];
};

NaMiddle na_middle = { 3, { 1, 2 } };
NaMiddle na_middles[3] = { { 3, { 1, 2 }, 4 }, { 5, { 6 } }, { 7, {}, 8 } };
NaRows na_rows = { { { 3, { 7 } }, { 4, { 8, 9 } } } };
NaText na_text = { 3, "abc" };
NaText na_text_braced = { 3, { "abc" }, "de" };
NaText na_text_values = { 3, { 'a', 'b' } };
NaDeep na_deep = { 1, { { 2, 3, 4 }, { 5 } }, { { 6, 7 } }, { 8, 9 } };
NaDeep na_deep_named = { .behind = { 1, 2 }, .none = { { 3 }, 4 }, .n = 5, .empty = { { 6 } } };
int32_t na_rows_of_none[2][0] = { { 1 }, { 2 } };
NaOpen na_open = { 3, { 1, 2, 3 } };
NaOpen na_open_flat = { 3, 4, 5 };
NaOpen na_open_named = { .values = { [2] = 9 }, .n = 7 };
NaOpenText na_open_text = { 3, "text" };

void na_locals(int32_t a, int32_t b, NaMiddle* middle, NaRows* rows, NaDeep* deep)
{
    NaMiddle one = { a, { b, b } };
    NaRows two = { { { a, { b } }, { b, { a, a } } } };
    NaDeep five = { a, { { b, b, b }, { b } }, { { b, b } }, { a, b } };
    NaDeep six = { .behind = { a, b }, .none = { { b }, b }, .n = b };
    middle[0] = one;
    middle[1] = (NaMiddle){ b, { a, a, a } };
    rows[0] = two;
    deep[0] = five;
    deep[1] = six;
}

// buster-opt leaves the strings to -O0's code.
void na_texts(int32_t a, NaText* text)
{
    NaText one = { (char)a, "abc" };
    NaText two = { (char)a, { "abc" }, "de" };
    text[0] = one;
    text[1] = two;
}

int32_t na_static(uint32_t i)
{
    static NaMiddle once[2] = { { 3, { 1, 2 }, 4 }, { 5, { 6 } } };
    static NaOpen grown = { 2, { 10, 20 } };
    return i < 2u ? once[i].behind + once[i].n * 100 : grown.values[i & 1u];
}

// What a dropped value does is dropped as well.
int32_t na_effects(int32_t a)
{
    int32_t calls = a;
    NaLast one = { a, { calls++, calls++ } };
    return one.n * 10 + calls;
}
