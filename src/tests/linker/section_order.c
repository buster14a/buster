// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// SHF_LINK_ORDER through link-foreign (#4305), with src/samples/linker/link-order's fixtures: a __start_/__stop_
// bounded table and an unbounded one whose functions link-foreign places in another order than their input order, each
// written as a static executable, a static PIE, and a shared library that a dynamic PIE loads, with and without
// --gc-sections; a COMDAT copy's entry outside its group; a bounded name shared with a section without the flag, which
// link-foreign refuses; and the issue's reproducer. Each runs on the exact and the vector path, on one lane and on
// three, into the same bytes, and exits with what its tables hold (lo_check). With --cross-check, GNU ld and lld link
// the same inputs: both order the tables as link-foreign does; under GC lld keeps an entry exactly when its function is
// kept, as link-foreign does, where GNU ld keeps every entry that a __start_ or __stop_ reference names.

#include <tests/linker/section_order.h>
#include <buster/base.h>
#include <buster/string.h>
#include <buster/arena.h>
#include <buster/linker/runtime.h>
#include <buster/linker/runtime_internal.h>
#include <tests/linker/driver.h>
#include <tests/linker/resolve.h>
#include <tests/paths.h>
#include <tests/process.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#define BUSTER_FOREIGN_LINK_ORDER_TEST_ARGUMENTS 24

static const char* const foreign_link_order_test_sources[] = {
    "lo_table",
    "lo_main",
    "lo_mixed",
    "lo_comdat1",
    "lo_comdat2",
    "lo_issue",
    "lo_issue_gc",
};

typedef enum ForeignLinkOrderTestKind
{
    FOREIGN_LINK_ORDER_TEST_STATIC,
    FOREIGN_LINK_ORDER_TEST_STATIC_PIE,
    // lo_table.o as liblo.so, which lo_main.o's dynamic PIE loads.
    FOREIGN_LINK_ORDER_TEST_SHARED,
} ForeignLinkOrderTestKind;

typedef struct ForeignLinkOrderTestCase ForeignLinkOrderTestCase;
struct ForeignLinkOrderTestCase
{
    const char* name;
    const char* inputs[3];
    uint32_t count;
    ForeignLinkOrderTestKind kind;
    bool gc;
    // The exit status of link-foreign's output, or -1 for a refusal, whose diagnostic says `diagnostic`; and GNU ld's
    // and lld's, -1 for a refusal and BUSTER_FOREIGN_LINK_ORDER_TEST_UNRUN for an output the test can't run.
    int status;
    const char* diagnostic;
    int bfd;
    int lld;
    // Symbols the output must have.
    const char* kept[2];
};

// lld leaves a static PIE's relocated words zero for the startup's relocation, which lo_main.s's _start doesn't apply.
#define BUSTER_FOREIGN_LINK_ORDER_TEST_UNRUN (-2)

// lo_check's status: the bounded table's entry count, 100 more for an unsorted table and 50 for an unsorted unbounded
// one. Under GC lo_b, which nothing calls, goes with its entry, as lld drops it.
static const ForeignLinkOrderTestCase foreign_link_order_test_cases[] = {
    {
        .name = "static",
        .inputs = { "lo_main.o", "lo_table.o" },
        .count = 2,
        .status = 3,
        .bfd = 3,
        .lld = 3,
    },
    {
        .name = "static with GC",
        .inputs = { "lo_main.o", "lo_table.o" },
        .count = 2,
        .gc = true,
        .status = 2,
        .bfd = 3,
        .lld = 2,
    },
    {
        .name = "static PIE",
        .inputs = { "lo_main.o", "lo_table.o" },
        .count = 2,
        .kind = FOREIGN_LINK_ORDER_TEST_STATIC_PIE,
        .status = 3,
        .bfd = 3,
        .lld = BUSTER_FOREIGN_LINK_ORDER_TEST_UNRUN,
    },
    {
        .name = "static PIE with GC",
        .inputs = { "lo_main.o", "lo_table.o" },
        .count = 2,
        .kind = FOREIGN_LINK_ORDER_TEST_STATIC_PIE,
        .gc = true,
        .status = 2,
        .bfd = 3,
        .lld = BUSTER_FOREIGN_LINK_ORDER_TEST_UNRUN,
    },
    {
        .name = "shared",
        .inputs = { "lo_main.o", "lo_table.o" },
        .count = 2,
        .kind = FOREIGN_LINK_ORDER_TEST_SHARED,
        .status = 3,
        .bfd = 3,
        .lld = 3,
    },
    {
        .name = "shared with GC",
        .inputs = { "lo_main.o", "lo_table.o" },
        .count = 2,
        .kind = FOREIGN_LINK_ORDER_TEST_SHARED,
        .gc = true,
        .status = 2,
        .bfd = 3,
        .lld = 2,
    },
    {
        .name = "discarded COMDAT copy's entry",
        .inputs = { "lo_comdat1.o", "lo_comdat2.o" },
        .count = 2,
        .status = 1,
        .bfd = 1,
        .lld = -1,
    },
    {
        .name = "bounded name of other sections",
        .inputs = { "lo_main.o", "lo_table.o", "lo_mixed.o" },
        .count = 3,
        .status = -1,
        .diagnostic = "SHF_LINK_ORDER",
        .bfd = 4,
        .lld = 104,
    },
    {
        .name = "issue reproducer",
        .inputs = { "lo_issue.o" },
        .count = 1,
        .status = 0,
        .bfd = 0,
        .lld = 0,
    },
    {
        .name = "issue GC reproducer",
        .inputs = { "lo_issue_gc.o" },
        .count = 1,
        .gc = true,
        .status = 0,
        .bfd = 0,
        .lld = 0,
        .kept = { "meta_a", "meta_b" },
    },
    // Under GC a table whose functions are all dead goes with them, and its bounds are undefined, as lld finds them
    // (GNU ld keeps the table for its __start_ reference).
    {
        .name = "dead table's bounds with GC",
        .inputs = { "lo_issue.o" },
        .count = 1,
        .gc = true,
        .status = -1,
        .diagnostic = "__start_meta",
        .bfd = 0,
        .lld = -1,
    },
};

static bool foreign_link_order_test_compile(ForeignTestTally* tally, const char* directory)
{
    ForeignTestPath source;
    ForeignTestPath object;
    ForeignTestPath output;
    ForeignTestPath errors;
    snprintf(output, sizeof(output), "%s/lo_compile.out", directory);
    snprintf(errors, sizeof(errors), "%s/lo_compile.err", directory);
    bool result = true;
    for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(foreign_link_order_test_sources); i += 1)
    {
        const char* fixture = foreign_link_order_test_sources[i];
        char relative[64];
        snprintf(relative, sizeof(relative), "%s.s", fixture);
        const bool available = test_fixture_path(source, sizeof(source), "src/samples/linker/link-order", relative) && access(source, R_OK) == 0;
        snprintf(object, sizeof(object), "%s/%s.o", directory, fixture);
        char* arguments[] = { (char*)BUSTER_TEST_CC, (char*)"-c", source, (char*)"-o", object, 0 };
        const bool compiled = available && test_run(arguments, output, errors) == 0;
        foreign_test_expect(tally, compiled, "assemble link order fixture", fixture);
        result = compiled && result;
    }
    return result;
}

// One link by `linker`: "link-foreign" with its `options` (a path's and a lane count's) runs this executable's, any
// other the named program. A shared case links lo_table.o into liblo.so first, then lo_main.o against it as a dynamic
// PIE; `output` is the executable. The link's status.
static int foreign_link_order_test_link(const char* directory, const ForeignLinkOrderTestCase* fixture, const char* linker, char* const* options, uint32_t option_count,
                                        String8 interpreter, const char* output, Arena* arena)
{
    const bool ours = strcmp(linker, "link-foreign") == 0;
    ForeignTestPath library;
    ForeignTestPath out;
    ForeignTestPath errors;
    snprintf(library, sizeof(library), "%s/liblo.so", directory);
    snprintf(out, sizeof(out), "%s/lo_link.out", directory);
    snprintf(errors, sizeof(errors), "%s/lo_link.err", directory);
    const bool shared = fixture->kind == FOREIGN_LINK_ORDER_TEST_SHARED;
    int status = 0;
    for (uint32_t step = shared ? 0 : 1; status == 0 && step < 2; step += 1)
    {
        char* arguments[BUSTER_FOREIGN_LINK_ORDER_TEST_ARGUMENTS];
        uint32_t count = 0;
        arguments[count++] = ours ? (char*)"/proc/self/exe" : (char*)linker;
        if (ours)
        {
            arguments[count++] = (char*)"link-foreign";
        }
        for (uint32_t i = 0; i < option_count; i += 1)
        {
            arguments[count++] = options[i];
        }
        if (fixture->gc)
        {
            arguments[count++] = (char*)"--gc-sections";
        }
        if (step == 0)
        {
            arguments[count++] = (char*)"-shared";
            arguments[count++] = (char*)"-soname";
            arguments[count++] = (char*)"liblo.so";
            arguments[count++] = (char*)"-o";
            arguments[count++] = library;
            arguments[count++] = foreign_test_path(directory, "lo_table.o", arena);
        }
        else
        {
            if (shared)
            {
                arguments[count++] = (char*)"-pie";
                arguments[count++] = (char*)"--dynamic-linker";
                arguments[count++] = interpreter.pointer;
            }
            else
            {
                arguments[count++] = (char*)"-static";
            }
            if (fixture->kind == FOREIGN_LINK_ORDER_TEST_STATIC_PIE)
            {
                arguments[count++] = (char*)"-pie";
                arguments[count++] = (char*)"--no-dynamic-linker";
            }
            arguments[count++] = (char*)"-o";
            arguments[count++] = (char*)output;
            for (uint32_t i = 0; i < (shared ? 1u : fixture->count); i += 1)
            {
                arguments[count++] = foreign_test_path(directory, fixture->inputs[i], arena);
            }
            if (shared)
            {
                arguments[count++] = library;
            }
        }
        arguments[count] = 0;
        status = test_run(arguments, out, errors);
    }
    return status;
}

// The output's exit status, run with liblo.so's directory for the loader; -1 if it didn't exit normally.
static int foreign_link_order_test_run(const char* directory, const char* executable, Arena* arena)
{
    ForeignTestPath output;
    ForeignTestPath errors;
    snprintf(output, sizeof(output), "%s/lo_run.out", directory);
    snprintf(errors, sizeof(errors), "%s/lo_run.err", directory);
    return foreign_driver_test_run(directory, executable, output, errors, arena);
}

static void foreign_link_order_test_case(ForeignTestTally* tally, const char* directory, const ForeignLinkOrderTestCase* fixture, String8 interpreter, bool cross_check,
                                         Arena* arena)
{
    static char* const variants[][3] = {
        { (char*)"--lanes", (char*)"1", 0 },
        { (char*)"--lanes", (char*)"3", 0 },
    };
    const uint64_t saved = arena->length;
    String8 first = { 0 };
    String8 first_library = { 0 };
    for (uint32_t v = 0; v < BUSTER_ARRAY_LENGTH(variants); v += 1)
    {
        const uint32_t option_count = variants[v][2] != 0 ? 3 : 2;
        ForeignTestPath executable;
        ForeignTestPath library;
        snprintf(executable, sizeof(executable), "%s/lo_out_%u", directory, v);
        snprintf(library, sizeof(library), "%s/liblo.so", directory);
        char detail[192];
        snprintf(detail, sizeof(detail), "%s, %s %s%s%s", fixture->name, variants[v][0], variants[v][1], option_count == 3 ? " " : "", option_count == 3 ? variants[v][2] : "");
        const int linked = foreign_link_order_test_link(directory, fixture, "link-foreign", variants[v], option_count, interpreter, executable, arena);
        if (fixture->status < 0)
        {
            ForeignTestPath errors;
            snprintf(errors, sizeof(errors), "%s/lo_link.err", directory);
            const String8 diagnostic = foreign_test_read(arena, errors);
            const char* expected = fixture->diagnostic;
            foreign_test_expect(tally, linked > 0 && diagnostic.length != 0 && memmem(diagnostic.pointer, diagnostic.length, expected, strlen(expected)) != 0,
                                "link-foreign refuses SHF_LINK_ORDER input it can't order or bound", detail);
        }
        else
        {
            const int status = linked == 0 ? foreign_link_order_test_run(directory, executable, arena) : -1;
            char reported[256];
            snprintf(reported, sizeof(reported), "%s: link %d, status %d, expected %d", detail, linked, status, fixture->status);
            foreign_test_expect(tally, status == fixture->status, "SHF_LINK_ORDER tables follow their functions", reported);
            // Every path and lane count writes the same bytes.
            const String8 bytes = linked == 0 ? foreign_test_read(arena, executable) : (String8){ 0 };
            const String8 shared = linked == 0 && fixture->kind == FOREIGN_LINK_ORDER_TEST_SHARED ? foreign_test_read(arena, library) : (String8){ 0 };
            for (uint32_t k = 0; k < BUSTER_ARRAY_LENGTH(fixture->kept) && fixture->kept[k] != 0; k += 1)
            {
                uint64_t value = 0;
                foreign_test_expect(tally, foreign_test_symbol_value(bytes, fixture->kept[k], &value), "section GC keeps SHF_LINK_ORDER metadata with its code", detail);
            }
                        first = v == 0 ? bytes : first;
            first_library = v == 0 ? shared : first_library;
            foreign_test_expect(tally, bytes.pointer != 0 && first.pointer != 0 && first.length == bytes.length && memcmp(first.pointer, bytes.pointer, bytes.length) == 0,
                                "SHF_LINK_ORDER output is the same on every lane count", detail);
            foreign_test_expect(tally, first_library.length == shared.length && (shared.length == 0 || memcmp(first_library.pointer, shared.pointer, shared.length) == 0),
                                "SHF_LINK_ORDER shared library is the same on every lane count", detail);
        }
    }
    static const char* const linkers[] = { "ld.bfd", "ld.lld" };
    for (uint32_t i = 0; cross_check && i < BUSTER_ARRAY_LENGTH(linkers); i += 1)
    {
        ForeignTestPath executable;
        snprintf(executable, sizeof(executable), "%s/lo_oracle_%u", directory, i);
        const int expected = i == 0 ? fixture->bfd : fixture->lld;
        if (expected != BUSTER_FOREIGN_LINK_ORDER_TEST_UNRUN)
        {
            const int linked = foreign_link_order_test_link(directory, fixture, linkers[i], 0, 0, interpreter, executable, arena);
            const int status = linked == 0 ? foreign_link_order_test_run(directory, executable, arena) : -1;
            char detail[192];
            snprintf(detail, sizeof(detail), "%s, %s: link %d, status %d, expected %d", fixture->name, linkers[i], linked, status, expected);
            foreign_test_expect(tally, expected < 0 ? linked > 0 : status == expected, "external linker's SHF_LINK_ORDER result", detail);
        }
    }
    arena_pop_to(arena, saved);
}

bool foreign_link_order_test(const char* directory, Arena* arena, bool cross_check)
{
    ForeignTestTally tally = { .check = "foreign SHF_LINK_ORDER" };
    const uint64_t saved = arena->length;
    Runtime runtime;
    const bool found = runtime_discover(&runtime, RUNTIME_KIND_DYNAMIC) == RUNTIME_ERROR_NONE && runtime.loader_path.length != 0;
    foreign_test_expect(&tally, found, "find system loader for SHF_LINK_ORDER tests", 0);
    if (found && foreign_link_order_test_compile(&tally, directory))
    {
        for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(foreign_link_order_test_cases); i += 1)
        {
            foreign_link_order_test_case(&tally, directory, &foreign_link_order_test_cases[i], runtime.loader_path, cross_check, arena);
        }
    }
    runtime_release(&runtime);
    arena_pop_to(arena, saved);
    return foreign_test_report(&tally);
}
