// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
struct Record
{
    int x, y, i, j;
    int data[3];
};
void fields(struct Record*, int);
int labels(struct Record*);
int sum(int);
int local_sum(int);
extern int shared_counter;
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
    struct Record r[80];
    for (int i = 0; i < 80; ++i)
    {
        r[i].y = i;
        r[i].data[2] = 2 * i;
    }
    r[0].i = 79;
    if (labels(r) != 2)
    {
        return 8;
    }
    fields(r, 79);
    for (int i = 0; i < 79; ++i)
    {
        if (r[i].j != i || r[i].x != 17 + i + 1 || r[i].y != i || r[i].data[0] != 4 + 2 * (i + 1) ||
            r[i].data[1] != 5 + (int)sizeof(int) || r[i].data[2] != 2 * i)
        {
            return 7;
        }
    }
    shared_counter = 41;
    return outside() != 13 || local_sum(11) != 55 || shared_counter != 41;
}
