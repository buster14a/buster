// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Included by bind_test.c. The fake GCC tree makes search precedence independent of the host distribution; real
// imports cover its installed runtimes. Every search check goes through runtime_libraries_import, the production
// entry point, rather than a copy of its static search. --cross-check also compiles the original issue's shapes
// without -L, cold and with a cached runtime, through both driver paths and Clang, and checks the independently
// expected output.

static String8 bind_test_gcc_string(const char* text)
{
    return (String8){ .pointer = (char*)text, .length = strlen(text) };
}

static bool bind_test_gcc_same_file(const char* a, const char* b)
{
    struct stat first;
    struct stat second;
    return stat(a, &first) == 0 && stat(b, &second) == 0 && first.st_dev == second.st_dev && first.st_ino == second.st_ino;
}

// Imports `name` through the production entry point and copies the path it found into `path`, NUL-terminated. The
// caller releases `libraries`.
static RuntimeError bind_test_gcc_import(const Runtime* runtime, const char* name, const String8* directories, uint32_t directory_count,
                                         RuntimeLibraries* libraries, char* path, uint64_t path_bytes)
{
    const String8 name_string = bind_test_gcc_string(name);
    const RuntimeError error = runtime_libraries_import(libraries, runtime, &name_string, 1, directories, directory_count);
    const String8 found = error == RUNTIME_ERROR_NONE && libraries->count != 0 ? libraries->paths[0] : (String8){ 0 };
    const uint64_t length = found.length < path_bytes - 1 ? found.length : path_bytes - 1;
    if (found.pointer != 0)
    {
        memcpy(path, found.pointer, length);
    }
    path[length] = 0;
    return error;
}

static void bind_test_gcc_search(BindTestTally* tally, const Runtime* runtime, const char* root)
{
    static const char* const suffixes[] = {
        "/user1",
        "/user2",
        "/lib",
        "/lib/gcc",
        "/lib/gcc/x86_64-linux-gnu",
        "/lib/gcc/x86_64-linux-gnu/99",
        "/lib64",
    };
    char places[BUSTER_ARRAY_LENGTH(suffixes)][BUSTER_RUNTIME_PATH_BYTES];
    bool made = true;
    for (uint32_t d = 0; d < BUSTER_ARRAY_LENGTH(suffixes); d += 1)
    {
        const int length = snprintf(places[d], sizeof(places[d]), "%s%s", root, suffixes[d]);
        made = made && length > 0 && (uint64_t)length < sizeof(places[d]) && mkdir(places[d], 0700) == 0;
    }
    bind_test_expect(tally, made, "fake GCC installation created", 0);
    Runtime selected = *runtime;
    selected.gcc_directory = bind_test_gcc_string(places[5]);
    const String8 directories[] = { bind_test_gcc_string(places[0]), bind_test_gcc_string(places[1]) };
    // The expected order, from clang's -print-search-dirs for the GCC installation: the -L directories, the selected
    // GCC installation, its ../../../../lib64 sibling, then the system directories. The other GCC-relative paths are
    // deliberately absent (see runtime.c).
    static const uint32_t order[] = { 0, 1, 5, 6 };
    char files[BUSTER_ARRAY_LENGTH(order)][BUSTER_RUNTIME_PATH_BYTES];
    Arena arena = arena_reserve(1u << 20);
    const BindTestLibraryFile order_file = {
        .name = "buster_1119_order",
        .soname = "libbuster_1119_order.so.1",
        .export = "buster_order_marker",
    };
    for (uint32_t f = 0; made && arena.base != 0 && f < BUSTER_ARRAY_LENGTH(order); f += 1)
    {
        const int length = snprintf(files[f], sizeof(files[f]), "%s/libbuster_1119_order.so", places[order[f]]);
        made = length > 0 && (uint64_t)length < sizeof(files[f]) && bind_test_write_library(places[order[f]], &order_file, &arena);
    }
    bind_test_expect(tally, made && arena.base != 0, "search candidates created", 0);
    // A nonempty archive is what the -l search refuses; an empty one adds nothing.
    static const char archive_bytes[] = "!<arch>\n/               0           0     0     644     4         `\n\0\0\0\0";
    char path[BUSTER_RUNTIME_PATH_BYTES];
    char archive_path[BUSTER_RUNTIME_PATH_BYTES];
    snprintf(archive_path, sizeof(archive_path), "%s/libbuster_1119_order.a", places[0]);
    bool ready = made && bind_test_write_file(archive_path, archive_bytes, sizeof(archive_bytes) - 1);
    RuntimeLibraries libraries = { 0 };
    RuntimeError error = ready ? bind_test_gcc_import(&selected, order_file.name, directories, 2, &libraries, path, sizeof(path)) : RUNTIME_ERROR_FILE;
    bind_test_expect(tally, error == RUNTIME_ERROR_NONE && libraries.count == 1 && bind_test_gcc_same_file(path, files[0]),
                     "same-directory shared library before archive", 0);
    runtime_libraries_release(&libraries);
    Runtime static_selected = selected;
    static_selected.kind = RUNTIME_KIND_STATIC;
    libraries = (RuntimeLibraries){ 0 };
    error = ready ? bind_test_gcc_import(&static_selected, order_file.name, directories, 2, &libraries, path, sizeof(path)) : RUNTIME_ERROR_FILE;
    bind_test_expect(tally, error == RUNTIME_ERROR_ARCHIVE && libraries.count == 0, "static output skips the shared library", 0);
    runtime_libraries_release(&libraries);
    ready = ready && unlink(files[0]) == 0;
    libraries = (RuntimeLibraries){ 0 };
    error = ready ? bind_test_gcc_import(&selected, order_file.name, directories, 2, &libraries, path, sizeof(path)) : RUNTIME_ERROR_FILE;
    bind_test_expect(tally, error == RUNTIME_ERROR_ARCHIVE && libraries.count == 0, "earlier -L archive before later shared libraries", 0);
    runtime_libraries_release(&libraries);
    ready = ready && unlink(archive_path) == 0;
    for (uint32_t f = 1; ready && f < BUSTER_ARRAY_LENGTH(order); f += 1)
    {
        libraries = (RuntimeLibraries){ 0 };
        error = bind_test_gcc_import(&selected, order_file.name, directories, 2, &libraries, path, sizeof(path));
        bind_test_expect(tally, error == RUNTIME_ERROR_NONE && libraries.count == 1 && bind_test_gcc_same_file(path, files[f]),
                         "user, GCC and relative directories in order", f);
        runtime_libraries_release(&libraries);
        ready = unlink(files[f]) == 0;
    }
    libraries = (RuntimeLibraries){ 0 };
    error = ready ? bind_test_gcc_import(&selected, order_file.name, directories, 2, &libraries, path, sizeof(path)) : RUNTIME_ERROR_FILE;
    bind_test_expect(tally, error == RUNTIME_ERROR_MISSING && libraries.count == 0, "missing name stays missing", 0);
    runtime_libraries_release(&libraries);
    libraries = (RuntimeLibraries){ 0 };
    error = bind_test_gcc_import(&selected, "m", 0, 0, &libraries, path, sizeof(path));
    bind_test_expect(tally, error == RUNTIME_ERROR_NONE && libraries.count != 0, "system library fallback retained", 0);
    runtime_libraries_release(&libraries);
    selected.gcc_directory = (String8){ 0 };
    libraries = (RuntimeLibraries){ 0 };
    error = bind_test_gcc_import(&selected, order_file.name, 0, 0, &libraries, path, sizeof(path));
    bind_test_expect(tally, error == RUNTIME_ERROR_MISSING && libraries.count == 0, "empty GCC installation is not a directory", 0);
    runtime_libraries_release(&libraries);
    selected.gcc_directory = (String8){ .pointer = "x", .length = UINT64_MAX };
    libraries = (RuntimeLibraries){ 0 };
    error = bind_test_gcc_import(&selected, order_file.name, 0, 0, &libraries, path, sizeof(path));
    bind_test_expect(tally, error == RUNTIME_ERROR_MISSING && libraries.count == 0, "oversized slices are not truncated or read", 0);
    runtime_libraries_release(&libraries);

    selected.gcc_directory = bind_test_gcc_string(places[5]);
    const BindTestLibraryFile file = {
        .name = "buster_1119_only",
        .soname = "libbuster_1119_only.so.1",
        .export = "buster_gcc_marker",
    };
    ready = made && arena.base != 0 && bind_test_write_library(places[5], &file, &arena);
    bind_test_expect(tally, ready, "GCC-only ELF library created", 0);
    char only_path[BUSTER_RUNTIME_PATH_BYTES];
    snprintf(only_path, sizeof(only_path), "%s/lib%s.so", places[5], file.name);
    libraries = (RuntimeLibraries){ 0 };
    error = ready ? bind_test_gcc_import(&selected, file.name, 0, 0, &libraries, path, sizeof(path)) : RUNTIME_ERROR_FILE;
    bind_test_expect(tally, error == RUNTIME_ERROR_NONE && libraries.count == 1 && bind_test_gcc_same_file(path, only_path),
                     "GCC-only library imported without -L", 0);
    runtime_libraries_release(&libraries);

    char script[BUSTER_RUNTIME_PATH_BYTES];
    snprintf(script, sizeof(script), "%s/libbuster_1119_script.so", places[5]);
    static const char body[] = "GROUP ( libbuster_1119_only.so -lgcc )\n";
    snprintf(archive_path, sizeof(archive_path), "%s/libgcc.a", places[5]);
    ready = ready && bind_test_write_file(script, body, sizeof(body) - 1) && symlink(runtime->archives[0].path.pointer, archive_path) == 0;
    bind_test_expect(tally, ready, "GCC-style relative shared library and -lgcc script created", 0);
    const String8 script_name = bind_test_gcc_string("buster_1119_script");
    libraries = (RuntimeLibraries){ 0 };
    error = ready ? runtime_libraries_import(&libraries, &selected, &script_name, 1, 0, 0) : RUNTIME_ERROR_FILE;
    bind_test_expect(tally, error == RUNTIME_ERROR_NONE && libraries.count == 1, "script reuses exactly the selected libgcc archive", 0);
    runtime_libraries_release(&libraries);
    // libgcc.a is not required to occupy archives[0]. A decoy there must not hide the imported archive.
    Runtime reordered = selected;
    reordered.archives[1] = selected.archives[0];
    reordered.archives[0].path = bind_test_gcc_string("decoy.a");
    reordered.archive_count = 2;
    libraries = (RuntimeLibraries){ 0 };
    error = ready ? runtime_libraries_import(&libraries, &reordered, &script_name, 1, 0, 0) : RUNTIME_ERROR_FILE;
    bind_test_expect(tally, error == RUNTIME_ERROR_NONE && libraries.count == 1, "script finds libgcc.a when it is not the first archive", 0);
    runtime_libraries_release(&libraries);

    snprintf(archive_path, sizeof(archive_path), "%s/libgcc.a", places[0]);
    ready = ready && bind_test_write_file(archive_path, "!<arch>\n", 8);
    libraries = (RuntimeLibraries){ 0 };
    error = ready ? runtime_libraries_import(&libraries, &selected, &script_name, 1, directories, 2) : RUNTIME_ERROR_FILE;
    bind_test_expect(tally, error == RUNTIME_ERROR_ARCHIVE, "-L override of script's libgcc is not silently discarded", 0);
    runtime_libraries_release(&libraries);
    unlink(archive_path);

    static const char nested[] = "GROUP ( libbuster_1119_script.so )\n";
    ready = ready && bind_test_write_file(script, nested, sizeof(nested) - 1);
    libraries = (RuntimeLibraries){ 0 };
    error = ready ? runtime_libraries_import(&libraries, &selected, &script_name, 1, 0, 0) : RUNTIME_ERROR_FILE;
    bind_test_expect(tally, error == RUNTIME_ERROR_IMPORT, "nested script refused without recursion", 0);
    runtime_libraries_release(&libraries);

    // A -l-found script is always in a directory the ordered search visits, so GNU ld's script-directory step cannot
    // be isolated here. Its current-directory step is reachable and is checked below: the script is in the fake GCC
    // directory, and its relative input exists only in the process's current directory.
    char cwd_script[BUSTER_RUNTIME_PATH_BYTES];
    char original[BUSTER_RUNTIME_PATH_BYTES];
    snprintf(cwd_script, sizeof(cwd_script), "%s/libbuster_1119_cwd.so", places[5]);
    static const char cwd_body[] = "GROUP ( libbuster_1119_cwd_only.so )\n";
    const BindTestLibraryFile cwd_file = {
        .name = "buster_1119_cwd_only",
        .soname = "libbuster_1119_cwd_only.so.1",
        .export = "buster_cwd_marker",
    };
    ready = ready && bind_test_write_file(cwd_script, cwd_body, sizeof(cwd_body) - 1) && bind_test_write_library(root, &cwd_file, &arena);
    const bool have_cwd = getcwd(original, sizeof(original)) != 0;
    const bool changed = ready && have_cwd && chdir(root) == 0;
    const String8 cwd_name = bind_test_gcc_string("buster_1119_cwd");
    libraries = (RuntimeLibraries){ 0 };
    error = changed ? runtime_libraries_import(&libraries, &selected, &cwd_name, 1, 0, 0) : RUNTIME_ERROR_FILE;
    snprintf(path, sizeof(path), "%s/libbuster_1119_cwd_only.so", root);
    // The input is named as it was opened, without a ./ that a DT_NEEDED entry would spell (#4195).
    const bool imported = changed && error == RUNTIME_ERROR_NONE && libraries.count == 1 && bind_test_gcc_same_file(libraries.paths[0].pointer, path) &&
                          strcmp(libraries.paths[0].pointer, "libbuster_1119_cwd_only.so") == 0;
    const bool restored = changed ? chdir(original) == 0 : have_cwd;
    bind_test_expect(tally, imported && restored, "script's relative input found in the current directory", 0);
    runtime_libraries_release(&libraries);
    arena_release(&arena);
}

// Whether library `l`'s DT_NEEDED name (runtime_libraries_name) is `expected`.
static bool bind_test_needed_as(const RuntimeLibraries* libraries, uint32_t l, const char* expected)
{
    const String8 name = l < libraries->count ? runtime_libraries_name(libraries, l) : (String8){ 0 };
    return name.length == strlen(expected) && memcmp(name.pointer, expected, name.length) == 0;
}

// The direct route's libraries as GNU ld and the foreign route link them: a script's sibling without a soname named by
// its path (#4195), -l:<file> on the command line and in a script (#4197), a library repeated without a soname linked
// once whatever the count, with the retention of any of its places (#4198), and a repeated library read once (#4210).
static void bind_test_named_repeats(BindTestTally* tally, const Runtime* runtime, const char* root)
{
    char directory[BUSTER_RUNTIME_PATH_BYTES];
    snprintf(directory, sizeof(directory), "%s/named", root);
    Arena arena = arena_reserve(1u << 20);
    const BindTestLibraryFile anonymous = {
        .name = "buster_4198",
        .export = "buster_4198_marker",
    };
    const BindTestLibraryFile sibling = {
        .name = "buster_4195_sibling",
        .export = "buster_4195_marker",
    };
    const BindTestLibraryFile versioned = {
        .name = "buster_4198_versioned",
        .soname = "libbuster_4198_versioned.so.1",
        .export = "buster_4198_versioned_marker",
    };
    char link[BUSTER_RUNTIME_PATH_BYTES];
    snprintf(link, sizeof(link), "%s/libbuster_4198_versioned.so.1", directory);
    char script[BUSTER_RUNTIME_PATH_BYTES];
    char exact[BUSTER_RUNTIME_PATH_BYTES];
    char empty[BUSTER_RUNTIME_PATH_BYTES];
    char expected[BUSTER_RUNTIME_PATH_BYTES];
    snprintf(script, sizeof(script), "%s/libbuster_4195.so", directory);
    snprintf(exact, sizeof(exact), "%s/libbuster_4197.so", directory);
    snprintf(empty, sizeof(empty), "%s/empty-4197.data", directory);
    snprintf(expected, sizeof(expected), "%s/libbuster_4195_sibling.so", directory);
    static const char script_body[] = "INPUT ( libbuster_4195_sibling.so )\n";
    static const char exact_body[] = "INPUT ( -l:libbuster_4195_sibling.so )\n";
    const bool ready = arena.base != 0 && mkdir(directory, 0700) == 0 && bind_test_write_library(directory, &anonymous, &arena) &&
                       bind_test_write_library(directory, &sibling, &arena) && bind_test_write_file(script, script_body, sizeof(script_body) - 1) &&
                       bind_test_write_file(exact, exact_body, sizeof(exact_body) - 1) && bind_test_write_file(empty, "!<arch>\n", 8) &&
                       bind_test_write_library(directory, &versioned, &arena) && symlink("libbuster_4198_versioned.so", link) == 0;
    bind_test_expect(tally, ready, "libraries without sonames and their scripts created", 0);
    const String8 directories[] = { bind_test_gcc_string(directory) };

    RuntimeLibraries libraries = { 0 };
    const String8 script_name = bind_test_gcc_string("buster_4195");
    RuntimeError error = ready ? runtime_libraries_import(&libraries, runtime, &script_name, 1, directories, 1) : RUNTIME_ERROR_FILE;
    bind_test_expect(tally, error == RUNTIME_ERROR_NONE && bind_test_needed_as(&libraries, 0, expected), "a script's sibling without a soname keeps its path", 0);
    runtime_libraries_release(&libraries);
    // A directory that ends in '/' finds the script at DIR//libbuster_4195.so, and its sibling at DIR/..., as GNU ld's
    // ldirname drops the '/'s that end the script's directory.
    char slashed[BUSTER_RUNTIME_PATH_BYTES];
    snprintf(slashed, sizeof(slashed), "%s/", directory);
    const String8 slashed_directories[] = { bind_test_gcc_string(slashed) };
    error = ready ? runtime_libraries_import(&libraries, runtime, &script_name, 1, slashed_directories, 1) : RUNTIME_ERROR_FILE;
    bind_test_expect(tally, error == RUNTIME_ERROR_NONE && bind_test_needed_as(&libraries, 0, expected), "a script's sibling by a directory ending in '/'", 0);
    runtime_libraries_release(&libraries);

    const String8 exact_names[] = { bind_test_gcc_string(":libbuster_4195_sibling.so"), bind_test_gcc_string("buster_4197") };
    for (uint32_t c = 0; c < BUSTER_ARRAY_LENGTH(exact_names); c += 1)
    {
        libraries = (RuntimeLibraries){ 0 };
        error = ready ? runtime_libraries_import(&libraries, runtime, &exact_names[c], 1, directories, 1) : RUNTIME_ERROR_FILE;
        bind_test_expect(tally, error == RUNTIME_ERROR_NONE && libraries.count == 1 && bind_test_needed_as(&libraries, 0, "libbuster_4195_sibling.so"),
                         "-l:<file> finds the file itself and names it by its name", c);
        runtime_libraries_release(&libraries);
    }
    // An empty archive by -l:<file>, whatever its name, adds nothing.
    const String8 empty_name = bind_test_gcc_string(":empty-4197.data");
    libraries = (RuntimeLibraries){ 0 };
    error = ready ? runtime_libraries_import(&libraries, runtime, &empty_name, 1, directories, 1) : RUNTIME_ERROR_FILE;
    bind_test_expect(tally, error == RUNTIME_ERROR_NONE && libraries.count == 0, "-l:<file> takes an empty archive", 0);
    runtime_libraries_release(&libraries);

    // A static link takes no shared library, though -l:<file> takes the file whatever it is (#4197), as GNU ld refuses
    // a static link of a dynamic object; an empty archive still adds nothing.
    Runtime static_runtime = *runtime;
    static_runtime.kind = RUNTIME_KIND_STATIC;
    const String8 static_names[] = { bind_test_gcc_string(":libbuster_4198.so"), empty_name };
    for (uint32_t c = 0; c < BUSTER_ARRAY_LENGTH(static_names); c += 1)
    {
        libraries = (RuntimeLibraries){ 0 };
        error = ready ? runtime_libraries_import(&libraries, &static_runtime, &static_names[c], 1, directories, 1) : RUNTIME_ERROR_FILE;
        bind_test_expect(tally, error == (c == 0 ? RUNTIME_ERROR_STATIC : RUNTIME_ERROR_NONE) && libraries.count == 0, "a static link's -l:<file>", c);
        runtime_libraries_release(&libraries);
    }

    // Two paths of one library, by its soname (-lNAME, and -l:<soname> through a link): one library (#4198), which
    // two different files are too, as the loader gets one file for the name.
    const String8 versioned_names[] = { bind_test_gcc_string("buster_4198_versioned"), bind_test_gcc_string(":libbuster_4198_versioned.so.1") };
    libraries = (RuntimeLibraries){ 0 };
    error = ready ? runtime_libraries_import(&libraries, runtime, versioned_names, BUSTER_ARRAY_LENGTH(versioned_names), directories, 1) : RUNTIME_ERROR_FILE;
    bind_test_expect(tally, error == RUNTIME_ERROR_NONE && libraries.count == 1 && bind_test_needed_as(&libraries, 0, "libbuster_4198_versioned.so.1"),
                     "one library by its soname through two paths links once", 0);
    runtime_libraries_release(&libraries);

    // 33 places, more than the libraries' slots, of one library without a soname, and one by its file's name: one
    // library, retained where any place is.
    String8 names[BUSTER_RUNTIME_LIBRARIES + 2];
    bool required[BUSTER_RUNTIME_LIBRARIES + 2] = { 0 };
    for (uint32_t n = 0; n < BUSTER_ARRAY_LENGTH(names); n += 1)
    {
        names[n] = bind_test_gcc_string(n + 1 < BUSTER_ARRAY_LENGTH(names) ? "buster_4198" : ":libbuster_4198.so");
    }
    for (uint32_t retained = 0; retained < 3; retained += 1)
    {
        const uint32_t place = retained == 0 ? UINT32_MAX : retained == 1 ? BUSTER_RUNTIME_LIBRARIES : BUSTER_RUNTIME_LIBRARIES + 1;
        for (uint32_t n = 0; n < BUSTER_ARRAY_LENGTH(names); n += 1)
        {
            required[n] = n == place;
        }
        libraries = (RuntimeLibraries){ 0 };
        error = ready ? runtime_libraries_import_options(&libraries, runtime, names, BUSTER_ARRAY_LENGTH(names), directories, 1, required) : RUNTIME_ERROR_FILE;
        bind_test_expect(tally, error == RUNTIME_ERROR_NONE && libraries.count == 1 && bind_test_needed_as(&libraries, 0, "libbuster_4198.so") &&
                                    libraries.required == (retained != 0 ? 1u : 0u),
                         "a library without a soname repeated past the slots links once", retained);
        runtime_libraries_release(&libraries);
    }

    // -lm's script and libm.so.6 are read once for 16 places and for -l:libm.so beside -lm: the arena grows by the
    // names' index and the script, never by another libm.so.6.
    RuntimeLibraries once = { 0 };
    const String8 m = bind_test_gcc_string("m");
    const RuntimeError once_error = runtime_libraries_import(&once, runtime, &m, 1, 0, 0);
    String8 repeated[16];
    for (uint32_t n = 0; n < BUSTER_ARRAY_LENGTH(repeated); n += 1)
    {
        repeated[n] = m;
    }
    const String8 spelled[] = { m, bind_test_gcc_string(":libm.so") };
    const String8* const lists[] = { repeated, spelled };
    const uint32_t counts[] = { BUSTER_ARRAY_LENGTH(repeated), BUSTER_ARRAY_LENGTH(spelled) };
    for (uint32_t c = 0; c < BUSTER_ARRAY_LENGTH(lists); c += 1)
    {
        RuntimeLibraries again = { 0 };
        const RuntimeError again_error = runtime_libraries_import(&again, runtime, lists[c], counts[c], 0, 0);
        const bool read_once = once_error == RUNTIME_ERROR_NONE && again_error == RUNTIME_ERROR_NONE && again.count == once.count &&
                               again.arena.length < once.arena.length + (UINT64_C(64) << 10);
        bind_test_expect(tally, read_once, "a repeated library is read once", c);
        if (!read_once)
        {
            printf("  %u libraries in %llu bytes for one -lm, %u in %llu bytes\n", once.count, (unsigned long long)once.arena.length, again.count,
                   (unsigned long long)again.arena.length);
        }
        runtime_libraries_release(&again);
    }
    runtime_libraries_release(&once);
    arena_release(&arena);
}

static void bind_test_gcc_installed(BindTestTally* tally, const Runtime* runtime)
{
    static const char* const names[] = { "atomic", "gcc_s", "stdc++", "quadmath", "gomp", "asan" };
    for (uint32_t n = 0; n < BUSTER_ARRAY_LENGTH(names); n += 1)
    {
        const String8 name = bind_test_gcc_string(names[n]);
        RuntimeLibraries libraries = { 0 };
        const RuntimeError error = runtime_libraries_import(&libraries, runtime, &name, 1, 0, 0);
        const bool found = error != RUNTIME_ERROR_MISSING;
        if (found || n < 2)
        {
            if (error != RUNTIME_ERROR_NONE)
            {
                printf("  -l%s: error %u, %s\n", names[n], (unsigned)error, libraries.failed);
            }
            bind_test_expect(tally, error == RUNTIME_ERROR_NONE && libraries.count != 0, names[n], n);
        }
        else
        {
            printf("  -l%s: optional development library not installed\n", names[n]);
        }
        runtime_libraries_release(&libraries);
    }
}

static void bind_test_gcc_atomics(BindTestTally* tally, const char* root)
{
    static const char program[] =
        "#include <stdatomic.h>\n#include <stdio.h>\n"
        "struct three { char a[3]; }; struct big { long x[4]; };\n"
        "int main(void) {\n"
        "struct three initial = {{1, 2, 3}}; _Atomic struct three small; atomic_init(&small, initial);\n"
        "struct three v = atomic_load(&small); _Atomic struct big large; struct big init = {{1, 2, 3, 4}};\n"
        "atomic_store(&large, init); struct big r = atomic_load(&large);\n"
        "_Atomic __int128 q = 5; __int128 old = atomic_fetch_add(&q, 3);\n"
        "_Atomic long double ld = 1.5L; long double l2 = atomic_load(&ld);\n"
        "printf(\"%d %ld %d %d %g\\n\", v.a[2], r.x[3], (int)old, (int)atomic_load(&q), (double)l2); return 0; }\n";
    char source[BUSTER_RUNTIME_PATH_BYTES];
    char output[BUSTER_RUNTIME_PATH_BYTES];
    char errors[BUSTER_RUNTIME_PATH_BYTES];
    char executable[BUSTER_RUNTIME_PATH_BYTES];
    char compiler[BUSTER_RUNTIME_PATH_BYTES];
    char cache[BUSTER_RUNTIME_PATH_BYTES];
    char cache_directory[BUSTER_RUNTIME_PATH_BYTES];
    snprintf(source, sizeof(source), "%s/atomic.c", root);
    snprintf(output, sizeof(output), "%s/stdout", root);
    snprintf(errors, sizeof(errors), "%s/stderr", root);
    snprintf(executable, sizeof(executable), "%s/atomic", root);
    snprintf(cache, sizeof(cache), "XDG_CACHE_HOME=%s/cache", root);
    snprintf(cache_directory, sizeof(cache_directory), "%s/cache", root);
    const ssize_t length = readlink("/proc/self/exe", compiler, sizeof(compiler) - 1);
    const bool ready = length > 0 && (uint64_t)length < sizeof(compiler) - 1 && mkdir(cache_directory, 0700) == 0 &&
                       bind_test_write_file(source, program, sizeof(program) - 1);
    if (ready)
    {
        compiler[length] = 0;
    }
    bind_test_expect(tally, ready, "atomic driver fixture prepared", 0);
    Arena arena = arena_reserve(1u << 20);
    for (uint32_t run = 0; ready && run < 4; run += 1)
    {
        // Clang, then Buster with a new cache, the same cache and its scalar path. No -L on any command line.
        char* arguments[16] = { 0 };
        uint32_t count = 0;
        arguments[count++] = "env";
        arguments[count++] = cache;
        arguments[count++] = run == 0 ? "clang" : compiler;
        if (run == 0)
        {
            arguments[count++] = "-O0";
        }
        if (run == 3)
        {
            arguments[count++] = "--scalar";
        }
        arguments[count++] = "-std=gnu17";
        arguments[count++] = "-march=x86-64";
        arguments[count++] = "-o";
        arguments[count++] = executable;
        arguments[count++] = source;
        arguments[count++] = "-latomic";
        arguments[count++] = "-lgcc_s";
        const int status = object_test_run(arguments, output, errors);
        if (status != 0)
        {
            const String8 diagnostics = object_test_read_file(&arena, errors);
            printf("  atomic compile %u exited %d: %.*s\n", run, status, (int)diagnostics.length, diagnostics.pointer != 0 ? diagnostics.pointer : "");
        }
        bind_test_expect(tally, status == 0, "atomic fixture links without -L", run);
        if (run == 1)
        {
            snprintf(cache_directory, sizeof(cache_directory), "%s/cache/buster", root);
            DIR* cache_files = opendir(cache_directory);
            bool saved = false;
            for (struct dirent* entry = cache_files != 0 ? readdir(cache_files) : 0; entry != 0; entry = readdir(cache_files))
            {
                saved = saved || entry->d_name[0] != '.';
            }
            if (cache_files != 0)
            {
                closedir(cache_files);
            }
            bind_test_expect(tally, saved, "cold link publishes its runtime snapshot", run);
        }
        char* execute[] = { executable, 0 };
        const int ran = status == 0 ? object_test_run(execute, output, errors) : -1;
        const String8 printed = ran == 0 ? object_test_read_file(&arena, output) : (String8){ 0 };
        static const char expected[] = "3 4 5 8 1.5\n";
        bind_test_expect(tally, ran == 0 && printed.length == sizeof(expected) - 1 && memcmp(printed.pointer, expected, sizeof(expected) - 1) == 0,
                         "atomic fixture returns independently expected values", run);
    }
    if (ready)
    {
        char* arguments[] = { "env", cache, compiler, "-std=gnu17", "-march=x86-64", "-o", executable, source, 0 };
        const int status = object_test_run(arguments, output, errors);
        const String8 diagnostics = object_test_read_file(&arena, errors);
        const bool named = diagnostics.pointer != 0 && memmem(diagnostics.pointer, diagnostics.length, "__atomic_", 9) != 0;
        bind_test_expect(tally, status == 1 && named, "libatomic remains explicit, not automatically linked", 0);
    }
    arena_release(&arena);
}

static bool bind_test_gcc_libraries(const Runtime* runtime, const char* directory, bool keep, bool cross_check)
{
    BindTestTally tally = { .check = "GCC library search" };
    char root[BUSTER_RUNTIME_PATH_BYTES];
    const int length = snprintf(root, sizeof(root), "%s/gcc-libraries-XXXXXX", directory);
    const bool created = length > 0 && (uint64_t)length < sizeof(root) && mkdtemp(root) != 0;
    bind_test_expect(&tally, created, "private fixture directory created", 0);
    if (created)
    {
        bind_test_gcc_search(&tally, runtime, root);
        bind_test_gcc_installed(&tally, runtime);
        bind_test_named_repeats(&tally, runtime, root);
        if (cross_check)
        {
            bind_test_gcc_atomics(&tally, root);
        }
        if (!keep)
        {
            char* remove[] = { "rm", "-rf", "--", root, 0 };
            bind_test_expect(&tally, object_test_run(remove, "/dev/null", "/dev/null") == 0, "private fixtures removed", 0);
        }
    }
    return bind_test_report(&tally);
}
