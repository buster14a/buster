// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Expressions that the engine can read more than once: a reader of integers takes most constants, and another one starts again where that stops,
// as at a floating constant or a comparison of two. A tag or an enumerator is in scope behind its declaration (C17 6.2.1p7), so what stands in
// front of it means the outer one in each reading, and what follows in the block means the new one (#6202, T4).
// read_again_main.c prints the values; the values suite builds it with clang.

#define PUT(e) (out[n] = (long)(e), n += 1)

struct ra_size
{
    char bytes[93];
};

enum
{
    RA_COUNT = 50
};

static int ra_arrays(long *out, int n)
{
    {
        static char a[(int)(sizeof(struct ra_size) * 1.0) + sizeof(struct ra_size { char bytes[5]; })];
        PUT(sizeof a);
        PUT(sizeof(struct ra_size));
    }
    {
        char a[(int)(1.0 * RA_COUNT) + sizeof(enum { RA_COUNT = 3 })];
        PUT(sizeof a);
        PUT(RA_COUNT);
    }
    {
        char a[RA_COUNT + sizeof(enum { RA_COUNT = 3 })][RA_COUNT];
        PUT(sizeof a);
    }
    PUT(sizeof(struct ra_size) + RA_COUNT);
    return n;
}

static int ra_constants(long *out, int n, int chosen)
{
    {
        enum
        {
            RA_SUM = (int)(sizeof(struct ra_size) * 1.0) + sizeof(struct ra_size { char bytes[5]; })
        };
        PUT(RA_SUM);
    }
    {
        switch (chosen)
        {
            case (int)(sizeof(struct ra_size) * 1.0) + sizeof(struct ra_size { char bytes[5]; }):
                PUT(1);
                break;
            default:
                PUT(2);
        }
    }
    {
        struct
        {
            unsigned bits : (int)(RA_COUNT * 0.5) + (int)sizeof(enum { RA_COUNT = 3 });
        } s = { ~0u };
        PUT(s.bits);
        PUT(RA_COUNT);
    }
    {
        int a[60] = { [(int)(RA_COUNT * 1.0) + sizeof(enum { RA_COUNT = 3 })] = 7, 8 };
        PUT(a[54] * 10 + a[55]);
    }
    return n;
}

// The block goes on with what an initializer declares.
static int ra_objects(long *out, int n)
{
    {
        static int x = (int)sizeof(struct ra_size) + (1.5 > 1) + (int)sizeof(struct ra_size { char bytes[5]; });
        PUT(x);
        PUT(sizeof(struct ra_size));
    }
    {
        static double x = 1.0 * RA_COUNT + sizeof(enum { RA_COUNT = 3 });
        PUT(x);
        PUT(RA_COUNT);
    }
    {
        static const int x[] = { RA_COUNT, (int)sizeof(enum { RA_COUNT = (int)sizeof(struct ra_size) }), RA_COUNT, (int)sizeof(struct ra_size { char bytes[5]; }) };
        PUT(x[0] * 1000 + x[1] * 100 + x[2]);
        PUT(RA_COUNT * 10 + (long)sizeof(struct ra_size));
    }
    {
        const long x[2] = { (long)(RA_COUNT * 1.0) + sizeof(enum { RA_COUNT = 3 }), RA_COUNT };
        PUT(x[0] * 10 + x[1]);
    }
    return n;
}

// Text that is read more than once in the header and in the body of a statement, which ends what it declares, then an object and a statement
// that declares something, too: were the first reading's marks left, the end of the second statement would take the object back.
#define RA_STATEMENTS(name, specifiers)                                                                                                    \
    specifiers long name(int a)                                                                                                            \
    {                                                                                                                                      \
        long sum = 0;                                                                                                                      \
        if (sizeof(char[a + sizeof(struct ra_size { char bytes[5]; })]) == 7)                                                              \
            sum = sizeof(struct ra_size);                                                                                                  \
        int first = 3;                                                                                                                     \
        while (((char (*)[a + sizeof(enum { RA_COUNT = 9 })])0 == 0) && sum < 20)                                                          \
            sum += RA_COUNT + sizeof(char[a + sizeof(enum { RA_COUNT = 4 })]) + RA_COUNT;                                                  \
        int second = 4;                                                                                                                    \
        for (int i = 0; i < 2; i += 1)                                                                                                     \
            if (a)                                                                                                                         \
                sum += ({                                                                                                                  \
                    char bytes[a + sizeof(struct ra_size { char bytes[6]; })];                                                             \
                    if (sizeof(char (*)[a + sizeof(enum { RA_COUNT = 2 })]) == 8)                                                          \
                        bytes[0] = RA_COUNT;                                                                                               \
                    int inner = bytes[0] * 100;                                                                                            \
                    if (sizeof(enum { RA_COUNT = 1 }) == 4)                                                                                \
                        inner += RA_COUNT;                                                                                                 \
                    inner * 10 + (int)sizeof bytes;                                                                                        \
                });                                                                                                                        \
        int third = 5;                                                                                                                     \
        if (_Generic((char (*)[sizeof(struct ra_size { char bytes[7]; })])0, char (*)[7]: 1, default: 0))                                  \
            sum = sum * 10 + sizeof(struct ra_size);                                                                                       \
        return (sum * 1000 + first * 100 + second * 10 + third) * 10000 + RA_COUNT * 100 + sizeof(struct ra_size);                         \
    }
RA_STATEMENTS(ra_statements, static)
RA_STATEMENTS(ra_statements_expanded, static inline __attribute__((always_inline)))

// The same with sizes that the optimizer takes, too.
static long ra_constant_statements(int a)
{
    long sum = 0;
    if (sizeof (char[sizeof(struct ra_size { char bytes[5]; })]){ 0 } == 5)
        sum = sizeof(struct ra_size);
    int first = 3;
    while (sizeof(*(char (*)[sizeof(enum { RA_COUNT = 9 })])0) == 4 && sum < 20)
        sum += RA_COUNT + sizeof((char[sizeof(enum { RA_COUNT = 4 })]){ 1, 2 }) + RA_COUNT;
    int second = 4;
    for (int i = 0; i < 2; i += 1)
        if (a)
            sum += ({
                if (sizeof (char[sizeof(struct ra_size { char bytes[6]; })]){ 0 } == 6)
                    sum += sizeof(struct ra_size);
                int inner = (int)sizeof(struct ra_size);
                if (sizeof(enum { RA_COUNT = 1 }) == 4)
                    inner += RA_COUNT;
                inner;
            });
    int third = 5;
    if (_Generic((char (*)[sizeof(struct ra_size { char bytes[7]; })])0, char (*)[7]: 1, default: 0))
        sum = sum * 10 + sizeof(struct ra_size);
    return (sum * 1000 + first * 100 + second * 10 + third) * 10000 + RA_COUNT * 100 + sizeof(struct ra_size);
}

// Operands whose end and whose type take a reading each, and those that aren't evaluated or not taken.
static int ra_operands(long *out, int n, int a)
{
    {
        const long x = sizeof (char[sizeof(struct ra_size) + sizeof(struct ra_size { char bytes[5]; })]){ 0 } + a;
        PUT(x);
        PUT(sizeof(struct ra_size));
    }
    {
        PUT(sizeof(__typeof__((char[RA_COUNT + sizeof(enum { RA_COUNT = 3 })]){ 0 })) + RA_COUNT);
    }
    {
        const long x = _Generic((struct ra_size { char bytes[5]; } *)0, char *: 1, default: a) * 100L;
        PUT(x + (long)sizeof(struct ra_size));
    }
    {
        const long x = sizeof(((struct ra_size { char bytes[5]; } *)0)->bytes) * 100;
        PUT(x + (long)sizeof(struct ra_size));
    }
    {
        const long x = __builtin_choose_expr(1, a, sizeof(struct ra_size { char bytes[5]; })) * 100L;
        PUT(x + (long)sizeof(struct ra_size));
    }
    {
        const long x = __builtin_choose_expr(0, sizeof(enum { RA_COUNT = 3 }), RA_COUNT + a);
        PUT(x * 100 + RA_COUNT);
    }
    return n;
}

int read_again_values(long *out);
int read_again_values(long *out)
{
    int n = ra_arrays(out, 0);
    n = ra_constants(out, n, 98);
    n = ra_objects(out, n);
    n = ra_operands(out, n, 2);
    PUT(ra_statements(2));
    PUT(ra_statements_expanded(2));
    PUT(ra_constant_statements(2));
    return n;
}
