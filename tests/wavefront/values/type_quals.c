// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

// The qualifiers at every level of a pointer and in a function's type, and `char` against `signed char` and `long` against
// `long long` behind one (#5959, #6008), wherever a type comes from: declarations at every scope, parameters, members,
// typedefs and expressions.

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

// Members take the object's qualifiers as well, and elements a vector's.
typedef int tq_vec __attribute__((vector_size(16)));
extern volatile tq_vec tq_vector;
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
    // Qualifiers beside a body belong to each of its declarators.
    volatile struct
    {
        int q;
    } own, owns[2];
    struct
    {
        int q;
    } const behind;
    const volatile struct
    {
        int q;
    }* pointer;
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
    TQ(&tq_mo.own.q);
    TQ(&tq_mo.owns[1].q);
    TQ(&tq_mo.behind.q);
    TQ(&tq_mo.pointer->q);
    TQ((__typeof__(tq_vector[1])*)0);
    TQ((__typeof__((tq_vector)[1])*)0);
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

// `restrict` behind a pointer (#6008), from every reader of a declaration.
#define TR_NAME(e) \
    _Generic((e), \
        int**: "int**", \
        int* restrict*: "int* restrict*", \
        const int* restrict*: "const int* restrict*", \
        int* const restrict*: "int* const restrict*", \
        int* restrict volatile*: "int* restrict volatile*", \
        int***: "int***", \
        int* restrict**: "int* restrict**", \
        int** restrict*: "int** restrict*", \
        int* restrict* restrict*: "int* restrict* restrict*", \
        int (**)[3]: "int (**)[3]", \
        int (*restrict*)[3]: "int (*restrict*)[3]", \
        const volatile int* const volatile restrict* const volatile restrict*: "all but the pointer's", \
        default: "other")
#define TR(e) *out++ = TR_NAME(e)

typedef int* tr_p;
typedef int* restrict tr_r;
typedef tr_p restrict* tr_rp;
extern int* restrict* tr_extern;
extern tr_p restrict tr_named;
int* restrict tr_plain;
static int* restrict tr_array[2];
static int *restrict tr_first, *tr_second, *restrict* tr_third;
static int (*restrict tr_pa)[3];
static const volatile int* const volatile restrict* const volatile restrict* tr_all;
static struct
{
    int* restrict a;
    int* restrict* restrict b;
    int (*restrict c)[3];
} tr_member;

static const char** tr_params(const char** out, int* restrict a, int* restrict b[2], tr_r c, tr_rp d, int (*restrict e)[3], int* restrict* restrict f)
{
    TR(&a);
    TR(b);
    TR(&c);
    TR(d);
    TR(&e);
    TR(f);
    TR(&f);
    return out;
}

const char** tq_restricts(const char** out)
{
    int* restrict a = 0;
    int* restrict b[2] = { 0 };
    int** c = 0;
    int(*restrict d)[3] = 0;
    TR(tr_extern);
    TR(&tr_named);
    TR(&tr_plain);
    TR(tr_array);
    TR(&tr_first);
    TR(&tr_second);
    TR(tr_third);
    TR(&tr_pa);
    TR(tr_all);
    TR(&tr_member.a);
    TR(tr_member.b);
    TR(&tr_member.b);
    TR(&tr_member.c);
    out = tr_params(out, 0, b, 0, b, 0, b);
    TR(&a);
    TR(b);
    TR(&b[1]);
    TR(&d);
    TR(1 ? b : c);
    TR((int* restrict*)0);
    TR((int (*restrict*)[3])0);
    TR(&(tr_r){ 0 });
    __typeof__(a)* e = 0;
    __typeof__(int* restrict)* f = 0;
    TR(e);
    TR(f);
    return out;
}

// The qualifiers of a function type's parameters and result, `signed char` and `long long` among them (#6008).
#define TF_NAME(e) \
    _Generic((e), \
        void (*)(char*): "void (char*)", \
        void (*)(const char*): "void (const char*)", \
        void (*)(volatile char*): "void (volatile char*)", \
        void (*)(signed char*): "void (signed char*)", \
        void (*)(long): "void (long)", \
        void (*)(long long): "void (long long)", \
        void (*)(char**): "void (char**)", \
        void (*)(char* const*): "void (char* const*)", \
        void (*)(char* restrict*): "void (char* restrict*)", \
        void (*)(const char**): "void (const char**)", \
        void (*)(volatile char***): "void (volatile char***)", \
        void (*)(const char* volatile restrict* const volatile restrict*): "void (const char* volatile restrict* const volatile restrict*)", \
        void (*)(const int (*)[3], double): "void (const int (*)[3], double)", \
        void (*)(int (*)[3], double): "void (int (*)[3], double)", \
        void (*)(int, int, int, int, int, int, int, int, char*, const char*): "ten: char*, const char*", \
        void (*)(int, int, int, int, int, int, int, int, const char*, char*): "ten: const char*, char*", \
        void (*)(void (*)(char*)): "void (void (char*))", \
        void (*)(void (*)(const char*)): "void (void (const char*))", \
        int (*)(const char*, ...): "int (const char*, ...)", \
        int (*)(char*, ...): "int (char*, ...)", \
        int* (*)(void): "int* (void)", \
        const int* (*)(void): "const int* (void)", \
        int* restrict* (*)(void): "int* restrict* (void)", \
        const int* (*(*)(char*))(void): "(char*) to const int* (void)", \
        const int* (*(*)(const char*))(void): "(const char*) to const int* (void)", \
        default: "other")
#define TF(e) *out++ = TF_NAME(e)

typedef const char* tf_text;
typedef void tf_function(const char*);
typedef void (*tf_pointer)(const char* volatile restrict* const volatile restrict*);
typedef const int* tf_result(void);

void tf_a(const char*);
void tf_b(char* x);
void tf_c(volatile char* const restrict x);
void tf_d(signed char x[4]);
void tf_e(const long long x);
void tf_f(tf_text*);
void tf_g(char* const x[]);
void tf_h(char* restrict*);
void tf_i(volatile char***);
void tf_j(const int x[2][3], double y);
void tf_k(int, int, int, int, int, int, int, int, char*, const char*);
void tf_l(void x(const char*));
void tf_m(tf_function);
void tf_n(tf_function* x);
int tf_o(const char*, ...);
extern tf_function tf_p;
extern tf_pointer tf_q;
tf_result tf_r;
int* restrict* tf_s(void);
const int* (*tf_t(const char*))(void);
void(tf_u)(const char*);
static tf_function* tf_v[2];
static void (*const tf_w)(const char*) = 0;
static struct
{
    void (*a)(const char*);
    tf_function* b;
    void (*c)(volatile char***);
} tf_member;

static void tf_static(const char* x)
{
    (void)x;
}

static inline void tf_inline(char* const* x)
{
    (void)x;
}

static const char** tf_params(const char** out, void (*a)(const char*), void b(const char*), tf_function c, const int* (*d)(void))
{
    TF(a);
    TF(b);
    TF(c);
    TF(d);
    return out;
}

const char** tq_functions(const char** out)
{
    int tf_block(char*, ...);
    void tf_block2(const char*);
    void (*a)(const char*) = tf_static;
    static void (*b)(char* restrict*);
    typedef void tf_local(volatile char*);
    tf_local* c = 0;
    __typeof__(&tf_a) d = 0;
    TF(tf_a);
    TF(tf_b);
    TF(tf_c);
    TF(tf_d);
    TF(tf_e);
    TF(tf_f);
    TF(tf_g);
    TF(tf_h);
    TF(tf_i);
    TF(tf_j);
    TF(tf_k);
    TF(tf_l);
    TF(tf_m);
    TF(tf_n);
    TF(tf_o);
    TF(tf_p);
    TF(tf_q);
    TF(tf_r);
    TF(tf_s);
    TF(tf_t);
    TF(tf_t(0));
    TF(tf_u);
    TF(tf_v[1]);
    TF(tf_w);
    TF(tf_member.a);
    TF(tf_member.b);
    TF(tf_member.c);
    TF(tf_static);
    TF(tf_inline);
    TF(tf_block);
    TF(tf_block2);
    TF(&tf_a);
    TF(*tf_a);
    TF(a);
    TF(b);
    TF(c);
    TF(d);
    TF(1 ? tf_a : 0);
    TF((void (*)(const char*))0);
    return tf_params(out, tf_static, tf_static, tf_static, 0);
}

// Qualifiers behind more than three pointers, which a type's extras keep in a table (#6008): the levels a three-pointer
// object's address and a function pointer's address reach among them.
#define TD_NAME(e) \
    _Generic((e), \
        int***: "int***", \
        volatile int***: "volatile int***", \
        int* restrict**: "int* restrict**", \
        int****: "int****", \
        volatile int****: "volatile int****", \
        const int****: "const int****", \
        const volatile int****: "const volatile int****", \
        int* restrict***: "int* restrict***", \
        int* volatile***: "int* volatile***", \
        volatile int* restrict* const* volatile*: "volatile int* restrict* const* volatile*", \
        volatile int*****: "volatile int*****", \
        const int*****: "const int*****", \
        const int* const* const* const* const*: "const int* const* const* const* const*", \
        const volatile int* restrict*****: "const volatile int* restrict*****", \
        const volatile signed char* const volatile restrict****** const restrict*: "seven pointers", \
        volatile int*** (*)(void): "volatile int*** (void)", \
        int*** (*)(void): "int*** (void)", \
        volatile int**** (*)(void): "volatile int**** (void)", \
        void (*)(int****): "void (int****)", \
        void (*)(const int****): "void (const int****)", \
        void (*)(volatile int****): "void (volatile int****)", \
        void (*)(int* restrict***): "void (int* restrict***)", \
        void (*)(int* const* const* const*): "void (int* const* const* const*)", \
        void (*)(char**** (*)(void)): "void (char**** (*)(void))", \
        void (*)(const char**** (*)(void)): "void (const char**** (*)(void))", \
        void (*)(signed char**** (*)(void)): "void (signed char**** (*)(void))", \
        void (*)(int*** (*)[3], long long****): "void (int*** (*)[3], long long****)", \
        void (*)(volatile int*** (*)[3], long long****): "void (volatile int*** (*)[3], long long****)", \
        default: "other")
#define TD(e) *out++ = TD_NAME(e)

typedef volatile int*** td_three;
typedef td_three* td_four;
extern volatile int**** td_extern;
static volatile int*** td_a;
static int* restrict** td_b;
static const int***** td_c;
static const volatile int* restrict***** td_d;
static td_three td_e[2];
static td_four td_f;
static const td_four td_g;
static const volatile signed char* const volatile restrict****** const restrict* td_h;
static volatile int*** (**td_i)(void);
static volatile int**** (*td_j)(void);
static struct
{
    volatile int*** a;
    volatile int* restrict* const* volatile* b;
    const int* const* const* const* const* c;
} td_member;
static volatile int td_w;
static volatile int* td_x = &td_w;
static volatile int** td_y = &td_x;

typedef void td_function(const int****);
void td_k(int****);
void td_l(const int****);
void td_m(td_four x);
void td_n(int* restrict*** const);
void td_o(int* const* const* const x[2]);
void td_p(char**** (*)(void));
void td_q(const char**** x(void));
void td_r(signed char**** (*const)(void));
void td_s(int***[2][3], long long****);
void td_t(volatile int***[2][3], long long****);
extern td_function td_u;
static td_function* td_v;

static const char** td_params(const char** out, volatile int*** a, const int*** const b[2], int* restrict*** c, td_four d, volatile int*** e(void))
{
    TD(a);
    TD(&a);
    TD(b);
    TD(c);
    TD(*c);
    TD(d);
    TD(*d);
    TD(&d);
    TD(e);
    TD(e());
    {
        const int**** c = 0;
        TD(c);
    }
    TD(c);
    return out;
}

const char** tq_deep_levels(const char** out)
{
    static volatile int**** a;
    volatile int*** b = &td_y;
    volatile int*** const c[2] = { 0 };
    int* volatile*** d = 0;
    TD(td_extern);
    TD(*td_extern);
    TD(td_a);
    TD(&td_a);
    TD(*&td_a);
    TD((&td_a)[0]);
    TD(&(&td_a)[1]);
    TD(td_b);
    TD(&td_b);
    TD(*&td_b);
    TD(td_c);
    TD(*td_c);
    TD(td_d);
    TD(td_e);
    TD(td_e[1]);
    TD(td_f);
    TD(*td_f);
    TD(td_g);
    TD(td_h);
    TD(*td_i);
    TD((*td_i)());
    TD(td_j);
    TD(td_j());
    TD(td_member.a);
    TD(&td_member.a);
    TD(td_member.b);
    TD(td_member.c);
    out = td_params(out, 0, 0, 0, 0, 0);
    TD(a);
    TD(&b);
    TD(*&b);
    TD(c);
    TD(d);
    TD((volatile int****)0);
    TD(*&(volatile int***){ 0 });
    TD(1 ? a : (volatile int****)0);
    __typeof__(&b) e = &b;
    __typeof__(b)* f = 0;
    TD(e);
    TD(f);
    TD(td_k);
    TD(td_l);
    TD(td_m);
    TD(td_n);
    TD(td_o);
    TD(td_p);
    TD(td_q);
    TD(td_r);
    TD(td_s);
    TD(td_t);
    TD(td_u);
    TD(td_v);
    *out++ = ***b == 0 && ****e == 0 ? "reads" : "wrong";
    return out;
}

// What `*` of a pointer to void designates keeps its qualifiers, and `&` gives the pointer's type back (#6157). Only
// `void *` itself points to void: a `void **` loses one level, and a `char *` and a pointer to a function are others.
extern void* vq_p;
extern const void* vq_c;
extern volatile void* vq_v;
extern const volatile void* vq_cv;
extern void** vq_pp;
extern void*** vq_ppp;
extern void* vq_a[3];
extern void* const* vq_pc;
extern const void** vq_cpp;
extern char* vq_s;
extern int (*vq_f)(int);
#define VQ_KIND(e) _Generic((e), void*: 1, const void*: 2, volatile void*: 3, const volatile void*: 4, void**: 5, void***: 6, const void**: 7, char*: 8, int (*)(int): 9, void* const*: 10, default: 0)
_Static_assert(VQ_KIND(&*vq_p) == 1 && VQ_KIND(&vq_p[1]) == 1 && VQ_KIND(&1 [vq_p]) == 1, "void *");
_Static_assert(VQ_KIND(&*vq_c) == 2 && VQ_KIND(&vq_c[1]) == 2, "const void *");
_Static_assert(VQ_KIND(&*vq_v) == 3 && VQ_KIND(&vq_v[1]) == 3, "volatile void *");
_Static_assert(VQ_KIND(&*vq_cv) == 4 && VQ_KIND(&vq_cv[1]) == 4, "const volatile void *");
_Static_assert(VQ_KIND(*vq_pp) == 1 && VQ_KIND(&*vq_pp) == 5 && VQ_KIND(&vq_pp[1]) == 5 && VQ_KIND(&**vq_pp) == 1, "void **");
_Static_assert(VQ_KIND(*vq_ppp) == 5 && VQ_KIND(&*vq_ppp) == 6 && VQ_KIND(&***vq_ppp) == 1, "void ***");
_Static_assert(VQ_KIND(vq_a[1]) == 1 && VQ_KIND(&*vq_a) == 5 && VQ_KIND(&*vq_a[1]) == 1, "an array of void *");
_Static_assert(VQ_KIND(*vq_pc) == 1 && VQ_KIND(&*vq_pc) == 10 && VQ_KIND(&**vq_pc) == 1, "void *const *");
_Static_assert(VQ_KIND(*vq_cpp) == 2 && VQ_KIND(&*vq_cpp) == 7 && VQ_KIND(&**vq_cpp) == 2, "const void **");
_Static_assert(VQ_KIND(&*vq_s) == 8 && VQ_KIND(&vq_s[1]) == 8, "char *");
_Static_assert(VQ_KIND(&*vq_f) == 9 && VQ_KIND(*vq_f) == 9, "a pointer to a function");
_Static_assert(sizeof(*vq_p) == 1 && sizeof(vq_c[2]) == 1 && sizeof(*vq_pp) == 8, "GNU C's size of void");
