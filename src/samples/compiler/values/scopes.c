// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Which declaration a name means where blocks and parameter lists declare it again (#6202, T4; C17 6.2.1p4, p7). Each value
// depends on it: every declaration of a name gives it another value or another size. scopes_main.c prints them; the values
// suite builds it with clang. The units that have to be refused are in diag/clauses.txt under 6.7p3, and in wf_fx_diagnostics as
// `again_local_*` and `again_param_*`.

#define PUT(e) (out[n] = (long)(e), n += 1)

long sc_name = 1000;
typedef long sc_type;
enum { sc_count = 3 };
struct sc_tag
{
    long a;
    long b;
};

// Blocks, and the statements whose parts are blocks of their own (C17 6.8.4p3, 6.8.5p5).
static long sc_blocks(int a)
{
    long sum = a;
    {
        int a = 2;
        sum = sum * 10 + a;
        {
            char a = 3;
            sum = sum * 10 + a + (long)sizeof a;
        }
        sum = sum * 10 + a;
    }
    for (int a = 0, b = 2; a < b; a += 1)
    {
        long a = 5;
        sum = sum * 10 + a;
    }
    for (int i = 0; i < 2; i += 1)
        for (int i = 0; i < 1; i += 1)
            sum += 100000;
    if (a)
    {
        int a = 6;
        sum = sum * 10 + a;
    }
    else
    {
        int a = 7;
        sum = sum * 10 + a;
    }
    switch (a)
    {
        int b;
    case 1:
        b = 4;
        {
            int b = 8;
            sum = sum * 10 + b;
        }
        sum = sum * 10 + b;
    }
    return sum * 10 + a;
}

// A name's scope begins behind its declarator, an enumerator's behind its value and a tag's at its name.
static long sc_begins(void)
{
    long sum = sizeof(sc_type);
    {
        sc_type sc_type = 4;
        sum = sum * 10 + sc_type;
    }
    {
        char sc_name[sizeof sc_name];
        sum = sum * 10 + (long)sizeof sc_name;
    }
    {
        enum { sc_count = sc_count + 1, sc_other };
        sum = sum * 10 + sc_count + sc_other;
    }
    {
        struct sc_tag
        {
            struct sc_tag *next;
        } one = { 0 }, two = { &one };
        sum = sum * 10 + (long)sizeof *two.next;
    }
    {
        struct sc_tag;
        struct sc_tag *none = 0;
        struct sc_tag
        {
            char a;
        };
        sum = sum * 10 + (long)sizeof *none;
    }
    {
        // Parentheses are no scope of a block, but a list in them is one.
        struct sc_tag *none = 0;
        struct sc_tag;
        struct sc_tag *own = 0;
        const int size = sizeof(struct sc_tag { char a[3]; });
        int (*unused)(struct sc_tag { char a[5]; } *, int (*)[sizeof(enum { sc_count = 6 })]) = 0;
        sum = sum * 10 + size + (long)sizeof *own - (long)(sizeof *none == sizeof *own) + (long)sizeof(struct sc_tag) - sc_count - (unused != 0);
    }
    return sum * 100 + (long)sizeof(struct sc_tag) + sc_count;
}

// What may stand twice in one block: the same typedef, and what has linkage.
int sc_function(int a);
extern int sc_object;

static long sc_twice(void)
{
    typedef int same;
    typedef int same;
    typedef struct sc_tag pair;
    typedef struct sc_tag pair;
    int sc_function(int);
    int sc_function(int b);
    extern int sc_object;
    extern int sc_object;
    pair p = { sc_function(1), sc_object };
    same s = 3;
    {
        int sc_function = 7;
        long sc_object = 8;
        s += sc_function + (int)sc_object;
        {
            extern int sc_object;
            int sc_function(int);
            s += sc_object + sc_function(2);
        }
    }
    return p.a * 10000 + p.b * 100 + s;
}

// One declarator, though its name is bound before its initializer and behind it.
static long sc_static(void)
{
    static const char *const names[] = { "a", "bc" }, *last = "def";
    static struct
    {
        long size;
        int all[3];
    } table = { sizeof table, { 1, 2, 3 } };
    {
        static int names = 5;
        static int table[] = { 6, 7, sizeof names };
        names += table[1] + table[2];
        last += names == 16;
    }
    return (long)sizeof names * 1000 + table.size * 10 + (last[0] == 'e');
}

// An enumerator hides a variable of an outer block, and a parameter, up to the end of its own block.
static long sc_hidden(int a)
{
    int b = 2;
    long sum;
    {
        enum { a = 7, b = a + 1 };
        sum = a * 10 + b;
    }
    for (int i = 0; i < 1; i += 1)
    {
        struct
        {
            enum { b = 5 } kind;
        } t = { b };
        sum = sum * 10 + t.kind;
    }
    sum = sum * 10 + (long)sizeof(({ enum { a = 3 } e = a; e; }));
    return sum * 100 + a * 10 + b;
}

// The type of what a statement expression declares, and of what is declared behind it.
#define SC_MAX(a, b) ({ __typeof__(a) l = (a); __typeof__(b) r = (b); l > r ? l : r; })

static long sc_expressions(int p, long q)
{
    const long nested = SC_MAX(SC_MAX(p, 2), SC_MAX(3, SC_MAX(q, 1)));
    char l = 4;
    return nested * 10 + (long)sizeof(({ int l = 1; { short l = 2; q += l; } l; })) + (long)sizeof l;
}

static inline __attribute__((always_inline)) int sc_expanded(int a)
{
    int b = a;
    {
        int a = 2;
        b += a;
    }
    for (int b = 0; b < 2; b += 1)
    {
        a += b;
    }
    return a * 10 + b;
}

static long sc_calls_expanded(void)
{
    int b = 1;
    int a = 3;
    {
        int b = sc_expanded(a);
        a += b;
    }
    return a * 100L + b;
}

// A statement that selects or repeats is a scope, and so is what it controls without braces (C17 6.8.4p3, 6.8.5p5): behind it the names
// mean what they did in front.
static inline __attribute__((always_inline)) long sc_statement_expanded(long a)
{
    if (sizeof(enum { sc_count = 5 }) == 4)
        a += sc_count;
    return a * 10 + sc_count;
}

static long sc_selects(int a)
{
    long sum = 0;
    if (sizeof(enum { sc_count = 50, SC_IF = 3 }) == 4)
        sum = sc_count + SC_IF;
    sum = sum * 10 + sc_count;
    if (a)
        sum += (long)sizeof(struct sc_tag { char b[21]; }) + (long)sizeof(struct sc_tag);
    else
        sum += (long)sizeof(struct sc_tag);
    sum = sum * 100 + (long)sizeof(struct sc_tag);
    if (!a)
        sum += (long)sizeof(struct sc_tag { char b[22]; });
    else if (sizeof(struct sc_tag { char b[23]; }) == 23)
        sum += (long)sizeof(struct sc_tag);
    else
        sum += (long)sizeof(struct sc_tag { char b[24]; });
    sum = sum * 100 + (long)sizeof(struct sc_tag);
    if (a)
        if (sizeof(enum { sc_count = 60 }) == 4)
            sum += sc_count + sc_statement_expanded(sc_count);
        else
            sum += 1;
    else
        sum += sc_count;
    switch (a + sizeof(struct sc_tag { char b[25]; }))
    {
        case 26:
            sum += (long)sizeof(struct sc_tag);
            break;
        default:
            sum = 0;
    }
    return sum * 10 + sc_count + (long)sizeof(struct sc_tag);
}

static long sc_repeats(int a)
{
    long sum = 0;
    while (sizeof(struct sc_tag { char b[5]; }) > (unsigned long)a)
        a += (int)sizeof(struct sc_tag);
    sum = a * 100 + (long)sizeof(struct sc_tag);
    do
        a += (int)sizeof(enum { sc_count = 9 }) + sc_count;
    while (a < (int)sizeof(struct sc_tag) + sc_count + 20);
    sum = (sum * 100 + a) * 10 + sc_count;
    do
    {
        a += sc_count;
    } while (a < (int)sizeof(enum { sc_count = 70 }) + sc_count);
    sum = (sum * 100 + a) * 10 + sc_count;
    for (int i = 0; i < 2; i += (int)sizeof(enum { sc_count = 1 }) / 4 + sc_count - 1)
        sum += (long)sizeof(struct sc_tag { char b[31]; }) + (long)sizeof(struct sc_tag);
    {
        struct sc_tag;
        struct sc_tag *own = 0;
        while (sizeof(struct sc_tag { char b[6]; }) == 0)
            ;
        const int size = (int)sizeof(struct sc_tag { char b[7]; });
        sum = sum * 10 + size + (long)sizeof *own;
    }
    return sum * 10 + sc_count + (long)sizeof(struct sc_tag);
}

// A body completes the tag that its list mentions, also where buster-opt reads the body twice, as it leaves this one to -O0's code.
static long sc_completes(union sc_later *p, enum sc_later_too *q, int n)
{
    union sc_later
    {
        long a;
    } own = { n };
    enum sc_later_too { SC_LATER = 7 } other = SC_LATER;
    int (*unused)(char (*rows)[n]) = 0;
    p = &own;
    q = &other;
    return p->a * 100 + (long)sizeof *p * 10 + *q + (unused != 0);
}

union sc_later
{
    char b[3];
};

// A tag that the file gives another kind behind the function is the function's own, wherever the body is read.
static long sc_other_kind(struct sc_other *p)
{
    struct sc_other
    {
        char a[4];
    };
    return (long)sizeof *p;
}

static inline __attribute__((always_inline)) long sc_other_kind_expanded(struct sc_other *p)
{
    struct sc_other_too *q;
    struct sc_other
    {
        char a[5];
    };
    struct sc_other_too
    {
        char a[6];
    };
    return (long)(sizeof *p * 10 + sizeof *q);
}

union sc_other
{
    char b[12];
};

union sc_other_too
{
    char b[13];
};

// A parameter is in scope for the rest of its list, and hides what the file has by its name.
static long sc_same_type(char sc_name, __typeof__(sc_name) next, char (*rows)[sizeof sc_name + 1])
{
    return (long)(sizeof next * 100 + sizeof *rows * 10) + sc_name + next;
}

static long sc_enumerator(int sc_count, int (*rows)[sc_count], int (*other)[sizeof sc_count])
{
    return (long)(sizeof *rows * 100 + sizeof *other) + rows[1][0];
}

static long sc_chain(short a, __typeof__(a) b, __typeof__(&b) c, __typeof__(*c + 0L) d)
{
    return (long)(sizeof b * 100 + sizeof *c * 10 + sizeof d) + a + b + *c + d;
}

static long sc_member(struct sc_tag s, __typeof__(s.a) a, __typeof__(&s) p)
{
    return s.a + a + p->b;
}

static long sc_old_style(sc_name, b, c)
    char sc_name;
    __typeof__(sc_name) b;
    int (*c)[sizeof b + 1];
{
    return (long)(sizeof b * 100 + sizeof *c) + sc_name + b;
}

long sc_declared(char a, __typeof__(a) b);
typedef long sc_listed(char sc_name, char (*)[sizeof sc_name]);

static long sc_through(sc_listed *f, long (*g)(short sc_name, char (*)[sizeof sc_name]))
{
    char one[1] = { 4 };
    char two[2] = { 5, 6 };
    return f(1, &one) * 10 + g(2, &two);
}

static long sc_first(char a, char (*b)[1])
{
    return a + (*b)[0];
}

static long sc_second(short a, char (*b)[2])
{
    return a + (*b)[1];
}

// The body of this struct is read when a prototype asks for its size, and the prototype when a function calls it: the names of all
// three are the file's, and not those that hide them there.
struct sc_late
{
    int a[sizeof sc_name];
};
struct sc_late *sc_late_pointer;
long sc_reads(char sc_name, char (*b)[sizeof(struct sc_late)], char (*c)[sizeof sc_name]);

static long sc_nested(char a, char b)
{
    long c = 3;
    char all[1][32] = { { 5, 6 } };
    {
        short sc_name = 4;
        char one[1][1] = { { 7 } };
        c += sc_reads(a, all, one) + sc_name;
    }
    return c * 100 + a * 10 + b;
}

long sc_reads(char a, char (*b)[32], char (*c)[1])
{
    return a + b[0][1] + c[0][0];
}

// A block declares a function whose prototype in the file nothing has read yet, behind a parameter of its name. The calls behind that
// function convert their arguments by it all the same.
double sc_waits(double a);

static long sc_waits_hidden(int sc_waits)
{
    {
        double sc_waits(double);
        return (long)sc_waits(3);
    }
}

static long sc_waits_behind(int a)
{
    return (long)sc_waits(a);
}

// The parameters of a prototype end with it, and two lists can have the same names.
long sc_lists(int a, long (*f)(int a, int b), int b);

// A parameter's type can take a size that the function's entry computes for one in front of it.
static long sc_computed(int n, short (*rows)[n][3], __typeof__(**rows) *row, __typeof__(rows[0]) *all, char (*bytes)[sizeof *rows + n++], __typeof__(*bytes) *same)
{
    return ((((long)sizeof *row * 100 + (long)sizeof *all) * 100 + (long)sizeof *same) * 100 + n) * 10 + (rows == all);
}

static inline __attribute__((always_inline)) long sc_computed_expanded(double d, int n, float (*a)[n], __typeof__(*a) *b, ...)
{
    return (long)sizeof *b * 10 + ((char *)(b + 1) - (char *)b) + (long)d;
}

static long sc_computed_old_style(n, b, a) int n; int (*a)[n]; __typeof__(*a) *b;
{
    return (long)sizeof *b * 10 + (a == b);
}

// The names of a function pointer's own parameters are others, and a tag of the list is the body's and that of a call of itself.
static long sc_computed_nested(int n, int (*a)[n], int (*call)(char n, char (*a)[3]), __typeof__(*a) *b)
{
    return (long)sizeof *b * 100 + (long)sizeof *a + (long)sizeof n;
}

static long sc_computed_tag(int n, struct sc_row { char c[3]; } (*a)[n], __typeof__(*a) *b)
{
    struct sc_row row[2];
    return (long)sizeof *b * 100 + (long)sizeof row + (n > 2 ? sc_computed_tag(n - 1, a, 0) * 10000 : 0);
}

// Every parameter with the list's tag has the entry's record, those that need no reader of sizes too: one is assigned to another.
static long sc_computed_tag_again(int n, struct sc_row { char c[3]; } (*a)[n], unsigned u, struct sc_row *q, const struct sc_row *r)
{
    q = *a;
    r = q;
    return ((long)sizeof *q * 10 + (r == *a)) * 10 + (long)u;
}

static inline __attribute__((always_inline)) long sc_computed_tag_expanded(int n, struct sc_row { char c[7]; } (*a)[n], __typeof__(*a) *b)
{
    struct sc_row row[2];
    return ((long)sizeof *b * 100 + (long)sizeof row) * 100000000 + sc_computed_tag(n, 0, 0);
}

// The braces of an initializer or a compound literal are no scope: what a list declares goes on to the end of the block, or of the statement.
static long sc_braces(int a)
{
    int v[2][2] = { { 1, sizeof(struct sc_tag { char b[9]; }) }, { sizeof(enum { sc_count = 7 }), sc_count } };
    long sum = v[0][1] * 10 + v[1][1];
    {
        int inner[] = { sizeof(struct sc_tag { char b[3]; }), sizeof(struct sc_tag) };
        sum = sum * 10 + inner[1];
    }
    if (((int[]){ 1, sizeof(struct sc_tag { char b[4]; }) })[1] == 4 && a)
        sum = sum * 10 + (long)sizeof(struct sc_tag);
    for (int i = 0; ((struct { int x; }){ sizeof(enum { sc_count = 5 }) + i }).x < sc_count; i += 1)
        sum = sum * 10 + ((struct { int x[1]; }){ { sizeof(enum { sc_count = 2 }) + sc_count } }).x[0];
    return (sum * 10 + sc_count) * 10 + (long)sizeof(struct sc_tag);
}

long sc_lists(int a, long (*f)(int b, int a), int b)
{
    long sc_inner(int b, int a);
    return f(a, b) * 10 + sc_inner(b, a);
}

static long sc_difference(int a, int b)
{
    return a - b;
}

int scopes_values(long *out);
int scopes_values(long *out)
{
    int n = 0;
    char rows[2] = { 1, 2 };
    int table[2][5] = { { 1 }, { 2 } };
    int four[1][4] = { { 0 } };
    int two[1][2] = { { 0 } };
    short s = 3;
    struct sc_tag tag = { 4, 5 };
    PUT(sc_blocks(1));
    PUT(sc_begins());
    PUT(sc_twice());
    PUT(sc_static());
    PUT(sc_static());
    PUT(sc_hidden(1));
    PUT(sc_expressions(1, 7));
    PUT(sc_calls_expanded());
    PUT(sc_same_type(1, 2, &rows));
    PUT(sc_enumerator(5, table, four));
    PUT(sc_chain(1, 2, &s, 4));
    PUT(sc_member(tag, 6, &tag));
    PUT(sc_old_style(1, 2, two));
    PUT(sc_declared(1, 258));
    PUT(sc_through(sc_first, sc_second));
    PUT(sc_nested(1, 2));
    PUT(sc_waits_hidden(1));
    PUT(sc_waits_behind(4));
    PUT(sc_lists(9, sc_difference, 4));
    PUT(sc_name);
    PUT(sc_completes(0, 0, 2) + (long)sizeof(union sc_later));
    PUT(sc_other_kind(0) * 100 + sc_other_kind_expanded(0));
    PUT(sizeof(union sc_other) + sizeof(union sc_other_too));
    PUT(sc_selects(1));
    PUT(sc_selects(0));
    PUT(sc_repeats(1));
    PUT(sc_braces(1));
    PUT(sc_computed(2, 0, 0, 0, 0, 0));
    PUT(sc_computed_expanded(0.5, n, 0, 0, 1));
    PUT(sc_computed_old_style(3, 0, 0));
    PUT(sc_computed_nested(5, 0, 0, 0));
    PUT(sc_computed_tag(3, 0, 0));
    PUT(sc_computed_tag_again(2, 0, 7, 0, 0));
    PUT(sc_computed_tag_expanded(3, 0, 0));
    return n;
}

long sc_declared(char a, char b)
{
    return a * 10 + b;
}

long sc_inner(int a, int b)
{
    return a * 2 + b;
}
