// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Synthetic records and generic shell stand-ins only: no Zen 5 executable runs in these fixtures.
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <ftw.h>
#include <limits.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static char root[PATH_MAX];
static char work[PATH_MAX];
static char script_path[PATH_MAX];
static char report_path[PATH_MAX];
static char error_path[PATH_MAX];
static char current_digest[128];
static char head_sha[41];
static char head_tree[41];
static char base_sha[41];
static char base_tree[41];
static char digest_value[65];
static int checks;
static pid_t active_child;

static void fail_fixture(const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    fputs("tests/ci/zen5-qualify.c: ", stderr);
    vfprintf(stderr, format, arguments);
    fputc('\n', stderr);
    va_end(arguments);
    exit(1);
}

static void format_text(char* out, size_t capacity, const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    int length = vsnprintf(out, capacity, format, arguments);
    va_end(arguments);
    if (length < 0 || (size_t)length >= capacity)
    {
        fail_fixture("formatted path or text too long");
    }
}

static int remove_entry(const char* path, const struct stat* info, int kind, struct FTW* walk)
{
    (void)info;
    (void)kind;
    (void)walk;
    return remove(path) == 0 || errno == ENOENT ? 0 : -1;
}

static void cleanup_work(void)
{
    if (active_child > 0)
    {
        (void)kill(active_child, SIGTERM);
        int raw = 0;
        pid_t waited = -1;
        do
        {
            waited = waitpid(active_child, &raw, 0);
        }
        while (waited < 0 && errno == EINTR);
        active_child = 0;
    }
    if (work[0] != 0)
    {
        (void)nftw(work, remove_entry, 32, FTW_DEPTH | FTW_PHYS);
    }
}

static int status_value(int raw)
{
    return raw < 0 ? 1 : WIFEXITED(raw) ? WEXITSTATUS(raw) : WIFSIGNALED(raw) ? 128 + WTERMSIG(raw) : 1;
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
        result = status_value(raw);
    }
    free(command);
    return result;
}

static void run_checked(const char* format, ...)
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
        result = status_value(raw);
    }
    if (result != 0)
    {
        fail_fixture("command failed (%d): %s", result, command != NULL ? command : "");
    }
    free(command);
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

static void write_text(const char* path, const char* text)
{
    FILE* file = fopen(path, "wb");
    bool ok = file != NULL;
    if (file != NULL)
    {
        bool wrote = fputs(text, file) >= 0;
        bool closed = fclose(file) == 0;
        ok = wrote && closed && ok;
    }
    if (!ok)
    {
        fail_fixture("cannot write %s", path);
    }
}

static void write_format(const char* path, const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    char* text = NULL;
    int length = vasprintf(&text, format, arguments);
    va_end(arguments);
    if (length < 0 || text == NULL)
    {
        fail_fixture("cannot format content for %s", path);
    }
    write_text(path, text);
    free(text);
}

static void append_format(const char* path, const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    char* text = NULL;
    int length = vasprintf(&text, format, arguments);
    va_end(arguments);
    if (length < 0 || text == NULL)
    {
        fail_fixture("cannot format content for %s", path);
    }
    FILE* file = fopen(path, "ab");
    bool ok = file != NULL;
    if (file != NULL)
    {
        bool wrote = fputs(text, file) >= 0;
        bool closed = fclose(file) == 0;
        ok = wrote && closed && ok;
    }
    free(text);
    if (!ok)
    {
        fail_fixture("cannot append %s", path);
    }
}

static void write_executable(const char* path, const char* text)
{
    write_text(path, text);
    if (chmod(path, 0755) != 0)
    {
        fail_fixture("cannot mark %s executable", path);
    }
}

static bool path_exists(const char* path)
{
    struct stat info;
    return stat(path, &info) == 0;
}

static bool regular_file(const char* path)
{
    struct stat info;
    return stat(path, &info) == 0 && S_ISREG(info.st_mode);
}

static bool nonempty_file(const char* path)
{
    struct stat info;
    return stat(path, &info) == 0 && info.st_size > 0;
}

static bool file_has_line(const char* path, const char* wanted)
{
    char* data = slurp(path);
    bool found = false;
    if (data != NULL)
    {
        char* at = data;
        while (*at != 0 && !found)
        {
            char* newline = strchr(at, '\n');
            if (newline != NULL)
            {
                *newline = 0;
            }
            if (strcmp(at, wanted) == 0)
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

static void expect_line(const char* path, const char* wanted, const char* message)
{
    if (!file_has_line(path, wanted))
    {
        fail_fixture("%s: expected line '%s' in %s", message, wanted, path);
    }
}

static bool directory_empty(const char* path)
{
    DIR* directory = opendir(path);
    bool empty = directory != NULL;
    if (directory != NULL)
    {
        struct dirent* entry = readdir(directory);
        while (entry != NULL && empty)
        {
            if (strcmp(entry->d_name, ".") != 0 && strcmp(entry->d_name, "..") != 0)
            {
                empty = false;
            }
            entry = readdir(directory);
        }
        closedir(directory);
    }
    return empty;
}

static void join_path(char* out, const char* left, const char* right)
{
    format_text(out, PATH_MAX, "%s/%s", left, right);
}

static void work_path(char* out, const char* suffix)
{
    join_path(out, work, suffix);
}

static void fill_digits(char* out, size_t width, char digit)
{
    memset(out, '0', width);
    out[width - 1] = digit;
    out[width] = 0;
}

static void fill_passphrases(void)
{
    fill_digits(head_sha, 40, '1');
    fill_digits(head_tree, 40, '2');
    fill_digits(base_sha, 40, '3');
    fill_digits(base_tree, 40, '4');
    fill_digits(digest_value, 64, '5');
}

static char* seal_directory(const char* directory)
{
    int status = run("(cd '%s' && find . -type f ! -name files.sha256 -printf '%%P\\0' | LC_ALL=C sort -z | xargs -0 sha256sum) > '%s/files.sha256'",
                     directory, directory);
    if (status != 0)
    {
        fail_fixture("cannot seal %s", directory);
    }
    char* digest = capture("sha256sum < '%s/files.sha256' | cut -c 1-64", directory);
    if (digest == NULL || strlen(digest) != 64)
    {
        fail_fixture("cannot hash seal of %s", directory);
    }
    return digest;
}

static void make_fixture(const char* output, bool with_base)
{
    char path[PATH_MAX];
    char other[PATH_MAX];
    char destination[PATH_MAX];
    const char* producer_fields[] = {
        "configuration", "flags", "target", "link-inputs", "generated-inputs.sha256",
        "cmake-cache", "sources", "source"
    };
    const char* reference_fields[] = { "configuration", "flags", "target", "sources", "source" };
    const char* sides[] = { "head", "base" };
    const char* products[] = { "reference", "prepared" };
    const char* cases[] = { "baked", "link", "invalid", "run" };
    size_t side_count = with_base ? 2 : 1;
    const char* base_field = with_base ? base_sha : "none";
    const char* base_tree_field = with_base ? base_tree : "none";
    run_checked("mkdir -p '%s/producer-records'", output);
    join_path(path, output, "identity.tsv");
    char identity[2048];
    format_text(identity, sizeof(identity),
        "format\tbuster-zen5-bundle-v2\n"
        "repository\t1421805693\n"
        "run\t123\n"
        "attempt\t1\n"
        "head\t%s\n"
        "head_tree\t%s\n"
        "base\t%s\n"
        "base_tree\t%s\n"
        "target\tznver5\n"
        "config\tRelease\n"
        "bake\tdeferred\n"
        "toolchain\t%s\n"
        "sysroot\t%s\n"
        "harness\t%s\n"
        "recipe\t%s\n",
        head_sha, head_tree, base_field, base_tree_field, digest_value, digest_value, head_sha, digest_value);
    write_text(path, identity);
    join_path(path, output, "state.tsv");
    write_text(path, "format\tbuster-zen5-qualification-v2\nstatus\tcomplete\n");
    join_path(path, output, "capabilities.tsv");
    write_text(path, "");
    for (int name = 0; name < 71; name += 1)
    {
        append_format(path, "fixture-feature-%d\tyes\n", name);
    }
    join_path(path, output, "preparation.tsv");
    write_text(path, "hosted_preparation_seconds\t12\nhosted_build_seconds\t10\n");
    join_path(path, output, "verification.tsv");
    write_format(path, "verification_seconds\t2\narchive_sha256\t%s\n", digest_value);
    join_path(path, output, "native-costs.tsv");
    write_text(path,
        "residual_baking_seconds\t1\nnative_qualification_seconds\t3\n"
        "reference_preparation_seconds\t17\nlock_occupation_seconds\tunknown\n");
    join_path(path, output, "results.tsv");
    write_text(path, "side\tproduct\tcase\tstatus\n");
    join_path(path, output, "binaries.tsv");
    write_text(path, "side\tproduct\tinput_sha256\texecutable_sha256\n");
    join_path(other, "producer-records", "sysroot-packages.tsv");
    join_path(path, output, other);
    write_text(path, "fixture sysroot packages\n");
    for (size_t s = 0; s < side_count; s += 1)
    {
        const char* side = sides[s];
        const char* revision = strcmp(side, "base") == 0 ? base_sha : head_sha;
        const char* revision_tree = strcmp(side, "base") == 0 ? base_tree : head_tree;
        for (size_t i = 0; i < sizeof(producer_fields) / sizeof(producer_fields[0]); i += 1)
        {
            format_text(other, sizeof(other), "producer-records/%s-%s", side, producer_fields[i]);
            join_path(path, output, other);
            write_format(path, "fixture %s\n", producer_fields[i]);
        }
        for (size_t i = 0; i < sizeof(reference_fields) / sizeof(reference_fields[0]); i += 1)
        {
            format_text(other, sizeof(other), "reference-%s-%s", side, reference_fields[i]);
            join_path(path, output, other);
            write_format(path, "fixture %s\n", reference_fields[i]);
        }
        format_text(other, sizeof(other), "producer-records/%s-source", side);
        join_path(path, output, other);
        write_format(path, "%s\n%s\n", revision, revision_tree);
        format_text(other, sizeof(other), "reference-%s-source", side);
        join_path(destination, output, other);
        run_checked("cp -- '%s' '%s'", path, destination);
        format_text(other, sizeof(other), "bake-%s.stdout", side);
        join_path(path, output, other);
        write_text(path, "");
        format_text(other, sizeof(other), "bake-%s.stderr", side);
        join_path(path, output, other);
        write_text(path, "");
        format_text(other, sizeof(other), "bake-%s.supervisor.log", side);
        join_path(path, output, other);
        write_text(path, "fixture supervisor barrier\n");
        for (size_t p = 0; p < sizeof(products) / sizeof(products[0]); p += 1)
        {
            const char* product = products[p];
            format_text(other, sizeof(other), "%s/%s", side, product);
            join_path(path, output, other);
            run_checked("mkdir -p '%s'", path);
            join_path(other, output, "binaries.tsv");
            append_format(other, "%s\t%s\t%s\t%s\n", side, product, digest_value, digest_value);
            format_text(other, sizeof(other), "%s/%s/program", side, product);
            join_path(path, output, other);
            write_text(path, "fixture executable bytes\n");
            for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c += 1)
            {
                const char* name = cases[c];
                int status = strcmp(name, "invalid") == 0 ? 1 : 0;
                join_path(other, output, "results.tsv");
                append_format(other, "%s\t%s\t%s\t%d\n", side, product, name, status);
                format_text(other, sizeof(other), "%s/%s/%s.stdout", side, product, name);
                join_path(path, output, other);
                write_text(path, "");
                format_text(other, sizeof(other), "%s/%s/%s.stderr", side, product, name);
                join_path(path, output, other);
                write_text(path, "");
                format_text(other, sizeof(other), "%s/%s/%s.supervisor.log", side, product, name);
                join_path(path, output, other);
                write_text(path, "fixture supervisor barrier\n");
            }
        }
    }
    char* sealed = seal_directory(output);
    format_text(current_digest, sizeof(current_digest), "%s", sealed);
    free(sealed);
}

static void accept_case(const char* output, const char* supplied)
{
    const char* digest = supplied != NULL ? supplied : current_digest;
    int status = run("BUSTER_QUALIFICATION_DIGEST='%s' BUSTER_SOURCE_ROOT='%s' '%s' report '%s' > '%s' 2> '%s'",
                     digest, root, script_path, output, report_path, error_path);
    if (status != 0)
    {
        char* error = slurp(error_path);
        if (error != NULL)
        {
            fputs(error, stderr);
            free(error);
        }
        fail_fixture("zen5-qualify fixture unexpectedly rejected");
    }
    expect_line(report_path, "capture_verified\t1", "report did not verify the capture");
    expect_line(report_path, "behavior_equivalent\t1", "report did not verify equivalent behavior");
    expect_line(report_path, "lock_occupation_seconds\tunknown", "report did not preserve unknown lock occupation");
    checks += 1;
}

static void reject_case(const char* output, const char* supplied)
{
    const char* digest = supplied != NULL ? supplied : current_digest;
    int status = run("BUSTER_QUALIFICATION_DIGEST='%s' BUSTER_SOURCE_ROOT='%s' '%s' report '%s' > '%s' 2> '%s'",
                     digest, root, script_path, output, report_path, error_path);
    if (status == 0)
    {
        fail_fixture("zen5-qualify fixture unexpectedly accepted: %s", output);
    }
    checks += 1;
}

static void seal_and_reject(const char* directory)
{
    char* digest = seal_directory(directory);
    reject_case(directory, digest);
    free(digest);
}

static char* sha256_sum(const char* path)
{
    char* result = capture("sha256sum < '%s'", path);
    if (result == NULL)
    {
        fail_fixture("cannot hash %s", path);
    }
    return result;
}

static void mutate_fixture(void)
{
    char mutation[PATH_MAX];
    char mutation_report[PATH_MAX];
    work_path(mutation, "mutation");
    work_path(mutation_report, "mutation.report");
    run_checked("rm -rf -- '%s' '%s'", mutation, mutation_report);
    run_checked("cp -R -- '%s/paired' '%s/mutation'", work, work);
}

static void duplicate_line(const char* path, size_t wanted)
{
    char* data = slurp(path);
    bool found = false;
    if (data != NULL)
    {
        char* at = data;
        size_t number = 1;
        while (*at != 0 && !found)
        {
            char* newline = strchr(at, '\n');
            if (newline != NULL)
            {
                *newline = 0;
            }
            if (number == wanted)
            {
                append_format(path, "%s\n", at);
                found = true;
            }
            if (newline == NULL)
            {
                break;
            }
            at = newline + 1;
            number += 1;
        }
    }
    free(data);
    if (!found)
    {
        fail_fixture("cannot duplicate line %zu of %s", wanted, path);
    }
}

static void sleep_milliseconds(long milliseconds)
{
    struct timespec delay;
    delay.tv_sec = milliseconds / 1000;
    delay.tv_nsec = (milliseconds % 1000) * 1000000L;
    (void)nanosleep(&delay, NULL);
}

static bool pid_file_alive(const char* path)
{
    char* data = slurp(path);
    pid_t pid = data != NULL ? (pid_t)strtol(data, NULL, 10) : 0;
    bool alive = pid > 0 && kill(pid, 0) == 0;
    free(data);
    return alive;
}

static const char* budget_fixture_text =
    "#define _GNU_SOURCE\n"
    "#include <stdio.h>\n"
    "#include <string.h>\n"
    "static FILE* fixture_fopen(const char* path, const char* mode);\n"
    "#define fopen fixture_fopen\n"
    "#include BUSTER_FIXTURE_BUDGET_SOURCE\n"
    "#undef fopen\n"
    "static FILE* fixture_fopen(const char* path, const char* mode)\n"
    "{\n"
    "    int cpu = 0;\n"
    "    char name[64];\n"
    "    FILE* file = NULL;\n"
    "    if (sscanf(path, \"/sys/devices/system/cpu/cpu%d/topology/%63s\", &cpu, name) == 2)\n"
    "    {\n"
    "        file = tmpfile();\n"
    "        if (file != NULL)\n"
    "        {\n"
    "            fprintf(file, \"%d\\n\", strcmp(name, \"core_id\") == 0 ? cpu : 0);\n"
    "            rewind(file);\n"
    "        }\n"
    "    }\n"
    "    else\n"
    "    {\n"
    "        file = fopen(path, mode);\n"
    "    }\n"
    "    return file;\n"
    "}\n";

static const char* cancellation_cc_text =
    "#!/usr/bin/env bash\n"
    "set -euo pipefail\n"
    "output='' source=''\n"
    "while [ \"$#\" -gt 0 ]; do\n"
    "    case \"$1\" in -o) output=$2; shift ;; *.c) source=$1 ;; esac\n"
    "    shift\n"
    "done\n"
    "case \"${source##*/}\" in\n"
    "    zen5-capabilities.c)\n"
    "        printf '#!/usr/bin/env bash\\nfor ((i=0;i<71;i++)); do printf \"fixture-feature-%%s\\\\tyes\\\\n\" \"$i\"; done\\n' > \"$output\"\n"
    "        chmod +x \"$output\"\n"
    "        ;;\n"
    "    measurement-bundle.c) printf '#!/usr/bin/env bash\\nexit 0\\n' > \"$output\"; chmod +x \"$output\" ;;\n"
    "    build-budget.c)\n"
    "        \"$BUSTER_FIXTURE_CC\" -std=c17 -O2 -Wall -Wextra -Werror \\\n"
    "            \"-DBUSTER_FIXTURE_BUDGET_SOURCE=\\\"$source\\\"\" \"$BUSTER_FIXTURE_BUDGET\" -o \"$output\"\n"
    "        ;;\n"
    "    *) exit 98 ;;\n"
    "esac\n";

static const char* cancellation_compiler_text =
    "#!/usr/bin/env bash\n"
    "test \"${BUSTER_EXIT_HELPER:-}\" = 0 || exit 99\n"
    "trap '' TERM INT HUP\n"
    "printf '%s\\n' \"$$\" > \"$BUSTER_FIXTURE_PID\"\n"
    "bash -c 'trap \"\" TERM INT HUP; printf \"%s\\n\" \"$$\" > \"$BUSTER_FIXTURE_CHILD_PID\"; exec sleep 45' &\n"
    "wait\n";

static void cancellation_case(void)
{
    char path[PATH_MAX];
    char other[PATH_MAX];
    char log_path[PATH_MAX];
    char* real_cc = capture("command -v cc");
    if (real_cc == NULL || real_cc[0] == 0)
    {
        fail_fixture("cannot find cc");
    }
    work_path(path, "budget-fixture.c");
    write_text(path, budget_fixture_text);
    work_path(path, "bin/cc");
    write_executable(path, cancellation_cc_text);
    run_checked("mkdir -p '%s/bundle/head/build' '%s/bundle/records'", work, work);
    run_checked("cp -- '%s/ordinary/identity.tsv' '%s/bundle/identity.tsv'", work, work);
    run_checked("cp -- '%s/ordinary/preparation.tsv' '%s/bundle/records/preparation.tsv'", work, work);
    run_checked("cp -- '%s/ordinary/verification.tsv' '%s/bundle.verification.tsv'", work, work);
    run_checked("cp -- '%s/ordinary/producer-records/'* '%s/bundle/records/'", work, work);
    work_path(path, "bundle/head/build/compiler");
    write_executable(path, cancellation_compiler_text);
    work_path(path, "github-output");
    write_text(path, "");
    work_path(path, "bundle");
    char bundle[PATH_MAX];
    format_text(bundle, sizeof(bundle), "%s", path);
    work_path(path, "cancelled");
    char cancelled[PATH_MAX];
    format_text(cancelled, sizeof(cancelled), "%s", path);
    work_path(log_path, "cancelled.log");
    pid_t child = fork();
    pid_t result_child = -1;
    if (child == 0)
    {
        const char* old_path = getenv("PATH");
        char combined[PATH_MAX * 2];
        format_text(combined, sizeof(combined), "%s/bin:%s", work, old_path != NULL ? old_path : "");
        (void)setenv("PATH", combined, 1);
        work_path(other, "runner");
        (void)setenv("RUNNER_TEMP", other, 1);
        (void)setenv("BUSTER_COMPILER", "unused", 1);
        (void)setenv("BUSTER_BENCHMARK_BUILDS", "unused", 1);
        (void)setenv("BUSTER_EXIT_HELPER", "1", 1);
        (void)setenv("BUSTER_FIXTURE_CC", real_cc, 1);
        work_path(other, "target.pid");
        (void)setenv("BUSTER_FIXTURE_PID", other, 1);
        work_path(other, "descendant.pid");
        (void)setenv("BUSTER_FIXTURE_CHILD_PID", other, 1);
        work_path(other, "budget-fixture.c");
        (void)setenv("BUSTER_FIXTURE_BUDGET", other, 1);
        work_path(other, "github-output");
        (void)setenv("GITHUB_OUTPUT", other, 1);
        (void)setenv("BUSTER_SOURCE_ROOT", root, 1);
        int log_descriptor = open(log_path, O_WRONLY | O_CREAT | O_TRUNC, 0666);
        bool launched = log_descriptor >= 0 && dup2(log_descriptor, STDOUT_FILENO) >= 0 &&
                        dup2(log_descriptor, STDERR_FILENO) >= 0;
        if (log_descriptor >= 0)
        {
            close(log_descriptor);
        }
        if (launched)
        {
            char* arguments[] = { script_path, "capture", bundle, cancelled, NULL };
            execv(script_path, arguments);
        }
        _exit(127);
    }
    if (child > 0)
    {
        result_child = child;
        active_child = child;
    }
    char descendant_pid[PATH_MAX];
    char target_pid[PATH_MAX];
    work_path(descendant_pid, "descendant.pid");
    work_path(target_pid, "target.pid");
    bool ready = false;
    for (int attempt = 0; attempt < 100 && !ready; attempt += 1)
    {
        if (nonempty_file(descendant_pid))
        {
            ready = true;
        }
        else
        {
            if (result_child <= 0 || kill(result_child, 0) != 0)
            {
                char* log = slurp(log_path);
                if (log != NULL)
                {
                    fputs(log, stderr);
                    free(log);
                }
                fail_fixture("capture exited before its descendant started");
            }
            sleep_milliseconds(50);
        }
    }
    if (!nonempty_file(target_pid) || !nonempty_file(descendant_pid))
    {
        fail_fixture("capture did not start the compiler and its descendant");
    }
    (void)kill(result_child, SIGTERM);
    int raw = 0;
    pid_t waited = -1;
    do
    {
        waited = waitpid(result_child, &raw, 0);
    }
    while (waited < 0 && errno == EINTR);
    active_child = 0;
    int status = status_value(raw);
    if (status != 143)
    {
        fail_fixture("cancelled capture exited with %d, expected 143", status);
    }
    if (pid_file_alive(target_pid) || pid_file_alive(descendant_pid))
    {
        fail_fixture("cancelled capture left its supervisor processes alive");
    }
    work_path(path, "cancelled/state.tsv");
    expect_line(path, "status\tpartial", "cancelled capture did not mark partial");
    work_path(path, "cancelled/files.sha256");
    if (path_exists(path))
    {
        fail_fixture("cancelled capture left a seal");
    }
    work_path(path, "github-output");
    if (nonempty_file(path))
    {
        fail_fixture("cancelled capture wrote a capture digest");
    }
    work_path(path, "runner");
    if (!directory_empty(path))
    {
        fail_fixture("cancelled capture left runner files");
    }
    free(real_cc);
    checks += 1;
}

static void run_all_cases(void)
{
    work_path(script_path, "zen5-qualify");
    work_path(report_path, "report");
    work_path(error_path, "error");
    if (run("clang -std=c17 -O2 -Wall -Wextra -Werror -fno-strict-aliasing '%s/tools/ci/zen5-qualify.c' -o '%s'",
            root, script_path) != 0)
    {
        fail_fixture("cannot compile tools/ci/zen5-qualify.c");
    }
    fill_passphrases();
    checks = 0;
    char ordinary[PATH_MAX];
    char paired[PATH_MAX];
    work_path(ordinary, "ordinary");
    work_path(paired, "paired");
    make_fixture(ordinary, false);
    accept_case(ordinary, NULL);
    char ordinary_seal[PATH_MAX];
    join_path(ordinary_seal, ordinary, "files.sha256");
    char* initial = sha256_sum(ordinary_seal);
    accept_case(ordinary, NULL);
    char* repeated = sha256_sum(ordinary_seal);
    if (strcmp(initial, repeated) != 0)
    {
        fail_fixture("accepting altered the capture seal");
    }
    free(initial);
    free(repeated);
    char path[PATH_MAX];
    char other[PATH_MAX];
    join_path(path, ordinary, "head-target.diff");
    if (path_exists(path))
    {
        fail_fixture("report wrote its diff into the capture");
    }
    format_text(other, sizeof(other), "%s.report", ordinary);
    join_path(path, other, "head-target.diff");
    if (!regular_file(path))
    {
        fail_fixture("report did not write head-target.diff");
    }
    make_fixture(paired, true);
    accept_case(paired, NULL);
    char paired_digest[128];
    format_text(paired_digest, sizeof(paired_digest), "%s", current_digest);
    char mutation[PATH_MAX];
    work_path(mutation, "mutation");
    mutate_fixture();
    work_path(path, "mutation/base");
    run_checked("rm -rf -- '%s'", path);
    seal_and_reject(mutation);
    mutate_fixture();
    work_path(path, "mutation/head");
    run_checked("rm -rf -- '%s'", path);
    work_path(path, "mutation/base");
    run_checked("rm -rf -- '%s'", path);
    seal_and_reject(mutation);
    mutate_fixture();
    work_path(path, "mutation/head/prepared");
    run_checked("rm -rf -- '%s'", path);
    seal_and_reject(mutation);
    mutate_fixture();
    work_path(path, "mutation/base/prepared/link.stderr");
    run_checked("rm -- '%s'", path);
    seal_and_reject(mutation);
    mutate_fixture();
    work_path(path, "mutation/unexpected-empty-directory");
    run_checked("mkdir '%s'", path);
    seal_and_reject(mutation);
    mutate_fixture();
    work_path(path, "mutation/unexpected");
    write_text(path, "extra\n");
    seal_and_reject(mutation);
    mutate_fixture();
    work_path(path, "mutation/state.tsv");
    run_checked("sed -i 's/status\\tcomplete/status\\tpartial/' '%s'", path);
    seal_and_reject(mutation);
    mutate_fixture();
    work_path(path, "mutation/results.tsv");
    run_checked("sed -i '/base\\tprepared\\trun/d' '%s'", path);
    seal_and_reject(mutation);
    mutate_fixture();
    work_path(path, "mutation/results.tsv");
    duplicate_line(path, 2);
    seal_and_reject(mutation);
    mutate_fixture();
    work_path(path, "mutation/results.tsv");
    run_checked("sed -i 's/invalid\\t1/invalid\\t0/' '%s'", path);
    seal_and_reject(mutation);
    mutate_fixture();
    work_path(path, "mutation/results.tsv");
    run_checked("sed -i 's/link\\t0/link\\t139/' '%s'", path);
    seal_and_reject(mutation);
    mutate_fixture();
    work_path(path, "mutation/binaries.tsv");
    run_checked("sed -i '2d' '%s'", path);
    seal_and_reject(mutation);
    mutate_fixture();
    work_path(path, "mutation/capabilities.tsv");
    run_checked("sed -i '2s/yes/no/' '%s'", path);
    seal_and_reject(mutation);
    mutate_fixture();
    work_path(path, "mutation/head/prepared/program");
    write_text(path, "");
    seal_and_reject(mutation);
    mutate_fixture();
    work_path(path, "mutation/bake-base.supervisor.log");
    write_text(path, "");
    seal_and_reject(mutation);
    mutate_fixture();
    work_path(path, "mutation/reference-base-source");
    write_text(path, "wrong source\n");
    seal_and_reject(mutation);
    mutate_fixture();
    work_path(path, "mutation/native-costs.tsv");
    run_checked("sed -i 's/lock_occupation_seconds\\tunknown/lock_occupation_seconds\\t3/' '%s'", path);
    seal_and_reject(mutation);
    mutate_fixture();
    work_path(path, "mutation/head/prepared/run.stdout");
    run_checked("rm -- '%s'", path);
    if (symlink("../reference/run.stdout", path) != 0)
    {
        fail_fixture("cannot create the replacement symlink");
    }
    reject_case(mutation, paired_digest);
    mutate_fixture();
    work_path(path, "mutation/head/prepared/link.stdout");
    write_text(path, "changed bytes\n");
    reject_case(mutation, paired_digest);
    char* resealed = seal_directory(mutation);
    free(resealed);
    reject_case(mutation, paired_digest);
    reject_case(paired, "");
    seal_and_reject(mutation);
    expect_line(report_path, "capture_verified\t1", "behavioral report did not verify the capture");
    expect_line(report_path, "behavior_equivalent\t0", "behavioral report claimed equivalence");
    mutate_fixture();
    work_path(path, "mutation/base/prepared/invalid.stderr");
    write_text(path, "different diagnostic\n");
    seal_and_reject(mutation);
    mutate_fixture();
    work_path(path, "mutation/base/prepared/program");
    write_text(path, "different executable\n");
    seal_and_reject(mutation);

    run_checked("mkdir -p '%s/bin' '%s/runner'", work, work);
    work_path(path, "bin/cc");
    write_executable(path, "#!/usr/bin/env bash\nexit 97\n");
    const char* old_path = getenv("PATH");
    int early_status = run(
        "PATH='%s/bin:%s' RUNNER_TEMP='%s/runner' BUSTER_COMPILER=unused BUSTER_BENCHMARK_BUILDS=unused "
        "BUSTER_SOURCE_ROOT='%s' '%s' capture '%s/ordinary' '%s/early-failure' > '%s/early.log' 2>&1",
        work, old_path != NULL ? old_path : "", work, root, script_path, work, work, work);
    if (early_status != 97)
    {
        fail_fixture("early capture failure exited with %d, expected 97", early_status);
    }
    work_path(path, "early-failure/state.tsv");
    expect_line(path, "status\tpartial", "early capture failure did not mark partial");
    work_path(path, "early-failure/files.sha256");
    if (path_exists(path))
    {
        fail_fixture("early capture failure left a seal");
    }
    work_path(path, "runner");
    if (!directory_empty(path))
    {
        fail_fixture("early capture failure left runner files");
    }
    checks += 1;
    cancellation_case();
    printf("zen5-qualify: %d checks passed (synthetic records and generic cancellation stand-ins)\n", checks);
}

int main(void)
{
    char scratch[] = "/tmp/zen5-qualify.XXXXXX";
    int result = 1;
    if (mkdtemp(scratch) == NULL)
    {
        fputs("tests/ci/zen5-qualify.c: cannot create temporary directory\n", stderr);
    }
    else
    {
        format_text(work, sizeof(work), "%s", scratch);
        atexit(cleanup_work);
        if (getcwd(root, sizeof(root)) == NULL)
        {
            fail_fixture("cannot get current directory");
        }
        run_all_cases();
        result = 0;
    }
    return result;
}
