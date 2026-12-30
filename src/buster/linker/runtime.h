// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Finds the C runtime's files.
#pragma once

#include <buster/base.h>
#include <buster/string.h>
#include <buster/arena.h>
#include <buster/linker/import.h>
#include <buster/linker/runtime_paths.h>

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
RuntimeError runtime_discover_interpreter(Runtime* runtime);

bool runtime_library_identity(const char* name, uint64_t* device, uint64_t* inode);
void runtime_release(Runtime* runtime);
// Whether a runtime of `kind` is libc.a's, with archives and without a shared library: a static executable's or a static
// PIE's.
bool runtime_kind_is_static(RuntimeKind kind);
bool runtime_kind_is_dynamic_executable(RuntimeKind kind);
// The section's contents in an object, by name (Scrt1.o's .note.ABI-tag), and whether a name is one the linker of an
// output of `kind` defines (runtime_linker_names): link-foreign's.
String8 runtime_section(String8 bytes, const char* name);
bool runtime_linker_name(RuntimeKind kind, const uint8_t* bytes, uint32_t length);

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
bool runtime_library_defines_version(const ImportLibrary* library, String8 name, uint32_t hash);

// Each kind's crt objects, by RuntimeObject, as GCC's driver links them.
extern const char* const runtime_object_names[RUNTIME_KINDS][RUNTIME_OBJECTS];

RuntimeError runtime_library_dependencies(String8 bytes, Arena* arena, RuntimeLibraryVersions* versions);

String8 runtime_library_version_name(const ImportLibrary* library, uint16_t index);

RuntimeError runtime_library_versions(const ImportLibrary* library, String8 bytes, uint16_t shift, Arena* arena, RuntimeLibraryVersions* versions_out,
                                            ImportResult* import);
