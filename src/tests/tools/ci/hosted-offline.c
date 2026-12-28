// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Network-free fixtures for the hosted jobs' offline inputs (#2275): src/buster/tools/ci/hosted-offline.c's
// preparation, handoff check and offline apt install.
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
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

static char work[PATH_MAX];
static char offline_tool[PATH_MAX];
static char repository[PATH_MAX];
static char bundle[PATH_MAX];
static char status_path[PATH_MAX];
static char log_path[PATH_MAX];
static char summary_path[PATH_MAX];
static char native_arch[64];

static void fail(const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    fputs("hosted-offline fixture: ", stderr);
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

static int exec_capture(char* const* arguments, char** output)
{
    int descriptors[2];
    char* data = NULL;
    int result = 1;
    bool ok = pipe(descriptors) == 0;
    pid_t child = ok ? fork() : -1;
    if (child == 0)
    {
        close(descriptors[0]);
        bool child_ok = dup2(descriptors[1], STDOUT_FILENO) >= 0;
        close(descriptors[1]);
        int null_fd = open("/dev/null", O_WRONLY);
        if (child_ok && null_fd >= 0)
        {
            child_ok = dup2(null_fd, STDERR_FILENO) >= 0;
        }
        if (null_fd >= 0)
        {
            close(null_fd);
        }
        if (child_ok)
        {
            execvp(arguments[0], arguments);
        }
        _exit(127);
    }
    if (child > 0)
    {
        close(descriptors[1]);
        size_t capacity = 4096;
        size_t length = 0;
        data = malloc(capacity + 1);
        bool read_ok = data != NULL;
        while (read_ok)
        {
            if (length == capacity)
            {
                capacity *= 2;
                char* grown = realloc(data, capacity + 1);
                read_ok = grown != NULL;
                if (read_ok)
                {
                    data = grown;
                }
            }
            if (read_ok)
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
        close(descriptors[0]);
        if (data != NULL)
        {
            data[length] = 0;
        }
        int raw = 0;
        pid_t waited = -1;
        do
        {
            waited = waitpid(child, &raw, 0);
        }
        while (waited < 0 && errno == EINTR);
        result = waited == child ? (WIFEXITED(raw) ? WEXITSTATUS(raw) : WIFSIGNALED(raw) ? 128 + WTERMSIG(raw) : 1) : 1;
    }
    else if (ok)
    {
        close(descriptors[0]);
        close(descriptors[1]);
    }
    if (output != NULL)
    {
        *output = data;
    }
    else
    {
        free(data);
    }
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

static bool path_exists(const char* path)
{
    struct stat info;
    return lstat(path, &info) == 0;
}

static size_t count_nonempty_lines(const char* path)
{
    char* data = slurp(path);
    size_t count = 0;
    if (data != NULL)
    {
        char* at = data;
        while (*at != 0)
        {
            char* newline = strchr(at, '\n');
            size_t length = newline != NULL ? (size_t)(newline - at) : strlen(at);
            if (length > 0)
            {
                count += 1;
            }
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

static bool grep_patterns(const char* path, bool exact, bool fixed, int count, const char* const* patterns)
{
    char** arguments = calloc((size_t)count * 2 + 10, sizeof(char*));
    if (arguments == NULL)
    {
        fail("out of memory");
    }
    size_t index = 0;
    arguments[index++] = "grep";
    arguments[index++] = "-q";
    if (exact)
    {
        arguments[index++] = "-x";
    }
    if (fixed)
    {
        arguments[index++] = "-F";
    }
    for (int i = 0; i < count; i += 1)
    {
        arguments[index++] = "-e";
        arguments[index++] = (char*)patterns[i];
    }
    arguments[index++] = (char*)path;
    arguments[index] = NULL;
    int status = exec_capture(arguments, NULL);
    free(arguments);
    return status == 0;
}

static void expect_grep(const char* path, const char* pattern, const char* message)
{
    const char* patterns[] = { pattern };
    if (!grep_patterns(path, false, false, 1, patterns))
    {
        char* data = slurp(path);
        fail("%s: %s\n%s", message, pattern, data != NULL ? data : "");
    }
}

static void expect_grep_exact(const char* path, const char* pattern, const char* message)
{
    const char* patterns[] = { pattern };
    if (!grep_patterns(path, true, false, 1, patterns))
    {
        char* data = slurp(path);
        fail("%s: %s\n%s", message, pattern, data != NULL ? data : "");
    }
}

static void expect_not_grep(const char* path, const char* pattern, const char* message)
{
    const char* patterns[] = { pattern };
    if (grep_patterns(path, false, false, 1, patterns))
    {
        fail("%s: %s", message, pattern);
    }
}

static bool grep_any(const char* path, int count, const char* const* patterns)
{
    return grep_patterns(path, false, false, count, patterns);
}

static size_t grep_count(const char* path, const char* pattern)
{
    char* arguments[] = { "grep", "-c", "-e", (char*)pattern, (char*)path, NULL };
    char* output = NULL;
    (void)exec_capture(arguments, &output);
    size_t count = output != NULL ? (size_t)strtoull(output, NULL, 10) : 0;
    free(output);
    return count;
}

static void replace_line(const char* path, const char* old_line, const char* new_line)
{
    char* data = slurp(path);
    if (data == NULL)
    {
        fail("cannot read %s", path);
    }
    char* output = malloc(strlen(data) + strlen(new_line) + 8);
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
        if (strcmp(at, old_line) == 0)
        {
            strcat(output, new_line);
        }
        else
        {
            strcat(output, at);
        }
        strcat(output, "\n");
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

static void remove_line_prefix(const char* path, const char* prefix)
{
    char* data = slurp(path);
    if (data == NULL)
    {
        fail("cannot read %s", path);
    }
    size_t prefix_length = strlen(prefix);
    char* output = malloc(strlen(data) + 1);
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
        if (strncmp(at, prefix, prefix_length) != 0)
        {
            strcat(output, at);
            strcat(output, "\n");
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

static const char script_sudo[] =
    "#!/usr/bin/env bash\n"
    "exec \"$@\"\n"
    ;

static const char script_getent[] =
    "#!/usr/bin/env bash\n"
    "# A pinned name resolves, as /etc/hosts makes it.\n"
    "grep -q \" ${!#}\\$\" \"$BUSTER_HOSTED_HOSTS_FILE\" 2> /dev/null || ! grep -qxF \"${!#}\" \"$FIXTURE/unresolvable\" 2> /dev/null\n"
    ;

static const char script_curl[] =
    "#!/usr/bin/env bash\n"
    "set -euo pipefail\n"
    "output='' url=''\n"
    "while [ $# -gt 0 ]; do\n"
    "    case \"$1\" in\n"
    "        --output) output=$2; shift ;;\n"
    "        https://*|http://*) url=$1 ;;\n"
    "    esac\n"
    "    shift\n"
    "done\n"
    "printf '%s\\n' \"$url\" >> \"$FIXTURE/curl-requests\"\n"
    "if [[ \"$url\" = https://cloudflare-dns.com/dns-query\\?* ]]; then\n"
    "    printf '{\"Status\":0,\"Answer\":[{\"name\":\"x\",\"type\":1,\"data\": \"192.0.2.7\"}]}\\n'\n"
    "    exit 0\n"
    "fi\n"
    "count=$(cat \"$FIXTURE/fail-curl\" 2> /dev/null || echo 0)\n"
    "if [ \"$count\" -gt 0 ]; then\n"
    "    echo $((count - 1)) > \"$FIXTURE/fail-curl\"\n"
    "    exit 7\n"
    "fi\n"
    "[ -n \"$output\" ] && [ -f \"$FIXTURE/upstream/${url##*/}\" ] || exit 22\n"
    "cp \"$FIXTURE/upstream/${url##*/}\" \"$output\"\n"
    ;

static const char script_dpkg_query[] =
    "#!/usr/bin/env bash\n"
    "# --show [--showformat=FORMAT] [NAME[:ARCH]...]: every package of the status when no name is given.\n"
    "set -euo pipefail\n"
    "shopt -u patsub_replacement 2> /dev/null || true\n"
    "format='${db:Status-Status} ${Package}:${Architecture} ${Version}\\n'\n"
    "names=()\n"
    "for argument in \"$@\"; do\n"
    "    case \"$argument\" in\n"
    "        --show) ;;\n"
    "        --showformat=*) format=${argument#*=} ;;\n"
    "        -*) echo \"dpkg-query stand-in: unexpected option $argument\" >&2; exit 2 ;;\n"
    "        *) names+=(\"$argument\") ;;\n"
    "    esac\n"
    "done\n"
    "found=false\n"
    "while read -r name arch version depends; do\n"
    "    if [ \"${#names[@]}\" -gt 0 ]; then\n"
    "        match=false\n"
    "        for wanted in \"${names[@]}\"; do\n"
    "            if [ \"${wanted%%:*}\" = \"$name\" ] && { [[ \"$wanted\" != *:* ]] || [ \"${wanted#*:}\" = \"$arch\" ]; }; then\n"
    "                match=true\n"
    "            fi\n"
    "        done\n"
    "        [ \"$match\" = true ] || continue\n"
    "    fi\n"
    "    found=true\n"
    "    line=${format//'${db:Status-Status}'/installed}\n"
    "    line=${line//'${Package}'/$name}\n"
    "    line=${line//'${Architecture}'/$arch}\n"
    "    line=${line//'${Version}'/$version}\n"
    "    line=${line//'${Pre-Depends}'/}\n"
    "    line=${line//'${Depends}'/$depends}\n"
    "    printf '%b' \"$line\"\n"
    "done < \"$FIXTURE/status\"\n"
    "[ \"$found\" = true ] || [ \"${#names[@]}\" -eq 0 ] || { echo \"dpkg-query: no packages found matching ${names[*]}\" >&2; exit 1; }\n"
    ;

static const char script_apt_cache[] =
    "#!/usr/bin/env bash\n"
    "# madison NAME...: each version of NAME that the archive (FIXTURE/repository) has, as apt-cache prints them.\n"
    "set -euo pipefail\n"
    "printf '%s\\n' \"$*\" >> \"$FIXTURE/apt-cache-requests\"\n"
    "[ \"${1:-}\" = madison ] || { echo \"apt-cache stand-in: unexpected command ${1:-}\" >&2; exit 100; }\n"
    "shift\n"
    "for name in \"$@\"; do\n"
    "    find \"$FIXTURE/repository\" -name \"${name}_*.deb\" -print0 | while IFS= read -r -d '' deb; do\n"
    "        read -r package version architecture <<< \"$(dpkg-deb --show --showformat='${Package} ${Version} ${Architecture}' \"$deb\")\"\n"
    "        printf '%10s | %s | file:%s fixture/main %s Packages\\n' \"$package\" \"$version\" \"$FIXTURE/repository\" \"$architecture\"\n"
    "    done\n"
    "done\n"
    ;

static const char script_apt_get[] =
    "#!/usr/bin/env bash\n"
    "set -euo pipefail\n"
    "printf '%s\\n' \"$*\" >> \"$FIXTURE/apt-requests\"\n"
    "command='' simulate=false download_only=false no_download=false allow_downgrades=false archives='' lists='' config='' arguments=()\n"
    "while [ $# -gt 0 ]; do\n"
    "    case \"$1\" in\n"
    "        -o) case \"$2\" in Dir::Cache::archives=*) archives=${2#*=} ;; Dir::State::Lists=*) lists=${2#*=} ;; esac; shift ;;\n"
    "        -c) config=$2; shift ;;\n"
    "        --simulate) simulate=true ;;\n"
    "        --download-only) download_only=true ;;\n"
    "        --no-download) no_download=true ;;\n"
    "        --allow-downgrades) allow_downgrades=true ;;\n"
    "        --yes|--no-install-recommends|--no-remove) ;;\n"
    "        update|install|download) command=$1 ;;\n"
    "        -*) echo \"apt-get stand-in: unexpected option $1\" >&2; exit 100 ;;\n"
    "        *) arguments+=(\"$1\") ;;\n"
    "    esac\n"
    "    shift\n"
    "done\n"
    "status_version()\n"
    "{\n"
    "    awk -v name=\"$1\" '$1 == name { print $3 }' \"$FIXTURE/status\"\n"
    "}\n"
    "fail_count()\n"
    "{\n"
    "    local count\n"
    "    count=$(cat \"$FIXTURE/$1\" 2> /dev/null || echo 0)\n"
    "    if [ \"$count\" -gt 0 ]; then\n"
    "        echo $((count - 1)) > \"$FIXTURE/$1\"\n"
    "        echo \"apt-get stand-in: Temporary failure resolving 'archive.ubuntu.com'\" >&2\n"
    "        exit 100\n"
    "    fi\n"
    "}\n"
    "if [ \"$command\" = update ]; then\n"
    "    fail_count fail-update\n"
    "    exit 0\n"
    "fi\n"
    "if [ \"$command\" = download ]; then\n"
    "    for argument in \"${arguments[@]}\"; do\n"
    "        deb=$(find \"$FIXTURE/repository\" -name \"${argument%%=*}_${argument#*=}_*.deb\" -print -quit)\n"
    "        [ -n \"$deb\" ] || { echo \"E: Can't find a source to download version '${argument#*=}' of '${argument%%=*}'\" >&2; exit 100; }\n"
    "        cp \"$deb\" .\n"
    "    done\n"
    "    exit 0\n"
    "fi\n"
    "[ \"$command\" = install ] || { echo 'apt-get stand-in: no command' >&2; exit 100; }\n"
    "if [ \"$download_only\" = true ]; then\n"
    "    fail_count fail-download\n"
    "    [ -d \"$archives/partial\" ] || { echo 'apt-get stand-in: no partial directory' >&2; exit 100; }\n"
    "    # The closure: each requested package, and its dependencies, that the image lacks or has older.\n"
    "    declare -A seen=()\n"
    "    queue=(\"${arguments[@]}\")\n"
    "    while [ \"${#queue[@]}\" -gt 0 ]; do\n"
    "        name=${queue[0]}\n"
    "        queue=(\"${queue[@]:1}\")\n"
    "        [ -z \"${seen[$name]:-}\" ] || continue\n"
    "        seen[$name]=1\n"
    "        deb=$(find \"$FIXTURE/repository\" -name \"${name}_*.deb\" -print -quit)\n"
    "        installed=$(status_version \"$name\")\n"
    "        if [ -z \"$deb\" ]; then\n"
    "            [ -n \"$installed\" ] || { echo \"apt-get stand-in: unable to locate $name\" >&2; exit 100; }\n"
    "            continue\n"
    "        fi\n"
    "        version=$(dpkg-deb --show --showformat='${Version}' \"$deb\")\n"
    "        if [ -n \"$installed\" ] && dpkg --compare-versions \"$installed\" ge \"$version\"; then\n"
    "            continue\n"
    "        fi\n"
    "        cp \"$deb\" \"$archives/\"\n"
    "        for dependency in $(dpkg-deb --show --showformat='${Depends}' \"$deb\" | tr ',' '\\n' | sed 's/(.*)//; s/[[:space:]]//g'); do\n"
    "            queue+=(\"$dependency\")\n"
    "        done\n"
    "    done\n"
    "    exit 0\n"
    "fi\n"
    "# An install of .debs by path: no download, no package lists, and every dependency installed or among them.\n"
    "[ \"$no_download\" = true ] || { echo 'apt-get stand-in: a consumer install must not download' >&2; exit 100; }\n"
    "# Without the image's post-dpkg hooks (PackageKit's gdbus call and needrestart).\n"
    "[ -n \"$config\" ] && grep -Fxq '#clear DPkg::Post-Invoke;' \"$config\" || { echo \"apt-get stand-in: an install that keeps the image's DPkg::Post-Invoke hooks\" >&2; exit 100; }\n"
    "[ -d \"$lists\" ] && [ -z \"$(find \"$lists\" -mindepth 1 ! -name partial -print -quit)\" ] || { echo 'apt-get stand-in: package lists in use' >&2; exit 100; }\n"
    "declare -A versions=()\n"
    "for deb in \"${arguments[@]}\"; do\n"
    "    [[ \"$deb\" = /* && -f \"$deb\" ]] || { echo \"apt-get stand-in: no such file $deb\" >&2; exit 100; }\n"
    "    [ \"$(dirname \"$deb\")\" = \"$archives\" ] || [ \"$simulate\" = true ] || { echo \"E: Internal Error, Pathname to install is not absolute\" >&2; exit 100; }\n"
    "    read -r name version <<< \"$(dpkg-deb --show --showformat='${Package} ${Version}' \"$deb\")\"\n"
    "    versions[$name]=$version\n"
    "    installed=$(status_version \"$name\")\n"
    "    if [ -n \"$installed\" ] && dpkg --compare-versions \"$version\" lt \"$installed\" && [ \"$allow_downgrades\" = false ]; then\n"
    "        echo 'E: Packages were downgraded and -y was used without --allow-downgrades.' >&2\n"
    "        exit 100\n"
    "    fi\n"
    "done\n"
    "# An installed package that one of them would no longer satisfy (a version it depends on exactly, at least or below)\n"
    "# would have to go, which --no-remove refuses.\n"
    "while read -r name _ _ depends; do\n"
    "    [ -z \"${versions[$name]:-}\" ] || continue\n"
    "    while read -r dependency; do\n"
    "        if [[ \"$dependency\" =~ ^[[:space:]]*([^[:space:]\\(]+)[[:space:]]*\\((<<|<=|=|>=|>>)[[:space:]]*([^\\)]*)\\) ]] && [ -n \"${versions[${BASH_REMATCH[1]}]:-}\" ]; then\n"
    "            dpkg --compare-versions \"${versions[${BASH_REMATCH[1]}]}\" \"${BASH_REMATCH[2]}\" \"${BASH_REMATCH[3]}\" || { echo \"apt-get stand-in: the installed $name depends on $dependency\" >&2; exit 100; }\n"
    "        fi\n"
    "    done < <(tr ',' '\\n' <<< \"$depends\")\n"
    "done < \"$FIXTURE/status\"\n"
    "for deb in \"${arguments[@]}\"; do\n"
    "    while read -r dependency; do\n"
    "        [ -n \"$dependency\" ] || continue\n"
    "        name=${dependency%%(*}\n"
    "        name=${name//[[:space:]]/}\n"
    "        have=${versions[$name]:-$(status_version \"$name\")}\n"
    "        [ -n \"$have\" ] || { echo \"apt-get stand-in: $(basename \"$deb\") depends on $name, which is not installable\" >&2; exit 100; }\n"
    "        if [[ \"$dependency\" =~ \\((<<|<=|=|>=|>>)[[:space:]]*([^\\)]*)\\) ]]; then\n"
    "            dpkg --compare-versions \"$have\" \"${BASH_REMATCH[1]}\" \"${BASH_REMATCH[2]}\" || { echo \"apt-get stand-in: unmet $dependency\" >&2; exit 100; }\n"
    "        fi\n"
    "    done < <(dpkg-deb --show --showformat='${Depends}\\n' \"$deb\" | tr ',' '\\n')\n"
    "done\n"
    "[ \"$simulate\" = false ] || exit 0\n"
    "for deb in \"${arguments[@]}\"; do\n"
    "    read -r name version architecture <<< \"$(dpkg-deb --show --showformat='${Package} ${Version} ${Architecture}' \"$deb\")\"\n"
    "    depends=$(dpkg-deb --show --showformat='${Depends}' \"$deb\")\n"
    "    awk -v name=\"$name\" '$1 != name' \"$FIXTURE/status\" > \"$FIXTURE/status.new\"\n"
    "    printf '%s %s %s%s\\n' \"$name\" \"$architecture\" \"$version\" \"${depends:+ $depends}\" >> \"$FIXTURE/status.new\"\n"
    "    mv \"$FIXTURE/status.new\" \"$FIXTURE/status\"\n"
    "done\n"
    "mkdir -p \"$archives/partial\"\n"
    ": > \"$archives/lock\"\n"
    ;

static void make_deb(const char* name, const char* version, const char* architecture, const char* depends)
{
    char directory[PATH_MAX];
    char debian[PATH_MAX];
    char control[PATH_MAX];
    char output[PATH_MAX];
    snprintf(directory, sizeof(directory), "%s/debs/%s", work, name);
    snprintf(debian, sizeof(debian), "%s/DEBIAN", directory);
    snprintf(control, sizeof(control), "%s/control", debian);
    snprintf(output, sizeof(output), "%s/%s_%s_%s.deb", repository, name, version, architecture);
    if (run("mkdir -p '%s'", debian) != 0)
    {
        fail("cannot create DEBIAN directory for %s", name);
    }
    char* text = NULL;
    if (depends != NULL && depends[0] != 0)
    {
        if (asprintf(&text,
            "Package: %s\nVersion: %s\nArchitecture: %s\nMaintainer: fixture <fixture@example.com>\nDepends: %s\nDescription: fixture\n",
            name, version, architecture, depends) < 0)
        {
            fail("out of memory");
        }
    }
    else if (asprintf(&text,
        "Package: %s\nVersion: %s\nArchitecture: %s\nMaintainer: fixture <fixture@example.com>\nDescription: fixture\n",
        name, version, architecture) < 0)
    {
        fail("out of memory");
    }
    write_file(control, text);
    free(text);
    if (run("dpkg-deb --root-owner-group --build '%s' '%s' > /dev/null", directory, output) != 0)
    {
        fail("cannot build %s", output);
    }
}

static void write_pinned_status(FILE* file, const char* version)
{
    fprintf(file, "libpinned %s %s\n", native_arch, version);
    fprintf(file, "pinner %s %s libpinned (= %s)\n", native_arch, version, version);
}

static void write_floor_status(FILE* file, const char* version)
{
    fprintf(file, "libfloor %s %s libfloor-common (>= %s)\n", native_arch, version, version);
    fprintf(file, "libfloor-common %s %s\n", native_arch, version);
}

static void write_base_status(FILE* file)
{
    const char* names[] = {
        "gcc", "g++", "binutils", "libc6-dev", "libzstd-dev", "libxml2-dev", "zlib1g-dev",
        "pkg-config", "libfreetype-dev", "libx11-dev", "libxext-dev", "libxfixes-dev",
        "libxrandr-dev", "libgl-dev", "libegl-dev"
    };
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i += 1)
    {
        fprintf(file, "%s %s 1.0\n", names[i], native_arch);
    }
    fprintf(file, "zstd %s 1.0\n", native_arch);
    fprintf(file, "libimage %s 1.0\n", native_arch);
}

static FILE* open_status(const char* path)
{
    FILE* file = fopen(path, "wb");
    if (file == NULL)
    {
        fail("cannot write %s", path);
    }
    return file;
}

static void write_image_status(const char* path)
{
    FILE* file = open_status(path);
    write_base_status(file);
    write_pinned_status(file, "1.0");
    write_floor_status(file, "1.2");
    fclose(file);
}

static void write_moved_status(const char* path, const char* version)
{
    FILE* file = open_status(path);
    write_base_status(file);
    write_floor_status(file, "1.2");
    write_pinned_status(file, version);
    fclose(file);
}

static void write_floor_moved_status(const char* path, const char* version)
{
    FILE* file = open_status(path);
    write_base_status(file);
    write_pinned_status(file, "1.0");
    write_floor_status(file, version);
    fclose(file);
}

static void write_newer_image_status(const char* path)
{
    FILE* file = open_status(path);
    const char* names[] = { "gcc", "g++", "binutils", "libc6-dev", "libzstd-dev", "libxml2-dev", "zlib1g-dev" };
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i += 1)
    {
        fprintf(file, "%s %s 1.0\n", names[i], native_arch);
    }
    fprintf(file, "libimage %s 1.0\n", native_arch);
    write_floor_status(file, "1.3");
    fprintf(file, "floorer %s 1.0 libfloor (>= 1.3)\n", native_arch);
    fprintf(file, "zstd %s 1.2\n", native_arch);
    write_pinned_status(file, "1.1");
    fclose(file);
}

static bool installed_at(const char* name, const char* version)
{
    char* data = slurp(status_path);
    bool found = false;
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
            char package[256];
            char arch[256];
            char ver[256];
            if (sscanf(at, "%255s %255s %255s", package, arch, ver) == 3 &&
                strcmp(package, name) == 0 && strcmp(ver, version) == 0)
            {
                found = true;
            }
            if (newline == NULL)
            {
                break;
            }
            at = newline + 1;
        }
    }
    free(data);
    return found;
}

static int run_offline(const char* env_prefix, const char* arguments, const char* stdout_path, const char* stderr_path)
{
    return run("%s '%s' %s > '%s' 2> '%s'", env_prefix != NULL ? env_prefix : "",
               offline_tool, arguments,
               stdout_path != NULL ? stdout_path : "/dev/null",
               stderr_path != NULL ? stderr_path : "/dev/null");
}

static size_t requests(const char* name)
{
    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%s/%s", work, name);
    return count_nonempty_lines(path);
}

static void reset_requests(void)
{
    run("rm -f '%s/apt-requests' '%s/apt-cache-requests' '%s/curl-requests'", work, work, work);
}

static void hide_sources(void)
{
    if (run("mv '%s' '%s.hidden'", repository, repository) != 0)
    {
        fail("cannot hide repository");
    }
}

static void restore_sources(void)
{
    if (run("mv '%s.hidden' '%s'", repository, repository) != 0)
    {
        fail("cannot restore repository");
    }
}

static void copytree_regular(const char* source, const char* destination);

static bool copy_binary_file(const char* from, const char* to)
{
    FILE* input = fopen(from, "rb");
    FILE* output = input != NULL ? fopen(to, "wb") : NULL;
    bool ok = output != NULL;
    char buffer[65536];
    while (ok)
    {
        size_t got = fread(buffer, 1, sizeof(buffer), input);
        if (got == 0)
        {
            ok = ferror(input) == 0;
            break;
        }
        if (fwrite(buffer, 1, got, output) != got)
        {
            ok = false;
        }
    }
    if (output != NULL && fclose(output) != 0)
    {
        ok = false;
    }
    if (input != NULL && fclose(input) != 0)
    {
        ok = false;
    }
    return ok;
}

static void copy_entries(const char* source, const char* destination)
{
    DIR* directory = opendir(source);
    if (directory == NULL)
    {
        fail("cannot open %s", source);
    }
    struct dirent* entry = readdir(directory);
    while (entry != NULL)
    {
        if (strcmp(entry->d_name, ".") != 0 && strcmp(entry->d_name, "..") != 0)
        {
            char from[PATH_MAX];
            char to[PATH_MAX];
            snprintf(from, sizeof(from), "%s/%s", source, entry->d_name);
            snprintf(to, sizeof(to), "%s/%s", destination, entry->d_name);
            struct stat info;
            if (lstat(from, &info) == 0)
            {
                if (S_ISDIR(info.st_mode))
                {
                    if (run("mkdir -p '%s'", to) != 0)
                    {
                        fail("cannot create %s", to);
                    }
                    copytree_regular(from, to);
                }
                else if (S_ISREG(info.st_mode))
                {
                    if (!copy_binary_file(from, to) || chmod(to, 0644) != 0)
                    {
                        fail("cannot copy %s", from);
                    }
                }
            }
        }
        entry = readdir(directory);
    }
    closedir(directory);
}

static void copytree_regular(const char* source, const char* destination)
{
    if (run("mkdir -p '%s'", destination) != 0)
    {
        fail("cannot create %s", destination);
    }
    copy_entries(source, destination);
}

static void consume(void)
{
    char consumer[PATH_MAX];
    char prepared[PATH_MAX];
    snprintf(consumer, sizeof(consumer), "%s/consumer", work);
    snprintf(prepared, sizeof(prepared), "%s/prepared", work);
    if (run("rm -rf -- '%s'", consumer) != 0)
    {
        fail("cannot clear consumer");
    }
    copytree_regular(prepared, consumer);
}

static bool directory_single_entry(const char* path, const char* wanted)
{
    DIR* directory = opendir(path);
    bool found = false;
    bool single = directory != NULL;
    if (directory != NULL)
    {
        struct dirent* entry = readdir(directory);
        while (entry != NULL)
        {
            if (strcmp(entry->d_name, ".") != 0 && strcmp(entry->d_name, "..") != 0)
            {
                if (found || strcmp(entry->d_name, wanted) != 0)
                {
                    single = false;
                }
                found = true;
            }
            entry = readdir(directory);
        }
        closedir(directory);
    }
    return single && found;
}

static void check_manifest_expr(const char* expression, const char* message)
{
    consume();
    char manifest[PATH_MAX];
    snprintf(manifest, sizeof(manifest), "%s/consumer/apt/MANIFEST", work);
    if (run("sed -i '%s' '%s'", expression, manifest) != 0)
    {
        fail("cannot mutate manifest for %s", message);
    }
    char arguments[PATH_MAX * 2];
    snprintf(arguments, sizeof(arguments), "verify '%s/consumer'", work);
    if (run_offline(NULL, arguments, NULL, log_path) == 0)
    {
        fail("accepted: %s", message);
    }
}

static void remove_file(const char* path)
{
    if (unlink(path) != 0)
    {
        fail("cannot remove %s", path);
    }
}


static bool has_directory_entry_prefix(const char* path, const char* prefix)
{
    DIR* directory = opendir(path);
    bool found = false;
    if (directory != NULL)
    {
        size_t length = strlen(prefix);
        struct dirent* entry = readdir(directory);
        while (entry != NULL && !found)
        {
            found = strncmp(entry->d_name, prefix, length) == 0;
            entry = readdir(directory);
        }
        closedir(directory);
    }
    return found;
}

static char* trimmed(char* text)
{
    if (text != NULL)
    {
        text[strcspn(text, "\n")] = 0;
    }
    return text;
}

static const char wavefront_setup_script[] =
    "#!/usr/bin/env bash\n"
    "set -euo pipefail\n"
    "work=$1\n"
    "mkdir -p \"$work/src/buster/tools/ci\" \"$work/src/buster/tools/dev/performance\" \"$work/upstream\" \"$work/sources\" \"$work/corpus-tree\" \"$work/lua-tree/lua-5.4.8/src\"\n"
    "cp $(\"$work/src/buster/tools/ci/hosted-offline\" key-files) \"$work/src/buster/tools/ci/\"\n"
    "cp src/buster/tools/dev/performance/core.c \"$work/src/buster/tools/dev/performance/core.c\"\n"
    // The corpus's layout with a file or two a directory, and its pins in the copied fetcher moved to this tree's.
    "fetcher=\"$work/src/buster/tools/ci/fetch-pinned.c\"\n"
    "repin()\n"
    "{\n"
    "    local digest\n"
    "    digest=$(sha256sum \"$2\" | cut -c 1-64)\n"
    "    grep -qF \"$1\" \"$fetcher\"\n"
    "    sed -i \"s|$1|$digest|\" \"$fetcher\"\n"
    "}\n"
    "corpus=\"$work/corpus-tree\"\n"
    "mkdir -p \"$corpus\"/{headers/usr/include,libc/src,sqlite,musl-generated,manifests,provenance}\n"
    "printf 'int x;\\n' | tee \"$corpus/headers/usr/include/a.h\" \"$corpus/libc/src/a.c\" \"$corpus/sqlite/a.c\" \"$corpus/musl-generated/a.h\" > /dev/null\n"
    "printf 'int y;\\n' > \"$corpus/libc/src/with a space.c\"\n"
    "printf '#define A 1\\n' > \"$corpus/provenance/gnu17-pinned-predefines.txt\"\n"
    "printf 'historical paths\\n' > \"$corpus/MANIFESTS.sha256\"\n"
    "for entry in headers/usr:headers headers:headers-bundle libc:libc sqlite:sqlite musl-generated:musl-generated; do\n"
    "    (cd \"$corpus/${entry%:*}\" && find . -type f -print0 | sort -z | xargs -0 sha256sum) > \"$corpus/manifests/${entry#*:}.sha256\"\n"
    "done\n"
    "repin 391e729af6587355050881752558e790299cfe638c7dc7803bd028a8535ebcbd \"$corpus/MANIFESTS.sha256\"\n"
    "repin 8e6e646951cbd08c07bbc76ff46d6796a83a58e9b1c4959278b60193718cd10c \"$corpus/manifests/headers.sha256\"\n"
    "repin e307b836448ef20e603a617a4b5023831c72ff5f307f614c50f4f8833088717c \"$corpus/manifests/headers-bundle.sha256\"\n"
    "repin 9179b7ad7db7366d12a214b562e478ac703e7ec0376f38f4516756bcf7ee0047 \"$corpus/manifests/sqlite.sha256\"\n"
    "repin bf593a94954f3ed9431dd12e60233ec0229f7226a1fc270a701614a20f86baeb \"$corpus/manifests/libc.sha256\"\n"
    "repin 89dbe35f0324cf08d0cb9cf31ecf15092fc20783a9e470e80e5f41b1d48251d3 \"$corpus/manifests/musl-generated.sha256\"\n"
    "repin a39036d8215977b5a205f7fd3c4e7dfe6576b58eaa76a7bb0b0e214a164e8d33 \"$corpus/provenance/gnu17-pinned-predefines.txt\"\n"
    "tar -cf \"$work/upstream/corpus.tar\" -C \"$corpus\" .\n"
    "sha256sum \"$work/upstream/corpus.tar\" | cut -c 1-64 > \"$work/corpus-digest\"\n"
    "repin ceb39bf938cd7a7469bbb53646c3318d0cbfdac4d37b6d05b183c4fd0b9898c2 \"$work/upstream/corpus.tar\"\n"
    "sed -i 's|https://github.com/buster14a/buster-performance/releases/download/ci-corpora-preprocessor-391e729af658/|https://fixture.invalid/|; s|preprocessor-391e729af658-ci.tar.zst|corpus.tar|' \"$fetcher\"\n"
    "printf 'int lua_fixture;\\n' > \"$work/lua-tree/lua-5.4.8/src/lua.c\"\n"
    "tar -czf \"$work/upstream/lua-5.4.8.tar.gz\" -C \"$work/lua-tree\" lua-5.4.8\n"
    "sha256sum \"$work/upstream/lua-5.4.8.tar.gz\" | cut -c 1-64 > \"$work/lua-digest\"\n"
    "repin 4f18ddae154e793e46eeab727c59ef1c0c0c2b744e7b94219710d76f530629ae \"$work/upstream/lua-5.4.8.tar.gz\"\n"
    "sed -i 's|https://www.lua.org/ftp/lua-5.4.8.tar.gz|https://fixture.invalid/lua-5.4.8.tar.gz|' \"$fetcher\"\n"
    "git_upstream()\n"
    "{\n"
    "    local directory=$1 file\n"
    "    shift\n"
    "    git init -q -b main \"$directory\"\n"
    "    for file in \"$@\"; do\n"
    "        mkdir -p \"$directory/$(dirname \"$file\")\"\n"
    "        printf 'int unit;\\n' > \"$directory/$file\"\n"
    "    done\n"
    "    git -C \"$directory\" add -A\n"
    "    git -C \"$directory\" -c user.name=t -c user.email=t@example.com commit -q -m tree\n"
    "    git -C \"$directory\" config uploadpack.allowAnySHA1InWant true\n"
    "}\n"
    "mapfile -t suite_files < <(for n in $(seq -w 1 220); do printf 'tests/single-exec/00%s.c\\n' \"$n\"; done)\n"
    "git_upstream \"$work/sources/c-testsuite\" \"${suite_files[@]}\"\n"
    "git_upstream \"$work/sources/raddebugger\" src/raddbg/raddbg_main.c src/radbin/radbin_main.c src/raddbg_server/raddbg_server_main.c src/linker/lnk.c src/metagen/metagen_main.c src/third_party/blake3/blake3_avx512_x86-64_unix.S\n"
    "git -C \"$work/sources/c-testsuite\" rev-parse HEAD > \"$work/ct-commit\"\n"
    "git -C \"$work/sources/raddebugger\" rev-parse HEAD > \"$work/rad-commit\"\n"
    "for library in zlib libpng pcre2; do\n"
    "    git_upstream \"$work/sources/$library\" \"$library.c\"\n"
    "    git -C \"$work/sources/$library\" rev-parse HEAD > \"$work/$library-commit\"\n"
    "done\n"
    ;

#define SEED_WORKFLOW ".github/workflows/prepare-hosted-tools.yml"

typedef struct PathList PathList;
struct PathList
{
    char items[32][256];
    size_t count;
};

static bool path_list_has(const PathList* list, const char* path)
{
    bool found = false;
    for (size_t i = 0; i < list->count && !found; i += 1)
    {
        found = strcmp(list->items[i], path) == 0;
    }
    return found;
}

static void path_list_add(PathList* list, const char* text, size_t length)
{
    char path[sizeof(list->items[0])];
    if (length == 0 || length >= sizeof(path))
    {
        fail("a cache key's path has %zu bytes", length);
    }
    memcpy(path, text, length);
    path[length] = 0;
    if (!path_list_has(list, path))
    {
        if (list->count == sizeof(list->items) / sizeof(list->items[0]))
        {
            fail("more than %zu files decide the cache keys", list->count);
        }
        memcpy(list->items[list->count], path, length + 1);
        list->count += 1;
    }
}

// The path that `line`, an entry of the push trigger's list, names; NULL for another line.
static const char* seed_trigger_entry(const char* line)
{
    static const char start[] = "      - ";
    return strncmp(line, start, sizeof(start) - 1) == 0 ? line + sizeof(start) - 1 : NULL;
}

// What is wrong with the seeding workflow's push trigger, or NULL. It is for main alone and its paths are the files that
// decide a cache's key, each of them and no other: the workflow, which spells the keys, every file its keys' hashFiles
// names, and hosted-offline.c's `key-files`. Every condition that lets the daily run through lets the push through, so
// that both fill the same caches. It reads the workflow's own spelling and is no YAML parser.
static char* seed_trigger_problem(const char* workflow, const char* key_files)
{
    PathList decide = { 0 };
    PathList listed = { 0 };
    path_list_add(&decide, SEED_WORKFLOW, strlen(SEED_WORKFLOW));
    for (const char* line = key_files; *line != 0; line += strspn(line, "\n"))
    {
        const size_t length = strcspn(line, "\n");
        path_list_add(&decide, line, length);
        line += length;
    }
    char* problem = NULL;
    bool in_triggers = false;
    bool in_push = false;
    bool in_paths = false;
    size_t pushes = 0;
    size_t branches = 0;
    char* copy = format_alloc("%s", workflow);
    char* rest = copy;
    for (char* line = strsep(&rest, "\n"); line != NULL; line = strsep(&rest, "\n"))
    {
        const size_t indent = strspn(line, " ");
        if (line[indent] != 0 && line[indent] != '#')
        {
            in_triggers = indent == 0 ? strcmp(line, "on:") == 0 : in_triggers;
            in_push = indent == 0 ? false : indent == 2 ? in_triggers && strcmp(line, "  push:") == 0 : in_push;
            if (in_push && indent == 2)
            {
                pushes += 1;
            }
            else if (in_push && strcmp(line, "    branches: [main]") == 0)
            {
                branches += 1;
                in_paths = false;
            }
            else if (in_push && strcmp(line, "    paths:") == 0)
            {
                in_paths = true;
            }
            else if (in_push && in_paths && seed_trigger_entry(line) != NULL)
            {
                path_list_add(&listed, seed_trigger_entry(line), strlen(seed_trigger_entry(line)));
            }
            else if (in_push && problem == NULL)
            {
                problem = format_alloc("its push trigger has '%s'", line + indent);
            }
            for (char* hash = strstr(line, "hashFiles("); hash != NULL; hash = strstr(hash, "hashFiles("))
            {
                char* end = hash + strcspn(hash, ")");
                for (char* quote = strchr(hash, '\''); quote != NULL && quote < end; quote = strchr(quote, '\''))
                {
                    const size_t length = strcspn(quote + 1, "'");
                    path_list_add(&decide, quote + 1, length);
                    quote += length + 1 + (quote[length + 1] != 0);
                }
                hash = end;
            }
            if (problem == NULL && strstr(line, "github.event_name == 'schedule'") != NULL && strstr(line, "github.event_name == 'push'") == NULL)
            {
                problem = format_alloc("a condition lets the daily run through and not the push: %s", line + indent);
            }
        }
    }
    free(copy);
    if (problem == NULL && (pushes != 1 || branches != 1))
    {
        problem = format_alloc("it has %zu push triggers, for main alone %zu times", pushes, branches);
    }
    for (size_t i = 0; i < decide.count && problem == NULL; i += 1)
    {
        problem = path_list_has(&listed, decide.items[i]) ? NULL : format_alloc("its push trigger doesn't list %s, which decides a cache key", decide.items[i]);
    }
    for (size_t i = 0; i < listed.count && problem == NULL; i += 1)
    {
        problem = path_list_has(&decide, listed.items[i]) ? NULL : format_alloc("its push trigger lists %s, which decides no cache key", listed.items[i]);
    }
    return problem;
}

static void expect_seed_trigger_problem(const char* workflow, const char* key_files, const char* reason)
{
    char* problem = seed_trigger_problem(workflow, key_files);
    if (problem == NULL || strstr(problem, reason) == NULL)
    {
        fail("a planted fault in %s was reported as '%s', not '%s'", SEED_WORKFLOW, problem != NULL ? problem : "nothing", reason);
    }
    free(problem);
}

// `text` with its first `before` replaced.
static char* replaced(const char* text, const char* before, const char* after)
{
    const char* at = strstr(text, before);
    if (at == NULL)
    {
        fail("%s has no '%s' to change", SEED_WORKFLOW, before);
    }
    return format_alloc("%.*s%s%s", (int)(at - text), text, after, at + strlen(before));
}

static void check_seed_trigger(void)
{
    char* workflow = slurp(SEED_WORKFLOW);
    char* key_files = capture("'%s' key-files", offline_tool);
    if (workflow == NULL || key_files == NULL || key_files[0] == 0)
    {
        fail("cannot read %s or the files that decide the offline inputs' keys", SEED_WORKFLOW);
    }
    char* problem = seed_trigger_problem(workflow, key_files);
    if (problem != NULL)
    {
        fail("%s: %s", SEED_WORKFLOW, problem);
    }
    // Every listed path, left out: its own name has to be the reason.
    size_t entries = 0;
    for (const char* entry = strstr(workflow, "    paths:\n") + strlen("    paths:\n"); seed_trigger_entry(entry) != NULL; entry += strcspn(entry, "\n") + 1)
    {
        const int length = (int)strcspn(entry, "\n");
        char* before = format_alloc("%.*s\n", length, entry);
        char* changed = replaced(workflow, before, "");
        char* reason = format_alloc("doesn't list %.*s,", length - 8, entry + 8);
        expect_seed_trigger_problem(changed, key_files, reason);
        free(reason);
        free(changed);
        free(before);
        entries += 1;
    }
    if (entries < 5)
    {
        fail("the planted faults found %zu of the push trigger's paths", entries);
    }
    static const char* const faults[][3] = {
        { "'src/buster/tools/ci/hosted-release.c') }}", "'src/buster/tools/ci/hosted-release.c', 'src/new-list.h') }}", "doesn't list src/new-list.h," },
        { "    paths:\n", "    paths:\n      - docs/ci.md\n", "lists docs/ci.md, which decides no cache key" },
        { "    paths:\n", "    paths-ignore:\n", "has 'paths-ignore:'" },
        { "    branches: [main]\n", "", "for main alone 0 times" },
        { "    branches: [main]\n", "    branches: [main, 'nightly/**']\n", "has 'branches: [main, 'nightly/**']'" },
        { "  push:\n    branches: [main]\n", "  release:\n    branches: [main]\n", "it has 0 push triggers" },
        { "(github.event_name == 'push' || github.event_name == 'workflow_dispatch') &&", "github.event_name == 'workflow_dispatch' &&", "not the push: if: inputs.wavefront" },
        { "(github.event_name == 'push' || github.event_name == 'workflow_dispatch' || ", "(github.event_name == 'workflow_dispatch' || ", "not the push: if: github.ref" },
    };
    for (size_t i = 0; i < sizeof(faults) / sizeof(faults[0]); i += 1)
    {
        char* changed = replaced(workflow, faults[i][0], faults[i][1]);
        expect_seed_trigger_problem(changed, key_files, faults[i][2]);
        free(changed);
    }
    char* more_files = format_alloc("%s\nsrc/buster/tools/ci/new-pin.h\n", key_files);
    expect_seed_trigger_problem(workflow, more_files, "doesn't list src/buster/tools/ci/new-pin.h,");
    free(more_files);
    free(key_files);
    free(workflow);
}

int main(void)
{
    char template[] = "/tmp/hosted-offline.XXXXXX";
    if (mkdtemp(template) == NULL)
    {
        fail("cannot create temporary directory");
    }
    snprintf(work, sizeof(work), "%s", template);
    snprintf(offline_tool, sizeof(offline_tool), "%s/src/buster/tools/ci/hosted-offline", work);
    snprintf(repository, sizeof(repository), "%s/repository", work);
    snprintf(bundle, sizeof(bundle), "%s/bundle", work);
    snprintf(status_path, sizeof(status_path), "%s/status", work);
    snprintf(log_path, sizeof(log_path), "%s/log", work);
    snprintf(summary_path, sizeof(summary_path), "%s/summary", work);
    if (run("mkdir -p '%s/src/buster/tools/ci' '%s/bin' '%s/repository'", work, work, work) != 0)
    {
        fail("cannot create fixture directories");
    }
    if (run("clang -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing src/buster/tools/ci/hosted-offline.c -o '%s'", offline_tool) != 0)
    {
        fail("cannot compile hosted-offline.c");
    }
    check_seed_trigger();
    const char* packages = "gcc g++ binutils libc6-dev gdb zstd linux-perf libzstd-dev libxml2-dev zlib1g-dev";
    char* architecture = capture("dpkg --print-architecture");
    if (architecture == NULL)
    {
        fail("dpkg --print-architecture failed");
    }
    trimmed(architecture);
    if (architecture[0] == 0)
    {
        fail("dpkg --print-architecture printed nothing");
    }
    snprintf(native_arch, sizeof(native_arch), "%s", architecture);
    free(architecture);
    make_deb("gdb", "2.0", native_arch, "libgdbdep (>= 2.0), gdb-common (= 2.0)");
    make_deb("libgdbdep", "2.0", native_arch, NULL);
    make_deb("gdb-common", "2.0", "all", NULL);
    make_deb("linux-perf", "1:2.0", native_arch, "libfloor (>= 1.2), libperf (= 2.0)");
    make_deb("libperf", "2.0", native_arch, "libimage (>= 0.5), libpinned (= 1.0)");
    make_deb("zstd", "1.1", native_arch, NULL);
    make_deb("qemu-user", "1:8.2.2", native_arch, NULL);
    make_deb("csmith", "2.3.0", native_arch, NULL);
    make_deb("libcsmith-dev", "2.3.0", native_arch, NULL);
    make_deb("libpinned", "1.0", native_arch, NULL);
    make_deb("pinner", "1.0", native_arch, "libpinned (= 1.0)");
    make_deb("libimage", "1.0", native_arch, NULL);
    make_deb("libfloor", "1.0", native_arch, "libfloor-common (>= 1.0)");
    make_deb("libfloor-common", "1.0", native_arch, NULL);
    make_deb("libfloor", "1.2", native_arch, "libfloor-common (>= 1.2)");
    make_deb("libfloor-common", "1.2", native_arch, NULL);
    char tool_path[PATH_MAX];
    snprintf(tool_path, sizeof(tool_path), "%s/bin/sudo", work);
    if (!write_executable(tool_path, script_sudo))
    {
        fail("cannot write sudo stand-in");
    }
    snprintf(tool_path, sizeof(tool_path), "%s/bin/getent", work);
    if (!write_executable(tool_path, script_getent))
    {
        fail("cannot write getent stand-in");
    }
    snprintf(tool_path, sizeof(tool_path), "%s/bin/curl", work);
    if (!write_executable(tool_path, script_curl))
    {
        fail("cannot write curl stand-in");
    }
    snprintf(tool_path, sizeof(tool_path), "%s/bin/dpkg-query", work);
    if (!write_executable(tool_path, script_dpkg_query))
    {
        fail("cannot write dpkg-query stand-in");
    }
    snprintf(tool_path, sizeof(tool_path), "%s/bin/apt-cache", work);
    if (!write_executable(tool_path, script_apt_cache))
    {
        fail("cannot write apt-cache stand-in");
    }
    snprintf(tool_path, sizeof(tool_path), "%s/bin/apt-get", work);
    if (!write_executable(tool_path, script_apt_get))
    {
        fail("cannot write apt-get stand-in");
    }
    setenv("FIXTURE", work, 1);
    const char* old_path = getenv("PATH");
    char* path = NULL;
    if (asprintf(&path, "%s/bin:%s", work, old_path != NULL ? old_path : "/usr/bin:/bin") < 0)
    {
        fail("out of memory");
    }
    setenv("PATH", path, 1);
    free(path);
    setenv("BUSTER_HOSTED_RETRY_SECONDS", "0", 1);
    setenv("ImageOS", "ubuntu26", 1);
    setenv("ImageVersion", "20261101.1", 1);
    char hosts_path[PATH_MAX];
    snprintf(hosts_path, sizeof(hosts_path), "%s/hosts", work);
    setenv("BUSTER_HOSTED_HOSTS_FILE", hosts_path, 1);
    unsetenv("GITHUB_STEP_SUMMARY");
    unsetenv("GITHUB_ENV");
    char log_path_local[PATH_MAX];
    snprintf(log_path_local, sizeof(log_path_local), "%s/log", work);
    char summary[PATH_MAX];
    snprintf(summary, sizeof(summary), "%s/summary", work);
    char keys_path[PATH_MAX];
    char other_keys_path[PATH_MAX];
    snprintf(keys_path, sizeof(keys_path), "%s/keys", work);
    snprintf(other_keys_path, sizeof(other_keys_path), "%s/other-keys", work);
    write_image_status(status_path);
    if (run_offline(NULL, "keys", keys_path, NULL) != 0)
    {
        fail("keys failed");
    }
    expect_grep_exact(keys_path, "apt-key=hosted-apt-v3-ubuntu26-20261101.1-[0-9a-f]\\{16\\}", "unexpected apt key");
    if (count_nonempty_lines(keys_path) != 1)
    {
        fail("keys other than the apt bundle's");
    }
    char* keys_value = slurp(keys_path);
    trimmed(keys_value);
    if (run_offline("ImageVersion=20261108.2", "keys", other_keys_path, NULL) != 0)
    {
        fail("keys on another image failed");
    }
    char* moved_keys = slurp(other_keys_path);
    trimmed(moved_keys);
    if (strcmp(keys_value, moved_keys) == 0)
    {
        fail("the image did not change the apt key");
    }
    free(moved_keys);
    if (run_offline("ImageVersion=", "keys", NULL, NULL) == 0)
    {
        fail("keys without the runner image");
    }
    if (run_offline("ImageOS='a b'", "keys", NULL, NULL) == 0)
    {
        fail("keys with an unsafe image name");
    }
    char arguments[PATH_MAX * 2];
    snprintf(arguments, sizeof(arguments), "prepare '%s'", bundle);
    char fail_update[PATH_MAX];
    snprintf(fail_update, sizeof(fail_update), "%s/fail-update", work);
    write_file(fail_update, "2\n");
    reset_requests();
    if (run_offline(NULL, arguments, NULL, log_path_local) != 0)
    {
        fail("a cold preparation failed");
    }
    expect_grep(log_path_local, "input=apt source=network", "apt was not acquired");
    if (grep_count(log_path_local, "input=") != 1)
    {
        fail("a preparation acquired inputs other than the apt bundle");
    }
    expect_grep(log_path_local, "apt-get update failed with status 100 (attempt 2 of 3)", "the update was not retried");
    if (path_exists(hosts_path))
    {
        fail("a name that resolves was pinned");
    }
    char apt_requests[PATH_MAX];
    snprintf(apt_requests, sizeof(apt_requests), "%s/apt-requests", work);
    char apt_cache_requests[PATH_MAX];
    snprintf(apt_cache_requests, sizeof(apt_cache_requests), "%s/apt-cache-requests", work);
    char curl_requests[PATH_MAX];
    snprintf(curl_requests, sizeof(curl_requests), "%s/curl-requests", work);
    if (grep_count(apt_requests, "^-o Acquire::Retries=3 update$") != 3)
    {
        fail("the lists were not updated three times");
    }
    if (grep_count(apt_requests, "--download-only") != 1)
    {
        fail("the closure was not downloaded once");
    }
    if (grep_count(apt_requests, "--simulate") != 1)
    {
        fail("the closure was not checked offline");
    }
    if (requests("curl-requests") != 0)
    {
        fail("a preparation whose names resolve made a download");
    }
    if (!directory_single_entry(bundle, "apt"))
    {
        fail("the bundle holds more than its apt closure");
    }
    char manifest[PATH_MAX];
    snprintf(manifest, sizeof(manifest), "%s/apt/MANIFEST", bundle);
    expect_grep_exact(manifest, "format buster-hosted-apt 3", "the manifest has no format");
    char* pattern = format_alloc("runner ubuntu26 20261101.1 .* %s", native_arch);
    expect_grep_exact(manifest, pattern, "the manifest does not record the runner");
    free(pattern);
    pattern = format_alloc("request %s", packages);
    expect_grep_exact(manifest, pattern, "the manifest does not record the package list");
    free(pattern);
    const char* required_bundles[] = { "gdb", "libgdbdep", "linux-perf", "libperf", "zstd" };
    for (size_t i = 0; i < sizeof(required_bundles) / sizeof(required_bundles[0]); i += 1)
    {
        pattern = format_alloc("^bundle %s:%s ", required_bundles[i], native_arch);
        expect_grep(manifest, pattern, "the bundle lacks a required package");
        free(pattern);
    }
    expect_grep(log_path_local, "carrying libpinned=1.0: ", "the pinned image packages were not carried");
    expect_grep(log_path_local, "carrying pinner=1.0: ", "the pinned image packages were not carried");
    pattern = format_alloc("^bundle libpinned:%s 1.0 ", native_arch);
    expect_grep(manifest, pattern, "the bundle lacks the carried packages");
    free(pattern);
    pattern = format_alloc("^bundle pinner:%s 1.0 ", native_arch);
    expect_grep(manifest, pattern, "the bundle lacks the carried packages");
    free(pattern);
    expect_grep(log_path_local, "carrying libfloor=1.2: the closure needs at least this image's version of it, above the release's 1.0$",
                "the floors were not carried");
    expect_grep(log_path_local, "carrying libfloor-common=1.2: ", "the floors were not carried");
    pattern = format_alloc("^bundle libfloor:%s 1.2 ", native_arch);
    expect_grep(manifest, pattern, "the bundle lacks the floors");
    free(pattern);
    pattern = format_alloc("^bundle libfloor-common:%s 1.2 ", native_arch);
    expect_grep(manifest, pattern, "the bundle lacks the floors");
    free(pattern);
    if (grep_count(apt_requests, "^-o Acquire::Retries=3 download ") != 2)
    {
        fail("the carried packages were not downloaded once each");
    }
    expect_not_grep(manifest, "valgrind", "valgrind is still in the package list or the bundle");
    expect_grep(manifest, "^bundle gdb-common:all 2.0 [0-9a-f]\\{64\\} gdb-common_2.0_all.deb$", "the bundle lacks gdb-common");
    pattern = format_alloc("bundle linux-perf:%s 1:2.0 [0-9a-f]\\{64\\} linux-perf_1:2.0_%s.deb", native_arch, native_arch);
    expect_grep_exact(manifest, pattern, "linux-perf is not recorded as dpkg-deb reads it");
    free(pattern);
    const char* image_names[] = { "gcc", "g++", "binutils", "libc6-dev", "libzstd-dev", "libxml2-dev", "zlib1g-dev" };
    for (size_t i = 0; i < sizeof(image_names) / sizeof(image_names[0]); i += 1)
    {
        pattern = format_alloc("image %s:%s 1.0", image_names[i], native_arch);
        expect_grep_exact(manifest, pattern, "the image's package is not recorded");
        free(pattern);
    }
    expect_not_grep(manifest, "libimage", "a dependency the image satisfies was recorded");
    if (has_directory_entry_prefix(work, "bundle.apt."))
    {
        fail("the apt staging directory survived");
    }
    hide_sources();
    reset_requests();
    if (run_offline(NULL, arguments, NULL, log_path_local) != 0)
    {
        fail("a warm preparation failed");
    }
    expect_grep(log_path_local, "input=apt source=cache", "apt did not come from the cache");
    if (requests("apt-requests") != 0 || requests("apt-cache-requests") != 0 || requests("curl-requests") != 0)
    {
        fail("a warm preparation made a request");
    }
    restore_sources();
    char prepared[PATH_MAX];
    snprintf(prepared, sizeof(prepared), "%s/prepared", work);
    if (run("cp -a '%s' '%s'", bundle, prepared) != 0)
    {
        fail("cannot copy prepared bundle");
    }
    char consumer[PATH_MAX];
    snprintf(consumer, sizeof(consumer), "%s/consumer", work);
    char install_arguments[PATH_MAX * 2];
    char verify_arguments[PATH_MAX * 2];
    snprintf(install_arguments, sizeof(install_arguments), "apt-install '%s'", consumer);
    snprintf(verify_arguments, sizeof(verify_arguments), "verify '%s'", consumer);
    consume();
    reset_requests();
    setenv("GITHUB_STEP_SUMMARY", summary, 1);
    if (run_offline(NULL, verify_arguments, NULL, log_path_local) != 0)
    {
        fail("a consumer rejected the handoff");
    }
    char install_log[PATH_MAX];
    snprintf(install_log, sizeof(install_log), "%s/install.log", work);
    if (run_offline(NULL, install_arguments, install_log, log_path_local) != 0)
    {
        fail("the offline install failed");
    }
    expect_not_grep(log_path_local, "::warning", "the bundle's own image was warned about");
    if (requests("apt-requests") != 1 || !grep_any(apt_requests, 1, (const char* const[]){ "--no-download" }))
    {
        fail("the consumer did more than one offline install");
    }
    const char* installed_2[] = { "gdb", "libgdbdep", "gdb-common", "libperf" };
    for (size_t i = 0; i < 4; i += 1)
    {
        if (!installed_at(installed_2[i], "2.0"))
        {
            fail("%s was not installed", installed_2[i]);
        }
    }
    if (!installed_at("linux-perf", "1:2.0") || !installed_at("zstd", "1.1") ||
        !installed_at("libpinned", "1.0") || !installed_at("pinner", "1.0") ||
        !installed_at("libfloor", "1.2") || !installed_at("libfloor-common", "1.2"))
    {
        fail("the carried packages did not move on their own image");
    }
    if (requests("apt-cache-requests") != 0)
    {
        fail("a consumer read the package lists");
    }
    if (!grep_any(apt_requests, 1, (const char* const[]){ "--allow-downgrades --no-remove" }))
    {
        fail("the install would refuse a carried package's downgrade, or remove the image's packages");
    }
    pattern = format_alloc("| `zstd:%s` | `1.1` | the bundle (the image had 1.0) |", native_arch);
    expect_grep_exact(summary, pattern, "the summary does not show the upgraded zstd");
    free(pattern);
    pattern = format_alloc("| `libperf:%s` | `2.0` | the bundle |", native_arch);
    expect_grep_exact(summary, pattern, "the summary does not list the bundle's versions");
    free(pattern);
    pattern = format_alloc("| `gcc:%s` | `1.0` | the runner image |", native_arch);
    expect_grep_exact(summary, pattern, "the summary does not list the image's versions");
    free(pattern);
    if (requests("curl-requests") != 0)
    {
        fail("a consumer downloaded");
    }
    unsetenv("GITHUB_STEP_SUMMARY");
    consume();
    write_image_status(status_path);
    reset_requests();
    pattern = format_alloc("%s/consumer/apt/libperf_2.0_%s.deb", work, native_arch);
    remove_file(pattern);
    free(pattern);
    if (run_offline(NULL, install_arguments, NULL, log_path_local) == 0)
    {
        fail("a missing .deb was installed around");
    }
    pattern = format_alloc("libperf_2.0_%s.deb is missing", native_arch);
    expect_grep(log_path_local, pattern, "the missing .deb was not named");
    free(pattern);
    if (requests("apt-requests") != 0)
    {
        fail("apt-get ran without a complete bundle");
    }
    consume();
    pattern = format_alloc("%s/consumer/apt/stray.deb", work);
    write_file(pattern, "stray\n");
    free(pattern);
    if (run_offline(NULL, verify_arguments, NULL, log_path_local) == 0)
    {
        fail("an unlisted .deb was accepted");
    }
    expect_grep(log_path_local, "holds stray.deb, which its MANIFEST doesn't list", "the unlisted .deb was not named");
    consume();
    pattern = format_alloc("%s/consumer/apt/gdb_2.0_%s.deb", work, native_arch);
    FILE* gdb_file = fopen(pattern, "ab");
    if (gdb_file == NULL)
    {
        fail("cannot tamper gdb deb");
    }
    fputs("tampered\n", gdb_file);
    fclose(gdb_file);
    free(pattern);
    if (run_offline(NULL, verify_arguments, NULL, log_path_local) == 0)
    {
        fail("a tampered .deb was accepted");
    }
    pattern = format_alloc("gdb_2.0_%s.deb does not match its SHA-256", native_arch);
    expect_grep(log_path_local, pattern, "the tampered .deb was not named");
    free(pattern);
    char damaged[PATH_MAX];
    snprintf(damaged, sizeof(damaged), "%s/damaged", work);
    if (run("cp -a '%s' '%s'", prepared, damaged) != 0)
    {
        fail("cannot copy damaged bundle");
    }
    pattern = format_alloc("%s/apt/libperf_2.0_%s.deb", damaged, native_arch);
    remove_file(pattern);
    free(pattern);
    reset_requests();
    snprintf(arguments, sizeof(arguments), "prepare '%s'", damaged);
    if (run_offline(NULL, arguments, NULL, log_path_local) != 0)
    {
        fail("a damaged bundle was not repaired");
    }
    expect_grep(log_path_local, "input=apt source=network reason=.*libperf_2.0.* is missing", "the missing .deb was not the reason");
    char damaged_arguments[PATH_MAX * 2];
    snprintf(damaged_arguments, sizeof(damaged_arguments), "verify '%s'", damaged);
    if (run_offline(NULL, damaged_arguments, NULL, NULL) != 0)
    {
        fail("the repaired bundle does not check out");
    }
    char rolled[PATH_MAX];
    snprintf(rolled, sizeof(rolled), "%s/rolled", work);
    if (run("cp -a '%s' '%s'", prepared, rolled) != 0)
    {
        fail("cannot copy rolled bundle");
    }
    reset_requests();
    snprintf(arguments, sizeof(arguments), "prepare '%s'", rolled);
    if (run_offline("ImageVersion=20261108.2", arguments, NULL, log_path_local) != 0)
    {
        fail("a new image's preparation failed");
    }
    expect_grep(log_path_local, "input=apt source=network reason=it was resolved on runner image ubuntu26 20261101.1 ",
                "the image change was not the reason");
    char rolled_manifest[PATH_MAX];
    snprintf(rolled_manifest, sizeof(rolled_manifest), "%s/apt/MANIFEST", rolled);
    pattern = format_alloc("runner ubuntu26 20261108.2 .* %s", native_arch);
    expect_grep_exact(rolled_manifest, pattern, "the new image was not recorded");
    free(pattern);
    consume();
    write_image_status(status_path);
    pattern = format_alloc("gcc %s 1.0", native_arch);
    char* replacement = format_alloc("gcc %s 1.1", native_arch);
    replace_line(status_path, pattern, replacement);
    free(pattern);
    free(replacement);
    setenv("GITHUB_STEP_SUMMARY", summary, 1);
    truncate_file(summary);
    if (run_offline("ImageVersion=20261108.2", install_arguments, NULL, log_path_local) != 0)
    {
        fail("another image's consumer failed");
    }
    expect_grep(log_path_local, "::warning title=Offline hosted inputs::this runner's image (ubuntu26 20261108.2 .*) is not the one the apt bundle was resolved on",
                "the image change was not warned about");
    pattern = format_alloc("gcc:%s is the runner image's 1.1, not the recorded 1.0", native_arch);
    expect_grep(log_path_local, pattern, "the image's different gcc was not reported");
    free(pattern);
    pattern = format_alloc("| `gcc:%s` | `1.1` | the runner image (recorded 1.0) |", native_arch);
    expect_grep_exact(summary, pattern, "the summary does not show the difference");
    free(pattern);
    consume();
    write_image_status(status_path);
    remove_line_prefix(status_path, "libimage ");
    if (run_offline("ImageVersion=20261108.2", install_arguments, NULL, log_path_local) == 0)
    {
        fail("a closure that does not install on another image succeeded");
    }
    expect_grep(log_path_local, "resolved on runner image ubuntu26 20261101.1 .*, do not install on this one (ubuntu26 20261108.2 ",
                "the failure does not name both images");
    consume();
    write_image_status(status_path);
    pattern = format_alloc("gcc %s 1.0", native_arch);
    replacement = format_alloc("gcc %s 1.1", native_arch);
    replace_line(status_path, pattern, replacement);
    free(pattern);
    free(replacement);
    if (run_offline(NULL, install_arguments, NULL, log_path_local) == 0)
    {
        fail("the bundle's own image with another gcc was accepted");
    }
    pattern = format_alloc("gcc:%s is installed at 1.1, not at the recorded 1.0", native_arch);
    expect_grep(log_path_local, pattern, "the changed gcc was not named");
    free(pattern);
    const char* moved_versions[] = { "1.1", "0.9" };
    for (size_t i = 0; i < 2; i += 1)
    {
        consume();
        write_moved_status(status_path, moved_versions[i]);
        truncate_file(summary);
        if (run_offline("ImageVersion=20261108.2", install_arguments, NULL, log_path_local) != 0)
        {
            fail("an image with libpinned %s could not install the bundle", moved_versions[i]);
        }
        if (!installed_at("libpinned", "1.0") || !installed_at("pinner", "1.0") || !installed_at("libperf", "2.0"))
        {
            fail("the carried packages did not replace the image's %s", moved_versions[i]);
        }
        pattern = format_alloc("| `libpinned:%s` | `1.0` | the bundle (the image had %s) |", native_arch, moved_versions[i]);
        expect_grep_exact(summary, pattern, "the summary does not show the image's libpinned");
        free(pattern);
        pattern = format_alloc("| `pinner:%s` | `1.0` | the bundle (the image had %s) |", native_arch, moved_versions[i]);
        expect_grep_exact(summary, pattern, "the summary does not show the image's pinner");
        free(pattern);
    }
    consume();
    write_floor_moved_status(status_path, "1.0");
    truncate_file(summary);
    reset_requests();
    if (run_offline("ImageVersion=20261108.2", install_arguments, NULL, log_path_local) != 0)
    {
        fail("an older image could not install the floors");
    }
    if (!installed_at("libfloor", "1.2") || !installed_at("libfloor-common", "1.2") || !installed_at("linux-perf", "1:2.0"))
    {
        fail("the floors did not lift the older image's packages");
    }
    pattern = format_alloc("| `libfloor:%s` | `1.2` | the bundle (the image had 1.0) |", native_arch);
    expect_grep_exact(summary, pattern, "the summary does not show the lifted libfloor");
    free(pattern);
    if (requests("apt-cache-requests") != 0)
    {
        fail("a consumer read the package lists");
    }
    consume();
    char consumer_manifest[PATH_MAX];
    snprintf(consumer_manifest, sizeof(consumer_manifest), "%s/consumer/apt/MANIFEST", work);
    const char* floor_names[] = { "libfloor", "libfloor-common" };
    for (size_t i = 0; i < 2; i += 1)
    {
        pattern = format_alloc("%s/consumer/apt/%s_1.2_%s.deb", work, floor_names[i], native_arch);
        remove_file(pattern);
        free(pattern);
        char deletion[256];
        snprintf(deletion, sizeof(deletion), "/^bundle %s:/d", floor_names[i]);
        if (run("sed -i '%s' '%s'", deletion, consumer_manifest) != 0)
        {
            fail("cannot remove floor line from manifest");
        }
    }
    write_floor_moved_status(status_path, "1.0");
    if (run_offline("ImageVersion=20261108.2", install_arguments, NULL, log_path_local) == 0)
    {
        fail("a bundle without the floors installed on an image that lacks them");
    }
    expect_grep(log_path_local, "do not install on this one (ubuntu26 20261108.2 ", "the bundle without floors failed for another reason");
    expect_grep(log_path_local, "unmet libfloor (>= 1.2)", "the bundle without floors failed for another reason");
    consume();
    write_newer_image_status(status_path);
    truncate_file(summary);
    reset_requests();
    if (run_offline("ImageVersion=20261108.2", install_arguments, NULL, log_path_local) != 0)
    {
        fail("a newer image could not install the bundle");
    }
    if (!installed_at("libfloor", "1.3") || !installed_at("libfloor-common", "1.3") ||
        !installed_at("zstd", "1.2") || !installed_at("floorer", "1.0"))
    {
        fail("the bundle moved a newer image's packages down");
    }
    if (!installed_at("libpinned", "1.0") || !installed_at("pinner", "1.0") || !installed_at("linux-perf", "1:2.0"))
    {
        fail("the pinned packages did not move to the bundle's versions");
    }
    pattern = format_alloc("libfloor_1.2_%s.deb", native_arch);
    char* pattern2 = format_alloc("zstd_1.1_%s.deb", native_arch);
    const char* not_given[] = { pattern, pattern2 };
    if (grep_any(apt_requests, 2, not_given))
    {
        fail("apt was given what the newer image keeps");
    }
    free(pattern);
    free(pattern2);
    pattern = format_alloc("::warning title=Offline hosted inputs::libfloor:%s is the runner image's 1.3, newer than the bundle's 1.2, which the bundle accepts: it stays",
                           native_arch);
    expect_grep(log_path_local, pattern, "the kept libfloor was not warned about");
    free(pattern);
    pattern = format_alloc("| `zstd:%s` | `1.2` | the runner image (newer than the bundle's 1.1) |", native_arch);
    expect_grep_exact(summary, pattern, "the summary does not show the kept zstd");
    free(pattern);
    expect_grep_exact(summary, "3 of the runner image's own packages differ from the recorded versions.", "the summary does not count the kept packages");
    consume();
    write_image_status(status_path);
    pattern = format_alloc("zstd %s 1.0", native_arch);
    replacement = format_alloc("zstd %s 1.2", native_arch);
    replace_line(status_path, pattern, replacement);
    free(pattern);
    free(replacement);
    if (run_offline(NULL, install_arguments, NULL, log_path_local) == 0)
    {
        fail("the bundle's own image with a newer zstd was accepted");
    }
    pattern = format_alloc("zstd:%s is installed at 1.2, not at the recorded 1.1", native_arch);
    expect_grep(log_path_local, pattern, "the newer zstd was not named");
    free(pattern);
    consume();
    const char* pinned_names[] = { "libpinned", "pinner" };
    for (size_t i = 0; i < 2; i += 1)
    {
        pattern = format_alloc("%s/consumer/apt/%s_1.0_%s.deb", work, pinned_names[i], native_arch);
        remove_file(pattern);
        free(pattern);
        char deletion[256];
        snprintf(deletion, sizeof(deletion), "/^bundle %s:/d", pinned_names[i]);
        if (run("sed -i '%s' '%s'", deletion, consumer_manifest) != 0)
        {
            fail("cannot remove pinned line from manifest");
        }
    }
    char uncarried[PATH_MAX];
    snprintf(uncarried, sizeof(uncarried), "%s/uncarried", work);
    if (run("cp -a '%s' '%s'", consumer, uncarried) != 0)
    {
        fail("cannot copy uncarried bundle");
    }
    write_moved_status(status_path, "1.1");
    if (run_offline("ImageVersion=20261108.2", install_arguments, NULL, log_path_local) == 0)
    {
        fail("a bundle without the pinned packages installed on an image that moved them");
    }
    expect_grep(log_path_local, "do not install on this one (ubuntu26 20261108.2 ", "the uncarried bundle failed for another reason");
    unsetenv("GITHUB_STEP_SUMMARY");
    write_image_status(status_path);
    reset_requests();
    snprintf(arguments, sizeof(arguments), "prepare '%s'", uncarried);
    if (run_offline(NULL, arguments, NULL, log_path_local) != 0)
    {
        fail("an uncarried bundle was not repaired");
    }
    expect_grep(log_path_local, "input=apt source=network reason=it pins this image's libpinned=1.0 without carrying them",
                "the uncarried pin was not the reason");
    char uncarried_manifest[PATH_MAX];
    snprintf(uncarried_manifest, sizeof(uncarried_manifest), "%s/apt/MANIFEST", uncarried);
    pattern = format_alloc("^bundle libpinned:%s 1.0 ", native_arch);
    expect_grep(uncarried_manifest, pattern, "the repaired bundle does not carry the pinned packages");
    free(pattern);
    pattern = format_alloc("^bundle pinner:%s 1.0 ", native_arch);
    expect_grep(uncarried_manifest, pattern, "the repaired bundle does not carry the pinned packages");
    free(pattern);
    pattern = format_alloc("%s/libpinned_1.0_%s.deb", repository, native_arch);
    char hidden[PATH_MAX];
    snprintf(hidden, sizeof(hidden), "%s/libpinned.hidden", work);
    if (run("mv '%s' '%s'", pattern, hidden) != 0)
    {
        fail("cannot hide libpinned deb");
    }
    free(pattern);
    char uncarried_apt[PATH_MAX];
    snprintf(uncarried_apt, sizeof(uncarried_apt), "%s/apt", uncarried);
    if (run("rm -rf -- '%s'", uncarried_apt) != 0)
    {
        fail("cannot clear uncarried apt");
    }
    if (run_offline(NULL, arguments, NULL, log_path_local) == 0)
    {
        fail("a pinned package missing from the archive was not reported");
    }
    expect_grep(log_path_local, "apt-get download failed 3 times", "the failed download of the pinned package was not the reason");
    pattern = format_alloc("%s/libpinned_1.0_%s.deb", repository, native_arch);
    if (run("mv '%s' '%s'", hidden, pattern) != 0)
    {
        fail("cannot restore libpinned deb");
    }
    free(pattern);
    pattern = format_alloc("%s/libfloor_1.2_%s.deb", repository, native_arch);
    char floor_hidden[PATH_MAX];
    snprintf(floor_hidden, sizeof(floor_hidden), "%s/libfloor.hidden", work);
    if (run("mv '%s' '%s'", pattern, floor_hidden) != 0)
    {
        fail("cannot hide libfloor deb");
    }
    free(pattern);
    if (run("rm -rf -- '%s'", uncarried_apt) != 0)
    {
        fail("cannot clear uncarried apt again");
    }
    if (run_offline(NULL, arguments, NULL, log_path_local) != 0)
    {
        fail("a superseded floor failed the preparation");
    }
    pattern = format_alloc("::warning title=Offline hosted inputs::the closure needs at least this image's libfloor=1.2, above the release's 1.0, and the archive no longer has it",
                           native_arch);
    expect_grep(log_path_local, pattern, "the superseded floor was not warned about");
    free(pattern);
    expect_not_grep(uncarried_manifest, "^bundle libfloor:", "a floor the archive lacks was carried");
    expect_not_grep(uncarried_manifest, "^bundle libfloor-common:", "a floor the archive lacks was carried");
    pattern = format_alloc("%s/libfloor_1.2_%s.deb", repository, native_arch);
    if (run("mv '%s' '%s'", floor_hidden, pattern) != 0)
    {
        fail("cannot restore libfloor deb");
    }
    free(pattern);
    check_manifest_expr("s/^request gcc /request clang /", "another package list");
    expect_grep(log_path_local, "its package list is not setup-hosted.c's", "the package list was not the reason");
    check_manifest_expr("s/^\\(runner [^ ]* [^ ]* \\)[^ ]*/\\1 20.04/", "another release");
    expect_grep(log_path_local, "not for this runner's release and architecture", "the release was not the reason");
    check_manifest_expr("s/^format .*/format buster-hosted-apt 0/", "another format");
    check_manifest_expr("/^image gcc:/d", "a package without a version");
    expect_grep(log_path_local, "records no version of gcc", "the unrecorded gcc was not the reason");
    pattern = format_alloc("s/^bundle gdb:%s 2.0 [0-9a-f]*/bundle gdb:%s 2.0 xyz/", native_arch, native_arch);
    check_manifest_expr(pattern, "a malformed digest");
    free(pattern);
    check_manifest_expr("$a bundle gdb:amd64 2.0 0000000000000000000000000000000000000000000000000000000000000000 ../escape.deb",
                        "a path outside the bundle");
    check_manifest_expr("s/^image g++:/image gcc:/", "a package recorded twice");
    expect_grep(log_path_local, "records gcc:.* twice", "the duplicate was not the reason");
    check_manifest_expr("$a mirror x", "an unknown record");
    char absent[PATH_MAX];
    snprintf(absent, sizeof(absent), "%s/absent", work);
    snprintf(arguments, sizeof(arguments), "verify '%s'", absent);
    if (run_offline(NULL, arguments, NULL, NULL) == 0)
    {
        fail("a missing bundle was accepted");
    }
    if (run_offline(NULL, "prepare /", NULL, NULL) == 0)
    {
        fail("the root directory was prepared");
    }
    char unresolvable[PATH_MAX];
    snprintf(unresolvable, sizeof(unresolvable), "%s/unresolvable", work);
    write_file(unresolvable, "archive.ubuntu.com\n");
    reset_requests();
    snprintf(arguments, sizeof(arguments), "prepare '%s'", rolled);
    if (run_offline("ImageVersion=20261115.1", arguments, NULL, log_path_local) != 0)
    {
        fail("a preparation with an unresolvable archive failed");
    }
    expect_grep(log_path_local, "archive.ubuntu.com does not resolve here; pinned it to 192.0.2.7 through DNS over HTTPS",
                "the archive was not pinned");
    expect_grep_exact(hosts_path, "192.0.2.7 archive.ubuntu.com", "the pin is not in the hosts file");
    if (count_nonempty_lines(hosts_path) != 1)
    {
        fail("a name that resolves was pinned");
    }
    expect_grep(curl_requests, "cloudflare-dns.com/dns-query?name=archive.ubuntu.com&type=A", "the pin did not ask Cloudflare");
    char drill_hosts[PATH_MAX];
    snprintf(drill_hosts, sizeof(drill_hosts), "%s/drill-hosts", work);
    write_file(drill_hosts,
        "127.0.0.1 localhost\n# pinned\n192.0.2.7 archive.ubuntu.com mirror.example # pin\n198.51.100.1 GitHub.com\n");
    char hosts_down[PATH_MAX];
    snprintf(hosts_down, sizeof(hosts_down), "%s/hosts-down", work);
    if (run("clang -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing src/buster/tools/ci/hosts-down.c -o '%s'", hosts_down) != 0)
    {
        fail("the drill tool did not compile");
    }
    if (run("BUSTER_HOSTS_FILE='%s' '%s' archive.ubuntu.com github.com", drill_hosts, hosts_down) != 0)
    {
        fail("the drill could not edit its table");
    }
    char* drill_text = slurp(drill_hosts);
    const char* expected_drill =
        "127.0.0.1 localhost\n# pinned\n192.0.2.7 mirror.example # pin\n"
        "127.0.0.1 archive.ubuntu.com\n::1 archive.ubuntu.com\n127.0.0.1 github.com\n::1 github.com";
    if (drill_text != NULL)
    {
        size_t length = strlen(drill_text);
        while (length > 0 && drill_text[length - 1] == '\n')
        {
            drill_text[--length] = 0;
        }
    }
    if (drill_text == NULL || strcmp(drill_text, expected_drill) != 0)
    {
        fail("the drill left an earlier address for a host it took down");
    }
    free(drill_text);

    // The wavefront set (#5466): its own bundle, package list, keys, corpora and offline read.
    char setup_script[PATH_MAX];
    snprintf(setup_script, sizeof(setup_script), "%s/wavefront-setup.sh", work);
    if (!write_file(setup_script, wavefront_setup_script))
    {
        fail("cannot write wavefront setup script");
    }
    if (run("bash '%s' '%s'", setup_script, work) != 0)
    {
        fail("cannot set up the wavefront fixture");
    }
    char ct_commit_path[PATH_MAX];
    char rad_commit_path[PATH_MAX];
    char corpus_digest_path[PATH_MAX];
    char lua_digest_path[PATH_MAX];
    snprintf(ct_commit_path, sizeof(ct_commit_path), "%s/ct-commit", work);
    snprintf(rad_commit_path, sizeof(rad_commit_path), "%s/rad-commit", work);
    snprintf(corpus_digest_path, sizeof(corpus_digest_path), "%s/corpus-digest", work);
    snprintf(lua_digest_path, sizeof(lua_digest_path), "%s/lua-digest", work);
    char* ct_commit = trimmed(slurp(ct_commit_path));
    char* rad_commit = trimmed(slurp(rad_commit_path));
    char* corpus_digest = trimmed(slurp(corpus_digest_path));
    char* lua_digest = trimmed(slurp(lua_digest_path));
    if (ct_commit == NULL || rad_commit == NULL || corpus_digest == NULL || lua_digest == NULL)
    {
        fail("the wavefront fixture wrote no pins");
    }
    setenv("BUSTER_C_TESTSUITE_URL", format_alloc("file://%s/sources/c-testsuite", work), 1);
    setenv("BUSTER_C_TESTSUITE_COMMIT", ct_commit, 1);
    setenv("BUSTER_RADDEBUGGER_URL", format_alloc("file://%s/sources/raddebugger", work), 1);
    setenv("BUSTER_RADDEBUGGER_COMMIT", rad_commit, 1);
    // The libraries gate's three checkouts: name, URL's variable, commit's variable.
    static const char* const libraries[3][3] = {
        { "zlib", "BUSTER_ZLIB_URL", "BUSTER_ZLIB_COMMIT" },
        { "libpng", "BUSTER_LIBPNG_URL", "BUSTER_LIBPNG_COMMIT" },
        { "pcre2", "BUSTER_PCRE2_URL", "BUSTER_PCRE2_COMMIT" },
    };
    for (size_t i = 0; i < 3; i += 1)
    {
        char* library_commit = trimmed(slurp(format_alloc("%s/%s-commit", work, libraries[i][0])));
        if (library_commit == NULL)
        {
            fail("the wavefront fixture wrote no pin of a library");
        }
        setenv(libraries[i][1], format_alloc("file://%s/sources/%s", work, libraries[i][0]), 1);
        setenv(libraries[i][2], library_commit, 1);
        free(library_commit);
    }
    write_image_status(status_path);
    setenv("BUSTER_HOSTED_SET", "wavefront", 1);
    char wkeys_path[PATH_MAX];
    char wother_path[PATH_MAX];
    snprintf(wkeys_path, sizeof(wkeys_path), "%s/wkeys", work);
    snprintf(wother_path, sizeof(wother_path), "%s/wother-keys", work);
    if (run_offline(NULL, "keys", wkeys_path, NULL) != 0)
    {
        fail("the wavefront keys command failed");
    }
    expect_grep_exact(wkeys_path, "ci-key=hosted-wavefront-ci-v1-[0-9a-f]\\{16\\}", "unexpected wavefront ci key");
    char* wapt = capture("grep '^apt-key=' '%s'", wkeys_path);
    if (wapt == NULL || strcmp(wapt, keys_value) == 0)
    {
        fail("the wavefront set has the base apt key");
    }
    free(wapt);
    if (run_offline("ImageVersion=20261108.2", "keys", wother_path, NULL) != 0)
    {
        fail("the wavefront keys failed on another image");
    }
    char* ci_key = capture("grep '^ci-key=' '%s'", wkeys_path);
    char* other_ci_key = capture("grep '^ci-key=' '%s'", wother_path);
    if (ci_key == NULL || other_ci_key == NULL || strcmp(ci_key, other_ci_key) != 0)
    {
        fail("the image changed the ci key");
    }
    free(other_ci_key);
    if (run("cp '%s/src/buster/tools/ci/fetch-pinned.c' '%s/fetch-pinned.pinned'", work, work) != 0 ||
        run("sed -i 's|https://fixture.invalid/lua-5.4.8.tar.gz|https://fixture.invalid/changed.tar.gz|' '%s/src/buster/tools/ci/fetch-pinned.c'", work) != 0)
    {
        fail("cannot repin the wavefront fixture");
    }
    if (run_offline(NULL, "keys", wother_path, NULL) != 0)
    {
        fail("the repinned wavefront keys failed");
    }
    char* changed_ci_key = capture("grep '^ci-key=' '%s'", wother_path);
    if (changed_ci_key == NULL || strcmp(ci_key, changed_ci_key) == 0)
    {
        fail("the Lua pin did not change the ci key");
    }
    free(changed_ci_key);
    free(ci_key);
    if (run("cp '%s/fetch-pinned.pinned' '%s/src/buster/tools/ci/fetch-pinned.c'", work, work) != 0)
    {
        fail("cannot restore the wavefront fetcher");
    }
    if (run_offline("BUSTER_HOSTED_SET=other", "keys", NULL, NULL) == 0)
    {
        fail("an unknown BUSTER_HOSTED_SET was accepted");
    }
    char fail_curl[PATH_MAX];
    snprintf(fail_curl, sizeof(fail_curl), "%s/fail-curl", work);
    write_file(fail_curl, "1\n");
    reset_requests();
    char wbundle[PATH_MAX];
    char wprepare[PATH_MAX * 2];
    snprintf(wbundle, sizeof(wbundle), "%s/wavefront", work);
    snprintf(wprepare, sizeof(wprepare), "prepare '%s'", wbundle);
    if (run_offline(NULL, wprepare, NULL, log_path_local) != 0)
    {
        fail("a cold wavefront preparation failed");
    }
    expect_grep(log_path_local, "input=apt source=network", "the wavefront apt closure was not acquired");
    expect_grep(log_path_local, "input=wavefront-corpora source=network", "the wavefront corpora were not acquired");
    expect_grep(log_path_local, "acquiring the wavefront corpora failed (attempt 1 of 3)", "the failed download was not retried");
    const char* wavefront_request = "request gcc g++ binutils libc6-dev gdb zstd linux-perf libzstd-dev libxml2-dev zlib1g-dev pkg-config libfreetype-dev libx11-dev libxext-dev libxfixes-dev libxrandr-dev libgl-dev libegl-dev qemu-user csmith libcsmith-dev";
    char wmanifest[PATH_MAX];
    snprintf(wmanifest, sizeof(wmanifest), "%s/apt/MANIFEST", wbundle);
    expect_grep_exact(wmanifest, wavefront_request, "the wavefront manifest does not record its package list");
    char* wavefront_image = format_alloc("image libx11-dev:%s 1.0", native_arch);
    expect_grep_exact(wmanifest, wavefront_image, "the image's libx11-dev is not recorded");
    free(wavefront_image);
    char* wavefront_qemu = format_alloc("^bundle qemu-user:%s 1:8.2.2 [0-9a-f]\\{64\\} qemu-user_1:8.2.2_%s.deb$", native_arch, native_arch);
    expect_grep(wmanifest, wavefront_qemu, "the wavefront bundle lacks qemu-user");
    free(wavefront_qemu);
    if (run("test -f '%s/ci/downloads/%s' && test -f '%s/ci/downloads/%s'", wbundle, corpus_digest, wbundle, lua_digest) != 0)
    {
        fail("a wavefront download is not in the bundle");
    }
    if (run("git -C '%s/ci/c-testsuite.git' cat-file -e 'refs/pinned/%s^{commit}'", wbundle, ct_commit) != 0 ||
        run("git -C '%s/ci/raddebugger.git' cat-file -e 'refs/pinned/%s^{commit}'", wbundle, rad_commit) != 0)
    {
        fail("a wavefront mirror lacks its commit");
    }
    for (size_t i = 0; i < 3; i += 1)
    {
        if (run("git -C '%s/ci/%s.git' cat-file -e 'refs/pinned/%s^{commit}'", wbundle, libraries[i][0], getenv(libraries[i][2])) != 0)
        {
            fail("a library's mirror lacks its commit");
        }
    }
    if (run("test -z \"$(find '%s/ci' -name '*.lock' -print -quit)\"", wbundle) != 0)
    {
        fail("lock files were published in the wavefront bundle");
    }
    if (path_exists(format_alloc("%s/bundle/ci", work)))
    {
        fail("the base bundle holds corpora");
    }
    char wverify[PATH_MAX * 2];
    snprintf(wverify, sizeof(wverify), "verify '%s'", wbundle);
    if (run_offline("BUSTER_HOSTED_SET=base", wverify, NULL, NULL) == 0)
    {
        fail("the base set accepted the wavefront bundle");
    }
    hide_sources();
    if (run("mv '%s/upstream' '%s/upstream.hidden' && mv '%s/sources' '%s/sources.hidden'", work, work, work, work) != 0)
    {
        fail("cannot hide the wavefront sources");
    }
    reset_requests();
    if (run_offline(NULL, wprepare, NULL, log_path_local) != 0)
    {
        fail("a warm wavefront preparation failed");
    }
    expect_grep(log_path_local, "input=apt source=cache", "the warm wavefront apt closure did not come from the cache");
    expect_grep(log_path_local, "input=wavefront-corpora source=cache", "the warm wavefront corpora did not come from the cache");
    if (requests("apt-requests") != 0 || requests("curl-requests") != 0)
    {
        fail("a warm wavefront preparation made a request");
    }
    char wprepared[PATH_MAX];
    snprintf(wprepared, sizeof(wprepared), "%s/prepared", work);
    if (run("rm -rf -- '%s' && cp -a '%s' '%s'", wprepared, wbundle, wprepared) != 0)
    {
        fail("cannot copy the wavefront bundle");
    }
    consume();
    char consumer_dir[PATH_MAX * 2];
    char read_dir[PATH_MAX];
    char read_missing_dir[PATH_MAX];
    snprintf(consumer_dir, sizeof(consumer_dir), "%s/consumer", work);
    snprintf(read_dir, sizeof(read_dir), "%s/read", work);
    snprintf(read_missing_dir, sizeof(read_missing_dir), "%s/read-missing", work);
    char verify_consumer[PATH_MAX * 2];
    snprintf(verify_consumer, sizeof(verify_consumer), "verify '%s'", consumer_dir);
    if (run_offline(NULL, verify_consumer, NULL, log_path_local) != 0)
    {
        fail("a consumer rejected the wavefront handoff");
    }
    if (run("clang -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing '%s/src/buster/tools/ci/fetch-pinned.c' -o '%s/fetch-pinned'", work, work) != 0)
    {
        fail("the corpora's fetcher does not build");
    }
    if (run("BUSTER_CI_CACHE='%s/consumer/ci' BUSTER_CI_OFFLINE=1 '%s/fetch-pinned' wavefront '%s' > /dev/null 2> '%s'",
            work, work, read_dir, log_path_local) != 0)
    {
        fail("a consumer could not read the corpora offline");
    }
    if (run("test -f '%s/read/corpus/headers/usr/include/a.h' && test -f '%s/read/lua/src/lua.c' && test -f '%s/read/raddebugger/src/linker/lnk.c' && test -f '%s/read/c-testsuite/tests/single-exec/00220.c'",
            work, work, work, work) != 0)
    {
        fail("a corpus was not read");
    }
    for (size_t i = 0; i < 3; i += 1)
    {
        if (run("test -f '%s/read/%s/%s.c'", work, libraries[i][0], libraries[i][0]) != 0)
        {
            fail("a library was not read");
        }
    }
    if (requests("curl-requests") != 0)
    {
        fail("a consumer downloaded a corpus");
    }
    // The 9700X's staging (9700x.yml): its corpus is linked rather than extracted, the rest comes from the same pins, and
    // a source that isn't a directory fails. No corpus archive is read: the consumer's copy is away meanwhile.
    if (run("mv '%s/consumer/ci/downloads/%s' '%s/corpus-archive'", work, corpus_digest, work) != 0 ||
        run("BUSTER_WAVEFRONT_CORPUS_SOURCE='%s/corpus' BUSTER_CI_CACHE='%s/consumer/ci' BUSTER_CI_OFFLINE=1 '%s/fetch-pinned' wavefront '%s/staged' > /dev/null",
            read_dir, work, work, work) != 0 ||
        run("test \"$(readlink '%s/staged/corpus')\" = '%s/corpus' && test -f '%s/staged/corpus/headers/usr/include/a.h' && test -f '%s/staged/lua/src/lua.c' && "
            "test -f '%s/staged/raddebugger/src/linker/lnk.c' && test -f '%s/staged/c-testsuite/tests/single-exec/00220.c'",
            work, read_dir, work, work, work, work) != 0)
    {
        fail("the 9700X's staging did not link its corpus");
    }
    if (run("BUSTER_WAVEFRONT_CORPUS_SOURCE='%s/corpus-archive' BUSTER_CI_CACHE='%s/consumer/ci' BUSTER_CI_OFFLINE=1 '%s/fetch-pinned' wavefront '%s/staged-file' 2> /dev/null",
            work, work, work, work) == 0)
    {
        fail("a corpus source that is no directory was staged");
    }
    if (run("mv '%s/corpus-archive' '%s/consumer/ci/downloads/%s'", work, work, corpus_digest) != 0)
    {
        fail("cannot restore the corpus archive");
    }
    // The extracted corpus is checked file by file: an intact one passes, and a changed, an added and a linked file fail.
    static const char* const corpus_changes[] = {
        "echo \"int z;\" > \"$1/libc/src/with a space.c\"",
        "echo \"int z;\" > \"$1/sqlite/added.c\"",
        "ln -s a.c \"$1/sqlite/link.c\"",
        "rm \"$1/musl-generated/a.h\"",
        "echo changed >> \"$1/manifests/headers.sha256\"",
    };
    if (run("'%s/fetch-pinned' corpus --verify '%s/corpus'", work, read_dir) != 0)
    {
        fail("an intact corpus was refused");
    }
    for (size_t i = 0; i < sizeof(corpus_changes) / sizeof(corpus_changes[0]); i += 1)
    {
        if (run("rm -rf '%s/changed-corpus' && cp -a '%s/corpus' '%s/changed-corpus' && sh -c '%s' _ '%s/changed-corpus'", work, read_dir, work,
                corpus_changes[i], work) == 0)
        {
            if (run("'%s/fetch-pinned' corpus --verify '%s/changed-corpus' 2> /dev/null", work, work) == 0)
            {
                fail("a changed corpus was accepted");
            }
        }
        else
        {
            fail("cannot change the corpus");
        }
    }
    if (run("rm '%s/consumer/ci/downloads/%s'", work, lua_digest) != 0)
    {
        fail("cannot remove the prepared Lua archive");
    }
    if (run("BUSTER_CI_CACHE='%s/consumer/ci' BUSTER_CI_OFFLINE=1 '%s/fetch-pinned' wavefront '%s' > /dev/null 2> '%s'",
            work, work, read_missing_dir, log_path_local) == 0)
    {
        fail("a missing Lua archive was read around");
    }
    expect_grep(log_path_local, "forbids downloading it", "the missing Lua archive was not reported");
    if (run("rm -rf -- '%s/consumer/ci'", work) != 0)
    {
        fail("cannot remove the consumer corpora");
    }
    if (run_offline(NULL, verify_consumer, NULL, log_path_local) == 0)
    {
        fail("a wavefront bundle without corpora was accepted");
    }
    expect_grep(log_path_local, "has no ci directory", "the missing corpora were not the reason");
    if (requests("curl-requests") != 0)
    {
        fail("a consumer downloaded after the corpora went missing");
    }
    restore_sources();
    if (run("mv '%s/upstream.hidden' '%s/upstream' && mv '%s/sources.hidden' '%s/sources'", work, work, work, work) != 0)
    {
        fail("cannot restore the wavefront sources");
    }
    unsetenv("BUSTER_HOSTED_SET");
    unsetenv("BUSTER_C_TESTSUITE_URL");
    unsetenv("BUSTER_C_TESTSUITE_COMMIT");
    unsetenv("BUSTER_RADDEBUGGER_URL");
    unsetenv("BUSTER_RADDEBUGGER_COMMIT");
    for (size_t i = 0; i < 3; i += 1)
    {
        unsetenv(libraries[i][1]);
        unsetenv(libraries[i][2]);
    }
    free(ct_commit);
    free(rad_commit);
    free(corpus_digest);
    free(lua_digest);
    printf("hosted-offline: cold (retried) and warm preparation, the consumer's offline install, missing files, bad hashes, image and package-list changes, carried exact pins and floors on images that moved them, repairs, DNS-over-HTTPS pins, the wavefront set's corpora and the files whose push to main seeds the caches checked\n");
    (void)run("rm -rf -- '%s'", work);
    free(keys_value);
    return 0;
}
