// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// GNU C's cast of a value to a union (#6241): the union's member of the value's type has it. Every kind of member, and every
// place where such a cast can stand: returned, passed, assigned, an initializer, an element, a member, an operand and unused.
int printf(const char*, ...);

typedef struct
{
    int a;
    int b;
} S;
typedef int V4 __attribute__((vector_size(16)));
typedef int V8 __attribute__((vector_size(32)));
typedef enum
{
    E0,
    E1,
    E2,
} E;
typedef union U
{
    int a;
    float f;
    char c;
    double d;
    char* p;
    unsigned long long q;
    short h;
    _Bool b;
    long double ld;
    __int128 w;
    S s;
    V4 v;
    _Complex double z;
    int (*fn)(int);
    E* e;
} U;
union Bits
{
    int field : 5;
    unsigned u;
};
union Word
{
    int i;
};
union Big
{
    V8 v;
    char text[100];
    const int n;
};
union Lazy
{
    int : 4;
    float g;
};
struct H
{
    int k;
    U u;
    int e;
};

static int calls;

__attribute__((noinline)) static int uc_next(int x)
{
    calls += 1;
    return x + calls;
}

__attribute__((noinline)) static int uc_take(int k, U u, int j)
{
    return k * 100 + u.a * 10 + j;
}

__attribute__((noinline)) static int uc_take_word(union Word w)
{
    return w.i;
}

__attribute__((noinline)) static int uc_take_big(union Big b, int i)
{
    return b.v[i];
}

__attribute__((noinline)) static U uc_return(int x)
{
    return (U)x;
}

__attribute__((noinline)) static union Word uc_return_word(int x)
{
    return (union Word)x;
}

__attribute__((noinline)) static union Big uc_return_big(V8 v)
{
    return (union Big)v;
}

__attribute__((noinline)) static int uc_member(int x)
{
    return ((union U)x).a;
}

__attribute__((noinline)) static double uc_mix(int a, double d, float f, U* to)
{
    *to = (U)d;
    U t = (U)f;
    return ((U)(a + 1)).a + to->d + t.f;
}

// Values that wait in registers while the cast makes its object, and calls among them.
__attribute__((noinline)) static long uc_live(long a, long b, int c, int d)
{
    return a * b + (a - ((U)(c * d)).a) * (b + ((U)uc_next(c)).a) - (long)((U)(unsigned long long)(a ^ b)).q * ((U)(d + 1)).a;
}

__attribute__((noinline)) static void uc_places(int x)
{
    U u, first = (U)x;
    U array[2] = { (U)x, (U)2.5 };
    struct H h = { 1, (U)(x + 1), 3 }, named = { .u = (U)'a', .e = 4 };
    printf("%d %d %d %f\n", uc_member(x), first.a, array[0].a, array[1].d);
    printf("%d %d %d %d %d\n", h.k, h.u.a, h.e, named.u.a, named.e);
    u = (union U)(x + 1);
    printf("%d\n", u.a);
    u = uc_return(9);
    printf("%d %d %d\n", u.a, uc_return_word(11).i, uc_take_word((union Word)(x * 2)));
    printf("%d\n", uc_take(1, (union U)x, 2));
    printf("%d\n", uc_take(x, (U)uc_next(3), x + 1));
    U* to = &first;
    to[0] = (U)uc_next(20);
    printf("%d\n", to->a);
    u = first = (U)77;
    printf("%d %d\n", u.a, first.a);
    u = x != 6 ? (U)1 : (U)2;
    printf("%d\n", u.a);
    u = (x++, (U)x);
    printf("%d\n", u.a);
    u = (U)(U)x;
    printf("%d %d %d\n", u.a, (int)sizeof((U)uc_next(1)), _Generic((U)uc_next(1), U: 1, default: 2));
    U again = ((U)x);
    printf("%d\n", again.a + ((U)x).a * 2 + -((U)x++).a);
    printf("%d\n", x);
    (U)x;
    (void)(U)uc_next(1);
    printf("%d\n", calls);
    U value = ({ (U)x; });
    printf("%d %f\n", value.a, uc_mix(1, 2.0, 3.0f, &u));
    int sum = 0;
    for (int i = 0; i < 4; i += 1)
    {
        U t = (U)(i * i);
        sum = sum * 10 + t.a + (((U)i).a && ((U)(i - 1)).a);
    }
    printf("%d\n", sum);
}

__attribute__((noinline)) static void uc_members(void)
{
    float f = 1.5f;
    double d = 2.25;
    char c = -5;
    volatile short h = -300;
    const _Bool b = 1;
    unsigned long long q = ~0ull;
    long double ld = 3.5L;
    __int128 w = ((__int128)5 << 64) + 7;
    S s = { 3, 4 };
    V4 v = { 1, 2, 3, 4 };
    _Complex double z = 1.0 + 2.0i;
    E e[2] = { E1, E2 };
    printf("%f %f %d %d %d %llx %Lf\n", ((U)f).f, ((U)d).d, ((U)c).c, ((U)h).h, ((U)b).b, ((U)q).q, ((U)ld).ld);
    printf("%d %d\n", (int)(((U)w).w >> 64), (int)((U)w).w);
    printf("%d %d %d %d\n", ((U)s).s.a, ((U)s).s.b, ((U)v).v[2], ((U)v).v[3]);
    printf("%f %f\n", __real__((U)z).z, __imag__((U)z).z);
    printf("%s %s\n", ((U) "text").p, ((U)(char*)"more").p);
    printf("%d %d %d\n", ((U)uc_next).fn(1) > 0, ((U)&uc_next).fn(1) > 0, ((U)e).e[1]);
    printf("%d %d %f\n", ((union Bits)3).field, (int)((union Bits)7u).u, ((union Lazy)f).g);
    V8 v8 = { 1, 2, 3, 4, 5, 6, 7, 8 };
    union Big big = uc_return_big(v8);
    printf("%d %d %d %d\n", big.v[7], uc_take_big((union Big)v8, 6), ((union Big)5).n, ((union Big)v8).v[3]);
    union UL
    {
        long l;
        int p[2];
    };
    union UL ua[4] = { (union UL)5L, (union UL)6L, ((union UL)7L), (union UL)0x200000008L };
    printf("%ld %ld %ld %d %d\n", ua[0].l, ua[1].l, ua[2].l, ua[3].p[0], ua[3].p[1]);
}

// Static and constant-expression casts to a union (#6699): file scope, unsized arrays, structs, TLS, static locals,
// pointers, strings, compound literals, nested/self casts, and active-member reads.
static int uc_st_target = 42;
static const int uc_st_ctarget = 99;
typedef union UcOuter
{
    U inner;
    long raw;
} UcOuter;
static U uc_st_one[] = { (U)3, (U)2.5, (U)"hello", (U)uc_next, (U)(S){ 11, 22 }, (U)(V4){ 1, 2, 3, 4 }, (U)(1.5 + 2.5i), (U)((__int128)5 << 64 | 9), (U)3.5L };
static const U uc_st_two = (U)5.5f;
static U uc_st_copy = (U)uc_st_two;
static UcOuter uc_st_nested = (UcOuter)(U)77;
static struct H uc_st_wrap = { 10, (U)20, 30 };
static struct H* uc_st_clit = &(struct H){ 5, (U)88, 6 };
static _Thread_local U uc_st_tls = (U)23;
static union Bits uc_st_bf = (union Bits)5;
static union Word uc_st_word = (union Word)61;
typedef union UcPtr
{
    const int* cp;
    int* p;
} UcPtr;
static UcPtr uc_st_ptrs[2] = { (UcPtr)&uc_st_ctarget, (UcPtr)&uc_st_target };
enum
{
    UC_ST_ENUM = ((U)6).a,
};
static int uc_st_arr[((U)4).a] = { 1, 2, 3, 4 };
_Static_assert(((U)9).a == 9, "active member of union cast in _Static_assert");

// Large aggregate copy (>64 union members) preserving all active-member notes across wf_ce_drop_literals_cold (#6699).
typedef struct UcMany
{
    U u[80];
} UcMany;
#define UC_M8(k) (U)((k) + 0), (U)((k) + 1), (U)((k) + 2), (U)((k) + 3), (U)((k) + 4), (U)((k) + 5), (U)((k) + 6), (U)((k) + 7)
static const UcMany uc_st_many = (const UcMany){ {
    UC_M8(10), UC_M8(18), UC_M8(26), UC_M8(34), UC_M8(42),
    UC_M8(50), UC_M8(58), UC_M8(66), UC_M8(74), UC_M8(82),
} };
static const int uc_st_many_reads[4] = {
    uc_st_many.u[0].a,
    uc_st_many.u[63].a,
    uc_st_many.u[64].a,
    uc_st_many.u[79].a,
};
static const U uc_st_after_many = (U)123;
static const int uc_st_after_read = uc_st_after_many.a;

static void uc_static(void)
{
    static U loc[] = { (U)13, (U)1.25f, (U)"local" };
    const double* const zp = (const double*)&uc_st_one[6].z;
    printf("st %zu %d %f %s %d %d %d %d %d %f %f %d %d %Lf\n",
           sizeof(uc_st_one) / sizeof(uc_st_one[0]), uc_st_one[0].a, uc_st_one[1].d, uc_st_one[2].p,
           uc_st_one[3].fn == uc_next, uc_st_one[4].s.a, uc_st_one[4].s.b, uc_st_one[5].v[0], uc_st_one[5].v[3],
           zp[0], zp[1], (int)(uc_st_one[7].w >> 64), (int)uc_st_one[7].w, uc_st_one[8].ld);
    printf("st2 %f %f %d %d %d %d %d %d %d %d %d %d %d %d %d %d %f %s\n",
           uc_st_two.f, uc_st_copy.f, uc_st_nested.inner.a, uc_st_wrap.k, uc_st_wrap.u.a, uc_st_wrap.e,
           uc_st_clit->k, uc_st_clit->u.a, uc_st_clit->e, uc_st_tls.a, uc_st_bf.field, uc_st_word.i,
           *uc_st_ptrs[0].cp, *uc_st_ptrs[1].p, UC_ST_ENUM, uc_st_arr[3], loc[1].f, loc[2].p);
    printf("st3 %d %d %d %d %d %d %d\n",
           uc_st_many_reads[0], uc_st_many_reads[1], uc_st_many_reads[2], uc_st_many_reads[3],
           uc_st_many.u[64].a, uc_st_many.u[79].a, uc_st_after_read);
}

void uc_run(void)
{
    uc_places(6);
    uc_members();
    uc_static();
    printf("%ld\n", uc_live(12345, 678, 9, 10));
}
