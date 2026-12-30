// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Operands that nothing evaluates, with a tag or an enumerator in a part that decides nothing about their type or value: the list of a compound
// literal, an association that `_Generic` doesn't pick, the operand that __builtin_choose_expr leaves out. The name is in scope behind it up to the
// end of the block all the same (C17 6.2.1p4, p7), and what stands in front of it means the outer one (#6202, T4).
// unread_operands_main.c prints the values; the values suite builds it with clang.

#define PUT(e) (out[n] = (long)(e), n += 1)

struct uo_tag
{
    char bytes[50];
};

enum
{
    UO_COUNT = 60
};

// Each one is a block of its own: the operand, and then what the name means.
#define NAMES(context, operand)                                                                                                            \
    {                                                                                                                                      \
        const long before = (long)sizeof(struct uo_tag) * 100 + UO_COUNT;                                                                  \
        const long value = (long)(context(operand(sizeof(struct uo_tag { char bytes[5]; }) + sizeof(enum { UO_COUNT = 6 }))));             \
        PUT(((before * 100 + value) * 100 + (long)sizeof(struct uo_tag)) * 100 + UO_COUNT);                                                \
    }

#define LITERAL(e) ((int[]){ 1, e })[1]
#define MEMBER(e) ((struct { int number; char byte; }){ e }).byte
#define NESTED(e) sizeof(((int[2][2]){ { 1, 2 }, { e } })[1])
#define OTHER_TYPE(e) _Generic(1, char: e, default: 'a')
#define OTHER_BEHIND(e) _Generic(1, int: 2, default: e)
#define LEFT_OUT(e) __builtin_choose_expr(1, 3, e)
#define LEFT_OUT_FIRST(e) __builtin_choose_expr(0, e, 4)

#define SIZE(e) sizeof(e)
#define SIZE_OF_TYPE(e) sizeof(__typeof__(e))
#define CONTROL(e) _Generic((e), int: 1, char: 2, unsigned long: 3, default: 4)
#define CONSTANT(e) __builtin_constant_p(e) * 0
#define DEAD(e) (1 ? 7 : (long)(e))
#define TAKEN(e) (e)

static int uo_sizes(long *out, int n)
{
    NAMES(SIZE, LITERAL)
    NAMES(SIZE, MEMBER)
    NAMES(SIZE, NESTED)
    NAMES(SIZE, OTHER_TYPE)
    NAMES(SIZE, OTHER_BEHIND)
    NAMES(SIZE_OF_TYPE, LITERAL)
    NAMES(SIZE_OF_TYPE, MEMBER)
    NAMES(CONTROL, LITERAL)
    NAMES(CONTROL, MEMBER)
    NAMES(CONTROL, NESTED)
    NAMES(TAKEN, OTHER_TYPE)
    NAMES(TAKEN, OTHER_BEHIND)
    NAMES(DEAD, LITERAL)
    NAMES(DEAD, OTHER_TYPE)
    NAMES(CONSTANT, LITERAL)
    NAMES(CONSTANT, OTHER_BEHIND)
    return n;
}

static int uo_choices(long *out, int n)
{
    NAMES(SIZE, LEFT_OUT)
    NAMES(SIZE, LEFT_OUT_FIRST)
    NAMES(CONTROL, LEFT_OUT)
    NAMES(TAKEN, LEFT_OUT)
    NAMES(TAKEN, LEFT_OUT_FIRST)
    return n;
}

// A name in front of its declaration in one association, and behind it in another one.
static int uo_order(long *out, int n)
{
    {
        const int value = _Generic(1, int: UO_COUNT, default: sizeof(enum { UO_COUNT = 8 }));
        PUT(value * 100 + UO_COUNT);
    }
    {
        const int value = _Generic(1, char: sizeof(enum { UO_COUNT = 9 }), default: UO_COUNT);
        PUT(value * 100 + UO_COUNT);
    }
    {
        char bytes[_Generic(1, char: sizeof(enum { UO_COUNT = 11 }), default: UO_COUNT) + UO_COUNT];
        PUT(sizeof bytes * 100 + UO_COUNT);
    }
    if (sizeof(((int[]){ 1, sizeof(struct uo_tag { char bytes[12]; }) })[1]) == 4)
        PUT(sizeof(struct uo_tag));
    PUT(sizeof(struct uo_tag));
    return n;
}

// The list of a definition, whose names are the body's: a tag in the operand of a parameter's type, and an enumerator in a size.
static int uo_list(int *a, unsigned long b);
static int uo_list(int a[sizeof((int[]){ sizeof(enum { UO_LIST = 2 }) })], __typeof__(sizeof(struct uo_own { char bytes[15]; })) b)
{
    return (int)sizeof(struct uo_own) * 100 + a[UO_LIST] * 10 + (int)b;
}

// At file scope the name goes on to the end of the file.
static const unsigned long uo_size = sizeof(((int[]){ 1, sizeof(struct uo_file { char bytes[13]; }) + sizeof(enum { UO_FILE = 14 }) })[1]);
static const unsigned long uo_file_size = sizeof(struct uo_file) * 100 + UO_FILE;

int unread_operands_values(long *out);

int unread_operands_values(long *out)
{
    int n = 0;
    n = uo_sizes(out, n);
    n = uo_choices(out, n);
    n = uo_order(out, n);
    PUT(uo_size * 10000 + uo_file_size);
    int three[3] = { 1, 2, n / 9 };
    PUT(uo_list(three, 4));
    return n;
}
