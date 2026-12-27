// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Whether a function is there: the address of one that isn't weak is never null, so code that only asks that doesn't need it (#6423). A weak one may
// be missing, and then every form has to say so: a compiler that takes its address for one that is never null calls it. Each form stands here for a
// function of another unit, a weak one that nobody defines, a weak one that is there, one of this unit, a weak one of this unit, a static one, and one
// that this unit defines below its uses. FT_USES needs the address behind a test, or tests something else than whether it is null.
int ft_there(int x);
int ft_absent(int x) __attribute__((weak));
int ft_weak(int x) __attribute__((weak));

int ft_own(int x)
{
    return x + 3;
}

__attribute__((weak)) int ft_own_weak(int x)
{
    return x + 4;
}

__attribute__((noinline)) static int ft_static(int x)
{
    return x + 5;
}

int ft_below(int x);
static int ft_static_below(int x);

typedef int FtFunction(int x);
int ft_takes(_Bool b);

#define FT_FORMS(f) \
    int f##_not(void) { return !f; } \
    int f##_not_not(void) { return !!f; } \
    int f##_not_address(void) { return !&f; } \
    int f##_if(int x) { if (f) { x += 2; } return x; } \
    int f##_if_else(int x) { if (!f) { x += 2; } else { x -= 1; } return x; } \
    int f##_while(int x) { while (f && x > 3) { x -= 1; } return x; } \
    int f##_do(int x) { do { x += 1; } while (!f && x < 9); return x; } \
    int f##_for(int x) { for (; f;) { return x; } return x + 1; } \
    int f##_cond(int x) { return f ? x : x + 6; } \
    int f##_and(int x) { return f && x; } \
    int f##_and_right(int x) { return x && f; } \
    int f##_or(int x) { return f || x; } \
    int f##_or_right(int x) { return x || f; } \
    int f##_cast(void) { return (_Bool)f; } \
    int f##_bool(void) { _Bool b = f; return b; } \
    _Bool f##_returned(void) { return f; } \
    int f##_argument(void) { return ft_takes(f); } \
    int f##_equal(void) { return f == 0; } \
    int f##_unequal(void) { return f != (void*)0; } \
    int f##_equal_first(void) { return 0 == f; } \
    int f##_unequal_first(int x) { return (void*)0 != f ? x : 7; } \
    int f##_else(int x) { return (f ?: ft_there)(x); } \
    int f##_else_first(int x) { FtFunction* const p = f ?: ft_own; return p(x) + !f; } \
    int f##_called(int x) { return f ? f(x) : -1; } \
    int f##_guarded(int x) { return f && f(x) > 0; } \
    int f##_variable(int x) { FtFunction* const p = f; return p ? p(x) : -2; } \
    int f##_deep(int a, int b, int c, int d) { return a * (b + (c * (d + (a - (b ^ (c + (d - !f))))))); } \
    int f##_between(int a, int b) { return (a + b) * !f + (a - b) * (f != 0); } \
    int f##_either(int x) { return (x ? f : ft_absent) != 0; } \
    int f##_joined(int x) { FtFunction* p; if (x) { p = f; } else { p = ft_absent; } return !p + 2 * (p == 0) + 4 * (0 != p); } \
    int f##_table(void) { static const _Bool has[3] = { 0, 1, 0 }; return has[!!f]; }

#define FT_USES(f) \
    unsigned long f##_address(void) { return (unsigned long)f; } \
    double f##_double(void) { return (double)(unsigned long)f; } \
    float f##_float(void) { return (float)(unsigned long)f; } \
    long double f##_long_double(void) { return (long double)(unsigned long)f; } \
    int f##_sign(void) { return ((long)f < 0) + 2 * ((unsigned long)f > 0) + 4 * ((long)f <= 0); } \
    int f##_constant(int x) { return ((unsigned long)f == 1) + 2 * ((unsigned long)f != 1) + 4 * ((unsigned long)f == 2) + ((unsigned long)f == 1 ? x : 8); } \
    int f##_switch(int x) { switch ((unsigned long)f) { case 0: return x + 7; case 1: return x + 8; default: return x + 9; } } \
    FtFunction* f##_assigned(void) { FtFunction* p; return (p = f) ? p : 0; } \
    FtFunction* f##_tested(void) { FtFunction* p = f; if (!p) { p = f; } return p; } \
    FtFunction* f##_nested(int a, int b) { FtFunction* const p = f; return a ? p ? b ? p : !p ? 0 : f : f : f ? p : 0; } \
    FtFunction* f##_home(int x) { FtFunction* p = f; FtFunction** const home = &p; while (*home && x > 0) { x -= 1; } return *home; } \
    unsigned long f##_after(void) { unsigned long k; return (k = (unsigned long)f) == 0 ? 0 : k; } \
    unsigned long f##_sum(void) { return ((unsigned long)f == 0) * 0 + (unsigned long)f; } \
    unsigned long f##_both(int x) { unsigned long k = 0; if (f && (k = (unsigned long)f) && x >= 0) { return k; } return k; } \
    unsigned long f##_count(void) { unsigned long k = (unsigned long)f; return k++ ? k - 1 : 0; } \
    int f##_call(int x) { FtFunction* p; if ((p = f) && x) { return p(x); } return p ? 1 : 2; } \
    int f##_call_nested(int x) { FtFunction* const p = f; return x ? p ? !p ? 3 : p(x) : 4 : p ? p(x + 1) : 5; }

FT_FORMS(ft_there)
FT_FORMS(ft_absent)
FT_FORMS(ft_weak)
FT_FORMS(ft_own)
FT_FORMS(ft_own_weak)
FT_FORMS(ft_static)
FT_FORMS(ft_below)
FT_FORMS(ft_static_below)
FT_USES(ft_there)
FT_USES(ft_absent)
FT_USES(ft_weak)
FT_USES(ft_own)
FT_USES(ft_own_weak)
FT_USES(ft_static)
FT_USES(ft_below)
FT_USES(ft_static_below)

int ft_below(int x)
{
    return x + 6;
}

static int ft_static_below(int x)
{
    return x + 7;
}

// Static objects whose values say it.
_Bool ft_object_there = ft_there;
_Bool ft_object_own = ft_own;
const int ft_object_chosen = ft_there ? 5 : 6;
