// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

void die(void) __attribute__((noreturn));
void resume(void);
typedef void (*NoReturn)(void) __attribute__((noreturn));

int call_selection(int x)
{
    switch (x)
    {
        case 0:
            _Generic(x, int: ({ NoReturn local = die; local; }), default: resume)();
            __attribute__((fallthrough));
            x++;
        case 1:
            __builtin_choose_expr(1, ({ NoReturn local = die; local; }), resume)();
            __attribute__((fallthrough));
            x++;
        case 2:
            return x;
    }
    return 0;
}
