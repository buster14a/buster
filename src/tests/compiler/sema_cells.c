// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The cells of tests/compiler/sema.c, which includes this file: matrices of forms (rows) and places (columns).
//
// A cell's unit is its matrix's head and the place's text, in which these stand for the row:
//   %1        what the row needs before it (`more`)
//   %2        the specifiers that the row starts with (`spec`)
//   %R{name}  the row with `name` for its `@`
//   %D{name}  the same without the specifiers
//   %V{name}  the second row, in a matrix that crosses its rows with themselves
//   %%        a `%`
// The unit defines `s`, whose value or address is the answer; in a matrix that runs, the program prints it.
//
// To add a row or a place, edit the tables and write the answers again (wf_sema --refresh).

#include "gen_model.h"

typedef struct SemaRow SemaRow;
struct SemaRow
{
    const char* text; // its name in the files too, unless `name` is set
    const char* more;
    const char* spec;
    const char* name;
};

#define BUSTER_SEMA_FORM(text) { text, NULL, NULL, NULL }
#define BUSTER_SEMA_DECLARATOR(text, more, spec) { text, more, spec, NULL }

typedef struct SemaPlace SemaPlace;
struct SemaPlace
{
    const char* name;
    const char* text;
};

typedef struct SemaMatrix SemaMatrix;
struct SemaMatrix
{
    const char* name;
    const char* head;
    const SemaRow* rows;
    const SemaPlace* places;
    uint32_t row_count;
    uint32_t place_count;
    bool crossed; // a cell is a pair of rows in a place
    bool runs;
    const char* rest; // the file beside EXPECTED that holds the rest of each program, and that clang compiles, or NULL
};

// A function around a constant v, whose value a static local carries out. Its address leaves too, so that no optimizer
// drops it.
#define BUSTER_SEMA_IN_FUNCTION(before, v) "int *f(void)\n{\n    " before "\n    enum { R = " v " };\n    static int s = R;\n    return &s;\n}\n"
#define BUSTER_SEMA_AT_FILE(v) "enum { R = " v " };\nint s = R;\n"

// Sixteen struct definitions inside one another; and struct NK, whose member is an N(K - 1), for initializers as deep.
#define BUSTER_SEMA_OPEN4 "struct { struct { struct { struct { "
#define BUSTER_SEMA_CLOSE4 "} m; } m; } m; } m; "
#define BUSTER_SEMA_OPEN16 BUSTER_SEMA_OPEN4 BUSTER_SEMA_OPEN4 BUSTER_SEMA_OPEN4 BUSTER_SEMA_OPEN4
#define BUSTER_SEMA_CLOSE16 BUSTER_SEMA_CLOSE4 BUSTER_SEMA_CLOSE4 BUSTER_SEMA_CLOSE4 BUSTER_SEMA_CLOSE4
#define BUSTER_SEMA_NEST(a, b) "struct N" #b " { struct N" #a " m; };\n"
#define BUSTER_SEMA_NESTED                                                                                                                                     \
    "struct N1 { int m, n; };\n" BUSTER_SEMA_NEST(1, 2) BUSTER_SEMA_NEST(2, 3) BUSTER_SEMA_NEST(3, 4) BUSTER_SEMA_NEST(4, 5) BUSTER_SEMA_NEST(5, 6)               \
        BUSTER_SEMA_NEST(6, 7) BUSTER_SEMA_NEST(7, 8) BUSTER_SEMA_NEST(8, 9) BUSTER_SEMA_NEST(9, 10) BUSTER_SEMA_NEST(10, 11) BUSTER_SEMA_NEST(11, 12)            \
            BUSTER_SEMA_NEST(12, 13) BUSTER_SEMA_NEST(13, 14) BUSTER_SEMA_NEST(14, 15) BUSTER_SEMA_NEST(15, 16) BUSTER_SEMA_NEST(16, 17) BUSTER_SEMA_NEST(17, 18) \
                BUSTER_SEMA_NEST(18, 19)

// ---------------------------------------------------------------------------------------------------------------
// decl: declarators in every place a type can stand. A row's `more` builds the same type from typedefs, as E, so a cell
// says whether the two are one type (1000) and how large it is.

#define BUSTER_SEMA_DECL_HEAD                                                                                                                                  \
    "struct P { int a; short b; };\nenum N { N0, N1 };\ntypedef int F(int);\ntypedef int A[3];\ntypedef int V __attribute__((vector_size(16)));\n"             \
    "typedef int L __attribute__((aligned(64)));\n#define Z(e) (_Generic(&(e), E *: 1000, default: 0) + (int)sizeof(e))\n"                                      \
    "#define Y(t) (_Generic((t *)0, E *: 1000, default: 0) + (int)sizeof(t))\n"

#define BUSTER_SEMA_P6 "typedef int *P1; typedef P1 *P2; typedef P2 *P3; typedef P3 *P4; typedef P4 *P5; typedef P5 *P6;"
#define BUSTER_SEMA_F3 "typedef int F1(void); typedef F1 *Q1; typedef Q1 *Q2; typedef Q2 *Q3;"
#define BUSTER_SEMA_A7 "typedef int A1[2]; typedef A1 A2[1]; typedef A2 A3[1]; typedef A3 A4[1]; typedef A4 A5[1]; typedef A5 A6[1]; typedef A6 A7[1];"
#define BUSTER_SEMA_INT8 "int, int, int, int, int, int, int, int"
#define BUSTER_SEMA_INT32 BUSTER_SEMA_INT8 ", " BUSTER_SEMA_INT8 ", " BUSTER_SEMA_INT8 ", " BUSTER_SEMA_INT8
#define BUSTER_SEMA_INT64 BUSTER_SEMA_INT32 ", " BUSTER_SEMA_INT32

static const SemaRow sema_declarators[] = {
    BUSTER_SEMA_DECLARATOR("int @", "typedef int E;", "int"),
    BUSTER_SEMA_DECLARATOR("int ((@))", "typedef int E;", "int"),
    BUSTER_SEMA_DECLARATOR("int *@", "typedef int *E;", "int"),
    BUSTER_SEMA_DECLARATOR("int *(@)", "typedef int *E;", "int"),
    BUSTER_SEMA_DECLARATOR("int **@", "typedef int *P1; typedef P1 *E;", "int"),
    BUSTER_SEMA_DECLARATOR("const int *@", "typedef const int C; typedef C *E;", "const int"),
    BUSTER_SEMA_DECLARATOR("int const *@", "typedef const int C; typedef C *E;", "int const"),
    BUSTER_SEMA_DECLARATOR("int *const @", "typedef int *P1; typedef const P1 E;", "int"),
    BUSTER_SEMA_DECLARATOR("int *volatile *@", "typedef int *P1; typedef volatile P1 V1; typedef V1 *E;", "int"),
    BUSTER_SEMA_DECLARATOR("const char *const *const @", "typedef const char C; typedef C *P1; typedef const P1 C1; typedef C1 *P2; typedef const P2 E;", "const char"),
    BUSTER_SEMA_DECLARATOR("int *restrict @", "typedef int *P1; typedef P1 restrict E;", "int"),
    BUSTER_SEMA_DECLARATOR("int *const *volatile *@", "typedef int *P1; typedef const P1 C1; typedef C1 *P2; typedef volatile P2 V2; typedef V2 *E;", "int"),
    BUSTER_SEMA_DECLARATOR("const int ****@", "typedef const int C; typedef C *P1; typedef P1 *P2; typedef P2 *P3; typedef P3 *E;", "const int"),
    BUSTER_SEMA_DECLARATOR("void *@", "typedef void *E;", "void"),
    BUSTER_SEMA_DECLARATOR("const void *@", "typedef const void C; typedef C *E;", "const void"),
    BUSTER_SEMA_DECLARATOR("void **@", "typedef void *P1; typedef P1 *E;", "void"),
    BUSTER_SEMA_DECLARATOR("int @[3]", "typedef int E[3];", "int"),
    BUSTER_SEMA_DECLARATOR("int @[2][3]", "typedef int A1[3]; typedef A1 E[2];", "int"),
    BUSTER_SEMA_DECLARATOR("int *@[3]", "typedef int *P1; typedef P1 E[3];", "int"),
    BUSTER_SEMA_DECLARATOR("const int @[3]", "typedef const int C; typedef C E[3];", "const int"),
    BUSTER_SEMA_DECLARATOR("int (*@)[3]", "typedef int A1[3]; typedef A1 *E;", "int"),
    BUSTER_SEMA_DECLARATOR("int (*@)[]", "typedef int A1[]; typedef A1 *E;", "int"),
    BUSTER_SEMA_DECLARATOR("int (*(@))[3]", "typedef int A1[3]; typedef A1 *E;", "int"),
    BUSTER_SEMA_DECLARATOR("int (*@)[2][3]", "typedef int A1[3]; typedef A1 A2[2]; typedef A2 *E;", "int"),
    BUSTER_SEMA_DECLARATOR("int (**@)[3]", "typedef int A1[3]; typedef A1 *P1; typedef P1 *E;", "int"),
    BUSTER_SEMA_DECLARATOR("int *(*@)[3]", "typedef int *P1; typedef P1 A1[3]; typedef A1 *E;", "int"),
    BUSTER_SEMA_DECLARATOR("int (*@[2])[3]", "typedef int A1[3]; typedef A1 *P1; typedef P1 E[2];", "int"),
    BUSTER_SEMA_DECLARATOR("const int (*@)[3]", "typedef const int C; typedef C A1[3]; typedef A1 *E;", "const int"),
    BUSTER_SEMA_DECLARATOR("int (*const @)[3]", "typedef int A1[3]; typedef A1 *P1; typedef const P1 E;", "int"),
    BUSTER_SEMA_DECLARATOR("int @(void)", "typedef int E(void);", "int"),
    BUSTER_SEMA_DECLARATOR("int @()", "typedef int E();", "int"),
    BUSTER_SEMA_DECLARATOR("int @(int, char *)", "typedef char *P1; typedef int E(int, P1);", "int"),
    BUSTER_SEMA_DECLARATOR("int (@)(int)", "typedef int E(int);", "int"),
    BUSTER_SEMA_DECLARATOR("int (*@)(void)", "typedef int F1(void); typedef F1 *E;", "int"),
    BUSTER_SEMA_DECLARATOR("int (*@)()", "typedef int F1(); typedef F1 *E;", "int"),
    BUSTER_SEMA_DECLARATOR("int (*const @)(void)", "typedef int F1(void); typedef F1 *P1; typedef const P1 E;", "int"),
    BUSTER_SEMA_DECLARATOR("int (**@)(void)", "typedef int F1(void); typedef F1 *P1; typedef P1 *E;", "int"),
    BUSTER_SEMA_DECLARATOR("int (*@)(int, ...)", "typedef int F1(int, ...); typedef F1 *E;", "int"),
    BUSTER_SEMA_DECLARATOR("int (*@)(const int *)", "typedef const int C; typedef C *P1; typedef int F1(P1); typedef F1 *E;", "int"),
    BUSTER_SEMA_DECLARATOR("int (*@)(int *const)", "typedef int *P1; typedef int F1(P1); typedef F1 *E;", "int"),
    BUSTER_SEMA_DECLARATOR("int (*@)(int [3])", "typedef int *P1; typedef int F1(P1); typedef F1 *E;", "int"),
    BUSTER_SEMA_DECLARATOR("int (*@)(int [2][3])", "typedef int A1[3]; typedef A1 *P1; typedef int F1(P1); typedef F1 *E;", "int"),
    BUSTER_SEMA_DECLARATOR("int (*@)(int (int))", "typedef int F0(int); typedef F0 *P1; typedef int F1(P1); typedef F1 *E;", "int"),
    BUSTER_SEMA_DECLARATOR("int (*@)(int (*)(int), int)", "typedef int F0(int); typedef F0 *P1; typedef int F1(P1, int); typedef F1 *E;", "int"),
    BUSTER_SEMA_DECLARATOR("const char *(*@)(const char *)", "typedef const char C; typedef C *P1; typedef P1 F1(P1); typedef F1 *E;", "const char"),
    BUSTER_SEMA_DECLARATOR("void (*@)(void)", "typedef void F1(void); typedef F1 *E;", "void"),
    BUSTER_SEMA_DECLARATOR("int (*@[3])(void)", "typedef int F1(void); typedef F1 *P1; typedef P1 E[3];", "int"),
    BUSTER_SEMA_DECLARATOR("int (*(*@)(int))(char)", "typedef int F1(char); typedef F1 *P1; typedef P1 F2(int); typedef F2 *E;", "int"),
    BUSTER_SEMA_DECLARATOR("int (*(*@)(void))[3]", "typedef int A1[3]; typedef A1 *P1; typedef P1 F1(void); typedef F1 *E;", "int"),
    BUSTER_SEMA_DECLARATOR("int (*(*@)[3])(void)", "typedef int F1(void); typedef F1 *P1; typedef P1 A1[3]; typedef A1 *E;", "int"),
    BUSTER_SEMA_DECLARATOR("int (*(*@[2])(int))(char)", "typedef int F1(char); typedef F1 *P1; typedef P1 F2(int); typedef F2 *P2; typedef P2 E[2];", "int"),
    BUSTER_SEMA_DECLARATOR("int (*@(int))(char)", "typedef int F1(char); typedef F1 *P1; typedef P1 E(int);", "int"),
    BUSTER_SEMA_DECLARATOR("int (*@(void))[3]", "typedef int A1[3]; typedef A1 *P1; typedef P1 E(void);", "int"),
    BUSTER_SEMA_DECLARATOR("void (*@(int, void (*)(int)))(int)", "typedef void F1(int); typedef F1 *P1; typedef P1 E(int, P1);", "void"),
    BUSTER_SEMA_DECLARATOR("int (*(*(*@)(void))(int))(char)", "typedef int F1(char); typedef F1 *P1; typedef P1 F2(int); typedef F2 *P2; typedef P2 F3(void); typedef F3 *E;", "int"),
    BUSTER_SEMA_DECLARATOR("F @", "typedef int E(int);", "F"),
    BUSTER_SEMA_DECLARATOR("F *@", "typedef int F1(int); typedef F1 *E;", "F"),
    BUSTER_SEMA_DECLARATOR("F **@", "typedef int F1(int); typedef F1 *P1; typedef P1 *E;", "F"),
    BUSTER_SEMA_DECLARATOR("F *@[2]", "typedef int F1(int); typedef F1 *P1; typedef P1 E[2];", "F"),
    BUSTER_SEMA_DECLARATOR("F *(*@)(F *)", "typedef int F1(int); typedef F1 *P1; typedef P1 F2(P1); typedef F2 *E;", "F"),
    BUSTER_SEMA_DECLARATOR("A @", "typedef int E[3];", "A"),
    BUSTER_SEMA_DECLARATOR("A *@", "typedef int A1[3]; typedef A1 *E;", "A"),
    BUSTER_SEMA_DECLARATOR("A @[2]", "typedef int A1[3]; typedef A1 E[2];", "A"),
    BUSTER_SEMA_DECLARATOR("const A @", "typedef const int C; typedef C E[3];", "const A"),
    BUSTER_SEMA_DECLARATOR("const A *@", "typedef const int C; typedef C A1[3]; typedef A1 *E;", "const A"),
    BUSTER_SEMA_DECLARATOR("struct P @", "typedef struct P E;", "struct P"),
    BUSTER_SEMA_DECLARATOR("const struct P *@", "typedef const struct P C; typedef C *E;", "const struct P"),
    BUSTER_SEMA_DECLARATOR("struct P (*@)[2]", "typedef struct P A1[2]; typedef A1 *E;", "struct P"),
    BUSTER_SEMA_DECLARATOR("struct P (*@)(struct P)", "typedef struct P F1(struct P); typedef F1 *E;", "struct P"),
    BUSTER_SEMA_DECLARATOR("enum N @", "typedef enum N E;", "enum N"),
    BUSTER_SEMA_DECLARATOR("enum N *@", "typedef enum N N2; typedef N2 *E;", "enum N"),
    BUSTER_SEMA_DECLARATOR("enum N (*@)[2]", "typedef enum N A1[2]; typedef A1 *E;", "enum N"),
    BUSTER_SEMA_DECLARATOR("enum N (*@)(enum N)", "typedef enum N F1(enum N); typedef F1 *E;", "enum N"),
    BUSTER_SEMA_DECLARATOR("signed char *@", "typedef signed char T1; typedef T1 *E;", "signed char"),
    BUSTER_SEMA_DECLARATOR("unsigned long *@", "typedef unsigned long T1; typedef T1 *E;", "unsigned long"),
    BUSTER_SEMA_DECLARATOR("long long (*@)[2]", "typedef long long A1[2]; typedef A1 *E;", "long long"),
    BUSTER_SEMA_DECLARATOR("_Bool *@", "typedef _Bool T1; typedef T1 *E;", "_Bool"),
    BUSTER_SEMA_DECLARATOR("__int128 *@", "typedef __int128 T1; typedef T1 *E;", "__int128"),
    BUSTER_SEMA_DECLARATOR("long double *@", "typedef long double T1; typedef T1 *E;", "long double"),
    BUSTER_SEMA_DECLARATOR("_Complex double *@", "typedef _Complex double T1; typedef T1 *E;", "_Complex double"),
    BUSTER_SEMA_DECLARATOR("V @", "typedef V E;", "V"),
    BUSTER_SEMA_DECLARATOR("V *@", "typedef V T1; typedef T1 *E;", "V"),
    BUSTER_SEMA_DECLARATOR("L @", "typedef L E;", "L"),
    BUSTER_SEMA_DECLARATOR("L *@", "typedef L T1; typedef T1 *E;", "L"),
    BUSTER_SEMA_DECLARATOR("_Atomic int @", "typedef _Atomic(int) E;", "_Atomic int"),
    BUSTER_SEMA_DECLARATOR("_Atomic int *@", "typedef _Atomic(int) T1; typedef T1 *E;", "_Atomic int"),
    BUSTER_SEMA_DECLARATOR("int *_Atomic @", "typedef int *P1; typedef _Atomic(P1) E;", "int"),
    // The limits: seven and more pointers, four and more to a function, eight and more dimensions, C17's twelve.
    BUSTER_SEMA_DECLARATOR("int *******@", BUSTER_SEMA_P6 " typedef P6 *E;", "int"),
    BUSTER_SEMA_DECLARATOR("int ********@", BUSTER_SEMA_P6 " typedef P6 *P7; typedef P7 *E;", "int"),
    BUSTER_SEMA_DECLARATOR("int ************@", BUSTER_SEMA_P6 " typedef P6 *P7; typedef P7 *P8; typedef P8 *P9; typedef P9 *P10; typedef P10 *P11; typedef P11 *E;", "int"),
    BUSTER_SEMA_DECLARATOR("int (****@)(void)", BUSTER_SEMA_F3 " typedef Q3 *E;", "int"),
    BUSTER_SEMA_DECLARATOR("int (*****@)(void)", BUSTER_SEMA_F3 " typedef Q3 *Q4; typedef Q4 *E;", "int"),
    BUSTER_SEMA_DECLARATOR("int (******@)(void)", BUSTER_SEMA_F3 " typedef Q3 *Q4; typedef Q4 *Q5; typedef Q5 *E;", "int"),
    BUSTER_SEMA_DECLARATOR("int @[1][1][1][1][1][1][1][2]", BUSTER_SEMA_A7 " typedef A7 E[1];", "int"),
    BUSTER_SEMA_DECLARATOR("int @[1][1][1][1][1][1][1][1][2]", BUSTER_SEMA_A7 " typedef A7 A8[1]; typedef A8 E[1];", "int"),
    BUSTER_SEMA_DECLARATOR("int @[1][1][1][1][1][1][1][1][1][1][1][2]", BUSTER_SEMA_A7 " typedef A7 A8[1]; typedef A8 A9[1]; typedef A9 A10[1]; typedef A10 A11[1]; typedef A11 E[1];", "int"),
    BUSTER_SEMA_DECLARATOR("int *(*(*(*(*(*@[2])(void))[2])(void))[2])(void)", "typedef int *T1; typedef T1 T2(void); typedef T2 *T3; typedef T3 T4[2]; typedef T4 *T5; typedef T5 T6(void); typedef T6 *T7; typedef T7 T8[2]; typedef T8 *T9; typedef T9 T10(void); typedef T10 *T11; typedef T11 E[2];", "int"),
    { "int (*@)(" BUSTER_SEMA_INT64 ")", "typedef int F1(" BUSTER_SEMA_INT64 "); typedef F1 *E;", "int", "int (*@)(64 int)" },
    { "int (*@)(" BUSTER_SEMA_INT64 ", int)", "typedef int F1(" BUSTER_SEMA_INT64 ", int); typedef F1 *E;", "int", "int (*@)(65 int)" },
};

static const SemaPlace sema_decl_places[] = {
    { "file", "%1\n%R{x};\n" BUSTER_SEMA_AT_FILE("Z(x)") },
    { "static", "%1\nstatic %R{x};\n" BUSTER_SEMA_AT_FILE("Z(x)") },
    { "extern", "%1\nextern %R{x};\n" BUSTER_SEMA_AT_FILE("Z(x)") },
    { "in-parentheses", "%1\n%R{(x)};\n" BUSTER_SEMA_AT_FILE("Z(x)") },
    { "second-in-list", "%1\n%2 *q0, %D{x};\n" BUSTER_SEMA_AT_FILE("Z(x)") },
    { "declared-twice", "%1\nextern %R{x};\nextern %R{x};\n" BUSTER_SEMA_AT_FILE("Z(x)") },
    { "member", "%1\nstruct M { char q0; %R{x}; };\nextern struct M m;\n" BUSTER_SEMA_AT_FILE("Z(m.x)") },
    { "second-member", "%1\nunion M { %2 *q0, %D{x}; };\nextern union M m;\n" BUSTER_SEMA_AT_FILE("Z(m.x)") },
    { "typedef", "%1\ntypedef %R{x};\n" BUSTER_SEMA_AT_FILE("Y(x)") },
    { "block", "%1\n" BUSTER_SEMA_IN_FUNCTION("%R{x};", "Z(x)") },
    { "block-static", "%1\n" BUSTER_SEMA_IN_FUNCTION("static %R{x};", "Z(x)") },
    { "block-extern", "%1\n" BUSTER_SEMA_IN_FUNCTION("extern %R{x};", "Z(x)") },
    { "block-list", "%1\n" BUSTER_SEMA_IN_FUNCTION("%2 *q0, %D{x};", "Z(x)") },
    { "block-typedef", "%1\n" BUSTER_SEMA_IN_FUNCTION("typedef %R{x};", "Y(x)") },
    { "for", "%1\nint *f(void)\n{\n    for (%R{x};;)\n    {\n        enum { R = Z(x) };\n        static int s = R;\n        return &s;\n    }\n}\n" },
    { "parameter", "%1\nint *f(%R{x})\n{\n    enum { R = Z(x) };\n    static int s = R;\n    return &s;\n}\n" },
    { "old-parameter", "%1\nint *f(x)\n    %R{x};\n{\n    enum { R = Z(x) };\n    static int s = R;\n    return &s;\n}\n" },
    { "prototype", "%1\nint f(%R{x});\n" BUSTER_SEMA_AT_FILE("_Generic(&f, int (*)(E): 1, default: 0)") },
    { "abstract-prototype", "%1\nint f(%R{});\n" BUSTER_SEMA_AT_FILE("_Generic(&f, int (*)(E): 1, default: 0)") },
    { "returned", "%1\n%R{f(void)};\n" BUSTER_SEMA_AT_FILE("_Generic(&f, E (*)(void): 1, default: 0)") },
    { "sizeof", "%1\n" BUSTER_SEMA_AT_FILE("sizeof(%R{})") },
    { "alignof", "%1\n" BUSTER_SEMA_AT_FILE("_Alignof(%R{})") },
    { "typeof", "%1\nextern __typeof__(%R{}) x;\n" BUSTER_SEMA_AT_FILE("Z(x)") },
    { "cast", "%1\n" BUSTER_SEMA_AT_FILE("_Generic((%R{})0, E: 1, default: 0)") },
    { "compound-literal", "%1\n" BUSTER_SEMA_IN_FUNCTION("", "Z((%R{}){ 0 })") },
    { "association", "%1\n" BUSTER_SEMA_AT_FILE("_Generic(*(E *)0, %R{}: 1, default: 0)") },
    { "va-arg", "%1\nint *f(int n, ...)\n{\n    __builtin_va_list ap;\n    enum { R = _Generic(__builtin_va_arg(ap, %R{}), E: 1, default: 0) };\n    static int s = R;\n    return &s;\n}\n" },
};

// ---------------------------------------------------------------------------------------------------------------
// type: pairs of types under the rules that compare them. A typedef can be repeated only with the same type; `_Generic`
// and a second declaration ask for a compatible one.

static const SemaRow sema_type_rows[] = {
    BUSTER_SEMA_FORM("int @"),
    BUSTER_SEMA_FORM("unsigned @"),
    BUSTER_SEMA_FORM("long @"),
    BUSTER_SEMA_FORM("long long @"),
    BUSTER_SEMA_FORM("char @"),
    BUSTER_SEMA_FORM("signed char @"),
    BUSTER_SEMA_FORM("_Bool @"),
    BUSTER_SEMA_FORM("enum N @"),
    BUSTER_SEMA_FORM("enum M @"),
    BUSTER_SEMA_FORM("struct P @"),
    BUSTER_SEMA_FORM("struct Q @"),
    BUSTER_SEMA_FORM("_Atomic int @"),
    BUSTER_SEMA_FORM("L @"),
    BUSTER_SEMA_FORM("const int @"),
    BUSTER_SEMA_FORM("void *@"),
    BUSTER_SEMA_FORM("int *@"),
    BUSTER_SEMA_FORM("const int *@"),
    BUSTER_SEMA_FORM("int *const @"),
    BUSTER_SEMA_FORM("const int **@"),
    BUSTER_SEMA_FORM("L *@"),
    BUSTER_SEMA_FORM("int @[3]"),
    BUSTER_SEMA_FORM("int @[4]"),
    BUSTER_SEMA_FORM("int @[]"),
    BUSTER_SEMA_FORM("const int @[3]"),
    BUSTER_SEMA_FORM("const A @"),
    BUSTER_SEMA_FORM("int (*@)[3]"),
    BUSTER_SEMA_FORM("int (*@)[]"),
    BUSTER_SEMA_FORM("int @(void)"),
    BUSTER_SEMA_FORM("int @()"),
    BUSTER_SEMA_FORM("int @(int)"),
    BUSTER_SEMA_FORM("int @(const int)"),
    BUSTER_SEMA_FORM("int @(float)"),
    BUSTER_SEMA_FORM("int @(int, ...)"),
    BUSTER_SEMA_FORM("const int @(void)"),
    BUSTER_SEMA_FORM("int @(int *)"),
    BUSTER_SEMA_FORM("int @(const int *)"),
    BUSTER_SEMA_FORM("int @(int [3])"),
    BUSTER_SEMA_FORM("int (*@)(void)"),
    BUSTER_SEMA_FORM("int (*@)()"),
    BUSTER_SEMA_FORM("int (*@)(int)"),
};

#define BUSTER_SEMA_TYPE_HEAD                                                                                                                                  \
    "struct P { int a; };\nstruct Q { int a; };\nenum N { N0 };\nenum M { M0 };\ntypedef int A[3];\ntypedef int L __attribute__((aligned(64)));\nextern int c;\n" \
    "#define K(e) (_Generic((e), void *: 1, default: 0) + _Generic((e), const void *: 2, default: 0) + _Generic((e), A1 *: 4, default: 0) + _Generic((e), B1 *: 8, default: 0))\n"

static const SemaPlace sema_type_places[] = {
    { "generic", "typedef %R{A1};\ntypedef %V{B1};\n" BUSTER_SEMA_AT_FILE("_Generic((A1 *)0, B1 *: 1, default: 2)") },
    { "same", "typedef %R{T};\ntypedef %V{T};\nint s = 1;\n" },
    { "declared", "extern %R{x};\nextern %V{x};\nint s = 1;\n" },
    { "condition", "typedef %R{A1};\ntypedef %V{B1};\nextern A1 *a;\nextern B1 *b;\n" BUSTER_SEMA_AT_FILE("K(c ? a : b)") },
};

// depth: pointers one level apart, up to C17's twelve.
static const SemaRow sema_depth_rows[] = {
    BUSTER_SEMA_FORM("int ******@"),
    BUSTER_SEMA_FORM("int *******@"),
    BUSTER_SEMA_FORM("int ********@"),
    BUSTER_SEMA_FORM("int *********@"),
    BUSTER_SEMA_FORM("int ************@"),
    BUSTER_SEMA_FORM("const int ***@"),
    BUSTER_SEMA_FORM("const int ********@"),
    BUSTER_SEMA_FORM("int (***@)(void)"),
    BUSTER_SEMA_FORM("int (****@)(void)"),
    BUSTER_SEMA_FORM("int (*****@)(void)"),
    BUSTER_SEMA_FORM("int (******@)(void)"),
};

static const SemaPlace sema_depth_places[] = {
    { "generic", "extern %R{x};\n" BUSTER_SEMA_AT_FILE("_Generic(x, %V{}: 1, default: 2)") },
    { "same", "typedef %R{T};\ntypedef %V{T};\nint s = 1;\n" },
    { "round-trip", "extern %R{x};\ntypedef %V{B1};\n" BUSTER_SEMA_AT_FILE("_Generic(*&x, B1: 1, default: 2) + 4 * _Generic(&*x, B1: 1, default: 2)") },
};

// aligned: a typedef repeated with another alignment, which its own `aligned` asks for or the typedef that it names has.
#define BUSTER_SEMA_ALIGNED_HEAD "typedef int A1 __attribute__((aligned(1)));\ntypedef int A64 __attribute__((aligned(64)));\n"

static const SemaRow sema_aligned_rows[] = {
    BUSTER_SEMA_FORM("typedef int T;"),
    BUSTER_SEMA_FORM("typedef int T __attribute__((aligned(1)));"),
    BUSTER_SEMA_FORM("typedef int T __attribute__((aligned(2)));"),
    BUSTER_SEMA_FORM("typedef int T __attribute__((aligned(32)));"),
    BUSTER_SEMA_FORM("typedef int T __attribute__((aligned(64)));"),
    BUSTER_SEMA_FORM("typedef int T __attribute__((aligned(4)));"),
    BUSTER_SEMA_FORM("typedef A1 T;"),
    BUSTER_SEMA_FORM("typedef A64 T;"),
    BUSTER_SEMA_FORM("typedef A64 T __attribute__((aligned(1)));"),
};

static const SemaPlace sema_aligned_places[] = {
    { "typedef", "%R{}\n%V{}\n" BUSTER_SEMA_AT_FILE("_Alignof(T)") },
    { "pointer", "%R{}\n%V{}\nextern T *p;\n" BUSTER_SEMA_AT_FILE("_Alignof(*p)") },
    { "member", "%R{}\n%V{}\nstruct M { char c; T x; };\n" BUSTER_SEMA_AT_FILE("sizeof(struct M)") },
};

// vector: vector types that differ in their alignment, as `__m128i` and `__m128i_u` do, are one type.
static const SemaRow sema_vector_rows[] = {
    BUSTER_SEMA_FORM("typedef int @ __attribute__((vector_size(16)))"),
    BUSTER_SEMA_FORM("typedef int @ __attribute__((vector_size(16), aligned(16)))"),
    BUSTER_SEMA_FORM("typedef int @ __attribute__((vector_size(16), aligned(1)))"),
    BUSTER_SEMA_FORM("typedef int @ __attribute__((vector_size(16), may_alias))"),
    BUSTER_SEMA_FORM("typedef V @ __attribute__((aligned(1)))"),
    BUSTER_SEMA_FORM("typedef unsigned @ __attribute__((vector_size(16)))"),
};

static const SemaPlace sema_vector_places[] = {
    { "generic", "%R{A1};\n%V{B1};\nextern A1 a;\n" BUSTER_SEMA_AT_FILE("_Generic(a, B1: 1, default: 2)") },
    { "pointer", "%R{A1};\n%V{B1};\nextern A1 a;\n" BUSTER_SEMA_AT_FILE("_Generic(&a, B1 *: 1, default: 2)") },
    { "repeated", "%R{T};\n%V{T};\n" BUSTER_SEMA_AT_FILE("_Alignof(T)") },
    { "assigned", "%R{A1};\n%V{B1};\nextern A1 *a;\nextern B1 *b;\nvoid f(void)\n{\n    *a = *b;\n    a = b;\n}\nint s = 1;\n" },
};

// ---------------------------------------------------------------------------------------------------------------
// arith: the type of an operation on two arithmetic types.

#define BUSTER_SEMA_ARITH(id, expr, spelling, width, sign, promotion, use, leaf, arith, tag) [arith] = BUSTER_SEMA_FORM(spelling),
static const SemaRow sema_arith_rows[] = {
    BUSTER_GEN_ABI_TYPES(BUSTER_SEMA_ARITH)
    [1] = BUSTER_SEMA_FORM("char"),
    [10] = BUSTER_SEMA_FORM("long long"),
    BUSTER_SEMA_FORM("unsigned long long"),
    [17] = BUSTER_SEMA_FORM("_Complex float"),
    BUSTER_SEMA_FORM("_Complex double"),
    BUSTER_SEMA_FORM("enum N"),
};
#undef BUSTER_SEMA_ARITH

#define BUSTER_SEMA_ARITH_HEAD                                                                                                                                 \
    "enum N { N0 };\nextern int c;\n#define K(e) _Generic((e), _Bool: 1, char: 2, signed char: 3, unsigned char: 4, short: 5, unsigned short: 6, int: 7, unsigned: 8, " \
    "long: 9, unsigned long: 10, long long: 11, unsigned long long: 12, __int128: 13, unsigned __int128: 14, float: 15, double: 16, long double: 17, "          \
    "_Complex float: 18, _Complex double: 19, _Complex long double: 20, default: 99)\n"

static const SemaPlace sema_arith_places[] = {
    { "sum", "extern %R{} a;\nextern %V{} b;\n" BUSTER_SEMA_AT_FILE("K(a + b)") },
    { "condition", "extern %R{} a;\nextern %V{} b;\n" BUSTER_SEMA_AT_FILE("K(c ? a : b)") },
    { "shift", "extern %R{} a;\nextern %V{} b;\n" BUSTER_SEMA_AT_FILE("K(a << b)") },
    { "assignment", "extern %R{} a;\nextern %V{} b;\n" BUSTER_SEMA_AT_FILE("K(a = b)") },
};

// ---------------------------------------------------------------------------------------------------------------
// expr: what an operation keeps of its operand: type, category, bit-field width, alignment, storage, constant status.

#define BUSTER_SEMA_EXPR_HEAD                                                                                                                                  \
    "typedef int L __attribute__((aligned(64)));\n"                                                                                                            \
    "struct S { int a[2]; int b; unsigned u : 5; int i : 5; unsigned long w : 40; const int k; _Alignas(16) int l; int *p; };\n"                                \
    "extern struct S so;\nextern const struct S cs;\nextern struct S *sp;\nstruct S fs(void);\nint fn(int);\nextern int (*fp)(int);\nextern int c, x, arr[3], m[2][3];\n" \
    "extern const int cx;\nextern volatile int vx;\nextern _Atomic int tx;\nextern _Alignas(32) int ax;\nextern int *p;\nextern int *const cp;\nextern const int *pc;\n" \
    "extern int *_Atomic ap;\nextern void *vp;\nextern L *pl;\nextern int **pp;\nextern unsigned char uc;\nextern double d;\nextern _Thread_local int tl;\n"      \
    "#define K(e) _Generic((e), int: 1, unsigned: 2, long: 3, unsigned long: 4, double: 5, unsigned char: 6, struct S: 7, int *: 10, const int *: 11, "          \
    "volatile int *: 12, _Atomic int *: 13, void *: 14, const void *: 15, int **: 16, int *const *: 17, int *_Atomic *: 18, const int **: 19, struct S *: 20, " \
    "const struct S *: 21, int (*)[3]: 22, int (*)[2][3]: 23, int (*)(int): 24, int (**)(int): 25, char *: 26, char (*)[4]: 27, unsigned char *: 28, "          \
    "unsigned *: 29, double *: 30, int (*)[2]: 31, const int (*)[2]: 32, unsigned long *: 33, default: 99)\n"

#define BUSTER_SEMA_LOCALS "register int r = 1; register int *rp = p; register struct S rs = so; register int ra[2] = { 1, 2 }; int y = 1; const int z0 = 0;"
#define BUSTER_SEMA_EXPR(v) BUSTER_SEMA_IN_FUNCTION(BUSTER_SEMA_LOCALS, v)

static const SemaRow sema_expr_rows[] = {
    BUSTER_SEMA_FORM("x"),
    BUSTER_SEMA_FORM("(x)"),
    BUSTER_SEMA_FORM("__extension__ x"),
    BUSTER_SEMA_FORM("_Generic(0, int: x, default: d)"),
    BUSTER_SEMA_FORM("__builtin_choose_expr(1, x, d)"),
    BUSTER_SEMA_FORM("*&x"),
    BUSTER_SEMA_FORM("+x"),
    BUSTER_SEMA_FORM("~x"),
    BUSTER_SEMA_FORM("!x"),
    BUSTER_SEMA_FORM("(0, x)"),
    BUSTER_SEMA_FORM("(x = 1)"),
    BUSTER_SEMA_FORM("(x += 1)"),
    BUSTER_SEMA_FORM("++x"),
    BUSTER_SEMA_FORM("x++"),
    BUSTER_SEMA_FORM("(c ? x : x)"),
    BUSTER_SEMA_FORM("(c ?: x)"),
    BUSTER_SEMA_FORM("(int)x"),
    BUSTER_SEMA_FORM("(const int)x"),
    BUSTER_SEMA_FORM("({ x; })"),
    BUSTER_SEMA_FORM("cx"),
    BUSTER_SEMA_FORM("(0, cx)"),
    BUSTER_SEMA_FORM("vx"),
    BUSTER_SEMA_FORM("tx"),
    BUSTER_SEMA_FORM("+tx"),
    BUSTER_SEMA_FORM("ax"),
    BUSTER_SEMA_FORM("(ax)"),
    BUSTER_SEMA_FORM("_Generic(0, int: ax)"),
    BUSTER_SEMA_FORM("*&ax"),
    BUSTER_SEMA_FORM("(0, ax)"),
    BUSTER_SEMA_FORM("+ax"),
    BUSTER_SEMA_FORM("uc"),
    BUSTER_SEMA_FORM("+uc"),
    BUSTER_SEMA_FORM("-d"),
    BUSTER_SEMA_FORM("so"),
    BUSTER_SEMA_FORM("so.b"),
    BUSTER_SEMA_FORM("so.k"),
    BUSTER_SEMA_FORM("so.l"),
    BUSTER_SEMA_FORM("(so).l"),
    BUSTER_SEMA_FORM("cs.b"),
    BUSTER_SEMA_FORM("cs.a"),
    BUSTER_SEMA_FORM("cs.a[1]"),
    BUSTER_SEMA_FORM("sp->b"),
    BUSTER_SEMA_FORM("sp->l"),
    BUSTER_SEMA_FORM("sp->p"),
    BUSTER_SEMA_FORM("fs()"),
    BUSTER_SEMA_FORM("fs().b"),
    BUSTER_SEMA_FORM("fs().a[1]"),
    BUSTER_SEMA_FORM("(c ? so : so).b"),
    BUSTER_SEMA_FORM("so.u"),
    BUSTER_SEMA_FORM("(so.u)"),
    BUSTER_SEMA_FORM("__extension__ so.u"),
    BUSTER_SEMA_FORM("_Generic(0, int: so.u)"),
    BUSTER_SEMA_FORM("__builtin_choose_expr(1, so.u, 0)"),
    BUSTER_SEMA_FORM("(0, so.u)"),
    BUSTER_SEMA_FORM("(so.u = 1)"),
    BUSTER_SEMA_FORM("(so.u += 1)"),
    BUSTER_SEMA_FORM("++so.u"),
    BUSTER_SEMA_FORM("so.u++"),
    BUSTER_SEMA_FORM("(c ? so.u : so.u)"),
    BUSTER_SEMA_FORM("(unsigned)so.u"),
    BUSTER_SEMA_FORM("+so.u"),
    BUSTER_SEMA_FORM("({ so.u; })"),
    BUSTER_SEMA_FORM("so.i"),
    BUSTER_SEMA_FORM("so.w"),
    BUSTER_SEMA_FORM("(0, so.w)"),
    BUSTER_SEMA_FORM("+so.w"),
    BUSTER_SEMA_FORM("p"),
    BUSTER_SEMA_FORM("*p"),
    BUSTER_SEMA_FORM("&*p"),
    BUSTER_SEMA_FORM("p + 1"),
    BUSTER_SEMA_FORM("p[1]"),
    BUSTER_SEMA_FORM("cp"),
    BUSTER_SEMA_FORM("&*cp"),
    BUSTER_SEMA_FORM("ap"),
    BUSTER_SEMA_FORM("&*ap"),
    BUSTER_SEMA_FORM("pc"),
    BUSTER_SEMA_FORM("*pc"),
    BUSTER_SEMA_FORM("&*pc"),
    BUSTER_SEMA_FORM("vp"),
    BUSTER_SEMA_FORM("*vp"),
    BUSTER_SEMA_FORM("&*vp"),
    BUSTER_SEMA_FORM("&vp[1]"),
    BUSTER_SEMA_FORM("vp + 1"),
    BUSTER_SEMA_FORM("pl"),
    BUSTER_SEMA_FORM("*pl"),
    BUSTER_SEMA_FORM("pl[1]"),
    BUSTER_SEMA_FORM("*(pl + 1)"),
    BUSTER_SEMA_FORM("*(int *)pl"),
    BUSTER_SEMA_FORM("&*pl"),
    BUSTER_SEMA_FORM("(c ? pl : p)"),
    BUSTER_SEMA_FORM("*(c ? pl : p)"),
    BUSTER_SEMA_FORM("pp[0]"),
    BUSTER_SEMA_FORM("**pp"),
    BUSTER_SEMA_FORM("arr"),
    BUSTER_SEMA_FORM("(arr)"),
    BUSTER_SEMA_FORM("+*arr"),
    BUSTER_SEMA_FORM("*arr"),
    BUSTER_SEMA_FORM("&*arr"),
    BUSTER_SEMA_FORM("&arr[1]"),
    BUSTER_SEMA_FORM("arr + 1"),
    BUSTER_SEMA_FORM("&arr"),
    BUSTER_SEMA_FORM("*&arr"),
    BUSTER_SEMA_FORM("(0, arr)"),
    BUSTER_SEMA_FORM("m"),
    BUSTER_SEMA_FORM("m[1]"),
    BUSTER_SEMA_FORM("*m"),
    BUSTER_SEMA_FORM("&m[1]"),
    BUSTER_SEMA_FORM("fn"),
    BUSTER_SEMA_FORM("*fn"),
    BUSTER_SEMA_FORM("**fn"),
    BUSTER_SEMA_FORM("&fn"),
    BUSTER_SEMA_FORM("&*fn"),
    BUSTER_SEMA_FORM("fp"),
    BUSTER_SEMA_FORM("*fp"),
    BUSTER_SEMA_FORM("***fp"),
    BUSTER_SEMA_FORM("&*fp"),
    BUSTER_SEMA_FORM("fp(1)"),
    BUSTER_SEMA_FORM("_Generic(0, int: fn)"),
    BUSTER_SEMA_FORM("(0, fn)"),
    BUSTER_SEMA_FORM("\"abc\""),
    BUSTER_SEMA_FORM("\"abc\"[1]"),
    BUSTER_SEMA_FORM("*\"abc\""),
    BUSTER_SEMA_FORM("(int){ 1 }"),
    BUSTER_SEMA_FORM("(int[3]){ 1 }"),
    BUSTER_SEMA_FORM("((struct S){ 0 }).b"),
    BUSTER_SEMA_FORM("r"),
    BUSTER_SEMA_FORM("(r)"),
    BUSTER_SEMA_FORM("_Generic(0, int: r)"),
    BUSTER_SEMA_FORM("rp"),
    BUSTER_SEMA_FORM("*rp"),
    BUSTER_SEMA_FORM("rp[1]"),
    BUSTER_SEMA_FORM("rs.b"),
    BUSTER_SEMA_FORM("rs.a[1]"),
    BUSTER_SEMA_FORM("rs.p[1]"),
    BUSTER_SEMA_FORM("ra"),
    BUSTER_SEMA_FORM("ra[1]"),
    BUSTER_SEMA_FORM("tl"),
    BUSTER_SEMA_FORM("y"),
    BUSTER_SEMA_FORM("z0"),
    BUSTER_SEMA_FORM("0"),
    BUSTER_SEMA_FORM("2 - 2"),
    BUSTER_SEMA_FORM("(void *)0"),
    BUSTER_SEMA_FORM("(void *)(2 - 2)"),
    BUSTER_SEMA_FORM("(void *)(void *)0"),
    BUSTER_SEMA_FORM("(const void *)0"),
    BUSTER_SEMA_FORM("(char *)0"),
    BUSTER_SEMA_FORM("sizeof(int) - 4"),
    BUSTER_SEMA_FORM("nope"),
};

static const SemaPlace sema_expr_places[] = {
    { "type", BUSTER_SEMA_EXPR("K(%R{})") },
    { "address", BUSTER_SEMA_EXPR("K(&(%R{}))") },
    { "sizeof", BUSTER_SEMA_EXPR("sizeof(%R{})") },
    { "alignof", BUSTER_SEMA_EXPR("_Alignof(%R{})") },
    { "promoted", BUSTER_SEMA_EXPR("K((%R{}) + 0)") },
    { "typeof", BUSTER_SEMA_IN_FUNCTION(BUSTER_SEMA_LOCALS " extern __typeof__(%R{}) *q;", "K(q)") },
    { "auto", BUSTER_SEMA_IN_FUNCTION(BUSTER_SEMA_LOCALS " __auto_type q = %R{};", "K(&q)") },
    { "assigned", "int f(void)\n{\n    " BUSTER_SEMA_LOCALS "\n    (%R{}) = 0;\n    return 0;\n}\nint s = 1;\n" },
    { "null", BUSTER_SEMA_EXPR("_Generic(1 ? p : (void *)(%R{}), int *: 1, void *: 2, default: 3)") },
    { "chosen", BUSTER_SEMA_EXPR("__builtin_choose_expr((%R{}), 1, 2)") },
};

// varies: types whose size varies or isn't known, in a function's body: a value, or what comes before it.
#define BUSTER_SEMA_VALUE(v) { "", NULL, v, v }
#define BUSTER_SEMA_BODY(text) { text, NULL, "1", NULL }

static const SemaRow sema_varies_rows[] = {
    BUSTER_SEMA_VALUE("_Generic(p, int (*)[3]: 1, default: 2)"),
    BUSTER_SEMA_VALUE("_Generic(p, int (*)[]: 1, default: 2)"),
    BUSTER_SEMA_VALUE("_Generic(p, long (*)[3]: 1, default: 2)"),
    BUSTER_SEMA_VALUE("_Generic(q, int (*)[]: 1, default: 2)"),
    BUSTER_SEMA_VALUE("_Generic(p, int (*)[3]: 1, int (*)[4]: 2, default: 3)"),
    BUSTER_SEMA_VALUE("_Generic(p, __typeof__(p): 1, default: 2)"),
    BUSTER_SEMA_VALUE("_Generic(*p, int *: 1, default: 2)"),
    BUSTER_SEMA_VALUE("_Generic(&*p, int (*)[3]: 1, default: 2)"),
    BUSTER_SEMA_VALUE("sizeof(*(c ? p : q))"),
    BUSTER_SEMA_VALUE("sizeof(*(c ? q : p))"),
    BUSTER_SEMA_VALUE("sizeof(*(c ? q : r))"),
    BUSTER_SEMA_VALUE("sizeof(*(c ? p : r))"),
    BUSTER_SEMA_VALUE("sizeof(*p)"),
    BUSTER_SEMA_VALUE("sizeof(p)"),
    BUSTER_SEMA_VALUE("sizeof(int (*)[n])"),
    BUSTER_SEMA_VALUE("sizeof(int[n])"),
    BUSTER_SEMA_VALUE("_Alignof(int[n])"),
    BUSTER_SEMA_BODY("typedef int T[n]; T a, *b = &a;"),
    BUSTER_SEMA_BODY("typedef int T[n]; typedef int T[n];"),
    BUSTER_SEMA_BODY("typedef int (*T)[n]; typedef int (*T)[n];"),
    BUSTER_SEMA_BODY("int a[n], b[n]; int (*d)[n] = c ? &a : &b;"),
    BUSTER_SEMA_BODY("p = q; q = p;"),
    BUSTER_SEMA_BODY("extern int a[n];"),
    BUSTER_SEMA_BODY("static int a[n];"),
    BUSTER_SEMA_BODY("static int (*a)[n];"),
    BUSTER_SEMA_BODY("extern int (*a)[n];"),
    BUSTER_SEMA_BODY("struct M { int a[n]; };"),
    BUSTER_SEMA_BODY("int a[n] = { 1 };"),
    BUSTER_SEMA_BODY("typedef int T[n]; extern void g(T *);"),
    BUSTER_SEMA_BODY("typedef int T[n]; static void (*a)(T *);"),
    BUSTER_SEMA_BODY("typedef int T[n]; T *g(void);"),
    BUSTER_SEMA_BODY("(void)(p + 1);"),
    BUSTER_SEMA_BODY("(void)(r + 1);"),
    BUSTER_SEMA_BODY("(void)(r - r);"),
    BUSTER_SEMA_BODY("r++;"),
    BUSTER_SEMA_BODY("(void)r[0];"),
    BUSTER_SEMA_BODY("struct M; struct M *a = 0; (void)(a + 1);"),
};

static const SemaPlace sema_varies_places[] = {
    { "body", "int *f(int n, int c, int (*p)[n], int (*q)[3], int (*r)[])\n{\n    %R{}\n    enum { R = %2 };\n    static int s = R;\n    return &s;\n}\n" },
};

// ---------------------------------------------------------------------------------------------------------------
// redecl: a second declaration of a name, in every relation of the two scopes.

static const SemaRow sema_redecl_rows[] = {
    BUSTER_SEMA_FORM("int x;"),
    BUSTER_SEMA_FORM("extern int x;"),
    BUSTER_SEMA_FORM("static int x;"),
    BUSTER_SEMA_FORM("int x = 1;"),
    BUSTER_SEMA_FORM("static int x = 1;"),
    BUSTER_SEMA_FORM("long x;"),
    BUSTER_SEMA_FORM("extern long x;"),
    BUSTER_SEMA_FORM("const int x;"),
    BUSTER_SEMA_FORM("extern _Thread_local int x;"),
    BUSTER_SEMA_FORM("static _Thread_local int x;"),
    BUSTER_SEMA_FORM("extern int x[];"),
    BUSTER_SEMA_FORM("extern int x[3];"),
    BUSTER_SEMA_FORM("extern int x[4];"),
    BUSTER_SEMA_FORM("int x(void);"),
    BUSTER_SEMA_FORM("static int x(void);"),
    BUSTER_SEMA_FORM("int x(void) { return 1; }"),
    BUSTER_SEMA_FORM("static int x(void) { return 1; }"),
    BUSTER_SEMA_FORM("int x();"),
    BUSTER_SEMA_FORM("int x(int);"),
    BUSTER_SEMA_FORM("int x(float);"),
    BUSTER_SEMA_FORM("long x(void);"),
    BUSTER_SEMA_FORM("const int x(void);"),
    BUSTER_SEMA_FORM("typedef int x;"),
    BUSTER_SEMA_FORM("typedef long x;"),
    BUSTER_SEMA_FORM("enum { x };"),
    BUSTER_SEMA_FORM("struct x;"),
    BUSTER_SEMA_FORM("struct x { int a; };"),
    BUSTER_SEMA_FORM("enum x { y };"),
};

static const SemaPlace sema_redecl_places[] = {
    { "file", "%R{}\n%V{}\nint s = 1;\n" },
    { "block", "void f(void)\n{\n    %R{}\n    %V{}\n}\nint s = 1;\n" },
    { "inner-block", "void f(void)\n{\n    %R{}\n    {\n        %V{}\n    }\n}\nint s = 1;\n" },
    { "file-then-block", "%R{}\nvoid f(void)\n{\n    %V{}\n}\nint s = 1;\n" },
    { "block-then-file", "void f(void)\n{\n    %R{}\n}\n%V{}\nint s = 1;\n" },
    { "two-functions", "void f(void)\n{\n    %R{}\n}\nvoid g(void)\n{\n    %V{}\n}\nint s = 1;\n" },
};

// names: declarations that the matrix above can't put together: a name twice in one list, more than two of them, a use in
// between.
static const SemaRow sema_name_rows[] = {
    BUSTER_SEMA_FORM("int f(int a, int a);"),
    BUSTER_SEMA_FORM("int f(int a, int a) { return 0; }"),
    BUSTER_SEMA_FORM("int f(int a) { int a; return 0; }"),
    BUSTER_SEMA_FORM("int f(int a) { { int a; } return 0; }"),
    BUSTER_SEMA_FORM("int f(int a) { extern int a; return 0; }"),
    BUSTER_SEMA_FORM("int f(a, a) int a; { return 0; }"),
    BUSTER_SEMA_FORM("int f(a) int a; int a; { return 0; }"),
    BUSTER_SEMA_FORM("int f(a) int b; { return 0; }"),
    BUSTER_SEMA_FORM("struct S { int a; int a; };"),
    BUSTER_SEMA_FORM("struct S { int a; struct { int a; }; };"),
    BUSTER_SEMA_FORM("struct S { int a; struct { int a; } b; };"),
    BUSTER_SEMA_FORM("enum E { A, A };"),
    BUSTER_SEMA_FORM("enum E { A }; enum F { A };"),
    BUSTER_SEMA_FORM("enum E { A }; void f(void) { enum F { A }; }"),
    BUSTER_SEMA_FORM("struct T { int a; }; union T { int a; };"),
    BUSTER_SEMA_FORM("struct T { int a; }; void f(void) { union T { int a; }; }"),
    BUSTER_SEMA_FORM("void f(void) { l: ; l: ; }"),
    BUSTER_SEMA_FORM("void f(void) { l: ; { l: ; } }"),
    BUSTER_SEMA_FORM("void f(void) { int l; l: ; }"),
    BUSTER_SEMA_FORM("void f(void) { for (int i = 0; i < 1; i++) { int i; } }"),
    BUSTER_SEMA_FORM("void f(void) { int a, a; }"),
    BUSTER_SEMA_FORM("typedef int T; void f(void) { T T; }"),
    BUSTER_SEMA_FORM("typedef int T; void f(void) { int T; T x; }"),
    BUSTER_SEMA_FORM("static int a; void f(void) { long a; { extern int a; } }"),
    BUSTER_SEMA_FORM("void f(void) { static int a; { extern int a; } }"),
    BUSTER_SEMA_FORM("void f(void) { typedef long a; { extern int a; a = 1; } } int a;"),
    BUSTER_SEMA_FORM("_Atomic int f(void); int f(void);"),
    BUSTER_SEMA_FORM("void f(_Atomic int a); void f(int a);"),
    BUSTER_SEMA_FORM("void f(const _Atomic int a); void f(_Atomic int a);"),
    BUSTER_SEMA_FORM("int *restrict f(void); int *f(void);"),
    BUSTER_SEMA_FORM("int f(); int f(void); int f(int);"),
    BUSTER_SEMA_FORM("int f(); int f(void); int g(void) { return f(1); }"),
    BUSTER_SEMA_FORM("int f(void); int f(); int g(void) { return f(1); }"),
    BUSTER_SEMA_FORM("int f(); int g(void) { return f(1); }"),
    BUSTER_SEMA_FORM("void g(void) { int f(void); f(1); }"),
    BUSTER_SEMA_FORM("void g(void) { int f(); f(1); }"),
    BUSTER_SEMA_FORM("int f(int n, int a[n][n]); int f(int, int (*)[3]);"),
    BUSTER_SEMA_FORM("int f(int n, int a[n][n]); int f(int, int (*)[3]); int f(int, int (*)[4]);"),
    BUSTER_SEMA_FORM("void f(int n) { typedef int T[n]; extern void g(T *); } void g(int (*)[3]);"),
    BUSTER_SEMA_FORM("void f(int n) { typedef int T[n]; extern void g(T *); } void g(int (*)[3]); void g(int (*)[4]);"),
    BUSTER_SEMA_FORM("int g(void) { return A; } enum { A = 3 };"),
    BUSTER_SEMA_FORM("int g(void) { T a = 1; return a; } typedef int T;"),
    BUSTER_SEMA_FORM("int g(void) { return f(); } int f(void);"),
    BUSTER_SEMA_FORM("int f(); int g(void) { return 0 ? f(1, 2) : 7; } int f(int a) { return a; }"),
    { "struct { " BUSTER_SEMA_OPEN16 "int m; " BUSTER_SEMA_CLOSE16 "} x;", NULL, NULL, "17 nested struct definitions" },
};

static const SemaPlace sema_name_places[] = {
    { "file", "%R{}\nint s = 1;\n" },
};

// visible: which type an array has after two declarations, by where it is asked. The outer one is the row's first.
static const SemaRow sema_visible_rows[] = {
    { "extern int x[];", "extern int x[3];", "", "x[] then x[3]" },
    { "extern int x[3];", "extern int x[];", "", "x[3] then x[]" },
    { "extern int x[];", "extern int x[];", "", "x[] then x[]" },
};

static const SemaPlace sema_visible_places[] = {
    { "both-at-file", "%R{}\n%1\n" BUSTER_SEMA_AT_FILE("sizeof(x)") },
    { "in-the-block", "%R{}\n" BUSTER_SEMA_IN_FUNCTION("%1", "sizeof(x)") },
    { "in-between", "%R{}\n" BUSTER_SEMA_IN_FUNCTION("", "sizeof(x)") "%1\n" },
    { "after-an-inner-block", "%R{}\n" BUSTER_SEMA_IN_FUNCTION("{ %1 }", "sizeof(x)") },
    { "at-file-after-the-block", "%R{}\nvoid f(void)\n{\n    %1\n}\n" BUSTER_SEMA_AT_FILE("sizeof(x)") },
    { "at-file-block-first", "void f(void)\n{\n    %1\n}\n%R{}\n" BUSTER_SEMA_AT_FILE("sizeof(x)") },
    { "in-the-next-function", "%R{}\nvoid g(void)\n{\n    %1\n}\n" BUSTER_SEMA_IN_FUNCTION("", "sizeof(x)") },
    { "block-then-the-next-function", "void g(void)\n{\n    %1\n}\n" BUSTER_SEMA_IN_FUNCTION("%R{}", "sizeof(x)") },
};

// when: what a function sees of a declaration that changes something: one that comes before it, one that comes after it, after a
// function that is held back until its first use, and after a constant that is read again. The rows' `more` is the first
// declaration, `spec` the second. Each unit has one object that can be written, `s`.
static const SemaRow sema_when_rows[] = {
    { "sizeof(*p)", "struct S; extern struct S *p;", "struct S { int a, b; };", "sizeof(*p), struct S completed" },
    { "sizeof(p->b)", "struct S; extern struct S *p;", "struct S { int a, b; };", "p->b, struct S completed" },
    { "__builtin_offsetof(struct S, b)", "struct S; extern struct S *p;", "struct S { int a, b; };", "offsetof, struct S completed" },
    { "_Alignof(struct S)", "struct S; extern struct S *p;", "struct S { int a, b; };", "_Alignof, struct S completed" },
    { "_Generic(p, struct S *: 7, default: 8)", "struct S; extern struct S *p;", "struct S { int a, b; };", "struct S * is itself, struct S completed" },
    { "_Generic(e, unsigned *: 7, default: 8)", "enum E; extern enum E *e;", "enum E { A };", "enum E * and unsigned *, enum E completed" },
    { "sizeof(*e)", "enum E; extern enum E *e;", "enum E { A };", "sizeof(*e), enum E completed" },
    { "sizeof(struct S)", "enum E; struct S { char c[_Generic((enum E *)0, unsigned *: 1, default: 2)]; };", "enum E { A };", "a struct's body, enum E completed" },
    { "_Generic(&h, int (*)(int (*)[2]): 7, default: 8)", "enum E; int h(int (*)[_Generic((enum E *)0, unsigned *: 1, default: 2)]);", "enum E { A };", "a prototype, enum E completed" },
    { "sizeof(a)", "extern int a[];", "extern int a[3];", "int a[], then a[3]" },
    { "sizeof(*r)", "extern int (*r)[];", "extern int (*r)[3];", "int (*r)[], then (*r)[3]" },
    { "sizeof(h(1, 2))", "int h();", "int h(int);", "int h(), then h(int)" },
    { "_Generic(q, int (*)(int): 7, int (*)(void): 8, default: 9)", "extern int (*q)();", "extern int (*q)(int);", "int (*q)(), then (*q)(int)" },
    { "k", "extern const int k;", "const int k = 3;", "const int k, then its value" },
    { "k", "const int k = 3;", "extern const int k __attribute__((weak));", "const int k = 3, then weak" },
    { "&w != 0", "extern int w;", "extern int w __attribute__((weak));", "&w != 0, then weak" },
    { "__alignof__(x)", "extern int x;", "extern int x __attribute__((aligned(64)));", "int x, then aligned" },
    { "_Alignof(T)", "typedef int T;", "typedef int T __attribute__((aligned(64)));", "typedef int T, then aligned" },
    { "C", "", "enum { C = 3 };", "a new enumerator" },
    { "sizeof(N)", "", "typedef int N;", "a new typedef" },
    { "sizeof(struct N)", "", "struct N { int a; };", "a new struct" },
};

#define BUSTER_SEMA_WHEN(head, value) head "\n{\n    " value "\n    return &s;\n}\n"

static const SemaPlace sema_when_places[] = {
    { "before", "%1\n%2\n" BUSTER_SEMA_WHEN("int *user(void)", "static int s = %R{};") },
    { "after", "%1\n" BUSTER_SEMA_WHEN("int *user(void)", "static int s = %R{};") "%2\n" },
    { "after-a-held-back-one", "%1\n" BUSTER_SEMA_WHEN("static inline int *held(void)", "static int s = %R{};") "%2\nint *user(void)\n{\n    return held();\n}\n" },
    { "read-again", "%1\n" BUSTER_SEMA_WHEN("int *user(void)", "const int again = %R{};\n    static int s = again;") "%2\n" },
};

// ---------------------------------------------------------------------------------------------------------------
// const: integer constants, and what looks like one, in every place that asks for one.

#define BUSTER_SEMA_CONST_HEAD                                                                                                                                 \
    "struct S { int a[2]; int b; };\nunion U { int i; float f; };\nint fv(void);\nextern int x, *p;\nextern int w __attribute__((weak));\nenum { E3 = 3 };\n"     \
    "const int z = 0, k4 = 4, tent;\nstatic const int sk = 3;\nconst volatile int vk = 3;\nextern const int later;\nconst int wk __attribute__((weak)) = 3;\n"   \
    "const struct S cs = { { 1, 2 }, 6 };\nstruct S ms = { { 1, 2 }, 6 };\nconst int ca[3] = { 1, 2, 3 };\nconst union U cu = { 5 };\nconst char ct[] = \"abc\";\n" \
    "const double cd = 2.5;\nconst int *const pk = &cs.b;\nconst int *const pe = cs.a + 2;\n"

static const SemaRow sema_const_rows[] = {
    BUSTER_SEMA_FORM("0"),
    BUSTER_SEMA_FORM("5"),
    BUSTER_SEMA_FORM("-1"),
    BUSTER_SEMA_FORM("2 - 2"),
    BUSTER_SEMA_FORM("2 - 1"),
    BUSTER_SEMA_FORM("1 + 2 * 3"),
    BUSTER_SEMA_FORM("-7 / 2"),
    BUSTER_SEMA_FORM("-7 % 3"),
    BUSTER_SEMA_FORM("1 << 3"),
    BUSTER_SEMA_FORM("~0 & 7"),
    BUSTER_SEMA_FORM("5 > 3"),
    BUSTER_SEMA_FORM("!0"),
    BUSTER_SEMA_FORM("1 ? 2 : 3"),
    BUSTER_SEMA_FORM("0 ?: 3"),
    BUSTER_SEMA_FORM("'a' - 'a'"),
    BUSTER_SEMA_FORM("E3"),
    BUSTER_SEMA_FORM("sizeof(int)"),
    BUSTER_SEMA_FORM("sizeof(struct S) - 8"),
    BUSTER_SEMA_FORM("_Alignof(double)"),
    BUSTER_SEMA_FORM("(char)260"),
    BUSTER_SEMA_FORM("(_Bool)5"),
    BUSTER_SEMA_FORM("(int)2.9"),
    BUSTER_SEMA_FORM("(int)(0.5 + 0.6)"),
    BUSTER_SEMA_FORM("0.5 < 1"),
    BUSTER_SEMA_FORM("(1, 2)"),
    BUSTER_SEMA_FORM("1 ? 3 : (1 / 0)"),
    BUSTER_SEMA_FORM("1 ? 3 : (0, 0)"),
    BUSTER_SEMA_FORM("1 ? 3 : x"),
    BUSTER_SEMA_FORM("1 ? 3 : fv()"),
    BUSTER_SEMA_FORM("1 ? 3 : (x = 1)"),
    BUSTER_SEMA_FORM("0 && x"),
    BUSTER_SEMA_FORM("0 && fv()"),
    BUSTER_SEMA_FORM("0 && (1 / 0)"),
    BUSTER_SEMA_FORM("1 || x"),
    BUSTER_SEMA_FORM("x"),
    BUSTER_SEMA_FORM("x * 0"),
    BUSTER_SEMA_FORM("fv()"),
    BUSTER_SEMA_FORM("1 / 0"),
    BUSTER_SEMA_FORM("0 * (1 << 99)"),
    BUSTER_SEMA_FORM("__INT_MAX__ + 1 < 0"),
    BUSTER_SEMA_FORM("(1l << 40) >> 38"),
    BUSTER_SEMA_FORM("(int)(((__int128)1 << 70) >> 68)"),
    BUSTER_SEMA_FORM("4294967296 >> 30"),
    BUSTER_SEMA_FORM("2.0"),
    BUSTER_SEMA_FORM("\"a\""),
    BUSTER_SEMA_FORM("\"abc\"[1] - 'a'"),
    BUSTER_SEMA_FORM("(int){ 3 }"),
    BUSTER_SEMA_FORM("((struct S){ { 1, 2 }, 5 }).b"),
    BUSTER_SEMA_FORM("((struct S){ { 1, 2 }, 5 }).a[1]"),
    BUSTER_SEMA_FORM("((const int[]){ 1, 2 })[1]"),
    BUSTER_SEMA_FORM("((int[]){ 1, 2 })[1]"),
    BUSTER_SEMA_FORM("z"),
    BUSTER_SEMA_FORM("k4"),
    BUSTER_SEMA_FORM("sk"),
    BUSTER_SEMA_FORM("vk"),
    BUSTER_SEMA_FORM("wk"),
    BUSTER_SEMA_FORM("later"),
    BUSTER_SEMA_FORM("tent"),
    BUSTER_SEMA_FORM("cs.b"),
    BUSTER_SEMA_FORM("cs.a[1]"),
    BUSTER_SEMA_FORM("cs.a[2]"),
    BUSTER_SEMA_FORM("*(&cs.b)"),
    BUSTER_SEMA_FORM("*(cs.a + 2)"),
    BUSTER_SEMA_FORM("*(&cs.a[2] - 1)"),
    BUSTER_SEMA_FORM("(&cs)->b"),
    BUSTER_SEMA_FORM("ms.b"),
    BUSTER_SEMA_FORM("ca[1]"),
    BUSTER_SEMA_FORM("ca[3]"),
    BUSTER_SEMA_FORM("cu.i"),
    BUSTER_SEMA_FORM("(int)cu.f"),
    BUSTER_SEMA_FORM("ct[1] - 'a'"),
    BUSTER_SEMA_FORM("(int)cd"),
    BUSTER_SEMA_FORM("*pk"),
    BUSTER_SEMA_FORM("*pe"),
    BUSTER_SEMA_FORM("*(int *)&k4"),
    BUSTER_SEMA_FORM("*(const unsigned *)&k4"),
    BUSTER_SEMA_FORM("*(const int *)&cs"),
    BUSTER_SEMA_FORM("*(const int *)(const void *)&k4"),
    BUSTER_SEMA_FORM("_Generic(x, int: 4, default: fv())"),
    BUSTER_SEMA_FORM("_Generic(0, long: 4, default: 5)"),
    BUSTER_SEMA_FORM("__builtin_choose_expr(1, 4, fv())"),
    BUSTER_SEMA_FORM("__builtin_constant_p(3)"),
    BUSTER_SEMA_FORM("__builtin_constant_p(x)"),
    BUSTER_SEMA_FORM("__builtin_constant_p(x) ? x : 5"),
    BUSTER_SEMA_FORM("__builtin_offsetof(struct S, b)"),
    BUSTER_SEMA_FORM("__builtin_offsetof(struct S, a[1])"),
    BUSTER_SEMA_FORM("(long)&((struct S *)0)->b"),
    BUSTER_SEMA_FORM("&x == 0"),
    BUSTER_SEMA_FORM("&w == 0"),
    BUSTER_SEMA_FORM("&cs.a[1] - &cs.a[0]"),
    BUSTER_SEMA_FORM("&cs.a[1] > &cs.a[0]"),
    BUSTER_SEMA_FORM("__builtin_strlen(\"abc\")"),
    BUSTER_SEMA_FORM("__builtin_popcount(7)"),
    BUSTER_SEMA_FORM("__builtin_expect(4, 1)"),
    BUSTER_SEMA_FORM("__builtin_types_compatible_p(int, const int)"),
    BUSTER_SEMA_FORM("__extension__ 4"),
    BUSTER_SEMA_FORM("({ 4; })"),
    BUSTER_SEMA_FORM("sizeof(int[x])"),
    BUSTER_SEMA_FORM("sizeof(int (*)[x])"),
    BUSTER_SEMA_FORM("sizeof(x++)"),
    // A cast takes a floating constant only as it is written, and only one that fits.
    BUSTER_SEMA_FORM("(int)(2.9)"),
    BUSTER_SEMA_FORM("(int)-2.9"),
    BUSTER_SEMA_FORM("(int)(double)2.9"),
    BUSTER_SEMA_FORM("(int)(1 ? 2.9 : 1.5)"),
    BUSTER_SEMA_FORM("(int)__extension__ 2.9"),
    BUSTER_SEMA_FORM("(int)_Generic(0, int: 2.9)"),
    BUSTER_SEMA_FORM("(int)__builtin_choose_expr(1, 2.9, 0)"),
    BUSTER_SEMA_FORM("(int)2.9i"),
    BUSTER_SEMA_FORM("(_Bool)2.5"),
    BUSTER_SEMA_FORM("(_Bool)1e400"),
    BUSTER_SEMA_FORM("1 ? 3 : (int)1e30"),
    BUSTER_SEMA_FORM("1 ? 3 : (int)(0.5 + 0.6)"),
    BUSTER_SEMA_FORM("1 ? 3 : (0.5 < 1)"),
    // Overflow, and what has no value where it is evaluated.
    BUSTER_SEMA_FORM("1 << 31 < 0"),
    BUSTER_SEMA_FORM("1 ? 3 : (__INT_MAX__ + 1)"),
    BUSTER_SEMA_FORM("1 ? 3 : (1 % 0)"),
    BUSTER_SEMA_FORM("(-__INT_MAX__ - 1) / -1 < 0"),
    BUSTER_SEMA_FORM("1 ? 3 : ((-__INT_MAX__ - 1) % -1)"),
    BUSTER_SEMA_FORM("1 ? 3 : (int)((-__LONG_MAX__ - 1l) / -1l)"),
    BUSTER_SEMA_FORM("1 ? 3 : (int)(((__int128)1 << 127) / -1)"),
    BUSTER_SEMA_FORM("1 ? 3 : (x, 0)"),
    BUSTER_SEMA_FORM("0 && (1, 2)"),
    BUSTER_SEMA_FORM("1 ? 3 : ((1, 0) && (1 / 0))"),
    // What is inside doesn't matter, unless the size varies or a subscript has no value.
    BUSTER_SEMA_FORM("sizeof(0.5 + 0.6)"),
    BUSTER_SEMA_FORM("sizeof(1 / 0)"),
    BUSTER_SEMA_FORM("sizeof(char[(int)2.9])"),
    BUSTER_SEMA_FORM("sizeof(char[(int)(0.5 + 0.6)])"),
    BUSTER_SEMA_FORM("1 ? 3 : sizeof(char[x])"),
    BUSTER_SEMA_FORM("sizeof(sizeof(char[x]))"),
    BUSTER_SEMA_FORM("_Alignof(int[x])"),
    BUSTER_SEMA_FORM("_Alignof(x)"),
    BUSTER_SEMA_FORM("__builtin_offsetof(struct S, a[x])"),
    BUSTER_SEMA_FORM("__builtin_offsetof(struct S, a[z])"),
    BUSTER_SEMA_FORM("__builtin_offsetof(struct S, a[(0, 1)])"),
    BUSTER_SEMA_FORM("__builtin_offsetof(struct S, a[(int)(0.5 + 0.6)])"),
    BUSTER_SEMA_FORM("1 ? 3 : __builtin_offsetof(struct S, a[1 / 0])"),
    // GNU C's builtins, and the one condition that makes only the arm taken count.
    BUSTER_SEMA_FORM("__builtin_abs(-3)"),
    BUSTER_SEMA_FORM("__builtin_popcount(k4)"),
    BUSTER_SEMA_FORM("__builtin_constant_p(3) ? 4 : x"),
    BUSTER_SEMA_FORM("__builtin_constant_p(3) ?: x"),
    BUSTER_SEMA_FORM("(int)__builtin_constant_p(x) ? x : 5"),
    BUSTER_SEMA_FORM("!__builtin_constant_p(x) ? 5 : x"),
    BUSTER_SEMA_FORM("__builtin_constant_p(x) ? x : k4"),
    BUSTER_SEMA_FORM("__builtin_constant_p(x) ? x : (1 / 0)"),
    BUSTER_SEMA_FORM("_Generic(0, int: (int)(0.5 + 0.6))"),
    BUSTER_SEMA_FORM("nope"),
    BUSTER_SEMA_FORM("0 && nope"),
};

static const SemaPlace sema_const_places[] = {
    { "enum", BUSTER_SEMA_AT_FILE("(%R{})") },
    { "case", "int f(int v)\n{\n    switch (v)\n    {\n    case (%R{}):\n        return 1;\n    }\n    return 0;\n}\nint s = 1;\n" },
    { "width", "struct W { unsigned long b : (%R{}); } s = { ~0ul };\n" },
    { "assert", "_Static_assert((%R{}) || 1, \"\");\nint s = 1;\n" },
    { "extent", "char a[(%R{}) + 100];\n" BUSTER_SEMA_AT_FILE("sizeof(a)") },
    { "designator", "char s[] = { [((%R{}) & 7) + 1] = 1 };\n" },
    { "chosen", BUSTER_SEMA_AT_FILE("__builtin_choose_expr((%R{}), 1, 2)") },
    { "null", BUSTER_SEMA_AT_FILE("_Generic(1 ? p : (void *)(%R{}), int *: 1, void *: 2)") },
    // An array's extent, where C17 allows no variable length and where it does.
    { "static-extent", BUSTER_SEMA_IN_FUNCTION("static char a[(%R{}) + 100];", "sizeof(a)") },
    { "extern-extent", BUSTER_SEMA_IN_FUNCTION("extern char a[(%R{}) + 100];", "sizeof(a)") },
    { "member-extent", BUSTER_SEMA_IN_FUNCTION("struct { char a[(%R{}) + 100]; } a;", "sizeof(a)") },
    { "initialized-extent", BUSTER_SEMA_IN_FUNCTION("char a[(%R{}) + 100] = { 1 };", "sizeof(a)") },
    { "literal-extent", BUSTER_SEMA_IN_FUNCTION("", "sizeof((char[(%R{}) + 100]){ 1 })") },
    { "block-extent", BUSTER_SEMA_IN_FUNCTION("char a[(%R{}) + 100];", "sizeof(a)") },
    { "pointer-extent", BUSTER_SEMA_IN_FUNCTION("static char (*a)[(%R{}) + 100];", "sizeof(*a)") },
    { "typedef-extent", BUSTER_SEMA_IN_FUNCTION("typedef char T[(%R{}) + 100];", "sizeof(T)") },
    { "alignas", "struct B { _Alignas(((%R{}) & 8) + 8) char c; };\n" BUSTER_SEMA_AT_FILE("sizeof(struct B)") },
    { "aligned", "struct B { char c; } __attribute__((aligned(((%R{}) & 8) + 8)));\n" BUSTER_SEMA_AT_FILE("sizeof(struct B)") },
    { "vector-size", "typedef char W __attribute__((vector_size(((%R{}) & 8) + 8)));\n" BUSTER_SEMA_AT_FILE("sizeof(W)") },
    { "int", "int s = (%R{});\n" },
    { "long", "long s = (%R{});\n" },
    { "double", "double s = (%R{});\n" },
    { "bool", "_Bool s = (%R{});\n" },
    { "block-static", "int *f(void)\n{\n    static int s = (%R{});\n    return &s;\n}\n" },
    { "constant-p", "int s = __builtin_constant_p(%R{});\n" },
};

// automatic: the value of a `const` object of a function, used in an inner block where `more` hides what its initializer
// names. `spec` is the use.
#define BUSTER_SEMA_AUTOMATIC_HEAD "struct S { int a[2]; int b; };\nextern int x;\nint fv(void);\n"

static const SemaRow sema_automatic_rows[] = {
    BUSTER_SEMA_DECLARATOR("const int n = 3;", "", "n"),
    BUSTER_SEMA_DECLARATOR("enum { K = 3 }; const int n = K;", "enum { K = 5 };", "n"),
    BUSTER_SEMA_DECLARATOR("typedef short T; const int n = sizeof(T);", "typedef long T;", "n"),
    BUSTER_SEMA_DECLARATOR("struct Q { int a; }; const int n = sizeof(struct Q);", "struct Q { long a[4]; };", "n"),
    BUSTER_SEMA_DECLARATOR("const int n = sizeof(struct Q { int a; });", "struct Q { long a[4]; };", "n"),
    BUSTER_SEMA_DECLARATOR("const int a = 1; const int n = a + 1;", "const int a = 9;", "n"),
    BUSTER_SEMA_DECLARATOR("const int a = 1, n = a + 1;", "", "n"),
    BUSTER_SEMA_DECLARATOR("const int a = 1; const int b = a + a; const int n = b + b;", "const int b = 9;", "n"),
    BUSTER_SEMA_DECLARATOR("const int n = n;", "", "n"),
    BUSTER_SEMA_DECLARATOR("const int n = x;", "", "n"),
    BUSTER_SEMA_DECLARATOR("const int n = fv();", "", "n"),
    BUSTER_SEMA_DECLARATOR("const int n = __builtin_constant_p(x) + 7;", "", "n"),
    BUSTER_SEMA_DECLARATOR("const int a = x; const int n = 1 ? 3 : a;", "", "n"),
    BUSTER_SEMA_DECLARATOR("const int a = x; const int n = 3;", "", "1 ? n : a"),
    BUSTER_SEMA_DECLARATOR("const volatile int n = 3;", "", "n"),
    BUSTER_SEMA_DECLARATOR("int n = 3;", "", "n"),
    BUSTER_SEMA_DECLARATOR("const unsigned char n = 300;", "", "n"),
    BUSTER_SEMA_DECLARATOR("const double n = 2.5;", "", "(int)(n * 2)"),
    BUSTER_SEMA_DECLARATOR("const int t[3] = { 4, 5, 6 }; const int i = 1;", "", "t[i]"),
    BUSTER_SEMA_DECLARATOR("const int t[3] = { 4, 5, 6 };", "", "t[3]"),
    BUSTER_SEMA_DECLARATOR("const struct S o = { { 1, 2 }, 42 };", "", "*(&o.b)"),
    { "const struct S o = { { 1, 2 }, 42 };", "", "*(o.a + 2)", "const struct S o = { { 1, 2 }, 42 }; past its array" },
    BUSTER_SEMA_DECLARATOR("const struct S o = { { 1, 2 }, 42 }; const int *const p = &o.b;", "", "*p"),
    BUSTER_SEMA_DECLARATOR("static const int m = 5; const int *const p = &m;", "", "*p"),
    BUSTER_SEMA_DECLARATOR("const struct { int a, b; } o = { 1, x };", "", "o.a"),
    BUSTER_SEMA_DECLARATOR("const int a = 5;", "", "&a == &a"),
    BUSTER_SEMA_DECLARATOR("const int n = ({ enum { M = 4 }; M; });", "enum { M = 5 };", "n"),
    BUSTER_SEMA_DECLARATOR("struct Q; const int n = _Generic((struct Q *)0, struct Q *: 1, default: 2); struct Q { int a; };", "", "n"),
    BUSTER_SEMA_DECLARATOR("enum Q; const int n = _Generic((enum Q *)0, unsigned *: 1, default: 2); enum Q { A };", "", "n"),
    // A body that is read a second time defines nothing new, but what is declared inside it is used behind it.
    BUSTER_SEMA_DECLARATOR("struct W; const int n = sizeof(struct W { int a; });", "", "n"),
    BUSTER_SEMA_DECLARATOR("struct W; const int n = (int)sizeof(struct W { enum { K = 5 } a; }) + K;", "enum { K = 9 };", "n"),
    BUSTER_SEMA_DECLARATOR("struct W; const int n = (int)(sizeof(struct W { struct I { int b; } a; }) + sizeof(struct I));", "struct I { long b[4]; };", "n"),
    BUSTER_SEMA_DECLARATOR("const int n = (int)sizeof(enum { K = 7 }) + K;", "enum { K = 9 };", "n"),
};

static const SemaPlace sema_automatic_places[] = {
    { "static", "int *f(void)\n{\n    %R{}\n    {\n        %1\n        static int s = (%2);\n        return &s;\n    }\n}\n" },
    { "enum", "int *f(void)\n{\n    %R{}\n    {\n        %1\n        enum { R = (%2) };\n        static int s = R;\n        return &s;\n    }\n}\n" },
    { "extent", "int *f(void)\n{\n    %R{}\n    {\n        %1\n        char e[(%2) + 100];\n        enum { R = sizeof(e) };\n        static int s = R;\n        return &s;\n    }\n}\n" },
    { "static-extent", "int *f(void)\n{\n    %R{}\n    {\n        %1\n        static char e[(%2) + 100];\n        enum { R = sizeof(e) };\n        static int s = R;\n        return &s;\n    }\n}\n" },
};

// ---------------------------------------------------------------------------------------------------------------
// init: static initializers, by their bytes and addresses.

#define BUSTER_SEMA_INIT_HEAD                                                                                                                                  \
    "struct S { int a[2]; int b; };\nunion U { int i; float f; };\nenum N { N0, N1 };\ntypedef int V4 __attribute__((vector_size(16)));\nint x, arr[4], m[2][3];\n" \
    "struct S o = { { 1, 2 }, 3 };\nint fn(void);\nextern _Thread_local int tl;\nextern int w __attribute__((weak));\nconst int k = 5;\nconst double kd = 2.5;\n"   \
    "const struct S cs = { { 1, 2 }, 42 };\nstruct S ms = { { 1, 2 }, 42 };\nconst union U cu = { 5 };\nconst char ct[] = \"abc\";\nconst int *const pk = &cs.b;\n"  \
    "const int *const pe = cs.a + 2;\nconst char *const ps = \"abc\";\nconst long ka = (long)&x;\n" BUSTER_SEMA_NESTED

static const SemaRow sema_init_rows[] = {
    BUSTER_SEMA_FORM("int *@ = &x"),
    BUSTER_SEMA_FORM("int *@ = &arr[2]"),
    BUSTER_SEMA_FORM("int *@ = arr + 2"),
    BUSTER_SEMA_FORM("int *@ = 1 + arr"),
    BUSTER_SEMA_FORM("int *@ = &arr[4]"),
    BUSTER_SEMA_FORM("int *@ = &arr[3] - 1"),
    BUSTER_SEMA_FORM("int *@ = &o.b"),
    BUSTER_SEMA_FORM("int *@ = &(&o)->a[1]"),
    BUSTER_SEMA_FORM("int *@ = m[1]"),
    BUSTER_SEMA_FORM("int (*@)[3] = m + 1"),
    BUSTER_SEMA_FORM("int *@ = *(m + 1) + 2"),
    BUSTER_SEMA_FORM("int (*@)(void) = fn"),
    BUSTER_SEMA_FORM("int (*@)(void) = &fn"),
    BUSTER_SEMA_FORM("int (*@)(void) = *fn"),
    BUSTER_SEMA_FORM("void *@ = &fn"),
    BUSTER_SEMA_FORM("const char *@ = \"abc\""),
    BUSTER_SEMA_FORM("const char *@ = \"abc\" + 1"),
    BUSTER_SEMA_FORM("const char *@ = &\"abc\"[1]"),
    BUSTER_SEMA_FORM("char @[] = \"abc\""),
    BUSTER_SEMA_FORM("char @[8] = { \"abc\" }"),
    BUSTER_SEMA_FORM("int *@ = &(int){ 5 }"),
    BUSTER_SEMA_FORM("int *@ = (int[]){ 7, 8 }"),
    BUSTER_SEMA_FORM("struct S *@ = &(struct S){ { 7, 8 }, 9 }"),
    BUSTER_SEMA_FORM("int *@ = 0"),
    BUSTER_SEMA_FORM("int *@ = (void *)0"),
    BUSTER_SEMA_FORM("int *@ = (void *)(2 - 2)"),
    BUSTER_SEMA_FORM("int *@ = 2 - 2"),
    BUSTER_SEMA_FORM("int *@ = (int *)16"),
    BUSTER_SEMA_FORM("int *@ = (int *)16 + 1"),
    BUSTER_SEMA_FORM("long @ = (long)&x + 4"),
    BUSTER_SEMA_FORM("unsigned long @ = (unsigned long)&x"),
    BUSTER_SEMA_FORM("int @ = (int)(long)&x"),
    BUSTER_SEMA_FORM("int *@ = (int *)((long)&x + 4)"),
    BUSTER_SEMA_FORM("int *@ = (int *)((char *)&o + 8)"),
    BUSTER_SEMA_FORM("int *@ = 1 ? &x : 0"),
    BUSTER_SEMA_FORM("int *@ = 0 ? 0 : &x"),
    BUSTER_SEMA_FORM("int *@ = 0 ?: &x"),
    BUSTER_SEMA_FORM("int *@ = x ? &x : 0"),
    BUSTER_SEMA_FORM("int *@ = _Generic(x, int: &x, default: 0)"),
    BUSTER_SEMA_FORM("int *@ = &_Generic(x, int: x, default: o.b)"),
    BUSTER_SEMA_FORM("int *@ = __builtin_choose_expr(1, &x, 0)"),
    BUSTER_SEMA_FORM("int *@ = _Generic(x, int: &(int){ 5 }, default: 0)"),
    BUSTER_SEMA_FORM("int *@ = 1 ? &(int){ 5 } : 0"),
    BUSTER_SEMA_FORM("long @ = &arr[3] - &arr[1]"),
    BUSTER_SEMA_FORM("int @ = &arr[3] > &arr[1]"),
    BUSTER_SEMA_FORM("int @ = &x == &x"),
    BUSTER_SEMA_FORM("int @ = &x != 0"),
    BUSTER_SEMA_FORM("int @ = &w ? 1 : 2"),
    BUSTER_SEMA_FORM("int *@ = &w"),
    BUSTER_SEMA_FORM("int *@ = &tl"),
    BUSTER_SEMA_FORM("_Bool @ = &x"),
    BUSTER_SEMA_FORM("double @ = 1"),
    BUSTER_SEMA_FORM("double @ = 1.5f"),
    BUSTER_SEMA_FORM("float @ = 0.1"),
    BUSTER_SEMA_FORM("double @ = 1.0 / 3.0"),
    BUSTER_SEMA_FORM("double @ = -0.0"),
    BUSTER_SEMA_FORM("double @ = 1e400"),
    BUSTER_SEMA_FORM("double @ = __builtin_nan(\"\")"),
    BUSTER_SEMA_FORM("float @ = __builtin_inff()"),
    BUSTER_SEMA_FORM("long double @ = 1.5"),
    BUSTER_SEMA_FORM("double @ = (float)0.1"),
    BUSTER_SEMA_FORM("double @ = 1 ? 2 : 3.5"),
    BUSTER_SEMA_FORM("double @ = _Generic(0, int: 1.5, default: 0)"),
    BUSTER_SEMA_FORM("double @ = kd * 2"),
    BUSTER_SEMA_FORM("double @ = (&arr[3] - &arr[0]) * 1.5"),
    BUSTER_SEMA_FORM("int @ = 3.99"),
    BUSTER_SEMA_FORM("int @ = -3.99"),
    BUSTER_SEMA_FORM("int @ = 1 ? 2.5 : 1"),
    BUSTER_SEMA_FORM("long @ = &arr[3] - &arr[0] ? 2 : 1.5"),
    BUSTER_SEMA_FORM("__int128 @ = (__int128)5 << 70"),
    BUSTER_SEMA_FORM("__int128 @ = -1"),
    BUSTER_SEMA_FORM("unsigned __int128 @ = ~(unsigned __int128)0 / 3"),
    BUSTER_SEMA_FORM("__int128 @ = 1e30"),
    BUSTER_SEMA_FORM("_Complex double @ = 1.0"),
    BUSTER_SEMA_FORM("_Complex double @ = 2.0i"),
    BUSTER_SEMA_FORM("_Complex double @ = { 2.0i }"),
    BUSTER_SEMA_FORM("_Complex double @ = 1.0 + 2.0i"),
    BUSTER_SEMA_FORM("_Complex float @ = 1.0f + 2.0fi"),
    BUSTER_SEMA_FORM("V4 @ = { 1, 2, 3, 4 }"),
    BUSTER_SEMA_FORM("V4 @ = -(V4){ 1, 2, 3, 4 }"),
    BUSTER_SEMA_FORM("V4 @ = (V4){ 1, 2, 3, 4 } + 1"),
    BUSTER_SEMA_FORM("int @ = k"),
    BUSTER_SEMA_FORM("int @ = k + 1"),
    BUSTER_SEMA_FORM("int @ = cs.b"),
    BUSTER_SEMA_FORM("int @ = *(&cs.b)"),
    BUSTER_SEMA_FORM("int @ = *(cs.a + 2)"),
    BUSTER_SEMA_FORM("int @ = *pk"),
    BUSTER_SEMA_FORM("int @ = *pe"),
    BUSTER_SEMA_FORM("int @ = ms.b"),
    BUSTER_SEMA_FORM("int @ = cu.i"),
    BUSTER_SEMA_FORM("float @ = cu.f"),
    BUSTER_SEMA_FORM("char @ = ct[1]"),
    BUSTER_SEMA_FORM("char @ = ps[1]"),
    BUSTER_SEMA_FORM("long @ = ka + 4"),
    BUSTER_SEMA_FORM("char @ = \"ab\"[1]"),
    BUSTER_SEMA_FORM("char @ = (\"ab\")[1]"),
    BUSTER_SEMA_FORM("char @ = 1[\"ab\"]"),
    BUSTER_SEMA_FORM("struct S @ = cs"),
    BUSTER_SEMA_FORM("struct S @ = ms"),
    BUSTER_SEMA_FORM("struct S @ = (struct S){ { 4, 5 }, 6 }"),
    BUSTER_SEMA_FORM("int @ = ((struct S){ { 4, 5 }, 6 }).b"),
    BUSTER_SEMA_FORM("int @ = (int){ 3 }"),
    BUSTER_SEMA_FORM("int @ = *(&(int){ 3 })"),
    BUSTER_SEMA_FORM("double @ = (double){ 3 }"),
    BUSTER_SEMA_FORM("int @[2] = (int[]){ 7, 8 }"),
    BUSTER_SEMA_FORM("int @ = ({ 3; })"),
    BUSTER_SEMA_FORM("int @ = (1, 2)"),
    BUSTER_SEMA_FORM("int @ = x"),
    BUSTER_SEMA_FORM("int @ = fn()"),
    BUSTER_SEMA_FORM("_Bool @ = 0.5"),
    BUSTER_SEMA_FORM("unsigned char @ = 300"),
    BUSTER_SEMA_FORM("signed char @ = 200"),
    BUSTER_SEMA_FORM("unsigned @ = -1"),
    BUSTER_SEMA_FORM("enum N @ = N1"),
    BUSTER_SEMA_FORM("struct S @ = { 1, 2, 3 }"),
    BUSTER_SEMA_FORM("struct S @ = { .b = 7 }"),
    BUSTER_SEMA_FORM("struct S @ = { .a[1] = 7, 8 }"),
    BUSTER_SEMA_FORM("int @[] = { [2] = 5 }"),
    BUSTER_SEMA_FORM("int @[4] = { [0 ... 2] = 7 }"),
    BUSTER_SEMA_FORM("struct S @[2] = { [0 ... 1] = { { 1, 2 }, 3 } }"),
    BUSTER_SEMA_FORM("struct S @[3] = { [0 ... 2] = { { 1, 2 }, 3 }, [1].b = 9 }"),
    BUSTER_SEMA_FORM("short @[2][3] = { [0 ... 1] = { [0 ... 1] = 7, 8 } }"),
    BUSTER_SEMA_FORM("int *@[3] = { [0 ... 2] = &(int){ 5 } }"),
    BUSTER_SEMA_FORM("char @[2][4] = { [0 ... 1] = \"ab\" }"),
    BUSTER_SEMA_FORM("struct S @ = { { 1, 2 }, 3, .a = { 9 } }"),
    BUSTER_SEMA_FORM("int *@[2] = { &x, [0] = 0 }"),
    BUSTER_SEMA_FORM("int *@[2] = { [0 ... 1] = &x, [1] = &o.b }"),
    BUSTER_SEMA_FORM("union U @ = { .f = 1.0f }"),
    BUSTER_SEMA_FORM("union { int *p; long n; } @ = { .p = &x, .n = 5 }"),
    BUSTER_SEMA_FORM("struct { unsigned a : 3, b : 5; } @ = { 5, 9 }"),
    BUSTER_SEMA_FORM("struct { long c; int *p; } @ = { 1, &x }"),
    BUSTER_SEMA_FORM("struct { int n; int d[]; } @ = { 1, { 2, 3 } }"),
    BUSTER_SEMA_FORM("struct { union { unsigned f : 4; unsigned u; } k; int next; } @ = { 1, 7 }"),
    BUSTER_SEMA_FORM("struct { struct { char s[2]; short n; }; } @ = { { \"\", 1 } }"),
    BUSTER_SEMA_FORM("struct N16 @ = { 7 }"),
    BUSTER_SEMA_FORM("struct N16 @ = {{{{{{{{{{{{{{{{ 7 }}}}}}}}}}}}}}}}"),
    BUSTER_SEMA_FORM("struct N17 @ = { 7 }"),
    BUSTER_SEMA_FORM("struct N17 @ = {{{{{{{{{{{{{{{{{ 7 }}}}}}}}}}}}}}}}}"),
    BUSTER_SEMA_FORM("struct N19 @ = { 7 }"),
    BUSTER_SEMA_FORM("struct N19 @ = {{{{{{{{{{{{{{{{{{{ 7 }}}}}}}}}}}}}}}}}}}"),
};

static const SemaPlace sema_init_places[] = {
    { "file", "%R{s};\n" },
    { "static", "static %R{s};\nconst void *q = &s;\n" },
    { "block", "void *f(void)\n{\n    static %R{s};\n    return (void *)&s;\n}\n" },
    { "thread", "_Thread_local %R{s};\n" },
};

// ---------------------------------------------------------------------------------------------------------------
// local: the initializers of automatic objects, by the bytes that the program prints. No type here has padding.

#define BUSTER_SEMA_LOCAL_HEAD                                                                                                                                 \
    "int printf(const char *, ...);\nstruct S { int a[2]; int b; } so = { { 4, 5 }, 6 };\nunion U { int i; float f; };\ntypedef int V4 __attribute__((vector_size(16)));\n" \
    "int calls;\nint fn(void) { return ++calls; }\nvoid junk(void)\n{\n    volatile unsigned char a[4096];\n    for (int i = 0; i < 4096; i++)\n    {\n        a[i] = 0xa5;\n    }\n}\n" BUSTER_SEMA_NESTED

static const SemaRow sema_local_rows[] = {
    BUSTER_SEMA_FORM("int @ = 7"),
    BUSTER_SEMA_FORM("struct S @ = { 1, 2, 3 }"),
    BUSTER_SEMA_FORM("struct S @ = { { 1 } }"),
    BUSTER_SEMA_FORM("struct S @ = { .b = 7 }"),
    BUSTER_SEMA_FORM("struct S @ = { .a[1] = 7, 8 }"),
    BUSTER_SEMA_FORM("struct S @ = { { 1, 2 }, 3, .a = { 9 } }"),
    BUSTER_SEMA_FORM("struct S @[2] = { { { 1, 2 }, 3 }, [0].b = 9 }"),
    BUSTER_SEMA_FORM("struct S @[2] = { { { 1, 2 }, 3 }, [0] = { { 9 } } }"),
    BUSTER_SEMA_FORM("struct S @ = so"),
    BUSTER_SEMA_FORM("struct S @[2] = { so, so }"),
    BUSTER_SEMA_FORM("struct S @[2] = { [0 ... 1] = so }"),
    BUSTER_SEMA_FORM("struct S @ = (struct S){ { 4, 5 }, 6 }"),
    BUSTER_SEMA_FORM("int @[2] = (int[]){ 7, 8 }"),
    BUSTER_SEMA_FORM("int @[] = { [2] = 5 }"),
    BUSTER_SEMA_FORM("int @[4] = { [0 ... 2] = 7 }"),
    BUSTER_SEMA_FORM("int @[3] = { [0 ... 2] = fn() }"),
    BUSTER_SEMA_FORM("struct S @[2] = { [0 ... 1] = { { 1, 2 }, 3 } }"),
    BUSTER_SEMA_FORM("struct S @[3] = { [0 ... 2] = { { 1, 2 }, 3 }, [1].b = 9 }"),
    BUSTER_SEMA_FORM("short @[2][4] = { [0 ... 1] = { [0 ... 1] = 7, 8 } }"),
    BUSTER_SEMA_FORM("char @[2][4] = { [0 ... 1] = \"ab\" }"),
    BUSTER_SEMA_FORM("char @[] = \"abc\""),
    BUSTER_SEMA_FORM("char @[8] = { \"abc\" }"),
    BUSTER_SEMA_FORM("union U @ = { .f = 1.0f }"),
    BUSTER_SEMA_FORM("union U @ = { .f = 1.0f, .i = 5 }"),
    BUSTER_SEMA_FORM("V4 @ = { 1, 2, 3, 4 }"),
    BUSTER_SEMA_FORM("struct { union { unsigned f : 4; unsigned u; } k; int next; } @ = { 1, 7 }"),
    BUSTER_SEMA_FORM("struct { struct { char s[2]; short n; }; } @ = { { \"\", 1 } }"),
    BUSTER_SEMA_FORM("struct { int n; struct { int a, b; }; int c; } @ = { 1, { 2, 3 }, 4 }"),
    BUSTER_SEMA_FORM("struct { int n; struct { int a, b; }; int c; } @ = { .b = 3, 4 }"),
    BUSTER_SEMA_FORM("struct N16 @ = { 7 }"),
    BUSTER_SEMA_FORM("struct N16 @ = {{{{{{{{{{{{{{{{ 7 }}}}}}}}}}}}}}}}"),
    BUSTER_SEMA_FORM("struct N17 @ = { 7 }"),
    BUSTER_SEMA_FORM("struct N17 @ = {{{{{{{{{{{{{{{{{ 7 }}}}}}}}}}}}}}}}}"),
    BUSTER_SEMA_FORM("struct N19 @ = { 7 }"),
    BUSTER_SEMA_FORM("struct N19 @ = {{{{{{{{{{{{{{{{{{{ 7 }}}}}}}}}}}}}}}}}}}"),
};

static const SemaPlace sema_local_places[] = {
    { "bytes", "void show(void)\n{\n    %R{s};\n    for (unsigned long i = 0; i < sizeof(s); i++)\n    {\n        printf(\"%%02x\", ((const unsigned char *)&s)[i]);\n    }\n    printf(\"\\n\");\n}\nint main(void)\n{\n    junk();\n    show();\n    return 0;\n}\n" },
};

// ---------------------------------------------------------------------------------------------------------------
// run: conditionals whose arms are pointers of two types, in evaluated code. The arm taken is never null.

#define BUSTER_SEMA_RUN_HEAD                                                                                                                                   \
    "int printf(const char *, ...);\nstruct S { int a, b; } so[2] = { { 0x21222324, 0x31323334 }, { 0x41424344, 0x51525354 } };\nint zero = 0, one = 1;\n"        \
    "int iv[4] = { 0x01020304, 0x11121314, 3, 4 };\nlong lv[2] = { 0x0002030405060708, 9 };\ndouble dv[2] = { 2.5, 3.5 };\nint rows[2][3] = { { 1, 2, 3 }, { 4, 5, 6 } };\n" \
    "char *names[2][5];\nstruct S pairs[2][2];\nint fn(int a) { return a + 1; }\n#define SHOW(e) int main(void) { printf(\"%%ld\\n\", (long)(e)); return 0; }\n"  \
    "int *ip = iv;\nconst int *cp = iv;\nvoid *vp = iv;\nlong *lp = lv;\ndouble *dp = dv;\nstruct S *sp = so;\nint (*row)[3] = rows;\nchar *(*nrow)[5] = names;\n"  \
    "struct S (*srow)[2] = pairs;\nint (*fp)(int) = fn;\n"

// The first three have no conditional: they show what the operation alone does.
static const SemaRow sema_run_rows[] = {
    BUSTER_SEMA_FORM("ip"),
    BUSTER_SEMA_FORM("vp"),
    BUSTER_SEMA_FORM("fp"),
    BUSTER_SEMA_FORM("one ? ip : (void *)0"),
    BUSTER_SEMA_FORM("zero ? (void *)0 : ip"),
    BUSTER_SEMA_FORM("one ? ip : 0"),
    BUSTER_SEMA_FORM("zero ? 0 : ip"),
    BUSTER_SEMA_FORM("one ? ip : vp"),
    BUSTER_SEMA_FORM("zero ? ip : vp"),
    BUSTER_SEMA_FORM("one ? vp : ip"),
    BUSTER_SEMA_FORM("zero ? vp : ip"),
    BUSTER_SEMA_FORM("zero ? (void *)(2 - 2) : ip"),
    BUSTER_SEMA_FORM("zero ? (one ? (void *)0 : ip) : ip"),
    BUSTER_SEMA_FORM("one ? (zero ? (void *)0 : ip) : ip"),
    BUSTER_SEMA_FORM("ip ?: (void *)0"),
    BUSTER_SEMA_FORM("one ? iv : (void *)0"),
    BUSTER_SEMA_FORM("zero ? (void *)0 : iv"),
    BUSTER_SEMA_FORM("one ? cp : ip"),
    BUSTER_SEMA_FORM("one ? ip : cp"),
    BUSTER_SEMA_FORM("zero ? (void *)0 : lp"),
    BUSTER_SEMA_FORM("zero ? (void *)0 : dp"),
    BUSTER_SEMA_FORM("one ? sp : (void *)0"),
    BUSTER_SEMA_FORM("zero ? (void *)0 : sp"),
    BUSTER_SEMA_FORM("one ? row : (void *)0"),
    BUSTER_SEMA_FORM("zero ? (void *)0 : row"),
    BUSTER_SEMA_FORM("one ? nrow : (void *)0"),
    BUSTER_SEMA_FORM("one ? srow : (void *)0"),
    BUSTER_SEMA_FORM("one ? srow : vp"),
    BUSTER_SEMA_FORM("one ? fp : (void *)0"),
    BUSTER_SEMA_FORM("zero ? (void *)0 : fp"),
    // Conditions that are known (#6319). `0 && zero` and `zero, 0` are no integer constant expressions, so their `void *` is no null pointer constant.
    BUSTER_SEMA_FORM("1 ? ip : (void *)0"),
    BUSTER_SEMA_FORM("0 ? (void *)0 : ip"),
    BUSTER_SEMA_FORM("1 ? ip : vp"),
    BUSTER_SEMA_FORM("0 ? vp : ip"),
    BUSTER_SEMA_FORM("one ? ip : (void *)(0 && zero)"),
    BUSTER_SEMA_FORM("zero ? (void *)(0 && zero) : ip"),
    BUSTER_SEMA_FORM("1 ? ip : (void *)(0 && zero)"),
    BUSTER_SEMA_FORM("0 ? (void *)(0 && zero) : ip"),
    BUSTER_SEMA_FORM("one ? ip : (void *)(zero, 0)"),
    BUSTER_SEMA_FORM("zero ? (void *)(zero, 0) : ip"),
    BUSTER_SEMA_FORM("one ? ip : (void *)(int)0.0"),
    BUSTER_SEMA_FORM("zero ? (void *)(int)0.0 : ip"),
};

static const SemaPlace sema_run_places[] = {
    { "step", "SHOW((char *)((%R{}) + 1) - (char *)(%R{}))\n" },
    // Through a double, so that an array or a function is refused instead of printing its address.
    { "load", "SHOW((double)*(%R{}))\n" },
    { "index", "SHOW((double)(%R{})[1])\n" },
    { "member", "SHOW((%R{})->b)\n" },
    { "store", "int main(void)\n{\n    *(%R{}) = 0x55667788;\n    printf(\"%%d %%ld %%g\\n\", iv[0], lv[0], dv[0]);\n    return 0;\n}\n" },
    { "increment", "int main(void)\n{\n    (*(%R{}))++;\n    printf(\"%%d %%ld %%g\\n\", iv[0], lv[0], dv[0]);\n    return 0;\n}\n" },
    { "row-element", "SHOW((long)(%R{})[1][1])\n" },
    { "call", "SHOW((%R{})(7))\n" },
};

// steps: pointers to arrays of variable length in evaluated code. p and o have n elements, which is 5, as q has; r's array
// has no known size.
#define BUSTER_SEMA_STEP_HEAD                                                                                                                                  \
    "int printf(const char *, ...);\nint grid[3][5] = { { 1, 2, 3, 4, 5 }, { 6, 7, 8, 9, 10 }, { 11, 12, 13, 14, 15 } };\nint zero = 0, one = 1;\n"               \
    "#define SHOW(e) int show(int n, int (*p)[n], int (*o)[n], int (*q)[5], int (*r)[]) { printf(\"%%ld\\n\", (long)(e)); return 0; }\\\n"                          \
    "    int main(void) { return show(5, grid, grid, grid, grid); }\n"

static const SemaRow sema_step_rows[] = {
    BUSTER_SEMA_FORM("p"),
    BUSTER_SEMA_FORM("one ? p : o"),
    BUSTER_SEMA_FORM("one ? p : q"),
    BUSTER_SEMA_FORM("zero ? p : q"),
    BUSTER_SEMA_FORM("one ? p : r"),
    BUSTER_SEMA_FORM("zero ? p : r"),
    BUSTER_SEMA_FORM("one ? r : p"),
    BUSTER_SEMA_FORM("one ? p : (void *)0"),
    BUSTER_SEMA_FORM("zero ? (void *)0 : p"),
};

static const SemaPlace sema_step_places[] = {
    { "step", "SHOW((char *)((%R{}) + 1) - (char *)(%R{}))\n" },
    { "difference", "SHOW(&(%R{})[2] - (%R{}))\n" },
    { "size", "SHOW(sizeof(*(%R{})))\n" },
    { "element", "SHOW((%R{})[1][2])\n" },
};

// evaluates: how often a size that isn't constant is computed: the calls of f and g after one round and after two, and v. A row's
// `more` is a function that it calls, and then its name.
#define BUSTER_SEMA_EVALUATES_HEAD                                                                                                                             \
    "int printf(const char *, ...);\nint calls, one = 1, zero, n = 5, grid[4][5];\nlong v;\nint f(void) { ++calls; return 3; }\nint g(void) { ++calls; return 1; }\n"
#define BUSTER_SEMA_CALLED(text, function) { text, function, NULL, function }

static const SemaRow sema_evaluates_rows[] = {
    BUSTER_SEMA_FORM("v = sizeof(int[f()]);"),
    BUSTER_SEMA_FORM("v = sizeof(int (*)[f()]);"),
    BUSTER_SEMA_FORM("v = sizeof(int[2][f()]);"),
    BUSTER_SEMA_FORM("v = sizeof(int[f()][2]);"),
    BUSTER_SEMA_FORM("v = sizeof(int[f()][f()]);"),
    BUSTER_SEMA_FORM("v = sizeof(int (*[f()])[f()]);"),
    BUSTER_SEMA_FORM("v = sizeof(int (*[2])[f()]);"),
    BUSTER_SEMA_FORM("v = sizeof(a[g()]);"),
    BUSTER_SEMA_FORM("v = sizeof(grid[g()]);"),
    BUSTER_SEMA_FORM("v = sizeof(p[g()]);"),
    BUSTER_SEMA_FORM("v = sizeof(&a[g()]);"),
    BUSTER_SEMA_FORM("v = sizeof(*p + g());"),
    BUSTER_SEMA_FORM("v = sizeof(*(p + g()));"),
    BUSTER_SEMA_FORM("v = sizeof(*(g(), p));"),
    BUSTER_SEMA_FORM("v = sizeof(*(one ? (g(), p) : (g(), g(), p)));"),
    BUSTER_SEMA_FORM("v = sizeof((*p)[g()]);"),
    BUSTER_SEMA_FORM("v = sizeof((int (*)[f()])p);"),
    BUSTER_SEMA_FORM("v = sizeof(*(int (*)[f()])p);"),
    BUSTER_SEMA_FORM("v = sizeof(*(int (*)[f()])(p + g()));"),
    BUSTER_SEMA_FORM("v = sizeof(int[sizeof(int[f()])]);"),
    BUSTER_SEMA_FORM("v = sizeof(sizeof(int[f()]));"),
    BUSTER_SEMA_FORM("(void)sizeof(int[f()]);"),
    BUSTER_SEMA_FORM("v = zero && sizeof(int[f()]);"),
    BUSTER_SEMA_FORM("v = zero ? 1 : sizeof(int[f()]);"),
    BUSTER_SEMA_FORM("__typeof__(int[f()]) b; v = sizeof(b);"),
    BUSTER_SEMA_FORM("__typeof__(int (*)[f()]) q = (void *)p; v = sizeof(*q);"),
    BUSTER_SEMA_FORM("__typeof__(a[g()]) b; v = sizeof(b);"),
    BUSTER_SEMA_FORM("__typeof__(grid[g()]) b; v = sizeof(b);"),
    BUSTER_SEMA_FORM("__typeof__(p + g()) q = p; v = sizeof(*q);"),
    BUSTER_SEMA_FORM("__typeof__(a[g()]) *q = p; v = sizeof(*q);"),
    BUSTER_SEMA_FORM("v = sizeof(__typeof__(int[f()]));"),
    BUSTER_SEMA_FORM("v = sizeof(__typeof__(int (*)[f()]));"),
    BUSTER_SEMA_FORM("v = sizeof(__typeof__(a[g()]));"),
    BUSTER_SEMA_FORM("v = sizeof(__typeof__(a[g()]) *);"),
    BUSTER_SEMA_FORM("__typeof__(__typeof__(int (*)[f()])) q = (void *)p; v = sizeof(*q);"),
    BUSTER_SEMA_FORM("__typeof__(sizeof(int[f()])) q = 1; v = q;"),
    BUSTER_SEMA_FORM("__auto_type q = (int (*)[f()])p; v = sizeof(*q);"),
    BUSTER_SEMA_FORM("v = (char *)((int (*)[f()])p + 1) - (char *)p;"),
    BUSTER_SEMA_FORM("void *q = (int (*)[f()]){ (void *)p }; v = q == p;"),
    BUSTER_SEMA_FORM("int b[f()]; v = sizeof(b);"),
    BUSTER_SEMA_FORM("int b[f()][f()]; v = sizeof(b);"),
    BUSTER_SEMA_FORM("int (*q)[f()] = (void *)p; v = sizeof(*q);"),
    BUSTER_SEMA_FORM("int (*b[f()])[f()]; v = sizeof(b);"),
    BUSTER_SEMA_FORM("static int (*q)[f()]; v = sizeof(q);"),
    BUSTER_SEMA_FORM("int (*q)[f()] = (void *)p, (*r)[g()] = (void *)p; v = sizeof(*q) + sizeof(*r);"),
    BUSTER_SEMA_FORM("for (int i = 0; i < 2; i++) { int b[f()]; v += sizeof(b); }"),
    BUSTER_SEMA_FORM("typedef int T[f()];"),
    BUSTER_SEMA_FORM("typedef int T[f()]; v = sizeof(T) + sizeof(T);"),
    BUSTER_SEMA_FORM("typedef int T[f()]; T b, c; v = sizeof(b) + sizeof(c);"),
    BUSTER_SEMA_FORM("typedef int T[f()]; v = sizeof(T[g()]);"),
    BUSTER_SEMA_FORM("typedef int (*T)[f()]; T q = (void *)p; v = sizeof(*q);"),
    BUSTER_SEMA_FORM("void h(int b[f()]); v = sizeof(&h);"),
    BUSTER_SEMA_FORM("void (*h)(int b[f()]) = 0; v = sizeof(h);"),
    BUSTER_SEMA_FORM("typedef void F(int b[f()]); v = sizeof(F *);"),
    BUSTER_SEMA_FORM("v = (void (*)(int b[f()]))0 == 0;"),
    BUSTER_SEMA_FORM("int (*(*h)(void))[f()] = 0; v = sizeof(h);"),
    BUSTER_SEMA_FORM("typedef int (*F(void))[f()]; v = sizeof(F *);"),
    BUSTER_SEMA_FORM("v = (int (*(*)(void))[f()])0 == 0;"),
    // A definition's own parameters are computed on entry, those of another function in its list aren't.
    BUSTER_SEMA_CALLED("h(0);", "void h(int b[f()]) { }"),
    BUSTER_SEMA_CALLED("h(0);", "void h(int b[f()][f()]) { }"),
    BUSTER_SEMA_CALLED("int b[3] = { 0 }; h(b);", "void h(int b[static f()]) { }"),
    BUSTER_SEMA_CALLED("int b[3] = { 0 }; h(&b);", "void h(int (*b)[f()]) { v = sizeof(*b); }"),
    BUSTER_SEMA_CALLED("int b[5] = { 0 }; h(2, &b);", "void h(int k, int (*b)[k + f()]) { v = sizeof(*b); }"),
    BUSTER_SEMA_CALLED("h(0);", "void h(int (*b)(int c[f()])) { }"),
    BUSTER_SEMA_CALLED("h(0);", "void h(int (*(*b)(void))[f()]) { }"),
    BUSTER_SEMA_CALLED("h(0);", "void h(b) int b[f()]; { }"),
    BUSTER_SEMA_CALLED("int b[3] = { 0 }; h(1, &b);", "void h(int k, ...) { __builtin_va_list ap; __builtin_va_start(ap, k); v = sizeof(*__builtin_va_arg(ap, int (*)[f()])); __builtin_va_end(ap); }"),
    // Never evaluated.
    BUSTER_SEMA_FORM("v = _Alignof(int[f()]);"),
    BUSTER_SEMA_FORM("v = _Alignof(__typeof__(int[f()]));"),
    BUSTER_SEMA_FORM("v = __alignof__(a[g()]);"),
    BUSTER_SEMA_FORM("v = _Generic((int (*)[f()])p, default: 1);"),
    BUSTER_SEMA_FORM("v = _Generic(sizeof(int[f()]), default: 1);"),
    BUSTER_SEMA_FORM("v = __builtin_types_compatible_p(int[f()], int[3]);"),
    BUSTER_SEMA_FORM("(void)__builtin_constant_p(sizeof(int[f()]));"),
    BUSTER_SEMA_FORM("(void)__builtin_constant_p((__typeof__(int (*)[f()]))0);"),
    BUSTER_SEMA_FORM("v = __builtin_choose_expr(1, 2, sizeof(int[f()]));"),
    // What an operand defines is defined once, however often the operand is read.
    BUSTER_SEMA_FORM("v = sizeof(struct T { int x; } [f()]); v += sizeof(struct T);"),
    BUSTER_SEMA_FORM("v = sizeof(struct { int x; } [f()]);"),
    BUSTER_SEMA_FORM("v = sizeof(int[sizeof(enum { K = 2 }) + f()]) + K;"),
    BUSTER_SEMA_FORM("(void)(int (*)[sizeof(struct T { int x; }) + f()])p; v = sizeof(struct T);"),
    BUSTER_SEMA_FORM("__typeof__(*(int (*)[f() + sizeof(enum { K = 2 })])p) b; v = sizeof(b) + K;"),
    BUSTER_SEMA_FORM("v = sizeof(int[({ struct T { int x; } t = { f() }; t.x; })]);"),
    BUSTER_SEMA_FORM("v = sizeof(int[({ static int k = 1; f() + k; })]);"),
};

static const SemaPlace sema_evaluates_places[] = {
    { "calls",
      "%1\nvoid run(void)\n{\n    int a[n][n], (*p)[n] = a;\n    a[0][0] = 0;\n    v = p == 0;\n    %R{}\n}\nint main(void)\n{\n    run();\n    int first = calls;\n    run();\n    printf(\"%%d %%d %%ld\\n\", first, calls, v);\n    return 0;\n}\n" },
};

// ---------------------------------------------------------------------------------------------------------------
// convert and into: C's conversions at run time (#6089). A cell is a program that converts a form of expression in a place,
// from every source to every destination. The expression is E(s), with the source's name for `s`, and the place is
// F(s, d), with the destination's for `d`; src/samples/compiler/sema/convert.h has the names, and convert.c the
// operands'
// values and the rest of the program. `convert` has every form in the places where most conversions stand, and `into`
// the forms that are plain objects in the others.

#define BUSTER_SEMA_CONVERT_HEAD "#include \"convert.h\"\n#define E(s) %R{}\n%1\n#ifndef BEFORE\n#define BEFORE(s)\n#endif\n"
#define BUSTER_SEMA_CONVERSION(destinations, body, rule)                                                                                                       \
    "#define DESTINATIONS " destinations "\n#define F(s, d) static void s##_##d(void) { BEFORE(s) " body " }\nUNIT(" rule ")\n"

// WHOLE is what of SOURCES is no floating type.
#define BUSTER_SEMA_SCALARS(e, values) { e, "#define SOURCES TYPES\n#define WHOLE INTEGERS\n#define VALUES " values, NULL, NULL }
#define BUSTER_SEMA_INTEGERS(e, values) { e, "#define SOURCES INTEGERS\n#define WHOLE INTEGERS\n#define VALUES " values, NULL, NULL }
#define BUSTER_SEMA_FIELDS(e, values) { e, "#define SOURCES FIELDS\n#define WHOLE FIELDS\n#define VALUES " values, NULL, NULL }
#define BUSTER_SEMA_OF_WHOLE "#undef SOURCES\n#define SOURCES WHOLE\n"

#define BUSTER_SEMA_ABI_FORM(id, storage, give, operand, after) BUSTER_SEMA_SCALARS(operand, "ALL"),
static const SemaRow sema_convert_rows[] = {
    BUSTER_GEN_ABI_FORMS(BUSTER_SEMA_ABI_FORM)
    BUSTER_SEMA_SCALARS("ga_##s", "ALL"),
    BUSTER_SEMA_SCALARS("+g_##s", "ALL"),
    BUSTER_SEMA_SCALARS("-g_##s", "SUMS"),
    BUSTER_SEMA_SCALARS("-ga_##s", "SUMS"),
    BUSTER_SEMA_SCALARS("!g_##s", "ALL"),
    BUSTER_SEMA_SCALARS("g_##s + t_##s", "SUMS"),
    BUSTER_SEMA_SCALARS("g_##s * t_##s", "PRODUCTS"),
    BUSTER_SEMA_SCALARS("g_##s < h_##s", "ALL"),
    BUSTER_SEMA_SCALARS("one ? g_##s : h_##s", "ALL"),
    BUSTER_SEMA_SCALARS("(one, g_##s)", "ALL"),
    BUSTER_SEMA_SCALARS("t_##s = g_##s", "ALL"),
    BUSTER_SEMA_SCALARS("t_##s += g_##s", "SUMS"),
    BUSTER_SEMA_SCALARS("t_##s++", "SUMS"),
    BUSTER_SEMA_SCALARS("++t_##s", "SUMS"),
    BUSTER_SEMA_SCALARS("--t_##s", "SUMS"),
    BUSTER_SEMA_SCALARS("ta_##s += 1", "SUMS"),
    BUSTER_SEMA_SCALARS("give_##s()", "ALL"),
    BUSTER_SEMA_SCALARS("(s##_t)g_i", "ALL"),
    BUSTER_SEMA_SCALARS("(s##_t)g_d", "TRUNCATES"),
    BUSTER_SEMA_INTEGERS("~g_##s", "ALL"),
    BUSTER_SEMA_INTEGERS("g_##s << 1", "DOUBLES"),
    BUSTER_SEMA_INTEGERS("g_##s >> 1", "ALL"),
    BUSTER_SEMA_INTEGERS("g_##s & t_##s", "ALL"),
    BUSTER_SEMA_INTEGERS("t_##s |= g_##s", "ALL"),
    BUSTER_SEMA_FIELDS("gb.s", "ALL"),
    BUSTER_SEMA_FIELDS("-gb.s", "SUMS"),
    BUSTER_SEMA_FIELDS("~gb.s", "ALL"),
    BUSTER_SEMA_FIELDS("gb.s << 1", "DOUBLES"),
    BUSTER_SEMA_FIELDS("one ? gb.s : tb.s", "ALL"),
    BUSTER_SEMA_FIELDS("(one, gb.s)", "ALL"),
    BUSTER_SEMA_FIELDS("tb.s = g_i", "ALL"),
    BUSTER_SEMA_FIELDS("tb.s += 1", "ALL"),
    BUSTER_SEMA_FIELDS("tb.s++", "ALL"),
    BUSTER_SEMA_FIELDS("++tb.s", "ALL"),
};
#undef BUSTER_SEMA_ABI_FORM

#define BUSTER_SEMA_ARGUMENT BUSTER_SEMA_CONVERSION("EACH", "take_##d(E(s));", "CONVERTS")
#define BUSTER_SEMA_RETURNED "#define DESTINATIONS EACH\n#define F(s, d) static d##_t s##_##d##_f(void) { BEFORE(s) return E(s); } static void s##_##d(void) { returned_##d(s##_##d##_f); }\nUNIT(CONVERTS)\n"
#define BUSTER_SEMA_ABI_PLACE(id, context, slot, column) { column, BUSTER_SEMA_##id },
static const SemaPlace sema_convert_places[] = {
    { "initializer", BUSTER_SEMA_CONVERSION("EACH", "d##_t v = E(s); O(&v, d##_z);", "CONVERTS") },
    { "cast", BUSTER_SEMA_CONVERSION("EACH_INTEGER", "ux_t v = (d##_t)(E(s)); O(&v, 16);", "CONVERTS") },
    { "floating-cast", BUSTER_SEMA_CONVERSION("EACH_FLOATING", "long double v = (d##_t)(E(s)); O(&v, 10);", "CONVERTS") },
    BUSTER_GEN_ABI_PLACES(BUSTER_SEMA_ABI_PLACE)
    { "used", BUSTER_SEMA_CONVERSION("EACH_USE", "USE_##d(E(s))", "ANY") },
    { "integer", BUSTER_SEMA_OF_WHOLE BUSTER_SEMA_CONVERSION("EACH_WHOLE_USE", "USE_##d(E(s))", "ANY") },
};
#undef BUSTER_SEMA_ABI_PLACE

#define BUSTER_SEMA_INTO(sources, values, destinations, body, rule)                                                                                            \
    "#define SOURCES " sources "\n#define VALUES " values "\n" BUSTER_SEMA_CONVERSION(destinations, body, rule)
#define BUSTER_SEMA_ASSIGNS(sources, values, destinations, operator, rule)                                                                                     \
    { operator, BUSTER_SEMA_INTO(sources, values, destinations, "d##_t v = h_##d; v " operator " E(s); O(&v, d##_z);", rule) }
// The operand on either side of an operator, whose OTHER side is h or its value as a literal. LOOK takes the result.
#define BUSTER_SEMA_SIDES(look, operator, other) look "(E(s) " operator " " other ") " look "(" other " " operator " E(s)) "
#define BUSTER_SEMA_SUMS(look, other) BUSTER_SEMA_SIDES(look, "+", other) BUSTER_SEMA_SIDES(look, "-", other)
#define BUSTER_SEMA_PRODUCTS(look, other) BUSTER_SEMA_SIDES(look, "*", other) BUSTER_SEMA_SIDES(look, "/", other)
#define BUSTER_SEMA_BITS(look, other) BUSTER_SEMA_SIDES(look, "&", other) BUSTER_SEMA_SIDES(look, "|", other) BUSTER_SEMA_SIDES(look, "^", other)
#define BUSTER_SEMA_SHIFTS(look, other) BUSTER_SEMA_SIDES(look, "<<", other) BUSTER_SEMA_SIDES(look, ">>", other)
#define BUSTER_SEMA_LESS(look, other) BUSTER_SEMA_SIDES(look, "<", other) BUSTER_SEMA_SIDES(look, ">", other)
#define BUSTER_SEMA_NOT_MORE(look, other) BUSTER_SEMA_SIDES(look, "<=", other) BUSTER_SEMA_SIDES(look, ">=", other)
#define BUSTER_SEMA_EQUAL(look, other) BUSTER_SEMA_SIDES(look, "==", other) BUSTER_SEMA_SIDES(look, "!=", other)

// All 16 binary operators, in groups with one rule for the values, and small enough for one macro expansion of buster-cc. The floating
// groups take the pairs of integers along.
#define BUSTER_SEMA_OPERATORS(kind, other)                                                                                                                     \
    { "sums" kind, BUSTER_SEMA_INTO("WHOLE", "SUMS", "EACH_INTEGER", BUSTER_SEMA_SUMS("O_INTEGER", other), "ANY") },                                          \
    { "products" kind,                                                                                                                                         \
      BUSTER_SEMA_INTO("WHOLE", "PRODUCTS", "EACH_INTEGER", BUSTER_SEMA_PRODUCTS("O_INTEGER", other) BUSTER_SEMA_SIDES("O_INTEGER", "%%", other), "REMAINDERS") }, \
    { "bits" kind, BUSTER_SEMA_INTO("WHOLE", "ALL", "EACH_INTEGER", BUSTER_SEMA_BITS("O_INTEGER", other), "ANY") },                                            \
    { "shifts" kind, BUSTER_SEMA_INTO("WHOLE", "ALL", "EACH_INTEGER", BUSTER_SEMA_SHIFTS("O_INTEGER", other), "SHIFTS") },                                     \
    { "shifted-right" kind, BUSTER_SEMA_INTO("WHOLE", "ALL", "EACH_INTEGER", "O_INTEGER(E(s) >> " other ")", "ANY") },                                       \
    { "floating-sums" kind, BUSTER_SEMA_INTO("SCALARS", "SUMS", "EACH", BUSTER_SEMA_SUMS("O_FLOATING", other), "OPERATES") },                                  \
    { "floating-products" kind, BUSTER_SEMA_INTO("SCALARS", "PRODUCTS", "EACH", BUSTER_SEMA_PRODUCTS("O_FLOATING", other), "QUOTIENTS") },                     \
    { "less" kind, BUSTER_SEMA_INTO("SCALARS", "ALL", "EACH", BUSTER_SEMA_LESS("O_INTEGER", other), "OPERATES") },                                             \
    { "not-more" kind, BUSTER_SEMA_INTO("SCALARS", "ALL", "EACH", BUSTER_SEMA_NOT_MORE("O_INTEGER", other), "OPERATES") },                                     \
    { "equal" kind, BUSTER_SEMA_INTO("SCALARS", "ALL", "EACH", BUSTER_SEMA_EQUAL("O_INTEGER", other), "OPERATES") },                                           \
    { "declared-sums" kind, BUSTER_SEMA_INTO("SCALARS", "ALL", "EACH", BUSTER_SEMA_SUMS("O_TYPE", other), "ANY") },                                            \
    { "declared-products" kind, BUSTER_SEMA_INTO("SCALARS", "ALL", "EACH", BUSTER_SEMA_PRODUCTS("O_TYPE", other), "ANY") },                                    \
    { "declared-comparisons" kind,                                                                                                                             \
      BUSTER_SEMA_INTO("SCALARS", "ALL", "EACH", BUSTER_SEMA_LESS("O_INT", other) BUSTER_SEMA_NOT_MORE("O_INT", other) BUSTER_SEMA_EQUAL("O_INT", other), "ANY") }, \
    { "declared-integers" kind,                                                                                                                                \
      BUSTER_SEMA_INTO("WHOLE", "ALL", "EACH_INTEGER",                                                                                                         \
                       BUSTER_SEMA_BITS("O_TYPE", other) BUSTER_SEMA_SHIFTS("O_TYPE", other) BUSTER_SEMA_SIDES("O_TYPE", "%%", other), "ANY") }

#define BUSTER_SEMA_OF_TYPES "#define SCALARS TYPES\n#define WHOLE INTEGERS\n#define NARROW UP_TO_64_BITS"
#define BUSTER_SEMA_INTO_FORM(id, storage, give, operand, after) { operand, BUSTER_SEMA_OF_TYPES, NULL, NULL },
static const SemaRow sema_into_rows[] = {
    BUSTER_GEN_ABI_FORMS(BUSTER_SEMA_INTO_FORM)
    { "gb.s", "#define SCALARS FIELDS\n#define WHOLE FIELDS\n#define NARROW FIELDS", NULL, NULL },
    // What buster-cc's shortcuts read: a local variable, and a member behind a local pointer.
    { "v_##s", BUSTER_SEMA_OF_TYPES "\n#define BEFORE(s) s##_t v_##s = g_##s;", NULL, NULL },
    { "m->m_##s", BUSTER_SEMA_OF_TYPES "\n#define BEFORE(s) struct Members* m = &gm;", NULL, NULL },
};
#undef BUSTER_SEMA_INTO_FORM

static const SemaPlace sema_into_places[] = {
    { "assigned", BUSTER_SEMA_INTO("SCALARS", "ALL", "EACH", "d##_t v; v = E(s); O(&v, d##_z);", "CONVERTS") },
    { "stored", BUSTER_SEMA_INTO("SCALARS", "ALL", "EACH", "*q_##d = E(s); O(q_##d, d##_z);", "CONVERTS") },
    { "by-pointer", BUSTER_SEMA_INTO("SCALARS", "ALL", "EACH", "by_pointer_##d(E(s));", "CONVERTS") },
    { "on-stack", BUSTER_SEMA_INTO("SCALARS", "ALL", "EACH", "on_stack_##d(1, 2, 3, 4, 5, 6, 1.5, 2.5, 3.5, 4.5, 5.5, 6.5, 7.5, 8.5, E(s), 9);", "CONVERTS") },
    { "member", BUSTER_SEMA_INTO("SCALARS", "ALL", "EACH", "struct { char c; d##_t m; } v = { 1, E(s) }, w; w.m = E(s); O(&v.m, d##_z); O(&w.m, d##_z);", "CONVERTS") },
    { "element", BUSTER_SEMA_INTO("SCALARS", "ALL", "EACH", "d##_t v[2] = { 0, E(s) }, w[2]; w[one] = E(s); O(&v[1], d##_z); O(&w[1], d##_z);", "CONVERTS") },
    { "literal", BUSTER_SEMA_INTO("SCALARS", "ALL", "EACH", "O(&(d##_t){ E(s) }, d##_z);", "CONVERTS") },
    { "atomic", BUSTER_SEMA_INTO("SCALARS", "ALL", "EACH", "_Atomic d##_t a = E(s), b; b = E(s); d##_t v = a, w = b; O(&v, d##_z); O(&w, d##_z);", "CONVERTS") },
    { "first-arm", BUSTER_SEMA_INTO("WHOLE", "ALL", "EACH_INTEGER", "O_INTEGER(one ? E(s) : h_##d)", "ANY") },
    { "second-arm", BUSTER_SEMA_INTO("WHOLE", "ALL", "EACH_INTEGER", "O_INTEGER(!one ? h_##d : E(s))", "ANY") },
    { "floating-arms", BUSTER_SEMA_INTO("SCALARS", "ALL", "EACH", "O_FLOATING(one ? E(s) : h_##d) O_FLOATING(!one ? h_##d : E(s))", "OPERATES") },
    BUSTER_SEMA_ASSIGNS("SCALARS", "SUMS", "EACH", "+=", "ADDS"),
    BUSTER_SEMA_ASSIGNS("SCALARS", "SUMS", "EACH", "-=", "SUBTRACTS"),
    BUSTER_SEMA_ASSIGNS("SCALARS", "SUMS", "EACH", "*=", "MULTIPLIES"),
    BUSTER_SEMA_ASSIGNS("SCALARS", "ALL", "EACH", "/=", "DIVIDES"),
    { "%=", BUSTER_SEMA_INTO("WHOLE", "ALL", "EACH_INTEGER", "d##_t v = h_##d; v %%= E(s); O(&v, d##_z);", "REMAINDERS") },
    BUSTER_SEMA_ASSIGNS("WHOLE", "ALL", "EACH_INTEGER", "&=", "ANY"),
    BUSTER_SEMA_ASSIGNS("WHOLE", "ALL", "EACH_INTEGER", "|=", "ANY"),
    BUSTER_SEMA_ASSIGNS("WHOLE", "ALL", "EACH_INTEGER", "^=", "ANY"),
    BUSTER_SEMA_ASSIGNS("WHOLE", "ALL", "EACH_INTEGER", "<<=", "SHIFTS"),
    BUSTER_SEMA_ASSIGNS("WHOLE", "ALL", "EACH_INTEGER", ">>=", "SHIFTS"),
    // Both drivers refuse an operand of more than 64 bits here, on purpose.
    { "atomic +=", BUSTER_SEMA_INTO("NARROW", "SUMS", "EACH", "_Atomic d##_t a = h_##d; a += E(s); d##_t v = a; O(&v, d##_z);", "ADDS_ATOMICALLY") },
    BUSTER_SEMA_OPERATORS("", "h_##d"),
    BUSTER_SEMA_OPERATORS("-literal", "K_##d"),
    { "field", BUSTER_SEMA_INTO("SCALARS", "ALL", "EACH_FIELD", "struct Fields v = gb; v.d = E(s); long double w = v.d; O(&w, 10);", "CONVERTS") },
    { "field-initializer", BUSTER_SEMA_INTO("SCALARS", "ALL", "EACH_FIELD", "struct { unsigned long a : 7; d##_t f : d##_w; } v = { 1, E(s) }; long double w = v.f; O(&w, 10);", "CONVERTS") },
    { "builtin", BUSTER_SEMA_INTO("SCALARS", "ALL", "EACH_BUILTIN", "long v = __builtin_##d(E(s)); O(&v, 8);", "CALLS_BUILTIN") },
    { "integer", BUSTER_SEMA_INTO("WHOLE", "ALL", "EACH_INTEGER_USE", "USE_##d(E(s))", "USES_INTEGER") },
};

// ---------------------------------------------------------------------------------------------------------------

#define BUSTER_SEMA_COUNT(a) ((uint32_t)(sizeof(a) / sizeof((a)[0])))
#define BUSTER_SEMA_MATRIX(name, head, rows, places, crossed, runs) { name, head, rows, places, BUSTER_SEMA_COUNT(rows), BUSTER_SEMA_COUNT(places), crossed, runs, NULL }
#define BUSTER_SEMA_PROGRAMS(name, head, rows, places, rest) { name, head, rows, places, BUSTER_SEMA_COUNT(rows), BUSTER_SEMA_COUNT(places), false, true, rest }

static const SemaMatrix sema_matrices[] = {
    BUSTER_SEMA_MATRIX("decl", BUSTER_SEMA_DECL_HEAD, sema_declarators, sema_decl_places, false, false),
    BUSTER_SEMA_MATRIX("type", BUSTER_SEMA_TYPE_HEAD, sema_type_rows, sema_type_places, true, false),
    BUSTER_SEMA_MATRIX("depth", "", sema_depth_rows, sema_depth_places, true, false),
    BUSTER_SEMA_MATRIX("aligned", BUSTER_SEMA_ALIGNED_HEAD, sema_aligned_rows, sema_aligned_places, true, false),
    BUSTER_SEMA_MATRIX("vector", "typedef int V __attribute__((vector_size(16)));\n", sema_vector_rows, sema_vector_places, true, false),
    BUSTER_SEMA_MATRIX("arith", BUSTER_SEMA_ARITH_HEAD, sema_arith_rows, sema_arith_places, true, false),
    BUSTER_SEMA_MATRIX("expr", BUSTER_SEMA_EXPR_HEAD, sema_expr_rows, sema_expr_places, false, false),
    BUSTER_SEMA_MATRIX("varies", "", sema_varies_rows, sema_varies_places, false, false),
    BUSTER_SEMA_MATRIX("redecl", "", sema_redecl_rows, sema_redecl_places, true, false),
    BUSTER_SEMA_MATRIX("names", "", sema_name_rows, sema_name_places, false, false),
    BUSTER_SEMA_MATRIX("visible", "", sema_visible_rows, sema_visible_places, false, false),
    BUSTER_SEMA_MATRIX("when", "", sema_when_rows, sema_when_places, false, false),
    BUSTER_SEMA_MATRIX("const", BUSTER_SEMA_CONST_HEAD, sema_const_rows, sema_const_places, false, false),
    BUSTER_SEMA_MATRIX("automatic", BUSTER_SEMA_AUTOMATIC_HEAD, sema_automatic_rows, sema_automatic_places, false, false),
    BUSTER_SEMA_MATRIX("init", BUSTER_SEMA_INIT_HEAD, sema_init_rows, sema_init_places, false, false),
    BUSTER_SEMA_MATRIX("local", BUSTER_SEMA_LOCAL_HEAD, sema_local_rows, sema_local_places, false, true),
    BUSTER_SEMA_MATRIX("run", BUSTER_SEMA_RUN_HEAD, sema_run_rows, sema_run_places, false, true),
    BUSTER_SEMA_MATRIX("steps", BUSTER_SEMA_STEP_HEAD, sema_step_rows, sema_step_places, false, true),
    BUSTER_SEMA_MATRIX("evaluates", BUSTER_SEMA_EVALUATES_HEAD, sema_evaluates_rows, sema_evaluates_places, false, true),
    BUSTER_SEMA_PROGRAMS("convert", BUSTER_SEMA_CONVERT_HEAD, sema_convert_rows, sema_convert_places, "convert.c"),
    BUSTER_SEMA_PROGRAMS("into", BUSTER_SEMA_CONVERT_HEAD, sema_into_rows, sema_into_places, "convert.c"),
};
