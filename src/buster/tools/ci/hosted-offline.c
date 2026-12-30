// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The hosted jobs' external inputs besides the release inputs (#2275; docs/hosted-toolchain.md, "Offline inputs"):
// the apt packages setup-hosted.c installs. Commands:
//   hosted-offline keys
//   hosted-offline key-files
//   hosted-offline prepare ROOT
//   hosted-offline verify ROOT
//   hosted-offline apt-install ROOT
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <ctype.h>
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

#define BUSTER_OFFLINE_FORMAT "buster-hosted-apt 3"
#define BUSTER_BASE_PACKAGES 10
#define BUSTER_WAVEFRONT_PACKAGES 11
#define BUSTER_OFFLINE_PACKAGES (BUSTER_BASE_PACKAGES + BUSTER_WAVEFRONT_PACKAGES)

typedef struct MapEntry MapEntry;
struct MapEntry
{
    char* key;
    char* value;
};

typedef struct StringMap StringMap;
struct StringMap
{
    MapEntry* entries;
    size_t count;
    size_t capacity;
};

typedef struct StringList StringList;
struct StringList
{
    char** items;
    size_t count;
    size_t capacity;
};

typedef struct DebInfo DebInfo;
struct DebInfo
{
    char* package;
    char* version;
    char* architecture;
    char* relations;
    char* name;
    char* filename;
};

typedef struct DebList DebList;
struct DebList
{
    DebInfo* items;
    size_t count;
    size_t capacity;
};

typedef struct RelationRow RelationRow;
struct RelationRow
{
    char* owner;
    char* owner_version;
    char* name;
    char op[8];
    char* required;
    bool alternative;
};

typedef struct RelationList RelationList;
struct RelationList
{
    RelationRow* items;
    size_t count;
    size_t capacity;
};

static const char* const package_names[BUSTER_OFFLINE_PACKAGES] = {
    "gcc", "g++", "binutils", "libc6-dev", "gdb", "zstd", "linux-perf",
    "libzstd-dev", "libxml2-dev", "zlib1g-dev",
    "pkg-config", "libfreetype-dev", "libx11-dev", "libxext-dev", "libxfixes-dev",
    "libxrandr-dev", "libgl-dev", "libegl-dev", "qemu-user", "csmith", "libcsmith-dev"
};
static const char* const relation_packages[BUSTER_OFFLINE_PACKAGES] = {
    "gcc", "g++", "binutils", "libc6-dev", "gdb", "zstd", "linux-perf",
    "libzstd-dev", "libxml2-dev", "zlib1g-dev",
    "pkg-config", "libfreetype-dev", "libx11-dev", "libxext-dev", "libxfixes-dev",
    "libxrandr-dev", "libgl-dev", "libegl-dev", "qemu-user", "csmith", "libcsmith-dev"
};

static char temporary_directory_path[PATH_MAX];
static char hosts_file_path[PATH_MAX];
static long long retry_seconds;
static StringList selected_debs;
static StringMap left_versions;
static char apt_source_value[32];
static char* apt_detail_value;
static char ci_source_value[32];
static char* ci_detail_value;
static bool wavefront_set;
static char script_directory[PATH_MAX];

static size_t package_count(void)
{
    return wavefront_set ? BUSTER_OFFLINE_PACKAGES : BUSTER_BASE_PACKAGES;
}

static void die(const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    fputs("::error title=Offline hosted inputs::", stderr);
    vfprintf(stderr, format, arguments);
    fputc('\n', stderr);
    va_end(arguments);
    exit(1);
}

static void warn_line(const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    fputs("::warning title=Offline hosted inputs::", stderr);
    vfprintf(stderr, format, arguments);
    fputc('\n', stderr);
    va_end(arguments);
}

static void log_line(const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    fputs("hosted-offline: ", stderr);
    vfprintf(stderr, format, arguments);
    fputc('\n', stderr);
    va_end(arguments);
}

static char* format_alloc(const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    int length = vsnprintf(NULL, 0, format, arguments);
    va_end(arguments);
    char* result = NULL;
    if (length >= 0)
    {
        result = malloc((size_t)length + 1);
        if (result != NULL)
        {
            va_list copy;
            va_start(copy, format);
            (void)vsnprintf(result, (size_t)length + 1, format, copy);
            va_end(copy);
        }
    }
    return result;
}

static void format_text(char* out, size_t capacity, const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    int length = vsnprintf(out, capacity, format, arguments);
    va_end(arguments);
    if (length < 0 || (size_t)length >= capacity)
    {
        die("path or command too long");
    }
}

static void summary_line(const char* format, ...)
{
    const char* path = getenv("GITHUB_STEP_SUMMARY");
    if (path != NULL && path[0] != 0)
    {
        va_list arguments;
        va_start(arguments, format);
        int length = vsnprintf(NULL, 0, format, arguments);
        va_end(arguments);
        char* text = length >= 0 ? malloc((size_t)length + 1) : NULL;
        if (text == NULL)
        {
            die("out of memory");
        }
        va_list copy;
        va_start(copy, format);
        (void)vsnprintf(text, (size_t)length + 1, format, copy);
        va_end(copy);
        FILE* file = fopen(path, "ab");
        bool ok = file != NULL && fwrite(text, 1, (size_t)length, file) == (size_t)length;
        if (file != NULL)
        {
            ok = fclose(file) == 0 && ok;
        }
        free(text);
        if (!ok)
        {
            die("can't append to GITHUB_STEP_SUMMARY");
        }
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
    bool ok = path == NULL || path[0] == 0 || (lstat(path, &info) != 0 && errno == ENOENT);
    if (!ok)
    {
        ok = nftw(path, remove_entry, 32, FTW_DEPTH | FTW_PHYS) == 0;
    }
    return ok;
}

static void cleanup_temporary(void)
{
    if (temporary_directory_path[0] != 0)
    {
        (void)remove_tree(temporary_directory_path);
        temporary_directory_path[0] = 0;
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

static char* read_file_data(const char* path, size_t* length_out)
{
    FILE* file = fopen(path, "rb");
    char* data = NULL;
    size_t length = 0;
    if (file != NULL)
    {
        size_t capacity = 4096;
        data = malloc(capacity + 1);
        bool ok = data != NULL;
        while (ok)
        {
            if (length == capacity)
            {
                capacity *= 2;
                char* grown = realloc(data, capacity + 1);
                ok = grown != NULL;
                if (ok)
                {
                    data = grown;
                }
            }
            if (ok)
            {
                size_t got = fread(data + length, 1, capacity - length, file);
                length += got;
                ok = !ferror(file);
                if (got == 0)
                {
                    break;
                }
            }
        }
        if (ok && data != NULL)
        {
            data[length] = 0;
        }
        else
        {
            free(data);
            data = NULL;
        }
        fclose(file);
    }
    if (length_out != NULL)
    {
        *length_out = data != NULL ? length : 0;
    }
    return data;
}

static bool write_data(const char* path, const char* data, size_t length, bool append)
{
    int flags = O_WRONLY | O_CREAT | (append ? O_APPEND : O_TRUNC);
    int descriptor = open(path, flags, 0666);
    bool ok = descriptor >= 0;
    size_t offset = 0;
    while (ok && offset < length)
    {
        ssize_t written = write(descriptor, data + offset, length - offset);
        if (written > 0)
        {
            offset += (size_t)written;
        }
        else if (written < 0 && errno == EINTR)
        {
            continue;
        }
        else
        {
            ok = false;
        }
    }
    if (descriptor >= 0)
    {
        ok = close(descriptor) == 0 && ok;
    }
    return ok;
}

static bool write_text(const char* path, const char* text, bool append)
{
    return write_data(path, text, strlen(text), append);
}

static int status_code(int raw)
{
    return raw < 0 ? 1 : WIFEXITED(raw) ? WEXITSTATUS(raw) : WIFSIGNALED(raw) ? 128 + WTERMSIG(raw) : 1;
}

static int wait_for(pid_t child)
{
    int raw = 0;
    pid_t waited = -1;
    do
    {
        waited = waitpid(child, &raw, 0);
    }
    while (waited < 0 && errno == EINTR);
    return waited == child ? status_code(raw) : 1;
}

static int run_argv_io(char** arguments, const char* cwd, const char* stdin_path, const char* stdout_path, bool append, const char* stderr_path)
{
    pid_t child = fork();
    int result = 1;
    if (child == 0)
    {
        bool ok = true;
        if (stdin_path != NULL)
        {
            int descriptor = open(stdin_path, O_RDONLY);
            ok = descriptor >= 0 && dup2(descriptor, STDIN_FILENO) >= 0;
            if (descriptor >= 0)
            {
                close(descriptor);
            }
        }
        if (ok && stdout_path != NULL)
        {
            int flags = O_WRONLY | O_CREAT | (append ? O_APPEND : O_TRUNC);
            int descriptor = open(stdout_path, flags, 0666);
            ok = descriptor >= 0 && dup2(descriptor, STDOUT_FILENO) >= 0;
            if (descriptor >= 0)
            {
                close(descriptor);
            }
        }
        if (ok && stderr_path != NULL)
        {
            int descriptor = open(stderr_path, O_WRONLY | O_CREAT | O_TRUNC, 0666);
            ok = descriptor >= 0 && dup2(descriptor, STDERR_FILENO) >= 0;
            if (descriptor >= 0)
            {
                close(descriptor);
            }
        }
        if (ok && cwd != NULL && chdir(cwd) != 0)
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
        result = wait_for(child);
    }
    return result;
}

static char* capture_argv_data(char** arguments, const char* cwd, const void* input, size_t input_length, int stderr_mode,
                               int* status_out, size_t* length_out)
{
    int descriptors[2];
    char* data = NULL;
    int status = 1;
    size_t length = 0;
    if (pipe(descriptors) == 0)
    {
        pid_t child = fork();
        if (child == 0)
        {
            close(descriptors[0]);
            bool ok = dup2(descriptors[1], STDOUT_FILENO) >= 0;
            close(descriptors[1]);
            if (ok && stderr_mode == 1)
            {
                int descriptor = open("/dev/null", O_WRONLY);
                ok = descriptor >= 0 && dup2(descriptor, STDERR_FILENO) >= 0;
                if (descriptor >= 0)
                {
                    close(descriptor);
                }
            }
            else if (ok && stderr_mode == 2)
            {
                ok = dup2(STDOUT_FILENO, STDERR_FILENO) >= 0;
            }
            if (ok && cwd != NULL && chdir(cwd) != 0)
            {
                ok = false;
            }
            if (ok)
            {
                execvp(arguments[0], arguments);
            }
            _exit(127);
        }
        close(descriptors[1]);
        if (child > 0)
        {
            size_t capacity = 4096;
            data = malloc(capacity + 1);
            bool ok = data != NULL;
            while (ok)
            {
                if (length == capacity)
                {
                    capacity *= 2;
                    char* grown = realloc(data, capacity + 1);
                    ok = grown != NULL;
                    if (ok)
                    {
                        data = grown;
                    }
                }
                if (ok)
                {
                    ssize_t got = read(descriptors[0], data + length, capacity - length);
                    if (got > 0)
                    {
                        length += (size_t)got;
                    }
                    else if (got < 0 && errno == EINTR)
                    {
                        continue;
                    }
                    else
                    {
                        break;
                    }
                }
            }
            if (ok)
            {
                data[length] = 0;
            }
            else
            {
                free(data);
                data = NULL;
            }
            status = wait_for(child);
        }
        close(descriptors[0]);
    }
    if (status_out != NULL)
    {
        *status_out = status;
    }
    if (length_out != NULL)
    {
        *length_out = length;
    }
    (void)input;
    (void)input_length;
    return data;
}

static char* capture_command(char** arguments, int stderr_mode, int* status_out)
{
    size_t length = 0;
    char* data = capture_argv_data(arguments, NULL, NULL, 0, stderr_mode, status_out, &length);
    if (data != NULL)
    {
        while (length > 0 && (data[length - 1] == '\n' || data[length - 1] == '\r'))
        {
            length -= 1;
            data[length] = 0;
        }
    }
    return data;
}



static void map_set(StringMap* map, const char* key, const char* value)
{
    bool found = false;
    for (size_t i = 0; i < map->count && !found; i += 1)
    {
        if (strcmp(map->entries[i].key, key) == 0)
        {
            free(map->entries[i].value);
            map->entries[i].value = strdup(value);
            found = true;
        }
    }
    if (!found)
    {
        if (map->count == map->capacity)
        {
            size_t next = map->capacity == 0 ? 16 : map->capacity * 2;
            MapEntry* grown = realloc(map->entries, next * sizeof(MapEntry));
            if (grown == NULL)
            {
                die("out of memory");
            }
            map->entries = grown;
            map->capacity = next;
        }
        map->entries[map->count].key = strdup(key);
        map->entries[map->count].value = strdup(value);
        map->count += 1;
    }
}

static const char* map_get(const StringMap* map, const char* key)
{
    const char* value = NULL;
    for (size_t i = 0; i < map->count && value == NULL; i += 1)
    {
        if (strcmp(map->entries[i].key, key) == 0)
        {
            value = map->entries[i].value;
        }
    }
    return value;
}

static bool map_has(const StringMap* map, const char* key)
{
    return map_get(map, key) != NULL;
}

static void list_append(StringList* list, const char* text)
{
    if (list->count == list->capacity)
    {
        size_t next = list->capacity == 0 ? 16 : list->capacity * 2;
        char** grown = realloc(list->items, next * sizeof(char*));
        if (grown == NULL)
        {
            die("out of memory");
        }
        list->items = grown;
        list->capacity = next;
    }
    list->items[list->count++] = strdup(text);
}

static void list_clear(StringList* list)
{
    for (size_t i = 0; i < list->count; i += 1)
    {
        free(list->items[i]);
    }
    free(list->items);
    list->items = NULL;
    list->count = 0;
    list->capacity = 0;
}

static char* join_packages(const char* sep)
{
    char* result = format_alloc("%s", "");
    for (size_t i = 0; i < package_count(); i += 1)
    {
        char* next = format_alloc("%s%s%s", result, i == 0 ? "" : sep, relation_packages[i]);
        free(result);
        result = next;
    }
    return result != NULL ? result : format_alloc("%s", "");
}

static bool valid_identifier(const char* text)
{
    bool valid = text != NULL && text[0] != 0;
    for (size_t i = 0; valid && text[i] != 0; i += 1)
    {
        char c = text[i];
        valid = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-';
    }
    return valid;
}

static char* runner_image(void)
{
    const char* image_os = getenv("ImageOS");
    const char* image_version = getenv("ImageVersion");
    if (!valid_identifier(image_os) || !valid_identifier(image_version))
    {
        die("the apt bundle is its runner image's: ImageOS and ImageVersion must name the image, as on a GitHub-hosted runner");
    }
    char* release = format_alloc("%s", "");
    size_t length = 0;
    char* os_data = read_file_data("/etc/os-release", &length);
    if (os_data != NULL)
    {
        size_t offset = 0;
        while (offset < length)
        {
            size_t end = offset;
            while (end < length && os_data[end] != '\n')
            {
                end += 1;
            }
            if (end - offset > 11 && memcmp(os_data + offset, "VERSION_ID=", 11) == 0)
            {
                char* value = format_alloc("%.*s", (int)(end - offset - 11), os_data + offset + 11);
                if (value != NULL)
                {
                    size_t value_length = strlen(value);
                    if (value_length >= 2 && value[0] == '"' && value[value_length - 1] == '"')
                    {
                        value[value_length - 1] = 0;
                        memmove(value, value + 1, value_length);
                    }
                    free(release);
                    release = value;
                }
                break;
            }
            offset = end < length ? end + 1 : end;
        }
        free(os_data);
    }
    char* architecture_args[] = { "dpkg", "--print-architecture", NULL };
    int architecture_status = 1;
    char* architecture = capture_command(architecture_args, 0, &architecture_status);
    if (architecture_status != 0 || architecture == NULL)
    {
        die("can't read dpkg's architecture");
    }
    char* result = format_alloc("%s %s %s %s", image_os, image_version, release, architecture);
    free(release);
    free(architecture);
    return result;
}

static void relation_list_add(RelationList* list, const char* owner, const char* owner_version, const char* name,
                              const char* op, const char* required, bool alternative)
{
    if (list->count == list->capacity)
    {
        size_t next = list->capacity == 0 ? 16 : list->capacity * 2;
        RelationRow* grown = realloc(list->items, next * sizeof(RelationRow));
        if (grown == NULL)
        {
            die("out of memory");
        }
        list->items = grown;
        list->capacity = next;
    }
    RelationRow* row = &list->items[list->count++];
    row->owner = strdup(owner);
    row->owner_version = strdup(owner_version);
    row->name = strdup(name);
    format_text(row->op, sizeof(row->op), "%s", op);
    row->required = strdup(required);
    row->alternative = alternative;
}

static void relation_list_clear(RelationList* list)
{
    for (size_t i = 0; i < list->count; i += 1)
    {
        free(list->items[i].owner);
        free(list->items[i].owner_version);
        free(list->items[i].name);
        free(list->items[i].required);
    }
    free(list->items);
    list->items = NULL;
    list->count = 0;
    list->capacity = 0;
}

static void parse_relation_alternative(const char* owner, const char* owner_version, const char* alternative,
                                       bool is_alternative, RelationList* out)
{
    size_t length = strlen(alternative);
    char* copy = format_alloc("%.*s", (int)length, alternative);
    if (copy == NULL)
    {
        die("out of memory");
    }
    char* at = copy;
    while (*at == ' ' || *at == '\t')
    {
        at += 1;
    }
    char* name_start = at;
    while (*at != 0 && *at != ':' && *at != '(' && *at != ' ' && *at != '\t')
    {
        at += 1;
    }
    char name[256];
    size_t name_length = (size_t)(at - name_start);
    if (name_length >= sizeof(name))
    {
        name_length = sizeof(name) - 1;
    }
    memcpy(name, name_start, name_length);
    name[name_length] = 0;
    if (*at == ':')
    {
        while (*at != 0 && *at != '(' && *at != ' ' && *at != '\t')
        {
            at += 1;
        }
    }
    while (*at == ' ' || *at == '\t')
    {
        at += 1;
    }
    char op[8] = "-";
    char required[256] = "-";
    if (*at == '(')
    {
        char* close = strchr(at + 1, ')');
        if (close != NULL)
        {
            *close = 0;
            char* inner = at + 1;
            while (*inner == ' ' || *inner == '\t')
            {
                inner += 1;
            }
            char* end = inner + strlen(inner);
            while (end > inner && (end[-1] == ' ' || end[-1] == '\t'))
            {
                end -= 1;
                *end = 0;
            }
            size_t op_length = 0;
            while (inner[op_length] == '<' || inner[op_length] == '>' || inner[op_length] == '=')
            {
                op_length += 1;
            }
            if (op_length > 0)
            {
                if (op_length >= sizeof(op))
                {
                    op_length = sizeof(op) - 1;
                }
                memcpy(op, inner, op_length);
                op[op_length] = 0;
                const char* version_start = inner + op_length;
                while (*version_start == ' ' || *version_start == '\t')
                {
                    version_start += 1;
                }
                format_text(required, sizeof(required), "%s", version_start);
            }
        }
    }
    if (name[0] != 0)
    {
        relation_list_add(out, owner, owner_version, name, op, required, is_alternative);
    }
    free(copy);
}

static void parse_relations(const char* owner, const char* owner_version, const char* relations, RelationList* out)
{
    if (relations != NULL)
    {
        size_t length = strlen(relations);
        size_t offset = 0;
        bool done = false;
        while (!done && offset <= length)
        {
            size_t group_end = offset;
            while (group_end < length && relations[group_end] != ',')
            {
                group_end += 1;
            }
            int alternatives = 1;
            for (size_t i = offset; i < group_end; i += 1)
            {
                if (relations[i] == '|')
                {
                    alternatives += 1;
                }
            }
            size_t alt_start = offset;
            for (size_t i = offset; i <= group_end; i += 1)
            {
                if (i == group_end || relations[i] == '|')
                {
                    char* alternative = format_alloc("%.*s", (int)(i - alt_start), relations + alt_start);
                    if (alternative != NULL)
                    {
                        parse_relation_alternative(owner, owner_version, alternative, alternatives > 1, out);
                    }
                    free(alternative);
                    alt_start = i + 1;
                }
            }
            if (group_end >= length)
            {
                done = true;
            }
            else
            {
                offset = group_end + 1;
            }
        }
    }
}

static void deb_list_add(DebList* list, DebInfo info)
{
    if (list->count == list->capacity)
    {
        size_t next = list->capacity == 0 ? 16 : list->capacity * 2;
        DebInfo* grown = realloc(list->items, next * sizeof(DebInfo));
        if (grown == NULL)
        {
            die("out of memory");
        }
        list->items = grown;
        list->capacity = next;
    }
    list->items[list->count++] = info;
}

static int compare_text(const void* left, const void* right)
{
    const char* const* a = left;
    const char* const* b = right;
    return strcmp(*a, *b);
}

static void sort_string_list(StringList* list)
{
    qsort(list->items, list->count, sizeof(char*), compare_text);
}

static char* dpkg_deb_show(const char* deb_path, const char* format)
{
    char format_argument[512];
    format_text(format_argument, sizeof(format_argument), "--showformat=%s", format);
    char* arguments[] = { "dpkg-deb", "--show", format_argument, (char*)deb_path, NULL };
    char* output = capture_command(arguments, 0, NULL);
    return output != NULL ? output : format_alloc("%s", "");
}

static DebList scan_debs(const char* directory)
{
    DebList list = { 0 };
    StringList names = { 0 };
    DIR* dir = opendir(directory);
    if (dir != NULL)
    {
        struct dirent* entry = NULL;
        while ((entry = readdir(dir)) != NULL)
        {
            size_t name_length = strlen(entry->d_name);
            if (name_length > 4 && strcmp(entry->d_name + name_length - 4, ".deb") == 0)
            {
                char path[PATH_MAX];
                format_text(path, sizeof(path), "%s/%s", directory, entry->d_name);
                struct stat info;
                if (lstat(path, &info) == 0 && S_ISREG(info.st_mode))
                {
                    list_append(&names, entry->d_name);
                }
            }
        }
        closedir(dir);
    }
    sort_string_list(&names);
    for (size_t i = 0; i < names.count; i += 1)
    {
        char path[PATH_MAX];
        format_text(path, sizeof(path), "%s/%s", directory, names.items[i]);
        char* text = dpkg_deb_show(path, "${Package}\\t${Version}\\t${Architecture}\\t${Pre-Depends}, ${Depends}\\n");
        char* fields[4] = { 0 };
        int field_count = 0;
        char* cursor = text;
        while (field_count < 4)
        {
            fields[field_count++] = cursor;
            char* tab = strchr(cursor, '\t');
            if (tab == NULL)
            {
                break;
            }
            *tab = 0;
            cursor = tab + 1;
        }
        if (field_count >= 3)
        {
            DebInfo info;
            info.package = strdup(fields[0]);
            info.version = strdup(fields[1]);
            info.architecture = field_count >= 3 ? strdup(fields[2]) : strdup("");
            info.relations = field_count >= 4 ? strdup(fields[3]) : strdup("");
            info.name = strdup(names.items[i]);
            info.filename = strdup(names.items[i]);
            deb_list_add(&list, info);
        }
        free(text);
    }
    list_clear(&names);
    return list;
}

static void free_deb_list(DebList* list)
{
    for (size_t i = 0; i < list->count; i += 1)
    {
        free(list->items[i].package);
        free(list->items[i].version);
        free(list->items[i].architecture);
        free(list->items[i].relations);
        free(list->items[i].name);
        free(list->items[i].filename);
    }
    free(list->items);
    list->items = NULL;
    list->count = 0;
    list->capacity = 0;
}

static void deb_relation_rows(const DebList* debs, RelationList* out)
{
    for (size_t i = 0; i < debs->count; i += 1)
    {
        parse_relations(debs->items[i].package, debs->items[i].version, debs->items[i].relations, out);
    }
}

static char* package_name_of(const char* package_arch)
{
    const char* colon = strchr(package_arch, ':');
    return colon != NULL ? format_alloc("%.*s", (int)(colon - package_arch), package_arch) : format_alloc("%s", package_arch);
}

static int dpkg_query_capture(const char* format, const StringList* names, char** output_out)
{
    char format_argument[512];
    format_text(format_argument, sizeof(format_argument), "--showformat=%s", format);
    char* arguments[64] = { 0 };
    size_t count = 0;
    arguments[count++] = "dpkg-query";
    arguments[count++] = "--show";
    arguments[count++] = format_argument;
    for (size_t i = 0; names != NULL && i < names->count && count + 1 < sizeof(arguments) / sizeof(arguments[0]); i += 1)
    {
        arguments[count++] = names->items[i];
    }
    arguments[count] = NULL;
    int status = 1;
    char* output = capture_command(arguments, 1, &status);
    if (output_out != NULL)
    {
        *output_out = output;
    }
    else
    {
        free(output);
    }
    return status;
}

static void installed_records(const StringList* names, StringList* out)
{
    char* output = NULL;
    (void)dpkg_query_capture("${db:Status-Status}\\t${Package}\\t${Architecture}\\t${Version}\\n", names, &output);
    char* native = NULL;
    char* arch_args[] = { "dpkg", "--print-architecture", NULL };
    native = capture_command(arch_args, 0, NULL);
    size_t length = output != NULL ? strlen(output) : 0;
    size_t offset = 0;
    while (output != NULL && offset < length)
    {
        size_t end = offset;
        while (end < length && output[end] != '\n')
        {
            end += 1;
        }
        char* line = format_alloc("%.*s", (int)(end - offset), output + offset);
        char* fields[4] = { 0 };
        int field_count = 0;
        char* cursor = line != NULL ? line : (char*)"";
        while (field_count < 4)
        {
            fields[field_count++] = cursor;
            char* tab = strchr(cursor, '\t');
            if (tab == NULL)
            {
                break;
            }
            *tab = 0;
            cursor = tab + 1;
        }
        if (line != NULL && field_count == 4 && strcmp(fields[0], "installed") == 0)
        {
            bool matches_native = native != NULL && strcmp(fields[2], native) == 0;
            bool matches_all = strcmp(fields[2], "all") == 0;
            if ((matches_native || matches_all) && fields[1][0] != 0)
            {
                char record[512];
                format_text(record, sizeof(record), "%s:%s %s", fields[1], fields[2], fields[3]);
                list_append(out, record);
            }
        }
        free(line);
        offset = end < length ? end + 1 : end;
    }
    free(native);
    free(output);
}

static bool installed_single(const char* name, char* package_arch, size_t package_capacity, char* version, size_t version_capacity)
{
    StringList query = { 0 };
    StringList results = { 0 };
    list_append(&query, name);
    installed_records(&query, &results);
    bool found = false;
    if (results.count > 0)
    {
        char* space = strchr(results.items[0], ' ');
        if (space != NULL)
        {
            format_text(package_arch, package_capacity, "%.*s", (int)(space - results.items[0]), results.items[0]);
            format_text(version, version_capacity, "%s", space + 1);
            found = true;
        }
    }
    list_clear(&query);
    list_clear(&results);
    return found;
}

static char* installed_version_suffix(const char* name)
{
    char package_arch[256];
    char version[256];
    char* result = format_alloc("%s", "");
    if (installed_single(name, package_arch, sizeof(package_arch), version, sizeof(version)))
    {
        free(result);
        result = format_alloc("%s", version);
    }
    return result;
}

static bool version_accepts(const char* version, const char* op, const char* required)
{
    bool result = true;
    if (strcmp(op, "-") != 0 && op[0] != 0)
    {
        const char* effective = op;
        if (strcmp(op, "<") == 0)
        {
            effective = "<=";
        }
        else if (strcmp(op, ">") == 0)
        {
            effective = ">=";
        }
        char* arguments[] = { "dpkg", "--compare-versions", (char*)version, (char*)effective, (char*)required, NULL };
        result = run_argv_io(arguments, NULL, NULL, "/dev/null", false, "/dev/null") == 0;
    }
    return result;
}

static int compare_versions(const char* left, const char* op, const char* right)
{
    char* arguments[] = { "dpkg", "--compare-versions", (char*)left, (char*)op, (char*)right, NULL };
    return run_argv_io(arguments, NULL, NULL, "/dev/null", false, "/dev/null") == 0 ? 0 : 1;
}

static StringMap deb_bundled_map(const DebList* debs)
{
    StringMap map = { 0 };
    for (size_t i = 0; i < debs->count; i += 1)
    {
        map_set(&map, debs->items[i].package, debs->items[i].version);
    }
    return map;
}

static void free_map(StringMap* map)
{
    for (size_t i = 0; i < map->count; i += 1)
    {
        free(map->entries[i].key);
        free(map->entries[i].value);
    }
    free(map->entries);
    map->entries = NULL;
    map->count = 0;
    map->capacity = 0;
}




static void sort_unique_text_strings(StringList* list)
{
    sort_string_list(list);
    size_t write_index = 0;
    for (size_t i = 0; i < list->count; i += 1)
    {
        if (write_index == 0 || strcmp(list->items[i], list->items[write_index - 1]) != 0)
        {
            if (write_index != i)
            {
                list->items[write_index] = list->items[i];
            }
            write_index += 1;
        }
        else
        {
            free(list->items[i]);
        }
    }
    list->count = write_index;
}

static int split_tabs(char* line, char* fields[], int maximum)
{
    int count = 0;
    char* at = line;
    while (count < maximum)
    {
        fields[count] = at;
        count += 1;
        char* tab = strchr(at, '\t');
        if (tab == NULL)
        {
            break;
        }
        *tab = 0;
        at = tab + 1;
    }
    return count;
}

static void status_relation_rows(const StringList* names, RelationList* rows)
{
    char* output = NULL;
    (void)dpkg_query_capture("${db:Status-Status}\\t${Package}\\t${Architecture}\\t${Version}\\t${Pre-Depends}, ${Depends}\\n",
                             names, &output);
    char* native = NULL;
    char* arch_args[] = { "dpkg", "--print-architecture", NULL };
    native = capture_command(arch_args, 0, NULL);
    char native_suffix[128];
    format_text(native_suffix, sizeof(native_suffix), ":%s", native != NULL ? native : "");
    size_t length = output != NULL ? strlen(output) : 0;
    size_t offset = 0;
    while (output != NULL && offset < length)
    {
        size_t end = offset;
        while (end < length && output[end] != '\n')
        {
            end += 1;
        }
        char* line = format_alloc("%.*s", (int)(end - offset), output + offset);
        if (line != NULL)
        {
            char* fields[5] = { 0 };
            int field_count = split_tabs(line, fields, 5);
            if (field_count == 5 && strcmp(fields[0], "installed") == 0)
            {
                if (strcmp(fields[2], native != NULL ? native : "") == 0 || strcmp(fields[2], "all") == 0)
                {
                    parse_relations(fields[1], fields[3], fields[4], rows);
                }
            }
            free(line);
        }
        offset = end < length ? end + 1 : end;
    }
    free(native);
    free(output);
}

static StringList pinned_outside(const char* directory)
{
    DebList debs = scan_debs(directory);
    StringMap bundled = deb_bundled_map(&debs);
    StringList results = { 0 };
    for (size_t i = 0; i < debs.count; i += 1)
    {
        RelationList rows = { 0 };
        parse_relations(debs.items[i].package, debs.items[i].version, debs.items[i].relations, &rows);
        for (size_t r = 0; r < rows.count; r += 1)
        {
            if (strcmp(rows.items[r].op, "=") == 0 && rows.items[r].name[0] != 0 && !map_has(&bundled, rows.items[r].name))
            {
                char* version = installed_version_suffix(rows.items[r].name);
                if (version[0] != 0 && strcmp(version, rows.items[r].required) == 0)
                {
                    char* line = format_alloc("%s=%s", rows.items[r].name, rows.items[r].required);
                    if (line != NULL)
                    {
                        list_append(&results, line);
                    }
                    free(line);
                }
                free(version);
            }
        }
        relation_list_clear(&rows);
    }
    RelationList installed_rows = { 0 };
    status_relation_rows(NULL, &installed_rows);
    for (size_t r = 0; r < installed_rows.count; r += 1)
    {
        const RelationRow* row = &installed_rows.items[r];
        if (strcmp(row->op, "=") == 0 && !map_has(&bundled, row->owner))
        {
            const char* bundled_version = map_get(&bundled, row->name);
            if (bundled_version != NULL && strcmp(bundled_version, row->required) == 0)
            {
                char* line = format_alloc("%s=%s", row->owner, row->owner_version);
                if (line != NULL)
                {
                    list_append(&results, line);
                }
                free(line);
            }
        }
    }
    relation_list_clear(&installed_rows);
    free_map(&bundled);
    free_deb_list(&debs);
    sort_unique_text_strings(&results);
    return results;
}

static int compare_full_version(const char* left, const char* op, const char* right)
{
    return compare_versions(left, op, right);
}

static void record_lowest(StringMap* lowest, const char* name, const char* version)
{
    const char* existing = map_get(lowest, name);
    if (existing == NULL || compare_full_version(version, "lt", existing) == 0)
    {
        map_set(lowest, name, version);
    }
}

static void parse_madison(const char* output, StringMap* available, StringMap* lowest)
{
    size_t length = output != NULL ? strlen(output) : 0;
    size_t offset = 0;
    while (output != NULL && offset < length)
    {
        size_t end = offset;
        while (end < length && output[end] != '\n')
        {
            end += 1;
        }
        char* line = format_alloc("%.*s", (int)(end - offset), output + offset);
        if (line != NULL)
        {
            char* fields[4] = { 0 };
            int field_count = 0;
            char* at = line;
            while (field_count < 4)
            {
                fields[field_count] = at;
                field_count += 1;
                char* bar = strchr(at, '|');
                if (bar == NULL)
                {
                    break;
                }
                *bar = 0;
                at = bar + 1;
            }
            if (field_count >= 3)
            {
                char* name = fields[0];
                char* version = fields[1];
                while (*name == ' ' || *name == '\t')
                {
                    name += 1;
                }
                size_t name_length = strlen(name);
                while (name_length > 0 && (name[name_length - 1] == ' ' || name[name_length - 1] == '\t'))
                {
                    name[--name_length] = 0;
                }
                while (*version == ' ' || *version == '\t')
                {
                    version += 1;
                }
                size_t version_length = strlen(version);
                while (version_length > 0 && (version[version_length - 1] == ' ' || version[version_length - 1] == '\t'))
                {
                    version[--version_length] = 0;
                }
                char* third = fields[2];
                size_t third_length = strlen(third);
                while (third_length > 0 && (third[third_length - 1] == ' ' || third[third_length - 1] == '\t'))
                {
                    third[--third_length] = 0;
                }
                bool sources = third_length >= 7 && strcmp(third + third_length - 7, "Sources") == 0;
                if (!sources && name[0] != 0 && version[0] != 0)
                {
                    char key[512];
                    format_text(key, sizeof(key), "%s=%s", name, version);
                    map_set(available, key, "1");
                    record_lowest(lowest, name, version);
                }
            }
            free(line);
        }
        offset = end < length ? end + 1 : end;
    }
}

static StringList floors_outside(const char* directory)
{
    DebList debs = scan_debs(directory);
    StringMap bundled = deb_bundled_map(&debs);
    RelationList all_relations = { 0 };
    deb_relation_rows(&debs, &all_relations);
    StringList names = { 0 };
    StringMap seen = { 0 };
    for (size_t r = 0; r < all_relations.count; r += 1)
    {
        const RelationRow* row = &all_relations.items[r];
        bool floor_relation = !row->alternative &&
                              (strcmp(row->op, ">=") == 0 || strcmp(row->op, ">>") == 0);
        if (floor_relation && row->name[0] != 0 && !map_has(&bundled, row->name) && !map_has(&seen, row->name))
        {
            map_set(&seen, row->name, "1");
            list_append(&names, row->name);
        }
    }
    StringList results = { 0 };
    if (names.count != 0)
    {
        StringList records = { 0 };
        installed_records(&names, &records);
        StringMap installed = { 0 };
        for (size_t i = 0; i < records.count; i += 1)
        {
            char* space = strchr(records.items[i], ' ');
            if (space != NULL)
            {
                char package_arch[256];
                format_text(package_arch, sizeof(package_arch), "%.*s", (int)(space - records.items[i]), records.items[i]);
                char* name = package_name_of(package_arch);
                map_set(&installed, name, space + 1);
                free(name);
            }
        }
        list_clear(&records);
        StringList madison_arguments = { 0 };
        list_append(&madison_arguments, "apt-cache");
        list_append(&madison_arguments, "madison");
        for (size_t i = 0; i < names.count; i += 1)
        {
            list_append(&madison_arguments, names.items[i]);
        }
        size_t arg_count = madison_arguments.count;
        char** arguments = calloc(arg_count + 1, sizeof(char*));
        if (arguments == NULL)
        {
            die("out of memory");
        }
        for (size_t i = 0; i < arg_count; i += 1)
        {
            arguments[i] = madison_arguments.items[i];
        }
        int madison_status = 1;
        char* madison_output = capture_command(arguments, 1, &madison_status);
        free(arguments);
        list_clear(&madison_arguments);
        StringMap available = { 0 };
        StringMap lowest = { 0 };
        parse_madison(madison_output, &available, &lowest);
        free(madison_output);
        for (size_t r = 0; r < all_relations.count; r += 1)
        {
            const RelationRow* row = &all_relations.items[r];
            bool floor_relation = !row->alternative &&
                                  (strcmp(row->op, ">=") == 0 || strcmp(row->op, ">>") == 0);
            if (floor_relation)
            {
                const char* version = map_get(&installed, row->name);
                const char* lowest_version = map_get(&lowest, row->name);
                if (version != NULL && lowest_version != NULL &&
                    version_accepts(version, row->op, row->required) &&
                    !version_accepts(lowest_version, row->op, row->required))
                {
                    char available_key[512];
                    format_text(available_key, sizeof(available_key), "%s=%s", row->name, version);
                    const char* state = map_has(&available, available_key) ? "floor" : "stale";
                    char* line = format_alloc("%s=%s %s %s", row->name, version, lowest_version, state);
                    if (line != NULL)
                    {
                        list_append(&results, line);
                    }
                    free(line);
                }
            }
        }
        free_map(&available);
        free_map(&lowest);
        free_map(&installed);
    }
    free_map(&seen);
    list_clear(&names);
    relation_list_clear(&all_relations);
    free_map(&bundled);
    free_deb_list(&debs);
    sort_unique_text_strings(&results);
    return results;
}

static int split_whitespace(char* line, char* fields[], int maximum)
{
    int count = 0;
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

static void manifest_deb_info(const char* directory, StringList* names, StringMap* versions, StringMap* keys, StringMap* files)
{
    char manifest[PATH_MAX];
    format_text(manifest, sizeof(manifest), "%s/MANIFEST", directory);
    size_t length = 0;
    char* data = read_file_data(manifest, &length);
    size_t offset = 0;
    while (data != NULL && offset < length)
    {
        size_t end = offset;
        while (end < length && data[end] != '\n')
        {
            end += 1;
        }
        if (end > offset)
        {
            char* line = format_alloc("%.*s", (int)(end - offset), data + offset);
            if (line != NULL)
            {
                char* fields[8] = { 0 };
                int count = split_whitespace(line, fields, 8);
                if (count >= 5 && strcmp(fields[0], "bundle") == 0)
                {
                    char* name = package_name_of(fields[1]);
                    list_append(names, name);
                    map_set(versions, name, fields[2]);
                    map_set(keys, name, fields[1]);
                    map_set(files, name, fields[4]);
                    free(name);
                }
            }
            free(line);
        }
        offset = end < length ? end + 1 : end;
    }
    free(data);
}

static void select_bundle_debs(const char* directory)
{
    list_clear(&selected_debs);
    free_map(&left_versions);
    StringList names = { 0 };
    StringMap versions = { 0 };
    StringMap keys = { 0 };
    StringMap files = { 0 };
    StringMap newer = { 0 };
    StringMap kept = { 0 };
    manifest_deb_info(directory, &names, &versions, &keys, &files);
    if (versions.count != 0)
    {
        StringList query = { 0 };
        for (size_t i = 0; i < versions.count; i += 1)
        {
            list_append(&query, versions.entries[i].key);
        }
        StringList records = { 0 };
        installed_records(&query, &records);
        for (size_t i = 0; i < records.count; i += 1)
        {
            char* space = strchr(records.items[i], ' ');
            if (space != NULL)
            {
                char package_arch[256];
                format_text(package_arch, sizeof(package_arch), "%.*s", (int)(space - records.items[i]), records.items[i]);
                char* name = package_name_of(package_arch);
                const char* bundle_version = map_get(&versions, name);
                if (bundle_version != NULL && compare_full_version(space + 1, "gt", bundle_version) == 0)
                {
                    map_set(&newer, name, space + 1);
                }
                free(name);
            }
        }
        list_clear(&records);
        list_clear(&query);
    }
    if (newer.count != 0)
    {
        DebList debs = scan_debs(directory);
        RelationList all_relations = { 0 };
        deb_relation_rows(&debs, &all_relations);
        StringList newer_names = { 0 };
        for (size_t i = 0; i < newer.count; i += 1)
        {
            list_append(&newer_names, newer.entries[i].key);
        }
        RelationList needed = { 0 };
        status_relation_rows(&newer_names, &needed);
        bool changed = true;
        while (changed)
        {
            changed = false;
            for (size_t i = 0; i < newer.count; i += 1)
            {
                const char* name = newer.entries[i].key;
                const char* newer_version = newer.entries[i].value;
                if (!map_has(&kept, name))
                {
                    bool keep = true;
                    for (size_t r = 0; keep && r < all_relations.count; r += 1)
                    {
                        const RelationRow* row = &all_relations.items[r];
                        if (strcmp(row->name, name) == 0 && strcmp(row->owner, name) != 0 && row->owner[0] != 0 &&
                            !map_has(&kept, row->owner) &&
                            !version_accepts(newer_version, row->op, row->required))
                        {
                            keep = false;
                        }
                    }
                    for (size_t r = 0; keep && r < needed.count; r += 1)
                    {
                        const RelationRow* row = &needed.items[r];
                        if (strcmp(row->owner, name) == 0 && strcmp(row->name, name) != 0 &&
                            map_has(&versions, row->name) && !map_has(&kept, row->name) &&
                            !version_accepts(map_get(&versions, row->name), row->op, row->required))
                        {
                            keep = false;
                        }
                    }
                    if (keep)
                    {
                        map_set(&kept, name, "1");
                        changed = true;
                    }
                }
            }
        }
        relation_list_clear(&needed);
        list_clear(&newer_names);
        relation_list_clear(&all_relations);
        free_deb_list(&debs);
    }
    for (size_t i = 0; i < names.count; i += 1)
    {
        const char* name = names.items[i];
        if (map_has(&kept, name))
        {
            const char* key = map_get(&keys, name);
            const char* version = map_get(&newer, name);
            if (key != NULL && version != NULL)
            {
                map_set(&left_versions, key, version);
            }
        }
        else
        {
            char path[PATH_MAX];
            format_text(path, sizeof(path), "%s/%s", directory, map_get(&files, name));
            list_append(&selected_debs, path);
        }
    }
    free_map(&kept);
    free_map(&newer);
    free_map(&files);
    free_map(&keys);
    free_map(&versions);
    list_clear(&names);
}

static bool valid_package_arch(const char* text)
{
    const char* colon = strchr(text, ':');
    bool valid = colon != NULL && colon != text && colon[1] != 0;
    for (const char* at = text; valid && at < colon; at += 1)
    {
        char c = *at;
        if (at == text)
        {
            valid = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
        }
        else
        {
            valid = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '+' || c == '-';
        }
    }
    for (const char* at = colon != NULL ? colon + 1 : text; valid && *at != 0; at += 1)
    {
        valid = (*at >= 'a' && *at <= 'z') || (*at >= '0' && *at <= '9');
    }
    return valid;
}

static bool valid_hex64(const char* text)
{
    bool valid = strlen(text) == 64;
    for (size_t i = 0; valid && i < 64; i += 1)
    {
        valid = (text[i] >= '0' && text[i] <= '9') || (text[i] >= 'a' && text[i] <= 'f');
    }
    return valid;
}

static bool valid_deb_filename(const char* text)
{
    size_t length = strlen(text);
    bool valid = length > 4 && strcmp(text + length - 4, ".deb") == 0;
    char first = text[0];
    valid = valid && ((first >= 'A' && first <= 'Z') || (first >= 'a' && first <= 'z') || (first >= '0' && first <= '9'));
    for (size_t i = 1; valid && i < length; i += 1)
    {
        char c = text[i];
        valid = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '+' ||
                c == '~' || c == '%' || c == '_' || c == ':' || c == '-';
    }
    return valid;
}

static bool sha256_file_hex(const char* path, char hex[65])
{
    FILE* file = fopen(path, "rb");
    bool ok = file != NULL;
    PerfSha256 hash = perf_sha256_start();
    if (ok)
    {
        unsigned char* buffer = malloc(1 << 20);
        ok = buffer != NULL;
        while (ok)
        {
            size_t got = fread(buffer, 1, 1 << 20, file);
            if (got > 0)
            {
                ok = perf_sha256_add(&hash, (PerfBytes){ .data = buffer, .size = got });
            }
            if (got == 0)
            {
                if (ferror(file))
                {
                    ok = false;
                }
                break;
            }
        }
        free(buffer);
        fclose(file);
    }
    if (ok)
    {
        perf_sha256_finish(&hash, hex);
    }
    return ok;
}

static void walk_entries(const char* root, const char* relative, StringList* entries)
{
    char path[PATH_MAX];
    if (relative[0] == 0)
    {
        format_text(path, sizeof(path), "%s", root);
    }
    else
    {
        format_text(path, sizeof(path), "%s/%s", root, relative);
    }
    DIR* directory = opendir(path);
    if (directory != NULL)
    {
    struct dirent* entry = NULL;
    while ((entry = readdir(directory)) != NULL)
    {
        if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0)
        {
            continue;
        }
        char child[PATH_MAX];
        if (relative[0] == 0)
        {
            format_text(child, sizeof(child), "%s", entry->d_name);
        }
        else
        {
            format_text(child, sizeof(child), "%s/%s", relative, entry->d_name);
        }
        list_append(entries, child);
        char full[PATH_MAX];
        format_text(full, sizeof(full), "%s/%s", path, entry->d_name);
        struct stat info;
        if (lstat(full, &info) == 0 && S_ISDIR(info.st_mode))
        {
            walk_entries(root, child, entries);
        }
    }
    closedir(directory);
    }
}

static bool check_apt(const char* directory, const char* mode, char* reason, size_t capacity)
{
    bool valid = directory_not_link(directory);
    if (!valid)
    {
        format_text(reason, capacity, "there is no apt bundle at %s", directory);
    }
    char manifest[PATH_MAX];
    format_text(manifest, sizeof(manifest), "%s/MANIFEST", directory);
    if (valid && !regular_not_link(manifest))
    {
        format_text(reason, capacity, "its MANIFEST is missing");
        valid = false;
    }
    size_t manifest_length = 0;
    char* manifest_data = valid ? read_file_data(manifest, &manifest_length) : NULL;
    if (valid && manifest_data == NULL)
    {
        format_text(reason, capacity, "its MANIFEST is missing");
        valid = false;
    }
    if (valid)
    {
        size_t first_end = 0;
        while (first_end < manifest_length && manifest_data[first_end] != '\n')
        {
            first_end += 1;
        }
        char expected_first[128];
        format_text(expected_first, sizeof(expected_first), "format %s", BUSTER_OFFLINE_FORMAT);
        if (first_end != strlen(expected_first) || memcmp(manifest_data, expected_first, first_end) != 0)
        {
            format_text(reason, capacity, "its MANIFEST is not %s's", BUSTER_OFFLINE_FORMAT);
            valid = false;
        }
    }
    if (valid)
    {
        char* expected_packages = join_packages(" ");
        char* actual_requests = format_alloc("%s", "");
        size_t offset = 0;
        bool first = true;
        while (offset < manifest_length)
        {
            size_t end = offset;
            while (end < manifest_length && manifest_data[end] != '\n')
            {
                end += 1;
            }
            if (end - offset >= 8 && memcmp(manifest_data + offset, "request ", 8) == 0)
            {
                char* next = format_alloc("%s%s%.*s", actual_requests, first ? "" : "\n", (int)(end - offset - 8),
                                          manifest_data + offset + 8);
                free(actual_requests);
                actual_requests = next;
                first = false;
            }
            offset = end < manifest_length ? end + 1 : end;
        }
        if (actual_requests == NULL || strcmp(actual_requests, expected_packages) != 0)
        {
            format_text(reason, capacity, "its package list is not setup-hosted.c's (%s)", expected_packages);
            valid = false;
        }
        free(actual_requests);
        free(expected_packages);
    }
    if (valid)
    {
        char* runner = runner_image();
        char* recorded = format_alloc("%s", "");
        size_t offset = 0;
        bool first = true;
        while (offset < manifest_length)
        {
            size_t end = offset;
            while (end < manifest_length && manifest_data[end] != '\n')
            {
                end += 1;
            }
            if (end - offset >= 7 && memcmp(manifest_data + offset, "runner ", 7) == 0)
            {
                char* next = format_alloc("%s%s%.*s", recorded, first ? "" : "\n", (int)(end - offset - 7),
                                          manifest_data + offset + 7);
                free(recorded);
                recorded = next;
                first = false;
            }
            offset = end < manifest_length ? end + 1 : end;
        }
        if (strcmp(mode, "prepare") == 0)
        {
            if (recorded == NULL || strcmp(recorded, runner) != 0)
            {
                format_text(reason, capacity, "it was resolved on runner image %s, not on this one (%s)",
                            recorded != NULL && recorded[0] != 0 ? recorded : "", runner);
                valid = false;
            }
        }
        else
        {
            const char* recorded_first = recorded != NULL ? strchr(recorded, ' ') : NULL;
            const char* recorded_rest = recorded_first != NULL ? strchr(recorded_first + 1, ' ') : NULL;
            const char* runner_first = strchr(runner, ' ');
            const char* runner_rest = runner_first != NULL ? strchr(runner_first + 1, ' ') : NULL;
            if (recorded == NULL || recorded[0] == 0 || recorded_rest == NULL || runner_rest == NULL ||
                strcmp(recorded_rest + 1, runner_rest + 1) != 0)
            {
                format_text(reason, capacity,
                            "it was resolved on %s, not for this runner's release and architecture (%s)",
                            recorded != NULL && recorded[0] != 0 ? recorded : "", runner);
                valid = false;
            }
        }
        free(recorded);
        free(runner);
    }
    StringMap files = { 0 };
    StringMap records = { 0 };
    StringMap names = { 0 };
    if (valid)
    {
        size_t offset = 0;
        while (valid && offset < manifest_length)
        {
            size_t end = offset;
            while (end < manifest_length && manifest_data[end] != '\n')
            {
                end += 1;
            }
            if (end > offset)
            {
                char* line = format_alloc("%.*s", (int)(end - offset), manifest_data + offset);
                if (line == NULL)
                {
                    die("out of memory");
                }
                char* fields[8] = { 0 };
                int count = split_whitespace(line, fields, 8);
                const char* kind = count >= 1 ? fields[0] : "";
                if (strcmp(kind, "format") == 0 || strcmp(kind, "runner") == 0 || strcmp(kind, "request") == 0)
                {
                    free(line);
                    offset = end < manifest_length ? end + 1 : end;
                    continue;
                }
                const char* package = count >= 2 ? fields[1] : "";
                const char* version = count >= 3 ? fields[2] : "";
                const char* digest = count >= 4 ? fields[3] : "";
                const char* file = count >= 5 ? fields[4] : "";
                if (strcmp(kind, "bundle") == 0)
                {
                    bool record_ok = count == 5 && valid_package_arch(package) && version[0] != 0 &&
                                     valid_hex64(digest) && valid_deb_filename(file);
                    if (!record_ok)
                    {
                        format_text(reason, capacity, "its MANIFEST has an invalid record for %s",
                                    package[0] != 0 ? package : "?");
                        valid = false;
                    }
                    else
                    {
                        char file_path[PATH_MAX];
                        format_text(file_path, sizeof(file_path), "%s/%s", directory, file);
                        if (!regular_not_link(file_path))
                        {
                            format_text(reason, capacity, "%s is missing", file);
                            valid = false;
                        }
                        else
                        {
                            char actual[65];
                            if (!sha256_file_hex(file_path, actual) || strcmp(actual, digest) != 0)
                            {
                                format_text(reason, capacity, "%s does not match its SHA-256 %s", file, digest);
                                valid = false;
                            }
                            else if (map_has(&files, file))
                            {
                                format_text(reason, capacity, "its MANIFEST lists %s twice", file);
                                valid = false;
                            }
                            else
                            {
                                map_set(&files, file, "1");
                            }
                        }
                    }
                }
                else if (strcmp(kind, "image") == 0)
                {
                    if (!(valid_package_arch(package) && version[0] != 0 && digest[0] == 0))
                    {
                        format_text(reason, capacity, "its MANIFEST has an invalid record for %s",
                                    package[0] != 0 ? package : "?");
                        valid = false;
                    }
                }
                else
                {
                    format_text(reason, capacity, "its MANIFEST has an unknown record (%s)", kind);
                    valid = false;
                }
                if (valid)
                {
                    if (map_has(&records, package))
                    {
                        format_text(reason, capacity, "its MANIFEST records %s twice", package);
                        valid = false;
                    }
                    else
                    {
                        map_set(&records, package, "1");
                        char* name = package_name_of(package);
                        map_set(&names, name, "1");
                        free(name);
                    }
                }
                free(line);
            }
            offset = end < manifest_length ? end + 1 : end;
        }
    }
    if (valid)
    {
        for (size_t i = 0; i < package_count(); i += 1)
        {
            if (!map_has(&names, relation_packages[i]))
            {
                format_text(reason, capacity, "its MANIFEST records no version of %s", relation_packages[i]);
                valid = false;
                break;
            }
        }
    }
    if (valid)
    {
        StringList entries = { 0 };
        walk_entries(directory, "", &entries);
        for (size_t i = 0; valid && i < entries.count; i += 1)
        {
            if (strcmp(entries.items[i], "MANIFEST") != 0 && !map_has(&files, entries.items[i]))
            {
                format_text(reason, capacity, "it holds %s, which its MANIFEST doesn't list", entries.items[i]);
                valid = false;
            }
        }
        list_clear(&entries);
    }
    if (valid && strcmp(mode, "prepare") == 0)
    {
        StringList pinned = pinned_outside(directory);
        if (pinned.count != 0)
        {
            char* list_text = format_alloc("%s", "");
            for (size_t i = 0; i < pinned.count; i += 1)
            {
                char* next = format_alloc("%s%s ", list_text, pinned.items[i]);
                free(list_text);
                list_text = next;
            }
            format_text(reason, capacity, "it pins this image's %swithout carrying them",
                        list_text != NULL ? list_text : "");
            free(list_text);
            valid = false;
        }
        list_clear(&pinned);
    }
    free_map(&names);
    free_map(&records);
    free_map(&files);
    free(manifest_data);
    return valid;
}

static void add_mirror_hosts(const char* path, StringList* hosts)
{
    size_t length = 0;
    char* data = read_file_data(path, &length);
    size_t offset = 0;
    while (data != NULL && offset < length)
    {
        size_t end = offset;
        while (end < length && data[end] != '\n')
        {
            end += 1;
        }
        size_t first = offset;
        while (first < end && (data[first] == ' ' || data[first] == '\t'))
        {
            first += 1;
        }
        if (first < end && data[first] != '#')
        {
            for (size_t i = offset; i < end; i += 1)
            {
                if (data[i] == 'h' && i + 4 < end && memcmp(data + i, "http", 4) == 0)
                {
                    size_t scheme = i + 4;
                    if (scheme < end && data[scheme] == 's')
                    {
                        scheme += 1;
                    }
                    if (scheme + 2 < end && data[scheme] == ':' && data[scheme + 1] == '/' && data[scheme + 2] == '/')
                    {
                        size_t host_start = scheme + 3;
                        size_t host_end = host_start;
                        while (host_end < end && data[host_end] != '/' && data[host_end] != ' ' && data[host_end] != '\t' &&
                               data[host_end] != '\r')
                        {
                            host_end += 1;
                        }
                        if (host_end > host_start)
                        {
                            char* host = format_alloc("%.*s", (int)(host_end - host_start), data + host_start);
                            if (host != NULL)
                            {
                                list_append(hosts, host);
                                free(host);
                            }
                            i = host_end - 1;
                        }
                    }
                }
            }
        }
        offset = end < length ? end + 1 : end;
    }
    free(data);
}

static StringList apt_hosts(void)
{
    StringList hosts = { 0 };
    list_append(&hosts, "archive.ubuntu.com");
    list_append(&hosts, "security.ubuntu.com");
    list_append(&hosts, "azure.archive.ubuntu.com");
    list_append(&hosts, "snapshot.ubuntu.com");
    add_mirror_hosts("/etc/apt/apt-mirrors.txt", &hosts);
    add_mirror_hosts("/etc/apt/sources.list", &hosts);
    DIR* directory = opendir("/etc/apt/sources.list.d");
    if (directory != NULL)
    {
        StringList names = { 0 };
        struct dirent* entry = NULL;
        while ((entry = readdir(directory)) != NULL)
        {
            if (strcmp(entry->d_name, ".") != 0 && strcmp(entry->d_name, "..") != 0)
            {
                list_append(&names, entry->d_name);
            }
        }
        closedir(directory);
        sort_string_list(&names);
        for (size_t i = 0; i < names.count; i += 1)
        {
            char path[PATH_MAX];
            format_text(path, sizeof(path), "/etc/apt/sources.list.d/%s", names.items[i]);
            add_mirror_hosts(path, &hosts);
        }
        list_clear(&names);
    }
    sort_unique_text_strings(&hosts);
    return hosts;
}

static char* resolve_over_https(const char* host)
{
    char* result = format_alloc("%s", "");
    static const char* const templates[] = {
        "https://cloudflare-dns.com/dns-query?name=%s&type=A",
        "https://dns.google/resolve?name=%s&type=A"
    };
    for (size_t i = 0; i < 2 && result != NULL && result[0] == 0; i += 1)
    {
        char url[512];
        format_text(url, sizeof(url), templates[i], host);
        char* curl_args[] = {
            "curl", "--fail", "--silent", "--show-error", "--max-time", "10", "--retry", "2",
            "-H", "accept: application/dns-json", url, NULL
        };
        int status = 1;
        char* output = capture_command(curl_args, 0, &status);
        if (status == 0 && output != NULL)
        {
            const char* marker = "\"data\":";
            const char* found = strstr(output, marker);
            if (found != NULL)
            {
                const char* at = found + strlen(marker);
                while (*at == ' ' || *at == '\t')
                {
                    at += 1;
                }
                if (*at == '"')
                {
                    at += 1;
                    const char* quote = strchr(at, '"');
                    if (quote != NULL)
                    {
                        const char* scan = at;
                        while (scan < quote && !(*scan >= '0' && *scan <= '9'))
                        {
                            scan += 1;
                        }
                        const char* start = scan;
                        bool valid = scan < quote;
                        int octets = 0;
                        while (valid && octets < 4 && scan < quote)
                        {
                            if (!(*scan >= '0' && *scan <= '9'))
                            {
                                valid = false;
                                break;
                            }
                            while (scan < quote && *scan >= '0' && *scan <= '9')
                            {
                                scan += 1;
                            }
                            octets += 1;
                            if (octets < 4)
                            {
                                if (scan >= quote || *scan != '.')
                                {
                                    valid = false;
                                }
                                else
                                {
                                    scan += 1;
                                }
                            }
                        }
                        if (valid && octets == 4 && (scan == quote || *scan == '"'))
                        {
                            free(result);
                            result = format_alloc("%.*s", (int)(scan - start), start);
                        }
                    }
                }
            }
        }
        free(output);
    }
    return result != NULL ? result : format_alloc("%s", "");
}

static bool append_with_sudo_tee(const char* path, const char* line)
{
    int descriptors[2];
    bool ok = pipe(descriptors) == 0;
    pid_t child = ok ? fork() : -1;
    if (child == 0)
    {
        close(descriptors[1]);
        bool child_ok = dup2(descriptors[0], STDIN_FILENO) >= 0;
        close(descriptors[0]);
        if (child_ok)
        {
            int output = open("/dev/null", O_WRONLY);
            if (output >= 0)
            {
                dup2(output, STDOUT_FILENO);
                close(output);
            }
        }
        char* arguments[] = { "sudo", "tee", "-a", (char*)path, NULL };
        if (child_ok)
        {
            execvp(arguments[0], arguments);
        }
        _exit(127);
    }
    if (child > 0)
    {
        close(descriptors[0]);
        size_t length = strlen(line);
        size_t offset = 0;
        while (offset < length)
        {
            ssize_t written = write(descriptors[1], line + offset, length - offset);
            if (written > 0)
            {
                offset += (size_t)written;
            }
            else if (written < 0 && errno == EINTR)
            {
                continue;
            }
            else
            {
                break;
            }
        }
        close(descriptors[1]);
        ok = wait_for(child) == 0;
    }
    else
    {
        ok = false;
    }
    return ok;
}

static void pin_unresolved_apt_hosts(void)
{
    StringList hosts = apt_hosts();
    const char* configured = getenv("BUSTER_HOSTED_HOSTS_FILE");
    format_text(hosts_file_path, sizeof(hosts_file_path), "%s",
                configured != NULL && configured[0] != 0 ? configured : "/etc/hosts");
    for (size_t i = 0; i < hosts.count; i += 1)
    {
        char* getent_arguments[] = { "timeout", "10", "getent", "hosts", hosts.items[i], NULL };
        if (run_argv_io(getent_arguments, NULL, NULL, "/dev/null", false, NULL) != 0)
        {
            char* address = resolve_over_https(hosts.items[i]);
            if (address[0] != 0)
            {
                char line[512];
                format_text(line, sizeof(line), "%s %s\n", address, hosts.items[i]);
                if (!append_with_sudo_tee(hosts_file_path, line))
                {
                    die("can't pin %s in %s", hosts.items[i], hosts_file_path);
                }
                log_line("%s does not resolve here; pinned it to %s through DNS over HTTPS", hosts.items[i], address);
            }
            else
            {
                log_line("%s does not resolve here, nor over HTTPS", hosts.items[i]);
            }
            free(address);
        }
    }
    list_clear(&hosts);
}

static int run_apt_get(const char* cwd, const StringList* arguments)
{
    StringList command = { 0 };
    list_append(&command, "sudo");
    list_append(&command, "timeout");
    list_append(&command, "480");
    list_append(&command, "apt-get");
    list_append(&command, "-o");
    list_append(&command, "Acquire::Retries=3");
    for (size_t i = 0; i < arguments->count; i += 1)
    {
        list_append(&command, arguments->items[i]);
    }
    char** argv = calloc(command.count + 1, sizeof(char*));
    if (argv == NULL)
    {
        die("out of memory");
    }
    for (size_t i = 0; i < command.count; i += 1)
    {
        argv[i] = command.items[i];
    }
    int status = run_argv_io(argv, cwd, NULL, NULL, false, NULL);
    free(argv);
    list_clear(&command);
    return status;
}

static void apt_network(const char* cwd, const StringList* arguments)
{
    if (arguments->count == 0)
    {
        die("apt-get command missing");
    }
    int attempt = 1;
    int status = 0;
    pin_unresolved_apt_hosts();
    status = run_apt_get(cwd, arguments);
    while (status != 0 && attempt < 3)
    {
        log_line("apt-get %s failed with status %d (attempt %d of 3); retrying in %lld s",
                 arguments->items[0], status, attempt, (long long)attempt * retry_seconds);
        char sleep_text[32];
        format_text(sleep_text, sizeof(sleep_text), "%lld", (long long)attempt * retry_seconds);
        char* sleep_arguments[] = { "sleep", sleep_text, NULL };
        (void)run_argv_io(sleep_arguments, NULL, NULL, NULL, false, NULL);
        attempt += 1;
        status = 0;
        pin_unresolved_apt_hosts();
        if (strcmp(arguments->items[0], "update") != 0)
        {
            StringList update = { 0 };
            list_append(&update, "update");
            (void)run_apt_get(cwd, &update);
            list_clear(&update);
        }
        status = run_apt_get(cwd, arguments);
    }
    if (status != 0)
    {
        die("apt-get %s failed %d times, the last with status %d", arguments->items[0], attempt, status);
    }
}

static int offline_apt(const char* directory, const char* archives, bool simulate)
{
    select_bundle_debs(directory);
    int status = 0;
    if (selected_debs.count == 0)
    {
        log_line("the runner image already has every package at the recorded version, or at a newer one the bundle accepts");
    }
    else
    {
        char lists_template[] = "/tmp/hosted-offline-lists.XXXXXX";
        char* lists = mkdtemp(lists_template);
        char partial[PATH_MAX];
        if (lists == NULL)
        {
            die("can't make temporary lists directory");
        }
        format_text(partial, sizeof(partial), "%s/partial", lists);
        if (!make_directories(partial))
        {
            die("can't make temporary lists partial directory");
        }
        char quiet_template[] = "/tmp/hosted-offline-quiet.XXXXXX";
        int quiet_fd = mkstemp(quiet_template);
        if (quiet_fd < 0)
        {
            die("can't make temporary apt configuration");
        }
        close(quiet_fd);
        if (!write_text(quiet_template, "#clear DPkg::Post-Invoke;\n", false))
        {
            die("can't write temporary apt configuration");
        }
        StringList arguments = { 0 };
        list_append(&arguments, "sudo");
        list_append(&arguments, "apt-get");
        list_append(&arguments, "-c");
        list_append(&arguments, quiet_template);
        if (simulate)
        {
            list_append(&arguments, "--simulate");
        }
        list_append(&arguments, "install");
        list_append(&arguments, "--yes");
        list_append(&arguments, "--no-install-recommends");
        list_append(&arguments, "--no-download");
        list_append(&arguments, "--allow-downgrades");
        list_append(&arguments, "--no-remove");
        list_append(&arguments, "-o");
        char lists_option[PATH_MAX + 32];
        format_text(lists_option, sizeof(lists_option), "Dir::State::Lists=%s", lists);
        list_append(&arguments, lists_option);
        list_append(&arguments, "-o");
        list_append(&arguments, "Dir::Cache::pkgcache=");
        list_append(&arguments, "-o");
        list_append(&arguments, "Dir::Cache::srcpkgcache=");
        list_append(&arguments, "-o");
        char archives_option[PATH_MAX + 32];
        format_text(archives_option, sizeof(archives_option), "Dir::Cache::archives=%s", archives);
        list_append(&arguments, archives_option);
        for (size_t i = 0; i < selected_debs.count; i += 1)
        {
            list_append(&arguments, selected_debs.items[i]);
        }
        char** argv = calloc(arguments.count + 1, sizeof(char*));
        if (argv == NULL)
        {
            die("out of memory");
        }
        for (size_t i = 0; i < arguments.count; i += 1)
        {
            argv[i] = arguments.items[i];
        }
        status = run_argv_io(argv, NULL, NULL, NULL, false, NULL);
        free(argv);
        list_clear(&arguments);
        char* cleanup_arguments[] = { "sudo", "rm", "-rf", "--", lists, NULL };
        (void)run_argv_io(cleanup_arguments, NULL, NULL, NULL, false, NULL);
        unlink(quiet_template);
    }
    return status;
}

static void move_deb_files(const char* from_directory, const char* to_directory)
{
    DebList debs = scan_debs(from_directory);
    for (size_t i = 0; i < debs.count; i += 1)
    {
        char source[PATH_MAX];
        char destination[PATH_MAX];
        format_text(source, sizeof(source), "%s/%s", from_directory, debs.items[i].filename);
        format_text(destination, sizeof(destination), "%s/%s", to_directory, debs.items[i].filename);
        char* mv_arguments[] = { "mv", "-f", "--", source, destination, NULL };
        if (run_argv_io(mv_arguments, NULL, NULL, NULL, false, NULL) != 0)
        {
            die("can't move %s to %s", source, destination);
        }
    }
    free_deb_list(&debs);
}

static void write_manifest(const char* directory)
{
    StringMap bundled = { 0 };
    char* text = format_alloc("format %s\n", BUSTER_OFFLINE_FORMAT);
    char* runner = runner_image();
    text = format_alloc("%srunner %s\n", text, runner);
    free(runner);
    char* request = join_packages(" ");
    char* with_request = format_alloc("%srequest %s\n", text, request);
    free(request);
    free(text);
    text = with_request;
    DebList debs = scan_debs(directory);
    for (size_t i = 0; i < debs.count; i += 1)
    {
        char path[PATH_MAX];
        format_text(path, sizeof(path), "%s/%s", directory, debs.items[i].filename);
        char digest[65];
        if (!sha256_file_hex(path, digest))
        {
            die("can't hash %s", path);
        }
        char* next = format_alloc("%sbundle %s:%s %s %s %s\n", text, debs.items[i].package,
                                  debs.items[i].architecture, debs.items[i].version, digest, debs.items[i].filename);
        free(text);
        text = next;
        map_set(&bundled, debs.items[i].package, "1");
    }
    free_deb_list(&debs);
    for (size_t i = 0; i < package_count(); i += 1)
    {
        if (!map_has(&bundled, relation_packages[i]))
        {
            char package_arch[256];
            char version[256];
            if (!installed_single(relation_packages[i], package_arch, sizeof(package_arch), version, sizeof(version)))
            {
                die("apt-get resolved %s to nothing, and this runner image doesn't have it", relation_packages[i]);
            }
            char* next = format_alloc("%simage %s %s\n", text, package_arch, version);
            free(text);
            text = next;
        }
    }
    char manifest[PATH_MAX];
    format_text(manifest, sizeof(manifest), "%s/MANIFEST", directory);
    if (text == NULL || !write_text(manifest, text, false))
    {
        die("can't write %s", manifest);
    }
    free(text);
    free_map(&bundled);
}



static void carry_pinned(const char* directory, const char* scratch)
{
    if (!make_directories(scratch))
    {
        die("can't make %s", scratch);
    }
    StringMap requested = { 0 };
    StringMap stale = { 0 };
    long long round = 0;
    for (;;)
    {
        round += 1;
        StringList wanted = { 0 };
        StringList pinned = pinned_outside(directory);
        StringList floors = floors_outside(directory);
        for (size_t i = 0; i < pinned.count; i += 1)
        {
            const char* entry = pinned.items[i];
            if (entry[0] != 0)
            {
                if (map_has(&requested, entry))
                {
                    die("the closure still pins this image's %s after it was downloaded", entry);
                }
                char round_text[32];
                format_text(round_text, sizeof(round_text), "%lld", round);
                map_set(&requested, entry, round_text);
                list_append(&wanted, entry);
                log_line("carrying %s: the closure pins this image's version of it exactly", entry);
            }
        }
        for (size_t i = 0; i < floors.count; i += 1)
        {
            char* line = format_alloc("%s", floors.items[i]);
            char* fields[4] = { 0 };
            int count = line != NULL ? split_whitespace(line, fields, 4) : 0;
            const char* entry = count >= 1 ? fields[0] : "";
            const char* lowest = count >= 2 ? fields[1] : "";
            const char* state = count >= 3 ? fields[2] : "";
            if (strcmp(state, "stale") == 0)
            {
                if (!map_has(&stale, entry))
                {
                    map_set(&stale, entry, "1");
                    warn_line("the closure needs at least this image's %s, above the release's %s, and the archive no longer has it: an older image of a rollout may not install the bundle",
                              entry, lowest);
                }
            }
            else if (entry[0] != 0)
            {
                char round_text[32];
                format_text(round_text, sizeof(round_text), "%lld", round);
                const char* previous = map_get(&requested, entry);
                if (previous == NULL)
                {
                    map_set(&requested, entry, round_text);
                    list_append(&wanted, entry);
                    log_line("carrying %s: the closure needs at least this image's version of it, above the release's %s",
                             entry, lowest);
                }
                else if (strcmp(previous, round_text) != 0)
                {
                    die("the closure still needs this image's %s after it was downloaded", entry);
                }
            }
            free(line);
        }
        list_clear(&pinned);
        list_clear(&floors);
        if (wanted.count == 0)
        {
            list_clear(&wanted);
            break;
        }
        StringList arguments = { 0 };
        list_append(&arguments, "download");
        for (size_t i = 0; i < wanted.count; i += 1)
        {
            list_append(&arguments, wanted.items[i]);
        }
        apt_network(scratch, &arguments);
        list_clear(&arguments);
        list_clear(&wanted);
        char owner[64];
        format_text(owner, sizeof(owner), "%ld:%ld", (long)getuid(), (long)getgid());
        char* chown_arguments[] = { "sudo", "chown", "-R", owner, (char*)scratch, NULL };
        if (run_argv_io(chown_arguments, NULL, NULL, NULL, false, NULL) != 0)
        {
            die("can't change ownership of %s", scratch);
        }
        move_deb_files(scratch, directory);
    }
    free_map(&stale);
    free_map(&requested);
}

static long long du_bytes(const char* path)
{
    char* arguments[] = { "du", "-sb", "--", (char*)path, NULL };
    int status = 1;
    char* output = capture_command(arguments, 0, &status);
    long long bytes = output != NULL ? strtoll(output, NULL, 10) : 0;
    free(output);
    return bytes;
}

static size_t count_bundle_lines(const char* manifest)
{
    size_t length = 0;
    char* data = read_file_data(manifest, &length);
    size_t count = 0;
    size_t offset = 0;
    while (data != NULL && offset < length)
    {
        size_t end = offset;
        while (end < length && data[end] != '\n')
        {
            end += 1;
        }
        if (end - offset >= 7 && memcmp(data + offset, "bundle ", 7) == 0)
        {
            count += 1;
        }
        offset = end < length ? end + 1 : end;
    }
    free(data);
    return count;
}

static char* manifest_runner(const char* manifest)
{
    size_t length = 0;
    char* data = read_file_data(manifest, &length);
    char* result = format_alloc("%s", "");
    size_t offset = 0;
    while (data != NULL && offset < length)
    {
        size_t end = offset;
        while (end < length && data[end] != '\n')
        {
            end += 1;
        }
        if (end - offset >= 7 && memcmp(data + offset, "runner ", 7) == 0)
        {
            free(result);
            result = format_alloc("%.*s", (int)(end - offset - 7), data + offset + 7);
        }
        offset = end < length ? end + 1 : end;
    }
    free(data);
    return result;
}

static bool has_fetch_source(const char* directory)
{
    char path[PATH_MAX];
    format_text(path, sizeof(path), "%s/fetch-pinned.c", directory);
    return regular_not_link(path);
}

static void resolve_script_directory(void)
{
    if (script_directory[0] == 0)
    {
        bool found = false;
        const char* configured = getenv("BUSTER_SOURCE_ROOT");
        if (configured != NULL && configured[0] != 0)
        {
            char candidate[PATH_MAX];
            format_text(candidate, sizeof(candidate), "%s/src/buster/tools/ci", configured);
            if (has_fetch_source(candidate))
            {
                format_text(script_directory, sizeof(script_directory), "%s", candidate);
                found = true;
            }
        }
        char executable[PATH_MAX];
        if (!found)
        {
            ssize_t length = readlink("/proc/self/exe", executable, sizeof(executable) - 1);
            if (length > 0)
            {
                executable[length] = 0;
                char* slash = strrchr(executable, '/');
                if (slash != NULL)
                {
                    *slash = 0;
                    if (has_fetch_source(executable))
                    {
                        format_text(script_directory, sizeof(script_directory), "%s", executable);
                        found = true;
                    }
                }
            }
        }
        char current[PATH_MAX];
        if (!found && getcwd(current, sizeof(current)) != NULL)
        {
            char candidate[PATH_MAX];
            format_text(candidate, sizeof(candidate), "%s/src/buster/tools/ci", current);
            if (has_fetch_source(candidate))
            {
                format_text(script_directory, sizeof(script_directory), "%s", candidate);
                found = true;
            }
        }
        if (!found)
        {
            die("can't find src/buster/tools/ci/fetch-pinned.c");
        }
    }
}

// The files beside this one that ci-key hashes. A push to main that changes one starts prepare-hosted-tools.yml, which
// seeds the cache's new entry: src/tests/tools/ci/hosted-offline.c compares its list of paths with `key-files`.
static const char* const ci_key_files[] = {
    "fetch-pinned.c", "cached-download.c", "gcc_torture_pin.h", "suite_hash.h"
};

// This repository's files that decide the names `keys` prints: this one, with the packages and the formats, and
// ci-key's.
static void key_files_command(void)
{
    puts("src/buster/tools/ci/hosted-offline.c");
    for (size_t i = 0; i < sizeof(ci_key_files) / sizeof(ci_key_files[0]); i += 1)
    {
        printf("src/buster/tools/ci/%s\n", ci_key_files[i]);
    }
}

static void compute_ci_key(char hex[17])
{
    resolve_script_directory();
    PerfSha256 hash = perf_sha256_start();
    bool ok = true;
    for (size_t i = 0; ok && i < sizeof(ci_key_files) / sizeof(ci_key_files[0]); i += 1)
    {
        char path[PATH_MAX];
        format_text(path, sizeof(path), "%s/%s", script_directory, ci_key_files[i]);
        size_t length = 0;
        char* data = read_file_data(path, &length);
        ok = data != NULL;
        if (ok)
        {
            ok = perf_sha256_add(&hash, (PerfBytes){ .data = (const unsigned char*)data, .size = length });
        }
        free(data);
    }
    if (!ok)
    {
        die("can't read the wavefront corpora's fetcher");
    }
    char full[65];
    perf_sha256_finish(&hash, full);
    memcpy(hex, full, 16);
    hex[16] = 0;
}

static char* last_file_line(const char* path)
{
    size_t length = 0;
    char* data = read_file_data(path, &length);
    while (data != NULL && length > 0 && (data[length - 1] == '\n' || data[length - 1] == '\r'))
    {
        data[--length] = 0;
    }
    size_t start = length;
    while (data != NULL && start > 0 && data[start - 1] != '\n')
    {
        start -= 1;
    }
    char* line = format_alloc("%.*s", (int)(length - start), data != NULL ? data + start : "");
    free(data);
    return line != NULL ? line : format_alloc("%s", "");
}

static void print_indented_file(const char* path)
{
    size_t length = 0;
    char* data = read_file_data(path, &length);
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
            fputs("    ", stderr);
            fwrite(data + offset, 1, end - offset, stderr);
            fputc('\n', stderr);
            offset = end < length ? end + 1 : end;
        }
        free(data);
    }
}

// Builds the wavefront corpora's fetcher, src/buster/tools/ci/fetch-pinned.c, into `tool`.
static void build_fetcher(const char* tool)
{
    resolve_script_directory();
    char source[PATH_MAX];
    format_text(source, sizeof(source), "%s/fetch-pinned.c", script_directory);
    char* arguments[] = {
        "clang", "-std=c17", "-O2", "-Wall", "-Wextra", "-Werror", "-fno-strict-aliasing", source, "-o", (char*)tool, NULL
    };
    if (run_argv_io(arguments, NULL, NULL, NULL, false, NULL) != 0)
    {
        die("can't build %s", source);
    }
}

static int run_fetch_wavefront(const char* tool, const char* cache, const char* offline, const char* destination, const char* log_path)
{
    int descriptor = open(log_path, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    int result = 1;
    if (descriptor < 0)
    {
        die("can't write %s", log_path);
    }
    pid_t child = fork();
    if (child == 0)
    {
        bool ok = dup2(descriptor, STDOUT_FILENO) >= 0 && dup2(descriptor, STDERR_FILENO) >= 0;
        if (descriptor != STDOUT_FILENO && descriptor != STDERR_FILENO)
        {
            close(descriptor);
        }
        if (ok)
        {
            ok = setenv("BUSTER_CI_CACHE", cache, 1) == 0 && setenv("BUSTER_CI_OFFLINE", offline, 1) == 0;
        }
        if (ok)
        {
            char* arguments[] = { (char*)tool, "wavefront", (char*)destination, NULL };
            execvp(arguments[0], arguments);
        }
        _exit(127);
    }
    close(descriptor);
    if (child > 0)
    {
        result = wait_for(child);
    }
    return result;
}

static void remove_lock_files(const char* directory, int depth)
{
    DIR* dir = opendir(directory);
    if (dir != NULL)
    {
        struct dirent* entry = readdir(dir);
        while (entry != NULL)
        {
            if (strcmp(entry->d_name, ".") != 0 && strcmp(entry->d_name, "..") != 0)
            {
                char path[PATH_MAX];
                format_text(path, sizeof(path), "%s/%s", directory, entry->d_name);
                struct stat info;
                if (lstat(path, &info) == 0)
                {
                    if (S_ISDIR(info.st_mode) && depth < 2)
                    {
                        remove_lock_files(path, depth + 1);
                    }
                    else if (S_ISREG(info.st_mode))
                    {
                        size_t length = strlen(entry->d_name);
                        if (length >= 5 && strcmp(entry->d_name + length - 5, ".lock") == 0)
                        {
                            (void)unlink(path);
                        }
                    }
                }
            }
            entry = readdir(dir);
        }
        closedir(dir);
    }
}

static void prepare_ci(const char* root)
{
    char cache[PATH_MAX];
    format_text(cache, sizeof(cache), "%s/ci", root);
    if (!make_directories(cache))
    {
        die("can't make %s", cache);
    }
    char template[] = "/tmp/hosted-offline-ci.XXXXXX";
    char* temporary = mkdtemp(template);
    if (temporary == NULL)
    {
        die("can't make temporary directory");
    }
    char tool[PATH_MAX];
    format_text(tool, sizeof(tool), "%s/fetch-pinned", temporary);
    build_fetcher(tool);
    char read_directory[PATH_MAX];
    char read_log[PATH_MAX];
    char fetch_directory[PATH_MAX];
    char fetch_log[PATH_MAX];
    format_text(read_directory, sizeof(read_directory), "%s/read", temporary);
    format_text(read_log, sizeof(read_log), "%s/read.log", temporary);
    format_text(fetch_directory, sizeof(fetch_directory), "%s/fetch", temporary);
    format_text(fetch_log, sizeof(fetch_log), "%s/fetch.log", temporary);
    if (run_fetch_wavefront(tool, cache, "1", read_directory, read_log) == 0)
    {
        log_line("input=wavefront-corpora source=cache");
        format_text(ci_source_value, sizeof(ci_source_value), "%s", "cache");
    }
    else
    {
        char* reason = last_file_line(read_log);
        log_line("input=wavefront-corpora source=network reason=%s", reason);
        free(reason);
        format_text(ci_source_value, sizeof(ci_source_value), "%s", "network");
        pin_unresolved_apt_hosts();
        int attempt = 1;
        bool acquired = false;
        while (!acquired)
        {
            (void)remove_tree(read_directory);
            (void)remove_tree(fetch_directory);
            int fetch_status = run_fetch_wavefront(tool, cache, "0", fetch_directory, fetch_log);
            int read_status = fetch_status == 0 ? run_fetch_wavefront(tool, cache, "1", read_directory, read_log) : 1;
            if (fetch_status == 0 && read_status == 0)
            {
                acquired = true;
            }
            else
            {
                print_indented_file(fetch_log);
                if (attempt >= 3)
                {
                    die("acquiring the wavefront corpora failed 3 times");
                }
                log_line("acquiring the wavefront corpora failed (attempt %d of 3); retrying in %lld s",
                         attempt, (long long)attempt * retry_seconds);
                char sleep_text[32];
                format_text(sleep_text, sizeof(sleep_text), "%lld", (long long)attempt * retry_seconds);
                char* sleep_arguments[] = { "sleep", sleep_text, NULL };
                (void)run_argv_io(sleep_arguments, NULL, NULL, NULL, false, NULL);
                attempt += 1;
                pin_unresolved_apt_hosts();
            }
        }
    }
    (void)remove_tree(temporary);
    remove_lock_files(cache, 1);
    free(ci_detail_value);
    ci_detail_value = format_alloc("%lld bytes", du_bytes(cache));
}

static void verify_bundle(const char* root);

static void run_apt_install_command(const char* root)
{
    char directory[PATH_MAX];
    format_text(directory, sizeof(directory), "%s/apt", root);
    verify_bundle(root);
    char manifest[PATH_MAX];
    format_text(manifest, sizeof(manifest), "%s/MANIFEST", directory);
    char* runner = runner_image();
    char* recorded = manifest_runner(manifest);
    bool same = strcmp(runner, recorded) == 0;
    if (!same)
    {
        warn_line("this runner's image (%s) is not the one the apt bundle was resolved on (%s), as during an image rollout: its .debs are installed all the same, and the image's own packages are compared below",
                  runner, recorded);
    }
    StringMap before = { 0 };
    StringList bundle_keys = { 0 };
    size_t manifest_length = 0;
    char* manifest_data = read_file_data(manifest, &manifest_length);
    size_t offset = 0;
    while (manifest_data != NULL && offset < manifest_length)
    {
        size_t end = offset;
        while (end < manifest_length && manifest_data[end] != '\n')
        {
            end += 1;
        }
        if (end > offset)
        {
            char* line = format_alloc("%.*s", (int)(end - offset), manifest_data + offset);
            if (line != NULL)
            {
                char* fields[8] = { 0 };
                int count = split_whitespace(line, fields, 8);
                if (count >= 3 && strcmp(fields[0], "bundle") == 0)
                {
                    list_append(&bundle_keys, fields[1]);
                }
            }
            free(line);
        }
        offset = end < manifest_length ? end + 1 : end;
    }
    free(manifest_data);
    if (bundle_keys.count != 0)
    {
        StringList records = { 0 };
        installed_records(&bundle_keys, &records);
        for (size_t i = 0; i < records.count; i += 1)
        {
            char* space = strchr(records.items[i], ' ');
            if (space != NULL)
            {
                char package_arch[256];
                format_text(package_arch, sizeof(package_arch), "%.*s", (int)(space - records.items[i]), records.items[i]);
                map_set(&before, package_arch, space + 1);
            }
        }
        list_clear(&records);
    }
    list_clear(&bundle_keys);
    if (offline_apt(directory, directory, false) != 0)
    {
        if (same)
        {
            die("the apt bundle's .debs do not install on the image they were resolved on without a download. Nothing is fetched in their place");
        }
        die("the apt bundle's .debs, resolved on runner image %s, do not install on this one (%s) without a download. Nothing is fetched in their place: rerun the failed jobs, which may draw the bundle's image",
            recorded, runner);
    }
    summary_line("### Packages installed offline\n");
    summary_line("\n");
    summary_line("The apt bundle was resolved on `%s`; this runner is `%s`.\n", recorded, runner);
    summary_line("\n");
    summary_line("| Package | Version | From |\n");
    summary_line("| --- | --- | --- |\n");
    long long differences = 0;
    manifest_length = 0;
    manifest_data = read_file_data(manifest, &manifest_length);
    offset = 0;
    while (manifest_data != NULL && offset < manifest_length)
    {
        size_t end = offset;
        while (end < manifest_length && manifest_data[end] != '\n')
        {
            end += 1;
        }
        if (end > offset)
        {
            char* line = format_alloc("%.*s", (int)(end - offset), manifest_data + offset);
            if (line != NULL)
            {
                char* fields[8] = { 0 };
                int count = split_whitespace(line, fields, 8);
                const char* kind = count >= 1 ? fields[0] : "";
                bool bundle = strcmp(kind, "bundle") == 0;
                bool image = strcmp(kind, "image") == 0;
                if ((bundle || image) && count >= 3)
                {
                    const char* package = fields[1];
                    const char* version = fields[2];
                    char actual_package[256] = { 0 };
                    char actual[256] = { 0 };
                    bool found = installed_single(package, actual_package, sizeof(actual_package), actual, sizeof(actual));
                    const char* origin = bundle ? "the bundle" : "the runner image";
                    char origin_buffer[512];
                    format_text(origin_buffer, sizeof(origin_buffer), "%s", origin);
                    const char* before_version = map_get(&before, package);
                    if (!found || strcmp(actual, version) != 0)
                    {
                        const char* left_version = map_get(&left_versions, package);
                        if (bundle && !same && found && left_version != NULL && strcmp(left_version, actual) == 0)
                        {
                            warn_line("%s is the runner image's %s, newer than the bundle's %s, which the bundle accepts: it stays",
                                      package, actual, version);
                            format_text(origin_buffer, sizeof(origin_buffer), "the runner image (newer than the bundle's %s)",
                                        version);
                        }
                        else if (bundle || same)
                        {
                            die("%s is installed at %s, not at the recorded %s", package,
                                found ? actual : "no version", version);
                        }
                        else
                        {
                            warn_line("%s is the runner image's %s, not the recorded %s", package,
                                      found ? actual : "(none)", version);
                            format_text(origin_buffer, sizeof(origin_buffer), "%s (recorded %s)", origin, version);
                        }
                        differences += 1;
                    }
                    else if (bundle && before_version != NULL && strcmp(before_version, version) != 0)
                    {
                        format_text(origin_buffer, sizeof(origin_buffer), "%s (the image had %s)", origin, before_version);
                    }
                    const char* actual_display = found ? actual : "(none)";
                    printf("hosted-offline: %s %s from %s\n", package, actual_display, origin_buffer);
                    summary_line("| `%s` | `%s` | %s |\n", package, actual_display, origin_buffer);
                }
            }
            free(line);
        }
        offset = end < manifest_length ? end + 1 : end;
    }
    free(manifest_data);
    summary_line("\n");
    if (differences != 0)
    {
        summary_line("%lld of the runner image's own packages differ from the recorded versions.\n", differences);
        summary_line("\n");
    }
    free_map(&before);
    free(recorded);
    free(runner);
}


static void prepare_bundle(const char* root)
{
    char directory[PATH_MAX];
    format_text(directory, sizeof(directory), "%s/apt", root);
    char reason[2048] = { 0 };
    if (check_apt(directory, "prepare", reason, sizeof(reason)))
    {
        log_line("input=apt source=cache");
        format_text(apt_source_value, sizeof(apt_source_value), "cache");
    }
    else
    {
        log_line("input=apt source=network reason=%s", reason);
        format_text(apt_source_value, sizeof(apt_source_value), "network");
        char root_without_slash[PATH_MAX];
        format_text(root_without_slash, sizeof(root_without_slash), "%s", root);
        size_t root_length = strlen(root_without_slash);
        while (root_length > 1 && root_without_slash[root_length - 1] == '/')
        {
            root_without_slash[--root_length] = 0;
        }
        char template[PATH_MAX];
        format_text(template, sizeof(template), "%s.apt.XXXXXX", root_without_slash);
        if (mkdtemp(template) == NULL)
        {
            die("can't make apt staging directory");
        }
        if (!make_directories(template))
        {
            die("can't make apt staging directory");
        }
        format_text(temporary_directory_path, sizeof(temporary_directory_path), "%s", template);
        char archives[PATH_MAX];
        char apt_directory[PATH_MAX];
        char simulation[PATH_MAX];
        char partial[PATH_MAX];
        format_text(archives, sizeof(archives), "%s/archives", template);
        format_text(apt_directory, sizeof(apt_directory), "%s/apt", template);
        format_text(simulation, sizeof(simulation), "%s/simulation", template);
        format_text(partial, sizeof(partial), "%s/partial", archives);
        if (!make_directories(partial) || !make_directories(apt_directory) || !make_directories(simulation))
        {
            die("can't make apt staging directories");
        }
        StringList update = { 0 };
        list_append(&update, "update");
        apt_network(NULL, &update);
        list_clear(&update);
        StringList install = { 0 };
        list_append(&install, "install");
        list_append(&install, "--download-only");
        list_append(&install, "--yes");
        list_append(&install, "--no-install-recommends");
        list_append(&install, "-o");
        char archives_option[PATH_MAX + 32];
        format_text(archives_option, sizeof(archives_option), "Dir::Cache::archives=%s", archives);
        list_append(&install, archives_option);
        for (size_t i = 0; i < package_count(); i += 1)
        {
            list_append(&install, package_names[i]);
        }
        apt_network(NULL, &install);
        list_clear(&install);
        char owner[64];
        format_text(owner, sizeof(owner), "%ld:%ld", (long)getuid(), (long)getgid());
        char* chown_arguments[] = { "sudo", "chown", "-R", owner, archives, NULL };
        if (run_argv_io(chown_arguments, NULL, NULL, NULL, false, NULL) != 0)
        {
            die("can't change ownership of %s", archives);
        }
        move_deb_files(archives, apt_directory);
        char carried[PATH_MAX];
        format_text(carried, sizeof(carried), "%s/carried", template);
        carry_pinned(apt_directory, carried);
        write_manifest(apt_directory);
        if (offline_apt(apt_directory, simulation, true) != 0)
        {
            die("the downloaded closure does not install from the bundle alone on the image it was resolved on");
        }
        char self_reason[2048] = { 0 };
        if (!check_apt(apt_directory, "prepare", self_reason, sizeof(self_reason)))
        {
            die("the prepared apt bundle fails its own check: %s", self_reason);
        }
        if (!remove_tree(directory))
        {
            die("can't remove old %s", directory);
        }
        if (rename(apt_directory, directory) != 0)
        {
            die("can't publish %s", directory);
        }
        if (!remove_tree(template))
        {
            die("can't remove %s", template);
        }
        temporary_directory_path[0] = 0;
    }
    char manifest[PATH_MAX];
    format_text(manifest, sizeof(manifest), "%s/MANIFEST", directory);
    size_t count = count_bundle_lines(manifest);
    long long bytes = du_bytes(directory);
    char* image = manifest_runner(manifest);
    free(apt_detail_value);
    apt_detail_value = format_alloc("%zu .debs, %lld bytes, runner image %s", count, bytes, image);
    free(image);
}

static void prepare_command(const char* root)
{
    long long start = (long long)time(NULL);
    if (!make_directories(root))
    {
        die("can't make %s", root);
    }
    prepare_bundle(root);
    if (wavefront_set)
    {
        prepare_ci(root);
    }
    log_line("prepared=%s seconds=%lld bytes=%lld", root, (long long)time(NULL) - start, du_bytes(root));
    summary_line("### Offline inputs (%s)\n", wavefront_set ? "wavefront" : "base");
    summary_line("\n");
    summary_line("Every hosted job installs these from this bundle, with no network (src/buster/tools/ci/hosted-offline.c).\n");
    summary_line("\n");
    summary_line("| Input | Source |\n");
    summary_line("| --- | --- |\n");
    summary_line("| apt (%s) | %s |\n", apt_detail_value != NULL ? apt_detail_value : "", apt_source_value);
    if (wavefront_set)
    {
        summary_line("| wavefront corpora (%s) | %s |\n", ci_detail_value != NULL ? ci_detail_value : "", ci_source_value);
    }
    summary_line("\n");
}

static void verify_bundle(const char* root)
{
    char directory[PATH_MAX];
    format_text(directory, sizeof(directory), "%s/apt", root);
    char reason[2048] = { 0 };
    if (!check_apt(directory, "consume", reason, sizeof(reason)))
    {
        die("the offline bundle at %s can't be used: %s. Nothing is fetched in its place: rerun the workflow, whose preparation job acquires the inputs",
            root, reason);
    }
    if (wavefront_set)
    {
        char ci_directory[PATH_MAX];
        format_text(ci_directory, sizeof(ci_directory), "%s/ci", root);
        if (!directory_not_link(ci_directory))
        {
            die("the wavefront bundle at %s has no ci directory", root);
        }
    }
    char manifest[PATH_MAX];
    format_text(manifest, sizeof(manifest), "%s/MANIFEST", directory);
    char* image = manifest_runner(manifest);
    log_line("verified %s: %zu .debs; prepared on runner image %s", root, count_bundle_lines(manifest), image);
    free(image);
}

static void apt_install_command(const char* root)
{
    run_apt_install_command(root);
}

static void keys_command(void)
{
    char* runner = runner_image();
    char image_os[64] = { 0 };
    char image_version[64] = { 0 };
    size_t runner_length = strlen(runner);
    size_t first_end = 0;
    while (first_end < runner_length && runner[first_end] != ' ')
    {
        first_end += 1;
    }
    size_t second_end = first_end + 1;
    while (second_end < runner_length && runner[second_end] != ' ')
    {
        second_end += 1;
    }
    format_text(image_os, sizeof(image_os), "%.*s", (int)first_end, runner);
    format_text(image_version, sizeof(image_version), "%.*s", (int)(second_end - first_end - 1), runner + first_end + 1);
    char* list = join_packages("\n");
    char* list_with_newline = format_alloc("%s\n", list);
    free(list);
    PerfSha256 hash = perf_sha256_start();
    (void)perf_sha256_add(&hash, (PerfBytes){ .data = (const unsigned char*)list_with_newline, .size = strlen(list_with_newline) });
    char hex[65];
    perf_sha256_finish(&hash, hex);
    hex[16] = 0;
    printf("apt-key=hosted-apt-v3-%s-%s-%s\n", image_os, image_version, hex);
    if (wavefront_set)
    {
        char ci_hash[17];
        compute_ci_key(ci_hash);
        printf("ci-key=hosted-wavefront-ci-v1-%s\n", ci_hash);
    }
    free(list_with_newline);
    free(runner);
}

int main(int argc, char** argv)
{
    const char* retry_setting = getenv("BUSTER_HOSTED_RETRY_SECONDS");
    if (retry_setting != NULL && retry_setting[0] != 0)
    {
        bool valid = true;
        for (size_t i = 0; retry_setting[i] != 0; i += 1)
        {
            valid = retry_setting[i] >= '0' && retry_setting[i] <= '9';
            if (!valid)
            {
                break;
            }
        }
        if (!valid)
        {
            fputs("hosted-offline: BUSTER_HOSTED_RETRY_SECONDS must be a number of seconds\n", stderr);
            exit(1);
        }
        retry_seconds = strtoll(retry_setting, NULL, 10);
    }
    else
    {
        retry_seconds = 20;
    }
    const char* set_setting = getenv("BUSTER_HOSTED_SET");
    if (set_setting != NULL && set_setting[0] != 0)
    {
        if (strcmp(set_setting, "base") == 0)
        {
            wavefront_set = false;
        }
        else if (strcmp(set_setting, "wavefront") == 0)
        {
            wavefront_set = true;
        }
        else
        {
            die("BUSTER_HOSTED_SET must be base or wavefront, not %s", set_setting);
        }
    }
    const char* hosts_setting = getenv("BUSTER_HOSTED_HOSTS_FILE");
    format_text(hosts_file_path, sizeof(hosts_file_path), "%s",
                hosts_setting != NULL && hosts_setting[0] != 0 ? hosts_setting : "/etc/hosts");
    atexit(cleanup_temporary);
    const char* command = argc >= 2 ? argv[1] : "";
    if (strcmp(command, "keys") == 0 && argc == 2)
    {
        char* runner = runner_image();
        free(runner);
        keys_command();
    }
    else if (strcmp(command, "key-files") == 0 && argc == 2)
    {
        key_files_command();
    }
    else if ((strcmp(command, "prepare") == 0 || strcmp(command, "verify") == 0 ||
              strcmp(command, "apt-install") == 0) && argc == 3 && argv[2][0] != 0 && strcmp(argv[2], "/") != 0)
    {
        char* runner = runner_image();
        free(runner);
        if (strcmp(command, "prepare") == 0)
        {
            prepare_command(argv[2]);
        }
        else if (strcmp(command, "verify") == 0)
        {
            verify_bundle(argv[2]);
        }
        else
        {
            apt_install_command(argv[2]);
        }
    }
    else
    {
        die("usage: hosted-offline keys | key-files | prepare ROOT | verify ROOT | apt-install ROOT");
    }
    return 0;
}
