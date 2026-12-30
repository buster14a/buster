// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Names with versions in the objects (.symver, #6408): what a reference to a name, or to a version of it, binds to and which
// member of an archive it loads, which versions a library exports under a script, and data copied from a library that has
// two versions of it. A part of tests/linker/driver.c, which includes this file.
//
// What each case expects is what GNU ld 2.42 does. lld 23 agrees, but refuses a reference to the default version's name@VERSION
// where only name@@VERSION is defined. mold 3.0 does too, and imports a name's version that nothing defines as the bare name.

#include <tests/linker/driver_versions.h>
#include <buster/base.h>
#include <buster/string.h>
#include <buster/arena.h>
#include <tests/linker/driver.h>
#include <tests/linker/resolve.h>
#include <tests/linker/write.h>
#include <tests/process.h>
#include <elf.h>
#include <stdio.h>
#include <string.h>

// The programs and libraries have no libc: the reference's object has use(), and another starts with it, whose result is the
// status.
static const char foreign_versions_start_text[] =
    ".text\n.globl _start\n.type _start,@function\n_start:\nxor %ebp, %ebp\ncall use@PLT\nmov %eax, %edi\nmov $60, %eax\nsyscall\n.section .note.GNU-stack,\"\",@progbits\n";

// Each definition of f by a letter, which returns its own number.
static const struct
{
    char letter;
    const char* text;
} foreign_versions_definitions[] = {
    { '1', "int old(void) { return 11; }\n__asm__(\".symver old,f@V1\");\n" },
    { '2', "int new(void) { return 12; }\n__asm__(\".symver new,f@@V2\");\n" },
    { 'w', "__attribute__((weak)) int new(void) { return 13; }\n__asm__(\".symver new,f@@V2\");\n" },
    { 'p', "int f(void) { return 14; }\n" },
    // The plain f stays in the object beside its hidden version.
    { 't', "int f(void) { return 15; }\n__asm__(\".symver f,f@V1\");\n" },
    // One version, hidden and as the default.
    { 'd', "int new(void) { return 16; }\n__asm__(\".symver new,f@@V1\");\n" },
    { 'v', "__attribute__((weak)) int new(void) { return 17; }\n__asm__(\".symver new,f@@V1\");\n" },
    { 'o', "__attribute__((weak)) int old(void) { return 18; }\n__asm__(\".symver old,f@V1\");\n" },
};

typedef struct ForeignVersionsFiles ForeignVersionsFiles;
struct ForeignVersionsFiles
{
    ForeignTestPath objects[BUSTER_ARRAY_LENGTH(foreign_versions_definitions)];
    // One of each object, and one of the first two.
    ForeignTestPath archives[BUSTER_ARRAY_LENGTH(foreign_versions_definitions)];
    ForeignTestPath both;
    ForeignTestPath start;
    ForeignTestPath script;
};

static bool foreign_versions_make(ForeignTestTally* tally, const char* directory, ForeignVersionsFiles* files, Arena* arena)
{
    static const char* const flags[] = { "-O1", "-fPIC" };
    ForeignTestPath source;
    bool ready = true;
    for (uint32_t d = 0; d < BUSTER_ARRAY_LENGTH(foreign_versions_definitions); d += 1)
    {
        snprintf(source, sizeof(source), "%s/fversions_%u.c", directory, d);
        snprintf(files->objects[d], sizeof(files->objects[d]), "%s/fversions_%u.o", directory, d);
        snprintf(files->archives[d], sizeof(files->archives[d]), "%s/libfversions_%u.a", directory, d);
        ready = foreign_driver_test_compile_c(tally, "compile a definition at a version", source, files->objects[d], foreign_versions_definitions[d].text, flags, BUSTER_ARRAY_LENGTH(flags)) &&
                foreign_test_write_archive(files->archives[d], (char*[]){ files->objects[d] }, 1, false, arena) && ready;
    }
    snprintf(files->both, sizeof(files->both), "%s/libfversions_both.a", directory);
    ready = ready && foreign_test_write_archive(files->both, (char*[]){ files->objects[0], files->objects[1] }, 2, false, arena);
    snprintf(source, sizeof(source), "%s/fversions_start.s", directory);
    snprintf(files->start, sizeof(files->start), "%s/fversions_start.o", directory);
    ready = foreign_driver_test_compile_c(tally, "assemble a start", source, files->start, foreign_versions_start_text, 0, 0) && ready;
    snprintf(files->script, sizeof(files->script), "%s/fversions.map", directory);
    foreign_test_expect(tally, ready, "make the definitions at versions and their archives", directory);
    return ready;
}

// The files that `names` stands for, as "1 a2 b": a definition's object, its archive, or the archive of the first two.
static uint32_t foreign_versions_inputs(ForeignVersionsFiles* files, const char* names, char** inputs)
{
    uint32_t count = 0;
    for (const char* at = names; *at != 0; at += *at == ' ' ? 1 : 0)
    {
        const bool archived = *at == 'a';
        at += archived ? 1 : 0;
        char* input = files->both;
        for (uint32_t d = 0; d < BUSTER_ARRAY_LENGTH(foreign_versions_definitions); d += 1)
        {
            input = foreign_versions_definitions[d].letter == *at ? (archived ? files->archives[d] : files->objects[d]) : input;
        }
        inputs[count] = input;
        count += 1;
        at += 1;
    }
    return count;
}

static void foreign_driver_test_version_binding(ForeignTestTally* tally, const char* directory, ForeignVersionsFiles* files, String8 interpreter, Arena* arena)
{
    static const struct
    {
        const char* reference;
        const char* definitions;
        // The program's status, or 0 where it is refused for the reference.
        int program;
        // The same of a program that calls a library with both, or -1 where the library links, but no program with it, as it
        // leaves f undefined; and the library's exports. A weak one the loader binds to the only version that there is.
        int library;
        const char* exports;
    } cases[] = {
        { "f", "1", 0, -1, "f@V1 " },
        { "weak f", "1", 9, 11, "f@V1 " },
        { "f@V1", "1", 11, 11, "f@V1 " },
        { "f@V1", "1 2", 11, 11, "f@V1 f@@V2 " },
        { "f@V1", "2 1", 11, 11, "f@V1 f@@V2 " },
        { "f", "1 2", 12, 12, "f@@V2 f@V1 " },
        { "f@V2", "1 2", 12, 12, "f@@V2 f@V1 " },
        { "weak f@V2", "2", 12, 12, "f@@V2 " },
        { "f@V2", "w", 13, 13, "f@@V2 " },
        { "f@V3", "1 2", 0, 0, 0 },
        { "weak f@V3", "1 2", 9, 0, 0 },
        { "f@V1", "p", 0, 0, 0 },
        // The name that .symver leaves beside its hidden version is that one.
        { "f", "t", 15, 15, "f@V1 " },
        { "f@V1", "t", 15, 15, "f@V1 " },
        // Archives: which members load.
        { "f", "a1", 0, -1, "" },
        { "f", "a2", 12, 12, "f@@V2 " },
        { "f@V1", "a1", 11, 11, "f@V1 " },
        { "f@V1", "a2", 0, 0, 0 },
        { "f@V2", "a1", 0, 0, 0 },
        { "f@V2", "a2", 12, 12, "f@@V2 " },
        { "f@V1", "b", 11, 11, "f@V1 " },
        { "f@V2", "b", 12, 12, "f@@V2 " },
        { "f@V2", "2 a2", 12, 12, "f@@V2 " },
        { "weak f", "a2", 9, 9, "" },
        // f@V1 beside f@@V1: one name in a library, as with GNU ld and lld, of which the strong definition wins, and the
        // default one of two weak ones. Two names in a program, as with lld and mold.
        { "f@V1", "1 v", 11, 11, "f@@V1 " },
        { "f@V1", "v 1", 11, 11, "f@@V1 " },
        { "f", "1 v", 17, 11, "f@@V1 " },
        { "f", "v 1", 17, 11, "f@@V1 " },
        { "f@V1", "o v", 18, 17, "f@@V1 " },
        { "f@V1", "v o", 18, 17, "f@@V1 " },
        { "f", "o v", 17, 17, "f@@V1 " },
        { "f@V1", "o d", 18, 16, "f@@V1 " },
        // A weak default version gives way to another strong one, as with lld and mold.
        { "f", "v 2", 12, 12, "f@@V2 " },
        { "f", "2 v", 12, 12, "f@@V2 " },
    };
    static const char script[] = "V1 { }; V2 { } V1;\n";
    static const char* const flags[] = { "-O1", "-fPIC" };
    static const char* const lanes[] = { "--lanes=1", "--lanes=3" };
    bool ready = foreign_test_write(files->script, script, sizeof(script) - 1);
    foreign_test_expect(tally, ready, "write a version script", files->script);
    for (uint32_t c = 0; ready && c < BUSTER_ARRAY_LENGTH(cases); c += 1)
    {
        const bool weak = strncmp(cases[c].reference, "weak ", 5) == 0;
        const char* name = cases[c].reference + (weak ? 5 : 0);
        const bool versioned = strchr(name, '@') != 0;
        const char* called = versioned ? "g" : "f";
        char text[256];
        snprintf(text, sizeof(text), "%sint %s(void);\n%s%s%sint use(void) { return %s%s%s(); }\n", weak ? "__attribute__((weak)) " : "", called, versioned ? "__asm__(\".symver g," : "",
                 versioned ? name : "", versioned ? "\");\n" : "", weak ? called : "", weak ? " == 0 ? 9 : " : "", called);
        ForeignTestPath source;
        ForeignTestPath object;
        snprintf(source, sizeof(source), "%s/fversions_reference_%u.c", directory, c);
        snprintf(object, sizeof(object), "%s/fversions_reference_%u.o", directory, c);
        ready = foreign_driver_test_compile_c(tally, "compile a reference to a version", source, object, text, flags, BUSTER_ARRAY_LENGTH(flags));
        for (uint32_t run = 0; ready && run < 4; run += 1)
        {
            const bool shared = run >= 2;
            char detail[256];
            snprintf(detail, sizeof(detail), "%s with %s, %s, %s", cases[c].reference, cases[c].definitions, shared ? "a library" : "a program", lanes[run & 1]);
            char* inputs[12] = { (char*)lanes[run & 1], shared ? (char*)"--version-script" : files->start, shared ? files->script : object };
            uint32_t count = 3;
            if (shared)
            {
                inputs[count] = object;
                count += 1;
            }
            count += foreign_versions_inputs(files, cases[c].definitions, inputs + count);
            const int expected = shared ? cases[c].library : cases[c].program;
            if (expected == 0)
            {
                char message[64];
                snprintf(message, sizeof(message), "undefined symbol: %s in ", name);
                inputs[count] = (char*)"-shared";
                const String8 diagnostic = foreign_driver_test_diagnostic(tally, directory, "versions_refused", inputs, count + (shared ? 1 : 0), arena);
                foreign_test_expect(tally, foreign_driver_test_contains(diagnostic, message), "a reference to a version that isn't defined is refused by its name", detail);
            }
            else if (!shared)
            {
                foreign_driver_test_invoke(tally, directory, "versions_program", "-o", inputs, count, true, expected, arena);
            }
            else
            {
                static const char* const names[] = { "f" };
                ForeignTestPath library;
                snprintf(library, sizeof(library), "%s/libfversions_%u_%u.so", directory, c, run);
                const bool linked = foreign_driver_test_link_shared(tally, directory, "versions_library", library, inputs, count);
                char exports[256];
                foreign_driver_test_exports(linked ? foreign_test_read(arena, library) : (String8){ 0 }, names, BUSTER_ARRAY_LENGTH(names), false, exports, sizeof(exports));
                char what[640];
                snprintf(what, sizeof(what), "%s: %s, expected %s", detail, exports, cases[c].exports);
                foreign_test_expect(tally, strcmp(exports, cases[c].exports) == 0, "a library exports each version of its definitions", what);
                char* program[] = { (char*)"-pie", (char*)"-dynamic-linker", interpreter.pointer, files->start, library };
                if (linked && expected > 0)
                {
                    foreign_driver_test_invoke(tally, directory, "versions_caller", "-o", program, BUSTER_ARRAY_LENGTH(program), true, expected, arena);
                }
            }
        }
    }
}

// A name with a version from the command line (-u) that nothing defines is refused by its whole name, also where the bare one is the
// linker's or a section's bound. No object has a version here, so the name's own is all that says so.
static void foreign_driver_test_version_asked(ForeignTestTally* tally, const char* directory, Arena* arena)
{
    static const char* const names[] = { "f@V3", "_end@V1", "__ehdr_start@V1" };
    static const char* const lanes[] = { "--lanes=1", "--lanes=3" };
    ForeignTestPath source;
    ForeignTestPath object;
    snprintf(source, sizeof(source), "%s/fversions_asked.s", directory);
    snprintf(object, sizeof(object), "%s/fversions_asked.o", directory);
    const bool ready = foreign_driver_test_compile_c(tally, "assemble a program without versions", source, object, ".globl _start\n_start:\nret\n", 0, 0);
    for (uint32_t run = 0; ready && run < 2 * BUSTER_ARRAY_LENGTH(names); run += 1)
    {
        const char* name = names[run / 2];
        char message[64];
        snprintf(message, sizeof(message), "undefined symbol: %s\n", name);
        char* inputs[] = { (char*)lanes[run & 1], (char*)"-u", (char*)name, object };
        const String8 diagnostic = foreign_driver_test_diagnostic(tally, directory, "versions_asked", inputs, BUSTER_ARRAY_LENGTH(inputs), arena);
        foreign_test_expect(tally, foreign_driver_test_contains(diagnostic, message), "a version that the command line asks for and nothing defines is refused by its name", name);
    }
}

// Which versions a script lets a library export: a definition with a version is governed by the patterns of its own node.
static void foreign_driver_test_version_nodes(ForeignTestTally* tally, const char* directory, ForeignVersionsFiles* files, Arena* arena)
{
    static const struct
    {
        const char* script;
        const char* definitions;
        const char* exports;
    } cases[] = {
        { "V1 { local: *; }; V2 { } V1;", "1 2", "f@@V2 " },
        { "V1 { }; V2 { local: *; } V1;", "1 2", "f@V1 " },
        { "V1 { global: f; local: *; }; V2 { } V1;", "1 2", "f@V1 f@@V2 " },
        { "V1 { local: *; }; V2 { global: f; } V1;", "1 2", "f@@V2 " },
        { "V1 { local: f; }; V2 { } V1;", "1 2", "f@@V2 " },
        { "V1 { }; V2 { local: f; } V1;", "1 2", "f@V1 " },
        { "V1 { global: f; }; V2 { global: f; } V1;", "w", "f@@V2 " },
        { "V1 { global: f; }; V2 { global: f; } V1;", "1 w", "f@V1 f@@V2 " },
        { "V1 { }; V2 { } V1;", "t", "f@V1 " },
        { "V1 { global: f; local: *; }; V2 { } V1;", "t", "f@V1 " },
        { "V1 { local: *; }; V2 { } V1;", "t", "" },
        // The script can't give a version that a definition has to the plain one, too.
        { "V1 { global: f; }; V2 { } V1;", "p 1", "f@V1 " },
        // A script that names f in two versions: the first one counts, as with lld and mold. GNU ld refuses it.
        { "V1 { global: f; }; V2 { local: f; } V1;", "p", "f@@V1 " },
        { "V1 { global: f; }; V2 { local: f; } V1;", "p 1", "f@V1 " },
        { "V1 { local: f; }; V2 { global: f; } V1;", "p", "" },
        // Two names, as there is no f@@V1. Which of them a program's f@V1 gets depends on the loader.
        { "V1 { }; V2 { } V1;", "p 1", "f f@V1 " },
    };
    static const char* const lanes[] = { "--lanes=1", "--lanes=3" };
    static const char* const names[] = { "f" };
    for (uint32_t run = 0; run < 2 * BUSTER_ARRAY_LENGTH(cases); run += 1)
    {
        const uint32_t c = run / 2;
        ForeignTestPath library;
        snprintf(library, sizeof(library), "%s/libfversions_node_%u.so", directory, run);
        char* inputs[8] = { (char*)lanes[run & 1], (char*)"--version-script", files->script };
        const uint32_t count = 3 + foreign_versions_inputs(files, cases[c].definitions, inputs + 3);
        const bool linked = foreign_test_write(files->script, cases[c].script, strlen(cases[c].script)) && foreign_driver_test_link_shared(tally, directory, "versions_node", library, inputs, count);
        char exports[256];
        foreign_driver_test_exports(linked ? foreign_test_read(arena, library) : (String8){ 0 }, names, BUSTER_ARRAY_LENGTH(names), false, exports, sizeof(exports));
        char detail[640];
        snprintf(detail, sizeof(detail), "%s with %s, %s: %s, expected %s", cases[c].script, cases[c].definitions, lanes[run & 1], exports, cases[c].exports);
        foreign_test_expect(tally, linked && strcmp(exports, cases[c].exports) == 0, "a definition's version is exported as its own node says", detail);
    }
}

// The function that a program reaches through a library's export, by the name and by a version: the one that the library's own
// calls reach. And strong definitions that are one name in a library, which refuses them, beside those that aren't.
static void foreign_driver_test_version_places(ForeignTestTally* tally, const char* directory, ForeignVersionsFiles* files, String8 interpreter, Arena* arena)
{
    static const struct
    {
        const char* definitions;
        const char* reference;
        int expected; // 0 where the library is refused
    } cases[] = {
        { "1 v", "f", 11 },   { "v 1", "f", 11 },   { "1 v", "f@V1", 11 }, { "o v", "f", 17 }, { "o v", "f@V1", 17 }, { "o d", "f@V1", 16 }, { "1 2", "f@V1", 11 }, { "1 2", "f", 12 },
        { "v 2", "f", 12 },   { "w t", "f", 15 },   { "w t", "f@V2", 15 }, { "p w", "f", 14 }, { "p v", "f@V1", 14 }, { "1 d", "f", 0 },     { "d 1", "f", 0 },     { "p 1 v", "f", 0 },
        { "v 1 p", "f", 0 },  { "p d", "f", 0 },
    };
    static const char script[] = "V1 { }; V2 { } V1;\n";
    static const char* const flags[] = { "-O1", "-fPIC" };
    static const char* const lanes[] = { "--lanes=1", "--lanes=3" };
    bool ready = foreign_test_write(files->script, script, sizeof(script) - 1);
    foreign_test_expect(tally, ready, "write a version script", files->script);
    for (uint32_t run = 0; ready && run < 2 * BUSTER_ARRAY_LENGTH(cases); run += 1)
    {
        const uint32_t c = run / 2;
        char text[128];
        ForeignTestPath source;
        ForeignTestPath object;
        ForeignTestPath library;
        snprintf(text, sizeof(text), "int g(void);\n__asm__(\".symver g,%s\");\nint use(void) { return g(); }\n", cases[c].reference);
        snprintf(source, sizeof(source), "%s/fversions_place_%u.c", directory, run);
        snprintf(object, sizeof(object), "%s/fversions_place_%u.o", directory, run);
        snprintf(library, sizeof(library), "%s/libfversions_place_%u.so", directory, run);
        char detail[128];
        snprintf(detail, sizeof(detail), "%s of a library with %s, %s", cases[c].reference, cases[c].definitions, lanes[run & 1]);
        const bool versioned = strchr(cases[c].reference, '@') != 0;
        ready = foreign_driver_test_compile_c(tally, "compile a caller of a version", source, object, versioned ? text : "int f(void);\nint use(void) { return f(); }\n", flags, BUSTER_ARRAY_LENGTH(flags));
        char* inputs[8] = { (char*)lanes[run & 1], (char*)"--version-script", files->script };
        const uint32_t count = 3 + foreign_versions_inputs(files, cases[c].definitions, inputs + 3);
        if (ready && cases[c].expected == 0)
        {
            inputs[count] = (char*)"-shared";
            const String8 diagnostic = foreign_driver_test_diagnostic(tally, directory, "versions_twice", inputs, count + 1, arena);
            foreign_test_expect(tally, foreign_driver_test_contains(diagnostic, "multiple definitions: f"), "a library refuses two strong definitions of one version", detail);
        }
        else if (ready && foreign_driver_test_link_shared(tally, directory, "versions_place", library, inputs, count))
        {
            char* program[] = { (char*)"-pie", (char*)"-dynamic-linker", interpreter.pointer, files->start, object, library };
            foreign_driver_test_invoke(tally, directory, detail, "-o", program, BUSTER_ARRAY_LENGTH(program), true, cases[c].expected, arena);
        }
    }
}

// Data of a library that a program at a fixed address reads at both of its versions, by name and by version: each one is
// copied once, and the library writes to the copies. A function at two versions beside it.
static void foreign_driver_test_version_copies(ForeignTestTally* tally, const char* directory, ForeignVersionsFiles* files, String8 interpreter, Arena* arena)
{
    static const char script[] = "V1 { global: v; h; set; }; V2 { global: v; h; } V1;\n";
    static const char library_text[] =
        "int one[4] = { 1 };\nint two[8] = { 2 };\n__asm__(\".symver one,v@V1\\n.symver two,v@@V2\");\nint h1(void) { return 1; }\nint h2(void) { return 2; }\n"
        "__asm__(\".symver h1,h@V1\\n.symver h2,h@@V2\");\nvoid set(void) { one[0] = 3; two[0] = 4; }\n";
    // 3 * 10 + 4 + (4 == 4) * 4 + 1 * 2 + 2, or 42.
    static const char program_text[] =
        "void set(void);\nextern int v[];\nextern int old[];\nextern int new[];\nint h(void);\nint oldh(void);\nint newh(void);\n"
        "__asm__(\".symver old,v@V1\\n.symver new,v@V2\\n.symver oldh,h@V1\\n.symver newh,h@V2\");\n"
        "int use(void) { set(); return old[0] * 10 + v[0] + (v[0] == new[0]) * 4 + oldh() * 2 + (h() == newh()) * h(); }\n";
    static const char* const library_flags[] = { "-O1", "-fPIC" };
    static const char* const program_flags[] = { "-O1", "-fno-pic", "-fno-pie", "-mcmodel=small" };
    ForeignTestPath sources[2];
    ForeignTestPath objects[2];
    ForeignTestPath library;
    for (uint32_t i = 0; i < 2; i += 1)
    {
        snprintf(sources[i], sizeof(sources[i]), "%s/fversions_copy_%u.c", directory, i);
        snprintf(objects[i], sizeof(objects[i]), "%s/fversions_copy_%u.o", directory, i);
    }
    snprintf(library, sizeof(library), "%s/libfversions_copy.so", directory);
    char* library_inputs[] = { (char*)"--version-script", files->script, objects[0] };
    const bool written = foreign_test_write(files->script, script, sizeof(script) - 1);
    foreign_test_expect(tally, written, "write a version script", files->script);
    const bool ready = written && foreign_driver_test_compile_c(tally, "compile data with two versions", sources[0], objects[0], library_text, library_flags, BUSTER_ARRAY_LENGTH(library_flags)) &&
                       foreign_driver_test_compile_c(tally, "compile a program that reads both", sources[1], objects[1], program_text, program_flags, BUSTER_ARRAY_LENGTH(program_flags)) &&
                       foreign_driver_test_link_shared(tally, directory, "versions_copy_library", library, library_inputs, BUSTER_ARRAY_LENGTH(library_inputs));
    static const char* const options[] = { "--lanes=1", "--lanes=3", "--gc-sections" };
    for (uint32_t o = 0; ready && o < BUSTER_ARRAY_LENGTH(options); o += 1)
    {
        char* inputs[] = { (char*)"-no-pie", (char*)"-dynamic-linker", interpreter.pointer, (char*)options[o], files->start, objects[1], library };
        foreign_driver_test_invoke(tally, directory, "versions_copy", "-o", inputs, BUSTER_ARRAY_LENGTH(inputs), true, 42, arena);
    }
}

// Names that the linker defines, with a version: the linker has no such version, so only an object's or a library's definition answers.
// A strong reference without one is refused by its whole name, a weak one is 0 in a static program, and the names without a
// version stay the linker's. GNU ld, lld and mold agree, but that lld refuses the weak one, and that __data_start is a startup
// object's there.
static void foreign_driver_test_version_linker_names(ForeignTestTally* tally, const char* directory, ForeignVersionsFiles* files, String8 interpreter, Arena* arena)
{
    static const char* const names[] = { "__start_demo", "__stop_demo", "__data_start", "_end", "__ehdr_start" };
    static const char* const flags[] = { "-O1", "-fPIC" };
    static const char* const lanes[] = { "--lanes=1", "--lanes=3" };
    static const char script[] = "SECTIONS { . = 0x400000 + SIZEOF_HEADERS; .text : { *(.text*) } . = ALIGN(0x1000); demo : { *(demo) } .data : { *(.data*) } }\n";
    static const char versions[] = "V1 { };\n";
    enum
    {
        // The name alone, and with the version: strong, weak, defined by an object and by a library.
        PLAIN,
        STRONG,
        WEAK,
        OBJECT,
        LIBRARY,
        FORMS,
    };
    // What the program returns: 20 for the address 0, 21 for another, and 7 is what the definitions hold.
    static const int statuses[FORMS] = { [PLAIN] = 21, [WEAK] = 20, [OBJECT] = 7, [LIBRARY] = 7 };
    ForeignTestPath layout;
    snprintf(layout, sizeof(layout), "%s/fversions_layout.ld", directory);
    const bool ready = foreign_test_write(files->script, versions, sizeof(versions) - 1) && foreign_test_write(layout, script, sizeof(script) - 1);
    foreign_test_expect(tally, ready, "write a version script and a layout", layout);
    for (uint32_t n = 0; ready && n < BUSTER_ARRAY_LENGTH(names); n += 1)
    {
        char text[512];
        ForeignTestPath source;
        ForeignTestPath definition;
        ForeignTestPath library;
        snprintf(source, sizeof(source), "%s/fversions_named.c", directory);
        snprintf(definition, sizeof(definition), "%s/fversions_named_%u.o", directory, n);
        snprintf(library, sizeof(library), "%s/libfversions_named_%u.so", directory, n);
        snprintf(text, sizeof(text), "int seven = 7;\n__asm__(\".symver seven,%s@V1\");\n", names[n]);
        char* library_inputs[] = { (char*)"--version-script", files->script, definition };
        const bool defined = foreign_driver_test_compile_c(tally, "compile a definition of a linker's name at a version", source, definition, text, flags, BUSTER_ARRAY_LENGTH(flags)) &&
                             foreign_driver_test_link_shared(tally, directory, "versions_named_library", library, library_inputs, BUSTER_ARRAY_LENGTH(library_inputs));
        for (uint32_t form = 0; defined && form < FORMS; form += 1)
        {
            char directives[160];
            snprintf(directives, sizeof(directives), "%s%s%s", form == PLAIN ? "" : ".symver r,", form == PLAIN ? "" : names[n], form == PLAIN ? "" : form == WEAK ? "@V1\\n.weak r" : "@V1");
            // By the GOT, and as the address itself.
            ForeignTestPath objects[2];
            bool compiled = true;
            for (uint32_t o = 0; o < BUSTER_ARRAY_LENGTH(objects); o += 1)
            {
                snprintf(objects[o], sizeof(objects[o]), "%s/fversions_named_use_%u.o", directory, o);
                snprintf(text, sizeof(text),
                         "__attribute__((section(\"demo\"), used)) static int word = 1;\n__asm__(\"%s\");\n"
                         "int use(void) { int* p; __asm__(\"%s %s%s(%%%%rip), %%0\" : \"=r\"(p)); return p == 0 ? 20 : %s; }\n",
                         directives, o == 0 ? "mov" : "lea", form == PLAIN ? names[n] : "r", o == 0 ? "@GOTPCREL" : "", form == OBJECT || form == LIBRARY ? "*p" : "21");
                compiled = foreign_driver_test_compile_c(tally, "compile a reference to a linker's name", source, objects[o], text, flags, BUSTER_ARRAY_LENGTH(flags)) && compiled;
            }
            // Static, static as a PIE, and with a linker script that has no place for a GOT; and for a library's definition two
            // programs that the loader starts.
            for (uint32_t way = 0; compiled && way < 3 * BUSTER_ARRAY_LENGTH(lanes); way += 1)
            {
                const uint32_t kind = way / BUSTER_ARRAY_LENGTH(lanes);
                char* inputs[10] = { (char*)lanes[way % BUSTER_ARRAY_LENGTH(lanes)], files->start, objects[kind == 2 ? 1 : 0] };
                uint32_t count = 3;
                if (form == LIBRARY)
                {
                    char* loaded[] = { (char*)(kind == 0 ? "-pie" : "-no-pie"), (char*)"-dynamic-linker", interpreter.pointer, library };
                    memcpy(&inputs[count], loaded, sizeof(loaded));
                    count += BUSTER_ARRAY_LENGTH(loaded);
                }
                else
                {
                    char* fixed[3][2] = { { (char*)"-static", (char*)"--gc-sections" }, { (char*)"-pie", (char*)"--no-dynamic-linker" }, { (char*)"-T", layout } };
                    memcpy(&inputs[count], fixed[kind], sizeof(fixed[kind]));
                    count += 2;
                    inputs[count] = form == OBJECT ? definition : 0;
                    count += form == OBJECT ? 1 : 0;
                }
                // The script defines none of the names but a section's bounds.
                const bool skipped = kind == 2 && (form == LIBRARY || (form == PLAIN && n >= 2));
                char wanted[64];
                snprintf(wanted, sizeof(wanted), "undefined symbol: %s@V1", names[n]);
                if (form == STRONG && !skipped)
                {
                    const String8 refusal = foreign_driver_test_diagnostic(tally, directory, "versions_named_refused", inputs, count, arena);
                    foreign_test_expect(tally, foreign_driver_test_contains(refusal, wanted), "a linker's name at a version is refused as undefined", refusal.pointer != 0 ? refusal.pointer : wanted);
                }
                else if (!skipped)
                {
                    foreign_driver_test_invoke(tally, directory, "versions_named", "-o", inputs, count, true, statuses[form], arena);
                }
            }
        }
    }
}

// The global symbols of a relocatable file whose name is f, with a version or without, each as NAME=STATE and a space: g for a global
// definition, w for a weak one, and u for a reference, with an a behind it for an absolute one.
static void foreign_versions_names(String8 bytes, char* text, uint64_t capacity)
{
    const ExecutableTestImage image = executable_test_image_of(bytes, ET_REL);
    const Elf64_Shdr* table = executable_test_section(&image, ".symtab");
    const Elf64_Shdr* strings = executable_test_section(&image, ".strtab");
    const bool valid = table != 0 && strings != 0 && table->sh_offset + table->sh_size <= bytes.length && strings->sh_offset + strings->sh_size <= bytes.length;
    uint64_t length = 0;
    text[0] = 0;
    for (uint64_t i = valid ? table->sh_info : 0; valid && i < table->sh_size / sizeof(Elf64_Sym); i += 1)
    {
        Elf64_Sym symbol;
        memcpy(&symbol, bytes.pointer + table->sh_offset + i * sizeof(symbol), sizeof(symbol));
        const char* name = symbol.st_name < strings->sh_size ? bytes.pointer + strings->sh_offset + symbol.st_name : "";
        if (name[0] == 'f' && (name[1] == 0 || name[1] == '@') && length + strlen(name) + 5 <= capacity)
        {
            const char* state = symbol.st_shndx == SHN_UNDEF ? "u" : ELF64_ST_BIND(symbol.st_info) == STB_WEAK ? "w" : "g";
            length += (uint64_t)snprintf(text + length, capacity - length, "%s=%s%s ", name, state, symbol.st_shndx == SHN_ABS ? "a" : "");
        }
    }
}

// How many times a list of words, each with a space behind it, has the one that `word` begins with.
static uint32_t foreign_versions_count(const char* list, const char* word)
{
    const size_t length = strcspn(word, " ") + 1;
    uint32_t result = 0;
    for (const char* at = list; at[0] != 0; at = strchr(at, ' ') + 1)
    {
        result += strncmp(at, word, length) == 0 ? 1 : 0;
    }
    return result;
}

// Whether two lists have the same words, each as many times, in any order.
static bool foreign_versions_same(const char* a, const char* b)
{
    bool result = strlen(a) == strlen(b);
    for (const char* at = a; result && at[0] != 0; at = strchr(at, ' ') + 1)
    {
        result = foreign_versions_count(a, at) == foreign_versions_count(b, at);
    }
    return result;
}

// A partial link (-r) keeps each name's version, as GNU ld and lld do, so that the final link finds the same definitions as without
// it. And it leaves a section's bounds open: the final link may have more of the section.
static void foreign_driver_test_version_partial(ForeignTestTally* tally, const char* directory, ForeignVersionsFiles* files, Arena* arena)
{
    static const struct
    {
        const char* definitions;
        const char* names;
        int status;
    } cases[] = {
        { "1 2", "f@V1=g f@@V2=g ", 11 + 2 * 12 },
        { "2 1", "f@V1=g f@@V2=g ", 11 + 2 * 12 },
        { "1 p", "f@V1=g f=g ", 11 + 2 * 14 },
        // A weak default version beside the definition that wins the name.
        { "1 v p", "f@V1=g f@@V1=w f=g ", 11 + 2 * 14 },
        { "1 2 v", "f@V1=g f@@V2=g f@@V1=w ", 11 + 2 * 12 },
        // f@V1 is defined in none of them.
        { "2", "f@V1=u f@@V2=g ", 0 },
    };
    static const char* const flags[] = { "-O1", "-fPIC" };
    static const char* const lanes[] = { "--lanes=1", "--lanes=3" };
    static const char user_text[] = "int old(void);\nint f(void);\n__asm__(\".symver old,f@V1\");\nint use(void) { return old() + 2 * f(); }\n";
    static const char counted_text[] = "extern int __start_demo[], __stop_demo[];\n__attribute__((section(\"demo\"), used)) static int one = 1;\nint use(void) { return (int)(__stop_demo - __start_demo); }\n";
    static const char more_text[] = "__attribute__((section(\"demo\"), used)) static int more[2] = { 2, 3 };\n";
    static const char* const texts[] = { user_text, counted_text, more_text };
    ForeignTestPath objects[BUSTER_ARRAY_LENGTH(texts)];
    ForeignTestPath partial;
    ForeignTestPath errors;
    bool ready = true;
    for (uint32_t o = 0; o < BUSTER_ARRAY_LENGTH(texts); o += 1)
    {
        ForeignTestPath source;
        snprintf(source, sizeof(source), "%s/fversions_partial_%u.c", directory, o);
        snprintf(objects[o], sizeof(objects[o]), "%s/fversions_partial_%u.o", directory, o);
        ready = foreign_driver_test_compile_c(tally, "compile a part of a partial link", source, objects[o], texts[o], flags, BUSTER_ARRAY_LENGTH(flags)) && ready;
    }
    snprintf(partial, sizeof(partial), "%s/fversions_joined.o", directory);
    snprintf(errors, sizeof(errors), "%s/fversions_joined.err", directory);
    for (uint32_t run = 0; ready && run < 2 * BUSTER_ARRAY_LENGTH(cases); run += 1)
    {
        const uint32_t c = run / 2;
        char* arguments[12] = { (char*)"/proc/self/exe", (char*)"link-foreign", (char*)lanes[run & 1], (char*)"-r", (char*)"-o", partial, objects[0] };
        arguments[7 + foreign_versions_inputs(files, cases[c].definitions, &arguments[7])] = 0;
        const bool joined = test_run(arguments, "/dev/null", errors) == 0;
        char names[256];
        char detail[512];
        foreign_versions_names(joined ? foreign_test_read(arena, partial) : (String8){ 0 }, names, sizeof(names));
        snprintf(detail, sizeof(detail), "%s: %s, expected %s", cases[c].definitions, names, cases[c].names);
        foreign_test_expect(tally, foreign_versions_same(names, cases[c].names), "a partial link keeps the names' versions", detail);
        char* inputs[] = { (char*)lanes[run & 1], (char*)"-static", files->start, partial };
        if (joined && cases[c].status != 0)
        {
            foreign_driver_test_invoke(tally, directory, "versions_partial", "-o", inputs, BUSTER_ARRAY_LENGTH(inputs), true, cases[c].status, arena);
        }
        else if (joined)
        {
            const String8 refusal = foreign_driver_test_diagnostic(tally, directory, "versions_partial", inputs, BUSTER_ARRAY_LENGTH(inputs), arena);
            foreign_test_expect(tally, foreign_driver_test_contains(refusal, "undefined symbol: f@V1"), "the final link refuses a version that is missing", cases[c].definitions);
        }
    }
    // The program counts the section's words: three, whichever of the two objects went through the partial link.
    for (uint32_t run = 0; ready && run < 3 * BUSTER_ARRAY_LENGTH(lanes); run += 1)
    {
        const uint32_t first = run / 2 == 1 ? 2 : 1;
        char* arguments[] = { (char*)"/proc/self/exe", (char*)"link-foreign", (char*)lanes[run & 1], (char*)"-r", (char*)"-o", partial, objects[first], run / 2 == 2 ? objects[2] : 0, 0 };
        const bool joined = test_run(arguments, "/dev/null", errors) == 0;
        foreign_test_expect(tally, joined, "link a section's part partially", errors);
        char* inputs[] = { (char*)"-static", files->start, partial, objects[3 - first] };
        foreign_driver_test_invoke(tally, directory, "versions_counted", "-o", inputs, run / 2 == 2 ? 3 : 4, joined, joined ? 3 : 0, arena);
    }
}

// A partial link takes each definition's name and binding from its own symbol: two definitions may be at one place, and an absolute
// one is at none. The names, bindings and results are GNU ld's. A weak default version gives way to a strong one, also for references to
// its version.
static void foreign_driver_test_version_partial_places(ForeignTestTally* tally, const char* directory, ForeignVersionsFiles* files, Arena* arena)
{
    static const char together[] = ".text\n.type first,@function\n.type second,@function\n%s\nfirst:\nsecond:\nmov $6,%%eax\nret\n";
    static const char apart[] = "%s\nfirst = 7\nsecond = 5\n";
    static const char calls[] = ".globl use\n.type use,@function\nuse:\n.symver one,%s\n.symver two,%s\npush %%rbx\ncall one\nmov %%eax,%%ebx\ncall two\nlea (%%rbx,%%rax,2),%%eax\npop %%rbx\nret\n";
    static const char values[] = ".globl use\n.type use,@function\nuse:\n.symver one,%s\n.symver two,%s\nmov $one,%%eax\nmov $two,%%ecx\nlea (%%rax,%%rcx,2),%%eax\nret\n";
    static const struct
    {
        const char* name;
        const char* text;
        const char* symbols;
        const char* user;
        // The names that the user's two references have.
        const char* one;
        const char* two;
        const char* names;
        int status;
    } cases[] = {
        { "a plain name and a weak default version", together, ".globl f\n.set f,first\n.type f,@function\n.weak second\n.symver second,f@@V2", calls, "f@V2", "f@V2", "f=g f@@V2=w ", 18 },
        { "a weak default version in front of a plain name", together, ".weak second\n.symver second,f@@V2\n.globl f\n.set f,first\n.type f,@function", calls, "f@V2", "f@V2", "f=g f@@V2=w ", 18 },
        { "two default versions, one of them weak", together, ".weak first\n.symver first,f@@V1\n.globl second\n.symver second,f@@V2", calls, "f@V1", "f@V2", "f@@V1=w f@@V2=g ", 18 },
        { "a version and a default one, both weak", together, ".weak first\n.symver first,f@V1\n.weak second\n.symver second,f@@V2", calls, "f@V1", "f@V2", "f@V1=w f@@V2=w ", 18 },
        { "absolute names with versions", apart, ".globl first\n.symver first,f@V1\n.globl second\n.symver second,f@@V2", values, "f@V1", "f@V2", "f@V1=ga f@@V2=ga ", 17 },
        { "absolute names, a weak default version beside a default one", apart, ".weak first\n.symver first,f@@V1\n.globl second\n.symver second,f@@V2", values, "f@V1", "f@V2", "f@@V1=wa f@@V2=ga ", 15 },
    };
    static const char* const lanes[] = { "--lanes=1", "--lanes=3" };
    for (uint32_t c = 0; c < BUSTER_ARRAY_LENGTH(cases); c += 1)
    {
        const char* parts[2][3] = { { cases[c].text, cases[c].symbols, 0 }, { cases[c].user, cases[c].one, cases[c].two } };
        ForeignTestPath objects[2];
        bool ready = true;
        for (uint32_t o = 0; o < 2; o += 1)
        {
            char text[1024];
            ForeignTestPath source;
            snprintf(text, sizeof(text), parts[o][0], parts[o][1], parts[o][2]);
            snprintf(text + strlen(text), sizeof(text) - strlen(text), ".section .note.GNU-stack,\"\",@progbits\n");
            snprintf(source, sizeof(source), "%s/fversions_places_%u_%u.s", directory, c, o);
            snprintf(objects[o], sizeof(objects[o]), "%s/fversions_places_%u_%u.o", directory, c, o);
            ready = foreign_driver_test_compile_c(tally, "assemble definitions at one place", source, objects[o], text, 0, 0) && ready;
        }
        for (uint32_t l = 0; ready && l < BUSTER_ARRAY_LENGTH(lanes); l += 1)
        {
            ForeignTestPath partial;
            ForeignTestPath errors;
            snprintf(partial, sizeof(partial), "%s/fversions_places.o", directory);
            snprintf(errors, sizeof(errors), "%s/fversions_places.err", directory);
            char* arguments[] = { (char*)"/proc/self/exe", (char*)"link-foreign", (char*)lanes[l], (char*)"-r", (char*)"-o", partial, objects[0], 0 };
            const bool joined = test_run(arguments, "/dev/null", errors) == 0;
            foreign_test_expect(tally, joined, "a partial link takes definitions at one place, and absolute ones", errors);
            char names[256];
            char detail[512];
            foreign_versions_names(joined ? foreign_test_read(arena, partial) : (String8){ 0 }, names, sizeof(names));
            snprintf(detail, sizeof(detail), "%s: %s, expected %s", cases[c].name, names, cases[c].names);
            foreign_test_expect(tally, foreign_versions_same(names, cases[c].names), "a partial link keeps each definition's name and binding", detail);
            // The final link finds what a direct one does.
            for (uint32_t direct = 0; joined && direct < 2; direct += 1)
            {
                char* inputs[] = { (char*)lanes[l], (char*)"-static", files->start, objects[1], direct != 0 ? objects[0] : partial };
                foreign_driver_test_invoke(tally, directory, "versions_places", "-o", inputs, BUSTER_ARRAY_LENGTH(inputs), true, cases[c].status, arena);
            }
        }
    }
}

void foreign_driver_test_versions(ForeignTestTally* tally, const char* directory, String8 interpreter, Arena* arena)
{
    static ForeignVersionsFiles files;
    if (foreign_versions_make(tally, directory, &files, arena))
    {
        foreign_driver_test_version_binding(tally, directory, &files, interpreter, arena);
        foreign_driver_test_version_asked(tally, directory, arena);
        foreign_driver_test_version_nodes(tally, directory, &files, arena);
        foreign_driver_test_version_places(tally, directory, &files, interpreter, arena);
        foreign_driver_test_version_copies(tally, directory, &files, interpreter, arena);
        foreign_driver_test_version_linker_names(tally, directory, &files, interpreter, arena);
        foreign_driver_test_version_partial(tally, directory, &files, arena);
        foreign_driver_test_version_partial_places(tally, directory, &files, arena);
    }
}
