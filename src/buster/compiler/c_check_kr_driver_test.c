// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Original CLI/source/system-policy controls. Clang independently supplies counts, status and the emission barrier.

// The distinct diagnostic fragments whose publication order a fixture checks (#992): a K&R definition's warning
// completes where the definition's checking does, after its body's own diagnostics and the lookahead past its
// closing brace, ahead of the same boundary's deferred and return warnings.
static void check_test_kr_sequence(const char* text, char* sequence, uint32_t capacity)
{
    static const char* const marks[] = {
        "too many braces around scalar initializer",
        "initializer overrides prior initialization",
        "previous initialization is here",
        "treated as a null pointer constant",
        "non-void function does not return a value",
        "without a prototype",
        "too many arguments in call to",
        "implicit declaration of function",
    };
    uint32_t used = 0;
    for (const char* p = text; *p != 0 && used + 1 < capacity; p += 1)
    {
        for (uint32_t m = 0; m < BUSTER_ARRAY_LENGTH(marks); m += 1)
        {
            if (strncmp(p, marks[m], strlen(marks[m])) == 0)
            {
                sequence[used++] = (char)('A' + m);
                break;
            }
        }
    }
    sequence[used] = 0;
}

static void check_test_driver_kr_policy(CheckTest* test, const char* clang, const char* executable, const char* directory, bool lazy)
{
    static const char definition[] = "int f(a)int a;{return a;}\n";
    static const char atomic_definition[] = "int f(a,b,c,p)_Atomic(short) a;_Atomic(unsigned char) b;_Atomic(float) c;_Atomic(int*) p;"
                                            "{return a+b+(int)c+*p;}\nint g(int *p){return f(65539,259,1.25,p);}\n";
    static const char arity[] = "#pragma clang diagnostic ignored \"-Wdeprecated-non-prototype\"\n"
                                "int f(a)int a;{return a;}int g(void){return f(1,2);}\n";
    static const struct
    {
        const char* source;
        const char* first;
        const char* second;
        bool system;
        uint32_t warnings;
        uint32_t errors;
        bool exact;
    } cases[] = {
        { definition, NULL, NULL, false, 1, 0 },
        { atomic_definition, NULL, NULL, false, 1, 0 },
        { atomic_definition, "-Wno-deprecated-non-prototype", NULL, false, 0, 0 },
        { atomic_definition, "-Werror=deprecated-non-prototype", NULL, false, 0, 1 },
        { definition, "-Wno-deprecated-non-prototype", NULL, false, 0, 0 },
        { definition, "-Werror", NULL, false, 0, 1 },
        { definition, "-Werror=deprecated-non-prototype", NULL, false, 0, 1 },
        { definition, "-Werror", "-Wno-error=deprecated-non-prototype", false, 1, 0 },
        { definition, "-Wno-error=deprecated-non-prototype", "-Werror", false, 1, 0 },
        { definition, "-Werror=deprecated-non-prototype", "-Wno-error", false, 0, 1 },
        { definition, "-w", "-Werror=deprecated-non-prototype", false, 0, 0 },
        { definition, "-pedantic-errors", NULL, false, 1, 0 },
        { "#pragma clang diagnostic warning \"-Wdeprecated-non-prototype\"\nint f(a)int a;{return a;}\n", "-Werror", NULL, false, 1, 0 },
        { "#pragma clang diagnostic error \"-Wdeprecated-non-prototype\"\nint f(a)int a;{return a;}\n", "-Wno-deprecated-non-prototype", NULL, false, 0, 1 },
        { definition, NULL, NULL, true, 0, 0 },
        { definition, "-Wsystem-headers", NULL, true, 1, 0 },
        { definition, "-Wsystem-headers", "-Wno-system-headers", true, 0, 0 },
        { definition, "-Wno-system-headers", "-Wsystem-headers", true, 1, 0 },
        { "#pragma clang diagnostic error \"-Wdeprecated-non-prototype\"\nint f(a)int a;{return a;}\n", "-Wsystem-headers", NULL, true, 0, 1 },
        { "int f();int g(void){return f(1);}\n", "-Werror", NULL, false, 0, 1 },
        // #4427: clang merges an identifier-list definition with an enabled library builtin's implicit declaration, and gives
        // it no warning, unless a written file-scope declaration of the name precedes it or the builtin is disabled.
        { "int abs(a)int a;{return a<0?-a:a;}\n", NULL, NULL, false, 0, 0 },
        { "int abs(a)char a;{return a;}\n", NULL, NULL, false, 0, 0 },
        { "extern int abs(a)int a;{return a;}\n", NULL, NULL, false, 0, 0 },
        { "void free(p)void *p;{}\n", NULL, NULL, false, 0, 0 },
        { "int f(void){extern int abs(int);return abs(1);}\nint abs(a)int a;{return a;}\n", NULL, NULL, false, 0, 0 },
        { "int f(void){int abs;return 0;}\nint abs(a)int a;{return a;}\n", NULL, NULL, false, 0, 0 },
        { "int abs(a)int a;{return a;}\nint f(void){return abs(1);}\n", NULL, NULL, false, 0, 0 },
        { "int abs(a)int a;{return a;}\nint abs(int);\n", NULL, NULL, false, 0, 0 },
        { "int abs(a)int a;{return a;}\n", "-Werror", NULL, false, 0, 0 },
        { "int abs(a)int a;{return a;}\n", "-Werror=deprecated-non-prototype", NULL, false, 0, 0 },
        { "int abs(int);\nint abs(a)int a;{return a;}\n", NULL, NULL, false, 1, 0 },
        { "static int abs(a)int a;{return a;}\n", NULL, NULL, false, 1, 0 },
        { "int abs(a)int a;{return a;}\n", "-fno-builtin", NULL, false, 1, 0 },
        { "int abs(a)int a;{return a;}\n", "-ffreestanding", NULL, false, 1, 0 },
        // #4533: a K&R redefinition of a K&R definition keeps its own warning after the redefinition's error, and gives the
        // first definition the declaration form's, under each policy; a library builtin's first, merged definition gets only
        // the latter. Clang's complete text, in its order.
        { "int f(a)int a;{return a;}\nint f(a)int a;{return a;}\n", NULL, NULL, false, 3, 1, true },
        { "int f(a)int a;{return a;}\nint f(a)int a;{return a;}\n", "-Werror=deprecated-non-prototype", NULL, false, 0, 4, true },
        { "int abs(a)int a;{return a;}\nint abs(a)int a;{return a;}\n", NULL, NULL, false, 2, 1, true },
        { "int abs(a)int a;{return a;}\nint abs(a)int a;{return a;}\n", "-Werror", NULL, false, 0, 3, true },
        // #4534: a declaration of an enabled library builtin without a prototype, in a block or at file scope, merges with
        // the builtin's implicit declaration and takes its prototype, so a call through it gets no warning and has its
        // arguments checked against that prototype. A user-named function, a disabled builtin and an incompatible
        // redeclaration keep the call's warning.
        { "int f(void){int abs();return abs(1);}\n", NULL, NULL, false, 0, 0 },
        { "int f(void){extern int abs();return abs(1);}\n", NULL, NULL, false, 0, 0 },
        { "int f(void){int abs();return abs(1);}\n", "-Werror", NULL, false, 0, 0 },
        { "int f(void){void free();free(0);return 0;}\n", NULL, NULL, false, 0, 0 },
        { "int abs();int f(void){return abs(1);}\n", NULL, NULL, false, 0, 0 },
        { "int abs();int f(void){int abs();return abs(1);}\n", NULL, NULL, false, 0, 0 },
        { "int f(void){int abs();return abs(1);}\nint g(void){return abs(2);}\n", NULL, NULL, false, 0, 0 },
        { "int f(void){int abs();return abs(1,2);}\n", NULL, NULL, false, 0, 1 },
        { "int f(void){int mine();return mine(1);}\n", NULL, NULL, false, 1, 0 },
        { "int f(void){int mine();return mine(1);}\n", "-Werror", NULL, false, 0, 1 },
        { "int f(void){int abs();return abs(1);}\n", "-fno-builtin", NULL, false, 1, 0 },
        { "int f(void){int abs();return abs(1);}\n", "-fno-builtin-abs", NULL, false, 1, 0 },
        { "int f(void){int abs();return abs(1);}\n", "-ffreestanding", NULL, false, 1, 0 },
        { "int f(void){long abs();return abs(1);}\n", NULL, NULL, false, 2, 0 },
        // #4536: the merged definition's call keeps clang's too many arguments warning, at the call's `)`, with no flag;
        // its text and place are clang's exactly. A user-named K&R function is the control. (Too few isn't here: clang
        // 23's code generation of abs() crashes.)
        { "int abs(a)int a;{return a;}\nint f(void){return abs(1,2);}\n", NULL, NULL, false, 1, 0, true },
        { "int abs(a)int a;{return a;}\nint f(void){return (abs)(1,2)+(&abs)(3,4);}\n", NULL, NULL, false, 2, 0, true },
        { "int abs(a)int a;{return a;}\nint f(void){return abs(1,2);}\n", "-Werror", NULL, false, 0, 1, true },
        { "int abs(a)int a;{return a;}\nint f(void){return abs(1,2);}\n", "-w", NULL, false, 0, 0, true },
        { "void exit(a)int a;{for(;;);}\nvoid f(void){exit(1,2);}\n", NULL, NULL, false, 1, 0, true },
        { "int mine(a)int a;{return a;}\nint f(void){return mine(1,2);}\n", NULL, NULL, false, 2, 0, true },
        // #992: the body warnings of a K&R definition precede its deprecated-non-prototype warning, which the
        // same boundary's -Wreturn-type follows.
        { "int f(a)int a;{int x={{1}};return x+a;}\n", NULL, NULL, false, 2, 0 },
        { "int f(a)int a;{int b[2]={1,2,[0]=3};return b[0]+a;}\n", NULL, NULL, false, 2, 0 },
        { "struct P{int *q;};struct P g(b)int b;{struct P p={1-1};return p;}\n", NULL, NULL, false, 2, 0 },
        { "struct S{long a,b;};struct S h(c)int c;{int x={{1}};}\n", NULL, NULL, false, 3, 0 },
        { arity, "-Wno-deprecated-non-prototype", NULL, false, 1, 0 },
        { arity, "-Werror", NULL, false, 0, 1 },
        { "#pragma clang diagnostic ignored \"-Wdeprecated-non-prototype\"\nint f(a)int a;{return a;}int g(void){return sizeof((&f)(1,2));}\n", "-Werror", NULL, false, 0, 1 },
        // Keep the fall-through body inside the admitted return-flow subset while retaining a source-only call warning.
        { "#pragma clang diagnostic ignored \"-Wdeprecated-non-prototype\"\nint f(a)int a;{return a;}\n"
          "#pragma clang diagnostic error \"-Wdeprecated-non-prototype\"\nstruct S{long a,b;};struct S g(void){int(*p)()=f;int z=sizeof(p(1));}\n",
          NULL, NULL, false, 1, 1 },
    };
    char source[512];
    char header[512];
    char objects[2][512];
    snprintf(source, sizeof(source), "%s/kr-policy.c", directory);
    snprintf(header, sizeof(header), "%s/kr-policy.h", directory);
    snprintf(objects[0], sizeof(objects[0]), "%s/kr-policy-scalar.o", directory);
    snprintf(objects[1], sizeof(objects[1]), "%s/kr-policy-vector.o", directory);
    for (uint32_t c = 0; c < BUSTER_ARRAY_LENGTH(cases); c += 1)
    {
        const char* unit = cases[c].system ? "#include <kr-policy.h>\n" : cases[c].source;
        const bool ready = parse_test_write(source, unit, strlen(unit)) && parse_test_write(header, cases[c].source, strlen(cases[c].source));
        check_test_expect(test, ready, "K&R policy fixture is written");
        for (uint32_t mode = 0; ready && mode < 2; mode += 1)
        {
            char* expected = NULL;
            char* arguments[16] = { (char*)clang, "-std=gnu17", "-fno-caret-diagnostics", mode == 0 ? "-fsyntax-only" : "-c",
                                    source, "-o", objects[0], "-isystem", (char*)directory };
            uint32_t count = 9;
            if (cases[c].first != NULL)
            {
                arguments[count++] = (char*)cases[c].first;
            }
            if (cases[c].second != NULL)
            {
                arguments[count++] = (char*)cases[c].second;
            }
            const int oracle = check_test_driver_spawn(arguments, &expected);
            const bool deprecated = expected != NULL && strstr(expected, "without a prototype") != NULL;
            const bool arity_warning = expected != NULL && strstr(expected, "too many arguments") != NULL;
            const bool return_warning = expected != NULL && strstr(expected, "non-void function") != NULL;
            char expected_order[64];
            check_test_kr_sequence(expected != NULL ? expected : "", expected_order, sizeof(expected_order));
            check_test_expect(test, oracle == (cases[c].errors != 0) && expected != NULL &&
                              check_test_implicit_count(expected, ": warning:") == cases[c].warnings &&
                              check_test_implicit_count(expected, ": error:") == cases[c].errors &&
                              (cases[c].warnings + cases[c].errors == 0 || deprecated || arity_warning),
                              "Clang establishes the independent K&R policy status and exact counts");
            if (lazy)
            {
                arguments[count++] = "-flazy-system-headers";
            }
            for (uint32_t scalar = 0; scalar < 2; scalar += 1)
            {
                char* actual = NULL;
                arguments[0] = (char*)executable;
                arguments[6] = objects[scalar];
                arguments[count] = scalar == 0 ? "--scalar" : NULL;
                arguments[count + 1] = NULL;
                unlink(objects[scalar]);
                const int status = check_test_driver_spawn(arguments, &actual);
                char description[128];
                snprintf(description, sizeof(description), "K&R policy case %u %s %s matches Clang's status and exact counts", c,
                         scalar == 0 ? "scalar" : "vector", mode == 0 ? "syntax" : "object");
                check_test_expect(test, oracle >= 0 && status == oracle && actual != NULL &&
                                  check_test_implicit_count(actual, ": warning:") == cases[c].warnings &&
                                  check_test_implicit_count(actual, ": error:") == cases[c].errors &&
                                  (strstr(actual, "without a prototype") != NULL) == deprecated &&
                                  (strstr(actual, "too many arguments") != NULL) == arity_warning &&
                                  (strstr(actual, "non-void function") != NULL) == return_warning &&
                                  (!cases[c].exact || (expected != NULL && strcmp(expected, actual) == 0)), description);
                check_test_expect(test, mode == 0 || (access(objects[scalar], F_OK) == 0) == (status == 0),
                                  "K&R warning promotion blocks object publication and permitted warnings retain emission");
                char actual_order[64];
                check_test_kr_sequence(actual != NULL ? actual : "", actual_order, sizeof(actual_order));
                check_test_expect(test, strcmp(expected_order, actual_order) == 0,
                                  "K&R policy case diagnostics publish in Clang's order (#992)");
                free(actual);
            }
            free(expected);
            unlink(objects[0]);
            unlink(objects[1]);
        }
    }
    unlink(source);
    unlink(header);
}

// #4615: a K&R definition merged with a prototype by clang's GNU rule (a written one's or a library builtin's) takes its
// parameters' declared types, which callers through the prototype pass: a float in xmm0 as a float, a char and a short
// as theirs. Buster compiles the definitions and clang the callers, and the program prints what clang's own build does.
static void check_test_driver_kr_merge_abi(CheckTest* test, const char* clang, const char* executable, const char* directory)
{
    static const char definitions[] = "float sqrtf(x) float x; { return x * 2.0f; }\n"
                                      "int g(char, short); int g(c, s) char c; short s; { return c * 1000 + s; }\n"
                                      "double h(float, int); double h(a, b) float a; int b; { return a + b; }\n"
                                      "int k(const char *); int k(s) char *s; { return s[0]; }\n"
                                      "float local(void) { return sqrtf(0.25f) + (float)h(0.5f, 1); }\n";
    static const char callers[] = "int printf(const char *, ...);\nfloat sqrtf(float);\nint g(char, short);\ndouble h(float, int);\n"
                                  "int k(const char *);\nfloat local(void);\n"
                                  "int main(void) { volatile float v = 1.5f; printf(\"%g %d %g %d %g\\n\", sqrtf(v), g(-3, 300), h(2.25f, 3), k(\"A\"), local());"
                                  " return 0; }\n";
    char sources[2][512];
    char objects[2][512];
    char program[512];
    char out[512];
    char err[512];
    snprintf(sources[0], sizeof(sources[0]), "%s/kr-merge-definitions.c", directory);
    snprintf(sources[1], sizeof(sources[1]), "%s/kr-merge-callers.c", directory);
    snprintf(objects[0], sizeof(objects[0]), "%s/kr-merge-definitions.o", directory);
    snprintf(objects[1], sizeof(objects[1]), "%s/kr-merge-callers.o", directory);
    snprintf(program, sizeof(program), "%s/kr-merge", directory);
    snprintf(out, sizeof(out), "%s/kr-merge.out", directory);
    snprintf(err, sizeof(err), "%s/kr-merge.err", directory);
    Arena arena = arena_reserve(1u << 20);
    bool valid = arena.base != NULL && parse_test_write(sources[0], definitions, strlen(definitions)) && parse_test_write(sources[1], callers, strlen(callers));
    char* reference[] = { (char*)clang, "-std=gnu17", "-w", sources[0], sources[1], "-o", program, NULL };
    char* run[] = { program, NULL };
    valid = valid && object_test_run(reference, out, err) == 0 && object_test_run(run, out, err) == 0;
    const String8 expected = valid ? object_test_read_file(&arena, out) : (String8){ 0 };
    valid = valid && expected.pointer != NULL && expected.length != 0 && memcmp(expected.pointer, "3 -2700 5.25 65 2", 17) == 0;
    check_test_expect(test, valid, "Clang establishes the merged K&R definitions' results");
    for (uint32_t scalar = 0; valid && scalar < 2; scalar += 1)
    {
        char* ours[] = { (char*)executable, "-std=gnu17", "-w", "-c", sources[0], "-o", objects[0], scalar == 0 ? "--scalar" : NULL, NULL };
        char* theirs[] = { (char*)clang, "-std=gnu17", "-w", "-c", sources[1], "-o", objects[1], NULL };
        char* link[] = { (char*)clang, objects[0], objects[1], "-o", program, NULL };
        bool ran = object_test_run(ours, out, err) == 0 && object_test_run(theirs, out, err) == 0 && object_test_run(link, out, err) == 0 &&
                   object_test_run(run, out, err) == 0;
        const String8 actual = ran ? object_test_read_file(&arena, out) : (String8){ 0 };
        ran = ran && actual.pointer != NULL && actual.length == expected.length && memcmp(actual.pointer, expected.pointer, expected.length) == 0;
        check_test_expect(test, ran, scalar == 0 ? "scalar merged K&R definitions take their declared parameter types (#4615)" :
                                                   "vector merged K&R definitions take their declared parameter types (#4615)");
    }
    unlink(sources[0]);
    unlink(sources[1]);
    unlink(objects[0]);
    unlink(objects[1]);
    unlink(program);
    unlink(out);
    unlink(err);
    arena_release(&arena);
}
