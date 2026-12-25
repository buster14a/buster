// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Harness for function_truth.c: calls every form for every function twice. ft_absent is nowhere.
int printf(const char*, ...);

int ft_there(int x)
{
    return x + 1;
}

int ft_weak(int x)
{
    return x + 2;
}

int ft_takes(_Bool b)
{
    return b ? 10 : 20;
}

extern _Bool ft_object_there;
extern _Bool ft_object_own;
extern const int ft_object_chosen;

#define FT_DECLARE(f) \
    int f##_not(void); int f##_not_not(void); int f##_not_address(void); int f##_if(int x); int f##_if_else(int x); int f##_while(int x); \
    int f##_do(int x); int f##_for(int x); int f##_cond(int x); int f##_and(int x); int f##_and_right(int x); int f##_or(int x); \
    int f##_or_right(int x); int f##_cast(void); int f##_bool(void); _Bool f##_returned(void); int f##_argument(void); int f##_equal(void); \
    int f##_unequal(void); int f##_equal_first(void); int f##_unequal_first(int x); int f##_else(int x); int f##_else_first(int x); \
    int f##_called(int x); int f##_guarded(int x); int f##_variable(int x); int f##_deep(int a, int b, int c, int d); \
    int f##_between(int a, int b); int f##_either(int x); int f##_joined(int x); int f##_table(void);

#define FT_PRINT(f, x) \
    printf(#f " %d: %d %d %d %d %d %d %d %d %d %d", x, f##_not(), f##_not_not(), f##_not_address(), f##_if(x), f##_if_else(x), f##_while(x + 5), f##_do(x), f##_for(x), \
           f##_cond(x), f##_and(x)); \
    printf(" %d %d %d %d %d %d %d %d %d %d", f##_and_right(x), f##_or(x), f##_or_right(x), f##_cast(), f##_bool(), f##_returned(), f##_argument(), f##_equal(), \
           f##_unequal(), f##_equal_first()); \
    printf(" %d %d %d %d %d %d %d %d %d %d %d\n", f##_unequal_first(x), f##_else(x), f##_else_first(x), f##_called(x), f##_guarded(x), f##_variable(x), \
           f##_deep(x + 2, 3, 5, x), f##_between(x, 4), f##_either(x), f##_joined(x), f##_table());

FT_DECLARE(ft_there)
FT_DECLARE(ft_absent)
FT_DECLARE(ft_weak)
FT_DECLARE(ft_own)
FT_DECLARE(ft_own_weak)
FT_DECLARE(ft_static)

int main(void)
{
    for (int x = 0; x < 2; x += 1)
    {
        FT_PRINT(ft_there, x)
        FT_PRINT(ft_absent, x)
        FT_PRINT(ft_weak, x)
        FT_PRINT(ft_own, x)
        FT_PRINT(ft_own_weak, x)
        FT_PRINT(ft_static, x)
    }
    printf("%d %d %d\n", ft_object_there, ft_object_own, ft_object_chosen);
    return 0;
}
