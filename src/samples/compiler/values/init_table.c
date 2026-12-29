// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

// Arrays whose initializer changes shape inside a run of integer records (#6506).
enum
{
    BT_NEG = -17,
    BT_A = 3,
    BT_B = 48,
    BT_C = 192
};

// The seventh field straddles bit 64. Bits that the signed enumerator fills must survive both shifts.
typedef struct __attribute__((packed))
{
    unsigned a : 7;
    unsigned b : 9;
    unsigned c : 13;
    unsigned d : 8;
    unsigned e : 11;
    unsigned f : 13;
    signed g : 9;
    unsigned h : 10;
    unsigned i : 8;
    unsigned j : 16;
    unsigned k : 12;
} BtSplit;

#define BT_SPLIT(x, y) { x, 511, 7711, BT_B, 1600, 4782, y, 1019, 56, 45678ULL, 3123 }
#define BT_SPLITS                                      \
    BT_SPLIT(1, BT_NEG), BT_SPLIT(2, BT_A),            \
    BT_SPLIT(3, BT_B), BT_SPLIT(4, BT_C),              \
    BT_SPLIT(5, BT_B), BT_SPLIT(6, BT_NEG),            \
    BT_SPLIT(7, BT_C), BT_SPLIT(8, BT_A)

static const BtSplit bt_split[] = {
    BT_SPLITS, BT_SPLITS, BT_SPLIT(9, BT_NEG), BT_SPLIT(10, BT_C), BT_SPLIT(11, BT_A),
    [24] = BT_SPLIT(12, -1), BT_SPLITS, [3].g = -99, [2].f = 417
};

// Exactly 32 values put the final brace and comma past the first 64 tokens.
#define BT_BITS(x) unsigned x##0 : 4, x##1 : 4, x##2 : 4, x##3 : 4, x##4 : 4, x##5 : 4, x##6 : 4, x##7 : 4
typedef struct
{
    BT_BITS(a);
    BT_BITS(b);
    BT_BITS(c);
    BT_BITS(d);
} BtWide;
#define BT_OCTET(x) x, 1, 2, 3, 4, 5, 6, x
#define BT_WIDE(x) { BT_OCTET(x), BT_OCTET(8), BT_OCTET(12), BT_OCTET(x) }

static const BtWide bt_wide[] = {
    BT_WIDE(1), BT_WIDE(2), BT_WIDE(3), BT_WIDE(4), BT_WIDE(5), BT_WIDE(6), BT_WIDE(7), BT_WIDE(8),
    BT_WIDE(9), BT_WIDE(10), BT_WIDE(11), BT_WIDE(12), BT_WIDE(13), BT_WIDE(14), BT_WIDE(15)
};

typedef struct
{
    unsigned long long mask;
    unsigned char a, b, c, d, e, f, g, h;
} BtFlags;

#define BT_FLAGS(x, v) { x, 0, BT_A | v, 2, 3, BT_B | BT_A | v, 5, 6, v }
#define BT_EIGHT                                          \
    BT_FLAGS(0x100000005ULL, BT_B), BT_FLAGS(2ULL, BT_C),  \
    BT_FLAGS(3ULL, BT_B), BT_FLAGS(4ULL, BT_A),            \
    BT_FLAGS(5ULL, BT_A), BT_FLAGS(6ULL, BT_C),            \
    BT_FLAGS(7ULL, BT_B), BT_FLAGS(0xffffffffffffffffULL, BT_C)

static _Thread_local BtFlags bt_flags[25] = {
    BT_EIGHT, BT_EIGHT, { 11ULL, 4, BT_A | BT_C, 2, 3, BT_B | BT_A, 5, 6, 9 }, BT_EIGHT
};

typedef struct
{
    unsigned char code : 4;
    unsigned char bits : 4;
    unsigned short widths[3];
    union
    {
        unsigned char small;
        unsigned short large;
        struct
        {
            unsigned char mode;
            union
            {
                unsigned char lo;
                unsigned short full;
            } id;
        } pair;
    } detail;
    unsigned char end;
} BtNested;

// The designators change without changing any token kind. A short array clears its omitted elements.
// The repeated group crosses the streaming boundary of the small tiles.
#define BT_VALUE_lo 19
#define BT_VALUE_full 531
#define BT_VALUE_small 9
#define BT_VALUE_large 777
#define BT_PAIR(x, y) { 1, 3, { x, 2, 3 }, { .pair = { 7, { .y = BT_VALUE_##y } } }, 1ULL }
#define BT_ROW(x, y) { 2, 4, { x, 8 }, { .y = BT_VALUE_##y }, 2ULL }
#define BT_GROUP                                                                                     \
    BT_PAIR(1, lo), BT_PAIR(2, lo), BT_PAIR(3, lo), BT_PAIR(4, lo), BT_PAIR(5, lo),                   \
    BT_PAIR(6, lo), BT_PAIR(7, lo), BT_PAIR(8, lo), BT_PAIR(9, lo), BT_PAIR(10, full),                 \
    BT_ROW(11, small), BT_ROW(12, small), BT_ROW(13, small), BT_ROW(14, small), BT_ROW(15, large),     \
    BT_ROW(16, large), BT_ROW(17, large), BT_ROW(18, large), BT_ROW(19, large), BT_ROW(20, large)
#define BT_FOUR BT_GROUP, BT_GROUP, BT_GROUP, BT_GROUP
#define BT_SIXTEEN BT_FOUR, BT_FOUR, BT_FOUR, BT_FOUR

static const BtNested bt_nested[] = {
    BT_SIXTEEN, BT_SIXTEEN, { 3, 0, { 5 }, { .large = 91 }, 7 }
};

// Partial records and a missing inner element interrupt two runs with identical separators.
typedef struct __attribute__((packed))
{
    unsigned char flags;
    unsigned short key;
} BtCell;

#define BT_LINE(x) { { BT_A | x, 1 }, { BT_B | x, 512 }, { BT_C | x, 4096 } }
#define BT_LINES BT_LINE(1), BT_LINE(2), BT_LINE(3), BT_LINE(4), BT_LINE(5), BT_LINE(6), BT_LINE(7), BT_LINE(8)

static const BtCell bt_grid[][3] = {
    BT_LINES, BT_LINES, BT_LINES, { { BT_A }, { BT_B, 3 } }, BT_LINES,
    { { BT_C, 7 }, { BT_B }, { BT_A, 9 } }, { { BT_C, 2 }, { BT_B }, { BT_A, 5 } }, BT_LINES
};

// The three wide stores cross bits 64, 128 and 192. Two short spans end in the middle of a group.
typedef struct __attribute__((packed))
{
    unsigned char tag;
    unsigned long long first;
    unsigned long long second;
    unsigned long long third;
} BtCross;

#define BT_CROSS(x, y) { x, 0x8000000000000001ULL, y, 0xfedcba9876543210ULL, }
#define BT_CROSSES BT_CROSS(1, BT_NEG), BT_CROSS(2, BT_C), BT_CROSS(3, BT_B), BT_CROSS(4, BT_A)

static const BtCross bt_cross[] = {
    BT_CROSSES, BT_CROSSES, BT_CROSS(5, BT_NEG), BT_CROSS(6, BT_A), BT_CROSS(7, BT_C),
    BT_CROSS(8, -9), BT_CROSS(9, -10), BT_CROSS(10, -11), BT_CROSS(11, -12), BT_CROSS('X', 0xffffffffu)
};

// The second token mask includes the last 16 fields and another OR term for the last field.
typedef struct __attribute__((packed))
{
    BT_BITS(a);
    BT_BITS(b);
    BT_BITS(c);
    BT_BITS(d);
    BT_BITS(e);
    BT_BITS(f);
} BtLong;

#define BT_LONG(x) { BT_OCTET(x), BT_OCTET(1), BT_OCTET(2), BT_OCTET(x), BT_OCTET(4), BT_OCTET(x) | BT_A }
#define BT_LONGS BT_LONG(1), BT_LONG(2), BT_LONG(3), BT_LONG(4), BT_LONG(5), BT_LONG(6), BT_LONG(7)
static const BtLong bt_long[] = { BT_LONGS, BT_LONGS, BT_LONG(8), BT_LONG(9), BT_LONG(10) };

// Keep the positions of omitted fields and trailing commas at both brace depths.
#define BT_SHORT(x) { { BT_A, }, { BT_B | x, 7, }, { x }, { BT_C, -5 }, }
#define BT_SHORTS BT_SHORT(1), BT_SHORT(2), BT_SHORT(3), BT_SHORT(4), BT_SHORT(5)
static const BtCell bt_short[][5] = { BT_SHORTS, BT_SHORTS, { { 1, 2 }, { 3 }, { 4, 5 } }, BT_SHORTS };

// Each matrix row is too wide to pack as one record.
#define BT_CELLS(x) { x, 1 }, { x, 2 }, { x, 3 }, { x, 4 }, { x, 5 }, { x, 6 }, { x, 7 }, { x, 8 }
#define BT_LARGE(x) { BT_CELLS(x), BT_CELLS(3) }
static const BtCell bt_large[][16] = {
    BT_LARGE(1), BT_LARGE(2), BT_LARGE(3), { BT_CELLS(4) }, BT_LARGE(5), BT_LARGE(6)
};

// The first explicit union member changes how the initializer tracks later implicit members.
typedef struct
{
    unsigned index;
    union
    {
        unsigned x;
        unsigned y;
    } value;
    unsigned end;
} BtChoice;

#define BT_IMPLICIT(x) { 0, { x }, 8 }
#define BT_EXPLICIT(x) { 1, { .y = x }, 9 }
#define BT_CHOICES BT_IMPLICIT(4), BT_IMPLICIT(5), BT_IMPLICIT(6), BT_EXPLICIT(7), BT_EXPLICIT(8), BT_EXPLICIT(9)

static const BtChoice bt_choices[] = {
    BT_CHOICES, BT_CHOICES, BT_CHOICES, BT_CHOICES, BT_EXPLICIT(17), BT_IMPLICIT(4), BT_EXPLICIT(27)
};

// A one-bit designator must not truncate the positional successor. The omitted array
// element must stay zero even when the previous row supplied it.
typedef struct
{
    int x;
    union
    {
        int a;
        unsigned b : 1;
    } u;
} BtSelect;

typedef struct
{
    int a[2];
    int k;
} BtPrefix;

#define BT_SELECT_PAIR { 1, { .b = 1 } }, { 2, { 3 } }
#define BT_PREFIX_PAIR { { 1, 2 }, 3 }, { { 4 }, 5 }

static const BtSelect bt_select[] = { BT_SELECT_PAIR, BT_SELECT_PAIR, BT_SELECT_PAIR, BT_SELECT_PAIR, BT_SELECT_PAIR };
static const BtPrefix bt_prefix[] = { BT_PREFIX_PAIR, BT_PREFIX_PAIR, BT_PREFIX_PAIR, BT_PREFIX_PAIR, BT_PREFIX_PAIR };

#define BT_COUNT(a) (sizeof(a) / sizeof((a)[0]))
#define BT_ADD(x) h = h * 97u + (unsigned long long)(x)

unsigned long long bt_check(void)
{
    unsigned long long h = 0u;
    for (unsigned i = 0u; i < BT_COUNT(bt_split); i += 1u)
    {
        const BtSplit* p = &bt_split[i];
        BT_ADD(p->a + p->b + p->c + p->d + p->e);
        BT_ADD(p->f);
        BT_ADD(p->g);
        BT_ADD(p->h + p->i + p->j + p->k);
    }
    for (unsigned i = 0u; i < BT_COUNT(bt_wide); i += 1u)
    {
        const BtWide* p = &bt_wide[i];
        BT_ADD(p->a0 + 2 * p->b7 + 4 * p->c0 + 8 * p->d7);
    }
    for (unsigned i = 0u; i < BT_COUNT(bt_flags); i += 1u)
    {
        const BtFlags* p = &bt_flags[i];
        BT_ADD(p->mask);
        BT_ADD(p->a + p->b + p->c + p->d + p->e + p->f + p->g + p->h);
    }
    for (unsigned i = 0u; i < BT_COUNT(bt_nested); i += 1u)
    {
        const BtNested* p = &bt_nested[i];
        const unsigned n = p->widths[0];
        BT_ADD(n + p->bits + p->end + p->widths[1] + p->widths[2]);
        if (p->code == 1)
        {
            BT_ADD(p->detail.pair.mode);
            BT_ADD(n == 10 ? p->detail.pair.id.full : p->detail.pair.id.lo);
        }
        else
        {
            BT_ADD(n >= 11 && n <= 14 ? p->detail.small : p->detail.large);
        }
    }
    for (unsigned i = 0u; i < BT_COUNT(bt_grid); i += 1u)
    {
        for (unsigned j = 0u; j < BT_COUNT(bt_grid[i]); j += 1u)
        {
            BT_ADD(bt_grid[i][j].flags);
            BT_ADD(bt_grid[i][j].key);
        }
    }
    for (unsigned i = 0u; i < BT_COUNT(bt_cross); i += 1u)
    {
        BT_ADD(bt_cross[i].tag);
        BT_ADD(bt_cross[i].first);
        BT_ADD(bt_cross[i].second);
        BT_ADD(bt_cross[i].third);
    }
    for (unsigned i = 0u; i < BT_COUNT(bt_long); i += 1u)
    {
        const BtLong* p = &bt_long[i];
        BT_ADD(p->a0 + 2 * p->c7 + 4 * p->d7 + 8 * p->e0 + 16 * p->f7);
    }
    for (unsigned i = 0u; i < BT_COUNT(bt_short); i += 1u)
    {
        for (unsigned j = 0u; j < BT_COUNT(bt_short[i]); j += 1u)
        {
            BT_ADD(bt_short[i][j].flags);
            BT_ADD(bt_short[i][j].key);
        }
    }
    for (unsigned i = 0u; i < BT_COUNT(bt_large); i += 1u)
    {
        for (unsigned j = 0u; j < BT_COUNT(bt_large[i]); j += 1u)
        {
            BT_ADD(bt_large[i][j].flags);
            BT_ADD(bt_large[i][j].key);
        }
    }
    for (unsigned i = 0u; i < BT_COUNT(bt_choices); i += 1u)
    {
        const BtChoice* p = &bt_choices[i];
        BT_ADD(p->end);
        BT_ADD(p->index == 0 ? p->value.x : p->value.y);
    }
    for (unsigned i = 0u; i < BT_COUNT(bt_select); i += 1u)
    {
        const BtSelect* p = &bt_select[i];
        BT_ADD(p->x == 1 ? (int)p->u.b : p->u.a);
        BT_ADD(bt_prefix[i].a[0] + bt_prefix[i].a[1] + bt_prefix[i].k);
    }
    return h;
}
