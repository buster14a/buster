// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The tape path's tests (`build/compiler test-tape`, #3743), part of c_tape.c's unit.
//
//   run       small programs, each a `long run(long)`, compiled by the path, loaded here (the object's sections laid
//             out, its relocations applied) and called: the result is the frozen one, which is clang 23.1's for the
//             same source at -O0 and -O2 with -fwrapv, under its undefined-behaviour sanitizer.
//   windows   every such object again with windows of one token and of a few: the bytes must not depend on where the
//             tokens fall in the front's windows and segments. A generated unit of some thousand functions, whose
//             result the test computes itself, crosses the windows of the usual size too.
//   refusals  units the path must leave to the paths behind it: it answers 1, names a reason and writes nothing.
//   orders    two functions of the same statements in another order have the same size: a statement's code does not
//             depend on the one before it (a temporary's register left taken shows as another register, whose
//             encoding has another length, in the next).
//   volatile  programs given a volatile object's address, whose accesses to it are counted (#4196): each the
//             object's whole width, as many as clang's.

#include <elf.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <ucontext.h>
#include <unistd.h>

#if defined(__has_feature)
#if __has_feature(memory_sanitizer)
#include <sanitizer/msan_interface.h>
#define BUSTER_TAPE_TEST_UNPOISON(pointer, bytes) __msan_unpoison(pointer, bytes)
#endif
#endif
#ifndef BUSTER_TAPE_TEST_UNPOISON
#define BUSTER_TAPE_TEST_UNPOISON(pointer, bytes) ((void)(pointer), (void)(bytes))
#endif

typedef struct TapeTestCase TapeTestCase;
struct TapeTestCase
{
    const char* name;
    int64_t argument;
    int64_t expected;
    const char* source;
    const char* source_path;   // regression source under tests/, when source is NULL
    bool loud;                 // compiled without -w too: no warning the path looks for may take it off the path
};

static const TapeTestCase tape_test_cases[] = {
#include "buster/compiler/c_tape_test_cases.inc"
};

typedef struct TapeTestRefusal TapeTestRefusal;
struct TapeTestRefusal
{
    const char* name;
    const char* source;
    const char* source_path;   // regression source under tests/, when source is NULL
    const char* reason;        // where set, the path's reason must hold it: the unit leaves for this rule and no other
    bool loud;             // compiled without -w: the unit leaves for a warning that -w would turn off
    const char* quiet_reason;  // a loud refusal's that leaves under -w too: the path's reason there must hold it (#4203)
    bool loud_too;         // a semantic refusal: also leaves with warnings enabled, for the same reason
    bool pic;              // compiled as position-independent code: an object another module may define is reached
                           // through the GOT
    bool c23;              // compiled with -std=c23: a keyword there only (#4744)
};

// A unit whose functions `first` and `second` have the same statements in another order.
typedef struct TapeTestOrder TapeTestOrder;
struct TapeTestOrder
{
    const char* name;
    const char* source;
};

static const TapeTestOrder tape_test_orders[] = {
    {
        // The second arm's division wants rax, where the first arm's value is.
        .name = "a conditional whose arms divide, then a statement",
        .source = "int first(int *p, int *q, int n) { int x; x = n > 4 ? (n - 4) / 2 : (n - 1) / 3; *p = (*q)++; return x; }\n"
                  "int second(int *p, int *q, int n) { int x; *p = (*q)++; x = n > 4 ? (n - 4) / 2 : (n - 1) / 3; return x; }\n",
    },
    {
        .name = "a conditional whose second arm takes a remainder under a nested one",
        .source = "int first(int *p, int *q, int n) { int x; x = n > 4 ? n + 1 : (n > 2 ? n % 3 : (n + 9) % 5); *p = (*q)++; return x; }\n"
                  "int second(int *p, int *q, int n) { int x; *p = (*q)++; x = n > 4 ? n + 1 : (n > 2 ? n % 3 : (n + 9) % 5); return x; }\n",
    },
    {
        .name = "a conditional whose arms shift by a count",
        .source = "int first(int *p, int *q, int n) { int x; x = n > 4 ? n << (n & 3) : (n - 1) << (n & 7); *p = (*q)++; return x; }\n"
                  "int second(int *p, int *q, int n) { int x; *p = (*q)++; x = n > 4 ? n << (n & 3) : (n - 1) << (n & 7); return x; }\n",
    },
};

// 300 terms of a sum, 600 tokens: a type name that holds them is longer than a small unit's window (512 new tokens,
// front_small_unit), so that a window ends inside it wherever it starts.
#define BUSTER_TAPE_TEST_TERMS_10 " + 0 + 0 + 0 + 0 + 0 + 0 + 0 + 0 + 0 + 0"
#define BUSTER_TAPE_TEST_TERMS_50 BUSTER_TAPE_TEST_TERMS_10 BUSTER_TAPE_TEST_TERMS_10 BUSTER_TAPE_TEST_TERMS_10 BUSTER_TAPE_TEST_TERMS_10 BUSTER_TAPE_TEST_TERMS_10
#define BUSTER_TAPE_TEST_TERMS_300 BUSTER_TAPE_TEST_TERMS_50 BUSTER_TAPE_TEST_TERMS_50 BUSTER_TAPE_TEST_TERMS_50 BUSTER_TAPE_TEST_TERMS_50 BUSTER_TAPE_TEST_TERMS_50 BUSTER_TAPE_TEST_TERMS_50

#define BUSTER_TAPE_TEST_TYPES_PREAMBLE                                                                                 \
    "#define __x86_64__ 1\n#if defined __x86_64__ && !defined __ILP32__\n# define __WORDSIZE 64\n#endif\n#define __U32_TYPE unsigned int\n"      \
    "#if __WORDSIZE == 32\n#elif __WORDSIZE == 64\n# define __UQUAD_TYPE unsigned long int\n# define __STD_TYPE typedef\n"  \
    "#endif\n#if defined __x86_64__ && defined __ILP32__\n#endif\n#define __DEV_T_TYPE __UQUAD_TYPE\n"                      \
    "#define __UID_T_TYPE __U32_TYPE\n#define __GID_T_TYPE __U32_TYPE\n#ifdef __x86_64__\n#endif\n"                         \
    "__STD_TYPE __DEV_T_TYPE __dev_t;\n__STD_TYPE __UID_T_TYPE __uid_t;\n__STD_TYPE __GID_T_TYPE __gid_t;\n"

// (#4724's units: where a window's stale slot lands depends on how many tokens come first; 38 and 45 declarations
// after the preamble put a text's && and ( on one, as clang 23's bits/types.h had them.)
#define BUSTER_TAPE_TEST_FILLERS_38 "int q1;\nint q2;\nint q3;\nint q4;\nint q5;\nint q6;\nint q7;\nint q8;\nint q9;\nint q10;\nint q11;\nint q12;\nint q13;\nint q14;\nint q15;\nint q16;\nint q17;\nint q18;\nint q19;\nint q20;\nint q21;\nint q22;\nint q23;\nint q24;\nint q25;\nint q26;\nint q27;\nint q28;\nint q29;\nint q30;\nint q31;\nint q32;\nint q33;\nint q34;\nint q35;\nint q36;\nint q37;\nint q38;\n"
#define BUSTER_TAPE_TEST_FILLERS_45 BUSTER_TAPE_TEST_FILLERS_38 "int q39;\nint q40;\nint q41;\nint q42;\nint q43;\nint q44;\nint q45;\n"

static const TapeTestRefusal tape_test_refusals[] = {
    {
        // Clang declares nothing there without -fms-extensions, and warns (-Wmissing-declarations): sizeof(struct S) is 1,
        // and S has no member `a`. The path took the typedef's untagged record for an anonymous member.
        .name = "a member declaration that is only a typedef's name for an untagged record, qualified, a typedef of it, typeof of it (#4685)",
        .source = "typedef struct\n{\n    long a;\n} T;\ntypedef union\n{\n    int u;\n    long v;\n} U;\ntypedef T TT;\n"
                  "struct S\n{\n    T;\n    char c;\n};\nstruct Q\n{\n    const TT;\n    union\n    {\n        U;\n    };\n    __typeof__(T);\n};\n"
                  "long run(long x)\n{\n    return x + (long)sizeof(struct S) + (long)sizeof(struct Q);\n}\n",
        .reason = "a member declaration that declares nothing",
        .loud_too = true,
    },
    {
        // The frame's size is a sign-extended 32-bit immediate and its objects' places 32-bit displacements below rbp: a
        // frame of 2 GiB or more wrapped (`sub $0xffffffff80000000, %rsp`, a positive rbp displacement), however its
        // objects, each under 2 GiB, add up to it.
        .name = "a frame of 2 GiB or more: one array, two arrays, a block's array after the function's (#4684)",
        .source = "static char use(char* a, char* b)\n{\n    return (char)(a[0] + b[0]);\n}\n"
                  "static long one(void)\n{\n    char a[2147483632UL];\n    a[0] = 1;\n    return use(a, a);\n}\n"
                  "static long two(void)\n{\n    char a[1200000000UL];\n    char b[1200000000UL];\n    a[0] = 1;\n    b[0] = 2;\n    return use(a, b);\n}\n"
                  "static long block(long x)\n{\n    char a[1500000000UL];\n    a[0] = (char)x;\n    {\n        char b[1500000000UL];\n        b[0] = 2;\n        return use(a, b);\n    }\n}\n"
                  "long run(long x)\n{\n    return x + (x > 100 ? one() + two() + block(x) : 0);\n}\n",
        .reason = "a frame of 2 GiB or more",
        .loud_too = true,
    },
    {
        // Two definitions of one name, the second's by its asm label: clang's error.
        .name = "an asm label that defines a name the unit defines (#4620)",
        .source = "int target(int x) { return x + 1; }\n"
                  "int f(int x) __asm__(\"target\");\n"
                  "int f(int x) { return x; }\n",
        .reason = "an asm label naming a symbol of the unit that its declaration can't be",
        .loud_too = true,
    },
    {
        // clang reads a comment between a skipped line's # and its name as white space: the #else is one (#4688).
        .name = "a comment between a skipped line's # and its #else (#4688)",
        .source = "long run(long x)\n{\n    long r = 1;\n#if 0\n#/* never */else\n    r = 2;\n#endif\n    return r + x;\n}\n",
        .reason = "a comment or a NUL after a skipped line's #",
    },
    {
        .name = "a NUL between a skipped line's # and its #else (#4688)",
        .source_path = "tests/tape/skipped-groups/nul-after-hash.c",
        .reason = "a comment or a NUL after a skipped line's #",
    },
    {
        // The line's 64 bytes from the #if's newline have no #: the scan jumped past them to the next mark (#4688).
        .name = "a universal character name clang refuses in a skipped group, far from any # (#4688)",
        .source = "#if 0\nint \\u0041 = 1; /* the rest of this line is longer than one 64-byte block, and has no mark */\n#endif\nint x;\n",
        .reason = "a universal character name clang refuses, in a skipped group",
    },
    {
        // Before C23 clang warns of an #elifdef wherever it is, a skipped group's nested conditional too (#4688).
        .name = "an #elifdef in a skipped group's nested conditional (#4688)",
        .source = "#if 0\n#if 0\nint a;\n#elifdef __STDC__\nint b;\n#endif\n#endif\nint v = 1;\n",
        .reason = "#elifdef or #elifndef",
    },
    {
        // clang ignores the pragma in the main file and says so (#4691).
        .name = "#pragma GCC system_header in the main file (#4691)",
        .source = "#pragma GCC system_header\nint x;\n",
        .reason = "#pragma system_header in the main file",
        .loud = true,
    },
    {
        // Another white space between a stringifying # and its parameter is another definition (#4691).
        .name = "a function-like macro redefined with white space after its # (#4691)",
        .source = "#define STR(x) #x\n#define STR(x) # x\nconst char *s = STR(a);\n",
        .reason = "a macro redefined",
    },
    {
        .name = "a function-like macro redefined with a comment after its # (#4691)",
        .source = "#define STR(x) (# x)\n#define STR(x) (#x)\nconst char *s = STR(a);\n",
        .reason = "a macro redefined",
    },
    {
        // E expands to nothing after the name: clang's error, missing ')' after 'defined' (#4691).
        .name = "defined( with a macro of nothing between its name and its ) (#4691)",
        .source = "#define E\n#if defined(A E)\n#endif\nint x;\n",
        .reason = "a defined( whose name no ) follows",
    },
    {
        .name = "an #if of 1,024 ! before its operand (#4691)",
        .source_path = "tests/tape/skipped-groups/if-1024-nots.c",
    },
    {
        // The tokens after the _Pragma were lexed before it ran (#4692).
        .name = "a name poisoned by _Pragma (#4692)",
        .source = "_Pragma(\"GCC poison zz\")\nint zz;\n",
        .reason = "a _Pragma that poisons a name",
    },
    {
        .name = "a poisoned name made by ## (#4692)",
        .source = "#pragma GCC poison zz\n#define CAT(a, b) a##b\nint CAT(z, z);\n",
        .reason = "a name #pragma GCC poison poisoned, made by ## after the pragma",
    },
    {
        // The user's own static nodebug body is compiled at its definition, referred to or not (#4718): clang
        // errors in it, so the path leaves it to the full pipeline rather than setting it aside unread as a
        // system header's body is set aside (tape_test_nodebug_system).
        .name = "an unreferenced static nodebug function's body in the user's own file, with errors in it (#4718)",
        .source = "static int __attribute__((__nodebug__)) four(void) { this is not C at all ((( }\n"
                  "int g(void) { return 1; }\n",
        .reason = "a name that isn't declared",
        .loud_too = true,
    },
    {
        // Two definitions of one name, the second's by its asm label: clang's error.
        .name = "an asm label that defines a name the unit defines (#4620)",
        .source = "int target(int x) { return x + 1; }\n"
                  "int f(int x) __asm__(\"target\");\n"
                  "int f(int x) { return x; }\n",
        .reason = "an asm label naming a symbol of the unit that its declaration can't be",
        .loud_too = true,
    },
    {
        // A carriage return no newline follows ends a line for clang (#4689): the comment ends there and `r = 2;` is code.
        .name = "a lone carriage return ending a line comment (#4689)",
        .source = "int f(void)\n{\n    int r = 1; // one\r    r = 2;\n    return r;\n}\n",
        .reason = "a carriage return that no newline follows",
        .loud_too = true,
    },
    {
        // The #define's line ends at the carriage return: `r = 2;` is code, not the macro's body.
        .name = "a lone carriage return ending a #define (#4689)",
        .source = "int f(void)\n{\n    int r = 1;\n#define UNUSED 1\r    r = 2;\n    return r;\n}\n",
        .reason = "a carriage return that no newline follows",
        .loud_too = true,
    },
    {
        // The #else after the carriage return is its own line's directive: the group after it is read.
        .name = "a lone carriage return before a skipped group's #else (#4689)",
        .source = "int f(void)\n{\n    int r = 1;\n#if 0\n    r = 3;\r#else\n    r = 2;\n#endif\n    return r;\n}\n",
        .reason = "a carriage return that no newline follows",
        .loud_too = true,
    },
    {
        // Two lines' ends for __LINE__.
        .name = "lone carriage returns counted by __LINE__ (#4689)",
        .source = "int a = __LINE__;\r\rint b = __LINE__;\n",
        .reason = "a carriage return that no newline follows",
        .loud_too = true,
    },
    {
        // Two definitions of one name, the second's by its asm label: clang's error.
        .name = "an asm label that defines a name the unit defines (#4620)",
        .source = "int target(int x) { return x + 1; }\n"
                  "int f(int x) __asm__(\"target\");\n"
                  "int f(int x) { return x; }\n",
        .reason = "an asm label naming a symbol of the unit that its declaration can't be",
        .loud_too = true,
    },
    {
        // clang reads the function's bytes through the object's name.
        .name = "an object's asm label naming a function the unit defines (#4620)",
        .source = "int target(int x) { return x + 1; }\n"
                  "extern int v __asm__(\"target\");\n"
                  "int g(void) { return v; }\n",
        .reason = "an asm label naming a symbol of the unit that its declaration can't be",
        .loud_too = true,
    },
    {
        // clang's object has the first one's size.
        .name = "two tentative objects of one name, by an asm label, of different sizes (#4620)",
        .source = "char small[8] __asm__(\"t\");\n"
                  "int t;\n"
                  "int g(void) { return small[0] + t; }\n",
        .reason = "an asm label naming a symbol of the unit that its declaration can't be",
        .loud_too = true,
    },
    {
        .name = "_Alignas below an array local's type alignment (#4330)",
        .source_path = "tests/tape/alignas-atomic/local-array.c",
        .reason = "_Alignas asking less than the type's alignment",
    },
    {
        .name = "_Alignas below a static local's type alignment (#4330)",
        .source_path = "tests/tape/alignas-atomic/static-local.c",
        .reason = "_Alignas asking less than the type's alignment",
    },
    {
        .name = "_Alignas below a member's type alignment (#4330)",
        .source_path = "tests/tape/alignas-atomic/member.c",
        .reason = "_Alignas asking less than the type's alignment",
    },
    {
        .name = "_Alignas of a type name below the local's type alignment (#4330)",
        .source_path = "tests/tape/alignas-atomic/type-form.c",
        .reason = "_Alignas asking less than the type's alignment",
    },
    {
        .name = "_Atomic on a function type (#4330)",
        .source_path = "tests/tape/alignas-atomic/atomic-function.c",
        .reason = "_Atomic",
    },
    {
        .name = "_Atomic on an incomplete type (#4330)",
        .source_path = "tests/tape/alignas-atomic/atomic-incomplete.c",
        .reason = "_Atomic",
    },
    {
        .name = "_Atomic on an array type in a parameter (#4330)",
        .source_path = "tests/tape/alignas-atomic/atomic-array-parameter.c",
        .reason = "_Atomic",
    },
    {
        .name = "_Atomic on an array typedef (#4330)",
        .source_path = "tests/tape/alignas-atomic/atomic-array-typedef.c",
        .reason = "_Atomic",
    },
    {
        .name = "va_end without its argument (#4291)",
        .source_path = "tests/tape/variadic-builtins/end-no-argument.c",
        .reason = "a variadic builtin without its arguments",
    },
    {
        .name = "va_end with two arguments (#4291)",
        .source_path = "tests/tape/variadic-builtins/end-two-arguments.c",
        .reason = "a variadic builtin without its arguments",
    },
    {
        .name = "va_end of an int pointer (#4291)",
        .source_path = "tests/tape/variadic-builtins/end-int-pointer.c",
        .reason = "a variadic builtin's list isn't a va_list",
    },
    {
        .name = "va_copy of two int pointers (#4291)",
        .source_path = "tests/tape/variadic-builtins/copy-int-pointers.c",
        .reason = "a variadic builtin's list isn't a va_list",
    },
    {
        .name = "va_copy without its second argument (#4291)",
        .source_path = "tests/tape/variadic-builtins/copy-one-argument.c",
        .reason = "a variadic builtin without its arguments",
    },
    {
        .name = "va_start of an int array (#4291)",
        .source_path = "tests/tape/variadic-builtins/start-int-array.c",
        .reason = "a variadic builtin's list isn't a va_list",
    },
    {
        .name = "va_start without its second argument (#4291)",
        .source_path = "tests/tape/variadic-builtins/start-one-argument.c",
        .reason = "a variadic builtin without its arguments",
    },
    {
        .name = "va_start of a pointer to a va_list (#4291)",
        .source_path = "tests/tape/variadic-builtins/start-list-pointer.c",
        .reason = "a variadic builtin's list isn't a va_list",
    },
    {
        .name = "a huge positive constant vector index, bounded before the displacement is computed (#4299)",
        .source_path = "tests/tape/vector-index/huge-positive.c",
        .reason = "a vector's index too far for the path",
    },
    {
        .name = "a huge negative constant vector index, bounded before the displacement is computed (#4299)",
        .source_path = "tests/tape/vector-index/huge-negative.c",
        .reason = "a vector's index too far for the path",
    },
    {
        .name = "a member's scalar in braces of its own (#4531)",
        .source_path = "tests/tape/warnings/braced-scalar-member.c",
        .reason = "a scalar member or element in braces of its own (-Wbraced-scalar-init)",
        .loud = true,
    },
    {
        .name = "an element's scalar in braces of its own (#4531)",
        .source_path = "tests/tape/warnings/braced-scalar-element.c",
        .reason = "a scalar member or element in braces of its own (-Wbraced-scalar-init)",
        .loud = true,
    },
    {
        .name = "a designated member's scalar in braces of its own (#4531)",
        .source_path = "tests/tape/warnings/braced-scalar-designated.c",
        .reason = "a scalar member or element in braces of its own (-Wbraced-scalar-init)",
        .loud = true,
    },
    {
        .name = "an automatic object's member in braces of its own (#4531)",
        .source_path = "tests/tape/warnings/braced-scalar-local.c",
        .reason = "a scalar member or element in braces of its own (-Wbraced-scalar-init)",
        .loud = true,
    },
    {
        .name = "a same-width constant assigned under if (0): clang's plain Diag, where no path reaches it (#4530)",
        .source_path = "tests/tape/warnings/width-unreached-if.c",
        .reason = "an integer constant an implicit conversion changes (-Wconstant-conversion)",
        .loud = true,
    },
    {
        .name = "a same-width constant initializing a local after a return: clang's plain Diag, where no path reaches it (#4530)",
        .source_path = "tests/tape/warnings/width-unreached-return.c",
        .reason = "an integer constant an implicit conversion changes (-Wconstant-conversion)",
        .loud = true,
    },
    {
        .name = "a same-width constant argument under if (0): clang's plain Diag, where no path reaches it (#4530)",
        .source_path = "tests/tape/warnings/width-unreached-argument.c",
        .reason = "an integer constant an implicit conversion changes (-Wconstant-conversion)",
        .loud = true,
    },
    {
        .name = "a same-width constant returned as a short under if (0): clang's plain Diag, where no path reaches it (#4530)",
        .source_path = "tests/tape/warnings/width-unreached-short.c",
        .reason = "an integer constant an implicit conversion changes (-Wconstant-conversion)",
        .loud = true,
    },
    {
        .name = "a same-width constant assigned in a short-circuited operand: clang's plain Diag, where no path reaches it (#4530)",
        .source_path = "tests/tape/warnings/width-unreached-operand.c",
        .reason = "an integer constant an implicit conversion changes (-Wconstant-conversion)",
        .loud = true,
    },
    {
        .name = "a long constant as wide as an int assigned under if (0): clang's plain Diag, where no path reaches it (#4530)",
        .source_path = "tests/tape/warnings/width-unreached-long.c",
        .reason = "an integer constant an implicit conversion changes (-Wconstant-conversion)",
        .loud = true,
    },
    {
        .name = "a same-width constant in the first arm a constant condition skips: clang's plain Diag, where no path reaches it (#4530)",
        .source_path = "tests/tape/warnings/width-unreached-arm.c",
        .reason = "a constant conditional's skipped arm as wide as a narrower signed type (-Wconstant-conversion)",
        .loud = true,
    },
    {
        .name = "a same-width constant in the second arm a constant condition skips: clang's plain Diag, where no path reaches it (#4530)",
        .source_path = "tests/tape/warnings/width-unreached-first-arm.c",
        .reason = "a constant conditional's skipped arm as wide as a narrower signed type (-Wconstant-conversion)",
        .loud = true,
    },
    {
        .name = "a 0 unary + made, passed for a pointer parameter: no literal null pointer constant (-Wnon-literal-null-conversion, #4584)",
        .source_path = "tests/tape/warnings/null-unary-plus-argument.c",
        .reason = "an integer 0 an operation made, made a pointer (-Wnon-literal-null-conversion)",
    },
    {
        .name = "a 0 unary + made, initializing a pointer: no literal null pointer constant (-Wnon-literal-null-conversion, #4584)",
        .source_path = "tests/tape/warnings/null-unary-plus-initializer.c",
        .reason = "an integer 0 an operation made, made a pointer (-Wnon-literal-null-conversion)",
    },
    {
        .name = "a 0 unary + made, in parentheses, initializing a pointer: no literal null pointer constant (-Wnon-literal-null-conversion, #4584)",
        .source_path = "tests/tape/warnings/null-unary-plus-parenthesized.c",
        .reason = "an integer 0 an operation made, made a pointer (-Wnon-literal-null-conversion)",
    },
    {
        .name = "a 0 unary + made, returned as a pointer: no literal null pointer constant (-Wnon-literal-null-conversion, #4584)",
        .source_path = "tests/tape/warnings/null-unary-plus-return.c",
        .reason = "an integer 0 an operation made, made a pointer (-Wnon-literal-null-conversion)",
    },
    {
        .name = "a const local's read a conversion narrows: clang folds its initializer (#4584)",
        .source_path = "tests/tape/warnings/const-read-local.c",
        .reason = "a const object's value an implicit conversion changes (-Wconstant-conversion)",
        .loud = true,
    },
    {
        .name = "a const local's read through another const local's, which clang folds (#4252: the path keeps no chain's value)",
        .source = "char f(void)\n{\n    const int a = 3;\n    const int b = a + 400;\n    char c = b;\n    return c;\n}\n",
        .reason = "a const object's read an implicit conversion narrows, whose value clang may fold (-Wconstant-conversion)",
        .loud = true,
    },
    {
        .name = "a const local whose initializer's condition is a const local's, which clang folds (#4252: an arm after it is no read)",
        .source = "char f(int x)\n{\n    const int k = 1;\n    const int n = k ? 300 : x;\n    char c = n;\n    return c;\n}\n",
        .reason = "a const object's read an implicit conversion narrows, whose value clang may fold (-Wconstant-conversion)",
        .loud = true,
    },
    {
        .name = "a const record's member in a slot an earlier block's const scalar had (#4252: the newest local's note)",
        .source = "char f(int x)\n{\n    {\n        const int a = 3;\n        const int* p = &a;\n        x += *p;\n    }\n    struct S { int a; };\n    const struct S s = { 1000 };\n    char c = s.a;\n    return (char)(c + x);\n}\n",
        .reason = "a const object's read an implicit conversion narrows, whose value clang may fold (-Wconstant-conversion)",
        .loud = true,
    },
    {
        .name = "a const local record's member a conversion narrows: clang folds its initializer (#4584)",
        .source_path = "tests/tape/warnings/const-read-member.c",
        .reason = "a const object's read an implicit conversion narrows, whose value clang may fold (-Wconstant-conversion)",
        .loud = true,
    },
    {
        .name = "a static const object whose value a conversion changes: clang folds its initializer (#4584)",
        .source_path = "tests/tape/warnings/const-read-static.c",
        .reason = "a const object's value an implicit conversion changes (-Wconstant-conversion)",
        .loud = true,
    },
    {
        .name = "a static const array's element whose value a conversion changes: clang folds its initializer (#4584)",
        .source_path = "tests/tape/warnings/const-read-element.c",
        .reason = "a const object's value an implicit conversion changes (-Wconstant-conversion)",
        .loud = true,
    },
    {
        .name = "a static const object whose value an argument's conversion changes: clang folds its initializer (#4584)",
        .source_path = "tests/tape/warnings/const-read-argument.c",
        .reason = "a const object's value an implicit conversion changes (-Wconstant-conversion)",
        .loud = true,
    },
    {
        .name = "a const object folded in an addition a conversion narrows: clang folds its initializer (#4584)",
        .source_path = "tests/tape/warnings/const-fold-add.c",
        .reason = "a value made from a const object's read an implicit conversion narrows, whose value clang may fold (-Wconstant-conversion)",
        .loud = true,
    },
    {
        .name = "a const object folded in a multiplication a conversion narrows: clang folds its initializer (#4584)",
        .source_path = "tests/tape/warnings/const-fold-mul.c",
        .reason = "a value made from a const object's read an implicit conversion narrows, whose value clang may fold (-Wconstant-conversion)",
        .loud = true,
    },
    {
        .name = "a const object negated a conversion narrows: clang folds its initializer (#4584)",
        .source_path = "tests/tape/warnings/const-fold-neg.c",
        .reason = "a value made from a const object's read an implicit conversion narrows, whose value clang may fold (-Wconstant-conversion)",
        .loud = true,
    },
    {
        .name = "a const object added to a cast 0 a conversion narrows: clang folds its initializer (#4584)",
        .source_path = "tests/tape/warnings/const-fold-cast-add.c",
        .reason = "a value made from a const object's read an implicit conversion narrows, whose value clang may fold (-Wconstant-conversion)",
        .loud = true,
    },
    {
        .name = "a const object a bit-field assignment truncates: clang folds its initializer (#4584)",
        .source_path = "tests/tape/warnings/const-fold-bitfield.c",
        .reason = "a value made from a const object's read a bit-field doesn't hold (-Wbitfield-constant-conversion)",
        .loud = true,
    },
    {
        .name = "a const object in a conditional's arm a conversion changes: clang folds its initializer (#4584)",
        .source_path = "tests/tape/warnings/const-fold-conditional.c",
        .reason = "a conditional's constant arm an implicit conversion changes (-Wconstant-conversion)",
        .loud = true,
    },
    {
        .name = "a vector element through a const pointer a conversion narrows: clang folds its initializer (#4584)",
        .source_path = "tests/tape/warnings/const-fold-vec-ptr.c",
        .reason = "a value made from a const object's read an implicit conversion narrows, whose value clang may fold (-Wconstant-conversion)",
        .loud = true,
    },
    {
        .name = "a pointer moved forward past its last possible element (-Warray-bounds, #4526)",
        .source_path = "tests/tape/warnings/pointer-step-add.c",
        .reason = "a pointer's constant step past its last possible element (-Warray-bounds)",
        .loud = true,
    },
    {
        .name = "a pointer moved forward, the constant first past its last possible element (-Warray-bounds, #4526)",
        .source_path = "tests/tape/warnings/pointer-step-reversed.c",
        .reason = "a pointer's constant step past its last possible element (-Warray-bounds)",
        .loud = true,
    },
    {
        .name = "a pointer moved back by a negative constant past its last possible element (-Warray-bounds, #4526)",
        .source_path = "tests/tape/warnings/pointer-step-back.c",
        .reason = "a pointer's constant step past its last possible element (-Warray-bounds)",
        .loud = true,
    },
    {
        .name = "a pointer moved forward by += past its last possible element (-Warray-bounds, #4526)",
        .source_path = "tests/tape/warnings/pointer-step-compound.c",
        .reason = "a pointer's constant step past its last possible element (-Warray-bounds)",
        .loud = true,
    },
    {
        .name = "a pointer moved back by a negative constant by -= past its last possible element (-Warray-bounds, #4526)",
        .source_path = "tests/tape/warnings/pointer-step-compound-back.c",
        .reason = "a pointer's constant step past its last possible element (-Warray-bounds)",
        .loud = true,
    },
    {
        .name = "a conditional of a pointer and a nonzero constant (#4333)",
        .source_path = "tests/tape/warnings/conditional-constant.c",
        .reason = "a conditional of a pointer and an integer that isn't a null pointer constant (-Wconditional-type-mismatch)",
        .loud = true,
    },
    {
        .name = "a conditional of a pointer and an int variable (#4333)",
        .source_path = "tests/tape/warnings/conditional-variable.c",
        .reason = "a conditional of a pointer and an integer that isn't a null pointer constant (-Wconditional-type-mismatch)",
        .loud = true,
    },
    {
        .name = "a conditional of an integer constant and a pointer (#4333)",
        .source_path = "tests/tape/warnings/conditional-integer-first.c",
        .reason = "a conditional of a pointer and an integer that isn't a null pointer constant (-Wconditional-type-mismatch)",
        .loud = true,
    },
    {
        .name = "a constant-true conditional of a pointer and a nonzero constant (#4333)",
        .source_path = "tests/tape/warnings/conditional-constant-true.c",
        .reason = "a conditional of a pointer and an integer that isn't a null pointer constant (-Wconditional-type-mismatch)",
        .loud = true,
    },
    {
        .name = "a constant-false conditional of an int variable and a pointer (#4333)",
        .source_path = "tests/tape/warnings/conditional-constant-false.c",
        .reason = "a conditional of a pointer and an integer that isn't a null pointer constant (-Wconditional-type-mismatch)",
        .loud = true,
    },
    {
        .name = "an extern object with an initializer (#4333)",
        .source_path = "tests/tape/warnings/extern-initializer.c",
        .reason = "an extern object with an initializer (-Wextern-initializer)",
        .loud = true,
    },
    {
        .name = "an int cast to a pointer (#4333)",
        .source_path = "tests/tape/warnings/int-to-pointer-int.c",
        .reason = "an integer cast to a pointer wider than it (-Wint-to-pointer-cast)",
        .loud = true,
    },
    {
        .name = "a char cast to a pointer (#4333)",
        .source_path = "tests/tape/warnings/int-to-pointer-char.c",
        .reason = "an integer cast to a pointer wider than it (-Wint-to-pointer-cast)",
        .loud = true,
    },
    {
        .name = "a short cast to a pointer (#4333)",
        .source_path = "tests/tape/warnings/int-to-pointer-short.c",
        .reason = "an integer cast to a pointer wider than it (-Wint-to-pointer-cast)",
        .loud = true,
    },
    {
        .name = "an unsigned cast to a pointer (#4333)",
        .source_path = "tests/tape/warnings/int-to-pointer-unsigned.c",
        .reason = "an integer cast to a pointer wider than it (-Wint-to-pointer-cast)",
        .loud = true,
    },
    {
        .name = "an int constant's negation that overflows (#4333)",
        .source_path = "tests/tape/warnings/negate-int.c",
        .reason = "a constant's negation that overflows (-Winteger-overflow)",
        .loud = true,
    },
    {
        .name = "a long long constant's negation that overflows (#4333)",
        .source_path = "tests/tape/warnings/negate-long-long.c",
        .reason = "a constant's negation that overflows (-Winteger-overflow)",
        .loud = true,
    },
    {
        .name = "an initializer's constant negation that overflows (#4333)",
        .source_path = "tests/tape/warnings/negate-initializer.c",
        .reason = "a constant's negation that overflows (-Winteger-overflow)",
        .loud = true,
    },
    {
        .name = "sizeof of an array + 0 (#4333)",
        .source_path = "tests/tape/warnings/sizeof-array-decay.c",
        .reason = "an array + or - made a pointer, as sizeof's operand (-Wsizeof-array-decay)",
        .loud = true,
    },
    {
        .name = "sizeof of 0 + an array (#4333)",
        .source_path = "tests/tape/warnings/sizeof-array-decay-right.c",
        .reason = "an array + or - made a pointer, as sizeof's operand (-Wsizeof-array-decay)",
        .loud = true,
    },
    {
        .name = "sizeof of an array + 1 in two more parentheses (#4604)",
        .source_path = "tests/tape/warnings/sizeof-array-decay-parens.c",
        .reason = "an array + or - made a pointer, as sizeof's operand (-Wsizeof-array-decay)",
        .loud = true,
    },
    {
        .name = "#pragma once in the main file (#4333)",
        .source_path = "tests/tape/warnings/pragma-once.c",
        .reason = "#pragma once in the main file (-Wpragma-once-outside-header)",
        .loud = true,
    },
    {
        .name = "floating constants past an integer bound are left to the full pipeline, not converted by the host (#4297)",
        .source_path = "tests/tape/float-range/out-of-range.c",
        .reason = "a floating constant out of an integer's range",
    },
    {
        .name = "an arithmetic operator's condition with a `!` on its right (-Wparentheses, -Wbitwise-conditional-parentheses, #4422)",
        .source_path = "tests/tape/conditional-precedence/arithmetic.c",
        .reason = "a conditional's condition whose operator's precedence clang questions",
        .loud = true,
    },
    {
        .name = "a bitwise operator's condition with a comparison on its right (-Wparentheses, -Wbitwise-conditional-parentheses, #4422)",
        .source_path = "tests/tape/conditional-precedence/bitwise.c",
        .reason = "a conditional's condition whose operator's precedence clang questions",
        .loud = true,
    },
    {
        .name = "a pointer difference's condition (-Wparentheses, -Wbitwise-conditional-parentheses, #4422)",
        .source_path = "tests/tape/conditional-precedence/pointer.c",
        .reason = "a conditional's condition whose operator's precedence clang questions",
        .loud = true,
    },
    {
        .name = "a shift's condition by a _Bool (-Wparentheses, -Wbitwise-conditional-parentheses, #4422)",
        .source_path = "tests/tape/conditional-precedence/boolean.c",
        .reason = "a conditional's condition whose operator's precedence clang questions",
        .loud = true,
    },
    {
        .name = "a constant conditional's condition with a `!` on its right (-Wparentheses, #4422)",
        .source_path = "tests/tape/conditional-precedence/constant.c",
        .reason = "a constant conditional's condition whose operator's precedence clang questions",
        .loud = true,
    },
    {
        .name = "evaluated preprocessor addition overflow (#4307)",
        .source_path = "tests/tape/preprocessor-overflow/add.c",
        .reason = "a directive's expression the front doesn't take",
        .loud = true,
    },
    {
        .name = "evaluated preprocessor subtraction overflow (#4307)",
        .source_path = "tests/tape/preprocessor-overflow/subtract.c",
        .reason = "a directive's expression the front doesn't take",
        .loud = true,
    },
    {
        .name = "evaluated preprocessor multiplication overflow (#4307)",
        .source_path = "tests/tape/preprocessor-overflow/multiply.c",
        .reason = "a directive's expression the front doesn't take",
        .loud = true,
    },
    {
        .name = "evaluated preprocessor negation overflow (#4307)",
        .source_path = "tests/tape/preprocessor-overflow/negate.c",
        .reason = "a directive's expression the front doesn't take",
        .loud = true,
    },
    {
        .name = "evaluated preprocessor signed left shift overflow (#4307)",
        .source_path = "tests/tape/preprocessor-overflow/shift-signed.c",
        .reason = "a directive's expression the front doesn't take",
        .loud = true,
    },
    {
        .name = "evaluated preprocessor unsigned left shift overflow (#4307)",
        .source_path = "tests/tape/preprocessor-overflow/shift-unsigned.c",
        .reason = "a directive's expression the front doesn't take",
        .loud = true,
    },
    {
        .name = "an atomic load from a packed member, including under -w (#4304)",
        .source_path = "tests/tape/atomic-alignment/load-packed.c",
        .reason = "an atomic object's alignment after a layout annotation",
        .loud_too = true,
    },
    {
        .name = "an atomic store to a packed member, including under -w (#4304)",
        .source_path = "tests/tape/atomic-alignment/store-packed.c",
        .reason = "an atomic object's alignment after a layout annotation",
        .loud_too = true,
    },
    {
        .name = "an atomic load from a nested packed record (#4304)",
        .source_path = "tests/tape/atomic-alignment/load-nested.c",
        .reason = "an atomic object's alignment after a layout annotation",
        .loud_too = true,
    },
    {
        .name = "a pointer's typedef aligned below its alignment, which the path has no view of (#4329)",
        .source_path = "tests/tape/aligned-typedef/pointer.c",
        .reason = "a typedef that lowers the alignment of a pointer, an enum or a type the path keeps no view of",
        .loud_too = true,
    },
    {
        .name = "an enum's typedef aligned below its alignment (#4329)",
        .source_path = "tests/tape/aligned-typedef/enum.c",
        .reason = "a typedef that lowers the alignment of a pointer, an enum or a type the path keeps no view of",
        .loud_too = true,
    },
    {
        .name = "a bit-field of an aligned typedef's type (#4329)",
        .source_path = "tests/tape/aligned-typedef/bitfield.c",
        .reason = "one of an aligned typedef's type",
        .loud_too = true,
    },
    {
        .name = "a typedef named again with another alignment (#4329)",
        .source_path = "tests/tape/aligned-typedef/again.c",
        .reason = "a typedef named again with another type",
        .loud_too = true,
    },
    {
        .name = "an atomic load from a packed array member (#4304)",
        .source_path = "tests/tape/atomic-alignment/load-array.c",
        .reason = "an atomic object's alignment after a layout annotation",
        .loud_too = true,
    },
    {
        .name = "an atomic load from an explicitly packed member (#4304)",
        .source_path = "tests/tape/atomic-alignment/load-member.c",
        .reason = "an atomic object's alignment after a layout annotation",
        .loud_too = true,
    },
    {
        .name = "an atomic store after pragma pack was restored (#4304)",
        .source_path = "tests/tape/atomic-alignment/store-pragma.c",
        .reason = "an atomic object's alignment after a layout annotation",
        .loud_too = true,
    },
    {
        .name = "an atomic store whose order is 5.0, which clang converts to seq_cst (#4295)",
        .source_path = "tests/tape/atomic-order/store-double-order.c",
        .reason = "an atomic store whose order isn't an int",
    },
    {
        .name = "an atomic store whose order is 0x100000005, which clang converts to seq_cst (#4295)",
        .source_path = "tests/tape/atomic-order/store-wide-order.c",
        .reason = "an atomic store whose order isn't an int",
    },
    {
        .name = "an atomic load after pragma pack inside a function (#4304)",
        .source_path = "tests/tape/atomic-alignment/load-pragma-local.c",
        .reason = "an atomic object's alignment after a layout annotation",
        .loud_too = true,
    },
    {
        .name = "an atomic load through a reduced-alignment typedef (#4304)",
        .source_path = "tests/tape/atomic-alignment/load-typedef.c",
        .reason = "an atomic object's alignment after a layout annotation",
        .loud_too = true,
    },
    {
        .name = "an atomic load through a block's reduced-alignment typedef (#4304)",
        .source_path = "tests/tape/atomic-alignment/load-block-typedef.c",
        .reason = "an atomic object's alignment after a layout annotation",
        .loud_too = true,
    },
    {
        .name = "an atomic store to a reduced-alignment declaration (#4304)",
        .source_path = "tests/tape/atomic-alignment/store-declaration.c",
        .reason = "an atomic object's alignment after a layout annotation",
        .loud_too = true,
    },
    {
        .name = "a later declaration cannot underalign an already emitted atomic (#4304)",
        .source_path = "tests/tape/atomic-alignment/load-late-declaration.c",
        .reason = "an atomic object's alignment after a layout annotation",
        .loud_too = true,
    },
    {
        .name = "a packed atomic exchange uses the same alignment boundary (#4304)",
        .source_path = "tests/tape/atomic-alignment/exchange-packed.c",
        .reason = "an atomic object's alignment after a layout annotation",
        .loud_too = true,
    },
    // clang's -Wmain warnings (#4383): each leaves with warnings on, and stays under -w, where the full pipeline is silent.
    {
        .name = "a variable named main with external linkage",
        .source_path = "tests/tape/library-redeclaration/main-object.c",
        .reason = "a variable named main with external linkage (-Wmain)",
        .loud = true,
    },
    {
        .name = "a static main (-Wmain)",
        .source_path = "tests/tape/library-redeclaration/main-static.c",
        .reason = "a static, variadic or one-parameter main (-Wmain)",
        .loud = true,
    },
    {
        .name = "a variadic main (-Wmain)",
        .source_path = "tests/tape/library-redeclaration/main-variadic.c",
        .reason = "a static, variadic or one-parameter main (-Wmain)",
        .loud = true,
    },
    {
        .name = "a main with one parameter (-Wmain)",
        .source_path = "tests/tape/library-redeclaration/main-one-param.c",
        .reason = "a static, variadic or one-parameter main (-Wmain)",
        .loud = true,
    },
    {
        .name = "an atomic fetch_and on a pointer object (#4377)",
        .source_path = "tests/tape/atomic-typing/fetch-and-pointer.c",
        .reason = "a bitwise one on a pointer",
        .loud_too = true,
    },
    {
        // (#4252: clang's min and max compare in the object's width, whose register the path doesn't extend.)
        .name = "an atomic fetch_min of a short object (#4252)",
        .source = "static short s = 5;\nlong run(long x)\n{\n    return __atomic_fetch_min(&s, (short)x, 0);\n}\n",
        .reason = "an atomic min or max of an object narrower than int",
    },
    {
        .name = "an atomic max_fetch of a pointer object (#4252)",
        .source = "static char* p;\nlong run(long x)\n{\n    return (long)__atomic_max_fetch(&p, (char*)x, 0);\n}\n",
        .reason = "an atomic builtin the path doesn't make",
    },
    {
        .name = "an atomic fetch_or on a pointer object (#4377)",
        .source_path = "tests/tape/atomic-typing/fetch-or-pointer.c",
        .reason = "a bitwise one on a pointer",
        .loud_too = true,
    },
    {
        .name = "an atomic fetch_add of a string literal to an int (#4377)",
        .source_path = "tests/tape/atomic-typing/fetch-add-string.c",
        .reason = "an atomic builtin the path doesn't make",
        .loud_too = true,
    },
    {
        .name = "an atomic exchange of an integer into a pointer object (#4377)",
        .source_path = "tests/tape/atomic-typing/exchange-integer-into-pointer.c",
        .reason = "an atomic builtin on an object the path doesn't make",
        .loud_too = true,
    },
    {
        .name = "an atomic exchange of a long pointer into a pointer object (#4377)",
        .source_path = "tests/tape/atomic-typing/exchange-long-pointer-into-pointer.c",
        .reason = "an atomic builtin on an object the path doesn't make",
        .loud_too = true,
    },
    {
        .name = "an atomic store of a null pointer into an int (#4377)",
        .source_path = "tests/tape/atomic-typing/store-pointer-into-integer.c",
        .reason = "an atomic store of a value that isn't an integer, or a pointer of another type",
        .loud_too = true,
    },
    {
        .name = "an atomic store of an integer into a pointer object (#4377)",
        .source_path = "tests/tape/atomic-typing/store-integer-into-pointer.c",
        .reason = "an atomic store of a value that isn't an integer, or a pointer of another type",
        .loud_too = true,
    },
    {
        .name = "an atomic fetch_add of an int through a wider pointer cast (#4377)",
        .source_path = "tests/tape/atomic-typing/fetch-add-cast-wider.c",
        .reason = "an atomic object's alignment after a layout annotation",
        .loud_too = true,
    },
    {
        .name = "a nonconstant comma operand in a file-scope initializer",
        .source_path = "tests/tape/constant-initializers/comma-object.c",
        .reason = "a comma operator in a constant initializer",
    },
    {
        .name = "a volatile comma operand in a file-scope initializer",
        .source_path = "tests/tape/constant-initializers/comma-volatile.c",
        .reason = "a comma operator in a constant initializer",
    },
    {
        .name = "a nonconstant comma operand in a static local initializer",
        .source_path = "tests/tape/constant-initializers/comma-static-local.c",
        .reason = "a comma operator in a constant initializer",
    },
    {
        .name = "a nonconstant nested comma in an aggregate initializer",
        .source_path = "tests/tape/constant-initializers/comma-aggregate.c",
        .reason = "a comma operator in a constant initializer",
    },
    {
        .name = "alloc_size naming a parameter past the function's (#4351)",
        .source_path = "tests/tape/attributes/alloc-size-bounds.c",
        .reason = "an attribute its declaration doesn't take",
        .loud_too = true,
    },
    {
        .name = "alloc_size naming a parameter that isn't an integer (#4351)",
        .source_path = "tests/tape/attributes/alloc-size-double.c",
        .reason = "an attribute its declaration doesn't take",
        .loud_too = true,
    },
    {
        .name = "alloc_size with three parameters (#4351)",
        .source_path = "tests/tape/attributes/alloc-size-arity.c",
        .reason = "an alloc_size, alloc_align or format_arg attribute's parameters clang refuses",
        .loud_too = true,
    },
    {
        .name = "alloc_align naming a parameter past the function's (#4351)",
        .source_path = "tests/tape/attributes/alloc-align-bounds.c",
        .reason = "an attribute its declaration doesn't take",
        .loud_too = true,
    },
    {
        .name = "format_arg naming a parameter that isn't a string (#4351)",
        .source_path = "tests/tape/attributes/format-arg-int.c",
        .reason = "an attribute its declaration doesn't take",
        .loud_too = true,
    },
    {
        .name = "hot and cold together (#4351)",
        .source_path = "tests/tape/attributes/hot-cold.c",
        .reason = "an attribute its declaration doesn't take",
        .loud_too = true,
    },
    {
        .name = "a typedef of int with a floating mode (#4351)",
        .source_path = "tests/tape/attributes/mode-double.c",
        .reason = "a mode attribute whose kind isn't its type's",
        .loud_too = true,
    },
    {
        .name = "a mode attribute on a struct (#4351)",
        .source_path = "tests/tape/attributes/mode-struct.c",
        .reason = "a record with a mode attribute or one only a declaration takes",
        .loud_too = true,
    },
    {
        .name = "an error attribute on a variable (#4351)",
        .source_path = "tests/tape/attributes/error-variable.c",
        .reason = "an attribute its declaration doesn't take",
        .loud_too = true,
    },
    {
        .name = "a warning attribute on a variable (#4351)",
        .source_path = "tests/tape/attributes/warning-variable.c",
        .reason = "an attribute its declaration doesn't take",
        .loud_too = true,
    },
    {
        .name = "a function declared with the error attribute, called (#4744)",
        .source_path = "tests/tape/attributes/error-function.c",
        .reason = "a function declared with the error or warning attribute",
        .loud_too = true,
    },
    {
        .name = "a function declared with the warning attribute, called (#4744)",
        .source_path = "tests/tape/attributes/warning-function.c",
        .reason = "a function declared with the error or warning attribute",
        .loud_too = true,
    },
    {
        .name = "a flatten attribute on a variable (#4351)",
        .source_path = "tests/tape/attributes/flatten-variable.c",
        .reason = "a flatten attribute on something that isn't a function",
        .loud_too = true,
    },
    {
        .name = "a function's alias of a variable (#4351)",
        .source_path = "tests/tape/attributes/alias-variable.c",
        .reason = "an alias of a function by an object, or of an object by a function",
        .loud_too = true,
    },
    {
        .name = "an unavailable variable, used (#4351)",
        .source_path = "tests/tape/attributes/unavailable-variable.c",
        .reason = "an attribute its declaration doesn't take",
        .loud_too = true,
    },
    {
        .name = "unused given an argument (#4351)",
        .source_path = "tests/tape/attributes/unused-arguments.c",
        .reason = "arguments to an attribute that takes none",
        .loud_too = true,
    },
    {
        .name = "a negative sentinel position (#4351)",
        .source_path = "tests/tape/attributes/sentinel-negative.c",
        .reason = "a sentinel attribute's arguments clang refuses",
        .loud_too = true,
    },
    {
        // (Main already left for it, under -w too: the address's shape, which tape_cc_to_flags asks.)
        .name = "a global's address as a logical operand (-Wpointer-bool-conversion, #4351)",
        .source_path = "tests/tape/attributes/address-truth.c",
        .reason = "a truth clang knows: an address",
        .loud = true,
    },
    {
        .name = "access, which clang doesn't know (-Wunknown-attributes, #4351)",
        .source_path = "tests/tape/attributes/access-unknown.c",
        .reason = "-Wunknown-attributes",
        .loud = true,
    },
    {
        .name = "optimize, which clang doesn't know (-Wunknown-attributes, #4351)",
        .source_path = "tests/tape/attributes/optimize-unknown.c",
        .reason = "-Wunknown-attributes",
        .loud = true,
    },
    {
        .name = "no_sanitize naming an unknown sanitizer, without -w (-Wunknown-sanitizers, #4351)",
        .source_path = "tests/tape/attributes/no-sanitize-unknown.c",
        .reason = "-Wunknown-sanitizers",
        .loud = true,
    },
    {
        .name = "a const function's call discarded, without -w (-Wunused-value, #4351)",
        .source_path = "tests/tape/attributes/const-discarded.c",
        .reason = "-Wunused-value",
        .loud = true,
    },
    {
        // (clang's -Wgcc-compat: the path leaves with -w too, for #4343's check of a format's indices, wider.)
        .name = "a format attribute's data arguments on a function that isn't variadic (#4351)",
        .source_path = "tests/tape/attributes/format-not-variadic.c",
        .reason = "a format attribute whose arguments the function's parameters don't have",
        .loud_too = true,
    },
    {
        .name = "a static member (#4343)",
        .source_path = "tests/tape/specifiers/member-static.c",
        .reason = "a member with a storage class or a function specifier",
        .loud_too = true,
    },
    {
        .name = "an extern member (#4343)",
        .source_path = "tests/tape/specifiers/member-extern.c",
        .reason = "a member with a storage class or a function specifier",
        .loud_too = true,
    },
    {
        .name = "a register member (#4343)",
        .source_path = "tests/tape/specifiers/member-register.c",
        .reason = "a member with a storage class or a function specifier",
        .loud_too = true,
    },
    {
        .name = "a typedef among a record's members (#4343)",
        .source_path = "tests/tape/specifiers/member-typedef.c",
        .reason = "a member with a storage class or a function specifier",
        .loud_too = true,
    },
    {
        .name = "a _Thread_local member (#4343)",
        .source_path = "tests/tape/specifiers/member-thread.c",
        .reason = "a member with a storage class or a function specifier",
        .loud_too = true,
    },
    {
        .name = "an inline member (#4343)",
        .source_path = "tests/tape/specifiers/member-inline.c",
        .reason = "a member with a storage class or a function specifier",
        .loud_too = true,
    },
    {
        .name = "parameters without a comma between them (#4707)",
        .source_path = "tests/tape/list-separators/parameters-without-comma.c",
        .reason = "a parameter list's ... that isn't its last, or parameters without a comma between them",
        .loud_too = true,
    },
    {
        .name = "pointer parameters without a comma between them (#4707)",
        .source_path = "tests/tape/list-separators/parameter-pointers-without-comma.c",
        .reason = "a parameter list's ... that isn't its last, or parameters without a comma between them",
        .loud_too = true,
    },
    {
        .name = "a function pointer's parameters without a comma between them (#4707)",
        .source_path = "tests/tape/list-separators/function-pointer-parameters-without-comma.c",
        .reason = "a parameter list's ... that isn't its last, or parameters without a comma between them",
        .loud_too = true,
    },
    {
        .name = "a parameter after the list's ... (#4707)",
        .source_path = "tests/tape/list-separators/ellipsis-not-last.c",
        .reason = "a parameter list's ... that isn't its last, or parameters without a comma between them",
        .loud_too = true,
    },
    {
        .name = "a parameter after ... without a comma (#4707)",
        .source_path = "tests/tape/list-separators/ellipsis-then-parameter.c",
        .reason = "a parameter list's ... that isn't its last, or parameters without a comma between them",
        .loud_too = true,
    },
    {
        .name = "static without an array size (#4707)",
        .source_path = "tests/tape/list-separators/static-without-size.c",
        .reason = "static in an array's brackets twice, or without a size",
        .loud_too = true,
    },
    {
        .name = "static twice in a parameter's brackets (#4707)",
        .source_path = "tests/tape/list-separators/static-twice.c",
        .reason = "static in an array's brackets twice, or without a size",
        .loud_too = true,
    },
    {
        .name = "static with [*] (#4707)",
        .source_path = "tests/tape/list-separators/static-star.c",
        .reason = "static in an array's brackets twice, or without a size",
        .loud_too = true,
    },
    {
        .name = "a member declarator list's trailing comma (#4708)",
        .source_path = "tests/tape/list-separators/member-trailing-comma.c",
        .reason = "a member declarator without a name",
        .loud_too = true,
    },
    {
        .name = "an empty member declarator between two (#4708)",
        .source_path = "tests/tape/list-separators/member-empty-declarator.c",
        .reason = "a member declarator without a name",
        .loud_too = true,
    },
    {
        .name = "a member declarator list's leading comma (#4708)",
        .source_path = "tests/tape/list-separators/member-leading-comma.c",
        .reason = "a member declarator without a name",
        .loud_too = true,
    },
    {
        .name = "an abstract pointer member (#4708)",
        .source_path = "tests/tape/list-separators/member-abstract-pointer.c",
        .reason = "a member declarator without a name",
        .loud_too = true,
    },
    {
        .name = "an abstract array member (#4708)",
        .source_path = "tests/tape/list-separators/member-abstract-array.c",
        .reason = "a member declarator without a name",
        .loud_too = true,
    },
    {
        .name = "an untagged record's member then a comma (#4708)",
        .source_path = "tests/tape/list-separators/member-record-comma.c",
        .reason = "a member declarator without a name",
        .loud_too = true,
    },
    {
        .name = "a member with qualifiers alone, implicit int (#4708)",
        .source_path = "tests/tape/list-separators/member-implicit-int.c",
        .reason = "declaration specifiers repeated, that don't combine, or without a type",
        .loud_too = true,
    },
    {
        .name = "an unnamed bit-field with qualifiers alone (#4708)",
        .source_path = "tests/tape/list-separators/member-implicit-int-bitfield.c",
        .reason = "declaration specifiers repeated, that don't combine, or without a type",
        .loud_too = true,
    },
    {
        .name = "initializer elements without a comma between them (#4709)",
        .source_path = "tests/tape/list-separators/initializer-without-comma.c",
        .reason = "an initializer list's elements without a comma between them, or an empty element",
        .loud_too = true,
    },
    {
        .name = "an empty initializer element (#4709)",
        .source_path = "tests/tape/list-separators/initializer-empty-element.c",
        .reason = "an initializer list's elements without a comma between them, or an empty element",
        .loud_too = true,
    },
    {
        .name = "an initializer list's leading comma (#4709)",
        .source_path = "tests/tape/list-separators/initializer-leading-comma.c",
        .reason = "an initializer list's elements without a comma between them, or an empty element",
        .loud_too = true,
    },
    {
        .name = "braced initializer lists without a comma between them (#4709)",
        .source_path = "tests/tape/list-separators/initializer-lists-without-comma.c",
        .reason = "an initializer list's elements without a comma between them, or an empty element",
        .loud_too = true,
    },
    {
        .name = "an automatic array's empty initializer element (#4709)",
        .source_path = "tests/tape/list-separators/initializer-local-empty-element.c",
        .reason = "an initializer list's elements without a comma between them, or an empty element",
        .loud_too = true,
    },
    {
        .name = "a compound literal's empty element (#4709)",
        .source_path = "tests/tape/list-separators/compound-empty-element.c",
        .reason = "an initializer list's elements without a comma between them, or an empty element",
        .loud_too = true,
    },
    {
        .name = "attributes without a comma between them (#4709)",
        .source_path = "tests/tape/list-separators/attributes-without-comma.c",
        .reason = "attributes without a comma between them",
        .loud_too = true,
    },
    {
        .name = "a _Generic association without a type (#4709)",
        .source_path = "tests/tape/list-separators/generic-without-type.c",
        .reason = "a type name without a specifier",
        .loud_too = true,
    },
    {
        .name = "a static assertion's comma without a message (#4709)",
        .source_path = "tests/tape/list-separators/static-assert-empty-message.c",
        .reason = "a static assertion's comma without a message",
        .loud_too = true,
    },
    {
        .name = "a _Noreturn member (#4343)",
        .source_path = "tests/tape/specifiers/member-noreturn.c",
        .reason = "a member with a storage class or a function specifier",
        .loud_too = true,
    },
    {
        .name = "an auto _Thread_local object (#4343)",
        .source_path = "tests/tape/specifiers/thread-auto.c",
        .reason = "a thread-local declaration the path doesn't make",
        .loud_too = true,
    },
    {
        .name = "a register _Thread_local object (#4343)",
        .source_path = "tests/tape/specifiers/thread-register.c",
        .reason = "a thread-local declaration the path doesn't make",
        .loud_too = true,
    },
    {
        .name = "a _Thread_local parameter (#4343)",
        .source_path = "tests/tape/specifiers/parameter-thread.c",
        .reason = "a parameter with a storage class other than register, _Thread_local or inline",
        .loud_too = true,
    },
    {
        .name = "an inline parameter (#4343)",
        .source_path = "tests/tape/specifiers/parameter-inline.c",
        .reason = "a parameter with a storage class other than register, _Thread_local or inline",
        .loud_too = true,
    },
    {
        .name = "an _Alignas of an incomplete record (#4343)",
        .source_path = "tests/tape/specifiers/alignas-incomplete.c",
        .reason = "an _Alignas of an incomplete type",
        .loud_too = true,
    },
    {
        .name = "an _Alignas of void (#4343)",
        .source_path = "tests/tape/specifiers/alignas-void.c",
        .reason = "an _Alignas of an incomplete type",
        .loud_too = true,
    },
    {
        .name = "an _Atomic(void) (#4343)",
        .source_path = "tests/tape/specifiers/atomic-void.c",
        .reason = "an _Atomic of a type it doesn't apply to",
        .loud_too = true,
    },
    {
        .name = "an _Atomic void (#4343)",
        .source_path = "tests/tape/specifiers/atomic-void-qualifier.c",
        .reason = "an _Atomic of a type it doesn't apply to",
        .loud_too = true,
    },
    {
        .name = "an _Atomic of a const type (#4343)",
        .source_path = "tests/tape/specifiers/atomic-const.c",
        .reason = "an _Atomic of a type it doesn't apply to",
        .loud_too = true,
    },
    {
        .name = "an _Atomic of a volatile type (#4343)",
        .source_path = "tests/tape/specifiers/atomic-volatile.c",
        .reason = "an _Atomic of a type it doesn't apply to",
        .loud_too = true,
    },
    {
        .name = "an _Atomic of a function type (#4343)",
        .source_path = "tests/tape/specifiers/atomic-function.c",
        .reason = "an _Atomic of a type it doesn't apply to",
        .loud_too = true,
    },
    {
        .name = "an _Atomic of an incomplete record (#4343)",
        .source_path = "tests/tape/specifiers/atomic-incomplete.c",
        .reason = "an _Atomic of a type it doesn't apply to",
        .loud_too = true,
    },
    {
        .name = "an _Atomic of an array type (#4343)",
        .source_path = "tests/tape/specifiers/atomic-array.c",
        .reason = "an _Atomic of a type it doesn't apply to",
        .loud_too = true,
    },
    {
        .name = "a subscript of a pointer to a function (#4343)",
        .source_path = "tests/tape/specifiers/subscript-function.c",
        .reason = "a subscript of a pointer to an incomplete type or a function",
        .loud_too = true,
    },
    {
        .name = "a function with a char parameter for a pointer to one without a prototype (#4343)",
        .source_path = "tests/tape/specifiers/unprototyped-promotion.c",
        .reason = "a pointer's conversion between types that aren't compatible",
        .loud_too = true,
    },
    {
        .name = "a format attribute's string index past the parameters (#4343)",
        .source_path = "tests/tape/specifiers/format-bounds.c",
        .reason = "a format attribute whose arguments the function's parameters don't have",
        .loud_too = true,
    },
    {
        .name = "a format attribute's string index at a parameter that isn't a string (#4343)",
        .source_path = "tests/tape/specifiers/format-string.c",
        .reason = "a format attribute whose arguments the function's parameters don't have",
        .loud_too = true,
    },
    {
        .name = "a packed attribute with an argument (#4343)",
        .source_path = "tests/tape/specifiers/packed-arguments.c",
        .reason = "a packed attribute with arguments",
        .loud_too = true,
    },
    {
        .name = "a quiet comparison builtin of an int leaves (#4253)",
        .source_path = "tests/tape/machine-builtins/compare-int.c",
        .reason = "a quiet comparison builtin of something but two floats or doubles",
        .loud_too = true,
    },
    {
        .name = "__builtin_frame_address of a variable level leaves (#4253)",
        .source_path = "tests/tape/machine-builtins/frame-variable.c",
        .reason = "a machine builtin's arguments the path doesn't take",
        .loud_too = true,
    },
    {
        .name = "__builtin_frame_address of a caller's frame leaves (#4253)",
        .source_path = "tests/tape/machine-builtins/frame-caller.c",
        .reason = "a machine builtin's arguments the path doesn't take",
        .loud_too = true,
    },
    {
        .name = "a quiet comparison builtin's unused value is -Wunused-value (#4253)",
        .source_path = "tests/tape/machine-builtins/compare-unused.c",
        .reason = "a statement's value without an effect",
        .loud = true,
    },
    {
        .name = "memcpy of four bytes into a two-byte array leaves (#4293)",
        .source_path = "tests/tape/fortify/memcpy.c",
        .reason = "a memory or string function's length past its destination's object",
        .loud = true,
    },
    {
        .name = "memmove of four bytes into a two-byte array leaves (#4293)",
        .source_path = "tests/tape/fortify/memmove.c",
        .reason = "a memory or string function's length past its destination's object",
        .loud = true,
    },
    {
        .name = "memset of four bytes into a two-byte array leaves (#4293)",
        .source_path = "tests/tape/fortify/memset.c",
        .reason = "a memory or string function's length past its destination's object",
        .loud = true,
    },
    {
        .name = "strcpy of a four-byte literal into a two-byte array leaves (#4293)",
        .source_path = "tests/tape/fortify/strcpy.c",
        .reason = "a memory or string function's length past its destination's object",
        .loud = true,
    },
    {
        .name = "strncpy of four bytes into a two-byte array leaves (#4293)",
        .source_path = "tests/tape/fortify/strncpy.c",
        .reason = "a memory or string function's length past its destination's object",
        .loud = true,
    },
    {
        .name = "strcat of a four-byte literal onto a two-byte array leaves (#4293)",
        .source_path = "tests/tape/fortify/strcat.c",
        .reason = "a memory or string function's length past its destination's object",
        .loud = true,
    },
    {
        .name = "memcpy of four bytes at an offset into a four-byte array leaves (#4293)",
        .source_path = "tests/tape/fortify/offset.c",
        .reason = "a memory or string function's length past its destination's object",
        .loud = true,
    },
    {
        .name = "a memset past a member array leaves (#4293)",
        .source_path = "tests/tape/fortify/member-overrun.c",
        .reason = "a memory or string function's length past its destination's object",
        .loud = true,
    },
    {
        .name = "a memset past a global array leaves (#4293)",
        .source_path = "tests/tape/fortify/global-overrun.c",
        .reason = "a memory or string function's length past its destination's object",
        .loud = true,
    },
    {
        .name = "a memset one byte past a struct leaves (#4293)",
        .source_path = "tests/tape/fortify/struct-overrun.c",
        .reason = "a memory or string function's length past its destination's object",
        .loud = true,
    },
    {
        .name = "a strcpy of a five-byte literal into a four-byte array leaves (#4293)",
        .source_path = "tests/tape/fortify/strcpy-literal.c",
        .reason = "a memory or string function's length past its destination's object",
        .loud = true,
    },
    {
        .name = "a strcat of a five-byte literal onto a two-byte array leaves (#4293)",
        .source_path = "tests/tape/fortify/strcat-overrun.c",
        .reason = "a memory or string function's length past its destination's object",
        .loud = true,
    },
    {
        .name = "a memset of five bytes from one past a local array whose neighbour starts there leaves (#4507)",
        .source_path = "tests/tape/fortify/adjacent-one-past.c",
        .reason = "a memory or string function's length past its destination's object",
        .loud = true,
    },
    {
        .name = "a memset from one past a global array reached through its register address leaves (#4507)",
        .source_path = "tests/tape/fortify/global-step-past.c",
        .reason = "a memory or string function's length past its destination's object",
        .loud = true,
    },
    {
        .name = "a memset from past the end of a global array reached through its register address leaves (#4507)",
        .source_path = "tests/tape/fortify/global-step-beyond.c",
        .reason = "a memory or string function's length past its destination's object",
        .loud = true,
    },
    {
        .name = "a memset from before a global array reached through its register address leaves (#4507)",
        .source_path = "tests/tape/fortify/global-step-before.c",
        .reason = "a memory or string function's length past its destination's object",
        .loud = true,
    },
    {
        .name = "a memset from before a static array leaves (#4507)",
        .source_path = "tests/tape/fortify/static-step-before.c",
        .reason = "a memory or string function's length past its destination's object",
        .loud = true,
    },
    {
        .name = "a strcpy of a literal longer than what a step leaves of a global array leaves (#4507)",
        .source_path = "tests/tape/fortify/global-step-overrun.c",
        .reason = "a memory or string function's length past its destination's object",
        .loud = true,
    },
    {
        .name = "a memset of one byte from one past an array leaves (#4293)",
        .source_path = "tests/tape/fortify/one-past-alone.c",
        .reason = "a memory or string function's length past its destination's object",
        .loud = true,
    },
    {
        .name = "a memset of five bytes into an over-aligned four-byte array leaves (#4293)",
        .source_path = "tests/tape/fortify/over-aligned-memset.c",
        .reason = "a memory or string function's length past its destination's object",
        .loud = true,
    },
    {
        .name = "a strcpy of a seven-byte literal into an over-aligned four-byte array leaves (#4293)",
        .source_path = "tests/tape/fortify/over-aligned-strcpy.c",
        .reason = "a memory or string function's length past its destination's object",
        .loud = true,
    },
    {
        .name = "_Alignas on a bit-field (#4332)",
        .source_path = "tests/tape/invalid-units/alignas-bitfield.c",
        .reason = "_Alignas on a bit-field",
        .loud_too = true,
    },
    {
        .name = "_Alignas on a function parameter (#4332)",
        .source_path = "tests/tape/invalid-units/alignas-parameter.c",
        .reason = "_Alignas on a function parameter",
        .loud_too = true,
    },
    {
        .name = "_Alignas on a register object (#4332)",
        .source_path = "tests/tape/invalid-units/alignas-register.c",
        .reason = "_Alignas on a register object",
        .loud_too = true,
    },
    {
        // #4749: the checker's _Alignas consistency rules are the full pipeline's; the path leaves a redeclared
        // object whose declarations write _Alignas, consistent or not (as alignof-declared.c's requirements,
        // #4252's bootstrap unit, whose slots the path would write on their attributes alone).
        .name = "a redeclared object whose declarations write _Alignas, consistent ones included (#4749)",
        .source_path = "tests/tape/selfhost/alignof-declared.c",
        .reason = "a redeclared object whose declarations write _Alignas",
        .loud_too = true,
    },
    {
        .name = "an asm label on a function definition (#4744)",
        .source_path = "tests/tape/invalid-units/asm-definition.c",
        .reason = "an asm label on a function definition",
        .loud_too = true,
    },
    {
        .name = "an asm label after an object declarator's attribute (#4744)",
        .source_path = "tests/tape/invalid-units/asm-after-attribute.c",
        .reason = "expected ; after a declaration",
        .loud_too = true,
    },
    {
        .name = "a second asm label (#4744)",
        .source_path = "tests/tape/invalid-units/asm-twice.c",
        .reason = "expected ; after a declaration",
        .loud_too = true,
    },
    {
        .name = "nullability on a non-pointer parameter (#4744)",
        .source_path = "tests/tape/invalid-units/nullability-parameter.c",
        .reason = "a parameter without a type",
        .loud_too = true,
    },
    {
        .name = "C23 constexpr on a function parameter (#4744)",
        .source_path = "tests/tape/invalid-units/constexpr-parameter.c",
        .reason = "a parameter without a type",
        .loud_too = true,
        .c23 = true,
    },
    {
        .name = "a _Bool bit-field wider than one bit (#4332)",
        .source_path = "tests/tape/invalid-units/bool-width.c",
        .reason = "a bit-field the path doesn't lay out",
        .loud_too = true,
    },
    {
        .name = "a _Bool typedef's bit-field wider than one bit (#4332, #4343)",
        .source_path = "tests/tape/invalid-units/bool-width-typedef.c",
        .reason = "a bit-field the path doesn't lay out",
        .loud_too = true,
    },
    // #4252: enumerators past INT64_MAX make an unsigned long enum; one counted past the largest integer or a negative
    // one with them is clang's -Wenum-too-large.
    {
        .name = "an enumerator counted on from INT64_MAX (#4252)",
        .source = "enum E\n{\n    A = 0x7fffffffffffffff,\n    B,\n};\nlong run(long x)\n{\n    return x + (B > 0);\n}\n",
        .reason = "an enumerator past INT64_MAX",
    },
    {
        .name = "an enumerator counted on from UINT64_MAX (#4252)",
        .source = "enum E\n{\n    A = 0xffffffffffffffffull,\n    B,\n};\nlong run(long x)\n{\n    return x + (B > 0);\n}\n",
        .reason = "an enumerator past INT64_MAX",
    },
    {
        .name = "an enumerator past INT64_MAX with a negative one (#4252)",
        .source = "enum E\n{\n    A = (unsigned long)-2,\n    B = -1,\n};\nlong run(long x)\n{\n    return x + (long)sizeof(A);\n}\n",
        .reason = "an enum with an enumerator past INT64_MAX and a negative one",
    },
    {
        .name = "an enum without an enumerator (#4332)",
        .source_path = "tests/tape/invalid-units/empty-enum.c",
        .reason = "an enum without an enumerator",
        .loud_too = true,
    },
    {
        .name = "a declaration as an else's body (#4710)",
        .source_path = "tests/tape/block-redeclarations/declaration-as-else-body.c",
        .reason = "a declaration as an if's, an else's, a loop's or a switch's body",
        .loud_too = true,
    },
    {
        .name = "a declaration as an if's body (#4710)",
        .source_path = "tests/tape/block-redeclarations/declaration-as-if-body.c",
        .reason = "a declaration as an if's, an else's, a loop's or a switch's body",
        .loud_too = true,
    },
    {
        .name = "a declaration as a while's body (#4710)",
        .source_path = "tests/tape/block-redeclarations/declaration-as-loop-body.c",
        .reason = "a declaration as an if's, an else's, a loop's or a switch's body",
        .loud_too = true,
    },
    {
        .name = "a declaration as a switch's body (#4710)",
        .source_path = "tests/tape/block-redeclarations/declaration-as-switch-body.c",
        .reason = "a declaration as an if's, an else's, a loop's or a switch's body",
        .loud_too = true,
    },
    {
        .name = "a function definition after an object's declarator (#4710)",
        .source_path = "tests/tape/block-redeclarations/definition-after-comma.c",
        .reason = "a function definition after another declarator",
        .loud_too = true,
    },
    {
        .name = "a function definition after a pointer's declarator (#4710)",
        .source_path = "tests/tape/block-redeclarations/definition-after-pointer.c",
        .reason = "a function definition after another declarator",
        .loud_too = true,
    },
    {
        .name = "a block's enumerator declared again as an object (#4713)",
        .source_path = "tests/tape/block-redeclarations/enumerator-as-object.c",
        .reason = "a block's name declared again in its block (a redefinition, or as another kind of symbol)",
        .loud_too = true,
    },
    {
        .name = "one enumerator twice in a block's enum (#4713)",
        .source_path = "tests/tape/block-redeclarations/enumerator-twice.c",
        .reason = "an enumerator that redefines a name, or one with a mode or deprecated",
        .loud_too = true,
    },
    {
        .name = "a block's object's name declared again as a typedef (#4713)",
        .source_path = "tests/tape/block-redeclarations/object-as-typedef.c",
        .reason = "a block's name declared again in its block (a redefinition, or as another kind of symbol)",
        .loud_too = true,
    },
    {
        .name = "a parameter's name declared again as an enumerator (#4713)",
        .source_path = "tests/tape/block-redeclarations/parameter-as-enumerator.c",
        .reason = "an enumerator that redefines a name, or one with a mode or deprecated",
        .loud_too = true,
    },
    {
        .name = "a statement expression's object declared again in its scope (#4713)",
        .source_path = "tests/tape/block-redeclarations/statement-expression-object-again.c",
        .reason = "a block's name declared again in its block (a redefinition, or as another kind of symbol)",
        .loud_too = true,
    },
    {
        .name = "a block's static object declared again (#4713)",
        .source_path = "tests/tape/block-redeclarations/static-again.c",
        .reason = "a block's name declared again in its block (a redefinition, or as another kind of symbol)",
        .loud_too = true,
    },
    {
        .name = "struct S; in a block hides the outer struct S (#4713)",
        .source_path = "tests/tape/block-redeclarations/tag-declared-in-block.c",
        .reason = "a member the value's type doesn't have",
        .loud_too = true,
    },
    {
        .name = "a block's typedef again with another type (#4713)",
        .source_path = "tests/tape/block-redeclarations/typedef-again-other-type.c",
        .reason = "a typedef named again with another type",
        .loud_too = true,
    },
    {
        .name = "a block's typedef's name declared again as an object (#4713)",
        .source_path = "tests/tape/block-redeclarations/typedef-as-object.c",
        .reason = "a block's name declared again in its block (a redefinition, or as another kind of symbol)",
        .loud_too = true,
    },
    {
        .name = "a declaration by a typedef's name as a for's body (#4710)",
        .source_path = "tests/tape/block-redeclarations/typedef-name-as-for-body.c",
        .reason = "a declaration as an if's, an else's, a loop's or a switch's body",
        .loud_too = true,
    },
    {
        .name = "a variably modified typedef declared again in its block (#4713)",
        .source_path = "tests/tape/block-redeclarations/variable-typedef-again.c",
        .reason = "a block's name declared again in its block (a redefinition, or as another kind of symbol)",
        .loud_too = true,
    },
    {
        .name = "an enumerator's name declared again as an object (#4332)",
        .source_path = "tests/tape/invalid-units/enumerator-object.c",
        .reason = "another kind of symbol",
        .loud_too = true,
    },
    {
        .name = "an enumerator's name declared again as a typedef (#4332)",
        .source_path = "tests/tape/invalid-units/enumerator-typedef.c",
        .reason = "another kind of symbol",
        .loud_too = true,
    },
    {
        .name = "a typedef's name declared again as an object (#4332)",
        .source_path = "tests/tape/invalid-units/typedef-object.c",
        .reason = "another kind of symbol",
        .loud_too = true,
    },
    {
        .name = "an object's name declared again as a typedef (#4332)",
        .source_path = "tests/tape/invalid-units/object-typedef.c",
        .reason = "another kind of symbol",
        .loud_too = true,
    },
    {
        .name = "an enumerator's name declared again as a _Thread_local object (#4520)",
        .source_path = "tests/tape/invalid-units/enumerator-thread-object.c",
        .reason = "another kind of symbol",
        .loud_too = true,
    },
    {
        .name = "two record definitions run together (#4706)",
        .source_path = "tests/tape/specifier-sequences/two-records.c",
        .reason = "declaration specifiers repeated, that don't combine, or without a type",
        .loud_too = true,
    },
    {
        .name = "an enum's definition, then a record's (#4706)",
        .source_path = "tests/tape/specifier-sequences/enum-then-record.c",
        .reason = "declaration specifiers repeated, that don't combine, or without a type",
        .loud_too = true,
    },
    {
        .name = "a record's definition, then an enum's (#4706)",
        .source_path = "tests/tape/specifier-sequences/record-then-enum.c",
        .reason = "declaration specifiers repeated, that don't combine, or without a type",
        .loud_too = true,
    },
    {
        .name = "a typedef's name, then a record's definition (#4706)",
        .source_path = "tests/tape/specifier-sequences/typedef-then-record.c",
        .reason = "declaration specifiers repeated, that don't combine, or without a type",
        .loud_too = true,
    },
    {
        .name = "a record's tag named twice (#4706)",
        .source_path = "tests/tape/specifier-sequences/tag-named-twice.c",
        .reason = "declaration specifiers repeated, that don't combine, or without a type",
        .loud_too = true,
    },
    {
        .name = "two record definitions run together in a block (#4706)",
        .source_path = "tests/tape/specifier-sequences/block-two-records.c",
        .reason = "declaration specifiers repeated, that don't combine, or without a type",
        .loud_too = true,
    },
    {
        .name = "two record definitions run together in a member declaration (#4706)",
        .source_path = "tests/tape/specifier-sequences/member-two-records.c",
        .reason = "declaration specifiers repeated, that don't combine, or without a type",
        .loud_too = true,
    },
    {
        .name = "two tags run together in sizeof's type name (#4706)",
        .source_path = "tests/tape/specifier-sequences/sizeof-two-tags.c",
        .reason = "declaration specifiers repeated, that don't combine, or without a type",
        .loud_too = true,
    },
    {
        .name = "_Alignas between struct and its tag (#4711)",
        .source_path = "tests/tape/specifier-sequences/alignas-before-tag.c",
        .reason = "_Alignas between a record's keyword and its tag",
        .loud_too = true,
    },
    {
        .name = "_Alignas right after a record's body (#4711)",
        .source_path = "tests/tape/specifier-sequences/alignas-after-body.c",
        .reason = "_Alignas right after a record's body",
        .loud_too = true,
    },
    {
        .name = "_Atomic with empty parentheses (#4711)",
        .source_path = "tests/tape/specifier-sequences/atomic-empty-parens.c",
        .reason = "an _Atomic of a type it doesn't apply to, or one the path doesn't read",
        .loud_too = true,
    },
    {
        .name = "_Atomic(int) and void together (#4711)",
        .source_path = "tests/tape/specifier-sequences/atomic-name-void.c",
        .reason = "type specifiers that don't combine",
        .loud_too = true,
    },
    {
        .name = "a storage class in a _Generic association's type (#4711)",
        .source_path = "tests/tape/specifier-sequences/generic-static.c",
        .reason = "a storage class, a function specifier or _Alignas in a type name",
        .loud_too = true,
    },
    {
        .name = "a storage class in offsetof's type (#4711)",
        .source_path = "tests/tape/specifier-sequences/offsetof-extern.c",
        .reason = "a storage class, a function specifier or _Alignas in a type name",
        .loud_too = true,
    },
    {
        .name = "typedef in va_arg's type (#4711)",
        .source_path = "tests/tape/specifier-sequences/va-arg-typedef.c",
        .reason = "a storage class, a function specifier or _Alignas in a type name",
        .loud_too = true,
    },
    {
        .name = "_Complex void (#4711)",
        .source_path = "tests/tape/specifier-sequences/complex-void.c",
        .reason = "type specifiers that don't combine",
        .loud_too = true,
    },
    {
        .name = "const twice on one pointer (#4711)",
        .source_path = "tests/tape/specifier-sequences/pointer-const-twice.c",
        .reason = "a qualifier repeated in a declarator (-Wduplicate-decl-specifier)",
        .loud = true,
    },
    {
        .name = "const twice in a parameter's brackets (#4711)",
        .source_path = "tests/tape/specifier-sequences/bracket-const-twice.c",
        .reason = "a qualifier repeated in a declarator (-Wduplicate-decl-specifier)",
        .loud = true,
    },
    {
        .name = "_Thread_local on a tag's declaration alone (#4711)",
        .source_path = "tests/tape/specifier-sequences/thread-local-tag.c",
        .reason = "a thread-local declaration without declarators (-Wmissing-declarations)",
        .loud = true,
        .quiet_reason = "a thread-local declaration without declarators (-Wmissing-declarations)",
    },
    {
        .name = "_Atomic on a tag's declaration alone (#4711)",
        .source_path = "tests/tape/specifier-sequences/atomic-tag.c",
        .reason = "a declaration that declares nothing, or a tag's with a storage class or a qualifier",
        .loud = true,
        .quiet_reason = "a declaration that declares nothing, or a tag's with a storage class or a qualifier",
    },
    {
        .name = "a typedef's name declared again as a _Thread_local object (#4520)",
        .source_path = "tests/tape/invalid-units/typedef-thread-object.c",
        .reason = "another kind of symbol",
        .loud_too = true,
    },
    {
        .name = "a block's function declared static (#4332)",
        .source_path = "tests/tape/invalid-units/block-static-function.c",
        .reason = "static on a block's",
        .loud_too = true,
    },
    {
        .name = "an automatic object's flexible array member initialized (#4332)",
        .source_path = "tests/tape/invalid-units/flexible-initializer.c",
        .reason = "a flexible array member initialized",
        .loud_too = true,
    },
    {
        .name = "an automatic object's flexible array member initialized without its braces (#4332)",
        .source_path = "tests/tape/invalid-units/flexible-elided.c",
        .reason = "a flexible array member initialized",
        .loud_too = true,
    },
    {
        .name = "a compound literal's flexible array member initialized (#4332)",
        .source_path = "tests/tape/invalid-units/flexible-compound.c",
        .reason = "a flexible array member initialized",
        .loud_too = true,
    },
    {
        .name = "an automatic object's flexible array member initialized by a string (#4332)",
        .source_path = "tests/tape/invalid-units/flexible-string.c",
        .reason = "a flexible array member initialized",
        .loud_too = true,
    },
    {
        .name = "a static array element's flexible array member initialized (#4332)",
        .source_path = "tests/tape/invalid-units/flexible-nested-static.c",
        .reason = "a flexible array member initialized",
        .loud_too = true,
    },
    {
        .name = "a static object's nested flexible array member initialized by a string (#4519)",
        .source_path = "tests/tape/invalid-units/flexible-nested-string.c",
        .reason = "a flexible array member initialized",
        .loud_too = true,
    },
    {
        .name = "a static object's nested flexible array member initialized by a string in braces (#4519)",
        .source_path = "tests/tape/invalid-units/flexible-nested-braced-string.c",
        .reason = "a flexible array member initialized",
        .loud_too = true,
    },
    {
        .name = "a static array element's flexible array member initialized by a string (#4519)",
        .source_path = "tests/tape/invalid-units/flexible-element-string.c",
        .reason = "a flexible array member initialized",
        .loud_too = true,
    },
    {
        .name = "a mode attribute clang doesn't know (#4332)",
        .source_path = "tests/tape/invalid-units/unknown-mode.c",
        .reason = "an unknown machine mode",
        .loud_too = true,
    },
    {
        .name = "an asm clobber that names no register (#4332)",
        .source_path = "tests/tape/invalid-units/asm-clobber.c",
        .reason = "an asm clobber that names no register",
        .loud_too = true,
    },
    {
        .name = "an asm clobber that names no register, in a statement of a known shape (#4332)",
        .source_path = "tests/tape/invalid-units/asm-clobber-shape.c",
        .reason = "an asm clobber that names no register",
        .loud_too = true,
    },
    {
        .name = "__atomic_fetch_and on a pointer object (#4332)",
        .source_path = "tests/tape/invalid-units/atomic-pointer.c",
        .reason = "a bitwise one on a pointer",
        .loud_too = true,
    },
    {
        .name = "__atomic_or_fetch on a pointer object (#4332)",
        .source_path = "tests/tape/invalid-units/atomic-or-pointer.c",
        .reason = "a bitwise one on a pointer",
        .loud_too = true,
    },
    {
        .name = "__builtin_expect of a pointer (#4332)",
        .source_path = "tests/tape/invalid-units/expect-pointer.c",
        .reason = "__builtin_expect of a value that isn't arithmetic",
        .loud_too = true,
    },
    {
        .name = "__builtin_expect expecting a pointer (#4332)",
        .source_path = "tests/tape/invalid-units/expect-pointer-expected.c",
        .reason = "__builtin_expect of a value that isn't arithmetic",
        .loud_too = true,
    },
    {
        .name = "a pointer as __builtin_expect's value (#4379)",
        .source_path = "tests/tape/builtin-expect/pointer-value.c",
        .reason = "__builtin_expect of a value that isn't arithmetic",
        .loud_too = true,
    },
    {
        .name = "a pointer as __builtin_expect's expected value (#4379)",
        .source_path = "tests/tape/builtin-expect/pointer-expected.c",
        .reason = "__builtin_expect of a value that isn't arithmetic",
        .loud_too = true,
    },
    {
        .name = "a pointer in an if's __builtin_expect (#4379)",
        .source_path = "tests/tape/builtin-expect/pointer-condition.c",
        .reason = "__builtin_expect of a value that isn't arithmetic",
        .loud_too = true,
    },
    {
        .name = "an array as __builtin_expect's expected value (#4379)",
        .source_path = "tests/tape/builtin-expect/array-expected.c",
        .reason = "__builtin_expect of a value that isn't arithmetic",
        .loud_too = true,
    },
    {
        .name = "#undef defined (#4332)",
        .source_path = "tests/tape/invalid-units/undef-defined.c",
        .reason = "an #undef the front doesn't take",
        .loud_too = true,
    },
    {
        .name = "#pragma push_macro of an L string (#4332)",
        .source_path = "tests/tape/invalid-units/push-macro-wide.c",
        .reason = "a push_macro or pop_macro of a prefixed string",
        .loud_too = true,
    },
    {
        .name = "#pragma push_macro of a u8 string (#4332)",
        .source_path = "tests/tape/invalid-units/push-macro-utf8.c",
        .reason = "a push_macro or pop_macro of a prefixed string",
        .loud_too = true,
    },
    {
        .name = "#pragma push_macro of a u string (#4332)",
        .source_path = "tests/tape/invalid-units/push-macro-utf16.c",
        .reason = "a push_macro or pop_macro of a prefixed string",
        .loud_too = true,
    },
    {
        .name = "#pragma push_macro of a U string (#4332)",
        .source_path = "tests/tape/invalid-units/push-macro-utf32.c",
        .reason = "a push_macro or pop_macro of a prefixed string",
        .loud_too = true,
    },
    {
        .name = "a prefix ++'s value assigned (#4719)",
        .source_path = "tests/tape/invalid-units/increment-assigned.c",
        .reason = "an assignment to something that isn't an object",
        .loud_too = true,
    },
    {
        .name = "an assignment's value assigned (#4719)",
        .source_path = "tests/tape/invalid-units/assignment-assigned.c",
        .reason = "an assignment to something that isn't an object",
        .loud_too = true,
    },
    {
        .name = "a compound assignment's value's address (#4719)",
        .source_path = "tests/tape/invalid-units/compound-assignment-address.c",
        .reason = "the address of something that isn't an object",
        .loud_too = true,
    },
    {
        .name = "a statement expression's value assigned (#4719)",
        .source_path = "tests/tape/invalid-units/statement-expression-assigned.c",
        .reason = "an assignment to something that isn't an object",
        .loud_too = true,
    },
    {
        .name = "a static initializer's address of a prefix ++'s value (#4719)",
        .source_path = "tests/tape/invalid-units/increment-address-static.c",
        // (Its reason may be the address of a value that is no object's, or a ++ in a constant expression, #4714's.)
        .reason = NULL,
        .loud_too = true,
    },
    {
        .name = "va_arg's value assigned (#4719)",
        .source_path = "tests/tape/invalid-units/va-arg-assigned.c",
        .reason = "an assignment to something that isn't an object",
        .loud_too = true,
    },
    {
        .name = "va_arg of an incomplete type (#4719, #4720)",
        .source_path = "tests/tape/invalid-units/va-arg-incomplete.c",
        .reason = "va_arg of an incomplete type",
        .loud_too = true,
    },
    {
        .name = "a record as the operand 1 || doesn't evaluate (#4720)",
        .source_path = "tests/tape/invalid-units/logical-dead-record.c",
        .reason = "a logical operator on a value that isn't scalar",
        .loud_too = true,
    },
    {
        .name = "a void call as the operand 0 && doesn't evaluate (#4720)",
        .source_path = "tests/tape/invalid-units/logical-dead-void.c",
        .reason = "a logical operator on a value that isn't scalar",
        .loud_too = true,
    },
    {
        .name = "an object of an incomplete record type cast to void (#4720)",
        .source_path = "tests/tape/invalid-units/incomplete-discarded.c",
        .reason = "a value of an incomplete type",
        .loud_too = true,
    },
    {
        .name = "a record cast to another record type (#4720)",
        .source_path = "tests/tape/invalid-units/cast-record.c",
        .reason = "a cast between different record types",
        .loud_too = true,
    },
    {
        .name = "a record cast to an incomplete record type (#4720)",
        .source_path = "tests/tape/invalid-units/cast-incomplete-record.c",
        .reason = "a cast between different record types",
        .loud_too = true,
    },
    {
        .name = "a function pointer initializing a pointer to a noreturn function (#4720)",
        .source_path = "tests/tape/invalid-units/noreturn-pointer-initialized.c",
        .reason = "a function pointer's conversion to a pointer to a noreturn function",
        .loud_too = true,
    },
    {
        .name = "a function pointer passed as a pointer to a noreturn function (#4720)",
        .source_path = "tests/tape/invalid-units/noreturn-pointer-argument.c",
        .reason = "a function pointer's conversion to a pointer to a noreturn function",
        .loud_too = true,
    },
    {
        .name = "an element read through a pointer to a volatile vector, which the full pipeline refuses (#4722)",
        .source_path = "tests/tape/volatile-vectors/pointer-element.c",
        .reason = "an element access through a volatile vector",
        .loud_too = true,
    },
    {
        .name = "an element written in a volatile vector member, which the full pipeline refuses (#4722)",
        .source_path = "tests/tape/volatile-vectors/member-element.c",
        .reason = "an element access through a volatile vector",
        .loud_too = true,
    },
    {
        .name = "a negative selector other than -1, four-lane (#4298)",
        .source_path = "tests/tape/shufflevector/negative-selector.c",
        .reason = "__builtin_shufflevector with a selector that isn't an integer constant in range or -1",
        .loud_too = true,
    },
    {
        .name = "a pointer as an array's size (#4714)",
        .source_path = "tests/tape/invalid-units/pointer-array-size.c",
        .reason = "an expression that isn't an integer constant where one is needed",
        .loud_too = true,
    },
    {
        .name = "a pointer as an enumerator's value (#4714)",
        .source_path = "tests/tape/invalid-units/pointer-enumerator.c",
        .reason = "a cast to a type that isn't an integer's inside a type's constant",
        .loud_too = true,
    },
    {
        .name = "a pointer as a bit-field's width (#4714)",
        .source_path = "tests/tape/invalid-units/pointer-bit-field-width.c",
        .reason = "a cast to a type that isn't an integer's inside a type's constant",
        .loud_too = true,
    },
    {
        .name = "a pointer as an aligned attribute's argument (#4714)",
        .source_path = "tests/tape/invalid-units/pointer-aligned.c",
        .reason = "a cast to a type that isn't an integer's inside a type's constant",
        .loud_too = true,
    },
    {
        .name = "a pointer cast folded in an array's size, clang's -Wgnu-folding-constant (#4714)",
        .source_path = "tests/tape/invalid-units/pointer-folded-array-size.c",
        .reason = "an array's size that only folds to a constant (-Wgnu-folding-constant)",
        .loud = true,
    },
    {
        .name = "an assignment in a static initializer (#4714)",
        .source_path = "tests/tape/invalid-units/assignment-static-initializer.c",
        .reason = "an assignment, ++ or -- in a constant expression",
        .loud_too = true,
    },
    {
        .name = "a static local's initializer assigning itself (#4714)",
        .source_path = "tests/tape/invalid-units/assignment-self-initializer.c",
        .reason = "an assignment, ++ or -- in a constant expression",
        .loud_too = true,
    },
    {
        .name = "an assignment in a static assertion (#4714)",
        .source_path = "tests/tape/invalid-units/assignment-static-assertion.c",
        .reason = "an assignment, ++ or -- in a constant expression",
        .loud_too = true,
    },
    {
        .name = "an assignment in a case's value (#4714)",
        .source_path = "tests/tape/invalid-units/assignment-case.c",
        .reason = "an assignment, ++ or -- in a constant expression",
        .loud_too = true,
    },
    {
        .name = "an assignment in a file-scope array's size (#4714)",
        .source_path = "tests/tape/invalid-units/assignment-array-size.c",
        .reason = "an assignment, ++ or -- in a constant expression",
        .loud_too = true,
    },
    {
        .name = "a negative selector other than -1, four-lane (#4298)",
        .source_path = "tests/tape/shufflevector/negative-selector.c",
        .reason = "__builtin_shufflevector with a selector that isn't an integer constant in range or -1",
        .loud_too = true,
    },
    {
        .name = "a negative selector other than -1, generic (#4298)",
        .source_path = "tests/tape/shufflevector/negative-selector-generic.c",
        .reason = "__builtin_shufflevector with a selector that isn't an integer constant in range or -1",
        .loud_too = true,
    },
    {
        .name = "a floating selector, four-lane (#4298)",
        .source_path = "tests/tape/shufflevector/float-selector.c",
        .reason = "__builtin_shufflevector with a selector that isn't an integer constant in range or -1",
        .loud_too = true,
    },
    {
        .name = "a floating selector, generic (#4298)",
        .source_path = "tests/tape/shufflevector/float-selector-generic.c",
        .reason = "__builtin_shufflevector with a selector that isn't an integer constant in range or -1",
        .loud_too = true,
    },
    {
        .name = "a selector past the operands, four-lane (#4298)",
        .source_path = "tests/tape/shufflevector/out-of-range.c",
        .reason = "__builtin_shufflevector with a selector that isn't an integer constant in range or -1",
        .loud_too = true,
    },
    {
        .name = "a selector past the operands, generic (#4298)",
        .source_path = "tests/tape/shufflevector/out-of-range-generic.c",
        .reason = "__builtin_shufflevector with a selector that isn't an integer constant in range or -1",
        .loud_too = true,
    },
    {
        .name = "an unsigned selector whose bits are negative, generic (#4298)",
        .source_path = "tests/tape/shufflevector/unsigned-negative-generic.c",
        .reason = "__builtin_shufflevector with a selector that isn't an integer constant in range or -1",
        .loud_too = true,
    },
    {
        .name = "operands of a floating element type, four-lane (#4298)",
        .source_path = "tests/tape/shufflevector/element-mismatch.c",
        .reason = "__builtin_shufflevector of operands with different element types",
        .loud_too = true,
    },
    {
        .name = "operands of an unsigned element type, four-lane (#4298)",
        .source_path = "tests/tape/shufflevector/element-mismatch-signed.c",
        .reason = "__builtin_shufflevector of operands with different element types",
        .loud_too = true,
    },
    {
        .name = "operands of a double element type, generic (#4298)",
        .source_path = "tests/tape/shufflevector/element-mismatch-generic.c",
        .reason = "__builtin_shufflevector of operands with different element types",
        .loud_too = true,
    },
    {
        .name = "a syntax error",
        .source = "long run(long x)\n{\n    return x +;\n}\n",
    },
    {
        // (#3743: front_expand_fast takes an invocation whole in its first 64 raw kinds from masks, with as many
        // arguments as parameters; these are the engine's, which refuses them.)
        .name = "a simple invocation with an argument too few",
        .source = "#define TWO(a, b) ((a) + (b))\nlong run(long x)\n{\n    return TWO(x);\n}\n",
        .reason = "a macro's invocation with the wrong number of arguments",
    },
    {
        .name = "a simple invocation with an argument too many",
        .source = "#define TWO(a, b) ((a) + (b))\nlong run(long x)\n{\n    return TWO(x, 1, 2);\n}\n",
        .reason = "a macro's invocation with the wrong number of arguments",
    },
    {
        .name = "an int constant an unsigned bit-field doesn't hold, a table's entry of one token (-Wbitfield-constant-conversion)",
        .source = "struct S { unsigned a : 3; unsigned b : 5; };\nstatic const struct S s = { 7, 32 };\nlong run(long x)\n{\n    return x + s.a + s.b;\n}\n",
        .loud = true,
    },
    {
        .name = "a suffixed constant a bit-field doesn't hold, a table's entry of one token (-Wbitfield-constant-conversion)",
        .source = "struct S { unsigned a : 3; };\nstatic const struct S s[] = { { 7u }, { 8u } };\nlong run(long x)\n{\n    return x + s[1].a;\n}\n",
        .loud = true,
    },
    {
        .name = "an enumerator a bit-field doesn't hold, a table's entry of one token (-Wbitfield-constant-conversion)",
        .source = "enum Kind { KIND_A = 7, KIND_B = 9 };\nstruct S { unsigned a : 3; };\nstatic const struct S s[] = { { KIND_A }, { KIND_B } };\nlong run(long x)\n{\n    return x + s[1].a;\n}\n",
        .loud = true,
    },
    {
        .name = "a constant that takes a signed bit-field's sign bit, a table's entry of one token (-Wbitfield-constant-conversion)",
        .source = "struct S { int a : 4; };\nstatic const struct S s[] = { { 7 }, { 8 } };\nlong run(long x)\n{\n    return x + s[1].a;\n}\n",
        .loud = true,
    },
    {
        // (Never used: a # that stringifies no parameter is clang's error where the macro is defined. A system header's
        // is the lazy macros' test's, tape_test_lazy.)
        .name = "a function-like macro whose # stringifies no parameter, never used",
        .source = "#define QUOTE(x) #y\nlong run(long x)\n{\n    return x;\n}\n",
        .reason = "a macro's body the front doesn't take",
    },
    {
        .name = "a function-like macro defined again with another body",
        .source = "#define TWICE(x) ((x) + (x))\n#define TWICE(x) ((x) * 2)\nlong run(long x)\n{\n    return TWICE(x);\n}\n",
        .reason = "a macro redefined",
    },
    {
        .name = "a function-like macro used with one argument too few",
        .source = "#define PAIR(a, b) ((a) + (b))\nlong run(long x)\n{\n    return PAIR(x);\n}\n",
    },
    {
        // (After a negated entry, whose shape would have the field take the constant as one unary - or ~ made.)
        .name = "an unsigned constant a bit-field doesn't hold, a table's entry of one token after a negated one (-Wbitfield-constant-conversion)",
        .source = "struct S { int a : 5; unsigned b : 4; };\nstatic const struct S s[] = { { -1, 0xffffffffu } };\nlong run(long x)\n{\n    return x + s[0].a + s[0].b;\n}\n",
        .reason = "-Wbitfield-constant-conversion",
        .loud = true,
    },
    {
        // (The constant is one a bit-field's width holds: what made it is asked for all the same.)
        .name = "an address's truth that a constant skips, in a _Bool bit-field (-Wpointer-bool-conversion)",
        .source = "static int x;\nstatic struct { _Bool b : 1; unsigned c : 3; } s = { 0 && &x, 1 };\nlong run(long v)\n{\n    return v + s.b + s.c + x;\n}\n",
        .reason = "-Wpointer-bool-conversion",
        .loud = true,
    },
    {
        .name = "a one in a signed bit-field of one bit, a table's entry of one token (-Wsingle-bit-bitfield-constant-conversion)",
        .source = "struct S { int a : 1; };\nstatic const struct S s[] = { { 0 }, { 1 } };\nlong run(long x)\n{\n    return x + s[1].a;\n}\n",
        .loud = true,
    },
    {
        .name = "a statement's value without an effect, without -w (-Wunused-value)",
        .source = "long run(long x)\n{\n    x;\n    return x;\n}\n",
        .loud = true,
    },
    {
        .name = "a warn_unused_result call as a conditional's arm, discarded (-Wunused-result, #4728)",
        .source = "int g(void) __attribute__((warn_unused_result));\nint p(int) __attribute__((pure));\nlong run(long x)\n{\n    x ? 0 : g();\n    return x;\n}\n",
        .reason = "a statement's value without an effect",
        .loud = true,
    },
    {
        .name = "a warn_unused_result call as a logical operator's operand, discarded (-Wunused-value, #4728)",
        .source = "int g(void) __attribute__((warn_unused_result));\nint p(int) __attribute__((pure));\nlong run(long x)\n{\n    x && g();\n    return x;\n}\n",
        .reason = "a statement's value without an effect",
        .loud = true,
    },
    {
        .name = "a warn_unused_result call no path reaches, discarded (-Wunused-result, #4728)",
        .source = "int g(void) __attribute__((warn_unused_result));\nint p(int) __attribute__((pure));\nlong run(long x)\n{\n    return x;\n    g();\n}\n",
        .reason = "a statement's value without an effect",
        .loud = true,
    },
    {
        .name = "a comparison under if (0), discarded (-Wunused-comparison, #4728)",
        .source = "long run(long x)\n{\n    if (0)\n        x == 1;\n    return x;\n}\n",
        .reason = "a statement's value without an effect",
        .loud = true,
    },
    {
        .name = "a warn_unused_result function called through its address, discarded (-Wunused-result, #4728)",
        .source = "int g(void) __attribute__((warn_unused_result));\nint p(int) __attribute__((pure));\nlong run(long x)\n{\n    (&g)();\n    return x;\n}\n",
        .reason = "a statement's value without an effect",
        .loud = true,
    },
    {
        .name = "a warn_unused_result attribute on a struct's tag (-Wunused-value, #4728)",
        .source = "struct __attribute__((warn_unused_result)) N { int a; };\nlong run(long x)\n{\n    return x;\n}\n",
        .reason = "a warn_unused_result attribute on a tag",
        .loud = true,
    },
    {
        .name = "a warn_unused_result attribute after an enum's body (-Wunused-value, #4728)",
        .source = "enum M { M0 } __attribute__((warn_unused_result));\nlong run(long x)\n{\n    return x;\n}\n",
        .reason = "a warn_unused_result attribute on a tag",
        .loud = true,
    },
    {
        .name = "a comma's left operand without an effect, without -w (-Wunused-value)",
        .source = "long run(long x)\n{\n    return (x, x + 1);\n}\n",
        .loud = true,
    },
    {
        .name = "a comparison of an object with itself, without -w (-Wtautological-compare)",
        .source = "long run(long x)\n{\n    return x == x;\n}\n",
        .loud = true,
    },
    {
        .name = "a void pointer's dereference cast to void (-Wvoid-ptr-dereference, #4730)",
        .source = "long run(long x)\n{\n    void* p = &x;\n    (void)*p;\n    return x;\n}\n",
        .reason = "-Wvoid-ptr-dereference",
        .loud = true,
    },
    {
        .name = "a conditional of a void pointer and a function pointer (-Wpointer-type-mismatch, #4730)",
        .source = "static long g(void)\n{\n    return 1;\n}\nlong run(long x)\n{\n    void* p = &x;\n    long (*c)(void) = g;\n    return (x ? p : c) != 0;\n}\n",
        .reason = "-Wpointer-type-mismatch",
        .loud = true,
    },
    {
        .name = "a char's compound shift by its width (-Wshift-count-overflow, #4730)",
        .source = "long run(long x)\n{\n    char c = (char)x;\n    c <<= 8;\n    return c;\n}\n",
        .reason = "-Wshift-count-overflow",
    },
    {
        .name = "a short's compound shift by its width through a pointer (-Wshift-count-overflow, #4730)",
        .source = "long run(long x)\n{\n    short s = (short)x;\n    short* p = &s;\n    *p >>= 16;\n    return s;\n}\n",
        .reason = "-Wshift-count-overflow",
    },
    {
        .name = "a local's address cast to long, returned (-Wreturn-stack-address, #4730)",
        .source = "static long f(void)\n{\n    int y = 0;\n    return (long)&y;\n}\nlong run(long x)\n{\n    return x + (f() != 0);\n}\n",
        .reason = "-Wreturn-stack-address",
        .loud = true,
    },
    {
        .name = "a local's address cast to long and back, returned (-Wreturn-stack-address, #4730)",
        .source = "static int* f(void)\n{\n    int y = 0;\n    return (int*)(long)&y;\n}\nlong run(long x)\n{\n    return x + (f() != 0);\n}\n",
        .reason = "-Wreturn-stack-address",
        .loud = true,
    },
    {
        .name = "a const local as a logical operator's operand (-Wconstant-logical-operand, #4730)",
        .source = "long run(long x)\n{\n    const int c = 5;\n    return x && c;\n}\n",
        .reason = "-Wconstant-logical-operand",
        .loud = true,
    },
    {
        .name = "a static const object as a logical operator's operand (-Wconstant-logical-operand, #4730)",
        .source = "static const int c = 5;\nlong run(long x)\n{\n    return x && c;\n}\n",
        .reason = "-Wconstant-logical-operand",
        .loud = true,
    },
    {
        .name = "a returns_nonnull function (-Wtautological-pointer-compare, #4730)",
        .source = "int* r(void) __attribute__((returns_nonnull));\nlong run(long x)\n{\n    return x;\n}\n",
        .reason = "returns_nonnull",
        .loud = true,
    },
    {
        .name = "pointers to pointers of distinct const compared as a condition (-Wcompare-distinct-pointer-types, #4730)",
        .source = "long run(long x)\n{\n    long* p = &x;\n    long** v = &p;\n    const long** w = 0;\n    if (w != v)\n        return 1;\n    return 0;\n}\n",
        .reason = "-Wcompare-distinct-pointer-types",
        .loud = true,
    },
    {
        .name = "the address of a parameter returned (-Wreturn-stack-address)",
        .source_path = "tests/tape/strictness-4331/return-parameter-address.c",
        .reason = "-Wreturn-stack-address",
        .loud = true,
    },
    {
        .name = "an array's decay returned (-Wreturn-stack-address)",
        .source_path = "tests/tape/strictness-4331/return-array-decay.c",
        .reason = "-Wreturn-stack-address",
        .loud = true,
    },
    {
        .name = "a compound literal's address returned (-Wreturn-stack-address)",
        .source_path = "tests/tape/strictness-4331/return-compound-literal.c",
        .reason = "-Wreturn-stack-address",
        .loud = true,
    },
    {
        .name = "a cast of a local's address returned (-Wreturn-stack-address)",
        .source_path = "tests/tape/strictness-4331/return-cast-address.c",
        .reason = "-Wreturn-stack-address",
        .loud = true,
    },
    {
        .name = "a conditional's local address returned (-Wreturn-stack-address)",
        .source_path = "tests/tape/strictness-4331/return-conditional-address.c",
        .reason = "-Wreturn-stack-address",
        .loud = true,
    },
    {
        .name = "a statement expression's local address returned (-Wreturn-stack-address)",
        .source_path = "tests/tape/strictness-4331/return-statement-expression-address.c",
        .reason = "-Wreturn-stack-address",
        .loud = true,
    },
    {
        .name = "a local string array returned (-Wreturn-stack-address)",
        .source_path = "tests/tape/strictness-4331/return-string-array.c",
        .reason = "-Wreturn-stack-address",
        .loud = true,
    },
    {
        .name = "a variable length array's decay returned (-Wreturn-stack-address, #4668)",
        .source_path = "tests/tape/strictness-4668/return-vla-decay.c",
        .reason = "-Wreturn-stack-address",
        .loud = true,
    },
    {
        .name = "a variable length array's step returned (-Wreturn-stack-address, #4668)",
        .source_path = "tests/tape/strictness-4668/return-vla-step.c",
        .reason = "-Wreturn-stack-address",
        .loud = true,
    },
    {
        .name = "an if's empty body (-Wempty-body)",
        .source_path = "tests/tape/strictness-4331/empty-if-body.c",
        .reason = "-Wempty-body",
        .loud = true,
    },
    {
        .name = "an if's parenthesized empty body (-Wempty-body)",
        .source_path = "tests/tape/strictness-4331/empty-if-parenthesized-body.c",
        .reason = "-Wempty-body",
        .loud = true,
    },
    {
        .name = "a while's empty body before a block (-Wempty-body)",
        .source_path = "tests/tape/strictness-4331/empty-while-before-block.c",
        .reason = "-Wempty-body",
        .loud = true,
    },
    {
        .name = "an if's empty body on its own line (-Wempty-body, wider than the full pipeline)",
        .source_path = "tests/tape/strictness-4331/empty-if-own-line-body.c",
        .reason = "-Wempty-body",
        .loud = true,
    },
    {
        .name = "a switch's empty body (-Wempty-body)",
        .source_path = "tests/tape/strictness-4331/empty-switch-body.c",
        .reason = "-Wempty-body",
        .loud = true,
    },
    {
        .name = "a switch's empty body before an else (-Wempty-body)",
        .source_path = "tests/tape/strictness-4331/empty-switch-body-before-else.c",
        .reason = "-Wempty-body",
        .loud = true,
    },
    {
        .name = "a statement expression's if without an else and an empty body (-Wempty-body)",
        .source_path = "tests/tape/strictness-4331/empty-if-statement-expression-body.c",
        .reason = "-Wempty-body",
        .loud = true,
    },
    {
        .name = "char * compared with unsigned char * (-Wcompare-distinct-pointer-types)",
        .source_path = "tests/tape/strictness-4331/compare-distinct-pointer-types.c",
        .reason = "-Wcompare-distinct-pointer-types",
        .loud = true,
    },
    {
        .name = "struct pointers of distinct types compared (-Wcompare-distinct-pointer-types)",
        .source_path = "tests/tape/strictness-4331/compare-distinct-struct-pointers.c",
        .reason = "-Wcompare-distinct-pointer-types",
        .loud = true,
    },
    {
        .name = "function pointers with distinct results compared (-Wcompare-distinct-pointer-types)",
        .source_path = "tests/tape/strictness-4331/compare-distinct-function-pointers.c",
        .reason = "-Wcompare-distinct-pointer-types",
        .loud = true,
    },
    {
        .name = "void * compared relationally with an int pointer (-Wcompare-distinct-pointer-types)",
        .source_path = "tests/tape/strictness-4331/compare-void-pointer-relational.c",
        .reason = "-Wcompare-distinct-pointer-types",
        .loud = true,
    },
    {
        .name = "pointers to arrays of distinct lengths compared (-Wcompare-distinct-pointer-types)",
        .source_path = "tests/tape/strictness-4331/compare-distinct-array-pointers.c",
        .reason = "-Wcompare-distinct-pointer-types",
        .loud = true,
    },
    {
        .name = "two local arrays compared for equality (-Wtautological-compare)",
        .source_path = "tests/tape/strictness-4331/compare-local-arrays.c",
        .reason = "-Wtautological-compare",
        .loud = true,
    },
    {
        .name = "two file-scope arrays compared for equality (-Wtautological-compare)",
        .source_path = "tests/tape/strictness-4331/compare-file-scope-arrays.c",
        .reason = "-Wtautological-compare",
        .loud = true,
    },
    {
        .name = "two local arrays compared relationally (-Wtautological-compare)",
        .source_path = "tests/tape/strictness-4331/compare-local-arrays-relational.c",
        .reason = "-Wtautological-compare",
        .loud = true,
    },
    {
        .name = "a pointer to a vector of other elements (-Wincompatible-pointer-types, an error -w keeps)",
        .source = "typedef long long v2 __attribute__((vector_size(16)));\ntypedef int v4 __attribute__((vector_size(16)));\nstatic long first(const v2* p)\n{\n    return (*p)[0];\n}\n"
                  "long run(long x)\n{\n    v4 a = { (int)x, 1, 2, 3 };\n    return first(&a);\n}\n",
    },
    {
        .name = "a pointer to a vector of another size (-Wincompatible-pointer-types, an error -w keeps)",
        .source = "typedef long long v2 __attribute__((vector_size(16)));\ntypedef long long v4 __attribute__((vector_size(32)));\nstatic long first(const v2* p)\n{\n    return (*p)[0];\n}\n"
                  "long run(long x)\n{\n    v4 a = { x, 1, 2, 3 };\n    return first(&a);\n}\n",
    },
    {
        .name = "a nonhex digit in a short hexadecimal integer",
        .source = "int value = 0x1g;\n",
    },
    {
        .name = "a sign after hexadecimal e in the same preprocessing number",
        .source = "int value = 0x1e+2;\n",
    },
    {
        .name = "a label's address outside a function",
        .source = "void* place = &&here;\nlong run(long x)\n{\nhere:\n    return x;\n}\n",
    },
    {
        .name = "a label's address of a label the function doesn't define",
        .source = "long run(long x)\n{\n    static void* const table[] = { &&missing };\n    return x + (table[0] != 0);\n}\n",
    },
    {
        .name = "a difference of labels' addresses in a static initializer",
        .source = "long run(long x)\n{\n    static const long gap = &&second - &&first;\nfirst:\n    x += 1;\nsecond:\n    return x + gap;\n}\n",
    },
    {
        .name = "a computed goto of an integer",
        .source = "long run(long x)\n{\n    goto *x;\n    return x;\n}\n",
    },
    {
        .name = "inline assembly whose template the assembler refuses (#4247)",
        .source = "long run(long x)\n{\n    __asm__ volatile(\"vmcall\" : : \"a\"(x), \"d\"(x));\n    return x;\n}\n",
        .reason = "inline assembly the assembler refuses",
    },
    {
        .name = "inline assembly with an x87 operand of any register, f (#4247)",
        .source = "double run(double x)\n{\n    __asm__(\"fadd %1, %0\" : \"+t\"(x) : \"f\"(x));\n    return x;\n}\n",
        .reason = "an asm constraint the path doesn't place",
    },
    {
        .name = "inline assembly that calls a symbol (#4247)",
        .source = "long elsewhere(long);\nlong run(long x)\n{\n    long r;\n    __asm__ volatile(\"call elsewhere\" : \"=a\"(r) : \"D\"(x) : \"rcx\", \"rdx\", \"rsi\", \"r8\", \"r9\", \"r10\", \"r11\", \"memory\");\n    return r;\n}\n",
        .reason = "names a symbol the path doesn't place",
    },
    {
        .name = "inline assembly that defines a label the object would name (#4247)",
        .source = "long run(long x)\n{\n    __asm__ volatile(\"named_here:\");\n    return x;\n}\n",
        .reason = "names a symbol the path doesn't place",
    },
    {
        .name = "inline assembly with a register variable of a register the path doesn't place (#4247)",
        .source = "long run(long x)\n{\n    register char r __asm__(\"ah\") = (char)x;\n    __asm__(\"incb %0\" : \"+q\"(r));\n    return r;\n}\n",
        .reason = "an operand of inline assembly the path doesn't take",
    },
    {
        .name = "an asm goto under a cleanup (#4247)",
        .source = "static void done(long* p) { (void)p; }\nlong run(long x)\n{\n    {\n        long k __attribute__((cleanup(done))) = x;\n        __asm__ goto(\"jmp %l0\" : : : : out);\n        return k;\n    }\nout:\n    return x;\n}\n",
        .reason = "an asm goto under a cleanup",
    },
    {
        .name = "an alias of a name the unit only declares",
        .source = "extern long elsewhere(long);\nextern __typeof(elsewhere) here __attribute__((alias(\"elsewhere\")));\nlong run(long x)\n{\n    return x;\n}\n",
    },
    {
        .name = "a definition that is also an alias",
        .source = "long kept(long v) { return v; }\n__attribute__((alias(\"kept\"))) long run(long x)\n{\n    return x;\n}\n",
    },
    {
        .name = "an alias by the C name of a function whose symbol has another",
        .source = "long target(long) __asm__(\"renamed_target\");\nlong target(long v) { return v; }\nlong other(long) __attribute__((alias(\"target\")));\nlong run(long x)\n{\n    return other(x);\n}\n",
    },
    {
        .name = "an alias on a tentative definition with external linkage (clang's error, #4245)",
        .source = "long kept = 1;\nlong view __attribute__((alias(\"kept\")));\nlong run(long x)\n{\n    return x + view;\n}\n",
        .reason = "an alias on an object's definition with external linkage (clang's error)",
    },
    {
        .name = "an alias's tentative definition declared again (clang's error, #4245)",
        .source = "long kept = 1;\nlong view;\nlong view __attribute__((alias(\"kept\")));\nlong run(long x)\n{\n    return x + view;\n}\n",
        .reason = "an alias on an object's definition with external linkage (clang's error)",
    },
    {
        .name = "a weakref declared in a block (clang's error, #4245)",
        .source = "long run(long x)\n{\n    extern long here(long) __attribute__((weakref(\"there\")));\n    return x;\n}\n",
    },
    {
        .name = "a weakref of a name with external linkage (clang's error, #4245)",
        .source = "long here(long) __attribute__((weakref(\"there\")));\nlong run(long x)\n{\n    return x;\n}\n",
        .reason = "a weakref of a name with external linkage (clang's error)",
    },
    {
        .name = "a weakref without the name it stands for (clang's error, #4245)",
        .source = "static long here(long) __attribute__((weakref));\nlong run(long x)\n{\n    return x;\n}\n",
        .reason = "a weakref without the name it stands for (clang's error)",
    },
    {
        .name = "a weakref's definition (clang's error, #4245)",
        .source = "static long here __attribute__((weakref(\"there\"))) = 3;\nlong run(long x)\n{\n    return x;\n}\n",
        .reason = "a weakref's definition (clang's error)",
    },
    {
        .name = "a weakref beside weak (clang's error, #4245)",
        .source = "static long here(long) __attribute__((weakref(\"there\"), weak));\nlong run(long x)\n{\n    return x;\n}\n",
    },
    {
        .name = "a weakref of a name used before it (#4245)",
        .source = "static long here(long);\nlong run(long x)\n{\n    return x + (here != 0);\n}\nstatic long here(long) __attribute__((weakref(\"there\")));\n",
    },
    {
        .name = "a declaration of a weakref's name after the weakref (#4245)",
        .source = "static long here(long) __attribute__((weakref(\"there\")));\nstatic long here(long);\nlong run(long x)\n{\n    return x;\n}\n",
        .reason = "a declaration of a weakref's name after the weakref",
    },
    {
        .name = "a weakref of an object of an incomplete array type (clang's error, #4245)",
        .source = "static long here[] __attribute__((weakref(\"there\")));\nlong run(long x)\n{\n    return x + here[0];\n}\n",
        .reason = "a weakref of an object of a type the path doesn't lay out (an incomplete type)",
    },
    {
        .name = "an object's weakref of a function (#4245)",
        .source = "long there(long v) { return v; }\nstatic long here __attribute__((weakref(\"there\")));\nlong run(long x)\n{\n    return x + here;\n}\n",
        .reason = "a weakref of a function by an object, or of an object by a function, or of a thread-local",
    },
    {
        .name = "a musttail call of another signature (clang's error, #4245)",
        .source = "long f(long, long);\nlong run(long x)\n{\n    __attribute__((musttail)) return f(x, 1);\n}\n",
        .reason = "a musttail call of a function whose type isn't the caller's",
    },
    {
        .name = "a musttail return past a cleanup (clang's error, #4245)",
        .source = "long f(long);\nstatic void done(long* p) { (void)p; }\nlong run(long x)\n{\n    long c __attribute__((cleanup(done))) = x;\n    __attribute__((musttail)) return f(c);\n}\n",
        .reason = "a musttail return past a cleanup (clang's error)",
    },
    {
        .name = "a musttail attribute on a declaration (#4245)",
        .source = "long f(long) __attribute__((musttail));\nlong run(long x)\n{\n    return x;\n}\n",
        .reason = "a musttail attribute on a declaration",
    },
    {
        .name = "a musttail return of something but a call (clang's error, #4245)",
        .source = "long f(long);\nlong run(long x)\n{\n    __attribute__((musttail)) return f(x) + 1;\n}\n",
        .reason = "a musttail return whose expression isn't one call the path makes a jump",
    },
    {
        .name = "a musttail return with a call in an argument (#4245)",
        .source = "long f(long);\nlong run(long x)\n{\n    __attribute__((musttail)) return f(f(x));\n}\n",
        .reason = "a musttail return whose expression isn't one call the path makes a jump",
    },
    {
        .name = "a musttail return through an indexed table, the general call's (#4245)",
        .source = "typedef long fn(long);\nextern fn* table[2];\nlong run(long x)\n{\n    __attribute__((musttail)) return table[x & 1](x);\n}\n",
        .reason = "a musttail return whose call the path doesn't make a jump",
    },
    {
        .name = "a musttail attribute on a statement but a return (clang's error, #4245)",
        .source = "long f(long);\nlong run(long x)\n{\n    __attribute__((musttail)) f(x);\n    return x;\n}\n",
        .reason = "a musttail attribute on anything but a return of a call (clang's error)",
    },
    {
        .name = "a [[gnu::weakref]] on a definition (clang's error, #4245)",
        .source = "static long there(long v) { return v; }\n[[gnu::weakref(\"there\")]] static long here(long v) { return v; }\nlong run(long x)\n{\n    return here(x);\n}\n",
        .reason = "a weakref's definition (clang's error)",
    },
    {
        .name = "a [[gnu::weakref]] without its name, its name in a later list (clang's error, #4245)",
        .source = "static long there(long v) { return v; }\n[[gnu::weakref]] static long here(long) __attribute__((weakref(\"there\")));\nlong run(long x)\n{\n    return here(x);\n}\n",
        .reason = "a [[gnu::weakref]] without the name it stands for (clang's error)",
    },
    {
        .name = "a [[gnu::weakref]] after a function's parameters, where clang ignores it (#4245)",
        .source = "static long there(long v) { return v; }\nstatic long here(long) [[gnu::weakref(\"there\")]];\nlong run(long x)\n{\n    return x;\n}\n",
        .reason = "an operand the path doesn't read inside a type's constant",
    },
    {
        .name = "a [[gnu::weakref]] between specifiers, where clang refuses it (#4245)",
        .source = "static long there;\nstatic [[gnu::weakref(\"there\")]] long here;\nlong run(long x)\n{\n    return x + here;\n}\n",
        .reason = "declaration specifiers repeated, that don't combine, or without a type",
    },
    {
        .name = "another [[...]] attribute before specifiers (#4245)",
        .source = "[[maybe_unused]] static long here;\nlong run(long x)\n{\n    return x + here;\n}\n",
        .reason = "a [[...]] attribute the path doesn't take",
    },
    {
        .name = "a [[clang::musttail]] with an argument (clang's error, #4245)",
        .source = "long f(long);\nlong run(long x)\n{\n    [[clang::musttail(1)]] return f(x);\n}\n",
        .reason = "a [[...]] attribute the path doesn't take",
    },
    {
        .name = "a [[clang::musttail]] repeated in one list (#4245)",
        .source = "long f(long);\nlong run(long x)\n{\n    [[clang::musttail, clang::musttail]] return f(x);\n}\n",
        .reason = "a [[...]] attribute the path doesn't take",
    },
    {
        .name = "a [[clang::musttail]] on a statement but a return (clang's error, #4245)",
        .source = "long f(long);\nlong run(long x)\n{\n    [[clang::musttail]] f(x);\n    return x;\n}\n",
        .reason = "a musttail attribute on anything but a return of a call (clang's error)",
    },
    {
        .name = "a computed goto in a function that takes no label's address",
        .source = "long run(long x)\n{\n    void* place = (void*)x;\n    goto *place;\n}\n",
    },
    // typeof and __auto_type (#4249): what isn't read ahead of its specifiers, and clang's errors.
    {
        .name = "typeof of an expression in a _Generic association's type",
        .source = "long run(long x)\n{\n    return _Generic(x, __typeof__(x + 1): 1, default: 0);\n}\n",
        .reason = "where it isn't read ahead",
    },
    {
        .name = "typeof of an expression in a record's member, the record declared before its definition (#4622: its tag isn't the read's)",
        .source = "struct holder;\nstruct holder* later;\nlong v;\nstruct holder { long a; __typeof__((char)v) n; };\nlong run(long x)\n{\n    return x;\n}\n",
        .reason = "a record with two members of one name",
    },
    {
        .name = "typeof's type name holding a typeof of an expression, in a cast (an expression's frame reads one at a time)",
        .source = "long run(long x)\n{\n    return (__typeof__(__typeof__(x + 1)*))0 == 0;\n}\n",
        .reason = "where it isn't read ahead",
    },
    {
        // (One qualifier is read ahead since #4622, tests/tape/typeof/qualified-casts.c; the frame's offset holds one in
        // sizeof.)
        .name = "typeof of an expression after two qualifiers in sizeof's type name",
        .source = "long run(long x)\n{\n    long y = (long)sizeof(const volatile __typeof__(x + 1));\n    return y;\n}\n",
        .reason = "where it isn't read ahead",
    },
    {
        .name = "typeof of an expression in a parameter's type",
        .source = "static long g;\nstatic long f(__typeof__(g + 1) a)\n{\n    return a;\n}\nlong run(long x)\n{\n    return f(x);\n}\n",
        .reason = "where it isn't read ahead",
    },
    {
        .name = "__auto_type with two declarators that deduce other types (clang's error)",
        .source = "long run(long x)\n{\n    __auto_type a = x, b = 1;\n    return a + b;\n}\n",
        .reason = "__auto_type's declarators deducing other types",
    },
    {
        .name = "__auto_type's second declarator naming the first's object (clang takes it; the path hasn't declared it yet)",
        .source = "long run(long x)\n{\n    __auto_type a = x, b = a + 1;\n    return a + b;\n}\n",
        .reason = "an __auto_type initializer naming an earlier declarator's object",
    },
    {
        .name = "__auto_type with a pointer declarator whose initializer isn't a pointer (clang's error)",
        .source = "long run(long x)\n{\n    __auto_type* p = x;\n    return *p;\n}\n",
        .reason = "an __auto_type declarator whose pointers its initializer's type doesn't have",
    },
    {
        .name = "an __auto_type object named in its own initializer inside a statement expression that declares another name (clang's error, #4623)",
        .source = "long run(long x)\n{\n    {\n        __auto_type x = ({ long y = 2; x + y; });\n        return x;\n    }\n}\n",
        .reason = "an __auto_type object named in its own initializer",
    },
    {
        .name = "__auto_type with two declarators in a statement expression",
        .source = "long run(long x)\n{\n    long y = ({ __auto_type a = x, b = 2L; a + b; });\n    return y;\n}\n",
        .reason = "__auto_type with more than one declarator",
    },
    {
        .name = "__auto_type without an initializer (clang's error)",
        .source = "long run(long x)\n{\n    __auto_type y;\n    y = x;\n    return y;\n}\n",
        .reason = "where it isn't read ahead",
    },
    {
        .name = "an effect in typeof's operand inside sizeof's (wider than clang, which questions sizeof's own operand alone)",
        .source = "long run(long x)\n{\n    return (long)sizeof((__typeof__(x++))1) + x;\n}\n",
        .reason = "-Wunevaluated-expression",
    },
    {
        .name = "an __auto_type object named in its own initializer (clang's error), an outer one of its name in scope",
        .source = "long run(long x)\n{\n    {\n        __auto_type x = x + 1;\n        return x;\n    }\n}\n",
        .reason = "an __auto_type object named in its own initializer",
    },
    {
        .name = "typeof of a bit-field (clang's error)",
        .source = "struct S { int b : 3; };\nlong run(long x)\n{\n    struct S s = { 1 };\n    __typeof__(s.b) y = 2;\n    return y + x;\n}\n",
        .reason = "typeof of a bit-field",
    },
    {
        .name = "__auto_type of a bit-field (clang's error)",
        .source = "struct S { int b : 3; };\nlong run(long x)\n{\n    struct S s = { 1 };\n    __auto_type y = s.b;\n    return y + x;\n}\n",
        .reason = "__auto_type of a bit-field",
    },
    {
        // (#4866: the deduced int took the mode as an ordinary int's, and the path wrote the object clang refuses.)
        .name = "a mode attribute on an __auto_type's declarator (clang's error)",
        .source = "long run(long x)\n{\n    __auto_type b __attribute__((mode(DI))) = 1;\n    return b + x;\n}\n",
        .reason = "a mode or vector_size attribute on an __auto_type",
    },
    {
        .name = "a mode attribute among __auto_type's specifiers (clang's error)",
        .source = "long run(long x)\n{\n    __attribute__((mode(DI))) __auto_type b = 1;\n    return b + x;\n}\n",
        .reason = "a mode or vector_size attribute on an __auto_type",
    },
    {
        .name = "a mode attribute on a file-scope __auto_type (clang's error)",
        .source = "__auto_type g __attribute__((mode(SI))) = 1L;\nlong run(long x)\n{\n    return g + x;\n}\n",
        .reason = "a mode or vector_size attribute on an __auto_type",
    },
    {
        .name = "a mode attribute on a statement expression's __auto_type (clang's error)",
        .source = "long run(long x)\n{\n    return ({ __auto_type b __attribute__((mode(HI))) = x; b; });\n}\n",
        .reason = "a mode or vector_size attribute on a statement expression's declarator",
    },
    {
        // (#4866: the statement expression's declarator reader dropped the mode, and the path wrote 4305 for clang's 2049.)
        .name = "mode attributes on a statement expression's int declarators",
        .source = "long run(long x)\n{\n    return ({ int b __attribute__((mode(QI))) = 300 + (int)x; b; }) + 1000 * (long)({ int c __attribute__((mode(HI))); sizeof c; });\n}\n",
        .reason = "a mode or vector_size attribute on a statement expression's declarator",
    },
    {
        .name = "a vector_size attribute on a statement expression's declarator",
        .source = "long run(long x)\n{\n    return x + ({ int v __attribute__((vector_size(16))); (long)sizeof v; });\n}\n",
        .reason = "a mode or vector_size attribute on a statement expression's declarator",
    },
    {
        .name = "a mode before a vector_size on an __auto_type (clang's error)",
        .source = "long run(long x)\n{\n    __auto_type a __attribute__((mode(DI), vector_size(16))) = 1;\n    return x + (long)sizeof a;\n}\n",
        .reason = "a mode or vector_size attribute on an __auto_type",
    },
    {
        .name = "a vector_size among __auto_type's specifiers (clang's error)",
        .source = "long run(long x)\n{\n    const __attribute__((vector_size(16))) volatile __auto_type a = 1;\n    return x + (long)sizeof a;\n}\n",
        .reason = "a mode or vector_size attribute on an __auto_type",
    },
    {
        .name = "typeof of a type name whose pointer is const itself, assigned (clang's error)",
        .source = "long run(long x)\n{\n    __typeof__(long* const) p = &x;\n    p = 0;\n    return x;\n}\n",
        .reason = "typeof of a type name with a pointer const itself",
    },
    {
        .name = "a comma operator in typeof's operand in a cast",
        .source = "long run(long x)\n{\n    return (__typeof__(x, 1))x;\n}\n",
        .reason = "a comma operator in typeof's operand",
    },
    {
        // (#4296: clang evaluates an operand of a variably modified type, whose effects the full pipeline drops. The
        // path reads typeof's operand ahead, unevaluated: it leaves.)
        .name = "typeof of an operand of a variably modified type, with an effect",
        .source = "long run(long n)\n{\n    int a[n];\n    int i = 0;\n    __typeof__(*(i++, &a)) b;\n    return (long)sizeof b + 100 * i;\n}\n",
        .reason = "typeof of an operand of a variably modified type",
    },
    {
        .name = "__auto_type of a pointer to a variable length array",
        .source = "long run(long n)\n{\n    int a[n];\n    __auto_type p = &a;\n    return (long)sizeof *p;\n}\n",
        .reason = "__auto_type of a variably modified type",
    },
    {
        .name = "_Atomic __auto_type (its type waits on #4246)",
        .source = "long run(long x)\n{\n    _Atomic __auto_type v = x + 1;\n    return v;\n}\n",
        .reason = "where it isn't read ahead",
    },
    {
        // (#4622: _Nullable, _Nonnull and _Null_unspecified after __auto_type are taken, tests/tape/typeof/
        // nullability.c; _Nullable_result is a function result's qualifier, not taken in these positions.)
        .name = "__auto_type with _Nullable_result after it (the path takes no other nullability spelling there)",
        .source = "struct obj { long v; };\nstatic struct obj o = { 7 };\nlong run(long x)\n{\n    __auto_type _Nullable_result p = &o;\n    return p->v + x;\n}\n",
        .reason = "where it isn't read ahead",
    },
    {
        .name = "__auto_type with _Nullable_result after its pointer (the path takes no other nullability spelling there)",
        .source = "struct obj { long v; };\nstatic struct obj o = { 7 };\nlong run(long x)\n{\n    __auto_type *_Nullable_result p = &o;\n    return p->v + x;\n}\n",
        .reason = "where it isn't read ahead",
    },
    {
        .name = "__auto_type with a nullability qualifier on a non-pointer (clang's error)",
        .source = "long run(long x)\n{\n    __auto_type _Nullable p = 42L;\n    return p + x;\n}\n",
        .reason = "nullability on a non-pointer __auto_type",
    },
    {
        .name = "__auto_type with two nullability qualifiers after it (clang's error)",
        .source = "struct obj { long v; };\nstatic struct obj o = { 7 };\nlong run(long x)\n{\n    __auto_type _Nullable _Nonnull p = &o;\n    return p->v + x;\n}\n",
        .reason = "where it isn't read ahead",
    },
    {
        .name = "__auto_type with a bare nullability qualifier before its pointer (not read ahead)",
        .source = "struct obj { long v; };\nstatic struct obj o = { 7 };\nstatic struct obj *oo = &o;\nlong run(long x)\n{\n    __auto_type _Nullable *p = &oo;\n    return (*p)->v + x;\n}\n",
        .reason = "where it isn't read ahead",
    },
    {
        .name = "nullability on a declarator that isn't __auto_type's (the path takes no nullability there)",
        .source = "struct obj { long v; };\nstatic struct obj o = { 7 };\nlong run(long x)\n{\n    struct obj *_Nullable p = &o;\n    return p->v + x;\n}\n",
    },
    {
        .name = "nullability in a parameter's declarator (unchanged)",
        .source = "struct obj { long v; };\nlong run(struct obj *_Nullable p)\n{\n    return p->v;\n}\n",
    },
    {
        .name = "nullability in a member's declarator (unchanged)",
        .source = "struct obj { long v; };\nstruct S { struct obj *_Nullable m; };\nlong run(long x)\n{\n    struct S s = { 0 };\n    return s.m != 0;\n}\n",
    },
    {
        .name = "__auto_type with an array declarator (clang's error)",
        .source = "long run(long x)\n{\n    long y = x;\n    __auto_type *arr[3] = { &y, &y, &y };\n    return *arr[1];\n}\n",
        .reason = "where it isn't read ahead",
    },
    {
        .name = "a long double constant past the type's largest value",
        .source = "long run(long x)\n{\n    long double v = 1e5000L;\n    return x + (v > 1);\n}\n",
    },
    {
        .name = "a long double constant that rounds to zero",
        .source = "long run(long x)\n{\n    long double v = 1e-5000L;\n    return x + (v > 0);\n}\n",
    },
    {
        .name = "a function that returns a record of one long double",
        .source = "struct wrapped { long double v; };\nstatic struct wrapped make(long x) { struct wrapped w = { x }; return w; }\nlong run(long x)\n{\n    return (long)make(x).v;\n}\n",
    },
    {
        .name = "a call whose result is a union of long doubles",
        .source = "union both { long double f; long double g[1]; };\nextern union both elsewhere(long);\nlong run(long x)\n{\n    return (long)elsewhere(x).g[0];\n}\n",
    },
    {
        .name = "a function that returns a record of one long double, uncalled",
        .source = "struct wrapped { long double v; };\nstruct wrapped make(long x) { struct wrapped w = { x }; return w; }\nlong run(long x)\n{\n    return x;\n}\n",
    },
    {
        .name = "an argument that is a union of a long double and a float",
        .source = "union mixed { long double f; float g; };\nextern long take(union mixed u);\nlong run(long x)\n{\n    union mixed u;\n    u.g = x;\n    return take(u);\n}\n",
    },
    {
        .name = "a parameter that is a union of a long double and a float",
        .source = "union mixed { long double f; float g; };\nlong take(union mixed u) { return (long)u.g; }\nlong run(long x)\n{\n    return x;\n}\n",
    },
    {
        .name = "an argument that is a union of a long double, integers and doubles, whose classes follow its members' order",
        .source = "union mixed { long double f; struct { long a; long b; } s; double d[2]; };\nextern long take(union mixed u);\nlong run(long x)\n{\n    union mixed u;\n    u.s.a = x;\n    return take(u);\n}\n",
    },
    {
        .name = "an argument that is a union of a long double and an integer in its second eightbyte alone",
        .source = "union late { long double f; struct { int : 32; int : 32; long x; } s; };\nextern long take(union late u);\nlong run(long x)\n{\n    union late u;\n    u.s.x = x;\n    return take(u);\n}\n",
    },
    {
        .name = "an argument that is a record of a union the path doesn't class",
        .source = "union mixed { long double f; float g; };\nstruct holder { union mixed m; };\nextern long take(struct holder h);\nlong run(long x)\n{\n    struct holder h;\n    h.m.g = x;\n    return take(h);\n}\n",
    },
    {
        .name = "an argument that is a union of a long double, integers and a record that is memory's",
        .source = "struct __attribute__((packed)) askew { char c; int i; };\nunion mixed { long double f; long a[2]; struct askew s; };\nextern long take(union mixed u);\nlong run(long x)\n{\n    union mixed u;\n    u.a[0] = x;\n    return take(u);\n}\n",
    },
    {
        .name = "va_arg of a union of a long double and a float",
        .source = "union mixed { long double f; float g; };\nstatic long take(int n, ...)\n{\n    __builtin_va_list ap;\n    __builtin_va_start(ap, n);\n    union mixed u = __builtin_va_arg(ap, union mixed);\n    __builtin_va_end(ap);\n    return (long)u.g + n;\n}\nlong run(long x)\n{\n    return take((int)x);\n}\n",
    },
    {
        .name = "a transparent_union attribute on a union's definition, before its body",
        .source = "typedef union __attribute__((transparent_union)) { struct { float x, y; } p; struct { int a, b; } q; } Pair;\nextern long take(Pair p);\nlong run(long x)\n{\n    Pair p = { .q = { (int)x, 2 } };\n    return take(p);\n}\n",
    },
    {
        .name = "a transparent_union attribute on a union's definition, after its body",
        .source = "typedef union { struct { float x, y; } p; struct { int a, b; } q; } __attribute__((transparent_union)) Pair;\nextern long take(Pair p);\nlong run(long x)\n{\n    Pair p = { .q = { (int)x, 2 } };\n    return take(p);\n}\n",
    },
    {
        .name = "a transparent union's typedef with a member that isn't a pointer",
        .source = "typedef union { long l; double* d; } Either __attribute__((transparent_union));\nextern long take(Either e);\nlong run(long x)\n{\n    double d = x;\n    return take(&d);\n}\n",
    },
    {
        .name = "a transparent union's typedef whose second member isn't a pointer",
        .source = "typedef union { void* p; double d; } Either __attribute__((transparent_union));\nextern long take(Either e);\nlong run(long x)\n{\n    return take((double)x);\n}\n",
    },
    {
        .name = "a transparent union's typedef of a union with a tag, whose first member is a struct of floats",
        .source = "union pair { struct { float x, y; } p; struct { int a, b; } q; };\ntypedef union pair Pair __attribute__((transparent_union));\nextern long take(union pair p);\nlong run(long x)\n{\n    union pair p = { .q = { (int)x, 2 } };\n    return take(p);\n}\n",
    },
    {
        .name = "an argument that is a record aligned past 16 bytes",
        .source = "struct wide { _Alignas(32) long a; int b; };\nextern int take(int n, struct wide w);\nstruct wide g;\nlong run(long x)\n{\n    return take((int)x, g);\n}\n",
    },
    {
        .name = "a parameter that is a record aligned past 16 bytes",
        .source = "struct wide { _Alignas(32) long a; int b; };\nint take(int n, struct wide w) { return n + w.b; }\nlong run(long x)\n{\n    return x;\n}\n",
    },
    {
        .name = "va_arg of a record aligned past 16 bytes",
        .source = "struct wide { _Alignas(32) long a; int b; };\nstatic long take(int n, ...)\n{\n    __builtin_va_list ap;\n    __builtin_va_start(ap, n);\n    long a = __builtin_va_arg(ap, struct wide).a;\n    __builtin_va_end(ap);\n    return a + n;\n}\nlong run(long x)\n{\n    return take(1, x);\n}\n",
    },
    {
        // (#4252: a 128-bit integer for a parameter of another scalar type is converted first, as an assignment's value
        // is; a constant the conversion changes is clang's -Wconstant-conversion, which the full pipeline gives.)
        .name = "a 128-bit constant passed for a long parameter that the conversion changes (#4252)",
        .source = "static long take(long v)\n{\n    return v;\n}\nlong run(long x)\n{\n    return take((__int128)1 << 70) + x;\n}\n",
        .reason = "an integer constant an implicit conversion changes (-Wconstant-conversion)",
        .loud = true,
    },
    {
        .name = "a 128-bit integer passed for a pointer parameter (#4252)",
        .source = "static long take(char* p)\n{\n    return p != 0;\n}\nlong run(long x)\n{\n    __int128 w = x;\n    return take(w);\n}\n",
        .reason = "an integer made a pointer without a cast (-Wint-conversion)",
    },
    {
        .name = "a 128-bit integer passed for a complex parameter (#4252)",
        .source = "static long take(_Complex double z)\n{\n    return (long)z;\n}\nlong run(long x)\n{\n    __int128 w = x;\n    return take(w);\n}\n",
        .reason = "an argument of a type the path doesn't pass",
    },
    {
        // A record of 16 bytes with a __float128 in it (#4096): SSE and SSEUP, a vector register's where clang passes
        // and returns it, and no class of the path's, which made it memory's (a caller read zeros, a callee crashed).
        .name = "an argument that is a record of one __float128",
        .source = "struct quad { __float128 v; };\nextern long take(struct quad q);\nstruct quad g;\nlong run(long x)\n{\n    return take(g) + x;\n}\n",
        .reason = "an argument of a type the path doesn't pass",
    },
    {
        .name = "a parameter that is a record of one __float128",
        .source = "struct quad { __float128 v; };\nlong take(struct quad q) { return sizeof(q); }\nlong run(long x)\n{\n    return x;\n}\n",
        .reason = "a parameter of an incomplete record type, or of one the path doesn't class",
    },
    {
        .name = "a function that returns a record of one __float128",
        .source = "struct quad { __float128 v; };\nstruct quad g;\nstruct quad make(void) { return g; }\nlong run(long x)\n{\n    return x;\n}\n",
        .reason = "a function whose result's type the path doesn't return",
    },
    {
        .name = "a call whose result is a record of one __float128",
        .source = "struct quad { __float128 v; };\nextern struct quad make(void);\nstruct quad g;\nlong run(long x)\n{\n    g = make();\n    return x;\n}\n",
        .reason = "a call whose result's type the path doesn't return",
    },
    {
        .name = "va_arg of a record of one __float128",
        .source = "struct quad { __float128 v; };\nstruct quad g;\nstatic long take(int n, ...)\n{\n    __builtin_va_list ap;\n    __builtin_va_start(ap, n);\n    g = __builtin_va_arg(ap, struct quad);\n    __builtin_va_end(ap);\n    return n;\n}\nlong run(long x)\n{\n    return take((int)x);\n}\n",
        .reason = "va_arg of a type the path doesn't fetch",
    },
    {
        .name = "an argument that is a record of an array of one __float128",
        .source = "struct quads { __float128 v[1]; };\nextern long take(struct quads q);\nstruct quads g;\nlong run(long x)\n{\n    return take(g) + x;\n}\n",
        .reason = "an argument of a type the path doesn't pass",
    },
    {
        .name = "an argument that is a record around a record of one __float128",
        .source = "struct quad { __float128 v; };\nstruct holder { struct quad q; };\nextern long take(struct holder h);\nstruct holder g;\nlong run(long x)\n{\n    return take(g) + x;\n}\n",
        .reason = "an argument of a type the path doesn't pass",
    },
    {
        // INTEGER, then SSEUP alone, which is SSE: a general register and a vector one.
        .name = "an argument that is a union of a __float128 and a long",
        .source = "union either { __float128 v; long l; };\nextern long take(union either e);\nlong run(long x)\n{\n    union either e;\n    e.l = x;\n    return take(e);\n}\n",
        .reason = "an argument of a type the path doesn't pass",
    },
    {
        // SSE, then SSEUP merged with SSE: two vector registers.
        .name = "a parameter that is a union of a __float128 and two doubles",
        .source = "union either { __float128 v; double d[2]; };\nlong take(union either e) { return (long)e.d[1]; }\nlong run(long x)\n{\n    return x;\n}\n",
        .reason = "a parameter of an incomplete record type, or of one the path doesn't class",
    },
    {
        .name = "a designator in a scalar's compound literal",
        .source = "long run(long x)\n{\n    return (int){ [0] = (int)x };\n}\n",
    },
    {
        .name = "a second element in a scalar's compound literal",
        .source = "long run(long x)\n{\n    return (int){ (int)x, 2 };\n}\n",
    },
    {
        .name = "a storage class after a record defined in a type name",
        .source = "long run(long x)\n{\n    return (long)sizeof(struct { int a; } static) + x;\n}\n",
    },
    {
        .name = "a record defined in a parameter's type",
        .source = "static long first(struct inner { long a; } p) { return p.a; }\nlong run(long x)\n{\n    return x;\n}\n",
    },
    {
        .name = "a record defined in a type name after a qualifier",
        .source = "long run(long x)\n{\n    return ((const struct { long a; }){ x }).a;\n}\n",
    },
    {
        .name = "a conditional of a __float128 first arm and a long double second one",
        .source = "long run(long x)\n{\n    long double v = x;\n    __float128 q = x;\n    return (long)(x > 2 ? q : v);\n}\n",
    },
    {
        .name = "an undeclared name",
        .source = "long run(long x)\n{\n    return x + missing;\n}\n",
    },
    {
        .name = "a missing semicolon",
        .source = "long run(long x)\n{\n    long y = x\n    return y;\n}\n",
    },
    {
        .name = "an #error",
        .source = "#error stop here\nlong run(long x)\n{\n    return x;\n}\n",
    },
    {
        .name = "an unterminated comment",
        .source = "long run(long x)\n{\n    return x;\n}\n/* no end\n",
    },
    {
        .name = "an unterminated conditional",
        .source = "#if 1\nlong run(long x)\n{\n    return x;\n}\n",
    },
    {
        .name = "an include that is not there",
        .source = "#include \"buster_tape_test_no_such_file.h\"\nlong run(long x)\n{\n    return x;\n}\n",
    },
    {
        .name = "a member that is not there",
        .source = "struct S\n{\n    long a;\n};\nlong run(long x)\n{\n    struct S s = { x };\n    return s.b;\n}\n",
    },
    {
        .name = "an unbalanced brace",
        .source = "long run(long x)\n{\n    if (x)\n    {\n        return 1;\n    return x;\n}\n",
    },
    {
        .name = "a _Pragma that pops a macro's definition",
        .source = "#define K 1\n#pragma push_macro(\"K\")\n#undef K\n#define K 2\n#define RESTORE _Pragma(\"pop_macro(\\\"K\\\")\")\nlong run(long x)\n{\n    RESTORE\n    return x + K;\n}\n",
    },
    {
        // (The scan of a skipped group starts at the #if line's newline: the `/` is its first block's last byte.)
        .name = "a comment opened across a line splice and two of a skipped group's blocks",
        .source = "#if 0\nxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx /\\\n* comment\n#else\n#define K 5\n/*\n*/\n#endif\n#ifndef K\n#define K 1\n#endif\nlong run(long x)\n{\n    return x + K;\n}\n",
    },
    {
        .name = "a raw string that starts across two of a skipped group's blocks",
        .source = "#if 0\n                                                              R\"x(INTEGER\"\n#else\n#endif\nlong run(long x)\n{\n    return x;\n}\n",
    },
    {
        .name = "a complex type",
        .source = "long run(long x)\n{\n    double _Complex z = x;\n    return (long)__real__ z;\n}\n",
    },
    {
        .name = "a typedef array of complex integers whose layout is unknown",
        .source = "typedef _Complex short C;\nstruct S { char c; C value[2]; char d; };\nlong run(long x) { return x + sizeof(struct S); }\n",
        .reason = "an array of a type that has no objects",
    },
    {
        .name = "a member declared with the atomic qualifier",
        .source = "struct S { char c; _Atomic int value; char d; };\nlong run(long x) { return x + sizeof(struct S); }\n",
        .reason = "a member of a type that has no objects",
    },
    {
        .name = "an atomic pointer member through a typedef",
        .source = "typedef _Atomic(char *) P;\nstruct S { char c; P value; char d; };\nlong run(long x) { return x + sizeof(struct S); }\n",
        .reason = "a member of a type that has no objects",
    },
    {
        .name = "a _Float16 member of unknown layout",
        .source = "union U { char c; _Float16 value; };\nlong run(long x) { return x + sizeof(union U); }\n",
        .reason = "a member of a type that has no objects",
    },
    {
        .name = "a packed __bf16 member of unknown layout",
        .source = "struct __attribute__((packed)) S { char c; __bf16 value; char d; };\nlong run(long x) { return x + sizeof(struct S); }\n",
        .reason = "a member of a type that has no objects",
    },
    {
        .name = "a vector_size attribute on a member (only a typedef's makes a vector)",
        .source = "struct S { int v __attribute__((vector_size(16))); };\nlong run(long x)\n{\n    struct S s;\n    (void)s;\n    return x;\n}\n",
    },
    {
        .name = "a vector_size attribute with a mode attribute (the element's type would be the mode's)",
        .source = "typedef int v4qi __attribute__((mode(QI), vector_size(4)));\nlong run(long x)\n{\n    return x + (long)sizeof(v4qi);\n}\n",
    },
    {
        .name = "inline assembly that moves to another section (#4247)",
        .source = "long run(long x)\n{\n    __asm__ __volatile__(\".pushsection .rodata.tape_test\\n\\t.byte 1\\n\\t.popsection\\n\\tnop\");\n    return x;\n}\n",
        .reason = "inline assembly with directives the path doesn't place",
    },
    {
        .name = "a packed bit-field across more than eight bytes",
        .source = "#pragma pack(push, 1)\nstruct S { unsigned char c : 7; unsigned long long v : 64; };\n#pragma pack(pop)\nlong run(long x)\n{\n    struct S s = { 0 };\n    s.v = (unsigned long long)x;\n    return (long)s.v;\n}\n",
        .reason = "more than eight bytes",
    },
    {
        .name = "a compound literal in a static object's initializer",
        .source = "static int* p = (int[]){ 1, 2 };\nlong run(long x)\n{\n    return x + p[0];\n}\n",
    },
    {
        .name = "a for statement inside a statement expression",
        .source = "long run(long x)\n{\n    return ({ long s = 0; for (long i = 0; i < x; i++) s += i; s; });\n}\n",
    },
    {
        .name = "an assignment in sizeof's operand (-Wunevaluated-expression)",
        .source = "long run(long x)\n{\n    return x + (long)sizeof(x = 1);\n}\n",
    },
    {
        .name = "an increment in a statement expression in __alignof__'s operand (-Wunevaluated-expression)",
        .source = "long run(long x)\n{\n    return x + (long)__alignof__(({ x++; 1; }));\n}\n",
    },
    {
        .name = "an extern array compared with null, its address loaded through the GOT (-Wtautological-pointer-compare)",
        .source = "extern int table[];\nlong run(long x)\n{\n    return x + (table != 0);\n}\n",
        .reason = "-Wtautological-pointer-compare",
        .loud = true,
    },
    {
        .name = "a char compared with a constant it can't hold (-Wtautological-constant-out-of-range-compare)",
        .source = "long run(long x)\n{\n    signed char c = (signed char)x;\n    return c == 300;\n}\n",
        .loud = true,
    },
    {
        .name = "an int constant made a short (-Wconstant-conversion)",
        .source = "long run(long x)\n{\n    short s = 70000;\n    return x + s;\n}\n",
        .loud = true,
    },
    {
        .name = "a decimal constant made a signed char of its width, which clang takes for no bit pattern (-Wconstant-conversion)",
        .source = "long run(long x)\n{\n    signed char c = 226;\n    return x + c;\n}\n",
        .reason = "-Wconstant-conversion",
        .loud = true,
    },
    {
        .name = "a hexadecimal constant an operation made, made a signed char of its width (-Wconstant-conversion)",
        .source = "long run(long x)\n{\n    signed char c = 0xe2 + 0;\n    return x + c;\n}\n",
        .reason = "-Wconstant-conversion",
        .loud = true,
    },
    {
        .name = "a character's 0 made a pointer, a static table's entry of one token (-Wnon-literal-null-conversion)",
        .source = "static char* table[] = { 0, '\\0' };\nlong run(long x)\n{\n    return x + (table[1] == 0);\n}\n",
        .reason = "-Wnon-literal-null-conversion",
    },
    {
        .name = "a hexadecimal constant wider than the signed char it is made (-Wconstant-conversion)",
        .source = "long run(long x)\n{\n    signed char c = 0x1e2;\n    return x + c;\n}\n",
        .reason = "-Wconstant-conversion",
        .loud = true,
    },
    {
        .name = "a decimal constant as wide as a signed char in a list whose braces are elided, which clang's context reads at the list's first element (#4514, -Wconstant-conversion)",
        .source = "struct S { signed char a, b; };\nstatic struct S s[] = { 1, 226 };\nlong run(long x)\n{\n    return x + s[0].b;\n}\n",
        .reason = "-Wconstant-conversion",
        .loud = true,
    },
    {
        .name = "a decimal constant as wide as a signed char in an inner array whose braces are elided (#4514, -Wconstant-conversion)",
        .source = "static signed char t[2][2] = { 1, 226, 3, 4 };\nlong run(long x)\n{\n    return x + t[0][1];\n}\n",
        .reason = "-Wconstant-conversion",
        .loud = true,
    },
    {
        .name = "a decimal constant as wide as a signed char member of a member record whose braces are elided (#4514, -Wconstant-conversion)",
        .source = "struct O { struct I { signed char a; } i; };\nstatic struct O o = { 226 };\nlong run(long x)\n{\n    return x + o.i.a;\n}\n",
        .reason = "-Wconstant-conversion",
        .loud = true,
    },
    {
        .name = "a decimal constant as wide as a signed char an anonymous record's member takes without braces (#4514, -Wconstant-conversion)",
        .source = "struct S { struct { signed char x; }; };\nstatic struct S s = { 200 };\nlong run(long x)\n{\n    return x + s.x;\n}\n",
        .reason = "-Wconstant-conversion",
        .loud = true,
    },
    {
        .name = "a decimal constant as wide as a signed char that a designator of two steps puts in its sub-object (#4514, -Wconstant-conversion)",
        .source = "struct S { signed char a, b; };\nstatic struct S s[2] = { [1].b = 226 };\nlong run(long x)\n{\n    return x + s[1].b;\n}\n",
        .reason = "-Wconstant-conversion",
        .loud = true,
    },
    {
        .name = "a decimal constant as wide as a signed char that a member designator gives a record without braces (#4514, -Wconstant-conversion)",
        .source = "struct O { struct I { signed char c; } in; };\nstatic struct O o = { .in = 226 };\nlong run(long x)\n{\n    return x + o.in.c;\n}\n",
        .reason = "-Wconstant-conversion",
        .loud = true,
    },
    {
        .name = "a decimal constant as wide as a signed char, a local's element whose record's braces are elided (#4514, -Wconstant-conversion)",
        .source = "long run(long x)\n{\n    struct S { signed char a, b; } s[] = { x, 226 };\n    return x + s[0].b;\n}\n",
        .reason = "-Wconstant-conversion",
        .loud = true,
    },
    {
        .name = "a decimal constant as wide as a signed char, a compound literal's element whose record's braces are elided (#4514, -Wconstant-conversion)",
        .source = "struct S { signed char a, b; };\nlong run(long x)\n{\n    struct S* p = (struct S[]){ 1, 226 };\n    return x + p->b;\n}\n",
        .reason = "-Wconstant-conversion",
        .loud = true,
    },
    {
        .name = "a decimal constant as wide as a signed char that a comma makes a brace's element, which clang checks at the comma (#4514, -Wconstant-conversion)",
        .source = "static long g(void)\n{\n    return 1;\n}\nlong run(long x)\n{\n    signed char t[] = { ((g(), 226)) };\n    return x + t[0];\n}\n",
        .reason = "-Wconstant-conversion",
        .loud = true,
    },
    {
        .name = "a decimal constant as wide as a short, a brace's own element: only a character type is quiet there (#4514, -Wconstant-conversion)",
        .source = "static short t[] = { 1, 40000 };\nlong run(long x)\n{\n    return x + t[1];\n}\n",
        .reason = "-Wconstant-conversion",
        .loud = true,
    },
    {
        .name = "a decimal constant wider than a brace's own signed char element (#4514, -Wconstant-conversion)",
        .source = "long run(long x)\n{\n    signed char t[] = { 1, 256 };\n    return x + t[1];\n}\n",
        .reason = "-Wconstant-conversion",
        .loud = true,
    },
    {
        .name = "a negative constant wider than a brace's own signed char element (#4514, -Wconstant-conversion)",
        .source = "static signed char t[] = { 1, -129 };\nlong run(long x)\n{\n    return x + t[1];\n}\n",
        .reason = "-Wconstant-conversion",
        .loud = true,
    },
    {
        .name = "a decimal constant as wide as a signed char in a scalar's braces inside a list: clang's conversion is quiet there, but it warns of the braces (-Wbraced-scalar-init), which the path doesn't say; under -w it is written, as a listed value (#4514, #4531)",
        .source = "struct S { signed char a; };\nstatic struct S s = { { 200 } };\nlong run(long x)\n{\n    return x + s.a;\n}\n",
        .reason = "a scalar member or element in braces of its own (-Wbraced-scalar-init)",
        .loud = true,
    },
    {
        .name = "a narrowing value inside a group of signed char initializers (256: a brace's own element takes 255 quietly, #4514)",
        .source = "signed char bytes[] = { 0,1,2,3,4,5,6,7,256,9,10,11,12,13,14,15, };\n",
        .loud = true,
    },
    {
        .name = "a value as wide as a signed char inside a group of sixteen whose list's braces are elided (-Wconstant-conversion, #4514)",
        .source = "signed char rows[2][16] = { 0,1,2,3,4,5,6,7,128,9,10,11,12,13,14,15, };\n",
        .reason = "-Wconstant-conversion",
        .loud = true,
    },
    {
        .name = "a decimal constant made a signed char of its width as the eighth argument, the first on the stack (-Wconstant-conversion)",
        .source = "static long f(int a, int b, int c, int d, int e, int g, int h, signed char x)\n{\n    return a + b + c + d + e + g + h + x;\n}\n"
                  "long run(long x)\n{\n    return x + f(1, 2, 3, 4, 5, 6, 7, 226);\n}\n",
        .reason = "-Wconstant-conversion",
        .loud = true,
    },
    {
        .name = "a decimal constant made a signed char of its width as the ninth argument, after a bit pattern on the stack (-Wconstant-conversion)",
        .source = "static long f(int a, int b, int c, int d, int e, int g, int h, signed char x, signed char y)\n{\n    return a + b + c + d + e + g + h + x + y;\n}\n"
                  "long run(long x)\n{\n    return x + f(1, 2, 3, 4, 5, 6, 7, 0xe2, 226);\n}\n",
        .reason = "-Wconstant-conversion",
        .loud = true,
    },
    {
        .name = "a decimal constant made a short of its width as the sixteenth argument, past the arguments' own marks, after bit patterns (-Wconstant-conversion)",
        .source = "static long f(int a, int b, int c, int d, int e, int g, int h, int i, int j, int k, int l, int m, int n, int o, short p, short q)\n{\n    return a + b + c + d + e + g + h + i + j + k + l + m + n + o + p + q;\n}\n"
                  "long run(long x)\n{\n    return x + f(1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 0x8000, 40000);\n}\n",
        .reason = "-Wconstant-conversion",
        .loud = true,
    },
    {
        .name = "a narrowing value inside a group of unsigned short initializers",
        .source = "unsigned short words[] = { 0,1,2,3,4,5,6,7,65536,9,10,11,12,13,14,15, };\n",
        .loud = true,
    },
    {
        .name = "a byte after a full array of sixteen elements",
        .source = "unsigned char bytes[16] = { 0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16 };\n",
    },
    {
        .name = "an assignment of a const record's member through a pointer",
        .source = "struct S { long value; };\nstatic void set(const struct S* p, long x)\n{\n    p->value = x;\n}\nlong run(long x)\n{\n    struct S s = { 0 };\n    set(&s, x);\n    return s.value;\n}\n",
    },
    {
        .name = "an increment of a const array's element",
        .source = "static const long table[2] = { 1, 2 };\nlong run(long x)\n{\n    return x + table[1]++;\n}\n",
    },
    {
        .name = "an assignment to a local const pointer",
        .source = "int x; void f(void) { int* const p = &x; p = 0; }\n",
        .reason = "const object",
    },
    {
        .name = "a compound assignment to a const pointer",
        .source = "void f(int* const p) { p += 1; }\n",
        .reason = "const object",
    },
    {
        .name = "a postfix increment of a const pointer",
        .source = "void f(char* const p) { p++; }\n",
        .reason = "const object",
    },
    {
        .name = "a prefix decrement of a const pointer reached through a pointer",
        .source = "void f(int* const* p) { --*p; }\n",
        .reason = "const object",
    },
    {
        .name = "an assignment to a global const pointer",
        .source = "int* const p = 0; void f(void) { p = 0; }\n",
        .reason = "const object",
    },
    {
        .name = "an assignment to a const pointer parameter",
        .source = "void f(int* const p) { p = 0; }\n",
        .reason = "const object",
    },
    {
        .name = "an assignment to a const pointer qualified through a typedef",
        .source = "typedef int* P; const P p = 0; void f(void) { p = 0; }\n",
        .reason = "const object",
    },
    {
        .name = "an assignment to a record with a const member",
        .source = "struct S { const int x; }; struct S a, b; void f(void) { a = b; }\n",
        .reason = "record with a const member",
    },
    {
        .name = "an indirect assignment to a record with a nested const member",
        .source = "struct S { const int x; }; struct T { struct S s; }; void f(struct T* a, struct T* b) { *a = *b; }\n",
        .reason = "record with a const member",
    },
    {
        .name = "an assignment to a record with a const array element",
        .source = "struct S { const int xs[2]; }; void f(struct S* a, struct S* b) { *a = *b; }\n",
        .reason = "record with a const member",
    },
    {
        .name = "an assignment to a record containing a multidimensional array of records with a const pointer member",
        .source = "union U { int* const p; long x; }; struct S { union U a[2][2]; }; void f(struct S* a, struct S* b) { *a = *b; }\n",
        .reason = "record with a const member",
    },
    {
        .name = "an assignment to a record with a const bit-field in an anonymous union",
        .source = "struct S { union { const unsigned x : 1; unsigned y; }; }; void f(struct S* a, struct S* b) { *a = *b; }\n",
        .reason = "record with a const member",
    },
    {
        .name = "a pointer to const passed where a pointer to non-const is (-Wincompatible-pointer-types-discards-qualifiers)",
        .source = "static long first(long* p)\n{\n    return *p;\n}\nlong run(long x)\n{\n    const long y = x;\n    return first(&y);\n}\n",
        .loud = true,
    },
    {
        .name = "a const array made a pointer to non-const (-Wincompatible-pointer-types-discards-qualifiers)",
        .source = "static const long table[2] = { 1, 2 };\nlong run(long x)\n{\n    long* p = table;\n    return x + p[1];\n}\n",
        .loud = true,
    },
    {
        .name = "a nested pointer's const dropped (-Wincompatible-pointer-types-discards-qualifiers)",
        .source = "long run(long x)\n{\n    const long* a = &x;\n    const long** b = &a;\n    long** c = b;\n    return **c;\n}\n",
    },
    {
        .name = "a pointer conversion dropping its volatile target qualifier",
        .source = "int* f(volatile int* p) { return p; }\n",
        .reason = "-Wincompatible-pointer-types-discards-qualifiers",
        .loud = true,
    },
    {
        .name = "a volatile record's member's address returned as a pointer to non-volatile (-Wincompatible-pointer-types-discards-qualifiers)",
        .source = "struct S\n{\n    unsigned value;\n};\nstatic unsigned* address(volatile struct S* p)\n{\n    return &p->value;\n}\nlong run(long x)\n{\n    struct S s = { 1 };\n    return x + *address(&s);\n}\n",
        .reason = "-Wincompatible-pointer-types-discards-qualifiers",
        .loud = true,
    },
    {
        .name = "a volatile array passed for a void * (-Wincompatible-pointer-types-discards-qualifiers)",
        .source = "void* memset(void* p, int c, unsigned long n);\nstatic volatile char buffer[8];\nlong run(long x)\n{\n    memset(buffer, 0, 8);\n    return x;\n}\n",
        .reason = "-Wincompatible-pointer-types-discards-qualifiers",
        .loud = true,
    },
    {
        .name = "a conditional of a pointer to volatile and one to non-volatile made the latter (-Wincompatible-pointer-types-discards-qualifiers)",
        .source = "long run(long x)\n{\n    volatile long v = x;\n    long* p = x > 0 ? &v : &x;\n    return *p;\n}\n",
        .reason = "-Wincompatible-pointer-types-discards-qualifiers",
        .loud = true,
    },
    {
        .name = "a conditional whose second arm points to volatile, made a pointer to non-volatile (-Wincompatible-pointer-types-discards-qualifiers)",
        .source = "long run(long x)\n{\n    volatile long v = x;\n    long* p = x > 0 ? &x : &v;\n    return *p;\n}\n",
        .reason = "-Wincompatible-pointer-types-discards-qualifiers",
        .loud = true,
    },
    {
        .name = "a constant conditional whose other arm points to volatile, made a pointer to non-volatile (-Wincompatible-pointer-types-discards-qualifiers)",
        .source = "long run(long x)\n{\n    volatile long v = x;\n    long* p = 1 ? &x : &v;\n    return *p;\n}\n",
        .reason = "-Wincompatible-pointer-types-discards-qualifiers",
        .loud = true,
    },
    {
        .name = "a nested pointer's volatile dropped (-Wincompatible-pointer-types-discards-qualifiers)",
        .source = "long run(long x)\n{\n    volatile long* a = &x;\n    volatile long** b = &a;\n    long** c = b;\n    return **c;\n}\n",
        .reason = "-Wincompatible-pointer-types-discards-qualifiers",
    },
    {
        .name = "a const volatile object's address made a pointer to const alone (-Wincompatible-pointer-types-discards-qualifiers)",
        .source = "static const volatile long table[2] = { 1, 2 };\nlong run(long x)\n{\n    const long* p = table;\n    return x + p[1];\n}\n",
        .reason = "-Wincompatible-pointer-types-discards-qualifiers",
        .loud = true,
    },
    {
        .name = "a volatile record's array member returned as a pointer to non-volatile (-Wincompatible-pointer-types-discards-qualifiers)",
        .source = "struct S\n{\n    long a[2];\n};\nstatic long* first(volatile struct S* s)\n{\n    return s->a;\n}\nlong run(long x)\n{\n    struct S s = { { 1, 2 } };\n    return x + *first(&s);\n}\n",
        .reason = "-Wincompatible-pointer-types-discards-qualifiers",
        .loud = true,
    },
    {
        .name = "an indirect pointer's own const discarded by a conversion",
        .source = "int** f(int* const* p) { return p; }\n",
        .reason = "-Wincompatible-pointer-types-discards-qualifiers",
        .loud = true,
    },
    {
        .name = "two function pointers whose parameter types differ in a volatile target qualifier",
        .source = "void f(int (*p)(int*), int (*q)(volatile int*)) { p = q; }\n",
        .reason = "pointer's conversion between types",
    },
    {
        .name = "a block declaration changes a pointer parameter's volatile target qualification",
        .source = "int f(volatile int*);\nlong run(long n) { int f(int*); return n; }\n",
        .reason = "conflicts",
    },
    {
        .name = "a const pointer above the second level",
        .source = "int*** const p = 0;\n",
        .reason = "qualified pointer above the second level",
    },
    {
        .name = "a format attribute's function: %d given a string (-Wformat)",
        .source = "__attribute__((format(printf, 1, 2))) int say(const char* format, ...);\nlong run(long x)\n{\n    say(\"%d\\n\", \"x\");\n    return x;\n}\n",
        .loud = true,
    },
    {
        .name = "a format attribute's function given a long for %d (-Wformat)",
        .source = "__attribute__((format(printf, 1, 2))) int say(const char* format, ...);\nlong run(long x)\n{\n    say(\"%d\", x);\n    return x;\n}\n",
        .loud = true,
    },
    {
        .name = "a format attribute's function given a long long expression for %lx (-Wformat)",
        .source = "__attribute__((format(printf, 1, 2))) int say(const char* format, ...);\nlong run(long x)\n{\n    say(\"%lx\", (unsigned)x + 0ULL);\n    return x;\n}\n",
        .reason = "-Wformat",
        .loud = true,
    },
    {
        .name = "a format attribute's function: a format that isn't a literal, without data arguments (-Wformat-security)",
        .source = "__attribute__((format(printf, 1, 2))) int say(const char* format, ...);\nlong run(long x)\n{\n    const char* f = \"hi\";\n    say(f);\n    return x;\n}\n",
        .loud = true,
    },
    {
        .name = "a format attribute's function: %hhd given a short (-Wformat, #4725)",
        .source = "__attribute__((format(printf, 1, 2))) int say(const char* format, ...);\nlong run(long x)\n{\n    say(\"%hhd\", (short)x);\n    return x;\n}\n",
        .reason = "a format's conversion of a data argument of another type (-Wformat)",
        .loud = true,
    },
    {
        .name = "a format attribute's function: %lc given a _Bool (-Wformat, #4725)",
        .source = "__attribute__((format(printf, 1, 2))) int say(const char* format, ...);\nlong run(long x)\n{\n    say(\"%lc\", (_Bool)x);\n    return x;\n}\n",
        .reason = "a format's conversion of a data argument of another type (-Wformat)",
        .loud = true,
    },
    {
        .name = "a format attribute's function: %c given a _Bool bit-field (-Wformat, #4725)",
        .source = "__attribute__((format(printf, 1, 2))) int say(const char* format, ...);\nlong run(long x)\n{\n    struct { _Bool b : 1; } s = { 1 };\n    say(\"%c\", s.b);\n    return x;\n}\n",
        .reason = "a format's conversion of a data argument of another type (-Wformat)",
        .loud = true,
    },
    {
        .name = "a format attribute's function: %d given a bit-field declared long (-Wformat, #4725)",
        .source = "__attribute__((format(printf, 1, 2))) int say(const char* format, ...);\nlong run(long x)\n{\n    struct { long a : 33; } s = { 1 };\n    say(\"%d\", s.a);\n    return x;\n}\n",
        .reason = "a format's conversion of a data argument of another type (-Wformat)",
        .loud = true,
    },
    {
        .name = "a format attribute's function: %n given a pointer to a const int (-Wformat, #4725)",
        .source = "__attribute__((format(printf, 1, 2))) int say(const char* format, ...);\nlong run(long x)\n{\n    const int c = 0;\n    say(\"%n\", &c);\n    return x;\n}\n",
        .reason = "a format's conversion of a data argument of another type (-Wformat)",
        .loud = true,
    },
    {
        .name = "a format attribute's function: a cast string literal as the format (-Wformat, #4725)",
        .source = "__attribute__((format(printf, 1, 2))) int say(const char* format, ...);\nlong run(long x)\n{\n    say((const char*)\"%d\", x);\n    return x;\n}\n",
        .reason = "a format made from a string literal",
        .loud = true,
    },
    {
        .name = "a format attribute's function: a constant conditional's literal arm as the format (-Wformat, #4725)",
        .source = "__attribute__((format(printf, 1, 2))) int say(const char* format, ...);\nlong run(long x)\n{\n    say(1 ? \"%d\" : \"%ld\", x);\n    return x;\n}\n",
        .reason = "a format made from a string literal",
        .loud = true,
    },
    {
        .name = "a format attribute's function: a conditional of a literal and a null pointer as the format (-Wformat, #4725)",
        .source = "__attribute__((format(printf, 1, 2))) int say(const char* format, ...);\nlong run(long x)\n{\n    say(x ? \"%d\" : 0, x);\n    return x;\n}\n",
        .reason = "a format made from a string literal",
        .loud = true,
    },
    {
        .name = "a format attribute's function: a conditional of a pointer and a literal as the format (-Wformat, #4725)",
        .source = "__attribute__((format(printf, 1, 2))) int say(const char* format, ...);\nlong run(long x)\n{\n    const char* f = \"%ld\";\n    say(x ? f : \"%d\", x);\n    return x;\n}\n",
        .reason = "a format made from a string literal",
        .loud = true,
    },
    {
        .name = "a format attribute on a pointer to a function, called with a long for %d (-Wformat, #4725)",
        .source = "void (*say)(const char* format, ...) __attribute__((format(printf, 1, 2)));\nlong run(long x)\n{\n    say(\"%d\", x);\n    return x;\n}\n",
        .reason = "a format's conversion of a data argument of another type (-Wformat)",
        .loud = true,
    },
    {
        .name = "a format attribute on a block's pointer to a function (-Wformat, #4725)",
        .source = "long run(long x)\n{\n    void (*say)(const char* format, ...) __attribute__((format(printf, 1, 2))) = 0;\n    if (x < 0)\n        say(\"%d\", x);\n    return x;\n}\n",
        .reason = "a format attribute on a block's pointer to a function",
        .loud = true,
    },
    {
        .name = "a format attribute on a parameter, a pointer to a function (-Wformat, #4725)",
        .source = "static long call(void (*say)(const char* format, ...) __attribute__((format(printf, 1, 2))), long x)\n{\n    if (x < 0)\n        say(\"%d\", x);\n    return x;\n}\nlong run(long x)\n{\n    return call(0, x);\n}\n",
        .reason = "a format attribute on a parameter",
        .loud = true,
    },
    {
        .name = "an attribute declared after its symbol's definition (-Wignored-attributes)",
        .source = "long value = 3;\nextern long value __attribute__((used));\nlong run(long x)\n{\n    return x + value;\n}\n",
    },
    {
        // (The compiler's own sources had two, c_tape_values.c's and c_tape_builtins.c's, which #4252 took away.)
        .name = "noinline declared again after its noinline definition, which clang takes and the path leaves (#4252)",
        .source = "static __attribute__((noinline)) long f(long x)\n{\n    return x;\n}\nstatic __attribute__((noinline)) long f(long x);\nlong run(long x)\n{\n    return f(x);\n}\n",
        .reason = "an attribute declared after its symbol's definition (-Wignored-attributes)",
    },
    {
        .name = "an asm label declared after a definition (#4252)",
        .source = "long f(long x)\n{\n    return x;\n}\nlong f(long x) __asm__(\"f\");\nlong run(long x)\n{\n    return f(x);\n}\n",
        .reason = "an attribute declared after its symbol's definition (-Wignored-attributes)",
    },
    {
        .name = "_Noreturn declared after a definition, which clang takes and the path leaves (#4252)",
        .source = "static void f(void)\n{\n    for (;;)\n    {\n    }\n}\nstatic _Noreturn void f(void);\nlong run(long x)\n{\n    if (x == 99)\n    {\n        f();\n    }\n    return x;\n}\n",
        .reason = "an attribute declared after its symbol's definition (-Wignored-attributes)",
    },
    {
        .name = "a stdcall attribute, which x86-64 ignores (-Wignored-attributes)",
        .source = "long run(long x) __attribute__((stdcall));\nlong run(long x)\n{\n    return x;\n}\n",
    },
    {
        .name = "a _Static_assert with no message before C23 (-Wc23-extensions, #4744)",
        .source = "_Static_assert(1, \"ok\");\n_Static_assert(1);\nlong run(long x)\n{\n    return x;\n}\n",
        .reason = "a _Static_assert with no message before C23 (-Wc23-extensions)",
        .loud = true,
    },
    {
        .name = "a qualifier on a function type (-Wignored-qualifiers, #4744)",
        .source = "typedef long F(long);\ntypedef const F G;\nlong run(long x)\n{\n    return x;\n}\n",
        .reason = "a qualifier on a function type (-Wignored-qualifiers)",
        .loud = true,
    },
    {
        .name = "a packed attribute on an object (-Wignored-attributes, #4744)",
        .source = "long __attribute__((packed)) value = 3;\nlong run(long x)\n{\n    return x + value;\n}\n",
        .reason = "a packed attribute on something that isn't a record or a member (-Wignored-attributes)",
        .loud = true,
    },
    {
        .name = "a packed attribute on a parameter (-Wignored-attributes, #4744)",
        .source = "static long take(long __attribute__((packed)) p)\n{\n    return p;\n}\nlong run(long x)\n{\n    return take(x);\n}\n",
        .reason = "a packed attribute on something that isn't a record or a member (-Wignored-attributes)",
        .loud = true,
    },
    {
        .name = "a declaration after a label before C23 (-Wc23-extensions, #4744)",
        .source = "long run(long x)\n{\n    goto done;\ndone:\n    long y = x + 1;\n    return y;\n}\n",
        .reason = "a declaration after a label (-Wc23-extensions)",
        .loud = true,
    },
    {
        .name = "a declaration after a case before C23 (-Wc23-extensions, #4744)",
        .source = "long run(long x)\n{\n    switch (x)\n    {\n    case 1:\n        long y = x + 1;\n        return y;\n    default:\n        return x;\n    }\n}\n",
        .reason = "a declaration after a label (-Wc23-extensions)",
        .loud = true,
    },
    {
        .name = "a label at a compound's end before C23 (-Wc23-extensions, #4744)",
        .source = "static void finish(long x)\n{\n    if (x == 0)\n    {\n        return;\n    }\ndone:\n}\nlong run(long x)\n{\n    finish(x);\n    return x;\n}\n",
        .reason = "a label at the end of a compound statement (-Wc23-extensions)",
        .loud = true,
    },
    {
        .name = "a null pointer constant for a nonnull parameter (-Wnonnull)",
        .source = "static long first(long a, long* p) __attribute__((nonnull(2)));\nstatic long first(long a, long* p)\n{\n    return a + (p != 0);\n}\nlong run(long x)\n{\n    return first(x, 0);\n}\n",
        .loud = true,
    },
    {
        .name = "arguments passed to a function without a prototype (-Wdeprecated-non-prototype)",
        .source = "long twice();\nlong run(long x)\n{\n    return twice(x);\n}\nlong twice(long y)\n{\n    return y * 2;\n}\n",
        .reason = "arguments passed to a function without a prototype (-Wdeprecated-non-prototype)",
        .loud = true,
    },
    {
        .name = "a function declared without a prototype and with parameters (-Wdeprecated-non-prototype)",
        .source = "static long twice();\nstatic long twice(long y)\n{\n    return y * 2;\n}\nlong run(long x)\n{\n    return x + twice;\n}\n",
        .reason = "a function declared without a prototype and with parameters (-Wdeprecated-non-prototype)",
        .loud = true,
        .quiet_reason = "pointer",
    },
    {
        .name = "an empty-parameter function definition conflicting with a prototype with parameters (#4641)",
        .source = "int f(int);\nint f()\n{\n    return 1;\n}\nlong run(long x)\n{\n    return x;\n}\n",
        .reason = "an empty-parameter function definition conflicts with a prototype with parameters",
    },
    {
        .name = "a shift of constants as a constant conditional's truth (-Wtautological-constant-compare)",
        .source = "long run(long x)\n{\n    return x + ((1 << 2) ? 3 : 4);\n}\n",
        .loud = true,
    },
    {
        .name = "a const automatic object without an initializer (-Wdefault-const-init-var-unsafe)",
        .source = "long run(long x)\n{\n    const long y;\n    return x + (&y != 0);\n}\n",
    },
    {
        .name = "an integer made a pointer without a cast (-Wint-conversion)",
        .source = "long run(long x)\n{\n    long* p = x;\n    return p != 0;\n}\n",
    },
    {
        .name = "a pointer made an integer without a cast (-Wint-conversion)",
        .source = "long run(long x)\n{\n    long y = &x;\n    return y != 0;\n}\n",
    },
    {
        .name = "a pointer to long made a pointer to int (-Wincompatible-pointer-types)",
        .source = "static int first(int* p)\n{\n    return *p;\n}\nlong run(long x)\n{\n    return first(&x);\n}\n",
    },
    {
        .name = "a pointer to char made a pointer to unsigned char (-Wpointer-sign)",
        .source = "long run(long x)\n{\n    char c = (char)x;\n    unsigned char* u = &c;\n    return *u;\n}\n",
    },
    {
        .name = "a #pragma clang loop without a loop after it",
        .source = "long run(long x)\n{\n#pragma clang loop vectorize(disable)\n    x += 1;\n    return x;\n}\n",
    },
    {
        .name = "#pragma clang loop hints that don't combine (unroll(enable) and unroll_count(4))",
        .source = "long run(long x)\n{\n    long s = 0;\n#pragma clang loop unroll(enable) unroll_count(4)\n    for (long i = 0; i < x; i++) s += i;\n    return s;\n}\n",
    },
    // #pragma weak's forms the path leaves (#4248): clang's warning of a name nothing declares (nothing under -w), a
    // pragma after the name's definition or use (which clang passes over), an alias declared with another type than
    // its target's and used (whose calls clang makes by the alias's type), an alias named twice by functions' clones
    // or declared after two clones, a function's alias declared before its clone and used or declared again (clang's
    // overload set), and an alias whose name is an enumerator's.
    {
        .name = "a #pragma weak of a name nothing declares",
        .source = "#pragma weak missing\nlong run(long x)\n{\n    return x;\n}\n",
        .reason = "nothing declares",
        .loud = true,
    },
    {
        .name = "a #pragma weak after its name's definition",
        .source = "long twice(long v)\n{\n    return v * 2;\n}\n#pragma weak twice\nlong run(long x)\n{\n    return twice(x);\n}\n",
        .reason = "defined or used before it",
    },
    {
        .name = "a #pragma weak after its name's use",
        .source = "extern long counter;\nlong run(long x)\n{\n    return x + counter;\n}\n#pragma weak counter\n",
        .reason = "defined or used before it",
    },
    {
        .name = "a #pragma weak alias declared with another type than its target's and used",
        .source = "long alias(int v);\n#pragma weak alias = target\nlong run(long x)\n{\n    return x + alias(2);\n}\nint target(double v)\n{\n    return v != 0;\n}\n",
        .reason = "declared otherwise than its target and used",
    },
    {
        .name = "a #pragma weak alias named twice by functions' clones (clang's overload set)",
        .source = "long first(long v)\n{\n    return v;\n}\nlong second(long v)\n{\n    return v + 1;\n}\n#pragma weak alias = first\n#pragma weak alias = second\nlong run(long x)\n{\n    return x;\n}\n",
        .reason = "named twice whose clones are a function's",
    },
    {
        .name = "a #pragma weak alias declared after two of its clones (clang's error)",
        .source = "long early = 7;\nlong late = 9;\n#pragma weak alias = early\n#pragma weak alias = late\nextern long alias;\nlong run(long x)\n{\n    return x;\n}\n",
        .reason = "declared after two of its clones",
    },
    {
        .name = "a function's #pragma weak alias declared again after a clone beside its own (clang's ambiguous call)",
        .source = "long target(long v)\n{\n    return v + 1;\n}\nlong alias(long v);\n#pragma weak alias = target\nlong alias(long v);\nlong run(long x)\n{\n    return alias(x);\n}\n",
        .reason = "declared again after its clone",
    },
    {
        .name = "a #pragma weak alias whose name is an enumerator's (clang's ambiguous reference)",
        .source = "enum { alias = 3 };\nlong target = 1;\n#pragma weak alias = target\nlong run(long x)\n{\n    return x + alias;\n}\n",
        .reason = "a typedef's, an enumerator's or a block's",
    },
    {
        .name = "a #pragma weak alias of a function the unit declares and doesn't define, beside an alias attribute (clang's error)",
        .source = "long implementation(long v)\n{\n    return v;\n}\nlong other(long v) __attribute__((alias(\"implementation\")));\nlong target(long v);\n"
                  "#pragma weak alias = target\nlong run(long x)\n{\n    return x;\n}\n",
        .reason = "doesn't declare or define",
    },
    {
        .name = "a #pragma weak alias of another #pragma weak alias (which clang passes over)",
        .source = "long target(long v)\n{\n    return v + 1;\n}\n#pragma weak middle = target\n#pragma weak alias = middle\nlong run(long x)\n{\n    return x;\n}\n",
        .reason = "doesn't declare or define",
    },
    {
        .name = "a use of a function's #pragma weak alias after its clone",
        .source = "long target(long v)\n{\n    return v + 1;\n}\nlong alias(long v);\n#pragma weak alias = target\nlong run(long x)\n{\n    return alias(x);\n}\n",
        .reason = "isn't declared",
    },
    {
        .name = "a #pragma unroll without a loop after it",
        .source = "long run(long x)\n{\n#pragma unroll 4\n    x += 1;\n    return x;\n}\n",
        .reason = "without a loop after it",
    },
    {
        .name = "#pragma nounroll beside #pragma unroll's count (clang's incompatible directives)",
        .source = "long run(long x)\n{\n    long s = 0;\n#pragma nounroll\n#pragma unroll 4\n    for (long i = 0; i < x; i++) s += i;\n    return s;\n}\n",
        .reason = "don't combine",
    },
    {
        .name = "a #pragma nounroll with tokens after it (clang drops it with a warning)",
        .source = "long run(long x)\n{\n#pragma nounroll 4\n    return x;\n}\n",
        .reason = "drops with a warning",
        .loud = true,
    },
    {
        .name = "an unknown STDC pragma (clang's warning)",
        .source = "#pragma STDC UNKNOWN_STATE ON\nlong run(long x)\n{\n    return x;\n}\n",
        .reason = "#pragma",
    },
    // The floating-point pragmas' forms the path leaves (#4248): one after a statement or a float_control push inside a
    // function (clang's errors), what the path doesn't make (maytrap, reassociation, precise off), an evaluation method
    // clang doesn't know or whose name is a macro's macro, __FLT_EVAL_METHOD__ after an evaluation method (clang's
    // error where the method holds), a word after STDC's switch and an option named twice (clang's errors), a pop with
    // nothing pushed and a STDC pragma without its switch (clang's warnings, nothing under -w), and what clang answers by
    // the environment at run time: a floating constant's truth (outside __builtin_constant_p's argument).
    {
        .name = "a STDC FENV_ACCESS after a statement (clang's error)",
        .source = "long run(long x)\n{\n    x += 1;\n#pragma STDC FENV_ACCESS ON\n    return x;\n}\n",
        .reason = "isn't at file scope or a block's start",
    },
    {
        .name = "a float_control(push) inside a function (clang's error)",
        .source = "long run(long x)\n{\n#pragma float_control(push)\n    return x;\n}\n",
        .reason = "isn't at file scope or a block's start",
    },
    {
        .name = "a clang fp pragma after a label (clang's error)",
        .source = "long run(long x)\n{\nagain:\n#pragma clang fp exceptions(strict)\n    if (x > 0)\n    {\n        x -= 1;\n        goto again;\n    }\n    return x;\n}\n",
        .reason = "isn't at file scope or a block's start",
    },
    {
        .name = "__FLT_EVAL_METHOD__ after a clang fp evaluation method (clang's error)",
        .source = "#pragma clang fp eval_method(double)\nlong run(long x)\n{\n    return x + __FLT_EVAL_METHOD__;\n}\n",
        .reason = "a builtin macro the front doesn't expand",
    },
    {
        .name = "__FLT_EVAL_METHOD__ past the end of a block that held an evaluation method",
        .source = "long run(long x)\n{\n    {\n#pragma clang fp eval_method(extended)\n        x += 1;\n    }\n    return x + __FLT_EVAL_METHOD__;\n}\n",
        .reason = "a builtin macro the front doesn't expand",
    },
    {
        .name = "an evaluation method after the unit undefined __FLT_EVAL_METHOD__",
        .source = "#undef __FLT_EVAL_METHOD__\n#pragma clang fp eval_method(double)\nlong run(long x)\n{\n    return x;\n}\n",
        .reason = "__FLT_EVAL_METHOD__",
    },
    {
        .name = "a clang fp evaluation method clang doesn't know (clang's error)",
        .source = "#pragma clang fp eval_method(fast)\nlong run(long x)\n{\n    float f = (float)x;\n    return (long)(f * 3.0f);\n}\n",
        .reason = "floating-point #pragma the path doesn't take",
    },
    {
        .name = "a clang fp evaluation method named by a macro of a macro",
        .source = "#define WIDE double\n#define METHOD WIDE\n#pragma clang fp eval_method(METHOD)\nlong run(long x)\n{\n    float f = (float)x;\n    return (long)(f * 3.0f);\n}\n",
        .reason = "floating-point #pragma the path doesn't take",
    },
    {
        .name = "a conditional of an integer and a float under eval_method(extended)",
        .source = "#pragma clang fp eval_method(extended)\nlong run(long x)\n{\n    float f = 0.5f;\n    return (long)(x > 1 ? (int)x : f);\n}\n",
        .reason = "a conditional of an integer and a floating arm",
    },
    {
        .name = "clang fp's maytrap exceptions",
        .source = "#pragma clang fp exceptions(maytrap)\nlong run(long x)\n{\n    return (long)(x / 3.0);\n}\n",
        .reason = "floating-point #pragma the path doesn't take",
    },
    {
        .name = "clang fp's reassociation",
        .source = "#pragma clang fp reassociate(on)\nlong run(long x)\n{\n    return (long)(x + 1.0 + 2.0);\n}\n",
        .reason = "floating-point #pragma the path doesn't take",
    },
    {
        .name = "a float_control(precise, off)",
        .source = "#pragma float_control(precise, off)\nlong run(long x)\n{\n    return (long)(x / 3.0);\n}\n",
        .reason = "floating-point #pragma the path doesn't take",
    },
    {
        .name = "a word after STDC FENV_ACCESS's switch (clang's error)",
        .source = "#pragma STDC FENV_ACCESS ON OFF\nlong run(long x)\n{\n    return x;\n}\n",
        .reason = "floating-point #pragma the path doesn't take",
    },
    {
        .name = "a clang fp option named twice (clang's error)",
        .source = "#pragma clang fp exceptions(strict) exceptions(ignore)\nlong run(long x)\n{\n    return x;\n}\n",
        .reason = "floating-point #pragma the path doesn't take",
    },
    {
        .name = "a float_control(pop) with nothing pushed (-Wignored-pragmas)",
        .source = "#pragma float_control(pop)\nlong run(long x)\n{\n    return x;\n}\n",
        .reason = "-Wignored-pragmas",
        .loud = true,
    },
    {
        .name = "a STDC FENV_ACCESS without its switch (clang's warning)",
        .source = "#pragma STDC FENV_ACCESS\nlong run(long x)\n{\n    return x;\n}\n",
        .reason = "without ON, OFF or DEFAULT",
        .loud = true,
    },
    {
        .name = "a floating constant's truth under FENV_ACCESS",
        .source = "#pragma STDC FENV_ACCESS ON\nlong run(long x)\n{\n    return 0.5 ? x : -x;\n}\n",
        .reason = "truth under FENV_ACCESS",
    },
    // #4248: a count with a `)` after it is clang's warning (taken under -w); a #pragma clang assume_nonnull region
    // around a function's type or a typedef (-Wnonnull reads the nullability clang gives them), one inside a function,
    // nested, ended where none is open, open at its file's end, or around an #include (clang's errors).
    {
        .name = "a #pragma unroll count with a stray parenthesis (clang's warning)",
        .source = "long run(long x)\n{\n    long s = 0;\n#pragma unroll 4)\n    for (long i = 0; i < x; i++) s += i;\n    return s;\n}\n",
        .reason = "with a warning",
        .loud = true,
    },
    {
        .name = "a function's declaration inside a #pragma clang assume_nonnull region",
        .source = "#pragma clang assume_nonnull begin\nlong twice(long* p);\n#pragma clang assume_nonnull end\nlong run(long x)\n{\n    return x;\n}\n",
        .reason = "a function's type inside a #pragma clang assume_nonnull",
    },
    {
        .name = "a typedef inside a #pragma clang assume_nonnull region",
        .source = "#pragma clang assume_nonnull begin\ntypedef long* Slot;\n#pragma clang assume_nonnull end\nlong run(long x)\n{\n    return x;\n}\n",
        .reason = "a typedef inside a #pragma clang assume_nonnull",
    },
    {
        .name = "a #pragma clang assume_nonnull region inside a function",
        .source = "long run(long x)\n{\n#pragma clang assume_nonnull begin\n    long* p = &x;\n#pragma clang assume_nonnull end\n    return *p;\n}\n",
        .reason = "assume_nonnull inside a function",
    },
    {
        .name = "a nested #pragma clang assume_nonnull region (clang's error)",
        .source = "#pragma clang assume_nonnull begin\n#pragma clang assume_nonnull begin\nlong* p;\n#pragma clang assume_nonnull end\n#pragma clang assume_nonnull end\nlong run(long x)\n{\n    return x;\n}\n",
        .reason = "assume_nonnull the path doesn't take",
    },
    {
        .name = "a #pragma clang assume_nonnull end without its begin (clang's error)",
        .source = "#pragma clang assume_nonnull end\nlong run(long x)\n{\n    return x;\n}\n",
        .reason = "assume_nonnull the path doesn't take",
    },
    {
        .name = "a #pragma clang assume_nonnull region open at the file's end (clang's error)",
        .source = "long run(long x)\n{\n    return x;\n}\n#pragma clang assume_nonnull begin\n",
        .reason = "open at its file's end",
    },
    {
        .name = "an #include inside a #pragma clang assume_nonnull region (clang's error)",
        .source = "#pragma clang assume_nonnull begin\n#include <stddef.h>\n#pragma clang assume_nonnull end\nlong run(long x)\n{\n    return x;\n}\n",
        .reason = "an #include inside a #pragma clang assume_nonnull",
    },
    // #4248: #pragma GCC visibility's pop with nothing pushed (clang's error), an unknown visibility and tokens after
    // the pragma (clang's warnings), one inside a function and a declaration in a block of a unit that pushed one.
    {
        .name = "a #pragma GCC visibility pop with nothing pushed (clang's error)",
        .source = "#pragma GCC visibility pop\nlong run(long x)\n{\n    return x;\n}\n",
        .reason = "pop with nothing pushed",
    },
    {
        .name = "an unknown #pragma GCC visibility (clang's warning)",
        .source = "#pragma GCC visibility push(secret)\nlong run(long x)\n{\n    return x;\n}\n",
        .reason = "visibility the path doesn't take",
    },
    {
        .name = "tokens after a #pragma GCC visibility (clang's warning)",
        .source = "#pragma GCC visibility push(hidden) now\nlong run(long x)\n{\n    return x;\n}\n#pragma GCC visibility pop\n",
        .reason = "visibility the path doesn't take",
    },
    {
        .name = "a #pragma GCC visibility inside a function",
        .source = "long run(long x)\n{\n#pragma GCC visibility push(hidden)\n    extern long other;\n#pragma GCC visibility pop\n    return x + other;\n}\nlong other = 1;\n",
        .reason = "visibility inside a function",
    },
    {
        .name = "a block's extern declaration in a unit with #pragma GCC visibility",
        .source = "#pragma GCC visibility push(hidden)\nlong other = 1;\n#pragma GCC visibility pop\nlong run(long x)\n{\n    extern long other;\n    return x + other;\n}\n",
        .reason = "a declaration in a block in a unit with #pragma GCC visibility",
    },
    // #4248: a name #pragma GCC poison poisoned, read from the file again (clang's error) in code, in a macro's
    // argument, in #ifdef's, #if's, #undef's and #define's lines and in a _Pragma; the pragma poisoning a macro's name
    // (clang's warning) or a keyword, and once more of a name it poisoned.
    {
        .name = "a poisoned name in code (clang's error)",
        .source = "#pragma GCC poison x\nlong run(long y)\n{\n    long x = y;\n    return x;\n}\n",
        .reason = "poisoned, read from a file after the pragma",
    },
    {
        .name = "a poisoned name in a macro's argument (clang's error)",
        .source = "#define ID(a) a\n#pragma GCC poison x\nlong x;\nlong run(long y)\n{\n    return ID(x) + y;\n}\n",
        .reason = "poisoned, read from a file after the pragma",
    },
    {
        .name = "a poisoned name in #ifdef's line (clang's error)",
        .source = "#pragma GCC poison x\n#ifdef x\n#endif\nlong run(long y)\n{\n    return y;\n}\n",
        .reason = "poisoned, read from a file after the pragma",
    },
    {
        .name = "a poisoned name in #if's line (clang's error)",
        .source = "#pragma GCC poison x\n#if defined(x)\n#endif\nlong run(long y)\n{\n    return y;\n}\n",
        .reason = "poisoned, read from a file after the pragma",
    },
    {
        .name = "a poisoned name in #undef's line (clang's error)",
        .source = "#pragma GCC poison x\n#undef x\nlong run(long y)\n{\n    return y;\n}\n",
        .reason = "poisoned, read from a file after the pragma",
    },
    {
        .name = "a poisoned name in a #define's body (clang's error)",
        .source = "#pragma GCC poison x\n#define Y x\nlong run(long y)\n{\n    return y;\n}\n",
        .reason = "poisoned, read from a file after the pragma",
    },
    {
        .name = "a poisoned name in a _Pragma (clang's error)",
        .source = "#pragma GCC poison x\n_Pragma(\"weak x\")\nlong run(long y)\n{\n    return y;\n}\n",
        .reason = "poisoned, read from a file after the pragma",
    },
    {
        .name = "#pragma GCC poison of a macro's name (clang's warning)",
        .source = "#define M 1\n#pragma GCC poison M\nlong run(long y)\n{\n    return y;\n}\n",
        .reason = "a #pragma GCC poison the path doesn't take",
    },
    {
        .name = "#pragma GCC poison of a keyword",
        .source = "#pragma GCC poison long\nint run(int y)\n{\n    return y;\n}\n",
        .reason = "a #pragma GCC poison the path doesn't take",
    },
    {
        .name = "#pragma GCC poison of a name it poisoned",
        .source = "#pragma GCC poison x\n#pragma GCC poison x\nlong run(long y)\n{\n    return y;\n}\n",
        .reason = "poisoned, read from a file after the pragma",
    },
    // __builtin_constant_p's arguments in the program's floating-point environment that the path doesn't answer as clang
    // does (#4248): a constant folded in code that isn't kept (sizeof isn't among the live argument's tokens), whose fold
    // may not be exact; a double product or quotient near the subnormal range; a constant after a comma's left operand
    // that isn't one, where the argument folded a floating operation (clang's code for it may be a constrained one); a
    // long double operation or conversion of constants.
    {
        .name = "__builtin_constant_p of a constant folded in code that isn't kept, under strict exceptions",
        .source = "#pragma clang fp exceptions(strict)\nlong run(long x)\n{\n    return x + __builtin_constant_p(sizeof(x) / 3.0);\n}\n",
        .reason = "whose fold the path doesn't know exact",
    },
    {
        .name = "__builtin_constant_p of a tiny double product under FENV_ACCESS",
        .source = "#pragma STDC FENV_ACCESS ON\nlong run(long x)\n{\n    return x + __builtin_constant_p(1e-300 * 0.5);\n}\n",
        .reason = "a tiny double product",
    },
    {
        .name = "__builtin_constant_p of a folded constant after a comma under FENV_ACCESS",
        .source = "#pragma STDC FENV_ACCESS ON\nlong run(long x)\n{\n    return x + __builtin_constant_p((x, 1.0 / 2.0));\n}\n",
        .reason = "whose argument folded a floating operation",
    },
    {
        .name = "__builtin_constant_p of a tiny double quotient under FENV_ACCESS",
        .source = "#pragma STDC FENV_ACCESS ON\nlong run(long x)\n{\n    return x + __builtin_constant_p(1e-300 / 3.0);\n}\n",
        .reason = "a tiny double quotient",
    },
    {
        .name = "__builtin_constant_p of a floating constant's conversion after a comma under FENV_ACCESS",
        .source = "#pragma STDC FENV_ACCESS ON\nlong run(long x)\n{\n    return x + __builtin_constant_p((x, (float)0.5));\n}\n",
        .reason = "whose argument folded a floating operation",
    },
    {
        .name = "__builtin_constant_p of a floating constant's truth after a comma under FENV_ACCESS",
        .source = "#pragma STDC FENV_ACCESS ON\nlong run(long x)\n{\n    return x + __builtin_constant_p((x, !0.5));\n}\n",
        .reason = "whose argument folded a floating operation",
    },
    {
        .name = "__builtin_constant_p of a long double extension after a comma under FENV_ACCESS",
        .source = "#pragma STDC FENV_ACCESS ON\nlong run(long x)\n{\n    return x + __builtin_constant_p((x, (long double)0.5));\n}\n",
        .reason = "whose argument folded a floating operation",
    },
    {
        .name = "__builtin_constant_p of a long double operation of constants under FENV_ACCESS",
        .source = "#pragma STDC FENV_ACCESS ON\nlong run(long x)\n{\n    return x + __builtin_constant_p(1.0L / 4.0L);\n}\n",
        .reason = "a long double operation of constants",
    },
    {
        .name = "__builtin_constant_p of a long double constant's conversion under FENV_ACCESS",
        .source = "#pragma STDC FENV_ACCESS ON\nlong run(long x)\n{\n    return x + __builtin_constant_p((double)0.5L);\n}\n",
        .reason = "a long double constant's conversion",
    },
    {
        .name = "an integer constant a float doesn't hold, a sum's operand (-Wimplicit-const-int-float-conversion, #4726)",
        .source = "long run(long x)\n{\n    float f = (float)x;\n    return (long)(f + 16777217);\n}\n",
        .reason = "-Wimplicit-const-int-float-conversion",
        .loud = true,
    },
    {
        .name = "an integer constant a double doesn't hold, compared (-Wimplicit-const-int-float-conversion, #4726)",
        .source = "long run(long x)\n{\n    double d = (double)x;\n    return d < 9007199254740993;\n}\n",
        .reason = "-Wimplicit-const-int-float-conversion",
        .loud = true,
    },
    {
        .name = "an integer constant a float doesn't hold, a compound assignment's operand (-Wimplicit-const-int-float-conversion, #4726)",
        .source = "long run(long x)\n{\n    float f = (float)x;\n    f *= 16777217;\n    return (long)f;\n}\n",
        .reason = "-Wimplicit-const-int-float-conversion",
        .loud = true,
    },
    {
        .name = "an integer constant a float doesn't hold, a conditional's second arm (-Wimplicit-const-int-float-conversion, #4726)",
        .source = "long run(long x)\n{\n    float f = (float)x;\n    float g = x ? f : 16777217;\n    return (long)g;\n}\n",
        .reason = "-Wimplicit-const-int-float-conversion",
        .loud = true,
    },
    {
        .name = "an integer constant a float doesn't hold, a conditional's first arm (-Wimplicit-const-int-float-conversion, #4726)",
        .source = "long run(long x)\n{\n    float f = (float)x;\n    float g = x ? 16777217 : f;\n    return (long)g;\n}\n",
        .reason = "-Wimplicit-const-int-float-conversion",
        .loud = true,
    },
    {
        .name = "a constant conditional's skipped floating arm, made an int (-Wliteral-conversion, #4727)",
        .source = "static int k = 1 ? 0 : 1.5;\nlong run(long x)\n{\n    return x + k;\n}\n",
        .reason = "-Wliteral-conversion",
        .loud = true,
    },
    {
        .name = "a constant conditional's skipped first floating arm, returned as a char (-Wliteral-conversion, #4727)",
        .source = "static char c(void)\n{\n    return 0 ? 2.5 : 1;\n}\nlong run(long x)\n{\n    return x + c();\n}\n",
        .reason = "-Wliteral-conversion",
        .loud = true,
    },
    {
        .name = "a floating constant as a logical operator's operand (-Wliteral-conversion, #4727)",
        .source = "long run(long x)\n{\n    return x && 1.5;\n}\n",
        .reason = "-Wliteral-conversion",
        .loud = true,
    },
    {
        .name = "a floating constant as a condition (-Wliteral-conversion, #4727)",
        .source = "long run(long x)\n{\n    if (1.5)\n        return x;\n    return 0;\n}\n",
        .reason = "-Wliteral-conversion",
        .loud = true,
    },
    {
        .name = "a 0 a parenthesized subtraction made, returned as a pointer (-Wnon-literal-null-conversion, #4727)",
        .source = "static int* p(void)\n{\n    return (1 - 1);\n}\nlong run(long x)\n{\n    return x + (p() == 0);\n}\n",
        .reason = "-Wnon-literal-null-conversion",
    },
    {
        .name = "a 0 a constant conditional made, made a pointer (-Wnon-literal-null-conversion, #4727)",
        .source = "long run(long x)\n{\n    int* p = 1 ? 0 : 5;\n    return x + (p == 0);\n}\n",
        .reason = "-Wnon-literal-null-conversion",
    },
    {
        .name = "a 0 a parenthesized subtraction made, an argument for a pointer (-Wnon-literal-null-conversion, #4727)",
        .source = "static long q(int* p)\n{\n    return p == 0;\n}\nlong run(long x)\n{\n    return x + q((2 - 2));\n}\n",
        .reason = "-Wnon-literal-null-conversion",
    },
    {
        .name = "a conditional of nonzero constants made a _Bool (-Wtautological-constant-compare, #4727)",
        .source = "long run(long x)\n{\n    _Bool b = 1 ? 1 : 5;\n    return x + b;\n}\n",
        .reason = "a truth clang knows",
        .loud = true,
    },
    {
        .name = "a shift of constants as a skipped logical operand (-Wtautological-constant-compare, #4727)",
        .source = "long run(long x)\n{\n    int y = 0 && 1 << 40;\n    return x + y;\n}\n",
        .reason = "a truth clang knows",
        .loud = true,
    },
    {
        .name = "a shift of constants made a _Bool by an initializer (-Wtautological-constant-compare, #4730)",
        .source = "static _Bool g = 1 << 3;\nlong run(long x)\n{\n    return x + g;\n}\n",
        .reason = "a truth clang knows",
        .loud = true,
    },
    {
        .name = "a shift of constants made a _Bool by a return (-Wtautological-constant-compare, #4730)",
        .source = "static _Bool r(void)\n{\n    return 2 << 1;\n}\nlong run(long x)\n{\n    return x + r();\n}\n",
        .reason = "a truth clang knows",
        .loud = true,
    },
    {
        .name = "a shift of constants for a _Bool parameter (-Wtautological-constant-compare, #4730)",
        .source = "static long t(_Bool b)\n{\n    return b;\n}\nlong run(long x)\n{\n    return x + t(1 << 2);\n}\n",
        .reason = "a truth clang knows",
        .loud = true,
    },
    {
        .name = "a shift of constants made a _Bool by an assignment (-Wtautological-constant-compare, #4730)",
        .source = "long run(long x)\n{\n    _Bool b = 0;\n    b = 1 << 2;\n    return x + b;\n}\n",
        .reason = "a truth clang knows",
        .loud = true,
    },
    {
        .name = "a shift of constants negated (-Wtautological-constant-compare, #4730)",
        .source = "long run(long x)\n{\n    return x + !(1 << 3);\n}\n",
        .reason = "a truth clang knows",
        .loud = true,
    },
    {
        .name = "a conditional's arm, a shift of constants, made a _Bool (-Wtautological-constant-compare, #4730)",
        .source = "long run(long x)\n{\n    _Bool b = x ? 1 << 3 : 0;\n    return b;\n}\n",
        .reason = "a truth clang knows",
        .loud = true,
    },
    {
        .name = "a logical operator's constant operand other than 0 or 1 (-Wconstant-logical-operand)",
        .source = "long run(long x)\n{\n    return x && 4;\n}\n",
        .reason = "-Wconstant-logical-operand",
        .loud = true,
    },
    {
        // #4724: the lexer writes no punctuator's data, and a text's && kept what a macro's tokens (bits/types.h's,
        // reduced) left in its slot: the data 1 of a macro's body's operator, which clang keeps quiet of.
        .name = "a text's && after a header's macros (-Wconstant-logical-operand, #4724)",
        .source = BUSTER_TAPE_TEST_TYPES_PREAMBLE BUSTER_TAPE_TEST_FILLERS_38 "long run(long x) { return x && 5; }\n",
        .reason = "-Wconstant-logical-operand",
        .loud = true,
    },
    {
        .name = "a text's || after a header's macros (-Wconstant-logical-operand, #4724)",
        .source = BUSTER_TAPE_TEST_TYPES_PREAMBLE BUSTER_TAPE_TEST_FILLERS_38 "long run(long x) { return x || 5; }\n",
        .reason = "-Wconstant-logical-operand",
        .loud = true,
    },
    {
        .name = "a text's parenthesis after a header's macros (-Wparentheses-equality, #4724)",
        .source = BUSTER_TAPE_TEST_TYPES_PREAMBLE BUSTER_TAPE_TEST_FILLERS_45 "long run(long x) { if ((x == 1)) return 1; return 0; }\n",
        .reason = "-Wparentheses-equality",
        .loud = true,
    },
    {
        .name = "a constant logical operator's operand other than 0 or 1, in an enumerator's value",
        .source = "enum { BOTH = 1 && 4 };\nlong run(long x)\n{\n    return x + BOTH;\n}\n",
        .reason = "-Wconstant-logical-operand",
        .loud = true,
    },
    {
        .name = "a _Generic association of a qualified type (-Wunreachable-code-generic-assoc)",
        .source = "long run(long x)\n{\n    return _Generic(x, const long: 1, long: 2);\n}\n",
        .reason = "_Generic association",
    },
    {
        .name = "a _Generic association of a pointer's own qualifier",
        .source = "long run(long x)\n{\n    long* p = &x;\n    return _Generic(p, long* const: 1, long*: 2);\n}\n",
        .reason = "_Generic association",
    },
    {
        .name = "two _Generic associations of compatible types",
        .source = "typedef long L;\nlong run(long x)\n{\n    return _Generic(x, long: 1, L: 2);\n}\n",
        .reason = "_Generic association",
    },
    {
        .name = "a fallthrough attribute outside a switch",
        .source = "long run(long x)\n{\n    __attribute__((fallthrough));\n    return x;\n}\n",
        .reason = "fallthrough",
    },
    {
        .name = "a fallthrough attribute not before a case's label",
        .source = "long run(long x)\n{\n    switch (x)\n    {\n        case 0:\n            __attribute__((fallthrough));\n            x += 1;\n        case 1:\n            break;\n    }\n    return x;\n}\n",
        .reason = "fallthrough",
    },
    {
        .name = "an asm label naming a function's static object as clang names it",
        .source = "extern long seen __asm__(\"run.n\");\nlong run(long x)\n{\n    static long n;\n    n += x;\n    return n;\n}\n",
        .reason = "block-scope static",
    },
    {
        .name = "a function's static object that an earlier asm label names as clang does",
        .source = "long run(long x)\n{\n    static long n;\n    n += x;\n    return n;\n}\nextern long seen __asm__(\"run.n\");\n",
        .reason = "block-scope static",
    },
    {
        .name = "an asm label on an automatic variable, which clang ignores",
        .source = "long run(long x)\n{\n    long y __asm__(\"y1\") = x;\n    return y;\n}\n",
        .reason = "automatic variable",
    },
    {
        .name = "a negative value that #if's conversions make unsigned",
        .source = "#if -1 > 0u\n#endif\nlong run(long x)\n{\n    return x;\n}\n",
    },
    {
        .name = "a named bit-field of no width",
        .source = "struct S\n{\n    int a : 0;\n};\nlong run(long x)\n{\n    return x;\n}\n",
        .reason = "no width",
    },
    {
        .name = "a tag declared in a parameter list (-Wvisibility)",
        .source = "long run(struct T* p)\n{\n    return p != 0;\n}\n",
        .reason = "-Wvisibility",
    },
    {
        .name = "a shift by a constant count in an unselected _Generic association, under a constant condition",
        .source = "long run(long x)\n{\n    if (0)\n    {\n        return _Generic(x, long: x, default: x << 70);\n    }\n    return x;\n}\n",
        .reason = "a shift by a constant count",
    },
    {
        .name = "a signedness on a floating type",
        .source = "long run(long x)\n{\n    unsigned double d = 1;\n    return x + (long)d;\n}\n",
        .reason = "signedness",
    },
    {
        .name = "__int128 twice",
        .source = "long run(long x)\n{\n    return x + (long)sizeof(__int128 __int128);\n}\n",
        .reason = "repeated",
    },
    {
        .name = "a 128-bit constant's left shift of a negative value (-Wshift-negative-value)",
        .source = "long run(long x)\n{\n    __int128 v = ((__int128)0 - ((__int128)1 << 64)) << 2;\n    return x + (long)(v >> 64);\n}\n",
        .reason = "a constant operation the full pipeline questions (a shift, a division by zero, an overflow)",
    },
    {
        .name = "a signed 128-bit constant shifted to a result that needs more bits than it has (-Wshift-overflow)",
        .source = "long run(long x)\n{\n    __int128 v = ((__int128)3 << 64) << 63;\n    return x + (long)(v >> 64);\n}\n",
        .reason = "a constant operation the full pipeline questions (a shift, a division by zero, an overflow)",
    },
    {
        .name = "a 128-bit constant multiplication that overflows (-Winteger-overflow)",
        .source = "long run(long x)\n{\n    __int128 v = ((__int128)1 << 100) * ((__int128)1 << 40);\n    return x + (long)(v >> 64);\n}\n",
        .reason = "a constant operation the full pipeline questions (a shift, a division by zero, an overflow)",
    },
    {
        .name = "an int compared with a 128-bit constant it can't hold (-Wtautological-constant-out-of-range-compare)",
        .source = "long run(long x)\n{\n    int i = (int)x;\n    return i == ((unsigned __int128)1 << 64);\n}\n",
        .reason = "a comparison with a constant the operand's type doesn't hold (-Wtautological-constant-out-of-range-compare)",
        .loud = true,
    },
    {
        .name = "an unsigned char compared with a negative 128-bit constant it can't hold (-Wtautological-constant-out-of-range-compare)",
        .source = "long run(long x)\n{\n    unsigned char c = (unsigned char)x;\n    return c < ((__int128)0 - ((__int128)1 << 64));\n}\n",
        .reason = "a comparison with a constant the operand's type doesn't hold (-Wtautological-constant-out-of-range-compare)",
        .loud = true,
    },
    {
        .name = "an __int128 made a pointer without a cast (clang's error, -Wint-conversion)",
        .source = "long run(long x)\n{\n    long* p = (__int128)x;\n    return *p;\n}\n",
        .reason = "an integer made a pointer without a cast (-Wint-conversion)",
    },
    {
        .name = "a pointer made an unsigned __int128 without a cast (clang's error, -Wint-conversion)",
        .source = "long run(long x)\n{\n    unsigned __int128 u = &x;\n    return (long)u;\n}\n",
        .reason = "a pointer made an integer without a cast (-Wint-conversion)",
    },
    {
        .name = "a 128-bit constant past 64 bits stored in a long (-Wconstant-conversion)",
        .source = "long run(long x)\n{\n    long l = ((unsigned __int128)1 << 70) + 5;\n    return x + l;\n}\n",
        .reason = "an integer constant an implicit conversion changes (-Wconstant-conversion)",
        .loud = true,
    },
    {
        .name = "a comparison's truth compared with 2 (-Wtautological-constant-out-of-range-compare)",
        .source = "long run(long x)\n{\n    return (x > 3) == 2;\n}\n",
        .reason = "a truth compared with a constant other than 0 or 1 (-Wtautological-constant-out-of-range-compare)",
        .loud = true,
    },
    {
        .name = "a _Bool compared with <= 1 (-Wtautological-constant-compare)",
        .source = "long run(long x)\n{\n    _Bool b = x;\n    return b <= 1;\n}\n",
        .reason = "a truth compared with 0 or 1 so that the comparison is decided (-Wtautological-constant-compare)",
        .loud = true,
    },
    {
        .name = "a | of two comparisons compared with > 1 (-Wtautological-constant-compare)",
        .source = "long run(long x)\n{\n    return ((x > 3) | (x < 1)) > 1;\n}\n",
        .reason = "a truth compared with 0 or 1 so that the comparison is decided (-Wtautological-constant-compare)",
        .loud = true,
    },
    {
        .name = "0 <= a conditional whose arms are comparisons (-Wtautological-constant-compare)",
        .source = "long run(long x)\n{\n    return 0 <= (x ? (x > 3) : (x < 1));\n}\n",
        .reason = "a truth compared with 0 or 1 so that the comparison is decided (-Wtautological-constant-compare)",
        .loud = true,
    },
    {
        .name = "_Noreturn twice (-Wduplicate-decl-specifier)",
        .source = "_Noreturn void _Noreturn stop(void)\n{\n    for (;;)\n    {\n    }\n}\nlong run(long x)\n{\n    return x;\n}\n",
        .reason = "repeated",
    },
    {
        .name = "an object-like macro's body right after its name (-Wc99-extensions)",
        .source = "#define ONE+1\nlong run(long x)\n{\n    return x ONE;\n}\n",
        .reason = "white space",
    },
    {
        .name = "a #pragma pack(push) left open (-Wpragma-pack)",
        .source = "#pragma pack(push)\nlong run(long x)\n{\n    return x;\n}\n",
        .reason = "pack",
    },
    {
        // #4248: clang ignores a packing but 1, 2, 4, 8, 16 or 0 and warns (-Wignored-pragmas).
        .name = "a #pragma pack of 3",
        .source = "#pragma pack(3)\nstruct S { char c; long l; };\nlong run(long x)\n{\n    struct S s = { 1, x };\n    return s.l + s.c;\n}\n",
        .reason = "a packing but 1, 2, 4, 8 or 16",
    },
    {
        .name = "a bit-field in a record #pragma pack(2) lays out",
        .source = "#pragma pack(2)\nstruct S { char c; long l : 7; };\n#pragma pack()\nlong run(long x)\n{\n    struct S s = { 1, 3 };\n    return x + s.l;\n}\n",
        .reason = "a bit-field in a record #pragma pack lays out",
        .loud_too = true,
    },
    {
        .name = "a packed attribute after a record's members under #pragma pack(4)",
        .source = "#pragma pack(4)\nstruct S { char c; long l; } __attribute__((packed));\n#pragma pack()\nlong run(long x)\n{\n    struct S s = { 1, x };\n    return s.l + s.c + (long)sizeof(struct S);\n}\n",
        .reason = "a packed attribute after a record's members under #pragma pack",
        .loud_too = true,
    },
    {
        .name = "a switch on a comparison (-Wswitch-bool)",
        .source = "long run(long x)\n{\n    switch (x > 2)\n    {\n        case 0:\n            return 1;\n        default:\n            return 2;\n    }\n}\n",
        .reason = "-Wswitch-bool",
    },
    {
        .name = "two case labels with the same folded value and destination",
        .source = "long run(long x) { switch (x) { case 'a': case 96 + 1: return 1; default: return 0; } }\n",
        .reason = "duplicate case value",
    },
    {
        .name = "two case values equal only in the switch's promoted type",
        .source = "long run(long x) { switch ((unsigned)x) { case -1: return 1; case 0xffffffffu: return 2; default: return 0; } }\n",
        .reason = "duplicate case value",
    },
    {
        .name = "a duplicate 64-bit case in a large sparse switch",
        .source = "long run(long x) { switch (x) {\n"
                  "    case 0: case 100: case 0x100000001L: case -1000: case 1000: return 1;\n"
                  "    case 70000: case -9: case 900000: case 0x100000001L: return 2;\n"
                  "    default: return 0;\n"
                  "} }\n",
        .reason = "duplicate case value",
    },
    {
        .name = "two default labels in one switch",
        .source = "long run(long x) { switch (x) { default: return 1; case 5: return 5; default: return 2; } }\n",
        .reason = "multiple default labels",
    },
    {
        .name = "a nonnull index past the parameters",
        .source = "long first(long* p) __attribute__((nonnull(2)));\nlong run(long x)\n{\n    return x;\n}\n",
        .reason = "nonnull",
    },
    {
        .name = "a pointer minus-assigned a pointer",
        .source = "long run(long x)\n{\n    long a[2] = { x, x };\n    long* p = a + 1;\n    long* q = a;\n    p -= q;\n    return *p;\n}\n",
        .reason = "compound assignment to a pointer",
    },
    {
        .name = "an __int128 plus-assigned an array, a pointer (clang's error, -Wint-conversion; #4205)",
        .source = "long run(long x)\n{\n    long a[2] = { x, 2 };\n    __int128 v = 0;\n    v += a;\n    return (long)v;\n}\n",
        .reason = "of a pointer to an object that is neither a pointer nor a _Bool",
    },
    {
        .name = "a long minus-assigned an array, a pointer (clang's error; #4205)",
        .source = "long run(long x)\n{\n    long a[2] = { x, 2 };\n    long n = x;\n    n -= a;\n    return n;\n}\n",
        .reason = "of a pointer to an object that is neither a pointer nor a _Bool",
    },
    {
        .name = "a pointer and an __int128 operand of & (clang's error; #4205)",
        .source = "long run(long x)\n{\n    long* p = &x;\n    return (long)(p & (__int128)1);\n}\n",
        .reason = "an operator that pointer operands don't have",
    },
    {
        .name = "a discarded increment of a pointer to an incomplete struct",
        .source = "struct S;\nvoid f(struct S* p) { p++; }\n",
        .reason = "arithmetic on a pointer to an incomplete type",
    },
    {
        .name = "a used increment of a pointer to an incomplete struct",
        .source = "struct S;\nstruct S* f(struct S* p) { return p++; }\n",
        .reason = "arithmetic on a pointer to an incomplete type",
    },
    {
        .name = "a decrement of a pointer to an incomplete union",
        .source = "union U;\nvoid f(union U* p) { --p; }\n",
        .reason = "arithmetic on a pointer to an incomplete type",
    },
    {
        .name = "a pointer to an incomplete struct plus-assigned an integer",
        .source = "struct S;\nvoid f(struct S* p, long n) { p += n; }\n",
        .reason = "arithmetic on a pointer to an incomplete type",
    },
    {
        .name = "a pointer to an incomplete array minus-assigned an integer",
        .source = "void f(int (*p)[]) { p -= 1; }\n",
        .reason = "arithmetic on a pointer to an incomplete type",
    },
    {
        .name = "a difference of pointers to an incomplete struct",
        .source = "struct S;\nlong f(struct S* p, struct S* q) { return p - q; }\n",
        .reason = "arithmetic on a pointer to an incomplete type",
    },
    {
        // (#4866: the folder's sizeof skipped a sum's operand unread; semantic recovery's fixture 250.)
        .name = "a block's array sized by sizeof of a sum of a pointer to an incomplete struct (clang's error)",
        .source = "struct T;\ntypedef struct T *OuterP;\nvoid f(void) {\n    struct T { int x; };\n    int a[sizeof((OuterP)0 + 1)];\n}\n",
        .reason = "arithmetic on a pointer to an incomplete type",
    },
    {
        .name = "a file-scope array sized by sizeof of a sum of a pointer to an incomplete struct (clang's error)",
        .source = "struct T;\nint a[sizeof((struct T*)0 + 1)];\n",
        .reason = "arithmetic on a pointer to an incomplete type",
    },
    {
        .name = "an array sized by sizeof of a sum of two pointers (clang's error)",
        .source = "extern int* p;\nint a[sizeof(p + p)];\n",
        .reason = "an operator that pointer operands don't have",
    },
    {
        .name = "an array sized by sizeof of a pointer plus a floating constant (clang's error)",
        .source = "extern int* p;\nint a[sizeof(p + 1.5)];\n",
        .reason = "an operator that pointer operands don't have",
    },
    {
        .name = "an array sized by sizeof of a pointer plus a record (clang's error)",
        .source = "extern int* p;\nstruct S { int x; } s;\nint a[sizeof(p + s)];\n",
        .reason = "an operator that pointer operands don't have",
    },
    {
        .name = "an array sized by sizeof of a pointer plus an undeclared name (clang's error)",
        .source = "extern int* p;\nint a[sizeof(p + undeclared)];\n",
        .reason = "a name that isn't declared",
    },
    {
        .name = "an assignment of an incomplete struct",
        .source = "struct S;\nvoid f(struct S* p, struct S* q) { *p = *q; }\n",
        .reason = "an assignment of an incomplete record",
    },
    {
        .name = "a local pointer initialized from a floating value",
        .source = "void f(void) { int* p = 1.0; (void)p; }\n",
        .reason = "a conversion between pointer and floating types",
    },
    {
        .name = "a static pointer initialized from a floating value",
        .source = "int* p = 1.0;\n",
        .reason = "a conversion between pointer and floating types",
    },
    {
        .name = "a local floating object initialized from a null pointer",
        .source = "void f(void) { float x = (void*)0; (void)x; }\n",
        .reason = "a conversion between pointer and floating types",
    },
    {
        .name = "a floating assignment to a pointer",
        .source = "void f(int* p) { p = 1.0; (void)p; }\n",
        .reason = "a conversion between pointer and floating types",
    },
    {
        .name = "a pointer assignment to a floating object",
        .source = "void f(int* p, double x) { x = p; (void)x; }\n",
        .reason = "a conversion between pointer and floating types",
    },
    {
        .name = "a floating value returned as a pointer",
        .source = "int* f(void) { return 1.5; }\n",
        .reason = "a conversion between pointer and floating types",
    },
    {
        .name = "a pointer returned as a floating value",
        .source = "double f(int* p) { return p; }\n",
        .reason = "a conversion between pointer and floating types",
    },
    {
        .name = "a floating value passed to a pointer parameter",
        .source = "void g(int*); void f(void) { g(2.0); }\n",
        .reason = "a conversion between pointer and floating types",
    },
    {
        .name = "a pointer passed to a floating parameter",
        .source = "void g(double); void f(int* p) { g(p); }\n",
        .reason = "a conversion between pointer and floating types",
    },
    {
        .name = "pointer equality with a floating operand",
        .source = "int f(int* p, double x) { return p == x; }\n",
        .reason = "a comparison of a pointer with an operand that is neither a pointer nor an integer",
    },
    {
        .name = "a floating operand ordered against a function pointer",
        .source = "int f(void (*p)(void), double x) { return x < p; }\n",
        .reason = "a comparison of a pointer with an operand that is neither a pointer nor an integer",
    },
    {
        .name = "a cast from a pointer to a floating type",
        .source = "double f(int* p) { return (double)p; }\n",
        .reason = "a conversion between pointer and floating types",
    },
    {
        .name = "a cast from a floating type to a pointer",
        .source = "void* f(float x) { return (void*)x; }\n",
        .reason = "a conversion between pointer and floating types",
    },
    {
        .name = "a conditional with a pointer and a floating operand",
        .source = "double f(int test, int* p, double x) { return test ? p : x; }\n",
        .reason = "a conditional between pointer and floating types",
    },
    {
        .name = "a constant conditional with a pointer and a floating operand",
        .source = "double f(int* p, double x) { return 0 ? p : x; }\n",
        .reason = "a conditional between pointer and floating types",
    },
    {
        .name = "subtraction of pointers to different object types",
        .source = "long f(int* p, char* q) { return p - q; }\n",
        .reason = "subtraction of pointers to incompatible types",
    },
    {
        .name = "a same-sized record used as the wrong argument type",
        .source = "struct A { int a; }; struct B { int a; }; void g(struct A); void f(struct B b) { g(b); }\n",
        .reason = "a record argument of another type",
    },
    {
        .name = "a same-sized record used as the wrong result type",
        .source = "struct A { int a; }; struct B { int a; }; struct A f(struct B b) { return b; }\n",
        .reason = "a return of another type than the function's record",
    },
    {
        .name = "one same-sized record initialized from another",
        .source = "struct A { int a; }; struct B { int a; }; void f(struct B b) { struct A a = b; (void)a; }\n",
        .reason = "an assignment between different record types",
    },
    {
        .name = "one same-sized record assigned another",
        .source = "struct A { int a; }; struct B { int a; }; void f(struct A* a, struct B b) { *a = b; }\n",
        .reason = "an assignment between different record types",
    },
    {
        .name = "a conditional between same-sized records of different types",
        .source = "struct A { int a; }; struct B { int a; }; int f(int i, struct A a, struct B b) { return (i ? a : b).a; }\n",
        .reason = "a conditional between different record types",
    },
    {
        .name = "a constant conditional between same-sized records of different types",
        .source = "struct A { int a; }; struct B { int a; }; int f(struct A a, struct B b) { return (0 ? a : b).a; }\n",
        .reason = "a conditional between different record types",
    },
    {
        .name = "a parameter list's ... without a comma before it",
        .source = "long run(long x)\n{\n    long (*f)(const char* ...) = 0;\n    return x + (f != 0);\n}\n",
        .reason = "comma before its ...",
    },
    {
        .name = "a void parameter beside another",
        .source = "long run(long x)\n{\n    long (*f)(void, int) = 0;\n    return x + (f != 0);\n}\n",
        .reason = "void parameter",
    },
    {
        .name = "an array of arrays without their size",
        .source = "long run(long x)\n{\n    extern long table[2][];\n    return x;\n}\n",
        .reason = "incomplete",
    },
    {
        .name = "a file-scope register object",
        .source = "register int x;\n",
        .reason = "register storage at file scope",
    },
    {
        .name = "a file-scope auto object",
        .source = "auto int x;\n",
        .reason = "auto or register storage at file scope",
    },
    {
        .name = "a function defined with register storage",
        .source = "register int f(void) { return 0; }\n",
        .reason = "register storage at file scope",
    },
    {
        .name = "a block-scope function declared with auto storage",
        .source = "void f(void) { auto int g(void); }\n",
        .reason = "auto or register storage on a function",
    },
    {
        .name = "a file-scope inline object",
        .source = "inline int x;\n",
        .reason = "a function specifier outside a function declaration",
    },
    {
        .name = "a file-scope _Noreturn object",
        .source = "_Noreturn int x;\n",
        .reason = "a function specifier outside a function declaration",
    },
    {
        .name = "a local inline object",
        .source = "void f(void) { inline int x = 0; (void)x; }\n",
        .reason = "a function specifier outside a function declaration",
    },
    {
        .name = "a local _Noreturn object",
        .source = "void f(void) { _Noreturn int x; }\n",
        .reason = "a function specifier outside a function declaration",
    },
    {
        .name = "a typedef with a function specifier",
        .source = "typedef inline int T;\n",
        .reason = "a function specifier outside a function declaration",
    },
    {
        .name = "a function declared in a block with another type than the file's declaration",
        .source = "long other(long);\nlong run(long x)\n{\n    long other(double);\n    return x;\n}\n",
        .reason = "conflicts",
    },
    {
        .name = "a function declared in a block, then at file scope with another type",
        .source = "long run(long x)\n{\n    long other(long);\n    return x;\n}\nlong other(double);\n",
        .reason = "conflicts",
    },
    {
        .name = "an extern object declared in a block with another type",
        .source = "int shared;\nlong run(long x)\n{\n    extern long shared;\n    return x;\n}\n",
        .reason = "conflicts",
    },
    {
        .name = "a function definition with a conflicting return type",
        .source = "int f(void); long f(void) { return 0; }\n",
        .reason = "type conflicts",
    },
    {
        .name = "a function prototype with a conflicting return type after the definition",
        .source = "int f(void) { return 0; } long f(void);\n",
        .reason = "type conflicts",
    },
    {
        .name = "two incompatible file-scope function prototypes",
        .source = "int f(void); long f(void); long run(long x) { return x + f(); }\n",
        .reason = "type conflicts",
    },
    {
        .name = "function redeclarations with incompatible pointer parameters",
        .source = "void f(int* p); void f(long* p) { (void)p; }\n",
        .reason = "type conflicts",
    },
    {
        .name = "function redeclarations with differently qualified pointees",
        .source = "void f(const int* p); void f(int* p);\n",
        .reason = "type conflicts",
    },
    {
        .name = "function redeclarations returning pointers to different array types",
        .source = "int (*f(void))[3]; int (*f(void))[4];\n",
        .reason = "type conflicts",
    },
    {
        .name = "function redeclarations returning pointers to different record types",
        .source = "struct A; struct B; struct A* f(void); struct B* f(void);\n",
        .reason = "type conflicts",
    },
    {
        .name = "an object definition with a conflicting type",
        .source = "extern int x; long x = 3;\n",
        .reason = "type conflicts",
    },
    {
        .name = "two extern declarations with conflicting qualifiers",
        .source = "extern const int x; extern int x;\n",
        .reason = "type conflicts",
    },
    {
        .name = "two tentative definitions with conflicting types",
        .source = "int x; long x;\n",
        .reason = "type conflicts",
    },
    {
        .name = "a non-static object declaration following a static declaration",
        .source = "static int x; int x; int* f(void) { return &x; }\n",
        .reason = "conflicting linkage",
    },
    {
        .name = "a static object declaration following an external declaration",
        .source = "int x; static int x; int* f(void) { return &x; }\n",
        .reason = "conflicting linkage",
    },
    {
        .name = "a static function definition following an external declaration",
        .source = "int f(void); static int f(void) { return 0; } int g(void) { return f(); }\n",
        .reason = "conflicting linkage",
    },
    {
        .name = "a block extern of the same name as an automatic object in the block",
        .source = "void g(void) { int x; extern long x; }\n",
        .reason = "conflicts with a local of the same scope",
    },
    {
        .name = "a block extern of the same name as a static local in the block",
        .source = "void g(void) { static int x; extern int x; }\n",
        .reason = "conflicts with a local of the same scope",
    },
    {
        .name = "a block extern of the same name as a typedef in the block",
        .source = "void g(void) { typedef int T; extern int T; }\n",
        .reason = "conflicts with a local of the same scope",
    },
    {
        .name = "a block extern of the same name as an enumerator in the block",
        .source = "void g(void) { enum { K = 1 }; extern int K; }\n",
        .reason = "conflicts with a local of the same scope",
    },
    {
        .name = "a block automatic declaration of the same name as an earlier extern",
        .source = "void g(void) { extern int x; int x; x = 1; (void)x; }\n",
        .reason = "a local declaration conflicts with a declaration with linkage in the same scope",
    },
    {
        .name = "a block typedef of the same name as an earlier extern",
        .source = "void g(void) { extern int T; typedef int T; }\n",
        .reason = "a local declaration conflicts with a declaration with linkage in the same scope",
    },
    {
        .name = "an object declared thread-local, then not",
        .source = "extern _Thread_local long shared;\nlong shared;\nlong run(long x)\n{\n    return x;\n}\n",
        .reason = "thread-local",
    },
    {
        .name = "va_arg of a pointer that isn't a va_list",
        .source = "long run(long x)\n{\n    char* p = 0;\n    return x + __builtin_va_arg(p, int);\n}\n",
        .reason = "va_list",
    },
    {
        .name = "__builtin_prefetch's access that isn't a constant",
        .source = "long run(long x)\n{\n    __builtin_prefetch(&x, x & 1);\n    return x;\n}\n",
        .reason = "__builtin_prefetch",
    },
    {
        .name = "__builtin_prefetch's address that is an integer variable",
        .source = "void f(int x) { __builtin_prefetch(x); }\n",
        .reason = "__builtin_prefetch without an address",
    },
    {
        .name = "__builtin_prefetch's floating access argument",
        .source = "void f(int* p) { __builtin_prefetch(p, 0.0); }\n",
        .reason = "__builtin_prefetch's arguments that aren't integer constants",
    },
    {
        .name = "__builtin_prefetch's access folded from a floating sum (#4290)",
        .source_path = "tests/tape/prefetch-operands/access-float.c",
        .reason = "__builtin_prefetch's arguments that aren't integer constant expressions",
    },
    {
        .name = "__builtin_prefetch's locality folded from a floating sum (#4290)",
        .source_path = "tests/tape/prefetch-operands/locality-float.c",
        .reason = "__builtin_prefetch's arguments that aren't integer constant expressions",
    },
    {
        .name = "__builtin_prefetch's locality with a call's comma (#4290)",
        .source_path = "tests/tape/prefetch-operands/locality-call-comma.c",
        .reason = "__builtin_prefetch's arguments that aren't integer constant expressions",
    },
    {
        .name = "__builtin_prefetch's access with an assignment (#4290)",
        .source_path = "tests/tape/prefetch-operands/access-assign.c",
        .reason = "__builtin_prefetch's arguments that aren't integer constant expressions",
    },
    {
        .name = "__builtin_prefetch's null address with a call's comma (#4290)",
        .source_path = "tests/tape/prefetch-operands/address-call-comma-null.c",
        .reason = "__builtin_prefetch's address that is a constant but not an integer constant expression",
    },
    {
        .name = "__builtin_prefetch's address of a volatile object (#4290)",
        .source_path = "tests/tape/prefetch-operands/address-volatile.c",
        .reason = "__builtin_prefetch's address to a volatile object",
        .loud = true,
    },
    {
        .name = "__builtin_nan's integer payload argument",
        .source = "double f(void) { return __builtin_nan(1); }\n",
        .reason = "a NaN builtin without a valid payload argument",
    },
    {
        .name = "__builtin_nanf's missing payload argument in a static initializer",
        .source = "float value = __builtin_nanf();\n",
        .reason = "a NaN builtin without a valid payload argument",
    },
    {
        // (#4209: clang folds a literal alone, and calls nan with another pointer.)
        .name = "__builtin_nan of a pointer that isn't a string literal",
        .source = "double f(const char* s) { return __builtin_nan(s); }\n",
        .reason = "a NaN builtin whose payload isn't a string literal: a call at run time",
    },
    {
        .name = "__builtin_nanf of a string literal plus an offset",
        .source = "float f(void) { return __builtin_nanf(\"0x42\" + 1); }\n",
        .reason = "a NaN builtin whose payload isn't a string literal: a call at run time",
    },
    {
        .name = "__builtin_nan of a null pointer constant",
        .source = "double f(void) { return __builtin_nan(0); }\n",
        .reason = "a NaN builtin without a valid payload argument",
    },
    {
        .name = "__builtin_nan of a prefix without digits",
        .source = "double f(void) { return __builtin_nan(\"0x\"); }\n",
        .reason = "a NaN builtin whose payload string clang doesn't read: a call at run time",
    },
    {
        .name = "__builtin_nanl of an octal payload with a digit past 7",
        .source = "long double f(void) { return __builtin_nanl(\"08\"); }\n",
        .reason = "a NaN builtin whose payload string clang doesn't read: a call at run time",
    },
    {
        .name = "__builtin_nanf of a payload with a capital octal prefix",
        .source = "float f(void) { return __builtin_nanf(\"0O17\"); }\n",
        .reason = "a NaN builtin whose payload string clang doesn't read: a call at run time",
    },
    {
        .name = "__builtin_nan of a payload with a NUL in it",
        .source = "double f(void) { return __builtin_nan(\"4\\0\"); }\n",
        .reason = "a NaN builtin whose payload string clang doesn't read: a call at run time",
    },
    {
        .name = "__builtin_nan of a payload that isn't a number, in a static initializer",
        .source = "double value = __builtin_nan(\"1.5\");\n",
        .reason = "a NaN builtin whose payload string clang doesn't read: a call at run time",
    },
    {
        .name = "__builtin_infl given an argument",
        .source = "long double f(void) { return __builtin_infl(1); }\n",
        .reason = "an infinity builtin's argument count",
    },
    {
        .name = "__builtin_inf given an argument in a static initializer",
        .source = "double value = __builtin_inf(1);\n",
        .reason = "an infinity builtin's argument count",
    },
    {
        .name = "__builtin_trap given an argument",
        .source = "void f(void) { __builtin_trap(1); }\n",
        .reason = "a terminating builtin's argument count",
    },
    {
        .name = "__sync_synchronize given an argument",
        .source = "void f(void) { __sync_synchronize(1); }\n",
        .reason = "a synchronization builtin's argument count",
    },
    {
        .name = "__builtin_assume of a record",
        .source = "struct S\n{\n    long a;\n};\nlong run(long x)\n{\n    struct S s = { x };\n    __builtin_assume(s);\n    return x;\n}\n",
        .reason = "__builtin_assume",
    },
    {
        .name = "an increment in __builtin_assume's operand, without -w (-Wassume; #4207)",
        .source = "long run(long x)\n{\n    __builtin_assume(++x > 0);\n    return x;\n}\n",
        .reason = "(-Wassume)",
        .loud = true,
    },
    {
        .name = "a call of a function neither const nor pure in __builtin_assume's operand, without -w (-Wassume; #4207)",
        .source = "long work(long);\nlong run(long x)\n{\n    __builtin_assume(work(x) > 0);\n    return x;\n}\n",
        .reason = "(-Wassume)",
        .loud = true,
    },
    {
        .name = "a volatile object compared in place in __builtin_assume's operand, without -w (-Wassume; #4196, #4207)",
        .source = "volatile long v = 3;\nlong run(long x)\n{\n    __builtin_assume(v > 0);\n    return x;\n}\n",
        .reason = "(-Wassume)",
        .loud = true,
    },
    {
        .name = "a volatile member read in __builtin_assume's operand, without -w (-Wassume; #4196, #4207)",
        .source = "struct S\n{\n    volatile long m;\n};\nstruct S s = { 4 };\nlong run(long x)\n{\n    __builtin_assume(s.m);\n    return x;\n}\n",
        .reason = "(-Wassume)",
        .loud = true,
    },
    {
        .name = "__builtin_assume's name in parentheses, called (the full pipeline's refusal; #4207)",
        .source = "long run(long x)\n{\n    (__builtin_assume)(x > 0);\n    return x;\n}\n",
        .reason = "a hint's builtin that isn't called",
    },
    {
        .name = "an increment in __builtin_expect's second argument, which clang doesn't run where the first folds (#4207)",
        .source = "long run(long x)\n{\n    long i = 0;\n    long r = __builtin_expect(1, ++i);\n    return x + r + i;\n}\n",
        .reason = "an effect in __builtin_expect's second argument",
    },
    {
        .name = "a call in __builtin_expect's second argument (#4207)",
        .source = "long work(long);\nlong run(long x)\n{\n    return __builtin_expect(x, work(x));\n}\n",
        .reason = "an effect in __builtin_expect's second argument",
    },
    {
        .name = "an assignment in __builtin_expect's second argument (#4207)",
        .source = "long run(long x)\n{\n    long r = __builtin_expect(x, x = 1);\n    return r + x;\n}\n",
        .reason = "an effect in __builtin_expect's second argument",
    },
    {
        .name = "a volatile object discarded as __builtin_expect's second argument, which clang reads where the first doesn't fold (#4196, #4207)",
        .source = "volatile long v = 3;\nlong run(long x)\n{\n    return __builtin_expect(x, v);\n}\n",
        .reason = "an effect in __builtin_expect's second argument",
    },
    {
        .name = "a volatile object added in place in __builtin_expect's second argument (#4196, #4207)",
        .source = "volatile long v = 3;\nlong run(long x)\n{\n    return __builtin_expect(x, x + v);\n}\n",
        .reason = "an effect in __builtin_expect's second argument",
    },
    {
        .name = "a warn_unused_result typedef",
        .source = "typedef long Required __attribute__((warn_unused_result));\nRequired work(long);\nlong run(long x)\n{\n    return work(x);\n}\n",
        .reason = "warn_unused_result",
    },
    {
        .name = "sizeof of a parameter declared as an array (-Wsizeof-array-argument)",
        .source = "long run(long x, long values[4])\n{\n    return x + (long)sizeof(values);\n}\n",
        .reason = "-Wsizeof-array-argument",
        .loud = true,
    },
    {
        .name = "sizeof of memset's pointer as its length (-Wsizeof-pointer-memaccess)",
        .source = "typedef unsigned long size_t;\nvoid* memset(void*, int, size_t);\nlong run(long x)\n{\n    long* p = &x;\n    memset(p, 0, sizeof(p));\n    return x;\n}\n",
        .reason = "-Wsizeof-pointer-memaccess",
        .loud = true,
    },
    {
        .name = "an enumerator named twice",
        .source = "enum E\n{\n    A = 1,\n    A = 2\n};\nlong run(long x)\n{\n    return x;\n}\n",
        .reason = "enumerator",
    },
    {
        .name = "an enumerator with a mode",
        .source = "enum E\n{\n    A __attribute__((mode(QI))) = 1\n};\nlong run(long x)\n{\n    return x + A;\n}\n",
        .reason = "enumerator",
    },
    {
        .name = "a typedef of an array named again with a size",
        .source = "typedef long Row[];\ntypedef long Row[3];\nlong run(long x)\n{\n    return x;\n}\n",
        .reason = "typedef named again",
    },
    {
        .name = "a struct that ends with a flexible array member before another member",
        .source = "struct S\n{\n    long n;\n    long a[];\n};\nstruct P\n{\n    struct S s;\n    long after;\n};\nlong run(long x)\n{\n    return x + (long)sizeof(struct P);\n}\n",
        .reason = "flexible array member",
    },
    {
        .name = "a #pragma clang diagnostic that turns a warning on",
        .source = "#pragma clang diagnostic warning \"-Wunused-variable\"\nlong run(long x)\n{\n    long unused;\n    return x;\n}\n",
        .reason = "#pragma",
    },
    {
        .name = "a call of a deprecated function (-Wdeprecated-declarations)",
        .source = "static long old(long x) __attribute__((deprecated));\nstatic long old(long x)\n{\n    return x;\n}\nlong run(long x)\n{\n    return old(x);\n}\n",
        .reason = "deprecated",
    },
    {
        .name = "a deprecated enumerator",
        .source = "enum E\n{\n    OLD __attribute__((deprecated)) = 1\n};\nlong run(long x)\n{\n    return x + OLD;\n}\n",
        .reason = "deprecated",
    },
    {
        .name = "_Alignas on a typedef",
        .source = "_Alignas(8) typedef int I;\nlong run(long x)\n{\n    return x;\n}\n",
        .reason = "_Alignas",
    },
    {
        .name = "_Alignas on a function",
        .source = "_Alignas(8) long run(long x);\nlong run(long x)\n{\n    return x;\n}\n",
        .reason = "_Alignas",
    },
    {
        .name = "* of a null pointer constant (-Wnull-dereference)",
        .source = "long run(long x)\n{\n    if (x > 100)\n    {\n        *(long*)0 = x;\n    }\n    return x;\n}\n",
        .reason = "-Wnull-dereference",
    },
    {
        .name = "an atomic exchange of a const object",
        .source = "long run(long x)\n{\n    const long* p = &x;\n    return __atomic_exchange_n(p, 1, 5);\n}\n",
        .reason = "const object",
    },
    {
        .name = "an atomic store through a pointer to const (clang's error, #4214)",
        .source = "long run(long x)\n{\n    const long* p = &x;\n    __atomic_store_n(p, 2, 0);\n    return x;\n}\n",
        .reason = "const object",
    },
    {
        .name = "an atomic store through a pointer to a const volatile object (clang's error, #4214)",
        .source = "long run(long x)\n{\n    const volatile long* p = &x;\n    __atomic_store_n(p, 2, 5);\n    return x;\n}\n",
        .reason = "const object",
    },
    {
        .name = "an atomic store through a pointer to a pointer const itself (clang's error, #4214)",
        .source = "long run(long x)\n{\n    long* q = &x;\n    long* const* pp = &q;\n    __atomic_store_n(pp, 0, 5);\n    return x;\n}\n",
        .reason = "const object",
    },
    {
        .name = "an atomic fetch-or of a const object (clang's error, #4214)",
        .source = "long run(long x)\n{\n    const long* p = &x;\n    return __atomic_fetch_or(p, 1, 5);\n}\n",
        .reason = "const object",
    },
    {
        .name = "an atomic compare-exchange of a const object (clang's error, #4214)",
        .source = "long run(long x)\n{\n    long e = x;\n    const long* p = &x;\n    return __atomic_compare_exchange_n(p, &e, 1, 0, 5, 5);\n}\n",
        .reason = "const object",
    },
    {
        .name = "an atomic compare-exchange whose expected object is const (-Wincompatible-pointer-types-discards-qualifiers, left with -w too, #4214)",
        .source = "long run(long x)\n{\n    const long e = x;\n    int ok = __atomic_compare_exchange_n(&x, &e, 1, 0, 5, 5);\n    return x + ok;\n}\n",
        .reason = "expected object is qualified",
    },
    {
        .name = "an atomic compare-exchange whose expected object is volatile (-Wincompatible-pointer-types-discards-qualifiers, left with -w too, #4214)",
        .source = "long run(long x)\n{\n    volatile long e = x;\n    int ok = __atomic_compare_exchange_n(&x, &e, 1, 0, 5, 5);\n    return x + ok;\n}\n",
        .reason = "expected object is qualified",
    },
    {
        .name = "__builtin_offsetof without a member designator (clang's error, #4215)",
        .source = "struct S { int a; };\nlong run(long x)\n{\n    return x + __builtin_offsetof(struct S,);\n}\n",
        .reason = "without a member designator",
    },
    {
        .name = "__builtin_offsetof's subscript of a scalar member (clang's error, #4215)",
        .source = "struct S { int a; };\nlong run(long x)\n{\n    return x + __builtin_offsetof(struct S, a[2]);\n}\n",
        .reason = "isn't an array",
    },
    {
        .name = "__builtin_offsetof's subscript of a pointer member (clang's error, #4215)",
        .source = "struct S { int a; int* p; };\nlong run(long x)\n{\n    return x + __builtin_offsetof(struct S, p[1]);\n}\n",
        .reason = "isn't an array",
    },
    {
        .name = "__builtin_offsetof's subscript of an array's element that is a scalar (clang's error, #4215)",
        .source = "struct S { int a[3]; };\nlong run(long x)\n{\n    return x + __builtin_offsetof(struct S, a[1][0]);\n}\n",
        .reason = "isn't an array",
    },
    {
        .name = "a pointer compared with an integer variable on its right, without -w (-Wpointer-integer-compare, #4216)",
        .source = "long run(long x)\n{\n    long* p = &x;\n    return p == x;\n}\n",
        .reason = "-Wpointer-integer-compare",
        .loud = true,
    },
    {
        .name = "a pointer compared with an int parameter on its right, without -w (-Wpointer-integer-compare, #4216)",
        .source = "static int f(int* p, int n)\n{\n    return p != n;\n}\nlong run(long x)\n{\n    return x + f(0, 1);\n}\n",
        .reason = "-Wpointer-integer-compare",
        .loud = true,
    },
    {
        .name = "a pointer ordered against an integer variable on its right, without -w (#4216)",
        .source = "long run(long x)\n{\n    long* p = &x;\n    return p < x;\n}\n",
        .reason = "an ordered comparison of a pointer and an integer",
        .loud = true,
    },
    {
        .name = "a pointer compared with a constant past 32 bits, without -w (-Wpointer-integer-compare, #4216)",
        .source = "long run(long x)\n{\n    long* p = &x;\n    return p == 0x100000000;\n}\n",
        .reason = "-Wpointer-integer-compare",
        .loud = true,
    },
    {
        .name = "a builtin function's name that isn't called",
        .source = "long run(long x)\n{\n    (void)__builtin_trap;\n    return x;\n}\n",
        .reason = "isn't called",
    },
    {
        .name = "a bitwise operator applied to a comparison",
        .source = "long f(long x, long y, long z) { return x & y == z; }\n",
        .reason = "precedence",
        .loud = true,
    },
    {
        .name = "a shift by an unparenthesized sum",
        .source = "long f(long x, long y, long z) { return x << y + z; }\n",
        .reason = "precedence",
        .loud = true,
    },
    {
        .name = "a logical negation compared with an integer",
        .source = "long f(long x, long y, long z) { return !x == y; }\n",
        .reason = "precedence",
        .loud = true,
    },
    {
        .name = "a shift by a floating sum with warnings disabled",
        .source = "long f(long x, long y, double z) { return x << y + z; }\n",
        .reason = "floating operands",
    },
    {
        .name = "chained relational comparisons with warnings disabled",
        .source = "long f(long x, long y, long z) { return x < y <= z; }\n",
        .reason = "precedence",
    },
    {
        .name = "a comparison inside & in an enumerator's value (-Wparentheses)",
        .source = "enum E\n{\n    A = 1 < 2 & 3\n};\nlong run(long x)\n{\n    return x + A;\n}\n",
        .reason = "precedence",
    },
    {
        .name = "a float compared with a double constant it can't hold (-Wliteral-range)",
        .source = "long run(long x)\n{\n    float f = (float)x;\n    return f == 0.1;\n}\n",
        .reason = "-Wliteral-range",
        .loud = true,
    },
    {
        .name = "an if whose unbraced body's if has an else (-Wdangling-else)",
        .source = "long run(long x)\n{\n    if (x > 1)\n        if (x > 2)\n            x += 1;\n        else\n            x -= 1;\n    return x;\n}\n",
        .reason = "-Wdangling-else",
        .loud = true,
    },
    {
        .name = "an if whose unbraced loop's if has an else (-Wdangling-else)",
        .source = "long run(long x)\n{\n    if (x > 1)\n        while (x > 10)\n            if (x > 20)\n                x -= 2;\n            else\n                x -= 1;\n    return x;\n}\n",
        .reason = "-Wdangling-else",
        .loud = true,
    },
    {
        .name = "an external array's sizeof divided by another element's (-Wsizeof-array-div, #4729)",
        .source = "extern int table[4];\nlong run(long x)\n{\n    return x + (long)(sizeof(table) / sizeof(short));\n}\n",
        .reason = "-Wsizeof-array-div",
        .loud = true,
        .pic = true,
    },
    {
        .name = "a variable length array's sizeof divided by another element's (-Wsizeof-array-div, #4729)",
        .source = "long run(long x)\n{\n    int a[x + 1];\n    return (long)(sizeof(a) / sizeof(short));\n}\n",
        .reason = "-Wsizeof-array-div",
        .loud = true,
    },
    {
        .name = "an external pointer's sizeof divided by its pointee's (-Wsizeof-pointer-div, #4729)",
        .source = "extern int* gp;\nlong run(long x)\n{\n    return x + (long)(sizeof(gp) / sizeof(gp[0]));\n}\n",
        .reason = "-Wsizeof-pointer-div",
        .loud = true,
        .pic = true,
    },
    {
        .name = "sizeof of an address as memset's length (-Wsizeof-pointer-memaccess, #4729)",
        .source = "void* memset(void* s, int c, unsigned long n);\nstruct S { long a, b; };\nlong run(long x)\n{\n    struct S s;\n    memset(&s, 0, sizeof(&s));\n    return x + s.a;\n}\n",
        .reason = "-Wsizeof-pointer-memaccess",
        .loud = true,
    },
    {
        .name = "sizeof of an external pointer as memset's length (-Wsizeof-pointer-memaccess, #4729)",
        .source = "void* memset(void* s, int c, unsigned long n);\nextern int* gp;\nlong run(long x)\n{\n    if (x < 0)\n        memset(gp, 0, sizeof(gp));\n    return x;\n}\n",
        .reason = "-Wsizeof-pointer-memaccess",
        .loud = true,
        .pic = true,
    },
    {
        .name = "a pointer compared with a wide string literal (-Wstring-compare, #4729)",
        .source = "long run(long x)\n{\n    const int* s = 0;\n    return x + (s == L\"abc\");\n}\n",
        .reason = "-Wstring-compare",
        .loud = true,
    },
    {
        .name = "a wide string literal added to (-Wstring-plus-int, #4729)",
        .source = "long run(long x)\n{\n    const int* p = L\"abc\" + x;\n    return *p;\n}\n",
        .reason = "-Wstring-plus-int",
        .loud = true,
    },
    {
        .name = "a character pointer added to a character literal (-Wstring-plus-char, #4729)",
        .source_path = "tests/tape/string-plus-char/pointer-plus-char.c",
        .reason = "-Wstring-plus-char",
        .loud = true,
    },
    {
        .name = "a character array added to a character literal (-Wstring-plus-char, #4729)",
        .source_path = "tests/tape/string-plus-char/array-plus-char.c",
        .reason = "-Wstring-plus-char",
        .loud = true,
    },
    {
        .name = "a character literal added to a character pointer (-Wstring-plus-char, #4729)",
        .source_path = "tests/tape/string-plus-char/char-plus-pointer.c",
        .reason = "-Wstring-plus-char",
        .loud = true,
    },
    {
        .name = "a character pointer added to a null character literal (-Wstring-plus-char, #4729)",
        .source_path = "tests/tape/string-plus-char/null-char.c",
        .reason = "-Wstring-plus-char",
        .loud = true,
    },
    {
        .name = "a character pointer added to a negative byte literal (-Wstring-plus-char, #4729)",
        .source_path = "tests/tape/string-plus-char/negative-byte.c",
        .reason = "-Wstring-plus-char",
        .loud = true,
    },
    {
        .name = "a character pointer added to a wide character literal (-Wstring-plus-char, #4729)",
        .source_path = "tests/tape/string-plus-char/wide-char.c",
        .reason = "-Wstring-plus-char",
        .loud = true,
    },
    {
        .name = "a character pointer added to a char32_t literal (-Wstring-plus-char, #4729)",
        .source_path = "tests/tape/string-plus-char/utf32-char.c",
        .reason = "-Wstring-plus-char",
        .loud = true,
    },
    {
        .name = "a character pointer added to a macro's character literal (-Wstring-plus-char, #4729)",
        .source_path = "tests/tape/string-plus-char/macro-char.c",
        .reason = "-Wstring-plus-char",
        .loud = true,
    },
    {
        .name = "a global character array in an initializer added to a character literal (-Wstring-plus-char, #4729)",
        .source_path = "tests/tape/string-plus-char/global-array-char.c",
        .reason = "-Wstring-plus-char",
        .loud = true,
    },
    {
        .name = "a character literal added to a character pointer in sizeof (-Wstring-plus-char, #4729)",
        .source_path = "tests/tape/string-plus-char/sizeof-expr.c",
        .reason = "-Wstring-plus-char",
        .loud = true,
    },
    {
        .name = "a character pointer added to a char16_t literal (a UTF character constant, #4729)",
        .source_path = "tests/tape/string-plus-char/utf16-char.c",
        .reason = "a UTF character constant",
        .loud = true,
        .quiet_reason = "a UTF character constant",
    },
    {
        .name = "a string literal added to (-Wstring-plus-int)",
        .source = "long run(long x)\n{\n    const char* s = \"abcdef\" + 2;\n    return x + s[0];\n}\n",
        .reason = "-Wstring-plus-int",
        .loud = true,
    },
    {
        .name = "a string literal compared (-Wstring-compare)",
        .source = "long run(long x)\n{\n    const char* s = x > 3 ? \"a\" : \"b\";\n    return s == \"a\";\n}\n",
        .reason = "-Wstring-compare",
        .loud = true,
    },
    {
        .name = "an object's address compared with null (-Wtautological-pointer-compare)",
        .source = "long run(long x)\n{\n    long y = x;\n    return &y != 0;\n}\n",
        .reason = "-Wtautological-pointer-compare",
        .loud = true,
    },
    {
        .name = "an if's condition that is an assignment (-Wparentheses)",
        .source = "long run(long x)\n{\n    long y = 0;\n    if (y = x)\n        return y;\n    return 0;\n}\n",
        .reason = "-Wparentheses",
        .loud = true,
    },
    {
        .name = "a while's condition that is an assignment (-Wparentheses)",
        .source = "long run(long x)\n{\n    long r = 0;\n    while (x = x - 1)\n        r += 1;\n    return r;\n}\n",
        .reason = "-Wparentheses",
        .loud = true,
    },
    {
        .name = "a do statement's condition in extraneous parentheses (-Wparentheses-equality)",
        .source = "long run(long x)\n{\n    do\n        x += 1;\n    while ((x == 3));\n    return x;\n}\n",
        .reason = "-Wparentheses-equality",
        .loud = true,
    },
    {
        .name = "a for statement's condition in extraneous parentheses (-Wparentheses-equality)",
        .source = "long run(long x)\n{\n    for (long i = 0; (i == 0); i += 1)\n        x += 1;\n    return x;\n}\n",
        .reason = "-Wparentheses-equality",
        .loud = true,
    },
    {
        .name = "an automatic object with a weak attribute (clang's error: no linkage)",
        .source = "long run(long x)\n{\n    long y __attribute__((weak)) = x;\n    return y;\n}\n",
        .reason = "a weak declaration without linkage",
    },
    {
        .name = "an automatic object with a weak attribute among its specifiers (clang's error: no linkage)",
        .source = "long run(long x)\n{\n    __attribute__((weak)) long y = x;\n    return y;\n}\n",
        .reason = "a weak declaration without linkage",
    },
    {
        .name = "an automatic pointer const itself assigned (clang's error)",
        .source = "long run(long x)\n{\n    long* const p = &x;\n    p = 0;\n    return x;\n}\n",
        .reason = "an assignment, ++ or -- of a const object",
    },
    {
        .name = "an automatic pointer const itself, parenthesized, assigned (clang's error)",
        .source = "long run(long x)\n{\n    long* const p = &x;\n    (p) = 0;\n    return x;\n}\n",
        .reason = "an assignment, ++ or -- of a const object",
    },
    {
        .name = "a parameter declared `a[const 2]` assigned (clang's error)",
        .source = "static long f(long a[const 2])\n{\n    a = 0;\n    return 1;\n}\nlong run(long x)\n{\n    long a[2] = { x, x };\n    return f(a);\n}\n",
        .reason = "an assignment, ++ or -- of a const object",
    },
    {
        .name = "a function pointer parameter const itself assigned (clang's error)",
        .source = "static long g(long v)\n{\n    return v;\n}\nstatic long f(long (*const h)(long), long v)\n{\n    h = g;\n    return h(v);\n}\nlong run(long x)\n{\n    return f(g, x);\n}\n",
        .reason = "an assignment, ++ or -- of a const object",
    },
    {
        .name = "const on a pointer's typedef, incremented (clang's error)",
        .source = "typedef long* LP;\nlong run(long x)\n{\n    const LP p = &x;\n    p++;\n    return x;\n}\n",
        .reason = "an assignment, ++ or -- of a const object",
    },
    {
        .name = "a parameter that is const on a pointer's typedef, assigned (clang's error)",
        .source = "typedef long* LP;\nstatic long f(const LP p)\n{\n    p = 0;\n    return 1;\n}\nlong run(long x)\n{\n    return f(&x);\n}\n",
        .reason = "an assignment, ++ or -- of a const object",
    },
    {
        .name = "a typedef of a pointer const itself, added to (clang's error)",
        .source = "typedef long* const CLP;\nlong run(long x)\n{\n    CLP p = &x;\n    p += 1;\n    return x;\n}\n",
        .reason = "an assignment, ++ or -- of a const object",
    },
    {
        .name = "a static local of a typedef of a pointer const itself, assigned (clang's error)",
        .source = "typedef long* const CLP;\nlong run(long x)\n{\n    static CLP p = 0;\n    p = &x;\n    return x;\n}\n",
        .reason = "an assignment, ++ or -- of a const object",
    },
    {
        .name = "typeof of a pointer const itself, assigned (clang's error)",
        .source = "long run(long x)\n{\n    long* const p = &x;\n    __typeof__(p) q = p;\n    q = 0;\n    return x;\n}\n",
        .reason = "an assignment, ++ or -- of a const object",
    },
    {
        .name = "a file-scope pointer const itself assigned (clang's error)",
        .source = "static long* const g = 0;\nlong run(long x)\n{\n    g = &x;\n    return x;\n}\n",
        .reason = "an assignment, ++ or -- of a const object",
    },
    {
        .name = "a tentative definition of an array without its size that nothing completes (-Wtentative-definition-array)",
        .source = "static long tab[];\nlong run(long x)\n{\n    return x + tab[0];\n}\n",
        .reason = "-Wtentative-definition-array",
    },
    {
        .name = "an array without its size defined twice, the second with an initializer of another size (clang's error)",
        .source = "static long tab[];\nstatic long tab[2] = { 1, 2, 3 };\nlong run(long x)\n{\n    return x + tab[0];\n}\n",
    },
    {
        .name = "an element of a pointer to pointers const themselves assigned (clang's error)",
        .source = "static long store(long* const* p, long* v)\n{\n    p[0] = v;\n    return 0;\n}\nlong run(long x)\n{\n    long* a[1] = { 0 };\n    return x + store(a, &x);\n}\n",
        .reason = "an assignment, ++ or -- of a const object",
    },
    {
        .name = "an element of an array of pointers const themselves assigned (clang's error)",
        .source = "static long x0;\nstatic long* const table[2] = { &x0, &x0 };\nlong run(long x)\n{\n    table[1] = 0;\n    return x;\n}\n",
        .reason = "an assignment, ++ or -- of a const object",
    },
    {
        .name = "a non-const record's member that is a pointer const itself, assigned through -> (clang's error)",
        .source = "struct S\n{\n    long* const p;\n};\nstatic void set(struct S* s)\n{\n    s->p = 0;\n}\nlong run(long x)\n{\n    struct S s = { &x };\n    set(&s);\n    return x;\n}\n",
        .reason = "an assignment, ++ or -- of a const object",
    },
    {
        .name = "a const record's pointer member assigned (clang's error)",
        .source = "struct S\n{\n    long* p;\n};\nstatic void set(const struct S* s, long* v)\n{\n    s->p = v;\n}\nlong run(long x)\n{\n    struct S s = { 0 };\n    set(&s, &x);\n    return x;\n}\n",
        .reason = "an assignment, ++ or -- of a const object",
    },
    {
        .name = "a record with a const field in a union's struct, assigned (clang's error)",
        .source = "struct M\n{\n    const long m;\n};\nunion V\n{\n    struct M s;\n    long i;\n};\nlong run(long x)\n{\n    union V a = { { x } };\n    union V b = { { 1 } };\n    a = b;\n    return a.i;\n}\n",
        .reason = "an assignment of a record with a const member",
    },
    {
        .name = "a record whose member is const on a pointer's typedef, assigned (clang's error)",
        .source = "typedef long* LP;\nstruct A\n{\n    const LP p;\n};\nlong run(long x)\n{\n    struct A a = { &x };\n    struct A b = { 0 };\n    a = b;\n    return x;\n}\n",
        .reason = "an assignment of a record with a const member",
    },
    {
        .name = "a record whose member's typedef is a pointer const itself, assigned (clang's error)",
        .source = "typedef long* const CLP;\nstruct A\n{\n    CLP p;\n};\nlong run(long x)\n{\n    struct A a = { &x };\n    struct A b = { 0 };\n    a = b;\n    return x;\n}\n",
        .reason = "an assignment of a record with a const member",
    },
    {
        .name = "the address of a comma's value (clang's error)",
        .source = "long run(long x)\n{\n    long* p = &((void)0, x);\n    return *p;\n}\n",
        .reason = "the address of something that isn't an object",
    },
    {
        .name = "the address of a comma's function (clang's error)",
        .source = "static long one(void)\n{\n    return 1;\n}\nlong run(long x)\n{\n    return (&((void)0, one))() + x;\n}\n",
        .reason = "the address of something that isn't an object",
    },
    {
        .name = "a member of a comma's record assigned (clang's error)",
        .source = "struct S\n{\n    long m;\n};\nlong run(long x)\n{\n    struct S s = { x };\n    ((void)0, s).m = 1;\n    return s.m;\n}\n",
        .reason = "an assignment to something that isn't an object",
    },
    {
        .name = "the address of a cast to a value's own type (clang's error)",
        .source = "long run(long x)\n{\n    long* p = &(long)x;\n    return *p;\n}\n",
        .reason = "the address of something that isn't an object",
    },
    {
        .name = "a unary +'s value assigned (clang's error)",
        .source = "long run(long x)\n{\n    +x = 1;\n    return x;\n}\n",
        .reason = "an assignment to something that isn't an object",
    },
    {
        .name = "a member of a call's record assigned (clang's error)",
        .source = "struct S\n{\n    long m;\n};\nstatic struct S make(long v)\n{\n    struct S s = { v };\n    return s;\n}\nlong run(long x)\n{\n    make(x).m = 1;\n    return x;\n}\n",
        .reason = "an assignment to something that isn't an object",
    },
    {
        .name = "the address of a call's record's array (clang's error)",
        .source = "struct S\n{\n    long a[2];\n};\nstatic struct S make(long v)\n{\n    struct S s = { { v, v } };\n    return s;\n}\nlong run(long x)\n{\n    long (*p)[2] = &make(x).a;\n    return (*p)[0];\n}\n",
        .reason = "the address of something that isn't an object",
    },
    {
        .name = "the address of a call's record (clang's error)",
        .source = "struct S\n{\n    long m;\n};\nstatic struct S make(long v)\n{\n    struct S s = { v };\n    return s;\n}\nlong run(long x)\n{\n    struct S* p = &make(x);\n    return p->m;\n}\n",
        .reason = "the address of something that isn't an object",
    },
    {
        .name = "the address of a conditional's record's member (clang's error)",
        .source = "struct S\n{\n    long m;\n};\nlong run(long x)\n{\n    struct S s = { x };\n    struct S t = { 2 };\n    long* p = &(x > 3 ? s : t).m;\n    return *p;\n}\n",
        .reason = "the address of something that isn't an object",
    },
    {
        .name = "a conditional's record assigned (clang's error)",
        .source = "struct S\n{\n    long m;\n};\nlong run(long x)\n{\n    struct S s = { x };\n    struct S t = { 2 };\n    (x > 3 ? s : t) = s;\n    return s.m;\n}\n",
        .reason = "an assignment to something that isn't an object",
    },
    {
        .name = "a compound assignment to a negative constant, a constant expression or a register's value (clang's error; #4678)",
        .source = "enum E\n{\n    A = -1\n};\nlong run(long x)\n{\n    -1 += 1;\n    ~0 |= 1;\n    -1.0 += 1;\n    1 - 2 += 1;\n    (char)-1 += 1;\n    A += 1;\n    x = -1 <<= 1;\n    (x + 1) += 1;\n    return x;\n}\n",
        .reason = "an assignment to something that isn't an object",
    },
    {
        .name = "a floating binary operator without its right operand in __builtin_constant_p under FENV_ACCESS (clang's error; #4678)",
        .source = "#pragma STDC FENV_ACCESS ON\nlong run(long x)\n{\n    double d = (double)x;\n    return __builtin_constant_p(1.0 /) + __builtin_constant_p(1.0f *) + __builtin_constant_p(d /) + __builtin_constant_p(1.0 <);\n}\n",
        .reason = "expected an expression",
    },
    {
        .name = "a constant conditional assigned (clang's error; #4206)",
        .source = "long run(long x)\n{\n    long a = x;\n    long b = 2;\n    (1 ? a : b) = 5;\n    return a;\n}\n",
        .reason = "an assignment to something that isn't an object",
    },
    {
        .name = "a constant conditional incremented (clang's error; #4206)",
        .source = "long run(long x)\n{\n    long a = x;\n    long b = 2;\n    (0 ? a : b)++;\n    return b;\n}\n",
        .reason = "an assignment to something that isn't an object",
    },
    {
        .name = "the address of a constant conditional (clang's error; #4206)",
        .source = "long run(long x)\n{\n    long a = x;\n    long b = 2;\n    long* p = &(1 ? a : b);\n    return *p;\n}\n",
        .reason = "the address of something that isn't an object",
    },
    {
        .name = "a constant conditional's record's member assigned (clang's error; #4206)",
        .source = "struct S\n{\n    long m;\n};\nlong run(long x)\n{\n    struct S s = { x };\n    struct S t = { 2 };\n    (1 ? s : t).m = 5;\n    return s.m;\n}\n",
        .reason = "an assignment to something that isn't an object",
    },
    {
        .name = "a constant conditional of an int and a record (clang's error; #4206)",
        .source = "struct S\n{\n    long m;\n};\nlong run(long x)\n{\n    return x + (1 ? 3 : (struct S){ x });\n}\n",
        .reason = "a conditional whose arms' types the path doesn't join",
    },
    {
        .name = "a member of an assignment's record assigned (clang's error)",
        .source = "struct S\n{\n    long m;\n};\nlong run(long x)\n{\n    struct S s = { x };\n    struct S t = { 2 };\n    (s = t).m = 1;\n    return s.m;\n}\n",
        .reason = "an assignment to something that isn't an object",
    },
    {
        .name = "the address of a long double cast (clang's error)",
        .source = "long run(long x)\n{\n    long double d = x;\n    long double* p = &(long double)d;\n    return (long)*p;\n}\n",
        .reason = "the address of something that isn't an object",
    },
    {
        .name = "a hex escape in a static assertion's message (clang's error)",
        .source = "_Static_assert(1, \"\\x61\");\nlong run(long x)\n{\n    return x;\n}\n",
        .reason = "a numeric escape or \\e in a string that isn't evaluated (a static assertion's message, an attribute's argument)",
    },
    {
        .name = "an octal escape a macro joins to a static assertion's message, in a function (clang's error)",
        .source = "#define MESSAGE \"\\141\"\nlong run(long x)\n{\n    _Static_assert(1, \"first \" MESSAGE);\n    return x;\n}\n",
        .reason = "a numeric escape or \\e in a string that isn't evaluated (a static assertion's message, an attribute's argument)",
    },
    {
        .name = "a numeric escape a stringizing makes of a stray backslash, in a static assertion's message (clang's error)",
        .source = "#define S(x) #x\n_Static_assert(1, S(\\x61));\nlong run(long x)\n{\n    return x;\n}\n",
        .reason = "a numeric escape or \\e in a string that isn't evaluated (a static assertion's message, an attribute's argument)",
    },
    {
        .name = "a hex escape in a static assertion's message among a record's members (clang's error)",
        .source = "struct S\n{\n    _Static_assert(1, \"\\x61\");\n    long l;\n};\nlong run(long x)\n{\n    struct S s = { x };\n    return s.l;\n}\n",
        .reason = "a numeric escape or \\e in a string that isn't evaluated (a static assertion's message, an attribute's argument)",
    },
    {
        .name = "GNU's \\e in a static assertion's message (clang's error)",
        .source = "_Static_assert(sizeof(\"\\e\") == 2, \"escape \\e\");\nlong run(long x)\n{\n    return x + \"\\E\"[0];\n}\n",
        .reason = "a numeric escape or \\e in a string that isn't evaluated (a static assertion's message, an attribute's argument)",
    },
    {
        .name = "__extension__ before a static assertion among a record's members (clang's error)",
        .source = "struct S\n{\n    __extension__ _Static_assert(1, \"x\");\n    long l;\n};\nlong run(long x)\n{\n    struct S s = { x };\n    return s.l;\n}\n",
        .reason = "expected a member declaration",
    },
    {
        .name = "an empty attribute before a `;` among a record's members (clang's error)",
        .source = "struct S\n{\n    long l;\n    __attribute__(()) ;\n};\nlong run(long x)\n{\n    struct S s = { x };\n    return s.l;\n}\n",
        .reason = "expected a member declaration",
    },
    {
        .name = "a static assertion that fails among a record's members (clang's error)",
        .source = "struct S\n{\n    char c;\n    _Static_assert(sizeof(long) == 4, \"long\");\n    long l;\n};\nlong run(long x)\n{\n    struct S s = { 1, x };\n    return s.l + s.c;\n}\n",
        .reason = "a static assertion that fails",
    },
    {
        .name = "a \\0 in a deprecated attribute's message (clang's error)",
        .source = "long old(long x) __attribute__((deprecated(\"\\0\")));\nlong run(long x)\n{\n    return x;\n}\n",
        .reason = "a numeric escape or \\e in a string that isn't evaluated (a static assertion's message, an attribute's argument)",
    },
    {
        .name = "a section's name spelled with a hex escape (clang's error)",
        .source = "static const long t[2] __attribute__((section(\"\\x2erodata\"))) = { 1, 2 };\nlong run(long x)\n{\n    return x + t[1];\n}\n",
        .reason = "a numeric escape or \\e in a string that isn't evaluated (a static assertion's message, an attribute's argument)",
    },
    {
        .name = "a visibility spelled with a hex escape (clang's error)",
        .source = "long helper(long x) __attribute__((visibility(\"\\x68idden\")));\nlong helper(long x)\n{\n    return x + 1;\n}\nlong run(long x)\n{\n    return helper(x);\n}\n",
        .reason = "a numeric escape or \\e in a string that isn't evaluated (a static assertion's message, an attribute's argument)",
    },
    {
        .name = "an alias's name spelled with a hex escape (clang's error)",
        .source = "long impl(long x)\n{\n    return x + 1;\n}\nlong other(long x) __attribute__((alias(\"\\x69mpl\")));\nlong run(long x)\n{\n    return impl(x);\n}\n",
        .reason = "a numeric escape or \\e in a string that isn't evaluated (a static assertion's message, an attribute's argument)",
    },
    {
        .name = "an octal escape in a u8 static assertion's message, under -w (clang's error)",
        .source = "_Static_assert(1, u8\"\\101\");\nlong run(long x)\n{\n    return x;\n}\n",
        .reason = "a numeric escape or \\e in a string that isn't evaluated (a static assertion's message, an attribute's argument)",
    },
    {
        .name = "a hex escape in a wide static assertion's message, under -w (clang's error)",
        .source = "_Static_assert(1, L\"\\x61\");\nlong run(long x)\n{\n    return x;\n}\n",
        .reason = "a numeric escape or \\e in a string that isn't evaluated (a static assertion's message, an attribute's argument)",
    },
    {
        .name = "__alignof__ of an object _Alignas aligned past its type (clang reads its declaration)",
        .source = "static _Alignas(16) long v = 1;\nlong run(long x)\n{\n    return x + (long)__alignof__(v) + v;\n}\n",
        .reason = "__alignof__ of an object, whose declaration clang reads",
    },
    {
        .name = "__alignof__ of a member a file's #pragma pack packed (clang reads its declaration)",
        .source = "#pragma pack(1)\nstruct P\n{\n    char c;\n    long l;\n};\n#pragma pack()\nstatic struct P p;\nlong run(long x)\n{\n    return x + (long)__alignof__(p.l) + p.c;\n}\n",
        .reason = "__alignof__ of an object, whose declaration clang reads",
    },
    {
        .name = "__alignof__ of a member a function's #pragma pack packed (clang reads its declaration)",
        .source = "long run(long x)\n{\n#pragma pack(1)\n    struct P\n    {\n        char c;\n        long l;\n    } p = { 1, x };\n#pragma pack()\n    return (long)__alignof__(p.l) + p.c;\n}\n",
        .reason = "__alignof__ of an object, whose declaration clang reads",
    },
    {
        .name = "a wide static assertion's message, without -w (-Winvalid-unevaluated-string)",
        .source = "_Static_assert(1, L\"wide\");\nlong run(long x)\n{\n    return x;\n}\n",
        .reason = "an encoding prefix on a string that isn't evaluated (-Winvalid-unevaluated-string)",
        .loud = true,
    },
    {
        .name = "a u8 deprecated attribute's message, without -w (-Winvalid-unevaluated-string)",
        .source = "long old(long x) __attribute__((deprecated(u8\"old\")));\nlong run(long x)\n{\n    return x;\n}\n",
        .reason = "an encoding prefix on a string that isn't evaluated (-Winvalid-unevaluated-string)",
        .loud = true,
    },
    {
        .name = "__alignof__ of an automatic object aligned below its type (clang reads its declaration)",
        .source = "long run(long x)\n{\n    long l __attribute__((aligned(4))) = x;\n    return (long)__alignof__(l);\n}\n",
        .reason = "__alignof__ of an object, whose declaration clang reads",
    },
    {
        .name = "__alignof__ of an aligned array's element, whose alignment clang takes from its type (#4252)",
        .source = "static long d[4] __attribute__((aligned(128)));\nlong run(long x)\n{\n    return x + (long)__alignof__(d[1]) + d[0];\n}\n",
        .reason = "__alignof__ of an object, whose declaration clang reads",
    },
    {
        .name = "__alignof__ of an aligned array in parentheses, subscripted (#4252)",
        .source = "static long d[4] __attribute__((aligned(128)));\nlong run(long x)\n{\n    return x + (long)__alignof__ (d)[0] + d[0];\n}\n",
        .reason = "__alignof__ of an object, whose declaration clang reads",
    },
    {
        .name = "__alignof__ of an array aligned below its type (clang's is the asked alignment, #4252)",
        .source = "static long d[4] __attribute__((aligned(4)));\nlong run(long x)\n{\n    return x + (long)__alignof__(d) + d[0];\n}\n",
        .reason = "__alignof__ of an object, whose declaration clang reads",
    },
    {
        .name = "__alignof__ of a packed record's member (clang reads its declaration)",
        .source = "struct __attribute__((packed)) P\n{\n    char c;\n    long l;\n};\nstatic struct P p;\nlong run(long x)\n{\n    return x + (long)__alignof__(p.l) + p.c;\n}\n",
        .reason = "__alignof__ of an object, whose declaration clang reads",
    },
    {
        .name = "a visibility attribute unlike an earlier declaration's (clang's error)",
        .source = "extern long value __attribute__((visibility(\"hidden\")));\nextern long value;\nextern long value __attribute__((visibility(\"protected\")));\nlong value = 1;\nlong run(long x)\n{\n    return x + value;\n}\n",
        .reason = "a visibility that doesn't match an earlier declaration's",
    },
    {
        .name = "a default visibility after a hidden one (clang's error)",
        .source = "long helper(long x) __attribute__((visibility(\"hidden\")));\nlong helper(long x) __attribute__((visibility(\"default\")));\nlong helper(long x)\n{\n    return x + 1;\n}\nlong run(long x)\n{\n    return helper(x);\n}\n",
        .reason = "a visibility that doesn't match an earlier declaration's",
    },
    {
        .name = "a universal character name of a basic character in an unused macro's body (clang's error)",
        .source = "#define F \\u0041\nlong run(long x)\n{\n    return x;\n}\n",
        .reason = "a universal character name outside a literal",
    },
    {
        .name = "a universal character name of a basic character in a skipped group (clang's error)",
        .source = "#if 0\n\\u0041\n#endif\nlong run(long x)\n{\n    return x;\n}\n",
        .reason = "a universal character name clang refuses, in a skipped group",
    },
    {
        .name = "a universal character name after a string, in a skipped group's #error (clang's error)",
        .source = "#if 0\n#error \"a\" \\u0041\n#endif\nlong run(long x)\n{\n    return x;\n}\n",
        .reason = "a universal character name clang refuses, in a skipped group",
    },
    {
        .name = "a universal character name of a control character in a skipped group's word (clang's error)",
        .source = "#ifdef NEVER\nab\\U0000007fcd\n#endif\nlong run(long x)\n{\n    return x;\n}\n",
        .reason = "a universal character name clang refuses, in a skipped group",
    },
    {
        .name = "a universal character name of a surrogate in a skipped group (clang's error)",
        .source = "#if 0\n\\ud800\n#endif\nlong run(long x)\n{\n    return x;\n}\n",
        .reason = "a universal character name clang refuses, in a skipped group",
    },
    {
        .name = "a universal character name of a dollar sign in a skipped group, far from its directives (clang's error)",
        .source = "#if 0\n/* padding, so that the mark scan passes blocks */\n/* padding, so that the mark scan passes blocks */\n/* padding, so that the mark scan passes blocks */\n/* padding, so that the mark scan passes blocks */\n/* padding, so that the mark scan passes blocks */\n/* padding, so that the mark scan passes blocks */\n    x = \\u0024;\nint padding_line;\nint padding_line;\nint padding_line;\nint padding_line;\nint padding_line;\nint padding_line;\n#endif\nlong run(long x)\n{\n    return x;\n}\n",
        .reason = "a universal character name clang refuses, in a skipped group",
    },
    {
        .name = "a universal character name a splice breaks, in a skipped group (clang's error)",
        .source = "#if 0\n\\u00\\\n41\n#endif\nlong run(long x)\n{\n    return x;\n}\n",
        .reason = "a universal character name clang refuses, in a skipped group",
    },
    {
        .name = "a named universal character in a skipped group (clang's error)",
        .source = "#if 0\n\\N{LATIN CAPITAL LETTER A}\n#endif\nlong run(long x)\n{\n    return x;\n}\n",
        .reason = "a universal character name clang refuses, in a skipped group",
    },
    {
        .name = "a division by a const object's zero, one another module may define (-Wdivision-by-zero)",
        .source = "const long k = 0;\nlong run(long x)\n{\n    return x / k;\n}\n",
        .reason = "a division or a remainder by a const object clang folds to zero",
        .loud = true,
    },
    {
        .name = "a remainder by a static const array's zero element (-Wdivision-by-zero)",
        .source = "static const int ka[2] = { 1, 0 };\nlong run(long x)\n{\n    return x % ka[1];\n}\n",
        .reason = "a division or a remainder by a const object clang folds to zero",
        .loud = true,
    },
    {
        .name = "a remainder by a static const record's zero member (-Wdivision-by-zero)",
        .source = "struct P\n{\n    long a;\n    int m;\n};\nstatic const struct P kp = { 1, 0 };\nlong run(long x)\n{\n    return x % kp.m;\n}\n",
        .reason = "a division or a remainder by a const object clang folds to zero",
        .loud = true,
    },
    {
        .name = "a division by an automatic const object the constant 0 initialized (-Wdivision-by-zero)",
        .source = "long run(long x)\n{\n    const unsigned char lk = 0;\n    return x / lk;\n}\n",
        .reason = "a division or a remainder by a const object clang folds to zero",
        .loud = true,
    },
    {
        .name = "a division by an automatic const array's zero element (-Wdivision-by-zero)",
        .source = "long run(long x)\n{\n    const int la[2] = { 1, 0 };\n    return x / la[1];\n}\n",
        .reason = "a division or a remainder by a const object clang folds to zero",
        .loud = true,
    },
    {
        .name = "a division by an automatic const record's member its initializer left zero (-Wdivision-by-zero)",
        .source = "struct P\n{\n    long a;\n    int m;\n};\nlong run(long x)\n{\n    const struct P lp = { 1 };\n    return x / lp.m;\n}\n",
        .reason = "a division or a remainder by a const object clang folds to zero",
        .loud = true,
    },
    {
        .name = "a default visibility after a protected one (clang's error)",
        .source = "long helper(long x) __attribute__((visibility(\"protected\")));\nlong helper(long x) __attribute__((visibility(\"default\")));\nlong helper(long x)\n{\n    return x + 1;\n}\nlong run(long x)\n{\n    return helper(x);\n}\n",
        .reason = "a visibility that doesn't match an earlier declaration's",
    },
    {
        .name = "a division by a const object's zero another module may define, reached through the GOT (-Wdivision-by-zero)",
        .source = "const long kg = 0;\nlong run(long x)\n{\n    return x / kg;\n}\n",
        .reason = "a division or a remainder by a const object clang folds to zero",
        .loud = true,
        .pic = true,
    },
    {
        .name = "a declaration's attribute in a cast's declarator, without -w (-Wignored-attributes)",
        .source = "long run(long x)\n{\n    void *p = (void *)0;\n    return x + (p != (void *)0 ? ((long (__attribute__((noinline)) *)(long))p)(x) : 0);\n}\n",
        .reason = "a declaration's attribute in a type name (-Wignored-attributes)",
        .loud = true,
    },
    {
        .name = "an alignment after a pointer in sizeof's type name, without -w (-Wignored-attributes)",
        .source = "long run(long x)\n{\n    return x + (long)sizeof(long (* __attribute__((aligned(8))))(long));\n}\n",
        .reason = "a declaration's attribute in a type name (-Wignored-attributes)",
        .loud = true,
    },
    {
        .name = "a const pointer for a transparent union's parameter none of whose members is one (clang's error)",
        .source = "typedef union\n{\n    void *v;\n    int *i;\n} U __attribute__((transparent_union));\nlong take(U u);\nlong run(long x)\n{\n    const int k = 1;\n    return x + (long)sizeof(take(&k));\n}\n",
        .reason = "a pointer's conversion that drops its pointee's qualifiers (-Wincompatible-pointer-types-discards-qualifiers)",
    },
    {
        .name = "a function with a transparent union's parameter declared again with its first member's type (clang's error)",
        .source = "typedef union\n{\n    int *i;\n    double *d;\n} D __attribute__((transparent_union));\nlong take(D u);\nlong take(int *i);\nlong run(long x)\n{\n    double d = 1.0;\n    return x + (long)sizeof(take(&d));\n}\n",
        .reason = "a pointer's conversion between types that aren't compatible (-Wincompatible-pointer-types, -Wpointer-sign)",
    },
    {
        .name = "a function declared with a transparent union's first member's type, then with the union (clang's error)",
        .source = "typedef union\n{\n    int *i;\n    double *d;\n} D __attribute__((transparent_union));\nlong take(int *i);\nlong take(D u);\nlong run(long x)\n{\n    double d = 1.0;\n    return x + (long)sizeof(take(&d));\n}\n",
        .reason = "a pointer's conversion between types that aren't compatible (-Wincompatible-pointer-types, -Wpointer-sign)",
    },
    {
        .name = "an initializer that overrides part of a record a runtime value initialized (-Winitializer-overrides)",
        .source = "struct S\n{\n    int x, y;\n};\nstruct P\n{\n    struct S s;\n    int z;\n};\nstruct S make(long x);\nlong run(long x)\n{\n    struct P p = { .s = make(x), .s.x = 1 };\n    return p.s.x + p.s.y;\n}\n",
        .reason = "an initializer that overrides an earlier one's sub-object (-Winitializer-overrides)",
        .loud = true,
    },
    {
        .name = "a designator into a range designator's elements (-Winitializer-overrides, #4252)",
        .source = "static const char table[8] = { [0 ... 7] = 1, [3] = 2 };\nlong run(long x)\n{\n    return x + table[3];\n}\n",
        .reason = "an initializer that overrides an earlier one's sub-object (-Winitializer-overrides)",
        .loud = true,
    },
    {
        .name = "a range designator over a designated element (-Winitializer-overrides, #4252)",
        .source = "static const char table[8] = { [3] = 2, [0 ... 7] = 1 };\nlong run(long x)\n{\n    return x + table[3];\n}\n",
        .reason = "an initializer that overrides an earlier one's sub-object (-Winitializer-overrides)",
        .loud = true,
    },
    {
        .name = "a range designator in an automatic array (#4252)",
        .source = "long run(long x)\n{\n    long a[4] = { [0 ... 3] = x };\n    return a[x & 3];\n}\n",
        .reason = "a range designator of something but a static object's scalars",
    },
    {
        .name = "a range designator of records (#4252)",
        .source = "struct P\n{\n    long a;\n    long b;\n};\nstatic const struct P table[4] = { [0 ... 3] = { 1, 2 } };\nlong run(long x)\n{\n    return x + table[x & 3].b;\n}\n",
        .reason = "a range designator of something but a static object's scalars",
    },
    {
        .name = "a range designator before a member designator (#4252)",
        .source = "struct P\n{\n    long a;\n    long b;\n};\nstatic const struct P table[4] = { [0 ... 3].a = 1 };\nlong run(long x)\n{\n    return x + table[x & 3].a;\n}\n",
        .reason = "a range designator before another designator",
    },
    {
        .name = "an empty range designator (clang's error, #4252)",
        .source = "static const long table[4] = { [3 ... 1] = 1 };\nlong run(long x)\n{\n    return x + table[x & 3];\n}\n",
        .reason = "an array designator out of its array",
    },
    {
        .name = "a range designator that ends past its array (clang's error, #4252)",
        .source = "static const long table[4] = { [1 ... 4] = 1 };\nlong run(long x)\n{\n    return x + table[x & 3];\n}\n",
        .reason = "an array designator out of its array",
    },
    {
        .name = "a range designator in a compound literal (#4252)",
        .source = "long run(long x)\n{\n    return ((const long[4]){ [0 ... 3] = 1 })[x & 3];\n}\n",
        .reason = "expected ] after a designator",
    },
    {
        .name = "a table's entries after a designator that goes back, over a designated one (-Winitializer-overrides)",
        .source = "static const int table[4] = { [2] = 1, [0] = 2, 3, 4 };\nlong run(long x)\n{\n    return x + table[2];\n}\n",
        .reason = "an initializer that overrides an earlier one's sub-object (-Winitializer-overrides)",
        .loud = true,
    },
    {
        .name = "a union's second member designated after its first (-Winitializer-overrides; under -w, clang drops the first's bytes)",
        .source = "union U\n{\n    int x;\n    char c;\n};\nlong run(long x)\n{\n    union U u = { .x = (int)x, .c = 2 };\n    return u.x;\n}\n",
        .reason = "an initializer that overrides an earlier one's sub-object (-Winitializer-overrides)",
        .loud = true,
        .quiet_reason = "a union's member was designated",
    },
    {
        .name = "a braced list for a record a member of which was designated before (-Winitializer-overrides)",
        .source = "struct S\n{\n    int x, y;\n};\nstruct P\n{\n    struct S s;\n    int z;\n};\nlong run(long x)\n{\n    struct P p = { .s.y = 3, .s = { (int)x } };\n    return p.s.x + p.s.y;\n}\n",
        .reason = "a braced initializer that replaces an earlier one's sub-object (-Winitializer-overrides)",
        .loud = true,
    },
    {
        .name = "a compound literal's member designated twice (-Winitializer-overrides)",
        .source = "struct S\n{\n    int x, y;\n};\nlong run(long x)\n{\n    struct S *s = &(struct S){ .y = 1, .x = 2, .y = (int)x };\n    return s->x + s->y;\n}\n",
        .reason = "an initializer that overrides an earlier one's sub-object (-Winitializer-overrides)",
        .loud = true,
    },
    {
        .name = "a bit-field designated again after its neighbour (-Winitializer-overrides)",
        .source = "struct B\n{\n    unsigned a : 4, b : 4, c : 4;\n};\nlong run(long x)\n{\n    struct B b = { .b = 1, .a = 2, .b = (unsigned)x };\n    return b.a + b.b;\n}\n",
        .reason = "an initializer that overrides an earlier one's sub-object (-Winitializer-overrides)",
        .loud = true,
    },
    {
        .name = "an element of an array a string initialized, designated (-Winitializer-overrides)",
        .source = "struct T\n{\n    char s[4];\n    int x;\n};\nlong run(long x)\n{\n    struct T t = { .s = \"ab\", .s[3] = (char)x };\n    return t.s[3];\n}\n",
        .reason = "an initializer that overrides an earlier one's sub-object (-Winitializer-overrides)",
        .loud = true,
    },
    {
        .name = "a braced list that replaces a static table's row, #4203's first unit (-Winitializer-overrides; under -w, the path's, the row's rest zero)",
        .source = "static int a[1][2] = { [0] = { 1, 2 }, [0] = { 3 } };\nlong run(long x)\n{\n    return x + a[0][1];\n}\n",
        .reason = "a braced initializer that replaces an earlier one's sub-object (-Winitializer-overrides)",
        .loud = true,
    },
    {
        .name = "a null pointer over a static object's address, #4203's second unit (-Winitializer-overrides; under -w, the relocation would stay)",
        .source = "int x;\nint *p[1] = { [0] = &x, [0] = 0 };\nlong run(long y)\n{\n    return y + (p[0] != 0);\n}\n",
        .reason = "an initializer that overrides an earlier one's sub-object (-Winitializer-overrides)",
        .loud = true,
        .quiet_reason = "overrides an earlier one's address",
    },
    {
        .name = "a constant over a static object's address after a later element (-Winitializer-overrides; under -w, the relocation would stay)",
        .source = "int x;\nint *p[2] = { [0] = &x, [1] = &x, [0] = (int *)8 };\nlong run(long y)\n{\n    return y + (long)p[0];\n}\n",
        .reason = "an initializer that overrides an earlier one's sub-object (-Winitializer-overrides)",
        .loud = true,
        .quiet_reason = "overrides an earlier one's address",
    },
    {
        .name = "a braced list that replaces a record whose member held an address (-Winitializer-overrides; under -w, the relocation would stay)",
        .source = "struct P\n{\n    int *p;\n    int k;\n};\nint x;\nstruct P t[2] = { [1] = { &x, 1 }, [0] = { 0, 2 }, [1] = { .k = 3 } };\nlong run(long y)\n{\n    return y + (t[1].p == 0);\n}\n",
        .reason = "a braced initializer that replaces an earlier one's sub-object (-Winitializer-overrides)",
        .loud = true,
        .quiet_reason = "overrides an earlier one's address",
    },
    {
        .name = "a function's address a later entry overrides in a table of them (-Winitializer-overrides; under -w, the relocation would stay)",
        .source = "long one(long x);\nlong two(long x);\nstatic long (*const table[2])(long) = { [1] = one, [0] = two, one };\nlong run(long x)\n{\n    return table[1](x);\n}\n",
        .reason = "an initializer that overrides an earlier one's sub-object (-Winitializer-overrides)",
        .loud = true,
        .quiet_reason = "overrides an earlier one's address",
    },
    {
        .name = "a local's element a call made, overridden (-Winitializer-overrides; under -w, clang doesn't evaluate it)",
        .source = "long g(long x);\nlong run(long x)\n{\n    long a[2] = { [0] = g(x), [0] = 7 };\n    return a[0] + a[1];\n}\n",
        .reason = "an initializer that overrides an earlier one's sub-object (-Winitializer-overrides)",
        .loud = true,
        .quiet_reason = "overrides an earlier one's effect",
    },
    {
        .name = "a local's element a comma's call made a constant, overridden (-Winitializer-overrides; under -w, clang doesn't evaluate it)",
        .source = "long g(long x);\nlong run(long x)\n{\n    long a[2] = { [0] = (g(x), 1), [0] = 7 };\n    return a[0] + a[1];\n}\n",
        .reason = "an initializer that overrides an earlier one's sub-object (-Winitializer-overrides)",
        .loud = true,
        .quiet_reason = "overrides an earlier one's effect",
    },
    {
        .name = "a local's element an assignment made, overridden (-Winitializer-overrides; under -w, clang doesn't evaluate it)",
        .source = "long run(long x)\n{\n    long y = 0;\n    long a[2] = { [1] = 3, [0] = (y = x), [0] = 7 };\n    return a[0] + a[1] + y;\n}\n",
        .reason = "an initializer that overrides an earlier one's sub-object (-Winitializer-overrides)",
        .loud = true,
        .quiet_reason = "overrides an earlier one's effect",
    },
    {
        .name = "a compound literal's member a call made, a braced list replaces (-Winitializer-overrides; under -w, clang doesn't evaluate it)",
        .source = "struct S\n{\n    int x, y;\n};\nint g(long x);\nlong run(long x)\n{\n    struct S *s = (struct S[2]){ [1].y = g(x), [0] = { 1, 2 }, [1] = { 3 } };\n    return s[1].x + s[1].y;\n}\n",
        .reason = "a braced initializer that replaces an earlier one's sub-object (-Winitializer-overrides)",
        .loud = true,
        .quiet_reason = "overrides an earlier one's effect",
    },
    {
        .name = "a local's record's value another replaces (-Winitializer-overrides; under -w, clang doesn't evaluate it)",
        .source = "struct S\n{\n    int x, y;\n};\nstruct S make(long x);\nlong run(long x)\n{\n    struct S s[2] = { [0] = make(x), [0] = make(x + 1) };\n    return s[0].x + s[0].y;\n}\n",
        .reason = "an initializer that overrides an earlier one's sub-object (-Winitializer-overrides)",
        .loud = true,
        .quiet_reason = "replaces an earlier record's value",
    },
    {
        .name = "a union's other member designated over constants (-Winitializer-overrides; under -w, clang drops the first member's bytes)",
        .source = "union U\n{\n    int i;\n    char c[4];\n};\nstatic union U u[1] = { [0].i = 0x01020304, [0].c[1] = 9 };\nlong run(long x)\n{\n    return x + u[0].i;\n}\n",
        .reason = "an initializer that overrides an earlier one's sub-object (-Winitializer-overrides)",
        .loud = true,
        .quiet_reason = "a union's member was designated",
    },
    {
        .name = "a braced list that replaces part of a local's bit-field unit (-Winitializer-overrides; under -w, the path doesn't zero part of a byte)",
        .source = "struct B\n{\n    unsigned a : 4, b : 4, c : 4;\n};\nlong run(long x)\n{\n    struct B b[1] = { [0] = { .a = 1, .b = 2, .c = 3 }, [0] = { .b = 5 } };\n    return x + b[0].a + b[0].c;\n}\n",
        .reason = "a braced initializer that replaces an earlier one's sub-object (-Winitializer-overrides)",
        .loud = true,
        .quiet_reason = "part of a bit-field's unit",
    },
    {
        .name = "a 0 an operation made, passed for a pointer parameter (-Wnon-literal-null-conversion)",
        .source = "long take(long a, const long *p);\nlong run(long x)\n{\n    return x > 100 ? take(x, 1 - 1) : x;\n}\n",
        .reason = "an integer 0 an operation made, made a pointer (-Wnon-literal-null-conversion)",
    },
    {
        .name = "a 0 an operation made, the first argument, passed for a pointer parameter (-Wnon-literal-null-conversion)",
        .source = "long take(const long *p, long a);\nlong run(long x)\n{\n    return x > 100 ? take(1 - 1, x) : x;\n}\n",
        .reason = "an integer 0 an operation made, made a pointer (-Wnon-literal-null-conversion)",
    },
    {
        .name = "a target attribute naming a processor (an always_inline function's call may be clang's error)",
        .source = "__attribute__((target(\"arch=x86-64-v3\"))) static long other(long x)\n{\n    return x + 1;\n}\nlong run(long x)\n{\n    return other(x);\n}\n",
        .reason = "a target attribute naming a processor",
    },
    {
        .name = "a post-increment and a read of the object in one operation (-Wunsequenced)",
        .source = "long run(long x) { long y = x++ + x; return y; }\n",
        .reason = "a modification unsequenced with another access to the object (-Wunsequenced)",
        .loud = true,
    },
    {
        .name = "a post-increment and a read of the object in two arguments of one call (-Wunsequenced)",
        .source = "int g(int, int);\nlong run(long x) { int i = 0; g(i++, i); return x; }\n",
        .reason = "a modification unsequenced with another access to the object (-Wunsequenced)",
        .loud = true,
    },
    {
        .name = "a read and a post-increment of the object in two elements of one initializer list (-Wunsequenced)",
        .source = "long run(long x) { int i = 0; int b[2] = { i, i++ }; return x + b[0]; }\n",
        .reason = "a modification unsequenced with another access to the object (-Wunsequenced)",
        .loud = true,
    },
    {
        .name = "a subscript that reads the object an assignment's value increments (-Wunsequenced)",
        .source = "long run(long x) { int a[4] = {0}; int i = 0; a[i] = i++; return x + a[0]; }\n",
        .reason = "a modification unsequenced with another access to the object (-Wunsequenced)",
        .loud = true,
    },
    {
        .name = "two increments of one pointer in a dereferenced assignment (-Wunsequenced)",
        .source = "long run(long x) { int a[2] = { 0, 0 }; int* p = a; *p++ = *p++; return x + a[0]; }\n",
        .reason = "a modification unsequenced with another access to the object (-Wunsequenced)",
        .loud = true,
    },
    {
        .name = "a dereferenced assignment whose value reads a pointer its increment modifies, twice (-Wunsequenced)",
        .source = "long run(long x) { int a = 1; int b = 2; int* p = &a; int* q = &b; *p = *q++ + *q; return x + a; }\n",
        .reason = "a modification unsequenced with another access to the object (-Wunsequenced)",
        .loud = true,
    },
    {
        .name = "a compound assignment whose value post-increments its own object (-Wunsequenced)",
        .source = "long run(long x) { x += x++; return x; }\n",
        .reason = "a modification unsequenced with another access to the object (-Wunsequenced)",
        .loud = true,
    },
    {
        .name = "a conditional whose arms both increment, and a read of the object beside it (-Wunsequenced)",
        .source = "long run(long x, int c) { long y = (c ? x++ : x++) + x; return y; }\n",
        .reason = "a modification unsequenced with another access to the object (-Wunsequenced)",
        .loud = true,
    },
    {
        .name = "an assignment of the object's own post-increment, in a condition (-Wunsequenced)",
        .source = "long run(long x) { if ((x = x++)) return 1; return x; }\n",
        .reason = "a modification unsequenced with another access to the object (-Wunsequenced)",
        .loud = true,
    },
    {
        .name = "a post-increment and a read in a statement of a statement expression (-Wunsequenced)",
        .source = "long run(long x) { long y = ({ long t = x++ + x; t; }); return y; }\n",
        .reason = "a modification unsequenced with another access to the object (-Wunsequenced)",
        .loud = true,
    },
    {
        .name = "a modification and a read of the object more than 64 tokens apart (-Wunsequenced)",
        .source =
          "long run(long x)\n"
          "{\n"
          "    long a = x;\n"
          "    long b = 2;\n"
          "    long c = 3;\n"
          "    x = (a + b + c + a + b + c + a + b + c + a + b + c + a + b + c + a + b + c + a + b + c + a + b + c + a + b + c + a + b + c) * x++;\n"
          "    return x;\n"
          "}\n",
        .reason = "a modification unsequenced with another access to the object (-Wunsequenced)",
        .loud = true,
    },
    {
        .name = "a read and a post-increment of the object among more than 16 names (-Wunsequenced)",
        .source =
          "long run(long x)\n"
          "{\n"
          "    long a = x;\n"
          "    long b = 2;\n"
          "    long c = 3;\n"
          "    long y = a + b + c + a + b + c + a + b + c + a + b + c + a + b + c + a + b + c + (b++);\n"
          "    return y;\n"
          "}\n",
        .reason = "a modification unsequenced with another access to the object (-Wunsequenced)",
        .loud = true,
    },
    {
        .name = "a post-increment and a read of the object, the read after a && inside parentheses opened 60 tokens before (-Wunsequenced)",
        .source =
          "long run(long x)\n"
          "{\n"
          "    long a = x;\n"
          "    long b = 2;\n"
          "    long y = x++ + (a + b + a + b + a + b + a + b + a + b + a + b + a + b + a + b + a + b + a + b + a + b + a + b + a + b + a + b + a + b > 0 && x);\n"
          "    return y;\n"
          "}\n",
        .reason = "a modification unsequenced with another access to the object (-Wunsequenced)",
        .loud = true,
    },
    {
        .name = "a read of the object and an assignment of it in parentheses (-Wunsequenced)",
        .source =
          "long run(long x)\n"
          "{\n"
          "    long y = x + ((x) = 1);\n"
          "    return y;\n"
          "}\n",
        .reason = "a modification unsequenced with another access to the object (-Wunsequenced)",
        .loud = true,
    },
    {
        .name = "an assignment in the subscript of another's target, and a read of the object in that one's value (-Wunsequenced)",
        .source =
          "long a[4];\n"
          "long run(long x)\n"
          "{\n"
          "    a[x = 1] = x;\n"
          "    return a[1];\n"
          "}\n",
        .reason = "a modification unsequenced with another access to the object (-Wunsequenced)",
        .loud = true,
    },
    {
        .name = "a 0 a cast made, the last argument of nine, passed for a pointer parameter (-Wnon-literal-null-conversion)",
        .source = "long take(long a, long b, long c, long d, long e, long f, long g, long h, long *p);\nlong run(long x)\n{\n    return x > 100 ? take(x, 0, 0, 0, 0, 0, 0, 0, (long)0) : x;\n}\n",
        .reason = "an integer 0 an operation made, made a pointer (-Wnon-literal-null-conversion)",
    },
    {
        .name = "a float cast to a double, compared with a double constant a float doesn't hold, without -w (-Wliteral-range)",
        .source = "long run(long x)\n{\n    float f = (float)x;\n    return (double)f == 0.1;\n}\n",
        .reason = "a cast's floating value compared with a constant its operand's type can't hold (-Wliteral-range)",
        .loud = true,
    },
    {
        .name = "a double cast to a long double, compared with a constant a double doesn't hold, without -w (-Wliteral-range)",
        .source = "long run(long x)\n{\n    double d = (double)x;\n    return 0.1L != (long double)d;\n}\n",
        .reason = "a cast's floating value compared with a constant its operand's type can't hold (-Wliteral-range)",
        .loud = true,
    },
    {
        .name = "a long double cast through a float, in parentheses, compared with a constant a float doesn't hold, without -w (-Wliteral-range)",
        .source = "long run(long x)\n{\n    long double l = (long double)x;\n    return ((long double)(float)l) == 0.1L;\n}\n",
        .reason = "a cast's floating value compared with a constant its operand's type can't hold (-Wliteral-range)",
        .loud = true,
    },
    {
        .name = "a double compared with a long double constant it doesn't hold (-Wliteral-range)",
        .source = "long run(long x)\n{\n    double d = (double)x;\n    return d == 0.1L;\n}\n",
        .reason = "a float or a double compared with a long double constant it can't hold (-Wliteral-range)",
        .loud = true,
    },
    {
        .name = "sizeof of an array a comma made a pointer (-Wsizeof-array-decay)",
        .source = "long run(long x)\n{\n    long a[4] = { x, x, x, x };\n    return (long)sizeof(((void)0, a)) + a[0];\n}\n",
        .reason = "an array a comma made a pointer, in an operand that isn't evaluated (-Wsizeof-array-decay)",
        .loud = true,
    },
    {
        .name = "a record with a const array field, assigned (clang's error)",
        .source = "struct A\n{\n    const long a[2];\n};\nlong run(long x)\n{\n    struct A a = { { x, x } };\n    struct A b = { { 1, 2 } };\n    a = b;\n    return a.a[0];\n}\n",
        .reason = "an assignment of a record with a const member",
    },
    {
        .name = "an automatic struct whose union holds a const field, without an initializer (-Wdefault-const-init-field-unsafe)",
        .source = "struct M\n{\n    const long m;\n};\nunion V\n{\n    struct M s;\n    long i;\n};\nstruct W\n{\n    union V v;\n};\nlong run(long x)\n{\n    struct W w;\n    (void)w;\n    return x;\n}\n",
        .reason = "-Wdefault-const-init-field-unsafe",
    },
    {
        .name = "an automatic struct with a pointer field const itself, without an initializer (-Wdefault-const-init-field-unsafe)",
        .source = "struct P\n{\n    long* const p;\n};\nlong run(long x)\n{\n    struct P p;\n    (void)p;\n    return x;\n}\n",
        .reason = "-Wdefault-const-init-field-unsafe",
    },
    {
        .name = "an automatic pointer const itself without an initializer (-Wdefault-const-init-var-unsafe)",
        .source = "long run(long x)\n{\n    long* const p;\n    (void)p;\n    return x;\n}\n",
        .reason = "-Wdefault-const-init-var-unsafe",
    },
    {
        .name = "an automatic object named __func__ (clang's error: a keyword)",
        .source = "long run(long x)\n{\n    long __func__ = x;\n    return __func__;\n}\n",
        .reason = "a declaration without a name",
    },
    {
        .name = "an object named __PRETTY_FUNCTION__ at file scope (clang's error: a keyword)",
        .source = "long __PRETTY_FUNCTION__;\nlong run(long x)\n{\n    return x;\n}\n",
        .reason = "a declaration without a name",
    },
    {
        .name = "__PRETTY_FUNCTION__ of a parameter of an array's typedef (#4345: clang spells the element as the typedef wrote it)",
        .source = "typedef long A[4];\nstatic long f1(A a)\n{\n    return (long)sizeof __PRETTY_FUNCTION__ + a[0];\n}\nlong run(long x)\n{\n    long v[4] = { x, 0, 0, 0 };\n    return f1(v);\n}\n",
        .reason = "__PRETTY_FUNCTION__ of a signature with a typedef of an array type",
    },
    {
        .name = "__PRETTY_FUNCTION__ of a typeof parameter (#4345)",
        .source = "static long g;\nstatic long f2(__typeof__(g) a)\n{\n    return (long)sizeof __PRETTY_FUNCTION__ + a;\n}\nlong run(long x)\n{\n    return f2(x);\n}\n",
        .reason = "__PRETTY_FUNCTION__ of a signature with a specifier the path doesn't spell",
    },
    {
        .name = "__PRETTY_FUNCTION__ of a parameter's name in parentheses (#4345)",
        .source = "static long f4(long (y))\n{\n    return (long)sizeof __PRETTY_FUNCTION__ + y;\n}\nlong run(long x)\n{\n    return f4(x);\n}\n",
        .reason = "__PRETTY_FUNCTION__ of a signature with parentheses that group nothing",
    },
    {
        .name = "__PRETTY_FUNCTION__ of a parameter whose array bound is an expression (#4345: clang prints its value)",
        .source = "static long f5(long (*p)[2 + 1])\n{\n    return (long)sizeof __PRETTY_FUNCTION__ + (p != 0);\n}\nlong run(long x)\n{\n    return f5(0) + x;\n}\n",
        .reason = "__PRETTY_FUNCTION__ of a signature with an array bound that isn't an integer constant",
    },
    {
        .name = "__PRETTY_FUNCTION__ in a K&R definition (#4345: the path leaves an identifier list)",
        .source = "long f5(a, b)\nlong a;\nint b;\n{\n    return a + b + (long)sizeof __PRETTY_FUNCTION__;\n}\nlong run(long x)\n{\n    return f5(x, 1);\n}\n",
        .reason = "a parameter without a type",
    },
    {
        .name = "a prototype's parameter named __func__ (clang's error: a keyword)",
        .source = "long f(long __func__);\nlong run(long x)\n{\n    return x;\n}\n",
        .reason = "a parameter without a type",
    },
    {
        .name = "a parameter named __FUNCTION__ (clang's error: a keyword)",
        .source = "static long f(long __FUNCTION__)\n{\n    return 1;\n}\nlong run(long x)\n{\n    return f(x);\n}\n",
        .reason = "a parameter without a type",
    },
    {
        .name = "a prototype's parameters named alike (clang's redefinition)",
        .source = "long twice(long a, long b, long a);\nlong run(long x)\n{\n    return x;\n}\n",
        .reason = "names two parameters alike",
    },
    {
        .name = "a function pointer's parameters named alike, in a parameter (clang's redefinition)",
        .source = "long apply(long (*f)(long v, long w, long v), long x);\nlong run(long x)\n{\n    return x;\n}\n",
        .reason = "names two parameters alike",
    },
    {
        .name = "the 17th parameter named as the 2nd (clang's redefinition)",
        .source = "long many(int a, int b, int c, int d, int e, int f, int g, int h, int i, int j, int k, int l, int m, int n, int o, int p, int b);\nlong run(long x)\n{\n    return x;\n}\n",
        .reason = "names two parameters alike",
    },
    {
        .name = "a parameter list with a comma before its ) (clang's error)",
        .source = "void accept(void (*callback)(int,));\nlong run(long x)\n{\n    return x;\n}\n",
        .reason = "a comma before its )",
    },
    {
        .name = "a 0 an operation made, made a pointer (-Wnon-literal-null-conversion)",
        .source = "long run(long x)\n{\n    long* p = 1 - 1;\n    return x + (p == 0);\n}\n",
        .reason = "-Wnon-literal-null-conversion",
    },
    {
        .name = "_Alignas asking less than the type's alignment",
        .source = "_Alignas(1) long shared;\nlong run(long x)\n{\n    return x + shared;\n}\n",
        .reason = "_Alignas",
    },
    {
        .name = "a weak symbol's address as a _Bool in a static initializer, which isn't a constant",
        .source = "extern long w __attribute__((weak));\n_Bool b = (_Bool)&w;\nlong run(long x)\n{\n    return x + b;\n}\n",
        .reason = "isn't a constant",
    },
    {
        .name = "a void parameter beside others in a type name in an enumerator",
        .source = "enum { A = sizeof(int (*)(void, int)) };\nlong run(long x)\n{\n    return x + A;\n}\n",
        .reason = "void parameter",
    },
    {
        .name = "a goto out of a variable length array's block (#4244)",
        .source = "long run(long x)\n{\n    {\n        long a[x + 1];\n        a[0] = x;\n        if (a[0] > 3)\n            goto done;\n    }\ndone:\n    return x;\n}\n",
        .reason = "a goto into or out of a variable length array's scope",
    },
    {
        .name = "a goto into a sibling variable length array's block (#4641)",
        .source = "long run(long x)\n{\n    if (x > 0)\n    {\n        long a[x + 1];\n    inside:\n        a[0] = x;\n        return a[0];\n    }\n    long b[x + 2];\n    b[0] = 1;\n    goto inside;\n}\n",
        .reason = "a goto into or out of a variable length array's scope",
    },
    {
        .name = "a case label past a variable length array of its switch's body (#4244)",
        .source = "long run(long x)\n{\n    switch (x)\n    {\n        long a[x + 1];\n    case 1:\n        return 1;\n    }\n    return 0;\n}\n",
        .reason = "a case label in a variable length array's scope",
    },
    {
        .name = "a variable length array with an initializer (#4244)",
        .source = "long run(long x)\n{\n    long a[x + 1] = { 0 };\n    return a[0];\n}\n",
    },
    {
        .name = "a 2D pointer to a variable length array (#4244)",
        .source = "long run(long x)\n{\n    long (*p)[x + 1][x + 2] = 0;\n    return (long)sizeof(*p);\n}\n",
    },
    {
        .name = "sizeof of a dereferenced pointer to a variable length array (#4641)",
        .source = "long run(long x)\n{\n    long (*p)[x + 1];\n    return (long)sizeof(*p);\n}\n",
        .reason = "sizeof of a value whose type has no size",
    },
    {
        .name = "sizeof of a 2D variable length array's type name (#4244)",
        .source = "long run(long x)\n{\n    return (long)sizeof(long[x + 1][x + 2]);\n}\n",
    },
    {
        .name = "labels as values in a function with a variable length array (#4244)",
        .source = "long run(long x)\n{\n    void *target = &&out;\n    long a[x + 1];\n    a[0] = x;\n    goto *target;\nout:\n    return a[0];\n}\n",
    },
    {
        .name = "a variable length array in a statement expression (#4244)",
        .source = "long run(long x)\n{\n    return ({ long a[x + 1]; a[0] = x; a[0]; });\n}\n",
    },
    {
        .name = "a parameter's array size with an effect (#4244)",
        .source = "static long f(long n, long a[n++])\n{\n    return a[0] + n;\n}\nlong run(long x)\n{\n    long a[1] = { x };\n    return f(1, a);\n}\n",
    },
    {
        .name = "a parameter's array size naming a parameter after it (#4244)",
        .source = "static long f(long a[n], long n)\n{\n    return a[0] + n;\n}\nlong run(long x)\n{\n    long a[1] = { x };\n    return f(a, 1);\n}\n",
    },
    {
        .name = "a variable length array as a record's member in a block (#4244)",
        .source = "long run(long x)\n{\n    struct { long a[x + 1]; } s;\n    s.a[0] = x;\n    return s.a[0];\n}\n",
    },
    {
        .name = "a floating sum cast to int as a file-scope array's size, no integer constant (#4244)",
        .source = "static char a[(int)(1.0 + 2)];\nlong run(long x)\n{\n    return x + (long)sizeof a;\n}\n",
        .reason = "a floating constant inside a type's constant",
    },
    {
        .name = "a file-scope array's size whose || skips an object's name, which only folds (-Wgnu-folding-constant, #4671)",
        .source_path = "tests/tape/folded-sizes/or.c",
        .reason = "an array's size that only folds to a constant (-Wgnu-folding-constant)",
        .loud = true,
    },
    {
        .name = "a file-scope typedef's array size whose conditional skips a call, which only folds (-Wgnu-folding-constant, #4671)",
        .source_path = "tests/tape/folded-sizes/conditional.c",
        .reason = "an array's size that only folds to a constant (-Wgnu-folding-constant)",
        .loud = true,
    },
    {
        .name = "a block's static array size whose && skips an object's name, which only folds (-Wgnu-folding-constant, #4671)",
        .source_path = "tests/tape/folded-sizes/block-static.c",
        .reason = "an array's size that only folds to a constant (-Wgnu-folding-constant)",
        .loud = true,
    },
    {
        .name = "a block's array whose size only folds, with an initializer, which clang folds: it leaves (#4671, #4743)",
        .source_path = "tests/tape/folded-sizes/initialized.c",
        .reason = "a variable length array with an initializer",
    },
    {
        .name = "a zero array bound in a type name in an enumerator",
        .source = "enum { A = sizeof(int[0]) + 1 };\nlong run(long x)\n{\n    return x + A;\n}\n",
    },
    {
        .name = "an enumerator's _Generic of one before it that left int, whose type clang gives it until the body ends (#4244)",
        .source = "enum E { A = 0xffffffff, B, C = _Generic(B, unsigned long: 2, default: 9) };\nlong run(long x)\n{\n    return x + C;\n}\n",
    },
    {
        .name = "an enumerator's _Generic of one before it, whose controlling type the folder doesn't track (#4244)",
        .source = "enum E { A = 3, B = _Generic(A, int: 5, default: 9) };\nlong run(long x)\n{\n    return x + B;\n}\n",
        .reason = "a _Generic in a type's constant whose controlling type the folder doesn't track",
    },
    {
        .name = "a const object's element in an enumerator, which the folder doesn't read (#4244)",
        .source = "static const int tbl[2] = { 3, 7 };\nenum { E = tbl[1] };\nlong run(long x)\n{\n    return x + E + tbl[0];\n}\n",
        .reason = "a name that isn't a constant inside a type's constant",
    },
    {
        .name = "a _Generic whose associations are compatible through a function without a prototype (#4244)",
        .source = "static char n[_Generic(0, int (*)(): 1, int (*)(double): 2, default: 0)];\nlong run(long x)\n{\n    return x + (long)sizeof n;\n}\n",
        .reason = "a _Generic association's type",
    },
    {
        .name = "a function pointer's parameter list with two commas in a row, in an array's size (#4244)",
        .source = "static char n[sizeof(int (*)(int, , int))];\nlong run(long x)\n{\n    return x + (long)sizeof n;\n}\n",
        .reason = "a parameter list's comma without a parameter before it",
    },
    {
        .name = "a function pointer's parameter list that starts with a comma, in an expression (#4244)",
        .source = "long run(long x)\n{\n    return x + (long)sizeof(int (*)(, int));\n}\n",
        .reason = "a parameter list's comma without a parameter before it",
    },
    {
        .name = "a C99 inline definition, then a declaration without inline that makes it external",
        .source = "inline long f(long x)\n{\n    return x + 1;\n}\nlong f(long x);\nlong run(long x)\n{\n    return x;\n}\n",
        .reason = "makes an earlier inline definition external",
    },
    {
        .name = "a C99 inline definition, then an extern inline one's declaration",
        .source = "inline long f(long x)\n{\n    return x + 1;\n}\nextern inline long f(long x);\nlong run(long x)\n{\n    return x;\n}\n",
        .reason = "makes an earlier inline definition external",
    },
    {
        .name = "a conditional of a floating first arm and a 128-bit second arm (clang converts the integer)",
        .source = "unsigned __int128 f(int c, unsigned __int128 a, double b)\n{\n    return c ? b : a;\n}\nlong run(long x)\n{\n    return x;\n}\n",
        .reason = "a conditional of a 128-bit arm beside one that isn't an integer",
    },
    {
        .name = "a conditional of 128-bit arms with a constant a narrowing looks at (-Wconstant-conversion, #4252)",
        .source = "char f(int c, __int128 a)\n{\n    return c ? a : (__int128)1000;\n}\nlong run(long x)\n{\n    return x;\n}\n",
        .reason = "a conditional of 128-bit arms with a constant a conversion looks at",
    },
    {
        .name = "__builtin_clrsb of a constant (#4252)",
        .source = "long run(long x)\n{\n    return x + __builtin_clrsb(5);\n}\n",
        .reason = "a count of sign bits of a constant",
    },
    {
        .name = "__builtin_clrsbll of an int (#4252)",
        .source = "long run(long x)\n{\n    int i = (int)x;\n    return __builtin_clrsbll(i);\n}\n",
        .reason = "an integer of its parameter's width and sign",
    },
    {
        .name = "__builtin_clrsb of an unsigned int (#4252)",
        .source = "long run(long x)\n{\n    unsigned u = (unsigned)x;\n    return __builtin_clrsb(u);\n}\n",
        .reason = "an integer of its parameter's width and sign",
    },
    {
        .name = "__builtin_frame_address of a level that is no integer constant expression (#4252)",
        .source = "long run(long x)\n{\n    return x + (__builtin_frame_address(((void)x, 0)) != 0);\n}\n",
        .reason = "a machine builtin's arguments the path doesn't take",
    },
    {
        .name = "__builtin_frame_address in a static object's initializer (#4252)",
        .source = "long run(long x)\n{\n    static void* frame = __builtin_frame_address(0);\n    return x + (frame != 0);\n}\n",
        .reason = "a machine builtin's arguments the path doesn't take",
    },
    {
        .name = "__builtin_elementwise_max of two longs, which clang takes (#4252)",
        .source = "long run(long x)\n{\n    return __builtin_elementwise_max(x, 3L);\n}\n",
        .reason = "an elementwise builtin of something but vectors of integers of one type, as many as it takes",
        .loud_too = true,
    },
    {
        // (Clang takes a scalar's funnel shift, llvm.fshl of the integer.)
        .name = "__builtin_elementwise_fshl of longs, which clang takes (#4252)",
        .source = "long run(long x)\n{\n    return __builtin_elementwise_fshl(x, x, 3L);\n}\n",
        .reason = "an elementwise builtin of something but vectors of integers of one type, as many as it takes",
    },
    {
        .name = "__builtin_elementwise_fshr of two vectors, clang's error (#4252)",
        .source = "typedef int I4 __attribute__((vector_size(16)));\nlong run(long x)\n{\n    I4 a = { (int)x, 2, 3, 4 };\n    I4 c = __builtin_elementwise_fshr(a, a);\n    return c[0];\n}\n",
        .reason = "an elementwise builtin of something but vectors of integers of one type, as many as it takes",
    },
    {
        .name = "__builtin_elementwise_min of float vectors, clang's llvm.minnum (#4252)",
        .source = "typedef float F4 __attribute__((vector_size(16)));\nlong run(long x)\n{\n    F4 a = { 1.0f, 2.0f, 3.0f, 4.0f };\n    F4 b = { (float)x, 0.0f, 5.0f, -1.0f };\n"
                  "    F4 c = __builtin_elementwise_min(a, b);\n    return (long)c[0];\n}\n",
        .reason = "an elementwise builtin of something but vectors of integers of one type, as many as it takes",
        .loud_too = true,
    },
    {
        .name = "__builtin_elementwise_max of vectors of two types, clang's error (#4252)",
        .source = "typedef int I4 __attribute__((vector_size(16)));\ntypedef unsigned U4 __attribute__((vector_size(16)));\nlong run(long x)\n{\n    I4 a = { (int)x, 1, 2, 3 };\n"
                  "    U4 b = { 2, 3, 4, 5 };\n    I4 c = __builtin_elementwise_max(a, b);\n    return c[0];\n}\n",
        .reason = "an elementwise builtin of something but vectors of integers of one type, as many as it takes",
        .loud_too = true,
    },
    {
        .name = "__builtin_elementwise_max of pointers to vectors, clang's error (#4252)",
        .source = "typedef int I4 __attribute__((vector_size(16)));\nlong run(long x)\n{\n    I4 a = { (int)x, 1, 2, 3 };\n    I4 b = { 2, 3, 4, 5 };\n"
                  "    I4* p = &a;\n    I4* q = &b;\n    return (long)__builtin_elementwise_max(p, q);\n}\n",
        .reason = "an elementwise builtin of something but vectors of integers of one type, as many as it takes",
        .loud_too = true,
    },
    {
        .name = "__builtin_elementwise_max of three vectors, clang's error (#4252)",
        .source = "typedef int I4 __attribute__((vector_size(16)));\nlong run(long x)\n{\n    I4 a = { (int)x, 1, 2, 3 };\n    I4 b = { 2, 3, 4, 5 };\n"
                  "    I4 c = __builtin_elementwise_max(a, b, a);\n    return c[0];\n}\n",
        .reason = "an elementwise builtin of something but vectors of integers of one type, as many as it takes",
        .loud_too = true,
    },
    {
        .name = "__builtin_elementwise_max of one vector, clang's error (#4252)",
        .source = "typedef int I4 __attribute__((vector_size(16)));\nlong run(long x)\n{\n    I4 a = { (int)x, 1, 2, 3 };\n    I4 c = __builtin_elementwise_max(a);\n    return c[0];\n}\n",
        .reason = "an elementwise builtin of something but vectors of integers of one type, as many as it takes",
        .loud_too = true,
    },
    {
        .name = "__builtin_elementwise_clzg of three vectors, clang's error (#4252)",
        .source = "typedef unsigned U4 __attribute__((vector_size(16)));\nlong run(long x)\n{\n    U4 a = { (unsigned)x, 1, 2, 3 };\n"
                  "    U4 c = __builtin_elementwise_clzg(a, a, a);\n    return c[0];\n}\n",
        .reason = "an elementwise builtin of something but vectors of integers of one type, as many as it takes",
        .loud_too = true,
    },
    {
        .name = "__builtin_elementwise_clzg of a vector and its count of bits, clang's error (#4252)",
        .source = "typedef unsigned U4 __attribute__((vector_size(16)));\nlong run(long x)\n{\n    U4 a = { (unsigned)x, 1, 2, 3 };\n"
                  "    U4 c = __builtin_elementwise_clzg(a, 32u);\n    return c[0];\n}\n",
        .reason = "an elementwise builtin of something but vectors of integers of one type, as many as it takes",
        .loud_too = true,
    },
    {
        .name = "__builtin_elementwise_popcount of two vectors, clang's error (#4252)",
        .source = "typedef unsigned U4 __attribute__((vector_size(16)));\nlong run(long x)\n{\n    U4 a = { (unsigned)x, 1, 2, 3 };\n"
                  "    U4 c = __builtin_elementwise_popcount(a, a);\n    return c[0];\n}\n",
        .reason = "an elementwise builtin of something but vectors of integers of one type, as many as it takes",
        .loud_too = true,
    },
    {
        .name = "__builtin_elementwise_popcount of a float vector, clang's error (#4252)",
        .source = "typedef float F4 __attribute__((vector_size(16)));\nlong run(long x)\n{\n    F4 a = { (float)x, 1, 2, 3 };\n"
                  "    F4 c = __builtin_elementwise_popcount(a);\n    return (long)c[0];\n}\n",
        .reason = "an elementwise builtin of something but vectors of integers of one type, as many as it takes",
        .loud_too = true,
    },
    {
        .name = "__builtin_reduce_or of a long, clang's error (#4252)",
        .source = "long run(long x)\n{\n    return __builtin_reduce_or(x);\n}\n",
        .reason = "a vector reduction of something but one vector",
        .loud_too = true,
    },
    {
        .name = "__builtin_reduce_or of two vectors, clang's error (#4252)",
        .source = "typedef unsigned U4 __attribute__((vector_size(16)));\nlong run(long x)\n{\n    U4 a = { (unsigned)x, 1, 2, 3 };\n"
                  "    return __builtin_reduce_or(a, a);\n}\n",
        .reason = "a vector reduction of something but one vector",
        .loud_too = true,
    },
    {
        .name = "__builtin_reduce_or of nothing, clang's error (#4252)",
        .source = "long run(long x)\n{\n    return __builtin_reduce_or() + x;\n}\n",
        .reason = "a vector reduction of something but one vector",
        .loud_too = true,
    },
    {
        .name = "__builtin_reduce_or of a pointer to a vector, clang's error (#4252)",
        .source = "typedef unsigned U4 __attribute__((vector_size(16)));\nlong run(long x)\n{\n    U4 a = { (unsigned)x, 1, 2, 3 };\n"
                  "    U4* p = &a;\n    return (long)__builtin_reduce_or(p);\n}\n",
        .reason = "a vector reduction of something but one vector",
        .loud_too = true,
    },
    {
        .name = "__builtin_reduce_or in a static object's initializer, which clang folds (#4252)",
        .source = "typedef unsigned U4 __attribute__((vector_size(16)));\nstatic const U4 k = { 1, 2, 4, 8 };\nstatic unsigned c = __builtin_reduce_or(k);\n"
                  "long run(long x)\n{\n    return c + x;\n}\n",
        .reason = "a vector reduction in a constant expression",
        .loud_too = true,
    },
    {
        .name = "__builtin_cpu_supports of a pointer, clang's error (#4252)",
        .source = "long run(long x)\n{\n    const char* s = \"popcnt\";\n    return __builtin_cpu_supports(s) + x;\n}\n",
        .reason = "a __builtin_cpu_supports of something but a string literal",
        .loud_too = true,
    },
    {
        .name = "__builtin_cpu_supports of __func__, clang's error (#4252)",
        .source = "long popcnt(long x)\n{\n    return __builtin_cpu_supports(__func__) + x;\n}\n",
        .reason = "a __builtin_cpu_supports of something but a string literal",
        .loud_too = true,
    },
    {
        .name = "__builtin_cpu_supports of a literal cast to a pointer, clang's error (#4252)",
        .source = "long run(long x)\n{\n    return __builtin_cpu_supports((const char*)\"popcnt\") + x;\n}\n",
        .reason = "a __builtin_cpu_supports of something but a string literal",
        .loud_too = true,
    },
    {
        .name = "__builtin_cpu_supports of a feature clang doesn't know, its warning (#4252)",
        .source = "long run(long x)\n{\n    return __builtin_cpu_supports(\"nosuch\") + x;\n}\n",
        .reason = "a __builtin_cpu_supports of a feature clang doesn't know (its warning of no option)",
        .loud_too = true,
    },
    {
        .name = "__builtin_cpu_supports of a known feature and a null character, its warning (#4252)",
        .source = "long run(long x)\n{\n    return __builtin_cpu_supports(\"popcnt\\0\") + x;\n}\n",
        .reason = "a __builtin_cpu_supports of a feature clang doesn't know (its warning of no option)",
        .loud_too = true,
    },
    {
        .name = "__builtin_cpu_supports in a static object's initializer, clang's error (#4252)",
        .source = "static const int k = __builtin_cpu_supports(\"popcnt\");\nlong run(long x)\n{\n    return k + x;\n}\n",
        .reason = "a __builtin_cpu_supports in a constant expression",
        .loud_too = true,
    },
    {
        .name = "__builtin_cpu_supports discarded (-Wunused-value, #4252)",
        .source = "long run(long x)\n{\n    __builtin_cpu_supports(\"popcnt\");\n    return x;\n}\n",
        .reason = "a statement's value without an effect",
        .loud = true,
    },
    {
        .name = "__builtin_cpu_supports of a literal's address read back, clang's error (#4252)",
        .source = "long run(long x)\n{\n    return __builtin_cpu_supports(*&\"popcnt\") + x;\n}\n",
        .reason = "a __builtin_cpu_supports of something but a string literal",
        .loud_too = true,
    },
    {
        .name = "__builtin_cpu_supports of a literal's address's first array, clang's error (#4252)",
        .source = "long run(long x)\n{\n    return __builtin_cpu_supports((&\"popcnt\")[0]) + x;\n}\n",
        .reason = "a __builtin_cpu_supports of something but a string literal",
        .loud_too = true,
    },
    {
        .name = "__builtin_cpu_supports of a statement expression's literal, clang's error (#4252)",
        .source = "long run(long x)\n{\n    return __builtin_cpu_supports(({ \"popcnt\"; })) + x;\n}\n",
        .reason = "a __builtin_cpu_supports of something but a string literal",
        .loud_too = true,
    },
    {
        .name = "__builtin_cpu_supports of a literal through a pointer to its array, clang's error (#4252)",
        .source = "long run(long x)\n{\n    return __builtin_cpu_supports(*(char(*)[7])\"popcnt\") + x;\n}\n",
        .reason = "a __builtin_cpu_supports of something but a string literal",
        .loud_too = true,
    },
    {
        .name = "__builtin_cpu_supports of a wide literal, clang's error (#4252)",
        .source = "long run(long x)\n{\n    return __builtin_cpu_supports(L\"popcnt\") + x;\n}\n",
        .reason = "a __builtin_cpu_supports of something but a string literal",
        .loud_too = true,
    },
    {
        .name = "__builtin_cpu_supports of nothing after one of a literal, clang's error (#4252)",
        .source = "long run(long x)\n{\n    if (__builtin_cpu_supports(\"popcnt\"))\n    {\n        return __builtin_cpu_supports() + x;\n    }\n    return x;\n}\n",
        .reason = "a __builtin_cpu_supports of something but a string literal",
        .loud_too = true,
    },
    {
        .name = "the same in the next statement (#4252)",
        .source = "long run(long x)\n{\n    long a = __builtin_cpu_supports(\"sse2\");\n    long b = __builtin_cpu_supports();\n    return a + b + x;\n}\n",
        .reason = "a __builtin_cpu_supports of something but a string literal",
        .loud_too = true,
    },
    {
        .name = "__builtin_cpu_supports of a plain literal joined to a wide one, clang's error (#4252)",
        .source = "long run(long x)\n{\n    return __builtin_cpu_supports(\"pop\" L\"cnt\") + x;\n}\n",
        .reason = "a wide string literal",
        .loud_too = true,
    },
    {
        .name = "__builtin_cpu_supports of a u8 literal, C23's -Wpointer-sign, which the path doesn't read (#4252)",
        .source = "long run(long x)\n{\n    return __builtin_cpu_supports(u8\"popcnt\") + x;\n}\n",
        .reason = "a __builtin_cpu_supports of something but a string literal",
        .loud_too = true,
    },
    {
        .name = "__builtin_cpu_supports of nothing, clang's error (#4252)",
        .source = "long run(long x)\n{\n    return __builtin_cpu_supports() + x;\n}\n",
        .reason = "a __builtin_cpu_supports of something but a string literal",
        .loud_too = true,
    },
    {
        .name = "__builtin_cpu_supports of two arguments, clang's error (#4252)",
        .source = "long run(long x)\n{\n    return __builtin_cpu_supports(\"popcnt\", 1) + x;\n}\n",
        .reason = "a __builtin_cpu_supports of something but a string literal",
        .loud_too = true,
    },
    {
        .name = "__builtin_cpu_supports of a global array, clang's error (#4252)",
        .source = "char name[] = \"popcnt\";\nlong run(long x)\n{\n    return __builtin_cpu_supports(name) + x;\n}\n",
        .reason = "a __builtin_cpu_supports of something but a string literal",
        .loud_too = true,
    },
    {
        .name = "__builtin_cpu_supports of a prefix of a feature's name, its warning (#4252)",
        .source = "long run(long x)\n{\n    return __builtin_cpu_supports(\"pop\") + x;\n}\n",
        .reason = "a __builtin_cpu_supports of a feature clang doesn't know (its warning of no option)",
        .loud_too = true,
    },
    {
        .name = "__builtin_cpu_supports of __extension__'s literal, clang's (#4252)",
        .source = "long run(long x)\n{\n    return __builtin_cpu_supports(__extension__ \"popcnt\") + x;\n}\n",
        .reason = "a __builtin_cpu_supports of something but a string literal",
        .loud_too = true,
    },
    {
        .name = "__builtin_cpu_supports of _Generic's literal, clang's (#4252)",
        .source = "long run(long x)\n{\n    return __builtin_cpu_supports(_Generic(0, int: \"popcnt\")) + x;\n}\n",
        .reason = "a __builtin_cpu_supports of something but a string literal",
        .loud_too = true,
    },
    {
        .name = "__builtin_cpu_supports named in parentheses, clang's (#4252)",
        .source = "long run(long x)\n{\n    return (__builtin_cpu_supports)(\"popcnt\") + x;\n}\n",
        .reason = "a __builtin_cpu_supports of something but a string literal",
        .loud_too = true,
    },
    {
        .name = "__builtin_convertvector of a scalar, clang's error (#4252)",
        .source = "typedef float F4 __attribute__((vector_size(16)));\nlong run(long x)\n{\n    F4 c = __builtin_convertvector(x, F4);\n    return (long)c[0];\n}\n",
        .reason = "a __builtin_convertvector of something but a vector to a vector type of its count of elements",
        .loud_too = true,
    },
    {
        .name = "__builtin_convertvector to a vector of another count of elements, clang's error (#4252)",
        .source = "typedef int I4 __attribute__((vector_size(16)));\ntypedef float F8 __attribute__((vector_size(32)));\nlong run(long x)\n{\n    I4 a = { (int)x, 1, 2, 3 };\n"
                  "    F8 c = __builtin_convertvector(a, F8);\n    return (long)c[0];\n}\n",
        .reason = "a __builtin_convertvector of something but a vector to a vector type of its count of elements",
        .loud_too = true,
    },
    {
        .name = "__builtin_convertvector to a scalar type, clang's error (#4252)",
        .source = "typedef int I4 __attribute__((vector_size(16)));\nlong run(long x)\n{\n    I4 a = { (int)x, 1, 2, 3 };\n    return __builtin_convertvector(a, long);\n}\n",
        .reason = "a __builtin_convertvector of something but a vector to a vector type of its count of elements",
        .loud_too = true,
    },
    {
        // A scalar of 4 bytes beside a vector of 4 elements, either way, which the count of elements doesn't refuse:
        // the vector test does.
        .name = "__builtin_convertvector of an int to four floats, clang's error (#4252)",
        .source = "typedef float F4 __attribute__((vector_size(16)));\nlong run(long x)\n{\n    int i = (int)x;\n    F4 c = __builtin_convertvector(i, F4);\n    return (long)c[0];\n}\n",
        .reason = "a __builtin_convertvector of something but a vector to a vector type of its count of elements",
        .loud_too = true,
    },
    {
        .name = "__builtin_convertvector of four ints to an int, clang's error (#4252)",
        .source = "typedef int I4 __attribute__((vector_size(16)));\nlong run(long x)\n{\n    I4 a = { (int)x, 1, 2, 3 };\n    return __builtin_convertvector(a, int);\n}\n",
        .reason = "a __builtin_convertvector of something but a vector to a vector type of its count of elements",
        .loud_too = true,
    },
    {
        .name = "__builtin_convertvector of a pointer, clang's error (#4252)",
        .source = "typedef double D2 __attribute__((vector_size(16)));\nlong run(long x)\n{\n    int* p = 0;\n    D2 c = __builtin_convertvector(p, D2);\n    return (long)c[0] + x;\n}\n",
        .reason = "a __builtin_convertvector of something but a vector to a vector type of its count of elements",
        .loud_too = true,
    },
    {
        .name = "__builtin_convertvector to a pointer type, clang's error (#4252)",
        .source = "typedef double D2 __attribute__((vector_size(16)));\nlong run(long x)\n{\n    D2 a = { (double)x, 1.0 };\n    int* p = __builtin_convertvector(a, int*);\n    return p != 0;\n}\n",
        .reason = "a __builtin_convertvector of something but a vector to a vector type of its count of elements",
        .loud_too = true,
    },
    {
        .name = "__builtin_convertvector in a static object's initializer, clang's error (#4252)",
        .source = "typedef int I4 __attribute__((vector_size(16)));\ntypedef float F4 __attribute__((vector_size(16)));\nstatic const I4 k = { 1, 2, 3, 4 };\n"
                  "static F4 c = __builtin_convertvector(k, F4);\nlong run(long x)\n{\n    return (long)c[1] + x;\n}\n",
        .reason = "a __builtin_convertvector in a constant expression",
        .loud_too = true,
    },
    {
        .name = "an element of __builtin_convertvector's copy of a vector clang knows, which it folds (#4252)",
        .source = "typedef int I4 __attribute__((vector_size(16)));\ntypedef unsigned U4 __attribute__((vector_size(16)));\nlong run(long x)\n{\n"
                  "    const I4 a = { 1000, 2, 3, 4 };\n    const U4 b = __builtin_convertvector(a, U4);\n    unsigned char c = b[0];\n    return c + x;\n}\n",
        .reason = "an element at a constant index of a vector clang may know, and fold",
        .loud_too = true,
    },
    {
        .name = "__builtin_convertvector of an element of a shuffle's first elements, clang's error (#4252)",
        .source = "typedef int I4 __attribute__((vector_size(16)));\ntypedef double D2 __attribute__((vector_size(16)));\n"
                  "#define F static __inline__ D2 __attribute__((__always_inline__, __nodebug__))\n"
                  "F f(I4 a, I4 b) { (void)b; return __builtin_convertvector(__builtin_shufflevector(a, a, 0, 1)[0], D2); }\nlong run(long x)\n{\n"
                  "    I4 a = { (int)x, 1, 2, 3 };\n    I4 b = { 4, 5, 6, 7 };\n    D2 d = f(a, b);\n    return (long)d[1];\n}\n",
        .reason = "a __builtin_convertvector of an operation on a shuffle's first elements",
        .loud_too = true,
    },
    {
        .name = "an assignment to a shuffle's first elements in __builtin_convertvector, clang's error (#4252)",
        .source = "typedef int I4 __attribute__((vector_size(16)));\ntypedef double D2 __attribute__((vector_size(16)));\n"
                  "#define F static __inline__ D2 __attribute__((__always_inline__, __nodebug__))\n"
                  "F f(I4 a, I4 b) { return __builtin_convertvector(__builtin_shufflevector(a, a, 0, 1) = __builtin_shufflevector(b, b, 0, 1), D2); }\nlong run(long x)\n"
                  "{\n    I4 a = { (int)x, 1, 2, 3 };\n    I4 b = { 4, 5, 6, 7 };\n    D2 d = f(a, b);\n    return (long)d[1];\n}\n",
        .reason = "an assignment to something that isn't an object",
        .loud_too = true,
    },
    {
        .name = "__builtin_convertvector of a narrow shuffle of other elements than the first (#4252)",
        .source = "typedef int I4 __attribute__((vector_size(16)));\ntypedef double D2 __attribute__((vector_size(16)));\n"
                  "#define F static __inline__ D2 __attribute__((__always_inline__, __nodebug__))\n"
                  "F f(I4 a, I4 b) { (void)b; return __builtin_convertvector(__builtin_shufflevector(a, a, 1, 0), D2); }\nlong run(long x)\n{\n"
                  "    I4 a = { (int)x, 1, 2, 3 };\n    I4 b = { 4, 5, 6, 7 };\n    D2 d = f(a, b);\n    return (long)d[1];\n}\n",
        .reason = "a vector the path doesn't make (a size but 16, 32 or 64 bytes)",
        .loud_too = true,
    },
    {
        .name = "__builtin_convertvector of a narrow shuffle whose selector is a bool (#4252)",
        .source = "typedef int I4 __attribute__((vector_size(16)));\ntypedef double D2 __attribute__((vector_size(16)));\n"
                  "#define F static __inline__ D2 __attribute__((__always_inline__, __nodebug__))\n"
                  "F f(I4 a, I4 b) { (void)b; return __builtin_convertvector(__builtin_shufflevector(a, a, 0, (_Bool)1), D2); }\nlong run(long x)\n{\n"
                  "    I4 a = { (int)x, 1, 2, 3 };\n    I4 b = { 4, 5, 6, 7 };\n    D2 d = f(a, b);\n    return (long)d[1];\n}\n",
        .reason = "a vector the path doesn't make (a size but 16, 32 or 64 bytes)",
        .loud_too = true,
    },
    {
        .name = "__builtin_convertvector of a shuffle's first elements in parentheses (#4252)",
        .source = "typedef int I4 __attribute__((vector_size(16)));\ntypedef double D2 __attribute__((vector_size(16)));\n"
                  "#define F static __inline__ D2 __attribute__((__always_inline__, __nodebug__))\n"
                  "F f(I4 a, I4 b) { (void)b; return __builtin_convertvector((__builtin_shufflevector(a, a, 0, 1)), D2); }\nlong run(long x)\n{\n"
                  "    I4 a = { (int)x, 1, 2, 3 };\n    I4 b = { 4, 5, 6, 7 };\n    D2 d = f(a, b);\n    return (long)d[1];\n}\n",
        .reason = "a vector the path doesn't make (a size but 16, 32 or 64 bytes)",
        .loud_too = true,
    },
    {
        .name = "a narrow shuffle that no __builtin_convertvector takes (#4252)",
        .source = "typedef int I4 __attribute__((vector_size(16)));\ntypedef double D2 __attribute__((vector_size(16)));\n"
                  "#define F static __inline__ D2 __attribute__((__always_inline__, __nodebug__))\n"
                  "F f(I4 a, I4 b) { (void)b; (void)__builtin_shufflevector(a, a, 0, 1); return (D2){ 1.0, 2.0 }; }\nlong run(long x)\n{\n"
                  "    I4 a = { (int)x, 1, 2, 3 };\n    I4 b = { 4, 5, 6, 7 };\n    D2 d = f(a, b);\n    return (long)d[1];\n}\n",
        .reason = "a vector the path doesn't make (a size but 16, 32 or 64 bytes)",
        .loud_too = true,
    },
    {
        .name = "__builtin_convertvector without its type, clang's error (#4252)",
        .source = "typedef int I4 __attribute__((vector_size(16)));\nlong run(long x)\n{\n    I4 a = { (int)x, 1, 2, 3 };\n    I4 c = __builtin_convertvector(a);\n    return c[0];\n}\n",
        .reason = "a __builtin_convertvector without its type",
        .loud_too = true,
    },
    {
        .name = "an inline definition after a declaration of its name without inline",
        .source = "long f(long x);\ninline long f(long x)\n{\n    return x + 1;\n}\nlong run(long x)\n{\n    return x;\n}\n",
        .reason = "declared before it",
    },
    {
        .name = "an inline definition after inline declarations of its name and an extern one (#4252)",
        .source = "inline long f(long x);\nextern long f(long x);\ninline long f(long x)\n{\n    return x + 1;\n}\nlong run(long x)\n{\n    return x;\n}\n",
        .reason = "declared before it",
    },
    {
        .name = "an inline definition after an inline declaration and one without inline (#4252)",
        .source = "inline long f(long x);\nlong f(long x);\ninline long f(long x)\n{\n    return x + 1;\n}\nlong run(long x)\n{\n    return x;\n}\n",
        .reason = "declared before it",
    },
    {
        .name = "a weak C99 inline definition, which clang emits",
        .source = "__attribute__((weak)) inline long f(long x)\n{\n    return x + 1;\n}\nlong run(long x)\n{\n    return x;\n}\n",
        .reason = "weak inline definition",
    },
    {
        .name = "an alias of a C99 inline definition, which clang refuses",
        .source = "inline long f(long x)\n{\n    return x + 1;\n}\nlong g(long x) __attribute__((alias(\"f\")));\nlong run(long x)\n{\n    return x;\n}\n",
        .reason = "an alias in a unit with an inline definition",
    },
    {
        .name = "a modifiable static object in a C99 inline definition (-Wstatic-local-in-inline)",
        .source = "inline long f(long x)\n{\n    static long calls;\n    calls += 1;\n    return x + calls;\n}\nlong run(long x)\n{\n    return x;\n}\n",
        .reason = "-Wstatic-local-in-inline",
        .loud = true,
    },
    {
        .name = "sizeof of an enum declared before its definition, before it",
        .source = "typedef enum E E;\nlong n = sizeof(E);\nenum E { A };\nlong run(long x)\n{\n    return x + n;\n}\n",
        .reason = "sizeof of a type that has no size",
    },
    {
        .name = "an array of enum elements aligned beyond their size",
        .source = "enum __attribute__((aligned(8))) E { A };\nenum E elements[2];\n",
        .reason = "an array element whose size is not a multiple of its alignment",
    },
    {
        .name = "a member of an enum declared before its definition, before it",
        .source = "typedef enum E E;\nstruct S { E e; };\nenum E { A };\nlong run(long x)\n{\n    return x;\n}\n",
        .reason = "a member of a type that has no objects",
    },
    {
        .name = "a block's enum of a tag declared at file scope before its definition",
        .source = "enum E;\nlong run(long x)\n{\n    enum E { A };\n    return x + A;\n}\n",
        .reason = "an enum tag that isn't one defined enum's",
    },
    {
        .name = "a local declared twice in one block (clang's redefinition)",
        .source = "long run(long x)\n{\n    long y = x;\n    long y = 2;\n    return y;\n}\n",
        .reason = "declared twice in one scope",
    },
    {
        .name = "a parameter's name declared again in the body's outermost block (clang's redefinition)",
        .source = "long run(long x)\n{\n    long x = 2;\n    return x;\n}\n",
        .reason = "declared twice in one scope",
    },
    {
        .name = "a for's declaration naming one object twice (clang's redefinition)",
        .source = "long run(long x)\n{\n    long s = 0;\n    for (long i = 0, i = 1; i < x; i++)\n        s += i;\n    return s;\n}\n",
        .reason = "declared twice in one scope",
    },
    {
        .name = "a parameter named twice in a definition (clang's redefinition)",
        .source = "static long twice(long a, long a)\n{\n    return a;\n}\nlong run(long x)\n{\n    return twice(x, x);\n}\n",
        .reason = "names two parameters alike",
    },
    {
        .name = "the address of a packed record's member as a long*, without -w (-Waddress-of-packed-member)",
        .source = "struct __attribute__((packed)) P { char c; long v; };\nstruct P p;\nlong run(long x)\n{\n    long* q = &(p.v);\n    return x + *q;\n}\n",
        .reason = "aren't compatible",
        .loud = true,
    },
    {
        .name = "the address of a packed member, through a pointer, as a long*, without -w (-Waddress-of-packed-member)",
        .source = "struct S { char c; long v __attribute__((packed)); };\nlong run(long x)\n{\n    struct S s = { 1, 2 };\n    struct S* p = &s;\n    long* q = &p->v;\n    return x + *q;\n}\n",
        .reason = "aren't compatible",
        .loud = true,
    },
    {
        .name = "the address of a member of a record packed after its body, passed as an int*, without -w (-Waddress-of-packed-member)",
        .source = "struct P { int a; int b; } __attribute__((packed));\nstruct P p;\nstatic long get(int* q)\n{\n    return *q;\n}\nlong run(long x)\n{\n    return x + get(&p.b);\n}\n",
        .reason = "aren't compatible",
        .loud = true,
    },
    {
        .name = "an enum's typedef named again as its integer type (clang's typedef redefinition)",
        .source = "enum E { E0, E1 };\ntypedef enum E T;\ntypedef unsigned T;\nlong run(long x)\n{\n    T t = (T)x;\n    return t;\n}\n",
        .reason = "a typedef named again with another type",
    },
    {
        .name = "two named enums' values compared, without -w (-Wenum-compare)",
        .source = "enum A { A1, A2 };\nenum B { B1, B2 };\nlong run(long x)\n{\n    enum A a = (enum A)x;\n    return a == B1;\n}\n",
        .reason = "-Wenum-compare",
        .loud = true,
    },
    {
        .name = "an enum's value and a typedef-named enum's enumerator compared, without -w (-Wenum-compare)",
        .source = "enum A { A1, A2 };\ntypedef enum { C1, C2 } C;\nlong run(long x)\n{\n    enum A a = (enum A)x;\n    return a < C2;\n}\n",
        .reason = "-Wenum-compare",
        .loud = true,
    },
    {
        .name = "an enum's bit-field compared with another enum's enumerator, without -w (-Wenum-compare)",
        .source = "enum A { A1, A2 };\nenum B { B1, B2 };\nstruct S { enum A a : 3; };\nlong run(long x)\n{\n    struct S s = { (enum A)x };\n    return s.a != B2;\n}\n",
        .reason = "-Wenum-compare",
        .loud = true,
    },
    {
        .name = "another enum's enumerator stored in an enum's object, without -w (-Wimplicit-enum-enum-cast)",
        .source = "enum A { A1, A2 };\nenum B { B1, B2 };\nlong run(long x)\n{\n    enum A a = (enum A)x;\n    a = B2;\n    return a;\n}\n",
        .reason = "-Wimplicit-enum-enum-cast",
        .loud = true,
    },
    {
        .name = "another enum's value as an enum's initializer, without -w (-Wimplicit-enum-enum-cast)",
        .source = "enum A { A1, A2 };\nenum B { B1, B2 };\nlong run(long x)\n{\n    enum B b = (enum B)x;\n    enum A a = b;\n    return a;\n}\n",
        .reason = "-Wimplicit-enum-enum-cast",
        .loud = true,
    },
    {
        .name = "another enum's value as an enum's argument, without -w (-Wimplicit-enum-enum-cast)",
        .source = "enum A { A1, A2 };\nenum B { B1, B2 };\nstatic long take(enum A a)\n{\n    return a;\n}\nlong run(long x)\n{\n    enum B b = (enum B)x;\n    return take(b);\n}\n",
        .reason = "-Wimplicit-enum-enum-cast",
        .loud = true,
    },
    {
        .name = "another enum's enumerator returned as an enum, without -w (-Wimplicit-enum-enum-cast)",
        .source = "enum A { A1, A2 };\nenum B { B1, B2 };\nstatic enum A pick(long x)\n{\n    if (x)\n    {\n        return A2;\n    }\n    return B1;\n}\nlong run(long x)\n{\n    return pick(x);\n}\n",
        .reason = "-Wimplicit-enum-enum-cast",
        .loud = true,
    },
    {
        .name = "a conditional's arm of another enum stored in an enum's object, without -w (-Wimplicit-enum-enum-cast)",
        .source = "enum A { A1, A2 };\nenum B { B1, B2 };\nlong run(long x)\n{\n    enum A a = x ? 0 : B1;\n    return a;\n}\n",
        .reason = "-Wimplicit-enum-enum-cast",
        .loud = true,
    },
    {
        .name = "another enum's enumerator stored in an enum's bit-field, without -w (-Wimplicit-enum-enum-cast)",
        .source = "enum A { A1, A2 };\nenum B { B1, B2 };\nstruct S { enum A a : 3; };\nstatic struct S s = { .a = B1 };\nlong run(long x)\n{\n    return x + s.a;\n}\n",
        .reason = "-Wimplicit-enum-enum-cast",
        .loud = true,
    },
    {
        // A static row's entry of one token that the row's run writes (#3743) is asked what the store asks of it.
        .name = "another enum's enumerator as an enum member's entry in a static row, without -w (-Wimplicit-enum-enum-cast)",
        .source = "enum A { A1, A2 };\nenum B { B1, B2 };\nstruct S { int x; enum A a; };\nstatic struct S s = { 1, B2 };\nlong run(long x)\n{\n    return x + s.a;\n}\n",
        .reason = "-Wimplicit-enum-enum-cast",
        .loud = true,
    },
    {
        .name = "a constant one past its member's range as an entry of one token in a static row (-Wconstant-conversion)",
        .source = "struct S { int x; unsigned char c; };\nstatic const struct S s = { 1, 256 };\nlong run(long x)\n{\n    return x + s.c;\n}\n",
        .reason = "-Wconstant-conversion",
        .loud = true,
    },
    {
        .name = "a conditional of two named enums' enumerators, without -w",
        .source = "enum A { A1, A2 };\nenum B { B1, B2 };\nlong run(long x)\n{\n    int r = x ? A1 : B2;\n    return r;\n}\n",
        .reason = "two enums' values",
        .loud = true,
    },
    {
        .name = "a switch on an enum without one of its enumerators and without a default, without -w (-Wswitch)",
        .source = "enum A { A1, A2 };\nenum B { B1, B2 };\nlong run(long x)\n{\n    enum A a = (enum A)x;\n    switch (a)\n    {\n        case A1: return 1;\n    }\n    return 0;\n}\n",
        .reason = "-Wswitch",
        .loud = true,
    },
    {
        .name = "a missing enumerator after sixteen cases, with an alias",
        .source =
          "enum A { A0 = -8, A1, A2, A3, A4, A5, A6, A7, A8, A9, A10, A11, A12, A13, A14, A15, Alias = A0, Tail = 15 };\n"
          "long run(long x)\n"
          "{\n"
          "    switch ((enum A)x)\n"
          "    {\n"
          "        case A15: case A0: case A1: case A2: case A3: case A4: case A5: case A6:\n"
          "        case A7: case A8: case A9: case A10: case A11: case A12: case A13: case A14: return 1;\n"
          "    }\n"
          "    return 0;\n"
          "}\n",
        .reason = "-Wswitch",
        .loud = true,
    },
    {
        .name = "a case in a hole of a large enum switch even with a default",
        .source =
          "enum A { A0 = -8, A1, A2, A3, A4, A5, A6, A7, A8, A9, A10, A11, A12, A13, A14, A15, Alias = A0, Tail = 15 };\n"
          "long run(long x)\n"
          "{\n"
          "    switch ((enum A)x)\n"
          "    {\n"
          "        case A15: case A0: case A1: case A2: case A3: case A4: case A5: case A6:\n"
          "        case A7: case A8: case A9: case A10: case A11: case A12: case A13: case A14: return 1;\n"
          "        case 10: return 2;\n"
          "        default: return 3;\n"
          "    }\n"
          "    return 0;\n"
          "}\n",
        .reason = "-Wswitch",
        .loud = true,
    },
    {
        .name = "a switch on an anonymous enum's object with a case it doesn't have, without -w (-Wswitch)",
        .source = "enum { D1, D2 } d;\nlong run(long x)\n{\n    switch (d)\n    {\n        case D1: case D2: case 7: return x;\n        default: return 0;\n    }\n}\n",
        .reason = "-Wswitch",
        .loud = true,
    },
    {
        .name = "a switch on an enum's bit-field without one of its enumerators, without -w (-Wswitch)",
        .source = "enum A { A1, A2 };\nenum B { B1, B2 };\nstruct S { enum A a : 3; };\nlong run(long x)\n{\n    struct S s = { (enum A)x };\n    switch (s.a)\n    {\n        case A2: return 2;\n    }\n    return 0;\n}\n",
        .reason = "-Wswitch",
        .loud = true,
    },
    {
        .name = "a switch on an enum of 300 sparse values without one of them (#4219), without -w (-Wswitch)",
        .source =
          "#define T(M, a, b) M(a, b, 0) M(a, b, 1) M(a, b, 2) M(a, b, 3) M(a, b, 4) M(a, b, 5) M(a, b, 6) M(a, b, 7) M(a, b, 8) M(a, b, 9)\n"
          "#define H(M, a) T(M, a, 0) T(M, a, 1) T(M, a, 2) T(M, a, 3) T(M, a, 4) T(M, a, 5) T(M, a, 6) T(M, a, 7) T(M, a, 8) T(M, a, 9)\n"
          "#define V(a, b, c) S##a##b##c = 32 * 1##a##b##c - 40000,\n"
          "#define C(a, b, c) case S##a##b##c:\n"
          "enum Sparse { H(V, 0) H(V, 1) H(V, 2) S_ALIAS = S144 };\n"
          "long run(long x)\n"
          "{\n"
          "    switch ((enum Sparse)x)\n"
          "    {\n"
          "        H(C, 0) T(C, 1, 0) T(C, 1, 1) T(C, 1, 2) T(C, 1, 3) C(1, 4, 0) C(1, 4, 1) C(1, 4, 2) C(1, 4, 3) C(1, 4, 5) C(1, 4, 6) C(1, 4, 7) C(1, 4, 8) C(1, 4, 9)\n"
          "        T(C, 1, 5) T(C, 1, 6) T(C, 1, 7) T(C, 1, 8) T(C, 1, 9) H(C, 2) return 1;\n"
          "    }\n"
          "    return 0;\n"
          "}\n",
        .reason = "-Wswitch",
        .loud = true,
    },
    {
        .name = "a switch on an enum of 300 sparse values with a case it doesn't have and a default (#4219), without -w (-Wswitch)",
        .source =
          "#define T(M, a, b) M(a, b, 0) M(a, b, 1) M(a, b, 2) M(a, b, 3) M(a, b, 4) M(a, b, 5) M(a, b, 6) M(a, b, 7) M(a, b, 8) M(a, b, 9)\n"
          "#define H(M, a) T(M, a, 0) T(M, a, 1) T(M, a, 2) T(M, a, 3) T(M, a, 4) T(M, a, 5) T(M, a, 6) T(M, a, 7) T(M, a, 8) T(M, a, 9)\n"
          "#define V(a, b, c) S##a##b##c = 32 * 1##a##b##c - 40000,\n"
          "#define C(a, b, c) case S##a##b##c:\n"
          "enum Sparse { H(V, 0) H(V, 1) H(V, 2) S_ALIAS = S144 };\n"
          "long run(long x)\n"
          "{\n"
          "    switch ((enum Sparse)x)\n"
          "    {\n"
          "        H(C, 0) H(C, 1) H(C, 2) return 1;\n"
          "        case 7: return 2;\n"
          "        default: return 3;\n"
          "    }\n"
          "}\n",
        .reason = "-Wswitch",
        .loud = true,
    },
    {
        .name = "a duplicate case value among 301, 256 to 263 keys from the end of a block of eight (#4219)",
        .source =
          "#define T(M, a, b) M(a, b, 0) M(a, b, 1) M(a, b, 2) M(a, b, 3) M(a, b, 4) M(a, b, 5) M(a, b, 6) M(a, b, 7) M(a, b, 8) M(a, b, 9)\n"
          "#define H(M, a) T(M, a, 0) T(M, a, 1) T(M, a, 2) T(M, a, 3) T(M, a, 4) T(M, a, 5) T(M, a, 6) T(M, a, 7) T(M, a, 8) T(M, a, 9)\n"
          "#define K(a, b, c) case 1##a##b##c:\n"
          "long run(long x)\n"
          "{\n"
          "    switch (x)\n"
          "    {\n"
          "        H(K, 0) H(K, 1) H(K, 2) return 1;\n"
          "        case 1044: return 2;\n"
          "    }\n"
          "    return 0;\n"
          "}\n",
        .reason = "duplicate case value",
    },
    {
        .name = "a statement expression's 0 made a pointer (clang's -Wint-conversion error)",
        .source = "long run(long x)\n{\n    long* p = ({ 0; });\n    return x + (p == 0);\n}\n",
        .reason = "made a pointer",
    },
    {
        .name = "a double given to abs, without -w (-Wabsolute-value)",
        .source = "int abs(int);\nlong run(long x)\n{\n    return abs((double)x / 2);\n}\n",
        .reason = "-Wabsolute-value",
        .loud = true,
    },
    {
        .name = "an unsigned value given to labs, without -w (-Wabsolute-value)",
        .source = "long labs(long);\nlong run(long x)\n{\n    return labs((unsigned long)x);\n}\n",
        .reason = "-Wabsolute-value",
        .loud = true,
    },
    {
        .name = "a pointer compared with an integer other than 0, without -w (-Wpointer-integer-compare)",
        .source = "long run(long x)\n{\n    long* p = &x;\n    return p == 1;\n}\n",
        .reason = "-Wpointer-integer-compare",
        .loud = true,
    },
    {
        .name = "a pointer ordered against an integer, without -w",
        .source = "long run(long x)\n{\n    long* p = &x;\n    return p < 1;\n}\n",
        .reason = "an ordered comparison of a pointer and an integer",
        .loud = true,
    },
    {
        .name = "a pointer cast to a char, without -w (-Wpointer-to-int-cast)",
        .source = "long run(long x)\n{\n    return (char)&x;\n}\n",
        .reason = "-Wpointer-to-int-cast",
        .loud = true,
    },
    {
        .name = "a pointer cast to an int in a static initializer, without -w (-Wpointer-to-int-cast)",
        .source = "static int i = (int)(long*)0;\nlong run(long x)\n{\n    return x + i;\n}\n",
        .reason = "-Wpointer-to-int-cast",
        .loud = true,
    },
    {
        .name = "noinline in a cast's type name, without -w (-Wignored-attributes)",
        .source = "static long g(void)\n{\n    return 4;\n}\nlong run(long x)\n{\n    void* p = (void*)g;\n    return x + ((__attribute__((noinline)) long (*)(void))p)();\n}\n",
        .reason = "-Wignored-attributes",
        .loud = true,
    },
    {
        .name = "aligned among a sizeof's type name's specifiers, without -w (-Wignored-attributes)",
        .source = "long run(long x)\n{\n    return x + (long)sizeof(__attribute__((aligned(16))) long);\n}\n",
        .reason = "-Wignored-attributes",
        .loud = true,
    },
    {
        // (#3820: a type name longer than a small unit's window, at the path's own windows. The attribute's name is
        // judged as it is read; read again from the type name's start after a window had moved, it was missed.)
        .name = "aligned among the specifiers of a type name a window ends inside, without -w (-Wignored-attributes)",
        .source = "long run(long x)\n{\n    long y = x + 1;\n    return y + (long)sizeof(__attribute__((aligned(16" BUSTER_TAPE_TEST_TERMS_300 "))) long);\n}\n",
        .reason = "-Wignored-attributes",
        .loud = true,
    },
    {
        .name = "an alignment after a pointer in the declarator of a type name a window ends inside, without -w (-Wignored-attributes)",
        .source = "long run(long x)\n{\n    long y = x + 1;\n    return y + (long)sizeof(long (* __attribute__((aligned(8))))[1" BUSTER_TAPE_TEST_TERMS_300 "]);\n}\n",
        .reason = "-Wignored-attributes",
        .loud = true,
    },
    {
        .name = "_Alignof of an expression (-Wgnu-alignof-expression)",
        .source = "long run(long x)\n{\n    return x + (long)_Alignof(x);\n}\n",
    },
    {
        .name = "__builtin_isnan of an integer",
        .source = "long run(long x)\n{\n    return __builtin_isnan(x);\n}\n",
    },
    {
        .name = "__builtin_isnanf, which clang doesn't have",
        .source = "long run(long x)\n{\n    float f = (float)x;\n    return __builtin_isnanf(f);\n}\n",
    },
    {
        .name = "__builtin_isnan of two arguments",
        .source = "long run(long x)\n{\n    double d = (double)x;\n    return __builtin_isnan(d, d);\n}\n",
    },    {
        .name = "a goto out of a cleanup variable's scope (#3817)",
        .source = "static void f(long* p)\n{\n    (void)p;\n}\nlong run(long x)\n{\n    {\n        long a __attribute__((cleanup(f))) = x;\n        if (x)\n            goto out;\n    }\nout:\n    return x;\n}\n",
        .reason = "a goto or a label in a cleanup variable's scope",
    },
    {
        .name = "a label in a cleanup variable's scope",
        .source = "static void f(long* p)\n{\n    (void)p;\n}\nlong run(long x)\n{\n    long a __attribute__((cleanup(f))) = x;\nagain:\n    if (x-- > 0)\n        goto again;\n    return a;\n}\n",
        .reason = "a goto or a label in a cleanup variable's scope",
    },
    {
        .name = "a case past a cleanup variable of the switch's body, clang's jump into its scope",
        .source = "static void f(long* p)\n{\n    (void)p;\n}\nlong run(long x)\n{\n    switch (x)\n    {\n        case 0:;\n            long a __attribute__((cleanup(f))) = x;\n            break;\n        case 1:\n            break;\n    }\n    return x;\n}\n",
        .reason = "a case label in a cleanup variable's scope",
    },
    {
        .name = "two cleanup attributes on a variable (-Wignored-attributes)",
        .source = "static void f(long* p)\n{\n    (void)p;\n}\nlong run(long x)\n{\n    long a __attribute__((cleanup(f), cleanup(f))) = x;\n    return a;\n}\n",
        .reason = "two cleanup attributes",
    },
    {
        .name = "a specifiers' and a declarator's cleanup on a variable (-Wignored-attributes)",
        .source = "static void f(long* p)\n{\n    (void)p;\n}\nlong run(long x)\n{\n    __attribute__((cleanup(f))) long a __attribute__((cleanup(f))) = x;\n    return a;\n}\n",
        .reason = "two cleanup attributes",
    },
    {
        .name = "a cleanup on a parameter, which clang ignores (-Wignored-attributes)",
        .source = "static void f(long* p)\n{\n    (void)p;\n}\nlong run(long x __attribute__((cleanup(f))))\n{\n    return x;\n}\n",
        .reason = "on something but a block's automatic variable",
    },
    {
        .name = "a cleanup on a file-scope object (-Wignored-attributes)",
        .source = "static void f(long* p)\n{\n    (void)p;\n}\nlong g __attribute__((cleanup(f)));\nlong run(long x)\n{\n    return x + g;\n}\n",
        .reason = "on something but a block's automatic variable",
    },
    {
        .name = "a cleanup on a static local (-Wignored-attributes)",
        .source = "static void f(long* p)\n{\n    (void)p;\n}\nlong run(long x)\n{\n    static long s __attribute__((cleanup(f)));\n    return x + s;\n}\n",
        .reason = "on something but a block's automatic variable",
    },
    {
        .name = "a specifiers' cleanup on a block's function declaration and a variable (-Wignored-attributes)",
        .source = "static void f(long* p)\n{\n    (void)p;\n}\nlong run(long x)\n{\n    __attribute__((cleanup(f))) long a = x, h(void);\n    return a;\n}\n",
        .reason = "a block's function or extern declaration",
    },
    {
        .name = "a cleanup on a statement expression's variable",
        .source = "static void f(long* p)\n{\n    (void)p;\n}\nlong run(long x)\n{\n    return ({ long a __attribute__((cleanup(f))) = x; a; });\n}\n",
        .reason = "on something but a block's automatic variable",
    },
    {
        .name = "a cleanup in a for statement's first clause",
        .source = "static void f(long* p)\n{\n    (void)p;\n}\nlong run(long x)\n{\n    long r = 0;\n    for (long i __attribute__((cleanup(f))) = 0; i < x; i += 1)\n        r += i;\n    return r;\n}\n",
        .reason = "a for statement's first clause",
    },
    {
        .name = "a record returned past a cleanup (clang's named result sees the cleanup's writes)",
        .source = "struct S\n{\n    long a[4];\n};\nstatic void g(struct S** p)\n{\n    (*p)->a[0] += 1;\n}\nstruct S h(long x)\n{\n    struct S s = { { x } };\n    struct S* p __attribute__((cleanup(g))) = &s;\n    return s;\n}\nlong run(long x)\n{\n    return h(x).a[0];\n}\n",
        .reason = "a return of a record",
    },
    {
        .name = "a cleanup whose parameter is a pointer to another type (clang's error)",
        .source = "static void f(int* p)\n{\n    (void)p;\n}\nlong run(long x)\n{\n    long a __attribute__((cleanup(f))) = x;\n    return a;\n}\n",
        .reason = "doesn't take the variable's address",
    },
    {
        .name = "a cleanup whose parameter's pointee has other qualifiers below its own (clang's error)",
        .source = "static void f(char** p)\n{\n    (void)p;\n}\nlong run(long x)\n{\n    const char* a __attribute__((cleanup(f))) = \"x\";\n    return x + a[0];\n}\n",
        .reason = "doesn't take the variable's address",
    },
    {
        .name = "a cleanup naming a variable (clang's error)",
        .source = "long run(long x)\n{\n    long g = x;\n    long a __attribute__((cleanup(g))) = x;\n    return a;\n}\n",
        .reason = "isn't a declared function",
    },
    {
        .name = "a cleanup naming an undeclared function (clang's error)",
        .source = "long run(long x)\n{\n    long a __attribute__((cleanup(nowhere))) = x;\n    return a;\n}\n",
        .reason = "isn't a declared function",
    },
    {
        .name = "a cleanup function of two parameters (clang's error)",
        .source = "static void f(long* p, long q)\n{\n    (void)p;\n    (void)q;\n}\nlong run(long x)\n{\n    long a __attribute__((cleanup(f))) = x;\n    return a;\n}\n",
        .reason = "doesn't take one parameter",
    },
    {
        .name = "a cleanup function without a prototype (clang's error)",
        .source = "static void f();\nlong run(long x)\n{\n    long a __attribute__((cleanup(f))) = x;\n    return a;\n}\nstatic void f(long* p)\n{\n    (void)p;\n}\n",
        .reason = "doesn't take one parameter",
    },
    {
        .name = "a cleanup of a string (clang's error)",
        .source = "static void f(long* p)\n{\n    (void)p;\n}\nlong run(long x)\n{\n    long a __attribute__((cleanup(\"f\"))) = x;\n    return a;\n}\n",
        .reason = "whose argument isn't a name",
    },
    {
        .name = "a cleanup on an over-aligned variable",
        .source = "static void f(long* p)\n{\n    (void)p;\n}\nlong run(long x)\n{\n    _Alignas(64) long a __attribute__((cleanup(f))) = x;\n    return a;\n}\n",
        .reason = "over-aligned variable",
    },
    {
        .name = "isinf of an integer (clang's error)",
        .source = "long run(long x)\n{\n    return __builtin_isinf(x);\n}\n",
        .reason = "a classification or absolute value builtin of something but a float, a double or a long double of its own type",
    },
    {
        .name = "signbitl of a double, which clang converts",
        .source = "long run(long x)\n{\n    double d = (double)x;\n    return __builtin_signbitl(d) != 0;\n}\n",
        .reason = "a classification or absolute value builtin of something but a float, a double or a long double of its own type",
    },
    {
        .name = "canonicalizef of a double, which clang converts",
        .source = "long run(long x)\n{\n    double d = (double)x;\n    return (long)__builtin_canonicalizef(d);\n}\n",
        .reason = "a classification or absolute value builtin of something but a float, a double or a long double of its own type",
    },
    {
        .name = "signbitf of a double, which clang converts",
        .source = "long run(long x)\n{\n    double d = (double)x;\n    return __builtin_signbitf(d) != 0;\n}\n",
        .reason = "a classification or absolute value builtin of something but a float, a double or a long double of its own type",
    },
    {
        .name = "an unused classification, a const builtin's (-Wunused-value)",
        .source = "long run(long x)\n{\n    double d = (double)x;\n    __builtin_isinf(d);\n    return x;\n}\n",
        .reason = "a statement's value without an effect",
        .loud = true,
    },
    {
        .name = "an unused isnan, a const builtin's (-Wunused-value)",
        .source = "long run(long x)\n{\n    double d = (double)x;\n    __builtin_isnan(d);\n    return x;\n}\n",
        .reason = "a statement's value without an effect",
        .loud = true,
    },
    {
        .name = "an align_up as a comma's left operand, a const builtin's (-Wunused-value)",
        .source = "long run(long x)\n{\n    long q = (__builtin_align_up(x, 8), x);\n    return q;\n}\n",
        .reason = "a comma's left operand without an effect",
        .loud = true,
    },
    {
        .name = "an alignment of 3 (clang's error)",
        .source = "long run(long x)\n{\n    return __builtin_align_up(x, 3);\n}\n",
        .reason = "an alignment that isn't a power of two",
    },
    {
        .name = "an alignment of 0 (clang's error)",
        .source = "long run(long x)\n{\n    return __builtin_align_down(x, 0);\n}\n",
        .reason = "an alignment below 1",
    },
    {
        .name = "an alignment of -8 (clang's error)",
        .source = "long run(long x)\n{\n    return __builtin_is_aligned(x, -8);\n}\n",
        .reason = "an alignment below 1",
    },
    {
        .name = "an alignment past a char's width (clang's error)",
        .source = "long run(long x)\n{\n    char c = (char)x;\n    return __builtin_align_up(c, 256);\n}\n",
        .reason = "an alignment past the value's width",
    },
    {
        .name = "an alignment of 1 (clang's -Wtautological-compare)",
        .source = "long run(long x)\n{\n    return __builtin_align_up(x, 1);\n}\n",
        .reason = "an alignment of 1",
        .loud = true,
    },
    {
        .name = "an alignment a const object holds, which clang folds (clang's error)",
        .source = "long run(long x)\n{\n    const int a = 3;\n    return __builtin_align_up(x, a);\n}\n",
        .reason = "an alignment the path doesn't fold and clang may",
    },
    {
        .name = "an alignment after a comma's call, which clang folds with its effects (clang's error)",
        .source = "static int f(void)\n{\n    return 0;\n}\nlong run(long x)\n{\n    return __builtin_align_up(x, (f(), 3));\n}\n",
        .reason = "an alignment that isn't a power of two",
    },
    {
        .name = "an alignment of a function (clang's error)",
        .source = "static long f(void)\n{\n    return 0;\n}\nlong run(long x)\n{\n    return (long)__builtin_align_up(f, 8) + x;\n}\n",
        .reason = "an alignment builtin of something but an integer or an object's pointer, or by something but an integer",
    },
    {
        .name = "an alignment of a double (clang's error)",
        .source = "long run(long x)\n{\n    double d = (double)x;\n    return (long)__builtin_align_up(d, 8);\n}\n",
        .reason = "an alignment builtin of something but an integer or an object's pointer, or by something but an integer",
    },
    {
        .name = "an alignment of an enum's value and by one (clang's errors; an enumerator is an int)",
        .source = "enum E\n{\n    A = 8\n};\nlong run(long x)\n{\n    enum E e = A;\n    return __builtin_align_up(x, A) + __builtin_align_down(e, 4) + __builtin_is_aligned(x, (enum E)8);\n}\n",
        .reason = "an alignment builtin of something but an integer or an object's pointer, or by something but an integer",
    },
    {
        .name = "an alignment by a double (clang's error)",
        .source = "long run(long x)\n{\n    double a = 8.0;\n    return __builtin_align_up(x, a);\n}\n",
        .reason = "an alignment builtin of something but an integer or an object's pointer, or by something but an integer",
    },
    {
        .name = "an overflow builtin into a const integer (clang's error)",
        .source = "long run(long x)\n{\n    const int r = 0;\n    return __builtin_add_overflow(x, 1, &r);\n}\n",
        .reason = "an overflow builtin whose result isn't a plain integer's pointer of its type",
    },
    {
        .name = "an overflow builtin into a null pointer (clang's error)",
        .source = "long run(long x)\n{\n    return __builtin_sub_overflow(x, 1, 0);\n}\n",
        .reason = "an overflow builtin whose result isn't a plain integer's pointer of its type",
    },
    {
        .name = "an overflow builtin into a bool, which the path leaves",
        .source = "long run(long x)\n{\n    _Bool r;\n    return __builtin_mul_overflow(x, 2, &r) + r;\n}\n",
        .reason = "an overflow builtin whose result isn't a plain integer's pointer of its type",
    },
    {
        .name = "a typed overflow builtin into another type's object (clang's -Wincompatible-pointer-types error)",
        .source = "long run(long x)\n{\n    long r;\n    return __builtin_sadd_overflow((int)x, 1, &r) + r;\n}\n",
        .reason = "an overflow builtin whose result isn't a plain integer's pointer of its type",
    },
    {
        .name = "an overflow builtin of signed operands into an unsigned __int128, whose exact result needs 129 bits",
        .source = "long run(long x)\n{\n    unsigned __int128 r;\n    return __builtin_add_overflow(x, 1, &r) + (long)r;\n}\n",
        .reason = "an overflow builtin of a 128-bit integer beside a narrower result or an operand of the other signedness",
    },
    {
        .name = "an overflow builtin of an __int128 into a long",
        .source = "long run(long x)\n{\n    long r;\n    return __builtin_mul_overflow((__int128)x, 3, &r) + r;\n}\n",
        .reason = "an overflow builtin of a 128-bit integer beside a narrower result or an operand of the other signedness",
    },
    {
        .name = "an overflow builtin of an unsigned __int128 into an __int128",
        .source = "long run(long x)\n{\n    __int128 r;\n    return __builtin_sub_overflow((unsigned __int128)x, 1, &r) + (long)r;\n}\n",
        .reason = "an overflow builtin of a 128-bit integer beside a narrower result or an operand of the other signedness",
    },
    {
        .name = "a typed overflow builtin of an __int128, which its prototype converts",
        .source = "long run(long x)\n{\n    int r;\n    return __builtin_sadd_overflow((__int128)x, 1, &r) + r;\n}\n",
        .reason = "a typed overflow builtin's operand that isn't an integer",
    },
    {
        .name = "an overflow builtin of a double (clang's error)",
        .source = "long run(long x)\n{\n    long r;\n    double d = (double)x;\n    return __builtin_add_overflow(d, 1, &r) + r;\n}\n",
        .reason = "an overflow builtin's operand that isn't an integer",
    },
    {
        .name = "fpclassify of a selector that isn't a constant: clang evaluates only the selected one",
        .source = "long run(long x)\n{\n    double d = (double)x;\n    return __builtin_fpclassify((int)x, 1, 2, 3, 4, d);\n}\n",
        .reason = "fpclassify's selectors or isfpclass's mask not integer constant expressions",
    },
    {
        .name = "fpclassify of a constant selector after a side effect, which clang evaluates only where it's selected",
        .source = "long run(long x)\n{\n    double d = (double)x;\n    return __builtin_fpclassify(0, 1, 2, 3, (x += 1, 4), d) + x;\n}\n",
        .reason = "fpclassify's selectors or isfpclass's mask not integer constant expressions",
    },
    {
        .name = "isfpclass of a mask that isn't an integer constant expression (clang's error)",
        .source = "long run(long x)\n{\n    double d = (double)x;\n    return __builtin_isfpclass(d, (0, 3));\n}\n",
        .reason = "fpclassify's selectors or isfpclass's mask not integer constant expressions",
    },
    {
        .name = "an isfpclass whose mask is a variable's value (clang's error)",
        .source = "long run(long x)\n{\n    double d = (double)x;\n    int m = 3;\n    return __builtin_isfpclass(d, m);\n}\n",
        .reason = "fpclassify's selectors or isfpclass's mask not integer constant expressions (clang evaluates the selected one alone)",
    },
    {
        .name = "an isfpclass whose mask is a const local's value, which the path folds (clang's error)",
        .source = "long run(long x)\n{\n    double d = (double)x;\n    const int m = 3;\n    return __builtin_isfpclass(d, m);\n}\n",
        .reason = "fpclassify's selectors or isfpclass's mask not integer constant expressions (clang evaluates the selected one alone)",
    },
    {
        .name = "an isfpclass whose mask is after a comma, which the path folds (clang's error)",
        .source = "long run(long x)\n{\n    double d = (double)x;\n    return __builtin_isfpclass(d, (1, 3));\n}\n",
        .reason = "fpclassify's selectors or isfpclass's mask not integer constant expressions (clang evaluates the selected one alone)",
    },
    {
        .name = "an isfpclass whose mask is past 1023 (clang's error)",
        .source = "long run(long x)\n{\n    double d = (double)x;\n    return __builtin_isfpclass(d, 1024);\n}\n",
        .reason = "fpclassify's selectors or isfpclass's mask not integer constant expressions (clang evaluates the selected one alone)",
    },
    {
        .name = "an isfpclass whose mask is an unsigned char's 200, negative sign-extended from its width (clang's error)",
        .source = "long run(long x)\n{\n    double d = (double)x;\n    return __builtin_isfpclass(d, (unsigned char)200);\n}\n",
        .reason = "fpclassify's selectors or isfpclass's mask not integer constant expressions (clang evaluates the selected one alone)",
    },
    {
        .name = "an isfpclass whose mask is a _Bool's 1, negative sign-extended from its width (clang's error)",
        .source = "long run(long x)\n{\n    double d = (double)x;\n    return __builtin_isfpclass(d, (_Bool)1);\n}\n",
        .reason = "fpclassify's selectors or isfpclass's mask not integer constant expressions (clang evaluates the selected one alone)",
    },
    {
        .name = "sizeof of a builtin function's name, which isn't called (clang's error)",
        .source = "long run(long x)\n{\n    return (long)sizeof(__builtin_align_up) + (long)sizeof(__builtin_clz) + x;\n}\n",
        .reason = "sizeof of a value whose type has no size",
    },
    {
        .name = "_Generic of a builtin function's name, which isn't called (clang's error)",
        .source = "long run(long x)\n{\n    return _Generic(__builtin_clz, int: 1, default: 2) + x;\n}\n",
    },
    {
        .name = "a fence by a double, which clang converts",
        .source = "long run(long x)\n{\n    __atomic_thread_fence(5.0);\n    return x;\n}\n",
        .reason = "a fence whose order isn't an int",
    },
    {
        // (#4196: a discarded volatile object is read all the same; clang copies a record's, which the path doesn't.)
        .name = "a volatile record's value, discarded",
        .source = "struct S\n{\n    int a;\n    int b;\n};\nlong run(long x)\n{\n    volatile struct S* p = (volatile struct S*)x;\n    (void)*p;\n    return 0;\n}\n",
        .reason = "a volatile record's value, discarded",
    },
    // #4122: __builtin_constant_p's operands the path doesn't answer, each where it isn't sure of the full pipeline's.
    {
        // (The path folds it; the full pipeline answers 0, clang 1.)
        .name = "__builtin_constant_p of a string literal's element",
        .source = "long run(long x)\n{\n    return x + __builtin_constant_p(\"abc\"[1]);\n}\n",
        .reason = "__builtin_constant_p of an operand the path can't answer",
    },
    {
        // (Clang's fold stops at the left operand; a pointer it doesn't fold answers 0.)
        .name = "__builtin_constant_p of a null pointer after a comma's left operand that isn't a constant",
        .source = "long run(long x)\n{\n    return x + __builtin_constant_p((x, (char*)0));\n}\n",
        .reason = "__builtin_constant_p of an operand the path can't answer",
    },
    {
        // (The read is an effect: 0. Code that isn't kept doesn't read it.)
        .name = "__builtin_constant_p of a constant after a volatile object's read",
        .source = "static volatile int v;\nlong run(long x)\n{\n    return x + __builtin_constant_p(((void)v, 1));\n}\n",
        .reason = "__builtin_constant_p of an operand the path can't answer",
    },
    {
        .name = "__builtin_constant_p of a volatile object in a _Generic's controlling expression",
        .source = "static volatile int v;\nlong run(long x)\n{\n    return x + __builtin_constant_p(_Generic(v, int: 1, default: 2));\n}\n",
        .reason = "__builtin_constant_p of an operand the path can't answer",
    },
    {
        // (Clang reads its initializer and answers 1; the full pipeline answers 0.)
        .name = "__builtin_constant_p of a const local",
        .source = "long run(long x)\n{\n    const long c = 3;\n    return x + __builtin_constant_p(c);\n}\n",
        .reason = "__builtin_constant_p of an operand the path can't answer",
    },
    {
        .name = "__builtin_constant_p of a const global pointer",
        .source = "static const char* const name = \"tape\";\nlong run(long x)\n{\n    return x + __builtin_constant_p(name);\n}\n",
        .reason = "__builtin_constant_p of an operand the path can't answer",
    },
    {
        // (The full pipeline reads it, through a symbol that may be weak or undefined.)
        .name = "__builtin_constant_p of a global integer",
        .source = "long g;\nlong run(long x)\n{\n    return x + __builtin_constant_p(g);\n}\n",
        .reason = "__builtin_constant_p of an operand the path can't answer",
    },
    // #4252: an argument that reads a local, every operand evaluated (tape_cc_constant_p_runtime), but one clang folds or
    // whose read it may: the path doesn't answer these.
    {
        // (Clang knows a local's address: 1; the full pipeline answers 0.)
        .name = "__builtin_constant_p of a difference of a local's addresses (#4252)",
        .source = "long run(long x)\n{\n    long y = x;\n    return x + __builtin_constant_p(&y - &y);\n}\n",
        .reason = "__builtin_constant_p of an operand the path can't answer",
    },
    {
        // (No name but a typedef's: clang folds the difference, 1; the path doesn't, and the argument reads nothing.)
        .name = "__builtin_constant_p of a difference of integers cast to a typedef's pointer type (#4252)",
        .source = "typedef char* text;\nlong run(long x)\n{\n    return x + __builtin_constant_p((text)8 - (text)0);\n}\n",
        .reason = "__builtin_constant_p of an operand the path can't answer",
    },
    {
        // (Clang reads q's initializer and g's: 1; the full pipeline answers 0.)
        .name = "__builtin_constant_p of a load through a const local pointer (#4252)",
        .source = "static const int g = 5;\nlong run(long x)\n{\n    const int* const q = &g;\n    return x + __builtin_constant_p(*q + 1);\n}\n",
        .reason = "__builtin_constant_p of an operand the path can't answer",
    },
    {
        // (The array's own qualifiers don't say its elements are const: clang reads them, 1.)
        .name = "__builtin_constant_p of a const local array's element (#4252)",
        .source = "long run(long x)\n{\n    const int t[2] = { 1, 2 };\n    return x + __builtin_constant_p(t[1] + 1);\n}\n",
        .reason = "__builtin_constant_p of an operand the path can't answer",
    },
    {
        // (The full pipeline loads it, through a symbol that may be weak or undefined.)
        .name = "__builtin_constant_p of a load through a global pointer (#4252)",
        .source = "int* gp;\nlong run(long x)\n{\n    return x + __builtin_constant_p(*gp);\n}\n",
        .reason = "__builtin_constant_p of an operand the path can't answer",
    },
    {
        .name = "__builtin_constant_p of a static local's arithmetic (#4252)",
        .source = "long run(long x)\n{\n    static long s;\n    s += x;\n    return __builtin_constant_p(s + 1);\n}\n",
        .reason = "__builtin_constant_p of an operand the path can't answer",
    },
    {
        .name = "__builtin_constant_p of a call",
        .source = "static long f(long v)\n{\n    return v;\n}\nlong run(long x)\n{\n    return x + __builtin_constant_p(f(x));\n}\n",
        .reason = "__builtin_constant_p of an operand the path can't answer",
    },
    {
        .name = "__builtin_constant_p of an increment",
        .source = "long run(long x)\n{\n    return __builtin_constant_p(x++) + x;\n}\n",
        .reason = "__builtin_constant_p of an operand the path can't answer",
    },
    {
        .name = "__builtin_constant_p of two arguments",
        .source = "long run(long x)\n{\n    return __builtin_constant_p(x, 1);\n}\n",
        .reason = "__builtin_constant_p of an operand the path can't answer",
    },
    {
        .name = "__builtin_constant_p that isn't called",
        .source = "long run(long x)\n{\n    return x + (__builtin_constant_p == 0);\n}\n",
        .reason = "__builtin_constant_p that isn't called",
    },
    {
        .name = "__builtin_constant_p as a statement, without -w (-Wunused-value)",
        .source = "long run(long x)\n{\n    __builtin_constant_p(x);\n    return x;\n}\n",
        .reason = "a statement's value without an effect",
        .loud = true,
    },
    // #4485: expressions whose pending operands fill the value stack leave instead of writing past it.
    {
        .name = "504 chained assignments to array elements, one operand past the value stack (#4485)",
        .source_path = "tests/tape/operand-overflow/chain-504.c",
        .reason = "an expression with too many operands for the path",
    },
    {
        .name = "518 chained assignments to a global reached through the GOT, each dropped operand's register freed (#4485)",
        .source_path = "tests/tape/operand-overflow/assign-518.c",
        .reason = "an expression with too many operands for the path",
        .pic = true,
    },
    {
        .name = "2,000 chained assignments to a global, past both stacks (#4485)",
        .source_path = "tests/tape/operand-overflow/assign-2000.c",
        .reason = "an expression with too many operands for the path",
    },
    {
        .name = "a sum nested 600 parentheses deep, past the operator stack (#4485)",
        .source_path = "tests/tape/operand-overflow/sum-600.c",
        .reason = "an expression nested too deep for the path",
    },
    {
        .name = "a subscript nested 600 deep, past the value stack (#4485)",
        .source_path = "tests/tape/operand-overflow/index-600.c",
        .reason = "an expression with too many operands for the path",
    },
    {
        .name = "always_inline on an object leaves (#4344)",
        .source_path = "tests/tape/ignored-attributes/object-always-inline.c",
        .reason = "a function's attribute on something that isn't a function",
        .loud = true,
    },
    {
        .name = "const on an object leaves (#4344)",
        .source_path = "tests/tape/ignored-attributes/object-const.c",
        .reason = "a function's attribute on something that isn't a function",
        .loud = true,
    },
    {
        .name = "pure on an object leaves (#4344)",
        .source_path = "tests/tape/ignored-attributes/object-pure.c",
        .reason = "a function's attribute on something that isn't a function",
        .loud = true,
    },
    {
        .name = "malloc on an object leaves (#4344)",
        .source_path = "tests/tape/ignored-attributes/object-malloc.c",
        .reason = "a function's attribute on something that isn't a function",
        .loud = true,
    },
    {
        .name = "cold on an object leaves (#4344)",
        .source_path = "tests/tape/ignored-attributes/object-cold.c",
        .reason = "a function's attribute on something that isn't a function",
        .loud = true,
    },
    {
        .name = "hot on an object leaves (#4344)",
        .source_path = "tests/tape/ignored-attributes/object-hot.c",
        .reason = "a function's attribute on something that isn't a function",
        .loud = true,
    },
    {
        .name = "leaf on an object leaves (#4344)",
        .source_path = "tests/tape/ignored-attributes/object-leaf.c",
        .reason = "a function's attribute on something that isn't a function",
        .loud = true,
    },
    {
        .name = "returns_twice on an object leaves (#4344)",
        .source_path = "tests/tape/ignored-attributes/object-returns-twice.c",
        .reason = "a function's attribute on something that isn't a function",
        .loud = true,
    },
    {
        .name = "no_instrument_function on an object leaves (#4344)",
        .source_path = "tests/tape/ignored-attributes/object-no-instrument-function.c",
        .reason = "a function's attribute on something that isn't a function",
        .loud = true,
    },
    {
        .name = "artificial on an object leaves (#4344)",
        .source_path = "tests/tape/ignored-attributes/object-artificial.c",
        .reason = "a function's attribute on something that isn't a function",
        .loud = true,
    },
    {
        .name = "noinline on an object leaves (#4344)",
        .source_path = "tests/tape/ignored-attributes/object-noinline.c",
        .reason = "a function's attribute on something that isn't a function",
        .loud = true,
    },
    {
        .name = "nothrow on an object leaves (#4344)",
        .source_path = "tests/tape/ignored-attributes/object-nothrow.c",
        .reason = "a function's or a function pointer's attribute on something else",
        .loud = true,
    },
    {
        .name = "noreturn on an object leaves (#4344)",
        .source_path = "tests/tape/ignored-attributes/object-noreturn.c",
        .reason = "a function's or a function pointer's attribute on something else",
        .loud = true,
    },
    {
        .name = "noinline on a typedef leaves (#4344)",
        .source_path = "tests/tape/ignored-attributes/typedef-noinline.c",
        .reason = "a function's attribute on something that isn't a function",
        .loud = true,
    },
    {
        .name = "noreturn on an integer typedef leaves (#4344)",
        .source_path = "tests/tape/ignored-attributes/typedef-noreturn.c",
        .reason = "a function's or a function pointer's attribute on something else",
        .loud = true,
    },
    {
        .name = "nonnull on an object leaves (#4344)",
        .source_path = "tests/tape/ignored-attributes/object-nonnull.c",
        .reason = "a function's attribute on something that isn't a function",
        .loud = true,
    },
    {
        .name = "nonnull on a function without pointer parameters leaves (#4344)",
        .source_path = "tests/tape/ignored-attributes/nonnull-no-pointers.c",
        .reason = "a nonnull attribute on a function without a prototype, or on parameters",
        .loud = true,
    },
    {
        .name = "nonnull(1) on an integer parameter leaves (#4344)",
        .source_path = "tests/tape/ignored-attributes/nonnull-integer-parameter.c",
        .reason = "a nonnull attribute on a function without a prototype, or on parameters",
        .loud = true,
    },
    {
        .name = "malloc on a function returning an integer leaves (#4344)",
        .source_path = "tests/tape/ignored-attributes/malloc-integer-result.c",
        .reason = "a malloc attribute on a function whose result",
        .loud = true,
    },
    {
        .name = "format on an object leaves (#4344)",
        .source_path = "tests/tape/ignored-attributes/object-format.c",
        .reason = "a function's or a function pointer's attribute on something else",
        .loud = true,
    },
    {
        .name = "nonstring on an integer leaves (#4344)",
        .source_path = "tests/tape/ignored-attributes/object-nonstring.c",
        .reason = "a nonstring attribute on something",
        .loud = true,
    },
    {
        .name = "used on an automatic object leaves (#4344)",
        .source_path = "tests/tape/ignored-attributes/local-used.c",
        .reason = "a used attribute on something without static storage",
        .loud = true,
    },
    {
        .name = "a format archetype clang does not know leaves (#4344)",
        .source_path = "tests/tape/ignored-attributes/format-unknown.c",
        .reason = "a format attribute's archetype clang doesn't know",
        .loud = true,
    },
    {
        .name = "_Alignas before a tag declared alone leaves (#4344)",
        .source_path = "tests/tape/ignored-attributes/alignas-tag.c",
        .reason = "an attribute or _Alignas before a tag",
        .loud = true,
    },
    {
        .name = "a deprecated object read leaves (#4344)",
        .source_path = "tests/tape/deprecated/object.c",
        .reason = "a deprecated declaration that isn't a function's",
        .loud = true,
    },
    {
        .name = "a deprecated typedef used leaves (#4344)",
        .source_path = "tests/tape/deprecated/typedef.c",
        .reason = "a deprecated typedef's name (-Wdeprecated-declarations)",
        .loud = true,
    },
    {
        .name = "a deprecated struct used leaves (#4344)",
        .source_path = "tests/tape/deprecated/struct.c",
        .reason = "a deprecated tag",
        .loud = true,
    },
    {
        .name = "a deprecated enum used leaves (#4344)",
        .source_path = "tests/tape/deprecated/enum.c",
        .reason = "a deprecated tag",
        .loud = true,
    },
    {
        .name = "a deprecated function's address in a file-scope initializer leaves (#4344)",
        .source_path = "tests/tape/deprecated/function-address.c",
        .reason = "the address of a deprecated or unavailable function",
        .loud = true,
        .quiet_reason = "the address of a deprecated or unavailable function",
    },
    {
        .name = "a deprecated function's address in a function leaves (#4344)",
        .source_path = "tests/tape/deprecated/function-address-local.c",
        .reason = "the address of a deprecated or unavailable function",
        .loud = true,
        .quiet_reason = "the address of a deprecated or unavailable function",
    },
    {
        .name = "a deprecated function cast to void * leaves (#4344)",
        .source_path = "tests/tape/deprecated/function-cast.c",
        .reason = "the address of a deprecated or unavailable function",
        .loud = true,
        .quiet_reason = "the address of a deprecated or unavailable function",
    },
    {
        .name = "a deprecated member read leaves (#4344)",
        .source_path = "tests/tape/deprecated/member.c",
        .reason = "a deprecated declaration that isn't a function's",
        .loud = true,
    },
    {
        .name = "a deprecated object in sizeof leaves (#4344)",
        .source_path = "tests/tape/deprecated/sizeof.c",
        .reason = "a deprecated declaration that isn't a function's",
        .loud = true,
    },
    {
        .name = "a deprecated parameter read in its function leaves (#4344)",
        .source_path = "tests/tape/deprecated/parameter.c",
        .reason = "a deprecated declaration that isn't a function's",
        .loud = true,
    },
    {
        .name = "a nonnull parameter compared with null leaves (#4344)",
        .source_path = "tests/tape/nonnull/compare.c",
        .reason = "a definition of a function with a nonnull parameter",
        .loud = true,
    },
    {
        .name = "a declaration of an x86 intrinsic's function of another type (conflicting types, #4252)",
        .source = "int _mm_pause(int);\n"
                  "long run(long x)\n"
                  "{\n"
                  "    return x;\n"
                  "}\n",
        .reason = "conflicting types",
        .loud_too = true,
    },
    {
        .name = "an object named as an x86 intrinsic's function (#4252)",
        .source = "int __rdtsc;\n"
                  "long run(long x)\n"
                  "{\n"
                  "    return x + __rdtsc;\n"
                  "}\n",
        .reason = "redefinition as different kind of symbol",
        .loud_too = true,
    },
    {
        .name = "an x86 builtin of one instruction without its argument (#4252)",
        .source = "long run(long x)\n"
                  "{\n"
                  "    return x + __builtin_ia32_lzcnt_u32();\n"
                  "}\n",
        .reason = "an x86 builtin's argument count",
        .loud_too = true,
    },
    {
        .name = "a discarded count of leading zeros (-Wunused-value, #4252)",
        .source = "long run(long x)\n"
                  "{\n"
                  "    __builtin_ia32_lzcnt_u32((unsigned)x);\n"
                  "    return x;\n"
                  "}\n",
        .reason = "-Wunused-value",
        .loud = true,
    },
    {
        .name = "a count of zeros of a constant, which clang folds and warns of (#4252)",
        .source = "unsigned char f(void)\n"
                  "{\n"
                  "    unsigned char c = __builtin_ia32_lzcnt_u64(0) * 8;\n"
                  "    return c;\n"
                  "}\n",
        .reason = "a count of zeros of a constant",
        .loud_too = true,
    },
    {
        // clang's -Wgcc-compat for an attribute GCC knows; on a declaration that isn't a definition, and for clang's own
        // attributes (no_builtin), it says nothing.
        .name = "an attribute GCC knows between a function definition's declarator and its body (#4252)",
        .source = "int f(int x) __attribute__((noinline));\n"
                  "int g(int x) __attribute__((no_builtin(\"memcpy\"), no_sanitize(\"address\")))\n"
                  "{\n"
                  "    return x;\n"
                  "}\n"
                  "int f(int x) __attribute__((__no_builtin__(\"memset\"), noinline))\n"
                  "{\n"
                  "    return x + 1;\n"
                  "}\n",
        .reason = "an attribute GCC knows after a function definition's declarator (-Wgcc-compat)",
        .loud = true,
    },
    {
        // (The attributes are walked back from the body's brace, past a parameter list of parentheses within
        // parentheses: tape_cc_definition_attributes.)
        .name = "an attribute GCC knows after a declarator whose last parameter points to a function (#4252)",
        .source = "long apply(long x, long (*step)(long)) __attribute__((noinline)) __attribute__((no_builtin(\"memcpy\")))\n"
                  "{\n"
                  "    return step(x);\n"
                  "}\n",
        .reason = "an attribute GCC knows after a function definition's declarator (-Wgcc-compat)",
        .loud = true,
    },
    {
        // (A definition's tokens past BUSTER_TAPE_PRETTY_HEADER aren't kept, and its attributes after the declarator
        // aren't read: the unit leaves, though clang says nothing of no_sanitize there.)
        .name = "attributes after a definition's declarator in a header longer than the path keeps (#4252)",
        .source = "#define A4 \"address\", \"address\", \"address\", \"address\"\n"
                  "#define A16 A4, A4, A4, A4\n"
                  "#define A64 A16, A16, A16, A16\n"
                  "long run(long x) __attribute__((no_sanitize(A64, A64, A64, A64)))\n"
                  "{\n"
                  "    return x + 2;\n"
                  "}\n",
        .reason = "attributes after a function definition's declarator whose tokens the path doesn't keep",
        .loud_too = true,
    },
    {
        // (A unit's records of rarer attributes, one a declaration here, stop at BUSTER_TAPE_RARE_MAX: the 4097th
        // leaves rather than write past the table, tape_cc_rare_make.)
        .name = "more declarations with format_arg than the path keeps records of (#4252)",
        .source = "#define F(n) const char* f##n(const char* s) __attribute__((format_arg(1)));\n"
                  "#define F4(n) F(n##0) F(n##1) F(n##2) F(n##3)\n"
                  "#define F16(n) F4(n##0) F4(n##1) F4(n##2) F4(n##3)\n"
                  "#define F64(n) F16(n##0) F16(n##1) F16(n##2) F16(n##3)\n"
                  "#define F256(n) F64(n##0) F64(n##1) F64(n##2) F64(n##3)\n"
                  "#define F1024(n) F256(n##0) F256(n##1) F256(n##2) F256(n##3)\n"
                  "F1024(a) F1024(b) F1024(c) F1024(d) F(e)\n"
                  "long run(long x)\n"
                  "{\n"
                  "    return x + 2;\n"
                  "}\n",
        .reason = "more declarations with format_arg, section, constructor, destructor or no_builtin attributes than the path keeps",
        .loud_too = true,
    },
    {
        // (A block's definition is refused before its attributes are read: tape_cc_definition_refused.)
        .name = "a function defined in a block, with an attribute GCC knows after its declarator (#4252)",
        .source = "long run(long x)\n"
                  "{\n"
                  "    long inner(long y) __attribute__((noinline))\n"
                  "    {\n"
                  "        return y;\n"
                  "    }\n"
                  "    return inner(x);\n"
                  "}\n",
        .reason = "a function defined inside a function, or through a typedef",
        .loud_too = true,
    },
    {
        .name = "a function defined through a typedef, with an attribute GCC knows after its declarator (#4252)",
        .source = "typedef long F(long);\n"
                  "F twice __attribute__((noinline))\n"
                  "{\n"
                  "    return 0;\n"
                  "}\n",
        .reason = "a function defined inside a function, or through a typedef",
        .loud_too = true,
    },
    {
        .name = "a call of _mm_prefetch's function, not its header's macro (#4252)",
        .source = "void _mm_prefetch(const char*, int);\n"
                  "long run(long x)\n"
                  "{\n"
                  "    _mm_prefetch((const char*)&x, 0);\n"
                  "    return x;\n"
                  "}\n",
        .reason = "_mm_prefetch's function",
        .loud_too = true,
    },
    {
        .name = "no_builtin on a declaration that defines nothing (#4252)",
        .source = "__attribute__((no_builtin(\"memset\"))) long run(long x);\n",
        .reason = "a no_builtin attribute on something that isn't a function's definition",
        .loud_too = true,
    },
    {
        .name = "a library function called in a function with no_builtin (#4252)",
        .source = "void exit(int);\n"
                  "__attribute__((no_builtin(\"exit\"))) long run(long x)\n"
                  "{\n"
                  "    if (x == 0)\n"
                  "    {\n"
                  "        exit(1);\n"
                  "    }\n"
                  "    return x;\n"
                  "}\n",
        .reason = "a library function's use in a function with a no_builtin attribute",
        .loud_too = true,
    },
    {
        .name = "a const and a writable object in one named section (section type conflict, #4252)",
        .source = "int writable __attribute__((section(\"tape_mixed\"))) = 1;\n"
                  "const int fixed __attribute__((section(\"tape_mixed\"))) = 2;\n",
        .reason = "a named section used for objects of two kinds",
        .loud_too = true,
    },
    {
        .name = "a const pointer and a writable object in one named section (#4252)",
        .source = "int writable __attribute__((section(\"tape_mixed\"))) = 1;\n"
                  "int* const fixed __attribute__((section(\"tape_mixed\"))) = 0;\n",
        .reason = "a named section used for objects of two kinds",
        .loud_too = true,
    },
    {
        .name = "a section on a local without static storage (#4252)",
        .source = "long run(long x)\n"
                  "{\n"
                  "    long y __attribute__((section(\"tape_local\"))) = x;\n"
                  "    return y;\n"
                  "}\n",
        .reason = "on something without static storage",
        .loud_too = true,
    },
    {
        .name = "a constructor's priority past 65535 (#4252)",
        .source = "void early(void) __attribute__((constructor(70000)));\n"
                  "void early(void)\n"
                  "{\n"
                  "}\n",
        .reason = "priority outside 0 to 65535",
        .loud_too = true,
    },
    {
        .name = "two sections on one declaration (#4252)",
        .source = "int both __attribute__((section(\"tape_one\"), section(\"tape_two\")));\n",
        .reason = "two section attributes on one declaration",
        .loud_too = true,
    },
    {
        .name = "a 128-bit division by a constant zero (#4252)",
        .source = "long run(long x)\n"
                  "{\n"
                  "    __int128 a = x;\n"
                  "    return (long)(a / 0);\n"
                  "}\n",
        .reason = "a division or a remainder by a constant zero",
        .loud_too = true,
        .loud = true,
    },
    {
        .name = "a function aligned past a page (#4252)",
        .source = "__attribute__((aligned(8192))) long run(long x)\n"
                  "{\n"
                  "    return x;\n"
                  "}\n",
        .reason = "an alignment the path doesn't make",
        .loud_too = true,
    },
};

// A file's bytes and a trailing NUL in fresh memory (the caller frees), NULL when it can't be read. The size excludes
// the NUL, so the same reader serves ELF objects and runtime source fixtures.
static uint8_t* tape_test_read(const char* path, uint64_t* size)
{
    uint8_t* bytes = NULL;
    const int fd = open(path, O_RDONLY | O_CLOEXEC);
    struct stat status;
    if (fd >= 0 && fstat(fd, &status) == 0 && status.st_size > 0 && (uint64_t)status.st_size < SIZE_MAX)
    {
        bytes = (uint8_t*)malloc((size_t)status.st_size + 1u);
        uint64_t done = 0;
        bool reading = bytes != NULL;
        while (reading && done < (uint64_t)status.st_size)
        {
            const ssize_t got = read(fd, bytes + done, (size_t)((uint64_t)status.st_size - done));
            reading = got > 0;
            done += reading ? (uint64_t)got : 0;
        }
        if (bytes != NULL && done != (uint64_t)status.st_size)
        {
            free(bytes);
            bytes = NULL;
        }
        if (bytes != NULL)
        {
            bytes[done] = 0;
        }
        *size = done;
    }
    if (fd >= 0)
    {
        (void)close(fd);
    }
    return bytes;
}

static const char* tape_test_case_source(const TapeTestCase* test, uint8_t** owned)
{
    uint64_t size = 0;
    *owned = test->source_path != NULL ? tape_test_read(test->source_path, &size) : NULL;
    const char* const source = test->source_path != NULL ? (const char*)*owned : test->source;
    if (source == NULL)
    {
        fprintf(stderr, "test-tape: %s: source fixture could not be read\n", test->name);
    }
    return source;
}

static bool tape_test_write(const char* path, const char* text, uint64_t length)
{
    bool ok = false;
    const int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (fd >= 0)
    {
        ok = write(fd, text, length) == (ssize_t)length;
        ok = close(fd) == 0 && ok;
    }
    return ok;
}

// An object loaded to run: its allocated sections in one mapping, code first.
typedef struct TapeTestProgram TapeTestProgram;
struct TapeTestProgram
{
    uint8_t* base;
    uint64_t size;
    int64_t (*run)(int64_t);
    uint64_t address[64];      // where each of the object's sections is, from base (the ones that are loaded)
    uint32_t* cpu_model;       // __cpu_model's four words, then __cpu_features2's three, which the loader places itself
};

#define BUSTER_TAPE_TEST_SECTIONS 64u
_Static_assert(sizeof(((TapeTestProgram*)0)->address) / sizeof(uint64_t) == BUSTER_TAPE_TEST_SECTIONS, "a place for each section");

// Where an undefined `symbol` is in the loader's own place past the sections, `model` from base: libgcc's CPU model,
// __cpu_model and __cpu_features2, which __builtin_cpu_supports reads (#4252) and the test sets; UINT64_MAX for any other.
static uint64_t tape_test_model_place(const uint8_t* object, const Elf64_Shdr* strings, const Elf64_Sym* symbol, uint64_t model)
{
    const uint64_t left = symbol->st_name < strings->sh_size ? strings->sh_size - symbol->st_name : 0u;
    const uint8_t* const name = object + strings->sh_offset + symbol->st_name;
    return left >= 12u && memcmp(name, "__cpu_model", 12) == 0 ? model : left >= 16u && memcmp(name, "__cpu_features2", 16) == 0 ? model + 16u : UINT64_MAX;
}

// The object's allocated sections laid out (those with code, then the others from the next page), its relocations
// applied and the code's pages made executable. `why` names what the loader doesn't take. An undefined
// symbol is the CPU model's, in a place of its own past the sections (tape_test_model_place), or one the loader refuses.
static bool tape_test_load(const uint8_t* object, uint64_t size, TapeTestProgram* program, const char** why)
{
    memset(program, 0, sizeof(*program));
    *why = NULL;
    Elf64_Ehdr header;
    bool ok = size >= sizeof(header);
    if (ok)
    {
        memcpy(&header, object, sizeof(header));
        ok = memcmp(header.e_ident, ELFMAG, SELFMAG) == 0 && header.e_type == ET_REL && header.e_machine == EM_X86_64 && header.e_shentsize == sizeof(Elf64_Shdr) && header.e_shnum != 0 &&
             header.e_shnum <= BUSTER_TAPE_TEST_SECTIONS && header.e_shoff <= size && (uint64_t)header.e_shnum * sizeof(Elf64_Shdr) <= size - header.e_shoff;
    }
    Elf64_Shdr sections[BUSTER_TAPE_TEST_SECTIONS];
    uint64_t address[BUSTER_TAPE_TEST_SECTIONS];
    memset(address, 0, sizeof(address));
    uint64_t code_end = 0;
    uint64_t total = 0;
    uint64_t stack_check_fail = 0;
    uint32_t symtab = 0;
    if (ok)
    {
        memcpy(sections, object + header.e_shoff, (size_t)header.e_shnum * sizeof(Elf64_Shdr));
        // Two rounds: the sections with code, then (from a page's start) the others that are allocated.
        for (uint32_t round = 0; round < 2 && ok; round += 1)
        {
            for (uint32_t i = 1; i < header.e_shnum && ok; i += 1)
            {
                const Elf64_Shdr* const section = &sections[i];
                const bool file_backed = section->sh_type != SHT_NOBITS;
                ok = !file_backed || (section->sh_offset <= size && section->sh_size <= size - section->sh_offset);
                const bool allocated = (section->sh_flags & SHF_ALLOC) != 0;
                const bool code = (section->sh_flags & SHF_EXECINSTR) != 0;
                if (ok && allocated && code == (round == 0))
                {
                    const uint64_t align = section->sh_addralign != 0 ? section->sh_addralign : 1;
                    ok = (align & (align - 1u)) == 0 && align <= 4096u && section->sh_size < (UINT64_C(1) << 30);
                    total = (total + align - 1u) & ~(align - 1u);
                    address[i] = total;
                    total += section->sh_size;
                }
                if (section->sh_type == SHT_SYMTAB)
                {
                    symtab = i;
                }
            }
            if (round == 0)
            {
                // After the code, __stack_chk_fail's stand-in (#4251): ud2, for a call that a run never makes.
                stack_check_fail = total;
                total += 16u;
            }
            total = (total + 4095u) & ~UINT64_C(4095);
            code_end = round == 0 ? total : code_end;
        }
        ok = ok && symtab != 0 && sections[symtab].sh_entsize == sizeof(Elf64_Sym) && sections[symtab].sh_link < header.e_shnum && total != 0;
    }
    // The common symbols (-fcommon, #4251), placed after the others as a link places them: at their alignment (their
    // value), each its own zeros.
    const uint64_t symbol_total = ok ? sections[symtab].sh_size / sizeof(Elf64_Sym) : 0;
    uint64_t* const common = ok ? calloc(symbol_total + 1u, sizeof(uint64_t)) : NULL;
    ok = ok && common != NULL && sections[symtab].sh_offset <= size && sections[symtab].sh_size <= size - sections[symtab].sh_offset;
    for (uint64_t k = 1; ok && k < symbol_total; k += 1)
    {
        Elf64_Sym symbol;
        memcpy(&symbol, object + sections[symtab].sh_offset + k * sizeof(Elf64_Sym), sizeof(symbol));
        if (symbol.st_shndx == SHN_COMMON)
        {
            const uint64_t align = symbol.st_value != 0 ? symbol.st_value : 1u;
            ok = (align & (align - 1u)) == 0 && align <= 4096u && symbol.st_size < (UINT64_C(1) << 30);
            total = (total + align - 1u) & ~(align - 1u);
            common[k] = total;
            total += symbol.st_size;
        }
    }
    // The CPU model's words (#4252), zero until the test sets them.
    total = (total + 63u) & ~UINT64_C(63);
    const uint64_t model = total;
    total += 64u;
    if (!ok)
    {
        *why = "the object is not a relocatable ELF file the loader reads";
    }
    uint8_t* base = NULL;
    if (ok)
    {
        void* const mapping = mmap(NULL, total, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        ok = mapping != MAP_FAILED;
        base = ok ? (uint8_t*)mapping : NULL;
        *why = ok ? NULL : "no memory for the program";
    }
    if (ok)
    {
        program->base = base;
        program->size = total;
        program->cpu_model = (uint32_t*)(void*)(base + model);
        memcpy(program->address, address, sizeof(address));
        for (uint32_t i = 1; i < header.e_shnum; i += 1)
        {
            if ((sections[i].sh_flags & SHF_ALLOC) != 0 && sections[i].sh_type != SHT_NOBITS)
            {
                memcpy(base + address[i], object + sections[i].sh_offset, sections[i].sh_size);
            }
        }
        base[stack_check_fail] = 0x0f;
        base[stack_check_fail + 1u] = 0x0b;
        const Elf64_Shdr* const symbols = &sections[symtab];
        const uint64_t symbol_count = symbols->sh_size / sizeof(Elf64_Sym);
        const Elf64_Shdr* const strings = &sections[symbols->sh_link];
        for (uint32_t i = 1; i < header.e_shnum && ok; i += 1)
        {
            const Elf64_Shdr* const section = &sections[i];
            const bool applies = section->sh_type == SHT_RELA && section->sh_info < header.e_shnum && (sections[section->sh_info].sh_flags & SHF_ALLOC) != 0;
            const uint64_t count = applies ? section->sh_size / sizeof(Elf64_Rela) : 0;
            for (uint64_t r = 0; r < count && ok; r += 1)
            {
                Elf64_Rela rela;
                memcpy(&rela, object + section->sh_offset + r * sizeof(Elf64_Rela), sizeof(rela));
                const uint64_t symbol_index = ELF64_R_SYM(rela.r_info);
                Elf64_Sym symbol;
                memset(&symbol, 0, sizeof(symbol));
                uint64_t external = UINT64_MAX;
                ok = symbol_index < symbol_count && rela.r_offset <= sections[section->sh_info].sh_size && sections[section->sh_info].sh_size - rela.r_offset >= 4u;
                bool stack_check = false;
                if (ok)
                {
                    memcpy(&symbol, object + symbols->sh_offset + symbol_index * sizeof(Elf64_Sym), sizeof(symbol));
                    stack_check = symbol.st_shndx == SHN_UNDEF && symbol.st_name < strings->sh_size && strings->sh_size - symbol.st_name >= 17u &&
                                  memcmp(object + strings->sh_offset + symbol.st_name, "__stack_chk_fail", 17) == 0;
                    external = symbol.st_shndx == SHN_UNDEF && !stack_check ? tape_test_model_place(object, strings, &symbol, model) : UINT64_MAX;
                    ok = stack_check || external != UINT64_MAX || symbol.st_shndx == SHN_COMMON ||
                         (symbol.st_shndx != SHN_UNDEF && symbol.st_shndx < header.e_shnum && (sections[symbol.st_shndx].sh_flags & SHF_ALLOC) != 0);
                }
                if (!ok)
                {
                    *why = "a relocation against a symbol the unit doesn't define";
                }
                else
                {
                    const uint64_t place_of = stack_check ? stack_check_fail :
                                              external != UINT64_MAX ? external :
                                              symbol.st_shndx == SHN_COMMON ? common[symbol_index] : address[symbol.st_shndx] + symbol.st_value;
                    const uint64_t target = (uint64_t)(uintptr_t)base + place_of + (uint64_t)rela.r_addend;
                    uint8_t* const place = base + address[section->sh_info] + rela.r_offset;
                    const uint64_t relative = target - (uint64_t)(uintptr_t)place;
                    switch (ELF64_R_TYPE(rela.r_info))
                    {
                        case R_X86_64_64:
                        {
                            ok = sections[section->sh_info].sh_size - rela.r_offset >= 8u;
                            if (ok)
                            {
                                memcpy(place, &target, 8);
                            }
                            break;
                        }
                        case R_X86_64_PC32:
                        case R_X86_64_PLT32:
                        {
                            const int32_t field = (int32_t)(uint32_t)relative;
                            ok = (uint64_t)(int64_t)field == relative;
                            memcpy(place, &field, 4);
                            break;
                        }
                        case R_X86_64_REX_GOTPCRELX:
                        {
                            // A load of the symbol's address from its GOT slot, relaxed as a link relaxes it: the
                            // address itself (mov becomes lea), the symbol being the program's (#4251's globals).
                            const int32_t field = (int32_t)(uint32_t)relative;
                            ok = rela.r_offset >= 2u && place[-2] == 0x8b && (uint64_t)(int64_t)field == relative;
                            if (ok)
                            {
                                place[-2] = 0x8d;
                                memcpy(place, &field, 4);
                            }
                            break;
                        }
                        default:
                        {
                            ok = false;
                            break;
                        }
                    }
                    if (!ok)
                    {
                        *why = "a relocation the loader doesn't apply";
                    }
                }
            }
        }
        // The entry: the global function `run`.
        uint64_t entry = UINT64_MAX;
        for (uint64_t k = 1; k < symbol_count && ok; k += 1)
        {
            Elf64_Sym symbol;
            memcpy(&symbol, object + symbols->sh_offset + k * sizeof(Elf64_Sym), sizeof(symbol));
            const bool named = symbol.st_name < strings->sh_size && strings->sh_size - symbol.st_name >= 4u && memcmp(object + strings->sh_offset + symbol.st_name, "run", 4) == 0;
            if (named && symbol.st_shndx != SHN_UNDEF && symbol.st_shndx < header.e_shnum && (sections[symbol.st_shndx].sh_flags & SHF_EXECINSTR) != 0)
            {
                entry = address[symbol.st_shndx] + symbol.st_value;
            }
        }
        if (ok && entry == UINT64_MAX)
        {
            ok = false;
            *why = "the object defines no function `run`";
        }
        if (ok && code_end != 0 && mprotect(base, code_end, PROT_READ | PROT_EXEC) != 0)
        {
            ok = false;
            *why = "the code's pages could not be made executable";
        }
        if (ok)
        {
            // (A function's address from an object's: the conversion the platform's dynamic loader makes too.)
            void* const entry_address = base + entry;
            memcpy(&program->run, &entry_address, sizeof(entry_address));
        }
    }
    free(common);
    return ok;
}

static void tape_test_unload(TapeTestProgram* program)
{
    if (program->base != NULL)
    {
        (void)munmap(program->base, program->size);
    }
    memset(program, 0, sizeof(*program));
}

// The entry of `name`, a symbol of `type`, in the object's symbol table: false where it has none.
static bool tape_test_typed_symbol(const uint8_t* object, uint64_t size, const char* name, uint32_t type, Elf64_Sym* found)
{
    bool result = false;
    Elf64_Ehdr header;
    const uint64_t name_bytes = strlen(name) + 1u;
    if (size >= sizeof(header))
    {
        memcpy(&header, object, sizeof(header));
        const bool readable = header.e_shentsize == sizeof(Elf64_Shdr) && header.e_shoff <= size && (size - header.e_shoff) / sizeof(Elf64_Shdr) >= header.e_shnum;
        for (uint32_t i = 0; i < header.e_shnum && readable; i += 1)
        {
            Elf64_Shdr symbols;
            memcpy(&symbols, object + header.e_shoff + i * sizeof(Elf64_Shdr), sizeof(symbols));
            if (symbols.sh_type == SHT_SYMTAB && symbols.sh_link < header.e_shnum && symbols.sh_offset <= size && size - symbols.sh_offset >= symbols.sh_size)
            {
                Elf64_Shdr strings;
                memcpy(&strings, object + header.e_shoff + symbols.sh_link * sizeof(Elf64_Shdr), sizeof(strings));
                const bool named = strings.sh_offset <= size && size - strings.sh_offset >= strings.sh_size;
                for (uint64_t k = 0; k < symbols.sh_size / sizeof(Elf64_Sym) && named; k += 1)
                {
                    Elf64_Sym symbol;
                    memcpy(&symbol, object + symbols.sh_offset + k * sizeof(Elf64_Sym), sizeof(symbol));
                    const bool fits = symbol.st_name < strings.sh_size && strings.sh_size - symbol.st_name >= name_bytes;
                    if (ELF64_ST_TYPE(symbol.st_info) == type && fits && memcmp(object + strings.sh_offset + symbol.st_name, name, (size_t)name_bytes) == 0)
                    {
                        *found = symbol;
                        result = true;
                    }
                }
            }
        }
    }
    return result;
}

// How many entries of the object's symbol table are named `name`, of any type, defined or not; `found` is the last.
static uint32_t tape_test_named_symbols(const uint8_t* object, uint64_t size, const char* name, Elf64_Sym* found)
{
    uint32_t count = 0;
    Elf64_Ehdr header;
    const uint64_t name_bytes = strlen(name) + 1u;
    if (size >= sizeof(header))
    {
        memcpy(&header, object, sizeof(header));
        const bool readable = header.e_shentsize == sizeof(Elf64_Shdr) && header.e_shoff <= size && (size - header.e_shoff) / sizeof(Elf64_Shdr) >= header.e_shnum;
        for (uint32_t i = 0; i < header.e_shnum && readable; i += 1)
        {
            Elf64_Shdr symbols;
            memcpy(&symbols, object + header.e_shoff + i * sizeof(Elf64_Shdr), sizeof(symbols));
            if (symbols.sh_type == SHT_SYMTAB && symbols.sh_link < header.e_shnum && symbols.sh_offset <= size && size - symbols.sh_offset >= symbols.sh_size)
            {
                Elf64_Shdr strings;
                memcpy(&strings, object + header.e_shoff + symbols.sh_link * sizeof(Elf64_Shdr), sizeof(strings));
                const bool named = strings.sh_offset <= size && size - strings.sh_offset >= strings.sh_size;
                for (uint64_t k = 0; k < symbols.sh_size / sizeof(Elf64_Sym) && named; k += 1)
                {
                    Elf64_Sym symbol;
                    memcpy(&symbol, object + symbols.sh_offset + k * sizeof(Elf64_Sym), sizeof(symbol));
                    const bool fits = symbol.st_name < strings.sh_size && strings.sh_size - symbol.st_name >= name_bytes;
                    if (fits && memcmp(object + strings.sh_offset + symbol.st_name, name, (size_t)name_bytes) == 0)
                    {
                        *found = symbol;
                        count += 1;
                    }
                }
            }
        }
    }
    return count;
}

// The function `name`'s entry in the object's symbol table: false where it has none.
static bool tape_test_function_symbol(const uint8_t* object, uint64_t size, const char* name, Elf64_Sym* found)
{
    return tape_test_typed_symbol(object, size, name, STT_FUNC, found);
}

// The size the object's symbol table gives the function `name`, or 0 where it has none.
static uint64_t tape_test_function_size(const uint8_t* object, uint64_t size, const char* name)
{
    Elf64_Sym symbol;
    return tape_test_function_symbol(object, size, name, &symbol) ? symbol.st_size : 0;
}

typedef struct TapeTestPaths TapeTestPaths;
struct TapeTestPaths
{
    char source[512];
    char object[512];
};

// Whether the compiles replace trigraphs (-std=c99's way): a unit that has one is left then.
static bool tape_test_trigraphs;

// Whether the compiles are -w's, as they are but for a refusal that says otherwise (TapeTestRefusal.loud).
static bool tape_test_quiet = true;

// Whether the compiles make position-independent code, as a refusal may ask (TapeTestRefusal.pic).
static bool tape_test_pic;
// -fPIC's own (CTapeRequest.library, #4702): with tape_test_pic, a library's code (thread-locals by general-dynamic).
static bool tape_test_library;

// Whether the compiles are C23's, as a refusal may ask (TapeTestRefusal.c23).
static bool tape_test_c23;

// Whether the compiles take no huge pages, as a busy host's do (CTapeRequest.avoid_huge_pages).
static bool tape_test_avoid_huge_pages;

// Whether the compiles put the front on a thread of its own (CTapeRequest.tape_pipe, c_tape_pipe.c), the ways such
// a compile's generator took its windows and the threads it started (all zero where the compile ran on one thread: a
// host of one CPU), those of every such compile together, and how many such compiles there were.
static bool tape_test_pipe;
static uint32_t tape_test_pipe_ways[BUSTER_TAPE_PIPE_WAYS];
// Whether such a compile starts the front's thread before the unit's first window (CTapeRequest.tape_pipe_thread),
// as a unit of one window otherwise never does.
static bool tape_test_pipe_thread;
static uint64_t tape_test_pipe_total[BUSTER_TAPE_PIPE_WAYS];
static uint64_t tape_test_pipe_compiles;
// The -Wall variant's (#4250, c_tape_w.c): compiles by it, where tape_test_compile asks, and how many it wrote; with
// -Wextra's families too (CTapeRequest.wall_families: every family, -Wall's alone otherwise) where tape_test_wall_extra
// says, and how many of those it wrote.
static bool tape_test_wall_variant;
static bool tape_test_wall_extra;
static uint64_t tape_test_wall_compiles;
static uint64_t tape_test_wall_written;
static uint64_t tape_test_wall_extra_compiles;
static uint64_t tape_test_wall_extra_written;

// The directories the compiles search, each for quoted and angled names alike: none, but for the search's own tests,
// and which of them are system directories (NULL: none).
static const char* const* tape_test_directories;
static uint32_t tape_test_directory_count;
static const uint8_t* tape_test_directory_system;
// The -include files the compiles name (none, but for the forced include's own test).
static const char* const* tape_test_forced_includes;
static uint32_t tape_test_forced_count;

// One compile of the source file by the path: no predefined macros, no search directories but a test's, no PIC but a
// refusal's that asks.
static int tape_test_compile(const TapeTestPaths* paths, uint32_t window_tokens, uint32_t segment_tokens, const char** bail)
{
    const CTapeRequest request = {
        .input_path = paths->source,
        .output_path = paths->object,
        .includes = tape_test_forced_includes,
        .include_count = tape_test_forced_count,
        .directories = tape_test_directories,
        .directory_count = tape_test_directory_count,
        .directory_system = tape_test_directory_system,
        .predefines_text = "",
        .predefines_length = 0,
        .pic = tape_test_pic,
        .library = tape_test_pic && tape_test_library,
        .c23 = tape_test_c23,
        .unwind_tables = true,
        .quiet = tape_test_quiet,
        .release = true,
        .raw_strings = 1,
        .trigraphs = tape_test_trigraphs,
        .avoid_huge_pages = tape_test_avoid_huge_pages,
        .tape_pipe = tape_test_pipe,
        .tape_pipe_thread = tape_test_pipe_thread,
        .wall_families = (BUSTER_C_TAPE_WALL_SIGN_COMPARE << 1) - 1u - (tape_test_wall_extra ? 0u : BUSTER_C_TAPE_WALL_UNUSED_PARAMETER |
                                                                     BUSTER_C_TAPE_WALL_UNUSED_BUT_SET_PARAMETER | BUSTER_C_TAPE_WALL_SIGN_COMPARE),
        .out_bail_reason = bail,
        .out_pipe_windows = tape_test_pipe_ways,
        .assemble = c_tape_assemble,
    };
    *bail = NULL;
    (void)unlink(paths->object);
    memset(tape_test_pipe_ways, 0, sizeof(tape_test_pipe_ways));
    const int status = tape_test_wall_variant ? c_tape_compile_w(&request, window_tokens, segment_tokens) : c_tape_compile(&request, window_tokens, segment_tokens);
    for (uint32_t way = 0; way < BUSTER_TAPE_PIPE_WAYS; way += 1)
    {
        tape_test_pipe_total[way] += tape_test_pipe_ways[way];
    }
    tape_test_pipe_compiles += tape_test_pipe;
    return status;
}

// The window sizes every case is compiled at beside the path's own: {new tokens a refill, raw tokens a segment},
// and the way each of those compiles takes its huge pages (the first two whatever the system's mode: a span that
// asks, a span mapped afresh that asks for nothing). The last is compiled as a small unit too, whatever its main file
// (front_small_unit): its tables start small and grow.
static const uint32_t tape_test_windows[][2] = {
    { 1, 1 },
    { 7, 3 },
    { 64, 5 },
};

static const uint8_t tape_test_huge_ways[] = { BUSTER_TAPE_HUGE_ASK, BUSTER_TAPE_HUGE_PLAIN, BUSTER_TAPE_HUGE_NONE };

_Static_assert(sizeof(tape_test_huge_ways) == sizeof(tape_test_windows) / sizeof(tape_test_windows[0]), "a way for each window size");

// The source compiled with the front on a thread of its own, at the given window sizes, twice: as asked, where a
// unit that ends in its first window starts no thread, and with the thread forced (tape_test_pipe_thread), which
// then fills every window: whether both objects are the given bytes, with a message printed where one isn't.
static bool tape_test_piped(const TapeTestPaths* paths, const char* name, uint32_t window_tokens, uint32_t segment_tokens, const uint8_t* object, uint64_t size)
{
    bool same = true;
    for (uint32_t forced = 0; forced < 2 && same; forced += 1)
    {
        const char* bail = NULL;
        uint64_t other_size = 0;
        tape_test_pipe = true;
        tape_test_pipe_thread = forced != 0;
        const int status = tape_test_compile(paths, window_tokens, segment_tokens, &bail);
        tape_test_pipe_thread = false;
        tape_test_pipe = false;
        uint8_t* const other = status == 0 ? tape_test_read(paths->object, &other_size) : NULL;
        same = other != NULL && other_size == size && memcmp(other, object, (size_t)size) == 0;
        if (!same)
        {
            fprintf(stderr, "test-tape: %s: with the front on a thread of its own%s, windows of %u tokens and segments of %u, the path answered %d (%s) and its object differs\n", name,
                    forced != 0 ? " (forced)" : "", window_tokens, segment_tokens, status, bail != NULL ? bail : "no reason");
        }
        free(other);
    }
    return same;
}

// The -Wall variant (#4250) at the path's window sizes and the tests': where it writes the source (it leaves one for a
// warning -Wall turns on), its object is the plain unit's, byte for byte; its checks only ever leave. Every other window
// size runs -Wextra's checks too (CTapeRequest.wall_families), whose written objects are the plain ones as well.
static bool tape_test_wall(const TapeTestPaths* paths, const char* name, const uint8_t* object, uint64_t size)
{
    bool same = true;
    const uint32_t count = (uint32_t)(sizeof(tape_test_windows) / sizeof(tape_test_windows[0]));
    for (uint32_t w = 0; w <= count && same; w += 1)
    {
        const char* bail = NULL;
        uint64_t other_size = 0;
        const bool extra = (w & 1u) != 0;
        tape_test_wall_variant = true;
        tape_test_wall_extra = extra;
        const int status = tape_test_compile(paths, w == 0 ? 0u : tape_test_windows[w - 1u][0], w == 0 ? 0u : tape_test_windows[w - 1u][1], &bail);
        tape_test_wall_variant = false;
        tape_test_wall_compiles += 1;
        tape_test_wall_extra_compiles += extra;
        tape_test_wall_extra_written += extra && status == 0;
        tape_test_wall_extra = false;
        uint8_t* const other = status == 0 ? tape_test_read(paths->object, &other_size) : NULL;
        same = status == 1 || (other != NULL && other_size == size && memcmp(other, object, (size_t)size) == 0);
        tape_test_wall_written += status == 0;
        if (!same)
        {
            fprintf(stderr, "test-tape: %s: the -Wall variant%s, with windows of %u tokens, answered %d (%s) and its object differs from the plain unit's\n", name,
                    extra ? " with -Wextra's checks" : "", w == 0 ? 0u : tape_test_windows[w - 1u][0], status, bail != NULL ? bail : "no reason");
        }
        free(other);
    }
    return same;
}

// A source compiled at each window size, on one thread and with the front on a thread of its own, and by the -Wall
// variant: every object the same bytes as the first's, which is returned (the caller frees it), or NULL with a message
// printed.
static uint8_t* tape_test_objects(const TapeTestPaths* paths, const char* name, uint64_t* size)
{
    const char* bail = NULL;
    uint8_t* object = NULL;
    const int status = tape_test_compile(paths, 0, 0, &bail);
    if (status != 0)
    {
        fprintf(stderr, "test-tape: %s: the path answered %d (%s)\n", name, status, bail != NULL ? bail : "no reason");
    }
    else
    {
        object = tape_test_read(paths->object, size);
        if (object == NULL)
        {
            fprintf(stderr, "test-tape: %s: no object was written\n", name);
        }
    }
    if (object != NULL && (!tape_test_piped(paths, name, 0, 0, object, *size) || !tape_test_wall(paths, name, object, *size)))
    {
        free(object);
        object = NULL;
    }
    for (uint32_t w = 0; w < sizeof(tape_test_windows) / sizeof(tape_test_windows[0]) && object != NULL; w += 1)
    {
        uint64_t other_size = 0;
        tape_huge_way_forced = tape_test_huge_ways[w];
        tape_front_small_forced = w + 1u == sizeof(tape_test_windows) / sizeof(tape_test_windows[0]);
        const int other_status = tape_test_compile(paths, tape_test_windows[w][0], tape_test_windows[w][1], &bail);
        uint8_t* const other = other_status == 0 ? tape_test_read(paths->object, &other_size) : NULL;
        bool same = other != NULL && other_size == *size && memcmp(other, object, (size_t)other_size) == 0;
        if (!same)
        {
            fprintf(stderr, "test-tape: %s: with windows of %u tokens and segments of %u the path answered %d (%s) and its object differs\n", name, tape_test_windows[w][0],
                    tape_test_windows[w][1], other_status, bail != NULL ? bail : "no reason");
        }
        // (The piped compile with the same pages and the same front, a small unit's among them.)
        same = same && tape_test_piped(paths, name, tape_test_windows[w][0], tape_test_windows[w][1], object, *size);
        tape_huge_way_forced = BUSTER_TAPE_HUGE_NONE;
        tape_front_small_forced = false;
        if (!same)
        {
            free(object);
            object = NULL;
        }
        free(other);
    }
    return object;
}

// The object loaded and `run` called with the argument. (The path's code has no signature before its entry for the
// function sanitizer to read.)
static __attribute__((no_sanitize("function"))) bool tape_test_call(const uint8_t* object, uint64_t size, const char* name, int64_t argument, int64_t expected)
{
    TapeTestProgram program;
    const char* why = NULL;
    bool ok = tape_test_load(object, size, &program, &why);
    if (!ok)
    {
        fprintf(stderr, "test-tape: %s: %s\n", name, why != NULL ? why : "the object could not be loaded");
    }
    else
    {
        int64_t result = program.run(argument);
        BUSTER_TAPE_TEST_UNPOISON(&result, sizeof(result));
        ok = result == expected;
        if (!ok)
        {
            fprintf(stderr, "test-tape: %s: run(%lld) is %lld, expected %lld\n", name, (long long)argument, (long long)result, (long long)expected);
        }
    }
    tape_test_unload(&program);
    return ok;
}

// Read the full low 32 bits of each argument register, as an optimized Clang callee may do.
static __attribute__((naked, noinline)) long tape_test_narrow_callee(signed char a __attribute__((unused)), unsigned char b __attribute__((unused)), short c __attribute__((unused)), unsigned short d __attribute__((unused)), ...)
{
    __asm__("xor %eax, %eax\n"
            "cmp $-127, %edi\n"
            "jne 1f\n"
            "cmp $129, %esi\n"
            "jne 1f\n"
            "cmp $-32514, %edx\n"
            "jne 1f\n"
            "cmp $65282, %ecx\n"
            "sete %al\n"
            "1: ret\n");
}

static bool tape_test_narrow_call(const TapeTestPaths* paths)
{
    static const char name[] = "narrow call arguments extended to 32 bits";
    static const char source[] = "typedef long (*Check)(signed char, unsigned char, short, unsigned short, ...);\n"
                                 "long run(long address)\n"
                                 "{\n"
                                 "    Check check = (Check)address;\n"
                                 "    int a = 0x12348781;\n"
                                 "    unsigned b = 0xdeadbe81U;\n"
                                 "    long c = 0x7777abcd000080feL;\n"
                                 "    unsigned long d = 0x7777abcdef01ff02UL;\n"
                                 "    long local = check(a, b, c, d);\n"
                                 "    return local + 2 * check(a + 256, b + 256, c + 65536, d + 65536, 1.0);\n"
                                 "}\n";
    uint64_t size = 0;
    uint8_t* const object = tape_test_write(paths->source, source, sizeof(source) - 1u) ? tape_test_objects(paths, name, &size) : NULL;
    const bool ok = object != NULL && tape_test_call(object, size, name, (int64_t)(uintptr_t)tape_test_narrow_callee, 3);
    free(object);
    return ok;
}

// The floating-point environment for the pragmas' program (#4248): 0 clears the exception flags and rounds to nearest, 1
// gives the flags (MXCSR's low six bits and the x87 status word's), 2 rounds upward and 3 downward, both units alike.
static long tape_test_fp_environment(long operation)
{
    uint32_t mxcsr = __builtin_ia32_stmxcsr();
    uint16_t status = 0;
    uint16_t control = 0;
    __asm__ volatile("fnstsw %0" : "=m"(status));
    __asm__ volatile("fnstcw %0" : "=m"(control));
    long result = 0;
    if (operation == 1)
    {
        result = (long)((mxcsr | status) & 0x3fu);
    }
    else
    {
        const uint32_t mode = operation == 2 ? 2u : (operation == 3 ? 1u : 0u);
        if (operation == 0)
        {
            __asm__ volatile("fnclex");
            mxcsr &= ~0x3fu;
        }
        mxcsr = (mxcsr & ~0x6000u) | (mode << 13);
        control = (uint16_t)((control & ~0x0c00u) | (mode << 10));
        __builtin_ia32_ldmxcsr(mxcsr);
        __asm__ volatile("fldcw %0" : : "m"(control));
    }
    return result;
}

// The floating-point pragmas (#4248): where FENV_ACCESS is on, or exceptions are strict (clang fp, float_control), each
// operation is the program's at run time, with the flags it raises and the rounding mode it finds, and a relational
// comparison is a signaling one (comisd, fcomip) where == stays quiet; a block's pragma ends with the block, after which
// __builtin_constant_p folds 1.0 / 3.0 again; a static function deferred to the unit's end keeps its definition's state.
// Each group of six bits is the flags one operation raised (32 inexact, 1 invalid); the run's value is clang's at -O0, at
// -O2 -fwrapv and under UBSan, with the same environment. With every pragma off, each group reads otherwise.
static bool tape_test_fp_pragmas(const TapeTestPaths* paths)
{
    static const char name[] = "the floating-point pragmas";
    static const char source[] =
        "typedef long (*Environment)(long);\n"
        "\n"
        "#pragma STDC FENV_ACCESS ON\n"
        "static double third(void)\n"
        "{\n"
        "    return 1.0 / 3.0;\n"
        "}\n"
        "#pragma STDC FENV_ACCESS OFF\n"
        "\n"
        "#pragma float_control(except, on, push)\n"
        "static long strict_compare(Environment environment, double value)\n"
        "{\n"
        "    environment(0);\n"
        "    volatile int greater = value > 0.0;\n"
        "    (void)greater;\n"
        "    return environment(1);\n"
        "}\n"
        "#pragma float_control(pop)\n"
        "\n"
        "#pragma clang fp exceptions(strict) contract(off)\n"
        "static long strict_divide(Environment environment, long long value)\n"
        "{\n"
        "    environment(0);\n"
        "    volatile double quotient = 2.0 / 3.0;\n"
        "    volatile float narrowed = (float)value;\n"
        "    (void)quotient;\n"
        "    (void)narrowed;\n"
        "    return environment(1);\n"
        "}\n"
        "#pragma clang fp exceptions(ignore)\n"
        "\n"
        "long run(long address)\n"
        "{\n"
        "    Environment environment = (Environment)address;\n"
        "    long result = 0;\n"
        "    volatile double nan = __builtin_nan(\"\");\n"
        "    volatile long double long_nan = __builtin_nanl(\"\");\n"
        "    {\n"
        "#pragma STDC FP_CONTRACT OFF\n"
        "#pragma STDC FENV_ACCESS ON\n"
        "        volatile double one = 1.0;\n"
        "        environment(0);\n"
        "        volatile double quotient = 1.0 / 3.0;\n"
        "        result = result * 64 + environment(1);\n"
        "        environment(0);\n"
        "        volatile int truncated = (int)2.5;\n"
        "        result = result * 64 + environment(1);\n"
        "        environment(0);\n"
        "        volatile float narrowed = (float)0.1;\n"
        "        result = result * 64 + environment(1);\n"
        "        environment(0);\n"
        "        volatile int less = nan < one;\n"
        "        result = result * 64 + environment(1);\n"
        "        environment(0);\n"
        "        volatile int equal = nan == one;\n"
        "        result = result * 64 + environment(1);\n"
        "        environment(0);\n"
        "        volatile int long_less = long_nan < 1.0L;\n"
        "        result = result * 64 + environment(1);\n"
        "        environment(0);\n"
        "        volatile long double long_quotient = 1.0L / 3.0L;\n"
        "        result = result * 64 + environment(1);\n"
        "        environment(2);\n"
        "        volatile double up = 1.0 / 3.0;\n"
        "        environment(3);\n"
        "        volatile double down = 1.0 / 3.0;\n"
        "        environment(0);\n"
        "        result = result * 4 + (up > down) * 2 + (quotient == down || quotient == up);\n"
        "        (void)truncated;\n"
        "        (void)narrowed;\n"
        "        (void)less;\n"
        "        (void)equal;\n"
        "        (void)long_less;\n"
        "        (void)long_quotient;\n"
        "    }\n"
        "    result = result * 2 + __builtin_constant_p(1.0 / 3.0);\n"
        "    environment(0);\n"
        "    volatile double deferred = third();\n"
        "    (void)deferred;\n"
        "    result = result * 64 + environment(1);\n"
        "    result = result * 64 + strict_compare(environment, nan);\n"
        "    result = result * 64 + strict_divide(environment, 0x7fffffffffffffffLL);\n"
        "    environment(0);\n"
        "    return result;\n"
        "}\n";
    uint64_t size = 0;
    uint8_t* const object = tape_test_write(paths->source, source, sizeof(source) - 1u) ? tape_test_objects(paths, name, &size) : NULL;
    const bool ok = object != NULL && tape_test_call(object, size, name, (int64_t)(uintptr_t)tape_test_fp_environment, 4684870062331265120);
    free(object);
    return ok;
}

// __builtin_constant_p in the program's floating-point environment (#4248): an argument without an effect is compiled
// into kept code (tape_cc_constant_p_live), so that its operations raise their flags at run time, and answers clang's
// way, 1 where its evaluator folds the argument (each floating operation exact, a NaN's, an ordered comparison, a cast
// to an integer or a _Bool), else whether the argument's code is a constant: after a comma's left operand that isn't
// one, a literal or a nested query's answer. Each query's four bits are its answer and the flags its argument raised
// (4 inexact, 2 division by zero, 1 invalid); a query outside the environment folds 1.0 / 3.0 again; the strict
// function's are under float_control(except, on). The run's value is clang's at -O0, at -O2 -fwrapv and under UBSan,
// with the same environment.
static bool tape_test_fp_constant_p(const TapeTestPaths* paths)
{
    static const char name[] = "__builtin_constant_p in the floating-point environment";
    static const char source[] =
        "typedef long (*Environment)(long);\n"
        "\n"
        "#define QUERY(e) (environment(0), answer = __builtin_constant_p(e), result = result * 16 + answer * 8 + code(environment(1)))\n"
        "\n"
        "static long code(long flags)\n"
        "{\n"
        "    return (flags & 1) | (flags >> 1 & 2) | (flags >> 3 & 4);\n"
        "}\n"
        "\n"
        "#pragma float_control(except, on, push)\n"
        "static long strict(Environment environment, double x)\n"
        "{\n"
        "    long result = 0;\n"
        "    long answer = 0;\n"
        "    QUERY(x / 3.0 + 1.0 / 4.0);\n"
        "    QUERY(1.0 / 4.0 + 2.0);\n"
        "    QUERY((long double)0.1);\n"
        "    QUERY(x * 0.0 + 0.5);\n"
        "    return result;\n"
        "}\n"
        "#pragma float_control(pop)\n"
        "\n"
        "long run(long address)\n"
        "{\n"
        "    Environment environment = (Environment)address;\n"
        "    long result = 0;\n"
        "    long answer = 0;\n"
        "    long first = 0;\n"
        "    {\n"
        "#pragma STDC FENV_ACCESS ON\n"
        "        QUERY(1.0 / 2.0 + 0.25);\n"
        "        QUERY(1.0 / 3.0);\n"
        "        QUERY((double)0.1f);\n"
        "        QUERY((float)0.1);\n"
        "        QUERY((int)1.5);\n"
        "        QUERY(__builtin_constant_p(1.0 / 3.0));\n"
        "        QUERY(__builtin_constant_p(1.0 / 3.0) + 1);\n"
        "        QUERY(0.0 / 0.0);\n"
        "        QUERY(1.0 / 0.0);\n"
        "        QUERY((0.0 / 0.0) < 1.0);\n"
        "        QUERY(0.5 < 1.0 && 0.25 != 0.0);\n"
        "        QUERY(1e-310 + 1e-310);\n"
        "        QUERY(0.1f + 0.2f);\n"
        "        QUERY((float)(1 << 25 | 1));\n"
        "        QUERY(-(1.0 / 3.0));\n"
        "        first = result;\n"
        "        result = 0;\n"
        "        QUERY((double)(1L << 60 | 1) * 2.0);\n"
        "        QUERY(0.5f * 0.25f);\n"
        "        QUERY(1e300 * 1e300);\n"
        "        QUERY((_Bool)(1.0 / 3.0));\n"
        "        QUERY(0.1 * 3.0);\n"
        "        QUERY(0.1 + 0.2);\n"
        "        QUERY(1e-200 * 1e-200);\n"
        "        QUERY((answer, 1));\n"
        "        QUERY((answer, 0.5));\n"
        "        QUERY((answer, __builtin_constant_p(1.0 / 2.0)));\n"
        "    }\n"
        "    QUERY(1.0 / 3.0);\n"
        "    result = result * 65536 + strict(environment, (double)result);\n"
        "    return first ^ result << 1;\n"
        "}\n";
    uint64_t size = 0;
    uint8_t* const object = tape_test_write(paths->source, source, sizeof(source) - 1u) ? tape_test_objects(paths, name, &size) : NULL;
    const bool ok = object != NULL && tape_test_call(object, size, name, (int64_t)(uintptr_t)tape_test_fp_environment, 90283397599466820);
    free(object);
    return ok;
}

#define BUSTER_TAPE_TEST_FUNCTIONS 1500u

// The search directories' lists (#3743, front_directory_list): five directories searched in turn, every one of them
// listed or given up on by two names that are nowhere, then names whose answers the lists must leave as the kernel's:
// a file only the last directory has; one under a subdirectory that an earlier directory has too, empty; one that two
// directories have, which the first gives; one reached through `..`; one in a directory whose two names differ in
// case only (the probe's turned name is the other one, as every turned name is found where lookups fold case), and
// one in a directory of more names than a list takes (by its size or by its count, as its file system has it),
// neither of which is trusted; a name asked of
// __has_include and then included (it is opened again: the question reads nothing); a name in another case, which
// is nowhere; a name with a byte past ASCII, which no list answers for; and two files the front maps. Two of the
// headers, one of them mapped, define function-like macros that run() uses. The lists must have answered exactly the questions counted here, so that a directory wrongly trusted or
// one never listed shows. Then a directory answered to __has_include, which leaves the path.
#define BUSTER_TAPE_TEST_LISTED 4100u
#define BUSTER_TAPE_TEST_MORE 40u

// A block comment of exactly `length` bytes (at least 6), lines of 63 letters and a newline, at `out`. Its length.
static uint64_t tape_test_filler(char* out, uint64_t length)
{
    out[0] = '/';
    out[1] = '*';
    for (uint64_t i = 2; i + 3u < length; i += 1)
    {
        out[i] = (char)(i % 64u == 63u ? '\n' : 'a' + (char)(i % 26u));
    }
    out[length - 3u] = '*';
    out[length - 2u] = '/';
    out[length - 1u] = '\n';
    return length;
}

static bool tape_test_search(const TapeTestPaths* paths, const char* directory)
{
    static const char* const names[] = { "a", "m", "big", "b", "b/sub", "c", "c/sub" };
    static const struct
    {
        const char* path;
        const char* text;
    } files[] = {
        { "a/early.h", "#define EARLY 1\n" },
        { "a/both.h", "#define BOTH 10\n" },
        { "b/both.h", "#define BOTH 20\n" },
        { "c/last.h", "#define LAST 100\n#define LAST_OF(x) ((x) + LAST)\n" },
        { "c/sub/x.h", "#define SUB_X 1000\n" },
        { "m/x.h", "#define ONLY_M 10000\n" },
        { "m/X.h", "#define UPPER 1\n" },
        { "big/in_big.h", "#define IN_BIG 100000\n" },
        { "c/c_only.h", "#define C_ONLY 1000000\n" },
        { "c/dotdot.h", "#define DOTDOT 10000000\n" },
        { "c/late.h", "#define LATE 100000000\n" },
        { "c/caf\xc3\xa9.h", "#define ACCENT 1000000000\n" },
    };
    static const char source[] =
        "#if __has_include(<nowhere_one.h>) || __has_include(<nowhere_two.h>)\n#error\n#endif\n"
        "#include <last.h>\n#include <sub/x.h>\n#include <early.h>\n#include <both.h>\n#include <x.h>\n#include <in_big.h>\n#include <c_only.h>\n#include <../c/dotdot.h>\n"
        "#if __has_include(<nowhere_three.h>) || __has_include(<Early.h>)\n#error\n#endif\n"
        "#if __has_include(<late.h>)\n#include <late.h>\n#endif\n"
        "#include <caf\xc3\xa9.h>\n#include <big1.h>\n"
        "long run(long v)\n{\n    return v + EARLY + BOTH + LAST + SUB_X + ONLY_M + IN_BIG + C_ONLY + DOTDOT + LATE + ACCENT + BIG1_A + BIG1_LEN(abc) + BIG1_B + BIG2 + LAST_OF(1) + BIG1_PLUS(1, 2);\n}\n";
    // The lists' answers: `a` and `b` for last.h; `a` for sub/x.h (`b` has a `sub`); `a` for x.h and for in_big.h;
    // `a` and `b` for c_only.h; `a`, `b` and `c` for nowhere_three.h and for Early.h; `a` and `b` for late.h, for big1.h
    // and for big2.h. `m` and `big` answer nothing, and no list answers for a name that starts with `..` or has a byte
    // past ASCII.
    const uint32_t answered = 2u + 1u + 1u + 1u + 2u + 3u + 3u + 2u + 2u + 2u;
    char root[512];
    char path[640];
    char searched[5][640];
    const char* search[5] = { searched[0], searched[1], searched[2], searched[3], searched[4] };
    static const char* const order[5] = { "a", "m", "big", "b", "c" };
    const int root_length = snprintf(root, sizeof(root), "%s/buster_tape_test_%ld_search", directory, (long)getpid());
    bool made = root_length > 0 && (size_t)root_length < sizeof(root) - 64u && mkdir(root, 0700) == 0;
    for (uint32_t i = 0; i < sizeof(names) / sizeof(names[0]) && made; i += 1)
    {
        (void)snprintf(path, sizeof(path), "%s/%s", root, names[i]);
        made = mkdir(path, 0700) == 0;
    }
    for (uint32_t i = 0; i < sizeof(files) / sizeof(files[0]) && made; i += 1)
    {
        (void)snprintf(path, sizeof(path), "%s/%s", root, files[i].path);
        made = tape_test_write(path, files[i].text, strlen(files[i].text));
    }
    for (uint32_t i = 0; i < BUSTER_TAPE_TEST_LISTED && made; i += 1)
    {
        (void)snprintf(path, sizeof(path), "%s/big/n%04u.h", root, i);
        made = tape_test_write(path, "", 0);
    }
    // (And `c` lists more names than a list's first table holds.)
    for (uint32_t i = 0; i < BUSTER_TAPE_TEST_MORE && made; i += 1)
    {
        (void)snprintf(path, sizeof(path), "%s/c/more%02u.h", root, i);
        made = tape_test_write(path, "", 0);
    }
    // Two files large enough to be mapped, not read (front_file_map): big2.h of exactly 64 KiB, a page's multiple, whose
    // padding is all in the page after it; and big1.h, which includes big2.h in its middle, reads on after it, has a #
    // that reads a parameter's spelling back from the text, and ends without a newline.
    static char big[80000];
    uint64_t big_length = 0;
    big_length += tape_test_filler(big + big_length, 40000);
    big_length += (uint64_t)snprintf(big + big_length, sizeof(big) - big_length, "#define BIG1_A 3\n#include <big2.h>\n");
    big_length += tape_test_filler(big + big_length, 30000);
    big_length += (uint64_t)snprintf(big + big_length, sizeof(big) - big_length, "#define BIG1_LEN(x) sizeof(#x)\n#define BIG1_PLUS(a, b) ((a) + (b) + BIG1_A)\n#define BIG1_B 5");
    (void)snprintf(path, sizeof(path), "%s/c/big1.h", root);
    made = made && tape_test_write(path, big, big_length);
    static const char big2_end[] = "#define BIG2 11\n";
    big_length = tape_test_filler(big, 65536u - (sizeof(big2_end) - 1u));
    memcpy(big + big_length, big2_end, sizeof(big2_end) - 1u);
    big_length += sizeof(big2_end) - 1u;
    (void)snprintf(path, sizeof(path), "%s/c/big2.h", root);
    made = made && big_length == 65536u && tape_test_write(path, big, big_length);
    for (uint32_t i = 0; i < 5; i += 1)
    {
        (void)snprintf(searched[i], sizeof(searched[i]), "%s/%s", root, order[i]);
    }
    bool ok = made;
    if (!made)
    {
        fprintf(stderr, "test-tape: the search directories: their files can't be made under %s\n", directory);
    }
    else
    {
        tape_test_directories = search;
        tape_test_directory_count = 5;
        uint64_t size = 0;
        tape_front_listing_counted = true;
        uint8_t* const object = tape_test_write(paths->source, source, sizeof(source) - 1u) ? tape_test_objects(paths, "the search directories", &size) : NULL;
        tape_front_listing_counted = false;
        const uint32_t skips = tape_front_listing_skips;
        ok = object != NULL && tape_test_call(object, size, "the search directories", 5, 1111111246);
        if (ok && skips != answered)
        {
            fprintf(stderr, "test-tape: the search directories: their lists answered %u questions, not %u\n", skips, answered);
            ok = false;
        }
        free(object);
        // `b/sub` is a directory, and it opens: no file for __has_include, and the unit is left.
        static const char asked[] = "#if __has_include(<sub>)\n#endif\nlong run(long v)\n{\n    return v;\n}\n";
        const char* bail = NULL;
        const int status = tape_test_write(paths->source, asked, sizeof(asked) - 1u) ? tape_test_compile(paths, 0, 0, &bail) : -1;
        if (status != 1 || bail == NULL || strcmp(bail, "a file __has_include found can't be read") != 0)
        {
            fprintf(stderr, "test-tape: the search directories: a directory asked of __has_include: the path answered %d (%s)\n", status, bail != NULL ? bail : "no reason");
            ok = false;
        }
        // `b/pipe.h` is a FIFO no process writes (#4704): opening it must not wait for a writer, and what is no regular
        // file leaves, asked of __has_include or included. `b/loop.h` is a symbolic link to itself (#4691): a candidate
        // that can't be opened for another reason than its absence is clang's fatal error, not the next directory's.
        char pipe_path[sizeof(path)];
        char loop_path[sizeof(path)];
        (void)snprintf(pipe_path, sizeof(pipe_path), "%s/b/pipe.h", root);
        (void)snprintf(loop_path, sizeof(loop_path), "%s/b/loop.h", root);
        const bool special = mkfifo(pipe_path, 0600) == 0 && symlink("loop.h", loop_path) == 0;
        static const struct
        {
            const char* name;
            const char* source;
            const char* reason;
        } odd[] = {
            { "a FIFO asked of __has_include", "#if __has_include(<pipe.h>)\n#endif\nlong run(long v)\n{\n    return v;\n}\n", "a file __has_include found can't be read" },
            { "a FIFO included", "#include <pipe.h>\nlong run(long v)\n{\n    return v;\n}\n", "an included file that can't be read" },
            { "a loop of symbolic links included", "#include <loop.h>\nlong run(long v)\n{\n    return v;\n}\n", "an include candidate that can't be opened" },
            { "a loop of symbolic links asked of __has_include", "#if __has_include(<loop.h>)\n#endif\nlong run(long v)\n{\n    return v;\n}\n", "an include candidate that can't be opened" },
        };
        for (uint32_t i = 0; special && i < sizeof(odd) / sizeof(odd[0]); i += 1)
        {
            const char* odd_bail = NULL;
            const int odd_status = tape_test_write(paths->source, odd[i].source, strlen(odd[i].source)) ? tape_test_compile(paths, 0, 0, &odd_bail) : -1;
            if (odd_status != 1 || odd_bail == NULL || strcmp(odd_bail, odd[i].reason) != 0)
            {
                fprintf(stderr, "test-tape: the search directories: %s: the path answered %d (%s)\n", odd[i].name, odd_status, odd_bail != NULL ? odd_bail : "no reason");
                ok = false;
            }
        }
        if (!special)
        {
            fprintf(stderr, "test-tape: the search directories: a FIFO and a symbolic link can't be made under %s\n", directory);
            ok = false;
        }
        (void)unlink(pipe_path);
        (void)unlink(loop_path);
        tape_test_directories = NULL;
        tape_test_directory_count = 0;
    }
    // What was made is taken away, whether all of it was or not.
    for (uint32_t i = 0; i < BUSTER_TAPE_TEST_LISTED; i += 1)
    {
        (void)snprintf(path, sizeof(path), "%s/big/n%04u.h", root, i);
        (void)unlink(path);
    }
    for (uint32_t i = 0; i < BUSTER_TAPE_TEST_MORE; i += 1)
    {
        (void)snprintf(path, sizeof(path), "%s/c/more%02u.h", root, i);
        (void)unlink(path);
    }
    (void)snprintf(path, sizeof(path), "%s/c/big1.h", root);
    (void)unlink(path);
    (void)snprintf(path, sizeof(path), "%s/c/big2.h", root);
    (void)unlink(path);
    for (uint32_t i = 0; i < sizeof(files) / sizeof(files[0]); i += 1)
    {
        (void)snprintf(path, sizeof(path), "%s/%s", root, files[i].path);
        (void)unlink(path);
    }
    for (uint32_t i = sizeof(names) / sizeof(names[0]); i != 0; i -= 1)
    {
        (void)snprintf(path, sizeof(path), "%s/%s", root, names[i - 1u]);
        (void)rmdir(path);
    }
    (void)rmdir(root);
    return ok;
}

// #4748: a nodebug answer stands while the macro it was found through is still its name's. The second function's
// __DEFAULT_FN_ATTRS no longer says nodebug, so its body isn't set aside as a nodebug function's raw text: kept past
// INNER's new definition, the answer had the path write it as a nodebug function, without its debug entry
// (tape_test_lazy_debug). The third's says it again. clang 23.1's run(5) is 151203.
static const char tape_test_lazy_redefined_header[] =
    "#define INNER __attribute__((__nodebug__))\n#define __DEFAULT_FN_ATTRS __attribute__((__always_inline__)) INNER\n"
    "static __inline__ long __DEFAULT_FN_ATTRS _lazy_first(long x) { return x * 3; }\n#undef INNER\n#define INNER __attribute__((__unused__))\n"
    "static __inline__ long __DEFAULT_FN_ATTRS _lazy_second(long x) { return x + 7; }\n#undef INNER\n#define INNER __attribute__((__nodebug__))\n"
    "static __inline__ long __DEFAULT_FN_ATTRS _lazy_third(long x) { return x ^ 6; }\n";
static const char tape_test_lazy_redefined_source[] =
    "#include <lazy.h>\nlong run(long x) { return _lazy_first(x) * 10000 + _lazy_second(x) * 100 + _lazy_third(x); }\n";

// Macros a system header defines, read where they are first used (#3743, front_define_lazy): only a system header's
// are, so each unit here has a system directory with two headers, `lazy.h` (small, read) and `lazy_big.h` (past
// BUSTER_FRONT_MAPPED_BYTES, mapped). The first program is the one "function-like macros read where they are first
// used" compiles with its definitions in its own file, which are read at once: the same 176. The second is of
// object-like ones, the third of lines with block comments, the fourth of macros defined again and the fifth of a run
// of #define lines in every form; and two must leave: a body right after an object-like macro's name, and a #defineX in
// a run. One is a line a deferral must not take, a comment over two lines. Then four units the path must leave: a
// header's macro whose backslash and newline are apart, which a deferral must not take either; one defined again with
// another body in the unit's file; one used with an argument too few; and an unused one whose # stringifies no
// parameter (clang's error where it is defined). A system header's function whose attributes' macro has a name a
// splice runs through leaves too, and one whose attributes' macro names nodebug through another, which the header
// defines again between its functions, is the path's (#4748).
typedef struct TapeTestLazyUnit TapeTestLazyUnit;
struct TapeTestLazyUnit
{
    const char* name;
    const char* header;       // lazy.h
    const char* big_tail;     // the end of lazy_big.h, after its filler
    const char* source;
    const char* reason;       // NULL: the program runs, run(5) == expected
    bool project_header;      // the directory is an ordinary include directory
    int64_t expected;
};

static bool tape_test_lazy(const TapeTestPaths* paths, const char* directory)
{
    static const TapeTestLazyUnit units[] = {
        {
            // System-header inline functions that read __COUNTER__, __LINE__ or __FILE__ are read where they are
            // defined, as clang does (#3743: a deferral that read their bodies again where they were used gave 5
            // and 6 for the first two). clang 23.1 gives 6, 99 and 9.
            .name = "a __COUNTER__ after a system-header inline function that reads one, unused",
            .header = "static inline __attribute__((nodebug)) int _lazy_unused(void) { return __COUNTER__; }\n",
            .big_tail = "\n",
            .source = "#include <lazy.h>\nlong run(long x) { return x + __COUNTER__; }\n",
            .expected = 6,
        },
        {
            .name = "a system-header inline function's __LINE__ after a #line",
            .header = "#line 94 \"mapped.h\"\nstatic inline __attribute__((nodebug)) int _lazy_line(void) { return __LINE__; }\n",
            .big_tail = "\n",
            .source = "#include <lazy.h>\nlong run(long x) { return x + _lazy_line(); }\n",
            .expected = 99,
        },
        {
            .name = "a system-header inline function's __FILE__",
            .header = "\n\nstatic inline __attribute__((nodebug)) const char* _lazy_file(void) { return __FILE__; }\n",
            .big_tail = "\n",
            .source = "#include <lazy.h>\nlong run(long x) { return x + (_lazy_file()[0] == 0) + 4; }\n",
            .expected = 9,
        },
        {
            .name = "a project header's function-like macro read after an identical redefinition",
            .header = "#define ADD(x) ((x) + STEP)\n#define ADD(x) ((x) + STEP)\n#define STEP 7\n",
            .big_tail = "#undef STEP\n#define STEP 1\n#define APPLY(f, x) f(x)\n",
            .source = "#include <lazy.h>\n#include <lazy_big.h>\nlong run(long x) { return APPLY(ADD, x); }\n",
            .project_header = true,
            .expected = 6,
        },
        {
            .name = "a project header's conflicting unused macro redefinition",
            .header = "#define NEXT(x) ((x) + 1)\n#define NEXT(x) ((x) - 1)\n",
            .big_tail = "\n",
            .source = "#include <lazy.h>\nlong run(long x) { return x; }\n",
            .reason = "a macro redefined",
            .project_header = true,
        },
        {
            .name = "a splice forming a reserved name in a project header's unused macro",
            .header = "#define BAD(x) __VA\\\n_ARGS__\n",
            .big_tail = "\n",
            .source = "#include <lazy.h>\nlong run(long x) { return x; }\n",
            .reason = "a line splice inside a token",
            .project_header = true,
        },
        {
            // #4748: front_raw_names_next passes over a lazy line's name a splice runs through, which this unit's
            // function reads where it is declared.
            .name = "a system header's inline nodebug function whose attributes' macro has a spliced name",
            .header = "#define ATTRS __attribute__((__always_inline__, __node\\\nbug__))\nstatic __inline__ int ATTRS _lazy_twice(int x) { return x * 2; }\n",
            .big_tail = "\n",
            .source = "#include <lazy.h>\nlong run(long x) { return x; }\n",
            .reason = "a line splice inside a token",
        },
        {
            .name = "a system header's __DEFAULT_FN_ATTRS whose nested macro is defined again between its functions",
            .header = tape_test_lazy_redefined_header,
            .big_tail = "\n",
            .source = tape_test_lazy_redefined_source,
            .expected = 151203,
        },
        {
            .name = "function-like macros a system header defines, read where they are first used",
            .header = "#define ADD(a, b) ((a) + (b))\n#define TWICE(x) ADD(x, x)\n#define UNUSED_ONE(x) ((x) * 1.2.3e)\n#define UNUSED_TWO(p, q) (p ## q)\n"
                      "#define SPLICED(a, \\\n                b) \\\n    ((a) * \\\n     (b))\n#define LATER(x) (x + LATE_CONSTANT)\n#define LATE_CONSTANT 100\n"
                      "#define SAME(x) (x - 1)\n#define SAME(x) (x - 1)\n#define GONE(x) (x)\n#undef GONE\n",
            // (CARRY's backslash is its line's 64th byte past `define`: the scan's splice crosses its blocks.)
            .big_tail = "#define GONE(x) (x * 7)\n#define NONE() 9\n#define APPLY(f, x) f(x)\n"
                        "#define CARRY(x) (x                                                   \\\n     * 1)\n",
            .source = "#include <lazy.h>\n#include <lazy_big.h>\n#pragma push_macro(\"ADD\")\n#undef ADD\n#define ADD(a, b) ((a) - (b))\n"
                      "static long sub_result(long v)\n{\n    return ADD(v, 3);\n}\n#pragma pop_macro(\"ADD\")\n"
                      "#if TWICE(2) == 4\n#define CHECK 1\n#else\n#define CHECK 0\n#endif\n#ifdef UNUSED_ONE\n#define DEFINED 10\n#endif\n"
                      "long run(long v)\n{\n    return TWICE(v) + SPLICED(v, 3) + LATER(1) + SAME(5) + GONE(2) + sub_result(v) + CHECK + DEFINED + ADD(1, 2) + NONE() + APPLY(GONE, 1) + CARRY(0);\n}\n",
            .reason = NULL,
            .expected = 176,
        },
        {
            // Object-like macros read where they are first used: in an #if's line; as the name a ## makes, empty
            // (glibc's __DECL_SIMD_add); as a plan's arguments, and many times in a segment, after a first read made
            // them one token; another macro's name (an alias); empty; their own name; spliced after the name's space;
            // defined twice the same; undefined and defined again; unused with a number the front doesn't take. clang
            // 23.1 gives 199 at -O0 and at -O2 with -fwrapv, and under its undefined-behaviour sanitizer.
            .name = "object-like macros a system header defines, read where they are first used",
            .header = "#define ONE 1\n#define TEN 10\n#define ALIAS ONE\n#define EMPTY\n#define LIMIT 100\n#define TYPE long\n"
                      "#define DECL_SIMD_add\n#define DECL_SIMD_sub\n#define SPACED  \\\n    7\n#define REDEF 5\n#define REDEF 5\n"
                      "#define GONE 3\n#undef GONE\n#define GONE 4\n#define SELF_REF SELF_REF\n#define UNUSED_BAD 1.2.3e\n"
                      "#define LATE_ONE 13\n",
            .big_tail = "#define BIG_ONE 11\n#define CAT(a, b) a ## b\n#define ID(x) (x)\n#define TWO(x, y) ((x) + (y))\n"
                        "#define SIMD(name) CAT(DECL_SIMD_, name)\n",
            .source = "#include <lazy.h>\n#include <lazy_big.h>\n#if LIMIT > 50\n#define CHECK 1\n#else\n#define CHECK 0\n#endif\n"
                      "static long SELF_REF = 2;\nSIMD(add) static TYPE add(TYPE a, TYPE b) { return a + b; }\n"
                      "SIMD(sub) static TYPE sub(TYPE a, TYPE b) { return a - b; }\n"
                      "long run(long v)\n{\n    return ONE + TEN + ALIAS + (0 EMPTY) + LIMIT + SPACED + REDEF + GONE + BIG_ONE + ID(TEN) + "
                      "TWO(ONE, BIG_ONE) + CAT(LATE_, ONE) + CHECK + add(v, ONE) + sub(v, ONE) + ONE + ONE + TEN + SELF_REF;\n}\n",
            .reason = NULL,
            .expected = 199,
        },
        {
            // Lines whose block comments close on them, deferred with the comments passed (#3743: glibc's elf.h and
            // X11's keysymdef.h end most #defines with one): used and unused, a comment before the body, two of them,
            // an empty one, a function-like macro's, a splice after one, one in the larger header; and read at once, a
            // comment that holds a `/*` (clang's -Wcomment) and one with a byte past ASCII. clang 23.1 gives 65351 at
            // -O0 and at -O2 with -fwrapv, and under its undefined-behaviour sanitizer.
            .name = "a system header's macros whose lines have block comments",
            .header = "#define EI_MAG0 0 /* File identification byte 0 index */\n#define XK_BackSpace 0xff08 /* Back space, back char */\n"
                      "#define BEFORE /* first */ 21\n#define TWO_CMT 3 /* a */ /* b */\n#define EMPTY_CMT 4 /**/\n#define F_CMT(x) ((x) + 1) /* f */\n"
                      "#define NESTED 5 /* a /* b */\n#define AFTER 6 /* c */ \\\n + 1\n#define NONASCII 9 /* caf\xc3\xa9 */\n#define UNUSED_C 7 /* never used */\n",
            .big_tail = "#define BIG_CMT 8 /* big */\n",
            .source = "#include <lazy.h>\n#include <lazy_big.h>\nlong run(long v)\n{\n    return EI_MAG0 + XK_BackSpace + BEFORE + TWO_CMT + EMPTY_CMT + F_CMT(v) + NESTED + AFTER + BIG_CMT + NONASCII;\n}\n",
            .reason = NULL,
            .expected = 65351,
        },
        {
            .name = "short string macros used after their system header has returned",
            .header = "#define FMT \"hhd\"\n#define EMPTY \"\"\n#define ESC \"a\\tb\"\n",
            .big_tail = "#define FMT \"ld\"\n#define WRAP(x) x \"z\"\n",
            .source = "#include <lazy.h>\n#include <lazy_big.h>\nlong run(long x) { return x + FMT[1] + sizeof(EMPTY) + ESC[1] + sizeof(WRAP(\"a\")); }\n",
            .expected = 118,
        },
        {
            // Macros defined again in a system header (#3743: X11's keysymdef.h has no guard, and the RAD Debugger's
            // units include it twice): lazy.h included twice, a used macro read between (K2, by the #if, so its second
            // line is compared and quietly the same), and in lazy_big.h another body for an unread one (K3) and a
            // function-like macro for an object-like one (K4); then one defined twice is #undef'd, and its name is a
            // variable's (the name's own kind restored). clang 23.1 gives 65327 at -O0 and at -O2 with -fwrapv, and
            // under its undefined-behaviour sanitizer.
            .name = "a system header's macros defined again",
            .header = "#define K1 0xff08 /* Back space */\n#define K2 5\n#define F2(x) ((x) + 2) /* f */\n#define K3 1 /* first */\n#define K4 7\n",
            .big_tail = "#define K3 2 /* again, another value */\n#define K4(x) ((x) * 3)\n#define K5 9\n",
            .source = "#include <lazy.h>\n#if K2 != 5\n#error K2\n#endif\n#include <lazy.h>\n#include <lazy_big.h>\nlong run(long v)\n{\n"
                      "    long sum = K1 + K2 + F2(v) + K3 + K4(v) + K5;\n#undef K1\n    long K1 = 1;\n    return sum + K1;\n}\n",
            .reason = NULL,
            .expected = 65327,
        },
        {
            // A run of #define lines (#3743, front_define_next): each next line's `#define` found where it is the line's
            // first bytes with a space or a tab after it, and every other form left to the segment's loop (white space
            // before or after the `#`); an #undef and an #ifdef in the run, a line read at once inside it (a string),
            // a function-like macro, lazy_big.h's last line without its newline, and a run in the unit's own file.
            // clang 23.1 gives 209 at -O0 and at -O2 with -fwrapv, and under its undefined-behaviour sanitizer.
            .name = "a system header's run of #define lines in every form",
            .header = "#define A1 1\n#define\tA2 2\n  #define A3 3\n# define A4 4\n#define A5 5 /* c */\n#undef A5\n#define A5 50\n#define F1(x) ((x) + A1)\n"
                      "#ifdef A2\n#define A6 6\n#endif\n#define A7 7\n#define A8 \"eight\"\n#define A9 sizeof(A8)\n",
            .big_tail = "#define B1 11\n#define B2 12",
            .source = "#include <lazy.h>\n#include <lazy_big.h>\n#define U1 100\n#define U2 (U1 + 1)\nlong run(long v)\n{\n"
                      "    return A1 + A2 + A3 + A4 + A5 + F1(v) + A6 + A7 + (long)A9 + B1 + B2 + U2;\n}\n",
            .reason = NULL,
            .expected = 209,
        },
        {
            // #if and #elif lines read straight from their text (#3743, front_condition_simple): `defined` with and
            // without parentheses, `!` once and twice, names that are no macro, macros of one number (decimal, hex,
            // octal, suffixed, and lazy ones in the header, one of them a comment's line), each comparison at
            // equality, INT64_MAX both ways, || and && together, parentheses, the arithmetic, shift and bitwise
            // operators, unary - and ~, ?:, an unsigned difference that wraps, a comment between tokens and one after
            // them, a splice, a line ending in a carriage return, `defined` of a macro beside parentheses (its tokens'
            // reading, front_condition_tokens), an #elif chain; and next to them the lines the full path reads: a macro
            // of parentheses or of several tokens, an alias, a function-like macro's invocation. clang 23.1 gives
            // 74473603987983 at -O0 and at -O2 with -fwrapv, and under its undefined-behaviour sanitizer.
            .name = "conditions read straight from their lines",
            .header = "#define SYS_ONE 1 /* one */\n"
                      "#define SYS_TWO 2\n"
                      "#define SYS_ZERO 0\n"
                      "#define SYS_LATER SYS_TWO\n",
            .big_tail = "\n",
            .source = "#include <lazy.h>\n"
                      "#define ONE 1\n"
                      "#define ZERO 0\n"
                      "#define BIG 199901L\n"
                      "#define HEX 0x1F\n"
                      "#define OCT 017\n"
                      "#define UNS 7u\n"
                      "#define LL 5LL\n"
                      "#define PAREN (2)\n"
                      "#define SUM 1 + 1\n"
                      "#define ALIAS ONE\n"
                      "#define F(x) x\n"
                      "#if defined ONE && defined(ZERO) && !defined UNDEF\n"
                      "#define C0 1\n"
                      "#else\n"
                      "#define C0 0\n"
                      "#endif\n"
                      "#if defined ( ONE )\n"
                      "#define C1 1\n"
                      "#else\n"
                      "#define C1 0\n"
                      "#endif\n"
                      "#if !defined ONE\n"
                      "#define C2 1\n"
                      "#else\n"
                      "#define C2 0\n"
                      "#endif\n"
                      "#if ONE\n"
                      "#define C3 1\n"
                      "#else\n"
                      "#define C3 0\n"
                      "#endif\n"
                      "#if ZERO\n"
                      "#define C4 1\n"
                      "#else\n"
                      "#define C4 0\n"
                      "#endif\n"
                      "#if !ONE\n"
                      "#define C5 1\n"
                      "#else\n"
                      "#define C5 0\n"
                      "#endif\n"
                      "#if !!ONE\n"
                      "#define C6 1\n"
                      "#else\n"
                      "#define C6 0\n"
                      "#endif\n"
                      "#if ! ONE\n"
                      "#define C7 1\n"
                      "#else\n"
                      "#define C7 0\n"
                      "#endif\n"
                      "#if UNDEF\n"
                      "#define C8 1\n"
                      "#else\n"
                      "#define C8 0\n"
                      "#endif\n"
                      "#if !UNDEF\n"
                      "#define C9 1\n"
                      "#else\n"
                      "#define C9 0\n"
                      "#endif\n"
                      "#if BIG >= 199901\n"
                      "#define C10 1\n"
                      "#else\n"
                      "#define C10 0\n"
                      "#endif\n"
                      "#if BIG > 199901L\n"
                      "#define C11 1\n"
                      "#else\n"
                      "#define C11 0\n"
                      "#endif\n"
                      "#if HEX == 31\n"
                      "#define C12 1\n"
                      "#else\n"
                      "#define C12 0\n"
                      "#endif\n"
                      "#if OCT == 15\n"
                      "#define C13 1\n"
                      "#else\n"
                      "#define C13 0\n"
                      "#endif\n"
                      "#if UNS == 7\n"
                      "#define C14 1\n"
                      "#else\n"
                      "#define C14 0\n"
                      "#endif\n"
                      "#if LL != 5\n"
                      "#define C15 1\n"
                      "#else\n"
                      "#define C15 0\n"
                      "#endif\n"
                      "#if PAREN == 2\n"
                      "#define C16 1\n"
                      "#else\n"
                      "#define C16 0\n"
                      "#endif\n"
                      "#if SUM == 2\n"
                      "#define C17 1\n"
                      "#else\n"
                      "#define C17 0\n"
                      "#endif\n"
                      "#if ALIAS\n"
                      "#define C18 1\n"
                      "#else\n"
                      "#define C18 0\n"
                      "#endif\n"
                      "#if F(1)\n"
                      "#define C19 1\n"
                      "#else\n"
                      "#define C19 0\n"
                      "#endif\n"
                      "#if 0x7fffffffffffffff > 9223372036854775806\n"
                      "#define C20 1\n"
                      "#else\n"
                      "#define C20 0\n"
                      "#endif\n"
                      "#if 9223372036854775807 == 0x7fffffffffffffff\n"
                      "#define C21 1\n"
                      "#else\n"
                      "#define C21 0\n"
                      "#endif\n"
                      "#if 1 || 0 && 0\n"
                      "#define C22 1\n"
                      "#else\n"
                      "#define C22 0\n"
                      "#endif\n"
                      "#if 0 && 0 || 1\n"
                      "#define C23 1\n"
                      "#else\n"
                      "#define C23 0\n"
                      "#endif\n"
                      "#if 0 || 0\n"
                      "#define C24 1\n"
                      "#else\n"
                      "#define C24 0\n"
                      "#endif\n"
                      "#if ONE < 2 && ZERO > 1\n"
                      "#define C25 1\n"
                      "#else\n"
                      "#define C25 0\n"
                      "#endif\n"
                      "#if ONE<=1\n"
                      "#define C26 1\n"
                      "#else\n"
                      "#define C26 0\n"
                      "#endif\n"
                      "#if ONE>=2\n"
                      "#define C27 1\n"
                      "#else\n"
                      "#define C27 0\n"
                      "#endif\n"
                      "#if ZERO<1\n"
                      "#define C28 1\n"
                      "#else\n"
                      "#define C28 0\n"
                      "#endif\n"
                      "#if 2>ONE\n"
                      "#define C29 1\n"
                      "#else\n"
                      "#define C29 0\n"
                      "#endif\n"
                      "#if 00\n"
                      "#define C30 1\n"
                      "#else\n"
                      "#define C30 0\n"
                      "#endif\n"
                      "#if 0x0\n"
                      "#define C31 1\n"
                      "#else\n"
                      "#define C31 0\n"
                      "#endif\n"
                      "#if HEX != 0x1fu\n"
                      "#define C32 1\n"
                      "#else\n"
                      "#define C32 0\n"
                      "#endif\n"
                      "#if OCT == 017\n"
                      "#define C33 1\n"
                      "#else\n"
                      "#define C33 0\n"
                      "#endif\n"
                      "#if BIG == BIG\n"
                      "#define C34 1\n"
                      "#else\n"
                      "#define C34 0\n"
                      "#endif\n"
                      "#if ONE == ALIAS\n"
                      "#define C35 1\n"
                      "#else\n"
                      "#define C35 0\n"
                      "#endif\n"
                      "#if ZERO || ONE && ZERO\n"
                      "#define C36 1\n"
                      "#else\n"
                      "#define C36 0\n"
                      "#endif\n"
                      "#if defined F && F(0) == 0\n"
                      "#define C37 1\n"
                      "#else\n"
                      "#define C37 0\n"
                      "#endif\n"
                      "#if 1 == 1 == 1\n"
                      "#define C38 1\n"
                      "#else\n"
                      "#define C38 0\n"
                      "#endif\n"
                      "#if 3 > 2 > 1\n"
                      "#define C39 1\n"
                      "#else\n"
                      "#define C39 0\n"
                      "#endif\n"
                      "#if ONE + 1 == 2\n"
                      "#define C40 1\n"
                      "#else\n"
                      "#define C40 0\n"
                      "#endif\n"
                      "#if SYS_ONE == 1\n"
                      "#define C41 1\n"
                      "#else\n"
                      "#define C41 0\n"
                      "#endif\n"
                      "#if SYS_TWO\n"
                      "#define C42 1\n"
                      "#else\n"
                      "#define C42 0\n"
                      "#endif\n"
                      "#if !SYS_ZERO\n"
                      "#define C43 1\n"
                      "#else\n"
                      "#define C43 0\n"
                      "#endif\n"
                      "#if defined SYS_LATER\n"
                      "#define C44 1\n"
                      "#else\n"
                      "#define C44 0\n"
                      "#endif\n"
                      "#if SYS_LATER\n"
                      "#define C45 1\n"
                      "#else\n"
                      "#define C45 0\n"
                      "#endif\n"
                      "#if !HEX == 1\n"
                      "#define C46 1\n"
                      "#else\n"
                      "#define C46 0\n"
                      "#endif\n"
                      "#if !ZERO < 2\n"
                      "#define C47 1\n"
                      "#else\n"
                      "#define C47 0\n"
                      "#endif\n"
                      "#if HEX >= 31\n"
                      "#define C48 1\n"
                      "#else\n"
                      "#define C48 0\n"
                      "#endif\n"
                      "#if HEX <= 31\n"
                      "#define C49 1\n"
                      "#else\n"
                      "#define C49 0\n"
                      "#endif\n"
                      "#if HEX > 31\n"
                      "#define C50 1\n"
                      "#else\n"
                      "#define C50 0\n"
                      "#endif\n"
                      "#if HEX < 31\n"
                      "#define C51 1\n"
                      "#else\n"
                      "#define C51 0\n"
                      "#endif\n"
                      "#if !!HEX > 1\n"
                      "#define C52 1\n"
                      "#else\n"
                      "#define C52 0\n"
                      "#endif\n"
                      "#if !!OCT == 1\n"
                      "#define C53 1\n"
                      "#else\n"
                      "#define C53 0\n"
                      "#endif\n"
                      "#if (ONE == 1) && (ZERO == 0)\n"
                      "#define C54 1\n"
                      "#else\n"
                      "#define C54 0\n"
                      "#endif\n"
                      "#if HEX % 4 == 3\n"
                      "#define C55 1\n"
                      "#else\n"
                      "#define C55 0\n"
                      "#endif\n"
                      "#if -1 < 0\n"
                      "#define C56 1\n"
                      "#else\n"
                      "#define C56 0\n"
                      "#endif\n"
                      "#if ~0 == -1\n"
                      "#define C57 1\n"
                      "#else\n"
                      "#define C57 0\n"
                      "#endif\n"
                      "#if (1 ? 2 : 3) == 2\n"
                      "#define C58 1\n"
                      "#else\n"
                      "#define C58 0\n"
                      "#endif\n"
                      "#if ONE << 4 == 16\n"
                      "#define C59 1\n"
                      "#else\n"
                      "#define C59 0\n"
                      "#endif\n"
                      "#if BIG / 100 == 1999\n"
                      "#define C60 1\n"
                      "#else\n"
                      "#define C60 0\n"
                      "#endif\n"
                      "#if UNS - 8 > 0\n"
                      "#define C61 1\n"
                      "#else\n"
                      "#define C61 0\n"
                      "#endif\n"
                      "#if ONE /* one * two */ == 1\n"
                      "#define C62 1\n"
                      "#else\n"
                      "#define C62 0\n"
                      "#endif\n"
                      "#if ONE == 1 // trailing\n"
                      "#define C63 1\n"
                      "#else\n"
                      "#define C63 0\n"
                      "#endif\n"
                      "#if ONE == \\\n"
                      " 1\n"
                      "#define C64 1\n"
                      "#else\n"
                      "#define C64 0\n"
                      "#endif\n"
                      "#if defined(UNDEF) || (HEX & 1) && (OCT ^ 15) == 0\n"
                      "#define C65 1\n"
                      "#else\n"
                      "#define C65 0\n"
                      "#endif\n"
                      "#if defined(ONE) && (HEX & 1)\n"
                      "#define C66 1\n"
                      "#else\n"
                      "#define C66 0\n"
                      "#endif\n"
                      "#if defined ONE && (ONE) && defined(SYS_TWO)\n"
                      "#define C67 1\n"
                      "#else\n"
                      "#define C67 0\n"
                      "#endif\n"
                      "#if ZERO\n"
                      "#define CHAIN 1\n"
                      "#elif UNDEF\n"
                      "#define CHAIN 2\n"
                      "#elif defined ONE && ONE == 2\n"
                      "#define CHAIN 3\n"
                      "#elif HEX == 31 || 0\n"
                      "#define CHAIN 4\n"
                      "#else\n"
                      "#define CHAIN 5\n"
                      "#endif\n"
                      "#if ONE == 1\r\n"
                      "#define CR 7\n"
                      "#else\n"
                      "#define CR 9\n"
                      "#endif\n"
                      "long run(long v)\n"
                      "{\n"
                      "    return v + CR * 10000000000000L + CHAIN * 1000000000000L + (long)C0 * 1 + (long)C1 * 2 + (long)C2 * 4 + (long)C3 * 8 + (long)C4 * 16 + (long)C5 * 32 + (long)C6 * 64 + (long)C7 * 128 + (long)C8 * 256 + (long)C9 * 512 + (long)C10 * 1024 + (long)C11 * 2048 + (long)C12 * 4096 + (long)C13 * 8192 + (long)C14 * 16384 + (long)C15 * 32768 + (long)C16 * 65536 + (long)C17 * 131072 + (long)C18 * 262144 + (long)C19 * 524288 + (long)C20 * 1048576 + (long)C21 * 2097152 + (long)C22 * 4194304 + (long)C23 * 8388608 + (long)C24 * 16777216 + (long)C25 * 33554432 + (long)C26 * 67108864 + (long)C27 * 134217728 + (long)C28 * 268435456 + (long)C29 * 536870912 + (long)C30 * 1073741824 + (long)C31 * 2147483648 + (long)C32 * 4294967296 + (long)C33 * 8589934592 + (long)C34 * 17179869184 + (long)C35 * 34359738368 + (long)C36 * 68719476736 + (long)C37 * 137438953472 + (long)C38 * 274877906944 + (long)C39 * 549755813888 + (long)C40 * 1 + (long)C41 * 2 + (long)C42 * 4 + (long)C43 * 8 + (long)C44 * 16 + (long)C45 * 32 + (long)C46 * 64 + (long)C47 * 128 + (long)C48 * 256 + (long)C49 * 512 + (long)C50 * 1024 + (long)C51 * 2048 + (long)C52 * 4096 + (long)C53 * 8192 + (long)C54 * 16384 + (long)C55 * 32768 + (long)C56 * 65536 + (long)C57 * 131072 + (long)C58 * 262144 + (long)C59 * 524288 + (long)C60 * 1048576 + (long)C61 * 2097152 + (long)C62 * 4194304 + (long)C63 * 8388608 + (long)C64 * 16777216 + (long)C65 * 33554432 + (long)C66 * 67108864 + (long)C67 * 134217728;\n"
                      "}\n",
            .reason = NULL,
            .expected = INT64_C(74473603987983),
        },
        {
            // An integer the simple condition mustn't take: `08` is no octal number (clang's error).
            .name = "a condition with an octal number's digit 8",
            .header = "#define X 1\n",
            .big_tail = "\n",
            .source = "#include <lazy.h>\n#if 08 == 8\nlong v = 1;\n#endif\nlong run(long v)\n{\n    return v;\n}\n",
            .reason = "a directive's expression the front doesn't take",
        },
        {
            // A splice inside a name in a condition (clang reads `defined X`): no line the front takes, as anywhere
            // else; the simple reading mustn't take the splice for white space.
            .name = "a condition with a splice inside a name",
            .header = "#define X 1\n",
            .big_tail = "\n",
            .source = "#include <lazy.h>\n#if defi\\\nned X\nlong v = 1;\n#endif\nlong run(long v)\n{\n    return v;\n}\n",
            .reason = "a line splice inside a token",
        },
        {
            // #if's integers are intmax_t and uintmax_t (C17 6.10.1, #4204): an unsuffixed constant is signed unless it
            // is past INTMAX_MAX, one with a `u` is unsigned, whatever type it has outside #if. An unsuffixed
            // hexadecimal or octal constant past INT_MAX that fits unsigned int (0xffffffff, 037777777777) is signed
            // here, its complement and its negation negative. Each base at 2^31, 2^32 and 2^63; u, l and ll suffixes;
            // ~, unary -, shifts, / and %, comparisons and ?:; signed and unsigned operands together (never a negative
            // one converted, which clang warns of and the path leaves); macros of one such number; the simple reading's
            // lines; an #elif chain. clang 23.1 gives 317031677982420 at -O0 and at -O2 with -fwrapv, and under its
            // undefined-behaviour sanitizer, as the full path does.
            .name = "conditions' integers as intmax_t and uintmax_t",
            .header = "#define X 1\n",
            .big_tail = "\n",
            .source = "#include <lazy.h>\n"
                      "#define UMAX32 0xffffffff\n"
                      "#define UMAX32U 0xffffffffu\n"
                      "#if ~0xffffffff < 0\n"
                      "#define C0 1\n"
                      "#else\n"
                      "#define C0 0\n"
                      "#endif\n"
                      "#if ~0XFFFFFFFF < 0\n"
                      "#define C1 1\n"
                      "#else\n"
                      "#define C1 0\n"
                      "#endif\n"
                      "#if ~0x7fffffff < 0\n"
                      "#define C2 1\n"
                      "#else\n"
                      "#define C2 0\n"
                      "#endif\n"
                      "#if ~0x80000000 < 0\n"
                      "#define C3 1\n"
                      "#else\n"
                      "#define C3 0\n"
                      "#endif\n"
                      "#if ~0x80000000u < 0\n"
                      "#define C4 1\n"
                      "#else\n"
                      "#define C4 0\n"
                      "#endif\n"
                      "#if ~0xffffffffU < 0\n"
                      "#define C5 1\n"
                      "#else\n"
                      "#define C5 0\n"
                      "#endif\n"
                      "#if ~0xffffffffl < 0\n"
                      "#define C6 1\n"
                      "#else\n"
                      "#define C6 0\n"
                      "#endif\n"
                      "#if ~0xffffffffLL < 0\n"
                      "#define C7 1\n"
                      "#else\n"
                      "#define C7 0\n"
                      "#endif\n"
                      "#if ~0xffffffffull < 0\n"
                      "#define C8 1\n"
                      "#else\n"
                      "#define C8 0\n"
                      "#endif\n"
                      "#if ~037777777777 < 0\n"
                      "#define C9 1\n"
                      "#else\n"
                      "#define C9 0\n"
                      "#endif\n"
                      "#if ~020000000000 < 0\n"
                      "#define C10 1\n"
                      "#else\n"
                      "#define C10 0\n"
                      "#endif\n"
                      "#if ~037777777777u < 0\n"
                      "#define C11 1\n"
                      "#else\n"
                      "#define C11 0\n"
                      "#endif\n"
                      "#if ~4294967295 < 0\n"
                      "#define C12 1\n"
                      "#else\n"
                      "#define C12 0\n"
                      "#endif\n"
                      "#if ~2147483648 < 0\n"
                      "#define C13 1\n"
                      "#else\n"
                      "#define C13 0\n"
                      "#endif\n"
                      "#if ~4294967295u < 0\n"
                      "#define C14 1\n"
                      "#else\n"
                      "#define C14 0\n"
                      "#endif\n"
                      "#if -0xffffffff < 0\n"
                      "#define C15 1\n"
                      "#else\n"
                      "#define C15 0\n"
                      "#endif\n"
                      "#if -0x80000000 < 0\n"
                      "#define C16 1\n"
                      "#else\n"
                      "#define C16 0\n"
                      "#endif\n"
                      "#if -0x80000000u < 0\n"
                      "#define C17 1\n"
                      "#else\n"
                      "#define C17 0\n"
                      "#endif\n"
                      "#if -020000000000 < 0\n"
                      "#define C18 1\n"
                      "#else\n"
                      "#define C18 0\n"
                      "#endif\n"
                      "#if -0x7fffffffffffffff < 0\n"
                      "#define C19 1\n"
                      "#else\n"
                      "#define C19 0\n"
                      "#endif\n"
                      "#if ~0x7fffffffffffffff < 0\n"
                      "#define C20 1\n"
                      "#else\n"
                      "#define C20 0\n"
                      "#endif\n"
                      "#if ~0x8000000000000000 < 0\n"
                      "#define C21 1\n"
                      "#else\n"
                      "#define C21 0\n"
                      "#endif\n"
                      "#if -0x8000000000000000 < 0\n"
                      "#define C22 1\n"
                      "#else\n"
                      "#define C22 0\n"
                      "#endif\n"
                      "#if (0x80000000u << 32) < 0\n"
                      "#define C23 1\n"
                      "#else\n"
                      "#define C23 0\n"
                      "#endif\n"
                      "#if (-0xffffffff >> 4) < 0\n"
                      "#define C24 1\n"
                      "#else\n"
                      "#define C24 0\n"
                      "#endif\n"
                      "#if (-0x80000000 >> 1) == -0x40000000\n"
                      "#define C25 1\n"
                      "#else\n"
                      "#define C25 0\n"
                      "#endif\n"
                      "#if -0xffffffff / 2 < 0\n"
                      "#define C26 1\n"
                      "#else\n"
                      "#define C26 0\n"
                      "#endif\n"
                      "#if -0xffffffff % 0x80000000 < 0\n"
                      "#define C27 1\n"
                      "#else\n"
                      "#define C27 0\n"
                      "#endif\n"
                      "#if -0xffffffff % 7 == -3\n"
                      "#define C28 1\n"
                      "#else\n"
                      "#define C28 0\n"
                      "#endif\n"
                      "#if 0x80000000u / 0x80000000 == 1\n"
                      "#define C29 1\n"
                      "#else\n"
                      "#define C29 0\n"
                      "#endif\n"
                      "#if (0 - 0xffffffff) < 0\n"
                      "#define C30 1\n"
                      "#else\n"
                      "#define C30 0\n"
                      "#endif\n"
                      "#if (0 - 0xffffffffu) < 0\n"
                      "#define C31 1\n"
                      "#else\n"
                      "#define C31 0\n"
                      "#endif\n"
                      "#if 0x80000000 - 0x80000001 < 0\n"
                      "#define C32 1\n"
                      "#else\n"
                      "#define C32 0\n"
                      "#endif\n"
                      "#if 0x80000000u - 0x80000001 < 0\n"
                      "#define C33 1\n"
                      "#else\n"
                      "#define C33 0\n"
                      "#endif\n"
                      "#if (1 ? -1 : 0x80000000) < 0\n"
                      "#define C34 1\n"
                      "#else\n"
                      "#define C34 0\n"
                      "#endif\n"
                      "#if (0xffffffff ^ ~0) < 0\n"
                      "#define C35 1\n"
                      "#else\n"
                      "#define C35 0\n"
                      "#endif\n"
                      "#if (~0xffffffff & ~0) < 0\n"
                      "#define C36 1\n"
                      "#else\n"
                      "#define C36 0\n"
                      "#endif\n"
                      "#if UMAX32 > 0x7fffffff\n"
                      "#define C37 1\n"
                      "#else\n"
                      "#define C37 0\n"
                      "#endif\n"
                      "#if ~UMAX32 < 0\n"
                      "#define C38 1\n"
                      "#else\n"
                      "#define C38 0\n"
                      "#endif\n"
                      "#if ~UMAX32U < 0\n"
                      "#define C39 1\n"
                      "#else\n"
                      "#define C39 0\n"
                      "#endif\n"
                      "#if 0x80000000 > 2147483647\n"
                      "#define C40 1\n"
                      "#else\n"
                      "#define C40 0\n"
                      "#endif\n"
                      "#if 0xffffffffu == 4294967295\n"
                      "#define C41 1\n"
                      "#else\n"
                      "#define C41 0\n"
                      "#endif\n"
                      "#if !0x80000000 == 0\n"
                      "#define C42 1\n"
                      "#else\n"
                      "#define C42 0\n"
                      "#endif\n"
                      "#if 0x80000000 >= 020000000000\n"
                      "#define C43 1\n"
                      "#else\n"
                      "#define C43 0\n"
                      "#endif\n"
                      "#if ~0x80000000u < 0\n"
                      "#define CHAIN 1\n"
                      "#elif ~0x80000000 > 0\n"
                      "#define CHAIN 2\n"
                      "#elif -0xffffffff < 0\n"
                      "#define CHAIN 3\n"
                      "#else\n"
                      "#define CHAIN 4\n"
                      "#endif\n"
                      "long run(long v)\n"
                      "{\n"
                      "    return v + CHAIN * 100000000000000L + (long)C0 * 1 + (long)C1 * 2 + (long)C2 * 4 + (long)C3 * 8 + (long)C4 * 16 + (long)C5 * 32 + (long)C6 * 64 + (long)C7 * 128 + (long)C8 * 256 + (long)C9 * 512 + (long)C10 * 1024 + (long)C11 * 2048 + (long)C12 * 4096 + (long)C13 * 8192 + (long)C14 * 16384 + (long)C15 * 32768 + (long)C16 * 65536 + (long)C17 * 131072 + (long)C18 * 262144 + (long)C19 * 524288 + (long)C20 * 1048576 + (long)C21 * 2097152 + (long)C22 * 4194304 + (long)C23 * 8388608 + (long)C24 * 16777216 + (long)C25 * 33554432 + (long)C26 * 67108864 + (long)C27 * 134217728 + (long)C28 * 268435456 + (long)C29 * 536870912 + (long)C30 * 1073741824 + (long)C31 * 2147483648 + (long)C32 * 4294967296 + (long)C33 * 8589934592 + (long)C34 * 17179869184 + (long)C35 * 34359738368 + (long)C36 * 68719476736 + (long)C37 * 137438953472 + (long)C38 * 274877906944 + (long)C39 * 549755813888 + (long)C40 * 1099511627776 + (long)C41 * 2199023255552 + (long)C42 * 4398046511104 + (long)C43 * 8796093022208;\n"
                      "}\n",
            .reason = NULL,
            .expected = INT64_C(317031677982420),
        },
        {
            // #4204's line, and the same as an #elif: tape gave 2, clang 1.
            .name = "a condition's unsuffixed hexadecimal complement, negative",
            .header = "#define X 1\n",
            .big_tail = "\n",
            .source = "#include <lazy.h>\n#if ~0xffffffff < 0\n#define A 1\n#else\n#define A 2\n#endif\n#if 0\n#define B 3\n#elif ~0xffffffff < 0\n#define B 10\n#else\n#define B 20\n#endif\n"
                      "long run(long v)\n{\n    return v + A + B;\n}\n",
            .reason = NULL,
            .expected = 16,
        },
        {
            // Plans whose expansion holds a # of a marker, a __LINE__ and a __FILE__, each made at the use (#3743:
            // glibc's assert, which Zydis's ZYAN_ASSERT wraps): its GNU and ISO forms through wrappers, a variadic one,
            // a __LINE__ alone; the system header's made where lazy_big.h uses it (its own #line) and used again in the
            // unit's file; uses over several lines (the line is the `)`'s) and a splice before the `)`; a string and a
            // character with escapes and a comment in the argument; an argument with a macro's name and one with a
            // lazy macro the lexer made its one token, which the engine expands (what # spells is their expansion);
            // #line between uses; a __LINE__ pasted through a second macro and a # of more than a marker, which no
            // plan takes. clang 23.1 gives 742523013 at -O0 and at -O2 with -fwrapv, and under its undefined-behaviour
            // sanitizer.
            .name = "plans whose expansion holds a # of a marker, a __LINE__ and a __FILE__",
            .header = "#define SYS_ONE 1\n"
                      "#define SYS_ASSERT(e) ((e) ? (void) 0 : note (#e, __FILE__, __LINE__))\n",
            .big_tail = "#line 1 \"lazy_big.h\"\n"
                        "static void big_check(long x)\n"
                        "{\n"
                        "    SYS_ASSERT(x > 7);\n"
                        "    SYS_ASSERT(x ==\n"
                        "               3);\n"
                        "}\n",
            .source = "#line 1 \"unit.c\"\n"
                      "static unsigned long acc;\n"
                      "static long hits;\n"
                      "static void note(const char* e, const char* f, unsigned l)\n"
                      "{\n"
                      "    for (const char* p = e; *p != 0; p++)\n"
                      "    {\n"
                      "        acc = acc * 31u + (unsigned char)*p;\n"
                      "    }\n"
                      "    for (const char* p = f; *p != 0; p++)\n"
                      "    {\n"
                      "        acc = acc * 37u + (unsigned char)*p;\n"
                      "    }\n"
                      "    acc = acc * 41u + l;\n"
                      "    hits += 1;\n"
                      "}\n"
                      "#define MY_ASSERT(expr) ((void) sizeof ((expr) ? 1 : 0), __extension__ ({ if (expr) ; else note (#expr, __FILE__, __LINE__); }))\n"
                      "#define ISO_ASSERT(expr) ((expr) ? (void) (0) : note (#expr, __FILE__, __LINE__))\n"
                      "#define ZA(c) MY_ASSERT(c)\n"
                      "#define ZI(c) ISO_ASSERT(c)\n"
                      "#define AV(...) ((__VA_ARGS__) ? (void) 0 : note (#__VA_ARGS__, __FILE__, __LINE__))\n"
                      "#define HERE(x) note (\"\", __FILE__, __LINE__ + (x))\n"
                      "#define CAT(a, b) a ## b\n"
                      "#define XCAT(a, b) CAT(a, b)\n"
                      "#define PL(c) note (#c, \"\", (unsigned) XCAT(0x, __LINE__))\n"
                      "#define ONE 1\n"
                      "#include <lazy.h>\n"
                      "#include <lazy_big.h>\n"
                      "#if SYS_ONE\n"
                      "#define SEEN 1\n"
                      "#endif\n"
                      "long run(long x)\n"
                      "{\n"
                      "    SYS_ASSERT(x < 0);\n"
                      "    ZA(x > 100);\n"
                      "    ZA( x   ==\n"
                      "        7 );\n"
                      "    ZA(\"a \\\"quoted\\\" \\\\ string\"[0] == 'b');\n"
                      "    ZA('\\'' == x);\n"
                      "    ZA(x /* a comment */ + 1 == 0);\n"
                      "    ZA(x == ONE);\n"
                      "    ZA(x == SYS_ONE);\n"
                      "    ZA(x \\\n"
                      "       > 1000);\n"
                      "    ZA(x > 1001 \\\n"
                      "      );\n"
                      "    ZI(x < 0);\n"
                      "    ZI(x == 6 ||\n"
                      "       x == 7\n"
                      "      );\n"
                      "    AV((void) 0, x + 1 == 0);\n"
                      "    HERE(2);\n"
                      "    PL(x < 0);\n"
                      "    big_check(x);\n"
                      "#line 500 \"other.c\"\n"
                      "    ZA(x < -1);\n"
                      "    ZI(x < -2);\n"
                      "#undef ZA\n"
                      "#define ZA(c) ISO_ASSERT(c && 1)\n"
                      "    ZA(x < 3);\n"
                      "    return (long) (acc % 1000000007u) + hits + SEEN;\n"
                      "}\n",
            .expected = 742523013,
        },
        {
            // A line in a run that starts with `#define` and goes on with a letter is no #define (clang: an invalid
            // directive), which the run mustn't take for one.
            .name = "a system header's run of #define lines with a #defineX in it",
            .header = "#define A1 1\n#defineX 2\n#define A2 2\n",
            .big_tail = "\n",
            .source = "#include <lazy.h>\nlong run(long v)\n{\n    return v + A1;\n}\n",
            .reason = "a directive the front doesn't take",
        },
        {
            // A body right after an object-like macro's name: clang's warning (C99 wants white space there), which the
            // line's read at once says, unused as it is.
            .name = "a system header's object-like macro with its body right after its name",
            .header = "#define NOSPACE+3\n",
            .big_tail = "\n",
            .source = "#include <lazy.h>\nlong run(long v)\n{\n    return v;\n}\n",
            .reason = "an object-like macro's name without white space after it",
        },
        {
            // A splice right after an object-like macro's name joins the next line's bytes to it (JOINED4): read at
            // once, and a splice inside a token is no line the front takes.
            .name = "a system header's object-like macro whose name a splice joins to the next line",
            .header = "#define JOINED\\\n4 5\n",
            .big_tail = "\n",
            .source = "#include <lazy.h>\nlong run(long v)\n{\n    return v;\n}\n",
            .reason = "a line splice inside a token",
        },
        {
            // A line no deferral may take, whose logical line goes on past a newline that ends no line: a block comment
            // over two lines. Read at once, as before: a scan that ended the line at that newline would leave the rest
            // to be read as code.
            .name = "a system header's function-like macro whose line goes on past a comment's newline",
            .header = "#define CMT(x) ((x) /* a comment\n   over two lines */ + 1)\n",
            .big_tail = "\n",
            .source = "#include <lazy.h>\nlong run(long v)\n{\n    return CMT(v);\n}\n",
            .reason = NULL,
            .expected = 6,
        },
        {
            // (A backslash with a space before its newline is a splice to clang, which the front doesn't take: a scan
            // that took the newline for the line's end would leave ` + 2)` to be read as code, for another reason.)
            .name = "a system header's function-like macro whose backslash and newline are apart",
            .header = "#define BSS(x) ((x) \\ \n + 2)\n",
            .big_tail = "\n",
            .source = "#include <lazy.h>\nlong run(long v)\n{\n    return v;\n}\n",
            .reason = "a backslash and its newline apart",
        },
        {
            .name = "a system header's function-like macro defined again with another body in the unit's file",
            .header = "#define TWICE(x) ((x) + (x))\n",
            .big_tail = "\n",
            .source = "#include <lazy.h>\n#define TWICE(x) ((x) * 2)\nlong run(long x)\n{\n    return TWICE(x);\n}\n",
            .reason = "a macro redefined",
        },
        {
            .name = "a system header's function-like macro used with an argument too few",
            .header = "\n",
            .big_tail = "#define PAIR(a, b) ((a) + (b))\n",
            .source = "#include <lazy_big.h>\nlong run(long x)\n{\n    return PAIR(x);\n}\n",
            .reason = "",
        },
        {
            .name = "a system header's unused function-like macro whose # stringifies no parameter",
            .header = "#define QUOTE(x) #y\n",
            .big_tail = "\n",
            .source = "#include <lazy.h>\nlong run(long x)\n{\n    return x;\n}\n",
            .reason = "a macro's body the front doesn't take",
        },
    };
    char root[512];
    char header_path[640];
    char big_path[640];
    static char big[70000];
    const int root_length = snprintf(root, sizeof(root), "%s/buster_tape_test_%ld_lazy", directory, (long)getpid());
    bool ok = root_length > 0 && (size_t)root_length < sizeof(root) - 64u && mkdir(root, 0700) == 0;
    (void)snprintf(header_path, sizeof(header_path), "%s/lazy.h", root);
    (void)snprintf(big_path, sizeof(big_path), "%s/lazy_big.h", root);
    if (!ok)
    {
        fprintf(stderr, "test-tape: lazy macros: their directory can't be made under %s\n", directory);
    }
    const char* const search[1] = { root };
    static const uint8_t system[2] = { 1, 0 };
    for (uint32_t i = 0; i < sizeof(units) / sizeof(units[0]) && ok; i += 1)
    {
        const TapeTestLazyUnit* const unit = units + i;
        const uint64_t tail = strlen(unit->big_tail);
        uint64_t length = tape_test_filler(big, 66000u);
        memcpy(big + length, unit->big_tail, tail);
        length += tail;
        bool passed = tape_test_write(header_path, unit->header, strlen(unit->header)) && tape_test_write(big_path, big, length) &&
                      tape_test_write(paths->source, unit->source, strlen(unit->source));
        tape_test_directories = search;
        tape_test_directory_count = 1;
        tape_test_directory_system = system + unit->project_header;
        if (passed && unit->reason == NULL)
        {
            uint64_t size = 0;
            uint8_t* const object = tape_test_objects(paths, unit->name, &size);
            passed = object != NULL && tape_test_call(object, size, unit->name, 5, unit->expected);
            free(object);
        }
        else if (passed)
        {
            const char* bail = NULL;
            const int status = tape_test_compile(paths, 0, 0, &bail);
            passed = status == 1 && bail != NULL && access(paths->object, F_OK) != 0 && strstr(bail, unit->reason) != NULL;
            if (!passed)
            {
                fprintf(stderr, "test-tape: %s: the path answered %d (%s)\n", unit->name, status, bail != NULL ? bail : "no reason");
            }
        }
        tape_test_directories = NULL;
        tape_test_directory_count = 0;
        tape_test_directory_system = NULL;
        ok = ok && passed;
    }
    (void)unlink(header_path);
    (void)unlink(big_path);
    (void)rmdir(root);
    return ok;
}

// A unit of BUSTER_TAPE_TEST_FUNCTIONS functions, each of one of four shapes, and a `run` that folds their results:
// some sixty thousand tokens, so that the windows of the path's own size are crossed many times. Returns the text's
// length and gives the result `run(argument)` must have, computed here the way the text computes it.
static uint64_t tape_test_generate(char* text, uint64_t capacity, int64_t argument, int64_t* expected)
{
    uint64_t length = 0;
    uint64_t folded = 0;
    for (uint32_t i = 0; i < BUSTER_TAPE_TEST_FUNCTIONS && length + 512u < capacity; i += 1)
    {
        const uint64_t x = (uint64_t)argument + i;
        uint64_t value = 0;
        switch (i % 4u)
        {
            case 0:
            {
                length += (uint64_t)snprintf(text + length, capacity - length, "static unsigned long f%u(unsigned long x)\n{\n    return x * %uul + (x >> 3) + %uul;\n}\n", i, i * 2u + 1u, i);
                value = x * (i * 2u + 1u) + (x >> 3) + i;
                break;
            }
            case 1:
            {
                length += (uint64_t)snprintf(text + length, capacity - length,
                                             "static unsigned long f%u(unsigned long x)\n{\n    unsigned long r = %uul;\n    for (unsigned long k = 0; k < 5; k += 1)\n    {\n        r = r * 31 + (x ^ k);\n    }\n    return r;\n}\n",
                                             i, i);
                value = i;
                for (uint64_t k = 0; k < 5; k += 1)
                {
                    value = value * 31u + (x ^ k);
                }
                break;
            }
            case 2:
            {
                length += (uint64_t)snprintf(text + length, capacity - length,
                                             "static unsigned long f%u(unsigned long x)\n{\n    unsigned long a[4] = { x, x + 1, %uul, 7 };\n    if (x & 1)\n    {\n        a[2] += a[0];\n    }\n    else\n    {\n        a[3] *= a[1];\n    }\n    return a[2] ^ a[3];\n}\n",
                                             i, i);
                const uint64_t third = (x & 1u) != 0 ? i + x : i;
                const uint64_t fourth = (x & 1u) != 0 ? 7u : 7u * (x + 1u);
                value = third ^ fourth;
                break;
            }
            default:
            {
                length += (uint64_t)snprintf(text + length, capacity - length,
                                             "struct S%u\n{\n    unsigned long low;\n    unsigned int high;\n};\nstatic unsigned long f%u(unsigned long x)\n{\n    struct S%u s = { x, %uu };\n    struct S%u* p = &s;\n    p->high += (unsigned int)x;\n    return p->low - p->high;\n}\n",
                                             i, i, i, i, i);
                value = x - (uint64_t)(uint32_t)(i + (uint32_t)x);
                break;
            }
        }
        folded = folded * 1099511628211u + value;
    }
    length += (uint64_t)snprintf(text + length, capacity - length, "long run(long x)\n{\n    unsigned long r = 0;\n");
    for (uint32_t i = 0; i < BUSTER_TAPE_TEST_FUNCTIONS && length + 128u < capacity; i += 1)
    {
        length += (uint64_t)snprintf(text + length, capacity - length, "    r = r * 1099511628211ul + f%u((unsigned long)x + %uul);\n", i, i);
    }
    length += (uint64_t)snprintf(text + length, capacity - length, "    return (long)r;\n}\n");
    *expected = (int64_t)folded;
    return length;
}

// Homes' census (#3820): a unit whose functions take a local's address through a run of one to five parentheses
// (`&(((v)))`, `(&(u))[0]`, which keep v and u from homes) or read an element or a member through one
// (`&((base + 2))[0]`, which leaves base its home, as Lua's `&((base + i)->val)` does, and `&(n)->second`, `&(m)[2]`, as
// its `&(ra)->val`), each after 0 to 63 empty statements: the & and its name fall at every lane of the scan's blocks
// of 64 tokens and across their edges. A name the census misses would be a home whose address is taken, which leaves
// the path. Returns the text's length and gives the result `run(argument)` must have.
#define BUSTER_TAPE_TEST_CENSUS_PLACES 64u
#define BUSTER_TAPE_TEST_CENSUS_FUNCTIONS (BUSTER_TAPE_TEST_CENSUS_PLACES * 7u)
static uint64_t tape_test_census_unit(char* text, uint64_t capacity, int64_t argument, int64_t* expected)
{
    static const int64_t table[4] = { 3, 5, 7, 11 };
    char semis[BUSTER_TAPE_TEST_CENSUS_PLACES];
    memset(semis, ';', sizeof(semis));
    uint64_t length = (uint64_t)snprintf(text, capacity, "long table[4] = { 3, 5, 7, 11 };\nstruct pair\n{\n    long first;\n    long second;\n};\nstruct pair pairs[2] = { { 13, 17 }, { 19, 23 } };\n");
    uint64_t folded = 0;
    for (uint32_t place = 0; place < BUSTER_TAPE_TEST_CENSUS_PLACES && length + 1024u < capacity; place += 1)
    {
        const int64_t x = argument + place;
        for (uint32_t parens = 1; parens <= 5; parens += 1)
        {
            length += (uint64_t)snprintf(text + length, capacity - length, "static long a%u_%u(long x)\n{\n    long v = x;\n    %.*s\n    long* p = &%.*sv%.*s;\n    *p += %u;\n    v += 2;\n    return v * 3 + v;\n}\n",
                                         place, parens, (int)place, semis, (int)parens, "(((((", (int)parens, ")))))", place);
            folded = folded * 1099511628211u + (uint64_t)(4 * (x + place + 2));
        }
        length += (uint64_t)snprintf(text + length, capacity - length,
                                     "static long b%u(long x)\n{\n    long* base = table;\n    %.*s\n    long* q = &((base + (x & 1)))[0];\n    long w = *&((((base + 2))))[0];\n    return *q + w + base[3] + base[0];\n}\n", place,
                                     (int)place, semis);
        folded = folded * 1099511628211u + (uint64_t)(table[x & 1] + 7 + 11 + 3);
        length += (uint64_t)snprintf(text + length, capacity - length,
                                     "static long c%u(long x)\n{\n    struct pair* n = pairs + (x & 1);\n    long* m = table;\n    long u = x;\n    %.*s\n    long* f = &(n)->second;\n    long* g = &(m)[2 + (x & 1)];\n    long y = (&(u))[0] + u;\n    return *f + *g + n->first + m[0] + y + u;\n}\n",
                                     place, (int)place, semis);
        folded = folded * 1099511628211u + (uint64_t)(((x & 1) != 0 ? 23 + 11 + 19 + 3 : 17 + 7 + 13 + 3) + 3 * x);
    }
    length += (uint64_t)snprintf(text + length, capacity - length, "long run(long x)\n{\n    unsigned long r = 0;\n");
    for (uint32_t place = 0; place < BUSTER_TAPE_TEST_CENSUS_PLACES && length + 512u < capacity; place += 1)
    {
        for (uint32_t parens = 1; parens <= 5; parens += 1)
        {
            length += (uint64_t)snprintf(text + length, capacity - length, "    r = r * 1099511628211ul + (unsigned long)a%u_%u(x + %u);\n", place, parens, place);
        }
        length += (uint64_t)snprintf(text + length, capacity - length, "    r = r * 1099511628211ul + (unsigned long)b%u(x + %u);\n", place, place);
        length += (uint64_t)snprintf(text + length, capacity - length, "    r = r * 1099511628211ul + (unsigned long)c%u(x + %u);\n", place, place);
    }
    length += (uint64_t)snprintf(text + length, capacity - length, "    return (long)r;\n}\n");
    *expected = (int64_t)folded;
    return length;
}

// The homes the function `name`'s prologue shows (#3743): `taken`, the registers it pushes after rbp (rbx, r12 to r15,
// in that order), and `chosen`, those with the names the census chose that no declaration took, whose pushes the
// function's end made one nop (tape_cc_homes_trim). False where the object has no such function or its prologue reads
// as neither.
static bool tape_test_homes(const uint8_t* object, uint64_t size, const char* name, uint32_t* chosen, uint32_t* taken)
{
    static const uint8_t pushes[9] = { 0x53, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57 };
    static const uint8_t push_bytes[6] = { 0, 1, 3, 5, 7, 9 };
    // A nop's length by its first bytes: 90; 66 90; 0f 1f 00; 0f 1f 40; 0f 1f 44; 66 0f 1f 44; 0f 1f 80; 0f 1f 84; 66 0f 1f 84.
    static const uint8_t nops[9][4] = { { 0x90 }, { 0x66, 0x90 }, { 0x0f, 0x1f, 0x00 }, { 0x0f, 0x1f, 0x40 }, { 0x0f, 0x1f, 0x44 }, { 0x66, 0x0f, 0x1f, 0x44 }, { 0x0f, 0x1f, 0x80 }, { 0x0f, 0x1f, 0x84 }, { 0x66, 0x0f, 0x1f, 0x84 } };
    static const uint8_t nop_prefix[9] = { 1, 2, 3, 3, 3, 4, 3, 3, 4 };
    bool result = false;
    Elf64_Sym symbol;
    Elf64_Ehdr header;
    if (tape_test_function_symbol(object, size, name, &symbol) && size >= sizeof(header))
    {
        memcpy(&header, object, sizeof(header));
        Elf64_Shdr section;
        memset(&section, 0, sizeof(section));
        if (symbol.st_shndx < header.e_shnum && header.e_shoff <= size && (size - header.e_shoff) / sizeof(Elf64_Shdr) > symbol.st_shndx)
        {
            memcpy(&section, object + header.e_shoff + symbol.st_shndx * sizeof(Elf64_Shdr), sizeof(section));
        }
        const bool readable = section.sh_offset <= size && size - section.sh_offset >= section.sh_size && symbol.st_value <= section.sh_size && section.sh_size - symbol.st_value >= 20u;
        const uint8_t* const code = object + section.sh_offset + symbol.st_value;
        if (readable && code[0] == 0x55 && code[1] == 0x48 && code[2] == 0x89 && code[3] == 0xe5)
        {
            uint32_t kept = 0;
            for (uint32_t homes = 1; homes <= 5; homes += 1)
            {
                kept = memcmp(code + 4, pushes, push_bytes[homes]) == 0 ? homes : kept;
            }
            const uint8_t* const after = code + 4 + push_bytes[kept];
            uint32_t gap = 0;
            for (uint32_t n = 0; n < 9; n += 1)
            {
                gap = memcmp(after, nops[n], nop_prefix[n]) == 0 ? n + 1u : gap;
            }
            uint32_t all = UINT32_MAX;
            for (uint32_t homes = 0; homes <= 5; homes += 1)
            {
                all = push_bytes[homes] == push_bytes[kept] + gap ? homes : all;
            }
            // The frame's `sub rsp, imm32` follows the saves.
            result = all != UINT32_MAX && after[gap] == 0x48 && after[gap + 1u] == 0x81 && after[gap + 2u] == 0xec;
            *chosen = all;
            *taken = kept;
        }
    }
    return result;
}

// The census's rules by the homes they leave (#3743): a unit of functions and, for each, the names its census must
// choose and the registers its declarations must take. A rule that only loses a home or wastes one (the name it
// chose takes none) breaks no code, so the prologues are read. At each of 64 places (0 to 63 empty statements before
// the tokens, so they fall at every lane of the scan's blocks and across their edges): a binary & (`a & b`, whose
// token two before b ends an operand) takes no address; `struct pair s` is a record's object, by the token two
// before it; `&(n)->second` leaves n its home, by the token two after it. Once: a name named twice is no candidate
// and one named three times is; a body that calls setjmp has no homes; an object of a typedef's type no register holds
// and a parameter of such a type are not chosen; a body of 260 names counts its first 16 (main read 260 left as 4
// lanes, #3743); and of six candidates the five named most are chosen wherever the
// sixth is declared (its alignment lets it take no home, so choosing it shows as a save cut), and of eighteen (more
// than a vector of keys).
typedef struct TapeTestCensusRule TapeTestCensusRule;
struct TapeTestCensusRule
{
    const char* name;
    const char* text;
    uint32_t chosen;
    uint32_t taken;
};

#define BUSTER_TAPE_TEST_CENSUS_RULES 8u
static const TapeTestCensusRule tape_test_census_rules[BUSTER_TAPE_TEST_CENSUS_RULES] = {
    { "twice", "long twice(long x)\n{\n    long t = x;\n    return t;\n}\n", 0, 0 },
    { "thrice", "long thrice(long x)\n{\n    long t = x;\n    t += 1;\n    return t;\n}\n", 1, 1 },
    { "jumps", "int setjmp(void*);\nlong jumps(long x)\n{\n    long v = x;\n    v += 1;\n    v += 2;\n    return v + setjmp((void*)0);\n}\n", 0, 0 },
    { "typed", "typedef double real;\nlong typed(long x)\n{\n    real d = (real)x;\n    d += 1;\n    d += 2;\n    return (long)d;\n}\n", 0, 0 },
    { "parameter", "long parameter(double d, long x)\n{\n    long r = (long)(d + d + d + d);\n    return r + x;\n}\n", 0, 0 },
    { "most_first",
      "long most_first(long x)\n{\n    _Alignas(16) long rare = x;\n    long a = x;\n    long b = x;\n    long c = x;\n    long d = x;\n    long e = x;\n"
      "    a += 1; a += 2; a += 3; a += 4;\n    b += 1; b += 2; b += 3; b += 4;\n    c += 1; c += 2; c += 3; c += 4;\n    d += 1; d += 2; d += 3; d += 4;\n    e += 1; e += 2; e += 3; e += 4;\n"
      "    rare += 1;\n    return a + b + c + d + e + rare;\n}\n", 5, 5 },
    { "most_last",
      "long most_last(long x)\n{\n    long a = x;\n    long b = x;\n    long c = x;\n    long d = x;\n    long e = x;\n    _Alignas(16) long rare = x;\n"
      "    rare += 1;\n    a += 1; a += 2; a += 3; a += 4;\n    b += 1; b += 2; b += 3; b += 4;\n    c += 1; c += 2; c += 3; c += 4;\n    d += 1; d += 2; d += 3; d += 4;\n    e += 1; e += 2; e += 3; e += 4;\n"
      "    return a + b + c + d + e + rare;\n}\n", 5, 5 },
    { "most_of_many",
      "long most_of_many(long x)\n{\n"
      "    _Alignas(16) long q0 = x;\n    _Alignas(16) long q1 = x;\n    _Alignas(16) long q2 = x;\n    _Alignas(16) long q3 = x;\n"
      "    _Alignas(16) long q4 = x;\n    _Alignas(16) long q5 = x;\n    _Alignas(16) long q6 = x;\n    _Alignas(16) long q7 = x;\n"
      "    _Alignas(16) long q8 = x;\n    _Alignas(16) long q9 = x;\n    _Alignas(16) long q10 = x;\n    _Alignas(16) long q11 = x;\n"
      "    _Alignas(16) long q12 = x;\n"
      "    long a = x;\n    long b = x;\n    long c = x;\n    long d = x;\n    long e = x;\n"
      "    q0 += 1; q1 += 1; q2 += 1; q3 += 1; q4 += 1; q5 += 1; q6 += 1; q7 += 1; q8 += 1; q9 += 1; q10 += 1; q11 += 1; q12 += 1;\n"
      "    a += 1; a += 2; a += 3; a += 4;\n    b += 1; b += 2; b += 3; b += 4;\n    c += 1; c += 2; c += 3; c += 4;\n    d += 1; d += 2; d += 3; d += 4;\n    e += 1; e += 2; e += 3; e += 4;\n"
      "    return a + b + c + d + e + q0 + q1 + q2 + q3 + q4 + q5 + q6 + q7 + q8 + q9 + q10 + q11 + q12;\n}\n", 5, 5 },
};

// The rules' unit: the text's length. Its functions at the places are binary%u (a and b homes), tagged%u (p a home)
// and member%u (n a home).
static uint64_t tape_test_census_rules_unit(char* text, uint64_t capacity)
{
    char semis[BUSTER_TAPE_TEST_CENSUS_PLACES];
    memset(semis, ';', sizeof(semis));
    uint64_t length = (uint64_t)snprintf(text, capacity, "struct pair\n{\n    long first;\n    long second;\n};\nstruct pair pairs[2];\n");
    for (uint32_t i = 0; i < BUSTER_TAPE_TEST_CENSUS_RULES && length + 2048u < capacity; i += 1)
    {
        length += (uint64_t)snprintf(text + length, capacity - length, "%s", tape_test_census_rules[i].text);
    }
    // A body of 260 names, w's three among its first six: a turn's lanes are 16 while 16 names or more are left.
    length += (uint64_t)snprintf(text + length, capacity - length, "long g;\nlong long_body(void)\n{\n    long w = g;\n    w += g;\n    w += g;\n");
    for (uint32_t i = 0; i < 126u && length + 1024u < capacity; i += 1)
    {
        length += (uint64_t)snprintf(text + length, capacity - length, "    g += g;\n");
    }
    length += (uint64_t)snprintf(text + length, capacity - length, "    g++;\n    return g;\n}\n");
    for (uint32_t place = 0; place < BUSTER_TAPE_TEST_CENSUS_PLACES && length + 1024u < capacity; place += 1)
    {
        length += (uint64_t)snprintf(text + length, capacity - length,
                                     "long binary%u(long x)\n{\n    long a = x;\n    long b = x + 1;\n    %.*s\n    long r = a & b;\n    b += 1;\n    b += r;\n    return a + b;\n}\n", place, (int)place, semis);
        length += (uint64_t)snprintf(text + length, capacity - length,
                                     "long tagged%u(struct pair* p)\n{\n    %.*s\n    struct pair s;\n    s = *p;\n    s = *p;\n    return p->first;\n}\n", place, (int)place, semis);
        length += (uint64_t)snprintf(text + length, capacity - length,
                                     "long member%u(long x)\n{\n    struct pair* n = pairs + (x & 1);\n    %.*s\n    long* f = &(n)->second;\n    n += 0;\n    return *f + n->first;\n}\n", place, (int)place, semis);
    }
    return length;
}

// Whether the rules' unit's object has every function's homes as its rule says.
static bool tape_test_census_rules_check(const uint8_t* object, uint64_t size)
{
    bool ok = true;
    for (uint32_t i = 0; i < BUSTER_TAPE_TEST_CENSUS_RULES + 3u * BUSTER_TAPE_TEST_CENSUS_PLACES + 1u && ok; i += 1)
    {
        char name[32];
        uint32_t expected_chosen = 1;
        uint32_t expected_taken = 1;
        if (i == BUSTER_TAPE_TEST_CENSUS_RULES + 3u * BUSTER_TAPE_TEST_CENSUS_PLACES)
        {
            (void)snprintf(name, sizeof(name), "long_body");
        }
        else if (i < BUSTER_TAPE_TEST_CENSUS_RULES)
        {
            (void)snprintf(name, sizeof(name), "%s", tape_test_census_rules[i].name);
            expected_chosen = tape_test_census_rules[i].chosen;
            expected_taken = tape_test_census_rules[i].taken;
        }
        else
        {
            const uint32_t at = i - BUSTER_TAPE_TEST_CENSUS_RULES;
            static const char* const kinds[3] = { "binary", "tagged", "member" };
            (void)snprintf(name, sizeof(name), "%s%u", kinds[at % 3u], at / 3u);
            expected_chosen = at % 3u == 0 ? 2u : 1u;
            expected_taken = expected_chosen;
        }
        uint32_t chosen = 0;
        uint32_t taken = 0;
        const bool read = tape_test_homes(object, size, name, &chosen, &taken);
        if (!read || chosen != expected_chosen || taken != expected_taken)
        {
            fprintf(stderr, "test-tape: the census's rules: %s %s%u names chosen and %u homes taken, not %u and %u\n", name, read ? "has " : "has no prologue to read: ", chosen, taken, expected_chosen, expected_taken);
            ok = false;
        }
    }
    return ok;
}

// The driver's entry (main.c), where this unit is the compiler's: a harness that builds the unit alone has none, and
// the driver's check below is not run there.
int main_source_command_pooled(int argc, char** argv) __attribute__((weak));

// One command line by the driver, in a child of the test's whose environment names the path's log of what it left
// (BUSTER_TEST_TAPE_BAILS): its exit status, or -1.
// SOURCE_DATE_EPOCH's value for tape_test_driver's command (#4251, tape_test_source_date_epoch), else NULL: unset.
static const char* tape_test_driver_epoch;

static int tape_test_driver(char* const* arguments, int count, const char* tape_log)
{
    int status = -1;
    fflush(NULL);
    const pid_t child = fork();
    if (child == 0)
    {
        const bool epoch = tape_test_driver_epoch != NULL ? setenv("SOURCE_DATE_EPOCH", tape_test_driver_epoch, 1) == 0 : unsetenv("SOURCE_DATE_EPOCH") == 0;
        const bool ready = setenv("BUSTER_TEST_TAPE_BAILS", tape_log, 1) == 0 && unsetenv("BUSTER_NO_TAPE") == 0 && epoch;
        const int code = ready ? main_source_command_pooled(count, (char**)arguments) : 127;
        fflush(NULL);
        _exit(code & 0xff);
    }
    int waited = 0;
    if (child > 0 && waitpid(child, &waited, 0) == child && WIFEXITED(waited))
    {
        status = WEXITSTATUS(waited);
    }
    return status;
}

// tape_test_driver with standard error to /dev/null: a command whose diagnostics the test doesn't show.
static int tape_test_driver_quiet(char* const* arguments, int count, const char* tape_log)
{
    int status = -1;
    fflush(stderr);
    const int saved = dup(2);
    const int quiet = open("/dev/null", O_WRONLY);
    if (saved >= 0 && quiet >= 0 && dup2(quiet, 2) == 2)
    {
        status = tape_test_driver(arguments, count, tape_log);
        (void)dup2(saved, 2);
    }
    if (saved >= 0)
    {
        close(saved);
    }
    if (quiet >= 0)
    {
        close(quiet);
    }
    return status;
}

// Match Clang's placement of standalone arrays, including completed array types: a plain -c's object, the path's.
static bool tape_test_array_alignment(TapeTestPaths* paths, const char* tape_log)
{
    static const char name[] = "standalone array alignment";
    static const char source[] =
        "char before_bss;\n"
        "char bss_array[64];\n"
        "char before_data = 1;\n"
        "char data_array[] = { [16] = 7 };\n"
        "char string_array[] = \"abcdefghijklmnop\";\n"
        "char* small_pointers[] = { &before_data };\n"
        "struct Pointer { char* value; };\n"
        "const struct Pointer aligned_pointers[] = { { &before_data }, { &before_bss } };\n"
        "extern char stronger[] __attribute__((aligned(32)));\n"
        "char stronger[64];\n"
        // Use data relocations for the tentative globals: the test loader applies only direct relocations, not the
        // GOT's.
        "static char* bss_address = &bss_array[0];\n"
        "static char* stronger_address = &stronger[0];\n"
        "struct Holder { char head; char member[32]; };\n"
        "static __attribute__((noinline)) long aligned(const void* p, unsigned long mask) { return ((unsigned long)p & mask) == 0; }\n"
        "long run(long x)\n"
        "{\n"
        "    char before = (char)x;\n"
        "    char local[17];\n"
        "    short initialized[] = { 1, 2, 3, 4, 5, 6, 7, 8 };\n"
        "    static char before_static;\n"
        "    static char local_static[33];\n"
        "    local[0] = before;\n"
        "    before_static = local[0];\n"
        "    return aligned(bss_address, 15) && aligned(data_array, 15) && aligned(string_array, 15) &&\n"
        "           aligned(local, 15) && aligned(initialized, 15) && aligned(local_static, 15) &&\n"
        "           aligned(aligned_pointers, 15) && aligned(stronger_address, 31) && *small_pointers[0] == 1 &&\n"
        "           before_static == x && data_array[16] == 7 && initialized[7] == 8 &&\n"
        "           _Alignof(char[64]) == 1 && __builtin_offsetof(struct Holder, member) == 1;\n"
        "}\n";
    bool ok = tape_test_write(paths->source, source, sizeof(source) - 1u);
    char* arguments[] = { (char*)"buster", (char*)"-c", (char*)"-w", (char*)"-fno-pic", paths->source, (char*)"-o", paths->object, NULL };
    (void)unlink(paths->object);
    const int status = ok ? tape_test_driver(arguments, 7, tape_log) : -1;
    uint64_t size = 0;
    uint8_t* const object = ok ? tape_test_read(paths->object, &size) : NULL;
    ok = status == 0 && object != NULL && memmem(object, (size_t)size, "buster tape", 11) != NULL && tape_test_call(object, size, name, 5, 1);
    if (!ok)
    {
        fprintf(stderr, "test-tape: %s, by a plain -c: status %d\n", name, status);
    }
    free(object);
    return ok;
}

// -MD and -MMD (#3820): the rule the path writes with a unit is the full pipeline's, byte for byte, and the path wrote the
// object. The files: a forced include and the predefines read before the main file; a header with #pragma once and a
// guarded system header, each included twice (a skipped reading is recorded too); a system header's file read again
// by a user file's quoted path (a user file's for -MMD), and the same file reached again through the system directory
// by another spelling (one record, by device and inode); a file only a system header includes, by a quoted name; a file
// #pragma GCC system_header marks, read again by a user file's __has_include (clang lists it for -MMD); and a file only
// __has_include finds, and one it doesn't.
static uint32_t tape_test_log_lines(const char* path, const char* word, bool* has_word);

static bool tape_test_dependency_rules(TapeTestPaths* paths, const char* tape_log)
{
    char directory[sizeof(paths->source) + 16];
    char file[sizeof(paths->source) + 64];
    char forced[sizeof(paths->source) + 64];
    char predefines[sizeof(paths->source) + 64];
    char system[sizeof(paths->source) + 64];
    char rules[2][sizeof(paths->source) + 16];
    snprintf(directory, sizeof(directory), "%s.dir", paths->source);
    snprintf(forced, sizeof(forced), "%s/forced.h", directory);
    snprintf(predefines, sizeof(predefines), "%s/predefines.h", directory);
    snprintf(system, sizeof(system), "%s/sys", directory);
    snprintf(rules[0], sizeof(rules[0]), "%s.tape.d", paths->source);
    snprintf(rules[1], sizeof(rules[1]), "%s.full.d", paths->source);
    const char* const base = strrchr(directory, '/') != NULL ? strrchr(directory, '/') + 1 : directory;
    static const struct
    {
        const char* name;
        const char* text;
    } headers[] = {
        { "forced.h", "#define FORCED 2\n" },
        { "predefines.h", "#define PREDEFINED 5\n" },
        { "user.h", "#pragma once\nlong user_value(long x);\n" },
        { "sys/guarded.h", "#ifndef GUARDED_H\n#define GUARDED_H\n#include \"inner.h\"\n#include \"nested.h\"\n#endif\n" },
        { "sys/nested.h", "#define NESTED 4\n" },
        { "sys/probed.h", "#error\n" },
        { "sys/inner.h", "#ifndef INNER\n#define INNER 3\n#endif\n" },
        { "sys/marked.h", "#pragma GCC system_header\n#define MARKED 1\n" },
    };
    bool ok = mkdir(directory, 0700) == 0 || errno == EEXIST;
    ok = ok && (mkdir(system, 0700) == 0 || errno == EEXIST);
    for (uint32_t i = 0; ok && i < sizeof(headers) / sizeof(headers[0]); i += 1)
    {
        snprintf(file, sizeof(file), "%s/%s", directory, headers[i].name);
        ok = tape_test_write(file, headers[i].text, strlen(headers[i].text));
    }
    char source[2048];
    const int length = snprintf(source, sizeof(source),
                                "#include \"%s/user.h\"\n"
                                "#include \"%s/user.h\"\n"
                                "#include <guarded.h>\n"
                                "#include <guarded.h>\n"
                                "#include \"%s/sys/inner.h\"\n"
                                "#include <./inner.h>\n"
                                "#include <marked.h>\n"
                                "#if __has_include(<buster_missing.h>) || !__has_include(\"%s/sys/marked.h\") || !__has_include(<probed.h>)\n"
                                "#error\n"
                                "#endif\n"
                                "long run(long x)\n"
                                "{\n"
                                "    return x + INNER + MARKED + FORCED + PREDEFINED;\n"
                                "}\n",
                                base, base, base, base);
    ok = ok && length > 0 && (size_t)length < sizeof(source) && tape_test_write(paths->source, source, (uint64_t)length);
    static const char* const kinds[] = { "-MD", "-MMD" };
    for (uint32_t k = 0; ok && k < sizeof(kinds) / sizeof(kinds[0]); k += 1)
    {
        uint64_t sizes[2] = { 0, 0 };
        uint8_t* texts[2] = { NULL, NULL };
        bool by_tape = false;
        uint32_t tape_lines = 0;
        for (uint32_t path = 0; path < 2u; path += 1)
        {
            // A plain -c, the tape path's, then the full pipeline's alone (--no-tape).
            char* arguments[] = { (char*)"buster", (char*)"-c", (char*)"-w", (char*)kinds[k], (char*)"-MF", rules[path], (char*)"-isystem", system, (char*)"-include", forced,
                                  (char*)"--predefines", predefines, paths->source, (char*)"-o", paths->object, path == 0 ? NULL : (char*)"--no-tape", NULL };
            (void)unlink(paths->object);
            (void)unlink(rules[path]);
            (void)unlink(tape_log);
            const int status = tape_test_driver(arguments, 15 + (int)path, tape_log);
            texts[path] = status == 0 ? tape_test_read(rules[path], &sizes[path]) : NULL;
            if (path == 0)
            {
                uint64_t size = 0;
                uint8_t* const object = tape_test_read(paths->object, &size);
                by_tape = object != NULL && memmem(object, (size_t)size, "buster tape", 11) != NULL;
                bool word = false;
                tape_lines = tape_test_log_lines(tape_log, NULL, &word);
                free(object);
            }
        }
        const bool same = texts[0] != NULL && texts[1] != NULL && sizes[0] == sizes[1] && memcmp(texts[0], texts[1], (size_t)sizes[0]) == 0;
        ok = same && by_tape && tape_lines == 0;
        if (!ok)
        {
            fprintf(stderr, "test-tape: %s: the tape path %s the unit (%u reasons), and its rule %s the full pipeline's\n%.*s---\n%.*s", kinds[k], by_tape ? "wrote" : "didn't write", tape_lines,
                    same ? "is" : "isn't", texts[0] != NULL ? (int)sizes[0] : 0, texts[0] != NULL ? (const char*)texts[0] : "", texts[1] != NULL ? (int)sizes[1] : 0,
                    texts[1] != NULL ? (const char*)texts[1] : "");
        }
        free(texts[0]);
        free(texts[1]);
    }
    for (uint32_t i = 0; i < sizeof(headers) / sizeof(headers[0]); i += 1)
    {
        snprintf(file, sizeof(file), "%s/%s", directory, headers[i].name);
        (void)unlink(file);
    }
    (void)rmdir(system);
    (void)rmdir(directory);
    (void)unlink(rules[0]);
    (void)unlink(rules[1]);
    return ok;
}

// __FILE__ in a header that a quoted name includes, when the main file is named without a directory (#4368): clang and
// the full pipeline join the includer's directory, "." for this file, to the name, so the header's name is "./inc/h.h".
// The unit runs in its directory, compiled as "a.c".
static bool tape_test_file_name(const TapeTestPaths* paths)
{
    static const char header[] = "const char* header_file_name(void) { return __FILE__; }\n";
    static const char source[] = "#include \"inc/h.h\"\n"
                                 "static const char want[] = \"./inc/h.h\";\n"
                                 "long run(long x)\n"
                                 "{\n"
                                 "    const char* name = header_file_name();\n"
                                 "    long i = 0;\n"
                                 "    while (name[i] != 0 && name[i] == want[i])\n"
                                 "    {\n"
                                 "        i += 1;\n"
                                 "    }\n"
                                 "    return name[i] == 0 && want[i] == 0 ? x : -1;\n"
                                 "}\n";
    char directory[sizeof(paths->source) + 16];
    char inc[sizeof(paths->source) + 32];
    char header_path[sizeof(paths->source) + 48];
    char source_path[sizeof(paths->source) + 48];
    char cwd[4096];
    snprintf(directory, sizeof(directory), "%s.file", paths->source);
    snprintf(inc, sizeof(inc), "%s/inc", directory);
    snprintf(header_path, sizeof(header_path), "%s/h.h", inc);
    snprintf(source_path, sizeof(source_path), "%s/a.c", directory);
    bool ok = getcwd(cwd, sizeof(cwd)) != NULL;
    ok = ok && (mkdir(directory, 0700) == 0 || errno == EEXIST);
    ok = ok && (mkdir(inc, 0700) == 0 || errno == EEXIST);
    ok = ok && tape_test_write(header_path, header, sizeof(header) - 1u) && tape_test_write(source_path, source, sizeof(source) - 1u);
    ok = ok && chdir(directory) == 0;
    if (ok)
    {
        TapeTestPaths bare = *paths;
        uint64_t size = 0;
        (void)snprintf(bare.source, sizeof(bare.source), "a.c");
        uint8_t* const object = tape_test_objects(&bare, "a header's __FILE__ in a bare main file", &size);
        const bool passed = object != NULL && tape_test_call(object, size, "a header's __FILE__ in a bare main file", 7, 7);
        if (!passed)
        {
            fprintf(stderr, "test-tape: __FILE__ of a header a quoted name includes, from a main file without a directory, is not ./inc/h.h\n");
        }
        free(object);
        ok = passed;
    }
    ok = chdir(cwd) == 0 && ok;
    (void)unlink(header_path);
    (void)unlink(source_path);
    (void)rmdir(inc);
    (void)rmdir(directory);
    return ok;
}

// __FILE__ in a -include file named relative (#4368): clang names it "./" and the name, whatever directory the main file
// has, so a file "inc/h.h" reads "./inc/h.h". The unit runs in its directory, compiled as "a.c" with "inc/h.h" forced.
static bool tape_test_forced_file_name(const TapeTestPaths* paths)
{
    static const char header[] = "const char* forced_file_name(void) { return __FILE__; }\n";
    static const char source[] = "const char* forced_file_name(void);\n"
                                 "static const char want[] = \"./inc/h.h\";\n"
                                 "long run(long x)\n"
                                 "{\n"
                                 "    const char* name = forced_file_name();\n"
                                 "    long i = 0;\n"
                                 "    while (name[i] != 0 && name[i] == want[i])\n"
                                 "    {\n"
                                 "        i += 1;\n"
                                 "    }\n"
                                 "    return name[i] == 0 && want[i] == 0 ? x : -1;\n"
                                 "}\n";
    static const char* const forced[] = { "inc/h.h" };
    char directory[sizeof(paths->source) + 16];
    char inc[sizeof(paths->source) + 32];
    char header_path[sizeof(paths->source) + 48];
    char source_path[sizeof(paths->source) + 48];
    char cwd[4096];
    snprintf(directory, sizeof(directory), "%s.forced", paths->source);
    snprintf(inc, sizeof(inc), "%s/inc", directory);
    snprintf(header_path, sizeof(header_path), "%s/h.h", inc);
    snprintf(source_path, sizeof(source_path), "%s/a.c", directory);
    bool ok = getcwd(cwd, sizeof(cwd)) != NULL;
    ok = ok && (mkdir(directory, 0700) == 0 || errno == EEXIST);
    ok = ok && (mkdir(inc, 0700) == 0 || errno == EEXIST);
    ok = ok && tape_test_write(header_path, header, sizeof(header) - 1u) && tape_test_write(source_path, source, sizeof(source) - 1u);
    ok = ok && chdir(directory) == 0;
    if (ok)
    {
        TapeTestPaths bare = *paths;
        uint64_t size = 0;
        (void)snprintf(bare.source, sizeof(bare.source), "a.c");
        tape_test_forced_includes = forced;
        tape_test_forced_count = 1;
        uint8_t* const object = tape_test_objects(&bare, "a -include file's __FILE__", &size);
        const bool passed = object != NULL && tape_test_call(object, size, "a -include file's __FILE__", 7, 7);
        if (!passed)
        {
            fprintf(stderr, "test-tape: __FILE__ of a relative -include file is not ./inc/h.h\n");
        }
        tape_test_forced_includes = NULL;
        tape_test_forced_count = 0;
        free(object);
        ok = passed;
    }
    ok = chdir(cwd) == 0 && ok;
    (void)unlink(header_path);
    (void)unlink(source_path);
    (void)rmdir(inc);
    (void)rmdir(directory);
    return ok;
}

// The command-line target selects POPCNT. A function with an overriding declaration stays baseline-safe.
static bool tape_test_popcount_target(TapeTestPaths* paths, const char* tape_log)
{
    static const char source[] =
        "unsigned word(unsigned x) { return __builtin_popcount(x); }\n"
        "unsigned wide(unsigned long x) { return __builtin_popcountl(x); }\n"
        "__attribute__((target(\"no-popcnt\"))) unsigned off(unsigned long x) { return __builtin_popcountll(x); }\n"
        "__attribute__((target(\"no-popcnt\"))) unsigned prior(unsigned long);\n"
        "unsigned prior(unsigned long x) { return __builtin_popcountl(x); }\n"
        "long run(long x) { return word((unsigned)x) + 3*wide(x) + 5*off(x) + 7*prior(x); }\n";
    static const char* functions[] = { "word", "wide", "off", "prior" };
    uint64_t baseline[sizeof(functions) / sizeof(functions[0])] = { 0 };
    const bool host_popcnt = __builtin_cpu_supports("popcnt");
    bool ok = tape_test_write(paths->source, source, sizeof(source) - 1u);
    for (uint32_t i = 0; ok && i < 3u; i += 1)
    {
        char* arguments[] = { (char*)"buster", (char*)"-c", (char*)"-w", (char*)(i == 2u ? "-march=znver5" : "-march=x86-64"), (char*)(i == 1u ? "-mpopcnt" : "-mno-popcnt"),
                              paths->source, (char*)"-o", paths->object, NULL };
        (void)unlink(paths->object);
        const int status = tape_test_driver(arguments, 8, tape_log);
        uint64_t size = 0;
        uint8_t* const object = tape_test_read(paths->object, &size);
        ok = status == 0 && object != NULL && memmem(object, (size_t)size, "buster tape", 11) != NULL &&
             ((i == 1u && !host_popcnt) || tape_test_call(object, size, "target-specific popcount", INT64_C(0x7123456789abcdef), 545));
        for (uint32_t f = 0; ok && f < sizeof(functions) / sizeof(functions[0]); f += 1)
        {
            const uint64_t length = tape_test_function_size(object, size, functions[f]);
            if (i == 0u)
            {
                baseline[f] = length;
            }
            ok = length != 0 && (i == 1u && f < 2u ? length < baseline[f] : length == baseline[f]);
        }
        free(object);
    }
    if (!ok)
    {
        fprintf(stderr, "test-tape: the target's popcount selection or result differed\n");
    }
    return ok;
}

// A log's lines, and whether its text has `word` (true for none asked); the log is removed.
static uint32_t tape_test_log_lines(const char* path, const char* word, bool* has_word)
{
    uint64_t size = 0;
    uint8_t* const text = tape_test_read(path, &size);
    uint32_t lines = 0;
    for (uint64_t i = 0; text != NULL && i < size; i += 1)
    {
        lines += text[i] == '\n';
    }
    *has_word = word == NULL || (text != NULL && memmem(text, (size_t)size, word, strlen(word)) != NULL);
    free(text);
    (void)unlink(path);
    return lines;
}

// --tape's outputs of a unit past the driver's lean arenas (#4473): a --tape command parses its options on stack buffers
// where it compiles to an object file, and a link's object, and -S's copy of the object and its text, are a unit's size,
// which those buffers would leave to the full pipeline without a word. The unit's array makes its object 256 KB, more
// than either buffer. Each command succeeds and the path logs nothing; the object and the text also carry the path's
// "buster tape" (an executable keeps no .comment of either path's). Every command runs, so a fault names each it moves.
static bool tape_test_lean_outputs(TapeTestPaths* paths, const char* tape_log)
{
    static const char source[] =
        "const unsigned char tape_lean_table[262144] = { 1, 2, 3 };\n"
        "int main(void)\n"
        "{\n"
        "    return tape_lean_table[2] - 3;\n"
        "}\n";
    static const struct
    {
        const char* name;
        const char* action;
        bool marked;
    } runs[] = {
        { "-c", "-c", true },
        { "a link", NULL, false },
        { "-S", "-S", true },
    };
    const bool written = tape_test_write(paths->source, source, sizeof(source) - 1u);
    bool ok = written;
    for (uint32_t r = 0; written && r < sizeof(runs) / sizeof(runs[0]); r += 1)
    {
        char* arguments[8];
        int count = 0;
        arguments[count++] = (char*)"buster";
        arguments[count++] = (char*)"--tape";
        arguments[count++] = (char*)"-w";
        if (runs[r].action != NULL)
        {
            arguments[count++] = (char*)runs[r].action;
        }
        arguments[count++] = paths->source;
        arguments[count++] = (char*)"-o";
        arguments[count++] = paths->object;
        arguments[count] = NULL;
        (void)unlink(paths->object);
        (void)unlink(tape_log);
        const int status = tape_test_driver(arguments, count, tape_log);
        uint64_t size = 0;
        uint8_t* const output = tape_test_read(paths->object, &size);
        const bool by_tape = output != NULL && memmem(output, (size_t)size, "buster tape", 11) != NULL;
        bool logged = false;
        const uint32_t lines = tape_test_log_lines(tape_log, NULL, &logged);
        const bool passed = status == 0 && output != NULL && (by_tape || !runs[r].marked) && lines == 0;
        if (!passed)
        {
            fprintf(stderr, "test-tape: --tape's %s of a 256 KB object: status %d, the output %s, %u lines of the tape path's reasons (expected 0)\n", runs[r].name, status,
                    output == NULL ? "is missing" : by_tape ? "is the tape path's" : runs[r].marked ? "is the full pipeline's" : "is there", lines);
        }
        ok = ok && passed;
        free(output);
    }
    (void)unlink(paths->object);
    return ok;
}

// A NUL byte before a skipped group's #else (#4688, tests/tape/skipped-groups/nul-before-hash.c), compiled by the
// driver (a program case's text is read as a C string, which its NUL would end): clang reads the NUL as white space in
// a group it skips, so the #else is its line's first token. The object is the path's, its log empty, and run(5) is 7.
static bool tape_test_skipped_nul(TapeTestPaths* paths, const char* tape_log)
{
    char* arguments[] = { (char*)"buster", (char*)"-c", (char*)"tests/tape/skipped-groups/nul-before-hash.c", (char*)"-o", paths->object, NULL };
    (void)unlink(paths->object);
    (void)unlink(tape_log);
    const int status = tape_test_driver(arguments, 5, tape_log);
    uint64_t size = 0;
    uint8_t* const object = tape_test_read(paths->object, &size);
    bool logged = false;
    const uint32_t lines = tape_test_log_lines(tape_log, NULL, &logged);
    const bool by_tape = object != NULL && memmem(object, (size_t)size, "buster tape", 11) != NULL;
    bool ok = status == 0 && by_tape && lines == 0;
    if (!ok)
    {
        fprintf(stderr, "test-tape: a NUL before a skipped group's #else: status %d, the object %s, %u lines of the tape path's reasons (expected 0)\n", status,
                object == NULL ? "is missing" : by_tape ? "is the tape path's" : "is the full pipeline's", lines);
    }
    ok = ok && tape_test_call(object, size, "a NUL before a skipped group's #else", 5, 7);
    free(object);
    (void)unlink(paths->object);
    return ok;
}

// The command line's -D and -U (#4690, #4691): a value with a line's end or a final backslash, which the text the front
// reads them from can't hold as clang's one line, leaves; so does a definition that another one on the command line or
// a predefined macro's differs from (clang's -Wmacro-redefined) and an #undef of a macro the language defines
// (-Wbuiltin-macro-redefined), and the full pipeline writes the object. A definition given twice alike, and one undefined
// and given again, are the path's, its log empty.
static bool tape_test_command_line_macros(TapeTestPaths* paths, const char* tape_log)
{
    static const char source[] = "#ifdef CMDX\nint cmd_value = CMDX;\n#endif\nint cmd_unit;\n";
    static const struct
    {
        const char* options[3];
        const char* reason;   // NULL: the path's object
    } runs[] = {
        { { "-DCMDY=a\\", "-DCMDX=1", NULL }, "a -D or -U with a line's end or a final backslash" },
        { { "-DCMDY=1\n#define CMDZ 2", NULL, NULL }, "a -D or -U with a line's end or a final backslash" },
        { { "-UCMDY\n#define CMDZ 2", NULL, NULL }, "a -D or -U with a line's end or a final backslash" },
        { { "-DCMDX=1", "-DCMDX=2", NULL }, "a macro redefined" },
        { { "-Dlinux=2", NULL, NULL }, "a macro redefined" },
        { { "-U__STDC__", NULL, NULL }, "a macro the language defines, undefined" },
        { { "-D__STDC_HOSTED__=1", NULL, NULL }, "a macro the language defines, redefined" },
        { { "-DCMDX=1", "-DCMDX=1", NULL }, NULL },
        { { "-DCMDX=1", "-UCMDX", "-DCMDX=2" }, NULL },
    };
    bool ok = tape_test_write(paths->source, source, sizeof(source) - 1u);
    for (uint32_t r = 0; ok && r < sizeof(runs) / sizeof(runs[0]); r += 1)
    {
        char* arguments[12];
        int count = 0;
        arguments[count++] = (char*)"buster";
        arguments[count++] = (char*)"-c";
        for (uint32_t o = 0; o < 3u && runs[r].options[o] != NULL; o += 1)
        {
            arguments[count++] = (char*)runs[r].options[o];
        }
        arguments[count++] = paths->source;
        arguments[count++] = (char*)"-o";
        arguments[count++] = paths->object;
        arguments[count] = NULL;
        (void)unlink(paths->object);
        (void)unlink(tape_log);
        const int status = tape_test_driver_quiet(arguments, count, tape_log);
        uint64_t size = 0;
        uint8_t* const object = tape_test_read(paths->object, &size);
        const bool by_tape = object != NULL && memmem(object, (size_t)size, "buster tape", 11) != NULL;
        bool named = false;
        const uint32_t lines = tape_test_log_lines(tape_log, runs[r].reason, &named);
        const bool passed = status == 0 && object != NULL && (runs[r].reason == NULL ? by_tape && lines == 0 : !by_tape && lines == 1 && named);
        if (!passed)
        {
            fprintf(stderr, "test-tape: the command line's %s%s%s: status %d, the object %s, %u lines of the tape path's reasons (expected %s)\n", runs[r].options[0],
                    runs[r].options[1] != NULL ? " " : "", runs[r].options[1] != NULL ? runs[r].options[1] : "", status,
                    object == NULL ? "is missing" : by_tape ? "is the tape path's" : "is the full pipeline's", lines, runs[r].reason != NULL ? runs[r].reason : "none");
            ok = false;
        }
        free(object);
    }
    (void)unlink(paths->object);
    return ok;
}

// A lane's units (#4252, #4599): tests/tape/lanes/'s units compiled in one lane (`-c --lanes 1`, with and without -w),
// the wide, config and made pairs in both orders and the three placed units in order, each object byte for byte the
// unit's compiled alone by the tape path. A lane keeps one TapeCC from unit to unit and replays a header's declarations
// and its preprocessed record in the next unit: the symbols of libgcc's helpers (128-bit division, __float128's
// operators) or a placed object's section that one unit leaves behind must reach no later unit, a header's record must
// not be replayed where a name it stringified, pasted, undefined or tested is another macro (#4686), and the front's
// made text must not run on into what an earlier unit left in its scratch (#4687).
static bool tape_test_lanes(const TapeTestPaths* paths, const char* tape_log)
{
    static const char* const units[] = { "wide-a", "wide-b", "placed-1", "placed-2", "placed-3", "config-a", "config-b", "made-a", "made-b" };
    static const struct
    {
        const char* name;
        uint32_t order[3];
        uint32_t count;
    } lanes[] = {
        { "wide-a.c then wide-b.c", { 0, 1, 0 }, 2 },
        { "wide-b.c then wide-a.c", { 1, 0, 0 }, 2 },
        { "placed-1.c, placed-2.c and placed-3.c", { 2, 3, 4 }, 3 },
        { "config-a.c then config-b.c", { 5, 6, 0 }, 2 },
        { "config-b.c then config-a.c", { 6, 5, 0 }, 2 },
        { "made-a.c then made-b.c", { 7, 8, 0 }, 2 },
        { "made-b.c then made-a.c", { 8, 7, 0 }, 2 },
    };
    enum
    {
        tape_test_lane_units = sizeof(units) / sizeof(units[0]),
    };
    char directory[sizeof(paths->object) + 16];
    char here[512];
    char sources[tape_test_lane_units][sizeof(here) + 64];
    char alone[tape_test_lane_units][sizeof(directory) + 32];
    char laned[tape_test_lane_units][sizeof(directory) + 32];
    const int directory_length = snprintf(directory, sizeof(directory), "%s.lanes", paths->object);
    bool ok = directory_length > 0 && (size_t)directory_length < sizeof(directory) && getcwd(here, sizeof(here)) != NULL && (mkdir(directory, 0700) == 0 || errno == EEXIST);
    for (uint32_t u = 0; ok && u < tape_test_lane_units; u += 1)
    {
        const int source_length = snprintf(sources[u], sizeof(sources[u]), "%s/tests/tape/lanes/%s.c", here, units[u]);
        const int alone_length = snprintf(alone[u], sizeof(alone[u]), "%s/alone-%s.o", directory, units[u]);
        const int laned_length = snprintf(laned[u], sizeof(laned[u]), "%s/%s.o", directory, units[u]);
        ok = source_length > 0 && (size_t)source_length < sizeof(sources[u]) && alone_length > 0 && (size_t)alone_length < sizeof(alone[u]) && laned_length > 0 &&
             (size_t)laned_length < sizeof(laned[u]);
    }
    if (!ok)
    {
        fprintf(stderr, "test-tape: the lanes' units: their directory %s could not be made or a path is too long\n", directory);
    }
    for (uint32_t quiet = 0; ok && quiet < 2u; quiet += 1)
    {
        uint8_t* objects[tape_test_lane_units] = { 0 };
        uint64_t sizes[tape_test_lane_units] = { 0 };
        for (uint32_t u = 0; ok && u < tape_test_lane_units; u += 1)
        {
            char* arguments[8];
            int count = 0;
            arguments[count++] = (char*)"buster";
            arguments[count++] = (char*)"-c";
            if (quiet != 0)
            {
                arguments[count++] = (char*)"-w";
            }
            arguments[count++] = sources[u];
            arguments[count++] = (char*)"-o";
            arguments[count++] = alone[u];
            arguments[count] = NULL;
            (void)unlink(alone[u]);
            const int status = tape_test_driver(arguments, count, tape_log);
            bool logged = false;
            const uint32_t lines = tape_test_log_lines(tape_log, NULL, &logged);
            objects[u] = status == 0 ? tape_test_read(alone[u], &sizes[u]) : NULL;
            ok = objects[u] != NULL && memmem(objects[u], (size_t)sizes[u], "buster tape", 11) != NULL && lines == 0;
            if (!ok)
            {
                fprintf(stderr, "test-tape: the lanes' %s.c alone%s: status %d, the object %s, %u lines of the tape path's reasons (expected 0)\n", units[u], quiet != 0 ? " with -w" : "",
                        status, objects[u] == NULL ? "is missing" : "isn't the tape path's", lines);
            }
            (void)unlink(alone[u]);
        }
        for (uint32_t l = 0; ok && l < sizeof(lanes) / sizeof(lanes[0]); l += 1)
        {
            char* arguments[12];
            int count = 0;
            arguments[count++] = (char*)"buster";
            arguments[count++] = (char*)"-c";
            if (quiet != 0)
            {
                arguments[count++] = (char*)"-w";
            }
            arguments[count++] = (char*)"--lanes";
            arguments[count++] = (char*)"1";
            for (uint32_t i = 0; i < lanes[l].count; i += 1)
            {
                arguments[count++] = sources[lanes[l].order[i]];
                (void)unlink(laned[lanes[l].order[i]]);
            }
            arguments[count] = NULL;
            // The units' objects are written in the working directory, named by each unit.
            const int back = open(".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
            const bool moved = back >= 0 && chdir(directory) == 0;
            const int status = moved ? tape_test_driver(arguments, count, tape_log) : -1;
            const bool returned = back >= 0 && fchdir(back) == 0;
            if (back >= 0)
            {
                (void)close(back);
            }
            bool logged = false;
            const uint32_t lines = tape_test_log_lines(tape_log, NULL, &logged);
            ok = moved && returned && status == 0 && lines == 0;
            if (!ok)
            {
                fprintf(stderr, "test-tape: the lane of %s%s: status %d, %u lines of the tape path's reasons (expected 0)%s\n", lanes[l].name, quiet != 0 ? " with -w" : "", status, lines,
                        moved && returned ? "" : ", the working directory could not be changed");
            }
            for (uint32_t i = 0; i < lanes[l].count; i += 1)
            {
                const uint32_t u = lanes[l].order[i];
                uint64_t size = 0;
                uint8_t* const object = tape_test_read(laned[u], &size);
                const bool same = object != NULL && size == sizes[u] && memcmp(object, objects[u], (size_t)size) == 0;
                if (ok && !same)
                {
                    fprintf(stderr, "test-tape: the lane of %s%s: %s.o %s\n", lanes[l].name, quiet != 0 ? " with -w" : "", units[u],
                            object == NULL ? "is missing" : "isn't the object the unit has alone");
                }
                ok = ok && same;
                free(object);
                (void)unlink(laned[u]);
            }
        }
        for (uint32_t u = 0; u < tape_test_lane_units; u += 1)
        {
            free(objects[u]);
        }
    }
    (void)rmdir(directory);
    return ok;
}

// The sections of the object named `name`: how many there are; `index` and `found` are the last one's.
static uint32_t tape_test_named_sections(const uint8_t* object, uint64_t size, const char* name, uint32_t* index, Elf64_Shdr* found)
{
    uint32_t count = 0;
    Elf64_Ehdr header;
    const uint64_t name_bytes = strlen(name) + 1u;
    if (size >= sizeof(header))
    {
        memcpy(&header, object, sizeof(header));
        const bool readable = header.e_shentsize == sizeof(Elf64_Shdr) && header.e_shoff <= size && (size - header.e_shoff) / sizeof(Elf64_Shdr) >= header.e_shnum &&
                              header.e_shstrndx < header.e_shnum;
        Elf64_Shdr names;
        memset(&names, 0, sizeof(names));
        if (readable)
        {
            memcpy(&names, object + header.e_shoff + header.e_shstrndx * sizeof(Elf64_Shdr), sizeof(names));
        }
        const bool named = readable && names.sh_offset <= size && size - names.sh_offset >= names.sh_size;
        for (uint32_t i = 1; i < header.e_shnum && named; i += 1)
        {
            Elf64_Shdr section;
            memcpy(&section, object + header.e_shoff + i * sizeof(Elf64_Shdr), sizeof(section));
            const bool fits = section.sh_name < names.sh_size && names.sh_size - section.sh_name >= name_bytes;
            if (section.sh_type != SHT_NULL && fits && memcmp(object + names.sh_offset + section.sh_name, name, (size_t)name_bytes) == 0)
            {
                *index = i;
                *found = section;
                count += 1;
            }
        }
    }
    return count;
}

// #4252's named sections under #4251's options: tests/tape/selfhost/placed-options.c names five sections, two with
// relocations, which the tape's object places after the sections the options add (the thread-local ones,
// -fcf-protection's note, -fpatchable-function-entry's table and its relocations). Under each set the path writes the
// object; each named section is there once, with clang's type, flags and alignment and no link, and each relocation
// section is aimed at its own section; no two sections' bytes overlap; the note is there where asked; the table is allocated, writable and
// linked to an executable section, with an entry a function; `tentative` is common under -fcommon and `run` hidden
// under -fvisibility=hidden; and the program runs. With PLACED_TLS the thread-local object is in .tdata (its
// structure only: the loader has no thread-local storage). A lane (--lanes 1) of the unit and placed.c, in both orders
// and under the same options, gives each unit the object it has alone.
static bool tape_test_placed_options(TapeTestPaths* paths, const char* tape_log)
{
    static const struct
    {
        const char* name;
        const char* options[4];
        const char* table;   // -fpatchable-function-entry's, NULL for none
        bool note;
        bool common;
        bool hidden;
    } sets[] = {
        { "no option", { NULL }, NULL, false, false, false },
        { "-fcommon", { "-fcommon", NULL }, NULL, false, true, false },
        { "-fcf-protection=full", { "-fcf-protection=full", NULL }, NULL, true, false, false },
        { "-fpatchable-function-entry=2,1", { "-fpatchable-function-entry=2,1", NULL }, "__patchable_function_entries", false, false, false },
        { "-fpatchable-function-entry=3,1,opt_entries", { "-fpatchable-function-entry=3,1,opt_entries", NULL }, "opt_entries", false, false, false },
        { "-fvisibility=hidden -fPIC", { "-fvisibility=hidden", "-fPIC", NULL }, NULL, false, false, true },
        { "all three", { "-fcf-protection=full", "-fpatchable-function-entry=4,2", "-fcommon", NULL }, "__patchable_function_entries", true, true, false },
    };
    static const struct
    {
        const char* name;
        uint32_t type;
        uint64_t flags;
        uint64_t align;
        const char* relocations;   // its relocation section, NULL for none
    } named[] = {
        { "opt_one", SHT_PROGBITS, SHF_ALLOC | SHF_WRITE, 8, ".relaopt_one" },
        { "opt_table", SHT_PROGBITS, SHF_ALLOC, 16, NULL },
        { "opt_pairs", SHT_PROGBITS, SHF_ALLOC | SHF_WRITE, 16, ".relaopt_pairs" },
        { ".bss.opt_zeros", SHT_NOBITS, SHF_ALLOC | SHF_WRITE, 16, NULL },
        { "opt_text", SHT_PROGBITS, SHF_ALLOC, 1, NULL },
    };
    char here[512];
    char source[sizeof(here) + 64];
    char placed[sizeof(here) + 64];
    char directory[sizeof(paths->object) + 16];
    char laned[2][sizeof(directory) + 32];
    const int directory_length = snprintf(directory, sizeof(directory), "%s.placed", paths->object);
    bool ok = directory_length > 0 && (size_t)directory_length < sizeof(directory) && getcwd(here, sizeof(here)) != NULL && (mkdir(directory, 0700) == 0 || errno == EEXIST);
    if (ok)
    {
        const int source_length = snprintf(source, sizeof(source), "%s/tests/tape/selfhost/placed-options.c", here);
        const int placed_length = snprintf(placed, sizeof(placed), "%s/tests/tape/selfhost/placed.c", here);
        const int first_length = snprintf(laned[0], sizeof(laned[0]), "%s/placed-options.o", directory);
        const int second_length = snprintf(laned[1], sizeof(laned[1]), "%s/placed.o", directory);
        ok = source_length > 0 && (size_t)source_length < sizeof(source) && placed_length > 0 && (size_t)placed_length < sizeof(placed) && first_length > 0 &&
             (size_t)first_length < sizeof(laned[0]) && second_length > 0 && (size_t)second_length < sizeof(laned[1]);
    }
    if (!ok)
    {
        fprintf(stderr, "test-tape: the placed units under options: their directory %s could not be made or a path is too long\n", directory);
    }
    for (uint32_t tls = 0; ok && tls < 2u; tls += 1)
    {
        for (uint32_t s = 0; ok && s < sizeof(sets) / sizeof(sets[0]); s += 1)
        {
            char* arguments[12] = { (char*)"buster", (char*)"-c" };
            int count = 2;
            for (uint32_t o = 0; o < 4u && sets[s].options[o] != NULL; o += 1)
            {
                arguments[count++] = (char*)sets[s].options[o];
            }
            if (tls != 0)
            {
                arguments[count++] = (char*)"-DPLACED_TLS";
            }
            const int common_count = count;
            arguments[count++] = source;
            arguments[count++] = (char*)"-o";
            arguments[count++] = paths->object;
            arguments[count] = NULL;
            (void)unlink(paths->object);
            const int status = tape_test_driver_quiet(arguments, count, tape_log);
            uint64_t size = 0;
            uint8_t* const object = tape_test_read(paths->object, &size);
            const bool by_tape = object != NULL && memmem(object, (size_t)size, "buster tape", 11) != NULL;
            bool logged = false;
            const uint32_t lines = tape_test_log_lines(tape_log, NULL, &logged);
            bool passed = status == 0 && by_tape && lines == 0;
            if (!passed)
            {
                fprintf(stderr, "test-tape: placed-options.c under %s%s: status %d, the object %s, %u lines of the tape path's reasons (expected 0)\n", sets[s].name,
                        tls != 0 ? " with PLACED_TLS" : "", status, object == NULL ? "is missing" : by_tape ? "is the tape path's" : "is another path's", lines);
            }
            Elf64_Ehdr header;
            memset(&header, 0, sizeof(header));
            if (passed)
            {
                memcpy(&header, object, sizeof(header));
                passed = header.e_shentsize == sizeof(Elf64_Shdr) && header.e_shoff <= size && (size - header.e_shoff) / sizeof(Elf64_Shdr) >= header.e_shnum;
            }
            // The named sections and their relocation sections.
            uint32_t symbols_index = 0;
            Elf64_Shdr symbols;
            const bool symbol_table = passed && tape_test_named_sections(object, size, ".symtab", &symbols_index, &symbols) == 1u;
            bool sections = symbol_table;
            for (uint32_t n = 0; sections && n < sizeof(named) / sizeof(named[0]); n += 1)
            {
                uint32_t index = 0;
                Elf64_Shdr section;
                // (clang's type, flags and alignment, and no link or info: a section a fixed one's place has, PATCH's
                // say, takes nothing of that one's.)
                sections = tape_test_named_sections(object, size, named[n].name, &index, &section) == 1u && section.sh_type == named[n].type && section.sh_flags == named[n].flags &&
                           section.sh_addralign == named[n].align && section.sh_link == 0 && section.sh_info == 0;
                uint32_t relocations_index = 0;
                Elf64_Shdr relocations;
                memset(&relocations, 0, sizeof(relocations));
                const uint32_t relocation_count = named[n].relocations != NULL ? tape_test_named_sections(object, size, named[n].relocations, &relocations_index, &relocations) : 0u;
                sections = sections && (named[n].relocations == NULL ? true : relocation_count == 1u && relocations.sh_type == SHT_RELA && relocations.sh_info == index &&
                                                                              relocations.sh_link == symbols_index && relocations.sh_size != 0);
                if (!sections)
                {
                    fprintf(stderr, "test-tape: placed-options.c under %s%s: %s or its relocations aren't clang's\n", sets[s].name, tls != 0 ? " with PLACED_TLS" : "", named[n].name);
                }
            }
            // No two sections' bytes overlap, nor the header table's, and each is in the file.
            bool disjoint = passed;
            for (uint32_t i = 1; disjoint && i < header.e_shnum; i += 1)
            {
                Elf64_Shdr a;
                memcpy(&a, object + header.e_shoff + i * sizeof(Elf64_Shdr), sizeof(a));
                const bool has_bytes = a.sh_type != SHT_NULL && a.sh_type != SHT_NOBITS && a.sh_size != 0;
                disjoint = !has_bytes || (a.sh_offset <= size && size - a.sh_offset >= a.sh_size &&
                                          (a.sh_offset + a.sh_size <= header.e_shoff || a.sh_offset >= header.e_shoff + header.e_shnum * sizeof(Elf64_Shdr)));
                for (uint32_t j = i + 1; disjoint && has_bytes && j < header.e_shnum; j += 1)
                {
                    Elf64_Shdr b;
                    memcpy(&b, object + header.e_shoff + j * sizeof(Elf64_Shdr), sizeof(b));
                    const bool other_has_bytes = b.sh_type != SHT_NULL && b.sh_type != SHT_NOBITS && b.sh_size != 0;
                    disjoint = !other_has_bytes || a.sh_offset + a.sh_size <= b.sh_offset || b.sh_offset + b.sh_size <= a.sh_offset;
                }
            }
            if (passed && !disjoint)
            {
                fprintf(stderr, "test-tape: placed-options.c under %s%s: two sections' bytes overlap\n", sets[s].name, tls != 0 ? " with PLACED_TLS" : "");
            }
            // The options' own sections and symbols.
            uint32_t index = 0;
            Elf64_Shdr section;
            const bool note = tape_test_named_sections(object, size, ".note.gnu.property", &index, &section) == (sets[s].note ? 1u : 0u);
            bool table = sets[s].table == NULL;
            if (sets[s].table != NULL && tape_test_named_sections(object, size, sets[s].table, &index, &section) == 1u && section.sh_link < header.e_shnum)
            {
                Elf64_Shdr linked;
                memcpy(&linked, object + header.e_shoff + section.sh_link * sizeof(Elf64_Shdr), sizeof(linked));
                table = section.sh_type == SHT_PROGBITS && section.sh_flags == (SHF_ALLOC | SHF_WRITE | SHF_LINK_ORDER) && (linked.sh_flags & SHF_EXECINSTR) != 0 && section.sh_size == 16u;
            }
            Elf64_Sym symbol;
            const bool common = passed && tape_test_named_symbols(object, size, "tentative", &symbol) == 1u && (symbol.st_shndx == SHN_COMMON) == sets[s].common;
            const bool hidden = passed && tape_test_function_symbol(object, size, "run", &symbol) && (ELF64_ST_VISIBILITY(symbol.st_other) == STV_HIDDEN) == sets[s].hidden;
            const bool tls_object = tls == 0 || (passed && tape_test_named_symbols(object, size, "per_thread", &symbol) == 1u && ELF64_ST_TYPE(symbol.st_info) == STT_TLS &&
                                                   symbol.st_shndx < header.e_shnum && tape_test_named_sections(object, size, ".tdata", &index, &section) == 1u &&
                                                   symbol.st_shndx == index && (section.sh_flags & SHF_TLS) != 0);
            if (passed && !(note && table && common && hidden && tls_object))
            {
                fprintf(stderr, "test-tape: placed-options.c under %s%s: the note %s, the table %s, tentative %s, run %s, per_thread %s\n", sets[s].name, tls != 0 ? " with PLACED_TLS" : "",
                        note ? "as asked" : "not as asked", table ? "as asked" : "not as asked", common ? "as asked" : "not as asked", hidden ? "as asked" : "not as asked",
                        tls_object ? "as asked" : "not as asked");
            }
            passed = passed && sections && disjoint && note && table && common && hidden && tls_object;
            passed = passed && (tls != 0 || tape_test_call(object, size, "placed-options.c", 7, 98875242));
            // The unit and placed.c in one lane, in both orders: each unit's object is the one it has alone.
            for (uint32_t order = 0; passed && order < 2u; order += 1)
            {
                char* lane[16];
                int lane_count = 0;
                lane[lane_count++] = (char*)"buster";
                lane[lane_count++] = (char*)"-c";
                lane[lane_count++] = (char*)"--lanes";
                lane[lane_count++] = (char*)"1";
                for (int a = 2; a < common_count; a += 1)
                {
                    lane[lane_count++] = arguments[a];
                }
                lane[lane_count++] = order == 0 ? source : placed;
                lane[lane_count++] = order == 0 ? placed : source;
                lane[lane_count] = NULL;
                (void)unlink(laned[0]);
                (void)unlink(laned[1]);
                const int back = open(".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
                const bool moved = back >= 0 && chdir(directory) == 0;
                const int lane_status = moved ? tape_test_driver_quiet(lane, lane_count, tape_log) : -1;
                const bool returned = back >= 0 && fchdir(back) == 0;
                if (back >= 0)
                {
                    (void)close(back);
                }
                const uint32_t lane_lines = tape_test_log_lines(tape_log, NULL, &logged);
                uint64_t lane_size = 0;
                uint8_t* const lane_object = tape_test_read(laned[0], &lane_size);
                const bool same = lane_object != NULL && lane_size == size && memcmp(lane_object, object, (size_t)size) == 0;
                // placed.c alone, under the same options.
                char* alone[16];
                int alone_count = 0;
                for (int a = 0; a < common_count; a += 1)
                {
                    alone[alone_count++] = arguments[a];
                }
                alone[alone_count++] = placed;
                alone[alone_count++] = (char*)"-o";
                alone[alone_count++] = paths->object;
                alone[alone_count] = NULL;
                const int alone_status = tape_test_driver_quiet(alone, alone_count, tape_log);
                uint64_t placed_size = 0;
                uint8_t* const placed_object = alone_status == 0 ? tape_test_read(paths->object, &placed_size) : NULL;
                uint64_t second_size = 0;
                uint8_t* const second_object = tape_test_read(laned[1], &second_size);
                const bool second_same = placed_object != NULL && second_object != NULL && second_size == placed_size && memcmp(second_object, placed_object, (size_t)placed_size) == 0;
                passed = moved && returned && lane_status == 0 && lane_lines == 0 && same && second_same;
                if (!passed)
                {
                    fprintf(stderr, "test-tape: a lane of placed-options.c and placed.c (%s first) under %s%s: status %d, %u lines of the tape path's reasons, placed-options.o %s, placed.o %s\n",
                            order == 0 ? "placed-options.c" : "placed.c", sets[s].name, tls != 0 ? " with PLACED_TLS" : "", lane_status, lane_lines, same ? "the unit's alone" : "not the unit's alone",
                            second_same ? "the unit's alone" : "not the unit's alone");
                }
                free(lane_object);
                free(placed_object);
                free(second_object);
                (void)unlink(laned[0]);
                (void)unlink(laned[1]);
            }
            free(object);
            ok = ok && passed;
        }
    }
    // A unit with named sections and no function under a patch table's name: the object has no table, so its named
    // sections take the table's places in the file, and none of them is named as the table.
    static const char data_only[] =
        "static long one __attribute__((section(\"data_one\"))) = 5;\n"
        "long* one_place __attribute__((section(\"data_one\"))) = &one;\n"
        "const char* data_names[] __attribute__((section(\"data_two\"))) = { \"a\", \"bb\" };\n"
        "long* data_places[] __attribute__((section(\"data_three\"))) = { &one, 0 };\n";
    static const char* const data_sections[] = { "data_one", ".reladata_one", "data_two", ".reladata_two", "data_three", ".reladata_three" };
    if (ok)
    {
        char* arguments[] = { (char*)"buster", (char*)"-c", (char*)"-fpatchable-function-entry=3,1,data_entries", paths->source, (char*)"-o", paths->object, NULL };
        (void)unlink(paths->object);
        const int status = tape_test_write(paths->source, data_only, sizeof(data_only) - 1) ? tape_test_driver_quiet(arguments, 6, tape_log) : -1;
        uint64_t size = 0;
        uint8_t* const object = tape_test_read(paths->object, &size);
        const bool by_tape = object != NULL && memmem(object, (size_t)size, "buster tape", 11) != NULL;
        bool logged = false;
        const uint32_t lines = tape_test_log_lines(tape_log, NULL, &logged);
        bool named_right = status == 0 && by_tape && lines == 0;
        for (uint32_t n = 0; named_right && n < sizeof(data_sections) / sizeof(data_sections[0]); n += 1)
        {
            uint32_t index = 0;
            Elf64_Shdr section;
            named_right = tape_test_named_sections(object, size, data_sections[n], &index, &section) == 1u && section.sh_size != 0;
        }
        uint32_t index = 0;
        Elf64_Shdr section;
        named_right = named_right && tape_test_named_sections(object, size, "data_entries", &index, &section) == 0 &&
                      tape_test_named_sections(object, size, ".reladata_entries", &index, &section) == 0;
        if (!named_right)
        {
            fprintf(stderr, "test-tape: named sections without a function under -fpatchable-function-entry=3,1,data_entries: status %d, the object %s, %u lines of the tape path's reasons, its sections %s\n",
                    status, object == NULL ? "is missing" : by_tape ? "is the tape path's" : "is another path's", lines, "not clang's");
        }
        free(object);
        ok = named_right;
    }
    (void)rmdir(directory);
    return ok;
}

// #4252's records of rarer attributes in a lane: tests/tape/selfhost/rare-records.c declares 4,090 functions with
// format_arg, six short of a unit's table (BUSTER_TAPE_RARE_MAX), and placed.c has more than six records of its own. Each
// unit alone is the tape path's, and a lane (--lanes 1) of the two, in both orders, gives each the object it has alone:
// the second unit starts its own table (tape_cc_reset_cached) instead of counting on from the first's.
static bool tape_test_rare_lane(TapeTestPaths* paths, const char* tape_log)
{
    char here[512];
    char units[2][sizeof(here) + 64];
    char directory[sizeof(paths->object) + 16];
    char laned[2][sizeof(directory) + 32];
    const int directory_length = snprintf(directory, sizeof(directory), "%s.rare", paths->object);
    bool ok = directory_length > 0 && (size_t)directory_length < sizeof(directory) && getcwd(here, sizeof(here)) != NULL && (mkdir(directory, 0700) == 0 || errno == EEXIST);
    if (ok)
    {
        const int first_length = snprintf(units[0], sizeof(units[0]), "%s/tests/tape/selfhost/placed.c", here);
        const int second_length = snprintf(units[1], sizeof(units[1]), "%s/tests/tape/selfhost/rare-records.c", here);
        const int first_object_length = snprintf(laned[0], sizeof(laned[0]), "%s/placed.o", directory);
        const int second_object_length = snprintf(laned[1], sizeof(laned[1]), "%s/rare-records.o", directory);
        ok = first_length > 0 && (size_t)first_length < sizeof(units[0]) && second_length > 0 && (size_t)second_length < sizeof(units[1]) && first_object_length > 0 &&
             (size_t)first_object_length < sizeof(laned[0]) && second_object_length > 0 && (size_t)second_object_length < sizeof(laned[1]);
    }
    if (!ok)
    {
        fprintf(stderr, "test-tape: the rare records' lane: its directory %s could not be made or a path is too long\n", directory);
    }
    // Each unit alone: the tape path's object, and no reason logged.
    uint8_t* alone[2] = { NULL, NULL };
    uint64_t alone_size[2] = { 0, 0 };
    for (uint32_t u = 0; ok && u < 2u; u += 1)
    {
        char* arguments[] = { (char*)"buster", (char*)"-c", units[u], (char*)"-o", paths->object, NULL };
        (void)unlink(paths->object);
        const int status = tape_test_driver_quiet(arguments, 5, tape_log);
        alone[u] = status == 0 ? tape_test_read(paths->object, &alone_size[u]) : NULL;
        bool logged = false;
        const uint32_t lines = tape_test_log_lines(tape_log, NULL, &logged);
        const bool by_tape = alone[u] != NULL && memmem(alone[u], (size_t)alone_size[u], "buster tape", 11) != NULL;
        ok = by_tape && lines == 0;
        if (!ok)
        {
            fprintf(stderr, "test-tape: %s alone: status %d, the object %s, %u lines of the tape path's reasons (expected 0)\n", units[u], status,
                    alone[u] == NULL ? "is missing" : by_tape ? "is the tape path's" : "is another path's", lines);
        }
    }
    for (uint32_t order = 0; ok && order < 2u; order += 1)
    {
        char* lane[] = { (char*)"buster", (char*)"-c", (char*)"--lanes", (char*)"1", units[order], units[1u - order], NULL };
        (void)unlink(laned[0]);
        (void)unlink(laned[1]);
        const int back = open(".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        const bool moved = back >= 0 && chdir(directory) == 0;
        const int lane_status = moved ? tape_test_driver_quiet(lane, 6, tape_log) : -1;
        const bool returned = back >= 0 && fchdir(back) == 0;
        if (back >= 0)
        {
            (void)close(back);
        }
        bool logged = false;
        const uint32_t lane_lines = tape_test_log_lines(tape_log, NULL, &logged);
        bool same[2] = { false, false };
        for (uint32_t u = 0; u < 2u; u += 1)
        {
            uint64_t size = 0;
            uint8_t* const object = tape_test_read(laned[u], &size);
            same[u] = object != NULL && size == alone_size[u] && memcmp(object, alone[u], (size_t)size) == 0;
            free(object);
        }
        ok = moved && returned && lane_status == 0 && lane_lines == 0 && same[0] && same[1];
        if (!ok)
        {
            fprintf(stderr, "test-tape: a lane of placed.c and rare-records.c (%s first): status %d, %u lines of the tape path's reasons, placed.o %s, rare-records.o %s\n",
                    order == 0 ? "placed.c" : "rare-records.c", lane_status, lane_lines, same[0] ? "the unit's alone" : "not the unit's alone",
                    same[1] ? "the unit's alone" : "not the unit's alone");
        }
        (void)unlink(laned[0]);
        (void)unlink(laned[1]);
    }
    free(alone[0]);
    free(alone[1]);
    (void)rmdir(directory);
    return ok;
}

// -g by default (#4262): every option that asks for source lines sends a plain -c to the tape path, which writes its
// debug information. The full pipeline writes the same DWARF 5 for each of them (the level, the version, -gsplit-dwarf,
// -gz and the rest change none of its bytes; the options that would remap paths or directories are refused before
// either path), so each spelling's object is plain -g's, byte for byte, the path's, with .debug_info, and runs; -g0
// after it is no -g. -S -g prints the same object's text with its debug sections, and a -c of two files with -g gives
// each unit the path's object with its debug information (check_units_tape). The path logs no reason for any of them.
static bool tape_test_debug_options(TapeTestPaths* paths, const char* tape_log)
{
    static const char source[] =
        "struct tape_point { long x; long y; };\n"
        "static long tape_square(long v) { return v * v; }\n"
        "long run(long x)\n"
        "{\n"
        "    struct tape_point p = { x, x + 1 };\n"
        "    return tape_square(p.x) + tape_square(p.y);\n"
        "}\n";
    static const struct
    {
        const char* options[2];
        bool debug;
    } runs[] = {
        { { "-g", NULL }, true },
        { { NULL, NULL }, false },
        { { "-g1", NULL }, true },
        { { "-g3", NULL }, true },
        { { "-ggdb", NULL }, true },
        { { "-gline-tables-only", NULL }, true },
        { { "-gmlt", NULL }, true },
        { { "-gline-directives-only", NULL }, true },
        { { "-gdwarf-4", NULL }, true },
        { { "-gdwarf-5", NULL }, true },
        { { "-gdwarf64", NULL }, true },
        { { "-gmodules", NULL }, true },
        { { "-g", "-gsplit-dwarf" }, true },
        { { "-g", "-gz" }, true },
        { { "-g", "-gz=zstd" }, true },
        { { "-g", "-gno-column-info" }, true },
        { { "-g", "-gembed-source" }, true },
        { { "-g", "-gstrict-dwarf" }, true },
        { { "-g", "-g0" }, false },
    };
    char second[sizeof(paths->source) + 8];
    snprintf(second, sizeof(second), "%s.b.c", paths->source);
    bool ok = tape_test_write(paths->source, source, sizeof(source) - 1u);
    uint8_t* plain_g = NULL;
    uint64_t plain_g_size = 0;
    uint8_t* plain = NULL;
    uint64_t plain_size = 0;
    for (uint32_t r = 0; ok && r < sizeof(runs) / sizeof(runs[0]); r += 1)
    {
        char* arguments[10];
        int count = 0;
        arguments[count++] = (char*)"buster";
        arguments[count++] = (char*)"-c";
        arguments[count++] = (char*)"-w";
        for (uint32_t o = 0; o < 2; o += 1)
        {
            if (runs[r].options[o] != NULL)
            {
                arguments[count++] = (char*)runs[r].options[o];
            }
        }
        arguments[count++] = paths->source;
        arguments[count++] = (char*)"-o";
        arguments[count++] = paths->object;
        arguments[count] = NULL;
        (void)unlink(paths->object);
        (void)unlink(tape_log);
        const int status = tape_test_driver(arguments, count, tape_log);
        uint64_t size = 0;
        uint8_t* const object = tape_test_read(paths->object, &size);
        const bool by_tape = object != NULL && memmem(object, (size_t)size, "buster tape", 11) != NULL;
        const bool has_debug = object != NULL && memmem(object, (size_t)size, ".debug_info", 11) != NULL;
        bool logged = false;
        const uint32_t lines = tape_test_log_lines(tape_log, NULL, &logged);
        const uint8_t* const expected = runs[r].debug ? plain_g : plain;
        const uint64_t expected_size = runs[r].debug ? plain_g_size : plain_size;
        const bool same = expected == NULL || (expected_size == size && memcmp(expected, object, (size_t)size) == 0);
        const bool passed = status == 0 && by_tape && has_debug == runs[r].debug && lines == 0 && same && tape_test_call(object, size, "a -g option's unit", 5, 61);
        if (!passed)
        {
            fprintf(stderr, "test-tape: -g by default, %s%s%s: status %d, the object %s%s, %u lines of the tape path's reasons (expected 0)%s\n",
                    runs[r].options[0] != NULL ? runs[r].options[0] : "no -g", runs[r].options[1] != NULL ? " " : "", runs[r].options[1] != NULL ? runs[r].options[1] : "", status,
                    object == NULL ? "is missing" : by_tape ? "is the tape path's" : "is the full pipeline's", has_debug == runs[r].debug ? "" : runs[r].debug ? " without .debug_info" : " with .debug_info",
                    lines, same ? "" : runs[r].debug ? ", not plain -g's bytes" : ", not the plain object's bytes");
        }
        if (passed && r == 0)
        {
            plain_g = object;
            plain_g_size = size;
        }
        else if (passed && r == 1)
        {
            plain = object;
            plain_size = size;
        }
        else
        {
            free(object);
        }
        ok = passed;
    }
    // -S -g: the text of plain -g's object, with its debug sections.
    if (ok)
    {
        char* arguments[] = { (char*)"buster", (char*)"-S", (char*)"-w", (char*)"-g", paths->source, (char*)"-o", paths->object, NULL };
        (void)unlink(paths->object);
        const int status = tape_test_driver(arguments, 7, tape_log);
        uint64_t size = 0;
        uint8_t* const text = tape_test_read(paths->object, &size);
        bool logged = false;
        const uint32_t lines = tape_test_log_lines(tape_log, NULL, &logged);
        ok = status == 0 && text != NULL && memmem(text, (size_t)size, "buster tape", 11) != NULL && memmem(text, (size_t)size, ".debug_info", 11) != NULL && lines == 0;
        if (!ok)
        {
            fprintf(stderr, "test-tape: -g by default, -S -g: status %d, the text %s, %u lines of the tape path's reasons (expected 0)\n", status,
                    text == NULL ? "is missing" : "isn't the tape path's with .debug_info", lines);
        }
        free(text);
    }
    // A -c of two files with -g: each unit's object is the path's with its debug information.
    if (ok)
    {
        static const char other[] = "long other(long x) { return x - 1; }\n";
        ok = tape_test_write(second, other, sizeof(other) - 1u);
        char directory[sizeof(paths->object)];
        snprintf(directory, sizeof(directory), "%s", paths->object);
        char* const slash = strrchr(directory, '/');
        const bool placed = ok && slash != NULL;
        if (placed)
        {
            *slash = 0;
        }
        // The driver writes each unit's object in the working directory, by its source's name.
        char cwd[1024];
        const bool moved = placed && getcwd(cwd, sizeof(cwd)) != NULL && chdir(directory) == 0;
        if (moved)
        {
            char* arguments[] = { (char*)"buster", (char*)"-c", (char*)"-w", (char*)"-g", paths->source, second, NULL };
            const int status = tape_test_driver(arguments, 6, tape_log);
            const char* const names[2] = { strrchr(paths->source, '/') + 1, strrchr(second, '/') + 1 };
            uint32_t by_tape = 0;
            for (uint32_t u = 0; u < 2; u += 1)
            {
                char object_name[sizeof(second) + 8];
                snprintf(object_name, sizeof(object_name), "%s", names[u]);
                char* const dot = strrchr(object_name, '.');
                if (dot != NULL)
                {
                    snprintf(dot, sizeof(object_name) - (size_t)(dot - object_name), ".o");
                }
                uint64_t size = 0;
                uint8_t* const object = tape_test_read(object_name, &size);
                by_tape += object != NULL && memmem(object, (size_t)size, "buster tape", 11) != NULL && memmem(object, (size_t)size, ".debug_info", 11) != NULL;
                free(object);
                (void)unlink(object_name);
            }
            bool logged = false;
            const uint32_t lines = tape_test_log_lines(tape_log, NULL, &logged);
            ok = status == 0 && by_tape == 2 && lines == 0;
            if (!ok)
            {
                fprintf(stderr, "test-tape: -g by default, -c -g of two files: status %d, %u of 2 objects the tape path's with .debug_info, %u lines of the tape path's reasons (expected 0)\n", status, by_tape,
                        lines);
            }
            ok = chdir(cwd) == 0 && ok;
        }
        else
        {
            ok = false;
            fprintf(stderr, "test-tape: -g by default, -c -g of two files: couldn't enter the test's directory\n");
        }
        (void)unlink(second);
    }
    (void)unlink(paths->object);
    free(plain_g);
    free(plain);
    return ok;
}

// The target's features and functions' target attributes (#3820), each unit compiled by the driver for the target
// named: one whose code or calls clang's check of target features, or its AVX calling convention, takes otherwise than
// the path would leaves the path for the reason given; one the features allow is the path's. (The full pipeline's
// diagnostics of the units that leave aren't shown.)
static bool tape_test_target_features(TapeTestPaths* paths, const char* tape_log)
{
#define BUSTER_TAPE_TEST_V8 "typedef int v8 __attribute__((vector_size(32)));\n"
#define BUSTER_TAPE_TEST_V16 "typedef int v16 __attribute__((vector_size(64)));\n"
    static const struct
    {
        const char* name;
        const char* march;
        bool quiet;
        const char* source;
        const char* reason;    // NULL: the tape path writes the unit
        int64_t result;        // nonzero: run(7)'s, the unit's functions its own (#4252)
    } cases[] = {
        { "a 32-byte vector without AVX", "-march=x86-64", true, BUSTER_TAPE_TEST_V8 "v8 twice(v8 x) { return x + x; }\n", "target features don't allow" },
        { "a 32-byte vector with AVX2", "-march=x86-64-v3", true, BUSTER_TAPE_TEST_V8 "v8 twice(v8 x) { return x + x; }\n", NULL },
        { "a 64-byte vector without AVX-512", "-march=x86-64-v3", true, BUSTER_TAPE_TEST_V16 "v16 twice(v16 x) { return x + x; }\n", "target features don't allow" },
        { "a 64-byte vector with AVX-512", "-march=znver5", true, BUSTER_TAPE_TEST_V16 "v16 twice(v16 x) { return x + x; }\n", NULL },
        { "a 32-byte vector in a function whose target is AVX2", "-march=x86-64", true,
          BUSTER_TAPE_TEST_V8 "__attribute__((target(\"avx2\"))) v8 twice(v8 x) { return x + x; }\n", NULL },
        { "a call from a function whose target is AVX2 to one without AVX", "-march=x86-64", true,
          BUSTER_TAPE_TEST_V8 "v8 other(v8 x);\n__attribute__((target(\"avx2\"))) v8 call(v8 x) { return other(x); }\n", "lack its convention's" },
        { "an always_inline callee whose target is past its caller's", "-march=x86-64", true,
          "static inline __attribute__((always_inline, target(\"avx2\"))) int one(void) { return 1; }\nint call(void) { return one(); }\n", "past its caller's" },
        { "an always_inline callee whose target is its caller's", "-march=x86-64", true,
          "static inline __attribute__((always_inline, target(\"avx\"))) int one(void) { return 1; }\n__attribute__((target(\"avx2\"))) int call(void) { return one(); }\n", NULL },
        { "a flatten function's call of a function whose target is past it", "-march=x86-64", true,
          "__attribute__((target(\"avx2\"))) int one(void) { return 1; }\n__attribute__((flatten)) int call(void) { return one(); }\n", "past its caller's" },
        { "the same with AVX2", "-march=x86-64-v3", true,
          "__attribute__((target(\"avx2\"))) int one(void) { return 1; }\n__attribute__((flatten)) int call(void) { return one(); }\n", NULL },
        { "a target attribute clang ignores", "-march=x86-64", false, "__attribute__((target(\"nonesuch\"))) int same(int a) { return a; }\n", "clang ignores" },
        { "the same under -w", "-march=x86-64", true, "__attribute__((target(\"nonesuch\"))) int same(int a) { return a; }\n", NULL },
        // #4252: xgetbv of a constant, as the header's _xgetbv makes it, is no constant to clang (its result is the
        // machine's), so the path writes it where XSAVE is on.
        { "xgetbv of a constant, which clang doesn't evaluate", "-march=znver5", true, "#include <immintrin.h>\nunsigned long long f(void) { return _xgetbv(0); }\n", NULL },
        { "the same without XSAVE", "-march=x86-64", true, "#include <immintrin.h>\nunsigned long long f(void) { return __builtin_ia32_xgetbv(0); }\n", "target features don't allow" },
        // An x86 builtin's constant operand must be an integer constant expression, which a comma expression of a constant
        // isn't, though its value is known (#4252).
        { "an x86 builtin's immediate that isn't an integer constant expression", "-march=znver5", true,
          BUSTER_TAPE_TEST_V16 "v16 f(v16 a, int* p) { return __builtin_ia32_alignd512(a, a, ((*p)++, 3)); }\n", "isn't an integer constant expression" },
        { "the same after a compound literal's commas", "-march=znver5", true,
          "typedef int v4 __attribute__((vector_size(16)));\nv4 f(int* p) { return __builtin_ia32_vec_set_v4si((v4){1, 2, 3, 4}, 5, ((*p)++, 3)); }\n",
          "isn't an integer constant expression" },
        { "the same after a subscript's comma", "-march=znver5", true,
          "typedef int v4 __attribute__((vector_size(16)));\nv4 f(v4* b, int* p, int i) { return __builtin_ia32_vec_set_v4si(b[(void)i, 0], 5, ((*p)++, 3)); }\n",
          "isn't an integer constant expression" },
        { "the same of an enumerator and a cast", "-march=znver5", true,
          BUSTER_TAPE_TEST_V16 "enum { SHIFT = 3 };\nv16 f(v16 a) { return __builtin_ia32_alignd512(a, a, (int)(SHIFT + 1)); }\n", NULL },
        // An x86 builtin bound by its row beside a library builtin (#4253) in one unit: the rows' numbers lie below the
        // library builtins', so each call is its own (#4252).
        { "an x86 row beside a library builtin", "-march=znver5", true,
          "typedef short v8hi __attribute__((vector_size(16)));\ntypedef int v4si __attribute__((vector_size(16)));\nint abs(int v) { return v < 0 ? -v : v; }\n"
          "long run(long x)\n{\n    v4si m = __builtin_ia32_pmaddwd128((v8hi){ (short)x, 2, -3, 4, 5, -6, 7, 9 }, (v8hi){ 3, (short)x, 5, 7, -11, 13, 17, 19 });\n"
          "    return __builtin_abs(m[1] - 100) * 1000 + __builtin_abs(m[2]) + (long)m[0] * 1000000;\n}\n",
          NULL, 35087133 },
        { "the same of sizeof a type and an unsigned constant", "-march=znver5", true,
          BUSTER_TAPE_TEST_V16 "typedef unsigned id;\nv16 f(v16 a) { return __builtin_ia32_alignd512(a, a, (int)(16u / sizeof(id))); }\n", NULL },
        { "the same of sizeof an expression that reads through a pointer", "-march=znver5", true,
          BUSTER_TAPE_TEST_V16 "v16 f(v16 a, int* p) { return __builtin_ia32_alignd512(a, a, (int)(sizeof(p[0]) * 3)); }\n", NULL },
        { "the same of sizeof an assignment, clang's -Wunevaluated-expression", "-march=znver5", true,
          BUSTER_TAPE_TEST_V16 "v16 f(v16 a, int* p) { return __builtin_ia32_alignd512(a, a, (int)sizeof(p[0] = 1)); }\n", "isn't evaluated" },
        { "the same after a sizeof, a comma's constant", "-march=znver5", true,
          BUSTER_TAPE_TEST_V16 "v16 f(v16 a, int* p) { return __builtin_ia32_alignd512(a, a, (int)sizeof(int) + ((*p)++, 3)); }\n",
          "isn't an integer constant expression" },
        { "the same of a floating constant", "-march=znver5", true,
          BUSTER_TAPE_TEST_V16 "v16 f(v16 a) { return __builtin_ia32_alignd512(a, a, 2.0 > 1); }\n", "isn't an integer constant expression" },
        // __builtin_elementwise_max and _min are the full pipeline's rows, which the path runs with AVX-512F and
        // AVX512VL, and of bytes and words with AVX-512BW too (#4252).
        { "__builtin_elementwise_max of bytes with AVX-512", "-march=znver5", true,
          "typedef unsigned char u64 __attribute__((vector_size(64)));\nu64 f(u64 a, u64 b) { return __builtin_elementwise_max(a, b); }\n", NULL },
        { "the same without AVX-512BW", "-march=znver5", true,
          "typedef unsigned char u64 __attribute__((vector_size(64)));\n__attribute__((target(\"no-avx512bw\"))) u64 f(u64 a, u64 b) { return __builtin_elementwise_max(a, b); }\n",
          "without AVX-512BW" },
        { "__builtin_elementwise_min without AVX-512", "-march=x86-64-v3", true,
          BUSTER_TAPE_TEST_V8 "v8 f(v8 a, v8 b) { return __builtin_elementwise_min(a, b); }\n", "without AVX-512F and AVX512VL" },
        // __builtin_elementwise_clzg of dwords and qwords is VPLZCNTD or Q's row, with AVX512CD; of bytes and words the
        // full pipeline's row takes constants, which the path doesn't pass (#4252).
        { "__builtin_elementwise_clzg of qwords with AVX512CD", "-march=znver5", true,
          "typedef unsigned long long u8 __attribute__((vector_size(64)));\nu8 f(u8 a, u8 b) { return __builtin_elementwise_clzg(a, b); }\n", NULL },
        { "__builtin_elementwise_clzg discarded (-Wunused-value)", "-march=znver5", false,
          "typedef unsigned u4 __attribute__((vector_size(16)));\nvoid f(u4 a) { __builtin_elementwise_clzg(a); }\n", "a statement's value without an effect" },
        { "the same without AVX512CD", "-march=znver5", true,
          "typedef unsigned long long u8 __attribute__((vector_size(64)));\n"
          "__attribute__((target(\"no-avx512cd\"))) u8 f(u8 a) { return __builtin_elementwise_clzg(a); }\n",
          "vector leading zero counts without AVX-512CD" },
        { "__builtin_elementwise_clzg of bytes", "-march=znver5", true,
          "typedef unsigned char u16 __attribute__((vector_size(16)));\nu16 f(u16 a) { return __builtin_elementwise_clzg(a); }\n",
          "an elementwise vector builtin whose row takes constants the path doesn't pass" },
        // __builtin_elementwise_popcount is VPOPCNTB, W, D or Q's row: of bytes and words with AVX-512 BITALG, of dwords
        // and qwords with AVX-512 VPOPCNTDQ, which x86-64-v4 hasn't and a function's target attribute may add (#4252).
        { "__builtin_elementwise_popcount of qwords with AVX-512 VPOPCNTDQ", "-march=znver5", true,
          "typedef unsigned long long u8 __attribute__((vector_size(64)));\nu8 f(u8 a) { return __builtin_elementwise_popcount(a); }\n", NULL },
        { "the same without AVX-512 VPOPCNTDQ", "-march=znver5", true,
          "typedef unsigned long long u8 __attribute__((vector_size(64)));\n"
          "__attribute__((target(\"no-avx512vpopcntdq\"))) u8 f(u8 a) { return __builtin_elementwise_popcount(a); }\n",
          "vector population counts of 32- and 64-bit elements without AVX-512 VPOPCNTDQ" },
        { "__builtin_elementwise_popcount of bytes without AVX-512 BITALG", "-march=znver5", true,
          "typedef unsigned char u16 __attribute__((vector_size(16)));\n"
          "__attribute__((target(\"no-avx512bitalg\"))) u16 f(u16 a) { return __builtin_elementwise_popcount(a); }\n",
          "vector population counts of 8- and 16-bit elements without AVX-512 BITALG" },
        { "__builtin_elementwise_popcount of dwords at x86-64-v4", "-march=x86-64-v4", true,
          "typedef int i4 __attribute__((vector_size(16)));\ni4 f(i4 a) { return __builtin_elementwise_popcount(a); }\n",
          "vector population counts of 32- and 64-bit elements without AVX-512 VPOPCNTDQ" },
        { "the same in a function whose target is AVX-512 VPOPCNTDQ", "-march=x86-64-v4", true,
          "typedef int i4 __attribute__((vector_size(16)));\n"
          "__attribute__((target(\"avx512vpopcntdq\"))) i4 f(i4 a) { return __builtin_elementwise_popcount(a); }\n", NULL },
        { "__builtin_elementwise_popcount discarded (-Wunused-value)", "-march=znver5", false,
          "typedef unsigned u4 __attribute__((vector_size(16)));\nvoid f(u4 a) { __builtin_elementwise_popcount(a); }\n",
          "a statement's value without an effect" },
        // __builtin_elementwise_fshl and fshr are VPSHLDV and VPSHRDV's rows, with AVX-512 VBMI2; of bytes the full
        // pipeline's row is XOP's (#4252).
        { "__builtin_elementwise_fshl of dwords with AVX-512 VBMI2", "-march=znver5", true,
          "typedef unsigned u16 __attribute__((vector_size(64)));\nu16 f(u16 a, u16 b, u16 c) { return __builtin_elementwise_fshl(a, b, c); }\n", NULL },
        { "__builtin_elementwise_fshr without AVX-512 VBMI2", "-march=znver5", true,
          "typedef unsigned u16 __attribute__((vector_size(64)));\n"
          "__attribute__((target(\"no-avx512vbmi2\"))) u16 f(u16 a, u16 b, u16 c) { return __builtin_elementwise_fshr(a, b, c); }\n",
          "vector funnel shifts without AVX-512 VBMI2" },
        { "__builtin_elementwise_fshr of bytes", "-march=znver5", true,
          "typedef unsigned char u16 __attribute__((vector_size(16)));\nu16 f(u16 a, u16 b, u16 c) { return __builtin_elementwise_fshr(a, b, c); }\n",
          "vector funnel shifts of 8-bit elements without XOP" },
        { "__builtin_elementwise_fshl without AVX-512", "-march=x86-64-v3", true,
          "typedef unsigned u8 __attribute__((vector_size(32)));\nu8 f(u8 a, u8 b) { return __builtin_elementwise_fshl(a, a, b); }\n",
          "without AVX-512F and AVX512VL" },
        { "__builtin_elementwise_fshl discarded (-Wunused-value)", "-march=znver5", false,
          "typedef unsigned u4 __attribute__((vector_size(16)));\nvoid f(u4 a) { __builtin_elementwise_fshl(a, a, a); }\n",
          "a statement's value without an effect" },
        // __builtin_reduce_* are the full pipeline's rows of the halvings, one or two, with AVX-512F and AVX512VL, of
        // bytes and words with AVX-512BW too (#4252).
        { "__builtin_reduce_or of qwords with AVX-512", "-march=znver5", true,
          "typedef unsigned long long u8 __attribute__((vector_size(64)));\nunsigned long long f(u8 a) { return __builtin_reduce_or(a); }\n", NULL },
        { "__builtin_reduce_mul of 64 bytes, two rows", "-march=znver5", true,
          "typedef unsigned char u64 __attribute__((vector_size(64)));\nunsigned char f(u64 a) { return __builtin_reduce_mul(a); }\n", NULL },
        { "__builtin_reduce_add without AVX-512", "-march=x86-64-v3", true,
          "typedef int i8 __attribute__((vector_size(32)));\nint f(i8 a) { return __builtin_reduce_add(a); }\n", "without AVX-512F and AVX512VL" },
        { "__builtin_reduce_max of words without AVX-512BW", "-march=znver5", true,
          "typedef short s8 __attribute__((vector_size(16)));\n"
          "__attribute__((target(\"no-avx512bw\"))) short f(s8 a) { return __builtin_reduce_max(a); }\n",
          "vector reductions of 8- and 16-bit elements without AVX-512BW" },
        { "__builtin_reduce_max of floats", "-march=znver5", true,
          "typedef float f4 __attribute__((vector_size(16)));\nfloat f(f4 a) { return __builtin_reduce_max(a); }\n",
          "vector reductions of floating elements" },
        { "__builtin_reduce_xor discarded (-Wunused-value)", "-march=znver5", false,
          "typedef unsigned u4 __attribute__((vector_size(16)));\nvoid f(u4 a) { __builtin_reduce_xor(a); }\n",
          "a statement's value without an effect" },
        // An operand clang may know it folds, and warns of the scalar it gives where it doesn't fit.
        { "__builtin_reduce_or of a compound literal clang knows", "-march=znver5", true,
          "typedef unsigned u4 __attribute__((vector_size(16)));\nlong f(long x) { return __builtin_reduce_or((u4){ 1, 2, 4, 8 }) + x; }\n",
          "a scalar an x86 row gives of operands clang may know, and fold" },
        { "__builtin_reduce_add of a const vector clang knows (-Wconstant-conversion)", "-march=znver5", false,
          "typedef unsigned u4 __attribute__((vector_size(16)));\n"
          "long f(long x) { const u4 a = { 1, 2, 4, 8 }; unsigned char c = __builtin_reduce_add(a) * 100; return c + x; }\n",
          "a scalar an x86 row gives of operands clang may know, and fold" },
        { "the same of 16 bytes, two rows, the first a vector", "-march=znver5", false,
          "typedef unsigned char u16 __attribute__((vector_size(16)));\n"
          "long f(long x) { const u16 a = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16 };\n"
          "unsigned char c = __builtin_reduce_add(a) * 100; return c + x; }\n",
          "a scalar an x86 row gives of operands clang may know, and fold" },
        { "an element of __builtin_elementwise_popcount of a const vector clang knows", "-march=znver5", true,
          "typedef unsigned char u16 __attribute__((vector_size(16)));\n"
          "long f(long x) { const u16 a = { 255, 1, 3 }; const u16 b = __builtin_elementwise_popcount(a); return b[0] + x; }\n",
          "an element at a constant index of a vector clang may know, and fold" },
        { "__builtin_elementwise_popcount in a static object's initializer, which clang folds", "-march=znver5", true,
          "typedef unsigned u4 __attribute__((vector_size(16)));\nstatic const u4 k = { 1, 2, 4, 8 };\n"
          "static u4 c = __builtin_elementwise_popcount(k);\nlong f(long x) { return c[1] + x; }\n",
          "an expression that isn't a constant where one is needed" },
        { "__builtin_reduce_add of floats, clang's error", "-march=znver5", true,
          "typedef float f4 __attribute__((vector_size(16)));\nfloat f(f4 a) { return __builtin_reduce_add(a); }\n",
          "vector reductions of floating elements" },
        // __builtin_convertvector is the full pipeline's row of the pair of elements, with AVX-512F and AVX512VL, bytes
        // to words with AVX-512BW too and 64-bit integers to and from floating elements with AVX-512DQ; one that keeps
        // its elements' bits is a copy, which AVX's moves make (#4252).
        { "__builtin_convertvector of bytes to words with AVX-512", "-march=znver5", true,
          "typedef unsigned char u32 __attribute__((vector_size(32)));\ntypedef short s64 __attribute__((vector_size(64)));\ns64 f(u32 a) { return __builtin_convertvector(a, s64); }\n", NULL },
        { "the same without AVX-512BW", "-march=znver5", true,
          "typedef unsigned char u32 __attribute__((vector_size(32)));\ntypedef short s64 __attribute__((vector_size(64)));\n"
          "__attribute__((target(\"no-avx512bw\"))) s64 f(u32 a) { return __builtin_convertvector(a, s64); }\n",
          "without AVX-512BW" },
        { "__builtin_convertvector of longs to doubles without AVX-512DQ", "-march=znver5", true,
          "typedef long l4 __attribute__((vector_size(32)));\ntypedef double d4 __attribute__((vector_size(32)));\n"
          "__attribute__((target(\"no-avx512dq\"))) d4 f(l4 a) { return __builtin_convertvector(a, d4); }\n",
          "without AVX-512DQ" },
        { "__builtin_convertvector without AVX-512", "-march=x86-64-v3", true,
          BUSTER_TAPE_TEST_V8 "typedef float f8 __attribute__((vector_size(32)));\nf8 f(v8 a) { return __builtin_convertvector(a, f8); }\n", "without AVX-512F and AVX512VL" },
        { "__builtin_convertvector that keeps its elements' bits with AVX", "-march=x86-64-v3", true,
          BUSTER_TAPE_TEST_V8 "typedef unsigned u8 __attribute__((vector_size(32)));\nu8 f(v8 a) { return __builtin_convertvector(a, u8); }\n", NULL },
        // A shuffle's first elements are a's copy, which no operation but the conversion may take (#4252).
        { "__builtin_convertvector of an operation on a shuffle's first elements", "-march=znver5", true,
          "typedef int I4 __attribute__((vector_size(16)));\ntypedef double D2 __attribute__((vector_size(16)));\n"
          "static __inline__ D2 __attribute__((__always_inline__, __nodebug__)) f(I4 a) { return __builtin_convertvector(__builtin_shufflevector(a, a, 0, 1) + 1, D2); }\n"
          "D2 g(I4 a) { return f(a); }\n",
          "an operation on a shuffle's first elements" },
        // A shuffle of 16 bytes is a vector of the path's, which an operation may take before the conversion (#4252).
        { "the same of an operation on a shuffle of 16 bytes", "-march=znver5", true,
          "typedef int I4 __attribute__((vector_size(16)));\ntypedef double D4 __attribute__((vector_size(32)));\n"
          "static __inline__ D4 __attribute__((__always_inline__, __nodebug__)) f(I4 a) { return __builtin_convertvector(__builtin_shufflevector(a, a, 0, 1, 2, 3) + 1, D4); }\n"
          "D4 g(I4 a) { return f(a); }\n",
          NULL },
        { "the same of the shuffle alone", "-march=znver5", true,
          "typedef int I4 __attribute__((vector_size(16)));\ntypedef double D2 __attribute__((vector_size(16)));\n"
          "static __inline__ D2 __attribute__((__always_inline__, __nodebug__)) f(I4 a) { return __builtin_convertvector(__builtin_shufflevector(a, a, 0, 1), D2); }\n"
          "D2 g(I4 a) { return f(a); }\n",
          NULL },
        // #4252's builtins of the bootstrap's units: __builtin_unpredictable, a const function of a long that clang never
        // evaluates (no constant even of a constant), and __builtin_nontemporal_store of a 64-byte vector through an
        // aligned pointer to its type (the intrinsic headers' _mm512_stream_*), which AVX-512F makes.
        { "__builtin_unpredictable of a constant, which clang doesn't evaluate, in a _Static_assert", "-march=znver5", true,
          "_Static_assert(__builtin_unpredictable(1), \"\");\n", "which clang doesn't evaluate" },
        { "__builtin_unpredictable of a constant in a static initializer", "-march=znver5", true,
          "long g = __builtin_unpredictable(1);\n", "which clang doesn't evaluate" },
        { "__builtin_unpredictable of a pointer (clang's -Wint-conversion error)", "-march=znver5", true,
          "long f(int* p) { return __builtin_unpredictable(p); }\n", "of other than one arithmetic value" },
        { "__builtin_unpredictable of two arguments", "-march=znver5", true,
          "long f(long a) { return __builtin_unpredictable(a, a); }\n", "of other than one arithmetic value" },
        { "__builtin_unpredictable's value unused (-Wunused-value: clang declares it const)", "-march=znver5", false,
          "void f(long a) { __builtin_unpredictable(a); }\n", "a statement's value without an effect" },
        { "__builtin_unpredictable of a comparison, a double, a char, an unsigned int and a constant", "-march=znver5", true,
          "long run(long x) { unsigned u = (unsigned)x; char c = (char)x; return __builtin_unpredictable(x > 3) + __builtin_unpredictable((double)x * 1.5) * 10 +\n"
          "    __builtin_unpredictable(c) * 100 + __builtin_unpredictable(u) * 1000 + __builtin_unpredictable(7) * 10000 + (__builtin_unpredictable(x & 1) ? 300000 : 500000); }\n",
          NULL, 377801 },
        { "__builtin_bswap16, 32 and 64 of constants, folded into constants", "-march=x86-64", true,
          "_Static_assert(__builtin_bswap16(0x1234) == 0x3412, \"\");\n_Static_assert(__builtin_bswap32(0x12345678u) == 0x78563412u, \"\");\n"
          "_Static_assert(__builtin_bswap64(0x0102030405060708ull) == 0x0807060504030201ull, \"\");\nstatic unsigned long long k = __builtin_bswap64(7);\n"
          "long run(long x) { return (long)(k >> 56) + __builtin_bswap16((unsigned short)(x << 8)) + x; }\n", NULL, 21 },
        { "a nontemporal store of 64-byte integer, float and double vectors", "-march=znver5", true,
          "#include <immintrin.h>\nlong run(long x) {\n    _Alignas(64) long long a[8]; _Alignas(64) double d[8]; _Alignas(64) float f[16];\n"
          "    _mm512_stream_si512((void*)a, _mm512_set1_epi64(x * 3)); _mm512_stream_pd(d, _mm512_set1_pd((double)x / 4)); _mm512_stream_ps(f, _mm512_set1_ps((float)x * 2));\n"
          "    _mm_sfence();\n    return a[7] + (long)(d[3] * 8) * 100 + (long)f[15] * 10000;\n}\n", NULL, 141421 },
        { "a nontemporal store of a 64-byte vector without AVX-512", "-march=x86-64-v3", true,
          BUSTER_TAPE_TEST_V16 "void f(v16* p, v16 v) { __builtin_nontemporal_store(v, p); }\n", "target features don't allow" },
        { "a nontemporal store of a 16-byte vector", "-march=znver5", true,
          "typedef long long v2 __attribute__((vector_size(16)));\nvoid f(v2* p, v2 v) { __builtin_nontemporal_store(v, p); }\n", "a nontemporal store the path doesn't make" },
        { "a nontemporal store of an int", "-march=znver5", true,
          "void f(int* p, int v) { __builtin_nontemporal_store(v, p); }\n", "a nontemporal store the path doesn't make" },
        { "a nontemporal store of a vector through a pointer to int (clang's error)", "-march=znver5", true,
          BUSTER_TAPE_TEST_V16 "void f(int* p, v16 v) { __builtin_nontemporal_store(v, p); }\n", "a nontemporal store the path doesn't make" },
        { "a nontemporal store through a pointer to a record aligned to 64 (clang's error)", "-march=znver5", true,
          BUSTER_TAPE_TEST_V16 "struct block { _Alignas(64) char bytes[64]; };\nvoid f(struct block* p, v16 v) { __builtin_nontemporal_store(v, p); }\n",
          "a nontemporal store the path doesn't make" },
        { "a nontemporal store through a pointer to an unaligned vector", "-march=znver5", true,
          "typedef long long u8 __attribute__((vector_size(64), aligned(1)));\nvoid f(u8* p, u8 v) { __builtin_nontemporal_store(v, p); }\n",
          "a nontemporal store the path doesn't make" },
        { "a nontemporal store of three arguments (clang's error)", "-march=znver5", true,
          BUSTER_TAPE_TEST_V16 "void f(v16* p, v16 v) { __builtin_nontemporal_store(v, p, 1); }\n", "a nontemporal store the path doesn't make" },
        // An x86 builtin's immediate cast to an enumerated type, by its tag or a typedef, or to a typedef of an integer:
        // an integer constant expression; one cast through a pointer is none (clang's error).
        { "an x86 builtin's immediates cast to an enum tag, a typedef of an enumerated type and of an integer", "-march=znver5", true,
          "#include <immintrin.h>\nenum turn { TWO = 2 };\ntypedef enum { THREE = 3 } shift;\ntypedef unsigned width;\n"
          "long run(long x) {\n    __m512i a = _mm512_set1_epi32((int)x);\n    __m512i b = _mm512_set_epi32(15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0);\n"
          "    return _mm512_reduce_add_epi32(_mm512_alignr_epi32(a, b, (enum turn)(TWO + 2))) + _mm512_reduce_add_epi32(_mm512_alignr_epi32(a, b, (shift)THREE)) * 3 +\n"
          "        _mm512_reduce_add_epi32(_mm512_alignr_epi32(a, b, (width)5)) * 7;\n}\n", NULL, 1571 },
        { "the same of a cast through a typedef of a pointer (clang's error)", "-march=znver5", true,
          "#include <immintrin.h>\ntypedef char* bytes;\nlong run(long x) { __m512i a = _mm512_set1_epi32((int)x); return _mm512_reduce_add_epi32(_mm512_alignr_epi32(a, a, (long)(bytes)4)); }\n",
          "isn't an integer constant expression" },
        // preserve_most (#4252): a function's, given at its first declaration; its direct calls are the path's, and any
        // other use of its designator (clang keeps the convention in its type, the path doesn't) and the shapes whose
        // registers the path's saves don't keep around leave.
        { "preserve_most with arguments (clang's error)", "-march=x86-64-v4", true, "__attribute__((preserve_most(1))) void f(void) {}\n", "preserve_most with arguments" },
        { "preserve_most on an object (-Wignored-attributes)", "-march=x86-64-v4", true, "__attribute__((preserve_most)) int x;\n", "on something that isn't a function" },
        { "preserve_most on a function declared before without it (clang's error)", "-march=x86-64-v4", true,
          "void f(void);\n__attribute__((preserve_most)) void f(void) {}\n", "declared before without it" },
        { "a definition without preserve_most of a function declared with it, which keeps the convention", "-march=x86-64-v4", true,
          "__attribute__((preserve_most)) long f(long a);\nlong f(long a) { return a * 2; }\nlong run(long x) { return f(x) + 1; }\n", NULL, 15 },
        { "a pointer to a preserve_most function (clang's error: another type)", "-march=x86-64-v4", true,
          "__attribute__((preserve_most)) void f(void) {}\nvoid g(void) { void (*p)(void) = f; p(); }\n", "the address of a preserve_most function" },
        { "the address of a preserve_most function", "-march=x86-64-v4", true,
          "__attribute__((preserve_most)) void f(void) {}\nvoid* g(void) { return (void*)&f; }\n", "the address of a preserve_most function" },
        { "a call of a preserve_most function through its dereferenced designator", "-march=x86-64-v4", true,
          "__attribute__((preserve_most)) void f(void) {}\nvoid g(void) { (*f)(); }\n", "the address of a preserve_most function" },
        { "typeof of a preserve_most function", "-march=x86-64-v4", true, "__attribute__((preserve_most)) void f(void) {}\n__typeof__(f) h;\n", "typeof of a preserve_most function" },
        { "a variadic preserve_most function", "-march=x86-64-v4", true, "__attribute__((preserve_most)) int f(int a, ...) { return a; }\n",
          "the path doesn't keep the registers around" },
        { "a preserve_most function returning long double", "-march=x86-64-v4", true, "__attribute__((preserve_most)) long double f(void) { return 1.0L; }\n",
          "the path doesn't keep the registers around" },
        { "a preserve_most function returning a record in two registers", "-march=x86-64-v4", true,
          "struct R { long a, b; };\n__attribute__((preserve_most)) struct R f(void) { struct R r = { 1, 2 }; return r; }\n", "the path doesn't keep the registers around" },
        { "a preserve_most function returning a complex double", "-march=x86-64-v4", true, "__attribute__((preserve_most)) _Complex double f(void) { return 1.0; }\n",
          "the path doesn't keep the registers around" },
        { "a preserve_most function returning a vector of 32 bytes", "-march=x86-64-v4", true,
          "typedef double v4 __attribute__((vector_size(32)));\n__attribute__((preserve_most)) v4 f(void) { v4 v = { 1 }; return v; }\n", "the path doesn't keep the registers around" },
        { "a musttail call in a preserve_most function (clang's error)", "-march=x86-64-v4", true,
          "long h(long);\n__attribute__((preserve_most)) long f(long a) { __attribute__((musttail)) return h(a); }\n", "a musttail call in a function of preserve_most's convention" },
        { "a function type with preserve_most in a typedef", "-march=x86-64-v4", true, "typedef void __attribute__((preserve_most)) fn(void);\nfn* p;\n",
          "on something without static storage" },
        { "a pointer to a function of preserve_most's convention", "-march=x86-64-v4", true, "void (__attribute__((preserve_most)) *p)(void);\n",
          "on something that isn't a function" },
        // naked (#4252): a function's, given at its first declaration, whose body is asm statements alone, each operand an
        // integer constant, and whose code is their templates' alone; anything else and the attribute elsewhere leave
        // (tape_test_naked has the frame options').
        { "naked with arguments (clang's error)", "-march=x86-64-v4", true, "__attribute__((naked(1))) void f(void) { __asm__(\"ret\"); }\n", "naked with arguments" },
        { "naked on an object (-Wignored-attributes)", "-march=x86-64-v4", true, "__attribute__((naked)) int v;\n", "a naked attribute on something that isn't a function" },
        { "naked beside preserve_most", "-march=x86-64-v4", true, "__attribute__((naked, preserve_most)) void f(void) { __asm__(\"ret\"); }\n",
          "a naked attribute on something that isn't a function, or beside preserve_most" },
        { "naked on a function declared before without it", "-march=x86-64-v4", true,
          "long f(long x);\n__attribute__((naked)) long f(long x) { __asm__(\"movq %rdi, %rax\\n ret\"); }\n", "declared before without it" },
        { "a naked function's return statement (clang's error)", "-march=x86-64-v4", true, "__attribute__((naked)) long f(long x) { return x; }\n",
          "a naked function whose body isn't asm statements alone" },
        { "a naked function's call (clang's error)", "-march=x86-64-v4", true, "void g(void);\n__attribute__((naked)) void f(void) { g(); }\n",
          "a naked function whose body isn't asm statements alone" },
        { "a naked function's empty statement after its asm statement", "-march=x86-64-v4", true, "__attribute__((naked)) void f(void) { __asm__(\"ret\"); ; }\n",
          "a naked function whose body isn't asm statements alone" },
        { "a naked function's parameter as a register operand (clang's error)", "-march=x86-64-v4", true,
          "__attribute__((naked)) long f(long x) { __asm__(\"movq %0, %%rax\\n ret\" : : \"r\"(x)); }\n", "a naked function's parameter named in its body" },
        { "a naked function's parameter as a memory operand, the frame's (clang's error)", "-march=x86-64-v4", true,
          "__attribute__((naked)) long f(long x) { __asm__(\"movq %0, %%rax\\n ret\" : : \"m\"(x)); }\n", "a naked function's parameter named in its body" },
        { "a naked function's static object as a memory operand, through a register", "-march=x86-64-v4", true,
          "static long g;\n__attribute__((naked)) long f(void) { __asm__(\"movq %0, %%rax\\n ret\" : : \"m\"(g)); }\nlong h(void) { return g; }\n",
          "a naked function's asm operand that isn't an integer constant" },
        { "a naked function's parameter in sizeof (clang's error)", "-march=x86-64-v4", true,
          "__attribute__((naked)) long f(long x) { __asm__(\"movq %0, %%rax\\n ret\" : : \"i\"(sizeof(x))); }\n", "a naked function's parameter named in its body" },
        { "a naked function's parameter in __builtin_constant_p, in its second asm statement (clang's error)", "-march=x86-64-v4", true,
          "__attribute__((naked)) long f(long x) { __asm__(\"movq $1, %rax\"); __asm__(\"addq %0, %%rax\\n ret\" : : \"i\"(__builtin_constant_p(x))); }\n",
          "a naked function's parameter named in its body" },
        { "a naked function's constant in a register", "-march=x86-64-v4", true, "__attribute__((naked)) long f(void) { __asm__(\"movq %0, %%rax\\n ret\" : : \"r\"(5L)); }\n",
          "a naked function's asm operand that isn't an integer constant" },
        { "a naked function's blank template with a register operand, which clang loads", "-march=x86-64-v4", true,
          "__attribute__((naked)) void f(void) { __asm__(\"\" : : \"r\"(5)); __asm__(\"ret\"); }\n", "a naked function's asm operand that isn't an integer constant" },
        { "a naked function with no asm statement", "-march=x86-64-v4", true, "__attribute__((naked)) void f(void) {}\n", "a naked function's code that isn't its templates'" },
        { "a naked function returning long double (the path's fldz at its end)", "-march=x86-64-v4", true,
          "__attribute__((naked)) long double f(void) { __asm__(\"fld1\\n ret\"); }\n", "a naked function's code that isn't its templates'" },
        { "a naked main (the path's xor at its end)", "-march=x86-64-v4", true, "__attribute__((naked)) int main(void) { __asm__(\"xor %eax, %eax\\n ret\"); }\n",
          "a naked function's code that isn't its templates'" },
        { "a parameter pointing to a function of preserve_most's convention", "-march=x86-64-v4", true,
          "void f(__attribute__((preserve_most)) void (*p)(void)) { p(); }\n", "on something without static storage" },
        { "a function in .rodata (clang puts its code there)", "-march=x86-64-v4", true, "__attribute__((section(\".rodata\"))) void f(void) {}\n", "a function in .rodata" },
        // Functions in sections of their own (#4252: main.c's #pragma clang section and file-scope assembly, a section
        // attribute): the code moves to the section at the function's end; what the move or the directives' reader
        // don't take leaves.
        { "#pragma clang section's text around a definition, cleared with the objects' kinds", "-march=x86-64", true,
          "#pragma clang section text = \".text.tape_p\" data = \"\"\nstatic long f(long x) { return x * 3; }\n#pragma clang section text = \"\"\nlong run(long x) { return f(x) + 1; }\n", NULL, 22 },
        { "#pragma clang section of an object's kind", "-march=x86-64", true, "#pragma clang section data = \".d\"\nint x = 1;\nint f(void) { return x; }\n",
          "a #pragma clang section the path doesn't take" },
        { "a malformed #pragma clang section (clang's error)", "-march=x86-64", true, "#pragma clang section text = 4\nint f(void) { return 1; }\n",
          "a #pragma clang section the path doesn't take" },
        { "#pragma clang section inside a function", "-march=x86-64", true, "int f(void) {\n#pragma clang section text = \".t\"\nreturn 1; }\n",
          "a #pragma clang section inside a function" },
        { "file-scope assembly of an instruction", "-march=x86-64", true, "__asm__(\"nop\");\nint f(void) { return 1; }\n",
          "assembly at file scope the path doesn't place" },
        { "file-scope assembly of a data section's bytes", "-march=x86-64", true, "__asm__(\".section .x,\\\"aw\\\",@progbits\\n.skip 4\\n.text\");\nint f(void) { return 1; }\n",
          "assembly at file scope the path doesn't place" },
        { "a function in a section an object names (clang's section type conflict)", "-march=x86-64", true,
          "__attribute__((section(\".same\"))) int x = 1;\n__attribute__((section(\".same\"))) int f(void) { return x; }\n", "a section the path doesn't place an object in" },
        { "a function in a section of its own with a label's address", "-march=x86-64", true,
          "__attribute__((section(\".t.l\"))) long f(long x) { static void* t[] = { &&a, &&b }; goto *t[x & 1]; a: return 1; b: return 2; }\n",
          "a function in a section of its own with a label's address" },
        // __builtin_elementwise_abs, _add_sat and _sub_sat of integer vectors by the full pipeline's rows (#4252's headers'
        // _mm512_abs_epi32, _mm512_adds_epi16, _mm512_subs_epu8), and the bit counts of nonzero constants folded.
        { "__builtin_elementwise_abs, _add_sat and _sub_sat of integer vectors; clz and ctz of constants", "-march=znver5", true,
          "#include <immintrin.h>\n_Static_assert(__builtin_clzll(1) == 63 && __builtin_ctz(8) == 3 && __builtin_clz(1u << 20) == 11 && __builtin_ctzll(1ull << 40) == 40, \"\");\n"
          "long run(long x) {\n    __m512i a = _mm512_set1_epi32((int)x * 1000);\n    __m512i s = _mm512_subs_epu8(_mm512_set1_epi8((char)(x * 37)), _mm512_set1_epi8((char)200));\n"
          "    __m512i t = _mm512_adds_epi16(_mm512_set1_epi16((short)(x * 9000)), _mm512_set1_epi16(30000));\n"
          "    long r = _mm512_reduce_add_epi32(_mm512_abs_epi32(a)) + _mm512_reduce_add_epi64(_mm512_abs_epi64(_mm512_set1_epi64(x * -5)));\n"
          "    unsigned char out[64]; _mm512_storeu_si512(out, s); short out16[32]; _mm512_storeu_si512(out16, t);\n"
          "    return r + out[3] * 7 + out16[5] * 11 + __builtin_clz(1u << (x & 15)) * 13;\n}\n", NULL, 414696 },
        { "__builtin_elementwise_abs of a floating vector (clang's fabs)", "-march=znver5", true,
          "typedef float f4 __attribute__((vector_size(16)));\nf4 f(f4 a) { return __builtin_elementwise_abs(a); }\n", "an elementwise builtin of something but vectors of integers" },
        { "__builtin_clz of 0, which clang doesn't evaluate, in a _Static_assert", "-march=x86-64", true, "_Static_assert(__builtin_clz(0) == 32, \"\");\n",
          "an expression that isn't a constant where one is needed" },
        // Const locals' reads a conversion narrows (#4252, #4584's direct reads): where clang can't fold the initializer (a
        // call, a read through a pointer, a builtin of a variable, a const bool's of one) they are quiet, as clang is,
        // and a constant's that fits is too.
        { "const locals' reads that clang can't fold, and a constant's that fits", "-march=x86-64", true,
          "typedef struct\n"
          "{\n"
          "    unsigned long long length;\n"
          "    unsigned pad;\n"
          "} S8;\n"
          "typedef struct\n"
          "{\n"
          "    S8 source;\n"
          "    unsigned long long value;\n"
          "} P;\n"
          "static __attribute__((noinline)) int g(int x)\n"
          "{\n"
          "    return x * 3;\n"
          "}\n"
          "long run(long x)\n"
          "{\n"
          "    P p = { { (unsigned long long)x * 1000, 1 }, (unsigned long long)x << 9 };\n"
          "    P* parser = &p;\n"
          "    const int e = g((int)x);\n"
          "    unsigned char k = e;\n"
          "    const int five = g(5);\n"
          "    unsigned char k5 = five;\n"
          "    const unsigned long long n = 3;\n"
          "    unsigned m = n;\n"
          "    const S8 source = parser->source;\n"
          "    unsigned start = source.length;\n"
          "    unsigned char pad = source.pad;\n"
          "    const unsigned log = __builtin_ctzll(parser->value);\n"
          "    unsigned char b = log;\n"
          "    const _Bool o = x != 0;\n"
          "    const int message = (o ? 3 : 4) + 300;\n"
          "    unsigned char c = message;\n"
          "    return k + m + start + pad * 1000 + b + c + k5 * 10000;\n"
          "}\n"
          , NULL, INT64_C(158080) },
        // A _Float16 constant leaves (#4801: its double's bits were added as an integer); GNU's q constants, hex and
        // decimal, at __float128's limits (c_check_control_input.c's), are glibc's strtof128's bits, as clang's.
        { "a _Float16 constant (#4801)", "-march=x86-64", true, "long run(long x)\n{\n    return x + (long)1.5f16;\n}\n", "a _Float16 constant, a type the path doesn't have" },
        { "a __float128 constant past the type's range (-Wliteral-range)", "-march=x86-64", true, "__float128 d = 1e5000q;\n",
          "a __float128 constant out of the type's range, or one the host doesn't read" },
        { "__float128 constants of GNU's q and Q, hex and decimal, at the type's limits", "-march=x86-64", true,
          "typedef union\n{\n    __float128 f;\n    unsigned long long w[2];\n} Quad;\n"
          "long run(long x)\n{\n    static const Quad limits[4] = { { 0x1p-16494Q }, { 0x1.ffffffffffffffffffffffffffffp16383Q }, { 0.1q }, { 1.5Q } };\n    long h = x;\n"
          "    for (int i = 0; i < 4; i += 1)\n    {\n        h = h * 31 + (long)limits[i].w[0];\n        h = h * 31 + (long)limits[i].w[1];\n    }\n    return h;\n}\n",
          NULL, INT64_C(8184087978066355525) },
        // -Wformat's `*` width and precision: an unsigned int's, a short's and a _Bool's are quiet, as clang is; a
        // long's is -Wformat's.
        { "a format's `*` width and precision of an unsigned int, an unsigned short and a _Bool", "-march=x86-64", false,
          "#include <stdio.h>\nint f(unsigned u, unsigned short us, _Bool b) { return printf(\"%*d %.*s %*x\", u, 1, us, \"abc\", b, 2u); }\n", NULL },
        { "a format's `*` width of a long (-Wformat)", "-march=x86-64", false,
          "#include <stdio.h>\nint f(long w) { return printf(\"%*d\", w, 1); }\n", "-Wformat" },
    };
#undef BUSTER_TAPE_TEST_V8
#undef BUSTER_TAPE_TEST_V16
    bool ok = true;
    for (uint32_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i += 1)
    {
        char* arguments[] = { (char*)"buster", (char*)"-c", (char*)cases[i].march, (char*)(cases[i].quiet ? "-w" : "-O0"), paths->source, (char*)"-o", paths->object, NULL };
        (void)unlink(paths->object);
        int status = -1;
        if (tape_test_write(paths->source, cases[i].source, strlen(cases[i].source)))
        {
            fflush(stderr);
            const int saved = dup(2);
            const int quiet = open("/dev/null", O_WRONLY);
            if (saved >= 0 && quiet >= 0 && dup2(quiet, 2) == 2)
            {
                status = tape_test_driver(arguments, 7, tape_log);
                (void)dup2(saved, 2);
            }
            if (saved >= 0)
            {
                close(saved);
            }
            if (quiet >= 0)
            {
                close(quiet);
            }
        }
        uint64_t size = 0;
        uint8_t* const object = tape_test_read(paths->object, &size);
        const bool by_tape = object != NULL && memmem(object, (size_t)size, "buster tape", 11) != NULL;
        bool has_reason = false;
        const uint32_t lines = tape_test_log_lines(tape_log, cases[i].reason, &has_reason);
        bool passed = cases[i].reason == NULL ? status == 0 && by_tape && lines == 0 : !by_tape && lines == 1u && has_reason;
        if (!passed)
        {
            fprintf(stderr, "test-tape: target features, %s: status %d, the object %s, %u lines of the tape path's reasons%s\n", cases[i].name, status,
                    object == NULL ? "is missing" : by_tape ? "is the tape path's" : "is another path's", lines, has_reason ? "" : " (not the expected one)");
        }
        else if (cases[i].result != 0)
        {
            passed = tape_test_call(object, size, cases[i].name, 7, cases[i].result);
        }
        free(object);
        ok = ok && passed;
    }
    return ok;
}

// The warning options the path takes (#4250, check_driver_tape_classify): the ones that only change a printed
// diagnostic's severity (-Werror, -Wno-error, -Wno-error= of a known group, -Werror= of one -Wall or -Wextra holds, not
// beside -w), -Wall, -Wextra and -W, -WNAME of a group either holds, -Wno-NAME of a known group, and -Wpedantic,
// -pedantic, -pedantic-errors, -Wformat=2 and -Wformat-nonliteral (#4648) leave the path its units, as do the more
// groups of #4648 they now take (check_driver_tape_taken: -WNAME and -Werror= of them, probe-verified), the driver
// options with a value (-Wframe-larger-than= and its kin, which the full pipeline prints nothing for). -Werror= of a
// group neither holds nor is taken or of a family the full pipeline doesn't implement, beside -w, -Wno-error= or
// -Wno- of an unknown name,
// -Weverything, -Wmissing-variable-declarations and a group neither holds leave a unit to the full pipeline before
// the path reads it. A
// unit with a warning one of them turns on is the full pipeline's either way, but one the -Wall variant that reports
// says as a warning (#4647, an unused parameter: not beside -Werror or -Werror=unused-parameter, nor where a family of
// the reporting variant is off).
// (Its diagnostics aren't shown.)
static bool tape_test_warning_errors(TapeTestPaths* paths, const char* tape_log)
{
#define BUSTER_TAPE_TEST_CLEAN "int twice(int x) { return x + x; }\n"
#define BUSTER_TAPE_TEST_UNUSED "int twice(int x) { int unused; return x + x; }\n"
#define BUSTER_TAPE_TEST_PARAMETER "int first(int x, int y) { return x; }\n"
#define BUSTER_TAPE_TEST_ZERO "struct zero { int n; int items[0]; };\nint count(struct zero* z) { return z->n; }\n"
#define BUSTER_TAPE_TEST_ADDRESS "int value; int check(void) { return &value == 0; }\n"
#define BUSTER_TAPE_TEST_RANGE "int items[3] = { [0 ... 2] = 1 };\n"
#define BUSTER_TAPE_TEST_BIGFRAME "int frame(void) { char buffer[64]; buffer[0] = 1; return buffer[0]; }\n"
#define BUSTER_TAPE_TEST_EMPTY "struct empty { };\n"
#define BUSTER_TAPE_TEST_TYPEDEF "int twice(int x) { typedef int number; return x + x; }\n"
#define BUSTER_TAPE_TEST_NARROWED "char narrowed(void) { return 300; }\n"
#define BUSTER_TAPE_TEST_REARMED "#pragma clang diagnostic warning \"-Wconstant-conversion\"\nchar narrowed(void) { return 300; }\n"
#define BUSTER_TAPE_TEST_INTEGER "int* made(void) { return 1; }\n"
    static const struct
    {
        const char* options[4];
        const char* source;
        uint32_t leaves;    // 0: the path writes the unit; 1: it reads it and leaves; 2: it doesn't read it
    } cases[] = {
        { { "-Werror" }, BUSTER_TAPE_TEST_CLEAN, 0 },
        { { "-Wno-error" }, BUSTER_TAPE_TEST_CLEAN, 0 },
        { { "-Wall", "-Werror" }, BUSTER_TAPE_TEST_CLEAN, 0 },
        { { "-Wall", "-Werror", "-Wno-error=unused-variable", "-Werror=unused-label" }, BUSTER_TAPE_TEST_CLEAN, 0 },
        { { "-Wall", "-Werror=return-type" }, BUSTER_TAPE_TEST_CLEAN, 0 },
        { { "-Wno-error=int-conversion" }, BUSTER_TAPE_TEST_CLEAN, 0 },
        { { "-Wall", "-Werror" }, BUSTER_TAPE_TEST_UNUSED, 1 },
        { { "-Werror" }, BUSTER_TAPE_TEST_UNUSED, 0 },
        { { "-Werror=unused-variable" }, BUSTER_TAPE_TEST_CLEAN, 0 },
        { { "-Werror=unused-variable" }, BUSTER_TAPE_TEST_UNUSED, 1 },
        { { "-w", "-Wall", "-Werror=unused-variable" }, BUSTER_TAPE_TEST_CLEAN, 2 },
        { { "-Wall", "-Werror=shadow" }, BUSTER_TAPE_TEST_CLEAN, 2 },
        { { "-Wno-error=nonesuch" }, BUSTER_TAPE_TEST_CLEAN, 2 },
        // -Wextra and -W, its old spelling, with -Wextra's checks (#4250's third slice).
        { { "-Wextra" }, BUSTER_TAPE_TEST_CLEAN, 0 },
        { { "-W" }, BUSTER_TAPE_TEST_CLEAN, 0 },
        { { "-Wall", "-Wextra", "-Werror=sign-compare", "-Werror=unused-parameter" }, BUSTER_TAPE_TEST_CLEAN, 0 },
        // (An unused parameter the -Wall variant that reports says, #4647, but as an error.)
        { { "-Wall", "-Wextra" }, BUSTER_TAPE_TEST_PARAMETER, 0 },
        { { "-Wall", "-Wextra", "-Werror=unused-parameter" }, BUSTER_TAPE_TEST_PARAMETER, 1 },
        { { "-Wall", "-Wextra", "-Werror" }, BUSTER_TAPE_TEST_PARAMETER, 1 },
        { { "-Wall" }, BUSTER_TAPE_TEST_PARAMETER, 0 },
        { { "-Wall", "-Werror=sign-compare" }, BUSTER_TAPE_TEST_CLEAN, 0 },
        // A group -Wall or -Wextra holds turns their checks on; -Wno- of a known group turns warnings off (#4250).
        { { "-Wunused-variable" }, BUSTER_TAPE_TEST_UNUSED, 1 },
        { { "-Wunused-parameter" }, BUSTER_TAPE_TEST_PARAMETER, 0 },
        { { "-Wunused-parameter", "-Wno-shift-op-parentheses" }, BUSTER_TAPE_TEST_PARAMETER, 1 },
        { { "-Wall", "-Wno-unused-variable" }, BUSTER_TAPE_TEST_CLEAN, 0 },
        { { "-Wall", "-Wextra", "-Wno-unused-parameter", "-Wno-sign-compare" }, BUSTER_TAPE_TEST_CLEAN, 0 },
        { { "-Wno-everything" }, BUSTER_TAPE_TEST_CLEAN, 0 },
        { { "-Wfatal-errors", "-Wno-system-headers" }, BUSTER_TAPE_TEST_CLEAN, 0 },
        { { "-Wshadow" }, BUSTER_TAPE_TEST_CLEAN, 2 },
        { { "-Weverything" }, BUSTER_TAPE_TEST_CLEAN, 2 },
        // -Wpedantic, -pedantic, -pedantic-errors, -Wformat=2 and -Wformat-nonliteral, with the -Wall variant's checks
        // of what they turn on (#4648).
        { { "-Wpedantic" }, BUSTER_TAPE_TEST_CLEAN, 0 },
        { { "-pedantic" }, BUSTER_TAPE_TEST_CLEAN, 0 },
        { { "-Wall", "-pedantic-errors" }, BUSTER_TAPE_TEST_CLEAN, 0 },
        { { "-Wformat=2" }, BUSTER_TAPE_TEST_CLEAN, 0 },
        { { "-Wformat-nonliteral" }, BUSTER_TAPE_TEST_CLEAN, 0 },
        { { "-Wpedantic" }, BUSTER_TAPE_TEST_ZERO, 1 },
        { { "-Wall", "-pedantic" }, BUSTER_TAPE_TEST_ZERO, 1 },
        { { "-Wall" }, BUSTER_TAPE_TEST_ZERO, 0 },
        { { "-Wconversion" }, BUSTER_TAPE_TEST_CLEAN, 2 },
        { { "-Wno-nonesuch" }, BUSTER_TAPE_TEST_CLEAN, 2 },
        // -Wsystem-headers stays the full pipeline's (#4648): under it clang's headers' -Wgcc-compat prints there
        // (tests/peak-rss.c's differential), and the path has no check for an attribute in that position yet.
        { { "-Wsystem-headers" }, BUSTER_TAPE_TEST_CLEAN, 2 },
        // More groups neither -Wall nor -Wextra holds (#4648): -WNAME and -Werror=NAME of them leave the path its
        // clean units and leave a unit the full pipeline prints for; groups with no check stay the full pipeline's.
        { { "-Waddress" }, BUSTER_TAPE_TEST_CLEAN, 0 },
        { { "-Waddress" }, BUSTER_TAPE_TEST_ADDRESS, 1 },
        { { "-Werror=address" }, BUSTER_TAPE_TEST_ADDRESS, 1 },
        { { "-Werror=gnu-empty-struct" }, BUSTER_TAPE_TEST_EMPTY, 1 },
        { { "-Wmost" }, BUSTER_TAPE_TEST_CLEAN, 0 },
        { { "-Wunused-local-typedefs" }, BUSTER_TAPE_TEST_TYPEDEF, 1 },
        { { "-Wmissing-variable-declarations" }, BUSTER_TAPE_TEST_CLEAN, 2 },
        { { "-Werror=missing-variable-declarations" }, BUSTER_TAPE_TEST_CLEAN, 2 },
        { { "-Wgnu" }, BUSTER_TAPE_TEST_RANGE, 1 },
        { { "-Wgnu-designator" }, BUSTER_TAPE_TEST_RANGE, 1 },
        { { "-Wpedantic" }, BUSTER_TAPE_TEST_RANGE, 0 },
        // The driver options with a value (#4648): the full pipeline prints nothing for them, a big frame included.
        { { "-Wframe-larger-than=16" }, BUSTER_TAPE_TEST_CLEAN, 0 },
        { { "-Wframe-larger-than=16" }, BUSTER_TAPE_TEST_BIGFRAME, 0 },
        { { "-Wlarger-than=16" }, BUSTER_TAPE_TEST_CLEAN, 0 },
        { { "-Wundef-prefix=FOO_" }, BUSTER_TAPE_TEST_CLEAN, 0 },
        // A default warning the command can't print leaves no unit (#4733, CTapeRequest.quiet_families): -w,
        // -Wno-everything, -Wno- of its group or a parent's; another's -Wno- doesn't, nor a pragma that turns it back on;
        // and an error by default (-Wint-conversion's) leaves under -w too.
        { { NULL }, BUSTER_TAPE_TEST_NARROWED, 1 },
        { { "-w" }, BUSTER_TAPE_TEST_NARROWED, 0 },
        { { "-Wno-everything" }, BUSTER_TAPE_TEST_NARROWED, 0 },
        { { "-Wno-constant-conversion" }, BUSTER_TAPE_TEST_NARROWED, 0 },
        { { "-Wall", "-Wno-constant-conversion" }, BUSTER_TAPE_TEST_NARROWED, 0 },
        { { "-Wno-literal-conversion" }, BUSTER_TAPE_TEST_NARROWED, 1 },
        { { "-Wno-constant-conversion" }, BUSTER_TAPE_TEST_REARMED, 1 },
        { { "-w" }, BUSTER_TAPE_TEST_INTEGER, 1 },
    };
#undef BUSTER_TAPE_TEST_CLEAN
#undef BUSTER_TAPE_TEST_UNUSED
#undef BUSTER_TAPE_TEST_PARAMETER
#undef BUSTER_TAPE_TEST_ZERO
#undef BUSTER_TAPE_TEST_ADDRESS
#undef BUSTER_TAPE_TEST_RANGE
#undef BUSTER_TAPE_TEST_BIGFRAME
#undef BUSTER_TAPE_TEST_EMPTY
#undef BUSTER_TAPE_TEST_TYPEDEF
#undef BUSTER_TAPE_TEST_NARROWED
#undef BUSTER_TAPE_TEST_REARMED
#undef BUSTER_TAPE_TEST_INTEGER
    bool ok = true;
    for (uint32_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i += 1)
    {
        char* arguments[10] = { (char*)"buster", (char*)"-c" };
        int count = 2;
        for (uint32_t o = 0; o < 4u && cases[i].options[o] != NULL; o += 1)
        {
            arguments[count++] = (char*)cases[i].options[o];
        }
        arguments[count++] = paths->source;
        arguments[count++] = (char*)"-o";
        arguments[count++] = paths->object;
        arguments[count] = NULL;
        (void)unlink(paths->object);
        int status = -1;
        if (tape_test_write(paths->source, cases[i].source, strlen(cases[i].source)))
        {
            fflush(stderr);
            const int saved = dup(2);
            const int quiet = open("/dev/null", O_WRONLY);
            if (saved >= 0 && quiet >= 0 && dup2(quiet, 2) == 2)
            {
                status = tape_test_driver(arguments, count, tape_log);
                (void)dup2(saved, 2);
            }
            if (saved >= 0)
            {
                close(saved);
            }
            if (quiet >= 0)
            {
                close(quiet);
            }
        }
        uint64_t size = 0;
        uint8_t* const object = tape_test_read(paths->object, &size);
        const bool by_tape = object != NULL && memmem(object, (size_t)size, "buster tape", 11) != NULL;
        bool has_reason = false;
        const uint32_t lines = tape_test_log_lines(tape_log, NULL, &has_reason);
        const bool passed = by_tape == (cases[i].leaves == 0) && (!by_tape || status == 0) && lines == (cases[i].leaves == 1 ? 1u : 0u);
        if (!passed)
        {
            fprintf(stderr, "test-tape: warning errors, case %u (%s%s%s%s%s%s%s): status %d, %u lines of the path's reasons, the object %s\n", i, cases[i].options[0],
                    cases[i].options[1] != NULL ? " " : "", cases[i].options[1] != NULL ? cases[i].options[1] : "",
                    cases[i].options[2] != NULL ? " " : "", cases[i].options[2] != NULL ? cases[i].options[2] : "",
                    cases[i].options[3] != NULL ? " " : "", cases[i].options[3] != NULL ? cases[i].options[3] : "", status, lines,
                    object == NULL ? "is missing" : by_tape ? "is the tape path's" : "is another path's");
        }
        free(object);
        ok = ok && passed;
    }
    return ok;
}

// Programs whose code is the driver's rows (CTapeRequest.x86_vector, x86_row), which the cases above compile without a
// driver and can't run (#4252): each unit compiled by the driver for x86-64-v4 (AVX-512F, BW, DQ and VL, which every
// host of the compiler has), loud, is the path's, its reasons' log empty, and its run gives clang -O0's value.
static bool tape_test_driver_programs(TapeTestPaths* paths, const char* tape_log)
{
    static const struct
    {
        const char* name;
        const char* source_path;
        int64_t argument;
        int64_t expected;
    } cases[] = {
        { "__builtin_elementwise_max and _min of integer vectors", "tests/tape/selfhost/elementwise-extremes.c", 1, INT64_C(1400772135520433967) },
        { "the same of another seed", "tests/tape/selfhost/elementwise-extremes.c", -7, INT64_C(2897409527222632104) },
        { "__builtin_elementwise_clzg of integer vectors", "tests/tape/selfhost/elementwise-clzg.c", 1, INT64_C(1314882838519183021) },
        { "the same of another seed", "tests/tape/selfhost/elementwise-clzg.c", -7, INT64_C(3298399359855446293) },
        { "__builtin_convertvector between vectors of one count", "tests/tape/selfhost/convertvector.c", 1, INT64_C(2949385386604767578) },
        { "the same of another seed", "tests/tape/selfhost/convertvector.c", -7, INT64_C(3532158765453791060) },
        { "__builtin_elementwise_popcount of integer vectors", "tests/tape/selfhost/elementwise-popcount.c", 1, INT64_C(6047303700060521134) },
        { "the same of another seed", "tests/tape/selfhost/elementwise-popcount.c", -7, INT64_C(4454641533011192977) },
        { "__builtin_elementwise_fshl and fshr of integer vectors", "tests/tape/selfhost/elementwise-funnel.c", 1, INT64_C(7633588102290416058) },
        { "the same of another seed", "tests/tape/selfhost/elementwise-funnel.c", -7, INT64_C(900679518337740691) },
        { "__builtin_reduce_* of integer vectors", "tests/tape/selfhost/reduce.c", 1, INT64_C(1547352328039166890) },
        { "the same of another seed", "tests/tape/selfhost/reduce.c", -7, INT64_C(6627057994122145371) },
        { "x86 builtins' immediates of sizeof, _Alignof and unsigned and long constants", "tests/tape/selfhost/x86-immediates.c", 1, INT64_C(1003101201003) },
        { "the same of a negative value", "tests/tape/selfhost/x86-immediates.c", -3, INT64_C(-3008902803009) },
        { "functions of clang's preserve_most convention", "tests/tape/selfhost/preserve-most.c", 1, INT64_C(53544176273) },
        { "the same of another seed", "tests/tape/selfhost/preserve-most.c", -7, INT64_C(51425054525) },
        { "functions in sections of their own, by file-scope assembly, #pragma clang section and an attribute", "tests/tape/selfhost/function-sections.c", 1, INT64_C(7969) },
        { "the same of another seed", "tests/tape/selfhost/function-sections.c", -7, INT64_C(-11234) },
        { "the classifications of every floating type: x87 encodings, strictfp code, isfpclass's masks, fpclassify, canonicalize", "tests/tape/selfhost/float-classes.c", 1,
          INT64_C(-3425869393261485576) },
        { "the same of another seed", "tests/tape/selfhost/float-classes.c", -7, INT64_C(-7071516685582481072) },
        { "naked functions: asm statements alone, called directly and through a pointer", "tests/tape/selfhost/naked.c", 1, INT64_C(42301040) },
        { "the same of another seed", "tests/tape/selfhost/naked.c", -7, INT64_C(-296099024) },
    };
    bool ok = true;
    for (uint32_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i += 1)
    {
        char* arguments[] = { (char*)"buster", (char*)"-c", (char*)"-march=x86-64-v4", (char*)cases[i].source_path, (char*)"-o", paths->object, NULL };
        (void)unlink(paths->object);
        const int status = tape_test_driver(arguments, 6, tape_log);
        uint64_t size = 0;
        uint8_t* const object = tape_test_read(paths->object, &size);
        const bool by_tape = object != NULL && memmem(object, (size_t)size, "buster tape", 11) != NULL;
        bool has_reason = false;
        const uint32_t lines = tape_test_log_lines(tape_log, NULL, &has_reason);
        const bool passed = status == 0 && by_tape && lines == 0 && tape_test_call(object, size, cases[i].name, cases[i].argument, cases[i].expected);
        if (!passed)
        {
            fprintf(stderr, "test-tape: the driver's programs, %s: status %d, the object %s, %u lines of the tape path's reasons\n", cases[i].name, status,
                    object == NULL ? "is missing" : by_tape ? "is the tape path's" : "is another path's", lines);
        }
        free(object);
        ok = ok && passed;
    }
    return ok;
}

// SOURCE_DATE_EPOCH (#4251): a unit that spells __DATE__ and __TIME__ is the path's under a valid one, and its run is
// clang's value under it (both in UTC, at 2023's, at the last second clang takes and at 0); an invalid one, a suffix or
// a time past the year 9999, leaves the command to the full pipeline, whose fatal error is clang's, so no object.
static bool tape_test_source_date_epoch(TapeTestPaths* paths, const char* tape_log)
{
    static const struct
    {
        const char* epoch;
        int64_t expected;      // run(1)'s, or 0: the command fails without an object
    } cases[] = {
        { "1700000000", INT64_C(4421495747305133228) },
        { "253402300799", INT64_C(-4377774179906158684) },
        { "0", INT64_C(-7690608277444109402) },
        { "17x", 0 },
        { "253402300800", 0 },
        { "-1", 0 },
    };
    bool ok = true;
    for (uint32_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i += 1)
    {
        char* arguments[] = { (char*)"buster", (char*)"-c", (char*)"tests/tape/selfhost/source-date-epoch.c", (char*)"-o", paths->object, NULL };
        (void)unlink(paths->object);
        tape_test_driver_epoch = cases[i].epoch;
        const int status = tape_test_driver(arguments, 5, tape_log);
        tape_test_driver_epoch = NULL;
        uint64_t size = 0;
        uint8_t* const object = tape_test_read(paths->object, &size);
        const bool by_tape = object != NULL && memmem(object, (size_t)size, "buster tape", 11) != NULL;
        bool has_reason = false;
        const uint32_t lines = tape_test_log_lines(tape_log, NULL, &has_reason);
        const bool passed = cases[i].expected != 0 ? status == 0 && by_tape && lines == 0 && tape_test_call(object, size, "SOURCE_DATE_EPOCH's date and time", 1, cases[i].expected)
                                                   : status != 0 && object == NULL && lines == 0;
        if (!passed)
        {
            fprintf(stderr, "test-tape: SOURCE_DATE_EPOCH=%s: status %d, the object %s, %u lines of the tape path's reasons\n", cases[i].epoch, status,
                    object == NULL ? "is missing" : by_tape ? "is the tape path's" : "is another path's", lines);
        }
        free(object);
        ok = ok && passed;
    }
    if (ok)
    {
        printf("test-tape: SOURCE_DATE_EPOCH's __DATE__ and __TIME__ were clang's by the tape path at three times, and three invalid ones left the command to the full pipeline's error\n");
    }
    return ok;
}

// #4252's preserve_most probe: `function` called with rax, rcx, rdx, rsi, rdi, r8, r9 and r10 set from registers[0]
// to [7], whose values after it are stored back there (r11, which the convention doesn't keep, holds the callee). Every
// memory operand's instruction is spelled with its size, as buster's assembler wants it in the bootstrap's stage 2.
static __attribute__((naked, noinline)) void tape_test_preserve_probe(const void* function __attribute__((unused)), uint64_t* registers __attribute__((unused)))
{
    __asm__("pushq %rbx\n"
            "pushq %rbp\n"
            "pushq %r12\n"
            "pushq %r13\n"
            "pushq %r14\n"
            "pushq %r15\n"
            "pushq %rsi\n"
            "movq %rdi, %r11\n"
            "movq 0(%rsi), %rax\n"
            "movq 8(%rsi), %rcx\n"
            "movq 16(%rsi), %rdx\n"
            "movq 32(%rsi), %rdi\n"
            "movq 40(%rsi), %r8\n"
            "movq 48(%rsi), %r9\n"
            "movq 56(%rsi), %r10\n"
            "movq 24(%rsi), %rsi\n"
            "callq *%r11\n"
            "pushq %rsi\n"
            "movq 8(%rsp), %rsi\n"
            "movq %rax, 0(%rsi)\n"
            "movq %rcx, 8(%rsi)\n"
            "movq %rdx, 16(%rsi)\n"
            "popq 24(%rsi)\n"
            "movq %rdi, 32(%rsi)\n"
            "movq %r8, 40(%rsi)\n"
            "movq %r9, 48(%rsi)\n"
            "movq %r10, 56(%rsi)\n"
            "popq %rsi\n"
            "popq %r15\n"
            "popq %r14\n"
            "popq %r13\n"
            "popq %r12\n"
            "popq %rbp\n"
            "popq %rbx\n"
            "retq\n");
}

// The FDE of the function at `start` in .text, its offset in .eh_frame (whose relocations name the function's start),
// or UINT64_MAX.
static uint64_t tape_test_fde_of(const uint8_t* object, uint64_t size, uint64_t start)
{
    uint64_t found = UINT64_MAX;
    uint32_t index = 0;
    Elf64_Shdr relocations;
    if (tape_test_named_sections(object, size, ".rela.eh_frame", &index, &relocations) == 1u && relocations.sh_offset <= size && size - relocations.sh_offset >= relocations.sh_size)
    {
        for (uint64_t at = 0; at + sizeof(Elf64_Rela) <= relocations.sh_size && found == UINT64_MAX; at += sizeof(Elf64_Rela))
        {
            Elf64_Rela rela;
            memcpy(&rela, object + relocations.sh_offset + at, sizeof(rela));
            found = rela.r_addend == (int64_t)start && rela.r_offset >= 8u ? rela.r_offset - 8u : UINT64_MAX;
        }
    }
    return found;
}

// A preserve_most function's FDE and code (#4252): every register the convention keeps but `kept`'s complement (rax
// where the result is there) has one DW_CFA_offset rule, all at one place, no other register but rbp and the homes'
// has one, and the instructions just before that place are the stores of those registers to the slots the rules name;
// the loads of the same slots are before a `leave; ret` each, after the homes' restores, and there is one at least.
// NULL, or what is wrong.
static const char* tape_test_preserve_shape(const uint8_t* object, uint64_t size, const Elf64_Sym* symbol, uint32_t kept)
{
    static const uint8_t dwarf_of[8] = { 0, 2, 1, 4, 5, 8, 9, 10 };
    static const uint8_t encoding_of[8] = { 0, 1, 2, 6, 7, 8, 9, 10 };
    const char* wrong = NULL;
    uint32_t index = 0;
    Elf64_Shdr frames;
    Elf64_Shdr text;
    const uint64_t fde = tape_test_fde_of(object, size, symbol->st_value);
    if (fde == UINT64_MAX || tape_test_named_sections(object, size, ".eh_frame", &index, &frames) != 1u || tape_test_named_sections(object, size, ".text", &index, &text) != 1u ||
        frames.sh_offset > size || size - frames.sh_offset < frames.sh_size || fde + 20u > frames.sh_size || text.sh_offset > size || size - text.sh_offset < text.sh_size ||
        symbol->st_value + symbol->st_size > text.sh_size)
    {
        wrong = "no FDE begins at the function, or its sections couldn't be read";
    }
    uint32_t length = 0;
    if (wrong == NULL)
    {
        memcpy(&length, object + frames.sh_offset + fde, 4);
        wrong = fde + 4u + length > frames.sh_size ? "an FDE past its section" : NULL;
    }
    // The rules: each register's slot (cfa - 8 N, rbp + 16 - 8 N) and the place it holds from.
    int32_t slot[16];
    uint32_t place[16];
    uint32_t ruled = 0;
    uint32_t homes = 0;
    uint32_t at = 0;
    const uint8_t* const code = object + text.sh_offset + symbol->st_value;
    for (uint64_t i = 17u; wrong == NULL && i < 4u + length;)
    {
        const uint8_t op = object[frames.sh_offset + fde + i];
        const uint8_t argument = i + 1u < 4u + length ? object[frames.sh_offset + fde + i + 1u] : 0u;
        if ((op & 0xc0u) == 0x40u)
        {
            at += op & 0x3fu;
            i += 1u;
        }
        else if (op == 0x02u)
        {
            at += argument;
            i += 2u;
        }
        else if (op == 0x0eu || op == 0x0du)
        {
            i += 2u;
        }
        else if (op == 0x0au || op == 0x0bu)
        {
            // An epilogue's remember/restore_state bracket (#4734): the state it keeps is the prologue's, read above.
            i += 1u;
        }
        else if (op == 0x0cu)
        {
            // DW_CFA_def_cfa's two uleb128 arguments (an epilogue's rsp+8).
            i += 1u;
            for (uint32_t arg = 0; arg < 2u; arg += 1u)
            {
                while (i < 4u + length && (object[frames.sh_offset + fde + i] & 0x80u) != 0)
                {
                    i += 1u;
                }
                i += 1u;
            }
        }
        else if ((op & 0xc0u) == 0xc0u)
        {
            // DW_CFA_restore: an epilogue's rbp to the caller's, no slot of this function's to read.
            i += 1u;
        }
        else if ((op & 0xc0u) == 0x80u && (op & 0x3fu) < 16u)
        {
            const uint32_t reg = op & 0x3fu;
            wrong = ((ruled >> reg) & 1u) != 0 ? "a register saved twice" : (argument & 0x80u) != 0 ? "a rule the test doesn't read" : NULL;
            ruled |= 1u << reg;
            slot[reg] = 16 - 8 * (int32_t)argument;
            place[reg] = at;
            homes += (uint32_t)(reg == 3u || reg >= 12u);
            i += 2u;
        }
        else if (op == 0u)
        {
            i += 1u;
        }
        else
        {
            wrong = "a rule the test doesn't read";
        }
    }
    uint32_t expected = 0;
    uint32_t count = 0;
    for (uint32_t r = 0; r < 8u; r += 1)
    {
        expected |= ((kept >> r) & 1u) != 0 ? 1u << dwarf_of[r] : 0u;
        count += (kept >> r) & 1u;
    }
    if (wrong == NULL && (ruled & ~(1u << 6) & ~(1u << 3) & ~(UINT32_C(0xf) << 12)) != expected)
    {
        wrong = "the FDE's rules save other registers than the convention keeps";
    }
    // The stores before the rules' place, and the loads before each return.
    uint8_t stores[8][4];
    uint8_t loads[8][4];
    uint32_t saves_at = UINT32_MAX;
    uint32_t n = 0;
    for (uint32_t r = 0; wrong == NULL && r < 8u; r += 1)
    {
        if (((kept >> r) & 1u) != 0)
        {
            const uint32_t reg = encoding_of[r];
            const uint32_t dwarf = dwarf_of[r];
            saves_at = saves_at == UINT32_MAX ? place[dwarf] : saves_at;
            wrong = place[dwarf] != saves_at ? "saves' rules at two places" : slot[dwarf] < -128 ? "a slot the test doesn't read" : NULL;
            const uint8_t encoded[4] = { (uint8_t)(0x48u | (reg >= 8u ? 4u : 0u)), 0x89, (uint8_t)(0x45u | ((reg & 7u) << 3)), (uint8_t)(int8_t)slot[dwarf] };
            memcpy(stores[n], encoded, 4);
            memcpy(loads[n], encoded, 4);
            loads[n][1] = 0x8b;
            n += 1u;
        }
    }
    if (wrong == NULL && (saves_at < 4u * count || saves_at > symbol->st_size))
    {
        wrong = "the saves' rules aren't at a place in the function";
    }
    for (uint32_t k = 0; wrong == NULL && k < n; k += 1)
    {
        bool stored = false;
        for (uint32_t j = 0; j < n; j += 1)
        {
            stored |= memcmp(code + saves_at - 4u * count + 4u * j, stores[k], 4) == 0;
        }
        wrong = stored ? NULL : "the saves before the rules' place aren't the registers' stores to the rules' slots";
    }
    uint32_t returns = 0;
    for (uint64_t o = 0; wrong == NULL && o + 4u * count + 4u * homes + 2u <= symbol->st_size; o += 1u)
    {
        bool loaded = true;
        for (uint32_t k = 0; k < n && loaded; k += 1)
        {
            bool found = false;
            for (uint32_t j = 0; j < n; j += 1)
            {
                found |= memcmp(code + o + 4u * j, loads[k], 4) == 0;
            }
            loaded = found;
        }
        if (loaded)
        {
            const uint8_t* const after = code + o + 4u * count + 4u * homes;
            wrong = after[0] == 0xc9 && after[1] == 0xc3 ? NULL : "the saved registers' loads before something but the homes' restores and `leave; ret`";
            returns += 1u;
        }
    }
    if (wrong == NULL && returns == 0)
    {
        wrong = "no return with the saved registers' loads";
    }
    return wrong;
}

// #4252's naked functions: tests/tape/selfhost/naked.c by the driver under each option that puts code or a frame's
// description around a function. Under -g the unit leaves with the naked function's reason; under the others each
// function's code is its templates' bytes alone after what clang keeps before them too (-fcf-protection's endbr64,
// -fpatchable-function-entry's nops past the symbol; the stack protector's canary none), its FDE has no rule
// (DW_CFA_nop's: clang's CFA is the CIE's rsp + 8 throughout), and run's value is clang's.
static __attribute__((no_sanitize("function"))) bool tape_test_naked(TapeTestPaths* paths, const char* tape_log)
{
    static const struct
    {
        const char* option;
        uint64_t before;       // the code before the templates', past the symbol
    } sets[] = {
        { NULL, 0 },
        { "-g", 0 },
        { "-fstack-protector-all", 0 },
        { "-fcf-protection=branch", 4u },
        { "-fpatchable-function-entry=5,2", 3u },
    };
    static const struct
    {
        const char* name;
        uint64_t size;
    } functions[] = {
        { "naked_add", 5u },
        { "naked_narrow", 17u },
        { "naked_global", 8u },
        { "naked_scale", 12u },
    };
    bool ok = true;
    for (uint32_t set = 0; set < sizeof(sets) / sizeof(sets[0]) && ok; set += 1)
    {
        char* arguments[] = { (char*)"buster", (char*)"-c", (char*)"-march=x86-64-v4", (char*)"tests/tape/selfhost/naked.c", (char*)"-o", paths->object, NULL, NULL };
        int count = 6;
        if (sets[set].option != NULL)
        {
            arguments[6] = arguments[5];
            arguments[5] = arguments[4];
            arguments[4] = arguments[3];
            arguments[3] = (char*)sets[set].option;
            count = 7;
        }
        (void)unlink(paths->object);
        const int status = tape_test_driver(arguments, count, tape_log);
        uint64_t size = 0;
        uint8_t* const object = tape_test_read(paths->object, &size);
        const bool by_tape = object != NULL && memmem(object, (size_t)size, "buster tape", 11) != NULL;
        bool has_reason = false;
        const uint32_t lines = tape_test_log_lines(tape_log, "a naked function whose body isn't asm statements alone, or one under -g", &has_reason);
        const bool debug = sets[set].option != NULL && strcmp(sets[set].option, "-g") == 0;
        const char* wrong = NULL;
        if (debug)
        {
            wrong = status != 0 || object == NULL || by_tape || lines != 1u || !has_reason ? "no leave with the naked function's reason" : NULL;
        }
        else
        {
            wrong = status != 0 || !by_tape || lines != 0 ? "an object not the tape path's" : NULL;
            Elf64_Shdr frames;
            uint32_t index = 0;
            const bool framed = wrong == NULL && tape_test_named_sections(object, size, ".eh_frame", &index, &frames) == 1u && frames.sh_offset <= size &&
                                size - frames.sh_offset >= frames.sh_size;
            wrong = wrong == NULL && !framed ? "no .eh_frame" : wrong;
            for (uint32_t f = 0; f < sizeof(functions) / sizeof(functions[0]) && wrong == NULL; f += 1)
            {
                Elf64_Sym symbol;
                memset(&symbol, 0, sizeof(symbol));
                const bool found = tape_test_typed_symbol(object, size, functions[f].name, STT_FUNC, &symbol);
                wrong = !found || symbol.st_size != sets[set].before + functions[f].size ? "a function whose code isn't its templates'" : NULL;
                const uint64_t fde = wrong == NULL ? tape_test_fde_of(object, size, symbol.st_value) : UINT64_MAX;
                uint32_t length = 0;
                if (wrong == NULL && fde != UINT64_MAX && fde + 4u <= frames.sh_size)
                {
                    memcpy(&length, object + frames.sh_offset + fde, 4);
                }
                wrong = wrong == NULL && (fde == UINT64_MAX || length < 13u || fde + 4u + length > frames.sh_size) ? "no FDE at a naked function" : wrong;
                for (uint64_t i = 17u; wrong == NULL && i < 4u + length; i += 1u)
                {
                    wrong = object[frames.sh_offset + fde + i] != 0 ? "a naked function's FDE with a rule" : NULL;
                }
                if (wrong != NULL)
                {
                    fprintf(stderr, "test-tape: naked: %s: %s\n", functions[f].name, wrong);
                }
            }
            // run's value, as the driver's rows read it.
            TapeTestProgram program;
            const char* why = NULL;
            const bool loaded = wrong == NULL && tape_test_load(object, size, &program, &why);
            Elf64_Sym run;
            memset(&run, 0, sizeof(run));
            wrong = wrong == NULL && (!loaded || !tape_test_typed_symbol(object, size, "run", STT_FUNC, &run) || run.st_shndx >= BUSTER_TAPE_TEST_SECTIONS) ? "run couldn't be loaded" : wrong;
            if (wrong == NULL)
            {
                long (*const function)(long) = (long (*)(long))(void*)(program.base + program.address[run.st_shndx] + run.st_value);
                wrong = function(1) != 42301040L || function(-7) != -296099024L ? "run's value isn't clang's" : NULL;
            }
            if (loaded)
            {
                tape_test_unload(&program);
            }
        }
        if (wrong != NULL)
        {
            fprintf(stderr, "test-tape: naked under %s: %s (status %d, %u lines of the tape path's reasons)\n", sets[set].option != NULL ? sets[set].option : "no options", wrong,
                    status, lines);
            ok = false;
        }
        free(object);
    }
    if (ok)
    {
        printf("test-tape: naked functions' code was their templates' alone with FDEs without rules under %u sets of options, and -g's left\n",
               (uint32_t)(sizeof(sets) / sizeof(sets[0])) - 1u);
    }
    return ok;
}

// #4252's preserve_most: tests/tape/selfhost/preserve-most.c's functions of the convention, compiled by the driver under
// each set of options that changes a function's frame (none; the stack protector's slot and checks; -fcf-protection's
// endbr64 and -fpatchable-function-entry's nops before the prologue, which move its rules' places), each called by the
// probe with every general register set, for each of its paths: each register the convention keeps has its value
// again (rax too where the result isn't there), and each function's FDE and code have the convention's shape
// (tape_test_preserve_shape).
static __attribute__((no_sanitize("function"))) bool tape_test_preserve_most(TapeTestPaths* paths, const char* tape_log)
{
    static const char* const option_sets[][2] = {
        { "-march=x86-64-v4", NULL },
        { "-march=x86-64-v4", "-fstack-protector-all" },
        { "-march=x86-64-v4", "-fcf-protection=branch" },
        { "-march=x86-64-v4", "-fpatchable-function-entry=5,2" },
    };
    // Each function, the registers it keeps (BUSTER_TAPE_PRESERVE_*'s order: rax, rcx, rdx, rsi, rdi, r8, r9, r10) and
    // whether its first two arguments (rdi, rsi) are the ones the test varies.
    static const struct
    {
        const char* name;
        uint32_t kept;
    } functions[] = {
        { "preserve_void", 0xffu },
        { "preserve_long", 0xfeu },
        { "preserve_pointer", 0xfeu },
        { "preserve_double", 0xffu },
        { "preserve_pair", 0xffu },
        { "preserve_static", 0xfeu },
    };
    bool ok = true;
    for (uint32_t set = 0; set < sizeof(option_sets) / sizeof(option_sets[0]) && ok; set += 1)
    {
        char* arguments[] = { (char*)"buster", (char*)"-c", (char*)option_sets[set][0], (char*)"tests/tape/selfhost/preserve-most.c", (char*)"-o", paths->object, NULL, NULL };
        int count = 6;
        if (option_sets[set][1] != NULL)
        {
            arguments[6] = arguments[5];
            arguments[5] = arguments[4];
            arguments[4] = arguments[3];
            arguments[3] = (char*)option_sets[set][1];
            count = 7;
        }
        (void)unlink(paths->object);
        const int status = tape_test_driver(arguments, count, tape_log);
        uint64_t size = 0;
        uint8_t* const object = tape_test_read(paths->object, &size);
        const bool by_tape = object != NULL && memmem(object, (size_t)size, "buster tape", 11) != NULL;
        bool has_reason = false;
        const uint32_t lines = tape_test_log_lines(tape_log, NULL, &has_reason);
        const char* const options = option_sets[set][1] != NULL ? option_sets[set][1] : "no options";
        TapeTestProgram program;
        const char* why = NULL;
        const bool loaded = status == 0 && by_tape && lines == 0 && tape_test_load(object, size, &program, &why);
        ok = loaded;
        if (!ok)
        {
            fprintf(stderr, "test-tape: preserve_most under %s: status %d, the object %s, %u lines of the tape path's reasons%s%s\n", options, status,
                    object == NULL ? "is missing" : by_tape ? "is the tape path's" : "is another path's", lines, why != NULL ? ": " : "", why != NULL ? why : "");
        }
        for (uint32_t f = 0; f < sizeof(functions) / sizeof(functions[0]) && ok; f += 1)
        {
            Elf64_Sym symbol;
            memset(&symbol, 0, sizeof(symbol));
            const char* wrong = !tape_test_typed_symbol(object, size, functions[f].name, STT_FUNC, &symbol) || symbol.st_shndx >= BUSTER_TAPE_TEST_SECTIONS ? "no symbol" : NULL;
            wrong = wrong != NULL ? wrong : tape_test_preserve_shape(object, size, &symbol, functions[f].kept);
            const void* const function = wrong == NULL ? (const void*)(program.base + program.address[symbol.st_shndx] + symbol.st_value) : NULL;
            // Several arguments, so that preserve_long's three returns are each taken.
            for (uint64_t a = 0; a < 8u && wrong == NULL; a += 1)
            {
                uint64_t registers[8] = { UINT64_C(0x1111111111111111), UINT64_C(0x2222222222222222), UINT64_C(0x3333333333333333), a * 3u + 1u, a,
                                          UINT64_C(0x6666666666666666), UINT64_C(0x7777777777777777), UINT64_C(0x8888888888888888) };
                uint64_t before[8];
                memcpy(before, registers, sizeof(before));
                tape_test_preserve_probe(function, registers);
                BUSTER_TAPE_TEST_UNPOISON(registers, sizeof(registers));
                for (uint32_t r = 0; r < 8u && wrong == NULL; r += 1)
                {
                    wrong = ((functions[f].kept >> r) & 1u) != 0 && registers[r] != before[r] ? "a register the convention keeps changed" : NULL;
                }
            }
            if (wrong != NULL)
            {
                fprintf(stderr, "test-tape: preserve_most under %s: %s: %s\n", options, functions[f].name, wrong);
                ok = false;
            }
        }
        if (loaded)
        {
            tape_test_unload(&program);
        }
        free(object);
    }
    if (ok)
    {
        printf("test-tape: preserve_most's functions kept their registers under %u sets of options, each with its FDE's rules at its saves\n",
               (uint32_t)(sizeof(option_sets) / sizeof(option_sets[0])));
    }
    return ok;
}
// __builtin_cpu_supports (#4252): a unit that tests features of each word of libgcc's CPU model (the bit 31 of two,
// whose mask is negative as an int), one literal in parentheses and one of two adjacent literals, and the result's
// type, a bool (_Generic's), is the path's, and its run over models the test sets (the loader's own __cpu_model and
// __cpu_features2, tape_test_model_place) gives each feature's bit as clang's code tests it: none, all, each one alone,
// and all but each one, the model's vendor, type and subtype all ones but in the first.
static __attribute__((no_sanitize("function"))) bool tape_test_cpu_supports(TapeTestPaths* paths, const char* tape_log)
{
    static const char source[] = "long run(long x)\n"
                                 "{\n"
                                 "    (void)x;\n"
                                 "    return __builtin_cpu_supports(\"pop\" \"cnt\") | __builtin_cpu_supports(\"avx512vbmi2\") << 1 | __builtin_cpu_supports(((\"gfni\"))) << 2 |\n"
                                 "           __builtin_cpu_supports(\"pconfig\") << 3 | __builtin_cpu_supports(\"xsave\") << 4 | __builtin_cpu_supports(\"x86-64-v3\") << 5 |\n"
                                 "           _Generic(__builtin_cpu_supports(\"sse\"), _Bool: 0, default: 64);\n"
                                 "}\n";
    // Each feature's word of the model's seven (vendor, type, subtype, features[0], then __cpu_features2's three) and bit,
    // LLVM's X86TargetParser.def's.
    static const uint8_t words[6] = { 3, 3, 4, 4, 5, 6 };
    static const uint8_t bits[6] = { 2, 31, 0, 31, 17, 1 };
    char* arguments[] = { (char*)"buster", (char*)"-c", (char*)"-w", paths->source, (char*)"-o", paths->object, NULL };
    bool ok = tape_test_write(paths->source, source, sizeof(source) - 1u);
    (void)unlink(paths->object);
    const int status = ok ? tape_test_driver(arguments, 6, tape_log) : -1;
    uint64_t size = 0;
    uint8_t* const object = tape_test_read(paths->object, &size);
    const bool by_tape = object != NULL && memmem(object, (size_t)size, "buster tape", 11) != NULL;
    bool has_reason = false;
    const uint32_t lines = tape_test_log_lines(tape_log, NULL, &has_reason);
    TapeTestProgram program;
    memset(&program, 0, sizeof(program));
    const char* why = NULL;
    ok = ok && status == 0 && by_tape && lines == 0 && tape_test_load(object, size, &program, &why);
    if (!ok)
    {
        fprintf(stderr, "test-tape: __builtin_cpu_supports: status %d, the object %s, %u lines of the tape path's reasons%s%s\n", status,
                object == NULL ? "is missing" : by_tape ? "is the tape path's" : "is another path's", lines, why != NULL ? ", " : "", why != NULL ? why : "");
    }
    // Pattern 0 none, 1 all, 2 + i feature i alone, 8 + i all but feature i.
    for (uint32_t pattern = 0; ok && pattern < 14u; pattern += 1)
    {
        const uint32_t i = pattern >= 8u ? pattern - 8u : pattern - 2u;
        uint32_t model[7];
        uint64_t expected = 0;
        for (uint32_t w = 0; w < 7u; w += 1)
        {
            model[w] = pattern == 0 ? 0u : pattern == 1u || pattern >= 8u || w < 3u ? UINT32_MAX : 0u;
        }
        if (pattern >= 2u && pattern < 8u)
        {
            model[words[i]] = UINT32_C(1) << bits[i];
            expected = UINT64_C(1) << i;
        }
        else if (pattern >= 8u)
        {
            model[words[i]] &= ~(UINT32_C(1) << bits[i]);
            expected = UINT64_C(63) & ~(UINT64_C(1) << i);
        }
        else
        {
            expected = pattern == 1u ? 63u : 0u;
        }
        memcpy(program.cpu_model, model, sizeof(model));
        int64_t result = program.run(0);
        BUSTER_TAPE_TEST_UNPOISON(&result, sizeof(result));
        ok = (uint64_t)result == expected;
        if (!ok)
        {
            fprintf(stderr, "test-tape: __builtin_cpu_supports, model %u: run is %lld, expected %llu\n", pattern, (long long)result, (unsigned long long)expected);
        }
    }
    tape_test_unload(&program);
    free(object);
    return ok;
}

// -fno-builtin and -fno-builtin-NAME (#4251): the path takes the command, and a library function's name is a builtin's
// only where the unit's builtins have it, as clang's are: -Wabsolute-value, a library printf's -Wformat and a const
// function's unused value are clang's of a builtin's declaration alone, and exit returns but as a builtin. Each unit
// leaves the path for the reason given, or is written by it; a run's result is the unit's __has_builtin answers. (The
// full pipeline's diagnostics of the units that leave aren't shown.)
static bool tape_test_no_builtin(TapeTestPaths* paths, const char* tape_log)
{
#define BUSTER_TAPE_TEST_ABS "int abs(int);\nint f(unsigned u) { return abs(u); }\n"
#define BUSTER_TAPE_TEST_PRINTF "int printf(const char*, ...);\nint f(double d) { return printf(\"%d\", d); }\n"
#define BUSTER_TAPE_TEST_CONST "int abs(int);\nvoid f(int x) { abs(x); }\n"
#define BUSTER_TAPE_TEST_EXIT "void exit(int);\nint f(void) { exit(1); }\n"
#define BUSTER_TAPE_TEST_HAS "long run(long x) { return x + 10 * __has_builtin(abs) + 100 * __has_builtin(strlen) + 1000 * __has_builtin(__builtin_abs); }\n"
#define BUSTER_TAPE_TEST_NO_BUILTIN(name) "__attribute__((no_builtin(\"" name "\"))) long run(long x) { return x + 1; }\n"
#define BUSTER_TAPE_TEST_FABS "double fabs(double);\ndouble f(double x) { return fabs(x); }\n"
#define BUSTER_TAPE_TEST_BMEMCPY \
    "char buf[32];\nchar src[32];\nlong run(long x) { for (long i = 0; i < 32; i += 1) src[i] = (char)(i + x); char* p = __builtin_memcpy(buf, src, 32); return p[31] * 1000 + p[0] + x; }\n"
#define BUSTER_TAPE_TEST_BABSU "int f(unsigned u) { return __builtin_abs(u); }\n"
#define BUSTER_TAPE_TEST_BPRINTF "int f(double d) { return __builtin_printf(\"%d\", d); }\n"
#define BUSTER_TAPE_TEST_MEMSET0 "void* memset(void*, int, unsigned long);\nchar buf[32];\nchar* g(void) { char* p = memset(buf, 0, 0); return p; }\n"
#define BUSTER_TAPE_TEST_MEMCPY "void* memcpy(void*, const void*, unsigned long);\nchar buf[32];\nchar src[32];\nchar* g(void) { return memcpy(buf, src, 32); }\n"
#define BUSTER_TAPE_TEST_STRLEN "unsigned long strlen(const char*);\nunsigned long f(void) { return strlen(\"hello\"); }\n"
#define BUSTER_TAPE_TEST_EXPECT "long run(long x) { return __builtin_expect(x, 1) + 1; }\n"
    static const struct
    {
        const char* name;
        const char* option;
        const char* source;
        const char* reason;
        int64_t result;
    } cases[] = {
        { "abs of an unsigned value", NULL, BUSTER_TAPE_TEST_ABS, "-Wabsolute-value", 0 },
        { "the same with -fno-builtin", "-fno-builtin", BUSTER_TAPE_TEST_ABS, NULL, 0 },
        { "the same with -fno-builtin-abs", "-fno-builtin-abs", BUSTER_TAPE_TEST_ABS, NULL, 0 },
        { "the same with -fno-builtin-labs", "-fno-builtin-labs", BUSTER_TAPE_TEST_ABS, "-Wabsolute-value", 0 },
        { "a printf's double for %d", NULL, BUSTER_TAPE_TEST_PRINTF, "-Wformat", 0 },
        { "the same with -fno-builtin", "-fno-builtin", BUSTER_TAPE_TEST_PRINTF, NULL, 0 },
        { "the same with -fno-builtin-printf", "-fno-builtin-printf", BUSTER_TAPE_TEST_PRINTF, NULL, 0 },
        { "the same with -fno-builtin-abs", "-fno-builtin-abs", BUSTER_TAPE_TEST_PRINTF, "-Wformat", 0 },
        { "abs's unused value", NULL, BUSTER_TAPE_TEST_CONST, "-Wunused-value", 0 },
        { "the same with -fno-builtin", "-fno-builtin", BUSTER_TAPE_TEST_CONST, NULL, 0 },
        { "exit at a function's end", NULL, BUSTER_TAPE_TEST_EXIT, NULL, 0 },
        { "the same with -fno-builtin", "-fno-builtin", BUSTER_TAPE_TEST_EXIT, "-Wreturn-type", 0 },
        { "the same with -fno-builtin-exit", "-fno-builtin-exit", BUSTER_TAPE_TEST_EXIT, "-Wreturn-type", 0 },
        { "__has_builtin of library names", NULL, BUSTER_TAPE_TEST_HAS, NULL, 1115 },
        { "the same with -fno-builtin", "-fno-builtin", BUSTER_TAPE_TEST_HAS, NULL, 1005 },
        { "the same with -fno-builtin-abs", "-fno-builtin-abs", BUSTER_TAPE_TEST_HAS, NULL, 1105 },
        // clang's no_builtin attribute names the library's builtins as the driver has them (#4252).
        { "no_builtin naming memset", NULL, BUSTER_TAPE_TEST_NO_BUILTIN("memset"), NULL, 6 },
        { "no_builtin naming no builtin", NULL, BUSTER_TAPE_TEST_NO_BUILTIN("no_such_function"), "-Winvalid-no-builtin-names", 0 },
        // A plain name under -fno-builtin or -fno-builtin-NAME is an ordinary call (#4251): fabs isn't inlined,
        // a constant-size memcpy or strlen stays a call, and a memset of size 0 draws no warning.
        { "fabs plain", NULL, BUSTER_TAPE_TEST_FABS, NULL, 0 },
        { "fabs with -fno-builtin", "-fno-builtin", BUSTER_TAPE_TEST_FABS, NULL, 0 },
        { "fabs with -fno-builtin-fabs", "-fno-builtin-fabs", BUSTER_TAPE_TEST_FABS, NULL, 0 },
        { "memcpy of a constant size with -fno-builtin", "-fno-builtin", BUSTER_TAPE_TEST_MEMCPY, NULL, 0 },
        { "memcpy of a constant size with -fno-builtin-memcpy", "-fno-builtin-memcpy", BUSTER_TAPE_TEST_MEMCPY, NULL, 0 },
        { "strlen of a literal with -fno-builtin-strlen", "-fno-builtin-strlen", BUSTER_TAPE_TEST_STRLEN, NULL, 0 },
        { "a memset of size 0 with -fno-builtin-memset", "-fno-builtin-memset", BUSTER_TAPE_TEST_MEMSET0, NULL, 0 },
        { "a memset of size 0 with -fno-builtin", "-fno-builtin", BUSTER_TAPE_TEST_MEMSET0, NULL, 0 },
        // An explicit __builtin_X stays a builtin under -fno-builtin and -fno-builtin-X (#4251), as clang's does:
        // __builtin_memcpy of a constant size is the path's object under them (its call of memcpy), and
        // __builtin_abs's and __builtin_printf's warnings still leave the unit.
        { "__builtin_memcpy of a constant size", NULL, BUSTER_TAPE_TEST_BMEMCPY, NULL, 0 },
        { "__builtin_memcpy of a constant size with -fno-builtin", "-fno-builtin", BUSTER_TAPE_TEST_BMEMCPY, NULL, 0 },
        { "__builtin_memcpy of a constant size with -fno-builtin-memcpy", "-fno-builtin-memcpy", BUSTER_TAPE_TEST_BMEMCPY, NULL, 0 },
        { "__builtin_abs of an unsigned value with -fno-builtin", "-fno-builtin", BUSTER_TAPE_TEST_BABSU, "-Wabsolute-value", 0 },
        { "__builtin_abs of an unsigned value with -fno-builtin-abs", "-fno-builtin-abs", BUSTER_TAPE_TEST_BABSU, "-Wabsolute-value", 0 },
        { "__builtin_printf's double for %d with -fno-builtin", "-fno-builtin", BUSTER_TAPE_TEST_BPRINTF, "-Wformat", 0 },
        { "__builtin_expect with -fno-builtin", "-fno-builtin", BUSTER_TAPE_TEST_EXPECT, NULL, 6 },
    };
#undef BUSTER_TAPE_TEST_ABS
#undef BUSTER_TAPE_TEST_PRINTF
#undef BUSTER_TAPE_TEST_CONST
#undef BUSTER_TAPE_TEST_EXIT
#undef BUSTER_TAPE_TEST_HAS
#undef BUSTER_TAPE_TEST_NO_BUILTIN
#undef BUSTER_TAPE_TEST_FABS
#undef BUSTER_TAPE_TEST_BMEMCPY
#undef BUSTER_TAPE_TEST_BABSU
#undef BUSTER_TAPE_TEST_BPRINTF
#undef BUSTER_TAPE_TEST_MEMSET0
#undef BUSTER_TAPE_TEST_MEMCPY
#undef BUSTER_TAPE_TEST_STRLEN
#undef BUSTER_TAPE_TEST_EXPECT
    bool ok = true;
    for (uint32_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i += 1)
    {
        char* arguments[] = { (char*)"buster", (char*)"-c", (char*)(cases[i].option != NULL ? cases[i].option : "-O0"), paths->source, (char*)"-o", paths->object, NULL };
        (void)unlink(paths->object);
        int status = -1;
        if (tape_test_write(paths->source, cases[i].source, strlen(cases[i].source)))
        {
            fflush(stderr);
            const int saved = dup(2);
            const int quiet = open("/dev/null", O_WRONLY);
            if (saved >= 0 && quiet >= 0 && dup2(quiet, 2) == 2)
            {
                status = tape_test_driver(arguments, 6, tape_log);
                (void)dup2(saved, 2);
            }
            if (saved >= 0)
            {
                close(saved);
            }
            if (quiet >= 0)
            {
                close(quiet);
            }
        }
        uint64_t size = 0;
        uint8_t* const object = tape_test_read(paths->object, &size);
        const bool by_tape = object != NULL && memmem(object, (size_t)size, "buster tape", 11) != NULL;
        bool has_reason = false;
        const uint32_t lines = tape_test_log_lines(tape_log, cases[i].reason, &has_reason);
        bool passed = cases[i].reason == NULL ? status == 0 && by_tape && lines == 0 : !by_tape && lines == 1u && has_reason;
        if (!passed)
        {
            fprintf(stderr, "test-tape: -fno-builtin, %s: status %d, the object %s, %u lines of the tape path's reasons%s\n", cases[i].name, status,
                    object == NULL ? "is missing" : by_tape ? "is the tape path's" : "is another path's", lines, has_reason ? "" : " (not the expected one)");
        }
        else if (cases[i].result != 0)
        {
            passed = tape_test_call(object, size, cases[i].name, 5, cases[i].result);
        }
        free(object);
        ok = ok && passed;
    }
    return ok;
}

// Library builtins (#4253): `__builtin_memset` and its kin called as the library function, by the driver, whose
// library prototypes (CTapeRequest.library_prototype) the path reads them by. The program's functions are its own
// (the loader resolves no library) and its result clang 23.1's at -O0, at -O2 -fwrapv and under UBSan; each other unit
// leaves for the reason given: the checks of the library function's call, and the builtins that aren't its call; a
// `__builtin_X` clang has no spelling of and a builtin declared again or defined (#4721) leave too.
static bool tape_test_library_builtins(TapeTestPaths* paths, const char* tape_log)
{
    static const struct
    {
        const char* source;
        const char* reason;
        int64_t result;
    } cases[] = {
        { "tests/tape/library-builtins/calls.c", NULL, INT64_C(2983776400295112766) },
        { "tests/tape/library-builtins/floating.c", NULL, INT64_C(8756580322937198002) },
        { "tests/tape/library-builtins/file.c", NULL, 0 },
        { "tests/tape/library-builtins/file-format.c", "-Wformat", 0 },
        { "tests/tape/library-builtins/declared-after.c", "a library function declared after its builtin's call", 0 },
        { "tests/tape/library-builtins/comparison.c", "a name that isn't declared", 0 },
        { "tests/tape/library-builtins/alloca.c", "a name that isn't declared", 0 },
        { "tests/tape/library-builtins/fortify.c", "-Wfortify-source", 0 },
        { "tests/tape/library-builtins/format.c", "-Wformat", 0 },
        { "tests/tape/library-builtins/sizeof-pointer.c", "-Wsizeof-pointer-memaccess", 0 },
        { "tests/tape/library-builtins/zero-size.c", "a memset call with a zero size", 0 },
        { "tests/tape/library-builtins/absolute.c", "-Wabsolute-value", 0 },
        { "tests/tape/library-builtins/rint.c", "-Wunused-value", 0 },
        { "tests/tape/library-builtins/complex-absolute.c", "-Wabsolute-value", 0 },
        { "tests/tape/library-builtins/not-called.c", "the address of something that isn't an object", 0 },
        { "tests/tape/library-builtins/unknown-exit.c", "a name that isn't declared", 0 },
        { "tests/tape/library-builtins/unknown-library.c", "a name that isn't declared", 0 },
        { "tests/tape/library-builtins/redeclared.c", "a declaration of a builtin function's name", 0 },
        { "tests/tape/library-builtins/defined.c", "a declaration of a builtin function's name", 0 },
        { "tests/tape/library-builtins/object.c", "a declaration of a builtin function's name", 0 },
        { "tests/tape/library-builtins/spelled-names.c", NULL, 21 },
    };
    bool ok = true;
    for (uint32_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i += 1)
    {
        char* arguments[] = { (char*)"buster", (char*)"-c", (char*)"-O0", (char*)cases[i].source, (char*)"-o", paths->object, NULL };
        (void)unlink(paths->object);
        int status = -1;
        fflush(stderr);
        const int saved = dup(2);
        const int quiet = open("/dev/null", O_WRONLY);
        if (saved >= 0 && quiet >= 0 && dup2(quiet, 2) == 2)
        {
            status = tape_test_driver(arguments, 6, tape_log);
            (void)dup2(saved, 2);
        }
        if (saved >= 0)
        {
            close(saved);
        }
        if (quiet >= 0)
        {
            close(quiet);
        }
        uint64_t size = 0;
        uint8_t* const object = tape_test_read(paths->object, &size);
        const bool by_tape = object != NULL && memmem(object, (size_t)size, "buster tape", 11) != NULL;
        bool has_reason = false;
        const uint32_t lines = tape_test_log_lines(tape_log, cases[i].reason, &has_reason);
        bool passed = cases[i].reason == NULL ? status == 0 && by_tape && lines == 0 : !by_tape && lines == 1u && has_reason;
        if (!passed)
        {
            fprintf(stderr, "test-tape: library builtins, %s: status %d, the object %s, %u lines of the tape path's reasons%s\n", cases[i].source, status,
                    object == NULL ? "is missing" : by_tape ? "is the tape path's" : "is another path's", lines, has_reason ? "" : " (not the expected one)");
        }
        else if (cases[i].result != 0)
        {
            passed = tape_test_call(object, size, cases[i].source, 7, cases[i].result);
        }
        free(object);
        ok = ok && passed;
    }
    return ok;
}

// Attributes (#4717): arguments to an attribute that takes none, a mode that isn't one identifier, an alias on what
// isn't a function or a global variable, two aliases, a format attribute's indices past a function pointer's or a
// typedef's parameters, a vector of an enum, string attributes given other arguments, malloc's deallocator, and the
// attributes clang ignores with -Wignored-attributes or -Wattribute-alias or doesn't know as GNU's (each line of the
// issue's alone) leave the path. The forms beside them are the path's, with clang's result.
static bool tape_test_attributes(TapeTestPaths* paths, const char* tape_log)
{
    static const struct
    {
        const char* source;
        int64_t result;         // run(5), where the path writes the unit; -1: the unit leaves
    } cases[] = {
        { "int x __attribute__((weak(1)));\n", -1 },
        { "int f(void) __attribute__((const(1)));\n", -1 },
        { "int g(void) __attribute__((pure(1)));\n", -1 },
        { "void h(void) __attribute__((noreturn(1)));\n", -1 },
        { "static int u __attribute__((used(1)));\n", -1 },
        { "int f(void) __attribute__((always_inline(1)));\n", -1 },
        { "int f(void) __attribute__((nodebug(1)));\n", -1 },
        { "typedef int A __attribute__((mode));\n", -1 },
        { "typedef int B __attribute__((mode(8)));\n", -1 },
        { "typedef int C __attribute__((mode(\"DI\")));\n", -1 },
        { "typedef int D __attribute__((mode(DI, SI)));\n", -1 },
        { "int y; void f(void) { int x __attribute__((alias(\"y\"))); }\n", -1 },
        { "int y; void g(int x __attribute__((alias(\"y\"))));\n", -1 },
        { "int y; typedef int T __attribute__((alias(\"y\")));\n", -1 },
        { "int y; struct S { int a __attribute__((alias(\"y\"))); };\n", -1 },
        { "int g(void) { return 0; } int h(void) { return 0; } int f(void) __attribute__((alias(\"g\"), alias(\"h\")));\n", -1 },
        { "int g(void) { return 0; } long f(int) __attribute__((alias(\"g\")));\n", -1 },
        { "int (*p)(const char *, ...) __attribute__((format(printf, 3, 4)));\n", -1 },
        { "typedef int F(const char *, ...) __attribute__((format(printf, 3, 4)));\n", -1 },
        { "enum E { A }; typedef enum E V __attribute__((vector_size(16)));\n", -1 },
        { "void f(void) __attribute__((error(5)));\n", -1 },
        { "void f(void) __attribute__((error));\n", -1 },
        { "int f(void) __attribute__((deprecated(1)));\n", -1 },
        { "int f(void) __attribute__((target(\"avx2\", \"sse4.2\")));\n", -1 },
        { "void *g(void) __attribute__((malloc(5)));\n", -1 },
        { "struct S { int a __attribute__((weak)); };\n", -1 },
        { "struct S { int a; } __attribute__((weak));\n", -1 },
        { "enum E { A } __attribute__((weak));\n", -1 },
        { "int *x __attribute__((returns_nonnull));\n", -1 },
        { "int f(void) __attribute__((returns_nonnull));\n", -1 },
        { "int *y __attribute__((noescape));\n", -1 },
        { "void f(int a __attribute__((noescape)));\n", -1 },
        { "typedef int T __attribute__((visibility(\"hidden\")));\n", -1 },
        { "int z __attribute__((warn_unused_result));\n", -1 },
        { "int f(void) __attribute__((nodiscard));\n", -1 },
        { "int f(void) __attribute__((deprecated(\"use run\")));\nlong run(long x) { return x + 1; }\n", 6 },
        { "typedef int I __attribute__((mode(DI)));\nlong run(long x) { I v = (I)x; return (long)sizeof(v) + x; }\n", 13 },
        { "static int (*p)(const char *, ...) __attribute__((format(printf, 1, 2)));\nlong run(long x) { return x + (p == 0); }\n", 6 },
        { "long h(long x) { return x + 3; }\nlong a(long) __attribute__((alias(\"h\")));\nlong run(long x) { return a(x); }\n", 8 },
        { "long b(void);\nlong d() { return 4; }\nextern __typeof(d) b __attribute__((weak, alias(\"d\")));\nlong run(long x) { return x + b(); }\n", 9 },
        { "void *m(void) __attribute__((malloc));\nlong run(long x) { return x + 7; }\n", 12 },
        { "static int s __attribute__((visibility(\"hidden\"), used)) = 4;\nlong run(long x) { return x + s; }\n", 9 },
    };
    bool ok = true;
    for (uint32_t i = 0; ok && i < sizeof(cases) / sizeof(cases[0]); i += 1)
    {
        char* arguments[8] = { (char*)"buster", (char*)"-c", paths->source, (char*)"-o", paths->object, NULL };
        (void)unlink(paths->object);
        const int status = tape_test_write(paths->source, cases[i].source, strlen(cases[i].source)) ? tape_test_driver_quiet(arguments, 5, tape_log) : -1;
        uint64_t size = 0;
        uint8_t* const object = tape_test_read(paths->object, &size);
        const bool by_tape = object != NULL && memmem(object, (size_t)size, "buster tape", 11) != NULL;
        bool has_reason = false;
        const uint32_t lines = tape_test_log_lines(tape_log, NULL, &has_reason);
        bool passed = cases[i].result < 0 ? !by_tape && lines == 1u : status == 0 && by_tape && lines == 0;
        if (!passed)
        {
            fprintf(stderr, "test-tape: attributes, %s: status %d, the object %s, %u lines of the tape path's reasons\n", cases[i].source, status,
                    object == NULL ? "is missing" : by_tape ? "is the tape path's" : "is another path's", lines);
        }
        if (passed && cases[i].result >= 0)
        {
            passed = tape_test_call(object, size, cases[i].source, 5, cases[i].result);
        }
        free(object);
        ok = ok && passed;
    }
    return ok;
}

// A u8 string literal's type (#4591): char's array before C23 and unsigned char's in C23, clang's. Each unit is
// compiled with -std=c17 and -std=c23 and is written by the path, its result clang 23.1's at -O0, at -O2 -fwrapv and
// under UBSan, or leaves for the reason given (C23's -Wpointer-sign of a u8 literal for a pointer to char).
static bool tape_test_utf8_strings(TapeTestPaths* paths, const char* tape_log)
{
    static const struct
    {
        const char* source;
        const char* standard;
        const char* reason;
        int64_t result;
    } cases[] = {
        { "tests/tape/utf8-strings/types.c", "-std=c17", NULL, 412595 },
        { "tests/tape/utf8-strings/types.c", "-std=c23", NULL, 401585 },
        { "tests/tape/utf8-strings/pointer-sign.c", "-std=c17", NULL, 125 },
        { "tests/tape/utf8-strings/pointer-sign.c", "-std=c23", "-Wpointer-sign", 0 },
    };
    bool ok = true;
    for (uint32_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i += 1)
    {
        char* arguments[] = { (char*)"buster", (char*)"-c", (char*)cases[i].standard, (char*)cases[i].source, (char*)"-o", paths->object, NULL };
        (void)unlink(paths->object);
        const int status = tape_test_driver_quiet(arguments, 6, tape_log);
        uint64_t size = 0;
        uint8_t* const object = tape_test_read(paths->object, &size);
        const bool by_tape = object != NULL && memmem(object, (size_t)size, "buster tape", 11) != NULL;
        bool has_reason = false;
        const uint32_t lines = tape_test_log_lines(tape_log, cases[i].reason, &has_reason);
        bool passed = cases[i].reason == NULL ? status == 0 && by_tape && lines == 0 : !by_tape && lines == 1u && has_reason;
        if (!passed)
        {
            fprintf(stderr, "test-tape: u8 literals, %s %s: status %d, the object %s, %u lines of the tape path's reasons%s\n", cases[i].source, cases[i].standard, status,
                    object == NULL ? "is missing" : by_tape ? "is the tape path's" : "is another path's", lines, has_reason ? "" : " (not the expected one)");
        }
        else if (cases[i].result != 0)
        {
            passed = tape_test_call(object, size, cases[i].source, 5, cases[i].result);
        }
        free(object);
        ok = ok && passed;
    }
    return ok;
}

// String literals and character constants (#4715, #4693): a wide literal initializing a char array, a u, U or u8
// prefix before C11 (where each is an identifier of its own) and a narrow or u8 literal with a byte that isn't UTF-8
// (as written, through a macro, concatenated or spelled by #) leave the path; each such unit is clang's error or a
// warning it gives by default. The forms beside them are the path's, with clang's result: an empty macro of a prefix's
// name before C11, valid UTF-8 and an escape of the same byte, and bad bytes in a comment, a skipped group and a macro
// that isn't used.
static bool tape_test_literals(TapeTestPaths* paths, const char* tape_log)
{
    static const struct
    {
        const char* option;
        const char* source;
        int64_t result;         // run(5), where the path writes the unit; -1: the unit leaves
    } cases[] = {
        { "-std=gnu17", "char b[4] = L\"a\";\n", -1 },
        { "-std=gnu17", "unsigned char c[] = L\"a\";\n", -1 },
        { "-std=gnu17", "struct S { char b[4]; } s = { L\"a\" };\n", -1 },
        { "-std=gnu17", "char b[4] = { L\"a\" };\n", -1 },
        { "-std=gnu17", "void f(void) { signed char b[] = L\"a\"; (void)b; }\n", -1 },
        { "-std=c99", "const char *s = u8\"a\";\n", -1 },
        { "-std=gnu89", "const char *s = \"a\" u8\"b\";\n", -1 },
        { "-std=c99", "unsigned c = U'a';\n", -1 },
        { "-std=gnu99", "const void *s = u\"a\";\n", -1 },
        { "-std=gnu17", "const char *s = \"a\xe9" "z\";\n", -1 },
        { "-std=gnu17", "const char *s = \"a\xc3\";\n", -1 },
        { "-std=gnu17", "const char *s = \"\x80\";\n", -1 },
        { "-std=gnu17", "const char *s = \"\xc0\x80\";\n", -1 },
        { "-std=gnu17", "const char *s = \"\xed\xa0\x80\";\n", -1 },
        { "-std=gnu17", "const char *s = \"\xf4\x90\x80\x80\";\n", -1 },
        { "-std=gnu17", "const char *s = \"a\" \"\xe9\";\n", -1 },
        { "-std=gnu17", "#define M \"\xe9\"\nconst char *s = M;\n", -1 },
        { "-std=gnu17", "#define X(a) #a\nconst char *s = X(\"\xe9\");\n", -1 },
        { "-std=gnu17", "int c = '\xe9';\n", -1 },
        { "-std=gnu17", "const char *s = u8\"\xe9\";\n", -1 },
        { "-std=c99", "#define u8\nlong run(long x) { return x + (long)sizeof(u8\"ab\"); }\n", 8 },
        { "-std=c99", "#define U\nlong run(long x) { return x + U'a'; }\n", 102 },
        { "-std=c11", "long run(long x) { return x + (long)sizeof(u8\"ab\"); }\n", 8 },
        { "-std=gnu17", "long run(long x) { const char *s = \"\xc3\xa9\"; return x + (unsigned char)s[1]; }\n", 174 },
        { "-std=gnu17", "long run(long x) { const char *s = \"\\xe9\"; return x + (unsigned char)s[0]; }\n", 238 },
        { "-std=gnu17", "#define M \"\xe9\"\n/* \xe9 */\n#if 0\n\"\xe9\"\n#endif\nlong run(long x) { return x; }\n", 5 },
    };
    bool ok = true;
    for (uint32_t i = 0; ok && i < sizeof(cases) / sizeof(cases[0]); i += 1)
    {
        char* arguments[8] = { (char*)"buster", (char*)"-c", (char*)cases[i].option, paths->source, (char*)"-o", paths->object, NULL };
        (void)unlink(paths->object);
        const int status = tape_test_write(paths->source, cases[i].source, strlen(cases[i].source)) ? tape_test_driver_quiet(arguments, 6, tape_log) : -1;
        uint64_t size = 0;
        uint8_t* const object = tape_test_read(paths->object, &size);
        const bool by_tape = object != NULL && memmem(object, (size_t)size, "buster tape", 11) != NULL;
        bool has_reason = false;
        const uint32_t lines = tape_test_log_lines(tape_log, NULL, &has_reason);
        bool passed = cases[i].result < 0 ? !by_tape && lines == 1u : status == 0 && by_tape && lines == 0;
        if (!passed)
        {
            fprintf(stderr, "test-tape: literals, case %u (%s): status %d, the object %s, %u lines of the tape path's reasons\n", i, cases[i].option, status,
                    object == NULL ? "is missing" : by_tape ? "is the tape path's" : "is another path's", lines);
        }
        if (passed && cases[i].result >= 0)
        {
            passed = tape_test_call(object, size, cases[i].source, 5, cases[i].result);
        }
        free(object);
        ok = ok && passed;
    }
    return ok;
}

// Code clang -O0 doesn't emit (#4590): the path writes both units. tests/tape/unreached/dropped.c names `missing`
// only in code clang drops, and its object must not name it (so that a program links as clang's does), and its run
// is clang 23.1's at -O0, at -O2 -fwrapv and under UBSan, with `missing` defined; kept.c's eight shapes of code clang
// keeps each name their own undefined function, which its object must name.
static bool tape_test_unreached(TapeTestPaths* paths, const char* tape_log)
{
    static const char* const sources[] = { "tests/tape/unreached/dropped.c", "tests/tape/unreached/kept.c" };
    bool ok = true;
    for (uint32_t i = 0; i < 2u; i += 1)
    {
        char* arguments[] = { (char*)"buster", (char*)"-c", (char*)"-O0", (char*)sources[i], (char*)"-o", paths->object, NULL };
        (void)unlink(paths->object);
        const int status = tape_test_driver_quiet(arguments, 6, tape_log);
        uint64_t size = 0;
        uint8_t* const object = tape_test_read(paths->object, &size);
        const bool by_tape = object != NULL && memmem(object, (size_t)size, "buster tape", 11) != NULL;
        bool has_reason = false;
        const uint32_t lines = tape_test_log_lines(tape_log, NULL, &has_reason);
        bool passed = status == 0 && by_tape && lines == 0;
        uint32_t named = 0;
        Elf64_Sym symbol;
        if (passed && i == 0)
        {
            named = tape_test_named_symbols(object, size, "missing", &symbol);
            passed = named == 0 && tape_test_call(object, size, sources[i], 5, 3611);
        }
        for (uint32_t m = 1; passed && i == 1 && m <= 8u; m += 1)
        {
            char name[16];
            snprintf(name, sizeof(name), "missing%u", m);
            const uint32_t count = tape_test_named_symbols(object, size, name, &symbol);
            named += count;
            passed = count == 1u && symbol.st_shndx == SHN_UNDEF;
        }
        if (!passed)
        {
            fprintf(stderr, "test-tape: code clang doesn't emit, %s: status %d, the object %s, %u lines of the tape path's reasons, %u undefined names\n", sources[i], status,
                    object == NULL ? "is missing" : by_tape ? "is the tape path's" : "is another path's", lines, named);
        }
        free(object);
        ok = ok && passed;
    }
    return ok;
}

// Contraction (#4451): on a target with FMA and contraction on, clang fuses a floating product and its sum. The path
// fuses fused.c's shapes; leaves.c's it leaves (to the full pipeline, which fuses as clang does), as it does a unit
// with a contraction pragma there; without FMA or contraction it writes each unfused, and converted.c's products clang
// doesn't fuse. Each written run's result is clang 23.1's for the same options at -O0 (and under UBSan; at -O2 -fwrapv
// too with -ffp-contract=off). (The loader runs the FMA instructions: a host of the compiler has them.)
static bool tape_test_contraction(TapeTestPaths* paths, const char* tape_log)
{
    static const struct
    {
        const char* source;
        const char* options[2];
        bool leaves;
        int64_t result;
    } cases[] = {
        { "tests/tape/contraction/fused.c", { "-O0", NULL }, false, INT64_C(-6917529027641081846) },
        { "tests/tape/contraction/fused.c", { "-march=znver5", NULL }, false, INT64_C(-6917529027641080701) },
        { "tests/tape/contraction/fused.c", { "-march=znver5", "-ffp-contract=off" }, false, INT64_C(-6917529027641081846) },
        { "tests/tape/contraction/fused.c", { "-march=znver5", "-ffp-contract=fast" }, false, INT64_C(-6917529027641081846) },
        { "tests/tape/contraction/leaves.c", { "-O0", NULL }, false, 5 },
        { "tests/tape/contraction/leaves.c", { "-march=znver5", NULL }, true, 0 },
        { "tests/tape/contraction/pragma.c", { "-O0", NULL }, false, 26 },
        { "tests/tape/contraction/pragma.c", { "-march=znver5", "-ffp-contract=off" }, true, 0 },
        { "tests/tape/contraction/converted.c", { "-march=znver5", NULL }, false, 571 },
    };
    bool ok = true;
    for (uint32_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i += 1)
    {
        char* arguments[8] = { (char*)"buster", (char*)"-c", (char*)cases[i].options[0] };
        int count = 3;
        if (cases[i].options[1] != NULL)
        {
            arguments[count++] = (char*)cases[i].options[1];
        }
        arguments[count++] = (char*)cases[i].source;
        arguments[count++] = (char*)"-o";
        arguments[count++] = paths->object;
        arguments[count] = NULL;
        (void)unlink(paths->object);
        const int status = tape_test_driver_quiet(arguments, count, tape_log);
        uint64_t size = 0;
        uint8_t* const object = tape_test_read(paths->object, &size);
        const bool by_tape = object != NULL && memmem(object, (size_t)size, "buster tape", 11) != NULL;
        bool has_reason = false;
        const uint32_t lines = tape_test_log_lines(tape_log, cases[i].leaves ? "which clang fuses where the target has FMA" : NULL, &has_reason);
        bool passed = status == 0 && (cases[i].leaves ? !by_tape && lines == 1u && has_reason : by_tape && lines == 0);
        if (!passed)
        {
            fprintf(stderr, "test-tape: contraction, %s %s%s%s: status %d, the object %s, %u lines of the tape path's reasons%s\n", cases[i].source, cases[i].options[0],
                    cases[i].options[1] != NULL ? " " : "", cases[i].options[1] != NULL ? cases[i].options[1] : "", status,
                    object == NULL ? "is missing" : by_tape ? "is the tape path's" : "is another path's", lines, has_reason || !cases[i].leaves ? "" : " (not the expected one)");
        }
        else if (!cases[i].leaves)
        {
            passed = tape_test_call(object, size, cases[i].source, 5, cases[i].result);
        }
        free(object);
        ok = ok && passed;
    }
    return ok;
}

// The driver's gate (#4251): the options it no longer names. The instrumentation options check_request_refusal
// refuses where code is emitted are refused before the gate, by either path: no object, no reason in the log. The
// layout options (-fshort-enums, -fpack-struct, -fshort-wchar) are the path's and the full pipeline's alike.
// -ffunction-sections/-fdata-sections are the path's own sections (tape_test_sections), refused where it leaves
// the unit -- under -g, whose debug information the split can't place. A command
// with -fno-omit-frame-pointer (or -mno-omit-leaf-frame-pointer) is the path's, whose every function begins with
// push rbp; mov rbp, rsp, as the option asks, and runs. A C unit after an assembler-with-cpp one is the path's too.
static bool tape_test_gate_options(TapeTestPaths* paths, const char* tape_log)
{
    static const struct
    {
        const char* name;
        const char* options[2];
        bool written;
        bool logged;   // the path leaves it with a reason in the log (a deferred refusal's, #4251), not before it
    } cases[] = {
        { "-fsanitize=address", { "-fsanitize=address", NULL }, false },
        { "-fsanitize=undefined", { "-fsanitize=undefined", NULL }, false },
        { "-fsanitize-coverage=trace-pc", { "-fsanitize-coverage=trace-pc", NULL }, false },
        { "-fopenmp", { "-fopenmp", NULL }, false },
        { "-fopenmp-simd", { "-fopenmp-simd", NULL }, false },
        { "-fblocks", { "-fblocks", NULL }, false },
        { "-ffunction-sections", { "-ffunction-sections", NULL }, true },
        { "-fdata-sections", { "-fdata-sections", NULL }, true },
        { "-ffunction-sections -fdata-sections", { "-ffunction-sections", "-fdata-sections" }, true },
        { "-ffunction-sections -g", { "-ffunction-sections", "-g" }, false, true },
        { "-fshort-enums", { "-fshort-enums", NULL }, true },
        { "-fpack-struct", { "-fpack-struct", NULL }, true },
        { "-fpack-struct=2", { "-fpack-struct=2", NULL }, true },
        { "-fshort-wchar", { "-fshort-wchar", NULL }, true },
        { "-fno-omit-frame-pointer", { "-fno-omit-frame-pointer", NULL }, true },
        { "-fomit-frame-pointer -mno-omit-leaf-frame-pointer", { "-fomit-frame-pointer", "-mno-omit-leaf-frame-pointer" }, true },
        { "-fsanitize=address -fno-sanitize=address", { "-fsanitize=address", "-fno-sanitize=address" }, true },
        { "-ffunction-sections -fno-function-sections", { "-ffunction-sections", "-fno-function-sections" }, true },
    };
    static const char source[] = "static int leaf(int a) { return a + 1; }\nlong run(long x) { return leaf((int)x) + 4; }\n";
    bool ok = true;
    for (uint32_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i += 1)
    {
        char* arguments[8] = { (char*)"buster", (char*)"-c" };
        uint32_t count = 2;
        for (uint32_t o = 0; o < 2 && cases[i].options[o] != NULL; o += 1)
        {
            arguments[count++] = (char*)cases[i].options[o];
        }
        arguments[count++] = paths->source;
        arguments[count++] = (char*)"-o";
        arguments[count++] = paths->object;
        arguments[count] = NULL;
        (void)unlink(paths->object);
        int status = -1;
        if (tape_test_write(paths->source, source, sizeof(source) - 1))
        {
            fflush(stderr);
            const int saved = dup(2);
            const int quiet = open("/dev/null", O_WRONLY);
            if (saved >= 0 && quiet >= 0 && dup2(quiet, 2) == 2)
            {
                status = tape_test_driver(arguments, (int)count, tape_log);
                (void)dup2(saved, 2);
            }
            if (saved >= 0)
            {
                close(saved);
            }
            if (quiet >= 0)
            {
                close(quiet);
            }
        }
        uint64_t size = 0;
        uint8_t* const object = tape_test_read(paths->object, &size);
        const bool by_tape = object != NULL && memmem(object, (size_t)size, "buster tape", 11) != NULL;
        bool logged = false;
        const uint32_t lines = tape_test_log_lines(tape_log, NULL, &logged);
        // Both functions' frames: push rbp; mov rbp, rsp at each one's start (leaf's at 0, run's at 16 or past).
        static const uint8_t frame[] = { 0x55, 0x48, 0x89, 0xe5 };
        const uint8_t* const first = by_tape ? memmem(object, (size_t)size, frame, sizeof(frame)) : NULL;
        const uint8_t* const second = first != NULL ? memmem(first + 1, (size_t)(object + size - first - 1), frame, sizeof(frame)) : NULL;
        bool passed = cases[i].written ? status == 0 && by_tape && lines == 0 && second != NULL :
                                         status != 0 && object == NULL && lines == (cases[i].logged ? 1u : 0u);
        if (!passed)
        {
            fprintf(stderr, "test-tape: the gate's options, %s: status %d, the object %s, %u lines of the tape path's reasons%s\n", cases[i].name, status,
                    object == NULL ? "is missing" : by_tape ? "is the tape path's" : "is another path's", lines, by_tape && second == NULL ? ", without two rbp frames" : "");
        }
        else if (cases[i].written)
        {
            passed = tape_test_call(object, size, cases[i].name, 5, 10);
        }
        free(object);
        // The -g row's leave is logged (#4251): clear it for the tests after this one, which read the same log.
        (void)unlink(tape_log);
        ok = ok && passed;
    }
    // An assembler-with-cpp unit, then a C one: the C one is the path's (its object in the directory the command runs in,
    // as -c of several names them).
    char directory[] = "/tmp/buster-tape-gate-XXXXXX";
    bool mixed = mkdtemp(directory) != NULL;
    char assembly[64];
    char unit[64];
    char unit_object[64];
    char assembly_object[64];
    snprintf(assembly, sizeof(assembly), "%s/a.S", directory);
    snprintf(unit, sizeof(unit), "%s/b.c", directory);
    snprintf(unit_object, sizeof(unit_object), "%s/b.o", directory);
    snprintf(assembly_object, sizeof(assembly_object), "%s/a.o", directory);
    static const char assembly_text[] = ".globl other\nother: ret\n";
    mixed = mixed && tape_test_write(assembly, assembly_text, sizeof(assembly_text) - 1) && tape_test_write(unit, source, sizeof(source) - 1);
    int status = -1;
    const int home = mixed ? open(".", O_RDONLY | O_DIRECTORY) : -1;
    if (home >= 0 && chdir(directory) == 0)
    {
        char* arguments[] = { (char*)"buster", (char*)"-c", (char*)"-x", (char*)"assembler-with-cpp", assembly, (char*)"-x", (char*)"c", unit, NULL };
        status = tape_test_driver(arguments, 8, tape_log);
        mixed = fchdir(home) == 0;
    }
    if (home >= 0)
    {
        close(home);
    }
    uint64_t size = 0;
    uint8_t* const object = mixed ? tape_test_read(unit_object, &size) : NULL;
    const bool by_tape = object != NULL && memmem(object, (size_t)size, "buster tape", 11) != NULL;
    bool logged = false;
    const uint32_t lines = tape_test_log_lines(tape_log, NULL, &logged);
    const bool passed = status == 0 && by_tape && lines == 0;
    if (!passed)
    {
        fprintf(stderr, "test-tape: the gate's options, a C unit after an assembler-with-cpp one: status %d, the object %s, %u lines of the tape path's reasons\n", status,
                object == NULL ? "is missing" : by_tape ? "is the tape path's" : "is another path's", lines);
    }
    free(object);
    (void)unlink(assembly);
    (void)unlink(unit);
    (void)unlink(unit_object);
    (void)unlink(assembly_object);
    (void)rmdir(directory);
    return ok && passed;
}

// tape_test_driver's command in `directory`, standard input from the file `in` and standard output to the file `out`
// (each NULL: the test's own), standard error to /dev/null.
static int tape_test_driver_at(char* const* arguments, int count, const char* tape_log, const char* directory, const char* in, const char* out)
{
    int status = -1;
    fflush(NULL);
    const pid_t child = fork();
    if (child == 0)
    {
        const int input = in != NULL ? open(in, O_RDONLY) : 0;
        const int output = out != NULL ? open(out, O_WRONLY | O_CREAT | O_TRUNC, 0644) : 1;
        const int quiet = open("/dev/null", O_WRONLY);
        const bool ready = input >= 0 && output >= 0 && quiet >= 0 && dup2(input, 0) == 0 && dup2(output, 1) == 1 && dup2(quiet, 2) == 2 && chdir(directory) == 0 &&
                           setenv("BUSTER_TEST_TAPE_BAILS", tape_log, 1) == 0 && unsetenv("BUSTER_NO_TAPE") == 0 && unsetenv("SOURCE_DATE_EPOCH") == 0;
        const int code = ready ? main_source_command_pooled(count, (char**)arguments) : 127;
        fflush(NULL);
        _exit(code & 0xff);
    }
    int waited = 0;
    if (child > 0 && waitpid(child, &waited, 0) == child && WIFEXITED(waited))
    {
        status = WEXITSTATUS(waited);
    }
    return status;
}

// Standard input and -o - (#4251): a -c of standard input's text, its object -.o by default, and a -c whose object
// goes to standard output are the path's, with what the full pipeline writes besides: the unit is "<stdin>" to
// __FILE__ and __BASE_FILE__, a quoted #include is looked for in the directory the command runs in, and a dependency
// rule is the full pipeline's bytes (stdin's lists nothing; -o -'s target is "-"). The object of -o - is the file's,
// byte for byte, and each object runs.
// #4738: the path's object has the source's STT_FILE symbol (its last component, as clang's), its internal symbols
// are of DEFAULT visibility whatever was declared, and its constant pointers with addresses are .data.rel.ro's; with
// -g the unit's DW_AT_addr_base comes before its first address (GNU readelf reads them in order); and -c -v is the full
// pipeline's, which prints -v's lines.
static bool tape_test_object_details(const TapeTestPaths* paths, const char* tape_log)
{
    char* arguments[] = { (char*)"buster", (char*)"-c", (char*)"tests/tape/object-details/symbols.c", (char*)"-o", (char*)paths->object, NULL, NULL };
    (void)unlink(paths->object);
    bool ok = tape_test_driver(arguments, 5, tape_log) == 0;
    uint64_t size = 0;
    uint8_t* object = ok ? tape_test_read(paths->object, &size) : NULL;
    ok = object != NULL && memmem(object, (size_t)size, "buster tape", 11) != NULL;
    Elf64_Sym symbol;
    const bool file = ok && tape_test_typed_symbol(object, size, "symbols.c", STT_FILE, &symbol) && ELF64_ST_BIND(symbol.st_info) == STB_LOCAL && symbol.st_shndx == SHN_ABS;
    if (ok && !file)
    {
        fprintf(stderr, "test-tape: object details: no STT_FILE symbol named symbols.c\n");
    }
    static const char* const internal[] = { "hidden_static", "hidden_function" };
    bool visible = ok;
    for (uint32_t i = 0; i < 2u && visible; i += 1)
    {
        visible = tape_test_named_symbols(object, size, internal[i], &symbol) == 1u && ELF64_ST_BIND(symbol.st_info) == STB_LOCAL && ELF64_ST_VISIBILITY(symbol.st_other) == STV_DEFAULT;
        if (!visible)
        {
            fprintf(stderr, "test-tape: object details: %s isn't LOCAL DEFAULT\n", internal[i]);
        }
    }
    uint32_t relro = 0;
    Elf64_Shdr section;
    bool protected = ok && tape_test_named_sections(object, size, ".data.rel.ro", &relro, &section) == 1u;
    static const char* const constants[] = { "constant_pointer", "constant_names", "constant_function", "constant_self" };
    for (uint32_t i = 0; i < 4u && protected; i += 1)
    {
        protected = tape_test_named_symbols(object, size, constants[i], &symbol) == 1u && symbol.st_shndx == relro;
        if (!protected)
        {
            fprintf(stderr, "test-tape: object details: %s isn't in .data.rel.ro\n", constants[i]);
        }
    }
    protected = protected && tape_test_named_symbols(object, size, "mutable_pointer", &symbol) == 1u && symbol.st_shndx != relro;
    free(object);
    ok = ok && file && visible && protected;
    // -g: the compile unit's abbreviation names DW_AT_addr_base (0x73) before DW_AT_low_pc (0x11).
    arguments[5] = (char*)"-g";
    (void)unlink(paths->object);
    bool ordered = ok && tape_test_driver(arguments, 6, tape_log) == 0;
    object = ordered ? tape_test_read(paths->object, &size) : NULL;
    uint32_t index = 0;
    ordered = object != NULL && tape_test_named_sections(object, size, ".debug_abbrev", &index, &section) == 1u && section.sh_offset <= size && size - section.sh_offset >= section.sh_size && section.sh_size >= 4u;
    // (The first abbreviation is the unit's: its code, DW_TAG_compile_unit and the children byte, then pairs.)
    uint32_t base_at = 0;
    uint32_t low_at = 0;
    for (uint64_t at = 3u; ordered && at + 1u < section.sh_size && object[section.sh_offset + at] != 0; at += 2u)
    {
        const uint8_t attribute = object[section.sh_offset + at];
        base_at = attribute == 0x73 && base_at == 0 ? (uint32_t)at : base_at;
        low_at = attribute == 0x11 && low_at == 0 ? (uint32_t)at : low_at;
    }
    ordered = ordered && object[section.sh_offset + 1u] == 0x11 && base_at != 0 && low_at != 0 && base_at < low_at;
    free(object);
    if (ok && !ordered)
    {
        fprintf(stderr, "test-tape: object details: -g's unit names DW_AT_low_pc before DW_AT_addr_base\n");
    }
    ok = ok && ordered;
    // -c -v: the full pipeline's object.
    arguments[5] = (char*)"-v";
    (void)unlink(paths->object);
    bool verbose = ok && tape_test_driver_quiet(arguments, 6, tape_log) == 0;
    object = verbose ? tape_test_read(paths->object, &size) : NULL;
    verbose = object != NULL && memmem(object, (size_t)size, "buster tape", 11) == NULL;
    free(object);
    if (ok && !verbose)
    {
        fprintf(stderr, "test-tape: object details: -c -v was the tape path's, which doesn't print -v's lines\n");
    }
    ok = ok && verbose;
    (void)unlink(paths->object);
    return ok;
}

// #4735: an output that has other names is replaced, not written through: a hard link of the old object keeps it, a
// source hard-linked to the output stays the source, and a symbolic link becomes the object, its target left alone, as
// the full pipeline and clang leave them. A file of one name is written in place.
static bool tape_test_output_links(const char* tape_log)
{
    char directory[] = "/tmp/buster-tape-links-XXXXXX";
    bool ok = mkdtemp(directory) != NULL;
    char first[96];
    char second[96];
    char object[96];
    char saved[96];
    char linked[96];
    char symbolic[96];
    snprintf(first, sizeof(first), "%s/first.c", directory);
    snprintf(second, sizeof(second), "%s/second.c", directory);
    snprintf(object, sizeof(object), "%s/unit.o", directory);
    snprintf(saved, sizeof(saved), "%s/saved.o", directory);
    snprintf(linked, sizeof(linked), "%s/linked.o", directory);
    snprintf(symbolic, sizeof(symbolic), "%s/symbolic.o", directory);
    static const char text_first[] = "int first_function(void) { return 1; }\n";
    static const char text_second[] = "int second_function(void) { return 2; }\n";
    ok = ok && tape_test_write(first, text_first, sizeof(text_first) - 1) && tape_test_write(second, text_second, sizeof(text_second) - 1);
    char* compile_first[] = { (char*)"buster", (char*)"-c", first, (char*)"-o", object, NULL };
    char* compile_second[] = { (char*)"buster", (char*)"-c", second, (char*)"-o", object, NULL };
    // A hard link of the first object, then the second written to the first's name.
    ok = ok && tape_test_driver(compile_first, 5, tape_log) == 0 && link(object, saved) == 0 && tape_test_driver(compile_second, 5, tape_log) == 0;
    uint64_t size = 0;
    uint8_t* bytes = ok ? tape_test_read(saved, &size) : NULL;
    bool kept = bytes != NULL && memmem(bytes, (size_t)size, "first_function", 14) != NULL && memmem(bytes, (size_t)size, "buster tape", 11) != NULL;
    free(bytes);
    bytes = kept ? tape_test_read(object, &size) : NULL;
    struct stat status;
    kept = bytes != NULL && memmem(bytes, (size_t)size, "second_function", 15) != NULL && stat(object, &status) == 0 && status.st_nlink == 1;
    free(bytes);
    if (ok && !kept)
    {
        fprintf(stderr, "test-tape: an output with another hard link was written through it\n");
    }
    ok = ok && kept;
    // The source itself under the output's name.
    char* compile_linked[] = { (char*)"buster", (char*)"-c", first, (char*)"-o", linked, NULL };
    ok = ok && link(first, linked) == 0 && tape_test_driver(compile_linked, 5, tape_log) == 0;
    bytes = ok ? tape_test_read(first, &size) : NULL;
    kept = bytes != NULL && size == sizeof(text_first) - 1 && memcmp(bytes, text_first, (size_t)size) == 0;
    free(bytes);
    if (ok && !kept)
    {
        fprintf(stderr, "test-tape: a source hard-linked to the output was overwritten\n");
    }
    ok = ok && kept;
    // A symbolic link to the second object.
    char* compile_symbolic[] = { (char*)"buster", (char*)"-c", first, (char*)"-o", symbolic, NULL };
    ok = ok && symlink("unit.o", symbolic) == 0 && tape_test_driver(compile_symbolic, 5, tape_log) == 0;
    bytes = ok ? tape_test_read(object, &size) : NULL;
    kept = bytes != NULL && memmem(bytes, (size_t)size, "second_function", 15) != NULL && lstat(symbolic, &status) == 0 && S_ISREG(status.st_mode);
    free(bytes);
    if (ok && !kept)
    {
        fprintf(stderr, "test-tape: an output that is a symbolic link was written through it\n");
    }
    ok = ok && kept;
    (void)unlink(first);
    (void)unlink(second);
    (void)unlink(object);
    (void)unlink(saved);
    (void)unlink(linked);
    (void)unlink(symbolic);
    ok = rmdir(directory) == 0 && ok;
    return ok;
}

// #4701: a cleanup variable under -fexceptions: the tape path leaves the unit, logging why, and the full
// pipeline writes it with landing pads (its LSDA running the cleanup on an unwind), where without
// -fexceptions, or with -fno-exceptions after it, the tape path writes the object itself.
static bool tape_test_cleanup_exceptions(const TapeTestPaths* paths, const char* tape_log)
{
    static const struct
    {
        const char* options[2];
        bool refused;
    } runs[] = {
        { { "-fexceptions", NULL }, true },
        { { NULL, NULL }, false },
        { { "-fexceptions", "-fno-exceptions" }, false },
    };
    bool ok = true;
    for (uint32_t r = 0; ok && r < sizeof(runs) / sizeof(runs[0]); r += 1)
    {
        char* arguments[8] = { (char*)"buster", (char*)"-c", (char*)"tests/tape/cleanup-exceptions/thread-exit.c", (char*)"-o", (char*)paths->object };
        int count = 5;
        for (uint32_t i = 0; i < 2u && runs[r].options[i] != NULL; i += 1)
        {
            arguments[count++] = (char*)runs[r].options[i];
        }
        arguments[count] = NULL;
        (void)unlink(paths->object);
        (void)unlink(tape_log);
        const int status = tape_test_driver_quiet(arguments, count, tape_log);
        bool word = false;
        const uint32_t lines = tape_test_log_lines(tape_log, "landing pad", &word);
        uint64_t size = 0;
        uint8_t* const object = tape_test_read(paths->object, &size);
        const bool by_tape = object != NULL && memmem(object, (size_t)size, "buster tape", 11) != NULL;
        free(object);
        ok = runs[r].refused ? status == 0 && object != NULL && !by_tape && lines == 1u && word : status == 0 && by_tape && lines == 0u;
        if (!ok)
        {
            fprintf(stderr, "test-tape: a cleanup variable with %s %s: status %d, %u lines of the path's reasons, the object %s\n", runs[r].options[0] != NULL ? runs[r].options[0] : "no option",
                    runs[r].options[1] != NULL ? runs[r].options[1] : "", status, lines, object == NULL ? "missing" : by_tape ? "the path's" : "the full pipeline's");
        }
    }
    (void)unlink(paths->object);
    (void)unlink(tape_log);
    return ok;
}

// #4703: a weak attribute on an object's extern declaration after its tentative definition leaves it GLOBAL, as
// clang's (tests/tape/symbols/weak-after-tentative.c, whose bindings are clang's); #4723: `-shared` without -fPIC or
// -fpic is the full pipeline's, whose link fails as GNU ld's does with clang's objects, and with -fPIC the path's;
// #4700 and #4732 below.
static bool tape_test_symbol_rules(const TapeTestPaths* paths, const char* tape_log)
{
    char* arguments[] = { (char*)"buster", (char*)"-c", (char*)"tests/tape/symbols/weak-after-tentative.c", (char*)"-o", (char*)paths->object, NULL };
    (void)unlink(paths->object);
    (void)unlink(tape_log);
    bool ok = tape_test_driver(arguments, 5, tape_log) == 0 && access(tape_log, F_OK) != 0;
    uint64_t size = 0;
    uint8_t* const object = ok ? tape_test_read(paths->object, &size) : NULL;
    ok = object != NULL && memmem(object, (size_t)size, "buster tape", 11) != NULL;
    static const struct
    {
        const char* name;
        uint8_t binding;
        uint8_t visibility;
    } expected[] = {
        { "after", STB_GLOBAL, STV_DEFAULT },
        { "declared_first", STB_GLOBAL, STV_DEFAULT },
        { "hidden_after", STB_GLOBAL, STV_HIDDEN },
        { "second", STB_WEAK, STV_DEFAULT },
        { "before", STB_WEAK, STV_DEFAULT },
    };
    for (uint32_t i = 0; ok && i < sizeof(expected) / sizeof(expected[0]); i += 1)
    {
        Elf64_Sym symbol;
        ok = tape_test_typed_symbol(object, size, expected[i].name, STT_OBJECT, &symbol) && ELF64_ST_BIND(symbol.st_info) == expected[i].binding &&
             ELF64_ST_VISIBILITY(symbol.st_other) == expected[i].visibility;
        if (!ok)
        {
            fprintf(stderr, "test-tape: weak after a tentative definition: %s's binding or visibility isn't clang's\n", expected[i].name);
        }
    }
    free(object);
    // A library's link: without -fPIC it fails, with -fPIC or -fpic it is written.
    char library[sizeof(paths->object) + 8];
    snprintf(library, sizeof(library), "%s.so", paths->object);
    static const char* const pics[] = { NULL, "-fPIE", "-fno-pic", "-fPIC", "-fpic" };
    for (uint32_t i = 0; ok && i < sizeof(pics) / sizeof(pics[0]); i += 1)
    {
        char* link[8] = { (char*)"buster", (char*)"-shared", (char*)"tests/tape/symbols/weak-after-tentative.c", (char*)"-o", library };
        int count = 5;
        if (pics[i] != NULL)
        {
            link[count++] = (char*)pics[i];
        }
        link[count] = NULL;
        (void)unlink(library);
        const bool pic = i >= 3u;
        const int status = tape_test_driver_quiet(link, count, tape_log);
        ok = pic ? status == 0 && access(library, F_OK) == 0 : status != 0;
        if (!ok)
        {
            fprintf(stderr, "test-tape: -shared %s: status %d, expected %s\n", pics[i] != NULL ? pics[i] : "(no PIC option)", status, pic ? "a library" : "the link's failure");
        }
    }
    (void)unlink(library);
    // #4700 and #4732: programs the path links itself in one step, which refer to no always_inline C99 inline
    // definition's name and to no libm function (fabs, fabsf, fabsl): nothing logged (a failed link of the path's
    // object would be), and each runs as clang's build of it does.
    static const struct
    {
        const char* source;
        const char* printed;
    } programs[] = {
        { "tests/tape/symbols/always-inline.c", "" },
        { "tests/tape/symbols/absolute-values.c", "2.5 1.25 3.75 0 0 2.5 2.5 2.5\n" },
    };
    char printed[sizeof(paths->object) + 8];
    snprintf(printed, sizeof(printed), "%s.out", paths->object);
    for (uint32_t i = 0; ok && i < sizeof(programs) / sizeof(programs[0]); i += 1)
    {
        char* link[] = { (char*)"buster", (char*)programs[i].source, (char*)"-o", library, NULL };
        (void)unlink(library);
        (void)unlink(tape_log);
        const int status = tape_test_driver(link, 4, tape_log);
        ok = status == 0 && access(tape_log, F_OK) != 0;
        pid_t child = 0;
        int waited = -1;
        posix_spawn_file_actions_t actions;
        posix_spawn_file_actions_init(&actions);
        posix_spawn_file_actions_addopen(&actions, 1, printed, O_WRONLY | O_CREAT | O_TRUNC, 0600);
        char* run[] = { library, NULL };
        fflush(NULL);
        ok = ok && posix_spawn(&child, library, &actions, NULL, run, environ) == 0 && waitpid(child, &waited, 0) == child && WIFEXITED(waited) && WEXITSTATUS(waited) == 0;
        posix_spawn_file_actions_destroy(&actions);
        uint64_t size = 0;
        uint8_t* const text = ok ? tape_test_read(printed, &size) : NULL;
        ok = ok && (size == 0 || text != NULL) && size == strlen(programs[i].printed) && memcmp(text != NULL ? text : (const uint8_t*)"", programs[i].printed, (size_t)size) == 0;
        free(text);
        if (!ok)
        {
            fprintf(stderr, "test-tape: %s: status %d, the path %s, or the program's run isn't clang's build's\n", programs[i].source, status,
                    access(tape_log, F_OK) == 0 ? "logged a reason" : "logged nothing");
        }
    }
    (void)unlink(printed);
    (void)unlink(library);
    (void)unlink(paths->object);
    return ok;
}

static bool tape_test_standard_streams(const char* tape_log)
{
    char directory[] = "/tmp/buster-tape-streams-XXXXXX";
    bool ok = mkdtemp(directory) != NULL;
    char source[96];
    char header[96];
    char object[96];
    char captured[96];
    char default_object[96];
    char rules[2][96];
    snprintf(source, sizeof(source), "%s/unit.c", directory);
    snprintf(header, sizeof(header), "%s/near.h", directory);
    snprintf(object, sizeof(object), "%s/unit.o", directory);
    snprintf(captured, sizeof(captured), "%s/captured.o", directory);
    snprintf(default_object, sizeof(default_object), "%s/-.o", directory);
    snprintf(rules[0], sizeof(rules[0]), "%s/tape.d", directory);
    snprintf(rules[1], sizeof(rules[1]), "%s/full.d", directory);
    static const char text[] = "#include \"near.h\"\nlong run(long x) { return x + NEAR + sizeof(__FILE__) + 10 * sizeof(__BASE_FILE__); }\n";
    static const char near[] = "#define NEAR 100\n";
    ok = ok && tape_test_write(source, text, sizeof(text) - 1) && tape_test_write(header, near, sizeof(near) - 1);
    // run(5): 5 + 100 + sizeof("<stdin>") + 10 * sizeof("<stdin>"), or the file's name's sizes.
    const int64_t from_stdin = 5 + 100 + 8 + 80;
    const int64_t from_file = 5 + 100 + (int64_t)strlen(source) + 1 + 10 * ((int64_t)strlen(source) + 1);
    static const struct
    {
        const char* name;
        bool from_stdin;       // the source on standard input ("-x c -"), else its path
        bool to_stdout;        // -o -, else -o unit.o (or, from standard input without rule, the default -.o)
        bool rule;             // -MD -MF, compared with the full pipeline's
    } cases[] = {
        { "standard input, -.o", true, false, false },
        { "standard input, -o unit.o -MD", true, false, true },
        { "a file, -o -", false, true, false },
        { "a file, -o - -MD", false, true, true },
        { "standard input, -o -", true, true, false },
    };
    for (uint32_t i = 0; ok && i < sizeof(cases) / sizeof(cases[0]); i += 1)
    {
        bool passed = true;
        uint8_t* rule_text[2] = { NULL, NULL };
        uint64_t rule_size[2] = { 0, 0 };
        for (uint32_t side = 0; side < (cases[i].rule ? 2u : 1u); side += 1)
        {
            char* arguments[16] = { (char*)"buster", (char*)"-c" };
            int count = 2;
            if (side == 1)
            {
                arguments[count++] = (char*)"--no-tape";
            }
            if (cases[i].from_stdin)
            {
                arguments[count++] = (char*)"-x";
                arguments[count++] = (char*)"c";
                arguments[count++] = (char*)"-";
            }
            else
            {
                arguments[count++] = source;
            }
            if (cases[i].to_stdout || cases[i].rule || !cases[i].from_stdin)
            {
                arguments[count++] = (char*)"-o";
                arguments[count++] = cases[i].to_stdout ? (char*)"-" : object;
            }
            if (cases[i].rule)
            {
                arguments[count++] = (char*)"-MD";
                arguments[count++] = (char*)"-MF";
                arguments[count++] = rules[side];
            }
            arguments[count] = NULL;
            (void)unlink(object);
            (void)unlink(captured);
            (void)unlink(default_object);
            const int status = tape_test_driver_at(arguments, count, tape_log, directory, cases[i].from_stdin ? source : NULL, cases[i].to_stdout ? captured : NULL);
            bool logged = false;
            const uint32_t lines = tape_test_log_lines(tape_log, NULL, &logged);
            const char* const written = cases[i].to_stdout ? captured : cases[i].rule || !cases[i].from_stdin ? object : default_object;
            uint64_t size = 0;
            uint8_t* const bytes = tape_test_read(written, &size);
            const bool by_tape = bytes != NULL && memmem(bytes, (size_t)size, "buster tape", 11) != NULL;
            bool side_passed = status == 0 && bytes != NULL && (side == 1 || (by_tape && lines == 0));
            if (!side_passed)
            {
                fprintf(stderr, "test-tape: standard streams, %s%s: status %d, the object %s, %u lines of the tape path's reasons\n", cases[i].name, side == 1 ? " (--no-tape)" : "",
                        status, bytes == NULL ? "is missing" : by_tape ? "is the tape path's" : "is another path's", lines);
            }
            else if (side == 0)
            {
                side_passed = tape_test_call(bytes, size, cases[i].name, 5, cases[i].from_stdin ? from_stdin : from_file);
            }
            if (side_passed && side == 0 && cases[i].to_stdout && !cases[i].from_stdin)
            {
                // The same command with -o unit.o: the same bytes.
                char* again[] = { (char*)"buster", (char*)"-c", source, (char*)"-o", object, NULL };
                uint64_t file_size = 0;
                uint8_t* const file = tape_test_driver_at(again, 5, tape_log, directory, NULL, NULL) == 0 ? tape_test_read(object, &file_size) : NULL;
                side_passed = file != NULL && file_size == size && memcmp(file, bytes, (size_t)size) == 0;
                (void)tape_test_log_lines(tape_log, NULL, &logged);
                if (!side_passed)
                {
                    fprintf(stderr, "test-tape: standard streams, %s: the object isn't -o unit.o's\n", cases[i].name);
                }
                free(file);
            }
            free(bytes);
            passed = passed && side_passed;
            if (cases[i].rule)
            {
                rule_text[side] = tape_test_read(rules[side], &rule_size[side]);
            }
        }
        if (passed && cases[i].rule)
        {
            passed = rule_text[0] != NULL && rule_text[1] != NULL && rule_size[0] == rule_size[1] && memcmp(rule_text[0], rule_text[1], (size_t)rule_size[0]) == 0;
            if (!passed)
            {
                fprintf(stderr, "test-tape: standard streams, %s: the rule isn't the full pipeline's: \"%.*s\" against \"%.*s\"\n", cases[i].name, (int)rule_size[0],
                        rule_text[0] != NULL ? (const char*)rule_text[0] : "", (int)rule_size[1], rule_text[1] != NULL ? (const char*)rule_text[1] : "");
            }
        }
        free(rule_text[0]);
        free(rule_text[1]);
        (void)unlink(rules[0]);
        (void)unlink(rules[1]);
        ok = ok && passed;
    }
    (void)unlink(source);
    (void)unlink(header);
    (void)unlink(object);
    (void)unlink(captured);
    (void)unlink(default_object);
    (void)rmdir(directory);
    return ok;
}

// Already-preprocessed input (#4251): a `.i` by suffix goes to the path with no macro table (no predefines,
// command-line macros, forced includes or builtin macros), its line markers taken as #line with their
// system-header flag, and every other named directive leaving it to the full pipeline, whose directives still
// run. `-x c` on a `.i` stays ordinary C and takes the path as such. An assembly (.S) input stays the
// driver-assembler's: its object is the full pipeline's, with no tape bail line. A unit a reporting variant
// can't speak of exactly (a line marker made its places inexact) leaves for the warning it says, as a `.c` does.
// Each written object runs; each refused form holds its exit status against --no-tape's.
static bool tape_test_preprocessed(const char* tape_log)
{
    static const char markers[] =
        "# 1 \"fake.c\"\n"
        "# 1 \"fake.c\" 1\n"
        "long run(long x) { return x + 1; }\n"
        "# 10 \"other.c\" 1 3\n"
        "typedef long other_type;\n"
        "# 20 \"fake.c\" 2\n"
        "long other(long x) { return x + 2; }\n";
    static const struct
    {
        const char* name;
        const char* text;
        const char* option;
        bool explicit_c;
        bool written;
        bool fails;
        int64_t expected;
    } cases[] = {
        { "line markers", markers, NULL, false, true, false, 6 },
        { "no markers", "long run(long x) { return x + 7; }\n", NULL, false, true, false, 12 },
        { "a system-header region",
          "# 1 \"sys.h\" 3\ntypedef long sys_type;\nextern long sys_value;\n# 1 \"fake.c\" 2\nlong run(long x) { return x + 3; }\n", NULL, false, true, false, 8 },
        { "__LINE__ is an identifier", "long run(long x) { return x + __LINE__; }\n", NULL, false, false, true, 0 },
        { "a predefine's name is an identifier", "long run(long x) { return x + __x86_64__; }\n", NULL, false, false, true, 0 },
        { "-D names no macro", "long run(long x) { return x + VAL; }\n", "-DVAL=3", false, false, true, 0 },
        { "a #define directive", "#define Y 3\nlong run(long x) { return x + Y; }\n", NULL, false, false, true, 0 },
        { "-x c overrides the suffix", "#define Y 3\nlong run(long x) { return x + Y; }\n", NULL, true, true, false, 8 },
        { "a warning at a line marker", "# 7 \"fake.c\"\nlong run(long x) { return x << 1 + 2; }\n", NULL, false, false, false, 40 },
    };
    char directory[] = "/tmp/buster-tape-preprocessed-XXXXXX";
    bool ok = mkdtemp(directory) != NULL;
    char source[96];
    char object[96];
    snprintf(source, sizeof(source), "%s/unit.i", directory);
    snprintf(object, sizeof(object), "%s/unit.o", directory);
    for (uint32_t i = 0; ok && i < sizeof(cases) / sizeof(cases[0]); i += 1)
    {
        bool passed = tape_test_write(source, cases[i].text, strlen(cases[i].text));
        int status = -1;
        bool by_tape = false;
        uint32_t lines = 0;
        uint8_t* bytes = NULL;
        uint64_t size = 0;
        if (passed)
        {
            char* arguments[12] = { (char*)"buster", (char*)"-c" };
            int count = 2;
            if (cases[i].option != NULL)
            {
                arguments[count++] = (char*)cases[i].option;
            }
            if (cases[i].explicit_c)
            {
                arguments[count++] = (char*)"-x";
                arguments[count++] = (char*)"c";
            }
            arguments[count++] = source;
            arguments[count++] = (char*)"-o";
            arguments[count++] = object;
            arguments[count] = NULL;
            (void)unlink(object);
            status = tape_test_driver_at(arguments, count, tape_log, directory, NULL, NULL);
            bool logged = false;
            lines = tape_test_log_lines(tape_log, NULL, &logged);
            bytes = tape_test_read(object, &size);
            by_tape = bytes != NULL && memmem(bytes, (size_t)size, "buster tape", 11) != NULL;
            passed = cases[i].fails ? status != 0 && !by_tape :
                     cases[i].written ? status == 0 && by_tape && lines == 0 :
                                        status == 0 && !by_tape && lines != 0;
            if (!passed)
            {
                fprintf(stderr, "test-tape: preprocessed input, %s: status %d, the object %s, %u lines of the tape path's reasons\n", cases[i].name, status,
                        bytes == NULL ? "is missing" : by_tape ? "is the tape path's" : "is another path's", lines);
            }
            else if (!cases[i].fails)
            {
                passed = tape_test_call(bytes, size, cases[i].name, 5, cases[i].expected);
            }
            free(bytes);
            bytes = NULL;
        }
        if (passed && cases[i].fails)
        {
            char* arguments[12] = { (char*)"buster", (char*)"-c", (char*)"--no-tape" };
            int count = 3;
            if (cases[i].option != NULL)
            {
                arguments[count++] = (char*)cases[i].option;
            }
            arguments[count++] = source;
            arguments[count++] = (char*)"-o";
            arguments[count++] = object;
            arguments[count] = NULL;
            (void)unlink(object);
            const int full_status = tape_test_driver_at(arguments, count, tape_log, directory, NULL, NULL);
            bool logged = false;
            (void)tape_test_log_lines(tape_log, NULL, &logged);
            passed = full_status == status && full_status != 0;
            if (!passed)
            {
                fprintf(stderr, "test-tape: preprocessed input, %s: --no-tape's status %d is not the path's %d\n", cases[i].name, full_status, status);
            }
        }
        ok = ok && passed;
    }
    // -MD's rule is the full pipeline's, byte for byte, and -g's object is the path's with its debug sections.
    ok = ok && tape_test_write(source, markers, sizeof(markers) - 1);
    char tape_rule[96];
    char full_rule[96];
    snprintf(tape_rule, sizeof(tape_rule), "%s/tape.d", directory);
    snprintf(full_rule, sizeof(full_rule), "%s/full.d", directory);
    for (uint32_t side = 0; ok && side < 2; side += 1)
    {
        char* arguments[16] = { (char*)"buster", (char*)"-c" };
        int count = 2;
        if (side == 1)
        {
            arguments[count++] = (char*)"--no-tape";
        }
        else
        {
            arguments[count++] = (char*)"-g";
        }
        arguments[count++] = (char*)"-MD";
        arguments[count++] = (char*)"-MF";
        arguments[count++] = side == 0 ? tape_rule : full_rule;
        arguments[count++] = source;
        arguments[count++] = (char*)"-o";
        arguments[count++] = object;
        arguments[count] = NULL;
        (void)unlink(object);
        const int status = tape_test_driver_at(arguments, count, tape_log, directory, NULL, NULL);
        bool logged = false;
        const uint32_t lines = tape_test_log_lines(tape_log, NULL, &logged);
        uint64_t size = 0;
        uint8_t* const bytes = tape_test_read(object, &size);
        const bool by_tape = bytes != NULL && memmem(bytes, (size_t)size, "buster tape", 11) != NULL;
        const bool has_debug = bytes != NULL && memmem(bytes, (size_t)size, ".debug_info", 11) != NULL;
        bool passed = status == 0 && lines == 0 && (side == 1 || (by_tape && has_debug));
        if (passed && side == 0)
        {
            passed = tape_test_call(bytes, size, "preprocessed input, -g -MD", 5, 6);
        }
        if (!passed)
        {
            fprintf(stderr, "test-tape: preprocessed input, %s: status %d, the object %s, %u lines of the tape path's reasons%s\n", side == 0 ? "-g -MD" : "-MD (--no-tape)", status,
                    bytes == NULL ? "is missing" : by_tape ? "is the tape path's" : "is another path's", lines, has_debug ? "" : ", without debug sections");
        }
        free(bytes);
        ok = ok && passed;
    }
    if (ok)
    {
        uint64_t tape_size = 0;
        uint64_t full_size = 0;
        uint8_t* const tape_bytes = tape_test_read(tape_rule, &tape_size);
        uint8_t* const full_bytes = tape_test_read(full_rule, &full_size);
        ok = tape_bytes != NULL && full_bytes != NULL && tape_size == full_size && memcmp(tape_bytes, full_bytes, (size_t)tape_size) == 0;
        if (!ok)
        {
            fprintf(stderr, "test-tape: preprocessed input, -MD: the rule isn't the full pipeline's: \"%.*s\" against \"%.*s\"\n", (int)tape_size,
                    tape_bytes != NULL ? (const char*)tape_bytes : "", (int)full_size, full_bytes != NULL ? (const char*)full_bytes : "");
        }
        free(tape_bytes);
        free(full_bytes);
    }
    // An assembly (.S) input: the driver-assembler's object (the loader runs it), and no tape bail line, since
    // the gate never tries the path for it.
    char assembly[96];
    char assembly_object[96];
    snprintf(assembly, sizeof(assembly), "%s/a.S", directory);
    snprintf(assembly_object, sizeof(assembly_object), "%s/a.o", directory);
    static const char assembly_text[] = ".globl run\n.text\nrun:\n mov $5, %rax\n ret\n";
    bool passed = ok && tape_test_write(assembly, assembly_text, sizeof(assembly_text) - 1);
    if (passed)
    {
        char* arguments[] = { (char*)"buster", (char*)"-c", assembly, (char*)"-o", assembly_object, NULL };
        (void)unlink(assembly_object);
        const int status = tape_test_driver_at(arguments, 5, tape_log, directory, NULL, NULL);
        bool logged = false;
        const uint32_t lines = tape_test_log_lines(tape_log, NULL, &logged);
        uint64_t size = 0;
        uint8_t* const bytes = tape_test_read(assembly_object, &size);
        const bool by_tape = bytes != NULL && memmem(bytes, (size_t)size, "buster tape", 11) != NULL;
        passed = status == 0 && bytes != NULL && !by_tape && lines == 0;
        if (passed)
        {
            passed = tape_test_call(bytes, size, "preprocessed input, a .S unit", 999, 5);
        }
        if (!passed)
        {
            fprintf(stderr, "test-tape: preprocessed input, a .S unit: status %d, the object %s, %u lines of the tape path's reasons\n", status,
                    bytes == NULL ? "is missing" : by_tape ? "is the tape path's" : "is another path's", lines);
        }
        free(bytes);
    }
    (void)unlink(source);
    (void)unlink(object);
    (void)unlink(tape_rule);
    (void)unlink(full_rule);
    (void)unlink(assembly);
    (void)unlink(assembly_object);
    (void)rmdir(directory);
    return ok && passed;
}

// -fcommon and -fvisibility= (#4251): the path takes the commands and its symbols are clang's. With -fcommon a
// tentative definition of external linkage is a common symbol, its alignment its value (an array of 40 bytes 16's, an
// aligned one its attribute's), but a static one, a weak one, a thread-local one and one an initializer defines later.
// With -fvisibility= a definition of external linkage without a visibility of its own takes the option's (its common
// symbol too); a declaration keeps the default. Each object runs (the loader places the common symbols, zeroed),
// with -fPIC too.
// -ffunction-sections and -fdata-sections (#4251): each function's code and each named object's bytes in a
// section of their own (.text.<name>, .data.<name>, .bss.<name>, .rodata.<name>), the generator sections they
// were written in empty of them, their symbols at their sections' starts, as clang names and flags them; a
// thread-local object under -fdata-sections leaves, and the driver's refusal is the command's.
static bool tape_test_sections(TapeTestPaths* paths, const char* tape_log)
{
    static const char source[] =
        "int data_init = 42;\n"
        "int data_zero;\n"
        "static int hidden_init = 7;\n"
        "const int ro_init = 3;\n"
        "static int leaf(int a) { return a + hidden_init; }\n"
        "long run(long x) { return leaf((int)x) + data_init + data_zero + ro_init; }\n";
    static const struct
    {
        const char* name;
        const char* options[2];
        bool functions;
        bool data;
    } cases[] = {
        { "no option", { NULL }, false, false },
        { "-ffunction-sections", { "-ffunction-sections", NULL }, true, false },
        { "-fdata-sections", { "-fdata-sections", NULL }, false, true },
        { "-ffunction-sections -fdata-sections", { "-ffunction-sections", "-fdata-sections" }, true, true },
    };
    static const struct
    {
        const char* symbol;
        uint32_t type;
        const char* section;
        uint32_t type_flags;
    } objects[] = {
        { "data_init", STT_OBJECT, ".data.data_init", SHT_PROGBITS },
        { "hidden_init", STT_OBJECT, ".data.hidden_init", SHT_PROGBITS },
        { "ro_init", STT_OBJECT, ".rodata.ro_init", SHT_PROGBITS },
        { "data_zero", STT_OBJECT, ".bss.data_zero", SHT_NOBITS },
    };
    bool ok = tape_test_write(paths->source, source, sizeof(source) - 1);
    for (uint32_t i = 0; ok && i < sizeof(cases) / sizeof(cases[0]); i += 1)
    {
        char* arguments[10] = { (char*)"buster", (char*)"-c" };
        int count = 2;
        for (uint32_t o = 0; o < 2 && cases[i].options[o] != NULL; o += 1)
        {
            arguments[count++] = (char*)cases[i].options[o];
        }
        arguments[count++] = paths->source;
        arguments[count++] = (char*)"-o";
        arguments[count++] = paths->object;
        arguments[count] = NULL;
        (void)unlink(paths->object);
        const int status = tape_test_driver_quiet(arguments, count, tape_log);
        uint64_t size = 0;
        uint8_t* const object = tape_test_read(paths->object, &size);
        const bool by_tape = object != NULL && memmem(object, (size_t)size, "buster tape", 11) != NULL;
        bool logged = false;
        const uint32_t lines = tape_test_log_lines(tape_log, NULL, &logged);
        bool passed = status == 0 && by_tape && lines == 0;
        if (passed && cases[i].functions)
        {
            uint32_t index = 0;
            Elf64_Shdr section;
            const bool text_empty = tape_test_named_sections(object, size, ".text", &index, &section) == 1u && section.sh_size == 0;
            uint32_t leaf_index = 0;
            Elf64_Shdr leaf;
            const bool leaf_right = tape_test_named_sections(object, size, ".text.leaf", &leaf_index, &leaf) == 1u && leaf.sh_size != 0 &&
                                    leaf.sh_type == SHT_PROGBITS && leaf.sh_flags == (SHF_ALLOC | SHF_EXECINSTR);
            uint32_t run_index = 0;
            Elf64_Shdr run_section;
            const bool run_right = tape_test_named_sections(object, size, ".text.run", &run_index, &run_section) == 1u && run_section.sh_size != 0 &&
                                   run_section.sh_flags == (SHF_ALLOC | SHF_EXECINSTR);
            Elf64_Sym leaf_sym;
            Elf64_Sym run_sym;
            const bool syms_right = tape_test_typed_symbol(object, size, "leaf", STT_FUNC, &leaf_sym) && leaf_sym.st_shndx == leaf_index && leaf_sym.st_value == 0 &&
                                    tape_test_typed_symbol(object, size, "run", STT_FUNC, &run_sym) && run_sym.st_shndx == run_index && run_sym.st_value == 0;
            uint32_t rela_index = 0;
            Elf64_Shdr rela;
            const bool rela_right = tape_test_named_sections(object, size, ".rela.text.leaf", &rela_index, &rela) == 1u && rela.sh_size != 0 && rela.sh_info == leaf_index;
            passed = text_empty && leaf_right && run_right && syms_right && rela_right;
        }
        if (passed && !cases[i].functions)
        {
            uint32_t index = 0;
            Elf64_Shdr section;
            passed = tape_test_named_sections(object, size, ".text.leaf", &index, &section) == 0 &&
                     tape_test_named_sections(object, size, ".text", &index, &section) == 1u && section.sh_size != 0;
        }
        if (passed && cases[i].data)
        {
            uint32_t index = 0;
            Elf64_Shdr section;
            passed = tape_test_named_sections(object, size, ".data", &index, &section) == 1u && section.sh_size == 0;
            for (uint32_t k = 0; passed && k < sizeof(objects) / sizeof(objects[0]); k += 1)
            {
                uint32_t at = 0;
                Elf64_Shdr own;
                Elf64_Sym symbol;
                passed = tape_test_named_sections(object, size, objects[k].section, &at, &own) == 1u && own.sh_size != 0 && own.sh_type == objects[k].type_flags &&
                         tape_test_typed_symbol(object, size, objects[k].symbol, objects[k].type, &symbol) && symbol.st_shndx == at && symbol.st_value == 0;
            }
        }
        if (passed && !cases[i].data)
        {
            uint32_t index = 0;
            Elf64_Shdr section;
            passed = tape_test_named_sections(object, size, ".data.data_init", &index, &section) == 0;
        }
        if (!passed)
        {
            fprintf(stderr, "test-tape: sections, %s: status %d, the object %s, %u lines of the tape path's reasons\n", cases[i].name, status,
                    object == NULL ? "is missing" : by_tape ? "is the tape path's" : "is another path's", lines);
        }
        else
        {
            passed = tape_test_call(object, size, cases[i].name, 5, 57);
        }
        free(object);
        ok = ok && passed;
    }
    // A thread-local object under -fdata-sections leaves: no object, the driver's refusal kept.
    static const char tls_source[] = "__thread int per_thread = 3;\nlong run(long x) { return per_thread + x; }\n";
    if (ok)
    {
        char* arguments[] = { (char*)"buster", (char*)"-c", (char*)"-fdata-sections", paths->source, (char*)"-o", paths->object, NULL };
        (void)unlink(paths->object);
        const int status = tape_test_write(paths->source, tls_source, sizeof(tls_source) - 1) ? tape_test_driver_quiet(arguments, 6, tape_log) : -1;
        ok = status != 0 && access(paths->object, F_OK) != 0;
        if (!ok)
        {
            fprintf(stderr, "test-tape: sections, a thread-local object under -fdata-sections: status %d, the object %s\n", status,
                    access(paths->object, F_OK) == 0 ? "is written" : "is missing");
        }
        // Its leave is logged: clear it for the tests after this one, which read the same log.
        (void)unlink(tape_log);
    }
    return ok;
}

static bool tape_test_layout_options(TapeTestPaths* paths, const char* tape_log)
{
    static const char source[] =
        "int plain;\n"
        "int sized[10];\n"
        "__attribute__((aligned(32))) int wide;\n"
        "static int own;\n"
        "__attribute__((weak)) int weak_one;\n"
        "__thread int per_thread;\n"
        "int later;\n"
        "int later = 5;\n"
        "__attribute__((visibility(\"default\"))) int shown;\n"
        "__attribute__((visibility(\"hidden\"))) int concealed;\n"
        "extern int outside;\n"
        "int *where(void) { return &outside; }\n"
        "long run(long x) { plain = (int)x; sized[9] = 2; wide = 3; own = 4; weak_one = 5; per_thread = 0; return plain + sized[9] + wide + own + weak_one + later + shown + concealed; }\n";
    // Each symbol's section (C: common, D: a section of the object's, U: undefined) and visibility (d, h, p).
    static const struct
    {
        const char* name;
        uint32_t type;
    } symbols[] = {
        { "plain", STT_OBJECT }, { "sized", STT_OBJECT }, { "wide", STT_OBJECT }, { "own", STT_OBJECT }, { "weak_one", STT_OBJECT },
        { "per_thread", STT_TLS }, { "later", STT_OBJECT }, { "shown", STT_OBJECT }, { "concealed", STT_OBJECT }, { "outside", STT_NOTYPE },
        { "where", STT_FUNC }, { "run", STT_FUNC },
    };
    static const struct
    {
        const char* name;
        const char* options[3];
        const char* expected;   // a section letter and a visibility letter, symbols[]'s order
    } cases[] = {
        { "no option", { NULL }, "DdDdDdDdDdDdDdDdDhUdDdDd" },
        { "-fcommon", { "-fcommon", NULL }, "CdCdCdDdDdDdDdCdChUdDdDd" },
        { "-fvisibility=hidden", { "-fvisibility=hidden", NULL }, "DhDhDhDdDhDhDhDdDhUdDhDh" },
        { "-fvisibility=protected -fcommon", { "-fvisibility=protected", "-fcommon", NULL }, "CpCpCpDdDpDpDpCdChUdDpDp" },
        { "-fvisibility-ms-compat -fcommon -fPIC", { "-fvisibility-ms-compat", "-fcommon", "-fPIC" }, "ChChChDdDhDhDhCdChUdDhDh" },
        { "-fcommon -fno-common", { "-fcommon", "-fno-common", NULL }, "DdDdDdDdDdDdDdDdDhUdDdDd" },
    };
    bool ok = tape_test_write(paths->source, source, sizeof(source) - 1);
    for (uint32_t i = 0; ok && i < sizeof(cases) / sizeof(cases[0]); i += 1)
    {
        char* arguments[10] = { (char*)"buster", (char*)"-c" };
        int count = 2;
        for (uint32_t o = 0; o < 3 && cases[i].options[o] != NULL; o += 1)
        {
            arguments[count++] = (char*)cases[i].options[o];
        }
        arguments[count++] = paths->source;
        arguments[count++] = (char*)"-o";
        arguments[count++] = paths->object;
        arguments[count] = NULL;
        (void)unlink(paths->object);
        const int status = tape_test_driver_quiet(arguments, count, tape_log);
        uint64_t size = 0;
        uint8_t* const object = tape_test_read(paths->object, &size);
        const bool by_tape = object != NULL && memmem(object, (size_t)size, "buster tape", 11) != NULL;
        bool logged = false;
        const uint32_t lines = tape_test_log_lines(tape_log, NULL, &logged);
        bool passed = status == 0 && by_tape && lines == 0;
        char seen[2 * sizeof(symbols) / sizeof(symbols[0]) + 1];
        memset(seen, 0, sizeof(seen));
        for (uint32_t k = 0; passed && k < sizeof(symbols) / sizeof(symbols[0]); k += 1)
        {
            Elf64_Sym symbol;
            const bool found = tape_test_typed_symbol(object, size, symbols[k].name, symbols[k].type, &symbol);
            const uint8_t visibility = ELF64_ST_VISIBILITY(symbol.st_other);
            seen[2 * k] = !found ? '?' : symbol.st_shndx == SHN_COMMON ? 'C' : symbol.st_shndx == SHN_UNDEF ? 'U' : 'D';
            seen[2 * k + 1] = !found ? '?' : visibility == STV_HIDDEN ? 'h' : visibility == STV_PROTECTED ? 'p' : visibility == STV_DEFAULT ? 'd' : 'i';
            // A common symbol's size and alignment: clang's.
            const bool common_right = symbol.st_shndx != SHN_COMMON || (k == 1 ? symbol.st_size == 40 && symbol.st_value == 16 : k == 2 ? symbol.st_size == 4 && symbol.st_value == 32 :
                                                                                                                                    symbol.st_size == 4 && symbol.st_value == 4);
            seen[2 * k] = common_right ? seen[2 * k] : '!';
        }
        passed = passed && strcmp(seen, cases[i].expected) == 0;
        if (!passed)
        {
            fprintf(stderr, "test-tape: layout options, %s: status %d, the object %s, %u lines of the tape path's reasons, symbols %s (expected %s)\n", cases[i].name, status,
                    object == NULL ? "is missing" : by_tape ? "is the tape path's" : "is another path's", lines, seen, cases[i].expected);
        }
        free(object);
        ok = ok && passed;
    }
    // The program without the undefined name and the thread-local object, which the loader doesn't take: 5 + 2 + 3 + 4 + 5
    // + 5, its common symbols zeros but the ones it writes.
    static const char program[] =
        "int plain;\nint sized[10];\n__attribute__((aligned(32))) int wide;\nstatic int own;\n__attribute__((weak)) int weak_one;\nint later;\nint later = 5;\n"
        "int zero_common[3];\n"
        "long run(long x) { plain = (int)x; sized[9] = 2; wide = 3; own = 4; weak_one = 5; return plain + sized[9] + wide + own + weak_one + later + zero_common[2] + "
        "(((unsigned long)&wide & 31) == 0 ? 0 : 1000) + (((unsigned long)sized & 15) == 0 ? 0 : 2000); }\n";
    ok = ok && tape_test_write(paths->source, program, sizeof(program) - 1);
    for (uint32_t i = 0; ok && i < sizeof(cases) / sizeof(cases[0]); i += 1)
    {
        char* arguments[10] = { (char*)"buster", (char*)"-c" };
        int count = 2;
        for (uint32_t o = 0; o < 3 && cases[i].options[o] != NULL; o += 1)
        {
            arguments[count++] = (char*)cases[i].options[o];
        }
        arguments[count++] = paths->source;
        arguments[count++] = (char*)"-o";
        arguments[count++] = paths->object;
        arguments[count] = NULL;
        (void)unlink(paths->object);
        const int status = tape_test_driver_quiet(arguments, count, tape_log);
        uint64_t size = 0;
        uint8_t* const object = tape_test_read(paths->object, &size);
        const bool by_tape = object != NULL && memmem(object, (size_t)size, "buster tape", 11) != NULL;
        bool logged = false;
        const uint32_t lines = tape_test_log_lines(tape_log, NULL, &logged);
        bool passed = status == 0 && by_tape && lines == 0;
        if (!passed)
        {
            fprintf(stderr, "test-tape: layout options, the program with %s: status %d, the object %s, %u lines of the tape path's reasons\n", cases[i].name, status,
                    object == NULL ? "is missing" : by_tape ? "is the tape path's" : "is another path's", lines);
        }
        passed = passed && tape_test_call(object, size, cases[i].name, 5, 24);
        free(object);
        ok = ok && passed;
    }
    return ok;
}

// -fshort-enums, -fpack-struct and -fshort-wchar (#4251): the path takes the commands, and its layout is clang's.
// The program weighs every layout the three options move — enums' underlying types, records' and unions' sizes,
// alignments and members' offsets (scalars, a double, a nested record, an enum and a wchar_t member),
// wchar_t's width and its literals' — and writes through a packed double, so a layout decided
// without the options fails the run. A second program does the same for bit-fields under a packing of 1. The
// expected values are clang -O0's for each case (the last -fpack-struct=N
// decides over a bare one, as clang's driver takes it).
static bool tape_test_abi_layout(TapeTestPaths* paths, const char* tape_log)
{
    static const char source[] =
        "typedef __WCHAR_TYPE__ wchar_t;\n"
        "enum E1 { A, B };\n"
        "enum E2 { X = -1, Y = 300 };\n"
        "enum E3 { P = 70000, Q };\n"
        "enum E5 { NEG = -300, POS = 300 };\n"
        "struct S1 { char c; int i; short s; long l; };\n"
        "struct S2 { char c; double d; char e; };\n"
        "union U1 { char c; long l; };\n"
        "struct SN { char c; struct { int i; char d; } inner; char e; };\n"
        "struct SE { char c; enum E2 e; char z; };\n"
        "struct SW { char c; wchar_t w; char z; };\n"
        "enum E2 ge;\n"
        "struct S1 gs1;\n"
        "struct S2 gs2;\n"
        "struct SE gse;\n"
        "struct SW gsw;\n"
        "wchar_t gw;\n"
        "long run(long x) {\n"
        "  long r = 0;\n"
        "  r += (long)sizeof(enum E1) * 100000 + (long)sizeof(enum E2) * 10000 + (long)sizeof(enum E3) * 1000 + (long)sizeof(enum E5) * 100;\n"
        "  r += (long)_Alignof(enum E1) * 10000 + (long)_Alignof(enum E2) * 1000 + (long)_Alignof(enum E5) * 100;\n"
        "  ge = Y; r += (long)ge * 7;\n"
        "  r += (long)sizeof(struct S1) * 10000 + (long)_Alignof(struct S1) * 1000 + (long)__builtin_offsetof(struct S1, i) * 100 + (long)__builtin_offsetof(struct S1, l) * 10;\n"
        "  r += (long)sizeof(struct S2) * 1000 + (long)__builtin_offsetof(struct S2, d) * 100 + (long)__builtin_offsetof(struct S2, e) * 10;\n"
        "  gs2.d = 1.5; r += (long)gs2.d * 2 + (gs2.d == 1.5 ? 5 : 11);\n"
        "  r += (long)sizeof(union U1) * 100 + (long)_Alignof(union U1) * 10;\n"
        "  r += (long)sizeof(struct SN) * 1000 + (long)__builtin_offsetof(struct SN, inner) * 100 + (long)__builtin_offsetof(struct SN, e) * 10;\n"
        "  r += (long)sizeof(struct SE) * 1000 + (long)__builtin_offsetof(struct SE, e) * 100 + (long)__builtin_offsetof(struct SE, z) * 10;\n"
        "  gse.e = X; r += (long)gse.e * -3;\n"
        "  r += (long)sizeof(wchar_t) * 100000 + (long)_Alignof(wchar_t) * 10000;\n"
        "  r += (long)sizeof(struct SW) * 1000 + (long)__builtin_offsetof(struct SW, w) * 100 + (long)__builtin_offsetof(struct SW, z) * 10;\n"
        "  gw = L'a'; r += (long)gw * 3 + (long)sizeof(L'a') * 1000 + (long)sizeof(L\"ab\") * 100;\n"
        "  r += (long)L'b' * 2 + (long)sizeof(L\"\") * 10;\n"
        "  gs1.i = (int)x; r += gs1.i;\n"
        "  return r;\n"
        "}\n";
    static const struct
    {
        const char* name;
        const char* options[4];
        long expected;
    } cases[] = {
        { "no option", { NULL }, 1252522 },
        { "-fshort-enums", { "-fshort-enums", NULL }, 893882 },
        { "-fshort-enums -fno-short-enums", { "-fshort-enums", "-fno-short-enums", NULL }, 1252522 },
        { "-fpack-struct", { "-fpack-struct", NULL }, 1118272 },
        { "-fpack-struct=2", { "-fpack-struct=2", NULL }, 1138842 },
        { "-fpack-struct=2 -fpack-struct", { "-fpack-struct=2", "-fpack-struct", NULL }, 1138842 },
        { "-fpack-struct=4", { "-fpack-struct=4", NULL }, 1200002 },
        { "-fshort-wchar", { "-fshort-wchar", NULL }, 1023662 },
        { "all three", { "-fshort-enums", "-fpack-struct=2", "-fshort-wchar", NULL }, 559782 },
    };
    bool ok = tape_test_write(paths->source, source, sizeof(source) - 1);
    for (uint32_t i = 0; ok && i < sizeof(cases) / sizeof(cases[0]); i += 1)
    {
        char* arguments[12] = { (char*)"buster", (char*)"-c" };
        int count = 2;
        for (uint32_t o = 0; o < 4 && cases[i].options[o] != NULL; o += 1)
        {
            arguments[count++] = (char*)cases[i].options[o];
        }
        arguments[count++] = paths->source;
        arguments[count++] = (char*)"-o";
        arguments[count++] = paths->object;
        arguments[count] = NULL;
        (void)unlink(paths->object);
        const int status = tape_test_driver_quiet(arguments, count, tape_log);
        uint64_t size = 0;
        uint8_t* const object = tape_test_read(paths->object, &size);
        const bool by_tape = object != NULL && memmem(object, (size_t)size, "buster tape", 11) != NULL;
        bool logged = false;
        const uint32_t lines = tape_test_log_lines(tape_log, NULL, &logged);
        bool passed = status == 0 && by_tape && lines == 0;
        if (!passed)
        {
            fprintf(stderr, "test-tape: the ABI layout options, %s: status %d, the object %s, %u lines of the tape path's reasons\n", cases[i].name, status,
                    object == NULL ? "is missing" : by_tape ? "is the tape path's" : "is another path's", lines);
        }
        passed = passed && tape_test_call(object, size, cases[i].name, 5, cases[i].expected);
        free(object);
        ok = ok && passed;
    }
    // Bit-fields under a packing of 1 (the bare option): packed at the record's next bit, as clang lays them.
    // (A packing past 1 leaves, as it does for #pragma pack's; the full pipeline lays those out.)
    static const char bitfields[] =
        "struct SB { unsigned a:3; unsigned b:5; int c; };\n"
        "struct SB gsb;\n"
        "long run(long x) {\n"
        "  long r = (long)sizeof(struct SB) * 1000 + (long)__builtin_offsetof(struct SB, c) * 100;\n"
        "  gsb.a = 5; gsb.b = 17; gsb.c = 3; r += gsb.a * 10000 + gsb.b * 100 + gsb.c;\n"
        "  return r + x;\n"
        "}\n";
    static const struct
    {
        const char* name;
        const char* option;
        long expected;
    } bitfield_cases[] = {
        { "bit-fields, no option", NULL, 60108 },
        { "bit-fields, -fpack-struct", "-fpack-struct", 56808 },
        { "bit-fields, -fshort-enums", "-fshort-enums", 60108 },
        { "bit-fields, -fshort-wchar", "-fshort-wchar", 60108 },
    };
    ok = ok && tape_test_write(paths->source, bitfields, sizeof(bitfields) - 1);
    for (uint32_t i = 0; ok && i < sizeof(bitfield_cases) / sizeof(bitfield_cases[0]); i += 1)
    {
        char* arguments[8] = { (char*)"buster", (char*)"-c" };
        int count = 2;
        if (bitfield_cases[i].option != NULL)
        {
            arguments[count++] = (char*)bitfield_cases[i].option;
        }
        arguments[count++] = paths->source;
        arguments[count++] = (char*)"-o";
        arguments[count++] = paths->object;
        arguments[count] = NULL;
        (void)unlink(paths->object);
        const int status = tape_test_driver_quiet(arguments, count, tape_log);
        uint64_t size = 0;
        uint8_t* const object = tape_test_read(paths->object, &size);
        const bool by_tape = object != NULL && memmem(object, (size_t)size, "buster tape", 11) != NULL;
        bool logged = false;
        const uint32_t lines = tape_test_log_lines(tape_log, NULL, &logged);
        bool passed = status == 0 && by_tape && lines == 0;
        if (!passed)
        {
            fprintf(stderr, "test-tape: the ABI layout options, %s: status %d, the object %s, %u lines of the tape path's reasons\n", bitfield_cases[i].name, status,
                    object == NULL ? "is missing" : by_tape ? "is the tape path's" : "is another path's", lines);
        }
        passed = passed && tape_test_call(object, size, bitfield_cases[i].name, 5, bitfield_cases[i].expected);
        free(object);
        ok = ok && passed;
    }
    return ok;
}

// -fcf-protection (#4251): the path takes the command. With branch's protection every function begins with endbr64 and
// a switch's table jump is notrack; with either the object's .note.gnu.property has GNU_PROPERTY_X86_FEATURE_1_AND with
// the option's bits (IBT 1, SHSTK 2), and its FDEs' first advance is past endbr64. A call of setjmp's family and an
// indirect goto leave. Each written program runs.
static bool tape_test_cf_protection(TapeTestPaths* paths, const char* tape_log)
{
#define BUSTER_TAPE_TEST_SWITCH                                                                                                  \
    "static int helper(int x) { return x + 1; }\n"                                                                              \
    "int g(int x) { switch (x) { case 0: return 1; case 1: return 5; case 2: return 7; case 3: return 9; case 4: return 11; " \
    "default: return helper(x); } }\n"                                                                                          \
    "long run(long x) { return g((int)x) + g(2); }\n"
    static const struct
    {
        const char* name;
        const char* option;
        const char* source;
        const char* reason;    // NULL: written
        uint8_t bits;          // the note's, 0 for none
    } cases[] = {
        { "-fcf-protection", "-fcf-protection", BUSTER_TAPE_TEST_SWITCH, NULL, 3 },
        { "-fcf-protection=branch", "-fcf-protection=branch", BUSTER_TAPE_TEST_SWITCH, NULL, 1 },
        { "-fcf-protection=return", "-fcf-protection=return", BUSTER_TAPE_TEST_SWITCH, NULL, 2 },
        { "-fcf-protection=none", "-fcf-protection=none", BUSTER_TAPE_TEST_SWITCH, NULL, 0 },
        { "setjmp's call", "-fcf-protection", "typedef long jmp_buf[8];\nint setjmp(jmp_buf);\njmp_buf b;\nint f(void) { return setjmp(b); }\n", "setjmp's family", 0 },
        { "an indirect goto", "-fcf-protection=branch", "long run(long x) { void* t = x ? &&one : &&two; goto *t; one: return 1; two: return 2; }\n", "indirect goto", 0 },
        { "the same under -fcf-protection=return", "-fcf-protection=return", "long run(long x) { void* t = x ? &&one : &&two; goto *t; one: return 7; two: return 2; }\n", NULL, 2 },
    };
#undef BUSTER_TAPE_TEST_SWITCH
    bool ok = true;
    for (uint32_t i = 0; ok && i < sizeof(cases) / sizeof(cases[0]); i += 1)
    {
        char* arguments[] = { (char*)"buster", (char*)"-c", (char*)cases[i].option, paths->source, (char*)"-o", paths->object, NULL };
        (void)unlink(paths->object);
        const int status = tape_test_write(paths->source, cases[i].source, strlen(cases[i].source)) ? tape_test_driver_quiet(arguments, 6, tape_log) : -1;
        uint64_t size = 0;
        uint8_t* const object = tape_test_read(paths->object, &size);
        const bool by_tape = object != NULL && memmem(object, (size_t)size, "buster tape", 11) != NULL;
        bool has_reason = false;
        const uint32_t lines = tape_test_log_lines(tape_log, cases[i].reason, &has_reason);
        bool passed = cases[i].reason == NULL ? status == 0 && by_tape && lines == 0 : !by_tape && lines == 1u && has_reason;
        if (!passed)
        {
            fprintf(stderr, "test-tape: -fcf-protection, %s: status %d, the object %s, %u lines of the tape path's reasons%s\n", cases[i].name, status,
                    object == NULL ? "is missing" : by_tape ? "is the tape path's" : "is another path's", lines, has_reason ? "" : " (not the expected one)");
        }
        if (passed && cases[i].reason == NULL)
        {
            // The note, its bits, and endbr64 at each function's start (`run`'s and `g`'s) and notrack before the table's
            // jump where branch's protection is asked for.
            static const uint8_t note_head[] = { 4, 0, 0, 0, 16, 0, 0, 0, 5, 0, 0, 0, 'G', 'N', 'U', 0, 2, 0, 0, 0xc0, 4, 0, 0, 0 };
            const uint8_t* const note = memmem(object, (size_t)size, note_head, sizeof(note_head));
            const uint8_t bits = note != NULL && (uint64_t)(note - object) + 28u <= size ? note[24] : 0u;
            static const uint8_t endbr64[4] = { 0xf3, 0x0f, 0x1e, 0xfa };
            static const uint8_t notrack[3] = { 0x3e, 0xff, 0xe0 };
            const bool branch = (cases[i].bits & 1u) != 0;
            bool entries = true;
            for (uint32_t f = 0; f < 2; f += 1)
            {
                Elf64_Sym symbol;
                Elf64_Ehdr header;
                memcpy(&header, object, sizeof(header));
                Elf64_Shdr text;
                memset(&text, 0, sizeof(text));
                const bool found = tape_test_function_symbol(object, size, f == 0 ? "run" : "g", &symbol);
                if (found && symbol.st_shndx < header.e_shnum)
                {
                    memcpy(&text, object + header.e_shoff + symbol.st_shndx * sizeof(Elf64_Shdr), sizeof(text));
                }
                const bool has = found && text.sh_offset + symbol.st_value + 4u <= size && memcmp(object + text.sh_offset + symbol.st_value, endbr64, 4) == 0;
                entries = entries && (f == 1 && strstr(cases[i].source, "int g(") == NULL ? true : has == branch);
            }
            const bool tracked = strstr(cases[i].source, "switch") == NULL || (memmem(object, (size_t)size, notrack, sizeof(notrack)) != NULL) == branch;
            passed = (cases[i].bits == 0 ? note == NULL : bits == cases[i].bits) && entries && tracked;
            if (!passed)
            {
                fprintf(stderr, "test-tape: -fcf-protection, %s: the note's bits %u (expected %u), endbr64 %s, notrack %s\n", cases[i].name, bits, cases[i].bits,
                        entries ? "as asked" : "not as asked", tracked ? "as asked" : "not as asked");
            }
            const int64_t expected = strstr(cases[i].source, "goto") != NULL ? 7 : 6 + 7;
            passed = passed && tape_test_call(object, size, cases[i].name, 5, expected);
        }
        free(object);
        ok = ok && passed;
    }
    return ok;
}

// -fpatchable-function-entry=N[,M[,SECTION]] (#4251): the path takes the command. Each function has N bytes of nops at its
// entry, M of them before its symbol (after endbr64 with -fcf-protection=branch), and SECTION (__patchable_function_entries
// by default), allocated, writable and linked to .text, has 8 bytes a function, its patch area's address. Each object runs.
static bool tape_test_patchable(TapeTestPaths* paths, const char* tape_log)
{
    static const char source[] = "static long s(long x) { return x + 1; }\nlong f(long x) { return s(x); }\nlong run(long x) { return f(x) + 1; }\n";
    static const struct
    {
        const char* options[2];
        const char* section;
        uint32_t before;      // M
        uint32_t after;       // N - M
        bool endbr;
    } cases[] = {
        { { "-fpatchable-function-entry=2", NULL }, "__patchable_function_entries", 0, 2, false },
        { { "-fpatchable-function-entry=3,1", NULL }, "__patchable_function_entries", 1, 2, false },
        { { "-fpatchable-function-entry=5,5,entries", NULL }, "entries", 5, 0, false },
        { { "-fpatchable-function-entry=4,2", "-fcf-protection" }, "__patchable_function_entries", 2, 2, true },
    };
    bool ok = tape_test_write(paths->source, source, sizeof(source) - 1);
    for (uint32_t i = 0; ok && i < sizeof(cases) / sizeof(cases[0]); i += 1)
    {
        char* arguments[8] = { (char*)"buster", (char*)"-c" };
        int count = 2;
        for (uint32_t o = 0; o < 2 && cases[i].options[o] != NULL; o += 1)
        {
            arguments[count++] = (char*)cases[i].options[o];
        }
        arguments[count++] = paths->source;
        arguments[count++] = (char*)"-o";
        arguments[count++] = paths->object;
        arguments[count] = NULL;
        (void)unlink(paths->object);
        const int status = tape_test_driver_quiet(arguments, count, tape_log);
        uint64_t size = 0;
        uint8_t* const object = tape_test_read(paths->object, &size);
        const bool by_tape = object != NULL && memmem(object, (size_t)size, "buster tape", 11) != NULL;
        bool logged = false;
        const uint32_t lines = tape_test_log_lines(tape_log, NULL, &logged);
        bool passed = status == 0 && by_tape && lines == 0;
        // The section, by its name: 24 bytes (three functions), WAL, linked to .text; and each function's entry.
        bool section = false;
        bool entries = passed;
        if (passed)
        {
            Elf64_Ehdr header;
            memcpy(&header, object, sizeof(header));
            Elf64_Shdr names;
            memcpy(&names, object + header.e_shoff + header.e_shstrndx * sizeof(Elf64_Shdr), sizeof(names));
            for (uint32_t k = 1; k < header.e_shnum; k += 1)
            {
                Elf64_Shdr h;
                memcpy(&h, object + header.e_shoff + k * sizeof(Elf64_Shdr), sizeof(h));
                Elf64_Shdr linked;
                memcpy(&linked, object + header.e_shoff + (h.sh_link < header.e_shnum ? h.sh_link : 0u) * sizeof(Elf64_Shdr), sizeof(linked));
                const char* const name = (const char*)object + names.sh_offset + h.sh_name;
                section |= strcmp(name, cases[i].section) == 0 && h.sh_size == 24u && h.sh_flags == (SHF_ALLOC | SHF_WRITE | SHF_LINK_ORDER) &&
                           (linked.sh_flags & SHF_EXECINSTR) != 0;
            }
            static const char* const functions[] = { "s", "f", "run" };
            for (uint32_t f = 0; f < 3; f += 1)
            {
                Elf64_Sym symbol;
                Elf64_Shdr text;
                memset(&text, 0, sizeof(text));
                const bool found = tape_test_function_symbol(object, size, functions[f], &symbol) && symbol.st_shndx < header.e_shnum && symbol.st_value >= cases[i].before;
                if (found)
                {
                    memcpy(&text, object + header.e_shoff + symbol.st_shndx * sizeof(Elf64_Shdr), sizeof(text));
                }
                const uint8_t* const code = object + text.sh_offset + symbol.st_value;
                const uint32_t skip = cases[i].endbr ? 4u : 0u;
                // Before the symbol nops (90, or 66 90, or 0f 1f ...), after it (past endbr64) nops, then push rbp.
                entries = entries && found && (cases[i].before == 0 || code[-1] == 0x90 || code[-(int32_t)cases[i].before] == 0x66 || code[-(int32_t)cases[i].before] == 0x0f) &&
                          (!cases[i].endbr || (code[0] == 0xf3 && code[1] == 0x0f && code[2] == 0x1e && code[3] == 0xfa)) &&
                          (cases[i].after == 0 || code[skip] == 0x90 || code[skip] == 0x66 || code[skip] == 0x0f) && code[skip + cases[i].after] == 0x55;
            }
        }
        passed = passed && section && entries;
        if (!passed)
        {
            fprintf(stderr, "test-tape: %s: status %d, the object %s, %u lines of the tape path's reasons, the section %s, the entries %s\n", cases[i].options[0], status,
                    object == NULL ? "is missing" : by_tape ? "is the tape path's" : "is another path's", lines, section ? "as asked" : "not as asked", entries ? "as asked" : "not as asked");
        }
        passed = passed && tape_test_call(object, size, cases[i].options[0], 5, 7);
        free(object);
        ok = ok && passed;
    }
    return ok;
}

// Asm labels (#4712): only a declaration's declarator takes one, once, where it ends and before its attributes, so a
// parameter's, a member's, an enumerator's, one inside parentheses and a second one leave the path; so do a label that
// differs from an earlier declaration's, one after the symbol's first use, and a register variable's that names no
// register clang knows, each clang's error. The forms beside them are the path's, with clang's result.
static bool tape_test_asm_labels(TapeTestPaths* paths, const char* tape_log)
{
    static const struct
    {
        const char* source;
        int64_t result;         // run(5), where the path writes the unit; -1: the unit leaves
    } cases[] = {
        { "void f(int x __asm__(\"a\"));\n", -1 },
        { "void f(int x __asm__(\"a\")) { (void)x; }\n", -1 },
        { "void f(void (*g)(int x __asm__(\"a\")));\n", -1 },
        { "struct S { int m __asm__(\"b\"); };\n", -1 },
        { "enum E { A __asm__(\"x\") };\n", -1 },
        { "int (x __asm__(\"a\"));\n", -1 },
        { "int x __asm__(\"a\") __asm__(\"b\");\n", -1 },
        { "int x __attribute__((unused)) __asm__(\"a\");\n", -1 },
        { "int x __asm__(\"a\"); int x __asm__(\"b\");\n", -1 },
        { "int f(void) __asm__(\"c\"); int f(void) __asm__(\"d\");\n", -1 },
        { "int x __asm__(\"a\"); void f(void) { extern int x __asm__(\"b\"); }\n", -1 },
        { "int x; int f(void) { return x; } extern int x __asm__(\"b\");\n", -1 },
        { "int f(void); int g(void) { return f(); } int f(void) __asm__(\"c\");\n", -1 },
        { "void f(void) { register int x __asm__(\"nosuch\") = 0; (void)x; }\n", -1 },
        { "void f(void) { register long x __asm__(\"xyz\"); (void)x; }\n", -1 },
        { "static long add(long) __asm__(\"add_impl\"); static long add(long x) { return x + 1; } long run(long x) { return add(x); }\n", 6 },
        { "long value __asm__(\"value_label\") = 3; long run(long x) { return x + value; }\n", 8 },
        { "static long v __asm__(\"same\"); static long v __asm__(\"same\"); long run(long x) { v = x; return v + 1; }\n", 6 },
        { "static long w; static long w __asm__(\"later\"); long run(long x) { w = x; return w + 2; }\n", 7 },
        { "long run(long x) { register long r __asm__(\"r10\") = x; __asm__(\"\" : \"+r\"(r)); return r + 2; }\n", 7 },
    };
    bool ok = true;
    for (uint32_t i = 0; ok && i < sizeof(cases) / sizeof(cases[0]); i += 1)
    {
        char* arguments[8] = { (char*)"buster", (char*)"-c", paths->source, (char*)"-o", paths->object, NULL };
        (void)unlink(paths->object);
        const int status = tape_test_write(paths->source, cases[i].source, strlen(cases[i].source)) ? tape_test_driver_quiet(arguments, 5, tape_log) : -1;
        uint64_t size = 0;
        uint8_t* const object = tape_test_read(paths->object, &size);
        const bool by_tape = object != NULL && memmem(object, (size_t)size, "buster tape", 11) != NULL;
        bool has_reason = false;
        const uint32_t lines = tape_test_log_lines(tape_log, NULL, &has_reason);
        bool passed = cases[i].result < 0 ? !by_tape && lines == 1u : status == 0 && by_tape && lines == 0;
        if (!passed)
        {
            fprintf(stderr, "test-tape: asm labels, %s: status %d, the object %s, %u lines of the tape path's reasons\n", cases[i].source, status,
                    object == NULL ? "is missing" : by_tape ? "is the tape path's" : "is another path's", lines);
        }
        if (passed && cases[i].result >= 0)
        {
            passed = tape_test_call(object, size, cases[i].source, 5, cases[i].result);
        }
        free(object);
        ok = ok && passed;
    }
    return ok;
}

// -fstack-protector, -strong and -all (#4251): the path takes the commands and guards the functions clang guards here
// (the path keeps its frame in declaration order, so the overrun's own pointers are declared after the array, below it):
// -fstack-protector's a function with a byte array of 8 or more (`bytes`, `many`), -strong's also one with any array
// (`small`) or a local whose address is taken (`addressed`), -all's every one. A guarded function stores the canary
// (mov r11, fs:[0x28]) and checks it at each of its returns; the program runs (the loader's __stack_chk_fail is a ud2
// no run reaches). With --cross-check, a program linked by clang whose `bytes` overruns its array aborts, as glibc's
// __stack_chk_fail does.
static bool tape_test_linked_command(const char* name, char* const* arguments);

static bool tape_test_stack_protector(TapeTestPaths* paths, const char* tape_log, bool cross_check)
{
    static const char source[] =
        "static long plain(long x) { return x + 1; }\n"
        "static long addressed(long x) { long y = x; long* p = &y; return *p + 1; }\n"
        "static long small(long x) { int a[2] = { (int)x, 1 }; return a[0] + a[1]; }\n"
        "long bytes(long n) { char buf[16]; char* p = buf; char* end = buf + n; while (p < end) { *p = 'x'; p += 1; } return buf[0] == 'x' ? n : 0; }\n"
        "static long many(long x) { if (x > 30) return 1; if (x > 20) return 2; char b[8]; b[0] = (char)x; return b[0]; }\n"
        "static long sized(long x) { char s[] = \"abcdefghij\"; s[0] = (char)x; return s[0]; }\n"
        "static long tiny(long x) { char s[] = \"ab\"; s[0] = (char)x; return s[0]; }\n"
        "static long vla(long x) { char s[x]; s[0] = (char)x; return s[0]; }\n"
        "long run(long x) { return plain(x) + addressed(x) + small(x) + bytes(x) + many(x) + sized(x) + tiny(x) + vla(x); }\n";
    static const char* const functions[] = { "plain", "addressed", "small", "bytes", "many", "sized", "tiny", "vla", "run" };
    static const struct
    {
        const char* option;
        const char* guarded;   // a letter a function, functions[]'s order: g guarded, - not
    } cases[] = {
        { "-fstack-protector", "---ggg-g-" },
        { "-fstack-protector-strong", "-ggggggg-" },
        { "-fstack-protector-all", "ggggggggg" },
        { "-fno-stack-protector", "---------" },
        { "-fstack-protector-all -fno-stack-protector", "---------" },
    };
    static const uint8_t load_canary[9] = { 0x64, 0x4c, 0x8b, 0x1c, 0x25, 0x28, 0, 0, 0 };
    bool ok = tape_test_write(paths->source, source, sizeof(source) - 1);
    for (uint32_t i = 0; ok && i < sizeof(cases) / sizeof(cases[0]); i += 1)
    {
        char options[64];
        snprintf(options, sizeof(options), "%s", cases[i].option);
        char* arguments[8] = { (char*)"buster", (char*)"-c" };
        int count = 2;
        for (char* word = strtok(options, " "); word != NULL && count < 4; word = strtok(NULL, " "))
        {
            arguments[count++] = word;
        }
        arguments[count++] = paths->source;
        arguments[count++] = (char*)"-o";
        arguments[count++] = paths->object;
        arguments[count] = NULL;
        (void)unlink(paths->object);
        const int status = tape_test_driver_quiet(arguments, count, tape_log);
        uint64_t size = 0;
        uint8_t* const object = tape_test_read(paths->object, &size);
        const bool by_tape = object != NULL && memmem(object, (size_t)size, "buster tape", 11) != NULL;
        bool logged = false;
        const uint32_t lines = tape_test_log_lines(tape_log, NULL, &logged);
        bool passed = status == 0 && by_tape && lines == 0;
        char seen[sizeof(functions) / sizeof(functions[0]) + 1];
        memset(seen, 0, sizeof(seen));
        for (uint32_t f = 0; passed && f < sizeof(functions) / sizeof(functions[0]); f += 1)
        {
            Elf64_Sym symbol;
            Elf64_Ehdr header;
            Elf64_Shdr text;
            memset(&text, 0, sizeof(text));
            memcpy(&header, object, sizeof(header));
            const bool found = tape_test_function_symbol(object, size, functions[f], &symbol) && symbol.st_shndx < header.e_shnum;
            if (found)
            {
                memcpy(&text, object + header.e_shoff + symbol.st_shndx * sizeof(Elf64_Shdr), sizeof(text));
            }
            const bool readable = found && text.sh_offset + symbol.st_value + symbol.st_size <= size;
            seen[f] = !readable ? '?' : memmem(object + text.sh_offset + symbol.st_value, (size_t)symbol.st_size, load_canary, sizeof(load_canary)) != NULL ? 'g' : '-';
        }
        passed = passed && strcmp(seen, cases[i].guarded) == 0;
        if (!passed)
        {
            fprintf(stderr, "test-tape: %s: status %d, the object %s, %u lines of the tape path's reasons, guarded %s (expected %s)\n", cases[i].option, status,
                    object == NULL ? "is missing" : by_tape ? "is the tape path's" : "is another path's", lines, seen, cases[i].guarded);
        }
        // run(5): 6 + 6 + 6 + 5 + 5 + 5 + 5 + 5 (an array without a size has its initializer's: sized's 11 bytes are
        // -fstack-protector's, tiny's 3 -strong's; vla's room, of a size known when it runs, every level's).
        passed = passed && tape_test_call(object, size, cases[i].option, 5, 43);
        free(object);
        ok = ok && passed;
    }
    if (ok && cross_check)
    {
        // A program of the strong object and a main that overruns `bytes`'s array by its argument's count, linked by
        // clang: 8 runs, 64 is past the canary.
        char main_source[sizeof(paths->source) + 16];
        char main_object[sizeof(paths->object) + 16];
        char executable[sizeof(paths->object) + 16];
        snprintf(main_source, sizeof(main_source), "%s.main.c", paths->source);
        snprintf(main_object, sizeof(main_object), "%s.main.o", paths->object);
        snprintf(executable, sizeof(executable), "%s.guarded", paths->object);
        static const char main_text[] = "#include <stdlib.h>\nlong bytes(long n);\nint main(int argc, char** argv) { return bytes(atol(argv[1])) == 8 ? 0 : 1; }\n";
        char* strong[] = { (char*)"buster", (char*)"-c", (char*)"-fstack-protector-strong", paths->source, (char*)"-o", paths->object, NULL };
        char* compile_main[] = { (char*)"clang", (char*)"-c", main_source, (char*)"-o", main_object, NULL };
        char* link[] = { (char*)"clang", paths->object, main_object, (char*)"-o", executable, NULL };
        bool linked = tape_test_write(main_source, main_text, sizeof(main_text) - 1) && tape_test_driver_quiet(strong, 6, tape_log) == 0;
        bool logged = false;
        linked = linked && tape_test_log_lines(tape_log, NULL, &logged) == 0;
        linked = linked && tape_test_linked_command("stack protector", compile_main) && tape_test_linked_command("stack protector", link);
        int statuses[2] = { -1, -1 };
        for (uint32_t r = 0; linked && r < 2; r += 1)
        {
            char* run[] = { executable, (char*)(r == 0 ? "8" : "64"), NULL };
            pid_t child = 0;
            fflush(NULL);
            posix_spawn_file_actions_t actions;
            posix_spawn_file_actions_init(&actions);
            posix_spawn_file_actions_addopen(&actions, 2, "/dev/null", O_WRONLY, 0);
            if (posix_spawn(&child, executable, &actions, NULL, run, environ) == 0)
            {
                while (waitpid(child, &statuses[r], 0) < 0 && errno == EINTR)
                {
                }
            }
            posix_spawn_file_actions_destroy(&actions);
        }
        const bool aborted = WIFEXITED(statuses[0]) && WEXITSTATUS(statuses[0]) == 0 && WIFSIGNALED(statuses[1]) && WTERMSIG(statuses[1]) == SIGABRT;
        if (!aborted)
        {
            fprintf(stderr, "test-tape: -fstack-protector-strong's program linked by clang: %s, statuses %d and %d (expected 0, then SIGABRT)\n", linked ? "linked" : "not linked",
                    statuses[0], statuses[1]);
        }
        ok = aborted;
        (void)unlink(main_source);
        (void)unlink(main_object);
        (void)unlink(executable);
    }
    return ok;
}

// -fstack-clash-protection (#4251): the path takes the command, and a function whose frame is a page or more grows it a
// page at a time, writing each (mov qword [rsp], 0), as the full pipeline's probe does; a smaller frame is the
// prologue's sub alone. Each object runs, its frames of 20,000 and 200,000 bytes written through.
static bool tape_test_stack_clash(TapeTestPaths* paths, const char* tape_log)
{
    static const char source[] =
        "static long small(long i) { char b[4000]; b[i] = 1; return b[i]; }\n"
        "static long big(long i) { char b[20000]; for (int k = 0; k < 20000; k += 1) b[k] = (char)k; return b[i]; }\n"
        "static long huge(long i) { char b[200000]; b[i] = 3; return b[i] + big(i); }\n"
        "long run(long x) { return small(x) + huge(x); }\n";
    static const char* const functions[] = { "small", "big", "huge", "run" };
    static const struct
    {
        const char* option;
        const char* probed;    // a letter a function, functions[]'s order: p probed, - not
    } cases[] = {
        { "-fstack-clash-protection", "-pp-" },
        { "-fno-stack-clash-protection", "----" },
    };
    static const uint8_t write_page[8] = { 0x48, 0xc7, 0x04, 0x24, 0, 0, 0, 0 };
    bool ok = tape_test_write(paths->source, source, sizeof(source) - 1);
    for (uint32_t i = 0; ok && i < sizeof(cases) / sizeof(cases[0]); i += 1)
    {
        char* arguments[] = { (char*)"buster", (char*)"-c", (char*)cases[i].option, paths->source, (char*)"-o", paths->object, NULL };
        (void)unlink(paths->object);
        const int status = tape_test_driver_quiet(arguments, 6, tape_log);
        uint64_t size = 0;
        uint8_t* const object = tape_test_read(paths->object, &size);
        const bool by_tape = object != NULL && memmem(object, (size_t)size, "buster tape", 11) != NULL;
        bool logged = false;
        const uint32_t lines = tape_test_log_lines(tape_log, NULL, &logged);
        bool passed = status == 0 && by_tape && lines == 0;
        char seen[sizeof(functions) / sizeof(functions[0]) + 1];
        memset(seen, 0, sizeof(seen));
        for (uint32_t f = 0; passed && f < sizeof(functions) / sizeof(functions[0]); f += 1)
        {
            Elf64_Sym symbol;
            Elf64_Ehdr header;
            Elf64_Shdr text;
            memset(&text, 0, sizeof(text));
            memcpy(&header, object, sizeof(header));
            const bool found = tape_test_function_symbol(object, size, functions[f], &symbol) && symbol.st_shndx < header.e_shnum;
            if (found)
            {
                memcpy(&text, object + header.e_shoff + symbol.st_shndx * sizeof(Elf64_Shdr), sizeof(text));
            }
            const bool readable = found && text.sh_offset + symbol.st_value + symbol.st_size <= size;
            seen[f] = !readable ? '?' : memmem(object + text.sh_offset + symbol.st_value, (size_t)symbol.st_size, write_page, sizeof(write_page)) != NULL ? 'p' : '-';
        }
        passed = passed && strcmp(seen, cases[i].probed) == 0;
        if (!passed)
        {
            fprintf(stderr, "test-tape: %s: status %d, the object %s, %u lines of the tape path's reasons, probed %s (expected %s)\n", cases[i].option, status,
                    object == NULL ? "is missing" : by_tape ? "is the tape path's" : "is another path's", lines, seen, cases[i].probed);
        }
        // run(5): 1 + 3 + 5.
        passed = passed && tape_test_call(object, size, cases[i].option, 5, 9);
        free(object);
        ok = ok && passed;
    }
    // A variable length array's room, which clang probes a page at a time and the path's sub rsp doesn't: the unit
    // leaves under the option, its object the full pipeline's.
    static const char vla_source[] = "long run(long n) { char b[n]; b[0] = (char)n; return b[0]; }\n";
    if (ok && tape_test_write(paths->source, vla_source, sizeof(vla_source) - 1))
    {
        char* arguments[] = { (char*)"buster", (char*)"-c", (char*)"-fstack-clash-protection", paths->source, (char*)"-o", paths->object, NULL };
        (void)unlink(paths->object);
        const int status = tape_test_driver_quiet(arguments, 6, tape_log);
        uint64_t size = 0;
        uint8_t* const object = tape_test_read(paths->object, &size);
        const bool by_tape = object != NULL && memmem(object, (size_t)size, "buster tape", 11) != NULL;
        bool named = false;
        (void)tape_test_log_lines(tape_log, "a variable length array under -fstack-clash-protection", &named);
        const bool passed = status == 0 && object != NULL && !by_tape && named;
        if (!passed)
        {
            fprintf(stderr, "test-tape: -fstack-clash-protection with a variable length array: status %d, the object %s, %s\n", status,
                    object == NULL ? "is missing" : by_tape ? "is the tape path's" : "is another path's", named ? "its reason logged" : "no reason logged");
        }
        free(object);
        ok = passed;
    }
    return ok;
}

// Keywords (#4716): each of clang's C keywords the path doesn't take (TAPE_KW_RESERVED) and __builtin_bit_cast
// (TAPE_KW_BIT_CAST), as an object's name under -std=c23, where every one of them is a keyword, leaves the path; so do
// C23's in the other places a name goes, a type keyword taken for a parameter's name, `__extension__` after a specifier
// and a thread-local declaration that declares nothing. C23's names are identifiers before C23, `__complex` is
// `_Complex` and __builtin_bit_cast's call runs, each written by the path with clang's result.
static bool tape_test_keywords(TapeTestPaths* paths, const char* tape_log)
{
    static const struct
    {
        const char* option;
        const char* source;
        int64_t result;         // run(5), where the path writes the unit; -1: the unit leaves
    } cases[] = {
        { "-std=c23", "int true;\n", -1 },
        { "-std=c23", "int false = 0;\n", -1 },
        { "-std=c23", "int f(int nullptr);\n", -1 },
        { "-std=c23", "int f(int nullptr) { return 0; }\n", -1 },
        { "-std=c23", "struct S { int nullptr; };\n", -1 },
        { "-std=c23", "enum E { constexpr };\n", -1 },
        { "-std=c23", "struct true { int a; };\n", -1 },
        { "-std=c23", "int nullptr(void);\n", -1 },
        { "-std=c23", "typedef int true;\n", -1 },
        { "-std=c23", "void g(void) { int true = 0; (void)true; }\n", -1 },
        { "-std=c23", "void g(void) { nullptr: ; }\n", -1 },
        { "-std=c23", "int typeof_unqual;\n", -1 },
        { "-std=c23", "typedef int thread_local;\n", -1 },
        { "-std=c23", "int thread_local;\n", -1 },
        { "-std=gnu23", "int constexpr = 1;\n", -1 },
        { "-std=gnu17", "int f(int _Float16);\n", -1 },
        { "-std=gnu17", "int f(int __bf16);\n", -1 },
        { "-std=gnu17", "_Float16 long x;\n", -1 },
        { "-std=gnu17", "int g(int __extension__);\n", -1 },
        { "-std=gnu17", "const __extension__ int x;\n", -1 },
        { "-std=gnu17", "int _Thread_local;\n", -1 },
        { "-std=gnu17", "int __thread;\n", -1 },
        { "-std=gnu17", "struct S { int __builtin_bit_cast; };\n", -1 },
        { "-std=gnu17", "void g(void) { __real__: ; }\n", -1 },
        { "-std=gnu17", "static long true = 2;\nlong run(long nullptr) { return nullptr + true; }\n", 7 },
        { "-std=gnu17", "long run(long x) { return x + (long)sizeof(__complex double); }\n", 21 },
        { "-std=gnu17", "long run(long x) { double d = (double)x; return __builtin_bit_cast(long, d) == 0x4014000000000000 ? x + 1 : 0; }\n", 6 },
        { "-std=gnu17", "__extension__ long run(long x) { __extension__ long y = x; return y + 1; }\n", 6 },
    };
    const uint32_t listed = (uint32_t)(sizeof(cases) / sizeof(cases[0]));
    bool ok = true;
    uint32_t spellings = 0;
    for (uint32_t i = 0; ok && i < listed + BUSTER_TAPE_KEYWORD_SPELLINGS; i += 1)
    {
        // Past the list, each spelling of the table's that the path doesn't take as clang does, as an object's name.
        const TapeKeyword* const keyword = i >= listed ? tape_keywords + (i - listed) : NULL;
        const bool spelled = keyword != NULL && (keyword->kind == TAPE_KW_RESERVED || keyword->kind == TAPE_KW_BIT_CAST);
        char text[96];
        const char* const option = keyword != NULL ? "-std=c23" : cases[i].option;
        const char* source = keyword != NULL ? text : cases[i].source;
        const int64_t result = keyword != NULL ? -1 : cases[i].result;
        if (keyword != NULL)
        {
            (void)snprintf(text, sizeof(text), "int %s;\n", keyword->text);
        }
        if (keyword == NULL || spelled)
        {
            spellings += (uint32_t)spelled;
            char* arguments[8] = { (char*)"buster", (char*)"-c", (char*)option, paths->source, (char*)"-o", paths->object, NULL };
            (void)unlink(paths->object);
            const int status = tape_test_write(paths->source, source, strlen(source)) ? tape_test_driver_quiet(arguments, 6, tape_log) : -1;
            uint64_t size = 0;
            uint8_t* const object = tape_test_read(paths->object, &size);
            const bool by_tape = object != NULL && memmem(object, (size_t)size, "buster tape", 11) != NULL;
            bool has_reason = false;
            const uint32_t lines = tape_test_log_lines(tape_log, NULL, &has_reason);
            bool passed = result < 0 ? !by_tape && lines == 1u : status == 0 && by_tape && lines == 0;
            if (!passed)
            {
                fprintf(stderr, "test-tape: keywords, %s %s: status %d, the object %s, %u lines of the tape path's reasons\n", option, source, status,
                        object == NULL ? "is missing" : by_tape ? "is the tape path's" : "is another path's", lines);
            }
            if (passed && result >= 0)
            {
                passed = tape_test_call(object, size, source, 5, result);
            }
            free(object);
            ok = ok && passed;
        }
    }
    if (ok && spellings < 50u)
    {
        fprintf(stderr, "test-tape: keywords: the table has %u spellings the path doesn't take\n", spellings);
        ok = false;
    }
    return ok;
}

// A standard before C99 and GNU's inline semantics (#4251): the path takes the commands. Under -std=c89 `restrict` and
// `inline` are identifiers and a unit with `//*` leaves (before a file's first line comment, C89's `4 //* */ 2` is 2); under
// -std=gnu89 `inline` is a keyword and `restrict` still an identifier. Under GNU's inline semantics (-std=gnu89,
// -fgnu89-inline) a plain inline definition is external and an extern inline one isn't emitted, C99's the other way
// round; a later declaration of an extern inline definition's name leaves. Each unit's symbols are read as clang
// makes them, and each written one runs.
static bool tape_test_old_standards(TapeTestPaths* paths, const char* tape_log)
{
#define BUSTER_TAPE_TEST_INLINE "inline long plain(long x) { return x + 1; }\nextern inline long outer(long x) { return x + 100; }\nlong run(long x) { return plain(x) + 20; }\n"
    static const struct
    {
        const char* name;
        const char* options[2];
        const char* source;
        const char* reason;     // NULL: written
        int64_t result;         // run(5)
        int8_t plain_defined;   // whether `plain` and `outer` are global definitions (-1: not looked at)
        int8_t outer_defined;
    } cases[] = {
        { "C89's identifiers", { "-std=c89", NULL }, "static long restrict = 2;\nlong run(long inline) { return inline + restrict; }\n", NULL, 7, -1, -1 },
        { "C89's division where C99 has a comment", { "-std=c89", NULL }, "static long a = 4 //* */ 2\n;\nlong run(long x) { return x + a; }\n", "no line comment", 0, -1, -1 },
        { "C94's line comment, as clang compiles it", { "-std=iso9899:199409", NULL }, "long run(long x) { return x; } // done\n", NULL, 5, -1, -1 },
        { "GNU89's comment", { "-std=gnu89", NULL }, "static long a = 4 //* */ 2\n;\nlong run(long x) { return x + a; }\n", NULL, 9, -1, -1 },
        { "GNU89's restrict, an identifier", { "-std=gnu89", NULL }, "static long restrict = 2;\nlong run(long x) { return x + restrict; }\n", NULL, 7, -1, -1 },
        { "GNU89's inline definitions", { "-std=gnu89", NULL }, BUSTER_TAPE_TEST_INLINE, NULL, 26, 1, 0 },
        { "-fgnu89-inline's", { "-fgnu89-inline", NULL }, BUSTER_TAPE_TEST_INLINE, NULL, 26, 1, 0 },
        { "C99's", { "-std=c99", NULL }, "inline long plain(long x) { return x + 1; }\nextern inline long outer(long x) { return x + 100; }\nlong run(long x) { return outer(x) + 1; }\n", NULL, 106, 0, 1 },
        { "-fgnu89-inline -fno-gnu89-inline", { "-fgnu89-inline", "-fno-gnu89-inline" }, "inline long plain(long x) { return x + 1; }\nextern inline long outer(long x) { return x + 100; }\nlong run(long x) { return outer(x) + 1; }\n", NULL, 106, 0, 1 },
        { "an extern inline definition declared again", { "-std=gnu89", NULL }, "extern inline long outer(long x) { return x + 100; }\nlong outer(long x);\nlong run(long x) { return x; }\n", "makes an earlier inline definition external", 0, -1, -1 },
    };
#undef BUSTER_TAPE_TEST_INLINE
    bool ok = true;
    for (uint32_t i = 0; ok && i < sizeof(cases) / sizeof(cases[0]); i += 1)
    {
        char* arguments[8] = { (char*)"buster", (char*)"-c" };
        int count = 2;
        for (uint32_t o = 0; o < 2 && cases[i].options[o] != NULL; o += 1)
        {
            arguments[count++] = (char*)cases[i].options[o];
        }
        arguments[count++] = paths->source;
        arguments[count++] = (char*)"-o";
        arguments[count++] = paths->object;
        arguments[count] = NULL;
        (void)unlink(paths->object);
        const int status = tape_test_write(paths->source, cases[i].source, strlen(cases[i].source)) ? tape_test_driver_quiet(arguments, count, tape_log) : -1;
        uint64_t size = 0;
        uint8_t* const object = tape_test_read(paths->object, &size);
        const bool by_tape = object != NULL && memmem(object, (size_t)size, "buster tape", 11) != NULL;
        bool has_reason = false;
        const uint32_t lines = tape_test_log_lines(tape_log, cases[i].reason, &has_reason);
        bool passed = cases[i].reason == NULL ? status == 0 && by_tape && lines == 0 : !by_tape && lines == 1u && has_reason;
        if (!passed)
        {
            fprintf(stderr, "test-tape: old standards, %s: status %d, the object %s, %u lines of the tape path's reasons%s\n", cases[i].name, status,
                    object == NULL ? "is missing" : by_tape ? "is the tape path's" : "is another path's", lines, has_reason ? "" : " (not the expected one)");
        }
        for (uint32_t k = 0; passed && k < 2; k += 1)
        {
            const int8_t expected = k == 0 ? cases[i].plain_defined : cases[i].outer_defined;
            Elf64_Sym symbol;
            memset(&symbol, 0, sizeof(symbol));
            bool global_definition = false;
            // (The path keeps a local symbol of an inline definition's body: the global one is looked for.)
            const char* const name = k == 0 ? "plain" : "outer";
            if (tape_test_typed_symbol(object, size, name, STT_FUNC, &symbol))
            {
                global_definition = ELF64_ST_BIND(symbol.st_info) == STB_GLOBAL && symbol.st_shndx != SHN_UNDEF;
            }
            passed = expected < 0 || global_definition == (expected == 1);
            if (!passed)
            {
                fprintf(stderr, "test-tape: old standards, %s: %s is %s\n", cases[i].name, name, global_definition ? "a global definition" : "not a global definition");
            }
        }
        if (passed && cases[i].reason == NULL)
        {
            passed = tape_test_call(object, size, cases[i].name, 5, cases[i].result);
        }
        free(object);
        ok = ok && passed;
    }
    return ok;
}

// A lane's preamble snapshot (#4642): a header whose __builtin_memset makes memset's symbol, then each unit's own
// declaration of memset, which leaves the path alone (two symbols would spell one name). Three units on one lane, in
// both orders, must write each unit's own object: a unit restored from the snapshot leaves as it does alone.
static int tape_test_in_directory(const char* directory, char* const* arguments, int count, const char* tape_log)
{
    int status = -1;
    fflush(NULL);
    const pid_t child = fork();
    if (child == 0)
    {
        const int quiet = open("/dev/null", O_WRONLY);
        const bool ready = quiet >= 0 && dup2(quiet, 2) == 2 && chdir(directory) == 0 && setenv("BUSTER_TEST_TAPE_BAILS", tape_log, 1) == 0 &&
                           unsetenv("BUSTER_NO_TAPE") == 0 && unsetenv("SOURCE_DATE_EPOCH") == 0;
        const int code = ready ? main_source_command_pooled(count, (char**)arguments) : 127;
        fflush(NULL);
        _exit(code & 0xff);
    }
    int waited = 0;
    if (child > 0 && waitpid(child, &waited, 0) == child && WIFEXITED(waited))
    {
        status = WEXITSTATUS(waited);
    }
    return status;
}

static bool tape_test_lane_library_builtins(const char* tape_log)
{
    char directory[] = "/tmp/buster-tape-lane-XXXXXX";
    bool ok = mkdtemp(directory) != NULL;
    static const char header[] = "static inline void zero4(char* p)\n{\n    __builtin_memset(p, 0, 4);\n}\n";
    static const char* const names[] = { "a", "b", "c" };
    char path[160];
    if (ok)
    {
        snprintf(path, sizeof(path), "%s/h.h", directory);
        ok = tape_test_write(path, header, sizeof(header) - 1u);
    }
    uint8_t* alone[3] = { NULL, NULL, NULL };
    uint64_t alone_size[3] = { 0, 0, 0 };
    for (uint32_t i = 0; ok && i < 3; i += 1)
    {
        char text[256];
        const int length = snprintf(text, sizeof(text),
                                    "#include \"h.h\"\nvoid* memset(void* d, int c, unsigned long n);\nint f%s(void)\n{\n    char b[4] = { 1, 2, 3, 4 };\n    zero4(b);\n    return b[0] + b[3];\n}\n",
                                    names[i]);
        snprintf(path, sizeof(path), "%s/%s.c", directory, names[i]);
        ok = length > 0 && tape_test_write(path, text, (uint64_t)length);
        char source[16];
        char object[16];
        snprintf(source, sizeof(source), "%s.c", names[i]);
        snprintf(object, sizeof(object), "%s-alone.o", names[i]);
        char* arguments[] = { (char*)"buster", (char*)"-c", source, (char*)"-o", object, NULL };
        (void)unlink(tape_log);
        const int status = ok ? tape_test_in_directory(directory, arguments, 5, tape_log) : -1;
        snprintf(path, sizeof(path), "%s/%s", directory, object);
        alone[i] = tape_test_read(path, &alone_size[i]);
        bool has_reason = false;
        const uint32_t lines = tape_test_log_lines(tape_log, "a library function declared after its builtin's call", &has_reason);
        const bool left = alone[i] != NULL && memmem(alone[i], (size_t)alone_size[i], "buster tape", 11) == NULL;
        if (status != 0 || !left || lines != 1u || !has_reason)
        {
            fprintf(stderr, "test-tape: a lane's library builtins, %s alone: status %d, %u lines of the path's reasons, the object %s\n", source, status, lines,
                    alone[i] == NULL ? "is missing" : left ? "is the full pipeline's" : "is the tape path's");
            ok = false;
        }
        (void)unlink(path);
    }
    for (uint32_t order = 0; ok && order < 2; order += 1)
    {
        char* arguments[10] = { (char*)"buster", (char*)"-c", (char*)"--lanes", (char*)"1" };
        int count = 4;
        for (uint32_t i = 0; i < 3; i += 1)
        {
            static const char* const sources[] = { "a.c", "b.c", "c.c" };
            arguments[count++] = (char*)sources[order == 0 ? i : 2u - i];
        }
        arguments[count] = NULL;
        (void)unlink(tape_log);
        const int status = tape_test_in_directory(directory, arguments, count, tape_log);
        bool has_reason = false;
        const uint32_t lines = tape_test_log_lines(tape_log, "a library function declared after its builtin's call", &has_reason);
        bool same = status == 0 && lines == 3u;
        for (uint32_t i = 0; i < 3; i += 1)
        {
            snprintf(path, sizeof(path), "%s/%s.o", directory, names[i]);
            uint64_t size = 0;
            uint8_t* const object = tape_test_read(path, &size);
            same = same && object != NULL && size == alone_size[i] && memcmp(object, alone[i], (size_t)size) == 0;
            free(object);
            (void)unlink(path);
        }
        if (!same)
        {
            fprintf(stderr, "test-tape: a lane's library builtins, order %u: status %d, %u lines of the path's reasons (expected 3), the objects %s each unit's alone\n", order,
                    status, lines, same ? "are" : "aren't");
        }
        ok = same;
    }
    for (uint32_t i = 0; i < 3; i += 1)
    {
        free(alone[i]);
        snprintf(path, sizeof(path), "%s/%s.c", directory, names[i]);
        (void)unlink(path);
    }
    snprintf(path, sizeof(path), "%s/h.h", directory);
    (void)unlink(path);
    (void)rmdir(directory);
    (void)unlink(tape_log);
    return ok;
}

// -H (#4251): the path takes the command and prints the full pipeline's lines once the unit is its own: a file each
// #include of the main file's entered, as many dots as its depth, a space and its path as opened (`./sub/../b.h`); not
// a file a guard or #pragma once kept out, nor one -include named or a file it included. Each command's standard error is
// --no-tape's, byte for byte, and the text below.
static bool tape_test_show_includes(const char* tape_log)
{
    char directory[] = "/tmp/buster-tape-shown-XXXXXX";
    bool ok = mkdtemp(directory) != NULL;
    static const struct
    {
        const char* name;
        const char* text;
    } files[] = {
        { "main.c", "#include \"once.h\"\n#include \"guarded.h\"\n#include \"once.h\"\n#include \"sub/nested.h\"\nlong run(long x) { return x + ONCE + GUARDED + NESTED; }\n" },
        { "once.h", "#pragma once\n#include \"guarded.h\"\n#define ONCE 1\n" },
        { "guarded.h", "#ifndef GUARDED\n#define GUARDED 2\n#endif\n" },
        { "sub/nested.h", "#include \"../guarded.h\"\n#include \"inner.h\"\n#define NESTED 4\n" },
        { "sub/inner.h", "#define INNER 8\n" },
        { "forced.h", "#include \"sub/inner.h\"\n" },
    };
    char path[160];
    if (ok)
    {
        snprintf(path, sizeof(path), "%s/sub", directory);
        ok = mkdir(path, 0700) == 0;
    }
    for (uint32_t i = 0; ok && i < sizeof(files) / sizeof(files[0]); i += 1)
    {
        snprintf(path, sizeof(path), "%s/%s", directory, files[i].name);
        ok = tape_test_write(path, files[i].text, strlen(files[i].text));
    }
    static const char expected[] = ". ./once.h\n.. ./guarded.h\n. ./sub/nested.h\n.. ./sub/inner.h\n";
    for (uint32_t forced = 0; ok && forced < 2; forced += 1)
    {
        uint8_t* said[2] = { NULL, NULL };
        uint64_t size[2] = { 0, 0 };
        bool by_tape = false;
        uint32_t lines = 0;
        for (uint32_t side = 0; ok && side < 2; side += 1)
        {
            char* arguments[10] = { (char*)"buster", (char*)"-c", (char*)"-H" };
            int count = 3;
            if (side == 1)
            {
                arguments[count++] = (char*)"--no-tape";
            }
            if (forced != 0)
            {
                arguments[count++] = (char*)"-include";
                arguments[count++] = (char*)"forced.h";
            }
            arguments[count++] = (char*)"main.c";
            arguments[count++] = (char*)"-o";
            arguments[count++] = (char*)"main.o";
            arguments[count] = NULL;
            char errors[160];
            char object[160];
            snprintf(errors, sizeof(errors), "%s/errors-%u", directory, side);
            snprintf(object, sizeof(object), "%s/main.o", directory);
            (void)unlink(object);
            int status = -1;
            fflush(NULL);
            const pid_t child = fork();
            if (child == 0)
            {
                const int stream = open(errors, O_WRONLY | O_CREAT | O_TRUNC, 0644);
                const bool ready = stream >= 0 && dup2(stream, 2) == 2 && chdir(directory) == 0 && setenv("BUSTER_TEST_TAPE_BAILS", tape_log, 1) == 0 &&
                                   unsetenv("BUSTER_NO_TAPE") == 0 && unsetenv("SOURCE_DATE_EPOCH") == 0;
                const int code = ready ? main_source_command_pooled(count, arguments) : 127;
                fflush(NULL);
                _exit(code & 0xff);
            }
            int waited = 0;
            if (child > 0 && waitpid(child, &waited, 0) == child && WIFEXITED(waited))
            {
                status = WEXITSTATUS(waited);
            }
            said[side] = tape_test_read(errors, &size[side]);
            uint64_t object_size = 0;
            uint8_t* const bytes = tape_test_read(object, &object_size);
            if (side == 0)
            {
                by_tape = bytes != NULL && memmem(bytes, (size_t)object_size, "buster tape", 11) != NULL;
                bool logged = false;
                lines = tape_test_log_lines(tape_log, NULL, &logged);
            }
            ok = status == 0 && said[side] != NULL;
            free(bytes);
            (void)unlink(errors);
        }
        const bool same = ok && size[0] == size[1] && memcmp(said[0], said[1], (size_t)size[0]) == 0 && size[0] == sizeof(expected) - 1 &&
                          memcmp(said[0], expected, sizeof(expected) - 1) == 0;
        if (!ok || !same || !by_tape || lines != 0)
        {
            fprintf(stderr, "test-tape: -H%s: the object %s, %u lines of the tape path's reasons, its lines \"%.*s\" against --no-tape's \"%.*s\"\n", forced != 0 ? " -include forced.h" : "",
                    by_tape ? "is the tape path's" : "is another path's", lines, (int)size[0], said[0] != NULL ? (const char*)said[0] : "", (int)size[1],
                    said[1] != NULL ? (const char*)said[1] : "");
            ok = false;
        }
        free(said[0]);
        free(said[1]);
    }
    for (uint32_t i = 0; i < sizeof(files) / sizeof(files[0]); i += 1)
    {
        snprintf(path, sizeof(path), "%s/%s", directory, files[i].name);
        (void)unlink(path);
    }
    snprintf(path, sizeof(path), "%s/main.o", directory);
    (void)unlink(path);
    snprintf(path, sizeof(path), "%s/sub", directory);
    (void)rmdir(path);
    (void)rmdir(directory);
    return ok;
}

// #4196: a volatile object is accessed once, at its own width, wherever its value is taken (C17 6.7.3p7): discarded,
// narrowed, tested, passed, an operand of `!`, `?:`, `,`, `&&`, `||` or a statement expression, a member, a
// bit-field. A program's result can't tell (a narrower read gives the same one), so the test counts its accesses.
// The object lies at or across a page the test keeps closed; each fault there is counted, a read or a write by the
// fault's error code, and the page is opened for that one instruction (the trap flag stops the program after it,
// and the page is closed again). Each program runs five times on the same bytes, the object placed within the page,
// with only its first byte in it and with only its last, where each access is counted (one that misses an end is
// narrower than the object), and just after the page and just before it, where none may be (one that reaches the
// page is wider); the bytes around the object stay as they were. With --cross-check clang -O2's object of each
// program and the full pipeline's (--no-tape) count the same.
typedef struct TapeTestVolatile TapeTestVolatile;
struct TapeTestVolatile
{
    const char* name;
    const char* source;        // `long run(long address)`, given the object's address
    const char* source_path;   // regression source under tests/, when source is NULL
    uint64_t bytes[2];         // the object's bytes before the run
    uint64_t written[2];       // and after it, where it writes them
    uint8_t width;             // its bytes, the ones an access must read or write
    uint8_t reads[3];          // the reads counted with the object within the page, with its first byte in it, its last
    uint8_t writes[3];         // the writes, likewise
    int64_t result;            // clang's
};

static const TapeTestVolatile tape_test_volatiles[] = {
    {
        .name = "an explicitly volatile bit-field assignment keeps its narrowed value",
        .source_path = "tests/tape/volatile-assignments/qualified-bitfield.c",
        .bytes = { 0x81u },
        .written = { 0x85u },
        .width = 1,
        .reads = { 1, 1, 1 },
        .writes = { 1, 1, 1 },
        .result = 5,
    },
    {
        .name = "an explicitly volatile bit-field is read when discarded",
        .source_path = "tests/tape/volatile-bitfields/qualified-discard.c",
        .bytes = { 0x81u },
        .width = 1,
        .reads = { 1, 1, 1 },
        .result = 7,
    },
    {
        .name = "an explicitly volatile packed bit-field assignment keeps its narrowed value",
        .source_path = "tests/tape/volatile-assignments/qualified-packed-bitfield.c",
        .bytes = { 0x81u },
        .written = { 0x85u },
        .width = 1,
        .reads = { 1, 1, 1 },
        .writes = { 1, 1, 1 },
        .result = 5,
    },
    {
        .name = "an explicitly volatile packed bit-field is read when discarded",
        .source_path = "tests/tape/volatile-bitfields/qualified-packed-discard.c",
        .bytes = { 0x81u },
        .width = 1,
        .reads = { 1, 1, 1 },
        .result = 7,
    },
    {
        .name = "an explicitly volatile union bit-field assignment keeps its narrowed value",
        .source_path = "tests/tape/volatile-assignments/qualified-union-bitfield.c",
        .bytes = { 0x81u },
        .written = { 0x85u },
        .width = 1,
        .reads = { 1, 1, 1 },
        .writes = { 1, 1, 1 },
        .result = 5,
    },
    {
        .name = "an explicitly volatile union bit-field is read when discarded",
        .source_path = "tests/tape/volatile-bitfields/qualified-union-discard.c",
        .bytes = { 0x81u },
        .width = 1,
        .reads = { 1, 1, 1 },
        .result = 7,
    },
    {
        .name = "a bit-field run before a short member, read",
        .source_path = "tests/tape/volatile-bitfields/short-read.c",
        .bytes = { 0x8483u },
        .width = 2,
        .reads = { 1, 1, 1 },
        .result = 0x1090,
    },
    {
        .name = "a bit-field run before a short member, written",
        .source_path = "tests/tape/volatile-bitfields/short-write.c",
        .bytes = { 0x8483u },
        .written = { 0x91a3u },
        .width = 2,
        .reads = { 1, 1, 1 },
        .writes = { 1, 1, 1 },
        .result = 7,
    },
    {
        .name = "a bit-field run after a byte member, read",
        .source_path = "tests/tape/volatile-bitfields/byte-read.c",
        .bytes = { 0x81u },
        .width = 1,
        .reads = { 1, 1, 1 },
        .result = 1,
    },
    {
        .name = "a bit-field run after a byte member, written",
        .source_path = "tests/tape/volatile-bitfields/byte-write.c",
        .bytes = { 0x81u },
        .written = { 0x85u },
        .width = 1,
        .reads = { 1, 1, 1 },
        .writes = { 1, 1, 1 },
        .result = 7,
    },
    {
        .name = "a long bit-field run before an int member, read",
        .source_path = "tests/tape/volatile-bitfields/long-read.c",
        .bytes = { 0x84838281u },
        .width = 4,
        .reads = { 1, 1, 1 },
        .result = 0x38281,
    },
    {
        .name = "a long bit-field run before an int member, written",
        .source_path = "tests/tape/volatile-bitfields/long-write.c",
        .bytes = { 0x84838281u },
        .written = { 0x84854321u },
        .width = 4,
        .reads = { 1, 1, 1 },
        .writes = { 1, 1, 1 },
        .result = 7,
    },
    {
        .name = "a signed bit-field through its shorter storage run",
        .source_path = "tests/tape/volatile-bitfields/signed-read.c",
        .bytes = { 0x8483u },
        .width = 2,
        .reads = { 1, 1, 1 },
        .result = -3952,
    },
    {
        .name = "a zero-width field ends its preceding storage run",
        .source_path = "tests/tape/volatile-bitfields/zero-width.c",
        .bytes = { 0x81u },
        .width = 1,
        .reads = { 1, 1, 1 },
        .result = 1,
    },
    {
        .name = "an unnamed nonzero field stays within its storage run",
        .source_path = "tests/tape/volatile-bitfields/unnamed.c",
        .bytes = { 0x8483u },
        .width = 2,
        .reads = { 2, 2, 2 },
        .result = 135,
    },
    {
        .name = "a three-byte bit-field run between ordinary members, read",
        .source_path = "tests/tape/volatile-bitfields/three-read.c",
        .bytes = { 0x838281u },
        .width = 3,
        .reads = { 2, 1, 1 },
        .result = 0x38281,
    },
    {
        .name = "a three-byte bit-field run between ordinary members, written",
        .source_path = "tests/tape/volatile-bitfields/three-write.c",
        .bytes = { 0x838281u },
        .written = { 0x854321u },
        .width = 3,
        .reads = { 2, 1, 1 },
        .writes = { 2, 1, 1 },
        .result = 7,
    },
    {
        .name = "a five-byte bit-field run before a byte member, read",
        .source_path = "tests/tape/volatile-bitfields/five-read.c",
        .bytes = { UINT64_C(0x8584838281) },
        .width = 5,
        .reads = { 2, 1, 1 },
        .result = INT64_C(0x0584838281),
    },
    {
        .name = "a five-byte bit-field run before a byte member, written",
        .source_path = "tests/tape/volatile-bitfields/five-write.c",
        .bytes = { UINT64_C(0x8584838281) },
        .written = { UINT64_C(0x9abcdef012) },
        .width = 5,
        .reads = { 2, 1, 1 },
        .writes = { 2, 1, 1 },
        .result = 7,
    },
    {
        .name = "a six-byte bit-field run before a byte member",
        .source_path = "tests/tape/volatile-bitfields/six-read.c",
        .bytes = { UINT64_C(0x868584838281) },
        .width = 6,
        .reads = { 2, 1, 1 },
        .result = INT64_C(0x068584838281),
    },
    {
        .name = "a seven-byte bit-field run before a byte member",
        .source_path = "tests/tape/volatile-bitfields/seven-read.c",
        .bytes = { UINT64_C(0x87868584838281) },
        .width = 7,
        .reads = { 3, 1, 1 },
        .result = INT64_C(0x07868584838281),
    },
    {
        .name = "a union's bit-field has its own storage unit",
        .source_path = "tests/tape/volatile-bitfields/union-read.c",
        .bytes = { 0x84838281u },
        .width = 4,
        .reads = { 1, 1, 1 },
        .result = 0x38281,
    },
    {
        .name = "the issue's discard",
        .source = "void discard(volatile int* p)\n{\n    (void)*p;\n}\nlong run(long address)\n{\n    discard((volatile int*)address);\n    return 1;\n}\n",
        .bytes = { 0x84838281u },
        .width = 4,
        .reads = { 1, 1, 1 },
        .result = 1,
    },
    {
        .name = "the issue's narrow",
        .source = "unsigned char narrow(volatile unsigned* p)\n{\n    return (unsigned char)*p;\n}\nlong run(long address)\n{\n    return narrow((volatile unsigned*)address);\n}\n",
        .bytes = { 0x84838281u },
        .width = 4,
        .reads = { 1, 1, 1 },
        .result = 0x81,
    },
    {
        .name = "an expression statement of the object alone",
        .source = "long run(long address)\n{\n    volatile long* p = (volatile long*)address;\n    *p;\n    return 2;\n}\n",
        .bytes = { UINT64_C(0x8887868584838281) },
        .width = 8,
        .reads = { 1, 1, 1 },
        .result = 2,
    },
    {
        .name = "a long cast to short",
        .source = "long run(long address)\n{\n    return (short)*(volatile long*)address;\n}\n",
        .bytes = { UINT64_C(0x8887868584838281) },
        .width = 8,
        .reads = { 1, 1, 1 },
        .result = -32127,
    },
    {
        .name = "a short cast to signed char",
        .source = "long run(long address)\n{\n    return (signed char)*(volatile unsigned short*)address;\n}\n",
        .bytes = { 0x8281u },
        .width = 2,
        .reads = { 1, 1, 1 },
        .result = -127,
    },
    {
        .name = "an int cast to _Bool",
        .source = "long run(long address)\n{\n    return (_Bool)*(volatile int*)address;\n}\n",
        .bytes = { 0x00010000u },
        .width = 4,
        .reads = { 1, 1, 1 },
        .result = 1,
    },
    {
        .name = "an if's condition",
        .source = "long run(long address)\n{\n    if (*(volatile long*)address)\n    {\n        return 2;\n    }\n    return 3;\n}\n",
        .bytes = { UINT64_C(0x0100000000000000) },
        .width = 8,
        .reads = { 1, 1, 1 },
        .result = 2,
    },
    {
        .name = "an operand of !",
        .source = "long run(long address)\n{\n    return !*(volatile short*)address;\n}\n",
        .bytes = { 0x0100u },
        .width = 2,
        .reads = { 1, 1, 1 },
        .result = 0,
    },
    {
        .name = "an operand of == with a constant",
        .source = "long run(long address)\n{\n    return *(volatile unsigned*)address == 0x84838281u;\n}\n",
        .bytes = { 0x84838281u },
        .width = 4,
        .reads = { 1, 1, 1 },
        .result = 1,
    },
    {
        .name = "a narrowed operand of ==",
        .source = "long run(long address)\n{\n    return (unsigned char)*(volatile unsigned*)address == 0x81;\n}\n",
        .bytes = { 0x84838281u },
        .width = 4,
        .reads = { 1, 1, 1 },
        .result = 1,
    },
    {
        .name = "a narrowed arm of ?:",
        .source = "long run(long address)\n{\n    volatile unsigned* p = (volatile unsigned*)address;\n    return address != 0 ? (unsigned char)*p : 7;\n}\n",
        .bytes = { 0x84838281u },
        .width = 4,
        .reads = { 1, 1, 1 },
        .result = 0x81,
    },
    {
        .name = "a discarded ?: of a constant condition",
        .source = "long run(long address)\n{\n    volatile int* p = (volatile int*)address;\n    (void)(1 ? *p : 0);\n    return 4;\n}\n",
        .bytes = { 0x84838281u },
        .width = 4,
        .reads = { 1, 1, 1 },
        .result = 4,
    },
    {
        .name = "both operands of a comma",
        .source = "long run(long address)\n{\n    volatile unsigned* p = (volatile unsigned*)address;\n    *p, (void)*p;\n    return ((void)*p, 5) + (unsigned char)(address, *p);\n}\n",
        .bytes = { 0x84838281u },
        .width = 4,
        .reads = { 4, 4, 4 },
        .result = 0x86,
    },
    {
        .name = "statement expressions",
        .source = "long run(long address)\n{\n    volatile unsigned* p = (volatile unsigned*)address;\n    ({ *p; });\n    return ({ (void)*p; (unsigned char)*p; });\n}\n",
        .bytes = { 0x84838281u },
        .width = 4,
        .reads = { 3, 3, 3 },
        .result = 0x81,
    },
    {
        .name = "operands of && and ||",
        .source = "long run(long address)\n{\n    volatile long* p = (volatile long*)address;\n    (void)(*p && address);\n    return (address && *p) + (!address || *p);\n}\n",
        .bytes = { UINT64_C(0x0100000000000000) },
        .width = 8,
        .reads = { 3, 3, 3 },
        .result = 2,
    },
    {
        .name = "a volatile record's member",
        .source = "struct S\n{\n    int a;\n    int b;\n};\nlong run(long address)\n{\n    volatile struct S* s = (volatile struct S*)(address - 4);\n    return (unsigned char)s->b;\n}\n",
        .bytes = { 0x84838281u },
        .width = 4,
        .reads = { 1, 1, 1 },
        .result = 0x81,
    },
    {
        .name = "a volatile member, discarded",
        .source = "struct S\n{\n    long a;\n    volatile short b;\n};\nlong run(long address)\n{\n    struct S* s = (struct S*)(address - 8);\n    (void)s->b;\n    return 6;\n}\n",
        .bytes = { 0x8281u },
        .width = 2,
        .reads = { 1, 1, 1 },
        .result = 6,
    },
    {
        .name = "bit-fields of one unit",
        .source = "struct B\n{\n    unsigned a : 16;\n    unsigned b : 16;\n};\nlong run(long address)\n{\n    volatile struct B* s = (volatile struct B*)address;\n    (void)s->a;\n    return s->b;\n}\n",
        .bytes = { 0x84838281u },
        .width = 4,
        .reads = { 2, 2, 2 },
        .result = 0x8483,
    },
    {
        .name = "a double through float",
        .source = "long run(long address)\n{\n    return (long)(float)*(volatile double*)address;\n}\n",
        .bytes = { UINT64_C(0x400c000000000000) },
        .width = 8,
        .reads = { 1, 1, 1 },
        .result = 3,
    },
    {
        .name = "a float, discarded",
        .source = "long run(long address)\n{\n    (void)*(volatile float*)address;\n    return 7;\n}\n",
        .bytes = { 0x3f800000u },
        .width = 4,
        .reads = { 1, 1, 1 },
        .result = 7,
    },
    {
        .name = "a long double, discarded and converted",
        .source = "long run(long address)\n{\n    volatile long double* x = (volatile long double*)address;\n    (void)*x;\n    return (long)*x;\n}\n",
        .bytes = { UINT64_C(0xe000000000000000), 0x4000u },
        .width = 10,
        .reads = { 2, 2, 2 },
        .result = 3,
    },
    {
        .name = "an __int128 cast to long, in two halves",
        .source = "long run(long address)\n{\n    return (long)*(volatile __int128*)address;\n}\n",
        .bytes = { UINT64_C(0x0807060504030201), UINT64_C(0x1817161514131211) },
        .width = 16,
        .reads = { 2, 1, 1 },
        .result = INT64_C(0x0807060504030201),
    },
    {
        .name = "a volatile pointer",
        .source = "long run(long address)\n{\n    int* volatile* p = (int* volatile*)address;\n    return (unsigned char)(unsigned long)*p;\n}\n",
        .bytes = { UINT64_C(0x8887868584838281) },
        .width = 8,
        .reads = { 1, 1, 1 },
        .result = 0x81,
    },
    {
        .name = "an argument, an initializer and a return, narrowed",
        .source = "static long take(unsigned char c)\n{\n    return c;\n}\nstatic unsigned char get(volatile unsigned* p)\n{\n    return *p;\n}\n"
                  "long run(long address)\n{\n    volatile unsigned* p = (volatile unsigned*)address;\n    unsigned char c = *p;\n    return take(*p) + c + get(p);\n}\n",
        .bytes = { 0x84838281u },
        .width = 4,
        .reads = { 3, 3, 3 },
        .result = 3 * 0x81,
    },
    {
        .name = "a loop's narrowed reads",
        .source = "long run(long address)\n{\n    volatile unsigned* p = (volatile unsigned*)address;\n    long sum = 0;\n    for (int i = 0; i < 3; i += 1)\n    {\n        sum += (unsigned char)*p;\n    }\n    return sum;\n}\n",
        .bytes = { 0x84838281u },
        .width = 4,
        .reads = { 3, 3, 3 },
        .result = 3 * 0x81,
    },
    {
        .name = "a do-while's condition",
        .source = "long run(long address)\n{\n    volatile unsigned* p = (volatile unsigned*)address;\n    long n = 0;\n    do\n    {\n        n += 1;\n    } while ((unsigned char)*p == 0x81 && n < 4);\n    return n;\n}\n",
        .bytes = { 0x84838281u },
        .width = 4,
        .reads = { 4, 4, 4 },
        .result = 4,
    },
    {
        .name = "a switch's narrowed controlling expression",
        .source = "long run(long address)\n{\n    switch ((unsigned char)*(volatile unsigned*)address)\n    {\n        case 0x81:\n            return 1;\n        default:\n            return 2;\n    }\n}\n",
        .bytes = { 0x84838281u },
        .width = 4,
        .reads = { 1, 1, 1 },
        .result = 1,
    },
    {
        .name = "discarded assignments, not read back",
        .source = "static void put(volatile int* p, int v)\n{\n    *p = v;\n    (void)(*p = v + 1);\n}\nlong run(long address)\n{\n    put((volatile int*)address, 0x5a5a1234);\n    return 8;\n}\n",
        .bytes = { 0x84838281u },
        .written = { 0x5a5a1235u },
        .width = 4,
        .writes = { 2, 2, 2 },
        .result = 8,
    },
    {
        .name = "a discarded compound assignment, read and written once",
        .source = "static void add(volatile double* d, double v)\n{\n    *d += v;\n}\nlong run(long address)\n{\n    add((volatile double*)address, 1.5);\n    return 9;\n}\n",
        .bytes = { UINT64_C(0x400c000000000000) },
        .written = { UINT64_C(0x4014000000000000) },
        .width = 8,
        .reads = { 1, 1, 1 },
        .writes = { 1, 1, 1 },
        .result = 9,
    },
    {
        .name = "a used assignment keeps its written value",
        .source_path = "tests/tape/volatile-assignments/assign.c",
        .bytes = { 0x84838281u },
        .written = { 0x5a5a1234u },
        .width = 4,
        .writes = { 1, 1, 1 },
        .result = 0x5a5a1234,
    },
    {
        .name = "a used integer compound assignment keeps its written value",
        .source_path = "tests/tape/volatile-assignments/compound.c",
        .bytes = { 0x84838281u },
        .written = { 0x84838283u },
        .width = 4,
        .reads = { 1, 1, 1 },
        .writes = { 1, 1, 1 },
        .result = 0x84838283u,
    },
    {
        .name = "a used prefix increment keeps its written value",
        .source_path = "tests/tape/volatile-assignments/prefix.c",
        .bytes = { 0x84838281u },
        .written = { 0x84838282u },
        .width = 4,
        .reads = { 1, 1, 1 },
        .writes = { 1, 1, 1 },
        .result = 0x84838282u,
    },
    {
        .name = "a used prefix decrement keeps its converted narrow value",
        .source_path = "tests/tape/volatile-assignments/prefix-wrap.c",
        .bytes = { 0 },
        .written = { 255 },
        .width = 1,
        .reads = { 1, 1, 1 },
        .writes = { 1, 1, 1 },
        .result = 255,
    },
    {
        .name = "a used postfix increment still keeps its previous value",
        .source_path = "tests/tape/volatile-assignments/postfix.c",
        .bytes = { 0x84838281u },
        .written = { 0x84838282u },
        .width = 4,
        .reads = { 1, 1, 1 },
        .writes = { 1, 1, 1 },
        .result = 0x84838281u,
    },
    {
        .name = "a used assignment keeps the destination's signed narrow value",
        .source_path = "tests/tape/volatile-assignments/narrow.c",
        .bytes = { 0 },
        .written = { 0x81 },
        .width = 1,
        .writes = { 1, 1, 1 },
        .result = -127,
    },
    {
        .name = "a used multiply assignment keeps its converted narrow value",
        .source_path = "tests/tape/volatile-assignments/compound-wrap.c",
        .bytes = { 0x8281 },
        .written = { 0x0381 },
        .width = 2,
        .reads = { 1, 1, 1 },
        .writes = { 1, 1, 1 },
        .result = 0x0381,
    },
    {
        .name = "a used assignment keeps its converted boolean value",
        .source_path = "tests/tape/volatile-assignments/bool.c",
        .bytes = { 0 },
        .written = { 1 },
        .width = 1,
        .writes = { 1, 1, 1 },
        .result = 1,
    },
    {
        .name = "a used volatile pointer assignment keeps its written value",
        .source_path = "tests/tape/volatile-assignments/pointer.c",
        .bytes = { UINT64_C(0x8887868584838281) },
        .written = { 0 },
        .width = 8,
        .writes = { 1, 1, 1 },
        .result = 1,
    },
    {
        .name = "a used assignment keeps its converted float value",
        .source_path = "tests/tape/volatile-assignments/float.c",
        .bytes = { 0 },
        .written = { 0x3fa00000u },
        .width = 4,
        .writes = { 1, 1, 1 },
        .result = 125,
    },
    {
        .name = "a used double compound assignment keeps its written value",
        .source_path = "tests/tape/volatile-assignments/double-compound.c",
        .bytes = { UINT64_C(0x400c000000000000) },
        .written = { UINT64_C(0x4014000000000000) },
        .width = 8,
        .reads = { 1, 1, 1 },
        .writes = { 1, 1, 1 },
        .result = 5,
    },
    {
        .name = "a used long double assignment keeps a private value",
        .source_path = "tests/tape/volatile-assignments/long-double.c",
        .bytes = { UINT64_C(0x8000000000000000), 0x4000 },
        .written = { UINT64_C(0xc000000000000000), 0x3fff },
        .width = 10,
        .writes = { 1, 1, 1 },
        .result = 1,
    },
    {
        .name = "a used 128-bit assignment keeps a private value",
        .source_path = "tests/tape/volatile-assignments/int128.c",
        .bytes = { 1, 2 },
        .written = { 13, 7 },
        .width = 16,
        .writes = { 2, 1, 1 },
        .result = 13,
    },
    {
        .name = "a used bit-field assignment keeps its narrowed value",
        .source_path = "tests/tape/volatile-assignments/bitfield.c",
        .bytes = { 0x84838281u },
        .written = { 0x12348281u },
        .width = 4,
        .reads = { 1, 1, 1 },
        .writes = { 1, 1, 1 },
        .result = 0x1234,
    },
    {
        .name = "a used signed bit-field assignment keeps its extended value",
        .source_path = "tests/tape/volatile-assignments/signed-bitfield.c",
        .bytes = { 0x84838281u },
        .written = { 0x80018281u },
        .width = 4,
        .reads = { 1, 1, 1 },
        .writes = { 1, 1, 1 },
        .result = -32767,
    },
};

#define BUSTER_TAPE_TEST_TRAP_FLAG 0x100u
#define BUSTER_TAPE_TEST_FILLER 0x5au

// The closed page while a program runs, its size, and the reads and writes counted there.
static uint8_t* tape_test_guard;
static uint64_t tape_test_guard_bytes;
static volatile uint32_t tape_test_guard_counts[2];
// The handlers of SIGSEGV and SIGTRAP before the test's.
static struct sigaction tape_test_guard_before[2];

// A fault in the closed page: counted, the page opened and the instruction run again with the trap flag set. Any other
// fault is the program's own, and goes to the handler before the test's (the default one ends the process). Only
// async-signal-safe calls.
static void tape_test_guard_fault(int signal_number, siginfo_t* info, void* context)
{
    const int saved = errno;
    ucontext_t* const frame = (ucontext_t*)context;
    const uintptr_t offset = (uintptr_t)info->si_addr - (uintptr_t)tape_test_guard;
    const bool ours = tape_test_guard != NULL && offset < tape_test_guard_bytes && mprotect(tape_test_guard, tape_test_guard_bytes, PROT_READ | PROT_WRITE) == 0;
    if (ours)
    {
        // Bit 1 of a page fault's error code: the access was a write.
        const uint32_t writing = (uint32_t)((uint64_t)frame->uc_mcontext.gregs[REG_ERR] >> 1) & 1u;
        tape_test_guard_counts[writing] += 1u;
        frame->uc_mcontext.gregs[REG_EFL] |= (greg_t)BUSTER_TAPE_TEST_TRAP_FLAG;
    }
    else
    {
        static const char message[] = "test-tape: a volatile program faulted outside its object's page\n";
        ssize_t written = write(STDERR_FILENO, message, sizeof(message) - 1u);
        (void)written;
        (void)sigaction(signal_number, &tape_test_guard_before[0], NULL);
    }
    errno = saved;
}

// The instruction ran: the trap flag cleared, the page closed again.
static void tape_test_guard_step(int signal_number, siginfo_t* info, void* context)
{
    const int saved = errno;
    ucontext_t* const frame = (ucontext_t*)context;
    frame->uc_mcontext.gregs[REG_EFL] &= ~(greg_t)BUSTER_TAPE_TEST_TRAP_FLAG;
    (void)mprotect(tape_test_guard, tape_test_guard_bytes, PROT_NONE);
    (void)signal_number;
    (void)info;
    errno = saved;
}

// The object's five runs (the closed page is tape_test_guard, between two open ones): false, with what differed said,
// where a count, the result or the bytes after a run are not the ones expected.
static __attribute__((no_sanitize("function"))) bool tape_test_volatile_run(const TapeTestVolatile* test, const uint8_t* object, uint64_t size, const char* compiler)
{
    static const char* const placed[] = { "within the page", "with its first byte in the page", "with its last byte in the page", "just after the page", "just before the page" };
    TapeTestProgram program;
    const char* why = NULL;
    bool ok = tape_test_load(object, size, &program, &why);
    if (!ok)
    {
        fprintf(stderr, "test-tape: volatile, %s: %s's object: %s\n", test->name, compiler, why != NULL ? why : "the object could not be loaded");
    }
    const struct sigaction fault = {
        .sa_sigaction = tape_test_guard_fault,
        .sa_flags = SA_SIGINFO,
    };
    const struct sigaction step = {
        .sa_sigaction = tape_test_guard_step,
        .sa_flags = SA_SIGINFO,
    };
    ok = ok && sigaction(SIGSEGV, &fault, &tape_test_guard_before[0]) == 0;
    ok = ok && sigaction(SIGTRAP, &step, &tape_test_guard_before[1]) == 0;
    const int64_t page = (int64_t)tape_test_guard_bytes;
    const int64_t offsets[] = { 64, page - 1, 1 - (int64_t)test->width, page, -(int64_t)test->width };
    uint8_t* const pages = tape_test_guard - page;
    const uint64_t* const after = test->writes[0] != 0 ? test->written : test->bytes;
    for (uint32_t k = 0; k < sizeof(offsets) / sizeof(offsets[0]) && ok; k += 1)
    {
        uint8_t* const at = tape_test_guard + offsets[k];
        memset(pages, BUSTER_TAPE_TEST_FILLER, (size_t)(3 * page));
        memcpy(at, test->bytes, test->width);
        tape_test_guard_counts[0] = 0;
        tape_test_guard_counts[1] = 0;
        ok = mprotect(tape_test_guard, (size_t)page, PROT_NONE) == 0;
        int64_t result = ok ? program.run((int64_t)(uintptr_t)at) : 0;
        BUSTER_TAPE_TEST_UNPOISON(&result, sizeof(result));
        ok = ok && mprotect(tape_test_guard, (size_t)page, PROT_READ | PROT_WRITE) == 0;
        const uint32_t reads = tape_test_guard_counts[0];
        const uint32_t writes = tape_test_guard_counts[1];
        const uint32_t expected_reads = k < 3u ? test->reads[k] : 0;
        const uint32_t expected_writes = k < 3u ? test->writes[k] : 0;
        const bool same = ok && memcmp(at, after, test->width) == 0;
        // (The bytes around the object: the filler alone.)
        uint64_t touched = 0;
        if (same)
        {
            memset(at, BUSTER_TAPE_TEST_FILLER, test->width);
            for (int64_t i = 0; i < 3 * page; i += 1)
            {
                touched += pages[i] != BUSTER_TAPE_TEST_FILLER;
            }
        }
        const bool counted = reads == expected_reads && writes == expected_writes && result == test->result;
        if (!(same && counted && touched == 0))
        {
            fprintf(stderr, "test-tape: volatile, %s: %s's program, with the object %s, read it %u times and wrote it %u (expected %u and %u) and returned %lld (expected %lld)%s%s\n",
                    test->name, compiler, placed[k], reads, writes, expected_reads, expected_writes, (long long)result, (long long)test->result,
                    same ? "" : ", and the object's bytes after it differ", touched == 0 ? "" : ", and it wrote bytes beside the object");
            ok = false;
        }
    }
    (void)sigaction(SIGSEGV, &tape_test_guard_before[0], NULL);
    (void)sigaction(SIGTRAP, &tape_test_guard_before[1], NULL);
    tape_test_unload(&program);
    return ok;
}

extern char** environ;

// clang -O2's object of the source, at the object's path: whether clang wrote one.
static bool tape_test_clang_object(const TapeTestPaths* paths)
{
    char tool[] = "clang";
    char* const arguments[] = { tool, (char*)"-c", (char*)"-O2", (char*)"-fPIC", (char*)"-w", (char*)"-o", (char*)paths->object, (char*)paths->source, NULL };
    pid_t child = 0;
    int status = -1;
    (void)unlink(paths->object);
    fflush(NULL);
    const bool ok = posix_spawnp(&child, tool, NULL, NULL, arguments, environ) == 0 && waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 0;
    return ok;
}

// The volatile programs, compiled by the path (at every window size) and, with --cross-check, by clang -O2 and the
// full pipeline: whether every object's accesses were the ones counted.
static bool tape_test_volatile(const TapeTestPaths* paths, bool cross_check)
{
    const uint64_t page = (uint64_t)sysconf(_SC_PAGESIZE);
    void* const mapping = mmap(NULL, (size_t)(3u * page), PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    bool ok = mapping != MAP_FAILED;
    if (!ok)
    {
        fprintf(stderr, "test-tape: volatile: no pages for the objects\n");
    }
    tape_test_guard = ok ? (uint8_t*)mapping + page : NULL;
    tape_test_guard_bytes = page;
    char tape_log[sizeof(paths->object) + 16];
    (void)snprintf(tape_log, sizeof(tape_log), "%s.bails", paths->object);
    // (Every program, where the pages were mapped: each that differs says so.)
    const bool mapped = ok;
    for (uint32_t i = 0; i < sizeof(tape_test_volatiles) / sizeof(tape_test_volatiles[0]) && mapped; i += 1)
    {
        const TapeTestVolatile* const test = &tape_test_volatiles[i];
        uint64_t size = 0;
        uint64_t source_size = test->source != NULL ? strlen(test->source) : 0;
        uint8_t* const source_bytes = test->source_path != NULL ? tape_test_read(test->source_path, &source_size) : NULL;
        const void* const source = test->source_path != NULL ? source_bytes : (const void*)test->source;
        const bool source_written = source != NULL && tape_test_write(paths->source, source, source_size);
        free(source_bytes);
        if (!source_written)
        {
            fprintf(stderr, "test-tape: volatile, %s: could not read or write its source\n", test->name);
        }
        uint8_t* object = source_written ? tape_test_objects(paths, test->name, &size) : NULL;
        bool passed = object != NULL && tape_test_volatile_run(test, object, size, "the tape path");
        free(object);
        if (cross_check)
        {
            object = tape_test_clang_object(paths) ? tape_test_read(paths->object, &size) : NULL;
            if (object == NULL)
            {
                fprintf(stderr, "test-tape: volatile, %s: clang wrote no object\n", test->name);
            }
            passed = object != NULL && tape_test_volatile_run(test, object, size, "clang -O2") && passed;
            free(object);
        }
        if (cross_check && main_source_command_pooled != NULL)
        {
            char* arguments[] = { (char*)"buster", (char*)"-c", (char*)"-w", (char*)"--no-tape", (char*)paths->source, (char*)"-o", (char*)paths->object, NULL };
            (void)unlink(paths->object);
            const int status = tape_test_driver(arguments, 7, tape_log);
            object = status == 0 ? tape_test_read(paths->object, &size) : NULL;
            if (object == NULL)
            {
                fprintf(stderr, "test-tape: volatile, %s: the full pipeline answered %d and wrote no object\n", test->name, status);
            }
            passed = object != NULL && tape_test_volatile_run(test, object, size, "the full pipeline") && passed;
            free(object);
            (void)unlink(tape_log);
        }
        ok = passed && ok;
    }
    if (mapping != MAP_FAILED)
    {
        (void)munmap(mapping, (size_t)(3u * page));
    }
    tape_test_guard = NULL;
    return ok;
}

#include "buster/compiler/c_tape_debug_test.c"

// tape_test_lazy's #4748 unit with -g (tape_test_lazy_redefined_header): its debug sections as tape_debug_check wants
// them, a function entry for _lazy_second alone, whose attributes don't say nodebug (clang's object has one for it and
// none for the other two), and run(5) is 151203.
// A system header's static nodebug bodies are set aside at their definitions (#4718): an unused one the path
// cannot compile where it stands (an x86 builtin the unit has no row for) does not leave the unit, and a used
// one's body is compiled at the unit's end. The user's own such body is compiled at its definition instead
// (a refusal and a case beside this one: tape_test_refusals, tape_test_cases).
static bool tape_test_nodebug_system(const TapeTestPaths* paths, const char* directory)
{
    static const char name[] = "a system header's unused static nodebug body set aside, its used one compiled at the end (#4718)";
    static const char header[] =
        "static int __attribute__((__nodebug__)) sys_unused(int x) { return __builtin_ia32_crc32si(0, x); }\n"
        "static int __attribute__((__nodebug__)) sys_used(int x) { return x * 3; }\n";
    static const char source[] =
        "#include <sysnodebug.h>\n"
        "long run(long x) { return sys_used((int)x); }\n";
    char root[512];
    char header_path[640];
    const int root_length = snprintf(root, sizeof(root), "%s/buster_tape_test_%ld_nodebug", directory, (long)getpid());
    bool ok = root_length > 0 && (size_t)root_length < sizeof(root) - 64u && mkdir(root, 0700) == 0;
    (void)snprintf(header_path, sizeof(header_path), "%s/sysnodebug.h", root);
    ok = ok && tape_test_write(header_path, header, strlen(header)) && tape_test_write(paths->source, source, strlen(source));
    const char* const search[1] = { root };
    static const uint8_t system[1] = { 1 };
    tape_test_directories = search;
    tape_test_directory_count = 1;
    tape_test_directory_system = system;
    uint64_t size = 0;
    uint8_t* const object = ok ? tape_test_objects(paths, name, &size) : NULL;
    const bool passed = object != NULL && tape_test_call(object, size, name, 5, 15);
    if (!passed)
    {
        fprintf(stderr, "test-tape: %s: the object %s, run(5) theirs\n", name, object != NULL ? "was written" : "is missing");
    }
    free(object);
    tape_test_directories = NULL;
    tape_test_directory_count = 0;
    tape_test_directory_system = NULL;
    (void)unlink(header_path);
    (void)rmdir(root);
    return passed;
}

static __attribute__((no_sanitize("function"))) bool tape_test_lazy_debug(const TapeTestPaths* paths, const char* directory)
{
    static const char name[] = "a system header's nodebug answer through a macro defined again, with -g";
    char root[512];
    char header_path[640];
    const int root_length = snprintf(root, sizeof(root), "%s/buster_tape_test_%ld_lazy_debug", directory, (long)getpid());
    bool ok = root_length > 0 && (size_t)root_length < sizeof(root) - 64u && mkdir(root, 0700) == 0;
    (void)snprintf(header_path, sizeof(header_path), "%s/lazy.h", root);
    ok = ok && tape_test_write(header_path, tape_test_lazy_redefined_header, sizeof(tape_test_lazy_redefined_header) - 1u) &&
         tape_test_write(paths->source, tape_test_lazy_redefined_source, sizeof(tape_test_lazy_redefined_source) - 1u);
    const char* const search[1] = { root };
    static const uint8_t system[1] = { 1 };
    tape_test_directories = search;
    tape_test_directory_count = 1;
    tape_test_directory_system = system;
    uint64_t size = 0;
    TapeTestProgram program;
    TapeDebugInfo info;
    memset(&program, 0, sizeof(program));
    memset(&info, 0, sizeof(info));
    uint8_t* const object = ok ? tape_debug_object(paths, name, NULL, 0, NULL, false, &size, &program, &info) : NULL;
    // Bit i: the function entries named _lazy_first, _lazy_second and _lazy_third.
    uint32_t named = 0;
    for (uint32_t i = 1; object != NULL && i < info.entry_count; i += 1)
    {
        const TapeDebugEntry* const entry = &info.entries[i];
        const bool function = entry->tag == TAPE_DEBUG_FUNCTION && entry->name != NULL;
        named |= function && strcmp(entry->name, "_lazy_first") == 0 ? 1u : 0u;
        named |= function && strcmp(entry->name, "_lazy_second") == 0 ? 2u : 0u;
        named |= function && strcmp(entry->name, "_lazy_third") == 0 ? 4u : 0u;
    }
    int64_t result = 0;
    if (object != NULL)
    {
        result = program.run(5);
        BUSTER_TAPE_TEST_UNPOISON(&result, sizeof(result));
    }
    ok = object != NULL && named == 2u && result == 151203;
    if (!ok)
    {
        fprintf(stderr, "test-tape: %s: the object %s, its function entries %u (2: _lazy_second's alone), run(5) %lld\n", name, object != NULL ? "was written" : "is missing", named,
                (long long)result);
    }
    tape_debug_release(&info);
    tape_test_unload(&program);
    free(object);
    tape_test_directories = NULL;
    tape_test_directory_count = 0;
    tape_test_directory_system = NULL;
    (void)unlink(header_path);
    (void)rmdir(root);
    return ok;
}
#include "buster/compiler/c_tape_report_test.c"
#include "buster/compiler/c_tape_assembly_test.c"
#include "buster/compiler/c_paths_differential.c"
#include "buster/compiler/c_tape_static_address_test.c"
#include "buster/compiler/c_tape_linked_test.c"

// Families of names that share their first 32 bytes and their length and differ past them: at the end (generated
// code's numbered names), in the middle, past 96 bytes (the hash's second 64-byte step) and near the longest name the
// table takes; and names of 256 bytes that differ in their first 6, whose first 32 bytes were read as none (_bzhi_u32
// reads its index's low byte alone), so that all of them were one name. Each must spread over the table: before #4375 a family hashed to one place, every lookup of one of its
// names walked the chain of all of them (a family of 2,000 names displaced its last by 2,000 slots), and the table's
// growth must place the names where a lookup looks for them.
#define BUSTER_TAPE_TEST_HASH_FAMILIES 5u
#define BUSTER_TAPE_TEST_HASH_DISPLACEMENT 256u

static bool tape_test_ident_hash(void)
{
    static const uint32_t lengths[BUSTER_TAPE_TEST_HASH_FAMILIES] = {64, 100, 200, BUSTER_TAPE_IDENT_LENGTH_MAX, 256};
    static const uint32_t number_at[BUSTER_TAPE_TEST_HASH_FAMILIES] = {58, 40, 150, 4000, 0};
    static const uint32_t counts[BUSTER_TAPE_TEST_HASH_FAMILIES] = {2000, 2000, 2000, 64, 64};
    TapeArena arena;
    TapeIdents table;
    uint8_t* const name = (uint8_t*)malloc(BUSTER_TAPE_IDENT_LENGTH_MAX);
    bool ok = name != NULL && tape_arena_init(&arena, UINT64_C(1) << 30);
    const bool arena_made = ok;
    ok = ok && tape_idents_init(&table, &arena, 1024, NULL, false);
    uint32_t worst = 0;
    uint32_t names = 0;
    for (uint32_t pass = 0; pass < 2u && ok; pass += 1u)
    {
        uint32_t id = 0;
        for (uint32_t family = 0; family < BUSTER_TAPE_TEST_HASH_FAMILIES && ok; family += 1u)
        {
            const uint32_t length = lengths[family];
            for (uint32_t i = 0; i < length; i += 1u)
            {
                name[i] = (uint8_t)('a' + (i + family) % 26u);
            }
            for (uint32_t n = 0; n < counts[family] && ok; n += 1u)
            {
                char digits[8];
                (void)snprintf(digits, sizeof(digits), "%06u", n);
                memcpy(name + number_at[family], digits, 6);
                id += 1u;
                // The first pass interns each name, the second (after every growth) finds it where it was placed.
                const uint32_t got = pass == 0u ? tape_intern_id(&table, name, length) : tape_ident_find(&table, name, length);
                const uint32_t again = tape_intern_id(&table, name, length);
                if (got != id || again != id)
                {
                    fprintf(stderr, "test-tape: identifier hash: name %u of %u bytes (family %u) was given id %u, then %u, not %u\n", n, length, family, got, again, id);
                    ok = false;
                }
                else if (pass == 1u)
                {
                    const uint32_t home = tape_ident_name_hash(tape_ident_first32(name, length), name, length) & table.mask & ~1u;
                    const uint32_t displacement = (table.slot_of[id] - home) & table.mask;
                    worst = displacement > worst ? displacement : worst;
                }
            }
        }
        names = id;
    }
    if (ok && (table.count != names || table.capacity <= 1024u))
    {
        fprintf(stderr, "test-tape: identifier hash: %u names made %u ids in a table of %u slots\n", names, table.count, table.capacity);
        ok = false;
    }
    if (ok && worst > BUSTER_TAPE_TEST_HASH_DISPLACEMENT)
    {
        fprintf(stderr, "test-tape: identifier hash: a name sharing its first 32 bytes and length with others sat %u slots past its hash's (at most %u): the bytes past 32 aren't hashed (#4375)\n", worst,
                BUSTER_TAPE_TEST_HASH_DISPLACEMENT);
        ok = false;
    }
    if (arena_made)
    {
        tape_arena_destroy(&arena);
    }
    free(name);
    if (!ok)
    {
        fprintf(stderr, "test-tape: the identifier table's hash of long names failed\n");
    }
    return ok;
}

// The text of the identifier growth test's name `index`: of 3 to 47 bytes, so that the hash reads the bytes past the
// slot's 16 for some (tape_ident_slot_hash) and past the first 32 for others.
static uint32_t tape_test_idents_name(char* text, uint32_t index)
{
    static const char* const forms[] = {
        "n%u",
        "a_name_of_some_length_%u",
        "a_name_whose_bytes_reach_well_past_the_first_32_%u",
    };
    const int length = snprintf(text, 64, forms[index % 3u], index);
    return length > 0 ? (uint32_t)length : 0u;
}

// The identifier table, grown (#4371): every name found where it was interned, with its id, after each growth. Before
// each growth the test plants names whose home is the old table's last pair and the grown table's last too, so that
// the old table's run at its start wraps around its end (the names a growth sets aside) and those names wrap around
// the grown table's end as they are put back. Each origin of the first table (the caller's block, which the first
// growth leaves, and a span of the table's own, grown in place from the start) and each way of huge pages.
static bool tape_test_idents_growth(void)
{
    static const uint8_t ways[] = {
        BUSTER_TAPE_HUGE_NONE,
        BUSTER_TAPE_HUGE_ASK,
        BUSTER_TAPE_HUGE_PLAIN,
    };
    const uint32_t names = 200000;
    char text[64];
    bool ok = true;
    for (uint32_t run = 0; run < 2u * sizeof(ways) && ok; run += 1u)
    {
        const bool block = run % 2u == 0;
        TapeArena arena;
        TapeIdents table;
        bool made = tape_arena_init(&arena, UINT64_C(1) << 30);
        arena.huge_way = ways[run / 2u];
        TapeSlot* const first = made && block ? (TapeSlot*)tape_arena_span(&arena, 1024u * sizeof(TapeSlot)) : NULL;
        made = made && (!block || first != NULL) && tape_idents_init(&table, &arena, 1024u, first, true);
        uint32_t* const ids = made ? (uint32_t*)tape_arena_span(&arena, (uint64_t)names * 2u * sizeof(uint32_t)) : NULL;
        uint32_t* const planted = made ? (uint32_t*)tape_arena_span(&arena, (uint64_t)names * sizeof(uint32_t)) : NULL;
        ok = ids != NULL && planted != NULL;
        uint32_t interned = 0;
        uint32_t plants = 0;
        uint32_t growths = 0;
        uint32_t candidate = 0;
        uint32_t planted_for = 0;
        for (uint32_t i = 0; i < names && ok; i += 1u)
        {
            // Plant ten names for the next growth, while there is room before it.
            const uint32_t capacity = table.capacity;
            const uint32_t target_min = table.grown_way == BUSTER_TAPE_HUGE_NONE ? BUSTER_TAPE_IDENT_GROWN : (capacity < 8192u ? 16384u : BUSTER_TAPE_IDENT_GROWN);
            const uint32_t grown_mask = (capacity < target_min ? target_min : capacity * 2u) - 1u;
            for (uint32_t p = 0; p < 10u && planted_for != capacity && table.count + 12u < table.limit && ok; p += 1u)
            {
                uint32_t length = 0;
                bool searching = true;
                while (searching)
                {
                    candidate += 1u;
                    length = tape_test_idents_name(text, names + candidate);
                    const uint32_t hash = tape_ident_name_hash(tape_ident_first32((const uint8_t*)text, length), (const uint8_t*)text, length);
                    searching = (hash & grown_mask & ~1u) != grown_mask - 1u;
                }
                const uint32_t id = tape_intern(&table, text, length);
                ok = id == table.count;
                planted[plants] = names + candidate;
                ids[names + plants] = id;
                plants += 1u;
                planted_for = p == 9u ? capacity : planted_for;
            }
            const uint32_t length = tape_test_idents_name(text, i);
            const uint32_t id = tape_intern(&table, text, length);
            ok = ok && id == table.count;
            ids[i] = id;
            interned = i + 1u;
            // After a growth, and at the end: every name so far.
            const bool grew = table.capacity != capacity;
            growths += grew ? 1u : 0u;
            for (uint32_t j = 0; j < interned + plants && ok && (grew || i + 1u == names); j += 1u)
            {
                const uint32_t index = j < interned ? j : planted[j - interned];
                const uint32_t want = j < interned ? ids[j] : ids[names + j - interned];
                const uint32_t name_length = tape_test_idents_name(text, index);
                const TapeSlot* const slot = table.slots + table.slot_of[want];
                const bool found = tape_ident_find(&table, (const uint8_t*)text, name_length) == want && slot->id == want && slot->length == name_length &&
                                   memcmp(table.bytes + slot->text, text, name_length) == 0;
                if (!found)
                {
                    fprintf(stderr, "test-tape: the identifier table's growth: %s (id %u) is lost at %u slots after %u growths (the first table %s, huge pages' way %u)\n", text, want, table.capacity,
                            growths, block ? "the caller's" : "its own", ways[run / 2u]);
                }
                ok = found;
            }
        }
        // As many names as ids, each once.
        uint32_t occupied = 0;
        for (uint32_t at = 0; at < table.capacity && ok; at += 1u)
        {
            occupied += table.slots[at].id != 0 ? 1u : 0u;
        }
        if (ok && (occupied != table.count || growths < 4u))
        {
            fprintf(stderr, "test-tape: the identifier table's growth: %u slots taken for %u names, %u growths\n", occupied, table.count, growths);
            ok = false;
        }
        if (!made)
        {
            fprintf(stderr, "test-tape: the identifier table's growth: no memory\n");
        }
        tape_arena_destroy(&arena);
    }
    return ok;
}

static int run_c_tape_unit_tests(int argc, char** argv)
{
    bool ok = true;
    bool cross_check = false;
    for (int i = 0; i < argc; i += 1)
    {
        if (strcmp(argv[i], "--cross-check") == 0)
        {
            cross_check = true;
        }
        else
        {
            fprintf(stderr, "test-tape: unknown option %s\n", argv[i]);
            ok = false;
        }
    }
    const char* directory = getenv("TMPDIR");
    directory = directory != NULL && directory[0] != '\0' ? directory : "/tmp";
    TapeTestPaths paths;
    const int source_length = snprintf(paths.source, sizeof(paths.source), "%s/buster_tape_test_%ld.c", directory, (long)getpid());
    const int object_length = snprintf(paths.object, sizeof(paths.object), "%s/buster_tape_test_%ld.o", directory, (long)getpid());
    if (source_length <= 0 || (size_t)source_length >= sizeof(paths.source) || object_length <= 0 || (size_t)object_length >= sizeof(paths.object))
    {
        fprintf(stderr, "test-tape: the temporary directory's path is too long\n");
        ok = false;
    }
    uint32_t ran = 0;
    const bool started = ok;
    if (started)
    {
        ok = tape_test_ident_hash();
        ok = tape_test_idents_growth() && ok;
        ok = tape_test_narrow_call(&paths) && ok;
        ok = tape_test_fp_pragmas(&paths) && ok;
        ok = tape_test_fp_constant_p(&paths) && ok;
        ok = tape_test_volatile(&paths, cross_check) && ok;
    }
    for (uint32_t i = 0; i < sizeof(tape_test_cases) / sizeof(tape_test_cases[0]) && started; i += 1)
    {
        const TapeTestCase* const test = &tape_test_cases[i];
        uint64_t size = 0;
        tape_test_quiet = !test->loud;
        uint8_t* source_bytes = NULL;
        const char* const source = tape_test_case_source(test, &source_bytes);
        uint8_t* const object = source != NULL && tape_test_write(paths.source, source, strlen(source)) ? tape_test_objects(&paths, test->name, &size) : NULL;
        free(source_bytes);
        tape_test_quiet = true;
        const bool passed = object != NULL && tape_test_call(object, size, test->name, test->argument, test->expected);
        free(object);
        ok = ok && passed;
        ran += passed;
    }
    uint32_t refused = 0;
    for (uint32_t i = 0; i < sizeof(tape_test_refusals) / sizeof(tape_test_refusals[0]) && started; i += 1)
    {
        const TapeTestRefusal* const test = &tape_test_refusals[i];
        tape_test_pic = test->pic;
        tape_test_c23 = test->c23;
        uint64_t source_size = 0;
        uint8_t* const source_bytes = test->source_path != NULL ? tape_test_read(test->source_path, &source_size) : NULL;
        const char* const source_text = test->source_path != NULL ? (const char*)source_bytes : test->source;
        const uint64_t source_length = test->source_path != NULL ? source_size : source_text != NULL ? strlen(source_text) : 0;
        const bool source = source_text != NULL && tape_test_write(paths.source, source_text, source_length);
        free(source_bytes);
        bool passed = source;
        if (!source)
        {
            fprintf(stderr, "test-tape: %s: the source wasn't written\n", test->name);
        }
        // The unit leaves, and for the same reason, at the path's windows and at windows of a token, on one thread, with
        // the front on a thread of its own as the path starts it (from the unit's second window, where at a token's
        // windows the front is still at work when the generator leaves) and with that thread forced from the first
        // window (tape_test_pipe_thread, which at the path's windows fills the unit's one window): where a window ends
        // and which thread reads the bytes may not decide what the path takes. What a loud refusal leaves for is a
        // warning: under -w the same unit is the path's, each way too, unless the refusal names what it leaves for
        // there (quiet_reason).
        static const char* const ways[] = { "on one thread",
                                            "with the front on a thread of its own",
                                            "with the front's thread forced",
                                            "with windows of a token on one thread",
                                            "with windows of a token and the front on a thread of its own",
                                            "with windows of a token and the front's thread forced" };
        char reason[512] = { 0 };
        for (uint32_t way = 0; way < sizeof(ways) / sizeof(ways[0]) && source && (way == 0 || reason[0] != 0); way += 1)
        {
            const uint32_t tokens = way / 3u;
            const char* bail = NULL;
            tape_test_pipe = way % 3u != 0;
            tape_test_pipe_thread = way % 3u == 2u;
            tape_test_quiet = !test->loud;
            const int status = tape_test_compile(&paths, tokens, tokens, &bail);
            const bool written = access(paths.object, F_OK) == 0;
            const bool left = status == 1 && bail != NULL && !written && (test->reason == NULL || strstr(bail, test->reason) != NULL);
            if (way == 0 && left)
            {
                (void)snprintf(reason, sizeof(reason), "%s", bail);
            }
            int quiet_status = 0;
            const char* quiet_bail = NULL;
            bool quiet_passed = true;
            if (test->loud && left)
            {
                tape_test_quiet = true;
                quiet_status = tape_test_compile(&paths, tokens, tokens, &quiet_bail);
                quiet_passed = test->quiet_reason == NULL ? quiet_status == 0 :
                               quiet_status == 1 && quiet_bail != NULL && strstr(quiet_bail, test->quiet_reason) != NULL && access(paths.object, F_OK) != 0;
            }
            bool loud_left = true;
            if (test->loud_too && left)
            {
                tape_test_quiet = false;
                const char* loud_bail = NULL;
                const int loud_status = tape_test_compile(&paths, tokens, tokens, &loud_bail);
                loud_left = loud_status == 1 && loud_bail != NULL && strcmp(loud_bail, reason) == 0 && access(paths.object, F_OK) != 0;
                if (!loud_left)
                {
                    fprintf(stderr, "test-tape: %s: with warnings, %s, the path answered %d (%s)\n", test->name, ways[way], loud_status, loud_bail != NULL ? loud_bail : "no reason");
                }
            }
            tape_test_pipe_thread = false;
            tape_test_pipe = false;
            tape_test_quiet = true;
            (void)unlink(paths.object);
            const bool same = left && strcmp(bail, reason) == 0;
            if (!same)
            {
                fprintf(stderr, "test-tape: %s: %s the path answered %d (%s)%s%s%s\n", test->name, ways[way], status, bail != NULL ? bail : "no reason", written ? " and wrote an object" : "",
                        way != 0 && reason[0] != 0 ? ", and on one thread at its own windows it left for: " : "", way != 0 ? reason : "");
            }
            else if (!quiet_passed)
            {
                fprintf(stderr, "test-tape: %s: with -w, %s, the path answered %d (%s)\n", test->name, ways[way], quiet_status, quiet_bail != NULL ? quiet_bail : "no reason");
            }
            passed = passed && same && quiet_passed && loud_left;
        }
        tape_test_pic = false;
        tape_test_c23 = false;
        ok = ok && passed;
        refused += passed;
    }
    uint32_t ordered = 0;
    for (uint32_t i = 0; i < sizeof(tape_test_orders) / sizeof(tape_test_orders[0]) && started; i += 1)
    {
        const TapeTestOrder* const test = &tape_test_orders[i];
        uint64_t size = 0;
        uint8_t* const object = tape_test_write(paths.source, test->source, strlen(test->source)) ? tape_test_objects(&paths, test->name, &size) : NULL;
        const uint64_t first = object != NULL ? tape_test_function_size(object, size, "first") : 0;
        const uint64_t second = object != NULL ? tape_test_function_size(object, size, "second") : 0;
        const bool passed = first != 0 && first == second;
        if (object != NULL && !passed)
        {
            fprintf(stderr, "test-tape: %s: `first` is %llu bytes and `second` %llu\n", test->name, (unsigned long long)first, (unsigned long long)second);
        }
        free(object);
        ok = ok && passed;
        ordered += passed;
    }
    // A symbol's visibility in the object: `hidden` and `internal` are STV_HIDDEN (as clang writes `internal`), anything
    // else the default, and all three are global. A `nodebug` function that isn't static is compiled where it stands,
    // with the default (its flag once shared protected's bit).
    if (started)
    {
        static const char source[] =
            "__attribute__((visibility(\"internal\"))) extern long inside(long v);\n"
            "long inside(long v) { return v + 1; }\n"
            "__attribute__((visibility(\"hidden\"))) long unseen(long v) { return v + 2; }\n"
            "__attribute__((visibility(\"default\"))) long plain(long v) { return v + 3; }\n"
            "__attribute__((visibility(\"protected\"))) long guarded(long v) { return v + 4; }\n"
            "extern __typeof(plain) also __attribute__((weak, alias(\"plain\")));\n"
            "long relabeled(long v) __asm__(\"relabeled_symbol\");\n"
            "long relabeled(long v) { return v + 5; }\n"
            "__attribute__((alias(\"relabeled_symbol\"))) long by_label(long v);\n"
            "__attribute__((nodebug)) long traced(long v) { return v + 6; }\n"
            "long run(long x) { return inside(x) + unseen(x) + plain(x) + guarded(x) + also(x) + by_label(x) + traced(x); }\n";
        uint64_t size = 0;
        uint8_t* const object = tape_test_write(paths.source, source, sizeof(source) - 1u) ? tape_test_objects(&paths, "symbols' visibility", &size) : NULL;
        Elf64_Sym inside;
        Elf64_Sym unseen;
        Elf64_Sym plain;
        Elf64_Sym guarded;
        Elf64_Sym also;
        Elf64_Sym relabeled;
        Elf64_Sym by_label;
        Elf64_Sym traced;
        const bool found = object != NULL && tape_test_function_symbol(object, size, "inside", &inside) && tape_test_function_symbol(object, size, "unseen", &unseen) && tape_test_function_symbol(object, size, "plain", &plain) &&
                           tape_test_function_symbol(object, size, "guarded", &guarded) && tape_test_function_symbol(object, size, "also", &also) && tape_test_function_symbol(object, size, "relabeled_symbol", &relabeled) &&
                           tape_test_function_symbol(object, size, "by_label", &by_label) && tape_test_function_symbol(object, size, "traced", &traced);
        // (An alias is its symbol's place, size and section under another name, weak where it says so; the name it
        // gives is the object's, an asm label's here, and the attribute may stand before the declaration's type.)
        const bool passed = found && ELF64_ST_VISIBILITY(inside.st_other) == STV_HIDDEN && ELF64_ST_VISIBILITY(unseen.st_other) == STV_HIDDEN && ELF64_ST_VISIBILITY(plain.st_other) == STV_DEFAULT &&
                            ELF64_ST_VISIBILITY(guarded.st_other) == STV_PROTECTED && ELF64_ST_BIND(inside.st_info) == STB_GLOBAL && ELF64_ST_BIND(unseen.st_info) == STB_GLOBAL &&
                            ELF64_ST_BIND(plain.st_info) == STB_GLOBAL && ELF64_ST_BIND(guarded.st_info) == STB_GLOBAL && ELF64_ST_BIND(also.st_info) == STB_WEAK && also.st_value == plain.st_value &&
                            also.st_size == plain.st_size && also.st_shndx == plain.st_shndx && by_label.st_value == relabeled.st_value && by_label.st_size == relabeled.st_size &&
                            ELF64_ST_BIND(by_label.st_info) == STB_GLOBAL && ELF64_ST_VISIBILITY(traced.st_other) == STV_DEFAULT && ELF64_ST_BIND(traced.st_info) == STB_GLOBAL &&
                            tape_test_call(object, size, "symbols' visibility", 10, 94);
        if (object != NULL && !passed)
        {
            fprintf(stderr, "test-tape: symbols' visibility: %s\n", found ? "a symbol's visibility, binding or place is not what its attributes say" : "a function has no symbol");
        }
        free(object);
        ok = ok && passed;
    }
    // weakref (#4245): weakrefs of a static function, of a global one (weakref beside alias), of a static object
    // through its address, of two names (the first is the one), of a function defined after a static declaration
    // and an extern one, compared with null; and a static alias of a static tentative object. The run's 2101713 is
    // clang's at -O0, at -O2 with -fwrapv and under its undefined-behaviour sanitizer. A weakref's name has no symbol
    // of its own: its uses are the target's.
    if (started)
    {
        static const char source[] =
            "static long local_target(long v) { return v + 3; }\n"
            "long global_target(long v) { return v * 2; }\n"
            "static long storage = 5;\n"
            "static long call_local(long) __attribute__((weakref(\"local_target\")));\n"
            "static long call_global(long) __attribute__((weakref, alias(\"global_target\")));\n"
            "static long view __attribute__((weakref(\"storage\")));\n"
            "static long counter;\n"
            "static long counter_copy __attribute__((alias(\"counter\")));\n"
            "static long twice(long) __attribute__((weakref(\"local_target\"), weakref(\"global_target\")));\n"
            "static long later(long);\n"
            "extern long later(long) __attribute__((weakref(\"defined_later\")));\n"
            "long defined_later(long v) { return v - 1; }\n"
            "long run(long x)\n"
            "{\n"
            "    long (*p)(long) = call_global;\n"
            "    long *where = &view;\n"
            "    *where += x;\n"
            "    counter_copy = x * 7;\n"
            "    return call_local(x) + p(x) * 10 + storage * 100 + counter * 1000 + twice(x) * 10000 + later(x) * 100000 + (call_local != 0) * 1000000;\n"
            "}\n";
        uint64_t size = 0;
        uint8_t* const object = tape_test_write(paths.source, source, sizeof(source) - 1u) ? tape_test_objects(&paths, "weakref", &size) : NULL;
        Elf64_Sym symbol;
        const bool unnamed = object != NULL && tape_test_named_symbols(object, size, "call_local", &symbol) == 0 && tape_test_named_symbols(object, size, "call_global", &symbol) == 0 &&
                             tape_test_named_symbols(object, size, "view", &symbol) == 0 && tape_test_named_symbols(object, size, "twice", &symbol) == 0 &&
                             tape_test_named_symbols(object, size, "later", &symbol) == 0;
        const bool passed = unnamed && tape_test_call(object, size, "weakref", 10, 2101713);
        if (object != NULL && !passed)
        {
            fprintf(stderr, "test-tape: weakref: %s\n", unnamed ? "the run's result" : "a weakref's name has a symbol");
        }
        free(object);
        ok = ok && passed;
    }
    // weakref's symbols (#4245): weakrefs of names the unit doesn't define are one weak undefined symbol a name (two
    // weakrefs of one, an object's), a name the unit also refers to by a declaration of its own is a global one, and
    // an unused weakref's name has none, as clang's object has them.
    if (started)
    {
        static const char source[] =
            "static long helper(long) __attribute__((weakref(\"weak_helper\")));\n"
            "static long helper_again(long) __attribute__((weakref(\"weak_helper\")));\n"
            "static long data __attribute__((weakref(\"weak_data\")));\n"
            "static long direct_ref(long) __attribute__((weakref(\"strong_helper\")));\n"
            "long strong_helper(long);\n"
            "static long unused(long) __attribute__((weakref(\"never_named\")));\n"
            "long use(long x) { return helper(x) + helper_again(x) + data + direct_ref(x) + strong_helper(x) + (helper != 0); }\n";
        uint64_t size = 0;
        uint8_t* const object = tape_test_write(paths.source, source, sizeof(source) - 1u) ? tape_test_objects(&paths, "weakref's symbols", &size) : NULL;
        Elf64_Sym weak_helper;
        Elf64_Sym weak_data;
        Elf64_Sym strong_helper;
        Elf64_Sym other;
        const bool passed = object != NULL && tape_test_named_symbols(object, size, "weak_helper", &weak_helper) == 1 && tape_test_named_symbols(object, size, "weak_data", &weak_data) == 1 &&
                            tape_test_named_symbols(object, size, "strong_helper", &strong_helper) == 1 && tape_test_named_symbols(object, size, "never_named", &other) == 0 &&
                            tape_test_named_symbols(object, size, "helper", &other) == 0 && tape_test_named_symbols(object, size, "data", &other) == 0 &&
                            ELF64_ST_BIND(weak_helper.st_info) == STB_WEAK && weak_helper.st_shndx == SHN_UNDEF && ELF64_ST_BIND(weak_data.st_info) == STB_WEAK &&
                            weak_data.st_shndx == SHN_UNDEF && ELF64_ST_BIND(strong_helper.st_info) == STB_GLOBAL && strong_helper.st_shndx == SHN_UNDEF;
        if (object != NULL && !passed)
        {
            fprintf(stderr, "test-tape: weakref's symbols: a symbol's binding, place or count is not clang's\n");
        }
        free(object);
        ok = ok && passed;
    }
    // [[gnu::weakref]] (#4245): the C23 spelling before specifiers and after a declarator's name, its first named
    // entry of a repeated list the one, as the GNU spelling's above. The run's 26431713 is clang's at -O0 and -O2.
    if (started)
    {
        static const char source[] =
            "static long local_target(long v) { return v + 3; }\n"
            "long global_target(long v) { return v * 2; }\n"
            "static long storage = 5;\n"
            "[[gnu::weakref(\"local_target\")]] static long call_local(long);\n"
            "[[gnu::weakref(\"global_target\")]] static long call_global(long);\n"
            "static long view [[gnu::weakref(\"storage\")]];\n"
            "[[gnu::weakref(\"local_target\"), gnu::weakref(\"global_target\")]] static long twice(long);\n"
            "static long after_name [[gnu::weakref(\"local_target\")]] (long);\n"
            "static long below [[gnu::weakref(\"storage\")]];\n"
            "long run(long x)\n"
            "{\n"
            "    long (*p)(long) = call_global;\n"
            "    long *w = &view;\n"
            "    *w += x;\n"
            "    return call_local(x) + p(x) * 10 + storage * 100 + twice(x) * 10000 + after_name(x) * 100000 + below * 1000000 + (call_local != 0) * 10000000;\n"
            "}\n";
        uint64_t size = 0;
        uint8_t* const object = tape_test_write(paths.source, source, sizeof(source) - 1u) ? tape_test_objects(&paths, "[[gnu::weakref]]", &size) : NULL;
        const bool passed = object != NULL && tape_test_call(object, size, "[[gnu::weakref]]", 10, 26431713);
        if (object != NULL && !passed)
        {
            fprintf(stderr, "test-tape: [[gnu::weakref]]: the run's result\n");
        }
        free(object);
        ok = ok && passed;
    }
    // #pragma weak (#4248): a name made weak before its declaration and after one, an object's tentative definition,
    // aliases of a function declared after their pragma and by their pragma alone, an object's alias declared again
    // after its clone, and pragmas clang and the full pipeline pass over. The run's 86 is clang's at -O0, at -O2 and
    // under its undefined-behaviour sanitizer; the alias is called before its clone is made, where it is one function.
    if (started)
    {
        static const char source[] =
            "#pragma weak early = later_target\n"
            "#pragma weak flagged\n"
            "#pragma tool_marker hint(3)\n"
            "#pragma GCC unknown_option on\n"
            "_Pragma(\"tool_region begin\")\n"
            "long early(long v);\n"
            "long call_early(long v) { return early(v); }\n"
            "long later_target(long v) { return v + 1; }\n"
            "long flagged(long v) { return v + 2; }\n"
            "long declared(long v);\n"
            "#pragma weak declared\n"
            "long declared(long v) { return v + 3; }\n"
            "long target(long v) { return v + 4; }\n"
            "#pragma weak implicit = target\n"
            "long value = 40;\n"
            "#pragma weak value_alias = value\n"
            "extern long value_alias;\n"
            "long tentative;\n"
            "#pragma weak tentative\n"
            "long run(long x)\n"
            "{\n"
            "    tentative = x;\n"
            "    return call_early(x) + flagged(x) + declared(x) + value_alias + tentative;\n"
            "}\n";
        uint64_t size = 0;
        uint8_t* const object = tape_test_write(paths.source, source, sizeof(source) - 1u) ? tape_test_objects(&paths, "#pragma weak", &size) : NULL;
        Elf64_Sym early;
        Elf64_Sym later_target;
        Elf64_Sym flagged;
        Elf64_Sym declared;
        Elf64_Sym target;
        Elf64_Sym implicit;
        const bool found = object != NULL && tape_test_function_symbol(object, size, "early", &early) && tape_test_function_symbol(object, size, "later_target", &later_target) &&
                           tape_test_function_symbol(object, size, "flagged", &flagged) && tape_test_function_symbol(object, size, "declared", &declared) &&
                           tape_test_function_symbol(object, size, "target", &target) && tape_test_function_symbol(object, size, "implicit", &implicit);
        const bool passed = found && ELF64_ST_BIND(early.st_info) == STB_WEAK && early.st_value == later_target.st_value && early.st_size == later_target.st_size &&
                            ELF64_ST_BIND(later_target.st_info) == STB_GLOBAL && ELF64_ST_BIND(flagged.st_info) == STB_WEAK && ELF64_ST_BIND(declared.st_info) == STB_WEAK &&
                            ELF64_ST_BIND(target.st_info) == STB_GLOBAL && ELF64_ST_BIND(implicit.st_info) == STB_WEAK && implicit.st_value == target.st_value &&
                            implicit.st_shndx == target.st_shndx && tape_test_call(object, size, "#pragma weak", 10, 86);
        if (object != NULL && !passed)
        {
            fprintf(stderr, "test-tape: #pragma weak: %s\n", found ? "a symbol's binding or place is not what its pragma says" : "a function has no symbol");
        }
        free(object);
        ok = ok && passed;
    }
    // #pragma weak aliases named twice by objects' clones (#4248): clang emits the alias of the clone it made first (at
    // the pragma where the target was declared, or else at the target's declaration) and passes over the other, whose
    // target need not be defined. The symbols' places and the run's 46 are clang's (at -O0, at -O2 and under its
    // undefined-behaviour sanitizer).
    if (started)
    {
        static const char source[] =
            "long early = 7;\n"
            "#pragma weak alias = late\n"
            "#pragma weak alias = early\n"
            "long late = 9;\n"
            "long target = 20;\n"
            "extern long missing;\n"
            "#pragma weak second = target\n"
            "#pragma weak second = missing\n"
            "long run(long x)\n"
            "{\n"
            "    return x + early + late + target;\n"
            "}\n";
        uint64_t size = 0;
        uint8_t* const object = tape_test_write(paths.source, source, sizeof(source) - 1u) ? tape_test_objects(&paths, "#pragma weak aliases named twice", &size) : NULL;
        Elf64_Sym early;
        Elf64_Sym alias;
        Elf64_Sym target;
        Elf64_Sym second;
        const bool found = object != NULL && tape_test_typed_symbol(object, size, "early", STT_OBJECT, &early) && tape_test_typed_symbol(object, size, "alias", STT_OBJECT, &alias) &&
                           tape_test_typed_symbol(object, size, "target", STT_OBJECT, &target) && tape_test_typed_symbol(object, size, "second", STT_OBJECT, &second);
        const bool passed = found && ELF64_ST_BIND(alias.st_info) == STB_WEAK && alias.st_value == early.st_value && alias.st_shndx == early.st_shndx &&
                            ELF64_ST_BIND(second.st_info) == STB_WEAK && second.st_value == target.st_value && second.st_shndx == target.st_shndx &&
                            tape_test_call(object, size, "#pragma weak aliases named twice", 10, 46);
        if (object != NULL && !passed)
        {
            fprintf(stderr, "test-tape: #pragma weak aliases named twice: %s\n", found ? "an alias isn't at the target clang chose" : "an object has no symbol");
        }
        free(object);
        ok = ok && passed;
    }
    // #pragma weak aliases their clones declare (#4248): a name nothing declared before its clone is the clone's, of
    // its target's type and kind, which the unit uses and declares again; a declaration of its own of another type that
    // nothing uses gives way to the target's; and a target an alias attribute defines. The symbols and the run's 61 are
    // clang's (at -O0, at -O2 and under its undefined-behaviour sanitizer).
    if (started)
    {
        static const char source[] =
            "long function(long v) { return v + 5; }\n"
            "#pragma weak call = function\n"
            "long array[2] = { 3, 4 };\n"
            "#pragma weak data = array\n"
            "long (*saved)(long) = call;\n"
            "long (*saved_array)[2] = &data;\n"
            "_Static_assert(sizeof(data) == sizeof(array), \"the clone has the target's type\");\n"
            "extern long data[2];\n"
            "long call(long v);\n"
            "long object = 6;\n"
            "extern int other;\n"
            "#pragma weak other = object\n"
            "long implementation(long v) { return v * 2; }\n"
            "long attributed(long v);\n"
            "#pragma weak relayed = attributed\n"
            "long attributed(long v) __attribute__((alias(\"implementation\")));\n"
            "long run(long x)\n"
            "{\n"
            "    return call(x) + saved(x) + data[0] + (*saved_array)[1] + array[1] + relayed(x);\n"
            "}\n";
        uint64_t size = 0;
        uint8_t* const object = tape_test_write(paths.source, source, sizeof(source) - 1u) ? tape_test_objects(&paths, "#pragma weak clones", &size) : NULL;
        Elf64_Sym function;
        Elf64_Sym call;
        Elf64_Sym array;
        Elf64_Sym data;
        Elf64_Sym target;
        Elf64_Sym other;
        Elf64_Sym implementation;
        Elf64_Sym relayed;
        const bool found = object != NULL && tape_test_function_symbol(object, size, "function", &function) && tape_test_function_symbol(object, size, "call", &call) &&
                           tape_test_typed_symbol(object, size, "array", STT_OBJECT, &array) && tape_test_typed_symbol(object, size, "data", STT_OBJECT, &data) &&
                           tape_test_typed_symbol(object, size, "object", STT_OBJECT, &target) && tape_test_typed_symbol(object, size, "other", STT_OBJECT, &other) &&
                           tape_test_function_symbol(object, size, "implementation", &implementation) && tape_test_function_symbol(object, size, "relayed", &relayed);
        const bool passed = found && ELF64_ST_BIND(call.st_info) == STB_WEAK && call.st_value == function.st_value && call.st_size == function.st_size &&
                            ELF64_ST_BIND(data.st_info) == STB_WEAK && data.st_value == array.st_value && data.st_shndx == array.st_shndx && data.st_size == 16u &&
                            ELF64_ST_BIND(other.st_info) == STB_WEAK && other.st_value == target.st_value && other.st_shndx == target.st_shndx && other.st_size == 8u &&
                            ELF64_ST_BIND(relayed.st_info) == STB_WEAK && relayed.st_value == implementation.st_value && relayed.st_size == implementation.st_size &&
                            tape_test_call(object, size, "#pragma weak clones", 10, 61);
        if (object != NULL && !passed)
        {
            fprintf(stderr, "test-tape: #pragma weak clones: %s\n", found ? "an alias isn't its target's, or the run isn't clang's" : "a symbol is missing or of another kind");
        }
        free(object);
        ok = ok && passed;
    }
    // Asm labels that spell the name of another symbol of the unit (#4620): a function's before and after its definition, a
    // labeled definition called by its label, a static function's and a static object's (clang's local symbols, the
    // call resolved in place), an object's, and two tentative objects of one type. Each name is one symbol of the
    // object, and a declaration's own name none; the symbols and the run's 72496 are clang's (at -O0, at -O2 and
    // under its undefined-behaviour sanitizer).
    if (started)
    {
        static const char source[] =
            "long target(long x) { return x + 1; }\n"
            "extern long first(long) __asm__(\"target\");\n"
            "extern long second(long) __asm__(\"later\");\n"
            "static long tripled(long x) { return x * 3; }\n"
            "extern long third(long) __asm__(\"tripled\");\n"
            "long labeled(long x) __asm__(\"named\");\n"
            "long labeled(long x) { return x + 100; }\n"
            "long named(long);\n"
            "long value = 5;\n"
            "extern long alias_value __asm__(\"value\");\n"
            "static long local_value = 11;\n"
            "extern long alias_local __asm__(\"local_value\");\n"
            "long counted[4] __asm__(\"common_one\");\n"
            "long common_one[4];\n"
            "long (*pointer)(long) = first;\n"
            "long run(long x)\n"
            "{\n"
            "    counted[0] = 2;\n"
            "    common_one[3] = 7;\n"
            "    alias_value += 1;\n"
            "    return first(x) + second(x) * 2 + third(x) + named(x) + alias_value * 10 + value + alias_local * 3 + local_value + pointer(x) +\n"
            "           common_one[0] * 1000 + counted[3] * 10000 + target(x) + labeled(x) + tripled(1);\n"
            "}\n"
            "long later(long x) { return x * 5; }\n";
        static const char* const once[] = { "target", "later", "tripled", "named", "value", "local_value", "common_one", "pointer", "run" };
        static const char* const none[] = { "first", "second", "third", "labeled", "alias_value", "alias_local", "counted" };
        uint64_t size = 0;
        uint8_t* const object = tape_test_write(paths.source, source, sizeof(source) - 1u) ? tape_test_objects(&paths, "asm labels of the unit's symbols", &size) : NULL;
        bool single = object != NULL;
        Elf64_Sym named;
        for (uint32_t i = 0; i < sizeof(once) / sizeof(once[0]) && single; i += 1)
        {
            single = tape_test_named_symbols(object, size, once[i], &named) == 1u;
        }
        for (uint32_t i = 0; i < sizeof(none) / sizeof(none[0]) && single; i += 1)
        {
            single = tape_test_named_symbols(object, size, none[i], &named) == 0u;
        }
        Elf64_Sym tripled;
        Elf64_Sym common;
        const bool found = single && tape_test_function_symbol(object, size, "tripled", &tripled) && tape_test_typed_symbol(object, size, "common_one", STT_OBJECT, &common);
        const bool passed = found && ELF64_ST_BIND(tripled.st_info) == STB_LOCAL && common.st_size == 32u && tape_test_call(object, size, "asm labels of the unit's symbols", 10, 72496);
        if (object != NULL && !passed)
        {
            fprintf(stderr, "test-tape: asm labels of the unit's symbols: %s\n", single ? "a symbol isn't clang's, or the run isn't" : "a name isn't one symbol of the object");
        }
        free(object);
        ok = ok && passed;
    }
    // #pragma GCC visibility (#4248): each function takes the visibility pushed where it is declared first (hidden,
    // protected, default), an attribute's over it, and a later declaration inherits it; a static function stays local.
    // The symbols' visibilities and the run's 106 are clang's (at -O0, at -O2 and under its undefined-behaviour
    // sanitizer).
    if (started)
    {
        static const char source[] =
            "#pragma GCC visibility push(hidden)\n"
            "long hidden_function(long v) { return v + 1; }\n"
            "long inherited(long v);\n"
            "#pragma GCC visibility push(protected)\n"
            "long protected_function(long v) { return v + 2; }\n"
            "#pragma GCC visibility push(default)\n"
            "long default_function(long v) { return v + 3; }\n"
            "#pragma GCC visibility pop\n"
            "long explicit_function(long v) __attribute__((visibility(\"default\")));\n"
            "long explicit_function(long v) { return v + 4; }\n"
            "#pragma GCC visibility pop\n"
            "static long local_function(long v) { return v + 5; }\n"
            "long hidden_value = 6;\n"
            "#pragma GCC visibility pop\n"
            "long inherited(long v) { return v + 7; }\n"
            "long plain_function(long v) { return v + 8; }\n"
            "long run(long x)\n"
            "{\n"
            "    return hidden_function(x) + inherited(x) + protected_function(x) + default_function(x) + explicit_function(x) + local_function(x) + hidden_value + plain_function(x);\n"
            "}\n";
        static const struct
        {
            const char* name;
            uint8_t visibility;
        } expected[] = {
            { "hidden_function", STV_HIDDEN },
            { "inherited", STV_HIDDEN },
            { "protected_function", STV_PROTECTED },
            { "default_function", STV_DEFAULT },
            { "explicit_function", STV_DEFAULT },
            { "plain_function", STV_DEFAULT },
            { "run", STV_DEFAULT },
        };
        uint64_t size = 0;
        uint8_t* const object = tape_test_write(paths.source, source, sizeof(source) - 1u) ? tape_test_objects(&paths, "#pragma GCC visibility", &size) : NULL;
        bool passed = object != NULL;
        for (uint32_t i = 0; i < sizeof(expected) / sizeof(expected[0]) && passed; i += 1)
        {
            Elf64_Sym symbol;
            passed = tape_test_function_symbol(object, size, expected[i].name, &symbol) && ELF64_ST_VISIBILITY(symbol.st_other) == expected[i].visibility &&
                     ELF64_ST_BIND(symbol.st_info) == STB_GLOBAL;
            if (!passed)
            {
                fprintf(stderr, "test-tape: #pragma GCC visibility: %s's symbol isn't global with its visibility\n", expected[i].name);
            }
        }
        Elf64_Sym local;
        passed = passed && tape_test_function_symbol(object, size, "local_function", &local) && ELF64_ST_BIND(local.st_info) == STB_LOCAL &&
                 ELF64_ST_VISIBILITY(local.st_other) == STV_DEFAULT && tape_test_call(object, size, "#pragma GCC visibility", 10, 106);
        free(object);
        ok = ok && passed;
    }
    // The local name, the initial NUL and the STT_FILE symbol's name before it (the source's last component, #4738) fill
    // one string-table page exactly. The global starts on the next page.
    if (started)
    {
        const char* const slash = strrchr(paths.source, '/');
        const uint32_t file_bytes = (uint32_t)strlen(slash != NULL ? slash + 1 : paths.source) + 1u;
        char name[BUSTER_TAPE_PAGE - 1u];
        memset(name, 'l', sizeof(name) - 1u - file_bytes);
        name[sizeof(name) - 1u - file_bytes] = 0;
        char source[2u * BUSTER_TAPE_PAGE + 128u];
        const int length = snprintf(source, sizeof(source), "static long %s(long x) { return x + 3; }\nlong run(long x) { return %s(x); }\n", name, name);
        const bool written = length > 0 && (size_t)length < sizeof(source) && tape_test_write(paths.source, source, (uint64_t)length);
        uint64_t size = 0;
        uint8_t* const object = written ? tape_test_objects(&paths, "symbol names across pages", &size) : NULL;
        Elf64_Sym local;
        Elf64_Sym global;
        const bool passed = object != NULL && tape_test_function_symbol(object, size, name, &local) && local.st_name == 1u + file_bytes &&
                            tape_test_function_symbol(object, size, "run", &global) && global.st_name == BUSTER_TAPE_PAGE &&
                            tape_test_call(object, size, "symbol names across pages", 5, 8);
        if (!passed)
        {
            fprintf(stderr, "test-tape: the local and global names did not span string-table pages as expected\n");
        }
        free(object);
        ok = ok && passed;
    }
    if (started)
    {
        ok = tape_test_search(&paths, directory) && ok;
        ok = tape_test_lazy(&paths, directory) && ok;
        ok = tape_test_lazy_debug(&paths, directory) && ok;
        ok = tape_test_nodebug_system(&paths, directory) && ok;
        ok = tape_test_reports(directory) && ok;
        ok = tape_test_file_name(&paths) && ok;
        ok = tape_test_forced_file_name(&paths) && ok;
    }
    if (started && ok)
    {
        static const char source[] =
            "unsigned char arena[65536] __attribute__((aligned(256))) = {0};\n"
            "unsigned long allzero[] = { 0, 0, 0 }; int counter = 5; int *address = &counter;\n"
            "extern unsigned char named[8192] __attribute__((section(\".rodata\"))); unsigned char named[8192] = {0};\n"
            "unsigned char tail[33] = { [32] = 9 }; union F { double d; unsigned long u; };\n"
            "union F minus = { .d = -0.0 };\n"
            "long run(long x) { static unsigned char second[4096] = {0};\n"
            "  if (((unsigned long)arena & 255) || arena[65535] || second[4095] || named[8191] || address != &counter) return -1;\n"
            "  arena[65535] = x; second[4095] = x + 1; allzero[2] += x;\n"
            "  return arena[65535] + second[4095] + allzero[2] + *address + tail[32] + (minus.u >> 63); }\n";
        uint64_t size = 0;
        uint8_t* const object = tape_test_write(paths.source, source, sizeof(source) - 1u) ? tape_test_objects(&paths, "zero initialized storage", &size) : NULL;
        const bool passed = object != NULL && size >= 8192u && size < 65536u && tape_test_call(object, size, "zero initialized storage", 7, 37);
        if (!passed)
        {
            fprintf(stderr, "test-tape: zero initialized storage was materialized or loaded incorrectly\n");
        }
        free(object);
        ok = ok && passed;
    }
    // Trigraphs: where they are replaced a unit with one is left, wherever it lies in a block of 64 bytes and at the
    // text's last bytes; a `??` that starts none, and any unit where they aren't replaced, is compiled.
    for (uint32_t k = 0; k < 140 && started && ok; k += 1)
    {
        // (Each written as two strings: this file has no trigraph of its own.)
        static const char* const endings[] = { "?" "?=", "?" "?/", "?" "?'", "?" "?(", "?" "?)", "?" "?!", "?" "?<", "?" "?>", "?" "?-", "?" "?" "?=", "?" "?x", "? ?=", "?=?", "?" "?" };
        char text[512];
        const char* const ending = endings[k % (sizeof(endings) / sizeof(endings[0]))];
        const bool has_one = k % (sizeof(endings) / sizeof(endings[0])) < 10u;
        // The trigraph in a comment `k` bytes long before it, the unit's code after; and as the text's last bytes.
        const bool last = k % 5u == 4u;
        int length = snprintf(text, sizeof(text), last ? "long run(long x) { return x + 1; }\n/*%*s" : "/*%*s", (int)k, "");
        length += snprintf(text + length, sizeof(text) - (size_t)length, last ? "%s" : "%s */\nlong run(long x) { return x + 1; }\n", ending);
        for (uint32_t replaced = 0; replaced < 2 && ok; replaced += 1)
        {
            const char* bail = NULL;
            tape_test_trigraphs = replaced != 0;
            const int status = tape_test_write(paths.source, text, (uint64_t)length) ? tape_test_compile(&paths, 0, 0, &bail) : -1;
            tape_test_trigraphs = false;
            // (A comment that the text's end leaves open is refused either way.)
            const bool left = replaced != 0 && has_one;
            const bool passed = left ? status == 1 && bail != NULL && strcmp(bail, "a trigraph") == 0 : last ? status == 1 : status == 0;
            if (!passed)
            {
                fprintf(stderr, "test-tape: trigraphs %s, `%s` after %u bytes%s: the path answered %d (%s)\n", replaced != 0 ? "replaced" : "kept", ending, k, last ? " at the text's end" : "", status, bail != NULL ? bail : "no reason");
            }
            ok = ok && passed;
        }
    }
    // Line comments, a mask of the lexer's blocks (#3743): comments of 0 to 139 bytes from one place in their line, so
    // that a comment's end (and a splice's backslash, and the space before its newline) falls at every place in a
    // block of 64 bytes, then one of 37 bytes from each of 64 places; what a comment's bytes may hold keeps the way of
    // the events: a splice carries it on to the next line, a `/*` in it opens nothing, a `*/` in it closes nothing, a
    // carriage return ends no line, the text's end ends it; a backslash with a space before its newline is clang's
    // splice, which the path leaves. In a directive's line too. The comments of 0 to 69 bytes and the 64 places once
    // more have a function after them, so that the text's end, an event, is in no block of theirs: their blocks are
    // the runs of plain blocks' (front_lex_plain), the others the general loop's.
    static const char padding[] = "long pad(long y)\n{\n    return y * 3 + y * 5 + y * 7 + y * 11 + y * 13 + y * 17 + y * 19 + y * 23 + y * 29 + y * 31;\n}\n";
    for (uint32_t step = 0; step < 140u + 128u && started && ok; step += 1)
    {
        const uint32_t k = step < 140u ? step : 37u;
        const int indent = step < 140u ? 0 : (int)((step - 140u) % 64u);
        const char* const after = step < 70u || step >= 140u + 64u ? padding : "";
        // (A Doxygen command, quotes, a `#`, a slash, bytes past ASCII: none of them is an event inside a comment.)
        static const char pad_bytes[] = "\\brief a 'quoted\" #x @`$ x/y \xc3\xa9 ";
        static const struct
        {
            const char* opening;  // the comment's first bytes, after `long y = x; `
            const char* closing;  // after the comment's `k` bytes, before its line's newline
            const char* after;    // the lines after it, before `return y;`
            int64_t added;        // what run adds to its argument
        } shapes[] = {
            { "//", "", "    y += 1;\n", 1 },
            { "//", " \\", "    y += 1;\n", 0 },
            { "//", "\\\r", "    y += 1;\n", 0 },
            { "//", " /* opens nothing", "    y += 1;\n    // nor does */ close\n", 1 },
            { "//*", "", "    y += 1;\n    // */\n", 1 },
            { "///", " */ closes nothing", "    y += 1;\n", 1 },
            { "//", "\r", "    y += 1;\r\n", 1 },
            { "/* a // in a block comment", " */ y += 1;", "", 1 },
        };
        static const struct
        {
            const char* closing;  // after the comment's `k` bytes, in `#define ADD 1 //`'s line
            const char* after;    // the line after it
        } directives[] = {
            { "", "" },
            { " \\", " + 10\n" },
            { " /* in a directive's comment", "" },
        };
        char pad[160];
        for (uint32_t i = 0; i < k; i += 1)
        {
            pad[i] = pad_bytes[i % (sizeof(pad_bytes) - 1u)];
        }
        // (Not a backslash last: the shapes say where a splice is.)
        if (k != 0 && pad[k - 1u] == '\\')
        {
            pad[k - 1u] = ' ';
        }
        pad[k] = 0;
        const uint32_t shape_count = (uint32_t)(sizeof(shapes) / sizeof(shapes[0]));
        const uint32_t directive_count = (uint32_t)(sizeof(directives) / sizeof(directives[0]));
        for (uint32_t s = 0; s < shape_count + directive_count + 2u && ok; s += 1)
        {
            char text[1024];
            int length = 0;
            int64_t expected = 6;
            const char* reason = NULL;
            if (s < shape_count)
            {
                length = snprintf(text, sizeof(text), "long run(long x)\n{\n%*slong y = x; %s%s%s\n%s    return y;\n}\n%s", indent, "", shapes[s].opening, pad, shapes[s].closing, shapes[s].after, after);
                expected = 5 + shapes[s].added;
            }
            else if (s < shape_count + directive_count)
            {
                length = snprintf(text, sizeof(text), "%*s#define ADD 1 //%s%s\n%slong run(long x)\n{\n    return x + ADD;\n}\n%s", indent, "", pad, directives[s - shape_count].closing, directives[s - shape_count].after, after);
            }
            else if (s == shape_count + directive_count)
            {
                // At the text's end, with no newline after it.
                length = snprintf(text, sizeof(text), "long run(long x)\n{\n    return x + 1;\n}\n%*s//%s", indent, "", pad);
            }
            else
            {
                length = snprintf(text, sizeof(text), "long run(long x)\n{\n%*slong y = x; //%s \\ \n    y += 1;\n    return y;\n}\n%s", indent, "", pad, after);
                reason = "a backslash and its newline apart";
            }
            const char* bail = NULL;
            const bool written = tape_test_write(paths.source, text, (uint64_t)length);
            int status = -1;
            uint64_t size = 0;
            uint8_t* object = NULL;
            if (written && reason != NULL)
            {
                status = tape_test_compile(&paths, 0, 0, &bail);
            }
            else if (written)
            {
                // (At the windows' sizes too: a call whose budget ends inside a comment settles it first.)
                object = tape_test_objects(&paths, "a line comment", &size);
                status = object != NULL ? 0 : 1;
            }
            const bool passed = reason != NULL ? status == 1 && bail != NULL && strcmp(bail, reason) == 0 : object != NULL && tape_test_call(object, size, "a line comment", 5, expected);
            if (!passed)
            {
                fprintf(stderr, "test-tape: a line comment of %u bytes %d into its line, its shape %u%s: the path answered %d (%s)\n", k, indent, s, after[0] != 0 ? ", a function after it" : "", status, bail != NULL ? bail : "no reason");
            }
            free(object);
            ok = ok && passed;
        }
    }
    // A header with #pragma once included by two names, its own and a symbolic link's: the second is the same file by
    // its device and inode, among the files with #pragma once (#3743), and is not read again (its struct and function
    // twice would be the unit's error).
    if (started && ok)
    {
        char header[600];
        char link[600];
        const int source_length = (int)strlen(paths.source) - 2;
        const int header_length = snprintf(header, sizeof(header), "%.*s_once.h", source_length, paths.source);
        const int link_length = snprintf(link, sizeof(link), "%.*s_link.h", source_length, paths.source);
        static const char header_text[] = "#pragma once\nstruct once_pair { long a; long b; };\nstatic long once_twice(long x) { return x * 2; }\n";
        const char* const slash = strrchr(header, '/');
        const char* const name = slash != NULL ? slash + 1 : header;
        const char* const link_slash = strrchr(link, '/');
        const char* const link_name = link_slash != NULL ? link_slash + 1 : link;
        char text[1600];
        const int length = snprintf(text, sizeof(text), "#include \"%s\"\n#include \"%s\"\nlong run(long x)\n{\n    struct once_pair p = { x, 1 };\n    return once_twice(p.a) + p.b;\n}\n", name, link_name);
        (void)unlink(link);
        bool passed = header_length > 0 && (size_t)header_length < sizeof(header) && link_length > 0 && (size_t)link_length < sizeof(link) && length > 0 && (size_t)length < sizeof(text) &&
                      tape_test_write(header, header_text, sizeof(header_text) - 1u) && symlink(header, link) == 0 && tape_test_write(paths.source, text, (uint64_t)length);
        uint64_t size = 0;
        uint8_t* const object = passed ? tape_test_objects(&paths, "a header with #pragma once by two names", &size) : NULL;
        passed = object != NULL && tape_test_call(object, size, "a header with #pragma once by two names", 5, 11);
        if (!passed)
        {
            fprintf(stderr, "test-tape: a header with #pragma once included by its name and a symbolic link's: the path failed\n");
        }
        free(object);
        (void)unlink(link);
        (void)unlink(header);
        ok = ok && passed;
    }
    // #4248: a header included after a #pragma GCC poison whose object-like and function-like macros name the poisoned
    // name: a header's #define is read lazily (front_define_lazy), which a poison turns off, so that the line is lexed
    // and the name found there, clang's error.
    if (started && ok)
    {
        char header[600];
        const int source_length = (int)strlen(paths.source) - 2;
        const int header_length = snprintf(header, sizeof(header), "%.*s_poison.h", source_length, paths.source);
        static const char header_text[] = "#define LATE poisoned_name\n#define LATE_CALL(a) (poisoned_name + (a))\n";
        const char* const slash = strrchr(header, '/');
        const char* const name = slash != NULL ? slash + 1 : header;
        char text[800];
        const int length = snprintf(text, sizeof(text), "#pragma GCC poison poisoned_name\n#include \"%s\"\nlong run(long x)\n{\n    return x;\n}\n", name);
        bool passed = header_length > 0 && (size_t)header_length < sizeof(header) && length > 0 && (size_t)length < sizeof(text) && tape_test_write(header, header_text, sizeof(header_text) - 1u) &&
                      tape_test_write(paths.source, text, (uint64_t)length);
        const char* bail = NULL;
        const int status = passed ? tape_test_compile(&paths, 0, 0, &bail) : 0;
        passed = passed && status == 1 && bail != NULL && strstr(bail, "poisoned, read from a file after the pragma") != NULL;
        if (!passed)
        {
            fprintf(stderr, "test-tape: a header's macros naming a name #pragma GCC poison poisoned: the path answered %d (%s)\n", status, bail != NULL ? bail : "no reason");
        }
        (void)unlink(header);
        ok = ok && passed;
    }
    // #4381: forty headers with #pragma once (past the first table's half-full point, so it grows), and a symbolic link
    // to the seventh included last: the same file by its device and inode, among them, and not read again (its static
    // function twice would be the unit's error). run sums the forty functions.
    if (started && ok)
    {
        const int source_length = (int)strlen(paths.source) - 2;
        char header[600];
        char link[600];
        char text[16384];
        uint64_t length = 0;
        bool passed = source_length > 0;
        const uint32_t count = 40u;
        for (uint32_t k = 0; passed && k < count; k += 1)
        {
            char body[160];
            const int header_length = snprintf(header, sizeof(header), "%.*s_many_%u.h", source_length, paths.source, k);
            const int body_length = snprintf(body, sizeof(body), "#pragma once\nstatic long once_many_%u(long x)\n{\n    return x + %u;\n}\n", k, k);
            passed = header_length > 0 && (size_t)header_length < sizeof(header) && body_length > 0 && tape_test_write(header, body, (uint64_t)body_length);
            const char* const slash = strrchr(header, '/');
            const int line = snprintf(text + length, sizeof(text) - length, "#include \"%s\"\n", slash != NULL ? slash + 1 : header);
            passed = passed && line > 0 && (size_t)line < sizeof(text) - length;
            length += passed ? (uint64_t)line : 0u;
        }
        const int link_length = snprintf(link, sizeof(link), "%.*s_many_link.h", source_length, paths.source);
        const int seventh_length = snprintf(header, sizeof(header), "%.*s_many_7.h", source_length, paths.source);
        (void)unlink(link);
        passed = passed && link_length > 0 && (size_t)link_length < sizeof(link) && seventh_length > 0 && symlink(header, link) == 0;
        const char* const link_slash = strrchr(link, '/');
        const int include_length = passed ? snprintf(text + length, sizeof(text) - length, "#include \"%s\"\n", link_slash != NULL ? link_slash + 1 : link) : 0;
        passed = passed && include_length > 0 && (size_t)include_length < sizeof(text) - length;
        length += passed ? (uint64_t)include_length : 0u;
        const int body_length = passed ? snprintf(text + length, sizeof(text) - length, "long run(long x)\n{\n    long total = 0;\n") : 0;
        passed = passed && body_length > 0 && (size_t)body_length < sizeof(text) - length;
        length += passed ? (uint64_t)body_length : 0u;
        for (uint32_t k = 0; passed && k < count; k += 1)
        {
            const int line = snprintf(text + length, sizeof(text) - length, "    total += once_many_%u(x);\n", k);
            passed = line > 0 && (size_t)line < sizeof(text) - length;
            length += passed ? (uint64_t)line : 0u;
        }
        const int tail_length = passed ? snprintf(text + length, sizeof(text) - length, "    return total;\n}\n") : 0;
        passed = passed && tail_length > 0 && (size_t)tail_length < sizeof(text) - length;
        length += passed ? (uint64_t)tail_length : 0u;
        passed = passed && tape_test_write(paths.source, text, length);
        uint64_t size = 0;
        uint8_t* const object = passed ? tape_test_objects(&paths, "forty headers with #pragma once and a link", &size) : NULL;
        // run(3): the sum of x + k over k below forty, 780 + 120.
        passed = object != NULL && tape_test_call(object, size, "forty headers with #pragma once and a link", 3, 900);
        if (!passed)
        {
            fprintf(stderr, "test-tape: forty headers with #pragma once, and a symbolic link to one of them included last: the path failed\n");
        }
        free(object);
        (void)unlink(link);
        for (uint32_t k = 0; k < count; k += 1)
        {
            (void)snprintf(header, sizeof(header), "%.*s_many_%u.h", source_length, paths.source, k);
            (void)unlink(header);
        }
        ok = ok && passed;
    }
    // A line comment the general loop opens (a block comment before it in its block is the general loop's) and the
    // runs of plain blocks go on with, from the block after (#3743): its rest, letters, must be no name. After 0 to 69
    // bytes of indentation, so that the comment crosses a block's end at every place; a function after it.
    for (uint32_t k = 0; k < 70u && started && ok; k += 1)
    {
        static const char letters[] = "cccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccc";
        char text[512];
        const int length = snprintf(text, sizeof(text), "long run(long x)\n{\n%*slong y = x; /* a */ // %s\n    y += 1;\n    return y;\n}\n%s", (int)k, "", letters, padding);
        uint64_t size = 0;
        uint8_t* const object = tape_test_write(paths.source, text, (uint64_t)length) ? tape_test_objects(&paths, "a line comment the plain blocks go on with", &size) : NULL;
        const bool passed = object != NULL && tape_test_call(object, size, "a line comment the plain blocks go on with", 5, 6);
        if (!passed)
        {
            fprintf(stderr, "test-tape: a line comment the general loop opens, after %u bytes of indentation, a run of plain blocks going on with it: the path failed\n", k);
        }
        free(object);
        ok = ok && passed;
    }
    // Digraphs, which the lexer's runs of plain blocks find as front_digraph does (#3743): each of `<:`, `:>`, `<%`,
    // `%>` and `%:` after 0 to 69 bytes of indentation, so that it falls at every place of a block of 64 bytes and
    // across a block's end, is refused; a ':' and a '%' that start none (`?:`, a remainder, a '<' before a space) at
    // the same places are compiled. A function follows, so that the text's end, an event, is in no block of theirs:
    // the general way would find the digraph there.
    for (uint32_t k = 0; k < 70u && started && ok; k += 1)
    {
        static const char* const digraphs[] = { "<:", ":>", "<%", "%>", "%:" };
        for (uint32_t d = 0; d <= sizeof(digraphs) / sizeof(digraphs[0]) && ok; d += 1)
        {
            const bool plain = d == sizeof(digraphs) / sizeof(digraphs[0]);
            char text[512];
            const int length = plain ? snprintf(text, sizeof(text), "long run(long x)\n{\n%*sreturn x< 9?x%%7:-x %%5 +4;\n}\n%s", (int)k, "", padding)
                                     : snprintf(text, sizeof(text), "long run(long x)\n{\n%*sreturn x %s 1;\n}\n%s", (int)k, "", digraphs[d], padding);
            const char* bail = NULL;
            uint64_t size = 0;
            uint8_t* object = NULL;
            int status = -1;
            if (tape_test_write(paths.source, text, (uint64_t)length))
            {
                status = tape_test_compile(&paths, 0, 0, &bail);
                object = plain && status == 0 ? tape_test_read(paths.object, &size) : NULL;
            }
            const bool passed = plain ? object != NULL && tape_test_call(object, size, "a ':' and a '%' that start no digraph", 4, 4) && tape_test_call(object, size, "a ':' and a '%' that start no digraph", 12, 2)
                                      : status == 1 && bail != NULL && strcmp(bail, "a digraph") == 0;
            if (!passed)
            {
                fprintf(stderr, "test-tape: %s%s after %u bytes of indentation: the path answered %d (%s)\n", plain ? "no digraph" : "the digraph ", plain ? "" : digraphs[d], k, status, bail != NULL ? bail : "no reason");
            }
            free(object);
            ok = ok && passed;
        }
    }
    uint32_t generated = 0;
    if (ok)
    {
        const uint64_t capacity = (uint64_t)BUSTER_TAPE_TEST_FUNCTIONS * 640u + 4096u;
        char* const text = (char*)malloc((size_t)capacity);
        static const int64_t arguments[2] = { 3, -1234567 };
        for (uint32_t a = 0; a < 2 && ok && text != NULL; a += 1)
        {
            int64_t expected = 0;
            const uint64_t length = tape_test_generate(text, capacity, arguments[a], &expected);
            uint64_t size = 0;
            // (The windows of one token would take a minute for this unit; the cases above cover them. The unit is
            // large enough for its tables' spans to be of huge pages: once the way that asks, once the other.)
            const char* bail = NULL;
            uint8_t* object = NULL;
            tape_huge_way_forced = BUSTER_TAPE_HUGE_ASK;
            if (tape_test_write(paths.source, text, length) && tape_test_compile(&paths, 0, 0, &bail) == 0)
            {
                object = tape_test_read(paths.object, &size);
            }
            uint64_t other_size = 0;
            tape_huge_way_forced = BUSTER_TAPE_HUGE_PLAIN;
            uint8_t* const other = object != NULL && tape_test_compile(&paths, 333, 47, &bail) == 0 ? tape_test_read(paths.object, &other_size) : NULL;
            tape_huge_way_forced = BUSTER_TAPE_HUGE_NONE;
            const bool same = other != NULL && other_size == size && memcmp(other, object, (size_t)size) == 0;
            if (!same)
            {
                fprintf(stderr, "test-tape: the generated unit: %s\n", object == NULL ? (bail != NULL ? bail : "it did not compile") : "its object depends on the windows' size or on how its spans get their pages");
            }
            const bool passed = same && tape_test_call(object, size, "the generated unit", arguments[a], expected);
            free(other);
            free(object);
            ok = ok && passed;
            generated += passed;
        }
        if (text == NULL)
        {
            fprintf(stderr, "test-tape: no memory for the generated unit\n");
            ok = false;
        }
        free(text);
    }
    bool censused = false;
    if (ok)
    {
        const uint64_t capacity = (uint64_t)BUSTER_TAPE_TEST_CENSUS_FUNCTIONS * 320u + 4096u;
        char* const text = (char*)malloc((size_t)capacity);
        int64_t expected = 0;
        const uint64_t length = text != NULL ? tape_test_census_unit(text, capacity, -77, &expected) : 0;
        const char* bail = NULL;
        uint64_t size = 0;
        uint8_t* const object = text != NULL && tape_test_write(paths.source, text, length) && tape_test_compile(&paths, 0, 0, &bail) == 0 ? tape_test_read(paths.object, &size) : NULL;
        if (object == NULL)
        {
            fprintf(stderr, "test-tape: the census's unit: %s\n", text == NULL ? "no memory" : (bail != NULL ? bail : "it did not compile"));
        }
        censused = object != NULL && tape_test_call(object, size, "the census's unit", -77, expected);
        free(object);
        free(text);
        ok = ok && censused;
    }
    if (ok)
    {
        const uint64_t capacity = (uint64_t)BUSTER_TAPE_TEST_CENSUS_PLACES * 3u * 320u + 32768u;
        char* const text = (char*)malloc((size_t)capacity);
        const uint64_t length = text != NULL ? tape_test_census_rules_unit(text, capacity) : 0;
        const char* bail = NULL;
        uint64_t size = 0;
        uint8_t* const object = text != NULL && tape_test_write(paths.source, text, length) && tape_test_compile(&paths, 0, 0, &bail) == 0 ? tape_test_read(paths.object, &size) : NULL;
        if (object == NULL)
        {
            fprintf(stderr, "test-tape: the census's rules: %s\n", text == NULL ? "no memory" : (bail != NULL ? bail : "the unit did not compile"));
        }
        censused = object != NULL && tape_test_census_rules_check(object, size);
        free(object);
        free(text);
        ok = ok && censused;
    }
    // The tables that grow, in units of small main files: their spans are of base pages, and a grown table of a huge
    // page or more takes huge pages the way the compile does (#3743). The identifier table grows three times, from its
    // block in the front's heap to 65,536 slots in a span of its own, then in place to 131,072 and 262,144 (#4371), for
    // the 111,110 names that macros paste. The tape grows past its first room of 49,152 tokens: the generator holds a
    // local array's initializer of 40,000 elements, about 80,000 tokens, to count it. Each unit is compiled at the
    // path's windows and at others, each way of huge pages and none: every object the same. (No windows of one token:
    // each refill would scan the held tokens again.)
    uint32_t grew = 0;
    if (ok)
    {
        static const struct
        {
            const char* name;
            const char* source;
            int64_t argument;
            int64_t expected;
        } units[] = {
            {
                .name = "an identifier table grown three times",
                .source = "#define L0(p) p##0, p##1, p##2, p##3, p##4, p##5, p##6, p##7, p##8, p##9,\n"
                          "#define L1(p) L0(p##0) L0(p##1) L0(p##2) L0(p##3) L0(p##4) L0(p##5) L0(p##6) L0(p##7) L0(p##8) L0(p##9)\n"
                          "#define L2(p) L1(p##0) L1(p##1) L1(p##2) L1(p##3) L1(p##4) L1(p##5) L1(p##6) L1(p##7) L1(p##8) L1(p##9)\n"
                          "#define L3(p) L2(p##0) L2(p##1) L2(p##2) L2(p##3) L2(p##4) L2(p##5) L2(p##6) L2(p##7) L2(p##8) L2(p##9)\n"
                          "#define L4(p) L3(p##0) L3(p##1) L3(p##2) L3(p##3) L3(p##4) L3(p##5) L3(p##6) L3(p##7) L3(p##8) L3(p##9)\n"
                          "enum names { L4(n) names_count };\n"
                          "long run(long x)\n"
                          "{\n"
                          "    return x + names_count + n31415;\n"
                          "}\n",
                .argument = 5,
                .expected = INT64_C(131420),
            },
            {
                .name = "a tape grown past its first room",
                .source = "#define D(a) a##0, a##1, a##2, a##3, a##4, a##5, a##6, a##7, a##8, a##9,\n"
                          "#define C(a) D(a##0) D(a##1) D(a##2) D(a##3) D(a##4) D(a##5) D(a##6) D(a##7) D(a##8) D(a##9)\n"
                          "#define B(a) C(a##0) C(a##1) C(a##2) C(a##3) C(a##4) C(a##5) C(a##6) C(a##7) C(a##8) C(a##9)\n"
                          "#define A(a) B(a##0) B(a##1) B(a##2) B(a##3) B(a##4) B(a##5) B(a##6) B(a##7) B(a##8) B(a##9)\n"
                          "long run(long x)\n"
                          "{\n"
                          "    int t[] = { A(1) A(2) A(3) A(4) };\n"
                          "    return t[x] + (long)(sizeof(t) / sizeof(t[0]));\n"
                          "}\n",
                .argument = 12345,
                .expected = INT64_C(62345),
            },
            {
                // One expansion of 40,000 tokens, more than a window's buffer of the pipe's at any window size, behind
                // the few tokens of the initializer the generator holds by then.
                .name = "a window grown past its buffer behind held tokens",
                .source = "#define D(a) a##0, a##1, a##2, a##3, a##4, a##5, a##6, a##7, a##8, a##9,\n"
                          "#define C(a) D(a##0) D(a##1) D(a##2) D(a##3) D(a##4) D(a##5) D(a##6) D(a##7) D(a##8) D(a##9)\n"
                          "#define B(a) C(a##0) C(a##1) C(a##2) C(a##3) C(a##4) C(a##5) C(a##6) C(a##7) C(a##8) C(a##9)\n"
                          "#define A(a) B(a##0) B(a##1) B(a##2) B(a##3) B(a##4) B(a##5) B(a##6) B(a##7) B(a##8) B(a##9)\n"
                          "#define E(a) A(a##1) A(a##2)\n"
                          "long run(long x)\n"
                          "{\n"
                          "    int t[] = { 7, 7, 7, E(3) };\n"
                          "    return t[x] + (long)(sizeof(t) / sizeof(t[0]));\n"
                          "}\n",
                .argument = 12345,
                .expected = INT64_C(342345),
            },
        };
        // {the way of huge pages, new tokens a refill, raw tokens a segment}: the last takes none, as a busy host's
        // compile does.
        static const uint32_t runs[][3] = {
            { BUSTER_TAPE_HUGE_ASK, 0, 0 },
            { BUSTER_TAPE_HUGE_PLAIN, 333, 47 },
            { BUSTER_TAPE_HUGE_NONE, 64, 5 },
        };
        for (uint32_t u = 0; u < sizeof(units) / sizeof(units[0]); u += 1)
        {
            const char* bail = NULL;
            uint64_t size = 0;
            uint8_t* object = NULL;
            if (tape_test_write(paths.source, units[u].source, strlen(units[u].source)) && tape_test_compile(&paths, 0, 0, &bail) == 0)
            {
                object = tape_test_read(paths.object, &size);
            }
            bool same = object != NULL;
            if (!same)
            {
                fprintf(stderr, "test-tape: %s: %s\n", units[u].name, bail != NULL ? bail : "it did not compile");
            }
            for (uint32_t r = 0; r < sizeof(runs) / sizeof(runs[0]) && same; r += 1)
            {
                tape_huge_way_forced = (uint8_t)runs[r][0];
                tape_test_avoid_huge_pages = runs[r][0] == BUSTER_TAPE_HUGE_NONE;
                uint64_t other_size = 0;
                uint8_t* const other = tape_test_compile(&paths, runs[r][1], runs[r][2], &bail) == 0 ? tape_test_read(paths.object, &other_size) : NULL;
                same = other != NULL && other_size == size && memcmp(other, object, (size_t)size) == 0;
                if (!same)
                {
                    fprintf(stderr, "test-tape: %s: with windows of %u tokens and segments of %u, %s, the path answered %s and its object differs\n", units[u].name, runs[r][1], runs[r][2],
                            runs[r][0] == BUSTER_TAPE_HUGE_ASK ? "spans that ask for huge pages" : runs[r][0] == BUSTER_TAPE_HUGE_PLAIN ? "spans mapped afresh" : "no huge pages",
                            bail != NULL ? bail : "no reason");
                }
                // The same with the front on a thread of its own: an expansion's tokens grow a window out of its
                // buffer.
                same = same && tape_test_piped(&paths, units[u].name, runs[r][1], runs[r][2], object, size);
                tape_huge_way_forced = BUSTER_TAPE_HUGE_NONE;
                tape_test_avoid_huge_pages = false;
                free(other);
            }
            const bool passed = same && tape_test_call(object, size, units[u].name, units[u].argument, units[u].expected);
            free(object);
            ok = ok && passed;
            grew += passed;
        }
    }
    // An initializer the generator holds across windows: 3,000 elements written out, about 6,000 tokens, which the
    // generator keeps to count them. With the front on a thread of its own they are more than a window's buffer has
    // room for before it, so the generator reads copies. Then the pipe's bound on what the generator holds made
    // 4,096 tokens: the generator stops the front's thread and leaves the unit, at the path's windows (the first is
    // more than the bound) and at small ones (the held tokens come to it while the front is at work).
    enum
    {
        TAPE_TEST_HELD_ELEMENTS = 3000,
        TAPE_TEST_TABLE_ENTRIES = 1500,
    };
    char* const generated_text = ok ? (char*)malloc(4096u + (size_t)TAPE_TEST_HELD_ELEMENTS * 8u + (size_t)TAPE_TEST_TABLE_ENTRIES * 64u) : NULL;
    ok = ok && generated_text != NULL;
    if (ok)
    {
        const char* const name = "an initializer held across windows";
        char* const text = generated_text;
        int length = snprintf(text, 64, "long run(long x)\n{\n    int t[] = {\n");
        for (uint32_t i = 0; i < TAPE_TEST_HELD_ELEMENTS; i += 1)
        {
            length += snprintf(text + length, 16, "%u,%s", i, i % 8u == 7u ? "\n" : " ");
        }
        length += snprintf(text + length, 128, "};\n    return t[x] + (long)(sizeof(t) / sizeof(t[0]));\n}\n");
        uint64_t size = 0;
        uint8_t* const object = tape_test_write(paths.source, text, (uint64_t)length) ? tape_test_objects(&paths, name, &size) : NULL;
        ok = object != NULL && tape_test_call(object, size, name, 5, 5 + TAPE_TEST_HELD_ELEMENTS);
        free(object);
        for (uint32_t r = 0; r < 2 && ok && tape_pipe_two_cpus(); r += 1)
        {
            const char* bail = NULL;
            tape_pipe_scratch_forced = 4096;
            tape_test_pipe = true;
            const int status = tape_test_compile(&paths, r == 0 ? 0 : 64, r == 0 ? 0 : 5, &bail);
            tape_test_pipe = false;
            tape_pipe_scratch_forced = 0;
            ok = status == 1 && bail != NULL && strcmp(bail, "more tokens held than a window takes") == 0 && access(paths.object, F_OK) != 0;
            if (!ok)
            {
                fprintf(stderr, "test-tape: %s, more than the pipe's bound: the path answered %d (%s)\n", name, status, bail != NULL ? bail : "no reason");
            }
        }
    }
    // The front's tables of strings and numbers grown several times through a unit, 1,500 literals of each: with the
    // front on a thread of its own a growth moves a table while the generator reads tokens of windows before it,
    // through the places those windows were published with.
    if (ok)
    {
        const char* const name = "strings and numbers whose tables grow through the unit";
        char* const text = generated_text;
        int length = snprintf(text, 64, "static const char* const names[] = {\n");
        for (uint32_t i = 0; i < TAPE_TEST_TABLE_ENTRIES; i += 1)
        {
            length += snprintf(text + length, 48, "    \"string number %u\",\n", i);
        }
        length += snprintf(text + length, 64, "};\nstatic const double values[] = {\n");
        for (uint32_t i = 0; i < TAPE_TEST_TABLE_ENTRIES; i += 1)
        {
            length += snprintf(text + length, 32, "    %u.5,\n", i);
        }
        length += snprintf(text + length, 128, "};\nlong run(long x)\n{\n    return names[x][14] + (long)values[x + 1000];\n}\n");
        uint64_t size = 0;
        uint8_t* const object = tape_test_write(paths.source, text, (uint64_t)length) ? tape_test_objects(&paths, name, &size) : NULL;
        ok = object != NULL && tape_test_call(object, size, name, 7, '7' + 1007);
        free(object);
    }
    free(generated_text);
    // A body longer than the census reads (BUSTER_TAPE_CENSUS_TOKENS) refills the window inside it, and the front's
    // windows end before a directive's line: a block's floating-point pragmas then start a window, past the `{` the
    // refill let go. Their place is read back by the refill's answer (tape_cc_block_start, #4248), at the path's
    // windows and with the front on a thread of its own. (Windows of a few tokens would take minutes here.)
    enum
    {
        TAPE_TEST_LONG_FILLER = BUSTER_TAPE_CENSUS_TOKENS + 1024u,
        TAPE_TEST_LONG_BLOCKS = 3000,
    };
    const char* const long_line = "#pragma STDC FP_CONTRACT ON\n";
    char* const long_text = ok ? (char*)malloc(256u + (size_t)TAPE_TEST_LONG_FILLER * 2u + (size_t)TAPE_TEST_LONG_BLOCKS * (16u + 8u * strlen(long_line))) : NULL;
    ok = ok && long_text != NULL;
    if (ok)
    {
        const char* const name = "floating-point pragmas at a block's start where a window starts";
        uint64_t length = (uint64_t)snprintf(long_text, 64, "long run(long x)\n{\n");
        for (uint32_t i = 0; i < TAPE_TEST_LONG_FILLER; i += 1)
        {
            long_text[length] = ';';
            long_text[length + 1u] = i % 32u == 31u ? '\n' : ' ';
            length += 2u;
        }
        for (uint32_t i = 0; i < TAPE_TEST_LONG_BLOCKS; i += 1)
        {
            length += (uint64_t)snprintf(long_text + length, 8, "{\n");
            for (uint32_t k = 0; k < 8u; k += 1)
            {
                length += (uint64_t)snprintf(long_text + length, 64, "%s", long_line);
            }
            length += (uint64_t)snprintf(long_text + length, 16, "x += 1;\n}\n");
        }
        length += (uint64_t)snprintf(long_text + length, 32, "return x;\n}\n");
        const uint32_t before = tape_block_starts_kept;
        const char* bail = NULL;
        const int status = tape_test_write(paths.source, long_text, length) ? tape_test_compile(&paths, 0, 0, &bail) : -1;
        uint64_t size = 0;
        uint8_t* const object = status == 0 ? tape_test_read(paths.object, &size) : NULL;
        if (object == NULL)
        {
            fprintf(stderr, "test-tape: %s: the path answered %d (%s)\n", name, status, bail != NULL ? bail : "no reason");
        }
        else if (tape_block_starts_kept == before)
        {
            fprintf(stderr, "test-tape: %s: no pragma started a window\n", name);
        }
        ok = object != NULL && tape_block_starts_kept != before && tape_test_call(object, size, name, 5, 5 + TAPE_TEST_LONG_BLOCKS) &&
             tape_test_piped(&paths, name, 0, 0, object, size);
        free(object);
    }
    free(long_text);
    // A unit that ends in its first window, compiled with the front on a thread of its own as asked, starts no
    // thread: its one window is filled on the compile's own thread, as one thread fills it (tape_pipe_refill), and no
    // window is taken from the front's, to the one thread's object. At windows of a token the unit, a function a
    // window, goes on past the windows the generator fills itself (BUSTER_TAPE_PIPE_ALONE_WINDOWS, of which it has
    // more) and starts the thread, as it does where the thread is forced.
    if (ok && tape_pipe_two_cpus())
    {
        const char* const name = "a unit of one window, piped";
        static const char text[] = "long one(long x)\n{\n    return x + 1;\n}\nlong two(long x)\n{\n    return x + 2;\n}\n"
                                   "long three(long x)\n{\n    return x + 3;\n}\nlong four(long x)\n{\n    return x + 4;\n}\n"
                                   "long five(long x)\n{\n    return x + 5;\n}\nlong six(long x)\n{\n    return x + 6;\n}\n"
                                   "long seven(long x)\n{\n    return x + 7;\n}\nlong eight(long x)\n{\n    return x + 8;\n}\n"
                                   "long nine(long x)\n{\n    return x + 9;\n}\nlong ten(long x)\n{\n    return x + 10;\n}\n"
                                   "long run(long x)\n{\n    return one(x) + two(x) + three(x) + four(x) + five(x) - six(x) - seven(x) - eight(x) - nine(x) - ten(x) + x * 8 + 1;\n}\n";
        _Static_assert(BUSTER_TAPE_PIPE_ALONE_WINDOWS < 11u, "the unit's functions outnumber the windows the generator fills itself");
        static const struct
        {
            uint32_t tokens;
            bool forced;
            uint32_t started;
        } runs[] = {
            { 0, false, 0 },
            { 1, false, 1 },
            { 0, true, 1 },
        };
        uint64_t size = 0;
        uint8_t* const object = tape_test_write(paths.source, text, sizeof(text) - 1u) ? tape_test_objects(&paths, name, &size) : NULL;
        ok = object != NULL && tape_test_call(object, size, name, 5, 16);
        for (uint32_t r = 0; r < sizeof(runs) / sizeof(runs[0]) && ok; r += 1)
        {
            const char* bail = NULL;
            uint64_t piped_size = 0;
            tape_test_pipe = true;
            tape_test_pipe_thread = runs[r].forced;
            const int status = tape_test_compile(&paths, runs[r].tokens, runs[r].tokens, &bail);
            tape_test_pipe_thread = false;
            tape_test_pipe = false;
            uint8_t* const piped = status == 0 ? tape_test_read(paths.object, &piped_size) : NULL;
            const bool same = piped != NULL && piped_size == size && memcmp(piped, object, (size_t)size) == 0;
            const uint32_t started = tape_test_pipe_ways[BUSTER_TAPE_PIPE_STARTED];
            const uint32_t taken = tape_test_pipe_ways[BUSTER_TAPE_PIPE_IN_PLACE] + tape_test_pipe_ways[BUSTER_TAPE_PIPE_ROOM] + tape_test_pipe_ways[BUSTER_TAPE_PIPE_COPIED];
            ok = same && started == runs[r].started && (runs[r].started != 0 || taken == 0);
            if (!ok)
            {
                fprintf(stderr, "test-tape: %s: at %s windows%s the compile answered %d (%s), started %u threads for %u expected and took %u windows from the front's thread%s\n", name, runs[r].tokens == 0 ? "the path's" : "a token's",
                        runs[r].forced ? " with the thread forced" : "", status, bail != NULL ? bail : "no reason", started, runs[r].started, taken, same ? "" : "; its object differs");
            }
            free(piped);
        }
        free(object);
    }
    // Every way the pipe's generator takes a window was taken (c_tape_pipe.c): where the tests may run on one CPU
    // alone no compile was piped, and the note below says so.
    const bool piped = tape_pipe_two_cpus();
    for (uint32_t way = 0; way < BUSTER_TAPE_PIPE_WAYS && ok && piped; way += 1)
    {
        ok = tape_test_pipe_total[way] != 0;
        if (!ok)
        {
            fprintf(stderr, "test-tape: no piped compile %s\n", way == BUSTER_TAPE_PIPE_IN_PLACE ? "took a window in place" : way == BUSTER_TAPE_PIPE_ROOM ? "took a window behind kept tokens in its buffer" :
                    way == BUSTER_TAPE_PIPE_COPIED ? "took a window as a copy" : way == BUSTER_TAPE_PIPE_GROWN ? "took a window that the front had grown" : "started the front's thread");
        }
    }
    // The driver's order (c_checker_driver.c, #3820): a plain -c goes to the path first, and a unit it reads and leaves
    // goes to the full pipeline, which writes the dependency rule where one is wanted too (the path writes one of a
    // unit it compiles); --no-tape sends it to the full pipeline alone. -g goes to the path as a plain -c does (#4262),
    // --tape or not. The unit is one the path leaves and the full pipeline compiles: an asm statement whose
    // template moves to another section, which the path doesn't place (#4247).
    bool driver = false;
    if (ok && main_source_command_pooled != NULL)
    {
        static const char source[] = "long run(long x)\n{\n    __asm__ volatile(\".pushsection .rodata.tape_test\\n.byte 1\\n.popsection\\n\\tnop; xchg %r11, %r11; nop\");\n    return x + 1;\n}\n";
        static const struct
        {
            const char* name;
            const char* option;
            bool rule;
            bool debug;
            uint32_t tape_lines;
            const char* tape_word;
        } runs[] = {
            { "a plain -c", NULL, false, false, 1, "inline assembly" },
            { "--no-tape", "--no-tape", false, false, 0, NULL },
            { "-MD", NULL, true, false, 1, "inline assembly" },
            { "-g", NULL, false, true, 1, "inline assembly" },
            { "--tape -g", "--tape", false, true, 1, "inline assembly" },
            { "--no-tape -g", "--no-tape", false, true, 0, NULL },
            { "-gline-tables-only", "-gline-tables-only", false, false, 1, "inline assembly" },
        };
        char tape_log[sizeof(paths.source) + 16];
        char rule[sizeof(paths.source) + 16];
        snprintf(tape_log, sizeof(tape_log), "%s.tape.log", paths.source);
        snprintf(rule, sizeof(rule), "%s.d", paths.source);
        driver = tape_test_write(paths.source, source, sizeof(source) - 1u);
        for (uint32_t r = 0; r < sizeof(runs) / sizeof(runs[0]) && driver; r += 1)
        {
            char* arguments[12];
            int count = 0;
            arguments[count++] = (char*)"buster";
            arguments[count++] = (char*)"-c";
            arguments[count++] = (char*)"-w";
            if (runs[r].option != NULL)
            {
                arguments[count++] = (char*)runs[r].option;
            }
            if (runs[r].debug)
            {
                arguments[count++] = (char*)"-g";
            }
            if (runs[r].rule)
            {
                arguments[count++] = (char*)"-MD";
                arguments[count++] = (char*)"-MF";
                arguments[count++] = rule;
            }
            arguments[count++] = paths.source;
            arguments[count++] = (char*)"-o";
            arguments[count++] = paths.object;
            arguments[count] = NULL;
            (void)unlink(paths.object);
            (void)unlink(tape_log);
            (void)unlink(rule);
            const int status = tape_test_driver(arguments, count, tape_log);
            uint64_t size = 0;
            uint8_t* const object = tape_test_read(paths.object, &size);
            const bool by_full = object != NULL && memmem(object, (size_t)size, "buster tape", 11) == NULL;
            bool tape_word = false;
            const uint32_t tape_lines = tape_test_log_lines(tape_log, runs[r].tape_word, &tape_word);
            const bool rule_written = !runs[r].rule || access(rule, F_OK) == 0;
            const bool passed = status == 0 && by_full && tape_lines == runs[r].tape_lines && tape_word && rule_written;
            if (!passed)
            {
                fprintf(stderr, "test-tape: the driver, %s: status %d, the object %s, %u lines of the tape path's reasons (expected %u%s)%s\n", runs[r].name, status,
                        object == NULL ? "is missing" : by_full ? "is the full pipeline's" : "is the tape path's", tape_lines, runs[r].tape_lines, tape_word ? "" : ", with another reason",
                        rule_written ? "" : ", no dependency rule");
            }
            free(object);
            driver = passed;
        }
        (void)unlink(rule);
        driver = driver && tape_test_popcount_target(&paths, tape_log);
        driver = driver && tape_test_target_features(&paths, tape_log);
        driver = driver && tape_test_warning_errors(&paths, tape_log);
        driver = driver && tape_test_driver_programs(&paths, tape_log);
        driver = driver && tape_test_source_date_epoch(&paths, tape_log);
        driver = driver && tape_test_preserve_most(&paths, tape_log);
        driver = driver && tape_test_naked(&paths, tape_log);
        driver = driver && tape_test_cpu_supports(&paths, tape_log);
        driver = driver && tape_test_no_builtin(&paths, tape_log);
        driver = driver && tape_test_library_builtins(&paths, tape_log);
        driver = driver && tape_test_attributes(&paths, tape_log);
        driver = driver && tape_test_utf8_strings(&paths, tape_log);
        driver = driver && tape_test_literals(&paths, tape_log);
        driver = driver && tape_test_unreached(&paths, tape_log);
        driver = driver && tape_test_contraction(&paths, tape_log);
        driver = driver && tape_test_gate_options(&paths, tape_log);
        driver = driver && tape_test_standard_streams(tape_log);
        driver = driver && tape_test_preprocessed(tape_log);
        driver = driver && tape_test_output_links(tape_log);
        driver = driver && tape_test_object_details(&paths, tape_log);
        driver = driver && tape_test_cleanup_exceptions(&paths, tape_log);
        driver = driver && tape_test_symbol_rules(&paths, tape_log);
        driver = driver && tape_test_layout_options(&paths, tape_log);
        driver = driver && tape_test_abi_layout(&paths, tape_log);
        driver = driver && tape_test_sections(&paths, tape_log);
        driver = driver && tape_test_cf_protection(&paths, tape_log);
        driver = driver && tape_test_patchable(&paths, tape_log);
        driver = driver && tape_test_asm_labels(&paths, tape_log);
        driver = driver && tape_test_stack_protector(&paths, tape_log, cross_check);
        driver = driver && tape_test_stack_clash(&paths, tape_log);
        driver = driver && tape_test_old_standards(&paths, tape_log);
        driver = driver && tape_test_keywords(&paths, tape_log);
        driver = driver && tape_test_show_includes(tape_log);
        driver = driver && tape_test_lane_library_builtins(tape_log);
        driver = driver && tape_test_dependency_rules(&paths, tape_log);
        driver = driver && tape_test_array_alignment(&paths, tape_log);
        driver = driver && tape_test_lean_outputs(&paths, tape_log);
        driver = driver && tape_test_lanes(&paths, tape_log);
        driver = driver && tape_test_command_line_macros(&paths, tape_log);
        driver = driver && tape_test_skipped_nul(&paths, tape_log);
        driver = driver && tape_test_placed_options(&paths, tape_log);
        driver = driver && tape_test_rare_lane(&paths, tape_log);
        driver = driver && tape_test_debug_options(&paths, tape_log);
        ok = ok && driver;
    }
    if (ok)
    {
        ok = tape_test_static_addresses(&paths);
    }
    if (ok && cross_check)
    {
        ok = tape_test_linked(&paths);
    }
    // -g: the same programs with debug information, and the programs that stop at lines they mark.
    uint32_t debugged = 0;
    if (ok)
    {
        debugged = tape_debug_tests(&paths, cross_check);
        ok = debugged != UINT32_MAX;
    }
    (void)unlink(paths.source);
    (void)unlink(paths.object);
    if (ok)
    {
        printf("test-tape: %u programs ran with their frozen results at %u window sizes, %u units were refused, %u pairs of functions kept their size in another order, %u generated units of %u functions ran, and the census's of %u, %u units grew their tables%s\n",
               ran, (uint32_t)(sizeof(tape_test_windows) / sizeof(tape_test_windows[0])) + 1u, refused, ordered, generated, BUSTER_TAPE_TEST_FUNCTIONS, BUSTER_TAPE_TEST_CENSUS_FUNCTIONS, grew,
               driver ? ", the driver checked fallback routing, target-specific popcount, target features, --tape's outputs past its lean arenas and a lane's units" : "");
        if (piped)
        {
            printf("test-tape: with the front on a thread of its own every object and refusal was the same: %llu compiles started %llu threads, and took %llu windows in place, %llu behind kept tokens, %llu as copies, %llu of them grown past their buffers\n",
                   (unsigned long long)tape_test_pipe_compiles, (unsigned long long)tape_test_pipe_total[BUSTER_TAPE_PIPE_STARTED], (unsigned long long)tape_test_pipe_total[BUSTER_TAPE_PIPE_IN_PLACE],
                   (unsigned long long)tape_test_pipe_total[BUSTER_TAPE_PIPE_ROOM], (unsigned long long)tape_test_pipe_total[BUSTER_TAPE_PIPE_COPIED], (unsigned long long)tape_test_pipe_total[BUSTER_TAPE_PIPE_GROWN]);
        }
        else
        {
            printf("test-tape: the tests may run on one CPU alone, where a compile has no thread for its front: the pipe was not tested\n");
        }
        printf("test-tape: the -Wall variant wrote %llu of its %llu compiles (%llu of the %llu with -Wextra's checks), each the plain unit's object\n",
               (unsigned long long)tape_test_wall_written, (unsigned long long)tape_test_wall_compiles, (unsigned long long)tape_test_wall_extra_written,
               (unsigned long long)tape_test_wall_extra_compiles);
        printf("test-tape: %u volatile programs accessed their objects as counted, each access at the object's width%s\n", (uint32_t)(sizeof(tape_test_volatiles) / sizeof(tape_test_volatiles[0])),
               cross_check ? " (and so did clang -O2's objects and the full pipeline's)" : "");
        printf("test-tape: -g: %u programs' objects are the plain ones with debug sections that read as they must%s, %u of them stopped at their marked lines with the frozen objects in scope\n", debugged,
               cross_check ? " (and llvm-dwarfdump --verify agrees)" : "", (uint32_t)(sizeof(tape_debug_cases) / sizeof(tape_debug_cases[0])));
    }
    return ok ? 0 : 1;
}

int run_c_tape_tests(int argc, char** argv)
{
    int result = 0;
    if (argc >= 1 && strcmp(argv[0], "--differential") == 0)
    {
        result = c_paths_differential("test-tape", argc - 1, argv + 1);
    }
    else if (argc >= 1 && strcmp(argv[0], "--assembly") == 0)
    {
        result = c_paths_assembly("test-tape", argc - 1, argv + 1);
    }
    else
    {
        result = run_c_tape_unit_tests(argc, argv);
    }
    return result;
}
