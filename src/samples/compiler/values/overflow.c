// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// __builtin_add_overflow, __builtin_sub_overflow and __builtin_mul_overflow (#5638) for each pair of integer types of up to 64 bits
// and each type of the result, with the edges of each type as operands (overflow_main.c). A call stands alone, deep in an expression with
// operands that wait, as a condition, and with an operand that is a bit-field, volatile, _Bool or a constant.
typedef signed char SC;
typedef unsigned char UC;
typedef unsigned short US;
typedef unsigned int UI;
typedef unsigned long UL;

#define ONE(name, A, B, T)                                                                                    \
    static unsigned long name##_##A##_##B##_##T(long x, long y)                                               \
    {                                                                                                         \
        A a = (A)x;                                                                                           \
        volatile B b = (B)y;                                                                                  \
        struct { char pad; T t; char after; } s = { 1, 0, 2 };                                                \
        unsigned long h = __builtin_##name##_overflow(a, b, &s.t);                                            \
        h = h * 31 + (unsigned long)s.t;                                                                      \
        T u;                                                                                                  \
        h = h * 31 + (h ^ (3 - (h + 5 * (a + (unsigned long)__builtin_##name##_overflow(b, a, &u) + h))));    \
        h = h * 31 + (unsigned long)u;                                                                        \
        if (__builtin_##name##_overflow(a, 3, &u) || !__builtin_##name##_overflow((A)5, b, &s.t)) h += 7;     \
        return h * 31 + (unsigned long)u * 3 + (unsigned long)s.t + (unsigned long)(s.pad + s.after);         \
    }
#define RESULTS(X, A, B) X(A, B, SC) X(A, B, UC) X(A, B, short) X(A, B, US) X(A, B, int) X(A, B, UI) X(A, B, long) X(A, B, UL)

#define DEFINE(A, B, T) ONE(add, A, B, T) ONE(sub, A, B, T) ONE(mul, A, B, T)
RESULTS(DEFINE, UC, SC)
RESULTS(DEFINE, UC, US)
RESULTS(DEFINE, UC, int)
RESULTS(DEFINE, UC, UI)
RESULTS(DEFINE, UC, long)
RESULTS(DEFINE, UC, UL)
extern int overflow_types[]; // a declaration between the parts, since one expansion can't hold them all
RESULTS(DEFINE, short, SC)
RESULTS(DEFINE, short, US)
RESULTS(DEFINE, short, int)
RESULTS(DEFINE, short, UI)
RESULTS(DEFINE, short, long)
RESULTS(DEFINE, short, UL)
extern int overflow_types[];
RESULTS(DEFINE, int, SC)
RESULTS(DEFINE, int, US)
RESULTS(DEFINE, int, int)
RESULTS(DEFINE, int, UI)
RESULTS(DEFINE, int, long)
RESULTS(DEFINE, int, UL)
extern int overflow_types[];
RESULTS(DEFINE, UI, SC)
RESULTS(DEFINE, UI, US)
RESULTS(DEFINE, UI, int)
RESULTS(DEFINE, UI, UI)
RESULTS(DEFINE, UI, long)
RESULTS(DEFINE, UI, UL)
extern int overflow_types[];
RESULTS(DEFINE, long, SC)
RESULTS(DEFINE, long, US)
RESULTS(DEFINE, long, int)
RESULTS(DEFINE, long, UI)
RESULTS(DEFINE, long, long)
RESULTS(DEFINE, long, UL)
extern int overflow_types[];
RESULTS(DEFINE, UL, SC)
RESULTS(DEFINE, UL, US)
RESULTS(DEFINE, UL, int)
RESULTS(DEFINE, UL, UI)
RESULTS(DEFINE, UL, long)
RESULTS(DEFINE, UL, UL)

typedef unsigned long Function(long x, long y);
#define NAMES(A, B, T) add_##A##_##B##_##T, sub_##A##_##B##_##T, mul_##A##_##B##_##T,
Function* const overflow_functions[] = {
    RESULTS(NAMES, UC, SC)
    RESULTS(NAMES, UC, US)
    RESULTS(NAMES, UC, int)
    RESULTS(NAMES, UC, UI)
    RESULTS(NAMES, UC, long)
    RESULTS(NAMES, UC, UL)
    RESULTS(NAMES, short, SC)
    RESULTS(NAMES, short, US)
    RESULTS(NAMES, short, int)
    RESULTS(NAMES, short, UI)
    RESULTS(NAMES, short, long)
    RESULTS(NAMES, short, UL)
    RESULTS(NAMES, int, SC)
    RESULTS(NAMES, int, US)
    RESULTS(NAMES, int, int)
    RESULTS(NAMES, int, UI)
    RESULTS(NAMES, int, long)
    RESULTS(NAMES, int, UL)
    RESULTS(NAMES, UI, SC)
    RESULTS(NAMES, UI, US)
    RESULTS(NAMES, UI, int)
    RESULTS(NAMES, UI, UI)
    RESULTS(NAMES, UI, long)
    RESULTS(NAMES, UI, UL)
    RESULTS(NAMES, long, SC)
    RESULTS(NAMES, long, US)
    RESULTS(NAMES, long, int)
    RESULTS(NAMES, long, UI)
    RESULTS(NAMES, long, long)
    RESULTS(NAMES, long, UL)
    RESULTS(NAMES, UL, SC)
    RESULTS(NAMES, UL, US)
    RESULTS(NAMES, UL, int)
    RESULTS(NAMES, UL, UI)
    RESULTS(NAMES, UL, long)
    RESULTS(NAMES, UL, UL)
};
const int overflow_count = (int)(sizeof(overflow_functions) / sizeof(overflow_functions[0]));

struct bits
{
    int a : 7;
    unsigned b : 20;
    _Bool c;
};

static int overflow_calls;

static int* overflow_place(int* p)
{
    overflow_calls += 1;
    return p;
}

// Each argument is evaluated once, whatever the result is.
int overflow_once(struct bits* s, int* array)
{
    int i = 0;
    const int r = __builtin_mul_overflow(s->a, s->b, overflow_place(array + i++)) + 2 * __builtin_add_overflow(s->c, array[2], &array[1]);
    return r + 4 * i + 100 * overflow_calls;
}

// Each store to a volatile object stays: overflow_main.c counts them in a page that it protects.
int overflow_volatile(int a, volatile int* p)
{
    __builtin_add_overflow(a, 1, p);
    __builtin_add_overflow(a, 1, p);
    return __builtin_mul_overflow(a, 1000000, p);
}

int overflow_volatile_local(int a)
{
    volatile short s = 0;
    const int first = __builtin_sub_overflow(a, 40000, &s);
    const int kept = s;
    const int second = __builtin_sub_overflow(a, 1, &s);
    return first * 4 + second * 2 + (kept ^ s);
}

// The third argument may declare objects of its own: its type is read a second time, for its qualifiers, and makes no second object.
int overflow_braces(int a, int* p)
{
    int r = __builtin_add_overflow(a, 1, &(int){ 5 }) + __builtin_add_overflow(a, 40000, (short[3]){ 1, 2 } + 1) * 2;
    for (int i = 0; i < 3; i += 1)
    {
        r = r * 10 + __builtin_mul_overflow(a, 3 + i, ({
            static int calls = 7;
            struct pair { int* at; int n; } t = { p, 1 };
            for (int k = 0; k < 4; k += 1)
            {
                if (k == i) goto out;
                t.n += k;
            }
        out:
            calls += t.n;
            p[4] = calls;
            t.at + i;
        }));
    }
    return r;
}

int overflow_types[] = {
    sizeof(__builtin_add_overflow(1, 2, (int*)0)),
    _Generic(__builtin_mul_overflow(1L, 2u, (long*)0), _Bool: 5, default: 6),
    sizeof(__builtin_sub_overflow((__int128)1, 2, (unsigned __int128*)0)),
};


// #6475: test the full mathematical result, not only its low 128 bits. The inputs are deliberately
// volatile and the destination ranges include signed, unsigned, wide and narrow integers.
int overflow_wide(void)
{
    typedef __int128 I;
    typedef unsigned __int128 U;
    int fails = 0;
#define BUSTER_TEST_OVERFLOW(OP, A, B, T, VAL, OVER) do { T tmp; int ov = __builtin_##OP##_overflow(A, B, &tmp); fails += !(ov == (OVER) && tmp == (T)(VAL)); } while (0)
    volatile U m = ~(U)0;
    volatile I n = (I)((U)1 << 127);
    volatile I p = (I)(((U)1 << 127) - 1);
    volatile I neg = -1;
    volatile U two = 2;
    BUSTER_TEST_OVERFLOW(add,m,1,U,0,1);
    BUSTER_TEST_OVERFLOW(add,m,neg,U,m-1,0);
    BUSTER_TEST_OVERFLOW(add,m,neg,I,m-1,1);
    BUSTER_TEST_OVERFLOW(add,p,1,I,n,1);
    BUSTER_TEST_OVERFLOW(add,n,neg,I,p,1);
    BUSTER_TEST_OVERFLOW(sub,0,m,U,1,1);
    BUSTER_TEST_OVERFLOW(sub,0,n,I,n,1);
    BUSTER_TEST_OVERFLOW(sub,n,neg,I,n+1,0);
    BUSTER_TEST_OVERFLOW(mul,m,m,U,1,1);
    BUSTER_TEST_OVERFLOW(mul,m,m,I,1,1);
    BUSTER_TEST_OVERFLOW(mul,m,neg,I,1,1);
    BUSTER_TEST_OVERFLOW(mul,n,neg,I,n,1);
    BUSTER_TEST_OVERFLOW(mul,n,1,I,n,0);
    BUSTER_TEST_OVERFLOW(mul,n,0,I,0,0);
    BUSTER_TEST_OVERFLOW(mul,n,two,U,0,1);
    BUSTER_TEST_OVERFLOW(mul,n,two,I,0,1);
    BUSTER_TEST_OVERFLOW(mul,p,neg,I,-p,0);
    BUSTER_TEST_OVERFLOW(mul,(unsigned long)-1,(unsigned long)-1,U,((U)(unsigned long)-1)*((U)(unsigned long)-1),0);
    BUSTER_TEST_OVERFLOW(mul,(unsigned long)-1,(unsigned long)-1,I,((U)(unsigned long)-1)*((U)(unsigned long)-1),1);
    BUSTER_TEST_OVERFLOW(add,n,p,long,-1,0);
    BUSTER_TEST_OVERFLOW(add,m,1,unsigned long,0,1);
    BUSTER_TEST_OVERFLOW(sub,n,n,signed char,0,0);
    BUSTER_TEST_OVERFLOW(sub,m,0,signed char,-1,1);
    // Two explicit destination halves and only one evaluation of either operand and pointer.
    I out[2] = { 0, 7 };
    I values[2] = { n, p };
    int i = 0;
    int j = 0;
    int k = 0;
    const int ov = __builtin_add_overflow(values[i++], values[1 + j++], &out[k++]);
    fails += !(ov == 0 && out[0] == -1 && out[1] == 7 && i == 1 && j == 1 && k == 1);
    volatile U v = 0;
    const int vov = __builtin_mul_overflow(m, m, &v);
    fails += !(vov == 1 && v == 1);
#undef BUSTER_TEST_OVERFLOW
    return fails;
}
