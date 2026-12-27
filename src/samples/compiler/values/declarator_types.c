// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Ordinary declarators returning pointers to arrays keep the function definition and its return type (#5594):
// function definitions and prototypes, multi-dimensional arrays, struct arrays, static and typedef array returns,
// pointer-to-array objects and function-returning-function-pointer controls.
// declarator_types_main.c prints every result; the values suite compares them with clang.

struct DtS
{
    int a;
    int b;
};

typedef int DtA4[4];

static int dt_arr3[3] = { 7, 8, 9 };
static int dt_arr4[4] = { 10, 20, 30, 40 };
static int dt_arr23[2][3] = { { 1, 2, 3 }, { 4, 5, 6 } };
static struct DtS dt_sarr[2] = { { 11, 12 }, { 13, 14 } };
static int (*dt_p4)[4] = &dt_arr4;

int (*dt_get3(void))[3]
{
    return &dt_arr3;
}

int (*dt_get3_proto(void))[3];
int (*dt_get3_proto(void))[3]
{
    return &dt_arr3;
}

static int (*dt_sget4(void))[4]
{
    return &dt_arr4;
}

int (*dt_get23(void))[2][3]
{
    return &dt_arr23;
}

struct DtS (*dt_get_sarr(void))[2]
{
    return &dt_sarr;
}

DtA4* dt_get_td4(void)
{
    return &dt_arr4;
}

static int dt_add1(int x)
{
    return x + 1;
}

static int dt_add2(int x)
{
    return x + 2;
}

int (*dt_pick(int k))(int)
{
    return k ? dt_add2 : dt_add1;
}

int* dt_get1(void)
{
    return &dt_arr3[0];
}

int dt_values(long* out)
{
    int (*local_p4)[4] = &dt_arr4;
    int n = 0;
    out[n++] = (*dt_get3())[2];
    out[n++] = (*dt_get3_proto())[1];
    out[n++] = (*dt_sget4())[3];
    out[n++] = (*dt_get23())[1][2];
    out[n++] = (*dt_get_sarr())[1].b;
    out[n++] = (*dt_get_td4())[2];
    out[n++] = dt_pick(0)(10);
    out[n++] = dt_pick(1)(10);
    out[n++] = (*dt_p4)[2];
    out[n++] = (*local_p4)[1];
    out[n++] = dt_get1()[1];
    out[n++] = (long)sizeof(*dt_get3());
    out[n++] = (long)sizeof(*dt_get23());
    out[n++] = (long)sizeof(*dt_get_sarr());
    out[n++] = (long)sizeof(*dt_get_td4());
    out[n++] = dt_get3()[0][2];
    out[n++] = dt_get3_proto()[0][0];
    return n;
}
