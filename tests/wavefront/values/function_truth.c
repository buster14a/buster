// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Whether a function is there: the address of one that isn't weak is never null, so code that only asks that doesn't need it (#6423). A weak one may
// be missing, and then every form has to say so: a compiler that takes its address for one that is never null calls it. Each form stands here for a
// function of another unit, a weak one that nobody defines, a weak one that is there, one of this unit, a weak one of this unit, and a static one. GNU C's
// `a ?: b` needs the address behind its test, and so does a pointer that has its home in a register.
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

FT_FORMS(ft_there)
FT_FORMS(ft_absent)
FT_FORMS(ft_weak)
FT_FORMS(ft_own)
FT_FORMS(ft_own_weak)
FT_FORMS(ft_static)

// Static objects whose values say it.
_Bool ft_object_there = ft_there;
_Bool ft_object_own = ft_own;
const int ft_object_chosen = ft_there ? 5 : 6;
