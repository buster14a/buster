// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Tags and enumerators that a parameter list declares (#6202, T4): their scope is the list, and the body of the function that it defines
// (C17 6.2.1p4). The file has other types and values under the same names, before and behind each function, and none of them changes.

#define PUT(e) (out[n] = (long)(e), n += 1)

struct ln_s { char a[3]; };
enum { LN_A = 5 };

// A definition, whose body has the list's names, and one between two blocks that declare the names again.
static int ln_body(struct ln_s { long b; long c; } *p) { return sizeof(struct ln_s) + sizeof *p; }
static int ln_constant(enum { LN_A = 7, LN_WIDE = 1l << 40 } x) { return LN_A + (int)(LN_WIDE >> 38) + (x == LN_A); }
static int ln_blocks(struct ln_s { long b[5]; } *p)
{
    int size = 0;
    { struct ln_s { char d[11]; }; size += sizeof(struct ln_s); }
    { enum { LN_A = 100 }; size += LN_A; }
    return size + sizeof(struct ln_s) + sizeof *p + LN_A;
}

// The same where the body is read later: held back, and expanded in its caller, whose own names are others.
static inline int ln_inline(struct ln_s { long b[2]; } *p, char (*q)[sizeof(struct ln_s)]) { return sizeof(struct ln_s) + sizeof *p + sizeof *q; }
static inline __attribute__((always_inline)) int ln_expanded(enum { LN_A = 9 } x, struct ln_s { char b[21]; } *p)
{
    return LN_A * 100 + sizeof(struct ln_s) + sizeof *p + (x == LN_A);
}
static int ln_caller(void)
{
    struct ln_s { char e[2]; } s;
    enum { LN_A = 1000 };
    const int called = ln_inline(0, 0) + ln_expanded(9, 0);
    return called + LN_A + sizeof(struct ln_s) + sizeof s;
}

// The enumerators have their types, too, which reach past int.
#define LN_TYPE(x) _Generic((x), int: 1, unsigned: 2, long: 3, unsigned long: 4, default: 5)
static int ln_types(enum { LN_L = 1l << 40, LN_N = -3 } x) { return LN_TYPE(LN_L) * 100 + LN_TYPE(LN_N) * 10 + LN_TYPE(x) + (int)(LN_L >> 40) + (LN_N < 0); }
static inline int ln_types_inline(enum { LN_U = 0xffffffffffffffffu } x) { return LN_TYPE(LN_U) * 10 + LN_TYPE(x) + (LN_U > 0); }

// Lists without a body: a prototype, a pointer to a function, a typedef, and one inside another list.
void ln_prototype(struct ln_s { long b[7]; } *p, char (*q)[sizeof(struct ln_s)], enum { LN_A = 11 } x);
static int (*ln_pointer)(struct ln_s { long b[8]; } *, enum { LN_A = 12 });
typedef int ln_type(struct ln_s { long b[9]; } *, enum { LN_A = 13 });
static int ln_nested(int (*p)(struct ln_s { long b[6]; } *, enum { LN_A = 14 }), struct ln_s *q)
{
    int (*r)(struct ln_s { long b[4]; } *) = 0;
    int ln_prototype_too(enum { LN_A = 15 } x);
    return (p == 0) + (r == 0) + sizeof(struct ln_s) + sizeof *q + LN_A;
}

// A list that declares the tag of an incomplete type, which its body completes, and tags that the file gives to another kind behind the
// functions that name them.
static int ln_completes(struct ln_later *p)
{
    struct ln_later { int a[3]; } own = { { 1, 2, 3 } };
    p = &own;
    return p->a[2] + sizeof *p;
}
static int ln_before(void)
{
    int (*p)(struct ln_other *) = 0;
    return p == 0;
}
static inline int ln_before_too(union ln_later *p, enum ln_other *q) { return (p == 0) + (q == 0); }
int ln_unread(struct ln_other *p);
union ln_later { char a[13]; };
union ln_other { char a[17]; };

// Old-style definitions. A tag in their declarations is the function's too, but clang doesn't let the body name it, so none does.
static int ln_old(p, x) struct ln_s { int a, b; } *p; enum ln_e { LN_OLD = 21 } x; { return sizeof *p + sizeof x + (p == 0); }
static int ln_old_nested(p) int (*p)(struct ln_s { int a; long b; } *); { return (p == 0) + sizeof(struct ln_s); }

int list_names_values(long *out)
{
    int n = 0;
    ln_type *typed = 0;
    PUT(ln_body(0));
    PUT(ln_constant(7));
    PUT(ln_blocks(0));
    PUT(ln_types(0));
    PUT(ln_types_inline(0));
    PUT(ln_caller());
    PUT(ln_nested(0, 0));
    PUT((ln_pointer == 0) + (typed == 0));
    PUT(ln_completes(0));
    PUT(ln_before());
    PUT(ln_before_too(0, 0));
    PUT(ln_unread(0));
    PUT(ln_old(0, 3));
    PUT(ln_old_nested(0));
    PUT(sizeof(struct ln_s));
    PUT(sizeof(union ln_later) + sizeof(union ln_other));
    PUT(LN_A);
    return n;
}
