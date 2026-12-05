// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The calling conventions other than System V's (#137, #147) by the driver against clang, on original fixtures. clang
// 23 compiles ms_abi, vectorcall, regcall and preserve_none on x86-64 Linux with argument registers of their own,
// swiftcall and swiftasynccall with Swift's lowering, swifterror's register and swifttailcc's frame (#1447), and
// preserve_most, preserve_all and intel_ocl_bicc with System V's arguments but more registers kept by the callee; the
// backend compiles System V's, Swift scalar signatures, and preserve_most's, preserve_all's and
// intel_ocl_bicc's definitions with Tier 0's preserving frame (#1447). So -c must refuse, by both paths and naming the
// convention, a definition and a call of each remaining unsupported convention where clang compiles it. A preserve_most,
// preserve_all or intel_ocl_bicc function must compile, and so must a call of one, which keeps whatever a System V caller
// expects, and run: the callees built by clang, the callers by each path, values live across the calls, as clang's build
// of both runs. The preserving frames are check_test_driver_preserving_frames'. Include after c_check_common_driver_test.c.

// A Clang callee actually clobbers rbp, r12 and r13. Check the original register values both in a backtrace through the
// caller and when it returns. Cover direct and indirect calls, stack arguments, dynamic realignment and deep entries.
static void check_test_driver_ocl_avx512(CheckTest* test, const char* clang, const char* executable, const char* directory)
{
    static const char callers[] =
        "typedef long __attribute__((intel_ocl_bicc)) Ocl(long, long, long, long, long, long, long, long);\n"
        "extern Ocl foreign;\n"
        "extern long __attribute__((intel_ocl_bicc)) early_context(long, long *__attribute__((swift_async_context)), long);\n"
        "typedef long __attribute__((intel_ocl_bicc)) OclContext(long, long, long, long, long *__attribute__((swift_async_context)), long, long, long);\n"
        "extern OclContext late_context;\n"
        "long __attribute__((intel_ocl_bicc)) early_here(long a, long *__attribute__((swift_async_context)) c, long b) { return a + *c + b; }\n"
        "long __attribute__((intel_ocl_bicc)) late_here(long a, long b, long c, long d, long *__attribute__((swift_async_context)) p, long e, long f, long g) {\n"
        "    return a + b + c + d + *p + e + f + g;\n"
        "}\n"
        "long with_context(Ocl *unused, long n) {\n"
        "    (void)unused;\n"
        "    long values[n];\n"
        "    values[n-1] = 23;\n"
        "    OclContext *volatile f = late_context;\n"
        "    return early_context(n, values+n-1, 2) + f(n, 2, 3, 4, values+n-1, 5, 6, 7) + values[n-1];\n"
        "}\n"
        "extern long __attribute__((intel_ocl_bicc, no_caller_saved_registers)) all_regs(long);\n"
        "long direct(Ocl *unused, long n) {\n"
        "    (void)unused;\n"
        "    return foreign(n, n+1, n+2, n+3, n+4, n+5, n+6, n+7) + n;\n"
        "}\n"
        "long indirect(Ocl *f, long n) {\n"
        "    _Alignas(64) volatile long aligned = 19;\n"
        "    volatile long buffer[n];\n"
        "    buffer[n-1] = 23;\n"
        "    return n + f(n, 2, 3, 4, 5, 6, 7, 8) * (buffer[n-1] + aligned) + foreign(1, 2, 3, 4, 5, 6, 7, 8);\n"
        "}\n"
        "long deep(Ocl *f, long n) {\n"
        "    return n+(n+(n+(n+(n+(n+(n+(n+(n+(n+(n+(n+(n+(n+(n+(n+\n"
        "        f(n,2,3,4,5,6,7,8))))))))))))))));\n"
        "}\n"
        "long no_clobbers(long n) { return all_regs(n) + n; }\n"
        "extern void __attribute__((intel_ocl_bicc)) ocl_cleanup(int *);\n"
        "long with_cleanup(Ocl *unused, long n) {\n"
        "    (void)unused;\n"
        "    int local __attribute__((cleanup(ocl_cleanup))) = (int)n;\n"
        "    return local + 6;\n"
        "}\n"
        "int __attribute__((intel_ocl_bicc)) mixed(int, int, int, int, long, long, signed char, short);\n"
        "int mixed_call(void) { return mixed(1, 2, 3, 4, 5, 6, 7, 8); }\n"
        "extern int __attribute__((intel_ocl_bicc)) dump_print(const char *, ...);\n"
        "struct Empty { };\n"
        "long dump(Ocl *unused, long n) {\n"
        "    (void)unused;\n"
        "    struct Empty x;\n"
        "    __builtin_dump_struct(&x, dump_print);\n"
        "    return n + 1;\n"
        "}\n"
        "int __attribute__((returns_twice, intel_ocl_bicc)) ocl_capture(void);\n"
        "void __attribute__((noreturn)) ocl_resume(void);\n"
        "void ocl_overwrite(long,long,long,long,long,long,long,long,long,long);\n"
        "long with_twice(volatile long* x) {\n"
        "    long a=x[0], b=x[1], c=x[2], d=x[3], e=x[4], f=x[5], g=x[6], h=x[7];\n"
        "    if (ocl_capture() == 0) {\n"
        "        ocl_overwrite(1,2,3,4,5,6,104,105,106,107);\n"
        "        ocl_resume();\n"
        "    }\n"
        "    return a + b + c + d + e + f + g + h;\n"
        "}\n";
    static const char callee[] =
        "#include <stdint.h>\n"
        "#include <stdio.h>\n"
        "#include <unwind.h>\n"
        "typedef long __attribute__((intel_ocl_bicc)) Ocl(long, long, long, long, long, long, long, long);\n"
        "typedef long Sysv(Ocl *, long);\n"
        "extern Sysv direct, indirect, deep, dump, with_context, with_cleanup;\n"
        "extern long __attribute__((intel_ocl_bicc)) early_here(long, long *__attribute__((swift_async_context)), long);\n"
        "extern long __attribute__((intel_ocl_bicc)) late_here(long, long, long, long, long *__attribute__((swift_async_context)), long, long, long);\n"
        "extern long with_twice(volatile long *);\n"
        "extern long no_clobbers(long);\n"
        "extern int mixed_call(void);\n"
        "extern long probe(Sysv *, Ocl *, long);\n"
        "extern char probe_end[];\n"
        "static int reached;\n"
        "static _Unwind_Reason_Code visit(struct _Unwind_Context *context, void *unused) {\n"
        "    (void)unused;\n"
        "    uintptr_t pc = _Unwind_GetIP(context);\n"
        "    if (pc > (uintptr_t)probe && pc < (uintptr_t)probe_end) {\n"
        "        reached += _Unwind_GetGR(context, 6) == 51 && _Unwind_GetGR(context, 12) == 52 &&\n"
        "                   _Unwind_GetGR(context, 13) == 53 && _Unwind_GetGR(context, 14) == 54 && _Unwind_GetGR(context, 3) == 55;\n"
        "    }\n"
        "    return _URC_NO_REASON;\n"
        "}\n"
        "long __attribute__((intel_ocl_bicc)) foreign(long a, long b, long c, long d, long e, long f, long g, long h) {\n"
        "    __asm__ volatile (\"mov $7, %%rbp; mov $8, %%r12; mov $9, %%r13\" ::: \"rbp\", \"r12\", \"r13\");\n"
        "    _Unwind_Backtrace(visit, 0);\n"
        "    return a + 2*b + 3*c + 5*d + 7*e + 11*f + 13*g + 17*h;\n"
        "}\n"
        "long __attribute__((intel_ocl_bicc)) early_context(long a, long *__attribute__((swift_async_context)) c, long b) {\n"
        "    __asm__ volatile (\"mov $7, %%rbp; mov $8, %%r12; mov $9, %%r13\" ::: \"rbp\", \"r12\", \"r13\");\n"
        "    _Unwind_Backtrace(visit, 0);\n"
        "    return a + *c + b;\n"
        "}\n"
        "long __attribute__((intel_ocl_bicc)) late_context(long a, long b, long c, long d, long *__attribute__((swift_async_context)) p, long e, long f, long g) {\n"
        "    __asm__ volatile (\"mov $7, %%rbp; mov $8, %%r12; mov $9, %%r13\" ::: \"rbp\", \"r12\", \"r13\");\n"
        "    _Unwind_Backtrace(visit, 0);\n"
        "    return a + b + c + d + *p + e + f + g;\n"
        "}\n"
        "long __attribute__((intel_ocl_bicc, no_caller_saved_registers)) all_regs(long n) { return 3*n; }\n"
        "int __attribute__((intel_ocl_bicc)) mixed(int a, int b, int c, int d, long e, long f, signed char g, short h) {\n"
        "    return a + b + c + d + e + f + g + h;\n"
        "}\n"
        "void __attribute__((intel_ocl_bicc)) ocl_cleanup(int *p) {\n"
        "    *p = 91;\n"
        "    __asm__ volatile (\"mov $7, %%rbp; mov $8, %%r12; mov $9, %%r13\" ::: \"rbp\", \"r12\", \"r13\");\n"
        "    _Unwind_Backtrace(visit, 0);\n"
        "}\n"
        "int __attribute__((intel_ocl_bicc)) dump_print(const char *format, ...) {\n"
        "    (void)format;\n"
        "    __asm__ volatile (\"mov $7, %%rbp; mov $8, %%r12; mov $9, %%r13\" ::: \"rbp\", \"r12\", \"r13\");\n"
        "    _Unwind_Backtrace(visit, 0);\n"
        "    return 0;\n"
        "}\n"
        "__asm__(\n"
        "    \".text\\n.globl probe\\n.type probe,@function\\nprobe:\\n.cfi_startproc\\n\"\n"
        "    \"push %rbp\\n.cfi_adjust_cfa_offset 8\\n.cfi_offset %rbp,-16\\n\"\n"
        "    \"push %r12\\n.cfi_adjust_cfa_offset 8\\n.cfi_offset %r12,-24\\n\"\n"
        "    \"push %r13\\n.cfi_adjust_cfa_offset 8\\n.cfi_offset %r13,-32\\n\"\n"
        "    \"push %r14\\n.cfi_adjust_cfa_offset 8\\n.cfi_offset %r14,-40\\n\"\n"
        "    \"push %rbx\\n.cfi_adjust_cfa_offset 8\\n.cfi_offset %rbx,-48\\n\"\n"
        "    \"mov %rdi,%rax\\nmov %rsi,%rdi\\nmov %rdx,%rsi\\n\"\n"
        "    \"mov $51,%rbp\\nmov $52,%r12\\nmov $53,%r13\\nmov $54,%r14\\nmov $55,%rbx\\ncall *%rax\\n\"\n"
        "    \"cmp $51,%rbp\\njne 1f\\ncmp $52,%r12\\njne 1f\\ncmp $53,%r13\\njne 1f\\ncmp $54,%r14\\njne 1f\\ncmp $55,%rbx\\nje 2f\\n1: mov $-1,%rax\\n\"\n"
        "    \"2: pop %rbx\\n.cfi_adjust_cfa_offset -8\\n.cfi_restore %rbx\\n\"\n"
        "    \"pop %r14\\n.cfi_adjust_cfa_offset -8\\n.cfi_restore %r14\\n\"\n"
        "    \"pop %r13\\n.cfi_adjust_cfa_offset -8\\n.cfi_restore %r13\\n\"\n"
        "    \"pop %r12\\n.cfi_adjust_cfa_offset -8\\n.cfi_restore %r12\\n\"\n"
        "    \"pop %rbp\\n.cfi_adjust_cfa_offset -8\\n.cfi_restore %rbp\\n\"\n"
        "    \"ret\\n.cfi_endproc\\n.size probe,.-probe\\n.globl probe_end\\nprobe_end:\\n\");\n"
        "__asm__(\n"
        "\".bss\\n.align 8\\n.Lsave: .zero 64\\n.text\\n\"\n"
        "\".globl ocl_capture\\n.type ocl_capture,@function\\nocl_capture:\\n\"\n"
        "\"mov (%rsp),%rax\\nmov %rax,.Lsave(%rip)\\nlea 8(%rsp),%rax\\nmov %rax,.Lsave+8(%rip)\\n\"\n"
        "\"mov %rbx,.Lsave+16(%rip)\\nmov %rsi,.Lsave+24(%rip)\\nmov %r14,.Lsave+32(%rip)\\nmov %r15,.Lsave+40(%rip)\\n\"\n"
        "\"mov $7,%rbp\\nmov $8,%r12\\nmov $9,%r13\\nxor %eax,%eax\\nret\\n\"\n"
        "\".size ocl_capture,.-ocl_capture\\n\"\n"
        "\".globl ocl_resume\\n.type ocl_resume,@function\\nocl_resume:\\n\"\n"
        "\"mov .Lsave+8(%rip),%rsp\\nmov .Lsave+16(%rip),%rbx\\nmov .Lsave+24(%rip),%rsi\\nmov .Lsave+32(%rip),%r14\\nmov .Lsave+40(%rip),%r15\\n\"\n"
        "\"mov $7,%rbp\\nmov $8,%r12\\nmov $9,%r13\\nmov $1,%eax\\njmp *.Lsave(%rip)\\n\"\n"
        "\".size ocl_resume,.-ocl_resume\\n\");\n"
        "void ocl_overwrite(long a,long b,long c,long d,long e,long f,long g,long h,long i,long j) {\n"
        "    (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i; (void)j;\n"
        "}\n"
        "int main(void) {\n"
        "    long a = probe(direct, foreign, 9);\n"
        "    long b = probe(indirect, foreign, 3);\n"
        "    long c = probe(deep, foreign, 7);\n"
        "    long d = no_clobbers(11);\n"
        "    long e = probe(dump, foreign, 12);\n"
        "    volatile long values[] = {1, 2, 3, 4, 5, 6, 7, 8};\n"
        "    long f = with_twice(values);\n"
        "    long g = probe(with_context, foreign, 9);\n"
        "    long context = 11;\n"
        "    long h = early_here(2, &context, 3);\n"
        "    long i = late_here(1, 2, 3, 4, &context, 5, 6, 7);\n"
        "    long j = probe(with_cleanup, foreign, 12);\n"
        "    printf(\"%ld %ld %ld %ld %ld %ld %ld %ld %ld %ld %d\\n\", a, b, c, d, e, f, g, h, i, j, reached);\n"
        "    return a < 0 || b < 0 || c < 0 || d != 44 || e != 13 || f != 36 || g != 116 || h != 16 || i != 39 || j != 18 || mixed_call() != 36 || reached != 10;\n"
        "}\n";
    static const char wrong_type[] = "void __attribute__((intel_ocl_bicc)) f(void);\nvoid (*p)(void) = f;\n";
    char source[512];
    char foreign[512];
    char foreign_object[512];
    char object[512];
    char linked[512];
    snprintf(source, sizeof(source), "%s/ocl-avx512-callers.c", directory);
    snprintf(foreign, sizeof(foreign), "%s/ocl-avx512-callee.c", directory);
    snprintf(foreign_object, sizeof(foreign_object), "%s/ocl-avx512-callee.o", directory);
    snprintf(object, sizeof(object), "%s/ocl-avx512-caller.o", directory);
    snprintf(linked, sizeof(linked), "%s/ocl-avx512-run", directory);
    const bool written = parse_test_write(source, callers, sizeof(callers) - 1) && parse_test_write(foreign, callee, sizeof(callee) - 1);
    check_test_expect(test, written, "AVX-512 OpenCL calls: fixtures written");
    const bool run = __builtin_cpu_supports("avx512f") && __builtin_cpu_supports("avx512bw") && __builtin_cpu_supports("avx512dq") &&
                     __builtin_cpu_supports("avx512vl");
    char* build_callee[] = { (char*)clang, "-std=gnu17", "-O2", "-fomit-frame-pointer", "-march=x86-64-v4", "-c", foreign, "-o", foreign_object, NULL };
    char* reference[] = { (char*)clang, "-std=gnu17", "-Wall", "-O2", "-g", "-fomit-frame-pointer", "-march=x86-64-v4", "-c", source, "-o", object, NULL };
    char* link[] = { (char*)clang, object, foreign_object, "-o", linked, NULL };
    char* reference_text = NULL;
    const int reference_status = written ? check_test_driver_spawn(reference, &reference_text) : -1;
    check_test_expect(test, reference_status == 0, "AVX-512 OpenCL calls: pinned Clang compiles the callers");
    char* text = NULL;
    const bool callee_built = written && check_test_driver_spawn(build_callee, &text) == 0;
    check_test_expect(test, callee_built, "AVX-512 OpenCL calls: pinned Clang compiles the clobbering callee");
    free(text);
    text = NULL;
    char expected[128] = { 0 };
    if (run)
    {
        const bool built = callee_built && reference_status == 0 && check_test_driver_spawn(link, &text) == 0;
        free(text);
        check_test_expect(test, built && check_test_driver_capture(linked, expected, sizeof(expected)), "AVX-512 OpenCL calls: pinned Clang's build recovers the registers");
    }
    for (uint32_t p = 0; written && p < 2; p += 1)
    {
        for (uint32_t f = 0; f < 2; f += 1)
        {
            char* arguments[] = { (char*)executable, "--verify", "-std=gnu17", "-Wall", "-g", "-march=x86-64-v4",
                                  f == 0 ? "-fomit-frame-pointer" : "-fno-omit-frame-pointer", "-c", source,
                                  "-o", object, p == 1 ? "--scalar" : NULL, NULL };
            const int status = check_test_driver_spawn(arguments, &text);
            char description[1024];
            snprintf(description, sizeof(description), "AVX-512 OpenCL calls: %s path, with%s frame pointers, matches Clang diagnostics (%d: %s)",
                     p == 1 ? "scalar" : "vector", f == 0 ? "out" : "", status, text != NULL ? text : "");
            check_test_expect(test, status == 0 && reference_status == 0 && text != NULL && reference_text != NULL && strcmp(text, reference_text) == 0, description);
            free(text);
            text = NULL;
            if (run)
            {
                const bool built = status == 0 && callee_built && check_test_driver_spawn(link, &text) == 0;
                free(text);
                char ran[128] = { 0 };
                const bool running = built && check_test_driver_capture(linked, ran, sizeof(ran));
                snprintf(description, sizeof(description), "AVX-512 OpenCL calls: %s path, with%s frame pointers, matches Clang execution (%s)",
                         p == 1 ? "scalar" : "vector", f == 0 ? "out" : "", running ? ran : "failed");
                check_test_expect(test, running && strcmp(ran, expected) == 0, description);
            }
        }
    }
    free(reference_text);
    if (parse_test_write(source, wrong_type, sizeof(wrong_type) - 1))
    {
        char* wrong_reference[] = { (char*)clang, "-std=gnu17", "-Wall", "-march=x86-64-v4", "-fsyntax-only", source, NULL };
        const int rejected = check_test_driver_spawn(wrong_reference, &reference_text);
        for (uint32_t p = 0; p < 2; p += 1)
        {
            char* arguments[] = { (char*)executable, "-std=gnu17", "-Wall", "-march=x86-64-v4", "-fsyntax-only", source, p == 1 ? "--scalar" : NULL, NULL };
            const int status = check_test_driver_spawn(arguments, &text);
            check_test_expect(test, rejected == 1 && status == 1 && text != NULL && reference_text != NULL && strcmp(text, reference_text) == 0,
                              "AVX-512 OpenCL calls: an incompatible pointer conversion still gives the full Clang diagnostic");
            free(text);
        }
        free(reference_text);
    }
    else
    {
        check_test_expect(test, false, "AVX-512 OpenCL calls: incompatible pointer fixture written");
    }
    unlink(source);
    unlink(foreign);
    unlink(foreign_object);
    unlink(object);
    unlink(linked);
}

static void check_test_driver_swift_abi_paths(CheckTest* test, const char* clang, const char* executable, const char* directory, const char* fixture, bool strict, bool clang_interop)
{
    char source[PATH_MAX];
    if (!check_test_fixture_path(source, sizeof(source), fixture))
    {
        check_test_expect(test, false, "Swift ABI fixture path fits");
        return;
    }
    static const char* const names[] = { "Clang", "Buster vector", "Buster scalar", "Buster Tier 1 vector", "Buster Tier 1 scalar" };
    const uint32_t compiler_count = BUSTER_ARRAY_LENGTH(names);
    char objects[2][BUSTER_ARRAY_LENGTH(names)][512];
    char program[512];
    snprintf(program, sizeof(program), "%s/swift-abi", directory);
    bool compiled = true;
    for (uint32_t role = 0; role < 2; role += 1)
    {
        // Compile the caller and callee independently, on Clang and both Buster paths. Their entire diagnostic output
        // must agree. Splitting the units also exercises the indirect calls without devirtualization.
        char* text = NULL;
        snprintf(objects[role][0], sizeof(objects[role][0]), "%s/swift-abi-%u-clang.o", directory, role);
        char* reference[] = { (char*)clang, "-std=gnu23", "-Wall", "-O0", "-c", source, "-o", objects[role][0], role == 0 ? "-DCALLER" : NULL, NULL };
        const int clang_status = check_test_driver_spawn(reference, &text);
        const bool clang_quiet = clang_status == 0 && text != NULL && text[0] == 0;
        check_test_expect(test, clang_quiet, role == 0 ? "Clang compiles the Swift ABI caller without diagnostics" : "Clang compiles the Swift ABI callee without diagnostics");
        compiled &= clang_quiet;
        for (uint32_t compiler = 1; compiler < compiler_count; compiler += 1)
        {
            snprintf(objects[role][compiler], sizeof(objects[role][compiler]), "%s/swift-abi-%u-%u.o", directory, role, compiler);
            char* arguments[] = { (char*)executable, "-std=gnu23", "-Wall", "-c", source, "-o", objects[role][compiler], NULL, NULL, NULL, NULL, NULL, NULL };
            uint32_t option = 7;
            if (role == 0)
            {
                arguments[option++] = "-DCALLER";
            }
            if (compiler >= 3)
            {
                arguments[option++] = "--tier1";
                if (strict)
                {
                    arguments[option++] = "--tier1-strict";
                    arguments[option++] = "--verify";
                }
            }
            if (compiler % 2 == 0)
            {
                arguments[option++] = "--scalar";
            }
            char* ours = NULL;
            const int status = check_test_driver_spawn(arguments, &ours);
            const bool same = clang_quiet && status == clang_status && ours != NULL && strcmp(ours, text) == 0;
            char description[1024];
            snprintf(description, sizeof(description), "%s %s diagnostics agree by the %s path (status %d: %s)", fixture, role == 0 ? "caller" : "callee",
                     names[compiler], status, ours != NULL ? ours : "");
            check_test_expect(test, same, description);
            compiled &= same;
            free(ours);
        }
        free(text);
    }
    // Cross-link Clang in both directions for interop, or cross-link all Buster paths for a value regression.
    for (uint32_t caller = 0; compiled && caller < compiler_count; caller += 1)
    {
        for (uint32_t callee = 0; callee < compiler_count; callee += 1)
        {
            if ((caller == 0 || callee == 0) != clang_interop)
            {
                continue;
            }
            char* text = NULL;
            char* link[] = { (char*)clang, objects[0][caller], objects[1][callee], "-o", program, NULL };
            const int linked = check_test_driver_spawn(link, &text);
            free(text);
            char* run[] = { program, NULL };
            const int status = linked == 0 ? check_test_driver_spawn(run, &text) : -1;
            char description[256];
            snprintf(description, sizeof(description), "%s runs with a %s caller and a %s callee (status %d)", fixture, names[caller], names[callee], status);
            check_test_expect(test, status == 0, description);
            if (linked == 0)
            {
                free(text);
            }
        }
    }
    unlink(program);
    for (uint32_t role = 0; role < 2; role += 1)
    {
        for (uint32_t compiler = 0; compiler < compiler_count; compiler += 1)
        {
            unlink(objects[role][compiler]);
        }
    }
}

static void check_test_driver_swift_abi(CheckTest* test, const char* clang, const char* executable, const char* directory, const char* fixture)
{
    check_test_driver_swift_abi_paths(test, clang, executable, directory, fixture, false, true);
}

// Cross-link the same fixtures in both directions. Keep the ordinary System V control alongside Intel OpenCL's
// four-byte slots, the hidden pointer, wider values that still use r8/r9, and aggregates with split stack parts.
static void check_test_driver_ocl_placement(CheckTest* test, const char* clang, const char* executable, const char* directory)
{
    static const char* const targets[] = { "-march=x86-64", "-march=x86-64-v4" };
    static const char* const roles[] = { "caller", "callee" };
    static const char* const options[] = { NULL, "--scalar", "--node-bodies" };
    static const char* const refused[] = {
        "struct Big { long a,b,c; };\n"
        "long __attribute__((intel_ocl_bicc)) f(struct Big);\n"
        "long g(struct Big *p) { return f(*p); }\n",
        "long __attribute__((intel_ocl_bicc)) f(int,int,int,int,...);\n"
        "long g(void) { return f(1,2,3,4,5,6,7,8); }\n",
        "long __attribute__((intel_ocl_bicc)) f(int,int,int,int,int,...);\n"
        "long g(void) { return f(1,2,3,4,5,6L,7L,8L); }\n",
    };
    static const char* const variadic_refusal = "intel_ocl_bicc variadic signatures with packed integer arguments";
    const bool avx512 = __builtin_cpu_supports("avx512f") && __builtin_cpu_supports("avx512bw") &&
                        __builtin_cpu_supports("avx512dq") && __builtin_cpu_supports("avx512vl");
    char objects[2][4][512];
    char path[512];
    char linked[512];
    snprintf(linked, sizeof(linked), "%s/intel-ocl-placement-run", directory);
    for (uint32_t t = 0; t < BUSTER_ARRAY_LENGTH(targets); t += 1)
    {
        bool compiled = true;
        for (uint32_t r = 0; r < BUSTER_ARRAY_LENGTH(roles); r += 1)
        {
            snprintf(path, sizeof(path), "%s/calling-convention/intel-ocl-placement-%s.c", check_test_fixture_root, roles[r]);
            for (uint32_t k = 0; k < BUSTER_ARRAY_LENGTH(objects[r]); k += 1)
            {
                snprintf(objects[r][k], sizeof(objects[r][k]), "%s/intel-ocl-%s-%u.o", directory, roles[r], k);
            }
            char* expected = NULL;
            char* reference[] = { (char*)clang, "-std=gnu23", "-Wall", "-O1", (char*)targets[t], "-c", path, "-o", objects[r][0], NULL };
            const int reference_status = check_test_driver_spawn(reference, &expected);
            check_test_expect(test, reference_status == 0, "Intel OpenCL placement: Clang compiles the mixed fixture");
            for (uint32_t p = 0; p < BUSTER_ARRAY_LENGTH(options); p += 1)
            {
                char* text = NULL;
                char* arguments[] = { (char*)executable, "--verify", "-std=gnu23", "-Wall", (char*)targets[t], "-c", path, "-o", objects[r][p + 1],
                                      (char*)options[p], p == 2 ? "-O2" : NULL, NULL };
                const int status = check_test_driver_spawn(arguments, &text);
                const bool equal = reference_status == 0 && status == 0 && expected != NULL && text != NULL && strcmp(expected, text) == 0;
                char description[1024];
                snprintf(description, sizeof(description), "Intel OpenCL placement: %s %s compiler path %u matches Clang diagnostics (%d: %s)",
                         targets[t], roles[r], p, status, text != NULL ? text : "");
                check_test_expect(test, equal, description);
                free(text);
                compiled &= equal;
            }
            free(expected);
        }
        if (compiled && (t == 0 || avx512))
        {
            char expected[256] = { 0 };
            for (uint32_t k = 0; k < 7; k += 1)
            {
                const uint32_t caller = k <= 3 ? k : 0;
                const uint32_t callee = k <= 3 ? 0 : k - 3;
                char* command[] = { (char*)clang, objects[0][caller], objects[1][callee], "-o", linked, NULL };
                char* text = NULL;
                const int status = check_test_driver_spawn(command, &text);
                free(text);
                char actual[256] = { 0 };
                const bool ran = status == 0 && check_test_driver_capture(linked, actual, sizeof(actual));
                if (k == 0)
                {
                    memcpy(expected, actual, sizeof(expected));
                }
                char description[512];
                snprintf(description, sizeof(description), "Intel OpenCL placement: %s executable with caller %u and callee %u matches Clang (%s)",
                         targets[t], caller, callee, ran ? actual : "failed");
                check_test_expect(test, ran && actual[0] != 0 && strcmp(expected, actual) == 0, description);
            }
        }
        snprintf(path, sizeof(path), "%s/intel-ocl-unsupported.c", directory);
        for (uint32_t r = 0; r < BUSTER_ARRAY_LENGTH(refused); r += 1)
        {
            const bool written = parse_test_write(path, refused[r], strlen(refused[r]));
            char* text = NULL;
            char* reference[] = { (char*)clang, "-std=gnu23", (char*)targets[t], "-c", path, "-o", objects[0][0], NULL };
            const int reference_status = written ? check_test_driver_spawn(reference, &text) : -1;
            free(text);
            for (uint32_t p = 0; written && p < 2; p += 1)
            {
                char* arguments[] = { (char*)executable, "-std=gnu23", (char*)targets[t], "-c", path, "-o", objects[0][0], (char*)options[p], NULL };
                const int status = check_test_driver_spawn(arguments, &text);
                const char* reason = r == 0 ? "intel_ocl_bicc by-value aggregate passed in a register" : variadic_refusal;
                check_test_expect(test, reference_status == 0 && status == 1 && text != NULL && strstr(text, reason) != NULL, reason);
                free(text);
            }
        }
        unlink(path);
        unlink(linked);
        for (uint32_t r = 0; r < BUSTER_ARRAY_LENGTH(roles); r += 1)
        {
            for (uint32_t k = 0; k < BUSTER_ARRAY_LENGTH(objects[r]); k += 1)
            {
                unlink(objects[r][k]);
            }
        }
    }
}

static void check_test_driver_conventions(CheckTest* test, const char* clang, const char* executable, const char* directory)
{
    check_test_driver_ocl_placement(test, clang, executable, directory);
    static const char* const conventions[] = { "ms_abi", "vectorcall", "regcall", "preserve_none", "swiftcall", "swiftasynccall", "preserve_most", "preserve_all",
                                               "intel_ocl_bicc" };
    char path[512];
    char object[512];
    check_test_driver_swift_abi(test, clang, executable, directory, "calling-convention/swift-frame-record.c");
    check_test_driver_swift_abi_paths(test, clang, executable, directory, "calling-convention/swift-record.c", true, true);
    check_test_driver_swift_abi_paths(test, clang, executable, directory, "calling-convention/swift-indirect.c", true, true);
    check_test_driver_swift_abi_paths(test, clang, executable, directory, "calling-convention/swift-components.c", true, true);
    check_test_driver_swift_abi_paths(test, clang, executable, directory, "calling-convention/swift-wide.c", true, true);
    check_test_driver_swift_abi_paths(test, clang, executable, directory, "calling-convention/swift-half.c", true, true);
    check_test_driver_swift_abi_paths(test, clang, executable, directory, "calling-convention/swift-sparse.c", true, true);
    check_test_driver_swift_abi_paths(test, clang, executable, directory, "calling-convention/swift-vector-components.c", true, true);
    check_test_driver_swift_abi_paths(test, clang, executable, directory, "calling-convention/swift-integer-pairs.c", true, true);
    check_test_driver_swift_abi_paths(test, clang, executable, directory, "calling-convention/swift-extended.c", true, true);
    check_test_driver_swift_abi_paths(test, clang, executable, directory, "calling-convention/swift-vector-chunks.c", true, true);
    check_test_driver_swift_abi_paths(test, clang, executable, directory, "calling-convention/swift-storage.c", true, true);
    check_test_driver_swift_abi_paths(test, clang, executable, directory, "calling-convention/swift-x87-vectors.c", true, true);
    check_test_driver_swift_abi_paths(test, clang, executable, directory, "calling-convention/swift-x87-arrays.c", true, true);
    // Pinned Clang's async caller readjusts rsp by forty bytes for a callee that pops twenty-four.
    check_test_driver_swift_abi_paths(test, clang, executable, directory, "calling-convention/swift-async-integer-pair.c", true, false);
    // Pinned Clang loses fields in the Clang-only control. Exercise all Buster caller/callee pairs.
    check_test_driver_swift_abi_paths(test, clang, executable, directory, "calling-convention/swift-three-byte.c", true, false);
    check_test_driver_swift_abi_paths(test, clang, executable, directory, "calling-convention/swift-packed-odd.c", true, false);
    snprintf(path, sizeof(path), "%s/convention.c", directory);
    snprintf(object, sizeof(object), "%s/convention.o", directory);
    check_test_driver_swift_abi(test, clang, executable, directory, "calling-convention/swift-scalar.c");
    check_test_driver_swift_abi(test, clang, executable, directory, "calling-convention/swift-context.c");
    check_test_driver_swift_abi(test, clang, executable, directory, "calling-convention/swift-async.c");
    check_test_driver_swift_abi(test, clang, executable, directory, "calling-convention/swift-tail.c");
    check_test_driver_swift_abi(test, clang, executable, directory, "calling-convention/swift-tail-result.c");
    check_test_driver_swift_abi_paths(test, clang, executable, directory, "calling-convention/swift-error.c", true, true);
    for (uint32_t c = 0; c < BUSTER_ARRAY_LENGTH(conventions); c += 1)
    {
        // The definition, a direct call and a call through a pointer, each a unit of its own.
        const bool callable = c >= 4;
        char sources[3][512];
        snprintf(sources[0], sizeof(sources[0]), "int __attribute__((%s)) f(int x, long y) { return x - (int)y; }\n", conventions[c]);
        snprintf(sources[1], sizeof(sources[1]), "int __attribute__((%s)) f(int x, long y);\nint g(int n) { return f(n, 2) + n; }\n", conventions[c]);
        snprintf(sources[2], sizeof(sources[2]), "int g(int (__attribute__((%s)) *p)(int, long), int n) { return p(n, 3) * 2; }\n", conventions[c]);
        static const char* const shapes[] = { "a definition", "a direct call", "a call through a pointer" };
        for (uint32_t s = 0; s < 3; s += 1)
        {
            const bool written = parse_test_write(path, sources[s], strlen(sources[s]));
            char* text = NULL;
            char* reference[] = { (char*)clang, "-std=gnu17", "-O0", "-c", path, "-o", object, NULL };
            const int clang_status = written ? check_test_driver_spawn(reference, &text) : -1;
            free(text);
            char description[512];
            snprintf(description, sizeof(description), "conventions: clang compiles %s of %s", shapes[s], conventions[c]);
            check_test_expect(test, clang_status == 0, description);
            const bool refused = !callable;
            char expected[128];
            snprintf(expected, sizeof(expected), "unsupported: functions of the %s calling convention", conventions[c]);
            for (uint32_t p = 0; written && p < 2; p += 1)
            {
                char* arguments[] = { (char*)executable, "-std=gnu17", "-c", path, "-o", object, p == 1 ? "--scalar" : NULL, NULL };
                const int status = check_test_driver_spawn(arguments, &text);
                const bool named = text != NULL && strstr(text, expected) != NULL;
                snprintf(description, sizeof(description), "conventions: %s of %s by the %s path %s (status %d: %s)", shapes[s], conventions[c],
                         p == 1 ? "scalar" : "vector", refused ? "is refused by name" : "compiles", status, text != NULL ? text : "");
                check_test_expect(test, refused ? status == 1 && named : status == 0 && !named, description);
                free(text);
            }
        }
    }
    static const struct
    {
        const char* source;
        const char* feature;
    } swift_refusals[] = {
        { "struct words { long x[5]; };\n"
          "__attribute__((swiftcall)) long f(struct words);\n"
          "__attribute__((swiftcall)) long g(struct words v) { __attribute__((musttail)) return f(v); }\n",
          "unsupported: a Swift musttail argument requiring a private indirect copy" },
        { "struct words { long x[5]; };\n"
          "__attribute__((swiftasynccall)) struct words f(struct words);\n"
          "__attribute__((swiftasynccall)) struct words g(struct words v) { __attribute__((musttail)) return f(v); }\n",
          "unsupported: a Swift musttail argument requiring a private indirect copy" },
        { "__attribute__((swiftcall)) void f(void *__attribute__((swift_context)) c, void **__attribute__((swift_error_result, aligned(32))) e) { *e = c; }\n",
          "unsupported: over-aligned swift_error_result parameters" },
        { "__attribute__((swiftcall)) long f(void *__attribute__((swift_context)));\n"
          "__attribute__((swiftcall)) long g(void *__attribute__((swift_context)) c) { __attribute__((musttail)) return f((char *)c + 1); }\n",
          "unsupported: changing a preserved Swift context in a musttail call" },
        // A Swift record override applies to its own call only. The other call uses System V.
        { "typedef long double One __attribute__((ext_vector_type(1))); struct S { One x; };\n"
          "__attribute__((swiftcall)) struct S swift(struct S); struct S ordinary(struct S);\n"
          "__attribute__((swiftcall)) struct S both(struct S x) { return ordinary(swift(x)); }\n",
          "unsupported: this type in a call (its calling convention)" },
    };
    for (uint32_t c = 0; c < BUSTER_ARRAY_LENGTH(swift_refusals); c += 1)
    {
        const bool written = parse_test_write(path, swift_refusals[c].source, strlen(swift_refusals[c].source));
        char* text = NULL;
        char* reference[] = { (char*)clang, "-std=gnu17", "-Wall", "-c", path, "-o", object, NULL };
        const int clang_status = written ? check_test_driver_spawn(reference, &text) : -1;
        check_test_expect(test, clang_status == 0 && text != NULL && text[0] == 0, "Clang compiles a Swift signature needing different ABI locations");
        free(text);
        for (uint32_t p = 0; written && p < 2; p += 1)
        {
            char* arguments[] = { (char*)executable, "-std=gnu17", "-Wall", "-c", path, "-o", object, p == 1 ? "--scalar" : NULL, NULL };
            unlink(object);
            const int status = check_test_driver_spawn(arguments, &text);
            check_test_expect(test, status == 1 && text != NULL && strstr(text, swift_refusals[c].feature) != NULL && access(object, F_OK) != 0,
                              "a Swift signature needing different ABI locations is refused by name");
            free(text);
        }
    }
    // preserve_most's and preserve_all's callees by clang, called by each path's code with values live across the calls.
    static const char callees[] =
        "int printf(const char*, ...);\n"
        "static long mix(long a, long b) { return a * 31 + b; }\n"
        "long __attribute__((preserve_most)) most(long a, int b, double c) { printf(\"most %ld %d %.1f\\n\", a, b, c); return mix(a, b) + (long)c; }\n"
        "double __attribute__((preserve_all)) all(double a, long b) { printf(\"all %.1f %ld\\n\", a, b); return a * 2 + (double)mix(b, 3); }\n"
        "typedef float v4 __attribute__((vector_size(16)));\n"
        "v4 __attribute__((intel_ocl_bicc)) ocl(long a, v4 x, double d, v4 y) { printf(\"ocl %ld %.1f %.1f %.1f\\n\", a, x[1], y[2], d); return x * y + (float)(d + (double)a); }\n";
    static const char callers[] =
        "#include <stdio.h>\n"
        "long __attribute__((preserve_most)) most(long a, int b, double c);\n"
        "double __attribute__((preserve_all)) all(double a, long b);\n"
        "typedef float v4 __attribute__((vector_size(16)));\n"
        "v4 __attribute__((intel_ocl_bicc)) ocl(long a, v4 x, double d, v4 y);\n"
        "int main(void) {\n"
        "    v4 (__attribute__((intel_ocl_bicc)) *q)(long, v4, double, v4) = ocl;\n"
        "    v4 acc = { 0, 0, 0, 0 };\n"
        "    for (int i = 1; i < 4; i++) { v4 x = { i, i + 1, i + 2, i + 3 }; v4 y = { 2, 3, 4, 5 }; double live = i * 0.25; acc += ocl(i, x, live, y) + q(-i, y, 1.0, x) + (float)live; }\n"
        "    printf(\"%.1f %.1f %.1f %.1f\\n\", acc[0], acc[1], acc[2], acc[3]);\n"
        "    long (__attribute__((preserve_most)) *p)(long, int, double) = most;\n"
        "    long total = 0; double sum = 0;\n"
        "    for (int i = 1; i < 6; i++) { long kept = i * 7; double held = i * 0.5; total += most(kept, i, held) + p(i, -i, 1.5) + kept;\n"
        "        sum += all(held, kept) + held; }\n"
        "    printf(\"%ld %.1f\\n\", total, sum); return 0; }\n";
    char callee_path[512];
    char caller_path[512];
    char callee_object[512];
    char reference[512];
    snprintf(callee_path, sizeof(callee_path), "%s/convention-callees.c", directory);
    snprintf(caller_path, sizeof(caller_path), "%s/convention-callers.c", directory);
    snprintf(callee_object, sizeof(callee_object), "%s/convention-callees.o", directory);
    snprintf(reference, sizeof(reference), "%s/convention-clang", directory);
    const bool written = parse_test_write(callee_path, callees, sizeof(callees) - 1) && parse_test_write(caller_path, callers, sizeof(callers) - 1);
    char* text = NULL;
    char* compile[] = { (char*)clang, "-std=gnu17", "-O0", "-c", callee_path, "-o", callee_object, NULL };
    const bool callee_built = written && check_test_driver_spawn(compile, &text) == 0;
    free(text);
    char* build[] = { (char*)clang, "-std=gnu17", "-O0", "-w", caller_path, callee_object, "-o", reference, NULL };
    const bool built = callee_built && check_test_driver_spawn(build, &text) == 0;
    free(text);
    char expected[1024] = { 0 };
    check_test_expect(test, built && check_test_driver_capture(reference, expected, sizeof(expected)), "conventions: clang's build of the preserved callers runs");
    for (uint32_t p = 0; built && p < 2; p += 1)
    {
        char caller_object[512];
        char linked[512];
        snprintf(caller_object, sizeof(caller_object), "%s/convention-callers-%u.o", directory, p);
        snprintf(linked, sizeof(linked), "%s/convention-ours-%u", directory, p);
        char* arguments[] = { (char*)executable, "-std=gnu17", "-w", "-c", caller_path, "-o", caller_object, p == 1 ? "--scalar" : NULL, NULL };
        const bool compiled = check_test_driver_spawn(arguments, &text) == 0;
        free(text);
        char* link[] = { (char*)clang, caller_object, callee_object, "-o", linked, NULL };
        const bool linked_ok = compiled && check_test_driver_spawn(link, &text) == 0;
        free(text);
        char ran[1024] = { 0 };
        char description[2400];
        const bool running = linked_ok && check_test_driver_capture(linked, ran, sizeof(ran));
        snprintf(description, sizeof(description), "conventions: the %s path's calls of clang's preserve_most, preserve_all and intel_ocl_bicc callees run as clang's build: %s against %s",
                 p == 1 ? "scalar" : "vector", running ? ran : "(nothing)", expected);
        check_test_expect(test, running && strcmp(ran, expected) == 0, description);
        unlink(caller_object);
        unlink(linked);
    }
    check_test_driver_ocl_avx512(test, clang, executable, directory);
    // A call of a type no convention takes (a vector of long doubles) in a part of 256, 271 and 512 arguments and results,
    // its argument the part's second (the function's parameter is the first): the lowering checks the part's types 16 at a
    // time, and a lane mask from a remaining count past 255 must keep every lane (#3394's review).
    static const uint32_t argument_counts[] = { 256, 271, 512 };
    for (uint32_t c = 0; c < BUSTER_ARRAY_LENGTH(argument_counts); c += 1)
    {
        static const char head[] = "typedef long double V __attribute__((vector_size(64)));\nvoid k(V);\nvoid h(int);\nvoid f(V* p) { k(*p);";
        static const char call[] = " h(1);";
        char source[8192];
        uint32_t length = (uint32_t)(sizeof(head) - 1);
        memcpy(source, head, length);
        for (uint32_t i = 2; i < argument_counts[c]; i += 1)
        {
            memcpy(source + length, call, sizeof(call) - 1);
            length += (uint32_t)(sizeof(call) - 1);
        }
        memcpy(source + length, " }\n", 3);
        length += 3;
        const bool written = parse_test_write(path, source, length);
        char* arguments[] = { (char*)executable, "-std=gnu17", "-w", "-march=x86-64-v4", "-c", path, "-o", object, NULL };
        const int status = written ? check_test_driver_spawn(arguments, &text) : -1;
        char description[1024];
        snprintf(description, sizeof(description), "conventions: a call of a type no convention takes, in a part of %u arguments, is refused by name (status %d: %s)",
                 argument_counts[c], status, text != NULL ? text : "");
        check_test_expect(test, status == 1 && text != NULL && strstr(text, "unsupported: this type in a call (its calling convention)") != NULL, description);
        free(text);
        text = NULL;
    }
    unlink(callee_path);
    unlink(caller_path);
    unlink(callee_object);
    unlink(reference);
    unlink(path);
    unlink(object);
}

// intel_ocl_bicc, swiftcall and swiftasynccall and the Swift parameter attributes (#1447) in the checker, by the driver
// against clang, on original fixtures: each unit's whole output, with -Wall, must be clang's by both paths, in its language
// mode. The conventions' spellings in types (intel_ocl_bicc's canonical "inteloclbicc", a Swift parameter's ABI before its
// type), their conflicts on one function and across redeclarations (clang's err_cconv_change, with or without a first
// explicit convention, and its note), pointer conversions between them, the Swift conventions' variadic and K&R
// functions' errors (err_cconv_knr: a declaration's, not a definition's, a typedef's or one after a prototype's), and the
// parameter attributes' subjects, types, conventions, order and conflicts (SemaSwift::AddParameterABIAttr and
// checkExtParameterInfos), with the cases clang takes.
static void check_test_driver_convention_diagnostics(CheckTest* test, const char* clang, const char* executable, const char* directory)
{
    typedef struct CheckConventionUnit CheckConventionUnit;
    struct CheckConventionUnit
    {
        const char* source;
        const char* standard;
    };
    static const CheckConventionUnit units[] = {
        { "void __attribute__((swiftasynccall)) f(int __attribute__((swift_async_context)) a);\n", "-std=gnu17" },
        { "void __attribute__((swiftasynccall)) f(int __attribute__((swift_async_context)) a);\n", "-std=gnu23" },
        { "void __attribute__((swiftcall)) f(void *__attribute__((swift_context(1))) c);\n", "-std=gnu17" },
        { "void __attribute__((swiftcall)) f(void *__attribute__((swift_context(1))) c);\n", "-std=gnu23" },
        { "void __attribute__((swiftcall)) f(void *__attribute__((swift_context, swift_async_context)) c);\n", "-std=gnu17" },
        { "void __attribute__((swiftcall)) f(void *__attribute__((swift_context, swift_async_context)) c);\n", "-std=gnu23" },
        { "void __attribute__((swiftcall(1))) f(void);\n", "-std=gnu17" },
        { "void __attribute__((swiftcall(1))) f(void);\n", "-std=gnu23" },
        { "void f(void *__attribute__((swift_context)) c);\n", "-std=gnu17" },
        { "void f(void *__attribute__((swift_context)) c);\n", "-std=gnu23" },
        { "void __attribute__((swiftcall)) f(int __attribute__((swift_context)) c);\n", "-std=gnu17" },
        { "void __attribute__((swiftcall)) f(int __attribute__((swift_context)) c);\n", "-std=gnu23" },
        { "void __attribute__((swiftasynccall)) f(void *__attribute__((swift_context)) c, void **__attribute__((swift_error_result)) e);\n", "-std=gnu17" },
        { "void __attribute__((swiftasynccall)) f(void *__attribute__((swift_context)) c, void **__attribute__((swift_error_result)) e);\n", "-std=gnu23" },
        { "void __attribute__((swiftcall)) f(void **__attribute__((swift_error_result)) e);\n", "-std=gnu17" },
        { "void __attribute__((swiftcall)) f(void **__attribute__((swift_error_result)) e);\n", "-std=gnu23" },
        { "void __attribute__((swiftcall)) f(void *__attribute__((swift_context)) c, int x, void **__attribute__((swift_error_result)) e);\n", "-std=gnu17" },
        { "void __attribute__((swiftcall)) f(void *__attribute__((swift_context)) c, int x, void **__attribute__((swift_error_result)) e);\n", "-std=gnu23" },
        { "void __attribute__((swiftcall)) f(void *__attribute__((swift_context)) c, void *const *__attribute__((swift_error_result)) e);\n", "-std=gnu17" },
        { "void __attribute__((swiftcall)) f(void *__attribute__((swift_context)) c, void *const *__attribute__((swift_error_result)) e);\n", "-std=gnu23" },
        { "void __attribute__((swiftcall)) f(void *__attribute__((swift_context)) c, void *__attribute__((swift_error_result)) e);\n", "-std=gnu17" },
        { "void __attribute__((swiftcall)) f(void *__attribute__((swift_context)) c, void *__attribute__((swift_error_result)) e);\n", "-std=gnu23" },
        { "void f(int *__attribute__((swift_indirect_result)) r);\n", "-std=gnu17" },
        { "void f(int *__attribute__((swift_indirect_result)) r);\n", "-std=gnu23" },
        { "void __attribute__((swiftcall)) f(int x, int *__attribute__((swift_indirect_result)) r);\n", "-std=gnu17" },
        { "void __attribute__((swiftcall)) f(int x, int *__attribute__((swift_indirect_result)) r);\n", "-std=gnu23" },
        { "void __attribute__((swiftcall)) f(int __attribute__((swift_indirect_result)) r);\n", "-std=gnu17" },
        { "void __attribute__((swiftcall)) f(int __attribute__((swift_indirect_result)) r);\n", "-std=gnu23" },
        { "void __attribute__((swiftcall)) f();\n", "-std=gnu17" },
        { "void __attribute__((swiftasynccall)) f();\n", "-std=gnu17" },
        { "void __attribute__((vectorcall)) f();\n", "-std=gnu17" },
        { "void __attribute__((swiftasynccall)) f(void);\nvoid (__attribute__((swiftcall)) *p)(void) = f;\n", "-std=gnu17" },
        { "void __attribute__((swiftasynccall)) f(void);\nvoid (__attribute__((swiftcall)) *p)(void) = f;\n", "-std=gnu23" },
        { "void __attribute__((intel_ocl_bicc)) f(void);\nvoid (*p)(void) = f;\n", "-std=gnu17" },
        { "void __attribute__((intel_ocl_bicc)) f(void);\nvoid (*p)(void) = f;\n", "-std=gnu23" },
        { "void __attribute__((swiftcall)) f(void *__attribute__((swift_context)) c, void **__attribute__((swift_error_result)) e);\nvoid (*p)(void *, void **) = f;\n", "-std=gnu17" },
        { "void __attribute__((swiftcall)) f(void *__attribute__((swift_context)) c, void **__attribute__((swift_error_result)) e);\nvoid (*p)(void *, void **) = f;\n", "-std=gnu23" },
        { "void __attribute__((intel_ocl_bicc)) f(int);\nvoid __attribute__((swiftcall)) f(int);\n", "-std=gnu17" },
        { "void __attribute__((intel_ocl_bicc)) f(int);\nvoid __attribute__((swiftcall)) f(int);\n", "-std=gnu23" },
        { "void __attribute__((swiftcall)) f(void);\nvoid __attribute__((swiftasynccall)) f(void);\n", "-std=gnu17" },
        { "void __attribute__((swiftcall)) f(void);\nvoid __attribute__((swiftasynccall)) f(void);\n", "-std=gnu23" },
        { "void __attribute__((swiftcall, intel_ocl_bicc)) f(void);\n", "-std=gnu17" },
        { "void __attribute__((swiftcall, intel_ocl_bicc)) f(void);\n", "-std=gnu23" },
        { "void __attribute__((swiftcall)) f(int, ...);\n", "-std=gnu17" },
        { "void __attribute__((swiftcall)) f(int, ...);\n", "-std=gnu23" },
        { "void __attribute__((swiftasynccall)) f(int, ...);\n", "-std=gnu17" },
        { "void __attribute__((swiftasynccall)) f(int, ...);\n", "-std=gnu23" },
        { "void f(void *c) __attribute__((swiftcall));\n", "-std=gnu17" },
        { "void f(void *c) __attribute__((swiftcall));\n", "-std=gnu23" },
        { "void __attribute__((swiftcall)) f(int c[__attribute__((swift_context)) 3]);\n", "-std=gnu17" },
        { "void __attribute__((swiftcall)) f(int c[__attribute__((swift_context)) 3]);\n", "-std=gnu23" },
        { "void __attribute__((swiftcall)) f(void *__attribute__((swift_async_context)) c);\n", "-std=gnu17" },
        { "void __attribute__((swiftcall)) f(void *__attribute__((swift_async_context)) c);\n", "-std=gnu23" },
        { "void __attribute__((swiftcall)) f(void *__attribute__((swift_context)) c, void **__attribute__((swift_error_result)) e);\nvoid __attribute__((swiftasynccall)) g(void *__attribute__((swift_async_context)) a, int *__attribute__((swift_indirect_result)) r);\nvoid __attribute__((intel_ocl_bicc)) h(int);\n", "-std=gnu17" },
        { "void __attribute__((swiftcall)) f(void *__attribute__((swift_context)) c, void **__attribute__((swift_error_result)) e);\nvoid __attribute__((swiftasynccall)) g(void *__attribute__((swift_async_context)) a, int *__attribute__((swift_indirect_result)) r);\nvoid __attribute__((intel_ocl_bicc)) h(int);\n", "-std=gnu23" },
        { "void __attribute__((swiftcall)) f(void *__attribute__((swift_context)) c);\nvoid (__attribute__((swiftcall)) *p)(void *) = 0;\nint same = __builtin_types_compatible_p(__typeof__(f), __typeof__(f));\n", "-std=gnu17" },
        { "void __attribute__((swiftcall)) f(void *__attribute__((swift_context)) c);\nvoid (__attribute__((swiftcall)) *p)(void *) = 0;\nint same = __builtin_types_compatible_p(__typeof__(f), __typeof__(f));\n", "-std=gnu23" },
        { "void __attribute__((swiftasynccall)) f(void *__attribute__((swift_context)) c);\n", "-std=gnu17" },
        { "void __attribute__((swiftasynccall)) f(void *__attribute__((swift_context)) c);\n", "-std=gnu23" },
        { "void __attribute__((swiftcall)) f(void *__attribute__((swift_context)) c, void **__attribute__((swift_error_result)) e) { (void)c;\n(void)e;\n}\n", "-std=gnu17" },
        { "void __attribute__((swiftcall)) f(void *__attribute__((swift_context)) c, void **__attribute__((swift_error_result)) e) { (void)c;\n(void)e;\n}\n", "-std=gnu23" },
        { "void __attribute__((swiftcall)) f(void *__attribute__((swift_context, swift_context)) c);\n", "-std=gnu17" },
        { "void __attribute__((swiftcall)) f(void *__attribute__((swift_context, swift_context)) c);\n", "-std=gnu23" },
        { "void __attribute__((swiftcall)) f(int *__attribute__((swift_indirect_result)) a, int *__attribute__((swift_indirect_result)) b, int x);\n", "-std=gnu17" },
        { "void __attribute__((swiftcall)) f(int *__attribute__((swift_indirect_result)) a, int *__attribute__((swift_indirect_result)) b, int x);\n", "-std=gnu23" },
        { "void __attribute__((swiftcall)) f(void);\nvoid __attribute__((swiftcall)) f();\n", "-std=gnu17" },
        { "void __attribute__((swiftcall)) f() {}\n", "-std=gnu17" },
        { "void __attribute__((intel_ocl_bicc)) f();\n", "-std=gnu17" },
        { "typedef void __attribute__((swiftcall)) T();\n", "-std=gnu17" },
        { "void __attribute__((swiftcall)) f(void *__attribute__((swift_context)) c, void *__attribute__((swift_context)) d);\n", "-std=gnu17" },
        { "void __attribute__((swiftcall)) f(void *__attribute__((swift_context)) c, void *__attribute__((swift_context)) d);\n", "-std=gnu23" },
        { "void __attribute__((intel_ocl_bicc)) f(int, ...);\n", "-std=gnu17" },
        { "void __attribute__((intel_ocl_bicc)) f(int, ...);\n", "-std=gnu23" },
        { "void __attribute__((swiftcall)) f(void *__attribute__((swift_context)) c, int **__attribute__((swift_error_result)) e);\n", "-std=gnu17" },
        { "void __attribute__((swiftcall)) f(void *__attribute__((swift_context)) c, int **__attribute__((swift_error_result)) e);\n", "-std=gnu23" },
        { "typedef void __attribute__((swiftcall)) T(void *__attribute__((swift_context)) c);\nT f;\nvoid __attribute__((swiftcall)) f(void *__attribute__((swift_context)) c);\n", "-std=gnu17" },
        { "typedef void __attribute__((swiftcall)) T(void *__attribute__((swift_context)) c);\nT f;\nvoid __attribute__((swiftcall)) f(void *__attribute__((swift_context)) c);\n", "-std=gnu23" },
        { "struct S { int __attribute__((swift_context)) x;\n};\n", "-std=gnu17" },
        { "struct S { int __attribute__((swift_context)) x;\n};\n", "-std=gnu23" },
        { "void __attribute__((swift_indirect_result)) *f(void);\n", "-std=gnu17" },
        { "void __attribute__((swift_indirect_result)) *f(void);\n", "-std=gnu23" },
        { "int __attribute__((swift_context)) v;\n", "-std=gnu17" },
        { "int __attribute__((swift_context)) v;\n", "-std=gnu23" },
        { "void f(int);\nvoid __attribute__((swiftcall)) f(int);\n", "-std=gnu17" },
        { "void __attribute__((swiftcall)) f(int);\nvoid f(int);\nvoid __attribute__((intel_ocl_bicc)) f(int);\n", "-std=gnu17" },
        { "void __attribute__((ms_abi)) f(int);\nvoid __attribute__((preserve_most)) f(int);\n", "-std=gnu17" },
        { "void __attribute__((regcall)) f();\n", "-std=gnu17" },
        { "void __attribute__((swiftcall)) f(int, ...);\nvoid __attribute__((intel_ocl_bicc)) g(int, ...);\n", "-std=gnu17" },
        // swift_async_context of any convention, which clang's checkExtParameterInfos doesn't check (#1743's review).
        { "void f(void *c __attribute__((swift_async_context)));\nvoid __attribute__((ms_abi)) g(void *__attribute__((swift_async_context)) c);\n"
          "void __attribute__((intel_ocl_bicc)) h(void *__attribute__((swift_async_context)) c, int x);\nlong k(void *__attribute__((swift_async_context)) c) { return (long)c; }\n", "-std=gnu17" },
        { "void f(void *c __attribute__((swift_async_context)));\nvoid __attribute__((preserve_most)) g(int x, void *__attribute__((swift_async_context)) c);\n", "-std=gnu23" },
        // The convention's error once per function, at its first incompatible parameter (clang's hasCheckedSwiftCall, #1447).
        { "void f(void *__attribute__((swift_context)) c, void **__attribute__((swift_error_result)) e);\n", "-std=gnu17" },
        { "void f(int *__attribute__((swift_indirect_result)) a, int *__attribute__((swift_indirect_result)) b, int x);\n", "-std=gnu23" },
        // The function chunk nearest the name of a pointer's or an array's declarator (#1447): the declaration's specifiers'
        // and trailing conventions, but not one in the pointer's own chunk, which applies after clang builds it.
        { "void (*p)(__attribute__((swift_context)) void *c) __attribute__((swiftcall));\n", "-std=gnu17" },
        { "void (*p)(__attribute__((swift_context)) void *c) __attribute__((swiftcall));\n", "-std=gnu23" },
        { "__attribute__((swiftcall)) void (*p)(__attribute__((swift_context)) void *c);\n", "-std=gnu17" },
        { "__attribute__((swiftcall)) void (*p)(__attribute__((swift_context)) void *c);\n", "-std=gnu23" },
        { "void (__attribute__((swiftcall)) *p)(__attribute__((swift_context)) void *c);\n", "-std=gnu17" },
        { "void (__attribute__((swiftcall)) *p)(__attribute__((swift_context)) void *c);\n", "-std=gnu23" },
        { "void (*p)(__attribute__((swift_context)) void *c);\n", "-std=gnu17" },
        { "void (*p)(__attribute__((swift_context)) void *c);\n", "-std=gnu23" },
        { "typedef void (*T)(__attribute__((swift_context)) void *c) __attribute__((swiftcall)); T t;\n", "-std=gnu17" },
        { "typedef void (*T)(__attribute__((swift_context)) void *c) __attribute__((swiftcall)); T t;\n", "-std=gnu23" },
        { "void (*a[2])(void *__attribute__((swift_error_result)) *e) __attribute__((swiftcall));\n", "-std=gnu17" },
        { "void (*a[2])(void *__attribute__((swift_error_result)) *e) __attribute__((swiftcall));\n", "-std=gnu23" },
        { "void (*a[2])(__attribute__((swift_context)) void *c, void *__attribute__((swift_error_result)) *e) __attribute__((swiftcall));\n", "-std=gnu17" },
        { "void (*a[2])(__attribute__((swift_context)) void *c, void *__attribute__((swift_error_result)) *e) __attribute__((swiftcall));\n", "-std=gnu23" },
        { "void (* const p)(__attribute__((swift_context)) void *c) __attribute__((swiftasynccall));\n", "-std=gnu17" },
        { "void (* const p)(__attribute__((swift_context)) void *c) __attribute__((swiftasynccall));\n", "-std=gnu23" },
        { "void ((*p))(__attribute__((swift_context)) void *c) __attribute__((swiftcall));\n", "-std=gnu17" },
        { "void ((*p))(__attribute__((swift_context)) void *c) __attribute__((swiftcall));\n", "-std=gnu23" },
        { "void (*p)(__attribute__((swift_context)) void *c) __attribute__((swiftcall)), (*q)(__attribute__((swift_context)) void *c);\n", "-std=gnu17" },
        { "void (*p)(__attribute__((swift_context)) void *c) __attribute__((swiftcall)), (*q)(__attribute__((swift_context)) void *c);\n", "-std=gnu23" },
        { "void (*p)(__attribute__((swift_async_context)) void *c);\n", "-std=gnu17" },
        { "void (*p)(__attribute__((swift_async_context)) void *c);\n", "-std=gnu23" },
        // A function chunk farther from the name than the nearest has no convention where clang builds it (#1447): its
        // Swift ABIs are checked as System V's, whatever conventions the declaration gives.
        { "void (*f(void))(__attribute__((swift_context)) void *) __attribute__((swiftcall));\n", "-std=gnu17" },
        { "void (*f(void))(__attribute__((swift_context)) void *) __attribute__((swiftcall));\n", "-std=gnu23" },
        { "void (*f(void))(__attribute__((swift_context)) void *);\n", "-std=gnu17" },
        { "void (*f(void))(__attribute__((swift_context)) void *);\n", "-std=gnu23" },
        { "void (*(*p)(int))(__attribute__((swift_context)) void *c) __attribute__((swiftcall));\n", "-std=gnu17" },
        { "void (*(*p)(int))(__attribute__((swift_context)) void *c) __attribute__((swiftcall));\n", "-std=gnu23" },
        { "__attribute__((swiftcall)) void (*(*p)(int))(void *__attribute__((swift_error_result)) *e);\n", "-std=gnu17" },
        { "__attribute__((swiftcall)) void (*(*p)(int))(void *__attribute__((swift_error_result)) *e);\n", "-std=gnu23" },
        { "void g(void (*(*q)(int))(int *__attribute__((swift_indirect_result)) r, int *__attribute__((swift_indirect_result)) s));\n", "-std=gnu17" },
        { "void g(void (*(*q)(int))(int *__attribute__((swift_indirect_result)) r, int *__attribute__((swift_indirect_result)) s));\n", "-std=gnu23" },
        { "void (*(*p)(int))(void *__attribute__((swift_async_context)) c);\n", "-std=gnu17" },
        { "void (*(*p)(int))(void *__attribute__((swift_async_context)) c);\n", "-std=gnu23" },
        { "void (*(*p)(int))(int x, int *__attribute__((swift_indirect_result)) r);\n", "-std=gnu17" },
        { "void (*(*p)(int))(int x, int *__attribute__((swift_indirect_result)) r);\n", "-std=gnu23" },
        // no_caller_saved_registers added by a redeclaration (#1447): clang's err_function_attribute_mismatch before the
        // type's conflict, noted at the declaration its lookup found (the latest, a block's), its spelling normalized, a
        // C23 one's with its scope; one that drops it inherits it, and a definition's after a declaration's is the error too.
        { "void a(void);\n__attribute__((no_caller_saved_registers)) void a(void);\nvoid b(void);\n__attribute__((__no_caller_saved_registers__)) void b(void);\n"
          "void c(void);\nvoid c(void) __attribute__((no_caller_saved_registers));\nvoid d(void);\nvoid d(void);\n__attribute__((no_caller_saved_registers)) void d(void);\n"
          "void g(int);\n__attribute__((no_caller_saved_registers)) void g(long);\nvoid h(void) { void k(void); }\n__attribute__((no_caller_saved_registers)) void k(void);\n"
          "__attribute__((no_caller_saved_registers)) void m(void);\nvoid m(void);\nvoid m(void) {}\nvoid n(void);\n__attribute__((no_caller_saved_registers)) void n(void) {}\n", "-std=gnu17" },
        { "void a(void);\n[[gnu::no_caller_saved_registers]] void a(void);\nvoid b(void);\n[[gnu::no_caller_saved_registers]] void b(void) __attribute__((no_caller_saved_registers));\n"
          "void c(void);\n__attribute__((no_caller_saved_registers)) void (c)(void);\nvoid h(void) { void k(void); __attribute__((no_caller_saved_registers)) void k(void); }\n", "-std=gnu23" },
        // regparm belongs to a function's canonical identity on x86-64 too, including a written zero. A bare
        // redeclaration inherits it; an explicit addition or replacement gets its attribute mismatch and prior note.
        { "int a(int);\nint a(int) __attribute__((regparm(0)));\n"
          "int b(int) __attribute__((regparm(0)));\nint b(int) __attribute__((regparm(3)));\n"
          "int c(int) __attribute__((regparm(3)));\nint c(int) __attribute__((regparm(0)));\n"
          "typedef int R(int) __attribute__((regparm(3)));\nR d;\nint d(int) __attribute__((regparm(2)));\n", "-std=gnu17" },
        { "typedef int R(int) __attribute__((regparm(3)));\nR f;\nint f(int);\nint f(int x) { return x; }\n"
          "_Static_assert(__builtin_types_compatible_p(__typeof__(f), R), \"inherited regparm\");\n"
          "typedef int P(int);\ntypedef int Z(int) __attribute__((regparm(0)));\n"
          "_Static_assert(!__builtin_types_compatible_p(P, Z), \"written zero\");\n"
          "_Static_assert(!__builtin_types_compatible_p(R, Z), \"different counts\");\n"
          "R *p;\nZ *z;\nvoid g(void) { p = z; z = p; }\n", "-std=gnu17" },
        { "typedef int R(int) __attribute__((regparm(3)));\n"
          "typedef R Salted __attribute__((cfi_salt(\"meta\")));\n"
          "typedef Salted Cleared __attribute__((cfi_salt(\"\")));\n"
          "_Static_assert(__builtin_types_compatible_p(R, Cleared), \"salt removal keeps regparm\");\n"
          "typedef R *Aligned __attribute__((aligned(32)));\ntypedef R * const Array[2];\nextern R f;\nAligned pointer = f;\nArray values = {f, f};\n"
          "typedef R Replaced __attribute__((regparm(2)));\ntypedef int Two(int) __attribute__((regparm(2)));\n"
          "_Static_assert(__builtin_types_compatible_p(Replaced, Two), \"explicit count replaces typedef\");\n"
          "_Static_assert(__builtin_types_compatible_p(__typeof__(*pointer), R), \"aligned pointer keeps regparm\");\n"
          "_Static_assert(_Alignof(Aligned) == 32, \"pointer typedef alignment\");\n"
          "__attribute__((regparm(3))) int oldstyle();\n__attribute__((regparm(3))) int oldstyle(x) int x; {return x;}\n", "-std=gnu17" },
        { "[[gnu::regparm(3)]] typedef int R(int);\n[[gnu::regparm(2)]] int (* const p[2])(int);\n"
          "R f;\nint f(int x) { return x; }\n_Static_assert(__builtin_types_compatible_p(__typeof__(f), R), \"inherited\");\n", "-std=gnu23" },
    };
    enum { LINES = 16384 };
    char* expected_lines = malloc(LINES);
    char* actual_lines = malloc(LINES);
    char source[PATH_MAX];
    snprintf(source, sizeof(source), "%s/convention-diagnostics.c", directory);
    for (uint32_t unit = 0; expected_lines != NULL && actual_lines != NULL && unit < BUSTER_ARRAY_LENGTH(units); unit += 1)
    {
        const bool made = parse_test_write(source, units[unit].source, strlen(units[unit].source));
        char* arguments[] = { (char*)clang, (char*)units[unit].standard, "-Wall", "-fsyntax-only", "-fno-caret-diagnostics", source, NULL, NULL };
        char* expected = NULL;
        const int oracle = made ? check_test_driver_spawn(arguments, &expected) : -1;
        const bool lines = expected != NULL && check_test_diagnostic_lines(expected, expected_lines, LINES);
        char description[4096];
        snprintf(description, sizeof(description), "convention diagnostics %u: clang's lines read", unit);
        check_test_expect(test, made && lines, description);
        for (uint32_t scalar = 0; lines && scalar < 2; scalar += 1)
        {
            arguments[0] = (char*)executable;
            arguments[6] = scalar != 0 ? "--scalar" : NULL;
            char* actual = NULL;
            const int status = check_test_driver_spawn(arguments, &actual);
            const bool same = actual != NULL && check_test_diagnostic_lines(actual, actual_lines, LINES) && strcmp(expected_lines, actual_lines) == 0;
            snprintf(description, sizeof(description), "convention diagnostics %u (%s %s), %s: status %d (clang %d), lines\n%s(clang\n%s)", unit, units[unit].standard,
                     units[unit].source, scalar != 0 ? "scalar" : "vector", status, oracle, actual_lines, expected_lines);
            check_test_expect(test, same && (status != 0) == (oracle != 0), description);
            free(actual);
        }
        free(expected);
    }
    free(expected_lines);
    free(actual_lines);
    unlink(source);
}

// Tier 0's preserving frames (#147, #1447: Tier0Function.preserve_general and the rest), by each path: preserve_most's
// and preserve_all's definitions, of a value, void, two registers' and a double's results, calls, a variable-length
// array, an object aligned to 64, variadic arguments and a backtrace from a callee, called from a harness clang builds
// (inline assembly that sets every general register and xmm0 to xmm15, or ymm0 to ymm15 with AVX, calls through r11 and
// reads them all back): every register the convention keeps but the result's must come back, rsp too, the results
// right and the backtraces through the frame complete. On x86-64; with probes, frame pointers and debug information;
// and, where the host has AVX2, for x86-64-v3, whose preserve_all keeps the YMMs whole. And the frames Tier 0's
// preserving frame doesn't take are refused by name: a musttail call's, __builtin_eh_return's and __builtin_setjmp's,
// which clang compiles.
static void check_test_driver_preserving_frames(CheckTest* test, const char* clang, const char* executable, const char* directory)
{
    static const char harness[] =
        "#include <execinfo.h>\n"
        "#include <stdint.h>\n"
        "#include <stdio.h>\n"
        "#include <string.h>\n"
        "#include <unwind.h>\n"
        "// probe(state): every general register but rsp from state->in (rbp's too), zmm0 to zmm31 and k0 to k7 with AVX-512 (ymm0\n"
        "// to ymm15 with AVX, xmm0 to xmm15 without) from state->vin and state->kin, a call of state->fn through r11 (r11 holds it),\n"
        "// then every register into state->out, state->vout and state->kout.\n"
        "typedef struct State { uint64_t in[16]; uint64_t out[16]; uint8_t vin[32][64]; uint8_t vout[32][64]; uint64_t kin[8]; uint64_t kout[8]; void* fn; uint64_t sp; } State;\n"
        "_Static_assert(__builtin_offsetof(State, vin) == 256 && __builtin_offsetof(State, vout) == 2304 && __builtin_offsetof(State, kin) == 4352 && __builtin_offsetof(State, kout) == 4416 && __builtin_offsetof(State, fn) == 4480 && __builtin_offsetof(State, sp) == 4488, \"layout\");\n"
        "void probe(State* s);\n"
        "#define LOW \"0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15\"\n"
        "#define ALL LOW \",16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31\"\n"
        "__asm__(\".text\\n.globl probe\\n.type probe,@function\\nprobe:\\n\"\n"
        "        \"push %rbx\\npush %rbp\\npush %r12\\npush %r13\\npush %r14\\npush %r15\\npush %rdi\\nmov %rdi, %rax\\n\"\n"
        "#if defined(__AVX512F__)\n"
        "        \".irp n,\" ALL \"\\nvmovdqu64 256+64*\\\\n(%rax), %zmm\\\\n\\n.endr\\n.irp n,0,1,2,3,4,5,6,7\\nkmovq 4352+8*\\\\n(%rax), %k\\\\n\\n.endr\\n\"\n"
        "#elif defined(__AVX__)\n"
        "        \".irp n,\" LOW \"\\nvmovdqu 256+64*\\\\n(%rax), %ymm\\\\n\\n.endr\\n\"\n"
        "#else\n"
        "        \".irp n,\" LOW \"\\nmovdqu 256+64*\\\\n(%rax), %xmm\\\\n\\n.endr\\n\"\n"
        "#endif\n"
        "        \"mov %rsp, 4488(%rax)\\nmov 8(%rax), %rcx\\nmov 16(%rax), %rdx\\nmov 24(%rax), %rbx\\nmov 40(%rax), %rbp\\nmov 48(%rax), %rsi\\nmov 56(%rax), %rdi\\n\"\n"
        "        \"mov 64(%rax), %r8\\nmov 72(%rax), %r9\\nmov 80(%rax), %r10\\nmov 96(%rax), %r12\\nmov 104(%rax), %r13\\nmov 112(%rax), %r14\\nmov 120(%rax), %r15\\n\"\n"
        "        \"mov 4480(%rax), %r11\\nmov (%rax), %rax\\ncall *%r11\\npush %rax\\nmov 8(%rsp), %rax\\npop 128(%rax)\\n\"\n"
        "        \"mov %rcx, 136(%rax)\\nmov %rdx, 144(%rax)\\nmov %rbx, 152(%rax)\\nmov %rsp, 160(%rax)\\nmov %rbp, 168(%rax)\\nmov %rsi, 176(%rax)\\nmov %rdi, 184(%rax)\\n\"\n"
        "        \"mov %r8, 192(%rax)\\nmov %r9, 200(%rax)\\nmov %r10, 208(%rax)\\nmov %r11, 216(%rax)\\nmov %r12, 224(%rax)\\nmov %r13, 232(%rax)\\nmov %r14, 240(%rax)\\nmov %r15, 248(%rax)\\n\"\n"
        "#if defined(__AVX512F__)\n"
        "        \".irp n,\" ALL \"\\nvmovdqu64 %zmm\\\\n, 2304+64*\\\\n(%rax)\\n.endr\\n.irp n,0,1,2,3,4,5,6,7\\nkmovq %k\\\\n, 4416+8*\\\\n(%rax)\\n.endr\\nvzeroupper\\n\"\n"
        "#elif defined(__AVX__)\n"
        "        \".irp n,\" LOW \"\\nvmovdqu %ymm\\\\n, 2304+64*\\\\n(%rax)\\n.endr\\nvzeroupper\\n\"\n"
        "#else\n"
        "        \".irp n,\" LOW \"\\nmovdqu %xmm\\\\n, 2304+64*\\\\n(%rax)\\n.endr\\n\"\n"
        "#endif\n"
        "        \"add $8, %rsp\\npop %r15\\npop %r14\\npop %r13\\npop %r12\\npop %rbp\\npop %rbx\\nret\\n.globl probe_end\\nprobe_end:\\n\");\n"
        "// What each convention keeps of a vector register: preserve_all's whole YMMs with AVX (xmm without), and\n"
        "// no_caller_saved_registers' whole ZMMs, zmm16 to zmm31 and the masks with AVX-512 (each mask's 8 bytes, BW's).\n"
        "#ifdef __AVX__\n"
        "#define ALL_WIDTH 32\n"
        "#else\n"
        "#define ALL_WIDTH 16\n"
        "#endif\n"
        "#ifdef __AVX512F__\n"
        "#define EVERY_WIDTH 64\n"
        "#define EVERY_VECTORS 0xffffffffu\n"
        "#define EVERY_MASKS 0xffu\n"
        "#else\n"
        "#define EVERY_WIDTH ALL_WIDTH\n"
        "#define EVERY_VECTORS 0xffffu\n"
        "#define EVERY_MASKS 0u\n"
        "#endif\n"
        "// intel_ocl_bicc's (#1447, LLVM's CSR_64_Intel_OCL_BI and its _AVX and _AVX512): xmm8 to xmm15, whole YMMs with AVX,\n"
        "// and with AVX-512 rsi, zmm16 to zmm31 and k4 to k7 past System V's callee-saved general registers.\n"
        "#ifdef __AVX512F__\n"
        "#define OCL_WIDTH 64\n"
        "#define OCL_VECTORS 0xffff0000u\n"
        "#define OCL_MASKS 0xf0u\n"
        "#define OCL_GENERAL (1u << 6)\n"
        "#else\n"
        "#define OCL_WIDTH ALL_WIDTH\n"
        "#define OCL_VECTORS 0xff00u\n"
        "#define OCL_MASKS 0u\n"
        "#define OCL_GENERAL 0u\n"
        "#endif\n"
        "static State last;\n"
        "static const char* names[16] = { \"rax\", \"rcx\", \"rdx\", \"rbx\", \"rsp\", \"rbp\", \"rsi\", \"rdi\", \"r8\", \"r9\", \"r10\", \"r11\", \"r12\", \"r13\", \"r14\", \"r15\" };\n"
        "// The value a general register has when probe calls: s->in's, but r11's, which holds the function.\n"
        "static uint64_t given(const State* s, uint32_t r) { return r == 11 ? (uint64_t)s->fn : s->in[r]; }\n"
        "// A call of `fn` with a and b in rdi and rsi: the general registers `kept`, the vector ones `vkept` (their first `width`\n"
        "// bytes) and the masks `kkept` must come back.\n"
        "static int check(const char* what, void* fn, uint32_t kept, uint32_t vkept, size_t width, uint32_t kkept, long a, long b, long* result)\n"
        "{\n"
        "    State s;\n"
        "    memset(&s, 0, sizeof(s));\n"
        "    for (uint32_t r = 0; r < 16; r += 1) { s.in[r] = 0x1111111111111111ull * (r + 1) ^ 0x0123456789abcdefull; }\n"
        "    s.in[7] = (uint64_t)a;\n"
        "    s.in[6] = (uint64_t)b;\n"
        "    for (uint32_t v = 0; v < 32; v += 1) { for (uint32_t k = 0; k < 64; k += 1) { s.vin[v][k] = (uint8_t)(v * 37 + k * 11 + 5); } }\n"
        "    for (uint32_t k = 0; k < 8; k += 1) { s.kin[k] = 0x0f1e2d3c4b5a6978ull * (k + 3); }\n"
        "    s.fn = fn;\n"
        "    probe(&s);\n"
        "    last = s;\n"
        "    int bad = s.out[4] != s.sp;\n"
        "    for (uint32_t r = 0; r < 16; r += 1)\n"
        "    {\n"
        "        if ((kept >> r & 1) && r != 4 && s.out[r] != given(&s, r)) { printf(\"%s: %s changed\\n\", what, names[r]); bad = 1; }\n"
        "    }\n"
        "    for (uint32_t v = 0; v < 32; v += 1)\n"
        "    {\n"
        "        if ((vkept >> v & 1) && memcmp(s.vin[v], s.vout[v], width) != 0) { printf(\"%s: vector register %u changed\\n\", what, v); bad = 1; }\n"
        "    }\n"
        "    for (uint32_t k = 0; k < 8; k += 1)\n"
        "    {\n"
        "        if ((kkept >> k & 1) && s.kout[k] != s.kin[k]) { printf(\"%s: k%u changed\\n\", what, k); bad = 1; }\n"
        "    }\n"
        "    *result = (long)s.out[0];\n"
        "    return bad;\n"
        "}\n"
        "// A backtrace from a callee of the preserving frame (observe): each general register of `unwound_kept` (but rsp, the CFA)\n"
        "// libgcc's unwinder recovers in the frame of its call from probe, which the frame's rules give, into `unwound`. libgcc has\n"
        "// no place of a register no frame on the way saves, so the others aren't read.\n"
        "extern char probe_end[];\n"
        "static uint64_t unwound[16];\n"
        "static uint32_t unwound_kept;\n"
        "static int unwound_found;\n"
        "static _Unwind_Reason_Code unwound_frame(struct _Unwind_Context* context, void* argument)\n"
        "{\n"
        "    static const int dwarf[16] = { 0, 2, 1, 3, 7, 6, 4, 5, 8, 9, 10, 11, 12, 13, 14, 15 };\n"
        "    const uintptr_t ip = _Unwind_GetIP(context);\n"
        "    (void)argument;\n"
        "    if (ip > (uintptr_t)probe && ip <= (uintptr_t)probe_end && !unwound_found)\n"
        "    {\n"
        "        for (int r = 0; r < 16; r += 1) { unwound[r] = r == 4 || (unwound_kept >> r & 1) == 0 ? 0 : _Unwind_GetGR(context, dwarf[r]); }\n"
        "        unwound_found = 1;\n"
        "    }\n"
        "    return _URC_NO_REASON;\n"
        "}\n"
        "void observe(void) { _Unwind_Backtrace(unwound_frame, 0); }\n"
        "// The registers `kept` an unwinder recovers in probe's frame are those probe called with.\n"
        "static int recovered(const char* what, uint32_t kept)\n"
        "{\n"
        "    int bad = !unwound_found;\n"
        "    for (uint32_t r = 0; unwound_found && r < 16; r += 1)\n"
        "    {\n"
        "        if ((kept >> r & 1) && r != 4 && unwound[r] != given(&last, r)) { printf(\"%s: %s unwound as %llx\\n\", what, names[r], (unsigned long long)unwound[r]); bad = 1; }\n"
        "    }\n"
        "    unwound_found = 0;\n"
        "    return bad;\n"
        "}\n"
        "typedef struct Pair { long a, b; } Pair;\n"
        "long most(long a, long b);\n"
        "long most_calls(long a, long b);\n"
        "void most_void(long a, long b);\n"
        "Pair most_pair(long a, long b);\n"
        "long most_var(long n, ...);\n"
        "long all(long a, long b);\n"
        "long all_calls(long a, long b);\n"
        "double all_double(double a, double b);\n"
        "long all_vla(long a, long b);\n"
        "long all_aligned(long a, long b);\n"
        "long all_trace(long a, long b);\n"
        "void all_observe(long a, long b);\n"
        "long most_observe(long a, long b);\n"
        "long every(long a, long b);\n"
        "long every_calls(long a, long b);\n"
        "void every_void(long a, long b);\n"
        "double every_double(double a, double b);\n"
        "long every_aligned(long a, long b);\n"
        "long every_var(long n, ...);\n"
        "void every_observe(long a, long b);\n"
        "long every_cdecl(long a, long b);\n"
        "long ocl(long a, long b);\n"
        "long ocl_calls(long a, long b);\n"
        "double ocl_double(double a, double b);\n"
        "long most_every(long a, long b);\n"
        "long all_every(long a, long b);\n"
        "long ocl_every(long a, long b);\n"
        "double ocl_every_double(double a, double b);\n"
        "extern int depth_seen;\n"
        "int main(void)\n"
        "{\n"
        "    // rbx, rbp and r12 to r15, and preserve_most's rax, rcx, rdx, rsi, rdi, r8, r9 and r10, but a result's.\n"
        "    const uint32_t most_set = 1u << 3 | 1u << 5 | 0xf000u | 1u << 0 | 1u << 1 | 1u << 2 | 1u << 6 | 1u << 7 | 1u << 8 | 1u << 9 | 1u << 10;\n"
        "    long r = 0;\n"
        "    int bad = 0;\n"
        "    bad |= check(\"most\", (void*)most, most_set & ~1u, 0, 16, 0, 40, 2, &r) || r != 42;\n"
        "    bad |= check(\"most_calls\", (void*)most_calls, most_set & ~1u, 0, 16, 0, 40, 2, &r) || r != 126;\n"
        "    bad |= check(\"most_void\", (void*)most_void, most_set, 0, 16, 0, 40, 2, &r);\n"
        "    bad |= check(\"most_pair\", (void*)most_pair, most_set & ~5u, 0, 16, 0, 40, 2, &r) || r != 42;\n"
        "    bad |= check(\"all\", (void*)all, most_set & ~1u, 0xffff, ALL_WIDTH, 0, 40, 2, &r) || r != 42;\n"
        "    bad |= check(\"all_calls\", (void*)all_calls, most_set & ~1u, 0xffff, ALL_WIDTH, 0, 40, 2, &r) || r != 126;\n"
        "    bad |= check(\"all_double\", (void*)all_double, most_set & ~1u, 0xfffe, ALL_WIDTH, 0, 1, 2, &r);\n"
        "    bad |= check(\"all_vla\", (void*)all_vla, most_set & ~1u, 0xffff, ALL_WIDTH, 0, 40, 2, &r) || r != 42;\n"
        "    bad |= check(\"all_aligned\", (void*)all_aligned, most_set & ~1u, 0xffff, ALL_WIDTH, 0, 40, 2, &r) || r != 42;\n"
        "    // A backtrace from a callee reaches through the frame: to probe, which has no unwind tables, and directly to main and on.\n"
        "    bad |= check(\"all_trace\", (void*)all_trace, most_set & ~1u, 0xffff, ALL_WIDTH, 0, 40, 2, &r) || r != 42 || depth_seen != 3;\n"
        "    depth_seen = 0;\n"
        "    bad |= all_trace(1, 2) != 3 || depth_seen < 5;\n"
        "    // The caller's registers through the frame's rules, every one the convention keeps.\n"
        "    unwound_kept = most_set;\n"
        "    bad |= check(\"all_observe\", (void*)all_observe, most_set, 0xffff, ALL_WIDTH, 0, 40, 2, &r) || recovered(\"all_observe\", most_set);\n"
        "    unwound_kept = most_set & ~1u;\n"
        "    bad |= check(\"most_observe\", (void*)most_observe, most_set & ~1u, 0, 16, 0, 40, 2, &r) || r != 42 || recovered(\"most_observe\", most_set & ~1u);\n"
        "    bad |= most_var(3, 10L, 20L, 12L) != 42;\n"
        "    // no_caller_saved_registers' every register: preserve_most's general ones and r11, and every vector and mask one.\n"
        "    const uint32_t every_set = most_set | 1u << 11;\n"
        "    bad |= check(\"every\", (void*)every, every_set & ~1u, EVERY_VECTORS, EVERY_WIDTH, EVERY_MASKS, 40, 2, &r) || r != 42;\n"
        "    bad |= check(\"every_calls\", (void*)every_calls, every_set & ~1u, EVERY_VECTORS, EVERY_WIDTH, EVERY_MASKS, 40, 2, &r) || r != 126;\n"
        "    bad |= check(\"every_void\", (void*)every_void, every_set, EVERY_VECTORS, EVERY_WIDTH, EVERY_MASKS, 40, 2, &r);\n"
        "    bad |= check(\"every_double\", (void*)every_double, every_set & ~1u, EVERY_VECTORS & ~1u, EVERY_WIDTH, EVERY_MASKS, 1, 2, &r);\n"
        "    bad |= check(\"every_aligned\", (void*)every_aligned, every_set & ~1u, EVERY_VECTORS, EVERY_WIDTH, EVERY_MASKS, 40, 2, &r) || r != 42;\n"
        "    unwound_kept = every_set;\n"
        "    bad |= check(\"every_observe\", (void*)every_observe, every_set, EVERY_VECTORS, EVERY_WIDTH, EVERY_MASKS, 40, 2, &r) || recovered(\"every_observe\", every_set);\n"
        "    bad |= every_var(3, 10L, 20L, 12L) != 42 || every_double(2.0, 3.0) != 7.0;\n"
        "    // cdecl before the bit, which is still its type (#1639's review).\n"
        "    bad |= check(\"every_cdecl\", (void*)every_cdecl, every_set & ~1u, EVERY_VECTORS, EVERY_WIDTH, EVERY_MASKS, 40, 2, &r) || r != 42;\n"
        "    // intel_ocl_bicc's System V callee-saved registers and its own, but a result's.\n"
        "    const uint32_t ocl_set = 1u << 3 | 1u << 5 | 0xf000u | OCL_GENERAL;\n"
        "    bad |= check(\"ocl\", (void*)ocl, ocl_set, OCL_VECTORS, OCL_WIDTH, OCL_MASKS, 40, 2, &r) || r != 42;\n"
        "    bad |= check(\"ocl_calls\", (void*)ocl_calls, ocl_set, OCL_VECTORS, OCL_WIDTH, OCL_MASKS, 40, 2, &r) || r != 126;\n"
        "    bad |= check(\"ocl_double\", (void*)ocl_double, ocl_set, OCL_VECTORS, OCL_WIDTH, OCL_MASKS, 1, 2, &r) || ocl_double(2.0, 3.0) != 7.0;\n"
        "    // no_caller_saved_registers beside another convention (#1447): every register, the convention's arguments.\n"
        "    bad |= check(\"most_every\", (void*)most_every, every_set & ~1u, EVERY_VECTORS, EVERY_WIDTH, EVERY_MASKS, 40, 2, &r) || r != 126;\n"
        "    bad |= check(\"all_every\", (void*)all_every, every_set & ~1u, EVERY_VECTORS, EVERY_WIDTH, EVERY_MASKS, 40, 2, &r) || r != 42;\n"
        "    bad |= check(\"ocl_every\", (void*)ocl_every, every_set & ~1u, EVERY_VECTORS, EVERY_WIDTH, EVERY_MASKS, 40, 2, &r) || r != 126;\n"
        "    bad |= ocl_every_double(2.0, 3.0) != 7.0 || most_every(1, 2) != 9;\n"
        "    Pair p = most_pair(5, 3);\n"
        "    bad |= p.a != 8 || p.b != 2 || all_double(2.0, 3.0) != 7.0;\n"
        "    printf(bad ? \"FAILED\\n\" : \"ok\\n\");\n"
        "    return bad;\n"
        "}\n";
    static const char callees[] =
        "#include <execinfo.h>\n"
        "#include <stdarg.h>\n"
        "int printf(const char*, ...);\n"
        "typedef struct Pair { long a, b; } Pair;\n"
        "int depth_seen;\n"
        "__attribute__((noinline)) static void trace(void) { void* frames[32]; depth_seen = backtrace(frames, 32); }\n"
        "static long helper(long a, long b) { return (a + b) * 3; }\n"
        "__attribute__((preserve_most)) long most(long a, long b) { return a + b; }\n"
        "__attribute__((preserve_most)) long most_calls(long a, long b) { volatile double d = 1.5; d *= a; printf(\"\"); return helper(a, b) + (long)(d - d); }\n"
        "__attribute__((preserve_most)) void most_void(long a, long b) { volatile long x = a * b; (void)x; }\n"
        "__attribute__((preserve_most)) Pair most_pair(long a, long b) { Pair p = { a + b, a - b }; return p; }\n"
        "__attribute__((preserve_most)) long most_var(long n, ...) { va_list ap; va_start(ap, n); long s = 0; for (long i = 0; i < n; i++) s += va_arg(ap, long); va_end(ap); return s; }\n"
        "__attribute__((preserve_all)) long all(long a, long b) { double x = (double)a * 0.5; return (long)(x * 2) + b; }\n"
        "__attribute__((preserve_all)) long all_calls(long a, long b) { char buf[64]; __builtin_snprintf(buf, sizeof buf, \"%f %ld\", 1.5, a); return helper(a, b); }\n"
        "__attribute__((preserve_all)) double all_double(double a, double b) { return a * b + 1.0; }\n"
        "__attribute__((preserve_all)) long all_vla(long a, long b) { char buf[a]; __builtin_memset(buf, 1, a); return buf[a - 1] + b + 39; }\n"
        "__attribute__((preserve_all)) long all_aligned(long a, long b) { _Alignas(64) char x[64]; __builtin_memset(x, (int)a, 64); printf(\"\"); return x[63] + b; }\n"
        "__attribute__((preserve_all)) long all_trace(long a, long b) { trace(); return a + b; }\n"
        "void observe(void);\n"
        "__attribute__((preserve_all)) void all_observe(long a, long b) { (void)a; (void)b; observe(); }\n"
        "__attribute__((preserve_most)) long most_observe(long a, long b) { observe(); return a + b; }\n"
        "__attribute__((no_caller_saved_registers)) long every(long a, long b) { return a + b; }\n"
        "__attribute__((no_caller_saved_registers)) long every_calls(long a, long b) { char buf[64]; __builtin_snprintf(buf, sizeof buf, \"%f %ld\", 1.5, a); return helper(a, b); }\n"
        "__attribute__((no_caller_saved_registers)) void every_void(long a, long b) { volatile long x = a * b; (void)x; }\n"
        "__attribute__((no_caller_saved_registers, sysv_abi)) double every_double(double a, double b) { return a * b + 1.0; }\n"
        "__attribute__((no_caller_saved_registers)) long every_aligned(long a, long b) { _Alignas(64) char x[64]; __builtin_memset(x, (int)a, 64); printf(\"\"); return x[63] + b; }\n"
        "__attribute__((no_caller_saved_registers)) long every_var(long n, ...) { va_list ap; va_start(ap, n); long s = 0; for (long i = 0; i < n; i++) s += va_arg(ap, long); va_end(ap); return s; }\n"
        "__attribute__((no_caller_saved_registers)) void every_observe(long a, long b) { (void)a; (void)b; observe(); }\n"
        "__attribute__((cdecl, no_caller_saved_registers)) long every_cdecl(long a, long b) { char buf[64]; __builtin_snprintf(buf, sizeof buf, \"%f\", 2.5); return a + b; }\n"
        "__attribute__((intel_ocl_bicc)) long ocl(long a, long b) { double x = (double)a * 0.5; return (long)(x * 2) + b; }\n"
        "__attribute__((intel_ocl_bicc)) long ocl_calls(long a, long b) { char buf[64]; __builtin_snprintf(buf, sizeof buf, \"%f %ld\", 1.5, a); return helper(a, b); }\n"
        "__attribute__((intel_ocl_bicc)) double ocl_double(double a, double b) { char buf[64]; __builtin_snprintf(buf, sizeof buf, \"%f\", a); return a * b + 1.0; }\n"
        "__attribute__((preserve_most, no_caller_saved_registers)) long most_every(long a, long b) { char buf[64]; __builtin_snprintf(buf, sizeof buf, \"%f\", 2.5); return helper(a, b); }\n"
        "__attribute__((no_caller_saved_registers)) long all_every(long a, long b) __attribute__((preserve_all));\n"
        "long all_every(long a, long b) { double x = (double)a * 0.5; return (long)(x * 2) + b; }\n"
        "__attribute__((intel_ocl_bicc, no_caller_saved_registers)) long ocl_every(long a, long b) { char buf[64]; __builtin_snprintf(buf, sizeof buf, \"%f %ld\", 1.5, a); return helper(a, b); }\n"
        "__attribute__((no_caller_saved_registers, intel_ocl_bicc)) double ocl_every_double(double a, double b) { return a * b + 1.0; }\n";
    static const struct
    {
        const char* name;
        const char* source;
        const char* reason;
    } refusals[] = {
        { "musttail", "__attribute__((preserve_all)) long g(long a);\n__attribute__((preserve_all)) long f(long a) { __attribute__((musttail)) return g(a); }\n",
          "unsupported: musttail calls in a function of the preserve_most or preserve_all calling convention" },
        { "__builtin_eh_return", "__attribute__((preserve_most)) void f(long o, void *h) { __builtin_eh_return(o, h); }\n",
          "unsupported: __builtin_eh_return in a function of the preserve_most or preserve_all calling convention" },
        { "__builtin_setjmp", "void *buf[5];\n__attribute__((preserve_all)) int f(void) { return __builtin_setjmp(buf); }\n",
          "unsupported: __builtin_setjmp in a function of the preserve_most or preserve_all calling convention" },
        { "no_caller_saved_registers' __builtin_eh_return", "__attribute__((no_caller_saved_registers)) void f(long o, void *h) { __builtin_eh_return(o, h); }\n",
          "unsupported: __builtin_eh_return in a function with no_caller_saved_registers" },
        { "no_caller_saved_registers' __builtin_setjmp", "void *buf[5];\n__attribute__((no_caller_saved_registers)) int f(void) { return __builtin_setjmp(buf); }\n",
          "unsupported: __builtin_setjmp in a function with no_caller_saved_registers" },
        { "intel_ocl_bicc's __builtin_setjmp", "void *buf[5];\n__attribute__((intel_ocl_bicc)) int f(void) { return __builtin_setjmp(buf); }\n",
          "unsupported: __builtin_setjmp in a function of the intel_ocl_bicc calling convention" },
    };
    char harness_path[512];
    char callee_path[512];
    char object[512];
    char linked[512];
    snprintf(harness_path, sizeof(harness_path), "%s/preserving-harness.c", directory);
    snprintf(callee_path, sizeof(callee_path), "%s/preserving-callees.c", directory);
    snprintf(object, sizeof(object), "%s/preserving.o", directory);
    snprintf(linked, sizeof(linked), "%s/preserving", directory);
    const bool written = parse_test_write(harness_path, harness, sizeof(harness) - 1) && parse_test_write(callee_path, callees, sizeof(callees) - 1);
    check_test_expect(test, written, "preserving frames: fixtures written");
    static const char* const configurations[][4] = {
        { "-march=x86-64", NULL, NULL, NULL },
        { "-march=x86-64", "-fstack-clash-protection", "-fno-omit-frame-pointer", "-g" },
        { "-march=x86-64-v3", NULL, NULL, NULL },
        { "-march=x86-64-v4", NULL, NULL, NULL },
    };
    for (uint32_t c = 0; written && c < BUSTER_ARRAY_LENGTH(configurations); c += 1)
    {
        // x86-64-v3's code runs where the host has AVX2, and x86-64-v4's (no_caller_saved_registers' ZMMs and masks) where it
        // has AVX-512's F, BW, DQ and VL.
        const bool runs = c < 2 || (c == 2 && __builtin_cpu_supports("avx2")) ||
                          (c == 3 && __builtin_cpu_supports("avx512f") && __builtin_cpu_supports("avx512bw") && __builtin_cpu_supports("avx512dq") &&
                           __builtin_cpu_supports("avx512vl"));
        for (uint32_t p = 0; runs && p < 2; p += 1)
        {
            char* text = NULL;
            char* arguments[] = { (char*)executable, "--verify", "-std=gnu17", "-w", (char*)configurations[c][0], "-c", callee_path, "-o", object, NULL, NULL, NULL, NULL, NULL };
            uint32_t at = 9;
            for (uint32_t k = 1; k < 4 && configurations[c][k] != NULL; k += 1)
            {
                arguments[at++] = (char*)configurations[c][k];
            }
            arguments[at] = p == 1 ? "--scalar" : NULL;
            const int status = check_test_driver_spawn(arguments, &text);
            char description[2048];
            snprintf(description, sizeof(description), "preserving frames: %s%s by the %s path compile (status %d: %s)", configurations[c][0],
                     configurations[c][1] != NULL ? " with probes, frame pointers and -g" : "", p == 1 ? "scalar" : "vector", status, text != NULL ? text : "");
            check_test_expect(test, status == 0, description);
            free(text);
            text = NULL;
            char* link[] = { (char*)clang, (char*)configurations[c][0], "-O0", "-w", harness_path, object, "-o", linked, NULL };
            const bool built = status == 0 && check_test_driver_spawn(link, &text) == 0;
            free(text);
            char ran[4096] = { 0 };
            const bool running = built && check_test_driver_capture(linked, ran, sizeof(ran));
            snprintf(description, sizeof(description), "preserving frames: %s%s by the %s path keep their registers: %s", configurations[c][0],
                     configurations[c][1] != NULL ? " with probes, frame pointers and -g" : "", p == 1 ? "scalar" : "vector", running ? ran : "(nothing ran)");
            check_test_expect(test, running && strcmp(ran, "ok\n") == 0, description);
            unlink(object);
            unlink(linked);
        }
    }
    for (uint32_t r = 0; r < BUSTER_ARRAY_LENGTH(refusals); r += 1)
    {
        const bool made = parse_test_write(callee_path, refusals[r].source, strlen(refusals[r].source));
        char* text = NULL;
        char* reference[] = { (char*)clang, "-std=gnu17", "-O0", "-c", callee_path, "-o", object, NULL };
        const int oracle = made ? check_test_driver_spawn(reference, &text) : -1;
        free(text);
        for (uint32_t p = 0; made && p < 2; p += 1)
        {
            text = NULL;
            char* arguments[] = { (char*)executable, "-std=gnu17", "-c", callee_path, "-o", object, p == 1 ? "--scalar" : NULL, NULL };
            const int status = check_test_driver_spawn(arguments, &text);
            char description[1024];
            snprintf(description, sizeof(description), "preserving frames: %s by the %s path is refused by name where clang compiles it (status %d, clang %d: %s)",
                     refusals[r].name, p == 1 ? "scalar" : "vector", status, oracle, text != NULL ? text : "");
            check_test_expect(test, oracle == 0 && status == 1 && text != NULL && strstr(text, refusals[r].reason) != NULL, description);
            free(text);
        }
    }
    unlink(harness_path);
    unlink(callee_path);
    unlink(object);
}

// Keep the first failed command's status and complete captured output (#2226). The caller owns text; later commands
// must not run after a failure, or a stale object/executable could make the control appear to have passed.
typedef struct CheckInterruptProbe CheckInterruptProbe;
struct CheckInterruptProbe
{
    const char* stage;
    int status;
    char* text;
};

static CheckInterruptProbe check_test_interrupt_probe(char* const* compile, char* const* link, char* const* run)
{
    char* const* const commands[] = { compile, link, run };
    static const char* const stages[] = { "compile", "link", "run" };
    CheckInterruptProbe result = { 0 };
    for (uint32_t stage = 0; stage < BUSTER_ARRAY_LENGTH(commands); stage += 1)
    {
        free(result.text);
        result.text = NULL;
        result.stage = stages[stage];
        // Runtime loader/assertion diagnostics still go to the log; only stdout determines the probe's expected output.
        result.status = stage == 2 ? check_test_driver_child_streams(commands[stage], &result.text, true, true, true) :
                                    check_test_driver_spawn(commands[stage], &result.text);
        if (result.status != 0)
        {
            break;
        }
    }
    return result;
}

static bool check_test_interrupt_probe_passed(const CheckInterruptProbe* probe)
{
    return probe->status == 0 && probe->text != NULL && strcmp(probe->text, "ok\n") == 0;
}

static void check_test_interrupt_probe_report(FILE* output, const CheckInterruptProbe* probe, const char* version)
{
    fprintf(output, "interrupt handlers: clang control %s failed (status %d; expected clang %s, found %s):\n%s",
            probe->stage, probe->status, BUSTER_CLANG_REFERENCE_VERSION, version[0] != 0 ? version : "unknown",
            probe->text != NULL && probe->text[0] != 0 ? probe->text : "(no captured output)\n");
}

// A deterministic process fixture covers failures at each stage, successful empty/wrong output, and the success
// control independently of the host's interrupt support or Clang version. Its trace proves later stages did not run.
static void check_test_interrupt_probe_failures(CheckTest* test, const char* clang, const char* directory)
{
    char source[PATH_MAX];
    const bool located = check_test_fixture_path(source, sizeof(source), "driver/interrupt_probe_control.c");
    check_test_expect(test, located, "interrupt control: fixture path fits");
    char fixture[512];
    char trace[512];
    snprintf(fixture, sizeof(fixture), "%s/interrupt-probe-control", directory);
    snprintf(trace, sizeof(trace), "%s/interrupt-probe-trace", directory);
    char* build[] = { (char*)clang, "-std=gnu17", source, "-o", fixture, NULL };
    char* diagnostic = NULL;
    const int built = located ? check_test_driver_spawn(build, &diagnostic) : -1;
    check_test_expect(test, built == 0, "interrupt control: failure fixture builds");
    if (built != 0 && diagnostic != NULL)
    {
        fprintf(stderr, "%s", diagnostic);
    }
    free(diagnostic);
    static const struct
    {
        const char* mode;
        const char* stage;
        int status;
        const char* output;
        const char* trace;
        const char* errors;
    } cases[] = {
        { "compile", "compile", 41, "compile diagnostic\n", "compile\n", "" },
        { "link", "link", 42, "link diagnostic\n", "compile\nlink\n", "" },
        { "run", "run", 43, "run diagnostic\n", "compile\nlink\nrun\n", "" },
        { "stderr", "run", 44, "", "compile\nlink\nrun\n", "runtime diagnostic\n" },
        { "stderr-pass", "run", 0, "ok\n", "compile\nlink\nrun\n", "runtime diagnostic\n" },
        { "empty", "run", 0, "", "compile\nlink\nrun\n", "" },
        { "wrong", "run", 0, "wrong\n", "compile\nlink\nrun\n", "" },
        { "pass", "run", 0, "ok\n", "compile\nlink\nrun\n", "" },
    };
    for (uint32_t c = 0; built == 0 && c < BUSTER_ARRAY_LENGTH(cases); c += 1)
    {
        unlink(trace);
        char* compile[] = { fixture, "compile", (char*)cases[c].mode, trace, NULL };
        char* link[] = { fixture, "link", (char*)cases[c].mode, trace, NULL };
        char* run[] = { fixture, "run", (char*)cases[c].mode, trace, NULL };
        FILE* errors = tmpfile();
        fflush(stderr);
        const int saved_errors = dup(STDERR_FILENO);
        const bool redirected = errors != NULL && saved_errors >= 0 && dup2(fileno(errors), STDERR_FILENO) >= 0;
        CheckInterruptProbe probe = check_test_interrupt_probe(compile, link, run);
        fflush(stderr);
        const bool restored = saved_errors >= 0 && dup2(saved_errors, STDERR_FILENO) >= 0;
        if (saved_errors >= 0)
        {
            close(saved_errors);
        }
        char* error_text = NULL;
        const bool read_errors = errors != NULL && check_test_driver_read_file(fileno(errors), &error_text);
        if (errors != NULL)
        {
            fclose(errors);
        }
        check_test_expect(test, redirected && restored && read_errors && strcmp(error_text, cases[c].errors) == 0,
                          "interrupt control: runtime stderr reaches the test log without replacing stdout");
        free(error_text);
        char description[512];
        snprintf(description, sizeof(description), "interrupt control: %s preserves its stage, status and complete output", cases[c].mode);
        check_test_expect(test, strcmp(probe.stage, cases[c].stage) == 0 && probe.status == cases[c].status && probe.text != NULL &&
                                strcmp(probe.text, cases[c].output) == 0, description);
        const bool expected_pass = strcmp(cases[c].mode, "pass") == 0 || strcmp(cases[c].mode, "stderr-pass") == 0;
        check_test_expect(test, check_test_interrupt_probe_passed(&probe) == expected_pass, "interrupt control: only successful expected output passes");
        uint64_t length = 0;
        uint8_t* visited = check_test_driver_read_aligned(trace, &length);
        check_test_expect(test, visited != NULL && length == strlen(cases[c].trace) && memcmp(visited, cases[c].trace, length) == 0,
                          "interrupt control: no command runs after the first failure");
        free(visited);
        free(probe.text);
    }
    CheckInterruptProbe failed = {
        .stage = "compile",
        .status = 41,
        .text = "compile diagnostic\n",
    };
    FILE* report = tmpfile();
    char* reported = NULL;
    check_test_expect(test, report != NULL, "interrupt control: failure report capture opens");
    if (report != NULL)
    {
        check_test_interrupt_probe_report(report, &failed, "23.1.1");
        const bool flushed = fflush(report) == 0;
        const bool read = flushed && check_test_driver_read_file(fileno(report), &reported);
        check_test_expect(test, read && strstr(reported, "compile failed (status 41;") != NULL &&
                                strstr(reported, "expected clang " BUSTER_CLANG_REFERENCE_VERSION ", found 23.1.1") != NULL &&
                                strstr(reported, "compile diagnostic\n") != NULL, "interrupt control: failure report retains the non-reference version and diagnostic");
        fclose(report);
    }
    free(reported);
    unlink(trace);
    unlink(fixture);
}

// Tier 0's interrupt service routines (#147, Tier0Function.interrupt), by each path, run in user mode as the processor would:
// a probe clang builds loads every register, zmm0 to zmm31 and k0 to k7 with AVX-512 (whole YMMs with AVX, XMMs
// without), sets the direction flag, pushes an interrupt's frame (ss, rsp, rflags, cs and its own resume address, and an
// error code for the second kind) and jumps to the handler, whose iretq returns to it at the same privilege level; it then
// reads every register back. Every register must come back, rsp too, the direction flag set again as the frame had it;
// and the handlers record what they saw: the frame's rip, rsp and cs, the error code, and a cleared direction flag. The
// handlers make calls (whose callees keep nothing for them), use vectors and floating point, and realign their frame;
// variadic ones read the interrupted code's argument registers (#1447). Both
// paths' code, with --verify, on x86-64 (with probes, frame pointers and -g too), x86-64-v3 where the host has AVX2 and
// x86-64-v4 where it has AVX-512.
static void check_test_driver_interrupt_handlers(CheckTest* test, const char* clang, const char* executable, const char* directory)
{
    check_test_interrupt_probe_failures(test, clang, directory);
    static const char harness[] =
        "#include <stdint.h>\n"
        "#include <stdio.h>\n"
        "#include <string.h>\n"
        "typedef struct State { uint64_t in[16]; uint64_t out[16]; uint8_t vin[32][64]; uint8_t vout[32][64]; uint64_t kin[8]; uint64_t kout[8]; void* fn; uint64_t sp; uint64_t flags; } State;\n"
        "_Static_assert(__builtin_offsetof(State, vin) == 256 && __builtin_offsetof(State, vout) == 2304 && __builtin_offsetof(State, kin) == 4352 && __builtin_offsetof(State, kout) == 4416 && __builtin_offsetof(State, fn) == 4480 && __builtin_offsetof(State, sp) == 4488 && __builtin_offsetof(State, flags) == 4496, \"layout\");\n"
        "#define LOW \"0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15\"\n"
        "#define ALL LOW \",16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31\"\n"
        "#if defined(__AVX512F__)\n"
        "#define LOAD \".irp n,\" ALL \"\\nvmovdqu64 256+64*\\\\n(%rax), %zmm\\\\n\\n.endr\\n.irp n,0,1,2,3,4,5,6,7\\nkmovq 4352+8*\\\\n(%rax), %k\\\\n\\n.endr\\n\"\n"
        "#define STORE \".irp n,\" ALL \"\\nvmovdqu64 %zmm\\\\n, 2304+64*\\\\n(%rax)\\n.endr\\n.irp n,0,1,2,3,4,5,6,7\\nkmovq %k\\\\n, 4416+8*\\\\n(%rax)\\n.endr\\nvzeroupper\\n\"\n"
        "#define WIDTH 64\n"
        "#define VECTORS 0xffffffffu\n"
        "#define MASKS 0xffu\n"
        "#elif defined(__AVX__)\n"
        "#define LOAD \".irp n,\" LOW \"\\nvmovdqu 256+64*\\\\n(%rax), %ymm\\\\n\\n.endr\\n\"\n"
        "#define STORE \".irp n,\" LOW \"\\nvmovdqu %ymm\\\\n, 2304+64*\\\\n(%rax)\\n.endr\\nvzeroupper\\n\"\n"
        "#define WIDTH 32\n"
        "#define VECTORS 0xffffu\n"
        "#define MASKS 0u\n"
        "#else\n"
        "#define LOAD \".irp n,\" LOW \"\\nmovdqu 256+64*\\\\n(%rax), %xmm\\\\n\\n.endr\\n\"\n"
        "#define STORE \".irp n,\" LOW \"\\nmovdqu %xmm\\\\n, 2304+64*\\\\n(%rax)\\n.endr\\n\"\n"
        "#define WIDTH 16\n"
        "#define VECTORS 0xffffu\n"
        "#define MASKS 0u\n"
        "#endif\n"
        "// iprobe(state) and iprobe_error(state): two words, 0x2b2b2b2b and 0x3c3c3c3c below it, which a variadic handler's\n"
        "// overflow area reads, then every register from state (but rsp; r11 the handler, state->fn), the\n"
        "// direction flag set, then an interrupt's frame (and the error code 0x5a5a) and a jump to the handler, whose iretq comes\n"
        "// back to the resume label after the call that pushed it; then every register into state, and rflags.\n"
        "#define PROBE(name, error) \\\n"
        "    \".text\\n.globl \" name \"\\n.type \" name \",@function\\n\" name \":\\n\" \\\n"
        "    \"push %rbx\\npush %rbp\\npush %r12\\npush %r13\\npush %r14\\npush %r15\\npush %rdi\\nmov %rdi, %rax\\n\" LOAD \\\n"
        "    \"pushq $0x2b2b2b2b\\npushq $0x3c3c3c3c\\nmov %rsp, 4488(%rax)\\nmov 8(%rax), %rcx\\nmov 16(%rax), %rdx\\nmov 24(%rax), %rbx\\nmov 40(%rax), %rbp\\nmov 48(%rax), %rsi\\nmov 56(%rax), %rdi\\n\" \\\n"
        "    \"mov 64(%rax), %r8\\nmov 72(%rax), %r9\\nmov 80(%rax), %r10\\nmov 96(%rax), %r12\\nmov 104(%rax), %r13\\nmov 112(%rax), %r14\\nmov 120(%rax), %r15\\n\" \\\n"
        "    \"mov 4480(%rax), %r11\\nmov (%rax), %rax\\nstd\\n\" \\\n"
        "    \"pushq $0\\nmov %ss, (%rsp)\\npush %rsp\\naddq $8, (%rsp)\\npushfq\\npushq $0\\nmov %cs, (%rsp)\\ncall 2f\\nlea 16(%rsp), %rsp\\n\" \\\n"
        "    \"push %rax\\npushfq\\ncld\\nmov 16(%rsp), %rax\\npop 4496(%rax)\\npop 128(%rax)\\n\" \\\n"
        "    \"mov %rcx, 136(%rax)\\nmov %rdx, 144(%rax)\\nmov %rbx, 152(%rax)\\nmov %rsp, 160(%rax)\\nmov %rbp, 168(%rax)\\nmov %rsi, 176(%rax)\\nmov %rdi, 184(%rax)\\n\" \\\n"
        "    \"mov %r8, 192(%rax)\\nmov %r9, 200(%rax)\\nmov %r10, 208(%rax)\\nmov %r11, 216(%rax)\\nmov %r12, 224(%rax)\\nmov %r13, 232(%rax)\\nmov %r14, 240(%rax)\\nmov %r15, 248(%rax)\\n\" \\\n"
        "    STORE \"add $8, %rsp\\npop %r15\\npop %r14\\npop %r13\\npop %r12\\npop %rbp\\npop %rbx\\nret\\n2:\\n\" error \"jmp *%r11\\n\"\n"
        "void iprobe(State* s);\n"
        "void iprobe_error(State* s);\n"
        "__asm__(PROBE(\"iprobe\", \"\") PROBE(\"iprobe_error\", \"pushq $0x5a5a\\n\"));\n"
        "static const char* names[16] = { \"rax\", \"rcx\", \"rdx\", \"rbx\", \"rsp\", \"rbp\", \"rsi\", \"rdi\", \"r8\", \"r9\", \"r10\", \"r11\", \"r12\", \"r13\", \"r14\", \"r15\" };\n"
        "typedef struct Seen { uint64_t rip, cs, rsp, error, flags; int calls; } Seen;\n"
        "extern volatile Seen seen;\n"
        "void handler(void*);\n"
        "void handler_error(void*, unsigned long);\n"
        "void handler_calls(void*);\n"
        "void handler_aligned(void*);\n"
        "void handler_vla(void*, unsigned long);\n"
        "void handler_varargs(void*, ...);\n"
        "void handler_varargs_error(void*, unsigned long, ...);\n"
        "void handler_overflow(void*, ...);\n"
        "void handler_overflow_error(void*, unsigned long, ...);\n"
        "void handler_overflow_aligned(void*, ...);\n"
        "void handler_overflow_aligned_error(void*, unsigned long, ...);\n"
        "void handler_most(void*);\n"
        "void handler_all(void*);\n"
        "static int raise_one(const char* what, void* fn, int error, int expected)\n"
        "{\n"
        "    State s;\n"
        "    memset(&s, 0, sizeof(s));\n"
        "    for (uint32_t r = 0; r < 16; r += 1) { s.in[r] = 0x1111111111111111ull * (r + 1) ^ 0x0123456789abcdefull; }\n"
        "    for (uint32_t v = 0; v < 32; v += 1) { for (uint32_t k = 0; k < 64; k += 1) { s.vin[v][k] = (uint8_t)(v * 37 + k * 11 + 5); } }\n"
        "    for (uint32_t k = 0; k < 8; k += 1) { s.kin[k] = 0x0f1e2d3c4b5a6978ull * (k + 3); }\n"
        "    s.fn = fn;\n"
        "    memset((void*)&seen, 0, sizeof(seen));\n"
        "    if (error) { iprobe_error(&s); } else { iprobe(&s); }\n"
        "    int bad = s.out[4] != s.sp + 16 || (s.flags >> 10 & 1) != 1 || seen.calls != 1 || seen.rsp != s.sp || seen.cs == 0 || (seen.flags >> 10 & 1) != 0 ||\n"
        "              (error && seen.error != 0x5a5a) || seen.rip == 0;\n"
        "    if (bad) { printf(\"%s: frame or flags (rsp %llx/%llx, seen rsp %llx, calls %d, error %llx, flags %llx/%llx)\\n\", what, (unsigned long long)s.out[4], (unsigned long long)s.sp, (unsigned long long)seen.rsp, seen.calls, (unsigned long long)seen.error, (unsigned long long)s.flags, (unsigned long long)seen.flags); }\n"
        "    for (uint32_t r = 0; r < 16; r += 1)\n"
        "    {\n"
        "        const uint64_t given = r == 11 ? (uint64_t)fn : s.in[r];\n"
        "        if (r != 4 && s.out[r] != given) { printf(\"%s: %s changed\\n\", what, names[r]); bad = 1; }\n"
        "    }\n"
        "    for (uint32_t v = 0; v < 32; v += 1)\n"
        "    {\n"
        "        if ((VECTORS >> v & 1) && memcmp(s.vin[v], s.vout[v], WIDTH) != 0) { printf(\"%s: vector register %u changed\\n\", what, v); bad = 1; }\n"
        "    }\n"
        "    for (uint32_t k = 0; k < 8; k += 1)\n"
        "    {\n"
        "        if ((MASKS >> k & 1) && s.kout[k] != s.kin[k]) { printf(\"%s: k%u changed\\n\", what, k); bad = 1; }\n"
        "    }\n"
        "    if (expected >= 0 && (int)seen.rip != expected) { printf(\"%s: computed %d, not %d\\n\", what, (int)seen.rip, expected); bad = 1; }\n"
        "    return bad;\n"
        "}\n"
        "int main(void)\n"
        "{\n"
        "    int bad = 0;\n"
        "    bad |= raise_one(\"handler\", (void*)handler, 0, -1);\n"
        "    bad |= raise_one(\"handler_error\", (void*)handler_error, 1, -1);\n"
        "    bad |= raise_one(\"handler_calls\", (void*)handler_calls, 0, 5);\n"
        "    bad |= raise_one(\"handler_aligned\", (void*)handler_aligned, 0, 3);\n"
        "    bad |= raise_one(\"handler_vla\", (void*)handler_vla, 1, 0x5a);\n"
        "    bad |= raise_one(\"handler_varargs\", (void*)handler_varargs, 0, 7);\n"
        "    bad |= raise_one(\"handler_varargs_error\", (void*)handler_varargs_error, 1, 3);\n"
        "    bad |= raise_one(\"handler_overflow\", (void*)handler_overflow, 0, 127);\n"
        "    bad |= raise_one(\"handler_overflow_error\", (void*)handler_overflow_error, 1, 127);\n"
        "    bad |= raise_one(\"handler_overflow_aligned\", (void*)handler_overflow_aligned, 0, 127);\n"
        "    bad |= raise_one(\"handler_overflow_aligned_error\", (void*)handler_overflow_aligned_error, 1, 127);\n"
        "    bad |= raise_one(\"handler_most\", (void*)handler_most, 0, 5);\n"
        "    bad |= raise_one(\"handler_all\", (void*)handler_all, 0, 5);\n"
        "    printf(bad ? \"FAILED\\n\" : \"ok\\n\");\n"
        "    return bad;\n"
        "}\n";
    static const char handlers[] =
        "#include <stdint.h>\n"
        "typedef struct Frame { uint64_t rip, cs, flags, rsp, ss; } Frame;\n"
        "typedef struct Seen { uint64_t rip, cs, rsp, error, flags; int calls; } Seen;\n"
        "volatile Seen seen;\n"
        "int snprintf(char*, unsigned long, const char*, ...);\n"
        "static void record(Frame* f, unsigned long error) { seen.flags = __builtin_ia32_readeflags_u64(); seen.rip = f->rip; seen.cs = f->cs; seen.rsp = f->rsp; seen.error = error; seen.calls += 1; }\n"
        "__attribute__((interrupt)) void handler(Frame* f) { record(f, 0); }\n"
        "__attribute__((interrupt)) void handler_error(Frame* f, unsigned long e) { record(f, e); }\n"
        "__attribute__((interrupt)) void handler_calls(Frame* f) { record(f, 0); char buf[32]; snprintf(buf, sizeof buf, \"%.1f\", 2.5); double d = 2.0; seen.rip = (uint64_t)(d * (buf[0] - '0') + 1.0); }\n"
        // preserve_most and preserve_all beside interrupt (#2014's review): clang's interrupt takes x86_intrcc whatever the
        // convention, which keeps every register, r11 too, through the calls that clobber it.
        "__attribute__((interrupt, preserve_most)) void handler_most(Frame* f) { record(f, 0); char buf[32]; snprintf(buf, sizeof buf, \"%.1f\", 2.5); double d = 2.0; seen.rip = (uint64_t)(d * (buf[0] - '0') + 1.0); }\n"
        "__attribute__((interrupt, preserve_all)) void handler_all(Frame* f) { record(f, 0); char buf[32]; snprintf(buf, sizeof buf, \"%.1f\", 2.5); double d = 2.0; seen.rip = (uint64_t)(d * (buf[0] - '0') + 1.0); }\n"
        "__attribute__((interrupt)) void handler_aligned(Frame* f) { record(f, 0); _Alignas(64) char x[64]; __builtin_memset(x, 3, 64); seen.rip = (uint64_t)x[63]; }\n"
        "__attribute__((interrupt)) void handler_vla(Frame* f, unsigned long e) { record(f, e); char x[e & 0xff]; __builtin_memset(x, (int)(e & 0xff), sizeof x); seen.rip = (uint64_t)(unsigned char)x[(e & 0xff) - 1]; }\n"
        // A variadic handler's list starts at the interrupted code's rdi, rsi and xmm0 (#1447), as LLVM's x86_intrcc has it.
        "#define REGISTER(r) (0x1111111111111111ull * (r + 1) ^ 0x0123456789abcdefull)\n"
        "__attribute__((interrupt)) void handler_varargs(Frame* f, ...) { record(f, 0); __builtin_va_list ap; __builtin_va_start(ap, f); "
        "unsigned long a = __builtin_va_arg(ap, unsigned long); unsigned long b = __builtin_va_arg(ap, unsigned long); double d = __builtin_va_arg(ap, double); "
        "unsigned long bits; __builtin_memcpy(&bits, &d, 8); __builtin_va_end(ap); seen.rip = (a == REGISTER(7)) + 2 * (b == REGISTER(6)) + 4 * (bits == 0x52473c31261b1005ull); }\n"
        "__attribute__((interrupt)) void handler_varargs_error(Frame* f, unsigned long e, ...) { record(f, e); __builtin_va_list ap; __builtin_va_start(ap, e); "
        "unsigned long a = __builtin_va_arg(ap, unsigned long); double d = __builtin_va_arg(ap, double); unsigned long bits; __builtin_memcpy(&bits, &d, 8); "
        "__builtin_va_end(ap); seen.rip = (a == REGISTER(7)) + 2 * (bits == 0x52473c31261b1005ull); }\n"
        // Past the register save area (#1929's review): the six general registers' slots, rdi, rsi, rdx, rcx, r8 and r9, then
        // the overflow area, 40 bytes past where the routine was entered, as LLVM's x86_intrcc puts it: the probe's word
        // above the frame without an error code, the frame's ss with one. With a realigned frame too.
        "#define OVERFLOW(start, seventh) __builtin_va_list ap; __builtin_va_start(ap, start); unsigned long r[6]; "
        "for (int i = 0; i < 6; i += 1) { r[i] = __builtin_va_arg(ap, unsigned long); } unsigned long last = __builtin_va_arg(ap, unsigned long); __builtin_va_end(ap); "
        "seen.rip = (r[0] == REGISTER(7)) + 2 * (r[1] == REGISTER(6)) + 4 * (r[2] == REGISTER(2)) + 8 * (r[3] == REGISTER(1)) + 16 * (r[4] == REGISTER(8)) + "
        "32 * (r[5] == REGISTER(9)) + 64 * (last == (seventh));\n"
        "__attribute__((interrupt)) void handler_overflow(Frame* f, ...) { record(f, 0); OVERFLOW(f, 0x3c3c3c3cull) }\n"
        "__attribute__((interrupt)) void handler_overflow_error(Frame* f, unsigned long e, ...) { record(f, e); OVERFLOW(e, f->ss) }\n"
        "__attribute__((interrupt)) void handler_overflow_aligned(Frame* f, ...) { record(f, 0); _Alignas(64) char x[64]; __builtin_memset(x, 1, 64); "
        "OVERFLOW(f, 0x3c3c3c3cull + (unsigned long)x[63] - 1) }\n"
        "__attribute__((interrupt)) void handler_overflow_aligned_error(Frame* f, unsigned long e, ...) { record(f, e); _Alignas(64) char x[64]; "
        "__builtin_memset(x, 1, 64); OVERFLOW(e, f->ss + (unsigned long)x[63] - 1) }\n";
    char harness_path[512];
    char handler_path[512];
    char object[512];
    char linked[512];
    snprintf(harness_path, sizeof(harness_path), "%s/interrupt-harness.c", directory);
    snprintf(handler_path, sizeof(handler_path), "%s/interrupt-handlers.c", directory);
    snprintf(object, sizeof(object), "%s/interrupt.o", directory);
    snprintf(linked, sizeof(linked), "%s/interrupt", directory);
    const bool written = parse_test_write(harness_path, harness, sizeof(harness) - 1) && parse_test_write(handler_path, handlers, sizeof(handlers) - 1);
    check_test_expect(test, written, "interrupt handlers: fixtures written");
    static const char* const configurations[][4] = {
        { "-march=x86-64", NULL, NULL, NULL },
        { "-march=x86-64", "-fstack-clash-protection", "-fno-omit-frame-pointer", "-g" },
        { "-march=x86-64-v3", NULL, NULL, NULL },
        { "-march=x86-64-v4", NULL, NULL, NULL },
    };
    for (uint32_t c = 0; written && c < BUSTER_ARRAY_LENGTH(configurations); c += 1)
    {
        const bool runs = c < 2 || (c == 2 && __builtin_cpu_supports("avx2")) ||
                          (c == 3 && __builtin_cpu_supports("avx512f") && __builtin_cpu_supports("avx512bw") && __builtin_cpu_supports("avx512dq") &&
                           __builtin_cpu_supports("avx512vl"));
        for (uint32_t p = 0; runs && p < 2; p += 1)
        {
            char* text = NULL;
            char* arguments[] = { (char*)executable, "--verify", "-std=gnu17", "-w", (char*)configurations[c][0], "-c", handler_path, "-o", object, NULL, NULL, NULL, NULL, NULL };
            uint32_t at = 9;
            for (uint32_t k = 1; k < 4 && configurations[c][k] != NULL; k += 1)
            {
                arguments[at++] = (char*)configurations[c][k];
            }
            arguments[at] = p == 1 ? "--scalar" : NULL;
            const int status = check_test_driver_spawn(arguments, &text);
            char description[2048];
            snprintf(description, sizeof(description), "interrupt handlers: %s%s by the %s path compile (status %d: %s)", configurations[c][0],
                     configurations[c][1] != NULL ? " with probes, frame pointers and -g" : "", p == 1 ? "scalar" : "vector", status, text != NULL ? text : "");
            check_test_expect(test, status == 0, description);
            free(text);
            text = NULL;
            char* link[] = { (char*)clang, (char*)configurations[c][0], "-O0", "-w", harness_path, object, "-o", linked, NULL };
            const bool built = status == 0 && check_test_driver_spawn(link, &text) == 0;
            free(text);
            char ran[4096] = { 0 };
            const bool running = built && check_test_driver_capture(linked, ran, sizeof(ran));
            snprintf(description, sizeof(description), "interrupt handlers: %s%s by the %s path return to the interrupted code with every register: %s",
                     configurations[c][0], configurations[c][1] != NULL ? " with probes, frame pointers and -g" : "", p == 1 ? "scalar" : "vector",
                     running ? ran : "(nothing ran)");
            check_test_expect(test, running && strcmp(ran, "ok\n") == 0, description);
            unlink(object);
            unlink(linked);
        }
        // The control (#1929's review): clang's own objects of the handlers pass the same probe, so that the frame and the
        // overflow area the checks expect are LLVM's x86_intrcc's, end to end.
        if (runs)
        {
            char* reference[] = { (char*)clang, "-std=gnu17", "-w", "-O0", (char*)configurations[c][0], "-c", handler_path, "-o", object, NULL, NULL, NULL, NULL };
            uint32_t at = 9;
            for (uint32_t k = 1; k < 4 && configurations[c][k] != NULL; k += 1)
            {
                reference[at++] = (char*)configurations[c][k];
            }
            char* link[] = { (char*)clang, (char*)configurations[c][0], "-O0", "-w", harness_path, object, "-o", linked, NULL };
            char* run[] = { linked, NULL };
            CheckInterruptProbe probe = check_test_interrupt_probe(reference, link, run);
            const bool passed = check_test_interrupt_probe_passed(&probe);
            char description[2048];
            snprintf(description, sizeof(description), "interrupt handlers: %s%s by clang's objects pass the same probe (%s status %d)", configurations[c][0],
                     configurations[c][1] != NULL ? " with probes, frame pointers and -g" : "", probe.stage, probe.status);
            check_test_expect(test, passed, description);
            if (!passed)
            {
                check_test_interrupt_probe_report(stderr, &probe, check_driver_clang_version);
            }
            free(probe.text);
            unlink(object);
            unlink(linked);
        }
    }
    unlink(harness_path);
    unlink(handler_path);
}
