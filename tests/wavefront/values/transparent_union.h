// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// What transparent_union.c and its harness share: the unions and who defines what.
#define TRANSPARENT __attribute__((transparent_union))

struct Address
{
    int family;
    long data[2];
};

typedef union
{
    struct Address* address;
    int* number;
    const char* text;
    void* any;
} Pointer TRANSPARENT;

typedef union
{
    int i;
    float f;
} Word TRANSPARENT;

typedef union
{
    long l;
    double d;
    void* p;
} Long TRANSPARENT;

struct Two
{
    long low;
    long high;
};

// The attribute stands behind the body here, and before the tag of the next one.
typedef union
{
    __int128 whole;
    struct Two two;
} __attribute__((__transparent_union__)) Wide;

struct Pair
{
    int a;
    int b;
};

union __attribute__((transparent_union)) Eight
{
    long l;
    struct Pair pair;
    int (*function)(int);
};

// In the harness.
long tu_family(int s, Pointer u, unsigned bytes);
long tu_number(Pointer u, int x);
long tu_text(int x, Pointer u);
long tu_on_stack(int a, int b, int c, int d, int e, int f, Pointer u, Pointer v);
long tu_word(Word u, Word v);
long tu_long(Long u, int x, Long v);
long tu_variadic(Pointer u, ...);
long tu_wide(int x, Wide u, Wide v);
long tu_wide_on_stack(int a, int b, int c, int d, int e, Wide u, int f, Wide v);
long tu_eight(union Eight u, int x, union Eight v);
int tu_one(int x);

// In transparent_union.c. It takes these unions itself, too.
long tu_take(int x, Pointer u, Word v, Long w);
extern long (*const tu_cases[])(int x, float f, double d, int* p);
extern const int tu_case_count;
