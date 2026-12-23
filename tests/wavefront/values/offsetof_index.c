// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// __builtin_offsetof with subscripts that are not constant, as clang and gcc take it and the RAD Debugger uses it for the debug
// registers in struct user (#6109). The subscript was read as 0. offsetof_index_main.c prints the offsets.

typedef struct
{
    short head;
    int a[5];
    struct
    {
        char c;
        long d[3][7];
    } s[4];
    struct { char bytes[3]; } odd[6];
} OxData;

int ox_id(int x);
int ox_add(int a, long b, int c);

unsigned long ox_one(int n) { return __builtin_offsetof(OxData, a[n]); }
unsigned long ox_three(int i, long j, unsigned char k) { return __builtin_offsetof(OxData, s[i].d[j][k]); }
unsigned long ox_some(int* p) { return __builtin_offsetof(OxData, s[p[1]].d[1]) + __builtin_offsetof(OxData, s[2].d[p[0]][2]); }
unsigned long ox_odd(unsigned n) { return __builtin_offsetof(OxData, odd[n - 1].bytes[n]); }
long ox_negative(signed char n) { return (long)__builtin_offsetof(OxData, a[-n]) - 1; }

// With calls in the subscripts and values live around them, and as arguments.
unsigned long ox_calls(int n, int m)
{
    return ox_id(n) + __builtin_offsetof(OxData, s[({ int q = ox_id(m); q; })].d[ox_id(1)][ox_id(2)]) * 2 + ox_id(m);
}

int ox_argument(int n) { return ox_add(ox_id(n), __builtin_offsetof(OxData, a[ox_id(n)]), n) + ox_add(1, __builtin_offsetof(OxData, a[n]), 2); }
unsigned long ox_effect(int n) { return __builtin_offsetof(OxData, a[n++]) * 100 + n; }
int ox_condition(int n) { return __builtin_offsetof(OxData, a[n]) > 12 ? __builtin_offsetof(OxData, s[n].c) : -(int)__builtin_offsetof(OxData, a[n]); }

// As many as one offsetof may have.
typedef struct
{
    struct
    {
        char c;
        int m[3][3];
    } s[2][2][2][2][2][2][2];
} OxDeep;

unsigned long ox_eight(int* i)
{
    return __builtin_offsetof(OxDeep, s[i[0]][i[1]][i[2]][i[3]][i[4]][i[5]][i[6]].m[i[7]][2]);
}

// A local variable that hides an enumerator, and builtins.
enum { OX_INDEX = 2 };
unsigned long ox_hidden(int n)
{
    unsigned long sum = __builtin_offsetof(OxData, a[OX_INDEX]);
    {
        int OX_INDEX = n;
        sum = sum * 1000 + __builtin_offsetof(OxData, a[OX_INDEX]);
    }
    return sum + __builtin_offsetof(OxData, a[__builtin_ctz(n)]);
}

// Constant ones stay constant where C asks for it, in operands that are not evaluated too.
enum { OX_CONSTANT = __builtin_offsetof(OxData, s[OX_INDEX].d[1][0 ? OX_INDEX : 3]) };
_Static_assert(__builtin_offsetof(OxData, a[1 || OX_CONSTANT]) == 8, "the subscript is 1");
unsigned long ox_constant(int n)
{
    static const unsigned long fixed = __builtin_offsetof(OxData, a[OX_INDEX + 1]);
    int sized[__builtin_offsetof(OxData, a[1])];
    switch (n) { case __builtin_offsetof(OxData, a[0]): return fixed; }
    return sizeof(sized) + OX_CONSTANT + sizeof(__builtin_offsetof(OxData, a[n]));
}
