// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Calls that return a pointer to a function (#5829): the function it points to returns void, and the call doesn't. Through
// variables, parameters, members, array elements, typedefs, casts, conditional and nested calls, beside calls that do return
// void or char, which the engine's types have in common. fnptr_result_main.c prints fr_results. SQLite's unixDlSym is
// from_object.

typedef void (*Hook)(void);
typedef Hook (*Finder)(int);

struct Ops
{
    void (*(*get)(int))(void);
    Finder find;
    char* (*name)(int);
    void (*set)(int);
    char (*letter)(int);
    void* (*object)(int);
    long (*(*wide)(int))(void);
};

static int hits;

static void first(void) { hits += 1; }
static void second(void) { hits += 10; }
static Hook get(int k) { return k ? second : first; }
static void (*spelled(int k))(void) { return k ? second : first; }
static char* name(int k) { return k ? "one" : "zero"; }
static void set(int k) { hits += k; }
static char letter(int k) { return (char)(k + 'a'); }
static void* object(int k) { return k ? (void*)&hits : (void*)second; }
static long big(void) { return 1L << 40; }
static long (*wide(int k))(void) { return k ? big : 0; }
static Finder finder(int k) { return k ? get : spelled; }

static void (*(*const table[2])(int))(void) = { get, spelled };
static const struct Ops ops = { get, spelled, name, set, letter, object, wide };

static void (*from_object(void* h, int k))(void)
{
    void (*(*x)(int))(void);
    x = (void (*(*)(int))(void))h;
    return (*x)(k);
}

static Hook from_typedef(void* h, int k)
{
    Hook (*x)(int) = (Hook (*)(int))h;
    return x(k);
}

static Hook from_cast(int k) { return (Hook)object(k); }

static int through_parameters(void (*(*g)(int))(void), Finder h, char (*c)(int), void (*s)(int))
{
    hits = 0;
    g(0)();
    (*h)(1)();
    (*(*g)(1))();
    s(c(2));
    return hits;
}

static int through_variables(int k)
{
    void (*(*a)(int))(void) = get;
    Finder b = spelled;
    void (*c)(void) = k ? a(0) : (*a)(1);
    void (*s)(int) = set;
    hits = 0;
    c();
    a(1)();
    (*b)(0)();
    s(100);
    (*s)(1000);
    if (a(k) == b(k) && a(0) != b(1))
    {
        hits += 5;
    }
    return hits;
}

static int through_members(const struct Ops* p)
{
    hits = 0;
    p->get(0)();
    (*p->find)(1)();
    p->set(100);
    (p->letter(1) == 'b' ? p->get(1) : p->find(0))();
    table[0](1)();
    (*table[1])(0)();
    finder(1)(1)();
    finder(0)(0)();
    return hits + p->name(1)[0] + (*p->name)(0)[1] + (p->object(1) == &hits);
}

int fr_results(long* out)
{
    int n = 0;
    hits = 0;
    from_object((void*)get, 1)();
    from_object((void*)get, 0)();
    from_typedef((void*)spelled, 1)();
    from_cast(0)();
    out[n++] = hits;
    out[n++] = through_parameters(get, spelled, letter, set);
    out[n++] = through_variables(0);
    out[n++] = through_variables(1);
    out[n++] = through_members(&ops);
    out[n++] = ops.wide(1)() + (*wide(1))();
    out[n++] = ops.wide(0) == 0;
    return n;
}
