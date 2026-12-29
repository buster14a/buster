// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

// An offset column varies the member and holds the record type, cast and
// arithmetic fixed. Change each of those between otherwise equal rows (#6506).
typedef unsigned short OfWord;
typedef unsigned char OfByte;
typedef struct
{
    int x;
    int y;
} OfPair;

typedef struct
{
    char a;
    OfPair b;
    char pad[287];
    int c;
    double d;
} OfForward;

typedef struct
{
    double d;
    int c;
    OfPair b;
    char a;
} OfReverse;

#define OF(type, field) __builtin_offsetof(type, field)
#define OF_ROW(t, cast, m, add) { (cast)OF(t, m) + 2, (cast)OF(t, m) + 3 + add }
#define OF_ITEM(m) OF_ROW(OfForward, OfWord, m, 6)
#define OF_RUN OF_ITEM(a), OF_ITEM(b), OF_ITEM(c), OF_ITEM(d), OF_ITEM(d), OF_ITEM(a), OF_ITEM(c), OF_ITEM(b)

// The positional fields are the first member of this union, an anonymous
// struct. After emission a designator selects its other member.
typedef union
{
    struct
    {
        OfWord lo;
        OfWord hi;
    };
    OfWord words[2];
} OfRange;

static const OfRange of_range[] = {
    OF_RUN, OF_ROW(OfReverse, OfWord, c, 6), OF_RUN, OF_ROW(OfForward, OfByte, d, 6),
    OF_RUN, OF_ROW(OfForward, OfWord, c, 131), OF_RUN, { OF(OfForward, b.y), OF(OfForward, pad[5]) },
    OF_RUN, [47] = OF_ITEM(c), OF_RUN, [17].words = { 51, 97 }, [3].hi = 17,
};

typedef struct
{
    unsigned long base;
    unsigned long limit;
    unsigned tag;
} OfSpan;

#define OF_SPAN(m, size, value) { OF(OfForward, m), OF(OfForward, m) + sizeof(size), value }
#define OF_UNIT OF_SPAN(b, OfPair, 17), OF_SPAN(d, OfPair, 42), OF_SPAN(c, OfPair, 55), OF_SPAN(a, OfPair, 1)
static _Thread_local OfSpan of_spans[] = {
    OF_UNIT, OF_UNIT, OF_UNIT, OF_SPAN(a, OfByte, 21), OF_UNIT, OF_UNIT, OF_SPAN(b, OfWord, 24),
    OF_UNIT, OF_UNIT, OF_UNIT, { OF(OfForward, a) - 1, OF(OfForward, d) + 1, 99 }
};

unsigned long long of_check(void)
{
    unsigned long long h = 0u;
    for (unsigned i = 0u; i < sizeof(of_range) / sizeof(of_range[0]); i += 1u)
    {
        const OfRange* const r = &of_range[i];
        h = h * 31u + (i == 17u ? r->words[0] : r->lo);
        h = h * 47u + (i == 17u ? r->words[1] : r->hi);
    }
    for (unsigned i = 0u; i < sizeof(of_spans) / sizeof(of_spans[0]); i += 1u)
    {
        const OfSpan* const s = &of_spans[i];
        h = h * 61u + s->base;
        h = h * 73u + s->limit;
        h = h * 11u + s->tag;
    }
    return h;
}
