// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Real hashing/publication with tiny fixture inputs; no remote requests or retry sleeps.
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <regex.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

static char work[PATH_MAX];

static void fail(const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    fputs("hosted-tools fixture: ", stderr);
    vfprintf(stderr, format, arguments);
    fputc('\n', stderr);
    va_end(arguments);
    exit(1);
}

static int run(const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    char* command = NULL;
    int size = vasprintf(&command, format, arguments);
    va_end(arguments);
    int result = 1;
    if (size >= 0 && command != NULL)
    {
        int raw = system(command);
        result = raw < 0 ? 1 : WIFEXITED(raw) ? WEXITSTATUS(raw) : 128 + WTERMSIG(raw);
    }
    free(command);
    return result;
}

static char* capture(const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    char* command = NULL;
    int size = vasprintf(&command, format, arguments);
    va_end(arguments);
    char* result = NULL;
    if (size >= 0 && command != NULL)
    {
        FILE* pipe = popen(command, "r");
        if (pipe != NULL)
        {
            size_t capacity = 4096;
            size_t length = 0;
            result = malloc(capacity + 1);
            bool ok = result != NULL;
            while (ok)
            {
                if (length == capacity)
                {
                    capacity *= 2;
                    char* grown = realloc(result, capacity + 1);
                    ok = grown != NULL;
                    if (ok)
                    {
                        result = grown;
                    }
                }
                if (ok)
                {
                    size_t got = fread(result + length, 1, capacity - length, pipe);
                    length += got;
                    if (got == 0)
                    {
                        break;
                    }
                }
            }
            if (ok && result != NULL)
            {
                while (length > 0 && (result[length - 1] == '\n' || result[length - 1] == '\r'))
                {
                    result[--length] = 0;
                }
                result[length] = 0;
            }
            else
            {
                free(result);
                result = NULL;
            }
            (void)pclose(pipe);
        }
    }
    free(command);
    return result;
}

static char* slurp(const char* path)
{
    FILE* file = fopen(path, "rb");
    char* data = NULL;
    if (file != NULL)
    {
        if (fseek(file, 0, SEEK_END) == 0)
        {
            long length = ftell(file);
            if (length >= 0 && fseek(file, 0, SEEK_SET) == 0)
            {
                data = malloc((size_t)length + 1);
                if (data != NULL)
                {
                    size_t got = fread(data, 1, (size_t)length, file);
                    data[got] = 0;
                }
            }
        }
        fclose(file);
    }
    return data;
}

static bool write_file(const char* path, const char* text)
{
    FILE* file = fopen(path, "wb");
    bool ok = file != NULL;
    if (file != NULL)
    {
        ok = fputs(text, file) >= 0 && fclose(file) == 0 && ok;
    }
    return ok;
}

static bool write_executable(const char* path, const char* text)
{
    return write_file(path, text) && chmod(path, 0755) == 0;
}

static bool truncate_file(const char* path)
{
    return write_file(path, "");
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

static bool path_exists(const char* path)
{
    struct stat info;
    return lstat(path, &info) == 0;
}

static bool directory_exists(const char* path)
{
    struct stat info;
    return stat(path, &info) == 0 && S_ISDIR(info.st_mode);
}

static bool file_contains(const char* path, const char* needle)
{
    char* data = slurp(path);
    bool found = data != NULL && strstr(data, needle) != NULL;
    free(data);
    return found;
}

static bool files_equal(const char* left, const char* right)
{
    char* a = slurp(left);
    char* b = slurp(right);
    bool same = a != NULL && b != NULL && strcmp(a, b) == 0;
    free(a);
    free(b);
    return same;
}

static bool regex_matches(const char* text, const char* pattern)
{
    regex_t expression;
    bool ok = regcomp(&expression, pattern, REG_EXTENDED | REG_NEWLINE) == 0;
    if (ok)
    {
        ok = regexec(&expression, text, 0, NULL, 0) == 0;
        regfree(&expression);
    }
    return ok;
}

static size_t count_lines_starting(const char* path, const char* prefix)
{
    char* data = slurp(path);
    size_t count = 0;
    if (data != NULL)
    {
        size_t length = strlen(prefix);
        char* at = data;
        while (*at != 0)
        {
            if (strncmp(at, prefix, length) == 0)
            {
                count += 1;
            }
            char* newline = strchr(at, '\n');
            if (newline == NULL)
            {
                break;
            }
            at = newline + 1;
        }
    }
    free(data);
    return count;
}

static size_t count_lines_containing(const char* path, const char* needle)
{
    char* data = slurp(path);
    size_t count = 0;
    if (data != NULL)
    {
        char* at = data;
        while (*at != 0)
        {
            char* newline = strchr(at, '\n');
            if (newline != NULL)
            {
                *newline = 0;
            }
            if (strstr(at, needle) != NULL)
            {
                count += 1;
            }
            if (newline == NULL)
            {
                break;
            }
            *newline = '\n';
            at = newline + 1;
        }
    }
    free(data);
    return count;
}

static char* sha256_file(const char* path)
{
    char* result = capture("sha256sum '%s' | cut -c 1-64", path);
    if (result == NULL)
    {
        fail("cannot hash %s", path);
    }
    return result;
}

static char* first_line(const char* path)
{
    char* data = slurp(path);
    if (data != NULL)
    {
        data[strcspn(data, "\n")] = 0;
    }
    return data;
}

static char* last_line(const char* path)
{
    char* data = slurp(path);
    char* result = NULL;
    if (data != NULL)
    {
        size_t length = strlen(data);
        while (length > 0 && data[length - 1] == '\n')
        {
            data[--length] = 0;
        }
        char* start = strrchr(data, '\n');
        start = start != NULL ? start + 1 : data;
        result = strdup(start);
    }
    free(data);
    return result;
}

static void append_line(const char* path, const char* line)
{
    char* data = slurp(path);
    size_t length = data != NULL ? strlen(data) : 0;
    char* combined = malloc(length + strlen(line) + 2);
    if (combined == NULL)
    {
        fail("out of memory");
    }
    if (data != NULL)
    {
        memcpy(combined, data, length);
    }
    strcpy(combined + length, line);
    strcat(combined, "\n");
    write_file(path, combined);
    free(combined);
    free(data);
}

static void rewrite_line_starting(const char* path, const char* prefix, const char* replacement)
{
    char* data = slurp(path);
    if (data == NULL)
    {
        fail("cannot read %s", path);
    }
    size_t prefix_length = strlen(prefix);
    char* output = malloc(strlen(data) + strlen(replacement) + 128);
    if (output == NULL)
    {
        fail("out of memory");
    }
    output[0] = 0;
    char* at = data;
    while (*at != 0)
    {
        char* newline = strchr(at, '\n');
        size_t length = newline != NULL ? (size_t)(newline - at) : strlen(at);
        if (strncmp(at, prefix, prefix_length) == 0)
        {
            strcat(output, replacement);
            strcat(output, "\n");
        }
        else
        {
            strncat(output, at, length);
            if (newline != NULL)
            {
                strcat(output, "\n");
            }
        }
        if (newline == NULL)
        {
            break;
        }
        at = newline + 1;
    }
    write_file(path, output);
    free(output);
    free(data);
}

static bool has_directory_entry_prefix(const char* directory, const char* prefix)
{
    DIR* stream = opendir(directory);
    bool found = false;
    if (stream != NULL)
    {
        struct dirent* entry = readdir(stream);
        size_t length = strlen(prefix);
        while (entry != NULL && !found)
        {
            found = strncmp(entry->d_name, prefix, length) == 0;
            entry = readdir(stream);
        }
        closedir(stream);
    }
    return found;
}

static void overwrite_first_byte(const char* path, char value)
{
    FILE* file = fopen(path, "r+b");
    if (file == NULL)
    {
        fail("cannot open %s", path);
    }
    fputc(value, file);
    fclose(file);
}

static void replace_mirror_digest(const char* path, const char* digest)
{
    char* line = NULL;
    if (asprintf(&line, "mirror ghcr.io/fixture/inputs sha256:%s", digest) < 0)
    {
        fail("out of memory");
    }
    rewrite_line_starting(path, "mirror ", line);
    free(line);
}

static void copy_file(const char* from, const char* to)
{
    if (run("cp -- '%s' '%s'", from, to) != 0)
    {
        fail("cannot copy %s to %s", from, to);
    }
}

static void remove_tree(const char* path)
{
    if (run("rm -rf -- '%s'", path) != 0)
    {
        fail("cannot remove %s", path);
    }
}

static const char fake_curl[] =
    "#!/usr/bin/env bash\n"
    "# Upstream files by name, plus a tiny in-memory OCI registry for ghcr.io.\n"
    "set -euo pipefail\n"
    "printf '%q ' \"$@\" >> \"$FIXTURE/curl-arguments\"\n"
    "printf '\\n' >> \"$FIXTURE/curl-arguments\"\n"
    "output=/dev/null url='' method=GET upload='' data='' headers=/dev/null write='' head=no\n"
    "while [ $# -gt 0 ]; do\n"
    "    case \"$1\" in\n"
    "        --output) output=$2; shift ;;\n"
    "        --write-out) write=$2; shift ;;\n"
    "        -X) method=$2; shift ;;\n"
    "        -T) upload=$2; shift ;;\n"
    "        --data-binary) data=${2#@}; shift ;;\n"
    "        -D) headers=$2; shift ;;\n"
    "        --head) head=yes ;;\n"
    "        https://*) url=$1 ;;\n"
    "        -*) case \"$1\" in -H|--config|--retry|--retry-max-time|--connect-timeout|--max-time|--speed-time|--speed-limit|--proto|--proto-redir) shift ;; esac ;;\n"
    "    esac\n"
    "    shift\n"
    "done\n"
    "printf '%s %s\\n' \"$method\" \"$url\" >> \"$FIXTURE/requests\"\n"
    "status()\n"
    "{\n"
    "    if [ \"$write\" = '%{http_code}' ]; then printf '%s' \"$1\"; fi\n"
    "    if [ \"$1\" = 000 ]; then exit 7; fi\n"
    "    if [ \"$1\" -ge 400 ]; then exit 22; fi\n"
    "    exit 0\n"
    "}\n"
    "case \"$url\" in\n"
    "    https://ghcr.io/*)\n"
    "        case \"${MIRROR:-up}\" in down) status 000 ;; denied) status 403 ;; esac\n"
    "        path=${url#https://ghcr.io}\n"
    "        registry=$FIXTURE/registry\n"
    "        mkdir -p \"$registry/blobs\" \"$registry/manifests\" \"$registry/uploads\" \"$registry/tags\"\n"
    "        case \"$path\" in\n"
    "            /token*) printf '{\"token\":\"fixture-token\"}' > \"$output\"; status 200 ;;\n"
    "            /v2/*/manifests/sha256:*)\n"
    "                digest=${path##*sha256:}\n"
    "                [ -f \"$registry/manifests/$digest\" ] || status 404\n"
    "                cp \"$registry/manifests/$digest\" \"$output\"; status 200 ;;\n"
    "            /v2/*/manifests/*)\n"
    "                [ \"$method\" = PUT ] || status 405\n"
    "                digest=$(sha256sum \"$data\" | cut -c 1-64)\n"
    "                cp \"$data\" \"$registry/manifests/$digest\"\n"
    "                printf '%s\\n' \"$digest\" > \"$registry/tags/${path##*/}\"; status 201 ;;\n"
    "            /v2/*/blobs/uploads/)\n"
    "                [ \"$method\" = POST ] || status 405\n"
    "                id=upload-$(ls \"$registry/uploads\" | wc -l)\n"
    "                : > \"$registry/uploads/$id\"\n"
    "                printf 'Location: /v2/fixture/inputs/blobs/uploads/%s\\r\\n' \"$id\" > \"$headers\"; status 202 ;;\n"
    "            /v2/*/blobs/uploads/*)\n"
    "                id=${path##*/}\n"
    "                id=${id%%\\?*}\n"
    "                [ -f \"$registry/uploads/$id\" ] || status 404\n"
    "                if [ \"$method\" = PATCH ]; then\n"
    "                    cat \"$upload\" >> \"$registry/uploads/$id\"\n"
    "                    printf 'Location: /v2/fixture/inputs/blobs/uploads/%s\\r\\n' \"$id\" > \"$headers\"; status 202\n"
    "                fi\n"
    "                digest=${url##*digest=sha256:}\n"
    "                [ \"$(sha256sum \"$registry/uploads/$id\" | cut -c 1-64)\" = \"$digest\" ] || status 400\n"
    "                mv \"$registry/uploads/$id\" \"$registry/blobs/$digest\"; status 201 ;;\n"
    "            /v2/*/blobs/sha256:*)\n"
    "                digest=${path##*sha256:}\n"
    "                [ -f \"$registry/blobs/$digest\" ] || status 404\n"
    "                [ \"$head\" = yes ] || cp \"$registry/blobs/$digest\" \"$output\"\n"
    "                status 200 ;;\n"
    "        esac\n"
    "        status 404 ;;\n"
    "esac\n"
    "[ \"${FAIL_DOWNLOAD:-}\" != yes ] || exit 35\n"
    "cp \"$FIXTURE/upstream/${url##*/}\" \"$output\"\n"
    ;

static void build_real_lock(const char* lock_path, const char* root_lock, const char* upstream)
{
    char* head = first_line(root_lock);
    if (head == NULL)
    {
        fail("cannot read root lock");
    }
    char* initial = NULL;
    if (asprintf(&initial, "%s\nmirror ghcr.io/fixture/inputs unpublished\n", head) < 0)
    {
        fail("out of memory");
    }
    write_file(lock_path, initial);
    free(initial);
    free(head);
    char* data = slurp(root_lock);
    if (data == NULL)
    {
        fail("cannot read root lock lines");
    }
    char* at = data;
    while (*at != 0)
    {
        char* newline = strchr(at, '\n');
        if (newline != NULL)
        {
            *newline = 0;
        }
        char name[256];
        char version[256];
        if (at[0] != 0 && at[0] != '#' && sscanf(at, "%255s %255s", name, version) == 2 && strcmp(name, "mirror") != 0)
        {
            char source[PATH_MAX];
            snprintf(source, sizeof(source), "%s/%s", upstream, name);
            char* digest = sha256_file(source);
            char* line = NULL;
            if (asprintf(&line, "%s %s %s https://fixture.invalid/%s", name, version, digest, name) < 0)
            {
                fail("out of memory");
            }
            append_line(lock_path, line);
            free(line);
            free(digest);
        }
        if (newline == NULL)
        {
            break;
        }
        at = newline + 1;
    }
    free(data);
}

static void rewrite_component_digest(const char* path, const char* component, const char* digest)
{
    char* data = slurp(path);
    if (data == NULL)
    {
        fail("cannot read %s", path);
    }
    size_t component_length = strlen(component);
    char* output = malloc(strlen(data) + 256);
    if (output == NULL)
    {
        fail("out of memory");
    }
    output[0] = 0;
    char* at = data;
    while (*at != 0)
    {
        char* newline = strchr(at, '\n');
        if (newline != NULL)
        {
            *newline = 0;
        }
        if (strncmp(at, component, component_length) == 0 && at[component_length] == ' ')
        {
            char version[256];
            if (sscanf(at, "%*s %255s", version) != 1)
            {
                fail("malformed lock line");
            }
            char* replacement = NULL;
            if (asprintf(&replacement, "%s %s %s https://fixture.invalid/%s", component, version, digest, component) < 0)
            {
                fail("out of memory");
            }
            strcat(output, replacement);
            strcat(output, "\n");
            free(replacement);
        }
        else
        {
            strcat(output, at);
            if (newline != NULL)
            {
                strcat(output, "\n");
            }
        }
        if (newline == NULL)
        {
            break;
        }
        at = newline + 1;
    }
    write_file(path, output);
    free(output);
    free(data);
}

static void compile(const char* source, const char* output)
{
    if (run("clang -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing '%s' -o '%s'", source, output) != 0)
    {
        fail("cannot compile %s", source);
    }
}

static void build_tool_lock(const char* lock_path, const char* root_lock, char* const* names, const char* upstream,
                            bool include_mirror)
{
    char* head = first_line(root_lock);
    if (head == NULL)
    {
        fail("cannot read root lock");
    }
    char* text = NULL;
    if (asprintf(&text, "%s\nmirror ghcr.io/fixture/inputs unpublished\n", head) < 0)
    {
        fail("out of memory");
    }
    write_file(lock_path, text);
    free(text);
    free(head);
    for (size_t i = 0; names[i] != NULL; i += 1)
    {
        char source[PATH_MAX];
        snprintf(source, sizeof(source), "%s/%s", upstream, names[i]);
        char text_data[64];
        snprintf(text_data, sizeof(text_data), "fixture:%s\n", names[i]);
        write_file(source, text_data);
        char* digest = sha256_file(source);
        char* line = NULL;
        if (asprintf(&line, "%s 1.2.3 %s https://fixture.invalid/%s", names[i], digest, names[i]) < 0)
        {
            fail("out of memory");
        }
        append_line(lock_path, line);
        free(line);
        free(digest);
    }
    (void)include_mirror;
}

int main(void)
{
    char template[] = "/tmp/hosted-tools.XXXXXX";
    if (mkdtemp(template) == NULL)
    {
        fail("cannot create temporary directory");
    }
    snprintf(work, sizeof(work), "%s", template);
    if (run("mkdir -p '%s/tools' '%s/bin' '%s/upstream'", work, work, work) != 0)
    {
        fail("cannot create directories");
    }
    char release_tool[PATH_MAX];
    char lock_path[PATH_MAX];
    char root_lock[PATH_MAX];
    char curl_path[PATH_MAX];
    snprintf(release_tool, sizeof(release_tool), "%s/tools/hosted-release", work);
    snprintf(lock_path, sizeof(lock_path), "%s/tools/hosted-tools.lock", work);
    snprintf(curl_path, sizeof(curl_path), "%s/bin/curl", work);
    if (getcwd(root_lock, sizeof(root_lock)) == NULL)
    {
        fail("cannot get current directory");
    }
    size_t root_length = strlen(root_lock);
    snprintf(root_lock + root_length, sizeof(root_lock) - root_length, "/src/buster/tools/ci/hosted-tools.lock");
    compile("src/buster/tools/ci/hosted-release.c", release_tool);
    const char* first_names[] = { "llvm", "llvm-license", "cmake", "ninja", "mold", "wild", NULL };
    char upstream[PATH_MAX];
    snprintf(upstream, sizeof(upstream), "%s/upstream", work);
    build_tool_lock(lock_path, root_lock, (char* const*)first_names, upstream, true);
    if (!write_executable(curl_path, fake_curl))
    {
        fail("cannot write fake curl");
    }
    const char* old_path = getenv("PATH");
    char* path = NULL;
    if (asprintf(&path, "%s/bin:%s", work, old_path != NULL ? old_path : "/usr/bin:/bin") < 0)
    {
        fail("out of memory");
    }
    setenv("FIXTURE", work, 1);
    setenv("PATH", path, 1);
    free(path);
    char cache[PATH_MAX];
    char requests[PATH_MAX];
    char curl_args[PATH_MAX];
    snprintf(cache, sizeof(cache), "%s/cache", work);
    snprintf(requests, sizeof(requests), "%s/requests", work);
    snprintf(curl_args, sizeof(curl_args), "%s/curl-arguments", work);
    if (run("'%s' prepare '%s'", release_tool, cache) != 0)
    {
        fail("cold prepare failed");
    }
    if (count_lines_starting(requests, "") != 6)
    {
        fail("cold acquisition is not once per component");
    }
    if (run("'%s' verify '%s'", release_tool, cache) != 0)
    {
        fail("cold verify failed");
    }
    char receipt[PATH_MAX];
    snprintf(receipt, sizeof(receipt), "%s.verified", cache);
    if (path_exists(receipt))
    {
        fail("verify left a receipt");
    }
    char once_log[PATH_MAX];
    snprintf(once_log, sizeof(once_log), "%s/once.log", work);
    if (run("'%s' verify-once '%s' 2> '%s'", release_tool, cache, once_log) != 0 ||
        !regular_file(receipt) || file_contains(once_log, "earlier on this machine"))
    {
        fail("the first verify-once did not verify and leave its receipt");
    }
    char cache_slash[PATH_MAX];
    snprintf(cache_slash, sizeof(cache_slash), "%s/", cache);
    if (run("'%s' verify-once '%s' 2> '%s'", release_tool, cache_slash, once_log) != 0 ||
        !file_contains(once_log, "earlier on this machine"))
    {
        fail("verify-once did not take its own receipt");
    }
    char cmake_saved[PATH_MAX];
    char cmake_cache[PATH_MAX];
    snprintf(cmake_saved, sizeof(cmake_saved), "%s/cmake.saved", work);
    snprintf(cmake_cache, sizeof(cmake_cache), "%s/cmake", cache);
    copy_file(cmake_cache, cmake_saved);
    overwrite_first_byte(cmake_cache, 'X');
    if (run("'%s' verify-once '%s' 2> /dev/null", release_tool, cache) == 0 || path_exists(receipt))
    {
        fail("verify-once took its receipt for an input rewritten in place");
    }
    copy_file(cmake_saved, cmake_cache);
    if (run("'%s' verify-once '%s' 2> /dev/null", release_tool, cache) != 0)
    {
        fail("verify-once after restore failed");
    }
    char ninja_cache[PATH_MAX];
    snprintf(ninja_cache, sizeof(ninja_cache), "%s/ninja", cache);
    if (run("touch '%s'", ninja_cache) != 0 ||
        run("'%s' verify-once '%s' 2> '%s'", release_tool, cache, once_log) != 0 ||
        file_contains(once_log, "earlier on this machine"))
    {
        fail("verify-once took its receipt for a touched input");
    }
    char once_lock[PATH_MAX];
    snprintf(once_lock, sizeof(once_lock), "%s/once.lock", work);
    copy_file(lock_path, once_lock);
    append_line(lock_path, "# another lock");
    if (run("'%s' verify-once '%s' 2> '%s'", release_tool, cache, once_log) != 0 ||
        file_contains(once_log, "earlier on this machine"))
    {
        fail("verify-once took its receipt under another lock");
    }
    copy_file(once_lock, lock_path);
    (void)unlink(receipt);
    char requests_before[PATH_MAX];
    snprintf(requests_before, sizeof(requests_before), "%s/requests.before", work);
    copy_file(requests, requests_before);
    char upstream_hidden[PATH_MAX];
    snprintf(upstream_hidden, sizeof(upstream_hidden), "%s/upstream.hidden", work);
    if (run("mv -- '%s' '%s'", upstream, upstream_hidden) != 0 || run("'%s' prepare '%s'", release_tool, cache) != 0 ||
        !files_equal(requests, requests_before))
    {
        fail("warm preparation contacted upstream");
    }
    char consumer[PATH_MAX];
    snprintf(consumer, sizeof(consumer), "%s/consumer", work);
    char llvm_cache[PATH_MAX];
    snprintf(llvm_cache, sizeof(llvm_cache), "%s/llvm", cache);
    if (run("BUSTER_HOSTED_RELEASES='%s' '%s' get llvm '%s'", cache, release_tool, consumer) != 0 ||
        !files_equal(consumer, llvm_cache))
    {
        fail("handoff consumer failed");
    }
    write_file(llvm_cache, "corrupt\n");
    if (run("BUSTER_HOSTED_RELEASES='%s' '%s' get llvm '%s'", cache, release_tool, consumer) == 0)
    {
        fail("consumer accepted corruption");
    }
    if (run("BUSTER_HOSTED_RELEASES='' '%s' get llvm '%s'", release_tool, consumer) == 0)
    {
        fail("empty handoff fell back");
    }
    char absent[PATH_MAX];
    snprintf(absent, sizeof(absent), "%s/absent", work);
    if (run("BUSTER_HOSTED_RELEASES='%s' '%s' get llvm '%s'", absent, release_tool, consumer) == 0)
    {
        fail("missing handoff fell back");
    }
    if (!files_equal(requests, requests_before))
    {
        fail("a consumer contacted upstream");
    }
    if (run("mv -- '%s' '%s'", upstream_hidden, upstream) != 0 || run("'%s' prepare '%s'", release_tool, cache) != 0 ||
        count_lines_starting(requests, "") != 7)
    {
        fail("corruption recovery downloaded unrelated inputs");
    }
    char upstream_llvm[PATH_MAX];
    snprintf(upstream_llvm, sizeof(upstream_llvm), "%s/llvm", upstream);
    write_file(upstream_llvm, "changed\n");
    char bad[PATH_MAX];
    snprintf(bad, sizeof(bad), "%s/bad", work);
    if (run("'%s' prepare '%s'", release_tool, bad) == 0 || path_exists(bad) || has_directory_entry_prefix(work, "bad.prepare."))
    {
        fail("wrong digest was published or staging survived failure");
    }
    char output[PATH_MAX];
    snprintf(output, sizeof(output), "%s/output", work);
    write_file(output, "sentinel\n");
    if (run("FAIL_DOWNLOAD=yes '%s' get llvm '%s'", release_tool, output) == 0)
    {
        fail("transport failure succeeded");
    }
    char* output_text = slurp(output);
    if (output_text == NULL || strcmp(output_text, "sentinel\n") != 0)
    {
        fail("failed transfer replaced output");
    }
    free(output_text);
    if (!file_contains(curl_args, "--connect-timeout 15") || !file_contains(curl_args, "--max-time 90"))
    {
        fail("missing transfer deadline");
    }
    (void)unlink(llvm_cache);
    if (run("ln -s '%s' '%s'", consumer, llvm_cache) != 0 || run("'%s' verify '%s'", release_tool, cache) == 0)
    {
        fail("input symlink was accepted");
    }
    char good_lock[PATH_MAX];
    snprintf(good_lock, sizeof(good_lock), "%s/good.lock", work);
    copy_file(lock_path, good_lock);
    if (run("sed -i '1s/linux-x86_64/linux-aarch64/' '%s'", lock_path) != 0 ||
        run("'%s' version llvm", release_tool) == 0)
    {
        fail("wrong platform was accepted");
    }
    copy_file(good_lock, lock_path);
    char* tail = last_line(good_lock);
    if (tail == NULL)
    {
        fail("cannot read last lock line");
    }
    append_line(lock_path, tail);
    free(tail);
    if (run("'%s' version llvm", release_tool) == 0)
    {
        fail("duplicate component was accepted");
    }
    copy_file(good_lock, lock_path);
    if (run("'%s' get '../escape' '%s'", release_tool, output) == 0)
    {
        fail("unsafe component name was accepted");
    }
    (void)unlink(llvm_cache);
    copy_file(consumer, llvm_cache);
    char handoff[PATH_MAX];
    snprintf(handoff, sizeof(handoff), "%s/handoff", work);
    if (run("cp -a '%s' '%s'", cache, handoff) != 0 || run("rm -rf -- '%s'", cache) != 0 ||
        run("'%s' verify '%s'", release_tool, handoff) != 0 ||
        run("BUSTER_HOSTED_RELEASES='%s' '%s' get llvm '%s'", handoff, release_tool, output) != 0 ||
        !files_equal(output, consumer))
    {
        fail("saved handoff failed");
    }
    printf("hosted-tools: cold/warm, corruption, offline consumers, handoff, schema and atomic failure fixtures passed\n");
    char requests_before_mirror[PATH_MAX];
    snprintf(requests_before_mirror, sizeof(requests_before_mirror), "%s/requests.before", work);
    copy_file(requests, requests_before_mirror);
    char curl_arguments[PATH_MAX];
    snprintf(curl_arguments, sizeof(curl_arguments), "%s/curl-arguments", work);
    (void)truncate_file(requests);
    if (run("'%s' publish '%s'", release_tool, handoff) == 0)
    {
        fail("publication ran without the trusted token");
    }
    char* pin = capture("BUSTER_MIRROR_PUSH_TOKEN=fixture-push-secret GITHUB_ACTOR=fixture '%s' publish '%s'", release_tool, handoff);
    if (pin == NULL || !regex_matches(pin, "^mirror ghcr\\.io/fixture/inputs sha256:[0-9a-f]{64}$"))
    {
        fail("unexpected pin: %s", pin != NULL ? pin : "");
    }
    if (count_lines_starting(requests, "PATCH ") != 7)
    {
        fail("publication did not upload the six inputs and config once");
    }
    (void)truncate_file(requests);
    if (run("BUSTER_MIRROR_PUSH_TOKEN=fixture-push-secret GITHUB_ACTOR=fixture '%s' publish '%s' > /dev/null", release_tool, handoff) != 0 ||
        count_lines_starting(requests, "PATCH ") != 0)
    {
        fail("republication uploaded present blobs again");
    }
    if (file_contains(curl_arguments, "fixture-push-secret") || file_contains(curl_arguments, "fixture-token"))
    {
        fail("a credential reached a command line");
    }
    char unpublished_lock[PATH_MAX];
    snprintf(unpublished_lock, sizeof(unpublished_lock), "%s/unpublished.lock", work);
    copy_file(lock_path, unpublished_lock);
    const char* pin_digest = strstr(pin, "sha256:") + strlen("sha256:");
    replace_mirror_digest(lock_path, pin_digest);
    char* repromoted = capture("BUSTER_MIRROR_PUSH_TOKEN=fixture-push-secret GITHUB_ACTOR=fixture '%s' publish '%s'", release_tool, handoff);
    if (repromoted == NULL || strcmp(repromoted, pin) != 0)
    {
        fail("promoting the pin changed the publication");
    }
    free(repromoted);
    if (run("mv -- '%s' '%s'", upstream, upstream_hidden) != 0)
    {
        fail("cannot hide upstream");
    }
    (void)truncate_file(requests);
    char mirrored[PATH_MAX];
    char mirror_log[PATH_MAX];
    snprintf(mirrored, sizeof(mirrored), "%s/mirrored", work);
    snprintf(mirror_log, sizeof(mirror_log), "%s/log", work);
    if (run("'%s' prepare '%s' 2> '%s'", release_tool, mirrored, mirror_log) != 0 ||
        !file_contains(mirror_log, "component=llvm source=mirror verified=true"))
    {
        fail("mirror was not used");
    }
    if (file_contains(requests, "fixture.invalid") || file_contains(requests, "/manifests/inputs-"))
    {
        fail("consumer used upstream or a mutable tag");
    }
    if (count_lines_containing(requests, "/blobs/sha256:") != 6)
    {
        fail("mirror acquisition is not once per component");
    }
    if (run("'%s' verify '%s'", release_tool, mirrored) != 0)
    {
        fail("mirrored verification failed");
    }
    remove_tree(mirrored);
    if (run("mv -- '%s' '%s'", upstream_hidden, upstream) != 0)
    {
        fail("cannot restore upstream");
    }
    char handoff_llvm[PATH_MAX];
    snprintf(handoff_llvm, sizeof(handoff_llvm), "%s/llvm", handoff);
    copy_file(handoff_llvm, upstream_llvm);
    char* llvm_digest = capture("'%s' digest llvm", release_tool);
    if (llvm_digest == NULL)
    {
        fail("cannot read llvm digest");
    }
    char registry_blob[PATH_MAX];
    char registry_manifests[PATH_MAX];
    char registry_manifest[PATH_MAX];
    char blob_saved[PATH_MAX];
    char manifest_saved[PATH_MAX];
    snprintf(registry_blob, sizeof(registry_blob), "%s/registry/blobs/%s", work, llvm_digest);
    snprintf(registry_manifests, sizeof(registry_manifests), "%s/registry/manifests", work);
    snprintf(blob_saved, sizeof(blob_saved), "%s/blob.saved", work);
    snprintf(manifest_saved, sizeof(manifest_saved), "%s/manifest.saved", work);
    copy_file(registry_blob, blob_saved);
    write_file(registry_blob, "tampered\n");
    (void)truncate_file(requests);
    if (run("'%s' prepare '%s' 2> '%s'", release_tool, mirrored, mirror_log) == 0 ||
        !file_contains(mirror_log, "mirror integrity failure for llvm") || file_contains(requests, "fixture.invalid") ||
        path_exists(mirrored))
    {
        fail("tampered mirror blob was accepted");
    }
    copy_file(blob_saved, registry_blob);
    char* lock_text = slurp(lock_path);
    char* mirror_sha = lock_text != NULL ? strstr(lock_text, "\nmirror ") : NULL;
    if (mirror_sha == NULL || strstr(mirror_sha, " sha256:") == NULL)
    {
        fail("cannot find mirror line");
    }
    char* manifest_digest = strstr(mirror_sha, " sha256:") + strlen(" sha256:");
    manifest_digest[strcspn(manifest_digest, "\n")] = 0;
    free(lock_text);
    snprintf(registry_manifest, sizeof(registry_manifest), "%s/%s", registry_manifests, manifest_digest);
    copy_file(registry_manifest, manifest_saved);
    if (run("sed -i 's/\"llvm\"/\"LLVM\"/' '%s'", registry_manifest) != 0 ||
        run("'%s' prepare '%s' 2> '%s'", release_tool, mirrored, mirror_log) == 0 ||
        !file_contains(mirror_log, "manifest does not match the pinned digest"))
    {
        fail("altered manifest was accepted");
    }
    copy_file(manifest_saved, registry_manifest);
    char* wild_digest = capture("'%s' digest wild", release_tool);
    if (wild_digest == NULL)
    {
        fail("cannot read wild digest");
    }
    char short_manifest[PATH_MAX];
    snprintf(short_manifest, sizeof(short_manifest), "%s/short", work);
    if (run("sed 's/,{[^{}]*sha256:%s[^{}]*{[^{}]*}}//' '%s' > '%s'", wild_digest, manifest_saved, short_manifest) != 0)
    {
        fail("cannot shorten manifest");
    }
    char* short_digest = sha256_file(short_manifest);
    char short_registry[PATH_MAX];
    snprintf(short_registry, sizeof(short_registry), "%s/%s", registry_manifests, short_digest);
    copy_file(short_manifest, short_registry);
    replace_mirror_digest(lock_path, short_digest);
    if (run("'%s' prepare '%s' 2> '%s'", release_tool, mirrored, mirror_log) == 0 ||
        !file_contains(mirror_log, "pinned manifest does not list wild"))
    {
        fail("incomplete manifest was accepted");
    }
    char* absent_digest = capture("printf absent | sha256sum | cut -c 1-64");
    if (absent_digest == NULL)
    {
        fail("cannot hash absent");
    }
    replace_mirror_digest(lock_path, absent_digest);
    if (run("'%s' prepare '%s' 2> '%s'", release_tool, mirrored, mirror_log) != 0 ||
        !file_contains(mirror_log, "reason=missing stage=manifest"))
    {
        fail("missing publication did not fall back");
    }
    remove_tree(mirrored);
    replace_mirror_digest(lock_path, pin_digest);
    const char* modes[] = { "denied", "down" };
    for (size_t i = 0; i < 2; i += 1)
    {
        const char* expected = strcmp(modes[i], "denied") == 0 ? "denied" : "transport";
        char reason[128];
        snprintf(reason, sizeof(reason), "source=mirror unavailable reason=%s stage=token", expected);
        if (run("MIRROR=%s '%s' prepare '%s' 2> '%s'", modes[i], release_tool, mirrored, mirror_log) != 0 ||
            !file_contains(mirror_log, reason) || !file_contains(mirror_log, "component=llvm version=1.2.3 source=upstream") ||
            run("'%s' verify '%s'", release_tool, mirrored) != 0)
        {
            fail("%s mirror was not reported", modes[i]);
        }
        remove_tree(mirrored);
    }
    if (run("BUSTER_HOSTED_MIRROR=off '%s' prepare '%s' 2> '%s'", release_tool, mirrored, mirror_log) != 0 ||
        !file_contains(mirror_log, "reason=disabled"))
    {
        fail("disabled mirror was not reported");
    }
    remove_tree(mirrored);
    if (run("MIRROR=down FAIL_DOWNLOAD=yes '%s' prepare '%s' 2> '%s'", release_tool, mirrored, mirror_log) == 0 ||
        path_exists(mirrored))
    {
        fail("preparation succeeded without sources");
    }
    if (run("mv -- '%s' '%s'", upstream, upstream_hidden) != 0)
    {
        fail("cannot hide upstream");
    }
    char standalone[PATH_MAX];
    snprintf(standalone, sizeof(standalone), "%s/standalone", work);
    if (run("'%s' get cmake '%s'", release_tool, standalone) != 0)
    {
        fail("standalone get failed");
    }
    char handoff_cmake[PATH_MAX];
    snprintf(handoff_cmake, sizeof(handoff_cmake), "%s/cmake", handoff);
    if (!files_equal(standalone, handoff_cmake))
    {
        fail("standalone mirror read failed");
    }
    if (run("mv -- '%s' '%s'", upstream_hidden, upstream) != 0)
    {
        fail("cannot restore upstream");
    }
    copy_file(unpublished_lock, lock_path);
    printf("hosted-tools: mirror publication, pinned consumption, integrity, inventory, outage and fallback fixtures passed\n");
    char setup_build_tools[PATH_MAX];
    char install_hosted_tools[PATH_MAX];
    snprintf(setup_build_tools, sizeof(setup_build_tools), "%s/tools/setup-build-tools", work);
    snprintf(install_hosted_tools, sizeof(install_hosted_tools), "%s/tools/install-hosted-tools", work);
    compile("src/buster/tools/ci/setup-build-tools.c", setup_build_tools);
    compile("src/buster/tools/ci/install-hosted-tools.c", install_hosted_tools);
    char archive[PATH_MAX];
    char llvm[PATH_MAX];
    snprintf(archive, sizeof(archive), "%s/archive", work);
    snprintf(llvm, sizeof(llvm), "%s/LLVM-23.1.4-Linux-X64", archive);
    if (run("mkdir -p '%s/bin' '%s/include' '%s/lib/clang/23/lib/test'", llvm, llvm, llvm) != 0)
    {
        fail("cannot create LLVM archive tree");
    }
    char tool_path[PATH_MAX];
    snprintf(tool_path, sizeof(tool_path), "%s/bin/clang-23", llvm);
    if (!write_executable(tool_path,
        "#!/usr/bin/env bash\n"
        "case \"$1\" in -dumpversion) echo 23.1.4 ;; -print-runtime-dir) printf '%s/../lib/clang/23/lib/test\\n' \"$(dirname \"$0\")\" ;; *) exit 1 ;; esac\n"))
    {
        fail("cannot write clang-23");
    }
    if (run("ln -s clang-23 '%s/bin/clang' && ln -s clang-23 '%s/bin/clang++'", llvm, llvm) != 0)
    {
        fail("cannot link clang");
    }
    const char* llvm_tools[] = { "lld", "llvm-dwarfdump", "llvm-objdump", "llvm-readobj", "llvm-symbolizer", "llvm-split", "llvm-nm", "llvm-objcopy" };
    for (size_t i = 0; i < sizeof(llvm_tools) / sizeof(llvm_tools[0]); i += 1)
    {
        char tool[PATH_MAX];
        snprintf(tool, sizeof(tool), "%s/bin/%s", llvm, llvm_tools[i]);
        if (!write_executable(tool, "#!/bin/sh\nexit 0\n"))
        {
            fail("cannot write LLVM tool");
        }
    }
    if (run("ln -s lld '%s/bin/ld.lld'", llvm) != 0)
    {
        fail("cannot link lld");
    }
    snprintf(tool_path, sizeof(tool_path), "%s/bin/llvm-config", llvm);
    if (!write_executable(tool_path, "#!/bin/sh\necho 23.1.4\n"))
    {
        fail("cannot write llvm-config");
    }
    const char* llvm_files[] = {
        "include/header.h", "lib/libLLVMfixture.a", "lib/libPollyfixture.a", "lib/libclangfixture.a",
        "lib/libclang-cpp.so.23", "lib/libclang.so.23.1.4", "lib/clang/23/lib/test/libclang_rt.fuzzer_no_main.a"
    };
    for (size_t i = 0; i < sizeof(llvm_files) / sizeof(llvm_files[0]); i += 1)
    {
        char file_path[PATH_MAX];
        snprintf(file_path, sizeof(file_path), "%s/%s", llvm, llvm_files[i]);
        write_file(file_path, "");
    }
    if (run("ln -s libclang.so.23.1.4 '%s/lib/libclang.so.23.1' && ln -s libclang.so.23.1 '%s/lib/libclang.so'", llvm, llvm) != 0 ||
        run("tar --zstd -cf '%s/upstream/llvm' -C '%s' LLVM-23.1.4-Linux-X64", work, archive) != 0)
    {
        fail("cannot create LLVM archive");
    }
    char cmake_dir[PATH_MAX];
    char cmake_script[PATH_MAX];
    snprintf(cmake_dir, sizeof(cmake_dir), "%s/cmake-4.4.3-linux-x86_64", archive);
    snprintf(cmake_script, sizeof(cmake_script), "%s/bin/cmake", cmake_dir);
    if (run("mkdir -p '%s/bin' '%s/share/cmake-4.4' '%s/doc/cmake'", cmake_dir, cmake_dir, cmake_dir) != 0 ||
        !write_executable(cmake_script,
            "#!/usr/bin/env bash\n"
            "if [ \"$1\" = --version ]; then echo 'cmake version 4.4.3'; else tar -xf \"$4\"; fi\n"))
    {
        fail("cannot write cmake fixture");
    }
    snprintf(tool_path, sizeof(tool_path), "%s/bin/ctest", cmake_dir);
    if (!write_executable(tool_path, "#!/bin/sh\necho \"ctest version 4.4.3\"\n"))
    {
        fail("cannot write ctest");
    }
    char license_path[PATH_MAX];
    snprintf(license_path, sizeof(license_path), "%s/doc/cmake/LICENSE.rst", cmake_dir);
    write_file(license_path, "fixture license\n");
    if (run("tar -czf '%s/upstream/cmake' -C '%s' cmake-4.4.3-linux-x86_64", work, archive) != 0)
    {
        fail("cannot create cmake archive");
    }
    char ninja_dir[PATH_MAX];
    snprintf(ninja_dir, sizeof(ninja_dir), "%s/ninja", work);
    if (run("mkdir '%s'", ninja_dir) != 0)
    {
        fail("cannot create ninja directory");
    }
    snprintf(tool_path, sizeof(tool_path), "%s/ninja", ninja_dir);
    if (!write_executable(tool_path, "#!/bin/sh\necho 1.13.2\n") ||
        run("tar -cf '%s/upstream/ninja' -C '%s' ninja", work, ninja_dir) != 0)
    {
        fail("cannot create ninja archive");
    }
    char mold_dir[PATH_MAX];
    snprintf(mold_dir, sizeof(mold_dir), "%s/mold-3.0.0-x86_64-linux", archive);
    if (run("mkdir -p '%s/bin' '%s/share/doc/mold'", mold_dir, mold_dir) != 0)
    {
        fail("cannot create mold directory");
    }
    snprintf(tool_path, sizeof(tool_path), "%s/bin/mold", mold_dir);
    if (!write_executable(tool_path,
            "#!/bin/sh\necho \"mold 3.0.0 (8de38c35a2df16a25f7ff87ac3ad07156a925beb; compatible with GNU ld)\"\n"))
    {
        fail("cannot write mold");
    }
    snprintf(license_path, sizeof(license_path), "%s/share/doc/mold/LICENSE", mold_dir);
    write_file(license_path, "fixture license\n");
    if (run("tar -czf '%s/upstream/mold' -C '%s' mold-3.0.0-x86_64-linux", work, archive) != 0)
    {
        fail("cannot create mold archive");
    }
    char wild_dir[PATH_MAX];
    snprintf(wild_dir, sizeof(wild_dir), "%s/wild", work);
    if (run("mkdir '%s'", wild_dir) != 0)
    {
        fail("cannot create wild directory");
    }
    snprintf(tool_path, sizeof(tool_path), "%s/wild", wild_dir);
    if (!write_executable(tool_path, "#!/bin/sh\necho \"Wild version 0.10.0\"\n") ||
        run("tar -czf '%s/upstream/wild' -C '%s' wild", work, wild_dir) != 0)
    {
        fail("cannot create wild archive");
    }
    build_real_lock(lock_path, root_lock, upstream);
    char real_inputs[PATH_MAX];
    snprintf(real_inputs, sizeof(real_inputs), "%s/real-inputs", work);
    if (run("'%s' prepare '%s'", release_tool, real_inputs) != 0)
    {
        fail("real fixture preparation failed");
    }
    char installed[PATH_MAX];
    snprintf(installed, sizeof(installed), "%s/installed tree", work);
    if (run("BUSTER_HOSTED_RELEASES='%s' '%s' '%s'", real_inputs, install_hosted_tools, installed) != 0 ||
        !directory_exists(installed))
    {
        fail("hosted tools installation failed");
    }
    char installed_clang[PATH_MAX];
    snprintf(installed_clang, sizeof(installed_clang), "%s/llvm-23.1.4/bin/clang", installed);
    char* clang_version = capture("'%s' -dumpversion", installed_clang);
    if (clang_version == NULL || strcmp(clang_version, "23.1.4") != 0)
    {
        fail("relocated compiler failed");
    }
    free(clang_version);
    char installed_wild[PATH_MAX];
    char installed_mold[PATH_MAX];
    snprintf(installed_wild, sizeof(installed_wild), "%s/bin/wild", installed);
    snprintf(installed_mold, sizeof(installed_mold), "%s/bin/mold", installed);
    if (!executable_file(installed_wild) || !executable_file(installed_mold))
    {
        fail("relocated links broke");
    }
    char* runtime_dir = capture("'%s' -print-runtime-dir", installed_clang);
    if (runtime_dir == NULL)
    {
        fail("cannot read relocated runtime directory");
    }
    char fuzzer_runtime[PATH_MAX];
    snprintf(fuzzer_runtime, sizeof(fuzzer_runtime), "%s/libclang_rt.fuzzer_no_main.a", runtime_dir);
    if (!regular_file(fuzzer_runtime))
    {
        fail("relocated runtime missing");
    }
    free(runtime_dir);
    char installed_lib[PATH_MAX];
    char installed_lib2[PATH_MAX];
    char installed_absent1[PATH_MAX];
    char installed_absent2[PATH_MAX];
    snprintf(installed_lib, sizeof(installed_lib), "%s/llvm-23.1.4/lib/libLLVMfixture.a", installed);
    snprintf(installed_lib2, sizeof(installed_lib2), "%s/llvm-23.1.4/lib/libPollyfixture.a", installed);
    snprintf(installed_absent1, sizeof(installed_absent1), "%s/llvm-23.1.4/lib/libclangfixture.a", installed);
    snprintf(installed_absent2, sizeof(installed_absent2), "%s/llvm-23.1.4/lib/libclang-cpp.so.23", installed);
    if (!regular_file(installed_lib) || !regular_file(installed_lib2) ||
        path_exists(installed_absent1) || path_exists(installed_absent2) || run("test -z \"$(ls '%s/llvm-23.1.4/lib' | grep 'libclang\\.so')\"", installed) != 0)
    {
        fail("LLVM library extraction failed");
    }
    char no_libraries[PATH_MAX];
    snprintf(no_libraries, sizeof(no_libraries), "%s/no-libraries", work);
    if (run("BUSTER_HOSTED_LLVM_LIBRARIES=0 BUSTER_HOSTED_RELEASES='%s' '%s' '%s'",
            real_inputs, install_hosted_tools, no_libraries) != 0)
    {
        fail("installation without LLVM static libraries failed");
    }
    char omitted_llvm[PATH_MAX];
    char omitted_polly[PATH_MAX];
    char omitted_clang[PATH_MAX];
    snprintf(omitted_llvm, sizeof(omitted_llvm), "%s/llvm-23.1.4/lib/libLLVMfixture.a", no_libraries);
    snprintf(omitted_polly, sizeof(omitted_polly), "%s/llvm-23.1.4/lib/libPollyfixture.a", no_libraries);
    snprintf(omitted_clang, sizeof(omitted_clang), "%s/llvm-23.1.4/bin/clang", no_libraries);
    if (path_exists(omitted_llvm) || path_exists(omitted_polly) || !executable_file(omitted_clang))
    {
        fail("LLVM libraries were extracted without them");
    }
    // The reduced inputs (#5967): the same tree from the installed members alone, and every other use refused.
    char reduced_inputs[PATH_MAX];
    char reduced_log[PATH_MAX];
    char reduced_tree[PATH_MAX];
    snprintf(reduced_inputs, sizeof(reduced_inputs), "%s/reduced-inputs", work);
    snprintf(reduced_log, sizeof(reduced_log), "%s/reduced.log", work);
    snprintf(reduced_tree, sizeof(reduced_tree), "%s/reduced-tree", work);
    if (run("'%s' reduce '%s' '%s'", release_tool, real_inputs, reduced_inputs) != 0 ||
        run("test ! -e '%s/llvm' && tar --zstd -tf '%s/llvm-tools' > '%s'", reduced_inputs, reduced_inputs, reduced_log) != 0 ||
        !file_contains(reduced_log, "bin/clang-23") || !file_contains(reduced_log, "lib/libclang.so.23.1.4") || file_contains(reduced_log, "libLLVM") ||
        file_contains(reduced_log, "libclangfixture"))
    {
        fail("the reduced archive doesn't hold exactly the installed members");
    }
    if (run("'%s' verify '%s' 2> /dev/null", release_tool, reduced_inputs) == 0 ||
        run("'%s' reduce '%s' '%s/again' 2> /dev/null", release_tool, reduced_inputs, work) == 0)
    {
        fail("reduced inputs passed for the official ones");
    }
    if (run("'%s' verify-once '%s' 2> /dev/null", release_tool, reduced_inputs) != 0 ||
        run("'%s' verify-once '%s' 2> '%s'", release_tool, reduced_inputs, reduced_log) != 0 ||
        !file_contains(reduced_log, "earlier on this machine"))
    {
        fail("verify-once did not take the reduced inputs and its own receipt");
    }
    if (run("BUSTER_HOSTED_LLVM_LIBRARIES=0 BUSTER_HOSTED_RELEASES='%s' '%s' '%s'",
            reduced_inputs, install_hosted_tools, reduced_tree) != 0 ||
        run("for tree in '%s' '%s'; do (cd \"$tree\" && find . -printf '%%y %%m %%p %%l\\n' | LC_ALL=C sort && "
            "find . -type f -print0 | LC_ALL=C sort -z | xargs -0 sha256sum) > \"$tree.inventory\" || exit 1; done; "
            "cmp '%s.inventory' '%s.inventory'",
            no_libraries, reduced_tree, no_libraries, reduced_tree) != 0)
    {
        fail("the reduced inputs installed another tree");
    }
    // clang's C library comes with an install that asks for it, from either archive, with its links.
    if (run("for from in '%s' '%s'; do BUSTER_HOSTED_LLVM_LIBRARIES=0 BUSTER_HOSTED_LIBCLANG=1 BUSTER_HOSTED_RELEASES=\"$from\" '%s' '%s/libclang' && "
            "test -f '%s/libclang/llvm-23.1.4/lib/libclang.so' && test ! -e '%s/libclang/llvm-23.1.4/lib/libclang-cpp.so.23' && rm -rf '%s/libclang' || exit 1; done",
            real_inputs, reduced_inputs, install_hosted_tools, work, work, work, work) != 0)
    {
        fail("clang's C library isn't installed where it is asked for");
    }
    if (run("BUSTER_HOSTED_LLVM_LIBRARIES=1 BUSTER_HOSTED_RELEASES='%s' '%s' '%s/reduced-libraries' 2> /dev/null",
            reduced_inputs, install_hosted_tools, work) == 0 ||
        run("test ! -e '%s/reduced-libraries'", work) != 0)
    {
        fail("the reduced inputs installed without the static libraries asked for");
    }
    // One damage each, on a fresh copy: the archive, the record's official digest, member list and absence, another
    // component, and an official archive beside it, which alone then counts.
    static const char* const reduced_damages[] = {
        "printf x >> llvm-tools",
        "sed -i 's/^official ./official z/' llvm-tools.record",
        "sed -i 's/^members ./members z/' llvm-tools.record",
        "rm llvm-tools.record",
        "printf x >> cmake",
        "printf x > llvm",
    };
    for (size_t i = 0; i < sizeof(reduced_damages) / sizeof(reduced_damages[0]); i += 1)
    {
        if (run("rm -rf '%s/damaged' && cp -a '%s' '%s/damaged' && cd '%s/damaged' && %s", work, reduced_inputs, work, work,
                reduced_damages[i]) != 0)
        {
            fail("cannot damage the reduced inputs: %s", reduced_damages[i]);
        }
        if (run("'%s' verify-once '%s/damaged' 2> /dev/null", release_tool, work) == 0)
        {
            fail("damaged reduced inputs were accepted: %s", reduced_damages[i]);
        }
    }
    char bad_libraries[PATH_MAX];
    snprintf(bad_libraries, sizeof(bad_libraries), "%s/bad-libraries", work);
    if (run("BUSTER_HOSTED_LLVM_LIBRARIES=2 BUSTER_HOSTED_RELEASES='%s' '%s' '%s'",
            real_inputs, install_hosted_tools, bad_libraries) == 0)
    {
        fail("an unknown BUSTER_HOSTED_LLVM_LIBRARIES was accepted");
    }
    if (run("BUSTER_HOSTED_LIBCLANG=yes BUSTER_HOSTED_RELEASES='%s' '%s' '%s' 2> /dev/null", real_inputs, install_hosted_tools, bad_libraries) == 0)
    {
        fail("an unknown BUSTER_HOSTED_LIBCLANG was accepted");
    }
    char product_dir[PATH_MAX];
    char product_tool_dir[PATH_MAX];
    char product_tool[PATH_MAX];
    snprintf(product_dir, sizeof(product_dir), "%s/product", work);
    snprintf(product_tool_dir, sizeof(product_tool_dir), "%s/product/src/buster/tools/ci", work);
    snprintf(product_tool, sizeof(product_tool), "%s/src/buster/tools/ci/hosted-product", product_dir);
    if (run("mkdir -p '%s'", product_tool_dir) != 0)
    {
        fail("cannot create product directory");
    }
    compile("src/buster/tools/ci/hosted-product.c", product_tool);
    char toolchain_bin[PATH_MAX];
    char product_log[PATH_MAX];
    char product_digest_path[PATH_MAX];
    snprintf(toolchain_bin, sizeof(toolchain_bin), "%s/llvm-23.1.4/bin", installed);
    snprintf(product_log, sizeof(product_log), "%s/product/log", work);
    snprintf(product_digest_path, sizeof(product_digest_path), "%s/product/digest.out", work);
    if (run("cd '%s' && PATH='%s:%s' src/buster/tools/ci/hosted-product toolchain-digest > '%s' 2> '%s'",
            product_dir, toolchain_bin, old_path != NULL ? old_path : "/usr/bin:/bin", product_digest_path, product_log) != 0)
    {
        fail("installed hosted toolchain digest failed");
    }
    char* toolchain_digest = slurp(product_digest_path);
    if (toolchain_digest == NULL)
    {
        fail("cannot read toolchain digest");
    }
    toolchain_digest[strcspn(toolchain_digest, "\n")] = 0;
    if (!regex_matches(toolchain_digest, "^[0-9a-f]{64}$"))
    {
        fail("installed toolchain's digest: %s", toolchain_digest);
    }
    free(toolchain_digest);
    char elsewhere_dir[PATH_MAX];
    char elsewhere_clang[PATH_MAX];
    snprintf(elsewhere_dir, sizeof(elsewhere_dir), "%s/elsewhere/llvm/bin", work);
    snprintf(elsewhere_clang, sizeof(elsewhere_clang), "%s/elsewhere/llvm/bin/clang", work);
    if (run("mkdir -p '%s'", elsewhere_dir) != 0)
    {
        fail("cannot create elsewhere directory");
    }
    char installed_clang23[PATH_MAX];
    snprintf(installed_clang23, sizeof(installed_clang23), "%s/llvm-23.1.4/bin/clang-23", installed);
    copy_file(installed_clang23, elsewhere_clang);
    char elsewhere_bin[PATH_MAX];
    snprintf(elsewhere_bin, sizeof(elsewhere_bin), "%s/elsewhere/llvm/bin", work);
    if (run("cd '%s' && PATH='%s:%s' src/buster/tools/ci/hosted-product toolchain-digest > '%s' 2>&1",
            product_dir, elsewhere_bin, old_path != NULL ? old_path : "/usr/bin:/bin", product_log) == 0)
    {
        fail("a clang outside the hosted toolchain was taken for it");
    }
    char* gcc_path = capture("command -v gcc");
    if (gcc_path == NULL || gcc_path[0] == 0)
    {
        fail("the GCC-only nested helper fixture needs gcc on PATH");
    }
    char bootstrap_source[PATH_MAX];
    char bootstrap_tools[PATH_MAX];
    char bootstrap_bin[PATH_MAX];
    char bootstrap_clang[PATH_MAX];
    char bootstrap_installer[PATH_MAX];
    char bootstrap_installed[PATH_MAX];
    char bootstrap_log[PATH_MAX];
    char clang_marker[PATH_MAX];
    char clang_script[PATH_MAX + 128];
    snprintf(bootstrap_source, sizeof(bootstrap_source), "%s/bootstrap-source", work);
    snprintf(bootstrap_tools, sizeof(bootstrap_tools), "%s/bootstrap-tools", work);
    snprintf(bootstrap_bin, sizeof(bootstrap_bin), "%s/bootstrap-bin", work);
    snprintf(bootstrap_clang, sizeof(bootstrap_clang), "%s/clang", bootstrap_bin);
    snprintf(bootstrap_installer, sizeof(bootstrap_installer), "%s/install-hosted-tools", bootstrap_tools);
    snprintf(bootstrap_installed, sizeof(bootstrap_installed), "%s/bootstrap-installed", work);
    snprintf(bootstrap_log, sizeof(bootstrap_log), "%s/bootstrap-install.log", work);
    snprintf(clang_marker, sizeof(clang_marker), "%s/clang-invoked", work);
    snprintf(clang_script, sizeof(clang_script), "#!/bin/sh\necho invoked >> '%s'\nexit 99\n", clang_marker);
    if (run("mkdir -p '%s/src/buster/tools/ci' '%s' '%s'", bootstrap_source, bootstrap_tools, bootstrap_bin) != 0 ||
        run("cp '%s' '%s/src/buster/tools/ci/hosted-tools.lock' && cp 'src/buster/tools/ci/hosted-release.c' '%s/src/buster/tools/ci/hosted-release.c' && "
            "cp src/buster/string.[ch] src/buster/sha256.[ch] src/buster/file.[ch] src/buster/base.h src/buster/os*.[ch] '%s/src/buster/' && "
            "cp 'src/buster/tools/ci/setup-build-tools.c' '%s/src/buster/tools/ci/setup-build-tools.c' && "
            "cp 'src/buster/tools/ci/install-hosted-tools.c' '%s/src/buster/tools/ci/install-hosted-tools.c'",
            lock_path, bootstrap_source, bootstrap_source, bootstrap_source, bootstrap_source, bootstrap_source) != 0 ||
        !write_executable(bootstrap_clang, clang_script) ||
        run("'%s' -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing src/buster/tools/ci/install-hosted-tools.c -o '%s'",
            gcc_path, bootstrap_installer) != 0)
    {
        fail("cannot prepare the GCC-only nested helper fixture");
    }
    if (run("BUSTER_SOURCE_ROOT='%s' BUSTER_BOOTSTRAP_COMPILER='%s' BUSTER_HOSTED_RELEASES='%s' PATH='%s:%s' '%s' '%s' > '%s' 2>&1",
            bootstrap_source, gcc_path, real_inputs, bootstrap_bin, old_path != NULL ? old_path : "/usr/bin:/bin",
            bootstrap_installer, bootstrap_installed, bootstrap_log) != 0 ||
        !directory_exists(bootstrap_installed) || path_exists(clang_marker))
    {
        char* log = slurp(bootstrap_log);
        if (log != NULL)
        {
            fputs(log, stderr);
            free(log);
        }
        fail("GCC-only nested helper discovery invoked Clang or failed");
    }
    free(gcc_path);
    char runtime_archive[PATH_MAX];
    snprintf(runtime_archive, sizeof(runtime_archive), "%s/lib/clang/23/lib/test/libclang_rt.fuzzer_no_main.a", llvm);
    (void)unlink(runtime_archive);
    if (run("tar --zstd -cf '%s/upstream/llvm' -C '%s' LLVM-23.1.4-Linux-X64", work, archive) != 0)
    {
        fail("cannot rebuild incomplete LLVM archive");
    }
    char* new_digest = sha256_file(upstream_llvm);
    rewrite_component_digest(lock_path, "llvm", new_digest);
    free(new_digest);
    if (run("'%s' prepare '%s'", release_tool, real_inputs) != 0)
    {
        fail("incomplete fixture preparation failed");
    }
    char incomplete[PATH_MAX];
    snprintf(incomplete, sizeof(incomplete), "%s/incomplete", work);
    if (run("BUSTER_HOSTED_RELEASES='%s' '%s' '%s'", real_inputs, install_hosted_tools, incomplete) == 0 ||
        path_exists(incomplete) || has_directory_entry_prefix(work, "incomplete.install."))
    {
        fail("incomplete install was accepted or published");
    }
    printf("hosted-tools: extraction, relocation, runtime probes, GCC-only nested helper discovery, the toolchain identity and incomplete-publication fixtures passed\n");
    free(pin);
    free(llvm_digest);
    free(wild_digest);
    free(short_digest);
    free(absent_digest);
    remove_tree(work);
    return 0;
}
