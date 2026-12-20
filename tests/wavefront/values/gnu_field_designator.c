// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// GNU old-style struct member designators (`field: value`) (#5591): same member selection and following
// implicit-member cursor as `.field = value`, at file scope, static local and automatic aggregate
// initializers, including nested aggregate/array members and explicitly non-first members. Existing C17
// `.field =` and `[index] =` designators remain in use alongside them.

typedef struct GfdItem
{
    int a;
    int b;
    int c;
} GfdItem;

typedef struct GfdArr
{
    int head;
    int vals[3];
    int tail;
} GfdArr;

typedef struct GfdNested
{
    int lead;
    GfdItem item;
    int trail;
} GfdNested;

typedef struct GfdTable
{
    int tag;
    GfdItem rows[2];
    int end;
} GfdTable;

typedef union GfdUnion
{
    int i;
    long l;
} GfdUnion;

typedef struct GfdBits
{
    unsigned a : 3;
    unsigned b : 5;
    unsigned c : 4;
} GfdBits;

typedef struct GfdMatrix
{
    int a;
    int m[2][2];
    int b;
} GfdMatrix;

static GfdItem gfd_g_item = { c: 30, a: 10, 20 };
static GfdArr gfd_g_arr = { vals: { 4, 5, 6 }, 8 };
static GfdArr gfd_g_arr2 = { tail: 9, vals: { [1] = 7 }, head: 2 };
static GfdNested gfd_g_nest = { 1, item: { b: 7, 8 }, trail: 9 };
static GfdTable gfd_g_table = { rows: { { a: 1, 2 }, { c: 9, b: 8 } }, end: 5 };
static GfdItem gfd_g_unsized[] = { { b: 5, 6 }, { c: 9, a: 1 } };
static GfdUnion gfd_g_union = { l: 0x123456789L };
static GfdItem gfd_g_mix = { .c = 3, b: 2, a: 1 };
static GfdItem gfd_g_pos = { 1, b: 20, 30 };
static GfdArr gfd_g_elide = { vals: 2, 3, 4, 5 };
static GfdItem gfd_g_rows[] = { { 1, 2, 3 }, { 4, b: 50, 60 } };
static GfdBits gfd_g_bits = { c: 9, a: 5, 3 };
static GfdMatrix gfd_g_matrix = { m: { { [1] = 5 }, { 6, 7 } }, 8 };

static int gfd_item_code(GfdItem v)
{
    return v.a * 10000 + v.b * 100 + v.c;
}

static int gfd_arr_code(GfdArr v)
{
    return v.head * 1000000 + v.vals[0] * 10000 + v.vals[1] * 1000 + v.vals[2] * 100 + v.tail;
}

int gfd_global_item(void)
{
    return gfd_item_code(gfd_g_item);
}

int gfd_global_arr(void)
{
    return gfd_arr_code(gfd_g_arr);
}

int gfd_global_arr2(void)
{
    return gfd_arr_code(gfd_g_arr2);
}

int gfd_global_nest(void)
{
    return gfd_g_nest.lead * 1000000 + gfd_item_code(gfd_g_nest.item) + gfd_g_nest.trail;
}

int gfd_global_table(void)
{
    return (int)(sizeof(gfd_g_table.rows) / sizeof(gfd_g_table.rows[0])) * 10000000 +
           gfd_item_code(gfd_g_table.rows[0]) * 1000 + gfd_item_code(gfd_g_table.rows[1]) + gfd_g_table.end;
}

int gfd_global_unsized(void)
{
    return (int)(sizeof(gfd_g_unsized) / sizeof(gfd_g_unsized[0])) * 10000000 +
           gfd_item_code(gfd_g_unsized[0]) * 1000 + gfd_item_code(gfd_g_unsized[1]);
}

int gfd_global_union(void)
{
    return (int)(gfd_g_union.l & 0xffff);
}

int gfd_global_mix(void)
{
    return gfd_item_code(gfd_g_mix);
}

int gfd_global_pos(void)
{
    return gfd_item_code(gfd_g_pos);
}

int gfd_global_elide(void)
{
    return gfd_arr_code(gfd_g_elide);
}

int gfd_global_rows(void)
{
    return (int)(sizeof(gfd_g_rows) / sizeof(gfd_g_rows[0])) * 10000000 +
           gfd_item_code(gfd_g_rows[0]) * 1000 + gfd_item_code(gfd_g_rows[1]);
}

int gfd_global_bits(void)
{
    return (int)(gfd_g_bits.a * 100 + gfd_g_bits.b * 10 + gfd_g_bits.c);
}

int gfd_global_matrix(void)
{
    return gfd_g_matrix.a * 100000 + gfd_g_matrix.m[0][0] * 10000 + gfd_g_matrix.m[0][1] * 1000 +
           gfd_g_matrix.m[1][0] * 100 + gfd_g_matrix.m[1][1] * 10 + gfd_g_matrix.b;
}

int gfd_static_local(void)
{
    static GfdArr s_arr = { tail: 6, vals: { 2, 3, 4 }, head: 1 };
    static GfdItem s_item = { c: 30, a: 10, 20 };
    static GfdTable s_table = { rows: { { a: 1, 2 }, { c: 9, b: 8 } }, end: 6 };
    return gfd_arr_code(s_arr) + gfd_item_code(s_item) * 10 +
           gfd_item_code(s_table.rows[0]) * 100 + gfd_item_code(s_table.rows[1]) + s_table.end;
}

int gfd_auto_arr(void)
{
    GfdArr a_arr = { vals: { 7, 8, 9 }, 5 };
    return gfd_arr_code(a_arr);
}

int gfd_auto_item(void)
{
    GfdItem a_item = { c: 3, a: 1, 2 };
    return gfd_item_code(a_item);
}

int gfd_auto_nest(void)
{
    GfdNested a_nest = { 4, item: { b: 5, 6 }, trail: 7 };
    return a_nest.lead * 1000000 + gfd_item_code(a_nest.item) + a_nest.trail;
}

int gfd_auto_table(void)
{
    GfdTable a_tab = { rows: { { a: 2, 3 }, { c: 8, b: 9 } }, end: 6 };
    return gfd_item_code(a_tab.rows[0]) * 1000 + gfd_item_code(a_tab.rows[1]) + a_tab.end;
}

int gfd_auto_union(void)
{
    GfdUnion a_u = { l: 0x1234L };
    return (int)a_u.l;
}

int gfd_auto_mix(void)
{
    GfdArr a_mix = { .tail = 4, vals: { 1, [2] = 3 }, head: 2 };
    GfdItem a_comp = (GfdItem){ b: 6, 7 };
    return gfd_arr_code(a_mix) + gfd_item_code(a_comp);
}

int gfd_auto_more(void)
{
    GfdItem a_pos = { 1, b: 20, 30 };
    GfdArr a_elide = { vals: 2, 3, 4, 5 };
    GfdItem a_rows[] = { { 1, 2, 3 }, { 4, b: 50, 60 } };
    GfdBits a_bits = { c: 9, a: 5, 3 };
    return gfd_item_code(a_pos) + gfd_arr_code(a_elide) * 10 +
           gfd_item_code(a_rows[0]) * 1000 + gfd_item_code(a_rows[1]) +
           (int)(a_bits.a * 100 + a_bits.b * 10 + a_bits.c);
}

int gfd_auto_matrix(void)
{
    GfdMatrix v = { m: { { 1, 2 }, { 3, [1] = 4 } }, 5 };
    return v.a * 100000 + v.m[0][0] * 10000 + v.m[0][1] * 1000 + v.m[1][0] * 100 + v.m[1][1] * 10 + v.b;
}
