// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Install verified hosted release inputs under a private, initially absent ROOT without network or system changes:
// LLVM's tools and libraries, CMake and Ninja, mold and wild with relative launcher links, and the lock file.
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <errno.h>
#include <fcntl.h>
#include <ftw.h>
#include <limits.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

static char tool_directory[PATH_MAX];
static char staging_directory[PATH_MAX];
static char release_tool[PATH_MAX];
static bool release_tool_temporary;

static void format_text(char* out, size_t capacity, const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    int length = vsnprintf(out, capacity, format, arguments);
    va_end(arguments);
    if (length < 0 || (size_t)length >= capacity)
    {
        fputs("install-hosted-tools: path or command too long\n", stderr);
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

static void cleanup_staging(void)
{
    if (staging_directory[0] != 0)
    {
        (void)remove_tree(staging_directory);
        staging_directory[0] = 0;
    }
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

static bool regular_file(const char* path)
{
    struct stat info;
    return stat(path, &info) == 0 && S_ISREG(info.st_mode);
}

static bool copy_file(const char* source, const char* destination)
{
    int input = open(source, O_RDONLY);
    int output = input >= 0 ? open(destination, O_WRONLY | O_CREAT | O_TRUNC, 0666) : -1;
    bool ok = input >= 0 && output >= 0;
    unsigned char buffer[65536];
    while (ok)
    {
        ssize_t got = read(input, buffer, sizeof(buffer));
        if (got > 0)
        {
            size_t offset = 0;
            while (ok && offset < (size_t)got)
            {
                ssize_t written = write(output, buffer + offset, (size_t)got - offset);
                if (written > 0)
                {
                    offset += (size_t)written;
                }
                else if (written < 0 && errno != EINTR)
                {
                    ok = false;
                }
            }
        }
        else if (got == 0)
        {
            break;
        }
        else if (errno != EINTR)
        {
            ok = false;
        }
    }
    if (input >= 0)
    {
        ok = close(input) == 0 && ok;
    }
    if (output >= 0)
    {
        ok = close(output) == 0 && ok;
    }
    return ok;
}

static int status_code(int raw)
{
    int result = raw < 0 ? 1 : WIFEXITED(raw) ? WEXITSTATUS(raw) : WIFSIGNALED(raw) ? 128 + WTERMSIG(raw) : 1;
    return result;
}

static int run_command(char** arguments, int stdout_mode)
{
    pid_t child = fork();
    int result = 1;
    if (child == 0)
    {
        bool ok = true;
        if (stdout_mode == -2)
        {
            int fd = open("/dev/null", O_WRONLY);
            ok = fd >= 0 && dup2(fd, STDOUT_FILENO) >= 0;
            if (fd >= 0)
            {
                close(fd);
            }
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

static char* capture_line(char** arguments, int* status_out)
{
    int descriptors[2];
    bool ok = pipe(descriptors) == 0;
    pid_t child = ok ? fork() : -1;
    if (child == 0)
    {
        close(descriptors[0]);
        bool child_ok = dup2(descriptors[1], STDOUT_FILENO) >= 0;
        close(descriptors[1]);
        if (child_ok)
        {
            execvp(arguments[0], arguments);
        }
        _exit(127);
    }
    char* data = NULL;
    size_t length = 0;
    int status = 1;
    if (child > 0)
    {
        close(descriptors[1]);
        size_t capacity = 1024;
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
        status = waited == child ? status_code(raw) : 1;
        if (!ok)
        {
            free(data);
            data = NULL;
            status = 1;
        }
        else
        {
            char* newline = strchr(data, '\n');
            if (newline != NULL)
            {
                *newline = 0;
            }
            char* carriage = strchr(data, '\r');
            if (carriage != NULL)
            {
                *carriage = 0;
            }
        }
    }
    else if (ok)
    {
        close(descriptors[0]);
        close(descriptors[1]);
    }
    *status_out = status;
    return data;
}

static bool tool_source(const char* directory)
{
    char path[PATH_MAX];
    int length = snprintf(path, sizeof(path), "%s/hosted-tools.lock", directory);
    struct stat info;
    return length > 0 && (size_t)length < sizeof(path) && stat(path, &info) == 0 && S_ISREG(info.st_mode);
}

static bool resolve_tools(void)
{
    bool found = false;
    const char* configured = getenv("BUSTER_SOURCE_ROOT");
    char candidate[PATH_MAX];
    if (configured != NULL && configured[0] != 0)
    {
        format_text(candidate, sizeof(candidate), "%s/tools/ci", configured);
        if (tool_source(candidate))
        {
            format_text(tool_directory, sizeof(tool_directory), "%s", candidate);
            found = true;
        }
    }
    if (!found)
    {
        char executable[PATH_MAX];
        ssize_t length = readlink("/proc/self/exe", executable, sizeof(executable) - 1);
        if (length > 0)
        {
            executable[length] = 0;
            char* slash = strrchr(executable, '/');
            if (slash != NULL)
            {
                *slash = 0;
                if (tool_source(executable))
                {
                    format_text(tool_directory, sizeof(tool_directory), "%s", executable);
                    found = true;
                }
            }
        }
    }
    char cwd[PATH_MAX];
    if (!found && getcwd(cwd, sizeof(cwd)) != NULL)
    {
        format_text(candidate, sizeof(candidate), "%s/tools/ci", cwd);
        if (tool_source(candidate))
        {
            format_text(tool_directory, sizeof(tool_directory), "%s", candidate);
            found = true;
        }
    }
    return found;
}

static void bootstrap_compiler(char* out, size_t capacity)
{
    const char* configured = getenv("BUSTER_BOOTSTRAP_COMPILER");
    format_text(out, capacity, "%s", configured != NULL && configured[0] != 0 ? configured : "clang");
}

static bool resolve_release_tool(void)
{
    bool ok = true;
    char sibling[PATH_MAX];
    format_text(sibling, sizeof(sibling), "%s/hosted-release", tool_directory);
    if (access(sibling, X_OK) == 0)
    {
        format_text(release_tool, sizeof(release_tool), "%s", sibling);
    }
    else
    {
        char source[PATH_MAX];
        char template[PATH_MAX];
        format_text(source, sizeof(source), "%s/hosted-release.c", tool_directory);
        format_text(template, sizeof(template), "/tmp/hosted-release-tool.XXXXXX");
        int descriptor = mkstemp(template);
        ok = descriptor >= 0;
        if (ok)
        {
            close(descriptor);
            (void)unlink(template);
            char compiler[PATH_MAX];
            bootstrap_compiler(compiler, sizeof(compiler));
            char* arguments[] = {
                compiler, "-std=c17", "-O2", "-Wall", "-Wextra", "-Werror", "-fno-strict-aliasing",
                source, "-o", template, NULL
            };
            int status = run_command(arguments, -1);
            ok = status == 0;
            if (ok)
            {
                format_text(release_tool, sizeof(release_tool), "%s", template);
                release_tool_temporary = true;
            }
        }
    }
    return ok;
}

static void cleanup_release_tool(void)
{
    if (release_tool_temporary && release_tool[0] != 0)
    {
        (void)unlink(release_tool);
    }
}

static char* release_value(const char* command, const char* component)
{
    char* arguments[] = { release_tool, (char*)command, (char*)component, NULL };
    int status = 1;
    char* value = capture_line(arguments, &status);
    if (status != 0 || value == NULL)
    {
        free(value);
        exit(status == 0 ? 1 : status);
    }
    return value;
}

static void verify_expected(const char* binary, char** arguments, const char* expected)
{
    arguments[0] = (char*)binary;
    int status = 1;
    char* value = capture_line(arguments, &status);
    bool ok = status == 0 && value != NULL && strcmp(value, expected) == 0;
    free(value);
    if (!ok)
    {
        exit(1);
    }
}

static void run_setup_build_tools(const char* parent)
{
    char sibling[PATH_MAX];
    format_text(sibling, sizeof(sibling), "%s/setup-build-tools", tool_directory);
    char temporary[PATH_MAX] = { 0 };
    char* command = sibling;
    bool compiled = false;
    if (access(sibling, X_OK) != 0)
    {
        char source[PATH_MAX];
        format_text(source, sizeof(source), "%s/setup-build-tools.c", tool_directory);
        format_text(temporary, sizeof(temporary), "/tmp/install-hosted-setup.XXXXXX");
        int descriptor = mkstemp(temporary);
        if (descriptor < 0)
        {
            exit(1);
        }
        close(descriptor);
        (void)unlink(temporary);
        char compiler[PATH_MAX];
        bootstrap_compiler(compiler, sizeof(compiler));
        char* compile_arguments[] = {
            compiler, "-std=c17", "-O2", "-Wall", "-Wextra", "-Werror", "-fno-strict-aliasing",
            source, "-o", temporary, NULL
        };
        int status = run_command(compile_arguments, -1);
        if (status != 0)
        {
            exit(status);
        }
        command = temporary;
        compiled = true;
    }
    char* arguments[] = { command, (char*)parent, NULL };
    int status = run_command(arguments, -2);
    if (compiled)
    {
        (void)unlink(temporary);
    }
    if (status != 0)
    {
        exit(status);
    }
}

static int main_install(int argc, char** argv)
{
    if (argc != 2)
    {
        fputs("usage: install-hosted-tools ROOT\n", stderr);
        exit(2);
    }
    const char* releases = getenv("BUSTER_HOSTED_RELEASES");
    if (releases == NULL || releases[0] == 0)
    {
        fputs("install-hosted-tools: BUSTER_HOSTED_RELEASES is required\n", stderr);
        exit(1);
    }
    const char* llvm_libraries_value = getenv("BUSTER_HOSTED_LLVM_LIBRARIES");
    const char* llvm_libraries_text = llvm_libraries_value != NULL && llvm_libraries_value[0] != 0 ? llvm_libraries_value : "1";
    bool include_llvm_libraries = strcmp(llvm_libraries_text, "1") == 0;
    if (!include_llvm_libraries && strcmp(llvm_libraries_text, "0") != 0)
    {
        fputs("install-hosted-tools: BUSTER_HOSTED_LLVM_LIBRARIES must be 0 or 1\n", stderr);
        exit(2);
    }
    const char* root = argv[1];
    struct stat info;
    if (lstat(root, &info) == 0 || errno != ENOENT || !resolve_tools() || !resolve_release_tool())
    {
        exit(1);
    }
    atexit(cleanup_release_tool);
    char parent[PATH_MAX];
    format_text(parent, sizeof(parent), "%s", root);
    char* slash = strrchr(parent, '/');
    if (slash == NULL)
    {
        format_text(parent, sizeof(parent), ".");
    }
    else if (slash == parent)
    {
        parent[1] = 0;
    }
    else
    {
        *slash = 0;
    }
    if (!make_directories(parent))
    {
        exit(1);
    }
    char* verify_arguments[] = { release_tool, "verify-once", (char*)releases, NULL };
    int status = run_command(verify_arguments, -1);
    if (status != 0)
    {
        exit(status);
    }
    char template[PATH_MAX];
    format_text(template, sizeof(template), "%s.install.XXXXXXXX", root);
    if (mkdtemp(template) == NULL)
    {
        exit(1);
    }
    format_text(staging_directory, sizeof(staging_directory), "%s", template);
    atexit(cleanup_staging);
    char* version = release_value("version", "llvm");
    char archive[512];
    format_text(archive, sizeof(archive), "LLVM-%s-Linux-X64", version);
    char llvm[PATH_MAX];
    format_text(llvm, sizeof(llvm), "%s/llvm-%s", staging_directory, version);
    if (mkdir(llvm, 0777) != 0)
    {
        exit(1);
    }
    char member[512];
    char member_clang[512];
    char member_clang23[512];
    char member_clangxx[512];
    char member_lld[512];
    char member_ldlld[512];
    char member_config[512];
    char member_dwarf[512];
    char member_objdump[512];
    char member_readobj[512];
    char member_symbolizer[512];
    char member_split[512];
    char member_nm[512];
    char member_objcopy[512];
    char member_include[512];
    char member_runtime[512];
    char member_llvm[512];
    char member_polly[512];
    format_text(member, sizeof(member), "%s/bin/clang", archive);
    format_text(member_clang, sizeof(member_clang), "%s", member);
    format_text(member_clang23, sizeof(member_clang23), "%s/bin/clang-23", archive);
    format_text(member_clangxx, sizeof(member_clangxx), "%s/bin/clang++", archive);
    format_text(member_lld, sizeof(member_lld), "%s/bin/lld", archive);
    format_text(member_ldlld, sizeof(member_ldlld), "%s/bin/ld.lld", archive);
    format_text(member_config, sizeof(member_config), "%s/bin/llvm-config", archive);
    format_text(member_dwarf, sizeof(member_dwarf), "%s/bin/llvm-dwarfdump", archive);
    format_text(member_objdump, sizeof(member_objdump), "%s/bin/llvm-objdump", archive);
    format_text(member_readobj, sizeof(member_readobj), "%s/bin/llvm-readobj", archive);
    format_text(member_symbolizer, sizeof(member_symbolizer), "%s/bin/llvm-symbolizer", archive);
    format_text(member_split, sizeof(member_split), "%s/bin/llvm-split", archive);
    format_text(member_nm, sizeof(member_nm), "%s/bin/llvm-nm", archive);
    format_text(member_objcopy, sizeof(member_objcopy), "%s/bin/llvm-objcopy", archive);
    format_text(member_include, sizeof(member_include), "%s/include/*", archive);
    format_text(member_runtime, sizeof(member_runtime), "%s/lib/clang/23/*", archive);
    format_text(member_llvm, sizeof(member_llvm), "%s/lib/libLLVM*.a", archive);
    format_text(member_polly, sizeof(member_polly), "%s/lib/libPolly*.a", archive);
    char archive_file[PATH_MAX];
    format_text(archive_file, sizeof(archive_file), "%s/llvm", releases);
    char* tar_arguments[32];
    size_t tar_count = 0;
    tar_arguments[tar_count++] = "tar";
    tar_arguments[tar_count++] = "-I";
    tar_arguments[tar_count++] = "zstd -d --long=30";
    tar_arguments[tar_count++] = "--extract";
    tar_arguments[tar_count++] = "--file";
    tar_arguments[tar_count++] = archive_file;
    tar_arguments[tar_count++] = "--directory";
    tar_arguments[tar_count++] = llvm;
    tar_arguments[tar_count++] = "--strip-components=1";
    tar_arguments[tar_count++] = "--no-same-owner";
    tar_arguments[tar_count++] = "--wildcards";
    tar_arguments[tar_count++] = member_clang;
    tar_arguments[tar_count++] = member_clang23;
    tar_arguments[tar_count++] = member_clangxx;
    tar_arguments[tar_count++] = member_lld;
    tar_arguments[tar_count++] = member_ldlld;
    tar_arguments[tar_count++] = member_config;
    tar_arguments[tar_count++] = member_dwarf;
    tar_arguments[tar_count++] = member_objdump;
    tar_arguments[tar_count++] = member_readobj;
    tar_arguments[tar_count++] = member_symbolizer;
    tar_arguments[tar_count++] = member_split;
    tar_arguments[tar_count++] = member_nm;
    tar_arguments[tar_count++] = member_objcopy;
    tar_arguments[tar_count++] = member_include;
    tar_arguments[tar_count++] = member_runtime;
    if (include_llvm_libraries)
    {
        tar_arguments[tar_count++] = member_llvm;
        tar_arguments[tar_count++] = member_polly;
    }
    tar_arguments[tar_count] = NULL;
    status = run_command(tar_arguments, -1);
    if (status != 0)
    {
        exit(status);
    }
    char license_source[PATH_MAX];
    char license_destination[PATH_MAX];
    format_text(license_source, sizeof(license_source), "%s/llvm-license", releases);
    format_text(license_destination, sizeof(license_destination), "%s/LICENSE.TXT", llvm);
    if (!copy_file(license_source, license_destination))
    {
        exit(1);
    }
    char clang_path[PATH_MAX];
    char config_path[PATH_MAX];
    format_text(clang_path, sizeof(clang_path), "%s/bin/clang", llvm);
    format_text(config_path, sizeof(config_path), "%s/bin/llvm-config", llvm);
    char* clang_arguments[] = { clang_path, "-dumpversion", NULL };
    char* config_arguments[] = { config_path, "--version", NULL };
    verify_expected(clang_path, clang_arguments, version);
    verify_expected(config_path, config_arguments, version);
    static const char* const tools[] = { "llvm-objdump", "llvm-split", "llvm-nm", "llvm-objcopy" };
    for (size_t i = 0; i < sizeof(tools) / sizeof(tools[0]); i += 1)
    {
        char path[PATH_MAX];
        format_text(path, sizeof(path), "%s/bin/%s", llvm, tools[i]);
        if (access(path, X_OK) != 0)
        {
            exit(1);
        }
    }
    char* runtime_arguments[] = { clang_path, "-print-runtime-dir", NULL };
    int runtime_status = 1;
    char* runtime = capture_line(runtime_arguments, &runtime_status);
    char runtime_file[PATH_MAX];
    format_text(runtime_file, sizeof(runtime_file), "%s/libclang_rt.fuzzer_no_main.a", runtime != NULL ? runtime : "");
    bool runtime_ok = runtime_status == 0 && runtime != NULL && regular_file(runtime_file);
    free(runtime);
    if (!runtime_ok)
    {
        exit(1);
    }
    char build_tools_dir[PATH_MAX];
    format_text(build_tools_dir, sizeof(build_tools_dir), "%s/build-tools", staging_directory);
    run_setup_build_tools(build_tools_dir);
    char* mold_version = release_value("version", "mold");
    char mold_archive[PATH_MAX];
    format_text(mold_archive, sizeof(mold_archive), "%s/mold", releases);
    char* extract_mold[] = { "tar", "-xzf", mold_archive, "-C", staging_directory, "--no-same-owner", NULL };
    status = run_command(extract_mold, -1);
    if (status != 0)
    {
        exit(status);
    }
    char mold[PATH_MAX];
    format_text(mold, sizeof(mold), "%s/mold-%s-x86_64-linux", staging_directory, mold_version);
    char mold_license[PATH_MAX];
    format_text(mold_license, sizeof(mold_license), "%s/share/doc/mold/LICENSE", mold);
    if (!regular_file(mold_license))
    {
        exit(1);
    }
    char mold_binary[PATH_MAX];
    format_text(mold_binary, sizeof(mold_binary), "%s/bin/mold", mold);
    char* mold_arguments[] = { mold_binary, "--version", NULL };
    verify_expected(mold_binary, mold_arguments,
                    "mold 3.0.0 (8de38c35a2df16a25f7ff87ac3ad07156a925beb; compatible with GNU ld)");
    char wild_directory[PATH_MAX];
    format_text(wild_directory, sizeof(wild_directory), "%s/wild", staging_directory);
    if (mkdir(wild_directory, 0777) != 0)
    {
        exit(1);
    }
    char wild_archive[PATH_MAX];
    format_text(wild_archive, sizeof(wild_archive), "%s/wild", releases);
    char* extract_wild[] = { "tar", "-xzf", wild_archive, "-C", wild_directory, "--no-same-owner", NULL };
    status = run_command(extract_wild, -1);
    if (status != 0)
    {
        exit(status);
    }
    char* find_arguments[] = { "find", wild_directory, "-type", "f", "-name", "wild", "-print", "-quit", NULL };
    int find_status = 1;
    char* wild = capture_line(find_arguments, &find_status);
    bool wild_ok = find_status == 0 && wild != NULL && wild[0] != 0 && access(wild, X_OK) == 0;
    char wild_target[PATH_MAX];
    if (wild_ok)
    {
        size_t staging_length = strlen(staging_directory);
        const char* relative = wild;
        if (strncmp(wild, staging_directory, staging_length) == 0 && wild[staging_length] == '/')
        {
            relative = wild + staging_length + 1;
        }
        format_text(wild_target, sizeof(wild_target), "../%s", relative);
    }
    char bin_dir[PATH_MAX];
    format_text(bin_dir, sizeof(bin_dir), "%s/bin", staging_directory);
    if (!wild_ok || mkdir(bin_dir, 0777) != 0)
    {
        free(wild);
        exit(1);
    }
    char mold_link[PATH_MAX];
    char mold_ld_link[PATH_MAX];
    char wild_link[PATH_MAX];
    char wild_ld_link[PATH_MAX];
    format_text(mold_link, sizeof(mold_link), "%s/mold", bin_dir);
    format_text(mold_ld_link, sizeof(mold_ld_link), "%s/ld.mold", bin_dir);
    format_text(wild_link, sizeof(wild_link), "%s/wild", bin_dir);
    format_text(wild_ld_link, sizeof(wild_ld_link), "%s/ld.wild", bin_dir);
    char mold_target[PATH_MAX];
    format_text(mold_target, sizeof(mold_target), "../mold-%s-x86_64-linux/bin/mold", mold_version);
    if (symlink(mold_target, mold_link) != 0 || symlink(mold_target, mold_ld_link) != 0 ||
        symlink(wild_target, wild_link) != 0 || symlink(wild_target, wild_ld_link) != 0)
    {
        free(wild);
        exit(1);
    }
    char lock_source[PATH_MAX];
    char lock_destination[PATH_MAX];
    format_text(lock_source, sizeof(lock_source), "%s/hosted-tools.lock", tool_directory);
    format_text(lock_destination, sizeof(lock_destination), "%s/hosted-tools.lock", staging_directory);
    if (!copy_file(lock_source, lock_destination) || rename(staging_directory, root) != 0)
    {
        free(wild);
        exit(1);
    }
    staging_directory[0] = 0;
    free(wild);
    free(version);
    free(mold_version);
    return 0;
}

int main(int argc, char** argv)
{
    (void)main_install(argc, argv);
    return 0;
}
