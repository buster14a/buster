// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Original argv-level regressions for #1120. Clang and ar only produce independent foreign inputs; all driver
// invocations and executions use a private directory. Included after c_driver_compatibility_test.c's process helpers.
#ifdef BUSTER_DRIVER_MIXED_STANDALONE
#define _GNU_SOURCE
#include "c_driver_compatibility_test.c"
#endif

static void cc_mixed_command(CCCompatibilityTest* test, const char* name, const char* const* arguments, const char* input, bool execute)
{
    CCCompatibilityRun run = cc_compat_run(test, test->compiler, input, arguments);
    cc_compat_expect(test, run.status == 0, name);
    if (run.status != 0)
    {
        fprintf(stderr, "  diagnostics: %s\n", run.errors != NULL ? run.errors : "(missing)");
    }
    if (run.status == 0 && execute)
    {
        const char* const none[] = { NULL };
        CCCompatibilityRun program = cc_compat_run(test, "./program", NULL, none);
        cc_compat_expect(test, program.status == 0, "mixed executable returns the independently expected value");
        if (program.status != 0)
        {
            fprintf(stderr, "  executable status %d: %s\n", program.status, program.errors != NULL ? program.errors : "(missing)");
        }
        cc_compat_release(&program);
    }
    cc_compat_release(&run);
}

static void cc_mixed_refusal(CCCompatibilityTest* test, const char* name, const char* const* arguments, const char* diagnostic)
{
    const bool prepared = cc_compat_write(test, "program", "previous executable\n") && cc_compat_write(test, "keep.d", "previous dependencies\n");
    CCCompatibilityRun run = cc_compat_run(test, test->compiler, NULL, arguments);
    char* executable = cc_compat_read(test, "program");
    char* dependency = cc_compat_read(test, "keep.d");
    const bool diagnosed = run.status != 0 && run.errors != NULL && strstr(run.errors, diagnostic) != NULL;
    const bool executable_kept = executable != NULL && strcmp(executable, "previous executable\n") == 0;
    const bool dependency_kept = dependency != NULL && strcmp(dependency, "previous dependencies\n") == 0;
    cc_compat_expect(test, prepared && diagnosed && executable_kept && dependency_kept, name);
    if (!prepared || !diagnosed || !executable_kept || !dependency_kept)
    {
        fprintf(stderr, "  prepared=%u diagnosed=%u executable-kept=%u dependency-kept=%u; status %d: %s\n",
                (unsigned)prepared, (unsigned)diagnosed, (unsigned)executable_kept, (unsigned)dependency_kept,
                run.status, run.errors != NULL ? run.errors : "(missing)");
    }
    free(executable);
    free(dependency);
    cc_compat_release(&run);
}

#include "c_driver_named_libraries_test.c"

// A needed library's foo@V1 must not pull an archive's unversioned foo (#2911). If another input already defines
// foo, or loads its member for another name, that definition must still be exported for the library's reference.
static void cc_mixed_versioned_archive(CCCompatibilityTest* test)
{
    const bool files = cc_compat_write(test, "archive-version-main.c",
        "extern int a_func(void);\n"
        "#if defined(DEFINE_FOO)\nint foo(void) { return 77; }\n"
        "#elif defined(REFERENCE_FOO)\nextern int foo(void);\n#endif\n"
        "#if defined(REFERENCE_MEMBER)\nextern int member_anchor(void);\n#endif\n"
        "int main(void) {\n"
        "#if defined(REFERENCE_FOO)\nif (foo() != 99) return 2;\n#endif\n"
        "#if defined(REFERENCE_MEMBER)\nif (member_anchor() != 1) return 3;\n#endif\n"
        "return a_func() != EXPECTED; }\n") &&
        cc_compat_write(test, "archive-version-a.c",
            "extern int foo(void);\n__asm__(\".symver foo,foo@V1\");\nint a_func(void) { return foo(); }\n") &&
        cc_compat_write(test, "archive-version-b.c",
            "int foo_v1(void) { return 11; }\n__asm__(\".symver foo_v1,foo@V1\");\n") &&
        cc_compat_write(test, "archive-version.map", "V1 { global: foo; local: *; };\n") &&
        cc_compat_write(test, "archive-version-member.c", "int foo(void) { return 99; }\nint member_anchor(void) { return 1; }\n") &&
        cc_compat_write(test, "archive-version-extra.c", "int archive_version_extra;\n");
    cc_compat_expect(test, files, "write versioned-library archive fixtures");
    bool built = files;
    const char* const commands[][16] = {
        { "-shared", "-fPIC", "archive-version-b.c", "-Wl,--version-script=archive-version.map", "-Wl,-soname,libversion_b2911.so", "-o", "libversion_b2911.so", NULL },
        { "-shared", "-fPIC", "archive-version-a.c", "-L.", "-lversion_b2911", "-Wl,-soname,libversion_a2911.so", "-Wl,-rpath,$ORIGIN", "-o", "libversion_a2911.so", NULL },
        { "-c", "archive-version-member.c", "-o", "archive-version-member.o", NULL },
        { "-c", "archive-version-extra.c", "-o", "archive-version-extra.o", NULL },
    };
    for (uint32_t i = 0; built && i < sizeof(commands) / sizeof(commands[0]); i += 1)
    {
        CCCompatibilityRun run = cc_compat_run(test, test->clang, NULL, commands[i]);
        built = run.status == 0;
        if (!built)
        {
            fprintf(stderr, "  versioned archive fixture %u: %s\n", i, run.errors != NULL ? run.errors : "(missing diagnostics)");
        }
        cc_compat_release(&run);
    }
    if (built)
    {
        const char* const arguments[] = { "rcs", "libversion_member2911.a", "archive-version-member.o", NULL };
        CCCompatibilityRun archive = cc_compat_run(test, "ar", NULL, arguments);
        built = archive.status == 0;
        cc_compat_release(&archive);
    }
    cc_compat_expect(test, built, "build a versioned library reference and an unversioned archive definition");
    static const struct
    {
        const char* name;
        const char* option;
        const char* expected;
        bool exported;
    } cases[] = {
        { "versioned library reference leaves the bare archive member unloaded", NULL, "-DEXPECTED=11", false },
        { "own definition remains exported for a versioned library reference", "-DDEFINE_FOO", "-DEXPECTED=77", true },
        { "regular reference still extracts beside a versioned library reference", "-DREFERENCE_FOO", "-DEXPECTED=99", true },
        { "a member loaded for another name exports its versioned-library target", "-DREFERENCE_MEMBER", "-DEXPECTED=99", true },
    };
    for (uint32_t c = 0; built && c < sizeof(cases) / sizeof(cases[0]); c += 1)
    {
        for (uint32_t scalar = 0; scalar < 2; scalar += 1)
        {
            for (uint32_t lanes = 0; lanes < 2; lanes += 1)
            {
                const char* arguments[24];
                uint32_t count = 0;
                arguments[count++] = "archive-version-main.c";
                arguments[count++] = "archive-version-extra.o";
                arguments[count++] = cases[c].expected;
                if (cases[c].option != NULL)
                {
                    arguments[count++] = cases[c].option;
                }
                arguments[count++] = "-L.";
                arguments[count++] = "-lversion_a2911";
                arguments[count++] = "libversion_member2911.a";
                arguments[count++] = "-lversion_b2911";
                arguments[count++] = "-Wl,-rpath,$ORIGIN";
                arguments[count++] = "-o";
                arguments[count++] = "program";
                arguments[count++] = "--lanes";
                arguments[count++] = lanes == 0 ? "1" : "3";
                if (scalar != 0)
                {
                }
                arguments[count] = NULL;
                cc_mixed_command(test, cases[c].name, arguments, NULL, true);
                const char* const symbols[] = { "-D", "--defined-only", "--format=posix", "program", NULL };
                CCCompatibilityRun names = cc_compat_run(test, "nm", NULL, symbols);
                const bool exported = names.output != NULL && (strncmp(names.output, "foo ", 4) == 0 || strstr(names.output, "\nfoo ") != NULL);
                cc_compat_expect(test, names.status == 0 && exported == cases[c].exported,
                                 "only a loaded definition is exported for the library's versioned reference");
                cc_compat_release(&names);
            }
        }
    }
}

static void cc_mixed_unsupported_sources(CCCompatibilityTest* test)
{
    static const char* const suffixes[] = {
        ".cpp",
        ".cc",
        ".cxx",
        ".C",
        ".m",
        ".mm",
        ".cu",
        ".hip",
        ".sycl",
        ".ii",
        ".iih",
        ".bc",
        ".ll",
        ".ads",
        ".asm",
        ".hpp",
        ".so.cpp",
        ".so.ll",
        ".C++",
        ".CC",
        ".CPP",
        ".CXX",
        ".F",
        ".F03",
        ".F08",
        ".F90",
        ".F95",
        ".FOR",
        ".FPP",
        ".ast",
        ".c++m",
        ".ccm",
        ".cl",
        ".cli",
        ".clcpp",
        ".clii",
        ".cp",
        ".cppm",
        ".cui",
        ".cxxm",
        ".f",
        ".f03",
        ".f08",
        ".f90",
        ".f95",
        ".for",
        ".fpp",
        ".gch",
        ".hipi",
        ".hlsl",
        ".iim",
        ".mi",
        ".pch",
        ".pcm",
    };
    for (uint32_t i = 0; i < sizeof(suffixes) / sizeof(suffixes[0]); i += 1)
    {
        char path[64];
        char diagnostic[128];
        snprintf(path, sizeof(path), "unsupported%s", suffixes[i]);
        snprintf(diagnostic, sizeof(diagnostic), "unsupported input language for '%s'", path);
        cc_compat_expect(test, cc_compat_write(test, path, "int value;\n"), "write unsupported-language source");
        const char* const syntax[] = { "-fsyntax-only", path, "-o", "program", NULL };
        const char* const object[] = { "-c", path, "-o", "program", NULL };
        const char* const link[] = { path, "-o", "program", NULL };
        cc_mixed_refusal(test, "syntax checking refuses unsupported source suffixes", syntax, diagnostic);
        cc_mixed_refusal(test, "object emission refuses unsupported source suffixes", object, diagnostic);
        cc_mixed_refusal(test, "linking refuses unsupported source suffixes before opening outputs", link, diagnostic);
        const char* const explicit_c[] = { "-x", "c", "-fsyntax-only", path, NULL };
        cc_mixed_command(test, "explicit C language overrides an unsupported source suffix", explicit_c, NULL, false);
    }
    const char* const reset[] = { "-xc", "helper.c", "-xnone", "unsupported.cpp", "-fsyntax-only", "-o", "program", NULL };
    const char* const after[] = { "unsupported.cpp", "-xc", "helper.c", "-fsyntax-only", "-o", "program", NULL };
    const char* const end_options[] = { "-fsyntax-only", "-o", "program", "--", "unsupported.cpp", NULL };
    cc_mixed_refusal(test, "-x none restores unsupported-source classification", reset, "unsupported input language for 'unsupported.cpp'");
    cc_mixed_refusal(test, "a later -x cannot change an earlier unsupported source", after, "unsupported input language for 'unsupported.cpp'");
    cc_mixed_refusal(test, "unsupported suffixes are refused after --", end_options, "unsupported input language for 'unsupported.cpp'");
}

// -Wl,--version through the C driver (#5033): the linker identification probes' line, exit 0, no link.
static void cc_mixed_version_probe(CCCompatibilityTest* test)
{
    static const char* const probes[] = { "-Wl,--version", "-Wl,-v" };
    for (uint32_t i = 0; i < sizeof(probes) / sizeof(probes[0]); i += 1)
    {
        const char* const arguments[] = { "main.c", probes[i], "-o", "program", NULL };
        CCCompatibilityRun run = cc_compat_run(test, test->compiler, NULL, arguments);
        cc_compat_expect(test, run.status == 0 && run.output != NULL && strstr(run.output, "GNU ld-compatible") != NULL,
                         "driver -Wl,--version prints GNU ld-compatible and exits 0");
        if (run.status != 0 || run.output == NULL || strstr(run.output, "GNU ld-compatible") == NULL)
        {
            fprintf(stderr, "  probe %s: status %d, output %s\n", probes[i], run.status, run.output != NULL ? run.output : "(missing)");
        }
        cc_compat_release(&run);
    }
}

// Everyday link options through the C driver (#5039): each links with GNU ld's effect through the foreign link,
// and an unknown -Wl option stays an error, as #1123 made it.
static void cc_mixed_link_options(CCCompatibilityTest* test)
{
    const bool files = cc_compat_write(test, "options.map", "{ global: answer; local: *; };\n") &&
                       cc_compat_write(test, "options.list", "{ answer; };\n") &&
                       cc_compat_write(test, "marker.c", "int marker(void) { return 3; }\n") &&
                       cc_compat_write(test, "nostd.s",
                                       ".text\n.globl _start\n_start:\nmov $60,%eax\nxor %edi,%edi\nsyscall\n.section .note.GNU-stack,\"\",@progbits\n");
    cc_compat_expect(test, files, "write link-option fixtures");
    bool built = files;
    if (built)
    {
        const char* const compile_marker[] = { "-c", "marker.c", "-o", "marker.o", NULL };
        CCCompatibilityRun compile = cc_compat_run(test, test->clang, NULL, compile_marker);
        built = compile.status == 0;
        cc_compat_release(&compile);
    }
    if (built)
    {
        const char* const archive_marker[] = { "rcs", "libmarker.a", "marker.o", NULL };
        CCCompatibilityRun archive = cc_compat_run(test, "ar", NULL, archive_marker);
        built = archive.status == 0;
        cc_compat_release(&archive);
    }
    cc_compat_expect(test, built, "build the marker archive for link options");
    static const char* const link_cases[][12] = {
        { "main.c", "helper.o", "-Wl,--gc-sections", "-o", "program", NULL },
        { "main.c", "helper.o", "-Wl,--export-dynamic", "-o", "program", NULL },
        { "main.c", "helper.o", "-rdynamic", "-o", "program", NULL },
        { "main.c", "helper.o", "-s", "-o", "program", NULL },
        { "main.c", "helper.o", "-Wl,-s", "-o", "program", NULL },
        { "main.c", "helper.o", "-Wl,-S", "-o", "program", NULL },
        { "main.c", "helper.o", "-Wl,--no-undefined", "-o", "program", NULL },
        { "main.c", "helper.o", "-u", "answer", "-o", "program", NULL },
        { "main.c", "helper.o", "-uanswer", "-o", "program", NULL },
        { "main.c", "helper.o", "-Wl,-u,answer", "-o", "program", NULL },
        { "main.c", "helper.o", "-Wl,--start-group", "libanswer.a", "-Wl,--end-group", "-o", "program", NULL },
        { "main.c", "helper.o", "-Wl,--push-state,--as-needed", "-Wl,--pop-state", "-o", "program", NULL },
        { "nostd.s", "-nostdlib", "-o", "program", NULL },
        { "nostd.s", "-nostartfiles", "-nostdlib", "-o", "program", NULL },
    };
    for (uint32_t i = 0; built && i < sizeof(link_cases) / sizeof(link_cases[0]); i += 1)
    {
        char name[80];
        snprintf(name, sizeof(name), "driver link option case %u", i + 1);
        cc_mixed_command(test, name, link_cases[i], NULL, true);
    }
    if (built)
    {
        // -s leaves no symbol table; -S leaves it but no DWARF (nm still reads the symbols).
        const char* const stripped[] = { "main.c", "helper.o", "-s", "-o", "program", NULL };
        cc_mixed_command(test, "driver -s links and runs", stripped, NULL, true);
        const char* const nm_program[] = { "program", NULL };
        CCCompatibilityRun names = cc_compat_run(test, "nm", NULL, nm_program);
        cc_compat_expect(test, names.status == 0 && (names.output == NULL || strstr(names.output, " main") == NULL),
                         "driver -s leaves no symbol table");
        cc_compat_release(&names);
        const char* const debug_stripped[] = { "main.c", "helper.o", "-Wl,-S", "-o", "program", NULL };
        cc_mixed_command(test, "driver -Wl,-S links and runs", debug_stripped, NULL, true);
        names = cc_compat_run(test, "nm", NULL, nm_program);
        cc_compat_expect(test, names.status == 0 && names.output != NULL && strstr(names.output, " main") != NULL,
                         "driver -Wl,-S keeps the symbol table");
        cc_compat_release(&names);
        // -rdynamic exports main in .dynsym.
        const char* const dynamic_build[] = { "main.c", "helper.o", "-rdynamic", "-o", "program", NULL };
        cc_mixed_command(test, "driver -rdynamic links and runs", dynamic_build, NULL, true);
        const char* const nm_dynamic[] = { "-D", "--defined-only", "program", NULL };
        names = cc_compat_run(test, "nm", NULL, nm_dynamic);
        cc_compat_expect(test, names.status == 0 && names.output != NULL && strstr(names.output, " main") != NULL,
                         "driver -rdynamic exports main dynamically");
        cc_compat_release(&names);
        // -u pulls the otherwise unreferenced archive member; without it the member stays out.
        const char* const undefined_build[] = { "main.c", "helper.o", "-u", "marker", "-L.", "-lmarker", "-o", "program", NULL };
        cc_mixed_command(test, "driver -u links and runs", undefined_build, NULL, true);
        const char* const nm_defined[] = { "--defined-only", "program", NULL };
        names = cc_compat_run(test, "nm", NULL, nm_defined);
        cc_compat_expect(test, names.status == 0 && names.output != NULL && strstr(names.output, " marker") != NULL,
                         "driver -u pulls the archive member");
        cc_compat_release(&names);
        const char* const plain_build[] = { "main.c", "helper.o", "-L.", "-lmarker", "-o", "program", NULL };
        cc_mixed_command(test, "driver plain archive link runs", plain_build, NULL, true);
        names = cc_compat_run(test, "nm", NULL, nm_defined);
        cc_compat_expect(test, names.status == 0 && names.output != NULL && strstr(names.output, " marker") == NULL,
                         "an unreferenced archive member stays out without -u");
        cc_compat_release(&names);
        // --whole-archive pulls the member unconditionally.
        const char* const whole_build[] = { "main.c", "helper.o", "-Wl,--whole-archive", "-L.", "-lmarker", "-Wl,--no-whole-archive", "-o", "program", NULL };
        cc_mixed_command(test, "driver --whole-archive links and runs", whole_build, NULL, true);
        names = cc_compat_run(test, "nm", NULL, nm_defined);
        cc_compat_expect(test, names.status == 0 && names.output != NULL && strstr(names.output, " marker") != NULL,
                         "driver --whole-archive pulls the archive member");
        cc_compat_release(&names);
        // --version-script hides marker in a shared library; --dynamic-list exports answer from the program.
        const char* const shared_build[] = { "-shared", "-fPIC", "helper.c", "marker.c", "-Wl,--version-script=options.map", "-o", "liboptions.so", NULL };
        cc_mixed_command(test, "driver --version-script shared link", shared_build, NULL, false);
        const char* const nm_library[] = { "-D", "--defined-only", "liboptions.so", NULL };
        names = cc_compat_run(test, "nm", NULL, nm_library);
        cc_compat_expect(test, names.status == 0 && names.output != NULL && strstr(names.output, " answer") != NULL && strstr(names.output, " marker") == NULL,
                         "driver --version-script exports its global and hides the rest");
        cc_compat_release(&names);
        const char* const list_build[] = { "main.c", "helper.o", "-Wl,--dynamic-list=options.list", "-o", "program", NULL };
        cc_mixed_command(test, "driver --dynamic-list links and runs", list_build, NULL, true);
        names = cc_compat_run(test, "nm", NULL, nm_dynamic);
        cc_compat_expect(test, names.status == 0 && names.output != NULL && strstr(names.output, " answer") != NULL,
                         "driver --dynamic-list exports its name");
        cc_compat_release(&names);
    }
    const char* const unknown[] = { "main.c", "helper.o", "-Wl,--bogus-option", "-o", "program", NULL };
    cc_mixed_refusal(test, "an unknown -Wl option is refused by name", unknown, "unsupported linker option '--bogus-option'");
    const char* const stray_pop[] = { "main.c", "helper.o", "-Wl,--pop-state", "-o", "program", NULL };
    cc_mixed_refusal(test, "a --pop-state with no --push-state is refused by name", stray_pop, "unsupported linker option '--pop-state'");
    const char* const missing_map[] = { "main.c", "helper.o", "-Wl,--version-script=missing-options.map", "-o", "program", NULL };
    cc_mixed_refusal(test, "an unreadable version script is refused by path", missing_map, "cannot read version script 'missing-options.map'");
}

// A copy relocation of read-only data lands in RELRO (#5040): reading it and writing the writable copy
// works, writing the read-only copy faults under the loader's RELRO protection.
static void cc_mixed_copy_relro(CCCompatibilityTest* test)
{
    const bool files = cc_compat_write(test, "copyro_lib.c", "const int driver_ro_copy = 77;\nint driver_rw_copy = 3;\n") &&
                       cc_compat_write(test, "copyro_main.c",
                                       "extern const int driver_ro_copy;\nextern int driver_rw_copy;\n"
                                       "int main(void) { if (driver_ro_copy != 77 || driver_rw_copy != 3) return 1; driver_rw_copy = 9; return driver_rw_copy != 9; }\n") &&
                       cc_compat_write(test, "copyro_write.c",
                                       "extern const int driver_ro_copy;\nint main(void) { *(volatile int*)&driver_ro_copy = 5; return 0; }\n");
    cc_compat_expect(test, files, "write copy-relro fixtures");
    if (!files)
    {
        return;
    }
    const char* const build_library[] = { "-shared", "-fPIC", "copyro_lib.c", "-o", "libcopyro.so", NULL };
    CCCompatibilityRun library = cc_compat_run(test, test->clang, NULL, build_library);
    cc_compat_expect(test, library.status == 0, "build the copy-relro library with clang");
    cc_compat_release(&library);
    char rpath[1024];
    snprintf(rpath, sizeof(rpath), "-Wl,-rpath,%s", test->directory);
    const char* const read_write[] = { "copyro_main.c", "-no-pie", "-L.", "-lcopyro", rpath, "-o", "program", NULL };
    cc_mixed_command(test, "read the read-only copy and write the writable one", read_write, NULL, true);
    const char* const write_ro[] = { "copyro_write.c", "-no-pie", "-L.", "-lcopyro", rpath, "-o", "program", NULL };
    cc_mixed_command(test, "link the read-only copy write", write_ro, NULL, false);
    CCCompatibilityRun run = cc_compat_run(test, "./program", NULL, (const char* const[]){ NULL });
    cc_compat_expect(test, run.status == -1, "writing the read-only copy faults under RELRO");
    cc_compat_release(&run);
}

static int driver_mixed_tests(const char* compiler, const char* clang)
{
    CCCompatibilityTest test = { .clang = clang != NULL ? clang : "clang" };
    snprintf(test.directory, sizeof(test.directory), "/tmp/buster-mixed-XXXXXX");
    const bool ready = realpath(compiler != NULL ? compiler : "/proc/self/exe", test.compiler) != NULL && mkdtemp(test.directory) != NULL;
    cc_compat_expect(&test, ready, "prepare mixed-input fixtures");
    if (ready)
    {
        const char* main_source = "extern int answer(void); int from_c(void) { return 2; } int main(void) { return answer() != 42; }\n";
        const char* helper_source = "int answer(void) { return 42; }\n";
        const char* assembly = ".text\n.globl answer\n.type answer,@function\nanswer:\nsub $8,%rsp\ncall from_c\nadd $8,%rsp\nadd $40,%eax\nret\n.size answer,.-answer\n.section .note.GNU-stack,\"\",@progbits\n";
        const char* preprocessing = "#ifndef __ASSEMBLER__\n#error assembly mode required\n#endif\n#include \"number.h\"\n.text\n.globl answer\n.type answer,@function\nanswer:\nmov $VALUE,%eax # ignored a\\u2603b\nret\n.size answer,.-answer\n.section .note.GNU-stack,\"\",@progbits\n";
        bool files = cc_compat_write(&test, "main.c", main_source) && cc_compat_write(&test, "helper.c", helper_source) &&
                     cc_compat_write(&test, "answer.s", assembly) && cc_compat_write(&test, "answer.S", preprocessing) &&
                     cc_compat_write(&test, "number.h", "#define VALUE (BASE + 2)\n") &&
                     cc_compat_write(&test, "source.s", main_source) && cc_compat_write(&test, "raw.txt", assembly) &&
                     cc_compat_write(&test, "preprocessed.txt", preprocessing) &&
                     cc_compat_write(&test, "unused.c", "extern int unavailable(void); int unused(void) { return unavailable(); }\n") &&
                     cc_compat_write(&test, "bad.s", ".text\nthis_is_not_an_instruction\n") &&
                     cc_compat_write(&test, "fatal.S", "#error FIRST_ASSEMBLY_ERROR\n") &&
                     cc_compat_write(&test, "later.c", "#error LATER_C_ERROR\n") &&
                     cc_compat_write(&test, "broken.o", "not an ELF object or valid linker script\n") &&
                     cc_compat_write(&test, "extra.S", "#ifndef __ASSEMBLER__\n#error wrong mode\n#endif\n.data\n.globl extra\nextra: .long BASE\n");
        cc_compat_expect(&test, files, "write mixed-input fixtures");
        const char* const clang_object[] = { "-c", "helper.c", "-o", "clang.o", NULL };
        const char* const clang_unused[] = { "-c", "unused.c", "-o", "unused.o", NULL };
        const char* const clang_shared[] = { "-shared", "-fPIC", "helper.c", "-Wl,-soname,libanswer.so", "-o", "libanswer.so", NULL };
        const char* const clang_versioned[] = { "-shared", "-fPIC", "helper.c", "-Wl,-soname,libanswer.so", "-o", "libanswer.so.1", NULL };
        const char* const* oracle_commands[] = { clang_object, clang_unused, clang_shared, clang_versioned };
        for (uint32_t i = 0; i < sizeof(oracle_commands) / sizeof(oracle_commands[0]); i += 1)
        {
            CCCompatibilityRun oracle = cc_compat_run(&test, test.clang, NULL, oracle_commands[i]);
            cc_compat_expect(&test, oracle.status == 0, "Clang produces an independent foreign fixture");
            cc_compat_release(&oracle);
        }
        const char* const archive_arguments[] = { "rcs", "libanswer.a", "clang.o", "unused.o", NULL };
        CCCompatibilityRun archive = cc_compat_run(&test, "ar", NULL, archive_arguments);
        cc_compat_expect(&test, archive.status == 0, "archive includes an unneeded member with an unresolved reference");
        cc_compat_release(&archive);
        const char* const lib_arguments[] = { "rcs", "libanswer.lib", "clang.o", NULL };
        CCCompatibilityRun lib = cc_compat_run(&test, "ar", NULL, lib_arguments);
        cc_compat_expect(&test, lib.status == 0, "archive with a .lib suffix is created");
        cc_compat_release(&lib);
        const char* const compile_main[] = { "-c", "main.c", "-o", "main.o", NULL };
        const char* const compile_helper[] = { "-c", "helper.c", "-o", "helper.o", NULL };
        const char* const compile_unknown[] = { "-c", "helper.c", "-o", "helper.blob", NULL };
        const char* const compile_mpp[] = { "-c", "helper.c", "-o", "helper.mpp", NULL };
        const char* const compile_obj[] = { "-c", "helper.c", "-o", "helper.obj", NULL };
        const char* const compile_dash_name[] = { "-c", "helper.c", "-o", "-E", NULL };
        cc_mixed_command(&test, "Buster main object", compile_main, NULL, false);
        cc_mixed_command(&test, "Buster helper object", compile_helper, NULL, false);
        cc_mixed_command(&test, "Buster object with an unknown suffix", compile_unknown, NULL, false);
        cc_mixed_command(&test, "Buster object with an unrecognized source-like suffix", compile_mpp, NULL, false);
        cc_mixed_command(&test, "Buster object with an .obj suffix", compile_obj, NULL, false);
        cc_mixed_command(&test, "Buster object named like an option", compile_dash_name, NULL, false);
        const char* const cases[][20] = {
            { "main.c", "helper.o", "-o", "program" },
            { "main.o", "helper.o", "-o", "program" },
            { "main.c", "clang.o", "-o", "program" },
            { "main.c", "libanswer.a", "-o", "program" },
            { "main.c", "libanswer.lib", "-o", "program" },
            { "libanswer.a", "main.c", "-o", "program" },
            { "main.c", "answer.s", "-o", "program" },
            { "main.c", "answer.S", "-DBASE=40", "-o", "program" },
            { "main.c", "answer.S", "extra.S", "-DBASE=40", "--lanes", "4", "-o", "program" },
            { "main.c", "answer.s", "--lanes", "1", "-o", "program" },
            { "main.c", "answer.s", "--lanes", "4", "--worker-budget", "1", "-o", "program" },
            { "main.c", "answer.s", "--lanes", "4", "--worker-budget", "2", "-o", "program" },
            { "main.c", "answer.s", "-g", "-o", "program" },
            { "-x", "c", "source.s", "-x", "none", "helper.o", "-o", "program" },
            { "main.c", "-x", "assembler", "raw.txt", "-o", "program" },
            { "main.c", "-xassembler-with-cpp", "preprocessed.txt", "-DBASE=40", "-o", "program" },
            { "-x", "assembler", "raw.txt", "-xnone", "main.c", "-o", "program" },
            { "main.c", "helper.blob", "-o", "program" },
            { "main.c", "helper.mpp", "-o", "program" },
            { "main.c", "helper.obj", "-o", "program" },
            { "-o", "program", "--", "main.o", "-E" },
            { "main.c", "./libanswer.so", "-Wl,-rpath,$ORIGIN", "-o", "program" },
            { "main.c", "./libanswer.so.1", "-Wl,-rpath,$ORIGIN", "-o", "program" },
            { "main.o", "-L.", "-l:libanswer.a", "-o", "program" },
            { "-static", "main.c", "helper.o", "-o", "program" },
            { "-static-pie", "main.c", "helper.o", "-o", "program" },
            { "main.c", "helper.c", "-o", "program" },
        };
        for (uint32_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i += 1)
        {
            char name[80];
            snprintf(name, sizeof(name), "mixed-input case %u (%s)", i + 1, cases[i][0]);
            cc_mixed_command(&test, name, cases[i], NULL, true);
        }
        const char* const stdin_c[] = { "-x", "c", "-", "-x", "none", "helper.o", "-o", "program", NULL };
        const char* const stdin_asm[] = { "main.c", "-x", "assembler", "-", "-o", "program", NULL };
        cc_mixed_command(&test, "positional C stdin and object", stdin_c, "main.c", true);
        cc_mixed_command(&test, "assembly stdin", stdin_asm, "answer.s", true);
        const char* const assembly_object[] = { "-x", "assembler", "-c", "raw.txt", "-o", "answer.o", NULL };
        const char* const mixed_objects[] = { "-c", "main.c", "answer.s", "--lanes", "4", NULL };
        const char* const link_objects[] = { "main.o", "answer.o", "-o", "program", NULL };
        cc_mixed_command(&test, "explicit assembler compile-only", assembly_object, NULL, false);
        cc_mixed_command(&test, "compile C and assembly separately in one command", mixed_objects, NULL, false);
        cc_mixed_command(&test, "link mixed -c output", link_objects, NULL, true);
        const char* const unused_input[] = { "-c", "main.c", "helper.o", "-o", "main.o", NULL };
        cc_mixed_command(&test, "one source and unused linker input permit -c -o", unused_input, NULL, false);
        const char* const dependency_arguments[] = { "main.c", "answer.S", "-DBASE=40", "-MMD", "-MF", "mixed.d", "-o", "program", NULL };
        cc_mixed_command(&test, "preprocessed assembly dependency publication follows argv order", dependency_arguments, NULL, true);
        char* dependencies = cc_compat_read(&test, "mixed.d");
        cc_compat_expect(&test, dependencies != NULL && strstr(dependencies, "answer.S") != NULL && strstr(dependencies, "number.h") != NULL,
                         "assembly header appears in dependency output");
        free(dependencies);
        const char* const duplicate[] = { "main.c", "helper.o", "clang.o", "-MMD", "-MF", "keep.d", "-o", "program", NULL };
        const char* const missing[] = { "main.o", "-o", "program", NULL };
        const char* const malformed[] = { "main.c", "broken.o", "-o", "program", NULL };
        const char* const bad_assembly[] = { "main.c", "bad.s", "-MMD", "-MF", "keep.d", "-o", "program", NULL };
        const char* const bad_language[] = { "-x", "c++", "main.c", "-o", "program", NULL };
        const char* const language_reset[] = { "-x", "c", "-x", "none", "-", "-o", "program", NULL };
        const char* const missing_link_value[] = { "-Wl,-e", "main.c", "helper.o", "-o", "program", NULL };
        const char* const multiple_output[] = { "-c", "main.c", "answer.s", "-o", "program", NULL };
        cc_mixed_refusal(&test, "duplicate definition preserves outputs", duplicate, "answer");
        cc_mixed_refusal(&test, "object-only unresolved reference preserves output", missing, "answer");
        cc_mixed_refusal(&test, "malformed object uses linker diagnostic", malformed, "link-foreign:");
        cc_mixed_refusal(&test, "assembly error preserves outputs", bad_assembly, "bad.s:");
        cc_mixed_refusal(&test, "unsupported language is explicit", bad_language, "input language");
        cc_mixed_refusal(&test, "-x none cancels stdin language", language_reset, "requires -x");
        cc_mixed_refusal(&test, "linker option cannot consume a source operand", missing_link_value, "missing");
        cc_mixed_refusal(&test, "mixed multiple -c -o rejected", multiple_output, "multiple output");
        cc_mixed_named_libraries(&test);
        cc_mixed_versioned_archive(&test);
        cc_mixed_unsupported_sources(&test);
        cc_mixed_version_probe(&test);
}

        cc_mixed_link_options(&test);
        cc_mixed_copy_relro(&test);
        const char* const fatal_order[] = { "-c", "-Wfatal-errors", "fatal.S", "later.c", NULL };
        CCCompatibilityRun fatal = cc_compat_run(&test, test.compiler, NULL, fatal_order);
        cc_compat_expect(&test, fatal.status != 0 && fatal.errors != NULL && strstr(fatal.errors, "FIRST_ASSEMBLY_ERROR") != NULL &&
                                strstr(fatal.errors, "LATER_C_ERROR") != NULL,
                         "fatal assembly preprocessing stops its own unit only, later units diagnosed (#4744)");
        cc_compat_release(&fatal);
        cc_compat_cleanup(&test);
    }
    printf("mixed driver: %u checks, %u failures\n", test.checks, test.failures);
    return test.failures != 0;
}

#ifdef BUSTER_DRIVER_MIXED_STANDALONE
int main(int argc, char** argv)
{
    return argc >= 2 && argc <= 3 ? driver_mixed_tests(argv[1], argc == 3 ? argv[2] : "clang") : 2;
}
#endif
