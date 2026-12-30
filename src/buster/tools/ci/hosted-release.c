// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Shared hosted release acquisition: verified cache, digest-pinned GHCR mirror, then original upstream URLs.
// Every source is checked against the lock's SHA-256 before use. Only prepare recovers an absent or corrupt
// handoff; get never falls back when BUSTER_HOSTED_RELEASES is set, even empty.
// A reduced directory (reduce) holds the same inputs, but for the LLVM archive: in its place is a smaller one of the
// members an install without LLVM's static libraries extracts, with libclang, made from the verified official archive (#5967).
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <ctype.h>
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
#include <strings.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#include "../../string.c"
#include "../../sha256.c"
#include "../../file.c"
#include "../../os_calls.c"
#pragma GCC diagnostic pop

#define BUSTER_RELEASE_MAX_COMPONENTS 32
#define BUSTER_RELEASE_NAME_LIMIT 64
#define BUSTER_RELEASE_VERSION_LIMIT 128
#define BUSTER_RELEASE_URL_LIMIT 1024

typedef struct ReleaseComponent ReleaseComponent;
struct ReleaseComponent
{
    char name[BUSTER_RELEASE_NAME_LIMIT];
    char version[BUSTER_RELEASE_VERSION_LIMIT];
    char digest[65];
    char url[BUSTER_RELEASE_URL_LIMIT];
};

typedef struct ReleaseText ReleaseText;
struct ReleaseText
{
    char* data;
    size_t length;
    size_t capacity;
};

// The LLVM release's installed members, below its top directory. The first group is every install's. The second, clang's C library for the tools that
// parse with it (modules.c), is in the reduced archive too, but only an install that asks for it has it. The third, LLVM's static libraries, is only
// in the official archive.
static const char* const llvm_members[] = {
    "bin/clang",
    "bin/clang-23",
    "bin/clang++",
    "bin/lld",
    "bin/ld.lld",
    "bin/llvm-config",
    "bin/llvm-dwarfdump",
    "bin/llvm-objdump",
    "bin/llvm-readobj",
    "bin/llvm-symbolizer",
    "bin/llvm-split",
    "bin/llvm-nm",
    "bin/llvm-objcopy",
    "include/*",
    "lib/clang/23/*",
};
static const char* const llvm_libclang_members[] = {
    "lib/libclang.so*",
};
static const char* const llvm_library_members[] = {
    "lib/libLLVM*.a",
    "lib/libPolly*.a",
};
#define BUSTER_RELEASE_MEMBER_COUNT (sizeof(llvm_members) / sizeof(llvm_members[0]))
#define BUSTER_RELEASE_LIBCLANG_MEMBER_COUNT (sizeof(llvm_libclang_members) / sizeof(llvm_libclang_members[0]))
#define BUSTER_RELEASE_LIBRARY_MEMBER_COUNT (sizeof(llvm_library_members) / sizeof(llvm_library_members[0]))
#define BUSTER_RELEASE_REDUCED_ARCHIVE "llvm-tools"
#define BUSTER_RELEASE_REDUCED_RECORD "llvm-tools.record"

static char lock_path[PATH_MAX];
static char scratch_directory[PATH_MAX];
static char temporary_path[PATH_MAX];
static ReleaseComponent components[BUSTER_RELEASE_MAX_COMPONENTS];
static size_t component_count;
static char mirror_registry[256];
static char mirror_repository[512];
static char mirror_manifest[65];
static int mirror_state;

static void format_text(char* out, size_t capacity, const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    int length = vsnprintf(out, capacity, format, arguments);
    va_end(arguments);
    if (length < 0 || (size_t)length >= capacity)
    {
        fputs("hosted-release: path or command too long\n", stderr);
        exit(1);
    }
}

static char* format_alloc(const char* format, ...)
{
    va_list arguments;
    va_list copy;
    va_start(arguments, format);
    va_copy(copy, arguments);
    int length = vsnprintf(NULL, 0, format, arguments);
    va_end(arguments);
    char* result = NULL;
    if (length >= 0)
    {
        result = malloc((size_t)length + 1);
        if (result != NULL)
        {
            (void)vsnprintf(result, (size_t)length + 1, format, copy);
        }
    }
    va_end(copy);
    return result;
}

static void log_line(const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    fputs("hosted-release: ", stderr);
    vfprintf(stderr, format, arguments);
    fputc('\n', stderr);
    va_end(arguments);
}

static void die(const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    fputs("hosted-release: ", stderr);
    vfprintf(stderr, format, arguments);
    fputc('\n', stderr);
    va_end(arguments);
    exit(1);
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
    bool removed = path == NULL || path[0] == 0;
    if (!removed)
    {
        struct stat info;
        removed = lstat(path, &info) != 0 && errno == ENOENT;
        if (!removed)
        {
            removed = nftw(path, remove_entry, 32, FTW_DEPTH | FTW_PHYS) == 0;
        }
    }
    return removed;
}

static void cleanup_files(void)
{
    if (temporary_path[0] != 0)
    {
        (void)remove_tree(temporary_path);
        temporary_path[0] = 0;
    }
    if (scratch_directory[0] != 0)
    {
        (void)remove_tree(scratch_directory);
        scratch_directory[0] = 0;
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

static void path_dirname(const char* path, char* out, size_t capacity)
{
    size_t length = strlen(path);
    while (length > 1 && path[length - 1] == '/')
    {
        length -= 1;
    }
    while (length > 0 && path[length - 1] != '/')
    {
        length -= 1;
    }
    while (length > 1 && path[length - 1] == '/')
    {
        length -= 1;
    }
    format_text(out, capacity, "%.*s", (int)(length == 0 ? 0 : length), path);
    if (length == 0)
    {
        format_text(out, capacity, ".");
    }
}

static int status_code(int raw)
{
    int result = raw < 0 ? 1 : WIFEXITED(raw) ? WEXITSTATUS(raw) : WIFSIGNALED(raw) ? 128 + WTERMSIG(raw) : 1;
    return result;
}

static int redirect_mode(int mode)
{
    int result = mode;
    if (mode == -2)
    {
        result = open("/dev/null", O_WRONLY);
    }
    return result;
}

static int run_command(char** arguments, int stdin_mode, int stdout_mode, int stderr_mode)
{
    pid_t child = fork();
    int result = 1;
    if (child == 0)
    {
        int in_fd = redirect_mode(stdin_mode);
        int out_fd = redirect_mode(stdout_mode);
        int err_fd = redirect_mode(stderr_mode);
        bool out_ok = out_fd == -1 || out_fd >= 0 || stdout_mode == -3;
        bool ok = (in_fd == -1 || in_fd >= 0) && out_ok && (err_fd == -1 || err_fd >= 0);
        if (ok && stdout_mode == -3)
        {
            ok = dup2(STDERR_FILENO, STDOUT_FILENO) >= 0;
        }
        if (ok && in_fd >= 0 && dup2(in_fd, STDIN_FILENO) < 0)
        {
            ok = false;
        }
        if (ok && stdout_mode != -3 && out_fd >= 0 && dup2(out_fd, STDOUT_FILENO) < 0)
        {
            ok = false;
        }
        if (ok && err_fd >= 0 && dup2(err_fd, STDERR_FILENO) < 0)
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

static char* capture_command(char** arguments, int* status_out, size_t* length_out)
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
        size_t capacity = 4096;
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
            length = 0;
            status = 1;
        }
        else
        {
            data[length] = 0;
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
    if (length_out != NULL)
    {
        *length_out = length;
    }
    return data;
}

static void trim_end(char* text, size_t* length)
{
    while (*length > 0 && (text[*length - 1] == '\n' || text[*length - 1] == '\r'))
    {
        *length -= 1;
    }
    text[*length] = 0;
}

static char* capture_line(char** arguments, int* status_out)
{
    size_t length = 0;
    char* data = capture_command(arguments, status_out, &length);
    if (data != NULL)
    {
        trim_end(data, &length);
    }
    return data;
}

static bool write_bytes(const char* path, const char* data, size_t length, bool append)
{
    FILE* file = fopen(path, append ? "ab" : "wb");
    bool ok = file != NULL;
    if (ok)
    {
        ok = length == 0 || fwrite(data, 1, length, file) == length;
        ok = fclose(file) == 0 && ok;
    }
    return ok;
}

static char* read_file_data(const char* path, size_t* length_out)
{
    FILE* file = fopen(path, "rb");
    char* data = NULL;
    size_t length = 0;
    if (file != NULL)
    {
        if (fseek(file, 0, SEEK_END) == 0)
        {
            long size = ftell(file);
            if (size >= 0)
            {
                rewind(file);
                data = malloc((size_t)size + 1);
                if (data != NULL)
                {
                    length = fread(data, 1, (size_t)size, file);
                    data[length] = 0;
                }
            }
        }
        fclose(file);
    }
    if (length_out != NULL)
    {
        *length_out = length;
    }
    return data;
}

static bool copy_file_preserve(const char* source, const char* destination)
{
    struct stat info;
    bool ok = stat(source, &info) == 0 && S_ISREG(info.st_mode);
    int input = ok ? open(source, O_RDONLY) : -1;
    int output = input >= 0 ? open(destination, O_WRONLY | O_CREAT | O_TRUNC, info.st_mode & 0777) : -1;
    ok = input >= 0 && output >= 0;
    if (ok)
    {
        (void)fchmod(output, info.st_mode & 0777);
    }
    unsigned char block[65536];
    while (ok)
    {
        ssize_t got = read(input, block, sizeof(block));
        if (got > 0)
        {
            size_t offset = 0;
            while (ok && offset < (size_t)got)
            {
                ssize_t written = write(output, block + offset, (size_t)got - offset);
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

static bool regular_not_link(const char* path)
{
    struct stat info;
    return lstat(path, &info) == 0 && S_ISREG(info.st_mode);
}

static bool directory_not_link(const char* path)
{
    struct stat info;
    return lstat(path, &info) == 0 && S_ISDIR(info.st_mode);
}

static bool sha256_file(const char* path, char hex[65])
{
    char* arguments[] = { "sha256sum", (char*)path, NULL };
    int status = 1;
    size_t length = 0;
    char* output = capture_command(arguments, &status, &length);
    bool ok = status == 0 && output != NULL && length >= 64;
    if (ok)
    {
        memcpy(hex, output, 64);
        hex[64] = 0;
    }
    free(output);
    return ok;
}

static void sha256_bytes(const char* data, size_t length, char hex[65])
{
    PerfSha256 hash = perf_sha256_start();
    (void)perf_sha256_add(&hash, (PerfBytes){ .data = (const unsigned char*)data, .size = length });
    perf_sha256_finish(&hash, hex);
}

static int component_index(const char* name)
{
    int found = -1;
    for (size_t i = 0; i < component_count && found < 0; i += 1)
    {
        if (strcmp(components[i].name, name) == 0)
        {
            found = (int)i;
        }
    }
    return found;
}

static bool valid_hex64(const char* text, size_t length)
{
    bool valid = length == 64;
    for (size_t i = 0; valid && i < length; i += 1)
    {
        char c = text[i];
        valid = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
    }
    return valid;
}

static bool valid_component_name(const char* name)
{
    size_t length = strlen(name);
    bool valid = length > 0 && name[0] >= 'a' && name[0] <= 'z';
    for (size_t i = 1; valid && i < length; i += 1)
    {
        char c = name[i];
        valid = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-';
    }
    return valid;
}

static bool valid_version(const char* version)
{
    bool valid = true;
    size_t length = strlen(version);
    size_t digits = 0;
    size_t dots = 0;
    for (size_t i = 0; valid && i < length; i += 1)
    {
        if (version[i] == '.')
        {
            valid = digits > 0;
            dots += 1;
            digits = 0;
        }
        else
        {
            valid = version[i] >= '0' && version[i] <= '9';
            digits += 1;
        }
    }
    valid = valid && dots >= 1 && digits > 0;
    return valid;
}

static bool valid_registry_path(const char* value)
{
    const char* prefix = "ghcr.io/";
    bool valid = strncmp(value, prefix, strlen(prefix)) == 0;
    const char* rest = value + strlen(prefix);
    size_t parts = 0;
    size_t length = strlen(rest);
    size_t start = 0;
    for (size_t i = 0; valid && i <= length; i += 1)
    {
        if (i == length || rest[i] == '/')
        {
            size_t part = i - start;
            if (part == 0)
            {
                valid = false;
            }
            else
            {
                char c = rest[start];
                valid = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
                for (size_t j = 1; valid && j < part; j += 1)
                {
                    char d = rest[start + j];
                    valid = (d >= 'a' && d <= 'z') || (d >= '0' && d <= '9') || d == '.' || d == '_' || d == '-';
                }
            }
            parts += 1;
            start = i + 1;
        }
    }
    valid = valid && parts >= 2;
    return valid;
}

static size_t split_fields(char* line, char* fields[], size_t maximum)
{
    size_t count = 0;
    char* at = line;
    while (*at != 0)
    {
        while (*at == ' ' || *at == '\t' || *at == '\r' || *at == '\n')
        {
            at += 1;
        }
        if (*at == 0)
        {
            break;
        }
        if (count < maximum)
        {
            fields[count] = at;
        }
        count += 1;
        while (*at != 0 && *at != ' ' && *at != '\t' && *at != '\r' && *at != '\n')
        {
            at += 1;
        }
        if (*at != 0)
        {
            *at++ = 0;
        }
    }
    return count;
}

static bool find_lock_directory(void)
{
    bool found = false;
    const char* configured = getenv("BUSTER_SOURCE_ROOT");
    char candidate[PATH_MAX];
    if (configured != NULL && configured[0] != 0)
    {
        format_text(candidate, sizeof(candidate), "%s/src/buster/tools/ci/hosted-tools.lock", configured);
        if (regular_not_link(candidate))
        {
            format_text(lock_path, sizeof(lock_path), "%s", candidate);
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
            while (!found && slash != NULL && slash > executable)
            {
                *slash = 0;
                format_text(candidate, sizeof(candidate), "%s/hosted-tools.lock", executable);
                if (regular_not_link(candidate))
                {
                    format_text(lock_path, sizeof(lock_path), "%s", candidate);
                    found = true;
                }
                else
                {
                    slash = strrchr(executable, '/');
                }
            }
        }
    }
    char cwd[PATH_MAX];
    if (!found && getcwd(cwd, sizeof(cwd)) != NULL)
    {
        format_text(candidate, sizeof(candidate), "%s/src/buster/tools/ci/hosted-tools.lock", cwd);
        if (regular_not_link(candidate))
        {
            format_text(lock_path, sizeof(lock_path), "%s", candidate);
            found = true;
        }
    }
    if (!found)
    {
        format_text(lock_path, sizeof(lock_path), "%s", candidate);
    }
    return found || access(lock_path, R_OK) == 0;
}

static void parse_lock(void)
{
    const char* configured = getenv("BUSTER_HOSTED_LOCK");
    if (configured == NULL || configured[0] == 0)
    {
        (void)find_lock_directory();
    }
    else
    {
        format_text(lock_path, sizeof(lock_path), "%s", configured);
    }
    size_t length = 0;
    char* data = read_file_data(lock_path, &length);
    if (data == NULL)
    {
        die("wrong lock schema/platform");
    }
    char* newline = strchr(data, '\n');
    if (newline != NULL)
    {
        *newline = 0;
    }
    bool header_ok = strcmp(data, "# buster-hosted-inputs-v1 linux-x86_64 ubuntu-26.04") == 0;
    if (newline != NULL)
    {
        *newline = '\n';
    }
    if (!header_ok)
    {
        free(data);
        die("wrong lock schema/platform");
    }
    char* line = data;
    while (*line != 0)
    {
        char* next = strchr(line, '\n');
        if (next != NULL)
        {
            *next = 0;
        }
        char* fields[6] = { 0 };
        size_t count = split_fields(line, fields, 6);
        if (count > 0 && fields[0][0] != '#')
        {
            if (strcmp(fields[0], "mirror") == 0)
            {
                bool valid = count == 3 && mirror_registry[0] == 0 && valid_registry_path(fields[1]) &&
                             ((strncmp(fields[2], "sha256:", 7) == 0 && valid_hex64(fields[2] + 7, strlen(fields[2] + 7))) ||
                              strcmp(fields[2], "unpublished") == 0);
                if (!valid)
                {
                    free(data);
                    die("invalid mirror record");
                }
                const char* slash = strchr(fields[1], '/');
                size_t registry_length = (size_t)(slash - fields[1]);
                if (registry_length >= sizeof(mirror_registry) || strlen(slash + 1) >= sizeof(mirror_repository))
                {
                    free(data);
                    die("invalid mirror record");
                }
                memcpy(mirror_registry, fields[1], registry_length);
                mirror_registry[registry_length] = 0;
                format_text(mirror_repository, sizeof(mirror_repository), "%s", slash + 1);
                if (strcmp(fields[2], "unpublished") != 0)
                {
                    format_text(mirror_manifest, sizeof(mirror_manifest), "%s", fields[2] + 7);
                }
            }
            else
            {
                bool valid = count == 4 && valid_component_name(fields[0]) && valid_version(fields[1]) &&
                             valid_hex64(fields[2], strlen(fields[2])) && strncmp(fields[3], "https://", 8) == 0 &&
                             strlen(fields[0]) < BUSTER_RELEASE_NAME_LIMIT && strlen(fields[1]) < BUSTER_RELEASE_VERSION_LIMIT &&
                             strlen(fields[3]) < BUSTER_RELEASE_URL_LIMIT;
                if (!valid)
                {
                    free(data);
                    die("invalid lock record");
                }
                if (component_index(fields[0]) >= 0)
                {
                    free(data);
                    die("duplicate component %s", fields[0]);
                }
                if (component_count >= BUSTER_RELEASE_MAX_COMPONENTS)
                {
                    free(data);
                    die("invalid lock record");
                }
                ReleaseComponent* component = &components[component_count++];
                format_text(component->name, sizeof(component->name), "%s", fields[0]);
                format_text(component->version, sizeof(component->version), "%s", fields[1]);
                format_text(component->digest, sizeof(component->digest), "%s", fields[2]);
                format_text(component->url, sizeof(component->url), "%s", fields[3]);
            }
        }
        if (next == NULL)
        {
            break;
        }
        line = next + 1;
    }
    free(data);
    static const char* const required[] = { "llvm", "llvm-license", "cmake", "ninja", "mold", "wild" };
    for (size_t i = 0; i < sizeof(required) / sizeof(required[0]); i += 1)
    {
        if (component_index(required[i]) < 0)
        {
            die("missing component %s", required[i]);
        }
    }
    if (mirror_registry[0] == 0)
    {
        die("missing mirror record");
    }
}

static bool verify_file(const char* name, const char* path)
{
    int index = component_index(name);
    char actual[65];
    bool ok = index >= 0 && regular_not_link(path) && sha256_file(path, actual) &&
              strcmp(actual, components[index].digest) == 0;
    return ok;
}

// Whether DIRECTORY is a reduced one. The official archive, where present, decides alone.
static bool reduced_directory(const char* directory)
{
    char official[PATH_MAX];
    char reduced[PATH_MAX];
    format_text(official, sizeof(official), "%s/llvm", directory);
    format_text(reduced, sizeof(reduced), "%s/" BUSTER_RELEASE_REDUCED_ARCHIVE, directory);
    struct stat info;
    return lstat(official, &info) != 0 && errno == ENOENT && regular_not_link(reduced);
}

// The record a reduced archive needs beside it: the official archive it was made from, the members it holds and its
// own digest. Another lock or member list makes another record.
static bool format_reduced_record(const char* archive, char* out, size_t capacity)
{
    char archive_digest[65];
    bool ok = sha256_file(archive, archive_digest);
    if (ok)
    {
        PerfSha256 hash = perf_sha256_start();
        for (size_t i = 0; i < BUSTER_RELEASE_MEMBER_COUNT + BUSTER_RELEASE_LIBCLANG_MEMBER_COUNT; i += 1)
        {
            const char* member = i < BUSTER_RELEASE_MEMBER_COUNT ? llvm_members[i] : llvm_libclang_members[i - BUSTER_RELEASE_MEMBER_COUNT];
            (void)perf_sha256_add(&hash, (PerfBytes){ .data = (const unsigned char*)member, .size = strlen(member) + 1 });
        }
        char members_digest[65];
        perf_sha256_finish(&hash, members_digest);
        format_text(out, capacity, "buster-hosted-llvm-tools-v1\nofficial %s\nmembers %s\narchive %s\n",
                    components[component_index("llvm")].digest, members_digest, archive_digest);
    }
    return ok;
}

static bool verify_reduced_archive(const char* directory)
{
    char archive[PATH_MAX];
    char record_path[PATH_MAX];
    char expected[512];
    format_text(archive, sizeof(archive), "%s/" BUSTER_RELEASE_REDUCED_ARCHIVE, directory);
    format_text(record_path, sizeof(record_path), "%s/" BUSTER_RELEASE_REDUCED_RECORD, directory);
    bool ok = regular_not_link(archive) && regular_not_link(record_path) &&
              format_reduced_record(archive, expected, sizeof(expected));
    if (ok)
    {
        size_t length = 0;
        char* record = read_file_data(record_path, &length);
        ok = record != NULL && length == strlen(expected) && memcmp(record, expected, length) == 0;
        free(record);
    }
    return ok;
}

static bool verify_directory(const char* directory, bool allow_reduced)
{
    bool ok = directory_not_link(directory);
    bool reduced = ok && allow_reduced && reduced_directory(directory);
    for (size_t i = 0; ok && i < component_count; i += 1)
    {
        char path[PATH_MAX];
        format_text(path, sizeof(path), "%s/%s", directory, components[i].name);
        bool valid = reduced && strcmp(components[i].name, "llvm") == 0 ? verify_reduced_archive(directory)
                                                                        : verify_file(components[i].name, path);
        if (!valid)
        {
            fprintf(stderr, "hosted-release: invalid/missing %s\n", components[i].name);
            ok = false;
        }
    }
    return ok;
}

static char* make_receipt(const char* directory, size_t* length_out)
{
    char lock_digest[65];
    bool ok = sha256_file(lock_path, lock_digest);
    ReleaseText text = { 0 };
    if (ok)
    {
        char line[66];
        format_text(line, sizeof(line), "%s\n", lock_digest);
        size_t line_length = strlen(line);
        text.data = malloc(256);
        text.capacity = 256;
        ok = text.data != NULL;
        if (ok)
        {
            memcpy(text.data, line, line_length);
            text.length = line_length;
        }
    }
    char paths[BUSTER_RELEASE_MAX_COMPONENTS + 2][PATH_MAX];
    size_t path_count = 0;
    format_text(paths[path_count++], PATH_MAX, "%s", directory);
    bool reduced = reduced_directory(directory);
    for (size_t i = 0; i < component_count; i += 1)
    {
        bool replaced = reduced && strcmp(components[i].name, "llvm") == 0;
        format_text(paths[path_count++], PATH_MAX, "%s/%s", directory,
                    replaced ? BUSTER_RELEASE_REDUCED_ARCHIVE : components[i].name);
    }
    if (reduced)
    {
        format_text(paths[path_count++], PATH_MAX, "%s/" BUSTER_RELEASE_REDUCED_RECORD, directory);
    }
    for (size_t i = 0; ok && i < path_count; i += 1)
    {
        char* arguments[] = { "stat", "-c", "%d %i %F %s %y %z %n", "--", paths[i], NULL };
        int status = 1;
        size_t length = 0;
        char* output = capture_command(arguments, &status, &length);
        ok = status == 0 && output != NULL;
        if (ok)
        {
            if (text.length + length + 1 > text.capacity)
            {
                size_t capacity = text.capacity;
                while (capacity < text.length + length + 1)
                {
                    capacity *= 2;
                }
                char* grown = realloc(text.data, capacity);
                ok = grown != NULL;
                if (ok)
                {
                    text.data = grown;
                    text.capacity = capacity;
                }
            }
            if (ok)
            {
                memcpy(text.data + text.length, output, length);
                text.length += length;
            }
        }
        free(output);
    }
    if (ok)
    {
        text.data[text.length] = 0;
    }
    else
    {
        free(text.data);
        text.data = NULL;
        text.length = 0;
    }
    if (length_out != NULL)
    {
        *length_out = text.length;
    }
    return text.data;
}

static bool verify_once_command(const char* argument)
{
    bool result = false;
    char directory[PATH_MAX];
    size_t length = strlen(argument);
    while (length > 1 && argument[length - 1] == '/')
    {
        length -= 1;
    }
    format_text(directory, sizeof(directory), "%.*s", (int)length, argument);
    char verified_path[PATH_MAX];
    format_text(verified_path, sizeof(verified_path), "%s.verified", directory);
    bool existing = regular_not_link(verified_path) && directory_not_link(directory);
    if (existing)
    {
        size_t receipt_length = 0;
        char* receipt = make_receipt(directory, &receipt_length);
        size_t old_length = 0;
        char* old = read_file_data(verified_path, &old_length);
        bool same = receipt != NULL && old != NULL && receipt_length == old_length &&
                    memcmp(receipt, old, receipt_length) == 0;
        free(receipt);
        free(old);
        if (same)
        {
            log_line("verified=%s earlier on this machine; every input is the file it verified", directory);
            result = true;
        }
    }
    if (!result)
    {
        (void)unlink(verified_path);
        if (!verify_directory(directory, true))
        {
            exit(1);
        }
        size_t receipt_length = 0;
        char* receipt = make_receipt(directory, &receipt_length);
        if (receipt != NULL)
        {
            char template[PATH_MAX];
            format_text(template, sizeof(template), "%s.verified.XXXXXXXX", directory);
            int descriptor = mkstemp(template);
            if (descriptor >= 0)
            {
                close(descriptor);
                if (!(write_bytes(template, receipt, receipt_length, false) && rename(template, verified_path) == 0))
                {
                    (void)unlink(template);
                }
            }
        }
        free(receipt);
    }
    return result;
}

static void format_reason(const char* code, char* out, size_t capacity)
{
    if (strcmp(code, "404") == 0)
    {
        format_text(out, capacity, "missing");
    }
    else if (strcmp(code, "401") == 0 || strcmp(code, "403") == 0)
    {
        format_text(out, capacity, "denied");
    }
    else if (code[0] == 0 || strcmp(code, "000") == 0)
    {
        format_text(out, capacity, "transport");
    }
    else
    {
        format_text(out, capacity, "http-%s", code);
    }
}

static int registry_call(const char* output, const char* url, int deadline, char** extra, size_t extra_count,
                         char* code, size_t code_capacity)
{
    char kill_after[] = "--kill-after=5s";
    char deadline_text[32];
    format_text(deadline_text, sizeof(deadline_text), "%ds", deadline);
    char max_time[32];
    format_text(max_time, sizeof(max_time), "%d", deadline - 10);
    char* arguments[64];
    size_t count = 0;
    arguments[count++] = "timeout";
    arguments[count++] = kill_after;
    arguments[count++] = deadline_text;
    arguments[count++] = "curl";
    arguments[count++] = "--fail";
    arguments[count++] = "--location";
    arguments[count++] = "--proto";
    arguments[count++] = "=https";
    arguments[count++] = "--proto-redir";
    arguments[count++] = "=https";
    arguments[count++] = "--connect-timeout";
    arguments[count++] = "15";
    arguments[count++] = "--max-time";
    arguments[count++] = max_time;
    arguments[count++] = "--speed-time";
    arguments[count++] = "30";
    arguments[count++] = "--speed-limit";
    arguments[count++] = "1024";
    arguments[count++] = "--silent";
    arguments[count++] = "--show-error";
    arguments[count++] = "--write-out";
    arguments[count++] = "%{http_code}";
    arguments[count++] = "--output";
    arguments[count++] = (char*)output;
    for (size_t i = 0; i < extra_count; i += 1)
    {
        arguments[count++] = extra[i];
    }
    arguments[count++] = (char*)url;
    arguments[count] = NULL;
    int status = 1;
    size_t length = 0;
    char* result = capture_command(arguments, &status, &length);
    code[0] = 0;
    if (result != NULL)
    {
        while (length > 0 && (result[length - 1] == '\n' || result[length - 1] == '\r'))
        {
            length -= 1;
        }
        if (length >= code_capacity)
        {
            length = code_capacity - 1;
        }
        memcpy(code, result, length);
        code[length] = 0;
    }
    free(result);
    return status;
}

static char* parse_token_value(const char* path)
{
    size_t length = 0;
    char* data = read_file_data(path, &length);
    char* token = NULL;
    if (data != NULL)
    {
        const char* needle = "\"token\"";
        const char* found = strstr(data, needle);
        while (found != NULL)
        {
            const char* at = found + strlen(needle);
            while (*at == ' ' || *at == '\t' || *at == '\r' || *at == '\n')
            {
                at += 1;
            }
            if (*at == ':')
            {
                at += 1;
                while (*at == ' ' || *at == '\t' || *at == '\r' || *at == '\n')
                {
                    at += 1;
                }
                if (*at == '"')
                {
                    at += 1;
                    const char* end = strchr(at, '"');
                    if (end != NULL)
                    {
                        size_t token_length = (size_t)(end - at);
                        token = malloc(token_length + 1);
                        if (token != NULL)
                        {
                            memcpy(token, at, token_length);
                            token[token_length] = 0;
                        }
                    }
                }
                break;
            }
            found = strstr(found + 1, needle);
        }
    }
    free(data);
    return token;
}

static char* last_header_location(const char* path)
{
    size_t length = 0;
    char* data = read_file_data(path, &length);
    char* result = NULL;
    if (data != NULL)
    {
        size_t offset = 0;
        while (offset < length)
        {
            size_t end = offset;
            while (end < length && data[end] != '\n')
            {
                end += 1;
            }
            size_t line_length = end - offset;
            if (line_length > 0 && data[offset + line_length - 1] == '\r')
            {
                line_length -= 1;
            }
            if (line_length >= 9 && strncasecmp(data + offset, "location:", 9) == 0)
            {
                size_t at = 9;
                while (at < line_length && (data[offset + at] == ' ' || data[offset + at] == '\t'))
                {
                    at += 1;
                }
                size_t value_end = at;
                while (value_end < line_length && data[offset + value_end] != ' ' && data[offset + value_end] != '\t')
                {
                    value_end += 1;
                }
                free(result);
                result = malloc(value_end - at + 1);
                if (result != NULL)
                {
                    memcpy(result, data + offset + at, value_end - at);
                    result[value_end - at] = 0;
                }
            }
            offset = end < length ? end + 1 : end;
        }
    }
    free(data);
    return result != NULL ? result : strdup("");
}

static bool manifest_lists(const char* name)
{
    int index = component_index(name);
    char manifest_path[PATH_MAX];
    format_text(manifest_path, sizeof(manifest_path), "%s/manifest", scratch_directory);
    size_t length = 0;
    char* data = read_file_data(manifest_path, &length);
    bool listed = false;
    if (data != NULL && index >= 0)
    {
        char* needle = format_alloc("\"digest\":\"sha256:%s\"", components[index].digest);
        listed = needle != NULL && strstr(data, needle) != NULL;
        free(needle);
    }
    free(data);
    return listed;
}

static bool mirror_ready(void)
{
    bool result = false;
    if (mirror_state != 0)
    {
        result = mirror_state == 1;
    }
    else
    {
        mirror_state = 2;
        if (mirror_manifest[0] == 0)
        {
            log_line("source=mirror unavailable reason=unpublished");
        }
        else
        {
            const char* setting = getenv("BUSTER_HOSTED_MIRROR");
            if (setting != NULL && strcmp(setting, "off") == 0)
            {
                log_line("source=mirror unavailable reason=disabled");
            }
            else
            {
                char token_path[PATH_MAX];
                char header_path[PATH_MAX];
                char manifest_path[PATH_MAX];
                format_text(token_path, sizeof(token_path), "%s/token.json", scratch_directory);
                format_text(header_path, sizeof(header_path), "%s/header", scratch_directory);
                format_text(manifest_path, sizeof(manifest_path), "%s/manifest", scratch_directory);
                char token_url[PATH_MAX];
                format_text(token_url, sizeof(token_url), "https://%s/token?service=%s&scope=repository:%s:pull",
                            mirror_registry, mirror_registry, mirror_repository);
                char* token_extras[] = { "--retry", "3", "--retry-all-errors", "--retry-max-time", "40" };
                char code[64];
                int status = registry_call(token_path, token_url, 60, token_extras, 5, code, sizeof(code));
                if (status != 0)
                {
                    char reason[128];
                    format_reason(code, reason, sizeof(reason));
                    log_line("source=mirror unavailable reason=%s stage=token http=%s", reason,
                             code[0] != 0 ? code : "none");
                }
                else
                {
                    char* token = parse_token_value(token_path);
                    (void)unlink(token_path);
                    if (token == NULL || token[0] == 0)
                    {
                        free(token);
                        log_line("source=mirror unavailable reason=malformed-token stage=token");
                    }
                    else
                    {
                        char header_line[BUSTER_RELEASE_URL_LIMIT + 64];
                        format_text(header_line, sizeof(header_line), "Authorization: Bearer %s\n", token);
                        bool header_ok = write_bytes(header_path, header_line, strlen(header_line), false);
                        free(token);
                        if (!header_ok)
                        {
                            log_line("source=mirror unavailable reason=malformed-token stage=token");
                        }
                        else
                        {
                            char header_argument[PATH_MAX + 1];
                            format_text(header_argument, sizeof(header_argument), "@%s", header_path);
                            char manifest_url[PATH_MAX];
                            format_text(manifest_url, sizeof(manifest_url), "https://%s/v2/%s/manifests/sha256:%s",
                                        mirror_registry, mirror_repository, mirror_manifest);
                            char* manifest_extras[] = {
                                "--retry", "3", "--retry-all-errors", "--retry-max-time", "40",
                                "-H", header_argument, "-H", "Accept: application/vnd.oci.image.manifest.v1+json"
                            };
                            status = registry_call(manifest_path, manifest_url, 60, manifest_extras, 9, code, sizeof(code));
                            if (status != 0)
                            {
                                char reason[128];
                                format_reason(code, reason, sizeof(reason));
                                log_line("source=mirror unavailable reason=%s stage=manifest http=%s", reason,
                                         code[0] != 0 ? code : "none");
                            }
                            else
                            {
                                char actual[65];
                                bool valid = sha256_file(manifest_path, actual);
                                if (!valid || strcmp(actual, mirror_manifest) != 0)
                                {
                                    die("mirror integrity failure: manifest does not match the pinned digest");
                                }
                                mirror_state = 1;
                                result = true;
                            }
                        }
                    }
                }
            }
        }
    }
    return result;
}

static int download_component(const char* name, const char* output)
{
    int result = 1;
    int index = component_index(name);
    if (index >= 0)
    {
        log_line("component=%s version=%s source=upstream", name, components[index].version);
        char* write_out = format_alloc(
            "hosted-release: component=%s http=%%{http_code} last_bytes=%%{size_download} last_seconds=%%{time_total}\n",
            name);
        char* arguments[] = {
            "timeout", "--kill-after=5s", "300s", "curl", "--fail", "--location", "--proto", "=https",
            "--proto-redir", "=https", "--connect-timeout", "15", "--max-time", "90", "--speed-time", "30",
            "--speed-limit", "1024", "--retry", "8", "--retry-all-errors", "--retry-max-time", "240",
            "--silent", "--show-error", "--write-out", write_out, "--output", (char*)output,
            components[index].url, NULL
        };
        int status = run_command(arguments, -1, -3, -1);
        free(write_out);
        if (status == 0)
        {
            if (!verify_file(name, output))
            {
                fprintf(stderr, "hosted-release: integrity failure for %s\n", name);
            }
            else
            {
                result = 0;
            }
        }
    }
    return result;
}

static bool mirror_fetch(const char* name, const char* output)
{
    bool result = false;
    if (mirror_ready())
    {
        int index = component_index(name);
        if (index < 0 || !manifest_lists(name))
        {
            die("mirror integrity failure: the pinned manifest does not list %s", name);
        }
        log_line("component=%s version=%s source=mirror", name, components[index].version);
        char header_path[PATH_MAX];
        char header_argument[PATH_MAX + 1];
        format_text(header_path, sizeof(header_path), "%s/header", scratch_directory);
        format_text(header_argument, sizeof(header_argument), "@%s", header_path);
        char blob_url[PATH_MAX];
        format_text(blob_url, sizeof(blob_url), "https://%s/v2/%s/blobs/sha256:%s",
                    mirror_registry, mirror_repository, components[index].digest);
        char* extras[] = {
            "--retry", "3", "--retry-all-errors", "--retry-max-time", "120", "-H", header_argument
        };
        char code[64];
        int status = registry_call(output, blob_url, 300, extras, 7, code, sizeof(code));
        if (status != 0)
        {
            char reason[128];
            format_reason(code, reason, sizeof(reason));
            log_line("component=%s source=mirror unavailable reason=%s http=%s", name, reason,
                     code[0] != 0 ? code : "none");
            (void)unlink(output);
        }
        else if (!verify_file(name, output))
        {
            die("mirror integrity failure for %s", name);
        }
        else
        {
            struct stat info;
            long long bytes = stat(output, &info) == 0 ? (long long)info.st_size : 0;
            log_line("component=%s source=mirror verified=true bytes=%lld", name, bytes);
            result = true;
        }
    }
    return result;
}

static int acquire_component(const char* name, const char* output)
{
    int result = 1;
    if (!mirror_fetch(name, output))
    {
        result = download_component(name, output);
    }
    else
    {
        result = 0;
    }
    return result;
}

static void prepare_command(const char* directory)
{
    char parent[PATH_MAX];
    path_dirname(directory, parent, sizeof(parent));
    if (!make_directories(parent))
    {
        exit(1);
    }
    char lock_file[PATH_MAX];
    format_text(lock_file, sizeof(lock_file), "%s.lock", directory);
    int lock = open(lock_file, O_CREAT | O_WRONLY, 0666);
    bool locked = lock >= 0;
    while (locked && flock(lock, LOCK_EX) != 0)
    {
        locked = errno == EINTR;
    }
    if (!locked)
    {
        exit(1);
    }
    char template[PATH_MAX];
    format_text(template, sizeof(template), "%s.prepare.XXXXXXXX", directory);
    if (mkdtemp(template) == NULL)
    {
        exit(1);
    }
    format_text(temporary_path, sizeof(temporary_path), "%s", template);
    time_t started = time(NULL);
    for (size_t i = 0; i < component_count; i += 1)
    {
        char existing[PATH_MAX];
        char target[PATH_MAX];
        format_text(existing, sizeof(existing), "%s/%s", directory, components[i].name);
        format_text(target, sizeof(target), "%s/%s", temporary_path, components[i].name);
        bool cached = directory_not_link(directory) && verify_file(components[i].name, existing);
        if (cached)
        {
            log_line("component=%s source=cache verified=true", components[i].name);
            if (!copy_file_preserve(existing, target))
            {
                exit(1);
            }
        }
        else if (acquire_component(components[i].name, target) != 0)
        {
            die("acquisition failed for %s", components[i].name);
        }
    }
    if (!verify_directory(temporary_path, false))
    {
        die("prepared inputs failed verification");
    }
    (void)remove_tree(directory);
    if (rename(temporary_path, directory) != 0)
    {
        exit(1);
    }
    temporary_path[0] = 0;
    char* du_arguments[] = { "du", "-sb", "--", (char*)directory, NULL };
    int status = 1;
    char* du = capture_line(du_arguments, &status);
    char size[64] = "0";
    if (du != NULL)
    {
        size_t at = 0;
        while (du[at] != 0 && du[at] != ' ' && du[at] != '\t')
        {
            if (at + 1 < sizeof(size))
            {
                size[at] = du[at];
            }
            at += 1;
        }
        if (at < sizeof(size))
        {
            size[at] = 0;
        }
    }
    free(du);
    log_line("prepared=%s seconds=%lld bytes=%s", directory, (long long)(time(NULL) - started), size);
}

static void get_command(const char* name, const char* output)
{
    char parent[PATH_MAX];
    path_dirname(output, parent, sizeof(parent));
    if (!make_directories(parent))
    {
        exit(1);
    }
    char template[PATH_MAX];
    format_text(template, sizeof(template), "%s.download.XXXXXXXX", output);
    int descriptor = mkstemp(template);
    if (descriptor < 0)
    {
        exit(1);
    }
    close(descriptor);
    format_text(temporary_path, sizeof(temporary_path), "%s", template);
    const char* handoff = getenv("BUSTER_HOSTED_RELEASES");
    if (handoff != NULL)
    {
        struct stat info;
        if (handoff[0] == 0 || (lstat(handoff, &info) == 0 && S_ISLNK(info.st_mode)))
        {
            die("invalid hosted handoff directory");
        }
        char source[PATH_MAX];
        format_text(source, sizeof(source), "%s/%s", handoff, name);
        if (!verify_file(name, source))
        {
            die("invalid hosted handoff for %s; refusing per-shard upstream fallback", name);
        }
        if (!copy_file_preserve(source, temporary_path))
        {
            exit(1);
        }
    }
    else if (acquire_component(name, temporary_path) != 0)
    {
        die("acquisition failed for %s", name);
    }
    if (!verify_file(name, temporary_path))
    {
        die("copied input changed for %s", name);
    }
    if (rename(temporary_path, output) != 0)
    {
        exit(1);
    }
    temporary_path[0] = 0;
}

static bool publish_blob(const char* file, const char* digest)
{
    bool result = false;
    char base[256];
    format_text(base, sizeof(base), "https://%s", mirror_registry);
    char header_path[PATH_MAX];
    char header_argument[PATH_MAX + 1];
    char headers_path[PATH_MAX];
    char code[64];
    format_text(header_path, sizeof(header_path), "%s/header", scratch_directory);
    format_text(header_argument, sizeof(header_argument), "@%s", header_path);
    format_text(headers_path, sizeof(headers_path), "%s/headers", scratch_directory);
    char url[PATH_MAX];
    format_text(url, sizeof(url), "%s/v2/%s/blobs/sha256:%s", base, mirror_repository, digest);
    char* probe_extras[] = { "--head", "-H", header_argument };
    int status = registry_call("/dev/null", url, 60, probe_extras, 3, code, sizeof(code));
    if (status == 0)
    {
        log_line("publish blob=%s present", digest);
        result = true;
    }
    else if (strcmp(code, "404") != 0)
    {
        char reason[128];
        format_reason(code, reason, sizeof(reason));
        die("publish blob probe failed: %s", reason);
    }
    else
    {
        char upload_url[PATH_MAX];
        format_text(upload_url, sizeof(upload_url), "%s/v2/%s/blobs/uploads/", base, mirror_repository);
        char* start_extras[] = { "-X", "POST", "-D", headers_path, "-H", header_argument };
        status = registry_call("/dev/null", upload_url, 60, start_extras, 6, code, sizeof(code));
        if (status != 0)
        {
            char reason[128];
            format_reason(code, reason, sizeof(reason));
            die("publish upload start failed: %s", reason);
        }
        char* location = last_header_location(headers_path);
        char full_location[PATH_MAX];
        if (location != NULL && location[0] == '/')
        {
            format_text(full_location, sizeof(full_location), "%s%s", base, location);
        }
        else
        {
            format_text(full_location, sizeof(full_location), "%s", location != NULL ? location : "");
        }
        free(location);
        char* patch_extras[] = {
            "-X", "PATCH", "-D", headers_path, "-H", header_argument,
            "-H", "Content-Type: application/octet-stream", "-T", (char*)file
        };
        status = registry_call("/dev/null", full_location, 900, patch_extras, 10, code, sizeof(code));
        if (status != 0)
        {
            char reason[128];
            format_reason(code, reason, sizeof(reason));
            die("publish upload failed: %s", reason);
        }
        location = last_header_location(headers_path);
        char commit_location[PATH_MAX * 2];
        if (location != NULL && location[0] == '/')
        {
            format_text(commit_location, sizeof(commit_location), "%s%s", base, location);
        }
        else
        {
            format_text(commit_location, sizeof(commit_location), "%s", location != NULL ? location : "");
        }
        free(location);
        char final_location[PATH_MAX * 2 + 128];
        if (strchr(commit_location, '?') != NULL)
        {
            format_text(final_location, sizeof(final_location), "%s&digest=sha256:%s", commit_location, digest);
        }
        else
        {
            format_text(final_location, sizeof(final_location), "%s?digest=sha256:%s", commit_location, digest);
        }
        char* commit_extras[] = {
            "-X", "PUT", "-H", header_argument, "-H", "Content-Length: 0"
        };
        status = registry_call("/dev/null", final_location, 60, commit_extras, 6, code, sizeof(code));
        if (status != 0)
        {
            char reason[128];
            format_reason(code, reason, sizeof(reason));
            die("publish upload commit failed: %s", reason);
        }
        struct stat info;
        long long bytes = stat(file, &info) == 0 ? (long long)info.st_size : 0;
        log_line("publish blob=%s uploaded bytes=%lld", digest, bytes);
        result = true;
    }
    return result;
}

static void publish_command(const char* directory)
{
    const char* token_secret = getenv("BUSTER_MIRROR_PUSH_TOKEN");
    const char* actor = getenv("GITHUB_ACTOR");
    if (token_secret == NULL || token_secret[0] == 0)
    {
        die("publish needs the trusted workflow token");
    }
    if (actor == NULL || actor[0] == 0)
    {
        die("publish needs the workflow actor");
    }
    if (!verify_directory(directory, false))
    {
        die("refusing to publish unverified inputs");
    }
    char base[256];
    format_text(base, sizeof(base), "https://%s", mirror_registry);
    char auth_path[PATH_MAX];
    char token_path[PATH_MAX];
    char header_path[PATH_MAX];
    char header_argument[PATH_MAX + 1];
    char config_path[PATH_MAX];
    char manifest_path[PATH_MAX];
    char readback_path[PATH_MAX];
    format_text(auth_path, sizeof(auth_path), "%s/auth", scratch_directory);
    format_text(token_path, sizeof(token_path), "%s/token.json", scratch_directory);
    format_text(header_path, sizeof(header_path), "%s/header", scratch_directory);
    format_text(header_argument, sizeof(header_argument), "@%s", header_path);
    format_text(config_path, sizeof(config_path), "%s/config", scratch_directory);
    format_text(manifest_path, sizeof(manifest_path), "%s/manifest", scratch_directory);
    format_text(readback_path, sizeof(readback_path), "%s/readback", scratch_directory);
    char auth_line[BUSTER_RELEASE_URL_LIMIT];
    format_text(auth_line, sizeof(auth_line), "user = \"%s:%s\"\n", actor, token_secret);
    if (!write_bytes(auth_path, auth_line, strlen(auth_line), false))
    {
        exit(1);
    }
    char token_url[PATH_MAX];
    format_text(token_url, sizeof(token_url), "%s/token?service=%s&scope=repository:%s:pull,push",
                base, mirror_registry, mirror_repository);
    char* token_extras[] = { "--config", auth_path };
    char code[64];
    int status = registry_call(token_path, token_url, 60, token_extras, 2, code, sizeof(code));
    if (status != 0)
    {
        char reason[128];
        format_reason(code, reason, sizeof(reason));
        die("publish token failed: %s", reason);
    }
    (void)unlink(auth_path);
    char* token = parse_token_value(token_path);
    (void)unlink(token_path);
    char header_line[BUSTER_RELEASE_URL_LIMIT + 64];
    format_text(header_line, sizeof(header_line), "Authorization: Bearer %s\n", token != NULL ? token : "");
    free(token);
    if (!write_bytes(header_path, header_line, strlen(header_line), false))
    {
        exit(1);
    }
    if (!write_bytes(config_path, "{}", 2, false))
    {
        exit(1);
    }
    char config_digest[65];
    sha256_bytes("{}", 2, config_digest);
    if (!publish_blob(config_path, config_digest))
    {
        exit(1);
    }
    ReleaseText layers = { 0 };
    bool layers_ok = true;
    for (size_t i = 0; layers_ok && i < component_count; i += 1)
    {
        char source[PATH_MAX];
        format_text(source, sizeof(source), "%s/%s", directory, components[i].name);
        layers_ok = publish_blob(source, components[i].digest);
        struct stat info;
        long long size = stat(source, &info) == 0 ? (long long)info.st_size : 0;
        char* layer = format_alloc(
            "%s{\"mediaType\":\"application/octet-stream\",\"digest\":\"sha256:%s\",\"size\":%lld,"
            "\"annotations\":{\"org.opencontainers.image.title\":\"%s\",\"org.opencontainers.image.version\":\"%s\"}}",
            layers.length == 0 ? "" : ",", components[i].digest, size, components[i].name, components[i].version);
        size_t layer_length = layer != NULL ? strlen(layer) : 0;
        if (layer == NULL || layers.length + layer_length + 1 > layers.capacity)
        {
            size_t capacity = layers.capacity == 0 ? 4096 : layers.capacity;
            while (capacity < layers.length + layer_length + 1)
            {
                capacity *= 2;
            }
            char* grown = realloc(layers.data, capacity);
            layers_ok = grown != NULL;
            if (layers_ok)
            {
                layers.data = grown;
                layers.capacity = capacity;
            }
        }
        if (layers_ok)
        {
            memcpy(layers.data + layers.length, layer, layer_length);
            layers.length += layer_length;
            layers.data[layers.length] = 0;
        }
        free(layer);
    }
    char* manifest = format_alloc(
        "{\"schemaVersion\":2,\"mediaType\":\"application/vnd.oci.image.manifest.v1+json\","
        "\"config\":{\"mediaType\":\"application/vnd.buster.hosted-inputs.config.v1+json\","
        "\"digest\":\"sha256:%s\",\"size\":2},\"layers\":[%s],"
        "\"annotations\":{\"org.opencontainers.image.source\":\"https://github.com/buster14a/buster\","
        "\"org.opencontainers.image.description\":\"Verified original Buster hosted CI release inputs\"}}",
        config_digest, layers.data != NULL ? layers.data : "");
    bool manifest_written = layers_ok && manifest != NULL && write_bytes(manifest_path, manifest, strlen(manifest), false);
    if (!manifest_written)
    {
        free(layers.data);
        free(manifest);
        exit(1);
    }
    size_t lock_length = 0;
    char* lock_data = read_file_data(lock_path, &lock_length);
    ReleaseText filtered = { 0 };
    bool filter_ok = lock_data != NULL;
    if (filter_ok)
    {
        filtered.data = malloc(lock_length + 1);
        filter_ok = filtered.data != NULL;
        if (filter_ok)
        {
            size_t offset = 0;
            while (offset < lock_length)
            {
                size_t end = offset;
                while (end < lock_length && lock_data[end] != '\n')
                {
                    end += 1;
                }
                size_t line_length = end - offset;
                bool drop = line_length >= 7 && memcmp(lock_data + offset, "mirror ", 7) == 0;
                if (!drop)
                {
                    memcpy(filtered.data + filtered.length, lock_data + offset, line_length);
                    filtered.length += line_length;
                    if (end < lock_length)
                    {
                        filtered.data[filtered.length++] = '\n';
                    }
                }
                offset = end < lock_length ? end + 1 : end;
            }
            filtered.data[filtered.length] = 0;
        }
    }
    char filtered_digest[65];
    if (filter_ok)
    {
        sha256_bytes(filtered.data, filtered.length, filtered_digest);
    }
    free(lock_data);
    free(filtered.data);
    if (!filter_ok)
    {
        free(layers.data);
        free(manifest);
        exit(1);
    }
    char tag[32];
    format_text(tag, sizeof(tag), "inputs-%.16s", filtered_digest);
    char manifest_url[PATH_MAX];
    format_text(manifest_url, sizeof(manifest_url), "%s/v2/%s/manifests/%s", base, mirror_repository, tag);
    char data_argument[PATH_MAX + 1];
    format_text(data_argument, sizeof(data_argument), "@%s", manifest_path);
    char* manifest_extras[] = {
        "-X", "PUT", "-H", header_argument, "-H", "Content-Type: application/vnd.oci.image.manifest.v1+json",
        "--data-binary", data_argument
    };
    status = registry_call("/dev/null", manifest_url, 60, manifest_extras, 8, code, sizeof(code));
    if (status != 0)
    {
        char reason[128];
        format_reason(code, reason, sizeof(reason));
        die("publish manifest failed: %s", reason);
    }
    char manifest_digest[65];
    sha256_bytes(manifest, strlen(manifest), manifest_digest);
    free(layers.data);
    free(manifest);
    char readback_url[PATH_MAX];
    format_text(readback_url, sizeof(readback_url), "%s/v2/%s/manifests/sha256:%s",
                base, mirror_repository, manifest_digest);
    char* readback_extras[] = {
        "-H", header_argument, "-H", "Accept: application/vnd.oci.image.manifest.v1+json"
    };
    status = registry_call(readback_path, readback_url, 60, readback_extras, 4, code, sizeof(code));
    if (status != 0)
    {
        char reason[128];
        format_reason(code, reason, sizeof(reason));
        die("publish read-back failed: %s", reason);
    }
    size_t manifest_length = 0;
    size_t readback_length = 0;
    char* original = read_file_data(manifest_path, &manifest_length);
    char* readback = read_file_data(readback_path, &readback_length);
    bool same = original != NULL && readback != NULL && manifest_length == readback_length &&
                memcmp(original, readback, manifest_length) == 0;
    free(original);
    free(readback);
    if (!same)
    {
        die("publish read-back differs");
    }
    log_line("publish tag=%s manifest=sha256:%s", tag, manifest_digest);
    printf("mirror %s/%s sha256:%s\n", mirror_registry, mirror_repository, manifest_digest);
}

// Extract the installed members of ARCHIVE, the official or the reduced one, into OUTPUT. With STANDARD_OUTPUT, for a
// reduced archive, keep the official layout and modes and print each extracted member there; otherwise strip the top
// directory, as an install does.
static bool extract_members(const char* archive, const char* output, bool libraries, bool libclang, int standard_output)
{
    char members[BUSTER_RELEASE_MEMBER_COUNT + BUSTER_RELEASE_LIBCLANG_MEMBER_COUNT + BUSTER_RELEASE_LIBRARY_MEMBER_COUNT][256];
    char* arguments[16 + sizeof(members) / sizeof(members[0])];
    size_t count = 0;
    arguments[count++] = "tar";
    arguments[count++] = "-I";
    arguments[count++] = "zstd -d --long=30";
    arguments[count++] = "--extract";
    arguments[count++] = "--file";
    arguments[count++] = (char*)archive;
    arguments[count++] = "--directory";
    arguments[count++] = (char*)output;
    arguments[count++] = "--no-same-owner";
    if (standard_output >= 0)
    {
        arguments[count++] = "--preserve-permissions";
        arguments[count++] = "--verbose";
        arguments[count++] = "--quoting-style=literal";
    }
    else
    {
        arguments[count++] = "--strip-components=1";
    }
    arguments[count++] = "--wildcards";
    const struct
    {
        const char* const* members;
        size_t count;
    } groups[] = {
        { llvm_members, BUSTER_RELEASE_MEMBER_COUNT },
        { llvm_libclang_members, libclang ? BUSTER_RELEASE_LIBCLANG_MEMBER_COUNT : 0 },
        { llvm_library_members, libraries ? BUSTER_RELEASE_LIBRARY_MEMBER_COUNT : 0 },
    };
    const char* version = components[component_index("llvm")].version;
    size_t member = 0;
    for (size_t group = 0; group < sizeof(groups) / sizeof(groups[0]); group += 1)
    {
        for (size_t i = 0; i < groups[group].count; i += 1)
        {
            format_text(members[member], sizeof(members[member]), "LLVM-%s-Linux-X64/%s", version, groups[group].members[i]);
            arguments[count++] = members[member];
            member += 1;
        }
    }
    arguments[count] = NULL;
    return run_command(arguments, -1, standard_output, -1) == 0;
}

// The caller has verified DIRECTORY (verify-once).
static void extract_llvm_command(const char* directory, const char* output, bool libraries, bool libclang)
{
    bool reduced = reduced_directory(directory);
    if (reduced && libraries)
    {
        die("the reduced LLVM archive has no static libraries; use the full release inputs");
    }
    char archive[PATH_MAX];
    format_text(archive, sizeof(archive), "%s/%s", directory, reduced ? BUSTER_RELEASE_REDUCED_ARCHIVE : "llvm");
    if (!extract_members(archive, output, libraries, libclang, -1))
    {
        die("LLVM extraction failed");
    }
}

// Make OUTPUT, initially absent, the reduced form of DIRECTORY's verified official inputs.
static void reduce_command(const char* directory, const char* output)
{
    struct stat info;
    if (lstat(output, &info) == 0 || errno != ENOENT)
    {
        die("the reduced directory already exists");
    }
    if (!verify_directory(directory, false))
    {
        die("refusing to reduce unverified inputs");
    }
    char template[PATH_MAX];
    format_text(template, sizeof(template), "%s.reduce.XXXXXXXX", output);
    if (mkdtemp(template) == NULL)
    {
        die("cannot create the reduced directory");
    }
    format_text(temporary_path, sizeof(temporary_path), "%s", template);
    char official[PATH_MAX];
    char tree[PATH_MAX];
    char list[PATH_MAX];
    char archive[PATH_MAX];
    char record_path[PATH_MAX];
    format_text(official, sizeof(official), "%s/llvm", directory);
    format_text(tree, sizeof(tree), "%s/tree", temporary_path);
    format_text(list, sizeof(list), "%s/members", scratch_directory);
    format_text(archive, sizeof(archive), "%s/" BUSTER_RELEASE_REDUCED_ARCHIVE, temporary_path);
    format_text(record_path, sizeof(record_path), "%s/" BUSTER_RELEASE_REDUCED_RECORD, temporary_path);
    int list_file = open(list, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    bool ok = list_file >= 0 && mkdir(tree, 0777) == 0 && extract_members(official, tree, false, true, list_file);
    if (list_file >= 0)
    {
        ok = close(list_file) == 0 && ok;
    }
    // Exactly the members extracted, in the official order: the parent directories the official selection leaves out
    // (bin, lib) stay out, so an install creates them as it does from the official archive.
    char* create_arguments[] = {
        "tar", "-I", "zstd -q -9 -T0", "--create", "--file", archive, "--directory", tree, "--format=posix",
        "--owner=0", "--group=0", "--numeric-owner", "--no-recursion", "--verbatim-files-from", "--files-from", list, NULL
    };
    ok = ok && run_command(create_arguments, -1, -1, -1) == 0 && remove_tree(tree);
    for (size_t i = 0; ok && i < component_count; i += 1)
    {
        if (strcmp(components[i].name, "llvm") != 0)
        {
            char source[PATH_MAX];
            char target[PATH_MAX];
            format_text(source, sizeof(source), "%s/%s", directory, components[i].name);
            format_text(target, sizeof(target), "%s/%s", temporary_path, components[i].name);
            ok = copy_file_preserve(source, target);
        }
    }
    char record[512];
    ok = ok && format_reduced_record(archive, record, sizeof(record)) &&
         write_bytes(record_path, record, strlen(record), false) && chmod(temporary_path, 0755) == 0 &&
         verify_directory(temporary_path, true) && rename(temporary_path, output) == 0;
    if (!ok)
    {
        die("cannot make the reduced inputs");
    }
    temporary_path[0] = 0;
    format_text(archive, sizeof(archive), "%s/" BUSTER_RELEASE_REDUCED_ARCHIVE, output);
    long long bytes = stat(archive, &info) == 0 ? (long long)info.st_size : 0;
    log_line("reduced=%s llvm-tools bytes=%lld", output, bytes);
}

int main(int argc, char** argv)
{
    parse_lock();
    const char* temp_base = getenv("TMPDIR");
    temp_base = temp_base != NULL && temp_base[0] != 0 ? temp_base : "/tmp";
    char scratch_template[PATH_MAX];
    format_text(scratch_template, sizeof(scratch_template), "%s/hosted-release.XXXXXX", temp_base);
    if (mkdtemp(scratch_template) == NULL)
    {
        exit(1);
    }
    format_text(scratch_directory, sizeof(scratch_directory), "%s", scratch_template);
    atexit(cleanup_files);
    const char* command = argc >= 2 ? argv[1] : "";
    if (strcmp(command, "version") == 0 || strcmp(command, "digest") == 0)
    {
        if (argc != 3 || !valid_component_name(argv[2]) || component_index(argv[2]) < 0)
        {
            die("unknown component");
        }
        int index = component_index(argv[2]);
        printf("%s\n", strcmp(command, "version") == 0 ? components[index].version : components[index].digest);
    }
    else if (strcmp(command, "verify") == 0)
    {
        if (argc != 3)
        {
            die("usage: verify DIRECTORY");
        }
        if (!verify_directory(argv[2], false))
        {
            exit(1);
        }
    }
    else if (strcmp(command, "verify-once") == 0)
    {
        if (argc != 3 || argv[2][0] == 0 || strcmp(argv[2], "/") == 0)
        {
            die("usage: verify-once DIRECTORY");
        }
        (void)verify_once_command(argv[2]);
    }
    else if (strcmp(command, "prepare") == 0)
    {
        if (argc != 3 || argv[2][0] == 0 || strcmp(argv[2], "/") == 0)
        {
            die("usage: prepare DIRECTORY");
        }
        prepare_command(argv[2]);
    }
    else if (strcmp(command, "get") == 0)
    {
        if (argc != 4 || !valid_component_name(argv[2]) || component_index(argv[2]) < 0)
        {
            die("usage: get COMPONENT OUTPUT");
        }
        get_command(argv[2], argv[3]);
    }
    else if (strcmp(command, "extract-llvm") == 0)
    {
        bool good = argc == 6;
        for (int i = 4; good && i < 6; i += 1)
        {
            good = strcmp(argv[i], "0") == 0 || strcmp(argv[i], "1") == 0;
        }
        if (!good)
        {
            die("usage: extract-llvm DIRECTORY OUTPUT LIBRARIES(0|1) LIBCLANG(0|1)");
        }
        extract_llvm_command(argv[2], argv[3], strcmp(argv[4], "1") == 0, strcmp(argv[5], "1") == 0);
    }
    else if (strcmp(command, "reduce") == 0)
    {
        if (argc != 4 || argv[3][0] == 0)
        {
            die("usage: reduce DIRECTORY OUTPUT");
        }
        reduce_command(argv[2], argv[3]);
    }
    else if (strcmp(command, "publish") == 0)
    {
        if (argc != 3)
        {
            die("usage: publish DIRECTORY");
        }
        publish_command(argv[2]);
    }
    else
    {
        die("usage: hosted-release version|digest COMPONENT | verify|verify-once|prepare|publish DIRECTORY | get COMPONENT OUTPUT | "
            "reduce DIRECTORY OUTPUT | extract-llvm DIRECTORY OUTPUT LIBRARIES LIBCLANG");
    }
    return 0;
}
