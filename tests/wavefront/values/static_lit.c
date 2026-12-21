// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Static compound literals that name more compound literals (#5443): each literal's initializer runs to its end
// before its scalar goes on, so a pointer's selection after the literal (`&(T){...}.m[i]`), its relocation and the
// sibling initializers after it must see the literal finished, at every nesting depth and tile target.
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
