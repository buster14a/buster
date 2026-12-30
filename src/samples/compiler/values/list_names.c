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

// Sizes that a function computes at its entry, where its list is read again. What stands behind the call is declared like the rest, for the
// body and for the parameters behind it.
static int ln_count(int a) { return a; }
static int ln_entry(int (*p)[ln_count(3) + sizeof(enum { LN_A = 2 })]) { return LN_A * 100 + sizeof *p; }
static int ln_entry_tag(int (*p)[ln_count(3) + sizeof(struct ln_s { int b; })]) { struct ln_s s = { 5 }; return s.b * 100 + sizeof *p; }
static int ln_entry_other_kind(char (*p)[sizeof(enum ln_s { LN_A = 46 }) + sizeof(enum ln_s) + ln_count(1)]) { return LN_A * 100 + sizeof(enum ln_s) * 10 + sizeof *p; }
static int ln_entry_both(char (*p)[sizeof(struct ln_s) + sizeof(enum ln_s { LN_A = 45 }) + ln_count(1)]) { return LN_A * 100 + sizeof(enum ln_s) * 10 + sizeof *p; }
static int ln_entry_next(char (*p)[ln_count(1) + sizeof(struct ln_s { char b[6]; })], char (*q)[sizeof(struct ln_s) + LN_A]) { return sizeof *p * 100 + sizeof *q; }
static int ln_entry_choice(int m, char (*p)[m ? ln_count(4) : sizeof(enum { LN_A = 31 })]) { return LN_A * 100 + sizeof *p; }
static int ln_entry_only(int n, int p[ln_count(2) + sizeof(enum { LN_A = 32 })]) { return LN_A + n; }
static int ln_entry_value(struct ln_s { long b; } p, char (*q)[ln_count(2)]) { struct ln_s s = p, *t = &p; return s.b * 10 + t->b + sizeof *q; }
static int ln_entry_again(struct ln_s { long b; } *p, int m, char (*q)[ln_count(2)])
{
    struct ln_s s = { m };
    return m > 3 ? p->b + sizeof *q : ln_entry_again(&s, m + 1, q) + 1;
}
static inline int ln_entry_inline(char (*p)[ln_count(3) + sizeof(enum { LN_A = 34 })]) { return LN_A * 100 + sizeof *p; }
static inline __attribute__((always_inline)) int ln_entry_expanded(char (*p)[ln_count(3) + sizeof(enum { LN_A = 35 })]) { return LN_A * 100 + sizeof *p; }
static int ln_entry_old(p, m) char (*p)[sizeof(struct ln_s { char b[7]; }) + ln_count(1)]; int m; { return sizeof *p + m; }
void ln_entry_prototype(char (*p)[ln_count(1) + sizeof(struct ln_s { char b[6]; })], char (*q)[sizeof(struct ln_s) + LN_A]);
// The tag is the list's, though the file has one of the name behind it.
static int ln_entry_later(union ln_after *p, char (*q)[ln_count(1) + sizeof(union ln_after { long b[2]; })]) { return sizeof *p * 100 + sizeof *q; }
union ln_after { char c; };
static int ln_entry_other(struct ln_after_too *p, int q[ln_count(4)]) { return p == 0; }
union ln_after_too { char c; };

// A list is one scope, whatever parentheses a tag has in it, and a list inside it is another one.
static int ln_parens(union ln_t *p, char (*q)[sizeof(union ln_t { short b[9]; })]) { return sizeof *p * 100 + sizeof *q; }
static int ln_parens_nested(int p[sizeof(struct ln_s { long b[4]; })], int (*q)(struct ln_s { char c; } *), int (*r)(enum ln_s { LN_A = 8 } *))
{
    return sizeof(struct ln_s) + LN_A;
}
static int ln_parens_old(p, q) union ln_t *p; char (*q)[sizeof(union ln_t { short b[3]; })]; { return sizeof *p * 100 + sizeof *q; }

// What a prototype's or a pointer's sizes define in a block isn't the block's.
static int ln_block_sizes(void)
{
    int ln_sized(char p[sizeof(enum { LN_A = 71 })], char (*q)[ln_count(1) + sizeof(struct ln_s { char b[66]; })]);
    int (*p)(char (*q)[sizeof(struct ln_s { char b[67]; })], char (*r)[ln_count(1) + sizeof(enum { LN_A = 72 })]) = 0;
    int ln_sized_too(char (*p)[ln_count(1) + ({ enum { LN_A = 73 }; ln_count(LN_A); })], char (*q)[sizeof(char[LN_A]) + sizeof(enum { LN_A = 74 })]);
    const int size = sizeof(struct ln_block { int a; });
    int (*r)(struct ln_block { char c; } *) = 0;
    return (p == 0) * 100 + sizeof(struct ln_s) * 10 + LN_A + (size + sizeof(struct ln_block) + (r == 0)) * 1000;
}

// A block's own names, in front of a file's and of a list that reads the file's at its entry.
static int ln_block_first(int m)
{
    enum { LN_LATE = 4 };
    struct ln_late { int a; } s = { m };
    return s.a + LN_LATE;
}
enum { LN_LATE = 9 };
struct ln_late { char c[12]; };
static int ln_entry_file(char (*p)[ln_count(4) > 2 ? LN_LATE : 5], char (*q)[ln_count(4) > 2 ? sizeof(struct ln_late) : 5]) { return sizeof *p * 100 + sizeof *q; }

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
    PUT(ln_entry(0));
    PUT(ln_entry_tag(0));
    PUT(ln_entry_both(0));
    PUT(ln_entry_other_kind(0));
    PUT(ln_entry_next(0, 0));
    PUT(ln_entry_choice(0, 0));
    PUT(ln_entry_choice(1, 0));
    PUT(ln_entry_only(1, 0));
    PUT(((int (*)(long, void *))ln_entry_value)(9, 0));
    PUT(ln_entry_again(0, 0, 0));
    PUT(ln_entry_inline(0));
    PUT(ln_entry_expanded(0));
    PUT(ln_entry_old(0, 100));
    PUT(ln_entry_later(0, 0));
    PUT(ln_entry_other(0, 0));
    PUT(ln_parens(0, 0));
    PUT(ln_parens_nested(0, 0, 0));
    PUT(ln_parens_old(0, 0));
    PUT(ln_block_sizes());
    PUT(ln_block_first(1));
    PUT(ln_entry_file(0, 0));
    PUT(sizeof(struct ln_s) * 100 + LN_A);
    return n;
}
