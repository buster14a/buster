// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Static compound literals that name more compound literals (#5443): each literal's initializer runs to its end
// before its scalar goes on, so a pointer's selection after the literal (`&(T){...}.m[i]`), its relocation and the
// sibling initializers after it must see the literal finished, at every nesting depth and tile target. Grouped
// literals, group-selected members, array-member decay with pointer arithmetic and casts all use the object offsets
// in `offsetof(struct sl_pair, ...)`.
#include <stddef.h>

struct sl_node
{
    int v;
    struct sl_node* next;
    const char* name;
    int* arr;
};

struct sl_pair
{
    int a;
    int b[3];
};

_Static_assert(offsetof(struct sl_pair, a) == 0 && offsetof(struct sl_pair, b) == 4 &&
                   offsetof(struct sl_pair, b[1]) == 8 && offsetof(struct sl_pair, b[2]) == 12,
               "sl_pair member offsets");

struct sl_node* sl_chain = &(struct sl_node){
    1,
    &(struct sl_node){ 2, &(struct sl_node){ 3, 0, "c", (int[]){ 7, 8, 9 } }, "b", (int[]){ 5 } },
    "a",
    (int[3]){ 1, 2, 3 },
};

// Member and element selection after a literal, then siblings that are plain values and more literals.
struct sl_holder
{
    int* sel;
    int after;
    struct sl_node* node;
    long tail;
};

struct sl_holder sl_holders[3] = {
    { &(struct sl_pair){ 10, { 11, 12, 13 } }.b[2], 14, &(struct sl_node){ 15, 0, "h0", (int[]){ 16 } }, 17 },
    { &(struct sl_pair){ 20, { 21, 22, 23 } }.a, 24, (struct sl_node*)&(struct sl_node){ 25, &(struct sl_node){ 26, 0, "h1n", 0 }, "h1", 0 }, 27 },
    { (int*)(int[]){ 30, 31 }, 32, 0, 33 },
};

// A pointer table whose elements are literals holding literals, and a scalar after it in the same object.
struct sl_table
{
    int** rows;
    int count;
};

struct sl_table sl_table = { (int*[]){ (int[]){ 40 }, (int[]){ 41, 42 }, &(int){ 43 } }, 3 };

// A literal's own selection with an array subscript expression and parentheses around the whole scalar.
int* sl_paren = ((&(struct sl_pair){ 50, { 51, 52, 53 } }.b[1 + 1]));

static const char* const* sl_strs = (const char* const[]){ "one", "two", (const char*)0 };

// Grouping parentheses and pointer arithmetic around a literal's member or array decay; every selected object is a
// real static compound literal, and each result is its member value (not an invalid-pointer address).
static int* sl_decay = (struct sl_pair){ 60, { 61, 62, 63 } }.b;
static int* sl_group_decay = ((struct sl_pair){ 64, { 65, 66, 67 } }).b + 1;
static int* sl_group_addr = &((struct sl_pair){ 68, { 69, 70, 71 } }).b[2];
static int* sl_group_sel = &((struct sl_pair){ 72, { 73, 74, 75 } }.b)[1];
static int* sl_group_chain = ((((struct sl_pair){ 76, { 77, 78, 79 } }).b));
static int* sl_arith_plus = &(struct sl_pair){ 80, { 81, 82, 83 } }.b[1] + 1;
static int* sl_arith_minus = &(struct sl_pair){ 84, { 85, 86, 87 } }.b[2] - 1;
static int* sl_cast_scale = (int*)((char*)&(struct sl_pair){ 88, { 89, 90, 91 } }.b[0] + 8);
static int* sl_cast_decay = (int*)((struct sl_pair){ 92, { 93, 94, 95 } }.b + 2);
static int* sl_ref_deref = &(*(&(struct sl_pair){ 96, { 97, 98, 99 } })).b[2];
static int* sl_ref_deep = &(*(&((((struct sl_pair){ 100, { 101, 102, 103 } }))))).b[1];
static int* sl_arrow_decay = (struct sl_pair[]){ { 104, { 105, 106, 107 } } }->b + 1;

int sl_extra_value(int i)
{
    int r = 0;
    switch (i)
    {
        case 0: r = *sl_decay; break;
        case 1: r = *sl_group_decay; break;
        case 2: r = *sl_group_addr; break;
        case 3: r = *sl_group_sel; break;
        case 4: r = *sl_group_chain; break;
        case 5: r = *sl_arith_plus; break;
        case 6: r = *sl_arith_minus; break;
        case 7: r = *sl_cast_scale; break;
        case 8: r = *sl_cast_decay; break;
        case 9: r = *sl_ref_deref; break;
        case 10: r = *sl_ref_deep; break;
        case 11: r = *sl_arrow_decay; break;
        default: r = -1; break;
    }
    return r;
}

int sl_chain_sum(void)
{
    int sum = 0;
    for (struct sl_node* n = sl_chain; n != 0; n = n->next)
    {
        sum = sum * 100 + n->v * 10 + n->arr[0] + (n->name[0] - 'a');
    }
    return sum;
}

int sl_holder_value(int i, int field)
{
    const struct sl_holder* h = &sl_holders[i];
    int r = 0;
    if (field == 0)
    {
        r = *h->sel;
    }
    else if (field == 1)
    {
        r = h->after;
    }
    else if (field == 2)
    {
        r = h->node != 0 ? h->node->v : -1;
    }
    else if (field == 3)
    {
        r = h->node != 0 && h->node->arr != 0 ? h->node->arr[0] : -1;
    }
    else if (field == 4)
    {
        r = h->node != 0 && h->node->next != 0 ? h->node->next->v : -1;
    }
    else
    {
        r = (int)h->tail;
    }
    return r;
}

int sl_holder_sel_index(void)
{
    return (int)(sl_holders[2].sel[1]);
}

int sl_table_value(int row, int col)
{
    return row < sl_table.count ? sl_table.rows[row][col] : -1;
}

int sl_paren_value(void)
{
    return *sl_paren;
}

int sl_str_char(int i, int j)
{
    return sl_strs[i] != 0 ? sl_strs[i][j] : -1;
}
