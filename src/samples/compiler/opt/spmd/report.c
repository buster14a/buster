// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Compile only. None of the writes has a fixed subscript in the caller.
static void move(int* moved)
{
    moved += 1;
    *moved = 2;
}

static void nested(int* p)
{
    move(p);
}

static void put(int* shifted, int j)
{
    shifted[j] = 1;
}

static int cells[2];

static void mark(int j)
{
    cells[j & 1] = j;
}

static int get(const int* read_only, int j)
{
    return read_only[j & 1];
}

int test(int* a, int* b, const int* c, int n)
{
    int sum = 0;
    _Foreach (int i = 0; i < n; ++i)
    {
        a[i] = 1;
        nested(a + i);
        b[i] = 0;
        put(b + i, i);
        mark(i);
        sum += get(c, i);
    }
    return sum;
}
