// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// A rejected unit's view parts around the errors #1801's view couldn't leave out alone (#1447,
// check_driver_rejected_edit): a condition's, which `-*__func__` replaces; a for statement's clause; a statement
// expression's value, whose error is its expression's; and a declaration's other than through an initializer it can do
// without, whose declarator is left out with its later uses, or whose const scalar keeps its declaration and an unknown
// value. Each fixture has errors mid-body, with clang's warnings before and after them in the same body. Where a part
// can't be left out (it holds a label or a goto), its body is left out whole, and the other bodies keep their warnings.
// On original fixtures, the whole output, line for line, and the status, by the vector path, the scalar one and deferred
// bodies on one, two and three lanes, under gnu17 and gnu23, with -Wall and with -Wall -Wextra; and -c of each, which
// must be refused with no object written. The deferred readings are -c's, since -fsyntax-only starts no lanes. Include
// after c_check_semantic_recovery_driver_test.c.

static void check_test_driver_structural_recovery(CheckTest* test, const char* clang, const char* executable, const char* directory)
{
    static const char* const fixtures[] = {
        // Conditions: an if's, a while's, a do's and a switch's, among -Wparentheses, -Wempty-body, -Wformat, -Wswitch,
        // -Wself-assign, -Wsign-compare and a shift count in the same body; the condition's statement keeps its body.
        "struct S { int a; } s;\n"
        "enum E { A, B };\n"
        "int printf(const char *, ...);\n"
        "int conditions(int x, unsigned u, enum E e)\n"
        "{\n"
        "    if (x = 1) x = 0;\n"
        "    if (x);\n"
        "    printf(\"%s\\n\", x);\n"
        "    switch (e) { case A: break; }\n"
        "    if (s.b) x = x;\n"
        "    if (x = 2) x = 0;\n"
        "    printf(\"%d\\n\", 1.5);\n"
        "    while (x < s.b) { if (x = 3) x = 0; }\n"
        "    do { x = x; } while (s.b);\n"
        "    switch (s.b) { case 1: if (x = 4) x = 0; break; }\n"
        "    if (s.b);\n"
        "    switch (e) { case A: break; }\n"
        "    if (x < u) return x << 40;\n"
        "    return 0;\n"
        "}\n"
        "int after(int y) { if (y = 5) return 1; return y; }\n",
        // A for statement's clauses: the init's, the condition's (replaced, so the loop doesn't become endless) and the
        // increment's; an init declaration's initializer, and a const one's.
        "struct S { int a; } s;\n"
        "int printf(const char *, ...);\n"
        "int loops(int x, unsigned u)\n"
        "{\n"
        "    for (x = s.b; x < u; x++) { if (x = 1) x = 0; }\n"
        "    printf(\"%d\\n\", 1.5);\n"
        "    for (x = 0; x < s.b; x++) { x = x; }\n"
        "    for (; x < u; x += s.b) { if (x = 2) x = 0; }\n"
        "    for (int i = s.b; i < u; i++) { x = x; }\n"
        "    for (const int c = s.b; x < c; x++) { if (x = 3) x = 0; }\n"
        "    if (x);\n"
        "    return x << 40;\n"
        "}\n",
        // Statement expressions: an error in a statement before the last leaves the value; in the last, the expression
        // around it is the error's, in a statement and in a condition.
        "struct S { int a; } s;\n"
        "int printf(const char *, ...);\n"
        "int expressions(int x, unsigned u)\n"
        "{\n"
        "    if (x = 1) x = 0;\n"
        "    x = ({ x = x; int t = s.b; t << 40; });\n"
        "    printf(\"%d\\n\", 1.5);\n"
        "    x = ({ int q = 1; q + s.b; });\n"
        "    if (x = 2) x = 0;\n"
        "    if (({ int v = 2; v + s.b; })) x = 0;\n"
        "    if (x < u) return x;\n"
        "    return 0;\n"
        "}\n",
        // Declarations: a const scalar's initializer, whose object stays usable; an array of unknown size's and a const
        // pointer's, whose declarators are left out with their uses; the declaration's other declarators kept.
        "struct S { int a; } s;\n"
        "enum E { A, B };\n"
        "int printf(const char *, ...);\n"
        "int declarations(int x, unsigned u, enum E e)\n"
        "{\n"
        "    if (x = 1) x = 0;\n"
        "    printf(\"%d\\n\", 1.5);\n"
        "    const int c = s.b, k = 2;\n"
        "    x = x;\n"
        "    if (x = c) x = k;\n"
        "    int y = c + (x << 40);\n"
        "    switch (e) { case A: break; }\n"
        "    int a[] = s.b, n = 3, m[] = { 1, 2 };\n"
        "    if (x < u) return a[0] + n;\n"
        "    const char *p = s.b, *r = \"r\";\n"
        "    if (x = 3) return *p;\n"
        "    printf(\"%s\\n\", x);\n"
        "    return y + m[0] + *r;\n"
        "}\n",
        // Every declarator of a declaration in error, first and last; and the first and the middle of three.
        "struct S { int a; } s;\n"
        "int printf(const char *, ...);\n"
        "int lists(int x)\n"
        "{\n"
        "    const char *p = s.b, *q = s.b;\n"
        "    x = x;\n"
        "    const char *f = s.b, *g = s.b, *h = \"h\";\n"
        "    if (x = 1) return *h;\n"
        "    printf(\"%d\\n\", 1.5);\n"
        "    return 0;\n"
        "}\n",
        // Parts that hold a goto or a label are left out too (#1447), so their bodies keep their warnings before and after
        // them; the other bodies keep theirs, and their own errors' parts are left out alone.
        "struct S { int a; } s;\n"
        "int printf(const char *, ...);\n"
        "int fallback(int x)\n"
        "{\n"
        "    x = ({ if (x) goto out; s.b; });\n"
        "out:\n"
        "    return x;\n"
        "}\n"
        "int labelled(int x)\n"
        "{\n"
        "    x = ({ __label__ in; in: s.b; });\n"
        "    return x;\n"
        "}\n"
        "int other(int y, unsigned u)\n"
        "{\n"
        "    if (y = 1) y = y;\n"
        "    while (s.b) printf(\"%d\\n\", 1.5);\n"
        "    if (y < u) return y << 40;\n"
        "    return 0;\n"
        "}\n",
        // A set parameter whose read the view leaves out gets no -Wunused-but-set-parameter, as clang gives none in a
        // function with an error; nor does one an expression statement's error leaves unread, while the next function's does.
        "struct S { int a; } s;\n"
        "void f(int p, int q) { p = 1; q = 2; if (q + s.b) return; }\n"
        "void g(int p, int q) { p = 1; q = 2; s.b; }\n"
        "void h(int p) { p = 1; }\n",
        // An error in a function definition outside its body (its parameters', its declarator's) leaves the definition out
        // whole, with the bodies that name it; the other bodies keep their warnings, and a body's deferred warnings keep
        // their place before a left-out declaration's error that follows it (#1447).
        "int printf(const char *, ...);\n"
        "int f(int x) { x = x; printf(\"%s\", x); return x << 40; }\n"
        "int g(int a[-1]) { return 0; }\n"
        "int h(int y) { int w; y = y; return y; }\n"
        // (A body that calls the left-out definition is left out too; this one has no warning of its own to lose.)
        "int calls(int c) { return g(&c); }\n"
        "int (*p(void)[3])(int) { return 0; }\n"
        "int k(int y) { int w; y = y; return y << 41; }\n"
        "_Static_assert(0, \"nope\");\n"
        "int m(int y) { int w; y = y; return y; }\n"
        // A body's error the editor refuses (its part holds a goto) leaves that body out alone, not its definition: the
        // bodies that call it keep their warnings.
        "struct S { int a; } s;\n"
        "int n(int x) { x = ({ if (x) goto out; s.b; }); out: return x; }\n"
        "int caller(int c) { int w; c = c; return n(1) + (c << 42); }\n",
        // A file-scope const object whose initializer has an error keeps its declaration, as clang's stays valid, so the
        // bodies that use it keep their warnings (#1447).
        "int printf(const char *, ...);\n"
        "struct P { int a; int b; };\n"
        "static const int s = undeclared;\n"
        "const int c = undeclared + 1, e = 2;\n"
        "const struct P p = { undeclared, 2 };\n"
        "const double d = undeclared;\n"
        "int g(int z) { int w; z = z; printf(\"%s\", z); return z + s + c + e + p.a + (int)d; }\n"
        "int h(int z) { int v; z = z; return z << 40; }\n"
        // A fixed-size const array's and a const pointer's (#1447, review of #1956).
        "static const int a[2] = { undeclared, 1 };\n"
        "int *const cp = &undeclared2;\n"
        "int k(int x) { int w; x = x; printf(\"%s\", x); return x + a[1] + *cp; }\n",
        // A part that holds a label address, a local label or a tag definition whose names aren't used outside it is left
        // out too (#1447); a case label's statement expression keeps its switch whole, and a goto inside a loop keeps its
        // body whole.
        "int printf(const char *, ...);\n"
        "struct S { int a; } s;\n"
        "struct Q { int a; } q;\n"
        "int address(int x) { x = x; void *p = &&l + s.b; l: printf(\"%s\", x); return x << 40; }\n"
        "int local(int x) { x = x; x = ({ __label__ in; goto in; in: s.b; }); if (x = 2) x = 1; return x << 41; }\n"
        "int tag(int x) { x = x; x = sizeof(struct R { int a; }) + s.b; printf(\"%s\", x); return x << 42; }\n"
        "int cased(int x) { x = x; x = ({ switch (x) { case 1: s.b; } 0; }); return x << 44; }\n"
        // A goto inside a loop keeps its part, whose jump -Wfor-loop-analysis looks for: its body is left out whole.
        "void looped(int i, int n) { for (; i < n; ) { (void)({ goto out; s.b; }); } out:; }\n"
        "int other(int y) { int w; y = y; return y; }\n",
        // An unused parameter whose left-out part names it only through a declaration of the same name, whose scope holds
        // the use (a block's, a for clause's, a statement expression's, a later declarator's, a prototype's), keeps
        // -Wunused-parameter after a walk-ending error (#1447); a use after the block's scope, a tag's and a label's name don't
        // count, nor does a local label's declaration shadow it, and a prototype's array bound names the parameter.
        "struct S { int a; } s;\n"
        "void e(void) { struct T t; }\n"
        "void block(int p, int q) { { int p = 2; p + s.b; } q + s.b; }\n"
        "void clause(int p, int q) { for (int p = 0; p < s.b; p++); q + s.b; }\n"
        "void value(int p, int q) { int r = ({ int p = 3; p + s.b; }); q + s.b; }\n"
        "void list(int p, int q) { { int x = 1, p = 3; p + s.b; } q + s.b; }\n"
        "void prototype(int p, int q) { int r = sizeof(int (*)(int p, int a[p])) + s.b; q + s.b; }\n"
        "void bound(int p, int q) { int r = sizeof(int (*)(int a[p])) + s.b; q + s.b; }\n"
        "void after(int p, int q) { { int p = 2; } p + s.b; q + s.b; }\n"
        "void names(int p, int q) { { struct p *x; p: q + s.b; goto p; } q + s.b; }\n"
        "void local(int p, int q) { ({ __label__ p; p: q = p + s.b; }); q + s.b; }\n",
        // A parameter's own declarator's error, which clang's ActOnParamDeclarator gives as it parses the list, before the
        // body's scope opens (#1447): the body keeps its unused variables and its other warnings. A redefined parameter
        // goes on without its name (-Wc23-extensions before C23) and its body reads the earlier one. Either makes its
        // function invalid, none of whose parameters is unused, where a function pointer's parameter's leaves it valid.
        "int g1(int a[3](void), int b) { int z1; return 0; }\n"
        "int g2(struct T a[2]) { int z2; return 0; }\n"
        "int g3(int f(void)[3]) { int z3; return 0; }\n"
        "int g4(int a[1.5]) { int z4; return 0; }\n"
        "int g5(int a[0x7fffffffffffffff]) { int z5; return 0; }\n"
        "int g6(int a[3][-1]) { int z6; return 1 << 40; }\n"
        "int g7(int (*fp)(int b[-1])) { int z7; return 0; }\n"
        "int g8(int a, int a) { int z8; return a; }\n"
        "int g9(int c, int d[-1]) { int z9; if (c = 1) return 2; return 0; }\n"
        "int uses(void) { int w; return g8(1, 2) + g9(1, 0); }\n",
        // A parameter of type void that a prototype can't have (#1447): named alone, beside others or `...`, and qualified
        // alone without a name, each in clang's words and place. The first two are ints, the last no parameter, and the
        // function stays valid, so calls are checked against that and a definition's parameters can be unused. The error
        // counts in the body's scope, but in a parameter's own prototype; another body's error leaves these bodies read.
        "struct S { int a; } v;\n"
        "typedef void V;\n"
        "int p1(void x);\n"
        "int p2(const void);\n"
        "int p3(int, void);\n"
        "int p4(void, ...);\n"
        "int p5(V x, int y);\n"
        "int calls(void) { return p1(1, 2) + p2(3) + p3(1) + p1(1) + p3(1, 2) + v.b; }\n"
        "int d1(void x) { int z1; return x << 40; }\n"
        "int d2(void, int b) { int z2; return b; }\n"
        "int d3(const void x) { int z3; int s = 2; return s << 41; }\n"
        "int d4(int (*fp)(void x)) { int z4; return 0; }\n"
        "int d5(int (*fp)(int, void)) { int z5; return fp(1, 2); }\n"
        "int (*d6(void x))(int) { int z6; return 0; }\n"
        // (After a later parameter's own declarator's error, which clang gives as it parses the list.)
        "int d7(void, int a[-1]) { int z7; return 0; }\n",
        // A definition's incomplete parameter (#1447): clang's CheckParmsForFunctionDef's "variable has incomplete type"
        // as the body opens, after the list's -Wvisibility, its note at the tag's declaration (the list's own too), each
        // parameter's error before its missing name's -Wc23-extensions; the parameter is invalid and its uses are no
        // references, its function valid, so it can be unused. One the list completes isn't.
        "struct W;\n"
        "typedef struct W TW;\n"
        "int q(struct W w, struct W) { return 0; }\n"
        "int r(int, struct X) { return 0; }\n"
        "int s(TW t, int y) { int z; return y << 40; }\n"
        "int u(TW) { return 0; }\n"
        "int v(struct Y *p, struct Y y) { return p != 0; }\n"
        "int w(struct Z { int a; } *p, struct Z z) { return z.a + p->a; }\n"
        "int x(struct T t) { return t.a; }\n"
        "struct S { int a; } g;\n"
        "int calls(void) { int unused; return g.b; }\n",
        // A statement expression's earlier statements, where its value's error leaves its expression statement out (#1447):
        // clang has built them and gives their warnings before the error, as the view keeps them whole; a declaration
        // among them too, its unused local quiet, and a nested statement expression's.
        "int printf(const char *, ...);\n"
        "struct S { int a; } s;\n"
        "int f(int x, int y)\n"
        "{\n"
        "    x = ({ printf(\"%d\", 1.5); x = x; s.b; });\n"
        "    y = ({ int t = 1; t = t; y = y; t + s.b; });\n"
        "    x = ({ x; s.b; }) + (y = y);\n"
        "    y = 1 + ({ int q = 2; ({ x = x; q + s.b; }); });\n"
        "    y = ({ static int k; int unused2; k = k; s.b; });\n"
        "    return x << 40;\n"
        "}\n",
        // Keep an earlier statement expression declaration's typedef and any narrower scope that shadows it.
        // Preserve the diagnostic type and the redundant qualifier written on a typedef that already has it.
        "int printf(const char *, ...);\n"
        "struct S { int a; } s;\n"
        "typedef int T;\n"
        "typedef const int CT;\n"
        "T cell;\n"
        "int aliases(T x, unsigned u)\n"
        "{\n"
        "    return ({ typedef T A; A t = printf(\"%d\", 1.5), v = x < u; t = t; v = v; s.b; });\n"
        "}\n"
        "int shadow(int x)\n"
        "{\n"
        "    return ({ typedef long T; T t = x; t = t; ({ typedef short T; T u = t; u = u; s.b; }); });\n"
        "}\n"
        "int qualifiers(void)\n"
        "{\n"
        "    return ({ const CT *p = &cell; p = p; s.b; });\n"
        "}\n"
        "int quiet(T x)\n"
        "{\n"
        "    return ({ T t = printf(\"%d\", x), unused; t = x; s.b; });\n"
        "}\n",
        // An inner use must keep its actual binding. A retained typedef can contain a complete compound expression.
        // When a jump prevents keeping a typedef, its volatile object's assignment cannot bind to an older type.
        "struct S { int a; } s;\n"
        "typedef long T;\n"
        "int compound_type(void)\n"
        "{\n"
        "    return ({ typedef __typeof__(({ (short)0; })) T; ({ T t = 1; t = t; s.b; }); });\n"
        "}\n"
        "int dropped_type(void)\n"
        "{\n"
        "    return ({ typedef __typeof__(*({ volatile short *p = 0; goto there; there: p; })) T;\n"
        "              ({ T t = 1; t = t; s.b; }); });\n"
        "}\n"
        "int same_statement(void) { return ({ T a = 1, b = a; b = b; s.b; }); }\n",
        // A target typedef has a checked type at its specifier and no source declaration of its own.
        "struct S { int a; } s;\n"
        "int f(void) { return ({ __int128_t t = 1; t = t; s.b; }); }\n",
        // A statement expression that is a condition (#1447): its last statement's expression is replaced as a condition is,
        // so its earlier statements, a declaration and a complete comparison's -Wsign-compare among them, keep their warnings.
        "int printf(const char *, ...);\n"
        "struct S { int a; } s;\n"
        "int f(int x, unsigned u)\n"
        "{\n"
        "    if (({ x = x; s.b; })) return 1;\n"
        "    while ((({ printf(\"%d\", 1.5); x < u; s.b; }))) x = 0;\n"
        "    switch (({ int t = 1; t = t; s.b; })) { case 1: break; }\n"
        "    do { x = 1; } while (({ x = x; s.b; }));\n"
        "    if (x = 3) x = 0;\n"
        "    return x << 40;\n"
        "}\n",
        // The enclosing condition can be ill-typed after a statement expression fails. Retain complete
        // earlier statements and their types without asking the other operator to accept the replacement.
        "int printf(const char *, ...);\n"
        "struct S { int a; } s;\n"
        "typedef long T;\n"
        "int f(int x, unsigned u, int *p)\n"
        "{\n"
        "    if (p == ({ printf(\"%d\", 1.5); s.b; })) return 1;\n"
        "    while (x && ({ x = x; x < u; s.b; })) x++;\n"
        "    switch (({ x = x; s.b; }) | 1) { case 1: break; }\n"
        "    do { x++; } while (!({ x = x; s.b; }));\n"
        "    for (int i = 0; i && ({ x = x; s.b; }); ++i) {}\n"
        "    if (({ T t = x; ({ typedef short T; T u = t; u = u; s.b; }); }) + 1) return 2;\n"
        "    return x;\n"
        "}\n",
        // More than one failing expression can share a condition. The earlier independent member error
        // leaves the later compound available. Valid formats and self-assignment of a volatile object stay quiet.
        "int printf(const char *, ...);\n"
        "struct S { int a; } s;\n"
        "int f(int x, int y)\n"
        "{\n"
        "    if (s.a1 || ({ x = x; s.b; })) return 1;\n"
        "    if (({ x = x; s.b; }) + ({ y = y; s.c; })) return 2;\n"
        "    if (x && ({ int t = printf(\"%d\", x); volatile int v = t; v = v; s.b; })) return 3;\n"
        "    if (sizeof(({ x = x; s.b; })) + 1) return 4;\n"
        "    if (s.b + 1) return 5;\n"
        "    return x + y;\n"
        "}\n",
        // A left-out initializer's complete operands (#1447): an automatic arithmetic or enumeration object's, kept as
        // `= ((void)(A), ..., -*__func__)`, a const one's and a for clause's too, and a statement expression's earlier
        // expression statements. The warnings clang gives as a full expression completes (-Wsign-compare here) aren't a
        // kept operand's, whose full expression held the error and never completes, nor a statement's kept operand's.
        "int printf(const char *, ...);\n"
        "struct S { int a; } s;\n"
        "enum E { A, B };\n"
        "int f(int x, int y, unsigned u)\n"
        "{\n"
        "    int m = (y = y, s.b), n = (x = x, 2), o = 3;\n"
        "    const int c = (printf(\"%d\", 1.5), s.b);\n"
        "    for (int i = (x = x, s.b); i < 3; i++) { if (x = 1) x = 0; }\n"
        "    double d = (printf(\"%s\", 1), s.b);\n"
        "    enum E e = (x = x, s.b);\n"
        "    long l = ({ y = y; s.b; });\n"
        "    char ch = x = x + s.b;\n"
        "    int q = (x < u, s.b);\n"
        "    x = (x < u, s.b);\n"
        "    return c + n + o + (x << 40);\n"
        "}\n",
        // A rejected automatic pointer initializer keeps each complete operand. The replacement accepts
        // the declared function, qualified, atomic, address-space and variably modified pointer types.
        // A correct format and an incomplete comparison leave no additional warnings.
        "int printf(const char *, ...);\n"
        "struct S { int a; };\n"
        "typedef int (*Callback)(int);\n"
        "int *call(int, int, int, int);\n"
        "int f(struct S s, int x, unsigned u, int n)\n"
        "{\n"
        "    Callback p = printf(\"%d\", 1.5) + s.b;\n"
        "    int *const q = (s.b, printf(\"%s\", 1));\n"
        "    _Atomic(int *) a = (printf(\"%d\", 2.5), s.b);\n"
        "    int (*v)[n] = ((x = x), s.b);\n"
        "    int __attribute__((address_space(1))) *space = (s.b, printf(\"%d\", 3.5));\n"
        "    int *multi = ((printf(\"%d\", 4.5), s.b), (printf(\"%s\", 2), s.c), (int *)0);\n"
        "    int *arguments = call(printf(\"%d\", 6.5), s.b, printf(\"%s\", 3), s.c);\n"
        "    int *statement = ({ x = x; s.b; });\n"
        "    int *comparison = (x < u, s.b);\n"
        "    int *correct_format = (printf(\"%d\", x), s.b);\n"
        "    for (int *first = (printf(\"%d\", 5.5), s.b), *second = &x; first != second; ++first) {}\n"
        "    (void)a; (void)v; (void)space; (void)arguments; (void)statement;\n"
        "    return p != 0 || q != multi || comparison != correct_format;\n"
        "}\n"
        "int valid(int *p) { int *const q = p; return q != 0; }\n",
        // A bodyless unit retains recovery diagnostics for file-scope scalar initializers. An extern warning
        // follows expression construction. An unresolved name suppresses it.
        "int printf(const char *, ...);\n"
        "struct S { int a; } s;\n"
        "static int scalar = (printf(\"%d\", 1.5), s.b);\n"
        "extern int *external = (printf(\"%s\", 1), s.b);\n"
        "static _Thread_local int *const local = (s.b, printf(\"%d\", 2.5));\n"
        "extern int alias_error __attribute__((alias(\"s\"))) = (printf(\"%d\", 4.5), s.b);\n"
        "extern int unresolved[] = { missing };\n"
        "extern int valid = (1, 2);\n",
        // The extra operand reading coexists with the original reading's recovery of later string literals.
        "int printf(const char *, ...);\n"
        "struct S { int a; } s;\n"
        "static int scalar = (printf(\"%d\", 1.5), s.b);\n"
        "const char *str = \"\\x123\";\n"
        "__attribute__((deprecated(\"\\e\"))) int y;\n"
        "_Static_assert(1, \"\\q\");\n",
        // At block scope the independent construction warnings survive. The incomplete comparison and the
        // valid formats stay quiet, and the replacement is never planned as a static initializer.
        // The file-scope control warns before its constant-initialization error.
        "int printf(const char *, ...);\n"
        "extern int nonconstant = (printf(\"%d\", 3.5), 1);\n"
        "struct S { int a; };\n"
        "int f(struct S s, int x, unsigned u)\n"
        "{\n"
        "    static int p = (printf(\"%d\", 1.5), s.b);\n"
        "    static const int q = (s.b, printf(\"%s\", 1));\n"
        "    static int *r = ((x = x), s.b);\n"
        "    static _Thread_local int *const t = (printf(\"%d\", 2.5), s.b);\n"
        "    static int comparison = (x < u, s.b);\n"
        "    static _Thread_local int good_format = (printf(\"%d\", x), s.b);\n"
        "    static int valid = 3;\n"
        "    return p + q + comparison + good_format + valid + (r == t);\n"
        "}\n",
        // An array of unknown size whose initializer has an error (#1447) stays declared, of its incomplete type, as clang's
        // does: the view keeps it `extern` without its initializer (a static one's storage replaced), so the bodies that use
        // it keep their warnings, and a list's, whose size the first reading took from it, is no tentative definition.
        "int y[] = undeclared;\n"
        "int a[] = { undeclared2, 2 };\n"
        "static int b[] = { undeclared3 };\n"
        "const char *names[] = { \"x\", undeclared5 };\n"
        "int f(int x)\n"
        "{\n"
        "    int unused;\n"
        "    if (x = 1) return a[0] + b[0];\n"
        "    return y[0] + (x << 40) + (names[0] != 0);\n"
        "}\n"
        "int g(int x)\n"
        "{\n"
        "    int d[] = { undeclared6 };\n"
        "    static int e[] = undeclared7;\n"
        "    int w;\n"
        "    return d[0] + e[0] + (x << 41);\n"
        "}\n",
    };
    static const char* const standards[] = { "-std=gnu17", "-std=gnu23" };
    static const char* const options[][2] = { { "-Wall", NULL }, { "-Wall", "-Wextra" } };
    enum { LINES = 16384 };
    char* expected_lines = malloc(LINES);
    char* actual_lines = malloc(LINES);
    char source[PATH_MAX];
    char object[PATH_MAX];
    snprintf(object, sizeof(object), "%s/structural-recovery.o", directory);
    for (uint32_t f = 0; expected_lines != NULL && actual_lines != NULL && f < BUSTER_ARRAY_LENGTH(fixtures); f += 1)
    {
        snprintf(source, sizeof(source), "%s/structural-recovery-%u.c", directory, f);
        const bool made = parse_test_write(source, fixtures[f], strlen(fixtures[f]));
        for (uint32_t s = 0; made && s < BUSTER_ARRAY_LENGTH(standards); s += 1)
        {
            for (uint32_t o = 0; o < BUSTER_ARRAY_LENGTH(options); o += 1)
            {
                char* arguments[12] = { (char*)clang, (char*)standards[s], "-fsyntax-only", "-fno-caret-diagnostics", source };
                uint32_t count = 5;
                // The deferred readings' arguments: -c's, of no object (-fsyntax-only starts no lanes).
                char* compile[16] = { (char*)executable, (char*)standards[s], "-c", "-o", object, "-fno-caret-diagnostics", source };
                uint32_t compile_count = 7;
                for (uint32_t a = 0; a < 2 && options[o][a] != NULL; a += 1)
                {
                    arguments[count++] = (char*)options[o][a];
                    compile[compile_count++] = (char*)options[o][a];
                }
                arguments[count] = NULL;
                char* expected = NULL;
                const int oracle = check_test_driver_spawn(arguments, &expected);
                const bool lines = expected != NULL && check_test_diagnostic_lines(expected, expected_lines, LINES);
                check_test_expect(test, lines && oracle != 0, "structural recovery: clang rejects the fixture and its lines are read");
                // The vector path, the scalar one, and deferred bodies on 1, 2 and 3 lanes.
                static const char* const mode_lanes[] = { NULL, NULL, "1", "2", "3" };
                for (uint32_t mode = 0; lines && mode < BUSTER_ARRAY_LENGTH(mode_lanes); mode += 1)
                {
                    arguments[0] = (char*)executable;
                    uint32_t at = count;
                    char** spawned = arguments;
                    if (mode == 1)
                    {
                        arguments[at++] = "--scalar";
                        arguments[at] = NULL;
                    }
                    else if (mode_lanes[mode] != NULL)
                    {
                        at = compile_count;
                        compile[at++] = "--deferred-bodies";
                        compile[at++] = "--lanes";
                        compile[at++] = (char*)mode_lanes[mode];
                        compile[at] = NULL;
                        spawned = compile;
                        unlink(object);
                    }
                    else
                    {
                        arguments[at] = NULL;
                    }
                    char* actual = NULL;
                    const int status = check_test_driver_spawn(spawned, &actual);
                    const bool written = spawned == compile && access(object, F_OK) == 0;
                    const bool same = actual != NULL && check_test_diagnostic_lines(actual, actual_lines, LINES) && strcmp(expected_lines, actual_lines) == 0;
                    char description[8192];
                    snprintf(description, sizeof(description), "structural recovery %u, %s %s %s, mode %u: status %d (clang %d), lines\n%s(clang\n%s)", f,
                             standards[s], options[o][0], options[o][1] != NULL ? options[o][1] : "", mode, status, oracle, actual_lines, expected_lines);
                    check_test_expect(test, same && (status != 0) == (oracle != 0) && !written, description);
                    free(actual);
                }
                free(expected);
            }
        }
        // -c is refused, and writes no object, by both paths.
        for (uint32_t scalar = 0; made && scalar < 2; scalar += 1)
        {
            unlink(object);
            char* arguments[] = { (char*)executable, "-std=gnu17", "-c", source, "-o", object, scalar != 0 ? "--scalar" : NULL, NULL };
            char* text = NULL;
            const int status = check_test_driver_spawn(arguments, &text);
            const bool written = access(object, F_OK) == 0;
            char description[256];
            snprintf(description, sizeof(description), "structural recovery %u, -c by the %s path: refused (status %d), no object", f,
                     scalar != 0 ? "scalar" : "vector", status);
            check_test_expect(test, status != 0 && !written, description);
            free(text);
        }
        check_test_expect(test, made, "structural recovery: fixture written");
        unlink(source);
    }
    unlink(object);
    free(expected_lines);
    free(actual_lines);
}
