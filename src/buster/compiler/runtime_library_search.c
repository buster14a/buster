// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The direct driver's ordered -l search, included by runtime.c after its library readers. Reuse the GCC installation
// that the runtime selected (and snapshots retain); never spawn a compiler or rescan GCC's versions per library.
// This is filesystem discovery, not a symbol/byte scan: keep the existing first-file-wins probing order. The selected
// GCC installation and the native prefix's lib64 (clang's ../../../../lib64 sibling) come before the existing system
// fallbacks. The other GCC-relative paths (prefix/<triple>/lib and lib64, and the installation's ../lib64) are left
// out: on a host with a cross or multilib sysroot they need not be native, while the native distros' libraries are in
// the GCC directory, the prefix's lib64 or the system directories below. This is not a general cross-toolchain/sysroot
// search.
// Scripts may name shared libraries by absolute path, relative path or -l. Other scripts and archives remain refused,
// except the already-imported libgcc.a, identified by device/inode rather than its spelling: Debian's libgcc_s.so
// GROUP names it after libgcc_s.so.1. That archive is whichever imported archive is named libgcc.a, not necessarily
// archives[0]. A different archive selected by -L must not silently disappear.

// A directory that ends in '/' takes a second one, as GNU ld and the foreign route (foreign_join) join a -L directory
// and a name, which a DT_NEEDED entry then spells for a script's input without a soname.
static bool runtime_libraries_in_directory(String8 directory, String8 name, bool exact, bool static_only, char* path, bool* archive)
{
    const bool valid = directory.pointer != 0 && directory.length != 0 && directory.length < BUSTER_RUNTIME_PATH_BYTES &&
                       name.pointer != 0 && name.length != 0 && name.length < BUSTER_RUNTIME_PATH_BYTES;
    bool found = false;
    *archive = false;
    const uint32_t begin = exact || !static_only ? 0 : 1;
    const uint32_t end = exact ? 1 : 2;
    for (uint32_t kind = begin; valid && !found && kind < end; kind += 1)
    {
        const int length = snprintf(path, BUSTER_RUNTIME_PATH_BYTES, "%.*s/%s%.*s%s", (int)directory.length, directory.pointer,
                                    exact ? "" : "lib", (int)name.length, name.pointer, exact ? "" : kind == 0 ? ".so" : ".a");
        struct stat status;
        found = length > 0 && length < BUSTER_RUNTIME_PATH_BYTES && stat(path, &status) == 0 && S_ISREG(status.st_mode);
        const bool named_archive = exact && name.length > 2 && memcmp(name.pointer + name.length - 2, ".a", 2) == 0;
        *archive = found && (exact ? named_archive : kind == 1);
    }
    return found;
}

// With exact, search the filename unchanged (a script's libgcc_s.so.1); otherwise libNAME.so then libNAME.a in EACH
// directory, or with static_only only libNAME.a. In particular, a user's archive wins over a shared library in a later
// user, GCC or system directory.
static bool runtime_libraries_search(const Runtime* runtime, String8 name, bool exact, bool static_only, const String8* directories,
                                     uint32_t directory_count, char* path, bool* archive)
{
    const String8 gcc = runtime->gcc_directory;
    const bool has_gcc = gcc.pointer != 0 && gcc.length != 0 && gcc.length < BUSTER_RUNTIME_PATH_BYTES;
    bool found = false;
    *archive = false;
    for (uint32_t d = 0; !found && d < directory_count; d += 1)
    {
        found = runtime_libraries_in_directory(directories[d], name, exact, static_only, path, archive);
    }
    if (!found && has_gcc)
    {
        found = runtime_libraries_in_directory(gcc, name, exact, static_only, path, archive);
    }
    static const char* const relatives[] = {
        "/../../../../lib64",
    };
    for (uint32_t d = 0; has_gcc && !found && d < BUSTER_ARRAY_LENGTH(relatives); d += 1)
    {
        char buffer[BUSTER_RUNTIME_PATH_BYTES];
        const int length = snprintf(buffer, sizeof(buffer), "%.*s%s", (int)gcc.length, gcc.pointer, relatives[d]);
        if (length > 0 && (uint64_t)length < sizeof(buffer))
        {
            const String8 directory = { .pointer = buffer, .length = (uint64_t)length };
            found = runtime_libraries_in_directory(directory, name, exact, static_only, path, archive);
        }
    }
    for (uint32_t d = 0; !found && d < BUSTER_ARRAY_LENGTH(runtime_library_directories); d += 1)
    {
        const String8 directory = { .pointer = (char*)runtime_library_directories[d], .length = strlen(runtime_library_directories[d]) };
        found = runtime_libraries_in_directory(directory, name, exact, static_only, path, archive);
    }
    return found;
}

// A -l name, the command line's or a script's: lib<name>.so then lib<name>.a, or for -l:<file> the file itself
// (#4197), as GNU ld and the foreign route (foreign_find) take it.
static bool runtime_libraries_find(const Runtime* runtime, String8 name, const String8* directories, uint32_t directory_count, char* path, bool* archive,
                                   bool static_only)
{
    const bool exact = name.length > 1 && name.pointer[0] == ':';
    const String8 file = {
        .pointer = name.pointer + (exact ? 1 : 0),
        .length = name.length - (exact ? 1 : 0),
    };
    return runtime_libraries_search(runtime, file, exact, static_only, directories, directory_count, path, archive);
}

// `name` in `directory`, in the root when `rooted`, or alone in the current directory for an empty one: the paths the
// foreign route tries for a script's input (foreign_find), which a DT_NEEDED entry then spells for a library without a
// soname (#4195).
static bool runtime_libraries_at(String8 directory, bool rooted, String8 name, char* path, bool* archive)
{
    const bool separated = directory.length != 0 || rooted;
    const uint64_t length = directory.length + (separated ? 1 : 0) + name.length;
    const bool valid = name.pointer != 0 && name.length != 0 && length < BUSTER_RUNTIME_PATH_BYTES;
    if (valid)
    {
        if (directory.length != 0)
        {
            memcpy(path, directory.pointer, directory.length);
        }
        if (separated)
        {
            path[directory.length] = '/';
        }
        memcpy(path + length - name.length, name.pointer, name.length);
        path[length] = 0;
    }
    struct stat status;
    const bool found = valid && stat(path, &status) == 0 && S_ISREG(status.st_mode);
    *archive = found && name.length > 2 && memcmp(name.pointer + name.length - 2, ".a", 2) == 0;
    return found;
}

// A relative INPUT's search, as lld's and the foreign route's (foreign_find): the script's directory, the current
// directory, then the library search. A -l input instead uses the same ordered search as a command-line -l. The caller
// retains ownership of every input slice.
static RuntimeError runtime_libraries_script_path(const Runtime* runtime, const char* script, const ImportScriptInput* input,
                                                  const String8* directories, uint32_t directory_count, bool static_only, char* path, bool* archive)
{
    const String8 name = input->name;
    RuntimeError result = name.pointer != 0 && name.length != 0 && name.length < BUSTER_RUNTIME_PATH_BYTES ? RUNTIME_ERROR_NONE : RUNTIME_ERROR_IMPORT;
    bool found = false;
    *archive = false;
    path[0] = 0;
    if (result == RUNTIME_ERROR_NONE && input->library)
    {
        found = runtime_libraries_find(runtime, name, directories, directory_count, path, archive, static_only);
    }
    else if (result == RUNTIME_ERROR_NONE && name.pointer[0] == '/')
    {
        memcpy(path, name.pointer, name.length);
        path[name.length] = 0;
        *archive = name.length > 2 && memcmp(name.pointer + name.length - 2, ".a", 2) == 0;
        found = true;
    }
    else if (result == RUNTIME_ERROR_NONE)
    {
        // The script's directory without the '/'s that end it, as GNU ld's ldirname gives it (-L pkg/ finds the script
        // at pkg//libscript.so and its input at pkg/bar.so), or the root for a script there (/bar.so, as lld spells
        // it, but not for one that begins with exactly two '/'s, which neither GNU ld nor lld takes for the root),
        // then the current directory, as the foreign route takes them (foreign_script_join).
        const char* slash = strrchr(script, '/');
        String8 directory = {
            .pointer = (char*)script,
            .length = slash != 0 ? (uint64_t)(slash - script) : 0,
        };
        while (directory.length != 0 && script[directory.length - 1] == '/')
        {
            directory.length -= 1;
        }
        const bool doubled = script[0] == '/' && script[1] == '/' && script[2] != '/';
        const bool rooted = directory.length == 0 && script[0] == '/' && !doubled;
        const String8 none = { 0 };
        found = directory.length != 0 && runtime_libraries_at(directory, false, name, path, archive);
        found = found || (rooted && runtime_libraries_at(none, true, name, path, archive));
        found = found || runtime_libraries_at(none, false, name, path, archive);
        found = found || runtime_libraries_search(runtime, name, true, static_only, directories, directory_count, path, archive);
    }
    result = result == RUNTIME_ERROR_NONE && !found ? RUNTIME_ERROR_MISSING : result;
    return result;
}

// The final path component is libgcc.a. A longer name that merely ends in those bytes is not that archive.
static bool runtime_libraries_libgcc_name(String8 path)
{
    const uint64_t length = path.length;
    const bool named = path.pointer != 0 && length >= 8 && memcmp(path.pointer + (length - 8), "libgcc.a", 8) == 0;
    return named && (length == 8 || path.pointer[length - 9] == '/');
}

static bool runtime_libraries_selected_libgcc(const Runtime* runtime, const char* path)
{
    struct stat input;
    bool same = stat(path, &input) == 0 && S_ISREG(input.st_mode);
    bool found = false;
    for (uint32_t a = 0; same && !found && a < runtime->archive_count; a += 1)
    {
        const String8 gcc = runtime->archives[a].path;
        struct stat selected;
        found = runtime_libraries_libgcc_name(gcc) && gcc.pointer != 0 && stat(gcc.pointer, &selected) == 0 && S_ISREG(selected.st_mode) &&
                selected.st_dev == input.st_dev && selected.st_ino == input.st_ino;
    }
    return same && found;
}

static RuntimeError runtime_libraries_script(RuntimeLibraries* libraries, const Runtime* runtime, const char* path, String8 bytes,
                                             const String8* directories, uint32_t directory_count, bool static_only, bool required, uint16_t* base)
{
    ImportScript script = { 0 };
    libraries->import = import_script(&script, bytes, &libraries->arena);
    RuntimeError result = libraries->import.error == IMPORT_ERROR_NONE ? RUNTIME_ERROR_NONE : RUNTIME_ERROR_IMPORT;
    if (result != RUNTIME_ERROR_NONE)
    {
        snprintf(libraries->failed, sizeof(libraries->failed), "%s", path);
    }
    const uint32_t count = script.input_count;
    const ImportScriptInput* const inputs = script.inputs;
    for (uint32_t i = 0; result == RUNTIME_ERROR_NONE && i < count; i += 1)
    {
        const ImportScriptInput input = inputs[i];
        char input_path[BUSTER_RUNTIME_PATH_BYTES];
        bool archive = false;
        result = runtime_libraries_script_path(runtime, path, &input, directories, directory_count, static_only, input_path, &archive);
        const bool provided = result == RUNTIME_ERROR_NONE && archive && runtime_libraries_selected_libgcc(runtime, input_path);
        result = result == RUNTIME_ERROR_NONE && archive && !provided ? RUNTIME_ERROR_ARCHIVE : result;
        if (result != RUNTIME_ERROR_NONE)
        {
            const int length = input.name.length < BUSTER_RUNTIME_PATH_BYTES ? (int)input.name.length : 0;
            snprintf(libraries->failed, sizeof(libraries->failed), "%s%.*s, which %s names", input.library ? "-l" : "", length,
                     input.name.pointer != 0 ? input.name.pointer : "", path);
        }
        // Only a -l input is searched: a relative path, found beside the script, in the current directory or in a
        // library directory, is named by that path, as GNU ld, lld and the foreign route name it (#4195).
        const bool retained = required && !input.as_needed;
        const bool again = result == RUNTIME_ERROR_NONE && !provided && runtime_libraries_again(libraries, input_path, input.library, retained);
        if (result == RUNTIME_ERROR_NONE && !provided && !again)
        {
            const String8 input_bytes = runtime_libraries_read(libraries, input_path, &result);
            if (result == RUNTIME_ERROR_NONE && !runtime_libraries_elf(input_bytes))
            {
                result = RUNTIME_ERROR_IMPORT;
                snprintf(libraries->failed, sizeof(libraries->failed), "%s, a script that %s names", input_path, path);
            }
            result = result == RUNTIME_ERROR_NONE ? runtime_libraries_add(libraries, input_path, input.library, input_bytes, base, retained) : result;
        }
    }
    return result;
}
