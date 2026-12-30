// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// A string literal is one array with one address (C17 6.4.5p6), also where a constant expression asks for the value of a `const` object whose initializer
// has it, and that initializer is read again (#7010). Each function compares two ways to one literal, never two literals. The answers and the texts are
// clang's. That a `const` object's value counts as a constant is an extension of its own, which gcc has for some of these forms.
#include <stdio.h>
#include <string.h>

struct S
{
    const char* a;
    int n;
    const char* b;
};

typedef const char text;

struct N
{
    int k;
    struct S s[2];
    const char* z;
};

union U
{
    const char* a;
    long l;
};

static const char* const global = "global";
static const struct S globals[] = { { "g0", 1, "g1" }, { "g2", 2, "g3" } };
static const char array[] = "array";

static unsigned long hash = 5381u;

static void show(const char* name, int same, const char* text)
{
    for (const char* p = text; *p != 0; ++p)
    {
        hash = hash * 33u + (unsigned char)*p;
    }
    printf("%s %d %zu\n", name, same, strlen(text));
}

#define LONG "a text that is longer than a vector of 64 bytes, and so it is copied in another way than one that fits"

static void scalars(void)
{
    const char* const t = "scalar";
    static const char* k = t;
    show("automatic", k == t, k);
    static const char* const s = "static scalar";
    static const char* ks = s;
    show("static", ks == s, ks);
    const char* const u = t;
    static const char* ku = u;
    show("through another", (ku == t) + 2 * (ku == u) + 4 * (ku == k), ku);
    const char* const v = &"behind"[2];
    static const char* kv = v - 1;
    show("inside", kv + 1 == v, kv);
    const char* const w = "adjacent" " " "pieces" "\n";
    static const char* kw = w;
    show("adjacent", kw == w, kw);
    const char* const l = LONG;
    static const char* kl = l;
    show("long", kl == l, kl);
    const char* const e = "\x41\101\t\"";
    static const char* ke = e;
    show("escapes", ke == e, ke);
    const char (*const p)[6] = &"whole";
    static const char (*kp)[6] = p;
    show("whole array", kp == p, *kp);
    const char* const c = 1 ? "chosen" : "other";
    static const char* kc = c;
    show("chosen", kc == c, kc);
    const char* const a = "first", * const b = "second";
    static const char* ka = a, * kb = b;
    show("two in one declaration", (ka == a) + 2 * (kb == b), kb);
}

static void aggregates(void)
{
    const struct S s = { "member a", 1, "member b" };
    static const char* ka = s.a;
    static const char* kb = s.b;
    show("members", (ka == s.a) + 2 * (kb == s.b), kb);
    static const struct S t = { "static a", 1, "static b" };
    static const struct S copy = { t.b, 2, t.a };
    show("static members", (copy.a == t.b) + 2 * (copy.b == t.a), copy.a);
    const char* const names[] = { "zero", "one", "two", "three", "four", "five", "six", "seven", "eight", "nine" };
    static const char* const some[] = { names[9], names[0], names[4] };
    show("elements", (some[0] == names[9]) + 2 * (some[1] == names[0]) + 4 * (some[2] == names[4]), some[2]);
    const char* const fresh = "nothing has asked for this one yet";
    static const char* const pair[] = { fresh, "beside it" };
    static const char* kp = pair[1];
    show("beside a fresh one", (kp == pair[1]) + 2 * (pair[0] == fresh), kp);
    static const struct S rows[] = { { "r0", 1, "r1" }, { "r2", 2, "r3" }, { "r4", 3, "r5" } };
    static const char* kr = rows[2].a;
    show("rows", kr == rows[2].a, kr);
    static const struct S held[] = { { ("h0"), 1, (text*)"h1" }, { (text*)("h2"), 2, "h3" }, { (("h4")), 3, "h" "5" } };
    static const struct S reversed[] = { { held[2].b, 1, held[2].a }, { held[1].b, 2, held[1].a }, { held[0].b, 3, held[0].a } };
    show("rows with parentheses and casts", (reversed[0].a == held[2].b) + 2 * (reversed[0].b == held[2].a) + 4 * (reversed[1].a == held[1].b) + 8 * (reversed[1].b == held[1].a) + 16 * (reversed[2].a == held[0].b) + 32 * (reversed[2].b == held[0].a), reversed[1].b);
    static const struct { int n; struct { const char* s; int m; } in; } deep[] = { { 1, { "d0", 2 } }, { 3, { ("d1"), 4 } } };
    static const char* const flat[] = { deep[1].in.s, deep[0].in.s };
    show("rows in rows", (flat[0] == deep[1].in.s) + 2 * (flat[1] == deep[0].in.s), flat[0]);
    static const struct S far[] = { { "f0", 1, "f1" }, { .b = "f2", .a = LONG "!" } };
    static const char* kf = far[1].a;
    show("a long one in a row", kf == far[1].a, kf);
    static const char* const mixed[] = { s.a, "its own", names[3], "and another" };
    static const char* const back[] = { mixed[1], mixed[3], mixed[2] };
    show("own ones between others", (back[0] == mixed[1]) + 2 * (back[1] == mixed[3]) + 4 * (back[2] == names[3]), back[1]);
    const struct N n = { 3, { [1] = { "n1a", 1, "n1b" }, [0].a = "n0a", [0].b = t.a }, "last" };
    static const struct N m = { 4, { { n.s[1].b, 5, n.z }, { n.s[0].b, 6, n.s[0].a } }, n.s[1].a };
    show("nested", (m.s[0].a == n.s[1].b) + 2 * (m.s[0].b == n.z) + 4 * (m.s[1].a == t.a) + 8 * (m.s[1].b == n.s[0].a) + 16 * (m.z == n.s[1].a), m.s[1].a);
    const union U u = { "in a union" };
    static const char* ku = u.a;
    show("union", ku == u.a, ku);
}

static void wide(void)
{
    const int* const w = L"wide";
    static const int* kw = w;
    const unsigned short* const h = u"half";
    static const unsigned short* kh = h + 1;
    show("wide", (kw == w) + 2 * (kh == h + 1) + 4 * (kw[3] == 'e') + 8 * (*kh == 'a'), "");
}

static void scopes(int n)
{
    const char* const t = "outer";
    int same = 0;
    for (const char* const f = "for"; same < 1;)
    {
        static const char* k = f;
        same += (k == f) + 2 * (f[0] == 'f');
    }
    show("for", same, t);
    same = ({ const char* const e = "statement"; static const char* k = e; static const char* o = t; (k == e) + 2 * (o == t); });
    show("statement expression", same, t);
    const char* const g = ({ const char* const i = "inner"; static const char* k = i; same = k == i; i; });
    show("in an initializer", same + 2 * (g[1] == 'n'), g);
    if (0)
    {
        const char* const d = "dead";
        static const char* k = d;
        show("dead", k == d, k);
    }
    if (n)
    {
        const char* const t = "hides";
        static const char* k = t;
        show("hides", k == t, k);
    }
    static const char* k = t;
    show("outer", k == t, k);
}

// One declaration of 256 objects: the literals of each are looked for once, not again for each of the objects in front of it.
#define NAME(n) * const d##n = "d" #n
#define NAMES(n) NAME(n##0), NAME(n##1), NAME(n##2), NAME(n##3), NAME(n##4), NAME(n##5), NAME(n##6), NAME(n##7)
#define NAMES_64(n) NAMES(n##0), NAMES(n##1), NAMES(n##2), NAMES(n##3), NAMES(n##4), NAMES(n##5), NAMES(n##6), NAMES(n##7)
#define USE(n)                                                               \
    {                                                                        \
        static const char* k = d##n;                                         \
        same += k == d##n && k[0] == 'd';                                    \
    }
#define USES(n) USE(n##0) USE(n##1) USE(n##2) USE(n##3) USE(n##4) USE(n##5) USE(n##6) USE(n##7)
#define USES_64(n) USES(n##0) USES(n##1) USES(n##2) USES(n##3) USES(n##4) USES(n##5) USES(n##6) USES(n##7)

static void one_declaration(void)
{
    int same = 0;
    const char NAMES_64(0), NAMES_64(1), NAMES_64(2), NAMES_64(3);
    USES_64(0) USES_64(1) USES_64(2) USES_64(3)
    show("one declaration", same, d377);
    const char* const a = ({ const char* const i = "inside", * const j = "it"; static const char* ki = i, * kj = j; same = (ki == i) + 2 * (kj == j); j; }), * const b = "behind it";
    static const char* kb = b;
    show("behind a statement expression", same + 4 * (kb == b) + 8 * (a[0] == 'i'), kb);
}

// 128 blocks with 20,480 pieces of literals, more than the notes about those in sight have room for. These end with their blocks.
#define TEN(t) t "0", t "1", t "2", t "3", t "4", t "5", t "6", t "7", t "8", t "9"
#define BLOCK(t)                                                             \
    {                                                                        \
        const char* const many[] = { TEN(t "a"), TEN(t "b"), TEN(t "c"), TEN(t "d") }; \
        static const char* k = many[39];                                     \
        same += k == many[39] && k[2] == 'd';                                \
    }
#define QUIET(t)                                                             \
    {                                                                        \
        const char* const many[] = { TEN(t "a"), TEN(t "b"), TEN(t "c"), TEN(t "d") }; \
        same += many[39][2] == 'd';                                          \
    }
#define BLOCKS(t) QUIET(t) QUIET(t) QUIET(t) QUIET(t) QUIET(t) QUIET(t) QUIET(t) BLOCK(t)
#define MANY(t) BLOCKS(t "0") BLOCKS(t "1") BLOCKS(t "2") BLOCKS(t "3") BLOCKS(t "4") BLOCKS(t "5") BLOCKS(t "6") BLOCKS(t "7")

static void blocks(void)
{
    const char* const t = "around the blocks";
    int same = 0;
    MANY("0") MANY("1")
    static const char* k = t;
    show("blocks", same + (k == t), k);
}

static inline __attribute__((always_inline)) const char* expanded(int first)
{
    const char* const t = "expanded";
    static const char* k = t;
    show(first ? "expanded" : "expanded again", k == t, k);
    return k;
}

static const char* returned(int depth)
{
    const char* const t = "returned";
    static const char* k = t;
    return depth ? returned(depth - 1) : k == t ? t : "";
}

// Its own literals are elsewhere: a file's objects' and arrays'.
static void other_objects(void)
{
    const char* const t = global;
    static const char* k = t;
    show("global", (k == global) + 2 * (k == t), k);
    const char* const u = globals[1].b;
    static const char* ku = u;
    show("global member", ku == globals[1].b, ku);
    const char* const a = &array[1];
    static const char* ka = a;
    show("array", ka == a, ka);
    const struct S s = { global, 1, "beside" };
    static const struct S ks = { s.b, 2, s.a };
    show("both", (ks.a == s.b) + 2 * (ks.b == global), ks.b);
}

// The function's name is an array of its own, which the reading of an initializer may be the first to need.
static void name_in_arm(void)
{
    const char* const t = 0 ? __func__ : "not the name";
    static const char* k = t;
    show("beside the name", k == t, k);
    show(__func__, 1, __func__);
}

static void name_in_list(void)
{
    const char* const t[] = { "a", 1 ? "b" : __func__ };
    static const char* k = t[1];
    static const char* j = "between";
    show("in a list with the name", k == t[1], j);
    show(__func__, 1, __func__);
}

static void name_itself(void)
{
    const char* const t = __func__;
    static const char* k = t;
    show("the name", (k == t) + 2 * (k == __func__), k);
}

// An address is looked for among the relocations, four at a time. Each of these functions adds one, so every number of them modulo 64 is there.
#define ONE(n)                                                  \
    static int one_##n(void)                                    \
    {                                                           \
        const char* const t = global;                           \
        static const char* k = t;                               \
        return k == global;                                     \
    }
#define EIGHT(n) ONE(n##0) ONE(n##1) ONE(n##2) ONE(n##3) ONE(n##4) ONE(n##5) ONE(n##6) ONE(n##7)
#define ALL(n) EIGHT(n##0) EIGHT(n##1) EIGHT(n##2) EIGHT(n##3) EIGHT(n##4) EIGHT(n##5) EIGHT(n##6) EIGHT(n##7)
ALL(0)
ALL(1)

#define CALL(n) + one_##n()
#define CALL_EIGHT(n) CALL(n##0) CALL(n##1) CALL(n##2) CALL(n##3) CALL(n##4) CALL(n##5) CALL(n##6) CALL(n##7)
#define CALL_ALL(n) \
    CALL_EIGHT(n##0) CALL_EIGHT(n##1) CALL_EIGHT(n##2) CALL_EIGHT(n##3) CALL_EIGHT(n##4) CALL_EIGHT(n##5) CALL_EIGHT(n##6) CALL_EIGHT(n##7)

void literal_place_run(void)
{
    scalars();
    aggregates();
    wide();
    scopes(1);
    one_declaration();
    blocks();
    show("both expansions", expanded(1) == expanded(0), "");
    show("recursive", returned(0) == returned(3), returned(1));
    other_objects();
    name_in_arm();
    name_in_list();
    name_itself();
    const int found = 0 CALL_ALL(0) CALL_ALL(1);
    show("relocations", found, "");
    printf("%lu\n", hash);
}
