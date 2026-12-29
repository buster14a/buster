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

// `struct T;` alone declares another type in its scope (C17 6.7.2.3p7), so what comes between it and the type's members is of
// that one, not of the file's (#6299).
long ts_declared_again(void)
{
    struct TsLazy;
    struct holder
    {
        struct TsLazy* p;
    } h;
    struct TsLazy
    {
        int b;
        long a;
    } v = { 5, 6 };
    h.p = &v;
    long r = h.p->a * 100 + h.p->b * 10;
    {
        struct TsLazy;
        typedef struct TsLazy T;
        struct TsLazy
        {
            char c[3], a;
        };
        T w = { { 1, 2, 3 }, 4 };
        r += w.a + (long)sizeof(T) * 1000;
    }
    return r;
}

long ts_union_declared_again(void)
{
    union un;
    union un* p = 0;
    union un
    {
        char q[5];
        long i;
    } v = { .i = 7 };
    p = &v;
    return p->i * 100 + (long)sizeof(*p);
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

// The braces of a type or of an initializer are no block: a tag defined inside them is the function's, until its block ends (#6202).
long ts_defined_in_braces(void)
{
    enum
    {
        COUNT = sizeof(struct tag {
            char big[5];
        }),
    };
    struct TsWidths
    {
        int before;
        int width : sizeof(union un {
            char big[7];
        });
        struct __attribute__((packed))
        {
            char first;
            int width : sizeof(struct TsDeep {
                char big[9];
            });
        } inner;
    };
    int list[2][2] = { { 1 }, { 2, sizeof(struct TsLazy { char big[11]; }) } };
    const int literal = (int){ sizeof(enum TsE { TS_E_C = 1000 }) };
    long result = 0;
    {
        int block = 1;
        result = block + COUNT + literal;
    }
    if (list[1][0] == 2)
    {
        struct tag
        {
            char big[100];
        };
        result = result * 1000 + (long)sizeof(struct tag);
    }
    result = result * 100 + (long)sizeof(struct tag) + TS_E_C;
    return result * 10000 + (long)sizeof(union un) * 1000 + (long)sizeof(struct TsDeep) * 100 + (long)sizeof(struct TsLazy) + list[1][1];
}

// A constant is tried by a first reader, and by a second one where that gives up, as it does for a floating constant. What the trial has declared
// is taken back, so the second one finds the names as they were in front of it, and what follows finds them declared once (#6202).
long ts_read_again(long x)
{
    enum
    {
        FIRST = (int)(1.5 * 2) + sizeof(struct tag) + sizeof(struct tag {
            char big[5];
        }) + sizeof(struct tag),
    };
    struct tag t;
    long result = FIRST * 100 + (long)sizeof t;
    {
        struct tag
        {
            char big[9];
        } inner;
        result = result * 100 + (long)sizeof inner;
    }
    if (x)
    {
        enum
        {
            SECOND = (int)(1.5 * 2) + sizeof(union un {
                char big[7];
            }),
        };
        {
            x = (long)sizeof(union un);
        }
        result = result * 100 + SECOND + x;
    }
    return result * 100 + (long)sizeof(union un) + (long)sizeof t;
}

// Two functions whose tokens lie in the same buffer, one behind the other, with braces of other kinds at the same places. What is known about the
// first one's braces says nothing about those of the second (#6202).
long ts_braces_of_the_function_before(long x)
{
    if (x)
    {
        enum
        {
            BEFORE = (int)(1.5 * 2) + sizeof(struct tag {
                char big[5];
            }),
        };
        {
            x = (long)sizeof(struct tag);
        }
        x += BEFORE * (long)sizeof(struct tag);
    }
    return x * 100 + (long)sizeof(struct tag);
}

long ts_braces_of_the_function_behind(long x)
{
    long list[2][2] = { { sizeof(struct tag {
                            char big[5];
                        }) },
                        { sizeof(struct tag), x } };
    {
        long inner[] = { sizeof(struct tag {
            char big[11];
        }) };
        x = (long)sizeof(struct tag) + inner[0];
    }
    return (list[1][0] * 100 + x) * 100 + (long)sizeof(struct tag);
}

// The size of a member is looked at while nothing reads the struct that it is in.
long ts_member_of_a_cast(long x)
{
    const long cast = (__typeof__(_Alignof(struct {
        char first;
        char member[sizeof(struct TsMember {
            char big[6];
        })];
        int last;
    })))(3 + x);
    return cast * 100 + (long)sizeof(struct TsMember);
}
