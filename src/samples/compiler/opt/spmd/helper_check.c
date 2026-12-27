// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
int sum(int);
int outside(void);
int write_elements(int*, int);
void assign(int*, int);
void copy_cells(int*, int);
void stripe(int*, int);
extern int cells[80];
extern int location;
volatile int ready = 12;

int unknown(int i)
{
    return i + 1;
}

int square(int i)
{
    return i * i;
}

int main(void)
{
    int expected = 0;
    for (int i = 0; i < 80; ++i)
    {
        if (sum(i) != expected)
        {
            return 1;
        }
        expected += 2 * (i * i + 1);
    }
    int a[80];
    if (write_elements(a, 79) != 78 * 79 / 2 || location != 3)
    {
        return 2;
    }
    for (int i = 0; i < 79; ++i)
    {
        if (a[i] != i * i + 1)
        {
            return 3;
        }
    }
    for (int i = 0; i < 80; ++i)
    {
        cells[i] = i * 3;
    }
    copy_cells(a, 79);
    for (int i = 0; i < 79; ++i)
    {
        if (a[i] != 3 * (i + 1))
        {
            return 6;
        }
    }
    assign(a, 79);
    for (int i = 0; i < 79; ++i)
    {
        if (a[i] != 17 + 3 * (i + 1))
        {
            return 4;
        }
    }
    stripe(a, 39);
    for (int i = 0; i < 78; ++i)
    {
        if (a[i] != 17 + 3 * ((i | 1) + 1))
        {
            return 5;
        }
    }
    return outside() != 13;
}
