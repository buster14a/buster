// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Regression and soundness fixture for #5278: direct-pointee `&p->f` / `&p[i]` / `&(p->f)` / `&((p)[i])`
// precision in wf_scan_addr_taken_cold. Covers register-eligible pointee forms, true address-of-variable
// forms (bare, parenthesized, outer-subscripted `(&(p))[0]` / `(&((p)))[0]`, later `&p`, inner `&p` inside
// subscript, casts including `__typeof__`), struct `&s.f` / `&(s.f)` / `&((s.f))`, inner-block shadowing,
// local 1D/2D/typedef arrays, GCC vector locals, pointer-to-array `&pa[i][j]` (incl. 5th callee-saved slot),
// inverted subscript `&i[p]`, and the 64-entry addr_taken_ids overflow boundary (63, 64, and 65 real marks).

#define PA_ADDR(x) (&(x))

typedef struct PaInner PaInner;
struct PaInner
{
    int x;
    int y;
};

typedef struct PaNode PaNode;
struct PaNode
{
    int a;
    int b;
    PaInner inner;
    int arr[4];
};

typedef int PaArr4[4];
typedef int PaVec4 __attribute__((vector_size(16)));

extern void pa_add_int(int* p, int d);
extern void pa_rebind_intp(int** pp, int* alt);
extern void pa_rebind_voidp(void** pp, void* alt);
extern int pa_peek_ptr(int** pp, int idx);
extern void pa_rebind_rowp(int (**ppa)[3], int (*alt)[3]);
extern void pa_rebind_nodep(PaNode** pp, PaNode* alt);

// --- 1. Minimal functions checked by objdump for register vs stack homing ---

int* pa_reg_arrow(PaNode* p)
{
    return &p->b;
}

int* pa_reg_index(int* p, int i)
{
    return &p[i];
}

int* pa_reg_paren_arrow(PaNode* p)
{
    return &(p->b);
}

int* pa_reg_paren_index(int* p, int i)
{
    return &(p[i]);
}

int* pa_reg_dbl_paren_arrow(PaNode* p)
{
    return &((p)->b);
}

int* pa_reg_dbl_paren_index(int* p, int i)
{
    return &((p)[i]);
}

int* pa_reg_deref(int* p)
{
    return &(*p);
}

int pa_stack_bare(int* p, int* alt)
{
    pa_rebind_intp(&p, alt);
    return *p;
}

int pa_stack_paren(int* p, int* alt)
{
    pa_rebind_intp(&(p), alt);
    return *p;
}

int pa_stack_dbl_paren(int* p, int* alt)
{
    pa_rebind_intp(&((p)), alt);
    return *p;
}

int* pa_stack_outer_sub1(int* p)
{
    return (&(p))[0];
}

int* pa_stack_outer_sub2(int* p)
{
    return (&((p)))[0];
}

int* pa_stack_inner_amp(int* p)
{
    return &p[pa_peek_ptr(&p, 1)];
}

int pa_stack_later_amp(PaNode* p, PaNode* alt)
{
    pa_add_int(&p->b, 3);
    pa_rebind_nodep(&p, alt);
    return p->b;
}

int pa_stack_typeof_cast(int* p, int* alt)
{
    __typeof__(p)* pp = (__typeof__(p)*)&p;
    pa_rebind_intp(pp, alt);
    return *p;
}

// --- 2. Pointee forms on pointer params, decayed array params, and pointer locals ---

int pa_pointee_forms(PaNode* p, int q[4], int idx)
{
    PaNode* lp = p;
    int* lq = q;
    pa_add_int(&p->a, 1);
    pa_add_int(&p->b, 2);
    pa_add_int(&p->inner.y, 3);
    pa_add_int(&p->arr[idx], 4);
    pa_add_int(&(p->a), 5);
    pa_add_int(&(p)->b, 6);
    pa_add_int(&((p)->inner.x), 7);
    pa_add_int(&((p))->arr[1], 8);
    pa_add_int(PA_ADDR(p->b), 9);

    pa_add_int(&q[0], 10);
    pa_add_int(&(q[1]), 11);
    pa_add_int(&(q)[2], 12);
    pa_add_int(&((q)[3]), 13);
    pa_add_int(&((q))[idx], 14);
    pa_add_int(PA_ADDR(q[0]), 15);
    pa_add_int(&(*q), 16);
    pa_add_int(&*(q), 17);

    pa_add_int(&lp->inner.y, 18);
    pa_add_int(&lq[idx], 19);
    pa_add_int(&idx[lq], 20);
    return p->a + p->b + p->inner.x + p->inner.y + p->arr[0] + p->arr[1] + p->arr[idx] +
           q[0] + q[1] + q[2] + q[3];
}

// --- 3. True address-of-variable forms (must stay stack-homed and alias on mutation) ---

int pa_true_addr_forms(int* p, int* alt1, int* alt2, int* alt3)
{
    int sum = 0;
    // Pointee use first, then bare &p later in the same scope:
    pa_add_int(&p[0], 2);
    sum += *p;
    pa_rebind_intp(&p, alt1);
    sum += *p * 3;

    // Parenthesized &(p) and &((p)):
    int* q = alt1;
    pa_add_int(&q[0], 1);
    pa_rebind_intp(&(q), alt2);
    sum += *q * 5;
    pa_rebind_intp(&((q)), alt3);
    sum += *q * 7;

    // Outer-subscripted (&r)[0], (&(r))[0], (&((r)))[0] and &(&r)[0], &(&(r))[0], &(&((r)))[0]:
    int* r1 = alt1;
    int* r2 = alt1;
    int* r3 = alt1;
    (&r1)[0] = alt2;
    (&(r2))[0] = alt2;
    (&((r3)))[0] = alt3;
    sum += *r1 + *r2 * 2 + *r3 * 3;
    pa_rebind_intp(&(&r1)[0], alt3);
    pa_rebind_intp(&(&(r2))[0], alt3);
    pa_rebind_intp(&(&((r3)))[0], alt2);
    sum += *r1 * 4 + *r2 * 5 + *r3 * 6;

    // Cast forms (void*)&v and (__typeof__(v)*)&v and macro PA_ADDR(v) / PA_ADDR(v)[0]:
    int* c1 = alt1;
    int* c2 = alt1;
    int* c3 = alt1;
    pa_rebind_voidp((void*)&c1, (void*)alt2);
    pa_rebind_intp((__typeof__(c2)*)&c2, alt3);
    pa_rebind_intp(PA_ADDR(c3), alt2);
    PA_ADDR(c3)[0] = alt3;
    sum += *c1 * 11 + *c2 * 13 + *c3 * 17;

    // Inner &m inside subscript of m (defined C17 sequencing: pa_peek_ptr only reads *(&m)):
    int* m = alt1;
    int* elem = &m[pa_peek_ptr(&m, 1)];
    pa_add_int(elem, 4);
    sum += *m * 19 + *elem * 23;
    return sum;
}

// --- 4. Struct local &s.f, &(s.f), &((s.f)), &((s).f), (&s)->f, (&(s))->f, (&((s)))->f ---

int pa_struct_local(int seed)
{
    PaNode s = { seed, seed + 1, { seed + 2, seed + 3 }, { seed + 4, seed + 5, seed + 6, seed + 7 } };
    pa_add_int(&s.a, 10);
    pa_add_int(&(s.b), 20);
    pa_add_int(&((s.inner.x)), 30);
    pa_add_int(&((s).inner.y), 40);
    pa_add_int(&s.arr[2], 50);
    pa_add_int(&(&s)->a, 1);
    pa_add_int(&(&(s))->b, 2);
    pa_add_int(&(&((s)))->inner.x, 3);
    return s.a + s.b + s.inner.x + s.inner.y + s.arr[2];
}

// --- 5. Inner-block shadowing between pointer, scalar, and array names ---

int pa_shadowing(PaNode* p, int* alt_arr, int seed)
{
    int acc = 0;
    // Outer pointer p uses &p->b (pointee only); inner block shadows p as scalar and takes &p.
    pa_add_int(&p->b, 1);
    acc += p->b;
    {
        int p = seed;
        pa_add_int(&p, 7);
        acc += p * 2;
    }
    // Outer pointer p still intact; second inner block shadows p as local array with &p[2].
    acc += p->b * 3;
    {
        int p[4] = { seed, seed + 1, seed + 2, seed + 3 };
        pa_add_int(&p[2], 9);
        acc += p[0] + p[2];
    }

    // Outer local array a with &a[1]; inner block shadows a as pointer with &a[1].
    int a[4] = { seed + 10, seed + 20, seed + 30, seed + 40 };
    pa_add_int(&a[1], 5);
    {
        int* a = alt_arr;
        pa_add_int(&a[1], 6);
        acc += a[1];
    }
    acc += a[1] * 4;

    // Outer scalar v with &v; inner block shadows v as PaNode* with &v->a.
    int v = seed + 3;
    pa_add_int(&v, 8);
    {
        PaNode* v = p;
        pa_add_int(&v->a, 2);
        acc += v->a;
    }
    acc += v * 5;
    return acc;
}

// --- 6. Local 1D, 2D, typedef arrays, and GCC vector locals ---

int pa_local_arrays(int i, int j)
{
    int a[4] = { 1, 2, 3, 4 };
    int m[2][3] = { { 10, 20, 30 }, { 40, 50, 60 } };
    PaArr4 ta = { 100, 200, 300, 400 };
    PaVec4 vec = { 5, 6, 7, 8 };

    pa_add_int(&a[i], 11);
    pa_add_int(&(a[3]), 13);
    pa_add_int(&m[i][j], 17);
    pa_add_int(&ta[j], 19);
    pa_add_int(&((int*)&vec)[j], 23);

    return a[0] + a[i] + a[3] + m[0][0] + m[i][j] + ta[j] + vec[j];
}

// --- 7. Pointer-to-array &pa[i][j] (param, local, 5th reg slot, and companion with &pa) ---

int pa_ptr_to_array_param(int (*pa)[3], int i, int j)
{
    pa_add_int(&pa[i][j], 7);
    pa_add_int(&(pa[0][2]), 11);
    int (*row1)[3] = &pa[1];
    pa_add_int(&row1[0][j], 13);
    return pa[0][2] + pa[i][j] + pa[1][j];
}

int pa_ptr_to_array_local_and_slot5(int s0, int s1, int s2, int s3, int (*src)[3], int (*alt)[3], int i, int j)
{
    // Occupy callee-saved slots with scalars first, then declare pointer-to-array locals:
    int k0 = s0 + 1;
    int k1 = s1 + 2;
    int k2 = s2 + 3;
    int k3 = s3 + 4;
    int (*pa)[3] = src;
    int (*pb)[3] = src;

    pa_add_int(&pa[i][j], 5);
    pa_add_int(&pb[0][1], 9);
    // Companion: pb also has its own address taken later via &pb!
    pa_rebind_rowp(&pb, alt);
    pa_add_int(&pb[i][j], 15);
    return k0 + k1 + k2 + k3 + pa[i][j] + pb[i][j] + src[0][1];
}

// --- 8. addr_taken_ids[64] overflow boundary (63, 64, and 65 distinct real &vK) ---

#define PA_DECL8(base) \
    int v##base##_0 = (base) + 0, v##base##_1 = (base) + 1, v##base##_2 = (base) + 2, v##base##_3 = (base) + 3, \
        v##base##_4 = (base) + 4, v##base##_5 = (base) + 5, v##base##_6 = (base) + 6, v##base##_7 = (base) + 7
#define PA_TOUCH8(base) \
    pa_add_int(&v##base##_0, 1); pa_add_int(&v##base##_1, 1); pa_add_int(&v##base##_2, 1); pa_add_int(&v##base##_3, 1); \
    pa_add_int(&v##base##_4, 1); pa_add_int(&v##base##_5, 1); pa_add_int(&v##base##_6, 1); pa_add_int(&v##base##_7, 1)
#define PA_SUM8(base) \
    (v##base##_0 + v##base##_1 + v##base##_2 + v##base##_3 + v##base##_4 + v##base##_5 + v##base##_6 + v##base##_7)

// Exact 64 real marks + pointee &p->a / &p->arr[1] (must NOT overflow nat == 64; all 64 vars + p stay sound).
int pa_overflow_exact64(PaNode* p)
{
    PA_DECL8(0);
    PA_DECL8(8);
    PA_DECL8(16);
    PA_DECL8(24);
    PA_DECL8(32);
    PA_DECL8(40);
    PA_DECL8(48);
    PA_DECL8(56);
    pa_add_int(&p->a, 3);
    pa_add_int(&p->arr[1], 5);
    PA_TOUCH8(0);
    PA_TOUCH8(8);
    PA_TOUCH8(16);
    PA_TOUCH8(24);
    PA_TOUCH8(32);
    PA_TOUCH8(40);
    PA_TOUCH8(48);
    PA_TOUCH8(56);
    return p->a + p->arr[1] + PA_SUM8(0) + PA_SUM8(8) + PA_SUM8(16) + PA_SUM8(24) +
           PA_SUM8(32) + PA_SUM8(40) + PA_SUM8(48) + PA_SUM8(56);
}

// 63 real marks + pointee &p->a + later &p as the 64th real mark (must mark p in slot 63).
int pa_overflow_63_plus_p(PaNode* p, PaNode* alt)
{
    PA_DECL8(0);
    PA_DECL8(8);
    PA_DECL8(16);
    PA_DECL8(24);
    PA_DECL8(32);
    PA_DECL8(40);
    PA_DECL8(48);
    int v56_0 = 56, v56_1 = 57, v56_2 = 58, v56_3 = 59, v56_4 = 60, v56_5 = 61, v56_6 = 62;
    pa_add_int(&p->a, 2);
    PA_TOUCH8(0);
    PA_TOUCH8(8);
    PA_TOUCH8(16);
    PA_TOUCH8(24);
    PA_TOUCH8(32);
    PA_TOUCH8(40);
    PA_TOUCH8(48);
    pa_add_int(&v56_0, 1);
    pa_add_int(&v56_1, 1);
    pa_add_int(&v56_2, 1);
    pa_add_int(&v56_3, 1);
    pa_add_int(&v56_4, 1);
    pa_add_int(&v56_5, 1);
    pa_add_int(&v56_6, 1);
    pa_rebind_nodep(&p, alt);
    return p->b + PA_SUM8(0) + PA_SUM8(8) + PA_SUM8(16) + PA_SUM8(24) +
           PA_SUM8(32) + PA_SUM8(40) + PA_SUM8(48) +
           v56_0 + v56_1 + v56_2 + v56_3 + v56_4 + v56_5 + v56_6;
}

// 65 real marks + pointee &p->b + later &q after overflow (must trigger fn_nat == 255 and keep v64 & q on stack).
int pa_overflow_65_plus_q(PaNode* p, PaNode* q, PaNode* alt)
{
    PA_DECL8(0);
    PA_DECL8(8);
    PA_DECL8(16);
    PA_DECL8(24);
    PA_DECL8(32);
    PA_DECL8(40);
    PA_DECL8(48);
    PA_DECL8(56);
    int v64 = 64;
    pa_add_int(&p->b, 4);
    PA_TOUCH8(0);
    PA_TOUCH8(8);
    PA_TOUCH8(16);
    PA_TOUCH8(24);
    PA_TOUCH8(32);
    PA_TOUCH8(40);
    PA_TOUCH8(48);
    PA_TOUCH8(56);
    pa_add_int(&v64, 9);
    pa_rebind_nodep(&q, alt);
    return p->b + q->a + v64 + PA_SUM8(0) + PA_SUM8(8) + PA_SUM8(16) + PA_SUM8(24) +
           PA_SUM8(32) + PA_SUM8(40) + PA_SUM8(48) + PA_SUM8(56);
}

// --- `&` in front of a word that passes its operand's object on: `__extension__`, `__real__` and `_Generic` ---

int pa_word_extension(int x)
{
    int* p = &__extension__ x;
    int* q = &__extension__ __extension__(x);
    pa_add_int(p, 3);
    pa_add_int(q, 40);
    pa_add_int(&(__extension__(x)), 500);
    return x;
}

int pa_word_generic(int x, int y)
{
    pa_add_int(&_Generic(x, long: y, int: x), 3);
    pa_add_int(&(_Generic(0L, long: (y), default: x)), 40);
    return x * 1000 + y;
}

double pa_word_real(double d)
{
    double* p = &__real__ d;
    *p += 2.5;
    return d;
}

int pa_word_pointer(int* p, int* alt)
{
    const int first = *&__extension__ p[1];
    pa_rebind_intp(&__extension__ p, alt);
    return first * 100 + p[1];
}
