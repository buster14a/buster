// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Ordinary __func__, __FUNCTION__ and __PRETTY_FUNCTION__ name, type and static-initializer semantics (#5561).
// Every function returns its own function-name array or a check of its size, array type, block identity and
// static-initializer relocations. Defined behavior only: all functions run to completion and print via
// func_name_main.c.

#include <stddef.h>
#include <string.h>

#define CURRENT_FN_NAME __func__

struct FnRecord
{
    const char *name;
    size_t len;
};

const char *fn_plain(void)
{
    return __func__;
}

const char *fn_function(void)
{
    return __FUNCTION__;
}

const char *fn_with_params(int x, const char *fallback)
{
    return x > 0 ? __func__ : fallback;
}

const char *fn_static_initializer_name(void)
{
    static const char *const where = __func__;
    return where;
}

int fn_type_checks(void)
{
    int ok = 1;
    ok &= sizeof __func__ == sizeof "fn_type_checks";
    ok &= sizeof(__func__) == sizeof __FUNCTION__;
    ok &= sizeof __func__[0] == 1;
    ok &= sizeof(&__func__) == sizeof(void *);
    ok &= sizeof *(&__func__) == sizeof __func__;
    ok &= _Alignof(__func__) == 1;
    ok &= _Alignof(__func__[0]) == 1;
    ok &= __func__[0] == 'f';
    ok &= __func__[sizeof __func__ - 1] == '\0';
    ok &= strlen(__func__) + 1 == sizeof __func__;
    ok &= _Generic(__func__, const char *: 1, default: 0);
    ok &= _Generic(__func__, char *: 1, default: 0) == 0;
    ok &= _Generic(&__func__, const char (*)[15]: 1, default: 0);
    ok &= _Generic(&__func__, char (*)[15]: 1, default: 0) == 0;
    ok &= _Generic(&__func__[0], const char *: 1, default: 0);
    ok &= _Generic(__func__[0], char: 1, default: 0);
    typedef __typeof__(__func__) FnNameArray;
    ok &= sizeof(FnNameArray) == sizeof __func__;
    return ok;
}

int fn_scope_checks(void)
{
    const char *a = __func__;
    int ok = 1;
    {
        const char *b = __func__;
        ok &= b == a;
    }
    {
        const char *c = __FUNCTION__;
        ok &= c == a;
    }
    {
        const char *d = __func__ + 3;
        ok &= strcmp(d, "scope_checks") == 0;
    }
    ok &= &__func__[0] == a;
    ok &= (const void *)&__func__ == (const void *)a;
    return ok;
}

int fn_static_init_checks(void)
{
    static const char *const where = __func__;
    static const char *const table[] = { __func__, __func__ + 3, __FUNCTION__ };
    static const char (*const arrp)[22] = &__func__;
    static const struct FnRecord rec = { __func__, sizeof __func__ };
    static const char *const conditional = 1 ? __func__ : "else";
    static const char *const other = 0 ? __func__ : "else";
    static const char *const last = &__func__[sizeof __func__ - 1];
    static int lens[sizeof __func__];
    int ok = 1;
    ok &= where == __func__;
    ok &= table[0] == __func__;
    ok &= strcmp(table[1], "static_init_checks") == 0;
    ok &= table[2] == __func__;
    ok &= arrp == &__func__;
    ok &= sizeof *arrp == sizeof __func__;
    ok &= (*arrp)[0] == 'f';
    ok &= rec.name == __func__;
    ok &= rec.len == sizeof __func__;
    ok &= conditional == __func__;
    ok &= strcmp(other, "else") == 0;
    ok &= last == __func__ + sizeof __func__ - 1 && *last == '\0';
    ok &= sizeof lens == sizeof __func__ * sizeof(int);
    {
        static const char *const inner = __func__ + 3;
        ok &= strcmp(inner, "static_init_checks") == 0;
        ok &= inner == where + 3;
    }
    return ok;
}

int fn_size_constant_contexts(void)
{
    static int count[sizeof __func__];
    enum { NAME_LEN = sizeof __func__, CHAR_LEN = sizeof __func__[0] };
    int ok = 1;
    ok &= NAME_LEN == (int)sizeof __func__;
    ok &= CHAR_LEN == 1;
    ok &= sizeof count == sizeof __func__ * sizeof(int);
    return ok;
}

int fn_block_static_checks(void)
{
    const char *r = 0;
    {
        static const char *const p = __func__;
        r = p;
    }
    if (r != __func__)
    {
        return 0;
    }
    {
        static const char *const q = __FUNCTION__;
        if (q != __func__)
        {
            return 0;
        }
    }
    return 1;
}

int fn_macro_checks(void)
{
    const char *a = CURRENT_FN_NAME;
    return strcmp(a, "fn_macro_checks") == 0 && strcmp(__FUNCTION__, a) == 0 && sizeof __func__ == sizeof "fn_macro_checks";
}

int fn_distinct_a(void)
{
    return strcmp(__func__, "fn_distinct_a") == 0 && sizeof __func__ == sizeof "fn_distinct_a";
}

int fn_distinct_b(void)
{
    return strcmp(__func__, "fn_distinct_b") == 0 && sizeof __func__ == sizeof "fn_distinct_b";
}

int fn_pretty_checks(void)
{
    static const char *const saved = __PRETTY_FUNCTION__;
    int ok = 1;
    ok &= __PRETTY_FUNCTION__ != 0;
    ok &= __PRETTY_FUNCTION__[0] != '\0';
    ok &= strstr(__PRETTY_FUNCTION__, "fn_pretty_checks") != 0;
    ok &= strstr(saved, "fn_pretty_checks") != 0;
    ok &= saved == __PRETTY_FUNCTION__;
    ok &= strlen(__PRETTY_FUNCTION__) >= strlen("fn_pretty_checks");
    ok &= sizeof __PRETTY_FUNCTION__ >= sizeof "fn_pretty_checks";
    return ok;
}

int this_is_a_long_function_name_for_the_wavefront_func_name_semantics_slice_5561(void)
{
    int ok = 1;
    ok &= strcmp(__func__, "this_is_a_long_function_name_for_the_wavefront_func_name_semantics_slice_5561") == 0;
    ok &= sizeof __func__ == sizeof "this_is_a_long_function_name_for_the_wavefront_func_name_semantics_slice_5561";
    ok &= strcmp(__FUNCTION__, __func__) == 0;
    return ok;
}
