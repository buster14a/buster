// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Scoped struct, union and enum tags (#5597): a tag definition in an inner block or function declares a new type that
// hides an outer tag until the scope ends. Earlier pointers keep the type they were declared with, later functions see
// the file-scope type unchanged, and lazy file-scope layouts wait until first use rather than being replaced in place.
// tag_scope_main.c prints every result; the values suite compares it with clang.

struct tag
{
    int v;
};

union un
{
    int i;
    char c;
};

struct TsLazy
{
    long a;
    int b;
};

enum TsE
{
    TS_E_A = 1,
    TS_E_B = 2,
};

long ts_local_struct_size(void)
{
    struct tag
    {
        char big[64];
    };
    return (long)sizeof(struct tag);
}

long ts_local_union_size(void)
{
    union un
    {
        double d[4];
    };
    return (long)sizeof(union un);
}

long ts_inner_block_shadow(void)
{
    struct s
    {
        int a;
    } v = { 2 };
    long x = 0;
    {
        struct s
        {
            long a, b;
        };
        x += (long)sizeof(struct s);
    }
    return x + (long)sizeof(struct s) + (long)v.a;
}

long ts_pointer_parameter(struct tag* p)
{
    struct tag
    {
        int w, v;
    } l = { 1, 2 };
    return (long)p->v * 10 + (long)l.v;
}

long ts_file_types_unchanged(void)
{
    return (long)sizeof(struct tag) + (long)sizeof(union un);
}

long ts_lazy_local_shadow(void)
{
    struct TsLazy
    {
        char big[33];
    } v = { { 0 } };
    return (long)sizeof(struct TsLazy) + (long)sizeof(v);
}

long ts_lazy_file_after(void)
{
    struct TsLazy v;
    v.a = 0;
    v.b = 0;
    return (long)sizeof(struct TsLazy);
}

long ts_before_and_after_block(void)
{
    long a = (long)sizeof(struct TsLazy);
    {
        struct TsLazy
        {
            int q;
        };
        a += (long)sizeof(struct TsLazy);
    }
    struct TsLazy z;
    return a + (long)sizeof z;
}

long ts_forward_local(void)
{
    struct TsFwd;
    struct TsFwd* p = 0;
    struct TsFwd
    {
        long a;
        char b;
    };
    struct TsFwd v = { 3, 4 };
    (void)p;
    return (long)sizeof(struct TsFwd) + (long)v.b;
}

long ts_enum_tag_shadow(void)
{
    long a = (long)sizeof(enum TsE) + TS_E_B;
    {
        enum TsE
        {
            TS_E_A = 10,
            TS_E_B = 20,
        };
        a += (long)sizeof(enum TsE) + TS_E_A + TS_E_B;
    }
    return a + (long)sizeof(enum TsE) + TS_E_A + TS_E_B;
}

long ts_nested_definition(void)
{
    struct Outer
    {
        struct Inner
        {
            int x;
        } in;
        int y;
    } o = { { 5 }, 6 };
    long result = 0;
    {
        struct Inner
        {
            long x, y;
        };
        result = (long)sizeof(struct Inner) + (long)sizeof(o) + (long)o.in.x + (long)o.y;
    }
    return result;
}
