// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The C runtime's files, found as GCC's driver finds them, and what link-foreign reads of a shared library beside its
// import (its DT_NEEDED names and its versions). The import of the whole runtime into a link of its own, which the
// deleted C driver's binder joined (runtime_import), went in #5361.
//
// The files, for `cc main.c -o main` on this system (RUNTIME_KIND_DYNAMIC):
//   - GCC's installation: <base>/<triple>/<version> under /usr/lib/gcc or /usr/lib64/gcc, for the triples Linux
//     distributions use, the highest version that has crtbeginS.o;
//   - the crt objects, in the order GCC's driver puts them around the program: Scrt1.o, crti.o and crtbeginS.o before
//     it, crtendS.o and crtn.o after it. Scrt1.o, crti.o and crtn.o are glibc's, found in the library directories
//     (Debian's multiarch ones, /usr/lib64 and /lib64, then /usr/lib and /lib), crtbeginS.o and crtendS.o GCC's;
//   - libc.so, found in the same directories: a linker script naming libc.so.6, libc_nonshared.a and, as needed, the
//     dynamic loader (ld-linux-x86-64.so.2);
//   - GCC's libgcc.a, which the driver names before libc.so and again after it (-lgcc -lgcc_s_asneeded -lc -lgcc
//     -lgcc_s_asneeded);
//   - libgcc_s.so.1, which the driver names as needed after each libgcc.a (-lgcc_s_asneeded, or --as-needed -lgcc_s
//     before GCC 16), found in GCC's installation, then the library directories. On a system without it the runtime
//     has none.
// And for `cc -static main.c -o main` (RUNTIME_KIND_STATIC):
//   - the crt objects crt1.o, crti.o, crtbeginT.o, crtend.o and crtn.o, in the same order and places;
//   - the archives of the driver's group, --start-group -lgcc -lgcc_eh -latomic_asneeded -lc --end-group, in its order:
//     libgcc.a and libgcc_eh.a, GCC's; libatomic_asneeded.a, which GCC 16 installs as a link to libatomic.a, where -L
//     finds it if GCC has it; and libc.a, where -L finds it: GCC's installation, then the library directories.
// And for `cc -static-pie main.c -o main` (RUNTIME_KIND_STATIC_PIE), the same archives with the crt objects rcrt1.o,
// crti.o, crtbeginS.o, crtendS.o and crtn.o.
// And for `cc -shared lib.c -o lib.so` (RUNTIME_KIND_SHARED), a dynamic PIE's but its start object: crti.o,
// crtbeginS.o, crtendS.o and crtn.o, with libgcc.a, libgcc_s.so.1 and libc.so's libc.so.6, libc_nonshared.a and
// loader.
// And for `cc -no-pie main.c -o main` (RUNTIME_KIND_NO_PIE, #1503), a dynamic PIE's libraries with the static
// executable's position-dependent crt objects but crtbeginT.o: crt1.o, crti.o, crtbegin.o, crtend.o and crtn.o, as
// clang's and GCC's drivers name them for a dynamically linked executable that isn't a PIE.
// Each path probed, found or absent, is recorded with what identifies a found file (st_dev, st_ino, st_size, st_mtim
// and st_ctim), so that one stat per path tells whether the search still describes the system
// (runtime_probes_current).
// Among them are the directory GCC's versions were chosen from, whose times change when a
// version's directory comes or goes, and each version's crtbeginS.o, found or not, so that one installed into a
// version's existing directory shows too.
//
// link-foreign calls runtime_discover_interpreter for its default interpreter, and reads the kinds, the linker's names
// and a library's versions here; its tests and benchmarks take the system's files from runtime_discover.
//
// main.c includes this file after import.c. Layout, in this order:
//   - API: RuntimeError, RuntimeKind, RuntimeObject, RuntimeProbe, Runtime and the entry points' prototypes.
//   - Files: probing and reading.
//   - The search: GCC's installation, the crt objects and libc's script.
//   - The script, the kinds and the names the linker defines.
//   - Libraries a link names (-l).

#include <buster/base.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <stdio.h>

// OS-dependent includes
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <buster/linker/runtime_paths.h>

// CPU architecture dependent includes
#include <buster/isa.h>

// ---------------------------------------------------------------------------------------------------------------------
// API

typedef enum RuntimeError
{
    RUNTIME_ERROR_NONE,
    // A file the runtime needs isn't anywhere the search looks (Runtime.failed_file says which).
    RUNTIME_ERROR_MISSING,
    // A file didn't import (Runtime.failed_file names it, Runtime.import says why).
    RUNTIME_ERROR_IMPORT,
    // Opening, reading or stat-ing a file failed (Runtime.failed_file and system_error).
    RUNTIME_ERROR_FILE,
    // An arena couldn't hold what the runtime needs.
    RUNTIME_ERROR_MEMORY,
} RuntimeError;

// What the runtime is for: the files GCC's driver links around a program's objects (see the orientation comment).
typedef enum RuntimeKind
{
    // A dynamic PIE: Scrt1.o, crti.o, crtbeginS.o, crtendS.o and crtn.o; libgcc.a; libc.so.6 and libc_nonshared.a.
    RUNTIME_KIND_DYNAMIC,
    // A static executable: crt1.o, crti.o, crtbeginT.o, crtend.o and crtn.o; libgcc.a, libgcc_eh.a, libatomic.a and
    // libc.a.
    RUNTIME_KIND_STATIC,
    // A static PIE: rcrt1.o, crti.o, crtbeginS.o, crtendS.o and crtn.o; the static executable's archives.
    RUNTIME_KIND_STATIC_PIE,
    // A shared library: crti.o, crtbeginS.o, crtendS.o and crtn.o, without a start object; a dynamic PIE's libraries.
    RUNTIME_KIND_SHARED,
    // A position-dependent dynamic executable (-no-pie): crt1.o, crti.o, crtbegin.o, crtend.o and crtn.o; a dynamic PIE's
    // libraries.
    RUNTIME_KIND_NO_PIE,
    RUNTIME_KINDS,
} RuntimeKind;

// The crt objects, in the order GCC's driver links them: the first three before the program's objects, the last two
// after.
typedef enum RuntimeObject
{
    RUNTIME_OBJECT_START,
    RUNTIME_OBJECT_INIT_PROLOGUE,
    RUNTIME_OBJECT_BEGIN,
    RUNTIME_OBJECT_END,
    RUNTIME_OBJECT_INIT_EPILOGUE,
    RUNTIME_OBJECTS,
} RuntimeObject;

// The most archives a runtime has: a static executable's group has four.
#define BUSTER_RUNTIME_ARCHIVES 4

// One of the runtime's archives (libgcc.a and libc_nonshared.a; libgcc.a, libgcc_eh.a, libatomic.a and libc.a), in the
// driver's order (libgcc.a first, libc's archive last): its path.
typedef struct RuntimeArchive RuntimeArchive;
struct RuntimeArchive
{
    String8 path;
};

// A path the search probed, for a regular file or a directory: found, with what identifies it, or absent.
typedef struct RuntimeProbe RuntimeProbe;
struct RuntimeProbe
{
    String8 path;
    bool directory;
    bool found;
    // libgcc_s's search, which a caller checks only when it depends on it (runtime_check_probes).
    bool deferred;
    uint64_t device;
    uint64_t inode;
    uint64_t size;
    int64_t modified_seconds;
    int64_t modified_nanoseconds;
    int64_t changed_seconds;
    int64_t changed_nanoseconds;
};

#define BUSTER_RUNTIME_PATH_BYTES 4096

typedef struct Runtime Runtime;
struct Runtime
{
    RuntimeKind kind;
    // The paths' and the probes' arena, and libc.so's script's bytes.
    Arena files;
    // GCC's installation, and the directory its version was chosen from.
    String8 gcc_directory;
    String8 gcc_versions;
    // The files found: the crt objects, and for a dynamic PIE libc.so's script and the shared files it names.
    String8 object_paths[RUNTIME_OBJECTS];
    String8 libc_script;
    String8 libc_path;
    String8 loader_path;
    // libgcc_s.so.1, or empty where the search found none (runtime_find_gcc_s).
    String8 gcc_s_path;
    // Every path probed, in the order the search probed them, and whether a probe found no room among them.
    RuntimeProbe* probes;
    uint32_t probe_count;
    uint32_t probe_capacity;
    bool probes_full;
    // The archives, in the driver's order.
    RuntimeArchive archives[BUSTER_RUNTIME_ARCHIVES];
    uint32_t archive_count;
    // When it failed: the file that wasn't found, didn't read or (libc.so's script) didn't parse, the importer's result
    // and its error.
    char failed_file[BUSTER_RUNTIME_PATH_BYTES];
    ImportResult import;
    int system_error;
};

// Finds the default interpreter through libc.so's script without importing CRT objects, archives or library symbols.
// The path and probe records belong to runtime->files until runtime_release. This is path discovery, not ELF validation.
static BUSTER_MAYBE_UNUSED RuntimeError runtime_discover_interpreter(Runtime* runtime);
// Finds the files of a runtime of `kind` as GCC's driver does (see the orientation comment): GCC's installation, the crt
// objects and the archives, and for a kind with libc.so its script's libc.so.6, libc_nonshared.a and loader. It reads the
// script alone. The paths and probe records belong to runtime->files until runtime_release. The tests and benchmarks
// of link-foreign take the system's files from it.
static BUSTER_MAYBE_UNUSED RuntimeError runtime_discover(Runtime* runtime, RuntimeKind kind);
static BUSTER_MAYBE_UNUSED bool runtime_library_identity(const char* name, uint64_t* device, uint64_t* inode);
static BUSTER_MAYBE_UNUSED void runtime_release(Runtime* runtime);
// Whether a runtime of `kind` is libc.a's, with archives and without a shared library: a static executable's or a static
// PIE's.
static BUSTER_MAYBE_UNUSED bool runtime_kind_is_static(RuntimeKind kind);
static BUSTER_MAYBE_UNUSED bool runtime_kind_is_dynamic_executable(RuntimeKind kind);
// The section's contents in an object, by name (Scrt1.o's .note.ABI-tag), and whether a name is one the linker of an
// output of `kind` defines (runtime_linker_names): link-foreign's.
static BUSTER_MAYBE_UNUSED String8 runtime_section(String8 bytes, const char* name);
static BUSTER_MAYBE_UNUSED bool runtime_linker_name(RuntimeKind kind, const uint8_t* bytes, uint32_t length);

// A library's exports at a version other than their name's default (name@VERSION, a .gnu.version entry with the hidden
// bit), which import_library leaves out of its exports (ImportLibrary.hidden): their names, with the lengths and hashes
// runtime_library_versions gives them, and their versions' indices, moved as the library's definitions' are.
typedef struct RuntimeHiddenExports RuntimeHiddenExports;
struct RuntimeHiddenExports
{
    const uint8_t** name;
    uint32_t* length;
    uint64_t* hash;
    uint16_t* version;
    uint32_t count;
};

// A library's version needs (.gnu.version_r), as the loader checks them when it loads the library (dl-version.c): each
// auxiliary entry's version name, its hash (vna_hash) and whether it is weak (VER_FLG_WEAK), and the file its entry
// requires it of (vn_file), in the order runtime_library_versions walks them.
typedef struct RuntimeVersionNeeds RuntimeVersionNeeds;
struct RuntimeVersionNeeds
{
    String8* name;
    uint32_t* hash;
    bool* weak;
    String8* file;
    uint32_t count;
};

// What a shared library's file says beside its import (import_library), as runtime_library_dependencies and
// runtime_library_versions read it: the names its DT_NEEDED entries give; each reference's required version and the
// file its .gnu.version_r entry requires it of, beside ImportLibrary.references (both empty for a reference without
// one); its exports at other versions than their names' defaults; and its version needs. The foreign resolver's
// libraries (linker/resolve.c, #1590) read them.
typedef struct RuntimeLibraryVersions RuntimeLibraryVersions;
struct RuntimeLibraryVersions
{
    String8* dependencies;
    uint32_t dependency_count;
    // Where GNU ld's DT_NEEDED search looks for the library's own DT_NEEDED names (#4325): its DT_RUNPATH, or without
    // one its DT_RPATH, as GNU ld takes them; empty for neither.
    String8 search_path;
    String8* reference_versions;
    String8* reference_files;
    RuntimeHiddenExports hidden;
    RuntimeVersionNeeds needs;
};

// Whether `library` satisfies a need of the version `name` with `hash`, as glibc's loader checks it (dl-version.c's
// match_symbol): one of its version definitions has that hash and name, its own name's (VER_FLG_BASE) among them; or it
// defines none, which the loader takes as a library without versions.
static BUSTER_MAYBE_UNUSED bool runtime_library_defines_version(const ImportLibrary* library, String8 name, uint32_t hash);
// Whether every path the search probed is as it found it: absent still, or the same file or directory, by st_dev, st_ino,
// st_size, st_mtim and st_ctim, except the optional library's deferred probes, checked by binding only when needed.
static BUSTER_MAYBE_UNUSED bool runtime_probes_current(const Runtime* runtime);

// ---------------------------------------------------------------------------------------------------------------------
// Files

#define BUSTER_RUNTIME_MAX_PROBES 256
#define BUSTER_RUNTIME_FILES_BYTES (1ull << 30)

// A copy of `path` in the runtime's arena, with a NUL for the system calls.
static String8 runtime_copy_path(Runtime* runtime, const char* path)
{
    const uint64_t length = strlen(path);
    char* copy = arena_push(&runtime->files, length + 1, 1);
    String8 result = { 0 };
    if (copy != 0)
    {
        memcpy(copy, path, length + 1);
        result.pointer = copy;
        result.length = length;
    }
    return result;
}

// Reserves the runtime's arena and its probes: false if they can't be had.
static bool runtime_begin(Runtime* runtime)
{
    *runtime = (Runtime){ 0 };
    runtime->files = arena_reserve(BUSTER_RUNTIME_FILES_BYTES);
    runtime->probe_capacity = BUSTER_RUNTIME_MAX_PROBES;
    runtime->probes = BUSTER_ARENA_PUSH_ARRAY(&runtime->files, RuntimeProbe, runtime->probe_capacity);
    return runtime->probes != 0;
}

static void runtime_identify(RuntimeProbe* probe, const struct stat* status)
{
    probe->found = true;
    probe->device = (uint64_t)status->st_dev;
    probe->inode = (uint64_t)status->st_ino;
    probe->size = (uint64_t)status->st_size;
    probe->modified_seconds = (int64_t)status->st_mtim.tv_sec;
    probe->modified_nanoseconds = (int64_t)status->st_mtim.tv_nsec;
    probe->changed_seconds = (int64_t)status->st_ctim.tv_sec;
    probe->changed_nanoseconds = (int64_t)status->st_ctim.tv_nsec;
}

// Probes a path with stat and records it: whether it is a regular file (or with `directory`, a directory). A probe that
// finds no room is recorded as Runtime.probes_full, which fails the discovery: the probes must cover every path the search read.
static bool runtime_probe(Runtime* runtime, const char* path, bool directory)
{
    struct stat status;
    const bool exists = os_stat(path, &status) == 0;
    const bool found = exists && (directory ? S_ISDIR(status.st_mode) : S_ISREG(status.st_mode));
    runtime->probes_full = runtime->probes_full || runtime->probe_count == runtime->probe_capacity;
    if (runtime->probe_count < runtime->probe_capacity)
    {
        RuntimeProbe* probe = &runtime->probes[runtime->probe_count];
        *probe = (RuntimeProbe){
            .path = runtime_copy_path(runtime, path),
            .directory = directory,
        };
        if (found)
        {
            runtime_identify(probe, &status);
        }
        runtime->probe_count += 1;
    }
    return found;
}

static bool runtime_check_probes(const Runtime* runtime, bool deferred)
{
    bool result = true;
    for (uint32_t p = 0; result && p < runtime->probe_count; p += 1)
    {
        const RuntimeProbe* recorded = &runtime->probes[p];
        if (recorded->deferred != deferred)
        {
            continue;
        }
        struct stat status;
        RuntimeProbe now = {
            .directory = recorded->directory,
        };
        const bool exists = recorded->path.pointer != 0 && os_stat(recorded->path.pointer, &status) == 0;
        if (exists && (recorded->directory ? S_ISDIR(status.st_mode) : S_ISREG(status.st_mode)))
        {
            runtime_identify(&now, &status);
        }
        result = recorded->path.pointer != 0 && now.found == recorded->found && now.device == recorded->device && now.inode == recorded->inode &&
                 now.size == recorded->size && now.modified_seconds == recorded->modified_seconds && now.modified_nanoseconds == recorded->modified_nanoseconds &&
                 now.changed_seconds == recorded->changed_seconds && now.changed_nanoseconds == recorded->changed_nanoseconds;
    }
    return result;
}

static bool runtime_probes_current(const Runtime* runtime)
{
    return runtime_check_probes(runtime, false);
}

// Reads a whole file into the runtime's arena: its bytes, or an empty slice with the error recorded.
static String8 runtime_read(Runtime* runtime, String8 path, RuntimeError* error)
{
    String8 result = { 0 };
    const int file = os_open(path.pointer, O_RDONLY | O_CLOEXEC, 0);
    struct stat status;
    int read_error = file < 0 ? -file : -os_fstat(file, &status);
    read_error = read_error == 0 && !S_ISREG(status.st_mode) ? S_ISDIR(status.st_mode) ? EISDIR : EINVAL : read_error;
    const bool opened = read_error == 0;
    char* bytes = opened ? arena_push(&runtime->files, (uint64_t)status.st_size + 1, 64) : 0;
    uint64_t done = 0;
    while (bytes != 0 && read_error == 0 && done < (uint64_t)status.st_size)
    {
        const long count = os_read(file, bytes + done, (uint64_t)status.st_size - done);
        read_error = count > 0 || count == -EINTR ? 0 : count == 0 ? EIO : (int)-count;
        done += count > 0 ? (uint64_t)count : 0;
    }
    if (file >= 0)
    {
        os_close(file);
    }
    if (opened && bytes == 0)
    {
        *error = RUNTIME_ERROR_MEMORY;
    }
    else if (!opened || read_error != 0)
    {
        *error = RUNTIME_ERROR_FILE;
        runtime->system_error = read_error != 0 ? read_error : ENOENT;
    }
    else
    {
        bytes[done] = 0;
        result.pointer = bytes;
        result.length = done;
    }
    if (*error != RUNTIME_ERROR_NONE)
    {
        snprintf(runtime->failed_file, sizeof(runtime->failed_file), "%.*s", (int)path.length, path.pointer);
    }
    return result;
}

// ---------------------------------------------------------------------------------------------------------------------
// The search

static const char* const runtime_gcc_bases[] = {
    "/usr/lib/gcc",
    "/usr/lib64/gcc",
};

static const char* const runtime_triples[] = {
    "x86_64-pc-linux-gnu",
    "x86_64-linux-gnu",
    "x86_64-redhat-linux",
    "x86_64-suse-linux",
    "x86_64-unknown-linux-gnu",
};

// Whether version `a` (dotted decimal numbers, "16" or "12.2.0") is greater than `b`: compared number by number, a
// missing number being smaller. A name that isn't a version is smaller than any version.
static bool runtime_version_greater(const char* a, const char* b)
{
    bool decided = false;
    bool result = false;
    const char* p = a;
    const char* q = b;
    while (!decided)
    {
        const bool p_digit = *p >= '0' && *p <= '9';
        const bool q_digit = *q >= '0' && *q <= '9';
        uint64_t x = 0;
        uint64_t y = 0;
        while (*p >= '0' && *p <= '9' && x < UINT32_MAX)
        {
            x = x * 10 + (uint64_t)(*p - '0');
            p += 1;
        }
        while (*q >= '0' && *q <= '9' && y < UINT32_MAX)
        {
            y = y * 10 + (uint64_t)(*q - '0');
            q += 1;
        }
        decided = !p_digit || !q_digit || x != y;
        result = decided ? (p_digit && (!q_digit || x > y)) : result;
        p += *p == '.' ? 1 : 0;
        q += *q == '.' ? 1 : 0;
    }
    return result;
}

// The longest version directory's name GCC's search considers.
#define BUSTER_RUNTIME_VERSION_BYTES 256

// Whether a runtime of `kind` begins with GCC's crtbeginS.o, the file the search of GCC's installation chooses it by: a
// position-independent image's (a dynamic PIE's, a static PIE's or a shared library's). The static executable's
// crtbeginT.o and the position-dependent dynamic executable's crtbegin.o are found beside it, as the end objects are.
static bool runtime_kind_begins_shared(RuntimeKind kind)
{
    return kind == RUNTIME_KIND_DYNAMIC || kind == RUNTIME_KIND_STATIC_PIE || kind == RUNTIME_KIND_SHARED;
}

// Finds GCC's installation under `bases`: for the first base and triple whose directory exists, the highest version
// that has crtbeginS.o. Each version's crtbeginS.o is probed, found or not, so that the probes show one installed into a
// version's existing directory, and in the order of the versions' names, highest first, so that they don't depend on
// the order readdir gives them in. The chosen file's path becomes the begin object's path: every position-independent
// kind uses that very crtbeginS.o (runtime_kind_begins_shared), so runtime_search doesn't probe it a second time.
static bool runtime_find_gcc(Runtime* runtime, const char* const* bases, uint32_t base_count)
{
    char path[BUSTER_RUNTIME_PATH_BYTES];
    char best[BUSTER_RUNTIME_PATH_BYTES] = { 0 };
    char best_triple[BUSTER_RUNTIME_PATH_BYTES] = { 0 };
    bool found = false;
    for (uint32_t b = 0; !found && b < base_count; b += 1)
    {
        for (uint64_t t = 0; !found && t < BUSTER_ARRAY_LENGTH(runtime_triples); t += 1)
        {
            snprintf(path, sizeof(path), "%s/%s", bases[b], runtime_triples[t]);
            DIR* versions = runtime_probe(runtime, path, true) ? opendir(path) : 0;
            // The names of the versions' directories, copied to the files arena one after another.
            const uint64_t names_begin = runtime->files.length;
            uint32_t name_count = 0;
            for (struct dirent* entry = versions != 0 ? readdir(versions) : 0; entry != 0; entry = readdir(versions))
            {
                const uint64_t length = strlen(entry->d_name);
                const bool version = entry->d_name[0] >= '0' && entry->d_name[0] <= '9' && length < BUSTER_RUNTIME_VERSION_BYTES;
                char* copy = version ? arena_push(&runtime->files, BUSTER_RUNTIME_VERSION_BYTES, 1) : 0;
                if (copy != 0)
                {
                    memcpy(copy, entry->d_name, length + 1);
                    name_count += 1;
                }
                runtime->probes_full = runtime->probes_full || (version && copy == 0);
            }
            if (versions != 0)
            {
                closedir(versions);
            }
            // Highest first: an insertion sort of the names in place (there are a few), by version, then by name.
            char* names = (char*)runtime->files.base + names_begin;
            for (uint32_t i = 1; i < name_count; i += 1)
            {
                char moving[BUSTER_RUNTIME_VERSION_BYTES];
                memcpy(moving, names + (uint64_t)i * BUSTER_RUNTIME_VERSION_BYTES, BUSTER_RUNTIME_VERSION_BYTES);
                uint32_t place = i;
                while (place > 0 && (runtime_version_greater(moving, names + (uint64_t)(place - 1) * BUSTER_RUNTIME_VERSION_BYTES) ||
                                     (!runtime_version_greater(names + (uint64_t)(place - 1) * BUSTER_RUNTIME_VERSION_BYTES, moving) &&
                                      strcmp(moving, names + (uint64_t)(place - 1) * BUSTER_RUNTIME_VERSION_BYTES) < 0)))
                {
                    memcpy(names + (uint64_t)place * BUSTER_RUNTIME_VERSION_BYTES, names + (uint64_t)(place - 1) * BUSTER_RUNTIME_VERSION_BYTES, BUSTER_RUNTIME_VERSION_BYTES);
                    place -= 1;
                }
                memcpy(names + (uint64_t)place * BUSTER_RUNTIME_VERSION_BYTES, moving, BUSTER_RUNTIME_VERSION_BYTES);
            }
            for (uint32_t i = 0; i < name_count; i += 1)
            {
                char crt[BUSTER_RUNTIME_PATH_BYTES];
                const char* name = names + (uint64_t)i * BUSTER_RUNTIME_VERSION_BYTES;
                const int length = snprintf(crt, sizeof(crt), "%s/%s/crtbeginS.o", path, name);
                const bool fits = length > 0 && (uint64_t)length < sizeof(crt);
                const bool has_crt = fits && runtime_probe(runtime, crt, false);
                if (has_crt && !found)
                {
                    snprintf(best, sizeof(best), "%s/%s", path, name);
                    snprintf(best_triple, sizeof(best_triple), "%s", path);
                    if (runtime_kind_begins_shared(runtime->kind))
                    {
                        runtime->object_paths[RUNTIME_OBJECT_BEGIN] = runtime_copy_path(runtime, crt);
                    }
                    found = true;
                }
            }
        }
    }
    if (found)
    {
        runtime->gcc_directory = runtime_copy_path(runtime, best);
        runtime->gcc_versions = runtime_copy_path(runtime, best_triple);
    }
    return found && runtime->gcc_directory.length != 0;
}

// The first library directory (or with `gcc`, GCC's installation) that has `name`, probing each in order.
static String8 runtime_find_file(Runtime* runtime, const char* name, bool gcc)
{
    char path[BUSTER_RUNTIME_PATH_BYTES];
    String8 result = { 0 };
    if (gcc)
    {
        snprintf(path, sizeof(path), "%.*s/%s", (int)runtime->gcc_directory.length, runtime->gcc_directory.pointer, name);
        result = runtime_probe(runtime, path, false) ? runtime_copy_path(runtime, path) : result;
    }
    for (uint64_t d = 0; !gcc && result.length == 0 && d < BUSTER_ARRAY_LENGTH(runtime_library_directories); d += 1)
    {
        snprintf(path, sizeof(path), "%s/%s", runtime_library_directories[d], name);
        result = runtime_probe(runtime, path, false) ? runtime_copy_path(runtime, path) : result;
    }
    if (result.length == 0)
    {
        snprintf(runtime->failed_file, sizeof(runtime->failed_file), "%s", name);
    }
    return result;
}

// The identity (device and inode) of the first library directory's file named `name`, which runtime_find_file finds
// for the C library's crt objects, but without a Runtime or a probe recorded: link-foreign compares its inputs with
// glibc's start files and libc.a by it (foreign_link_startup_applies). False, with both 0, when no directory has one.
static bool runtime_library_identity(const char* name, uint64_t* device, uint64_t* inode)
{
    char path[BUSTER_RUNTIME_PATH_BYTES];
    bool found = false;
    *device = 0;
    *inode = 0;
    for (uint64_t d = 0; !found && d < BUSTER_ARRAY_LENGTH(runtime_library_directories); d += 1)
    {
        struct stat status;
        snprintf(path, sizeof(path), "%s/%s", runtime_library_directories[d], name);
        found = os_stat(path, &status) == 0 && S_ISREG(status.st_mode);
        *device = found ? (uint64_t)status.st_dev : 0;
        *inode = found ? (uint64_t)status.st_ino : 0;
    }
    return found;
}

// The first of GCC's installation and the library directories that has `name`, as -L finds a static executable's
// archive there, probing each in order; an empty path if none has it.
static String8 runtime_find_archive(Runtime* runtime, const char* name)
{
    char path[BUSTER_RUNTIME_PATH_BYTES];
    snprintf(path, sizeof(path), "%.*s/%s", (int)runtime->gcc_directory.length, runtime->gcc_directory.pointer, name);
    String8 result = runtime_probe(runtime, path, false) ? runtime_copy_path(runtime, path) : (String8){ 0 };
    for (uint64_t d = 0; result.length == 0 && d < BUSTER_ARRAY_LENGTH(runtime_library_directories); d += 1)
    {
        snprintf(path, sizeof(path), "%s/%s", runtime_library_directories[d], name);
        result = runtime_probe(runtime, path, false) ? runtime_copy_path(runtime, path) : result;
    }
    return result;
}

// A static executable's archives, in the order of the driver's group: GCC's libgcc.a and libgcc_eh.a, then
// libatomic_asneeded.a if GCC has it, and libc.a.
static RuntimeError runtime_search_archives(Runtime* runtime)
{
    static const char* const names[] = {
        "libgcc.a",
        "libgcc_eh.a",
        "libatomic_asneeded.a",
        "libc.a",
    };
    _Static_assert(BUSTER_ARRAY_LENGTH(names) <= BUSTER_RUNTIME_ARCHIVES, "the group's archives fit");
    RuntimeError result = RUNTIME_ERROR_NONE;
    for (uint32_t i = 0; result == RUNTIME_ERROR_NONE && i < BUSTER_ARRAY_LENGTH(names); i += 1)
    {
        const bool gcc = i < 2;
        const bool optional = i == 2;
        const String8 path = gcc ? runtime_find_file(runtime, names[i], true) : runtime_find_archive(runtime, names[i]);
        if (path.length != 0)
        {
            runtime->archives[runtime->archive_count].path = path;
            runtime->archive_count += 1;
        }
        else if (!optional)
        {
            result = RUNTIME_ERROR_MISSING;
            snprintf(runtime->failed_file, sizeof(runtime->failed_file), "%s", names[i]);
        }
    }
    return result;
}

// Each kind's crt objects, by RuntimeObject, as GCC's driver links them.
static const char* const runtime_object_names[RUNTIME_KINDS][RUNTIME_OBJECTS] = {
    [RUNTIME_KIND_DYNAMIC] = {
        [RUNTIME_OBJECT_START] = "Scrt1.o",
        [RUNTIME_OBJECT_INIT_PROLOGUE] = "crti.o",
        [RUNTIME_OBJECT_BEGIN] = "crtbeginS.o",
        [RUNTIME_OBJECT_END] = "crtendS.o",
        [RUNTIME_OBJECT_INIT_EPILOGUE] = "crtn.o",
    },
    [RUNTIME_KIND_STATIC] = {
        [RUNTIME_OBJECT_START] = "crt1.o",
        [RUNTIME_OBJECT_INIT_PROLOGUE] = "crti.o",
        [RUNTIME_OBJECT_BEGIN] = "crtbeginT.o",
        [RUNTIME_OBJECT_END] = "crtend.o",
        [RUNTIME_OBJECT_INIT_EPILOGUE] = "crtn.o",
    },
    // No start object: its path stays empty.
    [RUNTIME_KIND_SHARED] = {
        [RUNTIME_OBJECT_INIT_PROLOGUE] = "crti.o",
        [RUNTIME_OBJECT_BEGIN] = "crtbeginS.o",
        [RUNTIME_OBJECT_END] = "crtendS.o",
        [RUNTIME_OBJECT_INIT_EPILOGUE] = "crtn.o",
    },
    [RUNTIME_KIND_STATIC_PIE] = {
        [RUNTIME_OBJECT_START] = "rcrt1.o",
        [RUNTIME_OBJECT_INIT_PROLOGUE] = "crti.o",
        [RUNTIME_OBJECT_BEGIN] = "crtbeginS.o",
        [RUNTIME_OBJECT_END] = "crtendS.o",
        [RUNTIME_OBJECT_INIT_EPILOGUE] = "crtn.o",
    },
    [RUNTIME_KIND_NO_PIE] = {
        [RUNTIME_OBJECT_START] = "crt1.o",
        [RUNTIME_OBJECT_INIT_PROLOGUE] = "crti.o",
        [RUNTIME_OBJECT_BEGIN] = "crtbegin.o",
        [RUNTIME_OBJECT_END] = "crtend.o",
        [RUNTIME_OBJECT_INIT_EPILOGUE] = "crtn.o",
    },
};

// libgcc_s.so.1, which GCC's driver names as needed after libgcc.a: in GCC's installation, as -lgcc_s finds GCC's
// libgcc_s.so first in its -L directories, then in the library directories, which the script or link it finds there
// names (GROUP ( libgcc_s.so.1 -lgcc ) on Debian and Ubuntu, an absolute path elsewhere). Each path is probed, so that
// one installed later leaves the runtime stale. A runtime without it is no failure: empty, and failed_file as it was.
static String8 runtime_find_gcc_s(Runtime* runtime)
{
    static const char name[] = "libgcc_s.so.1";
    char failed[sizeof(runtime->failed_file)];
    memcpy(failed, runtime->failed_file, sizeof(failed));
    const uint32_t first_probe = runtime->probe_count;
    String8 result = runtime_find_file(runtime, name, true);
    result = result.length != 0 ? result : runtime_find_file(runtime, name, false);
    for (uint32_t p = first_probe; p < runtime->probe_count; p += 1)
    {
        runtime->probes[p].deferred = true;
    }
    if (result.length == 0)
    {
        memcpy(runtime->failed_file, failed, sizeof(failed));
    }
    return result;
}

static RuntimeError runtime_search(Runtime* runtime)
{
    RuntimeError result = runtime_find_gcc(runtime, runtime_gcc_bases, BUSTER_ARRAY_LENGTH(runtime_gcc_bases)) ? RUNTIME_ERROR_NONE : RUNTIME_ERROR_MISSING;
    if (result != RUNTIME_ERROR_NONE)
    {
        snprintf(runtime->failed_file, sizeof(runtime->failed_file), "crtbeginS.o in a GCC installation");
    }
    for (uint32_t i = 0; result == RUNTIME_ERROR_NONE && i < RUNTIME_OBJECTS; i += 1)
    {
        const bool gcc = i == RUNTIME_OBJECT_BEGIN || i == RUNTIME_OBJECT_END;
        const char* name = runtime_object_names[runtime->kind][i];
        const bool selected_begin = i == RUNTIME_OBJECT_BEGIN && runtime_kind_begins_shared(runtime->kind);
        if (!selected_begin)
        {
            runtime->object_paths[i] = name != 0 ? runtime_find_file(runtime, name, gcc) : (String8){ 0 };
        }
        result = name == 0 || runtime->object_paths[i].length != 0 ? result : RUNTIME_ERROR_MISSING;
    }
    // A dynamic PIE's and a shared library's: libgcc.a, the first archive, libgcc_s.so.1 if the system has it, then
    // libc.so's script, which names the second archive.
    if (result == RUNTIME_ERROR_NONE && !runtime_kind_is_static(runtime->kind))
    {
        runtime->archives[0].path = runtime_find_file(runtime, "libgcc.a", true);
        runtime->archive_count = runtime->archives[0].path.length != 0 ? 1 : 0;
        runtime->gcc_s_path = runtime->archive_count != 0 ? runtime_find_gcc_s(runtime) : (String8){ 0 };
        runtime->libc_script = runtime->archive_count != 0 ? runtime_find_file(runtime, "libc.so", false) : (String8){ 0 };
        result = runtime->libc_script.length != 0 ? result : RUNTIME_ERROR_MISSING;
    }
    else if (result == RUNTIME_ERROR_NONE)
    {
        result = runtime_search_archives(runtime);
    }
    return result;
}

// ---------------------------------------------------------------------------------------------------------------------
// The script, the kinds and the names the linker defines

static RuntimeError runtime_fail_import(Runtime* runtime, String8 path, ImportResult import)
{
    runtime->import = import;
    snprintf(runtime->failed_file, sizeof(runtime->failed_file), "%.*s", (int)path.length, path.pointer);
    return RUNTIME_ERROR_IMPORT;
}

// Reads libc.so's script: libc.so.6, libc_nonshared.a, and the loader as needed. Each must be an absolute path. The
// archive follows those the search found (libgcc.a), as libc.so follows -lgcc on the driver's line.
static RuntimeError runtime_read_script(Runtime* runtime)
{
    RuntimeError result = RUNTIME_ERROR_NONE;
    const uint32_t nonshared = runtime->archive_count;
    bool archived = false;
    const String8 bytes = runtime_read(runtime, runtime->libc_script, &result);
    ImportScript script = { 0 };
    const ImportResult parsed = result == RUNTIME_ERROR_NONE ? import_script(&script, bytes, &runtime->files) : (ImportResult){ 0 };
    if (result == RUNTIME_ERROR_NONE && parsed.error != IMPORT_ERROR_NONE)
    {
        result = runtime_fail_import(runtime, runtime->libc_script, parsed);
    }
    for (uint32_t i = 0; result == RUNTIME_ERROR_NONE && i < script.input_count; i += 1)
    {
        const ImportScriptInput* input = &script.inputs[i];
        char path[BUSTER_RUNTIME_PATH_BYTES];
        snprintf(path, sizeof(path), "%.*s", (int)input->name.length, input->name.pointer);
        const uint64_t length = input->name.length;
        const bool absolute = !input->library && length > 0 && input->name.pointer[0] == '/';
        const bool archive = absolute && length > 2 && memcmp(input->name.pointer + length - 2, ".a", 2) == 0;
        const bool found = absolute && runtime_probe(runtime, path, false);
        if (!found)
        {
            result = RUNTIME_ERROR_MISSING;
            snprintf(runtime->failed_file, sizeof(runtime->failed_file), "%s", path);
        }
        else if (archive)
        {
            runtime->archives[runtime->archive_count].path = runtime_copy_path(runtime, path);
            archived = true;
        }
        else if (input->as_needed)
        {
            runtime->loader_path = runtime_copy_path(runtime, path);
        }
        else
        {
            runtime->libc_path = runtime_copy_path(runtime, path);
        }
    }
    runtime->archive_count += archived ? 1 : 0;
    if (result == RUNTIME_ERROR_NONE && (runtime->libc_path.length == 0 || !archived || runtime->archives[nonshared].path.length == 0))
    {
        result = RUNTIME_ERROR_MISSING;
        snprintf(runtime->failed_file, sizeof(runtime->failed_file), "libc.so.6 or libc_nonshared.a in %.*s", (int)runtime->libc_script.length,
                 runtime->libc_script.pointer);
    }
    return result;
}

// The script reader also serves callers that need its interpreter path alone. Keep its existing absolute-path and
// file-presence checks, and require an as-needed loader entry without reading or importing that library's contents.
static RuntimeError runtime_read_interpreter(Runtime* runtime)
{
    RuntimeError result = runtime_read_script(runtime);
    if (result == RUNTIME_ERROR_NONE && runtime->loader_path.length == 0)
    {
        result = RUNTIME_ERROR_MISSING;
        snprintf(runtime->failed_file, sizeof(runtime->failed_file), "dynamic loader in %.*s", (int)runtime->libc_script.length, runtime->libc_script.pointer);
    }
    result = result == RUNTIME_ERROR_NONE && runtime->probes_full ? RUNTIME_ERROR_MEMORY : result;
    if (result != RUNTIME_ERROR_NONE)
    {
        runtime->loader_path = (String8){ 0 };
    }
    return result;
}

static RuntimeError runtime_discover_interpreter(Runtime* runtime)
{
    *runtime = (Runtime){ 0 };
    runtime->files = arena_reserve(BUSTER_RUNTIME_FILES_BYTES);
    runtime->probe_capacity = BUSTER_RUNTIME_MAX_PROBES;
    runtime->probes = BUSTER_ARENA_PUSH_ARRAY(&runtime->files, RuntimeProbe, runtime->probe_capacity);
    RuntimeError result = runtime->probes != 0 ? RUNTIME_ERROR_NONE : RUNTIME_ERROR_MEMORY;
    if (result == RUNTIME_ERROR_NONE)
    {
        runtime->libc_script = runtime_find_file(runtime, "libc.so", false);
        result = runtime->libc_script.length != 0 ? runtime_read_interpreter(runtime) : RUNTIME_ERROR_MISSING;
    }
    return result;
}

static RuntimeError runtime_discover(Runtime* runtime, RuntimeKind kind)
{
    RuntimeError result = runtime_begin(runtime) ? RUNTIME_ERROR_NONE : RUNTIME_ERROR_MEMORY;
    runtime->kind = kind;
    if (result == RUNTIME_ERROR_NONE)
    {
        result = runtime_search(runtime);
    }
    if (result == RUNTIME_ERROR_NONE && !runtime_kind_is_static(kind))
    {
        result = runtime_read_script(runtime);
    }
    return result == RUNTIME_ERROR_NONE && runtime->probes_full ? RUNTIME_ERROR_MEMORY : result;
}

// The section's contents in an object, by name: Scrt1.o's .note.ABI-tag.
static String8 runtime_section(String8 bytes, const char* name)
{
    ImportElf elf;
    String8 result = { 0 };
    const bool valid = import_elf(&elf, bytes, ET_REL, NULL).error == IMPORT_ERROR_NONE;
    for (uint32_t index = 1; valid && index < elf.section_count && result.length == 0; index += 1)
    {
        const Elf64_Shdr header = import_section_header(&elf, index);
        String8 section_name = { 0 };
        if (import_section_name(&elf, &header, &section_name) && import_equal(section_name, name))
        {
            result = import_section_bytes(&elf, &header);
        }
    }
    return result;
}

// The names the direct path's linker defines (BUSTER_LINK_SOURCE_LINKER) when something refers to one, as lld does when
// no object defines it, each with its supported output kinds (a bit per RuntimeKind). The executable image bounds
// follow GNU ld, including its __etext alias and empty preinit bounds; shared-library admission is unchanged:
//   - every kind: the bounds of the init and fini arrays, which step 4's executables define, and the GOT's
//     _GLOBAL_OFFSET_TABLE_, which GNU as names in an object with a GOT reference; and __dso_handle, the image's start,
//     which crtbegin.o otherwise defines and a link without GCC's startup objects has from lld and mold;
//   - the PIEs and a shared library: .dynamic's address (_DYNAMIC, through which libc.a's member that relocates a static
//     PIE finds it);
//   - every executable (dynamic PIE, static executable and static PIE): the ELF header's address (__ehdr_start,
//     through which libc.a's startup finds the program headers) and the image's start; the preinit array's bounds;
//     the ends of the text and the file-backed data; the start of .bss; and the end of the image;
//   - a static executable alone: its IRELATIVE relocations' bounds (__rela_iplt_start and __rela_iplt_end, which
//     libc.a's startup applies for its IFUNCs). A static PIE's are in .rela.dyn, which its startup applies with the
//     others, and libc.a's weak references to the bounds bind to nothing, as GNU ld and lld leave them.
#define BUSTER_RUNTIME_KIND_BIT(kind) (1u << (kind))
#define BUSTER_RUNTIME_EVERY_KIND ((1u << RUNTIME_KINDS) - 1)
#define BUSTER_RUNTIME_DYNAMIC_SECTION_KINDS                                                                                                              \
    (BUSTER_RUNTIME_KIND_BIT(RUNTIME_KIND_DYNAMIC) | BUSTER_RUNTIME_KIND_BIT(RUNTIME_KIND_STATIC_PIE) | BUSTER_RUNTIME_KIND_BIT(RUNTIME_KIND_SHARED) |                \
     BUSTER_RUNTIME_KIND_BIT(RUNTIME_KIND_NO_PIE))
#define BUSTER_RUNTIME_STATIC_KINDS (BUSTER_RUNTIME_KIND_BIT(RUNTIME_KIND_STATIC) | BUSTER_RUNTIME_KIND_BIT(RUNTIME_KIND_STATIC_PIE))
#define BUSTER_RUNTIME_EXECUTABLE_KINDS (BUSTER_RUNTIME_STATIC_KINDS | BUSTER_RUNTIME_KIND_BIT(RUNTIME_KIND_DYNAMIC) | BUSTER_RUNTIME_KIND_BIT(RUNTIME_KIND_NO_PIE))

// The names' columns' rows, a name and the kinds it is defined for. .data's start, __data_start and data_start (#4906):
// Scrt1.o defines both in its own .data contribution, which the linker places wherever that contribution lands; as GNU
// ld's script defines them at the section's start, binding gives a runtime's definition of either to the linker
// (bind_data_start_linker). _TLS_MODULE_BASE_ is the gnu2 TLS descriptor module base: a local hidden TLS symbol at the
// start of the module's TLS segment.
#define BUSTER_RUNTIME_LINKER_NAMES(X)                                   \
    X("_GLOBAL_OFFSET_TABLE_", BUSTER_RUNTIME_EVERY_KIND)                \
    X("__init_array_start", BUSTER_RUNTIME_EVERY_KIND)                   \
    X("__init_array_end", BUSTER_RUNTIME_EVERY_KIND)                     \
    X("__fini_array_start", BUSTER_RUNTIME_EVERY_KIND)                   \
    X("__fini_array_end", BUSTER_RUNTIME_EVERY_KIND)                     \
    X("_DYNAMIC", BUSTER_RUNTIME_DYNAMIC_SECTION_KINDS)                  \
    X("__ehdr_start", BUSTER_RUNTIME_EXECUTABLE_KINDS)                   \
    X("__executable_start", BUSTER_RUNTIME_EXECUTABLE_KINDS)             \
    X("__preinit_array_start", BUSTER_RUNTIME_EXECUTABLE_KINDS)          \
    X("__preinit_array_end", BUSTER_RUNTIME_EXECUTABLE_KINDS)            \
    X("__rela_iplt_start", BUSTER_RUNTIME_KIND_BIT(RUNTIME_KIND_STATIC)) \
    X("__rela_iplt_end", BUSTER_RUNTIME_KIND_BIT(RUNTIME_KIND_STATIC))   \
    X("_etext", BUSTER_RUNTIME_EXECUTABLE_KINDS)                         \
    X("etext", BUSTER_RUNTIME_EXECUTABLE_KINDS)                          \
    X("__etext", BUSTER_RUNTIME_EXECUTABLE_KINDS)                        \
    X("_edata", BUSTER_RUNTIME_EXECUTABLE_KINDS)                         \
    X("edata", BUSTER_RUNTIME_EXECUTABLE_KINDS)                          \
    X("__bss_start", BUSTER_RUNTIME_EXECUTABLE_KINDS)                    \
    X("_end", BUSTER_RUNTIME_EXECUTABLE_KINDS)                           \
    X("end", BUSTER_RUNTIME_EXECUTABLE_KINDS)                            \
    X("__data_start", BUSTER_RUNTIME_EXECUTABLE_KINDS)                   \
    X("data_start", BUSTER_RUNTIME_EXECUTABLE_KINDS)                     \
    X("__dso_handle", BUSTER_RUNTIME_EVERY_KIND)                         \
    X("_TLS_MODULE_BASE_", BUSTER_RUNTIME_EVERY_KIND)

#define BUSTER_RUNTIME_LINKER_NAME_TEXT(text, kinds) text,
#define BUSTER_RUNTIME_LINKER_NAME_LENGTH(text, kinds) sizeof(text) - 1,
#define BUSTER_RUNTIME_LINKER_NAME_KINDS(text, kinds) kinds,

// The columns; an entry past the last name is of no kind.
static const char* const runtime_linker_names[] = { BUSTER_RUNTIME_LINKER_NAMES(BUSTER_RUNTIME_LINKER_NAME_TEXT) };
static const uint8_t runtime_linker_lengths[32] = { BUSTER_RUNTIME_LINKER_NAMES(BUSTER_RUNTIME_LINKER_NAME_LENGTH) };
static const uint8_t runtime_linker_kinds[32] = { BUSTER_RUNTIME_LINKER_NAMES(BUSTER_RUNTIME_LINKER_NAME_KINDS) };

// Whether the name is one of the names the linker of a runtime of `kind` defines: every name's kind and length at once,
// then the bytes of the few that pass. Each symbol of a link asks; measuring the names here with strlen made a link's
// time depend, by 2%, on where the build placed their literals (#5845).
static bool runtime_linker_name(RuntimeKind kind, const uint8_t* bytes, uint32_t length)
{
    const __m256i lengths = _mm256_loadu_si256((const __m256i*)runtime_linker_lengths);
    const __m256i kinds = _mm256_loadu_si256((const __m256i*)runtime_linker_kinds);
    const __mmask32 defined = _mm256_test_epi8_mask(kinds, _mm256_set1_epi8((char)BUSTER_RUNTIME_KIND_BIT(kind)));
    uint32_t candidates = length <= UINT8_MAX ? _mm256_mask_cmpeq_epi8_mask(defined, lengths, _mm256_set1_epi8((char)length)) : 0;
    bool result = false;
    while (candidates != 0 && !result)
    {
        result = memcmp(runtime_linker_names[__builtin_ctz(candidates)], bytes, length) == 0;
        candidates &= candidates - 1;
    }
    return result;
}

// Whether a runtime of `kind` is libc.a's, with archives and without a shared library: a static executable's or a static
// PIE's.
static bool runtime_kind_is_static(RuntimeKind kind)
{
    return (BUSTER_RUNTIME_STATIC_KINDS & BUSTER_RUNTIME_KIND_BIT(kind)) != 0;
}

// Whether a runtime of `kind` is a dynamically linked executable's, with the program interpreter: a dynamic PIE's or a
// position-dependent one's (-no-pie).
static bool runtime_kind_is_dynamic_executable(RuntimeKind kind)
{
    return kind == RUNTIME_KIND_DYNAMIC || kind == RUNTIME_KIND_NO_PIE;
}

static void runtime_release(Runtime* runtime)
{
    arena_release(&runtime->files);
}

// ---------------------------------------------------------------------------------------------------------------------
// Libraries a link names (-l)

// Reads the names library `bytes`' DT_NEEDED entries give, before its first DT_NULL, into `versions`, the array pushed
// from `arena`: RUNTIME_ERROR_IMPORT if they can't be read (import_library has checked its .dynamic), or
// RUNTIME_ERROR_MEMORY. A library without .dynamic has none. A pass over a few entries per library, beside its import.
static BUSTER_MAYBE_UNUSED RuntimeError runtime_library_dependencies(String8 bytes, Arena* arena, RuntimeLibraryVersions* versions)
{
    ImportElf elf;
    RuntimeError result = import_elf(&elf, bytes, ET_DYN, arena).error == IMPORT_ERROR_NONE ? RUNTIME_ERROR_NONE : RUNTIME_ERROR_IMPORT;
    uint32_t dynamic = 0;
    for (uint32_t index = 1; result == RUNTIME_ERROR_NONE && dynamic == 0 && index < elf.section_count; index += 1)
    {
        dynamic = import_section_header(&elf, index).sh_type == SHT_DYNAMIC ? index : 0;
    }
    const Elf64_Shdr header = dynamic != 0 ? import_section_header(&elf, dynamic) : (Elf64_Shdr){ 0 };
    uint64_t count = 0;
    const bool table = dynamic != 0 && import_table(&header, sizeof(Elf64_Dyn), &count);
    const bool linked = table && header.sh_link != SHN_UNDEF && header.sh_link < elf.section_count &&
                        import_section_header(&elf, header.sh_link).sh_type == SHT_STRTAB;
    result = dynamic != 0 && !linked ? RUNTIME_ERROR_IMPORT : result;
    const Elf64_Shdr strings_header = linked ? import_section_header(&elf, header.sh_link) : header;
    const String8 strings = linked ? import_section_bytes(&elf, &strings_header) : (String8){ 0 };
    const String8 entries = linked ? import_section_bytes(&elf, &header) : (String8){ 0 };
    String8* names = result == RUNTIME_ERROR_NONE && linked ? BUSTER_ARENA_PUSH_ARRAY(arena, String8, count + 1) : 0;
    result = result == RUNTIME_ERROR_NONE && linked && names == 0 ? RUNTIME_ERROR_MEMORY : result;
    uint32_t found = 0;
    bool ended = false;
    String8 runpath = { 0 };
    String8 rpath = { 0 };
    for (uint64_t i = 0; result == RUNTIME_ERROR_NONE && names != 0 && !ended && i < count; i += 1)
    {
        Elf64_Dyn entry;
        memcpy(&entry, entries.pointer + i * sizeof(entry), sizeof(entry));
        ended = entry.d_tag == DT_NULL;
        if (entry.d_tag == DT_NEEDED)
        {
            result = import_string(strings, entry.d_un.d_val, &names[found]) ? result : RUNTIME_ERROR_IMPORT;
            found += result == RUNTIME_ERROR_NONE ? 1 : 0;
        }
        else if ((entry.d_tag == DT_RUNPATH && runpath.length == 0) || (entry.d_tag == DT_RPATH && rpath.length == 0))
        {
            String8 path = { 0 };
            result = import_string(strings, entry.d_un.d_val, &path) ? result : RUNTIME_ERROR_IMPORT;
            runpath = entry.d_tag == DT_RUNPATH ? path : runpath;
            rpath = entry.d_tag == DT_RPATH ? path : rpath;
        }
    }
    versions->dependencies = names;
    versions->dependency_count = found;
    versions->search_path = runpath.length != 0 ? runpath : rpath;
    return result;
}

// The name of `library`'s version definition that `index` (import_library's, for the direct path's libraries moved past
// the libraries' before it) names, or nothing for VER_NDX_LOCAL and VER_NDX_GLOBAL, which are no version.
static String8 runtime_library_version_name(const ImportLibrary* library, uint16_t index)
{
    String8 result = { 0 };
    for (uint32_t v = 0; index > VER_NDX_GLOBAL && result.length == 0 && v < library->version_count; v += 1)
    {
        result = library->versions[v].index == index && !library->versions[v].base ? library->versions[v].name : result;
    }
    return result;
}

// Reads what import_library leaves out of `library`'s versions, from `bytes`, into `versions`, its arrays pushed from
// `arena`; `shift` is how far the library's version indices were moved past others' (0 where they weren't), which its
// references' indices in .gnu.version are not. Its version needs (.gnu.version_r), as
// the loader walks them: a chain of entries by vn_next, each with a chain of auxiliary entries by vna_next, to 0, each
// auxiliary entry an index (vna_other without its top bit, VER_NEED_HIDDEN, as glibc's loader and lld mask it), the
// name of the version it requires, its hash and weakness, and the entry's file, which binding checks as the loader
// does (RuntimeVersionNeeds, bind_library_versions). Each reference's index (ImportReferences.version) names one of
// them, or one of the library's own version definitions, with no file, or for VER_NDX_LOCAL and VER_NDX_GLOBAL, no
// version. Then its hidden exports' names' lengths and hashes (RuntimeHiddenExports). RUNTIME_ERROR_IMPORT, with
// `import` saying where, for version needs that don't read (an entry outside its section, a string outside its
// table, a version's name empty, more entries than the section has room for, which only overlapping entries make) and
// for a reference whose index names nothing, as GNU ld refuses them, where the loader would read past the section or
// take the reference as unversioned; RUNTIME_ERROR_MEMORY. A walk over the library's few version needs and its
// references' indices, beside its import, which read .dynsym: the needs by index in a table, so that each reference's
// is one load.
static BUSTER_MAYBE_UNUSED RuntimeError runtime_library_versions(const ImportLibrary* library, String8 bytes, uint16_t shift, Arena* arena, RuntimeLibraryVersions* versions_out,
                                            ImportResult* import)
{
    ImportElf elf;
    ImportLibrarySections sections = { 0 };
    ImportDynamicSymbols symbols = { 0 };
    RuntimeError result = import_elf(&elf, bytes, ET_DYN, arena).error == IMPORT_ERROR_NONE ? RUNTIME_ERROR_NONE : RUNTIME_ERROR_IMPORT;
    uint32_t verneed = 0;
    for (uint32_t index = 1; result == RUNTIME_ERROR_NONE && index < elf.section_count; index += 1)
    {
        const uint32_t type = import_section_header(&elf, index).sh_type;
        sections.dynsym = type == SHT_DYNSYM && sections.dynsym == 0 ? index : sections.dynsym;
        sections.versym = type == SHT_GNU_versym && sections.versym == 0 ? index : sections.versym;
        verneed = type == SHT_GNU_verneed && verneed == 0 ? index : verneed;
    }
    // The names' table, which the hidden exports' names are slices of (import_library has checked it).
    result = result == RUNTIME_ERROR_NONE && import_library_symbols(&elf, &sections, &symbols).error != IMPORT_ERROR_NONE ? RUNTIME_ERROR_IMPORT : result;
    const uint64_t versym_offset = result == RUNTIME_ERROR_NONE && sections.versym != 0 ? import_section_header(&elf, sections.versym).sh_offset : 0;
    const Elf64_Shdr needs_header = verneed != 0 ? import_section_header(&elf, verneed) : (Elf64_Shdr){ 0 };
    const bool needs_linked = verneed != 0 && needs_header.sh_link != SHN_UNDEF && needs_header.sh_link < elf.section_count &&
                              import_section_header(&elf, needs_header.sh_link).sh_type == SHT_STRTAB;
    const Elf64_Shdr needs_strings_header = needs_linked ? import_section_header(&elf, needs_header.sh_link) : needs_header;
    const String8 needs = needs_linked ? import_section_bytes(&elf, &needs_header) : (String8){ 0 };
    const String8 needs_strings = needs_linked ? import_section_bytes(&elf, &needs_strings_header) : (String8){ 0 };
    // Entries and auxiliary entries are 16 bytes each, which a file the loader reads doesn't overlap: at most one per 16
    // bytes of the section, which bounds the walk.
    const uint64_t capacity = needs.length / sizeof(Elf64_Vernaux);
    String8* need_names = result == RUNTIME_ERROR_NONE ? BUSTER_ARENA_PUSH_ARRAY(arena, String8, capacity + 1) : 0;
    uint32_t* need_hashes = result == RUNTIME_ERROR_NONE ? BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, capacity + 1) : 0;
    bool* need_weak = result == RUNTIME_ERROR_NONE ? BUSTER_ARENA_PUSH_ARRAY(arena, bool, capacity + 1) : 0;
    String8* need_files = result == RUNTIME_ERROR_NONE ? BUSTER_ARENA_PUSH_ARRAY(arena, String8, capacity + 1) : 0;
    uint16_t* need_indices = result == RUNTIME_ERROR_NONE ? BUSTER_ARENA_PUSH_ARRAY(arena, uint16_t, capacity + 1) : 0;
    result = result == RUNTIME_ERROR_NONE && (need_names == 0 || need_hashes == 0 || need_weak == 0 || need_files == 0 || need_indices == 0) ? RUNTIME_ERROR_MEMORY
                                                                                                                                              : result;
    // Where a record didn't read, in the file.
    uint64_t failed = needs_header.sh_offset;
    result = result == RUNTIME_ERROR_NONE && verneed != 0 && !needs_linked ? RUNTIME_ERROR_IMPORT : result;
    uint32_t need_count = 0;
    uint16_t top = 0;
    uint64_t budget = capacity;
    uint64_t offset = 0;
    bool entries = result == RUNTIME_ERROR_NONE && needs.length != 0;
    while (entries)
    {
        Elf64_Verneed need = { 0 };
        bool read = budget != 0 && import_within(needs.length, offset, sizeof(need));
        if (read)
        {
            memcpy(&need, needs.pointer + offset, sizeof(need));
            budget -= 1;
        }
        String8 file = { 0 };
        read = read && import_string(needs_strings, need.vn_file, &file);
        failed = read ? failed : needs_header.sh_offset + offset;
        uint64_t at = offset + need.vn_aux;
        bool auxiliaries = read;
        while (auxiliaries)
        {
            Elf64_Vernaux auxiliary = { 0 };
            read = budget != 0 && import_within(needs.length, at, sizeof(auxiliary));
            if (read)
            {
                memcpy(&auxiliary, needs.pointer + at, sizeof(auxiliary));
                budget -= 1;
            }
            String8 name = { 0 };
            read = read && import_string(needs_strings, auxiliary.vna_name, &name) && name.length != 0;
            if (read)
            {
                const uint16_t index = (uint16_t)(auxiliary.vna_other & 0x7fff);
                need_names[need_count] = name;
                need_hashes[need_count] = auxiliary.vna_hash;
                need_weak[need_count] = (auxiliary.vna_flags & VER_FLG_WEAK) != 0;
                need_files[need_count] = file;
                need_indices[need_count] = index;
                need_count += 1;
                top = index > top ? index : top;
            }
            failed = read ? failed : needs_header.sh_offset + at;
            auxiliaries = read && auxiliary.vna_next != 0;
            at += auxiliary.vna_next;
        }
        result = read ? result : RUNTIME_ERROR_IMPORT;
        entries = read && need.vn_next != 0;
        offset += need.vn_next;
    }
    // Each index's last auxiliary entry, plus 1, as the loader and lld keep it.
    uint32_t* slot = result == RUNTIME_ERROR_NONE ? BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, (uint64_t)top + 1) : 0;
    result = result == RUNTIME_ERROR_NONE && slot == 0 ? RUNTIME_ERROR_MEMORY : result;
    if (slot != 0)
    {
        memset(slot, 0, ((uint64_t)top + 1) * sizeof(uint32_t));
        for (uint32_t n = 0; n < need_count; n += 1)
        {
            slot[need_indices[n]] = n + 1;
        }
    }
    const ImportReferences* references = &library->references;
    const uint32_t reference_count = references->count;
    String8* versions = result == RUNTIME_ERROR_NONE ? BUSTER_ARENA_PUSH_ARRAY(arena, String8, (uint64_t)reference_count + 1) : 0;
    String8* files = result == RUNTIME_ERROR_NONE ? BUSTER_ARENA_PUSH_ARRAY(arena, String8, (uint64_t)reference_count + 1) : 0;
    result = result == RUNTIME_ERROR_NONE && (versions == 0 || files == 0) ? RUNTIME_ERROR_MEMORY : result;
    bool resolved = true;
    for (uint32_t r = 0; result == RUNTIME_ERROR_NONE && resolved && r < reference_count; r += 1)
    {
        const uint16_t index = references->version[r];
        const uint32_t n = index <= top ? slot[index] : 0;
        // A version of its own, as the loader takes an index its definitions give, which requires no file.
        const String8 defined = index > VER_NDX_GLOBAL && n == 0 ? runtime_library_version_name(library, (uint16_t)(index + shift)) : (String8){ 0 };
        versions[r] = n != 0 ? need_names[n - 1] : defined;
        files[r] = n != 0 ? need_files[n - 1] : (String8){ 0 };
        resolved = index <= VER_NDX_GLOBAL || versions[r].length != 0;
    }
    result = result == RUNTIME_ERROR_NONE && !resolved ? RUNTIME_ERROR_IMPORT : result;
    // The hidden exports' names' lengths, a masked 64-byte load each, then their hashes eight at a time, as
    // import_library gives its exports'.
    const ImportHiddenExports* others = &library->hidden;
    RuntimeHiddenExports hidden = {
        .name = others->name,
        .length = result == RUNTIME_ERROR_NONE ? BUSTER_ARENA_PUSH_ARRAY(arena, uint32_t, (uint64_t)others->count + 1) : 0,
        .hash = result == RUNTIME_ERROR_NONE ? BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, (uint64_t)others->count + 1) : 0,
        .version = others->version,
        .count = result == RUNTIME_ERROR_NONE ? others->count : 0,
    };
    result = result == RUNTIME_ERROR_NONE && (hidden.length == 0 || hidden.hash == 0) ? RUNTIME_ERROR_MEMORY : result;
    for (uint32_t h = 0; result == RUNTIME_ERROR_NONE && h < hidden.count; h += 1)
    {
        const uint64_t length = import_name_length(symbols.names, (uint64_t)((const char*)hidden.name[h] - symbols.names.pointer));
        result = length <= UINT32_MAX ? result : RUNTIME_ERROR_IMPORT;
        hidden.length[h] = (uint32_t)length;
    }
    if (result == RUNTIME_ERROR_NONE)
    {
        link_hash_names(hidden.name, hidden.length, hidden.count, hidden.hash);
    }
    if (result == RUNTIME_ERROR_IMPORT)
    {
        // The import read the library: what didn't is its version needs, or a reference's index in .gnu.version.
        *import = import_fail(IMPORT_ERROR_BOUNDS, resolved ? failed : versym_offset);
        import->section = resolved ? verneed : sections.versym;
    }
    versions_out->reference_versions = versions;
    versions_out->reference_files = files;
    versions_out->hidden = hidden;
    versions_out->needs = (RuntimeVersionNeeds){
        .name = need_names,
        .hash = need_hashes,
        .weak = need_weak,
        .file = need_files,
        .count = result == RUNTIME_ERROR_NONE ? need_count : 0,
    };
    return result;
}

static bool runtime_library_defines_version(const ImportLibrary* library, String8 name, uint32_t hash)
{
    bool defined = library->version_count == 0;
    for (uint32_t v = 0; !defined && v < library->version_count; v += 1)
    {
        const ImportVersion* definition = &library->versions[v];
        defined = definition->hash == hash && definition->name.length == name.length && memcmp(definition->name.pointer, name.pointer, name.length) == 0;
    }
    return defined;
}

