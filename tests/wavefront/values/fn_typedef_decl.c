// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Functions declared through function typedefs (#5740): a plain declarator through `typedef R F(params);` declares
// a function with no storage (C17 6.9.1p2's footnote), at file scope with and without `extern` and `static`, in
// declarator lists, with attributes and asm labels, through a typedef of a function typedef, and at block scope,
// also hiding a local object, and with its parameters' types fixed where the typedef was declared even when a block
// shadows a typedef they name. A typedef of a struct with an `F*` member stays a struct. Calls convert their
// arguments by the typedef's parameters (narrow, floating, struct, variadic, unprototyped and void lists). The
// harness defines the external functions.

typedef unsigned char ftd_uc_fn(int);
typedef int ftd_int_fn(int);
typedef double ftd_dbl_fn(double, int);
typedef int ftd_narrow_fn(signed char, unsigned short);
typedef struct ftd_pair { long a; long b; } ftd_pair_fn(long, long);
typedef int ftd_var_fn(int, ...);
typedef int ftd_old_fn();
typedef int ftd_void_fn(void);
typedef long ftd_long;
typedef ftd_long ftd_td_fn(ftd_long*, ftd_long);
typedef float ftd_flt_fn(float);
typedef _Bool ftd_bool_fn(int);
typedef ftd_dbl_fn ftd_dbl_alias;
typedef short ftd_par;
typedef int ftd_par_fn(ftd_par);
// An alignment asked of a function typedef rides in its binding's upper half (#5571); `F f` still declares a function.
typedef int ftd_al_fn(int) __attribute__((aligned(16)));
typedef struct ftd_holder
{
    int tag;
    ftd_int_fn* fn;
    long after;
} ftd_holder;

ftd_uc_fn ftd_ext_uc;
extern ftd_uc_fn ftd_ext_uc2;
ftd_int_fn ftd_ext_a, ftd_ext_b;
ftd_dbl_fn ftd_ext_dbl;
ftd_narrow_fn ftd_ext_narrow;
ftd_pair_fn ftd_ext_pair;
ftd_var_fn ftd_ext_var;
ftd_old_fn ftd_ext_old;
ftd_void_fn ftd_ext_void;
ftd_td_fn ftd_ext_td;
ftd_flt_fn ftd_ext_flt;
ftd_bool_fn ftd_ext_bool;
ftd_int_fn ftd_ext_attr __attribute__((noinline));
ftd_int_fn ftd_renamed __asm__("ftd_ext_label");
static ftd_int_fn ftd_s1, ftd_s2;
ftd_int_fn ftd_own;
ftd_int_fn ftd_mixed_fn, *ftd_mixed_ptr;
ftd_dbl_alias ftd_ext_alias;
ftd_al_fn ftd_ext_al;

static int ftd_s1(int x) { return x + 100; }
static int ftd_s2(int x) { return x + 200; }
int ftd_own(int x) { return x * 3; }
int ftd_mixed_fn(int x) { return x - 1; }

int ftd_file(void)
{
    ftd_mixed_ptr = ftd_mixed_fn;
    ftd_long v = 5;
    return ftd_ext_uc(3) * 1000000 + ftd_ext_uc2(254) * 1000 + ftd_ext_a(1) + ftd_ext_b(2) * 10 + (int)ftd_ext_td(&v, 2);
}

int ftd_sig(void)
{
    struct ftd_pair pr = ftd_ext_pair(7, 8);
    return (int)(ftd_ext_dbl(2.5, 3) * 10.0) + ftd_ext_narrow(300, 70000) * 100 + (int)(pr.a * 10 + pr.b) * 10000 +
           (int)ftd_ext_flt(1.5f) + ftd_ext_bool(7);
}

int ftd_misc(void)
{
    return ftd_ext_var(3, 1, 2, 3) + ftd_ext_old(4) * 10 + ftd_ext_void() * 100 + ftd_ext_attr(5) * 1000 +
           ftd_renamed(6) * 10000 + (int)ftd_ext_alias(1.25, 4) * 100000;
}

int ftd_static(void)
{
    return ftd_s1(1) + ftd_s2(2) + ftd_own(3) * 1000 + ftd_mixed_ptr(10) * 100000;
}

int ftd_block(void)
{
    ftd_uc_fn ftd_ext_uc;
    ftd_int_fn ftd_ext_blk;
    typedef short ftd_blk_fn(short);
    ftd_blk_fn ftd_ext_short;
    typedef ftd_int_fn ftd_blk_alias;
    ftd_blk_alias ftd_ext_balias;
    return ftd_ext_uc(4) + ftd_ext_blk(5) * 100 + ftd_ext_short(-3) * 10000 + ftd_ext_balias(2) * 1000000;
}

int ftd_hide(void)
{
    int ftd_ext_shadow = 3;
    int r = ftd_ext_shadow;
    {
        ftd_int_fn ftd_ext_shadow, ftd_ext_blk2;
        r += ftd_ext_shadow(6) * 10 + ftd_ext_blk2(1) * 1000;
    }
    return r + ftd_ext_shadow * 100000;
}

// The parameter keeps the type `ftd_par` named where ftd_par_fn was declared (short), not the block's double: the
// call converts 70000 to short.
int ftd_shadow_param(void)
{
    typedef double ftd_par;
    ftd_par_fn ftd_ext_par;
    const ftd_par d = 0.5;
    return ftd_ext_par(70000) + (int)(d * 4.0) + ftd_ext_al(3) * 100000;
}

// The same for a typedef and its parameter typedef declared in a body, shadowed in an inner block.
int ftd_shadow_block_param(void)
{
    typedef unsigned char ftd_bp;
    typedef int ftd_bp_fn(ftd_bp);
    int r;
    {
        typedef float ftd_bp;
        ftd_bp_fn ftd_ext_bp;
        const ftd_bp half = 0.5f;
        r = ftd_ext_bp(300) + (int)(half * 2.0f);
    }
    return r;
}

int ftd_member(void)
{
    typedef struct
    {
        char c;
        ftd_int_fn* fn;
        short s;
    } ftd_local_holder;
    ftd_holder h = { 1, ftd_ext_a, 5 };
    ftd_local_holder l = { 2, ftd_ext_b, 6 };
    return (int)sizeof(ftd_holder) + (int)sizeof(ftd_local_holder) * 100 + h.fn(3) * 10000 + l.fn(4) * 100000 +
           (int)h.after * 1000000 + l.s * 10000000;
}

int ftd_addr(void)
{
    ftd_int_fn* p = ftd_ext_a;
    ftd_int_fn* q = &ftd_ext_a;
    return (p == q) + (p == ftd_ext_a) * 2 + (ftd_own == &ftd_own) * 4 + p(40) * 8 + (*ftd_ext_b)(7) * 1000 + (*p)(1) * 100000;
}
