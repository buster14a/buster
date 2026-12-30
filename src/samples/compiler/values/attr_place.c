// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// An attribute behind a declarator's `*`, in its parentheses or in front of a later declarator (GNU C, #6176) is that declarator's own:
// each object, member and typedef has the size and the alignment that clang gives it, and its neighbours have theirs. The values suite
// compares them with clang's.
#define ALIGNED(n) __attribute__((aligned(n)))
#define UNUSED __attribute__((unused))
#define EACH(x) emit(#x, (int)sizeof(x), (int)_Alignof(x))
#define PLACED(x) emit(#x " in memory", (int)sizeof(x), (int)((unsigned long)&(x) % _Alignof(x)))

typedef void (*ApEmit)(const char* name, int size, int align);

struct ApFirst
{
    int a;
    void* ALIGNED(16) p;
};
void* ALIGNED(16) ap_g;
struct ApSecond
{
    int a, ALIGNED(16) b;
};

// Every declarator of one struct, with neighbours that show an alignment which leaks.
struct ApMembers
{
    char c0;
    int* ALIGNED(16) const a1;
    int* const ALIGNED(16) a2;
    int* ALIGNED(16)* a3;
    int *ALIGNED(16) a4, a5;
    int a6, ALIGNED(16) * a7, a8;
    int (*ALIGNED(16) a9)(void), a10;
    int (ALIGNED(16) * a11)[2], a12;
    int (ALIGNED(16) a13), a14;
    int *ALIGNED(16) (*a15)(void), *ALIGNED(16) a16[2];
    char a17, __attribute__((packed)) * a18, a19;
    int a20, UNUSED a21 : 3, *UNUSED a22;
    struct
    {
        int in;
    } * ALIGNED(32) a23, ALIGNED(32) a24, a25;
} ap_m;

int *ALIGNED(32) ap_1, ap_2;
int *ALIGNED(16) ap_3 ALIGNED(32), *ap_4, ALIGNED(64) ap_5, ap_6;
static int *ALIGNED(32) ap_7 = 0, ap_8 = 0;
int *ALIGNED(32) ap_9(void), ap_10, *ALIGNED(16) (*ap_11)(int);
extern int ap_12, *ALIGNED(16) ap_13;
_Thread_local int *ALIGNED(32) ap_14, ap_15;
int (*ALIGNED(32) ap_16)[2], ap_17;
typedef int *ALIGNED(32) ApT1, ApT2, ALIGNED(16) ApT3, (*UNUSED ApT4)(void);
ApT1 ap_18;
ApT2 ap_19;
ApT3 ap_20;

static int ap_params(int* UNUSED a, int UNUSED b, int* UNUSED const* c, int (*UNUSED d)(void))
{
    return *a + b + **c + (d != 0);
}

static int ap_old(a, b)
    int* UNUSED a;
    int UNUSED* b;
{
    return *a + *b;
}

static void ap_files(ApEmit emit)
{
    EACH(struct ApFirst), EACH(ap_g), EACH(struct ApSecond), EACH(struct ApMembers);
    EACH(ap_m.a1), EACH(ap_m.a2), EACH(ap_m.a3), EACH(ap_m.a4), EACH(ap_m.a5), EACH(ap_m.a6), EACH(ap_m.a7), EACH(ap_m.a8), EACH(ap_m.a9), EACH(ap_m.a10);
    EACH(ap_m.a11), EACH(ap_m.a12), EACH(ap_m.a13), EACH(ap_m.a14), EACH(ap_m.a15), EACH(ap_m.a16), EACH(ap_m.a17), EACH(ap_m.a18), EACH(ap_m.a19), EACH(ap_m.a20);
    EACH(ap_m.a22), EACH(ap_m.a23), EACH(ap_m.a24), EACH(ap_m.a25);
    EACH(ap_1), EACH(ap_2), EACH(ap_3), EACH(ap_4), EACH(ap_5), EACH(ap_6), EACH(ap_7), EACH(ap_8), EACH(ap_10), EACH(ap_11), EACH(ap_12), EACH(ap_13);
    EACH(ap_14), EACH(ap_15), EACH(ap_16), EACH(ap_17), EACH(ap_18), EACH(ap_19), EACH(ap_20), EACH(ApT4);
    PLACED(ap_g), PLACED(ap_1), PLACED(ap_3), PLACED(ap_5), PLACED(ap_7), PLACED(ap_14), PLACED(ap_16), PLACED(ap_m.a9), PLACED(ap_m.a24);
}

// buster-opt leaves these to -O0's code.
static void ap_variable(ApEmit emit, int n)
{
    int r[n], ALIGNED(32) s[n], *UNUSED t[n];
    EACH(r), EACH(s), EACH(t), PLACED(s);
}

static int ap_locals(ApEmit emit, int n)
{
    int x = 5, UNUSED y = x, *UNUSED z = &y;
    int *ALIGNED(32) a, b, ALIGNED(16) c, *const ALIGNED(32) d = 0;
    static int *ALIGNED(32) e, f;
    static int g = 1, ALIGNED(64) h = 2;
    extern int ap_12, *ALIGNED(32) ap_13;
    int(ALIGNED(16) i), (ALIGNED(16) * j)(void), (ALIGNED(32) k[2]) = { 1, 2 };
    int *ALIGNED(32) (*l)[2], *ALIGNED(32) m[2], o;
    typedef int *ALIGNED(32) T1, T2, ALIGNED(16) T3;
    T1 u;
    T2 v;
    T3 w;
    EACH(a), EACH(b), EACH(c), EACH(d), EACH(e), EACH(f), EACH(g), EACH(h), EACH(ap_12), EACH(ap_13), EACH(i), EACH(j), EACH(k), EACH(l), EACH(m), EACH(o);
    EACH(u), EACH(v), EACH(w);
    PLACED(a), PLACED(c), PLACED(d), PLACED(e), PLACED(h), PLACED(i), PLACED(k), PLACED(m), PLACED(u);
    int sum = *z + g + h + k[1];
    for (int q = 0, UNUSED limit = n, *UNUSED p = &limit; q < *p; q += 1)
    {
        sum += q;
    }
    sum += ({ int in = 3, UNUSED in2 = 4, *UNUSED in3 = &in2; in + *in3; });
    sum += (int)sizeof(({ int in = 3, *UNUSED in3 = &in; in3; }));
    sum += (int)sizeof(int* UNUSED*) + *(int* UNUSED)&y;
    return sum;
}

int ap_12;
int* ap_13;

void ap_run(ApEmit emit)
{
    int one = 1;
    int* p = &one;
    ap_files(emit);
    ap_variable(emit, 3);
    emit("sum", ap_locals(emit, 3), 0);
    emit("params", ap_params(&one, 2, &p, 0), ap_old(&one, &one));
}
