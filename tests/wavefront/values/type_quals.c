// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

// The qualifiers at every level of a pointer, and `char` against `signed char` and `long` against `long long` behind one
// (#5959), wherever a type comes from: declarations at every scope, parameters, members, typedefs and expressions.

#define TQ_NAME(e) \
    _Generic((e), \
        int*: "int*", \
        const int*: "const int*", \
        volatile int*: "volatile int*", \
        const volatile int*: "const volatile int*", \
        int**: "int**", \
        const int**: "const int**", \
        volatile int**: "volatile int**", \
        int* const*: "int* const*", \
        int* volatile*: "int* volatile*", \
        const int* const*: "const int* const*", \
        const int* const volatile*: "const int* const volatile*", \
        const int***: "const int***", \
        int* const**: "int* const**", \
        const int* const* volatile*: "const int* const* volatile*", \
        const int* const* volatile* const*: "const int* const* volatile* const*", \
        int (*)[3]: "int (*)[3]", \
        const int (*)[3]: "const int (*)[3]", \
        volatile int (*)[3]: "volatile int (*)[3]", \
        const volatile int (*)[3]: "const volatile int (*)[3]", \
        int (**)[3]: "int (**)[3]", \
        const int (**)[3]: "const int (**)[3]", \
        int (*const*)[3]: "int (*const*)[3]", \
        char*: "char*", \
        const char*: "const char*", \
        signed char*: "signed char*", \
        unsigned char*: "unsigned char*", \
        char**: "char**", \
        signed char**: "signed char**", \
        signed char (*)[2]: "signed char (*)[2]", \
        char (*)[2]: "char (*)[2]", \
        long*: "long*", \
        long long*: "long long*", \
        const long long**: "const long long**", \
        void*: "void*", \
        const void*: "const void*", \
        void**: "void**", \
        const void**: "const void**", \
        struct tq_s*: "struct tq_s*", \
        const struct tq_s*: "const struct tq_s*", \
        volatile struct tq_s*: "volatile struct tq_s*", \
        default: "other")
#define TQ(e) *out++ = TQ_NAME(e)

struct tq_s;

// File scope: read by phrase, by the ordinary path and as a list.
extern volatile int tq_v;
extern const int* tq_p;
extern const int* const tq_q;
extern const int* const* volatile* const tq_deep;
extern signed char tq_sc[2];
extern char tq_c[2];
extern long long tq_ll;
extern const long long* tq_llp;
extern void* tq_void;
extern const void** tq_cvoid;
extern volatile struct tq_s* tq_sp;
int tq_plain, *volatile tq_vp, *const *tq_cpp;
volatile int tq_va[2][3];
const int tq_ca[3] = { 1, 2, 3 };
const int (*tq_pa)[3] = &tq_ca;
int (*const tq_pc)[3] = 0;
volatile int (*volatile tq_pv)[3];
const int (**tq_ppa)[3] = &tq_pa;

const char** tq_file(const char** out)
{
    TQ(&tq_v);
    TQ(tq_p);
    TQ(&tq_p);
    TQ(&tq_q);
    TQ(tq_deep);
    TQ(&tq_deep);
    TQ(*tq_deep);
    TQ(**tq_deep);
    TQ(tq_sc);
    TQ(&tq_sc);
    TQ(tq_c);
    TQ(&tq_c);
    TQ(&tq_ll);
    TQ(&tq_llp);
    TQ(&tq_void);
    TQ(*&tq_void);
    TQ(tq_cvoid);
    TQ(*tq_cvoid);
    TQ(tq_sp);
    TQ(&tq_plain);
    TQ(&tq_vp);
    TQ(&tq_cpp);
    TQ(*tq_cpp);
    TQ(tq_va);
    TQ(*tq_va);
    TQ(&tq_va[1]);
    TQ(tq_ca);
    TQ(&tq_ca);
    TQ(tq_pa);
    TQ(*tq_pa);
    TQ(tq_pc);
    TQ(&tq_pc);
    TQ(tq_pv);
    TQ(tq_ppa);
    TQ(*tq_ppa);
    TQ(**tq_ppa);
    return out;
}

// Typedefs, whose qualifiers join the declaration's.
typedef const int tq_ci;
typedef tq_ci* tq_pci;
typedef volatile int tq_va3[3];
typedef signed char tq_schar;
typedef tq_schar tq_sc2[2];
typedef const int* tq_fn(void);
tq_pci const* tq_tpp;
volatile tq_ci* tq_tcv;
static tq_va3 tq_tva;
static tq_sc2 tq_tsc;
static const tq_va3* tq_tcva;

// Functions: what they return, through a pointer and out of an array too.
const int* tq_ret(void);
volatile int* tq_vret(int a, ...);
tq_fn tq_ret2;
const int (*tq_ret_array(void))[3];
const int* (*tq_ret_fn(void))(void);
static tq_fn* tq_pf = tq_ret;
static const int* (*const tq_pf2)(void) = tq_ret;
static const int* (**tq_ppf)(void) = &tq_pf;
static const int* (*tq_apf[2])(void) = { tq_ret, tq_ret };

const char** tq_calls(const char** out)
{
    TQ(tq_tpp);
    TQ(*tq_tpp);
    TQ(tq_tcv);
    TQ(tq_tva);
    TQ(&tq_tva);
    TQ(tq_tcva);
    TQ(tq_tsc);
    TQ(&tq_tsc);
    TQ(tq_ret());
    TQ(tq_ret2());
    TQ((&tq_ret)());
    TQ(tq_vret(1));
    TQ(tq_ret_array());
    TQ(*tq_ret_array());
    TQ(tq_ret_fn()());
    TQ(tq_pf());
    TQ((*tq_pf)());
    TQ(tq_pf2());
    TQ((*tq_ppf)());
    TQ((**tq_ppf)());
    TQ(tq_apf[1]());
    return out;
}

// Members take the object's qualifiers as well.
struct tq_m
{
    const int* a;
    volatile int (*b)[3];
    const int* (*f)(void);
    int* const* d;
    const int e[3];
    signed char s[2];
    struct
    {
        volatile int* z;
    };
    int (*const h)[3];
    int i;
};
static struct tq_m tq_mo;
static const struct tq_m tq_mc;
static volatile struct tq_m tq_mv;
static const struct tq_m* tq_mp = &tq_mo;

const char** tq_members(const char** out)
{
    TQ(tq_mo.a);
    TQ(&tq_mo.a);
    TQ(tq_mo.b);
    TQ(tq_mo.f == 0 ? tq_p : tq_mo.f());
    TQ(tq_mo.d);
    TQ(*tq_mo.d);
    TQ(tq_mo.e);
    TQ(&tq_mo.e);
    TQ(tq_mo.s);
    TQ(tq_mo.z);
    TQ(&tq_mo.h);
    TQ(&tq_mo.i);
    TQ(&tq_mc.a);
    TQ(&tq_mc.i);
    TQ(&tq_mv.i);
    TQ(tq_mv.e);
    TQ(&tq_mp->i);
    TQ(&(*tq_mp).a);
    return out;
}

// Parameters, adjusted ones included. A scope that ends gives a name its outer type back.
static const char** tq_params(const char** out, const int* a, const int b[3], const int c[][3], tq_fn f, tq_fn* g, const int* h(void),
                              int* const* d, tq_sc2 e, int (*const n)[3], const int, volatile int v, tq_ci ci, const int* tq_vp)
{
    TQ(a);
    TQ(&a);
    TQ(b);
    TQ(c);
    TQ(f());
    TQ(g());
    TQ(h());
    TQ(d);
    TQ(*d);
    TQ(e);
    TQ(n);
    TQ(&n);
    TQ(&v);
    TQ(&ci);
    TQ(tq_vp);
    {
        volatile int* tq_vp = 0;
        TQ(tq_vp);
        for (int* const tq_vp = 0; tq_vp == 0;)
        {
            TQ(&tq_vp);
            break;
        }
        TQ(tq_vp);
        {
            typedef const int* a;
            a z = 0;
            TQ(z);
            static const int* const v = 0;
            TQ(&v);
            extern volatile int tq_v;
            TQ(&tq_v);
        }
        TQ(a);
    }
    TQ(tq_vp);
    return out;
}

static int tq_old(p, q, r)
const int* p;
volatile int *q, r;
{
    return _Generic(p, const int*: 1, default: 0) + _Generic(q, volatile int*: 2, default: 0) + _Generic(&r, volatile int*: 4, default: 0) + (r & 0);
}

const char** tq_scopes(const char** out)
{
    static const char* const old[8] = { "0", "1", "2", "3", "4", "5", "6", "7" };
    out = tq_params(out, 0, 0, 0, tq_ret, tq_ret, tq_ret, 0, tq_tsc, 0, 0, 1, 2, 0);
    *out++ = old[tq_old(0, 0, 0)];
    TQ(&tq_vp);
    TQ(&tq_v);
    const int* a = 0;
    volatile int* const b = 0;
    const int c[2] = { 0 };
    const int* const d[2] = { 0 };
    char e = 0;
    signed char f = 0;
    long long g = 0;
    long h = 0;
    int (*volatile i)[3] = 0;
    const int (*j)[3] = 0;
    const int* (*k)(void) = tq_ret;
    void* l = 0;
    void** m = &l;
    TQ(a);
    TQ(&a);
    TQ(b);
    TQ(c);
    TQ(d);
    TQ(d[0]);
    TQ(&e);
    TQ(&f);
    TQ(&g);
    TQ(&h);
    TQ(i);
    TQ(j);
    TQ(*j);
    TQ(k());
    TQ(m);
    TQ(*m);
    return out;
}

// Expressions and __typeof__.
const char** tq_expressions(const char** out)
{
    static const int* p;
    static volatile int* q;
    TQ((const int*)0);
    TQ((int* const*)0);
    TQ((volatile int (*)[3])0);
    TQ((int (*const*)[3])0);
    TQ((signed char*)0);
    TQ((const int[3]){ 0 });
    TQ(&(const int[3]){ 0 });
    TQ("text");
    TQ(1 ? p : q);
    TQ(1 ? p : (void*)0);
    TQ(1 ? p : tq_void);
    TQ(1 ? &p : 0);
    TQ(p + 1);
    TQ(1 + p);
    TQ(&p[1]);
    TQ(&*p);
    TQ(*&p);
    TQ(p++);
    TQ((0, q));
    __typeof__(p)* a = 0;
    __typeof__(*p)* b = 0;
    __typeof__(&tq_v) c = 0;
    __typeof__(tq_ret())* d = 0;
    __typeof__(const int[3])* e = 0;
    TQ(a);
    TQ(b);
    TQ(c);
    TQ(d);
    TQ(e);
    TQ(p);
    return out;
}

// __auto_type, on its own since buster-wf-opt leaves such a function to -O0's code.
const char** tq_deduced(const char** out)
{
    static volatile int* p;
    __auto_type a = &tq_v;
    __auto_type b = ({ const int* p = 0; &p; });
    TQ(a);
    TQ(b);
    TQ(p);
    return out;
}
