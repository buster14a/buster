// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The target's refusals of long double and SSE2 register-return shapes (#4744): -mno-80387 refuses a definition's
// direct long double result or parameters and a long double object's evaluated use, -mno-sse2 refuses a double
// register return where the command generates code, both as clang refuses them. Clang is the oracle: complete
// diagnostic lines (with -fno-caret-diagnostics) and failed-or-not status compare, by the tape path and --no-tape
// where code is generated. Include after c_check_label_attribute_driver_test.c (check_test_diagnostic_lines).

static void check_test_driver_target_gate(CheckTest* test, const char* clang, const char* executable, const char* directory)
{
    static const struct
    {
        const char* source;
        const char* flag;
        const char* flag2;
        bool object;
    } fixtures[] =
    {
        { "long double f(long double x){return x+1.0L;}\n", "-mno-80387", NULL, false },
        { "void f(long double x){}\n", "-mno-80387", NULL, false },
        { "long double f(void){return 1.0L;}\n", "-mno-80387", NULL, false },
        { "long double g;\nvoid f(void){ g=1.0L; }\n", "-mno-80387", NULL, false },
        { "void f(void){ long double x=1.0L; x=x+1.0L; }\n", "-mno-80387", NULL, false },
        { "typedef long double LD;\nvoid f(LD x){}\n", "-mno-80387", NULL, false },
        { "typedef long double LD;\nLD f(void){return 1.0L;}\n", "-mno-80387", NULL, false },
        { "long double f(long double x){return x+1.0L;}\n", "-mno-80387", NULL, true },
        { "void f(long double);\nlong double g;\n", "-mno-80387", NULL, false },
        { "void f(void){ long double x; unsigned long n=sizeof(x); (void)n; }\n", "-mno-80387", NULL, false },
        { "int f(int x){return x+1;}\n", "-mno-80387", NULL, false },
        { "double f(double x){return x;}\n", "-mno-80387", NULL, false },
        { "double f(void){return 1.0;}\n", "-mno-sse2", NULL, true },
        { "float f(float x){return x+1.0f;}\n", "-mno-sse2", NULL, true },
        { "double f(void){return 1.0;}\n", "-mno-sse2", NULL, false },
        { "double f(void){return 1.0;}\n", "-mno-sse2", "-msse2", true },
        { "int f(int x){return x+1;}\n", "-mno-sse2", NULL, true },
    };
    char source[PATH_MAX];
    char object[PATH_MAX];
    snprintf(source, sizeof(source), "%s/target-gate.c", directory);
    snprintf(object, sizeof(object), "%s/target-gate.o", directory);
    enum { CAPACITY = 16384 };
    char* expected_lines = malloc(CAPACITY);
    char* actual_lines = malloc(CAPACITY);
    check_test_expect(test, expected_lines != NULL && actual_lines != NULL, "target-gate fixture buffers available");
    for (uint32_t f = 0; expected_lines != NULL && actual_lines != NULL && f < BUSTER_ARRAY_LENGTH(fixtures); f += 1)
    {
        const bool written = parse_test_write(source, fixtures[f].source, strlen(fixtures[f].source));
        char* arguments[16];
        uint32_t used = 0;
        arguments[used++] = (char*)clang;
        arguments[used++] = "-fno-caret-diagnostics";
        if (fixtures[f].object)
        {
            arguments[used++] = "-c";
            arguments[used++] = "-o";
            arguments[used++] = object;
        }
        else
        {
            arguments[used++] = "-fsyntax-only";
        }
        arguments[used++] = (char*)fixtures[f].flag;
        if (fixtures[f].flag2 != NULL)
        {
            arguments[used++] = (char*)fixtures[f].flag2;
        }
        arguments[used++] = source;
        arguments[used] = NULL;
        (void)unlink(object);
        char* expected = NULL;
        const int oracle = written ? check_test_driver_spawn(arguments, &expected) : -1;
        const bool lines = expected != NULL && check_test_diagnostic_lines(expected, expected_lines, CAPACITY);
        const bool oracle_made = fopen(object, "rb") != NULL;
        if (oracle_made)
        {
            (void)unlink(object);
        }
        check_test_expect(test, written && lines, "target-gate fixture and oracle available");
        for (uint32_t kernel = 0; lines && kernel < 2; kernel += 1)
        {
            used = 0;
            arguments[used++] = (char*)executable;
            if (fixtures[f].object)
            {
                arguments[used++] = "-c";
                arguments[used++] = "-o";
                arguments[used++] = object;
            }
            else
            {
                arguments[used++] = "-fsyntax-only";
            }
            arguments[used++] = (char*)fixtures[f].flag;
            if (fixtures[f].flag2 != NULL)
            {
                arguments[used++] = (char*)fixtures[f].flag2;
            }
            if (kernel != 0)
            {
                arguments[used++] = "--no-tape";
            }
            arguments[used++] = source;
            arguments[used] = NULL;
            (void)unlink(object);
            char* actual = NULL;
            const int status = check_test_driver_spawn(arguments, &actual);
            FILE* made_file = fopen(object, "rb");
            const bool made = made_file != NULL;
            if (made_file != NULL)
            {
                (void)fclose(made_file);
                (void)unlink(object);
            }
            const bool same = actual != NULL && check_test_diagnostic_lines(actual, actual_lines, CAPACITY) && strcmp(expected_lines, actual_lines) == 0;
            char description[8192];
            snprintf(description, sizeof(description), "target gate fixture %u, kernel %u: status %d (Clang %d), lines\n%s(Clang\n%s)",
                     f, kernel, status, oracle, actual != NULL ? actual_lines : "unavailable", expected_lines);
            check_test_expect(test, status >= 0 && same && (status != 0) == (oracle != 0) && made == oracle_made, description);
            free(actual);
        }
        free(expected);
    }
    free(expected_lines);
    free(actual_lines);
    check_test_expect(test, unlink(source) == 0, "target-gate fixture removed");
}
