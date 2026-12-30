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

struct uo_pair
{
    long a, b;
};

union uo_number
{
    int i;
    float f;
};

static struct uo_pair uo_pair_of(long a, long b)
{
    return (struct uo_pair){ a, b };
}

// Readers that look ahead: the elements of a list are counted, the types of all associations are compared, a string in a `_Generic` gives an
// array its size, and the step of a `for` is read behind the body. Each of them meets a use behind the declaration that it has skipped, and
// one in front of it, which has the file's UO_COUNT.
static int uo_ahead(long *out, int n)
{
    {
        int list[] = { sizeof(enum { UO_COUNT = 3 }), [UO_COUNT] = 5 };
        PUT(sizeof list * 100 + list[UO_COUNT]);
    }
    {
        int list[] = { [UO_COUNT] = sizeof(enum { UO_COUNT = 3 }), 7 };
        PUT(sizeof list * 100 + UO_COUNT);
    }
    {
        PUT(sizeof((short[]){ 1, sizeof(struct uo_tag { char bytes[4]; }), [sizeof(struct uo_tag)] = 5 }) * 100 + sizeof(struct uo_tag));
    }
    {
        const int value = _Generic((int (*)[3])0, char: sizeof(enum { UO_COUNT = 3 }), int (*)[UO_COUNT]: 11, default: 12);
        PUT(value * 100 + UO_COUNT);
    }
    {
        const int value = _Generic((int (*)[UO_COUNT])0, int (*)[UO_COUNT]: UO_COUNT, char (*)[sizeof(enum { UO_COUNT = 3 })]: 1, int (*)[UO_COUNT]: 2);
        PUT(value * 100 + UO_COUNT);
    }
    {
        char text[] = _Generic(1, int: "four", default: sizeof(enum { UO_COUNT = 3 }));
        PUT(sizeof text * 1000 + text[3] * 10 + UO_COUNT);
    }
    {
        static const char text[] = __builtin_choose_expr(0, sizeof(struct uo_tag { char bytes[6]; }), (_Generic(1, char: 1, int: "seventh")));
        PUT(sizeof text * 1000 + text[6] * 10 + sizeof(struct uo_tag));
    }
    {
        long sum = 0;
        for (int i = 0; i < 20; i += UO_COUNT, sum += sizeof(enum { UO_COUNT = 3 }))
        {
            sum = sum * 10 + UO_COUNT;
        }
        PUT(sum * 100 + UO_COUNT);
    }
    // The type of an expression is asked in front of its evaluation.
    {
        const struct uo_pair pairs[] = { n != 0 ? uo_pair_of(UO_COUNT, sizeof(enum { UO_COUNT = 3 })) : uo_pair_of(1, 2), { UO_COUNT } };
        PUT(pairs[0].a * 10000 + pairs[0].b * 100 + pairs[1].a);
    }
    {
        const long size = sizeof(__builtin_offsetof(struct uo_tag { char bytes[9]; int last; }, last));
        PUT(size * 100 + sizeof(struct uo_tag));
    }
    return n;
}

// The type of an initializer is inferred in front of its evaluation, and one that the initializer defines is one type.
static int uo_inferred(long *out, int n)
{
    {
        __auto_type sum = UO_COUNT * 10 + (int)sizeof(enum { UO_COUNT = 3 });
        PUT(sum * 100 + UO_COUNT);
    }
    {
        const long sum = ((union uo_number)(UO_COUNT * 10 + (int)sizeof(enum { UO_COUNT = 3 }))).i;
        PUT(sum * 100 + UO_COUNT);
    }
    {
        __auto_type own = (enum uo_own_enum { UO_OWN = 7 })UO_OWN;
        __auto_type pointer = (struct uo_own_tag { char bytes[8]; } *)0;
        PUT(_Generic(own, enum uo_own_enum: 1, default: 2) * 100 + _Generic(pointer, struct uo_own_tag *: 1, default: 2) * 10 + sizeof *pointer);
    }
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

static const int uo_file_list[] = { sizeof(enum { UO_FILE_COUNT = 16 }), [UO_FILE_COUNT] = 1 };
static const char uo_file_text[] = _Generic((int (*)[17])0, char: sizeof(enum { UO_FILE_SIZE = 17 }), int (*)[UO_FILE_SIZE]: "seventeen", default: "x");

// A tag and an ordinary name are two things.
static int uo_space = 7;
struct uo_both
{
    char bytes[40];
};
static const int uo_spaces = _Generic((int (*)[sizeof(int)])0, char: sizeof(struct uo_space { int a; }), int (*)[sizeof(struct uo_space)]: 2, default: 3);
static const int uo_both_list[] = { sizeof(enum { uo_both = 6 }), [uo_both] = 1 };

enum
{
    UO_AGAIN = 0,
};

__attribute__((overloadable)) static int uo_picked(int x)
{
    return x;
}
__attribute__((overloadable)) static int uo_picked(double x)
{
    return x > 0 ? -1 : -2;
}

struct uo_grid
{
    int m[9][9];
};

// Text that is read for its type, as a constant and for its code begins with the outer name each time, and the one that it defines stays.
static int uo_again(long *out, int n, int one)
{
    int a[2] = { 0, 1 };
    int *p = a;
    int x = 0;
    {
        // As a null pointer constant, typed and evaluated.
        const long type = _Generic((1 ? (void *)(UO_AGAIN + sizeof(enum { UO_AGAIN = 3 }) - 4) : (int *)0), int *: 1, void *: 2, default: 3);
        PUT(type * 10 + UO_AGAIN);
    }
    {
        const long step = (char *)((one ? p : (void *)(UO_AGAIN + sizeof(enum { UO_AGAIN = 3 }) - 4)) + 1) - (char *)p;
        PUT(step * 10 + UO_AGAIN);
    }
    {
        const long size = (long)sizeof(*(one ? p : (void *)(long)(0 * (__builtin_add_overflow(one, 5, &x) + x))));
        PUT(size);
    }
    {
        const long value = uo_picked((int)(UO_AGAIN + sizeof(enum { UO_AGAIN = 3 }))) * 10 + UO_AGAIN;
        const long size = sizeof(uo_picked(sizeof(enum { UO_PICKED = 5 }) * 0.5));
        PUT(value * 100 + size * 10 + UO_PICKED);
    }
    {
        int rows[20];
        __typeof__((int (*)[one + UO_AGAIN + sizeof(enum { UO_AGAIN = 3 })])0) first = (void *)rows, second = (void *)rows;
        PUT((sizeof *first + sizeof *second) * 10 + UO_AGAIN);
    }
    {
        __auto_type s = (struct uo_pair { int a, b; }){ UO_AGAIN + sizeof(enum { UO_AGAIN = 3 }) - 4, UO_AGAIN };
        struct uo_pair same = s;
        PUT(same.a * 10 + same.b);
    }
    {
        const unsigned long size = sizeof(__atomic_fetch_add(&x, (sizeof(enum { UO_ORDER = 3 }), 0), 0));
        const unsigned long free = sizeof(__atomic_is_lock_free(sizeof(enum { UO_FREE = 4 }), (void *)0));
        PUT(size * 1000 + free * 100 + UO_ORDER * 10 + UO_FREE);
    }
    {
        // An enumerator's value has the outer name in it, each time that it is read.
        const int known = __builtin_constant_p((int)sizeof(enum { UO_AGAIN = UO_AGAIN + 5 }));
        PUT(known * 10 + UO_AGAIN);
    }
    {
        const long type = _Generic(__sync_fetch_and_add(&a[UO_AGAIN * sizeof(enum { UO_AGAIN = UO_AGAIN + 7 })], UO_AGAIN), int: UO_AGAIN, default: 0);
        PUT(type);
    }
    {
        const unsigned long size = sizeof(({ int b = sizeof(enum { UO_INSIDE = 3 }); (void)b; (void)sizeof(struct uo_inside { char bytes[7]; }); (char (*)[UO_INSIDE + sizeof(struct uo_inside)])0; })[0]);
        PUT(size);
    }
    {
        const long offset = __builtin_offsetof(struct uo_grid, m[one + UO_AGAIN][sizeof(enum { UO_AGAIN = 3 })]);
        PUT(offset * 10 + UO_AGAIN);
    }
    {
        const long offset = __builtin_offsetof(struct uo_grid, m[one + sizeof(enum { UO_ROW = 2 })][UO_ROW * one]);
        PUT(offset);
    }
    {
        // The operands of an asm statement are typed at once and evaluated in an order of their own.
        long r;
        __asm__("" : "=r"(r) : "0"((long)UO_AGAIN + 2), "r"((long)sizeof(enum { UO_AGAIN = 3 })), "r"((long)UO_AGAIN));
        PUT(r * 10 + UO_AGAIN);
    }
    {
        long r;
        __asm__("leaq (%1,%2), %0" : "=r"(r) : "r"((long)UO_AGAIN + one), "r"((long)sizeof(enum { UO_AGAIN = 3 }) * 10));
        PUT(r * 10 + UO_AGAIN);
    }
    {
        // The specifiers are evaluated for each declarator, and a declarator's name isn't in scope in them.
        int m = 4;
        {
            __typeof__(int[m + one]) m, k;
            PUT((sizeof m + sizeof k) / sizeof(int));
        }
    }
    return n;
}

// A body that is read again is the same type.
static int uo_bodies(long *out, int n, int one)
{
    __auto_type plain = (struct { int a; }){ 1 };
    __auto_type other = &(union { int a; char c[8]; }){ 2 };
    __auto_type inner = ({ struct uo_outer { struct uo_inner { int a; } in[2]; } o = { { { 3 }, { 4 } } }; o.in[one]; });
    __auto_type nested = (struct { struct { int a; } in; union { int u; char c[4]; }; enum { UO_NESTED = 5 } e; }){ { 6 }, { 7 }, UO_NESTED };
    PUT(plain.a * 1000 + other->a * 100 + (long)sizeof *other * 10 + inner.a);
    PUT(nested.in.a * 100 + nested.u * 10 + (long)nested.e);
    long sum = 0;
    for (int i = 0; i < 2; i += 1)
    {
        __auto_type each = (struct uo_each { long a; }){ i + 1 };
        const struct uo_each same = each;
        sum = sum * 10 + same.a + (long)sizeof each;
    }
    PUT(sum);
    {
        // A tag that nothing in front of it declares, with its body behind it, in the same text or not.
        __auto_type later = (struct uo_later *)0;
        struct uo_later { int a; } object = { 8 };
        later = &object;
        __auto_type both = ({ struct uo_both_ways *p = 0; struct uo_both_ways { int a; } q = { 9 }; p = &q; *p; });
        PUT(later->a * 10 + both.a);
    }
    return n;
}

// A block behind a mention of the tag: 2 if that declared it, so that the block's structure is another type.
#define UO_OTHER(tag) ({ struct tag *p = 0; struct tag { int a; } object = { 0 }; (void)object; _Generic(p, struct tag *: 1, default: 2); })

// A tag that a part only names is declared there, and the type of an association is short.
static int uo_mentions(long *out, int n, int one)
{
    int x = 0;
    {
        const long size = sizeof((int[]){ sizeof(struct uo_m0 *), 1 });
        PUT(size * 10 + UO_OTHER(uo_m0));
    }
    {
        const long value = _Generic(one, int: 2, default: sizeof(struct uo_m1 *)) + _Generic(one, struct uo_m2 *: 5, int: 1);
        PUT(value * 100 + UO_OTHER(uo_m1) * 10 + UO_OTHER(uo_m2));
    }
    {
        const long size = sizeof(__atomic_fetch_add(&x, sizeof(struct uo_m3 *), 0));
        PUT(size * 10 + UO_OTHER(uo_m3));
    }
    for (int i = 0; i < one; i += sizeof(struct uo_m4 *))
    {
        x += UO_OTHER(uo_m4);
    }
    PUT(x);
    {
        const int value = _Generic(1u, enum { UO_SHORT = 5 }: sizeof(enum { UO_LONG = 19 }) + UO_SHORT, default: 9);
        PUT(value * 100 + UO_SHORT + UO_LONG);
    }
    return n;
}

int unread_operands_values(long *out);

int unread_operands_values(long *out)
{
    int n = 0;
    n = uo_sizes(out, n);
    n = uo_choices(out, n);
    n = uo_order(out, n);
    n = uo_ahead(out, n);
    n = uo_inferred(out, n);
    n = uo_again(out, n, n / n);
    n = uo_bodies(out, n, n / n);
    n = uo_mentions(out, n, n / n);
    PUT(uo_size * 10000 + uo_file_size);
    PUT(sizeof uo_file_list * 10000 + sizeof uo_file_text * 100 + UO_FILE_SIZE + uo_file_list[UO_FILE_COUNT]);
    int three[3] = { 1, 2, n / 9 };
    PUT(uo_list(three, 4));
    PUT((uo_spaces * 10 + uo_space) * 1000 + sizeof uo_both_list + sizeof(struct uo_both));
    return n;
}
