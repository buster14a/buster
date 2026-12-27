// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Static tables of label addresses (#6065): an entry that one call changes and the next one reads, a table that leaves its
// function, the address of an entry, gaps, designators, mixed direct and computed edges and a volatile table.
// label_table_main.c prints every result. The values suite compares it with clang and the opt gate requires that every
// function take the optimizing path.

typedef struct Named Named;
struct Named
{
    int jumps;
};

static int lt_mixed(int i, int change);

// The caller comes first so the inliner reads the definition early.
int lt_early(int i)
{
    const int value = lt_mixed(i, 0);
    return value * 10 + lt_mixed(0, 1);
}

static int lt_mixed(int i, int change)
{
    static void* table[4] = { [3] = &&both, [1] = &&b, [0] = &&a };
    static void* scalar = &&a;
    int x = 5;
    if (change)
    {
        scalar = &&both;
        goto both;
    }
    x = 9;
    if (i == 4)
    {
        goto *scalar;
    }
    if (!table[i])
    {
        return 0;
    }
    goto *table[i];
a:
    return 1;
b:
    return 2;
both:
    return x;
}

int lt_gap(int i)
{
    static void* jumps[] = { &&a, 0, &&b };
    if (!jumps[i])
    {
        return 0;
    }
    goto *jumps[i];
a:
    return 1;
b:
    return 2;
}

int lt_scalar(int change)
{
    static void* target = &&a;
    if (change)
    {
        target = &&b;
    }
    goto *target;
a:
    return 1;
b:
    return 2;
}

int lt_changed(int i, int change)
{
    static void* jumps[2] = { &&a, &&b };
    if (change)
    {
        jumps[0] = &&b;
    }
    goto *jumps[i];
a:
    return 1;
b:
    return 2;
}

static void* const* lt_table;

int lt_leaves(void* const* code)
{
    static void* const labels[] = { &&one, &&two, &&stop };
    int n = 0;
    if (code == 0)
    {
        lt_table = labels;
        return 0;
    }
    goto **code++;
one:
    n += 1;
    goto **code++;
two:
    n += 2;
    goto **code++;
stop:
    return n;
}

int lt_threaded(void)
{
    volatile long other[32];
    (void)lt_leaves(0);
    for (int i = 0; i < 32; i += 1) other[i] = i;
    void* const code[4] = { lt_table[0], lt_table[1], lt_table[1], lt_table[2] };
    return lt_leaves(code) * 10 + (int)other[3];
}

int lt_address(void)
{
    static void* const* before;
    static void* const labels[] = { &&a, &&b };
    void* const* const now = &labels[1];
    const int same = before == 0 || before == now;
    before = now;
    goto *labels[same];
a:
    return 1;
b:
    return 2;
}

int lt_address_in_parentheses(int i)
{
    static void* const labels[] = { &&a, &&b };
    void* const* const p = &(labels[0]);
    goto *p[i];
a:
    return 1;
b:
    return 2;
}

int lt_read_twice(int i)
{
    static void* jumps[] = { &&a, &&b };
    void* const target = jumps[i];
    goto *target;
a:
    return 1;
b:
    return 2;
}

int lt_constant(int i, Named* named)
{
    static const void* const jumps[3] = { &&a, &&b, &&c };
    const void* const target = jumps[i];
    named->jumps += target == jumps[2];
    goto *jumps[i];
a:
    return 1;
b:
    return 2 + named->jumps;
c:
    return 3 + named->jumps;
}

int lt_jumps_alone(const unsigned char* code)
{
    static void* jumps[] = { &&stop, &&add, &&twice };
    int n = 1;
    goto *jumps[*code++];
add:
    n += 5;
    goto *jumps[*code++];
twice:
    n *= 2;
    goto *jumps[*code++];
stop:
    return n;
}

void lt_fill(void)
{
    volatile long other[64];
    for (int i = 0; i < 64; i += 1) other[i] = -1;
}

int lt_short(int i)
{
    static const void* const jumps[4] = { &&a, &&b };
    if (jumps[i] == 0)
    {
        return 3;
    }
    goto *jumps[i];
a:
    return 1;
b:
    return 2;
}

int lt_volatile(int i)
{
    static void* volatile jumps[] = { &&a, &&b };
    goto *jumps[i];
a:
    return 1;
b:
    return 2;
}
