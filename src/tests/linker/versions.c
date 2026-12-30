// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// test-foreign's check of the shared libraries' versions (#1590, ForeignCommand.library_versions, "Shared libraries'
// versions" in linker/resolve.c), on the resolution alone, by both paths and on 1, 2, 3 and 8 lanes, which must decide
// alike. clang builds the libraries with version scripts and without the C runtime: libA, whose foo is foo@V1 of libB.so
// (built against a libB of foo@@V1); libBs of foo@V1 alone (not its name's default) and of foo@@V2 alone; a libC of
// foo@@V1; and a library of another name, copied 40 times. Each line is fv_main.o, which calls libA's a_func, then the
// libraries under --as-needed, libA first and libB last:
//   - libA, libB of foo@V1: linked, libA needed, libB not (libA's DT_NEEDED names it, and the loader loads it);
//   - libA, libC, libB of foo@V1: linked, libC needed too, for libA's foo@V1, which binds to libC's;
//   - libA, the 40 copies, libC, libB of foo@V1: the same, libC the 42nd library on the line (the direct path takes 32);
//   - libA, libB of foo@@V2: refused, libA's foo@V1, which no library exports (FOREIGN_ERROR_LIBRARY_UNDEFINED);
//   - libA, libC, libB of foo@@V2: refused, libA's need of V1 of libB.so, which that libB doesn't define
//     (FOREIGN_ERROR_LIBRARY_VERSION);
//   - the last again without library_versions: linked, libC not needed, as link-foreign links it (GNU ld and lld too);
//   - libA alone: linked, its references unchecked, since its DT_NEEDED names a libB.so the link doesn't have.
// The unversioned cases (#2910) use libraries built without versions or dependencies, except where a case needs a
// DT_NEEDED entry. They check missing and weak references, exported executable definitions, providers needed only by
// libraries, their transitive closure, and the same command lines with library_versions off. The two-reference
// cases satisfy each reference in turn, so one must satisfy the first before an unsatisfied later reference, whatever
// order the system linker chose for the dynamic symbols.
// The helper archives distinguish retaining a provider from extracting its references: an unnecessary provider
// must not extract a conflicting member, and a member extracted after retention may satisfy foo while its own bar
// still keeps the provider as a regular-object root. Without bar, the provider stays too: GNU ld needed it when it came,
// with foo still undefined, before the member loaded (#4631), as a definition after it leaves it needed; lld drops it.

#include <tests/linker/versions.h>
#include <buster/base.h>
#include <buster/string.h>
#include <buster/arena.h>
#include <buster/linker/import.h>
#include <buster/linker/runtime.h>
#include <buster/linker/resolve.h>
#include <buster/linker/resolve_internal.h>
#include <tests/linker/resolve.h>
#include <tests/paths.h>
#include <tests/process.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#define BUSTER_FOREIGN_VERSIONS_TEST_COPIES 40

// Builds the fixtures in `directory`: false, with the tally told, if one doesn't build.
static bool foreign_versions_test_build(const char* directory, ForeignTestTally* tally)
{
    // A source, a version script ("" for none), a soname ("" for none), what to link against ("" for nothing) and the
    // output, each under the directory.
    static const char* const fixtures[][5] = {
        { "int foo(void) { return 1; }\n", "V1 { global: foo; local: *; };\n", "libB.so", "", "fv_old/libB.so" },
        { "int foo_v1(void) { return 11; }\n__asm__(\".symver foo_v1,foo@V1\");\n", "V1 { global: foo; local: *; };\n", "libB.so", "", "fv_v1only/libB.so" },
        { "int foo(void) { return 2; }\n", "V2 { global: foo; local: *; };\n", "libB.so", "", "fv_v2only/libB.so" },
        { "int foo(void) { return 11; }\n", "V1 { global: foo; local: *; };\n", "libC.so", "", "fv_c/libC.so" },
        { "int foo(void);\nint a_func(void) { return foo(); }\n", "", "libA.so", "fv_old/libB.so", "libfv_a.so" },
        { "int fv_filler(void) { return 3; }\n", "", "", "", "fv_filler.so" },
        { "int foo(void) { return 19; }\n", "", "libP.so", "", "libfv_p.so" },
        { "int foo(void);\nint a_func(void) { return foo(); }\n", "", "libU.so", "", "libfv_u.so" },
        { "int bar(void);\nint foo(void) { return bar(); }\n", "", "libChain.so", "", "libfv_chain.so" },
        { "int bar(void) { return 23; }\n", "", "libTail.so", "", "libfv_tail.so" },
        { "int foo(void) __attribute__((weak));\nint a_func(void) { return foo != 0 ? foo() : 0; }\n", "", "libWeak.so", "", "libfv_weak.so" },
        { "int foo(void);\nint bar(void);\nint a_func(void) { return foo() + bar(); }\n", "", "libTwo.so", "", "libfv_two.so" },
        { "int foo(void);\nint a_func(void) { return foo(); }\n", "", "libNeeded.so", "libfv_p.so", "libfv_needed.so" },
        { "int foo(void);\nint bar(void);\nint a_func(void) { return foo() + bar(); }\n", "", "libNeededTwo.so", "libfv_p.so", "libfv_needed_two.so" },
        { "int helper(void);\nint foo(void) { return helper(); }\nint bar(void) { return 61; }\n", "", "libHelper.so", "", "libfv_helper.so" },
        // libP.so by its soname's file, off the line, where GNU ld's DT_NEEDED search finds it through -rpath (#4325).
        { "int foo(void) { return 19; }\n", "", "libP.so", "", "fv_search/libP.so" },
        // A searched library's on-line as-needed provider, and the same library found by the search (#4952).
        { "int bar(void) { return 29; }\n", "", "libP2.so", "", "libfv_p2.so" },
        { "int bar(void) { return 29; }\n", "", "libP2.so", "", "fv_search/libP2.so" },
        { "int bar(void);\nint midfoo(void) { return bar(); }\n", "", "libMid.so", "libfv_p2.so", "fv_search/libMid.so" },
        { "int midfoo(void);\nint a_func(void) { return midfoo(); }\n", "", "libTop.so", "fv_search/libMid.so", "libfv_top.so" },
        // A libP.so without foo, for the -rpath-link-before--rpath cases (#4958).
        { "int fv_other(void) { return 1; }\n", "", "libP.so", "", "fv_search_bad/libP.so" },
    };
    static const char* const directories[] = { "fv_old", "fv_v1only", "fv_v2only", "fv_c", "fv_search", "fv_search_bad" };
    ForeignTestPath path;
    ForeignTestPath output;
    ForeignTestPath errors;
    snprintf(output, sizeof(output), "%s/fv_build.out", directory);
    snprintf(errors, sizeof(errors), "%s/fv_build.err", directory);
    bool result = true;
    for (uint32_t d = 0; d < BUSTER_ARRAY_LENGTH(directories); d += 1)
    {
        snprintf(path, sizeof(path), "%s/%s", directory, directories[d]);
        result = mkdir(path, 0755) == 0 && result;
    }
    for (uint32_t f = 0; result && f < BUSTER_ARRAY_LENGTH(fixtures); f += 1)
    {
        ForeignTestPath source;
        ForeignTestPath script;
        ForeignTestPath library;
        ForeignTestPath soname;
        ForeignTestPath against;
        snprintf(source, sizeof(source), "%s/fv_%u.c", directory, f);
        snprintf(script, sizeof(script), "%s/fv_%u.map", directory, f);
        snprintf(library, sizeof(library), "%s/%s", directory, fixtures[f][4]);
        snprintf(soname, sizeof(soname), "-Wl,-soname,%s", fixtures[f][2]);
        snprintf(against, sizeof(against), "%s/%s", directory, fixtures[f][3]);
        FILE* file = fopen(source, "w");
        bool written = file != 0 && fputs(fixtures[f][0], file) >= 0;
        written = file != 0 && fclose(file) == 0 && written;
        const bool scripted = fixtures[f][1][0] != 0;
        if (scripted)
        {
            file = fopen(script, "w");
            written = file != 0 && fputs(fixtures[f][1], file) >= 0 && written;
            written = file != 0 && fclose(file) == 0 && written;
        }
        snprintf(path, sizeof(path), "-Wl,--version-script=%s", script);
        char* arguments[16];
        uint32_t count = 0;
        arguments[count++] = (char*)BUSTER_TEST_CC;
        arguments[count++] = (char*)"-shared";
        arguments[count++] = (char*)"-fPIC";
        arguments[count++] = (char*)"-nostdlib";
        arguments[count++] = (char*)"-o";
        arguments[count++] = library;
        arguments[count++] = source;
        if (fixtures[f][2][0] != 0)
        {
            arguments[count++] = soname;
        }
        if (scripted)
        {
            arguments[count++] = path;
        }
        if (fixtures[f][3][0] != 0)
        {
            arguments[count++] = against;
        }
        arguments[count] = 0;
        const bool built = written && test_run(arguments, output, errors) == 0;
        foreign_test_expect(tally, built, "build a shared library fixture", library);
        result = built && result;
    }
    for (uint32_t c = 0; result && c < BUSTER_FOREIGN_VERSIONS_TEST_COPIES; c += 1)
    {
        ForeignTestPath from;
        snprintf(from, sizeof(from), "%s/fv_filler.so", directory);
        snprintf(path, sizeof(path), "%s/fv_filler_%u.so", directory, c);
        char* arguments[] = { (char*)"cp", from, path, 0 };
        result = test_run(arguments, output, errors) == 0;
        foreign_test_expect(tally, result, "copy the library of another name", path);
    }
    static const char* const objects[][2] = {
        { "fv_main", "int a_func(void);\nint fv_main(void) { return a_func(); }\n" },
        { "fv_unused", "int fv_main(void) { return 0; }\n" },
        { "fv_defined", "int foo(void) { return 31; }\n" },
        { "fv_weak", "__attribute__((weak)) int foo(void) { return 37; }\n" },
        { "fv_protected", "__attribute__((visibility(\"protected\"))) int foo(void) { return 41; }\n" },
        { "fv_hidden", "__attribute__((visibility(\"hidden\"))) int foo(void) { return 43; }\n" },
        { "fv_internal", "__attribute__((visibility(\"internal\"))) int foo(void) { return 47; }\n" },
        // The resolution checks an absolute symbol's binding, without executing it as a function.
        { "fv_absolute", "__asm__(\".globl foo\\n.set foo,53\");\n" },
        { "fv_bar", "int bar(void) { return 59; }\n" },
        { "fv_helper_duplicate", "int helper(void) { return 67; }\nint fv_main(void) { return 71; }\n" },
        { "fv_helper_bar", "int bar(void);\nint helper(void) { return bar(); }\nint foo(void) { return 73; }\n" },
        { "fv_helper_plain", "int helper(void) { return 79; }\nint foo(void) { return 83; }\n" },
    };
    for (uint32_t o = 0; result && o < BUSTER_ARRAY_LENGTH(objects); o += 1)
    {
        ForeignTestPath source;
        ForeignTestPath object;
        snprintf(source, sizeof(source), "%s/%s.c", directory, objects[o][0]);
        snprintf(object, sizeof(object), "%s/%s.o", directory, objects[o][0]);
        FILE* file = fopen(source, "w");
        bool written = file != 0 && fputs(objects[o][1], file) >= 0;
        written = file != 0 && fclose(file) == 0 && written;
        char* arguments[] = { (char*)BUSTER_TEST_CC, (char*)"-c", (char*)"-fPIC", source, (char*)"-o", object, 0 };
        result = written && test_run(arguments, output, errors) == 0;
        foreign_test_expect(tally, result, "compile the program's object", source);
    }
    static const char* const archives[] = { "fv_defined", "fv_helper_duplicate", "fv_helper_bar", "fv_helper_plain" };
    for (uint32_t a = 0; result && a < BUSTER_ARRAY_LENGTH(archives); a += 1)
    {
        ForeignTestPath archive;
        ForeignTestPath object;
        snprintf(archive, sizeof(archive), "%s/lib%s.a", directory, archives[a]);
        snprintf(object, sizeof(object), "%s/%s.o", directory, archives[a]);
        char* arguments[] = { (char*)"ar", (char*)"rcs", archive, object, 0 };
        result = test_run(arguments, output, errors) == 0;
        foreign_test_expect(tally, result, "archive the executable's definition", archive);
    }
    return result;
}

// What a resolution decided that the cases check: its failure, and the libraries needed, a character each ('1' or
// '0'), from the first.
typedef struct ForeignVersionsTestOutcome ForeignVersionsTestOutcome;
struct ForeignVersionsTestOutcome
{
    ForeignError error;
    uint32_t library;
    uint32_t provider;
    uint32_t members;
    bool foo_from_member;
    char reference[64];
    char needed[BUSTER_FOREIGN_VERSIONS_TEST_COPIES + 8];
};

static ForeignVersionsTestOutcome foreign_versions_test_outcome(const Foreign* foreign)
{
    ForeignVersionsTestOutcome result = {
        .error = foreign->failure.error,
        .library = foreign->failure.error == FOREIGN_ERROR_NONE ? 0 : foreign->failure.library,
        .provider = foreign->failure.error == FOREIGN_ERROR_LIBRARY_VERSION ? foreign->failure.provider : 0,
    };
    if (foreign->failure.error == FOREIGN_ERROR_LIBRARY_UNDEFINED)
    {
        // A library GNU ld's search loaded off the line (Foreign.searched) comes past the line's.
        const uint32_t l = foreign->failure.library;
        const ForeignLibrary* library = l < foreign->library_count ? &foreign->libraries[l] : &foreign->searched[l - foreign->library_count];
        const ImportReferences* references = &library->library.references;
        const String8 version = library->versions.reference_versions[foreign->failure.reference];
        snprintf(result.reference, sizeof(result.reference), "%.*s%s%.*s", (int)references->length[foreign->failure.reference],
                 (const char*)references->name[foreign->failure.reference], version.length != 0 ? "@" : "", (int)version.length,
                 version.length != 0 ? version.pointer : "");
    }
    else if (foreign->failure.error == FOREIGN_ERROR_LIBRARY_VERSION)
    {
        const String8 version = foreign->libraries[foreign->failure.library].versions.needs.name[foreign->failure.reference];
        snprintf(result.reference, sizeof(result.reference), "%.*s", (int)version.length, version.pointer);
    }
    for (uint32_t l = 0; foreign->failure.error == FOREIGN_ERROR_NONE && l < foreign->library_count && l + 1 < sizeof(result.needed); l += 1)
    {
        result.needed[l] = foreign->libraries[l].needed ? '1' : '0';
    }
    if (foreign->failure.error == FOREIGN_ERROR_NONE)
    {
        for (uint32_t o = 0; o < foreign->object_count; o += 1)
        {
            result.members += foreign->objects[o].member != 0 ? 1 : 0;
        }
        const uint32_t found = foreign_test_name(foreign, "foo");
        const uint8_t resolution = found != 0 ? foreign->names.resolution[found - 1] : FOREIGN_RESOLUTION_UNDEFINED;
        const bool defined = resolution == FOREIGN_RESOLUTION_STRONG || resolution == FOREIGN_RESOLUTION_COMMON || resolution == FOREIGN_RESOLUTION_WEAK;
        if (defined)
        {
            const uint32_t object = foreign_symbol_object(foreign, foreign->names.symbol[found - 1]);
            result.foo_from_member = foreign->objects[object].member != 0;
        }
    }
    return result;
}

static void foreign_versions_test_unversioned(const char* directory, Arena* arena, ForeignTestTally* tally)
{
    static const struct
    {
        const char* name;
        // An object other than fv_main.o, or an additional definition; the latter may be an archive.
        const char* object;
        const char* definition;
        bool definition_after;
        const char* libraries[3];
        // An archive after the libraries, whose member cannot load for foo while a preceding library exports it.
        const char* archive;
        bool unchecked;
        // -rpath's directory under the test's, or 0 for none (ForeignCommand.runpath).
        const char* runpath;
        // -rpath-link's directory under the test's, or 0 for none (ForeignCommand.rpath_link).
        const char* rpath_link;
        ForeignError error;
        uint32_t library;
        const char* reference;
        const char* needed;
        uint32_t members;
        bool foo_from_member;
    } cases[] = {
        {
            .name = "a strong unversioned reference with no definition: refused",
            .libraries = { "libfv_u.so" },
            .error = FOREIGN_ERROR_LIBRARY_UNDEFINED,
            .reference = "foo",
        },
        {
            .name = "the unresolved reference without library_versions: left to the loader",
            .libraries = { "libfv_u.so" },
            .unchecked = true,
            .needed = "1",
        },
        {
            .name = "an unversioned reference retains its as-needed provider",
            .libraries = { "libfv_u.so", "libfv_p.so" },
            .needed = "11",
        },
        {
            .name = "the same without library_versions: the provider remains unneeded",
            .libraries = { "libfv_u.so", "libfv_p.so" },
            .unchecked = true,
            .needed = "10",
        },
        {
            .name = "an unneeded library's missing reference is unchecked",
            .object = "fv_unused.o",
            .libraries = { "libfv_u.so" },
            .needed = "0",
        },
        {
            .name = "a weak unversioned reference may stay undefined",
            .libraries = { "libfv_weak.so" },
            .needed = "1",
        },
        {
            .name = "a weak unversioned reference does not retain a provider",
            .libraries = { "libfv_weak.so", "libfv_p.so" },
            .needed = "10",
        },
        {
            .name = "a default versioned export satisfies an unversioned reference",
            .libraries = { "libfv_u.so", "fv_c/libC.so" },
            .needed = "11",
        },
        {
            .name = "a nondefault versioned export does not satisfy an unversioned reference",
            .libraries = { "libfv_u.so", "fv_v1only/libB.so" },
            .error = FOREIGN_ERROR_LIBRARY_UNDEFINED,
            .reference = "foo",
        },
        {
            .name = "the referring library's own DT_NEEDED keeps its provider off the output",
            .libraries = { "libfv_needed.so", "libfv_p.so" },
            .needed = "10",
        },
        // GNU ld's DT_NEEDED search (#4325) finds no libP.so here, warns, and refuses the reference all the same.
        {
            .name = "a DT_NEEDED dependency no search finds leaves the missing reference an error",
            .libraries = { "libfv_needed.so" },
            .error = FOREIGN_ERROR_LIBRARY_UNDEFINED,
            .reference = "foo",
        },
        {
            .name = "a missing dependency exempts no reference",
            .libraries = { "libfv_needed_two.so" },
            .error = FOREIGN_ERROR_LIBRARY_UNDEFINED,
            .reference = "foo",
        },
        {
            .name = "a DT_NEEDED dependency the search finds through -rpath provides the reference",
            .libraries = { "libfv_needed.so" },
            .runpath = "fv_search",
            .needed = "1",
        },
        {
            .name = "a DT_NEEDED dependency the search finds through -rpath-link provides the reference (#4958)",
            .libraries = { "libfv_needed.so" },
            .rpath_link = "fv_search",
            .needed = "1",
        },
        {
            .name = "-rpath-link's foo-less copy taken first leaves the reference an error (#4958)",
            .libraries = { "libfv_needed.so" },
            .runpath = "fv_search",
            .rpath_link = "fv_search_bad",
            .error = FOREIGN_ERROR_LIBRARY_UNDEFINED,
            .reference = "foo",
        },
        {
            .name = "-rpath-link's provider found before -rpath's foo-less copy: linked (#4958)",
            .libraries = { "libfv_needed.so" },
            .runpath = "fv_search_bad",
            .rpath_link = "fv_search",
            .needed = "1",
        },
        {
            .name = "a dependency the search finds leaves a name it lacks an error",
            .libraries = { "libfv_needed_two.so" },
            .runpath = "fv_search",
            .error = FOREIGN_ERROR_LIBRARY_UNDEFINED,
            .reference = "bar",
        },
        {
            .name = "a searched library's reference to the on-line as-needed library it names: linked (#4952)",
            .libraries = { "libfv_p2.so", "libfv_top.so" },
            .runpath = "fv_search",
            .needed = "01",
        },
        {
            .name = "the same reference to a library the search finds by the same name: linked",
            .libraries = { "libfv_top.so" },
            .runpath = "fv_search",
            .needed = "1",
        },
        {
            .name = "a searched library no search finds leaves its referrer's reference an error",
            .libraries = { "libfv_top.so" },
            .error = FOREIGN_ERROR_LIBRARY_UNDEFINED,
            .reference = "midfoo",
        },
        {
            .name = "a present DT_NEEDED dependency leaves an unrelated missing reference an error",
            .libraries = { "libfv_needed_two.so", "libfv_p.so" },
            .error = FOREIGN_ERROR_LIBRARY_UNDEFINED,
            .reference = "bar",
        },
        {
            .name = "an executable definition satisfies an otherwise missing library reference",
            .definition = "fv_defined.o",
            .libraries = { "libfv_u.so" },
            .needed = "1",
        },
        {
            .name = "an executable definition suppresses an unnecessary as-needed provider",
            .definition = "fv_defined.o",
            .libraries = { "libfv_u.so", "libfv_p.so" },
            .needed = "10",
        },
        {
            .name = "a weak executable definition suppresses an unnecessary provider",
            .definition = "fv_weak.o",
            .libraries = { "libfv_u.so", "libfv_p.so" },
            .needed = "10",
        },
        {
            .name = "a protected executable definition suppresses an unnecessary provider",
            .definition = "fv_protected.o",
            .libraries = { "libfv_u.so", "libfv_p.so" },
            .needed = "10",
        },
        {
            .name = "an absolute executable definition suppresses an unnecessary provider",
            .definition = "fv_absolute.o",
            .libraries = { "libfv_u.so", "libfv_p.so" },
            .needed = "10",
        },
        {
            .name = "a hidden executable definition cannot satisfy the missing library reference",
            .definition = "fv_hidden.o",
            .libraries = { "libfv_u.so" },
            .error = FOREIGN_ERROR_LIBRARY_UNDEFINED,
            .reference = "foo",
        },
        {
            .name = "a hidden executable definition leaves the library's provider needed",
            .definition = "fv_hidden.o",
            .libraries = { "libfv_u.so", "libfv_p.so" },
            .needed = "11",
        },
        {
            .name = "an internal executable definition cannot satisfy the missing library reference",
            .definition = "fv_internal.o",
            .libraries = { "libfv_u.so" },
            .error = FOREIGN_ERROR_LIBRARY_UNDEFINED,
            .reference = "foo",
        },
        {
            .name = "an internal executable definition leaves the library's provider needed",
            .definition = "fv_internal.o",
            .libraries = { "libfv_u.so", "libfv_p.so" },
            .needed = "11",
        },
        {
            .name = "an executable foo leaves the library's other reference, bar, undefined",
            .definition = "fv_defined.o",
            .libraries = { "libfv_two.so" },
            .error = FOREIGN_ERROR_LIBRARY_UNDEFINED,
            .reference = "bar",
        },
        {
            .name = "an executable bar leaves the library's other reference, foo, undefined",
            .definition = "fv_bar.o",
            .libraries = { "libfv_two.so" },
            .error = FOREIGN_ERROR_LIBRARY_UNDEFINED,
            .reference = "foo",
        },
        {
            .name = "a retained provider's own provider is retained transitively",
            .libraries = { "libfv_u.so", "libfv_chain.so", "libfv_tail.so" },
            .needed = "111",
        },
        {
            .name = "transitive providers before their referring libraries are retained",
            .libraries = { "libfv_tail.so", "libfv_chain.so", "libfv_u.so" },
            .needed = "111",
        },
        {
            .name = "a newly retained provider's missing reference is checked",
            .libraries = { "libfv_u.so", "libfv_chain.so" },
            .error = FOREIGN_ERROR_LIBRARY_UNDEFINED,
            .library = 1,
            .reference = "bar",
        },
        {
            .name = "an executable definition suppresses a provider with a missing reference",
            .definition = "fv_defined.o",
            .libraries = { "libfv_u.so", "libfv_chain.so" },
            .needed = "10",
        },
        {
            .name = "an executable definition suppresses a whole otherwise-needed provider chain",
            .definition = "fv_defined.o",
            .libraries = { "libfv_u.so", "libfv_chain.so", "libfv_tail.so" },
            .needed = "100",
        },
        {
            .name = "an archive's extracted definition satisfies a missing library reference",
            .definition = "libfv_defined.a",
            .libraries = { "libfv_u.so" },
            .needed = "1",
            .members = 1,
            .foo_from_member = true,
        },
        {
            .name = "an archive's extracted definition suppresses an unnecessary provider",
            .definition = "libfv_defined.a",
            .libraries = { "libfv_u.so", "libfv_p.so" },
            .needed = "10",
            .members = 1,
            .foo_from_member = true,
        },
        {
            .name = "an executable definition after the provider leaves it needed, as GNU ld needs it when it comes (#4631)",
            .definition = "fv_defined.o",
            .definition_after = true,
            .libraries = { "libfv_u.so", "libfv_p.so" },
            .needed = "11",
        },
        {
            .name = "an unnecessary provider cannot extract a conflicting archive member",
            .definition = "fv_defined.o",
            .libraries = { "libfv_u.so", "libfv_helper.so" },
            .archive = "libfv_helper_duplicate.a",
            .needed = "10",
        },
        {
            .name = "a late member satisfies foo but its bar reference keeps the provider a regular root",
            .libraries = { "libfv_u.so", "libfv_helper.so" },
            .archive = "libfv_helper_bar.a",
            .needed = "11",
            .members = 1,
            .foo_from_member = true,
        },
        {
            .name = "a late member satisfying foo without bar leaves the provider needed, as GNU ld needs it when it comes (#4631)",
            .libraries = { "libfv_u.so", "libfv_helper.so" },
            .archive = "libfv_helper_plain.a",
            .needed = "11",
            .members = 1,
            .foo_from_member = true,
        },
    };
    for (uint32_t k = 0; k < BUSTER_ARRAY_LENGTH(cases); k += 1)
    {
        const uint64_t mark = arena->length;
        char* line[7];
        uint32_t count = 0;
        line[count++] = foreign_test_path(directory, cases[k].object != 0 ? cases[k].object : "fv_main.o", arena);
        if (cases[k].definition != 0 && !cases[k].definition_after)
        {
            line[count++] = foreign_test_path(directory, cases[k].definition, arena);
        }
        line[count++] = (char*)"--as-needed";
        for (uint32_t l = 0; l < BUSTER_ARRAY_LENGTH(cases[k].libraries) && cases[k].libraries[l] != 0; l += 1)
        {
            line[count++] = foreign_test_path(directory, cases[k].libraries[l], arena);
        }
        if (cases[k].definition != 0 && cases[k].definition_after)
        {
            line[count++] = foreign_test_path(directory, cases[k].definition, arena);
        }
        if (cases[k].archive != 0)
        {
            line[count++] = foreign_test_path(directory, cases[k].archive, arena);
        }
        bool ready = true;
        for (uint32_t a = 0; a < count; a += 1)
        {
            ready = ready && line[a] != 0;
        }
        ForeignCommand command = { 0 };
        ready = ready && foreign_test_command(&command, line, count, arena);
        foreign_test_expect(tally, ready, "prepare the unversioned command", cases[k].name);
        command.library_versions = !cases[k].unchecked;
        command.partition_records = BUSTER_FOREIGN_TEST_PARTITION_RECORDS;
        char* runpath = cases[k].runpath != 0 ? foreign_test_path(directory, cases[k].runpath, arena) : 0;
        command.runpath = runpath != 0 ? (String8){ .pointer = runpath, .length = strlen(runpath) } : (String8){ 0 };
        char* rpath_link = cases[k].rpath_link != 0 ? foreign_test_path(directory, cases[k].rpath_link, arena) : 0;
        command.rpath_link = rpath_link != 0 ? (String8){ .pointer = rpath_link, .length = strlen(rpath_link) } : (String8){ 0 };
        for (uint32_t path = 0; ready && path < 2; path += 1)
        {
            for (uint32_t l = 0; l < BUSTER_ARRAY_LENGTH(foreign_test_lanes); l += 1)
            {
                Foreign foreign;
                foreign_run(&foreign, &command, foreign_test_lanes[l], 0);
                const ForeignVersionsTestOutcome outcome = foreign_versions_test_outcome(&foreign);
                foreign_release(&foreign);
                const bool failed = cases[k].error != FOREIGN_ERROR_NONE;
                const bool right = outcome.error == cases[k].error && (failed ? outcome.library == cases[k].library && strcmp(outcome.reference, cases[k].reference) == 0
                                                                             : strcmp(outcome.needed, cases[k].needed) == 0 && outcome.members == cases[k].members &&
                                                                                   outcome.foo_from_member == cases[k].foo_from_member);
                ForeignTestPath detail;
                snprintf(detail, sizeof(detail), "%s, %s, %u lanes: error %u, library %u, reference \"%s\", needed \"%s\", members %u, foo from member %u", cases[k].name,
                         path == 0 ? "exact" : "vector", foreign_test_lanes[l], (unsigned)outcome.error, outcome.library, outcome.reference, outcome.needed,
                         outcome.members, outcome.foo_from_member ? 1u : 0u);
                foreign_test_expect(tally, right, "the resolution's unversioned references", detail);
            }
        }
        arena_pop_to(arena, mark);
    }
}

bool foreign_versions_test(const char* directory, Arena* arena)
{
    ForeignTestTally tally = { .check = "foreign shared libraries' versions" };
    // The line's libraries after libA: the copies (BUSTER_FOREIGN_VERSIONS_TEST_COPIES of them, or none), libC or not,
    // and the libB; whether the versions are checked; and the outcome expected: the failure, its library, its
    // reference (name@version) or need (version) and provider, or the libraries needed.
    static const struct
    {
        const char* name;
        bool copies;
        bool c;
        // The libB's directory, or 0 for none on the line.
        const char* b;
        bool checked;
        ForeignError error;
        const char* reference;
        const char* needed;
    } cases[] = {
        { "libA's foo@V1, a libB of foo@V1 alone: linked, libB not kept", false, false, "fv_v1only", true, FOREIGN_ERROR_NONE, "", "10" },
        { "libA's foo@V1, libC's foo@@V1, a libB of foo@V1 alone: libC kept for it", false, true, "fv_v1only", true, FOREIGN_ERROR_NONE, "", "110" },
        { "libA's foo@V1, 40 libraries, libC's foo@@V1, a libB of foo@V1 alone: libC kept", true, true, "fv_v1only", true, FOREIGN_ERROR_NONE, "", 0 },
        { "libA's foo@V1, a libB of foo@@V2 alone: refused", false, false, "fv_v2only", true, FOREIGN_ERROR_LIBRARY_UNDEFINED, "foo@V1", 0 },
        { "libA's foo@V1, libC's foo@@V1, a libB of foo@@V2 alone, which lacks V1: refused", false, true, "fv_v2only", true, FOREIGN_ERROR_LIBRARY_VERSION, "V1", 0 },
        { "the same without library_versions: linked, as link-foreign links it", false, true, "fv_v2only", false, FOREIGN_ERROR_NONE, "", "100" },
        // GNU ld's DT_NEEDED search finds no libB.so (#4325): refused, as GNU ld refuses it.
        { "libA's foo@V1 without a libB on the line or found: refused", false, false, 0, true, FOREIGN_ERROR_LIBRARY_UNDEFINED, "foo@V1", 0 },
    };
    ForeignTestPath detail;
    char copies_needed[BUSTER_FOREIGN_VERSIONS_TEST_COPIES + 8] = { 0 };
    copies_needed[0] = '1';
    for (uint32_t c = 0; c < BUSTER_FOREIGN_VERSIONS_TEST_COPIES; c += 1)
    {
        copies_needed[c + 1] = '0';
    }
    copies_needed[BUSTER_FOREIGN_VERSIONS_TEST_COPIES + 1] = '1';
    copies_needed[BUSTER_FOREIGN_VERSIONS_TEST_COPIES + 2] = '0';
    const bool built = foreign_versions_test_build(directory, &tally);
    for (uint32_t k = 0; built && k < BUSTER_ARRAY_LENGTH(cases); k += 1)
    {
        const uint64_t mark = arena->length;
        char* line[BUSTER_FOREIGN_VERSIONS_TEST_COPIES + 8];
        uint32_t count = 0;
        line[count++] = foreign_test_path(directory, "fv_main.o", arena);
        line[count++] = (char*)"--as-needed";
        line[count++] = foreign_test_path(directory, "libfv_a.so", arena);
        for (uint32_t c = 0; cases[k].copies && c < BUSTER_FOREIGN_VERSIONS_TEST_COPIES; c += 1)
        {
            char name[64];
            snprintf(name, sizeof(name), "fv_filler_%u.so", c);
            line[count++] = foreign_test_path(directory, name, arena);
        }
        if (cases[k].c)
        {
            line[count++] = foreign_test_path(directory, "fv_c/libC.so", arena);
        }
        if (cases[k].b != 0)
        {
            char b[64];
            snprintf(b, sizeof(b), "%s/libB.so", cases[k].b);
            line[count++] = foreign_test_path(directory, b, arena);
        }
        bool ready = true;
        for (uint32_t a = 0; a < count; a += 1)
        {
            ready = ready && line[a] != 0;
        }
        ForeignCommand command = { 0 };
        ready = ready && foreign_test_command(&command, line, count, arena);
        foreign_test_expect(&tally, ready, "prepare the command", cases[k].name);
        command.library_versions = cases[k].checked;
        command.partition_records = BUSTER_FOREIGN_TEST_PARTITION_RECORDS;
        // The library a failure is about: libA, first; the provider, the libB, last.
        const uint32_t libraries = count - 2;
        const char* needed = cases[k].needed != 0 ? cases[k].needed : copies_needed;
        for (uint32_t path = 0; ready && path < 2; path += 1)
        {
            for (uint32_t l = 0; l < BUSTER_ARRAY_LENGTH(foreign_test_lanes); l += 1)
            {
                Foreign foreign;
                foreign_run(&foreign, &command, foreign_test_lanes[l], 0);
                const ForeignVersionsTestOutcome outcome = foreign_versions_test_outcome(&foreign);
                foreign_release(&foreign);
                const bool failed = cases[k].error != FOREIGN_ERROR_NONE;
                const bool right = outcome.error == cases[k].error && (failed ? outcome.library == 0 && strcmp(outcome.reference, cases[k].reference) == 0 &&
                                                                                    (cases[k].error != FOREIGN_ERROR_LIBRARY_VERSION || outcome.provider == libraries - 1)
                                                                              : strcmp(outcome.needed, needed) == 0);
                snprintf(detail, sizeof(detail), "%s, %s, %u lanes: error %u, library %u, provider %u, reference \"%s\", needed \"%s\"", cases[k].name,
                         path == 0 ? "exact" : "vector", foreign_test_lanes[l], (unsigned)outcome.error, outcome.library, outcome.provider, outcome.reference, outcome.needed);
                foreign_test_expect(&tally, right, "the resolution's versions", detail);
            }
        }
        arena_pop_to(arena, mark);
    }
    if (built)
    {
        foreign_versions_test_unversioned(directory, arena, &tally);
    }
    return foreign_test_report(&tally);
}
