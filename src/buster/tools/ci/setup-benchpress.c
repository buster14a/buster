// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Stage the official Clang release and correctness tools in the 9700X private cache, verify its manifest on every
// use, and publish its PATH and environment entries. The shared lock is held by the job hook around this run.
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <ftw.h>
#include <limits.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <unistd.h>

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#include "../../string.c"
#include "../../sha256.c"
#include "../../file.c"
#include "../../os_calls.c"
#pragma GCC diagnostic pop

#define BUSTER_SETUP_VERSION "23.1.4"
#define BUSTER_SETUP_ARCHIVE "LLVM-" BUSTER_SETUP_VERSION "-Linux-X64"
#define BUSTER_SETUP_ARCHIVE_DIGEST "efdd1dbd089b99bfcfcde7b8eb1236163f2e88df5a981cca4f783ec9cb5e0378"
#define BUSTER_SETUP_LICENSE_DIGEST "8d85c1057d742e597985c7d4e6320b015a9139385cff4cbae06ffc0ebe89afee"
#define BUSTER_SETUP_ARCHIVE_URL "https://github.com/llvm/llvm-project/releases/download/llvmorg-" BUSTER_SETUP_VERSION "/" BUSTER_SETUP_ARCHIVE ".tar.zst"
#define BUSTER_SETUP_LICENSE_URL "https://raw.githubusercontent.com/llvm/llvm-project/7a941dfb2877a0b8cf30323fefa85ad019e0b0f5/llvm/LICENSE.TXT"

static char source_root[PATH_MAX];
static char cache_directory[PATH_MAX];
static char destination_directory[PATH_MAX];
static char temporary_directory[PATH_MAX];
static char tree_manifest_tool[PATH_MAX];

static void format_text(char* out, size_t capacity, const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    int length = vsnprintf(out, capacity, format, arguments);
    va_end(arguments);
    if (length < 0 || (size_t)length >= capacity)
    {
        fputs("setup-benchpress: path or command too long\n", stderr);
        exit(1);
    }
}

static int remove_entry(const char* path, const struct stat* info, int kind, struct FTW* walk)
{
    (void)info;
    (void)kind;
    (void)walk;
    return remove(path) == 0 || errno == ENOENT ? 0 : -1;
}

static bool remove_tree(const char* path)
{
    struct stat info;
    bool removed = lstat(path, &info) != 0 && errno == ENOENT;
    if (!removed)
    {
        removed = nftw(path, remove_entry, 32, FTW_DEPTH | FTW_PHYS) == 0;
    }
    return removed;
}

static void cleanup_setup(void)
{
    if (temporary_directory[0] != 0)
    {
        (void)remove_tree(temporary_directory);
        temporary_directory[0] = 0;
    }
    if (tree_manifest_tool[0] != 0)
    {
        (void)unlink(tree_manifest_tool);
        tree_manifest_tool[0] = 0;
    }
}

static void fail_setup(int status, const char* message)
{
    if (message != NULL)
    {
        fprintf(stderr, "setup-benchpress: %s\n", message);
    }
    cleanup_setup();
    exit(status == 0 ? 1 : status);
}

static bool make_directories(const char* path)
{
    char buffer[PATH_MAX];
    struct stat info;
    bool ok = path[0] != 0 && strlen(path) < sizeof(buffer);
    if (ok)
    {
        memcpy(buffer, path, strlen(path) + 1);
        for (char* at = buffer + 1; *at != 0; at += 1)
        {
            if (*at == '/')
            {
                *at = 0;
                ok = (mkdir(buffer, 0777) == 0 || errno == EEXIST) && ok;
                *at = '/';
            }
        }
        ok = ok && (mkdir(buffer, 0777) == 0 || errno == EEXIST);
        ok = ok && stat(buffer, &info) == 0 && S_ISDIR(info.st_mode);
    }
    return ok;
}

static int status_code(int raw)
{
    int result = raw < 0 ? 1 : WIFEXITED(raw) ? WEXITSTATUS(raw) : WIFSIGNALED(raw) ? 128 + WTERMSIG(raw) : 1;
    return result;
}

static int run_redirected(char** arguments, int stdout_fd, int stderr_fd)
{
    pid_t child = fork();
    int result = 1;
    if (child == 0)
    {
        bool ok = true;
        if (stdout_fd == -2)
        {
            int fd = open("/dev/null", O_WRONLY);
            ok = fd >= 0 && dup2(fd, STDOUT_FILENO) >= 0;
            if (fd >= 0)
            {
                close(fd);
            }
        }
        else if (stdout_fd >= 0 && dup2(stdout_fd, STDOUT_FILENO) < 0)
        {
            ok = false;
        }
        if (ok && stderr_fd == -2)
        {
            int fd = open("/dev/null", O_WRONLY);
            ok = fd >= 0 && dup2(fd, STDERR_FILENO) >= 0;
            if (fd >= 0)
            {
                close(fd);
            }
        }
        else if (ok && stderr_fd >= 0 && dup2(stderr_fd, STDERR_FILENO) < 0)
        {
            ok = false;
        }
        if (ok)
        {
            execvp(arguments[0], arguments);
        }
        _exit(127);
    }
    if (child > 0)
    {
        int raw = 0;
        pid_t waited = -1;
        do
        {
            waited = waitpid(child, &raw, 0);
        }
        while (waited < 0 && errno == EINTR);
        if (waited == child)
        {
            result = status_code(raw);
        }
    }
    return result;
}

static int run_simple(char** arguments)
{
    return run_redirected(arguments, -1, -1);
}

static int run_quiet(char** arguments)
{
    return run_redirected(arguments, -2, -2);
}

static char* capture_command(char** arguments, int* status_out)
{
    int descriptors[2];
    bool ok = pipe(descriptors) == 0;
    pid_t child = ok ? fork() : -1;
    if (child == 0)
    {
        close(descriptors[0]);
        bool closed = dup2(descriptors[1], STDOUT_FILENO) >= 0;
        close(descriptors[1]);
        if (closed)
        {
            execvp(arguments[0], arguments);
        }
        _exit(127);
    }
    char* data = NULL;
    int status = 1;
    if (child > 0)
    {
        close(descriptors[1]);
        size_t capacity = 1024;
        size_t length = 0;
        data = malloc(capacity);
        ok = data != NULL;
        bool reading = ok;
        while (reading)
        {
            if (length + 1 >= capacity)
            {
                capacity *= 2;
                char* grown = realloc(data, capacity);
                ok = grown != NULL;
                data = grown != NULL ? grown : data;
                reading = ok;
            }
            if (reading)
            {
                ssize_t got = read(descriptors[0], data + length, capacity - length - 1);
                if (got > 0)
                {
                    length += (size_t)got;
                }
                else if (got == 0)
                {
                    reading = false;
                }
                else if (errno != EINTR)
                {
                    ok = false;
                    reading = false;
                }
            }
        }
        close(descriptors[0]);
        int raw = 0;
        pid_t waited = -1;
        do
        {
            waited = waitpid(child, &raw, 0);
        }
        while (waited < 0 && errno == EINTR);
        if (!ok || waited != child)
        {
            free(data);
            data = NULL;
        }
        else
        {
            while (length > 0 && (data[length - 1] == '\n' || data[length - 1] == '\r'))
            {
                length -= 1;
            }
            data[length] = 0;
            status = status_code(raw);
        }
    }
    else if (ok)
    {
        close(descriptors[0]);
        close(descriptors[1]);
    }
    if (status_out != NULL)
    {
        *status_out = status;
    }
    return data;
}

static bool regular_file(const char* path)
{
    struct stat info;
    return stat(path, &info) == 0 && S_ISREG(info.st_mode);
}

static bool executable_file(const char* path)
{
    return access(path, X_OK) == 0;
}

static bool file_digest(const char* path, char hex[65])
{
    int descriptor = open(path, O_RDONLY);
    PerfSha256 hash = perf_sha256_start();
    bool ok = descriptor >= 0;
    bool reading = ok;
    unsigned char block[65536];
    while (reading)
    {
        ssize_t size = read(descriptor, block, sizeof(block));
        if (size > 0)
        {
            ok = perf_sha256_add(&hash, (PerfBytes){ .data = block, .size = (size_t)size }) && ok;
            reading = ok;
        }
        else if (size == 0)
        {
            reading = false;
        }
        else if (errno != EINTR)
        {
            ok = false;
            reading = false;
        }
    }
    if (descriptor >= 0)
    {
        ok = close(descriptor) == 0 && ok;
    }
    if (ok)
    {
        perf_sha256_finish(&hash, hex);
    }
    return ok;
}

static bool verify_digest(const char* path, const char* expected)
{
    char actual[65];
    bool ok = file_digest(path, actual) && strcmp(actual, expected) == 0;
    return ok;
}

static bool source_file(const char* root)
{
    char path[PATH_MAX];
    int length = snprintf(path, sizeof(path), "%s/src/buster/tools/ci/setup-benchpress.c", root);
    return length > 0 && (size_t)length < sizeof(path) && regular_file(path);
}

static bool resolve_source_root(void)
{
    bool found = false;
    const char* configured = getenv("BUSTER_SOURCE_ROOT");
    if (configured != NULL && configured[0] != 0 && source_file(configured))
    {
        format_text(source_root, sizeof(source_root), "%s", configured);
        found = true;
    }
    char current[PATH_MAX];
    if (!found && getcwd(current, sizeof(current)) != NULL && source_file(current))
    {
        format_text(source_root, sizeof(source_root), "%s", current);
        found = true;
    }
    if (!found)
    {
        char executable[PATH_MAX];
        ssize_t length = readlink("/proc/self/exe", executable, sizeof(executable) - 1);
        if (length > 0)
        {
            executable[length] = 0;
            char* slash = strrchr(executable, '/');
            while (!found && slash != NULL && slash > executable)
            {
                *slash = 0;
                if (source_file(executable))
                {
                    format_text(source_root, sizeof(source_root), "%s", executable);
                    found = true;
                }
                else
                {
                    slash = strrchr(executable, '/');
                }
            }
        }
    }
    if (!found && getcwd(source_root, sizeof(source_root)) == NULL)
    {
        source_root[0] = 0;
    }
    return found;
}

static void compile_manifest_tool(void)
{
    char template[] = "/tmp/setup-benchpress-tool.XXXXXX";
    int descriptor = mkstemp(template);
    if (descriptor < 0)
    {
        fail_setup(1, "cannot create the manifest tool path");
    }
    close(descriptor);
    (void)unlink(template);
    format_text(tree_manifest_tool, sizeof(tree_manifest_tool), "%s", template);
    char source[PATH_MAX];
    format_text(source, sizeof(source), "%s/src/buster/tools/ci/tree-manifest.c", source_root);
    char* arguments[] = {
        "cc", "-std=c17", "-O2", "-Wall", "-Wextra", "-Werror", "-fno-strict-aliasing",
        source, "-o", tree_manifest_tool, NULL
    };
    int status = run_simple(arguments);
    if (status != 0)
    {
        fail_setup(status, "cannot compile tree-manifest");
    }
}

static int manifest_check(const char* directory)
{
    char* arguments[] = { tree_manifest_tool, "check", (char*)directory, NULL };
    return run_simple(arguments);
}

static int manifest_write(const char* directory)
{
    char* arguments[] = { tree_manifest_tool, "write", (char*)directory, NULL };
    return run_simple(arguments);
}

static bool tree_tools_ready(const char* tree)
{
    static const char* const tools[] = {
        "clang", "clang++", "lld", "ld.lld", "llvm-config", "llvm-dwarfdump", "llvm-objdump", "llvm-readobj",
        "llvm-split", "llvm-nm", "llvm-objcopy"
    };
    bool ok = true;
    for (size_t i = 0; ok && i < sizeof(tools) / sizeof(tools[0]); i += 1)
    {
        char tool[PATH_MAX];
        format_text(tool, sizeof(tool), "%s/bin/%s", tree, tools[i]);
        ok = executable_file(tool);
    }
    return ok;
}

static bool check_tree_contents(const char* tree)
{
    char clang[PATH_MAX];
    char llvm_config[PATH_MAX];
    char include_file[PATH_MAX];
    char library_file[PATH_MAX];
    format_text(clang, sizeof(clang), "%s/bin/clang", tree);
    format_text(llvm_config, sizeof(llvm_config), "%s/bin/llvm-config", tree);
    format_text(include_file, sizeof(include_file), "%s/lib/clang/23/include/immintrin.h", tree);
    format_text(library_file, sizeof(library_file), "%s/lib/libclang-cpp.so", tree);
    bool ok = regular_file(include_file) && regular_file(library_file) && tree_tools_ready(tree);
    int status = 1;
    if (ok)
    {
        char* dump_args[] = { clang, "-dumpversion", NULL };
        char* dumped = capture_command(dump_args, &status);
        ok = status == 0 && dumped != NULL && strcmp(dumped, BUSTER_SETUP_VERSION) == 0;
        free(dumped);
    }
    if (ok)
    {
        char* version_args[] = { llvm_config, "--version", NULL };
        char* printed = capture_command(version_args, &status);
        ok = status == 0 && printed != NULL && strcmp(printed, BUSTER_SETUP_VERSION) == 0;
        free(printed);
    }
    if (ok)
    {
        char* link_args[] = { llvm_config, "--link-static", "--libs", NULL };
        ok = run_quiet(link_args) == 0;
    }
    return ok;
}

static bool marker_matches(const char* path, const char* value)
{
    bool matches = false;
    FILE* file = fopen(path, "rb");
    if (file != NULL)
    {
        char buffer[256];
        size_t got = fread(buffer, 1, sizeof(buffer) - 1, file);
        buffer[got] = 0;
        while (got > 0 && (buffer[got - 1] == '\n' || buffer[got - 1] == '\r'))
        {
            got -= 1;
        }
        buffer[got] = 0;
        matches = strcmp(buffer, value) == 0;
        fclose(file);
    }
    return matches;
}

static void write_marker(const char* path, const char* value)
{
    FILE* file = fopen(path, "wb");
    if (file == NULL || fprintf(file, "%s\n", value) < 0 || fclose(file) != 0)
    {
        fail_setup(1, "cannot write a cache marker");
    }
}

static void append_line(const char* path, const char* text)
{
    FILE* file = fopen(path, "ab");
    bool ok = file != NULL && fputs(text, file) >= 0 && fputc('\n', file) != EOF;
    if (file != NULL)
    {
        ok = fclose(file) == 0 && ok;
    }
    if (!ok)
    {
        fail_setup(1, "cannot append the runner environment");
    }
}

static const char* require_environment(const char* name)
{
    const char* value = getenv(name);
    if (value == NULL || value[0] == 0)
    {
        fail_setup(1, "a required runner environment variable is missing");
    }
    return value;
}

static void read_cache_paths(void)
{
    const char* cache_base = getenv("XDG_CACHE_HOME");
    if (cache_base == NULL || cache_base[0] == 0)
    {
        const char* home = getenv("HOME");
        home = home != NULL ? home : ".";
        format_text(cache_directory, sizeof(cache_directory), "%s/.cache/buster/benchpress-clang", home);
    }
    else
    {
        format_text(cache_directory, sizeof(cache_directory), "%s/buster/benchpress-clang", cache_base);
    }
    format_text(destination_directory, sizeof(destination_directory), "%s/%s", cache_directory, BUSTER_SETUP_ARCHIVE_DIGEST);
}

static bool unlink_old_symlink(void)
{
    char path[PATH_MAX];
    format_text(path, sizeof(path), "%s/bin/cc", destination_directory);
    struct stat info;
    bool removed = true;
    if (lstat(path, &info) == 0 && S_ISLNK(info.st_mode))
    {
        char target[PATH_MAX];
        ssize_t length = readlink(path, target, sizeof(target) - 1);
        if (length == 5 && memcmp(target, "clang", 5) == 0)
        {
            removed = unlink(path) == 0;
        }
    }
    return removed;
}

static void lock_cache(void)
{
    if (!make_directories(cache_directory))
    {
        fail_setup(1, "cannot create the cache directory");
    }
    char lock_path[PATH_MAX];
    format_text(lock_path, sizeof(lock_path), "%s/%s.lock", cache_directory, BUSTER_SETUP_ARCHIVE_DIGEST);
    int descriptor = open(lock_path, O_CREAT | O_WRONLY, 0666);
    bool locked = descriptor >= 0;
    while (locked && flock(descriptor, LOCK_EX) != 0)
    {
        locked = errno == EINTR;
    }
    if (!locked)
    {
        fail_setup(1, "cannot lock the cache");
    }
}

static void download_file(const char* url, const char* output)
{
    char* arguments[] = {
        "curl", "--fail", "--location", "--retry", "8", "--retry-all-errors", "--retry-max-time", "240",
        (char*)url, "--output", (char*)output, NULL
    };
    int status = run_simple(arguments);
    if (status != 0)
    {
        fail_setup(status, NULL);
    }
}

static void extract_archive(const char* archive, const char* tree)
{
    char member_bin[PATH_MAX];
    char member_include[PATH_MAX];
    char member_runtime[PATH_MAX];
    char member_library[PATH_MAX];
    char member_archives[PATH_MAX];
    format_text(member_bin, sizeof(member_bin), "%s/bin/clang-23", BUSTER_SETUP_ARCHIVE);
    format_text(member_include, sizeof(member_include), "%s/include/*", BUSTER_SETUP_ARCHIVE);
    format_text(member_runtime, sizeof(member_runtime), "%s/lib/clang/23/*", BUSTER_SETUP_ARCHIVE);
    format_text(member_library, sizeof(member_library), "%s/lib/libclang-cpp.so*", BUSTER_SETUP_ARCHIVE);
    format_text(member_archives, sizeof(member_archives), "%s/lib/libLLVM*.a", BUSTER_SETUP_ARCHIVE);
    char member_clang[PATH_MAX];
    char member_clangxx[PATH_MAX];
    char member_lld[PATH_MAX];
    char member_ldlld[PATH_MAX];
    char member_config[PATH_MAX];
    char member_dwarf[PATH_MAX];
    char member_objdump[PATH_MAX];
    char member_readobj[PATH_MAX];
    char member_split[PATH_MAX];
    char member_nm[PATH_MAX];
    char member_objcopy[PATH_MAX];
    format_text(member_clang, sizeof(member_clang), "%s/bin/clang", BUSTER_SETUP_ARCHIVE);
    format_text(member_clangxx, sizeof(member_clangxx), "%s/bin/clang++", BUSTER_SETUP_ARCHIVE);
    format_text(member_lld, sizeof(member_lld), "%s/bin/lld", BUSTER_SETUP_ARCHIVE);
    format_text(member_ldlld, sizeof(member_ldlld), "%s/bin/ld.lld", BUSTER_SETUP_ARCHIVE);
    format_text(member_config, sizeof(member_config), "%s/bin/llvm-config", BUSTER_SETUP_ARCHIVE);
    format_text(member_dwarf, sizeof(member_dwarf), "%s/bin/llvm-dwarfdump", BUSTER_SETUP_ARCHIVE);
    format_text(member_objdump, sizeof(member_objdump), "%s/bin/llvm-objdump", BUSTER_SETUP_ARCHIVE);
    format_text(member_readobj, sizeof(member_readobj), "%s/bin/llvm-readobj", BUSTER_SETUP_ARCHIVE);
    format_text(member_split, sizeof(member_split), "%s/bin/llvm-split", BUSTER_SETUP_ARCHIVE);
    format_text(member_nm, sizeof(member_nm), "%s/bin/llvm-nm", BUSTER_SETUP_ARCHIVE);
    format_text(member_objcopy, sizeof(member_objcopy), "%s/bin/llvm-objcopy", BUSTER_SETUP_ARCHIVE);
    char* arguments[] = {
        "tar", "-I", "zstd -d --long=30", "--extract", "--file", (char*)archive, "--directory", (char*)tree,
        "--strip-components=1", "--no-same-owner", "--wildcards",
        member_bin, member_clang, member_clangxx, member_lld, member_ldlld, member_config,
        member_dwarf, member_objdump, member_readobj, member_split, member_nm, member_objcopy,
        member_include, member_runtime, member_library, member_archives, NULL
    };
    int status = run_simple(arguments);
    if (status != 0)
    {
        fail_setup(status, NULL);
    }
}

static void create_staged_tree(void)
{
    char template[PATH_MAX];
    format_text(template, sizeof(template), "%s/.clang-" BUSTER_SETUP_VERSION ".XXXXXXXX", cache_directory);
    if (mkdtemp(template) == NULL)
    {
        fail_setup(1, "cannot create a staging directory");
    }
    format_text(temporary_directory, sizeof(temporary_directory), "%s", template);
    char archive[PATH_MAX];
    char tree[PATH_MAX];
    char license[PATH_MAX];
    format_text(archive, sizeof(archive), "%s/archive.tar.zst", temporary_directory);
    format_text(tree, sizeof(tree), "%s/tree", temporary_directory);
    format_text(license, sizeof(license), "%s/LICENSE.TXT", tree);
    download_file(BUSTER_SETUP_ARCHIVE_URL, archive);
    if (!verify_digest(archive, BUSTER_SETUP_ARCHIVE_DIGEST))
    {
        fail_setup(1, "the LLVM archive does not match its pinned digest");
    }
    if (mkdir(tree, 0777) != 0)
    {
        fail_setup(1, "cannot create the tree directory");
    }
    extract_archive(archive, tree);
    download_file(BUSTER_SETUP_LICENSE_URL, license);
    if (!verify_digest(license, BUSTER_SETUP_LICENSE_DIGEST))
    {
        fail_setup(1, "the LLVM license does not match its pinned digest");
    }
    if (!check_tree_contents(tree))
    {
        fail_setup(1, "the staged LLVM tree failed its tool checks");
    }
    int status = manifest_write(tree);
    if (status != 0)
    {
        fail_setup(status, NULL);
    }
    char marker[PATH_MAX];
    format_text(marker, sizeof(marker), "%s/.complete", tree);
    write_marker(marker, BUSTER_SETUP_ARCHIVE_DIGEST);
    format_text(marker, sizeof(marker), "%s/.correctness-complete", tree);
    write_marker(marker, BUSTER_SETUP_ARCHIVE_DIGEST);
    format_text(marker, sizeof(marker), "%s/.manifest-complete", tree);
    write_marker(marker, BUSTER_SETUP_ARCHIVE_DIGEST);
    struct stat info;
    if (lstat(destination_directory, &info) == 0 && !remove_tree(destination_directory))
    {
        fail_setup(1, "cannot replace the previous cached tree");
    }
    if (rename(tree, destination_directory) != 0)
    {
        fail_setup(1, "cannot publish the staged tree");
    }
    (void)remove_tree(temporary_directory);
    temporary_directory[0] = 0;
    status = manifest_check(destination_directory);
    if (status != 0)
    {
        fail_setup(status, NULL);
    }
}

static bool cached_tree_usable(void)
{
    char first[PATH_MAX];
    char second[PATH_MAX];
    char third[PATH_MAX];
    format_text(first, sizeof(first), "%s/.correctness-complete", destination_directory);
    format_text(second, sizeof(second), "%s/LICENSE.TXT", destination_directory);
    format_text(third, sizeof(third), "%s/.manifest-complete", destination_directory);
    bool usable = regular_file(first) && regular_file(second) && regular_file(third);
    static const char* const binaries[] = { "llvm-objdump", "llvm-split", "llvm-nm", "llvm-objcopy" };
    for (size_t i = 0; usable && i < sizeof(binaries) / sizeof(binaries[0]); i += 1)
    {
        char path[PATH_MAX];
        format_text(path, sizeof(path), "%s/bin/%s", destination_directory, binaries[i]);
        usable = executable_file(path);
    }
    if (usable)
    {
        usable = manifest_check(destination_directory) == 0;
    }
    if (usable)
    {
        char config[PATH_MAX];
        format_text(config, sizeof(config), "%s/bin/llvm-config", destination_directory);
        char* arguments[] = { config, "--link-static", "--libs", NULL };
        usable = run_quiet(arguments) == 0;
    }
    return usable;
}

static void verify_cached_tree(void)
{
    char marker[PATH_MAX];
    char license[PATH_MAX];
    format_text(marker, sizeof(marker), "%s/.correctness-complete", destination_directory);
    bool ok = marker_matches(marker, BUSTER_SETUP_ARCHIVE_DIGEST);
    format_text(marker, sizeof(marker), "%s/.manifest-complete", destination_directory);
    ok = ok && marker_matches(marker, BUSTER_SETUP_ARCHIVE_DIGEST);
    format_text(license, sizeof(license), "%s/LICENSE.TXT", destination_directory);
    ok = ok && verify_digest(license, BUSTER_SETUP_LICENSE_DIGEST);
    ok = ok && check_tree_contents(destination_directory);
    if (!ok)
    {
        fail_setup(1, "the cached LLVM tree failed verification");
    }
    char clang[PATH_MAX];
    format_text(clang, sizeof(clang), "%s/bin/clang", destination_directory);
    char* version_args[] = { clang, "--version", NULL };
    int status = run_simple(version_args);
    if (status != 0)
    {
        fail_setup(status, NULL);
    }
}

static void compile_setup_build_tools(char* tool, size_t capacity)
{
    char template[] = "/tmp/setup-benchpress-build-tools.XXXXXX";
    int descriptor = mkstemp(template);
    if (descriptor < 0)
    {
        fail_setup(1, "cannot create the build-tools helper path");
    }
    close(descriptor);
    (void)unlink(template);
    format_text(tool, capacity, "%s", template);
    char source[PATH_MAX];
    format_text(source, sizeof(source), "%s/src/buster/tools/ci/setup-build-tools.c", source_root);
    char* arguments[] = {
        "clang", "-std=c17", "-O2", "-Wall", "-Wextra", "-Werror", "-fno-strict-aliasing",
        source, "-o", tool, NULL
    };
    int status = run_simple(arguments);
    if (status != 0)
    {
        (void)unlink(tool);
        fail_setup(status, "cannot compile setup-build-tools");
    }
}

static void publish_environment(void)
{
    const char* github_path = require_environment("GITHUB_PATH");
    char directory[PATH_MAX];
    format_text(directory, sizeof(directory), "%s/bin", destination_directory);
    append_line(github_path, directory);
    const char* cache_base = getenv("XDG_CACHE_HOME");
    char build_cache[PATH_MAX];
    if (cache_base == NULL || cache_base[0] == 0)
    {
        const char* home = getenv("HOME");
        home = home != NULL ? home : ".";
        format_text(build_cache, sizeof(build_cache), "%s/.cache/buster/build-tools", home);
    }
    else
    {
        format_text(build_cache, sizeof(build_cache), "%s/buster/build-tools", cache_base);
    }
    char setup_tools[PATH_MAX];
    compile_setup_build_tools(setup_tools, sizeof(setup_tools));
    char source_environment[PATH_MAX + 64];
    format_text(source_environment, sizeof(source_environment), "BUSTER_SOURCE_ROOT=%s", source_root);
    char* arguments[] = { "env", source_environment, setup_tools, build_cache, NULL };
    int status = 1;
    char* build_tools = capture_command(arguments, &status);
    (void)unlink(setup_tools);
    if (status != 0 || build_tools == NULL || build_tools[0] == 0)
    {
        free(build_tools);
        fail_setup(status == 0 ? 1 : status, NULL);
    }
    append_line(github_path, build_tools);
    free(build_tools);
    const char* github_env = require_environment("GITHUB_ENV");
    char line[PATH_MAX + 64];
    format_text(line, sizeof(line), "BUSTER_CLANG_RESOURCE_DIR=%s/lib/clang/23", destination_directory);
    append_line(github_env, line);
    const char* old_library_path = getenv("LD_LIBRARY_PATH");
    if (old_library_path != NULL && old_library_path[0] != 0)
    {
        format_text(line, sizeof(line), "LD_LIBRARY_PATH=%s/lib:%s", destination_directory, old_library_path);
    }
    else
    {
        format_text(line, sizeof(line), "LD_LIBRARY_PATH=%s/lib", destination_directory);
    }
    append_line(github_env, line);
}

int main(void)
{
    int result = 0;
    struct utsname system_info;
    if (uname(&system_info) != 0 || strcmp(system_info.sysname, "Linux") != 0 || strcmp(system_info.machine, "x86_64") != 0)
    {
        result = 1;
    }
    else if (!resolve_source_root())
    {
        fail_setup(1, "cannot locate the repository tools");
    }
    else
    {
        read_cache_paths();
        compile_manifest_tool();
        lock_cache();
        if (!unlink_old_symlink())
        {
            fail_setup(1, "cannot remove the old compiler link");
        }
        if (!cached_tree_usable())
        {
            create_staged_tree();
        }
        verify_cached_tree();
        publish_environment();
        cleanup_setup();
    }
    return result;
}
