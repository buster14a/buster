// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Ordinary expression typing for _Generic controlling expressions (#5583) and __typeof__ (#5604):
// lvalue conversion, integer promotions, usual arithmetic conversions, pointer/array/function typing,
// casts, shifts, comparisons, conditionals, comma, calls, member access and string literals.
// expr_type_main.c prints every result; the values suite compares them with clang.

struct EtS
{
    int a;
    double d;
    char name[6];
    long long ll;
    signed char sc;
};

enum
{
    ET_BOOL = 1,
    ET_CHAR,
    ET_SCHAR,
    ET_UCHAR,
    ET_SHORT,
    ET_USHORT,
    ET_INT,
    ET_UINT,
    ET_LONG,
    ET_ULONG,
    ET_LLONG,
    ET_ULLONG,
    ET_FLOAT,
    ET_DOUBLE,
    ET_LDOUBLE,
    ET_CHAR_PTR,
    ET_CCHAR_PTR,
    ET_INT_PTR,
    ET_CINT_PTR,
    ET_VOID_PTR,
    ET_INT_ARR4_PTR,
    ET_CHAR_ARR6_PTR,
    ET_FN_PTR,
    ET_CVOID_PTR,
    ET_OTHER,
};

#define ET_TAG(x) _Generic((x), \
    _Bool: ET_BOOL, \
    char: ET_CHAR, \
    signed char: ET_SCHAR, \
    unsigned char: ET_UCHAR, \
    short: ET_SHORT, \
    unsigned short: ET_USHORT, \
    int: ET_INT, \
    unsigned: ET_UINT, \
    long: ET_LONG, \
    unsigned long: ET_ULONG, \
    long long: ET_LLONG, \
    unsigned long long: ET_ULLONG, \
    float: ET_FLOAT, \
    double: ET_DOUBLE, \
    long double: ET_LDOUBLE, \
    char*: ET_CHAR_PTR, \
    const char*: ET_CCHAR_PTR, \
    int*: ET_INT_PTR, \
    const int*: ET_CINT_PTR, \
    void*: ET_VOID_PTR, \
    int (*)[4]: ET_INT_ARR4_PTR, \
    char (*)[6]: ET_CHAR_ARR6_PTR, \
    int (*)(int): ET_FN_PTR, \
    const void*: ET_CVOID_PTR, \
    default: ET_OTHER)

static int et_fn(int x)
{
    return x;
}

static long et_lfn(void)
{
    return 1;
}

static long long et_llfn(void)
{
    return 2;
}

static signed char et_scfn(void)
{
    return -1;
}

static float et_ffn(void)
{
    return 1.5f;
}

static const char* et_cpfn(void)
{
    return "x";
}

int et_fnptr_checks(int* out)
{
    int (*p_int)(int) = et_fn;
    int (*p_double)(double) = 0;
    int (*p_void)(void) = 0;
    int (*p_var)(int, ...) = 0;
    long (*p_long)(int) = 0;
    int n = 0;
    out[n++] = _Generic(p_int, int (*)(double): 1, int (*)(int): 2, default: 3);
    out[n++] = _Generic(p_int, int (*)(int): 2, int (*)(double): 1, default: 3);
    out[n++] = _Generic(p_double, int (*)(double): 4, int (*)(int): 2, default: 3);
    out[n++] = _Generic(p_double, int (*)(int): 2, int (*)(double): 4, default: 3);
    out[n++] = _Generic(et_fn, int (*)(double): 1, int (*)(int): 2, default: 3);
    out[n++] = _Generic(et_fn, int (*)(int): 2, int (*)(double): 1, default: 3);
    out[n++] = _Generic(&et_fn, int (*)(double): 1, int (*)(int): 2, default: 3);
    out[n++] = _Generic(p_void, int (*)(void): 5, int (*)(int): 2, default: 3);
    out[n++] = _Generic(p_void, int (*)(int): 2, int (*)(void): 5, default: 3);
    out[n++] = _Generic(p_var, int (*)(int, ...): 6, int (*)(int): 2, default: 7);
    out[n++] = _Generic(p_var, int (*)(int): 2, int (*)(int, ...): 6, default: 7);
    out[n++] = _Generic(p_long, int (*)(int): 2, long (*)(int): 8, default: 3);
    out[n++] = _Generic(p_long, long (*)(int): 8, int (*)(int): 2, default: 3);
    out[n++] = _Generic(et_lfn, long (*)(int): 9, long (*)(void): 10, default: 11);
    out[n++] = _Generic(et_lfn, long (*)(void): 10, long (*)(int): 9, default: 11);
    return n;
}

int et_tags(int* out)
{
    char c = 1;
    signed char sc = 1;
    unsigned char uc = 1;
    short s = 1;
    unsigned short us = 1;
    int i = 3;
    unsigned u = 1;
    long l = 1;
    unsigned long ul = 1;
    long long ll = 1;
    unsigned long long ull = 1;
    _Bool bo = 1;
    float f = 1.5f;
    double d = 1.5;
    long double ld = 1.5L;
    int arr[4] = { 1, 2, 3, 4 };
    const int ci = 1;
    const char* cp = "x";
    int* ip = &i;
    void* vp = &i;
    struct EtS s0 = { 1, 2.0, "abc", 3, 4 };
    struct EtS* ps = &s0;
    int (*fp)(int) = et_fn;
    int n = 0;
#define ET_REC(x) do { out[n++] = ET_TAG(x); } while (0)
    ET_REC(1);
    ET_REC(1u);
    ET_REC(1L);
    ET_REC(1UL);
    ET_REC(1LL);
    ET_REC(1ULL);
    ET_REC(0x80000000);
    ET_REC('a');
    ET_REC(-c);
    ET_REC(~uc);
    ET_REC(+s);
    ET_REC(!d);
    ET_REC(-bo);
    ET_REC(+bo);
    ET_REC(-ll);
    ET_REC(~ull);
    ET_REC(-f);
    ET_REC(-ld);
    ET_REC(bo);
    ET_REC(bo + 1);
    ET_REC(c);
    ET_REC(sc);
    ET_REC(uc);
    ET_REC(us);
    ET_REC(c + c);
    ET_REC(us + us);
    ET_REC(i + u);
    ET_REC(u + i);
    ET_REC(l + ul);
    ET_REC(ll + ul);
    ET_REC(u + ll);
    ET_REC(ull + ll);
    ET_REC(l + ll);
    ET_REC(i / u);
    ET_REC(f + i);
    ET_REC(d + f);
    ET_REC(ld + d);
    ET_REC(us >> u);
    ET_REC(i << l);
    ET_REC(ll << i);
    ET_REC(ull >> i);
    ET_REC(i < u);
    ET_REC(i && d);
    ET_REC(ip == ip);
    ET_REC(sizeof 1);
    ET_REC(sizeof arr);
    ET_REC(_Alignof(d));
    // The operator behind `sizeof (type)` is a binary one, though `(type)` alone would be a cast before a unary one.
    ET_REC(sizeof(int) + d);
    ET_REC(sizeof(int) * f);
    ET_REC(sizeof(int) - ld);
    ET_REC(sizeof(int) & 3);
    ET_REC(sizeof(int) + ip);
    ET_REC(sizeof(int) == 4);
    ET_REC(sizeof(int[2]) / sizeof(int) * d);
    ET_REC(_Alignof(int) * d);
    ET_REC((int) + d);
    ET_REC((int) * ip);
    ET_REC((long) - d);
    ET_REC(c ? i : l);
    ET_REC(c ? f : i);
    ET_REC(c ? u : i);
    ET_REC(c ? ip : 0);
    ET_REC(c ? 0 : ip);
    ET_REC(c ? ip : (void*)0);
    ET_REC(c ? (void*)0 : ip);
    ET_REC(c ? cp : 0);
    ET_REC(c ? &arr : 0);
    ET_REC(c ? (void*)vp : ip);
    ET_REC(c ? &ci : (void*)vp);
    ET_REC(c ? (void*)vp : &ci);
    ET_REC((i, d));
    ET_REC((arr, ip));
    ET_REC((i = d));
    ET_REC((d = i));
    ET_REC((ip = 0));
    ET_REC((i += d));
    ET_REC(&arr);
    ET_REC(*arr);
    ET_REC(*cp);
    ET_REC(&ci);
    ET_REC(&s0);
    ET_REC(&ps);
    ET_REC(&arr[0]);
    ET_REC(&s0.name);
    ET_REC(ip - ip);
    ET_REC(ip + 1);
    ET_REC(1 + ip);
    ET_REC(ip - i);
    ET_REC(et_fn(1));
    ET_REC(et_lfn());
    ET_REC(et_llfn());
    ET_REC(et_scfn());
    ET_REC(et_ffn());
    ET_REC(et_cpfn());
    ET_REC(fp(1));
    ET_REC(et_fn);
    ET_REC(&et_fn);
    ET_REC(et_lfn);
    ET_REC((long long)i);
    ET_REC((unsigned long)i);
    ET_REC((const int*)ip);
    ET_REC((int (*)[4])&arr);
    ET_REC((void*)0);
    ET_REC(vp);
    ET_REC((signed char)i);
    ET_REC((const int)ci);
    ET_REC((int)-i);
    ET_REC((int)+i);
    ET_REC((int)*ip);
    ET_REC((int)&i);
    ET_REC((int)~i);
    ET_REC((int)!i);
    ET_REC(s0.d);
    ET_REC(ps->d);
    ET_REC(s0.name);
    ET_REC(s0.ll);
    ET_REC(s0.sc);
    ET_REC(arr);
    ET_REC("abc");
    ET_REC(u"abc");
    ET_REC(L"abc");
    ET_REC("abc"[0]);
    ET_REC(((int[]){ 1, 2, 3 }));
#undef ET_REC
    return n;
}

int et_typeof_sizes(long* out)
{
    short arr[5] = { 1, 2, 3, 4, 5 };
    int i = 3;
    double d = 1.5;
    unsigned char uc = 200;
    signed char sc = -1;
    long long ll = 2;
    struct EtS s0 = { 1, 2.0, "abc", 3, 4 };
    struct EtS* ps = &s0;
    long n = 0;
    out[n++] = (long)sizeof(__typeof__(arr));
    out[n++] = (long)sizeof(__typeof__(arr[0]));
    out[n++] = (long)sizeof(__typeof__(*ps));
    out[n++] = (long)sizeof(__typeof__(&s0));
    out[n++] = (long)sizeof(__typeof__(s0.name));
    out[n++] = (long)sizeof(__typeof__(i ? i : d));
    out[n++] = (long)sizeof(__typeof__(et_scfn()));
    out[n++] = (long)sizeof(__typeof__(-uc));
    out[n++] = (long)sizeof(__typeof__(ps->d));
    out[n++] = (long)sizeof(__typeof__(i + d));
    out[n++] = (long)sizeof(__typeof__(sc));
    out[n++] = (long)sizeof(__typeof__(ll));
    out[n++] = (long)sizeof(__typeof__("abc"));
    out[n++] = (long)sizeof(__typeof__(u"abc"));
    out[n++] = (long)sizeof(__typeof__(L"abc"));
    out[n++] = (long)sizeof(__typeof__((int[]){ 1, 2, 3 }));
    out[n++] = (long)sizeof(__typeof__(&s0.name));
    out[n++] = (long)sizeof(__typeof__(&i));
    __typeof__(arr) arrcopy = { 1, 2, 3, 4, 5 };
    __typeof__(&s0) ps_copy = &s0;
    __typeof__(s0.name) name_copy = "xy";
    __typeof__(*ps) s_copy = s0;
    out[n++] = (long)sizeof arrcopy;
    out[n++] = (long)sizeof name_copy;
    out[n++] = (long)ps_copy->a;
    out[n++] = (long)s_copy.a;
    out[n++] = (long)name_copy[1];
    return (int)n;
}

#define et_max(a, b) ({ __typeof__(a) _a = (a); __typeof__(b) _b = (b); _a > _b ? _a : _b; })
#define et_swap(a, b) do { __typeof__(a) _t = (a); (a) = (b); (b) = _t; } while (0)

void et_behavior(long* longs, double* doubles)
{
    int i = 3;
    double d = 1.5;
    short arr[5] = { 1, 2, 3, 4, 5 };
    struct EtS s0 = { 1, 2.0, "abc", 3, 4 };
    struct EtS* ps = &s0;
    struct EtS two[2] = { { 1, 1.0, "a", 1, 1 }, { 2, 2.0, "b", 2, 2 } };
    __typeof__(sizeof(int) * d) scaled = sizeof(int) * d / 4;
    longs[0] = et_max(arr[1], arr[3]);
    doubles[0] = et_max(ps->d, 0.5);
    doubles[1] = et_max(ps->d, i + d);
    et_swap(two[0], two[1]);
    longs[1] = two[0].a;
    longs[2] = two[1].a;
    et_swap(*ps, two[0]);
    longs[3] = s0.a;
    longs[4] = two[0].a;
    doubles[2] = scaled;
    doubles[3] = et_max(sizeof(int) + 0.25, 1);
}
