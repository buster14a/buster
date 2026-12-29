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
unsigned long ox_id64(unsigned long x);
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

// Wide 64-bit offsets from flexible array members and large subscripts (#6643):
// positive past INT32_MAX and UINT32_MAX, zero low 32 bits, bit 63 set, negative, unsigned,
// sums, casts, sizeof mixes, and large constant bases combined with runtime subscripts.
typedef struct
{
    int len;
    int data[];
} OxFlex;

typedef struct
{
    int data[];
} OxFlexZero;

typedef struct
{
    int h;
    struct { int a[2]; } items[];
} OxFlexNested;

typedef struct
{
    unsigned long v : 40;
} OxBf40;

unsigned long ox_wide_init_4g = __builtin_offsetof(OxFlex, data[1073741824]);
unsigned long ox_wide_init_2g = __builtin_offsetof(OxFlex, data[536870911]);
unsigned long ox_wide_init_u32 = __builtin_offsetof(OxFlex, data[0x80000000U]);
unsigned long ox_wide_init_neg1u = __builtin_offsetof(OxFlex, data[-1U]);
unsigned long ox_wide_init_szmix = sizeof(char[0x40000000]) + __builtin_offsetof(OxFlex, data[536870911]);
_Static_assert(__builtin_offsetof(OxFlex, data[1073741824]) == 4294967300UL, "4 GiB + 4");
_Static_assert(__builtin_offsetof(OxFlex, data[536870911]) == 2147483648UL, "2 GiB");
_Static_assert(__builtin_offsetof(OxFlex, data[-1U]) == 17179869184UL, "unsigned -1U subscript");

unsigned long ox_wide_4g(void) { return __builtin_offsetof(OxFlex, data[1073741824]); }
unsigned long ox_wide_2g(void) { return __builtin_offsetof(OxFlex, data[536870911]); }
unsigned long ox_wide_2g_plus(void) { return __builtin_offsetof(OxFlex, data[536870912]); }
unsigned long ox_wide_max31(void) { return __builtin_offsetof(OxFlex, data[536870910]); }
unsigned long ox_wide_u32(void) { return __builtin_offsetof(OxFlex, data[0x80000000U]); }
unsigned long ox_wide_neg1u(void) { return __builtin_offsetof(OxFlex, data[-1U]); }
unsigned long ox_wide_u32_add(void) { return __builtin_offsetof(OxFlex, data[0x7FFFFFFFU + 1U]); }
unsigned long ox_wide_neg1(void) { return __builtin_offsetof(OxFlex, data[-1]); }
unsigned long ox_wide_neg2(void) { return __builtin_offsetof(OxFlex, data[-2]); }
unsigned long ox_wide_neg_big(void) { return __builtin_offsetof(OxFlex, data[-1073741824LL]); }
unsigned long ox_wide_bit63(void) { return __builtin_offsetof(OxFlex, data[0x2000000000000000ULL]); }
unsigned long ox_wide_zlow(void) { return __builtin_offsetof(OxFlexZero, data[1073741824]); }

int ox_wide_truth(void)
{
    int r = 0;
    if ((_Bool)__builtin_offsetof(OxFlexZero, data[1073741824]))
    {
        r += 1;
    }
    if (!__builtin_offsetof(OxFlexZero, data[1073741824]))
    {
        r += 2;
    }
    r += __builtin_offsetof(OxFlexZero, data[1073741824]) ? 4 : 8;
    if (__builtin_offsetof(OxFlex, data[1073741824]) == 4)
    {
        r += 16;
    }
    if (__builtin_offsetof(OxFlex, data[1073741824]) == 4294967300UL)
    {
        r += 32;
    }
    if (__builtin_offsetof(OxFlex, data[536870911]) > 0x7FFFFFFFUL && __builtin_offsetof(OxFlex, data[536870911]) < 0x90000000UL)
    {
        r += 64;
    }
    return r;
}

unsigned long ox_wide_mix(unsigned long base)
{
    (void)__builtin_offsetof(OxFlex, data[1073741824]);
    unsigned long a = __builtin_offsetof(OxFlex, data[536870911]) + sizeof(OxFlex);
    unsigned long b = sizeof(OxFlex) + __builtin_offsetof(OxFlex, data[1073741824]);
    unsigned long c = __builtin_offsetof(OxFlex, data[1073741824]) - __builtin_offsetof(OxFlex, data[536870911]);
    unsigned long d = sizeof(char[0x40000000]) + __builtin_offsetof(OxFlex, data[536870911]);
    unsigned long d2 = sizeof(char[0x7FFFFFFF]) + __builtin_offsetof(OxFlex, data[1073741824]);
    unsigned long e = (unsigned)__builtin_offsetof(OxFlex, data[1073741824]);
    long f = (long)__builtin_offsetof(OxFlex, data[536870911]);
    long g = (long)__builtin_offsetof(OxFlex, data[-2]);
    unsigned long h = -__builtin_offsetof(OxFlex, data[1073741824]);
    unsigned long k = ~__builtin_offsetof(OxFlex, data[1073741824]);
    unsigned long m = (__builtin_offsetof(OxFlex, data[1073741824]) >> 32) ^
                      (__builtin_offsetof(OxFlex, data[1073741824]) / 4UL) ^
                      (__builtin_offsetof(OxFlex, data[1073741824]) % 7UL);
    unsigned long q = (0 ? __builtin_offsetof(OxFlex, data[1073741824]) : __builtin_offsetof(OxFlex, data[536870911])) +
                      (1 ? __builtin_offsetof(OxFlex, data[1073741824]) : 0U);
    unsigned long narrow = (unsigned long)(long)(int)__builtin_offsetof(OxFlex, data[536870911]) ^
                           (unsigned long)(long)(short)__builtin_offsetof(OxFlex, data[1073741824]) ^
                           (unsigned long)(long)(signed char)__builtin_offsetof(OxFlex, data[-2]);
    double flt = (double)__builtin_offsetof(OxFlex, data[1073741824]);
    OxBf40 bf = { 0 };
    bf.v = __builtin_offsetof(OxFlex, data[1073741824]);
    base += __builtin_offsetof(OxFlex, data[1073741824]);
    base -= __builtin_offsetof(OxFlex, data[536870911]);
    return a ^ (b * 3UL) ^ (c * 5UL) ^ (d * 7UL) ^ (d2 * 41UL) ^ (e * 11UL) ^ ((unsigned long)f * 13UL) ^
           ((unsigned long)g * 17UL) ^ (h * 19UL) ^ (k * 23UL) ^ (m * 43UL) ^ (q * 47UL) ^ (narrow * 53UL) ^
           ((unsigned long)flt * 29UL) ^ (bf.v * 31UL) ^ (base * 37UL) ^
           (unsigned long)(void*)__builtin_offsetof(OxFlex, data[1073741824]);
}

unsigned long ox_wide_dyn(unsigned long n)
{
    unsigned long side = n;
    unsigned long a = __builtin_offsetof(OxFlex, data[n]);
    unsigned long b = __builtin_offsetof(OxFlexNested, items[1073741824].a[n]);
    unsigned long c = __builtin_offsetof(OxFlexNested, items[268435456].a[n]);
    unsigned long d = __builtin_offsetof(OxFlexNested, items[-268435457].a[n]);
    unsigned long e = __builtin_offsetof(OxFlexNested, items[1073741824].a[++side]);
    return a ^ (b * 3UL) ^ (c * 5UL) ^ (d * 7UL) ^ (e * 11UL) ^ (side * 13UL);
}

unsigned long ox_wide_switch(unsigned long x)
{
    switch (x)
    {
        case __builtin_offsetof(OxFlex, data[1073741824]): return 101;
        case __builtin_offsetof(OxFlex, data[536870911]): return 202;
        case 4: return 303;
        default: return 404;
    }
}

unsigned long ox_wide_call(void)
{
    unsigned long a[2] = {
        __builtin_offsetof(OxFlex, data[1073741824]),
        __builtin_offsetof(OxFlex, data[536870911]),
    };
    static const unsigned long st = __builtin_offsetof(OxFlex, data[1073741824]);
    unsigned long passed = ox_id64(__builtin_offsetof(OxFlex, data[1073741824])) ^
                           (ox_id64(__builtin_offsetof(OxFlex, data[536870911])) * 3UL);
    int call_res = ox_add(1, (long)__builtin_offsetof(OxFlex, data[1073741824]), 2);
    return a[0] + a[1] + st + passed + (unsigned long)(long)call_res;
}
