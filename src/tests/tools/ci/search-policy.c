// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2027 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Fixture for the hosted search coordinator (src/buster/tools/ci/search.c): host detection and self-test, known-failure
// policy, plan matrix/seeds/version hash, and the operational cohort measure.
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

enum
{
    POLICY_MAX_PATH = 4096,
    POLICY_MAX_LINE = 1024,
    POLICY_MAX_OUTPUT = 16384,
    POLICY_MAX_SLOTS = 32,
    POLICY_MAX_ARGS = 64,
};

typedef struct PolicySlot PolicySlot;
struct PolicySlot
{
    uint32_t slot;
    uint32_t spare;
    uint32_t seed;
    uint32_t budget;
};

typedef struct PolicyPlan PolicyPlan;
struct PolicyPlan
{
    char version_hash[80];
    char modes_hash[80];
    char queue_state[32];
    uint64_t queue_count;
    uint32_t guaranteed;
    uint32_t spare_active;
    uint32_t total_slots;
    uint32_t budget;
    uint32_t slot_count;
    PolicySlot slots[POLICY_MAX_SLOTS];
};

typedef struct ArgList ArgList;
struct ArgList
{
    char* items[POLICY_MAX_ARGS];
    uint32_t count;
};

typedef struct PlanCase PlanCase;
struct PlanCase
{
    const char* binary;
    const char* modes;
    const char* known;
    const char* version_root;
    const char* queue_count;
    const char* seed;
    const char* revision;
    const char* run_id;
    const char* attempt;
    const char* matrix_path;
    const char* tsv_path;
    const char* github_output;
};

typedef struct CohortExpected CohortExpected;
struct CohortExpected
{
    const char* population;
    uint64_t exposed_judged;
    uint64_t detected;
    uint64_t missed;
    double rate;
    double wilson_lo;
    double wilson_hi;
    uint64_t unexposed;
    uint64_t unjudged;
    double median_lag;
    double median_cpu;
    double within_1h;
    double within_6h;
    double within_24h;
    double within_72h;
};

static bool expect(bool condition, const char* name)
{
    bool ok = condition;
    if (!ok)
    {
        fprintf(stderr, "search-policy: FAIL %s\n", name);
    }
    return ok;
}

static bool join_path(char* out, size_t size, const char* directory, const char* name)
{
    const int written = snprintf(out, size, "%s/%s", directory, name);
    return written > 0 && (size_t)written < size;
}

static bool write_file(const char* path, const char* text)
{
    FILE* const file = fopen(path, "wb");
    bool ok = file != NULL;
    if (ok)
    {
        const size_t length = strlen(text);
        ok = length == 0 || fwrite(text, 1, length, file) == length;
    }
    if (file != NULL)
    {
        ok = fclose(file) == 0 && ok;
    }
    return ok;
}

static bool append_file(const char* path, const char* text)
{
    FILE* const file = fopen(path, "ab");
    bool ok = file != NULL;
    if (ok)
    {
        const size_t length = strlen(text);
        ok = length == 0 || fwrite(text, 1, length, file) == length;
    }
    if (file != NULL)
    {
        ok = fclose(file) == 0 && ok;
    }
    return ok;
}

static char* read_file(const char* path, size_t* out_len)
{
    char* data = NULL;
    FILE* const file = fopen(path, "rb");
    size_t length = 0;
    size_t capacity = 0;
    bool ok = file != NULL;
    while (ok)
    {
        if (length + 1 >= capacity)
        {
            const size_t next = capacity == 0 ? 4096 : capacity * 2;
            char* const grown = realloc(data, next);
            ok = grown != NULL;
            if (ok)
            {
                data = grown;
                capacity = next;
            }
        }
        if (ok)
        {
            const size_t got = fread(data + length, 1, capacity - 1 - length, file);
            length += got;
            if (got == 0)
            {
                ok = !ferror(file);
                break;
            }
        }
    }
    if (file != NULL)
    {
        ok = fclose(file) == 0 && ok;
    }
    if (ok)
    {
        if (data == NULL)
        {
            data = malloc(1);
            ok = data != NULL;
        }
        if (ok)
        {
            data[length] = '\0';
        }
    }
    if (!ok)
    {
        free(data);
        data = NULL;
    }
    if (out_len != NULL)
    {
        *out_len = ok ? length : 0;
    }
    return data;
}

static bool copy_file(const char* source, const char* target)
{
    size_t length = 0;
    char* const data = read_file(source, &length);
    bool ok = data != NULL;
    if (ok)
    {
        FILE* const file = fopen(target, "wb");
        ok = file != NULL;
        if (ok)
        {
            ok = length == 0 || fwrite(data, 1, length, file) == length;
            ok = fclose(file) == 0 && ok;
        }
    }
    free(data);
    return ok;
}

static bool files_equal(const char* first, const char* second)
{
    size_t first_len = 0;
    size_t second_len = 0;
    char* const first_text = read_file(first, &first_len);
    char* const second_text = read_file(second, &second_len);
    const bool ok = first_text != NULL && second_text != NULL && first_len == second_len && memcmp(first_text, second_text, first_len) == 0;
    free(first_text);
    free(second_text);
    return ok;
}

static void read_all(int fd, char* output, size_t cap, size_t* out_len)
{
    size_t used = 0;
    char chunk[1024];
    bool done = false;
    while (!done)
    {
        const ssize_t got = read(fd, chunk, sizeof(chunk));
        if (got > 0)
        {
            for (ssize_t i = 0; i < got; i += 1)
            {
                if (used + 1 < cap)
                {
                    output[used] = chunk[i];
                    used += 1;
                }
            }
        }
        else if (got < 0 && errno == EINTR)
        {
            continue;
        }
        else
        {
            done = true;
        }
    }
    if (cap > 0)
    {
        output[used] = '\0';
    }
    *out_len = used;
}

static bool run_command(char* const argv[], char* output, size_t cap, size_t* out_len, int* out_status)
{
    int fds[2] = { -1, -1 };
    bool ok = cap > 0 && output != NULL && argv != NULL && argv[0] != NULL && pipe(fds) == 0;
    pid_t pid = -1;
    if (ok)
    {
        pid = fork();
        if (pid == 0)
        {
            (void)close(fds[0]);
            if (dup2(fds[1], STDOUT_FILENO) < 0 || dup2(fds[1], STDERR_FILENO) < 0)
            {
                _exit(127);
            }
            if (fds[1] > STDERR_FILENO)
            {
                (void)close(fds[1]);
            }
            (void)execvp(argv[0], argv);
            _exit(127);
        }
        if (pid > 0)
        {
            (void)close(fds[1]);
            read_all(fds[0], output, cap, out_len);
            (void)close(fds[0]);
            int status = 0;
            pid_t waited = -1;
            bool waiting = true;
            while (waiting)
            {
                waited = waitpid(pid, &status, 0);
                waiting = waited < 0 && errno == EINTR;
            }
            ok = waited == pid;
            if (ok)
            {
                *out_status = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
            }
        }
        else
        {
            ok = false;
            (void)close(fds[0]);
            (void)close(fds[1]);
        }
    }
    else
    {
        if (fds[0] >= 0)
        {
            (void)close(fds[0]);
        }
        if (fds[1] >= 0)
        {
            (void)close(fds[1]);
        }
        if (output != NULL && cap > 0)
        {
            output[0] = '\0';
        }
        if (out_len != NULL)
        {
            *out_len = 0;
        }
    }
    return ok;
}

static bool mkdir_p(const char* path)
{
    char copy[POLICY_MAX_PATH];
    const int n = snprintf(copy, sizeof(copy), "%s", path);
    bool ok = n > 0 && (size_t)n < sizeof(copy);
    for (char* p = ok ? copy + 1 : NULL; ok && p != NULL && *p != '\0'; p += 1)
    {
        if (*p == '/')
        {
            *p = '\0';
            ok = mkdir(copy, 0755) == 0 || errno == EEXIST;
            *p = '/';
        }
    }
    if (ok)
    {
        ok = mkdir(copy, 0755) == 0 || errno == EEXIST;
    }
    return ok;
}

static void remove_tree(const char* directory)
{
    DIR* const dir = opendir(directory);
    if (dir != NULL)
    {
        struct dirent* entry = readdir(dir);
        while (entry != NULL)
        {
            if (strcmp(entry->d_name, ".") != 0 && strcmp(entry->d_name, "..") != 0)
            {
                char path[POLICY_MAX_PATH];
                if (join_path(path, sizeof(path), directory, entry->d_name))
                {
                    struct stat st;
                    if (lstat(path, &st) == 0 && S_ISDIR(st.st_mode))
                    {
                        remove_tree(path);
                    }
                    else
                    {
                        (void)unlink(path);
                    }
                }
            }
            entry = readdir(dir);
        }
        (void)closedir(dir);
    }
    (void)rmdir(directory);
}

static bool resolve_repo_file(char* out, size_t cap, const char* relative)
{
    const int direct = snprintf(out, cap, "%s", relative);
    bool ok = direct > 0 && (size_t)direct < cap && access(out, R_OK) == 0;
    if (!ok)
    {
        char source[POLICY_MAX_PATH];
        const int copied = snprintf(source, sizeof(source), "%s", __FILE__);
        char* const slash = copied > 0 && (size_t)copied < sizeof(source) ? strrchr(source, '/') : NULL;
        if (slash != NULL)
        {
            *slash = '\0';
            const int written = snprintf(out, cap, "%s/../../../../%s", source, relative);
            ok = written > 0 && (size_t)written < cap && access(out, R_OK) == 0;
        }
    }
    return ok;
}

static bool parse_u64_text(const char* text, uint64_t* out)
{
    char* end = NULL;
    errno = 0;
    const bool starts_digit = text != NULL && text[0] >= '0' && text[0] <= '9';
    const unsigned long long value = starts_digit ? strtoull(text, &end, 10) : 0;
    const bool ok = starts_digit && end != text && *end == '\0' && errno == 0;
    if (ok)
    {
        *out = (uint64_t)value;
    }
    return ok;
}

static bool parse_double_text(const char* text, double* out)
{
    char* end = NULL;
    double value = 0.0;
    errno = 0;
    bool ok = text != NULL;
    if (ok)
    {
        value = strtod(text, &end);
        ok = end != text && *end == '\0' && errno == 0;
    }
    if (ok)
    {
        *out = value;
    }
    return ok;
}

static bool parse_plan_tsv(const char* text, PolicyPlan* plan)
{
    memset(plan, 0, sizeof(*plan));
    bool ok = true;
    const char* p = text;
    while (ok && p != NULL && *p != '\0')
    {
        const char* const nl = strchr(p, '\n');
        const size_t length = nl != NULL ? (size_t)(nl - p) : strlen(p);
        char line[POLICY_MAX_LINE];
        ok = length < sizeof(line);
        if (ok)
        {
            memcpy(line, p, length);
            line[length] = '\0';
            if (strncmp(line, "revision\t", 9) == 0)
            {
                // The fixture does not need the revision line.
            }
            else if (strncmp(line, "attempt\t", 8) == 0)
            {
                uint64_t value = 0;
                ok = parse_u64_text(line + 8, &value) && value >= 1 && value <= 1000;
            }
            else if (strncmp(line, "version_hash\t", 13) == 0)
            {
                const int written = snprintf(plan->version_hash, sizeof(plan->version_hash), "%s", line + 13);
                ok = written > 0 && (size_t)written < sizeof(plan->version_hash);
            }
            else if (strncmp(line, "modes_hash\t", 11) == 0)
            {
                const int written = snprintf(plan->modes_hash, sizeof(plan->modes_hash), "%s", line + 11);
                ok = written > 0 && (size_t)written < sizeof(plan->modes_hash);
            }
            else if (strncmp(line, "queue_state\t", 12) == 0)
            {
                const int written = snprintf(plan->queue_state, sizeof(plan->queue_state), "%s", line + 12);
                ok = written > 0 && (size_t)written < sizeof(plan->queue_state);
            }
            else if (strncmp(line, "queue_count\t", 12) == 0)
            {
                ok = parse_u64_text(line + 12, &plan->queue_count);
            }
            else if (strncmp(line, "guaranteed\t", 11) == 0)
            {
                uint64_t value = 0;
                ok = parse_u64_text(line + 11, &value) && value <= UINT32_MAX;
                if (ok)
                {
                    plan->guaranteed = (uint32_t)value;
                }
            }
            else if (strncmp(line, "spare_active\t", 13) == 0)
            {
                uint64_t value = 0;
                ok = parse_u64_text(line + 13, &value) && value <= UINT32_MAX;
                if (ok)
                {
                    plan->spare_active = (uint32_t)value;
                }
            }
            else if (strncmp(line, "total_slots\t", 12) == 0)
            {
                uint64_t value = 0;
                ok = parse_u64_text(line + 12, &value) && value <= UINT32_MAX;
                if (ok)
                {
                    plan->total_slots = (uint32_t)value;
                }
            }
            else if (strncmp(line, "budget\t", 7) == 0)
            {
                uint64_t value = 0;
                ok = parse_u64_text(line + 7, &value) && value <= UINT32_MAX;
                if (ok)
                {
                    plan->budget = (uint32_t)value;
                }
            }
            else if (strncmp(line, "slot\t", 5) == 0)
            {
                uint64_t slot_num = 0;
                uint64_t spare_num = 0;
                uint64_t seed_num = 0;
                uint64_t budget_num = 0;
                char* rest = line + 5;
                const char* const slot_text = strsep(&rest, "\t");
                const char* const spare_text = rest != NULL ? strsep(&rest, "\t") : NULL;
                const char* const seed_text = rest != NULL ? strsep(&rest, "\t") : NULL;
                const char* const budget_text = rest != NULL ? strsep(&rest, "\t") : NULL;
                ok = slot_text != NULL && spare_text != NULL && seed_text != NULL && budget_text != NULL && rest == NULL &&
                     parse_u64_text(slot_text, &slot_num) && parse_u64_text(spare_text, &spare_num) &&
                     parse_u64_text(seed_text, &seed_num) && parse_u64_text(budget_text, &budget_num) &&
                     slot_num <= UINT32_MAX && spare_num <= 1 && seed_num <= UINT32_MAX && budget_num <= UINT32_MAX &&
                     plan->slot_count < POLICY_MAX_SLOTS;
                if (ok)
                {
                    PolicySlot* const slot = &plan->slots[plan->slot_count];
                    slot->slot = (uint32_t)slot_num;
                    slot->spare = (uint32_t)spare_num;
                    slot->seed = (uint32_t)seed_num;
                    slot->budget = (uint32_t)budget_num;
                    plan->slot_count += 1;
                }
            }
            else
            {
                ok = false;
            }
        }
        p = nl != NULL ? nl + 1 : p + length;
    }
    return ok;
}

static bool parse_plan_matrix(const char* text, PolicySlot* slots, uint32_t capacity, uint32_t* out_count)
{
    const size_t length = text != NULL ? strlen(text) : 0;
    bool ok = length >= 14 && strncmp(text, "{\"include\":[", 12) == 0 && text[length - 2] == ']' && text[length - 1] == '}';
    uint32_t count = 0;
    const char* p = text != NULL ? text : "";
    while (ok)
    {
        const char* const marker = strstr(p, "\"slot\":");
        if (marker == NULL)
        {
            break;
        }
        unsigned slot = 0;
        unsigned spare = 0;
        unsigned seed = 0;
        unsigned budget = 0;
        const int matched = sscanf(marker, "\"slot\":%u,\"spare\":%u,\"seed\":%u,\"budget\":%u", &slot, &spare, &seed, &budget);
        ok = matched == 4 && count < capacity && spare <= 1;
        if (ok)
        {
            slots[count].slot = (uint32_t)slot;
            slots[count].spare = (uint32_t)spare;
            slots[count].seed = (uint32_t)seed;
            slots[count].budget = (uint32_t)budget;
            count += 1;
        }
        p = marker + 7;
    }
    if (ok)
    {
        *out_count = count;
    }
    return ok;
}

static bool load_plan(const char* path, PolicyPlan* plan)
{
    char* const text = read_file(path, NULL);
    const bool ok = text != NULL && parse_plan_tsv(text, plan);
    free(text);
    return ok;
}

static bool plan_seeds_equal(const PolicyPlan* first, const PolicyPlan* second)
{
    bool equal = first->slot_count == second->slot_count;
    for (uint32_t i = 0; equal && i < first->slot_count; i += 1)
    {
        equal = first->slots[i].seed == second->slots[i].seed;
    }
    return equal;
}

static bool is_sha256_hex(const char* text)
{
    const size_t length = strlen(text);
    bool ok = length == 64;
    for (size_t i = 0; ok && i < 64; i += 1)
    {
        const char c = text[i];
        ok = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
    }
    return ok;
}

static double absolute_difference(double first, double second)
{
    return first > second ? first - second : second - first;
}

static ArgList new_args(void)
{
    ArgList args = { 0 };
    return args;
}

static void arg_push(ArgList* args, const char* value)
{
    if (args->count + 1 < POLICY_MAX_ARGS)
    {
        args->items[args->count] = (char*)value;
        args->count += 1;
        args->items[args->count] = NULL;
    }
}

static void arg_push_option(ArgList* args, const char* name, const char* value)
{
    if (value != NULL)
    {
        arg_push(args, name);
        arg_push(args, value);
    }
}

static PlanCase default_plan_case(const char* binary, const char* modes, const char* known)
{
    PlanCase spec = { 0 };
    spec.binary = binary;
    spec.modes = modes;
    spec.known = known;
    spec.queue_count = "0";
    spec.revision = "abc123";
    spec.run_id = "42";
    spec.attempt = "1";
    return spec;
}

static bool run_plan(const PlanCase* spec, int* status)
{
    ArgList args = new_args();
    arg_push(&args, spec->binary);
    arg_push(&args, "plan");
    arg_push_option(&args, "--queue-count", spec->queue_count);
    arg_push_option(&args, "--modes", spec->modes);
    arg_push_option(&args, "--known", spec->known);
    arg_push_option(&args, "--version-root", spec->version_root);
    arg_push_option(&args, "--seed", spec->seed);
    arg_push_option(&args, "--revision", spec->revision);
    arg_push_option(&args, "--run-id", spec->run_id);
    arg_push_option(&args, "--attempt", spec->attempt);
    arg_push_option(&args, "--out-matrix", spec->matrix_path);
    arg_push_option(&args, "--out-tsv", spec->tsv_path);
    arg_push_option(&args, "--github-output", spec->github_output);
    char output[POLICY_MAX_OUTPUT];
    size_t length = 0;
    const bool ran = run_command(args.items, output, sizeof(output), &length, status);
    return ran;
}

static bool run_cohort(const char* binary, const char* defects, const char* out_path, int* status)
{
    char output[POLICY_MAX_OUTPUT];
    size_t length = 0;
    char* argv[] = {
        (char*)binary,
        "cohort",
        "--defects",
        (char*)defects,
        "--out",
        (char*)out_path,
        NULL,
    };
    const bool ran = run_command(argv, output, sizeof(output), &length, status);
    return ran;
}

static bool test_host_and_self(const char* binary)
{
    bool ok = true;
    char output[POLICY_MAX_OUTPUT];
    size_t length = 0;
    int status = -1;
    char* self_argv[] = {
        (char*)binary,
        "--self-test",
        NULL,
    };
    const bool self_ran = run_command(self_argv, output, sizeof(output), &length, &status);
    ok = expect(self_ran && status == 0 && strstr(output, "PASS") != NULL, "search --self-test exits 0 and prints PASS") && ok;
    char* host_argv[] = {
        (char*)binary,
        "host",
        NULL,
    };
    const bool host_ran = run_command(host_argv, output, sizeof(output), &length, &status);
    const bool host_ok = host_ran && status == 0 && (strcmp(output, "v3\n") == 0 || strcmp(output, "vector\n") == 0);
    ok = expect(host_ok, "search host prints v3 or vector") && ok;
    return ok;
}

static bool expect_known_status(const char* binary, const char* modes, const char* known_path, const char* content, bool accepted, const char* name)
{
    const bool wrote = write_file(known_path, content);
    PlanCase spec = default_plan_case(binary, modes, known_path);
    int status = -1;
    const bool ran = wrote && run_plan(&spec, &status);
    return expect(ran && (accepted ? status == 0 : status != 0), name);
}

static bool test_known_policy(const char* binary, const char* modes, const char* known, const char* directory)
{
    bool ok = true;
    char path[POLICY_MAX_PATH];
    const bool joined = join_path(path, sizeof(path), directory, "policy-known.tsv");
    ok = expect(joined, "known policy scratch path") && ok;
    if (joined)
    {
        PlanCase spec = default_plan_case(binary, modes, known);
        int status = -1;
        const bool ran = run_plan(&spec, &status);
        ok = expect(ran && status == 0, "real known.tsv is accepted") && ok;
        ok = expect_known_status(binary, modes, path, "*\t*\t*\t*foo*\tknown_gap\t#1\tnote\n", false, "wildcard KIND is rejected") && ok;
        ok = expect_known_status(binary, modes, path, "wf_gen\twrong\t*\t*foo*\tknown_gap\t#1\tnote\n", false, "known_gap on wrong is rejected") && ok;
        ok = expect_known_status(binary, modes, path, "wf_gen\tcrash\t*\t*foo*\tknown_gap\t#1\tnote\n", false, "known_gap on crash is rejected") && ok;
        ok = expect_known_status(binary, modes, path, "wf_gen\tmalformed\t*\t*foo*\tknown_gap\t#1\tnote\n", false, "known_gap on malformed is rejected") && ok;
        ok = expect_known_status(binary, modes, path, "wf_gen\ttimeout\t*\t*foo*\tknown_gap\t#1\tnote\n", false, "known_gap on timeout is rejected") && ok;
        ok = expect_known_status(binary, modes, path, "wf_gen\tbad-outcome\t*\t*foo*\tknown_gap\t#1\tnote\n", false, "known_gap on bad-outcome is rejected") && ok;
        ok = expect_known_status(binary, modes, path, "wf_gen\twrong\t*\t*foo*\tknown_fallback\t#1\tnote\n", false, "known_fallback on wrong is rejected") && ok;
        ok = expect_known_status(binary, modes, path, "wf_tokfuzz\tsplit\t*\t*foo*\toracle_split\t-\tnote\n", false, "oracle_split on split is rejected") && ok;
        ok = expect_known_status(binary, modes, path, "wf_tokfuzz\tsplit\t*\t*foo*\tknown_defect\t#9999\tnote\n", true, "known_defect on split with #NNNN and literal pattern is accepted") && ok;
        ok = expect_known_status(binary, modes, path, "wf_gen\twrong\t*\t*foo*\tknown_defect\t-\tnote\n", false, "known_defect without #NNNN is rejected") && ok;
        ok = expect_known_status(binary, modes, path, "wf_gen\trefused\t*\t*foo*\tknown_defect\t-\tnote\n", false, "known_defect without #NNNN on refused is rejected") && ok;
        ok = expect_known_status(binary, modes, path, "wf_gen\twrong\t*\t*\tknown_defect\t#9999\tnote\n", false, "known_defect with wildcard message is rejected") && ok;
        ok = expect_known_status(binary, modes, path, "wf_gen\twrong\t*\t**\tknown_defect\t#9999\tnote\n", false, "known_defect with ** wildcard message is rejected") && ok;
        ok = expect_known_status(binary, modes, path, "wf_gen\twrong\t*\t?*\tknown_defect\t#9999\tnote\n", false, "known_defect with ?* wildcard message is rejected") && ok;
        ok = expect_known_status(binary, modes, path, "wf_gen\trefused\t*\t*\tknown_defect\t#9999\tnote\n", false, "known_defect with wildcard message on refused is rejected") && ok;
        ok = expect_known_status(binary, modes, path, "bogus_tool\trefused\t*\t*foo*\tknown_gap\t#1\tnote\n", false, "unknown TOOL is rejected") && ok;
        ok = expect_known_status(binary, modes, path, "wf_gen\tbogus_kind\t*\t*foo*\tknown_gap\t#1\tnote\n", false, "unknown KIND is rejected") && ok;
        ok = expect_known_status(binary, modes, path, "wf_gen\twrong\t*\t*bytes from*\tknown_defect\t#9999\tnote\n", true, "known_defect with issue ref and specific message is accepted") && ok;
        ok = expect_known_status(binary, modes, path, "wf_gen\twrong\t*\t*bytes from*\tknown_defect\t#9999\tnote\r\n", false, "CRLF line endings are rejected") && ok;
        ok = expect_known_status(binary, modes, path, "wf_gen\twrong\t*\t*bytes from*\tknown_defect\t#9999\n", false, "six-column known row is rejected") && ok;
        ok = expect_known_status(binary, modes, path, "wf_gen\twrong\t*\t*bytes from*\tknown_defect\t#9999\tnote\textra\n", false, "eight-column known row is rejected") && ok;
    }
    return ok;
}

static bool test_plan_queue(const char* binary, const char* modes, const char* known, const char* directory)
{
    bool ok = true;
    char matrix_path[POLICY_MAX_PATH];
    char tsv_path[POLICY_MAX_PATH];
    bool joined = join_path(matrix_path, sizeof(matrix_path), directory, "queue-0.json");
    joined = join_path(tsv_path, sizeof(tsv_path), directory, "queue-0.tsv") && joined;
    ok = expect(joined, "queue-count 0 scratch paths") && ok;
    if (joined)
    {
        PlanCase spec = default_plan_case(binary, modes, known);
        spec.matrix_path = matrix_path;
        spec.tsv_path = tsv_path;
        int status = -1;
        const bool ran = run_plan(&spec, &status);
        ok = expect(ran && status == 0, "plan --queue-count 0 succeeds") && ok;
        PolicyPlan plan = { 0 };
        const bool loaded = ran && status == 0 && load_plan(tsv_path, &plan);
        ok = expect(loaded, "plan --queue-count 0 tsv parses") && ok;
        if (loaded)
        {
            const bool counts_ok = plan.slot_count == 8 && plan.total_slots == 8 && plan.guaranteed == 2 && plan.spare_active == 6 && plan.queue_count == 0 && strcmp(plan.queue_state, "empty") == 0;
            ok = expect(counts_ok, "queue-count 0 has 2 guaranteed and 6 spare slots") && ok;
            uint32_t guaranteed_count = 0;
            uint32_t spare_count = 0;
            bool slots_ok = plan.slot_count == 8;
            bool seeds_ok = plan.slot_count == 8;
            for (uint32_t i = 0; i < plan.slot_count; i += 1)
            {
                const PolicySlot* const slot = &plan.slots[i];
                slots_ok = slots_ok && slot->slot == i && slot->budget == 1800;
                if (slot->spare == 0)
                {
                    guaranteed_count += 1;
                }
                else if (slot->spare == 1)
                {
                    spare_count += 1;
                }
                else
                {
                    slots_ok = false;
                }
                seeds_ok = seeds_ok && slot->seed >= 1 && slot->seed <= 0xFFFFFF;
                for (uint32_t j = 0; j < i; j += 1)
                {
                    seeds_ok = seeds_ok && plan.slots[j].seed != slot->seed;
                }
            }
            ok = expect(slots_ok && guaranteed_count == 2 && spare_count == 6 && plan.slots[0].spare == 0 && plan.slots[1].spare == 0 && plan.slots[2].spare == 1 && plan.slots[7].spare == 1, "queue-count 0 has 2 guaranteed with spare 0 and 6 spare with spare 1") && ok;
            ok = expect(seeds_ok, "queue-count 0 has distinct non-zero 24-bit seeds") && ok;
            char* const matrix_text = read_file(matrix_path, NULL);
            PolicySlot matrix_slots[POLICY_MAX_SLOTS];
            uint32_t matrix_count = 0;
            bool matrix_ok = matrix_text != NULL && parse_plan_matrix(matrix_text, matrix_slots, POLICY_MAX_SLOTS, &matrix_count) && matrix_count == plan.slot_count;
            for (uint32_t i = 0; matrix_ok && i < matrix_count; i += 1)
            {
                matrix_ok = matrix_slots[i].slot == plan.slots[i].slot && matrix_slots[i].spare == plan.slots[i].spare && matrix_slots[i].seed == plan.slots[i].seed && matrix_slots[i].budget == plan.slots[i].budget;
            }
            ok = expect(matrix_ok, "plan matrix JSON matches TSV slots") && ok;
            free(matrix_text);
        }
    }
    const char* const busy_counts[2] = { "1", "5" };
    for (uint32_t index = 0; index < 2; index += 1)
    {
        const int matrix_written = snprintf(matrix_path, sizeof(matrix_path), "%s/queue-%s.json", directory, busy_counts[index]);
        const int tsv_written = snprintf(tsv_path, sizeof(tsv_path), "%s/queue-%s.tsv", directory, busy_counts[index]);
        const bool paths_ok = matrix_written > 0 && (size_t)matrix_written < sizeof(matrix_path) && tsv_written > 0 && (size_t)tsv_written < sizeof(tsv_path);
        ok = expect(paths_ok, "busy queue scratch paths") && ok;
        if (paths_ok)
        {
            PlanCase spec = default_plan_case(binary, modes, known);
            spec.queue_count = busy_counts[index];
            spec.matrix_path = matrix_path;
            spec.tsv_path = tsv_path;
            int status = -1;
            const bool ran = run_plan(&spec, &status);
            ok = expect(ran && status == 0, "busy queue plan succeeds") && ok;
            PolicyPlan plan = { 0 };
            const bool loaded = ran && status == 0 && load_plan(tsv_path, &plan);
            ok = expect(loaded, "busy queue tsv parses") && ok;
            if (loaded)
            {
                const uint64_t expected_count = index == 0 ? 1 : 5;
                const bool slots_ok = plan.slot_count == 2 && plan.total_slots == 2 && plan.guaranteed == 2 && plan.spare_active == 0 && plan.queue_count == expected_count && strcmp(plan.queue_state, "busy") == 0 && plan.slots[0].slot == 0 && plan.slots[1].slot == 1 && plan.slots[0].spare == 0 && plan.slots[1].spare == 0 && plan.slots[0].seed >= 1 && plan.slots[0].seed <= 0xFFFFFF && plan.slots[1].seed >= 1 && plan.slots[1].seed <= 0xFFFFFF && plan.slots[0].seed != plan.slots[1].seed;
                ok = expect(slots_ok, "busy queue has 2 guaranteed slots only") && ok;
            }
        }
    }
    return ok;
}

static bool test_plan_reproducible(const char* binary, const char* modes, const char* known, const char* directory)
{
    bool ok = true;
    char matrix_a[POLICY_MAX_PATH];
    char tsv_a[POLICY_MAX_PATH];
    char matrix_b[POLICY_MAX_PATH];
    char tsv_b[POLICY_MAX_PATH];
    char matrix_c[POLICY_MAX_PATH];
    char tsv_c[POLICY_MAX_PATH];
    char matrix_d[POLICY_MAX_PATH];
    char tsv_d[POLICY_MAX_PATH];
    bool joined = join_path(matrix_a, sizeof(matrix_a), directory, "repro-a.json");
    joined = join_path(tsv_a, sizeof(tsv_a), directory, "repro-a.tsv") && joined;
    joined = join_path(matrix_b, sizeof(matrix_b), directory, "repro-b.json") && joined;
    joined = join_path(tsv_b, sizeof(tsv_b), directory, "repro-b.tsv") && joined;
    joined = join_path(matrix_c, sizeof(matrix_c), directory, "repro-c.json") && joined;
    joined = join_path(tsv_c, sizeof(tsv_c), directory, "repro-c.tsv") && joined;
    joined = join_path(matrix_d, sizeof(matrix_d), directory, "repro-d.json") && joined;
    joined = join_path(tsv_d, sizeof(tsv_d), directory, "repro-d.tsv") && joined;
    ok = expect(joined, "reproducible plan scratch paths") && ok;
    if (joined)
    {
        PlanCase spec = default_plan_case(binary, modes, known);
        spec.revision = "repro-rev";
        spec.run_id = "777";
        spec.attempt = "3";
        spec.matrix_path = matrix_a;
        spec.tsv_path = tsv_a;
        int status_a = -1;
        bool ran_a = run_plan(&spec, &status_a);
        spec.matrix_path = matrix_b;
        spec.tsv_path = tsv_b;
        int status_b = -1;
        bool ran_b = run_plan(&spec, &status_b);
        ok = expect(ran_a && status_a == 0 && ran_b && status_b == 0, "reproducible plan runs succeed") && ok;
        const bool same = ran_a && status_a == 0 && ran_b && status_b == 0 && files_equal(matrix_a, matrix_b) && files_equal(tsv_a, tsv_b);
        ok = expect(same, "same revision, run-id and attempt give identical matrix and TSV") && ok;
        PolicyPlan plan_a = { 0 };
        const bool loaded_a = ran_a && status_a == 0 && load_plan(tsv_a, &plan_a);
        spec.matrix_path = matrix_c;
        spec.tsv_path = tsv_c;
        spec.run_id = "778";
        int status_c = -1;
        const bool ran_c = run_plan(&spec, &status_c);
        PolicyPlan plan_c = { 0 };
        const bool loaded_c = ran_c && status_c == 0 && load_plan(tsv_c, &plan_c);
        ok = expect(loaded_a && loaded_c && !plan_seeds_equal(&plan_a, &plan_c), "changing --run-id changes seeds") && ok;
        spec.matrix_path = matrix_d;
        spec.tsv_path = tsv_d;
        spec.run_id = "777";
        spec.attempt = "4";
        int status_d = -1;
        const bool ran_d = run_plan(&spec, &status_d);
        PolicyPlan plan_d = { 0 };
        const bool loaded_d = ran_d && status_d == 0 && load_plan(tsv_d, &plan_d);
        ok = expect(loaded_a && loaded_d && !plan_seeds_equal(&plan_a, &plan_d), "changing --attempt changes seeds") && ok;
    }
    return ok;
}

static bool test_plan_seeds(const char* binary, const char* modes, const char* known, const char* directory)
{
    bool ok = true;
    char tsv_path[POLICY_MAX_PATH];
    const bool joined = join_path(tsv_path, sizeof(tsv_path), directory, "seed-wrap.tsv");
    ok = expect(joined, "seed wrap scratch path") && ok;
    if (joined)
    {
        PlanCase spec = default_plan_case(binary, modes, known);
        spec.seed = "16777215";
        spec.tsv_path = tsv_path;
        int status = -1;
        const bool ran = run_plan(&spec, &status);
        ok = expect(ran && status == 0, "plan --seed 16777215 succeeds") && ok;
        PolicyPlan plan = { 0 };
        const bool loaded = ran && status == 0 && load_plan(tsv_path, &plan);
        ok = expect(loaded, "seed wrap tsv parses") && ok;
        if (loaded)
        {
            bool wrap_ok = plan.slot_count >= 2;
            for (uint32_t i = 0; wrap_ok && i < plan.slot_count; i += 1)
            {
                const uint32_t expected = i == 0 ? 0xFFFFFF : i;
                wrap_ok = plan.slots[i].seed == expected && plan.slots[i].seed != 0;
            }
            ok = expect(wrap_ok && plan.slots[0].seed == 16777215 && plan.slots[1].seed == 1, "seed 16777215 wraps cleanly to non-zero 1 on the next slot") && ok;
        }
    }
    PlanCase reject = default_plan_case(binary, modes, known);
    reject.seed = "0";
    int status = -1;
    bool ran = run_plan(&reject, &status);
    ok = expect(ran && status != 0, "plan --seed 0 is rejected") && ok;
    reject.seed = "16777216";
    status = -1;
    ran = run_plan(&reject, &status);
    ok = expect(ran && status != 0, "plan --seed 16777216 is rejected") && ok;
    return ok;
}

static bool test_plan_version_hash(const char* binary, const char* modes, const char* known, const char* directory)
{
    bool ok = true;
    char modes_copy[POLICY_MAX_PATH];
    char known_copy[POLICY_MAX_PATH];
    char vroot_dir[POLICY_MAX_PATH];
    char tsv_base[POLICY_MAX_PATH];
    char tsv_modes[POLICY_MAX_PATH];
    char tsv_known[POLICY_MAX_PATH];
    char tsv_src[POLICY_MAX_PATH];
    bool joined = join_path(modes_copy, sizeof(modes_copy), directory, "hash-modes-copy.tsv");
    joined = join_path(known_copy, sizeof(known_copy), directory, "hash-known-copy.tsv") && joined;
    joined = join_path(vroot_dir, sizeof(vroot_dir), directory, "hash-vroot") && joined;
    joined = join_path(tsv_base, sizeof(tsv_base), directory, "hash-base-out.tsv") && joined;
    joined = join_path(tsv_modes, sizeof(tsv_modes), directory, "hash-modes-out.tsv") && joined;
    joined = join_path(tsv_known, sizeof(tsv_known), directory, "hash-known-out.tsv") && joined;
    joined = join_path(tsv_src, sizeof(tsv_src), directory, "hash-src-out.tsv") && joined;
    ok = expect(joined, "version hash scratch paths") && ok;
    if (joined)
    {
        ok = expect(copy_file(modes, modes_copy) && copy_file(known, known_copy), "copy real modes and known tables") && ok;
        PlanCase spec = default_plan_case(binary, modes_copy, known_copy);
        spec.tsv_path = tsv_base;
        int status = -1;
        bool ran = run_plan(&spec, &status);
        PolicyPlan base_plan = { 0 };
        const bool loaded_base = ran && status == 0 && load_plan(tsv_base, &base_plan);
        ok = expect(loaded_base, "baseline plan for version hash succeeds") && ok;
        ok = expect(loaded_base && is_sha256_hex(base_plan.version_hash) && is_sha256_hex(base_plan.modes_hash), "version_hash and modes_hash are 64 hex digits") && ok;
        const bool modes_appended = append_file(modes_copy, "# fixture modes hash change\n");
        spec.tsv_path = tsv_modes;
        status = -1;
        ran = modes_appended && run_plan(&spec, &status);
        PolicyPlan modes_plan = { 0 };
        const bool loaded_modes = ran && status == 0 && load_plan(tsv_modes, &modes_plan);
        ok = expect(loaded_modes && strcmp(modes_plan.version_hash, base_plan.version_hash) == 0, "modifying modes.tsv leaves version_hash unchanged (#7187)") && ok;
        ok = expect(loaded_modes && strcmp(modes_plan.modes_hash, base_plan.modes_hash) != 0, "modifying modes.tsv changes modes_hash") && ok;
        const bool restored = copy_file(modes, modes_copy) && append_file(known_copy, "# fixture version hash change\n");
        spec.tsv_path = tsv_known;
        status = -1;
        ran = restored && run_plan(&spec, &status);
        PolicyPlan known_plan = { 0 };
        const bool loaded_known = ran && status == 0 && load_plan(tsv_known, &known_plan);
        ok = expect(loaded_known && strcmp(known_plan.version_hash, base_plan.version_hash) != 0, "modifying known.tsv changes version_hash") && ok;
        ok = expect(loaded_known && strcmp(known_plan.modes_hash, base_plan.modes_hash) == 0, "modifying known.tsv leaves modes_hash unchanged") && ok;

        // Modifying a frozen generator source under --version-root changes version_hash.
        static const char* const vfiles[] = {
            "src/buster/tools/ci/search.c",
            "src/tests/compiler/search.h",
            "src/tests/compiler/gen_model.h",
            "src/tests/compiler/gen.c",
            "src/tests/compiler/calls.c",
            "src/tests/compiler/tokfuzz.c",
            "src/tests/compiler/opt/diff.c",
            "src/tests/compiler/fuzz.c",
        };
        bool copied_vroot = copy_file(known, known_copy);
        for (uint32_t i = 0; copied_vroot && i < sizeof(vfiles) / sizeof(vfiles[0]); i += 1)
        {
            char src_real[POLICY_MAX_PATH];
            char dst_file[POLICY_MAX_PATH];
            char dst_dir[POLICY_MAX_PATH];
            copied_vroot = resolve_repo_file(src_real, sizeof(src_real), vfiles[i]) &&
                           join_path(dst_file, sizeof(dst_file), vroot_dir, vfiles[i]);
            if (copied_vroot)
            {
                snprintf(dst_dir, sizeof(dst_dir), "%s", dst_file);
                char* const slash = strrchr(dst_dir, '/');
                if (slash != NULL)
                {
                    *slash = '\0';
                    copied_vroot = mkdir_p(dst_dir);
                }
                copied_vroot = copied_vroot && copy_file(src_real, dst_file);
            }
        }
        spec.version_root = vroot_dir;
        spec.tsv_path = tsv_src;
        PolicyPlan copied_plan = { 0 };
        const bool same = copied_vroot && run_plan(&spec, &status) && status == 0 && load_plan(tsv_src, &copied_plan) &&
                          strcmp(copied_plan.version_hash, base_plan.version_hash) == 0 && strcmp(copied_plan.modes_hash, base_plan.modes_hash) == 0;
        ok = expect(same, "copying the version inputs preserves both hashes") && ok;
        // Change just one input at a time. An edit to the table alone can change a generated program.
        for (uint32_t i = 0; i < sizeof(vfiles) / sizeof(vfiles[0]); i += 1)
        {
            char original[POLICY_MAX_PATH];
            char copy[POLICY_MAX_PATH];
            const bool ready = copied_vroot && resolve_repo_file(original, sizeof(original), vfiles[i]) &&
                               join_path(copy, sizeof(copy), vroot_dir, vfiles[i]) && append_file(copy, "\n// fixture version bump\n");
            PolicyPlan src_plan = { 0 };
            const bool changed = ready && run_plan(&spec, &status) && status == 0 && load_plan(tsv_src, &src_plan) &&
                                 strcmp(src_plan.version_hash, base_plan.version_hash) != 0 && strcmp(src_plan.modes_hash, base_plan.modes_hash) == 0;
            const bool restored_source = ready && copy_file(original, copy);
            ok = expect(changed && restored_source, vfiles[i]) && ok;
        }
    }
    return ok;
}

static bool test_plan_github_output(const char* binary, const char* modes, const char* known, const char* directory)
{
    bool ok = true;
    char matrix_path[POLICY_MAX_PATH];
    char tsv_path[POLICY_MAX_PATH];
    char github_path[POLICY_MAX_PATH];
    bool joined = join_path(matrix_path, sizeof(matrix_path), directory, "github.json");
    joined = join_path(tsv_path, sizeof(tsv_path), directory, "github.tsv") && joined;
    joined = join_path(github_path, sizeof(github_path), directory, "github-output.txt") && joined;
    ok = expect(joined, "github output scratch paths") && ok;
    if (joined)
    {
        (void)unlink(github_path);
        PlanCase spec = default_plan_case(binary, modes, known);
        spec.matrix_path = matrix_path;
        spec.tsv_path = tsv_path;
        spec.github_output = github_path;
        int status = -1;
        const bool ran = run_plan(&spec, &status);
        ok = expect(ran && status == 0, "plan with --github-output succeeds") && ok;
        if (ran && status == 0)
        {
            char* const github_text = read_file(github_path, NULL);
            char* const matrix_text = read_file(matrix_path, NULL);
            PolicyPlan plan = { 0 };
            const bool parsed = load_plan(tsv_path, &plan);
            char expected[POLICY_MAX_OUTPUT];
            const int written = github_text != NULL && matrix_text != NULL && parsed ? snprintf(expected, sizeof(expected),
                "matrix=%s\nversion_hash=%s\nmodes_hash=%s\nqueue_state=empty\nqueue_count=0\ntotal_slots=8\n",
                matrix_text, plan.version_hash, plan.modes_hash) : -1;
            const bool exact = written > 0 && (size_t)written < sizeof(expected) && github_text != NULL && strcmp(github_text, expected) == 0;
            ok = expect(exact, "--github-output writes matrix, version_hash, modes_hash, queue_state, queue_count and total_slots") && ok;
            free(github_text);
            free(matrix_text);
        }
    }
    return ok;
}

static bool test_plan(const char* binary, const char* modes, const char* known, const char* directory)
{
    bool ok = true;
    ok = expect(test_plan_queue(binary, modes, known, directory), "plan queue counts") && ok;
    ok = expect(test_plan_reproducible(binary, modes, known, directory), "plan reproducible seeds") && ok;
    ok = expect(test_plan_seeds(binary, modes, known, directory), "plan seeds") && ok;
    ok = expect(test_plan_version_hash(binary, modes, known, directory), "plan version hash") && ok;
    ok = expect(test_plan_github_output(binary, modes, known, directory), "plan github output") && ok;
    return ok;
}

static bool check_cohort_row(const char* row_text, const CohortExpected* expected)
{
    char copy[POLICY_MAX_LINE];
    const int copied = snprintf(copy, sizeof(copy), "%s", row_text);
    bool ok = copied > 0 && (size_t)copied < sizeof(copy);
    if (ok)
    {
        char* rest = copy;
        const char* cols[15];
        uint32_t count = 0;
        while (count < 15 && rest != NULL)
        {
            cols[count++] = strsep(&rest, "\t");
        }
        ok = count == 15 && rest == NULL;
        if (ok)
        {
            uint64_t exposed_judged = 0;
            uint64_t detected = 0;
            uint64_t missed = 0;
            double rate = 0.0;
            double low = 0.0;
            double high = 0.0;
            uint64_t unexposed = 0;
            uint64_t unjudged = 0;
            double median_lag = 0.0;
            double median_cpu = 0.0;
            double w1 = 0.0;
            double w6 = 0.0;
            double w24 = 0.0;
            double w72 = 0.0;
            ok = strcmp(cols[0], expected->population) == 0 &&
                 parse_u64_text(cols[1], &exposed_judged) && exposed_judged == expected->exposed_judged &&
                 parse_u64_text(cols[2], &detected) && detected == expected->detected &&
                 parse_u64_text(cols[3], &missed) && missed == expected->missed &&
                 parse_double_text(cols[4], &rate) && absolute_difference(rate, expected->rate) < 0.0001 &&
                 parse_double_text(cols[5], &low) && absolute_difference(low, expected->wilson_lo) <= 0.001 &&
                 parse_double_text(cols[6], &high) && absolute_difference(high, expected->wilson_hi) <= 0.001 &&
                 parse_u64_text(cols[7], &unexposed) && unexposed == expected->unexposed &&
                 parse_u64_text(cols[8], &unjudged) && unjudged == expected->unjudged &&
                 parse_double_text(cols[9], &median_lag) && absolute_difference(median_lag, expected->median_lag) < 0.000001 &&
                 parse_double_text(cols[10], &median_cpu) && absolute_difference(median_cpu, expected->median_cpu) < 0.000001 &&
                 parse_double_text(cols[11], &w1) && absolute_difference(w1, expected->within_1h) < 0.0001 &&
                 parse_double_text(cols[12], &w6) && absolute_difference(w6, expected->within_6h) < 0.0001 &&
                 parse_double_text(cols[13], &w24) && absolute_difference(w24, expected->within_24h) < 0.0001 &&
                 parse_double_text(cols[14], &w72) && absolute_difference(w72, expected->within_72h) < 0.0001;
        }
    }
    return ok;
}

static bool expect_cohort_rejected(const char* binary, const char* defects_path, const char* out_path, const char* content, const char* name)
{
    const bool wrote = write_file(defects_path, content);
    int status = -1;
    const bool ran = wrote && run_cohort(binary, defects_path, out_path, &status);
    return expect(ran && status != 0, name);
}

static bool test_cohort(const char* binary, const char* directory)
{
    bool ok = true;
    char defects_path[POLICY_MAX_PATH];
    char output_path[POLICY_MAX_PATH];
    bool joined = join_path(defects_path, sizeof(defects_path), directory, "defects.tsv");
    joined = join_path(output_path, sizeof(output_path), directory, "cohort.tsv") && joined;
    ok = expect(joined, "cohort scratch paths") && ok;
    if (joined)
    {
        static const char defects[] =
            "# fixture operational cohort\n"
            "s1\tstopped\t1\t1\t1000\t8200\t4.5\t1\tlag 2h\n"
            "s2\tstopped\t1\t1\t2000\t23600\t1.5\t1\tlag 6h\n"
            "s3\tstopped\t1\t0\t0\t0\t99.0\t1\tmissed\n"
            "s4\tstopped\t1\t0\t0\t0\t88.0\t1\tmissed\n"
            "s5\tstopped\t0\t0\t0\t0\t77.0\t1\tunexposed\n"
            "s6\tstopped\t1\t0\t0\t0\t66.0\t0\tunjudged\n"
            "i1\tintroduced\t1\t1\t10000\t13600\t0.5\t1\tlag 1h\n"
            "i2\tintroduced\t1\t1\t10000\t28000\t2.5\t1\tlag 5h\n"
            "i3\tintroduced\t1\t1\t10000\t20800\t1.5\t1\tlag 3h\n"
            "i4\tintroduced\t1\t0\t0\t0\t50.0\t1\tmissed\n"
            "i5\tintroduced\t1\t0\t0\t0\t60.0\t1\tmissed\n"
            "o1\tolder\t1\t1\t50000\t86000\t5.25\t1\tlag 10h\n"
            "o2\tolder\t1\t1\t50000\t64400\t1.25\t1\tlag 4h\n"
            "o3\tolder\t1\t0\t0\t0\t70.0\t1\tmissed\n"
            "o4\tolder\t1\t0\t0\t0\t80.0\t1\tmissed\n"
            "o5\tolder\t1\t0\t0\t0\t90.0\t1\tmissed\n";
        ok = expect(write_file(defects_path, defects), "write synthetic defects TSV") && ok;
        int status = -1;
        const bool ran = run_cohort(binary, defects_path, output_path, &status);
        ok = expect(ran && status == 0, "cohort accepts well-formed defects TSV") && ok;
        if (ran && status == 0)
        {
            char* const text = read_file(output_path, NULL);
            const char header[] = "population\texposed_judged\tdetected\tmissed\trate\twilson95_lo\twilson95_hi\tunexposed\tunjudged\tmedian_lag_h\tmedian_cpu_h\twithin_1h\twithin_6h\twithin_24h\twithin_72h\n";
            const bool header_ok = text != NULL && strncmp(text, header, sizeof(header) - 1) == 0;
            ok = expect(header_ok, "cohort output header") && ok;
            CohortExpected expected[3];
            memset(expected, 0, sizeof(expected));
            expected[0].population = "stopped";
            expected[0].exposed_judged = 4;
            expected[0].detected = 2;
            expected[0].missed = 2;
            expected[0].rate = 0.5;
            expected[0].wilson_lo = 0.15;
            expected[0].wilson_hi = 0.85;
            expected[0].unexposed = 1;
            expected[0].unjudged = 1;
            expected[0].median_lag = 4.0;
            expected[0].median_cpu = 3.0;
            expected[0].within_1h = 0.0;
            expected[0].within_6h = 0.5;
            expected[0].within_24h = 0.5;
            expected[0].within_72h = 0.5;
            expected[1].population = "introduced";
            expected[1].exposed_judged = 5;
            expected[1].detected = 3;
            expected[1].missed = 2;
            expected[1].rate = 0.6;
            expected[1].wilson_lo = 0.2307;
            expected[1].wilson_hi = 0.8824;
            expected[1].unexposed = 0;
            expected[1].unjudged = 0;
            expected[1].median_lag = 3.0;
            expected[1].median_cpu = 1.5;
            expected[1].within_1h = 0.2;
            expected[1].within_6h = 0.6;
            expected[1].within_24h = 0.6;
            expected[1].within_72h = 0.6;
            expected[2].population = "older";
            expected[2].exposed_judged = 5;
            expected[2].detected = 2;
            expected[2].missed = 3;
            expected[2].rate = 0.4;
            expected[2].wilson_lo = 0.1176;
            expected[2].wilson_hi = 0.7693;
            expected[2].unexposed = 0;
            expected[2].unjudged = 0;
            expected[2].median_lag = 7.0;
            expected[2].median_cpu = 3.25;
            expected[2].within_1h = 0.0;
            expected[2].within_6h = 0.2;
            expected[2].within_24h = 0.4;
            expected[2].within_72h = 0.4;
            if (header_ok)
            {
                const char* p = text + sizeof(header) - 1;
                for (uint32_t i = 0; i < 3; i += 1)
                {
                    const char* const nl = strchr(p, '\n');
                    const bool line_ok = nl != NULL && (size_t)(nl - p) < POLICY_MAX_LINE;
                    char row[POLICY_MAX_LINE];
                    bool row_ok = false;
                    if (line_ok)
                    {
                        const size_t length = (size_t)(nl - p);
                        memcpy(row, p, length);
                        row[length] = '\0';
                        row_ok = check_cohort_row(row, &expected[i]);
                        p = nl + 1;
                    }
                    ok = expect(row_ok, "cohort row keeps population separate with exact counts, Wilson bounds, medians and detection windows") && ok;
                }
                ok = expect(*p == '\0', "cohort output has exactly three population rows") && ok;
            }
            free(text);
        }
    }
    char malformed_path[POLICY_MAX_PATH];
    char malformed_out[POLICY_MAX_PATH];
    bool malformed_joined = join_path(malformed_path, sizeof(malformed_path), directory, "malformed-defects.tsv");
    malformed_joined = join_path(malformed_out, sizeof(malformed_out), directory, "malformed-cohort.tsv") && malformed_joined;
    ok = expect(malformed_joined, "malformed cohort scratch paths") && ok;
    if (malformed_joined)
    {
        ok = expect_cohort_rejected(binary, malformed_path, malformed_out, "bad1\tbogus\t1\t1\t0\t3600\t1.0\t1\tnote\n", "cohort rejects invalid population name") && ok;
        ok = expect_cohort_rejected(binary, malformed_path, malformed_out, "bad2\tstopped\t1\t1\t0\t3600\t1.0\t1\n", "cohort rejects 8-column row") && ok;
        ok = expect_cohort_rejected(binary, malformed_path, malformed_out, "bad2b\tstopped\t1\t1\t0\t3600\t1.0\t1\tnote\textra\n", "cohort rejects 10-column row") && ok;
        ok = expect_cohort_rejected(binary, malformed_path, malformed_out, "bad3\tstopped\t2\t1\t0\t3600\t1.0\t1\tnote\n", "cohort rejects exposed=2") && ok;
        ok = expect_cohort_rejected(binary, malformed_path, malformed_out, "bad4\tstopped\t1\t1\t0\t3600\tnotanumber\t1\tnote\n", "cohort rejects non-numeric cpu_h") && ok;
        ok = expect_cohort_rejected(binary, malformed_path, malformed_out, "bad5\tstopped\t1\t1\t0\t3600\t-1.0\t1\tnote\n", "cohort rejects negative cpu_h") && ok;
        ok = expect_cohort_rejected(binary, malformed_path, malformed_out, "bad6\tstopped\t0\t1\t0\t3600\t1.0\t1\tnote\n", "cohort rejects exposed=0 with detected=1") && ok;
        ok = expect_cohort_rejected(binary, malformed_path, malformed_out, "bad7\tstopped\t1\t1\t5000\t3600\t1.0\t1\tnote\n", "cohort rejects t_det < t_intro") && ok;
    }
    return ok;
}

static bool run_compare_ex(
    const char* binary,
    const char* subcmd,
    const char* manifest,
    const char* snapshots,
    const char* defects,
    bool final_after_extension,
    const char* out_tsv,
    const char* out_md,
    int* status)
{
    char output[POLICY_MAX_OUTPUT];
    size_t length = 0;
    ArgList args = new_args();
    arg_push(&args, binary);
    arg_push(&args, subcmd);
    arg_push_option(&args, "--manifest", manifest);
    arg_push_option(&args, "--snapshots", snapshots);
    arg_push_option(&args, "--defects", defects);
    if (final_after_extension)
    {
        arg_push(&args, "--final-after-extension");
    }
    arg_push_option(&args, "--out-tsv", out_tsv);
    arg_push_option(&args, "--out-md", out_md);
    const bool ran = run_command(args.items, output, sizeof(output), &length, status);
    return ran;
}

static bool run_compare(const char* binary, const char* manifest, const char* snapshots, const char* defects, const char* out_tsv, const char* out_md, int* status)
{
    return run_compare_ex(binary, "compare", manifest, snapshots, defects, false, out_tsv, out_md, status);
}

static bool expect_compare_rejected(const char* binary, const char* manifest, const char* snapshots, const char* defects, const char* out_tsv, const char* name)
{
    int status = -1;
    const bool ran = run_compare(binary, manifest, snapshots, defects, out_tsv, NULL, &status);
    return expect(ran && status != 0, name);
}

static bool make_dir_simple(const char* path)
{
    return mkdir(path, 0755) == 0 || errno == EEXIST;
}

static bool write_synthetic_job_dir(
    const char* job_dir,
    const char* cohort_id,
    const char* snapshot_id,
    uint32_t job_id,
    uint32_t slot_val,
    uint32_t jobs_val,
    const char* revision,
    const char* order,
    uint32_t budget,
    const char* old_vhash,
    const char* old_thash,
    uint32_t old_seed,
    const char* new_vhash,
    const char* new_thash,
    uint32_t new_seed,
    const char* mhash,
    const char* tools,
    const char* profiles,
    bool all_profiles,
    uint32_t max_batches,
    bool scoring_eligible,
    bool old_ok,
    bool new_ok,
    bool tamper_old_scoring,
    bool truncate_new_run)
{
    char old_dir[POLICY_MAX_PATH];
    char new_dir[POLICY_MAX_PATH];
    char old_run[POLICY_MAX_PATH];
    char new_run[POLICY_MAX_PATH];
    char paired_path[POLICY_MAX_PATH];
    bool ok = join_path(old_dir, sizeof(old_dir), job_dir, "old") &&
              join_path(new_dir, sizeof(new_dir), job_dir, "new") &&
              join_path(old_run, sizeof(old_run), old_dir, "run.tsv") &&
              join_path(new_run, sizeof(new_run), new_dir, "run.tsv") &&
              join_path(paired_path, sizeof(paired_path), job_dir, "paired.tsv") &&
              make_dir_simple(job_dir) && make_dir_simple(old_dir) && make_dir_simple(new_dir);
    if (ok)
    {
        char buf[2048];
        snprintf(buf, sizeof(buf),
                 "revision\t%s\nversion\tv0\nversion_hash\t%s\ntools_hash\t%s\nmodes_hash\t%s\nhost\tv3\nslot\t%u\nattempt\t1\nseed\t%u\nbudget_sec\t%u\njobs\t%u\n"
                 "wall_sec\t%u.00\ncpu_hours\t1.0000\nchild_cpu_sec\t3600.000\nchild_cpu_hours\t1.000000\n"
                 "effective_tools\t%s\nmissing_tools\tnone\neffective_profiles\t%s\nall_host_profiles\t%u\n"
                 "max_batches\t%u\nbatch_cases\t0\nscoring_eligible\t%u\n"
                 "batches\t4\ncomplete_batches\t%u\nincomplete_batches\t%u\nsetup_errors\t0\ncases_total\t100\ncases_compared\t100\n"
                 "unique_candidates\t0\nshrunk_candidates\t0\n",
                 revision, old_vhash, old_thash, mhash, slot_val, old_seed, budget, jobs_val, budget,
                 tools, profiles, all_profiles ? 1 : 0, max_batches,
                 (scoring_eligible || tamper_old_scoring) ? 1 : 0,
                 old_ok ? 4 : 3, old_ok ? 0 : 1);
        ok = write_file(old_run, buf);
        if (truncate_new_run)
        {
            snprintf(buf, sizeof(buf),
                     "revision\t%s\nversion\tv1\nversion_hash\t%s\ntools_hash\t%s\nmodes_hash\t%s\nhost\tv3\nslot\t%u\nattempt\t1\nseed\t%u\nbudget_sec\t%u\njobs\t%u\n"
                     "wall_sec\t%u.00\ncpu_hours\t1.0000\nchild_cpu_sec\t3600.000\nchild_cpu_hours\t1.000000\n"
                     "effective_tools\t%s\nmissing_tools\tnone\neffective_profiles\t%s\nall_host_profiles\t%u\n"
                     "max_batches\t%u\nbatch_cases\t0\nscoring_eligible\t%u\n"
                     "batches\t4\n",
                     revision, new_vhash, new_thash, mhash, slot_val, new_seed, budget, jobs_val, budget,
                     tools, profiles, all_profiles ? 1 : 0, max_batches, scoring_eligible ? 1 : 0);
        }
        else
        {
            snprintf(buf, sizeof(buf),
                     "revision\t%s\nversion\tv1\nversion_hash\t%s\ntools_hash\t%s\nmodes_hash\t%s\nhost\tv3\nslot\t%u\nattempt\t1\nseed\t%u\nbudget_sec\t%u\njobs\t%u\n"
                     "wall_sec\t%u.00\ncpu_hours\t1.0000\nchild_cpu_sec\t3600.000\nchild_cpu_hours\t1.000000\n"
                     "effective_tools\t%s\nmissing_tools\tnone\neffective_profiles\t%s\nall_host_profiles\t%u\n"
                     "max_batches\t%u\nbatch_cases\t0\nscoring_eligible\t%u\n"
                     "batches\t4\ncomplete_batches\t%u\nincomplete_batches\t%u\nsetup_errors\t0\ncases_total\t100\ncases_compared\t100\n"
                     "unique_candidates\t0\nshrunk_candidates\t0\n",
                     revision, new_vhash, new_thash, mhash, slot_val, new_seed, budget, jobs_val, budget,
                     tools, profiles, all_profiles ? 1 : 0, max_batches,
                     scoring_eligible ? 1 : 0,
                     new_ok ? 4 : 3, new_ok ? 0 : 1);
        }
        ok = ok && write_file(new_run, buf);
        const char* const pstat = (old_ok && new_ok) ? (scoring_eligible ? "complete" : "smoke")
                                  : (old_ok || new_ok) ? "partial" : "lost";
        snprintf(buf, sizeof(buf),
                 "cohort_id\t%s\nsnapshot_id\t%s\njob\t%u\nslot\t%u\njobs\t%u\nrevision\t%s\ntimestamp_utc\t1800000000\norder\t%s\n"
                 "budget_sec_each\t%u\nold_version\tv0\nold_version_hash\t%s\nold_tools_hash\t%s\nold_seed\t%u\n"
                 "new_version\tv1\nnew_version_hash\t%s\nnew_tools_hash\t%s\nnew_seed\t%u\nmodes_hash\t%s\n"
                 "effective_tools\t%s\neffective_profiles\t%s\nall_host_profiles\t%u\n"
                 "old_effective_tools\t%s\nnew_effective_tools\t%s\n"
                 "old_missing_tools\tnone\nnew_missing_tools\tnone\nmax_batches\t%u\nbatch_cases\t0\n"
                 "old_scoring_eligible\t%u\nnew_scoring_eligible\t%u\nscoring_eligible\t%u\n"
                 "old_rc\t%u\nnew_rc\t%u\nold_complete\t%u\nnew_complete\t%u\nstatus\t%s\n"
                 "old_child_cpu_hours\t1.000000\nnew_child_cpu_hours\t1.000000\n",
                 cohort_id, snapshot_id, job_id, slot_val, jobs_val, revision, order, budget,
                 old_vhash, old_thash, old_seed, new_vhash, new_thash, new_seed, mhash,
                 tools, profiles, all_profiles ? 1 : 0, tools, tools, max_batches,
                 (scoring_eligible || tamper_old_scoring) ? 1 : 0, scoring_eligible ? 1 : 0,
                 (scoring_eligible || tamper_old_scoring) ? 1 : 0,
                 old_ok ? 0 : 1, new_ok ? 0 : 1, old_ok ? 1 : 0, new_ok ? 1 : 0, pstat);
        ok = ok && write_file(paired_path, buf);
    }
    return ok;
}

static bool test_compare_aggregate_12_jobs(
    const char* binary,
    const char* plan_path,
    const char* hash_v0,
    const char* thash_v0,
    const char* hash_v1,
    const char* thash_v1,
    const char* mhash,
    const char* directory)
{
    bool ok = true;
    char* const plan_txt = read_file(plan_path, NULL);
    ok = expect(plan_txt != NULL, "read 12-job compare-plan") && ok;
    unsigned seeds_old[12] = { 0 };
    unsigned seeds_new[12] = { 0 };
    char orders[12][16];
    uint32_t parsed = 0;
    if (plan_txt != NULL)
    {
        const char* p = plan_txt;
        while ((p = strstr(p, "\njob\t")) != NULL && parsed < 12)
        {
            unsigned j = 0;
            unsigned bud = 0;
            if (sscanf(p + 1, "job\t%u\t%15[^\t]\t%u\t%u\t%u\t", &j, orders[parsed], &bud, &seeds_old[parsed], &seeds_new[parsed]) == 5 && j == parsed)
            {
                parsed += 1;
            }
            p += 5;
        }
    }
    ok = expect(parsed == 12, "parsed all 12 planned jobs for aggregation tests") && ok;
    if (parsed == 12)
    {
        static const char full_tools[] = "gen,calls,tokfuzz,csmith,fuzz";
        static const char full_profs[] = "v3/base/plain,v3/v3/plain";
        char root_ok[POLICY_MAX_PATH];
        char root_miss[POLICY_MAX_PATH];
        char root_dup[POLICY_MAX_PATH];
        char root_half[POLICY_MAX_PATH];
        char root_badseed[POLICY_MAX_PATH];
        char root_badord[POLICY_MAX_PATH];
        char root_tamper[POLICY_MAX_PATH];
        char root_smoke[POLICY_MAX_PATH];
        char root_trunc[POLICY_MAX_PATH];
        char root_badcpus[POLICY_MAX_PATH];
        char root_badslot[POLICY_MAX_PATH];
        char root_badthash[POLICY_MAX_PATH];
        char out_row[POLICY_MAX_PATH];
        char out_sum[POLICY_MAX_PATH];
        const bool paths_ok = join_path(root_ok, sizeof(root_ok), directory, "agg-ok") &&
                              join_path(root_miss, sizeof(root_miss), directory, "agg-miss") &&
                              join_path(root_dup, sizeof(root_dup), directory, "agg-dup") &&
                              join_path(root_half, sizeof(root_half), directory, "agg-half") &&
                              join_path(root_badseed, sizeof(root_badseed), directory, "agg-badseed") &&
                              join_path(root_badord, sizeof(root_badord), directory, "agg-badord") &&
                              join_path(root_tamper, sizeof(root_tamper), directory, "agg-tamper") &&
                              join_path(root_smoke, sizeof(root_smoke), directory, "agg-smoke") &&
                              join_path(root_trunc, sizeof(root_trunc), directory, "agg-trunc") &&
                              join_path(root_badcpus, sizeof(root_badcpus), directory, "agg-badcpus") &&
                              join_path(root_badslot, sizeof(root_badslot), directory, "agg-badslot") &&
                              join_path(root_badthash, sizeof(root_badthash), directory, "agg-badthash") &&
                              join_path(out_row, sizeof(out_row), directory, "agg-row.tsv") &&
                              join_path(out_sum, sizeof(out_sum), directory, "agg-sum.tsv") &&
                              make_dir_simple(root_ok) && make_dir_simple(root_miss) &&
                              make_dir_simple(root_dup) && make_dir_simple(root_half) &&
                              make_dir_simple(root_badseed) && make_dir_simple(root_badord) &&
                              make_dir_simple(root_tamper) && make_dir_simple(root_smoke) &&
                              make_dir_simple(root_trunc) && make_dir_simple(root_badcpus) &&
                              make_dir_simple(root_badslot) && make_dir_simple(root_badthash);
        ok = expect(paths_ok, "aggregation scratch dirs created") && ok;
        for (uint32_t j = 0; paths_ok && j < 12; j += 1)
        {
            char jname[32];
            char jdir[POLICY_MAX_PATH];
            snprintf(jname, sizeof(jname), "job-%02u", j);
            ok = join_path(jdir, sizeof(jdir), root_ok, jname) &&
                 write_synthetic_job_dir(jdir, "g2-2027-01-02", "snap-00", j, j, 4, "9c96aa4712", orders[j], 900,
                                         hash_v0, thash_v0, seeds_old[j], hash_v1, thash_v1, seeds_new[j], mhash,
                                         full_tools, full_profs, true, 0, true, true, true, false, false) && ok;
            if (j < 11)
            {
                ok = join_path(jdir, sizeof(jdir), root_miss, jname) &&
                     write_synthetic_job_dir(jdir, "g2-2027-01-02", "snap-00", j, j, 4, "9c96aa4712", orders[j], 900,
                                             hash_v0, thash_v0, seeds_old[j], hash_v1, thash_v1, seeds_new[j], mhash,
                                             full_tools, full_profs, true, 0, true, true, true, false, false) && ok;
            }
            ok = join_path(jdir, sizeof(jdir), root_dup, jname) &&
                 write_synthetic_job_dir(jdir, "g2-2027-01-02", "snap-00", j, j, 4, "9c96aa4712", orders[j], 900,
                                         hash_v0, thash_v0, seeds_old[j], hash_v1, thash_v1, seeds_new[j], mhash,
                                         full_tools, full_profs, true, 0, true, true, true, false, false) && ok;
            ok = join_path(jdir, sizeof(jdir), root_half, jname) &&
                 write_synthetic_job_dir(jdir, "g2-2027-01-02", "snap-00", j, j, 4, "9c96aa4712", orders[j], 900,
                                         hash_v0, thash_v0, seeds_old[j], hash_v1, thash_v1, seeds_new[j], mhash,
                                         full_tools, full_profs, true, 0, true, true, j != 5, false, false) && ok;
            ok = join_path(jdir, sizeof(jdir), root_badseed, jname) &&
                 write_synthetic_job_dir(jdir, "g2-2027-01-02", "snap-00", j, j, 4, "9c96aa4712", orders[j], 900,
                                         hash_v0, thash_v0, j == 4 ? (seeds_old[j] ^ 1) : seeds_old[j], hash_v1, thash_v1, seeds_new[j], mhash,
                                         full_tools, full_profs, true, 0, true, true, true, false, false) && ok;
            const char* const ord_flip = j == 2 ? (strcmp(orders[j], "old-first") == 0 ? "new-first" : "old-first") : orders[j];
            ok = join_path(jdir, sizeof(jdir), root_badord, jname) &&
                 write_synthetic_job_dir(jdir, "g2-2027-01-02", "snap-00", j, j, 4, "9c96aa4712", ord_flip, 900,
                                         hash_v0, thash_v0, seeds_old[j], hash_v1, thash_v1, seeds_new[j], mhash,
                                         full_tools, full_profs, true, 0, true, true, true, false, false) && ok;
            ok = join_path(jdir, sizeof(jdir), root_tamper, jname) &&
                 write_synthetic_job_dir(jdir, "g2-2027-01-02", "snap-00", j, j, 4, "9c96aa4712", orders[j], 900,
                                         hash_v0, thash_v0, seeds_old[j], hash_v1, thash_v1, seeds_new[j], mhash,
                                         j == 0 ? "gen" : full_tools, full_profs, true, j == 0 ? 3 : 0, j != 0, true, true, j == 0, false) && ok;
            ok = join_path(jdir, sizeof(jdir), root_smoke, jname) &&
                 write_synthetic_job_dir(jdir, "g2-2027-01-02", "snap-00", j, j, 4, "9c96aa4712", orders[j], 900,
                                         hash_v0, thash_v0, seeds_old[j], hash_v1, thash_v1, seeds_new[j], mhash,
                                         "gen", full_profs, true, 2, false, true, true, false, false) && ok;
            ok = join_path(jdir, sizeof(jdir), root_trunc, jname) &&
                 write_synthetic_job_dir(jdir, "g2-2027-01-02", "snap-00", j, j, 4, "9c96aa4712", orders[j], 900,
                                         hash_v0, thash_v0, seeds_old[j], hash_v1, thash_v1, seeds_new[j], mhash,
                                         full_tools, full_profs, true, 0, true, true, true, false, j == 7) && ok;
            ok = join_path(jdir, sizeof(jdir), root_badcpus, jname) &&
                 write_synthetic_job_dir(jdir, "g2-2027-01-02", "snap-00", j, j, j == 3 ? 1 : 4, "9c96aa4712", orders[j], 900,
                                         hash_v0, thash_v0, seeds_old[j], hash_v1, thash_v1, seeds_new[j], mhash,
                                         full_tools, full_profs, true, 0, true, true, true, false, false) && ok;
            ok = join_path(jdir, sizeof(jdir), root_badslot, jname) &&
                 write_synthetic_job_dir(jdir, "g2-2027-01-02", "snap-00", j, j == 1 ? 0 : j, 4, "9c96aa4712", orders[j], 900,
                                         hash_v0, thash_v0, seeds_old[j], hash_v1, thash_v1, seeds_new[j], mhash,
                                         full_tools, full_profs, true, 0, true, true, true, false, false) && ok;
            ok = join_path(jdir, sizeof(jdir), root_badthash, jname) &&
                 write_synthetic_job_dir(jdir, "g2-2027-01-02", "snap-00", j, j, 4, "9c96aa4712", orders[j], 900,
                                         hash_v0, thash_v0, seeds_old[j], hash_v1, j == 6 ? "none" : thash_v1, seeds_new[j], mhash,
                                         full_tools, full_profs, true, 0, true, true, true, false, false) && ok;
        }
        // Add a 13th duplicate directory claiming job 3 into root_dup!
        char dup_extra[POLICY_MAX_PATH];
        ok = paths_ok && join_path(dup_extra, sizeof(dup_extra), root_dup, "job-03-copy") &&
             write_synthetic_job_dir(dup_extra, "g2-2027-01-02", "snap-00", 3, 3, 4, "9c96aa4712", orders[3], 900,
                                     hash_v0, thash_v0, seeds_old[3], hash_v1, thash_v1, seeds_new[3], mhash,
                                     full_tools, full_profs, true, 0, true, true, true, false, false) && ok;

        char out[POLICY_MAX_OUTPUT];
        size_t len = 0;
        int rc = -1;
        // 1. Complete 12-job snapshot -> ONE checked 22-col 10800s cpus=4 balanced complete row carrying tools hashes.
        char* a_ok[] = {
            (char*)binary, "compare-aggregate", "--plan", (char*)plan_path, "--in-root", root_ok,
            "--snapshot-id", "snap-00", "--timestamp-utc", "1800000000",
            "--out-row", out_row, "--out-summary", out_sum, NULL,
        };
        ok = expect(run_command(a_ok, out, sizeof(out), &len, &rc) && rc == 0, "compare-aggregate 12/12 complete succeeds") && ok;
        char* rtxt = read_file(out_row, NULL);
        char* stxt = read_file(out_sum, NULL);
        ok = expect(rtxt != NULL && stxt != NULL &&
                    strncmp(rtxt, "snap-00\tg2-2027-01-02\t0\t1800000000\t9c96aa4712\t", 46) == 0 &&
                    strstr(rtxt, thash_v0) != NULL && strstr(rtxt, thash_v1) != NULL &&
                    strstr(rtxt, "\t4\t10800\t10800\t12.000000\t12.000000\tbalanced\t12\t12\tgen,calls,tokfuzz,csmith,fuzz\tv3/base/plain,v3/v3/plain\t1\tcomplete\n") != NULL &&
                    strstr(stxt, "jobs_complete\t12\n") != NULL && strstr(stxt, "old_first_complete\t6\n") != NULL &&
                    strstr(stxt, "new_first_complete\t6\n") != NULL && strstr(stxt, "cpus\t4\n") != NULL &&
                    strstr(stxt, "allocated_cpu_hours_each\t12.0000\n") != NULL && strstr(stxt, "status\tcomplete\n") != NULL,
                    "12-job aggregation carries tools hashes, planned cpus=4, sums 12x900s to 10800s (12.0 allocated CPU-h), 6/6 order and complete status") && ok;
        free(rtxt);
        free(stxt);

        // 2. Missing, duplicated, half-run, wrong-seed, wrong-order, tampered, truncated run.tsv, wrong cpus, wrong slot, wrong tools_hash MUST NOT produce complete!
        char* a_miss[] = { (char*)binary, "compare-aggregate", "--plan", (char*)plan_path, "--in-root", root_miss, "--snapshot-id", "snap-00", "--timestamp-utc", "1800000000", "--out-row", out_row, "--out-summary", out_sum, NULL };
        ok = expect(run_command(a_miss, out, sizeof(out), &len, &rc) && rc != 0, "compare-aggregate rejects missing 12th job") && ok;
        rtxt = read_file(out_row, NULL);
        stxt = read_file(out_sum, NULL);
        ok = expect(rtxt != NULL && stxt != NULL && strstr(rtxt, "\t0\tpartial\n") != NULL && strstr(stxt, "missing_jobs\t1\n") != NULL,
                    "missing job yields partial non-scoring row (never complete)") && ok;
        free(rtxt);
        free(stxt);

        char* a_dup[] = { (char*)binary, "compare-aggregate", "--plan", (char*)plan_path, "--in-root", root_dup, "--snapshot-id", "snap-00", "--timestamp-utc", "1800000000", "--out-row", out_row, "--out-summary", out_sum, NULL };
        ok = expect(run_command(a_dup, out, sizeof(out), &len, &rc) && rc != 0, "compare-aggregate rejects duplicated job") && ok;
        rtxt = read_file(out_row, NULL);
        stxt = read_file(out_sum, NULL);
        ok = expect(rtxt != NULL && stxt != NULL && strstr(rtxt, "\t0\tpartial\n") != NULL && strstr(stxt, "duplicate_jobs\t1\n") != NULL,
                    "repeated job yields partial non-scoring row with duplicate_jobs=1") && ok;
        free(rtxt);
        free(stxt);

        char* a_half[] = { (char*)binary, "compare-aggregate", "--plan", (char*)plan_path, "--in-root", root_half, "--snapshot-id", "snap-00", "--timestamp-utc", "1800000000", "--out-row", out_row, "--out-summary", out_sum, NULL };
        ok = expect(run_command(a_half, out, sizeof(out), &len, &rc) && rc != 0, "compare-aggregate rejects half-run job") && ok;
        rtxt = read_file(out_row, NULL);
        stxt = read_file(out_sum, NULL);
        ok = expect(rtxt != NULL && stxt != NULL && strstr(rtxt, "\t0\tpartial\n") != NULL && strstr(stxt, "partial_jobs\t1\n") != NULL,
                    "half-run job yields partial non-scoring row with partial_jobs=1") && ok;
        free(rtxt);
        free(stxt);

        char* a_bseed[] = { (char*)binary, "compare-aggregate", "--plan", (char*)plan_path, "--in-root", root_badseed, "--snapshot-id", "snap-00", "--timestamp-utc", "1800000000", "--out-row", out_row, "--out-summary", out_sum, NULL };
        char* a_bord[] = { (char*)binary, "compare-aggregate", "--plan", (char*)plan_path, "--in-root", root_badord, "--snapshot-id", "snap-00", "--timestamp-utc", "1800000000", "--out-row", out_row, "--out-summary", out_sum, NULL };
        char* a_tamp[] = { (char*)binary, "compare-aggregate", "--plan", (char*)plan_path, "--in-root", root_tamper, "--snapshot-id", "snap-00", "--timestamp-utc", "1800000000", "--out-row", out_row, "--out-summary", out_sum, NULL };
        char* a_trunc[] = { (char*)binary, "compare-aggregate", "--plan", (char*)plan_path, "--in-root", root_trunc, "--snapshot-id", "snap-00", "--timestamp-utc", "1800000000", "--out-row", out_row, "--out-summary", out_sum, NULL };
        char* a_bcpus[] = { (char*)binary, "compare-aggregate", "--plan", (char*)plan_path, "--in-root", root_badcpus, "--snapshot-id", "snap-00", "--timestamp-utc", "1800000000", "--out-row", out_row, "--out-summary", out_sum, NULL };
        char* a_bslot[] = { (char*)binary, "compare-aggregate", "--plan", (char*)plan_path, "--in-root", root_badslot, "--snapshot-id", "snap-00", "--timestamp-utc", "1800000000", "--out-row", out_row, "--out-summary", out_sum, NULL };
        char* a_bth[] = { (char*)binary, "compare-aggregate", "--plan", (char*)plan_path, "--in-root", root_badthash, "--snapshot-id", "snap-00", "--timestamp-utc", "1800000000", "--out-row", out_row, "--out-summary", out_sum, NULL };
        ok = expect(run_command(a_bseed, out, sizeof(out), &len, &rc) && rc != 0, "compare-aggregate rejects wrong seed vs plan") && ok;
        ok = expect(run_command(a_bord, out, sizeof(out), &len, &rc) && rc != 0, "compare-aggregate rejects wrong order vs plan") && ok;
        ok = expect(run_command(a_tamp, out, sizeof(out), &len, &rc) && rc != 0, "compare-aggregate rejects tampered scoring_eligible on capped/filtered job") && ok;
        ok = expect(run_command(a_trunc, out, sizeof(out), &len, &rc) && rc != 0, "compare-aggregate rejects run.tsv truncated after batches=4") && ok;
        ok = expect(run_command(a_bcpus, out, sizeof(out), &len, &rc) && rc != 0, "compare-aggregate rejects jobs=1 worker mismatch against cpus=4 plan") && ok;
        ok = expect(run_command(a_bslot, out, sizeof(out), &len, &rc) && rc != 0, "compare-aggregate rejects slot=0 mismatch on job 1") && ok;
        ok = expect(run_command(a_bth, out, sizeof(out), &len, &rc) && rc != 0, "compare-aggregate rejects missing/mismatched tools_hash on job 6") && ok;

        // 6. Capped/filtered 12-job smoke run stays visibly non-scoring (`scoring_eligible=0`, `status=smoke`).
        char* a_sm0[] = { (char*)binary, "compare-aggregate", "--plan", (char*)plan_path, "--in-root", root_smoke, "--snapshot-id", "snap-00", "--timestamp-utc", "1800000000", "--out-row", out_row, NULL };
        char* a_sm1[] = { (char*)binary, "compare-aggregate", "--plan", (char*)plan_path, "--in-root", root_smoke, "--snapshot-id", "snap-00", "--timestamp-utc", "1800000000", "--out-row", out_row, "--allow-smoke", NULL };
        ok = expect(run_command(a_sm0, out, sizeof(out), &len, &rc) && rc != 0, "compare-aggregate without --allow-smoke rejects smoke-only snapshot") && ok;
        ok = expect(run_command(a_sm1, out, sizeof(out), &len, &rc) && rc == 0, "compare-aggregate --allow-smoke writes smoke snapshot row") && ok;
        rtxt = read_file(out_row, NULL);
        ok = expect(rtxt != NULL && strstr(rtxt, "\tgen\tv3/base/plain,v3/v3/plain\t0\tsmoke\n") != NULL,
                    "smoke snapshot stays visibly non-scoring (scoring_eligible=0, status=smoke)") && ok;
        free(rtxt);
    }
    free(plan_txt);
    return ok;
}

static bool test_compare_plan_and_versions(const char* binary, const char* modes, const char* known, const char* directory)
{
    bool ok = true;
    char output_v0[POLICY_MAX_OUTPUT];
    char output_v1[POLICY_MAX_OUTPUT];
    size_t len0 = 0;
    size_t len1 = 0;
    int st0 = -1;
    int st1 = -1;
    char* av0[] = { (char*)binary, "version-hash", "--version", "v0", "--modes", (char*)modes, "--known", (char*)known, NULL };
    char* av1[] = { (char*)binary, "version-hash", "--version", "v1", "--modes", (char*)modes, "--known", (char*)known, NULL };
    ok = expect(run_command(av0, output_v0, sizeof(output_v0), &len0, &st0) && st0 == 0, "version-hash v0 succeeds") && ok;
    ok = expect(run_command(av1, output_v1, sizeof(output_v1), &len1, &st1) && st1 == 0, "version-hash v1 succeeds") && ok;
    const char* vh0 = strstr(output_v0, "version_hash\t");
    const char* vh1 = strstr(output_v1, "version_hash\t");
    const char* mh0 = strstr(output_v0, "modes_hash\t");
    const char* mh1 = strstr(output_v1, "modes_hash\t");
    char hash_v0[65] = { 0 };
    char hash_v1[65] = { 0 };
    char mhash0[65] = { 0 };
    char mhash1[65] = { 0 };
    if (vh0 != NULL && vh1 != NULL && mh0 != NULL && mh1 != NULL)
    {
        snprintf(hash_v0, sizeof(hash_v0), "%.64s", vh0 + 13);
        snprintf(hash_v1, sizeof(hash_v1), "%.64s", vh1 + 13);
        snprintf(mhash0, sizeof(mhash0), "%.64s", mh0 + 11);
        snprintf(mhash1, sizeof(mhash1), "%.64s", mh1 + 11);
    }
    ok = expect(is_sha256_hex(hash_v0) && is_sha256_hex(hash_v1) && strcmp(hash_v0, hash_v1) != 0, "v0 and v1 produce distinct 64-hex version hashes") && ok;
    ok = expect(is_sha256_hex(mhash0) && strcmp(mhash0, mhash1) == 0, "v0 and v1 share modes_hash") && ok;

    // Modifying modes.tsv leaves v1 version_hash unchanged (#7187 contract).
    char modes_copy[POLICY_MAX_PATH];
    if (join_path(modes_copy, sizeof(modes_copy), directory, "v1-modes-copy.tsv") && copy_file(modes, modes_copy) && append_file(modes_copy, "# v1 modes bump\n"))
    {
        char out_mod[POLICY_MAX_OUTPUT];
        size_t len_mod = 0;
        int st_mod = -1;
        char* av_mod[] = { (char*)binary, "version-hash", "--version", "v1", "--modes", modes_copy, "--known", (char*)known, NULL };
        const bool ran_mod = run_command(av_mod, out_mod, sizeof(out_mod), &len_mod, &st_mod) && st_mod == 0;
        const char* const vh_mod = ran_mod ? strstr(out_mod, "version_hash\t") : NULL;
        const char* const mh_mod = ran_mod ? strstr(out_mod, "modes_hash\t") : NULL;
        ok = expect(vh_mod != NULL && strncmp(vh_mod + 13, hash_v1, 64) == 0 && mh_mod != NULL && strncmp(mh_mod + 11, mhash1, 64) != 0,
                    "v1 version_hash is invariant to modes.tsv changes (#7187)") && ok;
    }

    // plan --version v1 uses v1 hash and distinct seeds from v0.
    char plan_v0[POLICY_MAX_PATH];
    char plan_v1[POLICY_MAX_PATH];
    if (join_path(plan_v0, sizeof(plan_v0), directory, "plan-v0.tsv") && join_path(plan_v1, sizeof(plan_v1), directory, "plan-v1.tsv"))
    {
        char o0[POLICY_MAX_OUTPUT];
        char o1[POLICY_MAX_OUTPUT];
        size_t l0 = 0;
        size_t l1 = 0;
        int r0 = -1;
        int r1 = -1;
        char* p0[] = { (char*)binary, "plan", "--version", "v0", "--queue-count", "0", "--revision", "rev-g2", "--run-id", "55", "--attempt", "1", "--modes", (char*)modes, "--known", (char*)known, "--out-tsv", plan_v0, NULL };
        char* p1[] = { (char*)binary, "plan", "--version", "v1", "--queue-count", "0", "--revision", "rev-g2", "--run-id", "55", "--attempt", "1", "--modes", (char*)modes, "--known", (char*)known, "--out-tsv", plan_v1, NULL };
        PolicyPlan pp0 = { 0 };
        PolicyPlan pp1 = { 0 };
        const bool both_ok = run_command(p0, o0, sizeof(o0), &l0, &r0) && r0 == 0 &&
                             run_command(p1, o1, sizeof(o1), &l1, &r1) && r1 == 0 &&
                             load_plan(plan_v0, &pp0) && load_plan(plan_v1, &pp1);
        ok = expect(both_ok && strcmp(pp0.version_hash, hash_v0) == 0 && strcmp(pp1.version_hash, hash_v1) == 0 && !plan_seeds_equal(&pp0, &pp1),
                    "plan --version v1 uses v1 version_hash and separate seeds from v0") && ok;
    }

    // tool-record + compare-plan: equal budgets, 6/6 alternating order, distinct non-zero 24-bit seeds, separate stores, consistent CPU range (1..16).
    char rec_v0[POLICY_MAX_PATH];
    char rec_v1[POLICY_MAX_PATH];
    char cplan0[POLICY_MAX_PATH];
    char cmat0[POLICY_MAX_PATH];
    char cplan1[POLICY_MAX_PATH];
    char cplan_wrap[POLICY_MAX_PATH];
    if (join_path(rec_v0, sizeof(rec_v0), directory, "tools-v0.tsv") &&
        join_path(rec_v1, sizeof(rec_v1), directory, "tools-v1.tsv") &&
        join_path(cplan0, sizeof(cplan0), directory, "cplan0.tsv") &&
        join_path(cmat0, sizeof(cmat0), directory, "cplan0.json") &&
        join_path(cplan1, sizeof(cplan1), directory, "cplan1.tsv") &&
        join_path(cplan_wrap, sizeof(cplan_wrap), directory, "cplan-wrap.tsv"))
    {
        char out[POLICY_MAX_OUTPUT];
        size_t len = 0;
        int rc = -1;
        char* tr0[] = {
            (char*)binary, "tool-record", "--version", "v0", "--known", (char*)known,
            "--search", (char*)binary, "--wf-gen", (char*)binary, "--wf-calls", (char*)binary,
            "--wf-tokfuzz", (char*)binary, "--wf-opt-diff", (char*)binary, "--out", rec_v0, NULL,
        };
        char* tr1[] = {
            (char*)binary, "tool-record", "--version", "v1", "--known", (char*)known,
            "--search", (char*)binary, "--wf-gen", (char*)binary, "--wf-calls", (char*)binary,
            "--wf-tokfuzz", (char*)binary, "--wf-opt-diff", (char*)binary, "--out", rec_v1, NULL,
        };
        char* tr_bad[] = {
            (char*)binary, "tool-record", "--version", "v0", "--known", (char*)known,
            "--search", (char*)binary, "--wf-gen", "/nonexistent-tool-bin", NULL,
        };
        ok = expect(run_command(tr0, out, sizeof(out), &len, &rc) && rc == 0 &&
                    run_command(tr1, out, sizeof(out), &len, &rc) && rc == 0,
                    "tool-record v0 and v1 succeed") && ok;
        ok = expect(run_command(tr_bad, out, sizeof(out), &len, &rc) && rc != 0,
                    "tool-record rejects missing executable") && ok;
        char* const rt0 = read_file(rec_v0, NULL);
        char* const rt1 = read_file(rec_v1, NULL);
        char thash_v0[65] = { 0 };
        char thash_v1[65] = { 0 };
        const char* const tp0 = rt0 != NULL ? strstr(rt0, "tools_hash\t") : NULL;
        const char* const tp1 = rt1 != NULL ? strstr(rt1, "tools_hash\t") : NULL;
        if (tp0 != NULL && tp1 != NULL)
        {
            snprintf(thash_v0, sizeof(thash_v0), "%.64s", tp0 + 11);
            snprintf(thash_v1, sizeof(thash_v1), "%.64s", tp1 + 11);
        }
        ok = expect(is_sha256_hex(thash_v0) && is_sha256_hex(thash_v1) && strcmp(thash_v0, thash_v1) != 0,
                    "tool-record emits distinct 64-hex tools_hash digests for v0 and v1") && ok;
        free(rt0);
        free(rt1);

        char* cp0[] = {
            (char*)binary, "compare-plan", "--cohort-id", "g2-2027-01-02", "--revision", "9c96aa4712",
            "--snapshot-index", "0", "--run-id", "700", "--attempt", "1",
            "--old-tools-record", rec_v0, "--new-tools-record", rec_v1,
            "--modes", (char*)modes, "--old-known", (char*)known, "--new-known", (char*)known,
            "--out-tsv", cplan0, "--out-matrix", cmat0, NULL,
        };
        ok = expect(run_command(cp0, out, sizeof(out), &len, &rc) && rc == 0, "compare-plan default 12-job snapshot succeeds") && ok;
        char* const txt0 = read_file(cplan0, NULL);
        char* const mat0 = read_file(cmat0, NULL);
        uint32_t old_first = 0;
        uint32_t new_first = 0;
        uint32_t jobs_seen = 0;
        bool job_rows_ok = txt0 != NULL && mat0 != NULL &&
                           strstr(txt0, "per_version_budget_sec\t900\n") != NULL &&
                           strstr(txt0, "discover_sec_each\t810\n") != NULL &&
                           strstr(txt0, "shrink_sec_each\t90\n") != NULL &&
                           strstr(txt0, "snapshot_cpu_hours_each\t12.0000\n") != NULL &&
                           strstr(txt0, "snapshot_discover_cpu_hours_each\t10.8000\n") != NULL &&
                           strstr(txt0, "snapshot_shrink_cpu_hours_each\t1.2000\n") != NULL &&
                           strstr(txt0, "stores\told,new\n") != NULL &&
                           strstr(txt0, hash_v0) != NULL && strstr(txt0, hash_v1) != NULL &&
                           strstr(txt0, thash_v0) != NULL && strstr(txt0, thash_v1) != NULL &&
                           strstr(mat0, "\"budget_each\":900") != NULL && strstr(mat0, "\"old_store\":\"old\",\"new_store\":\"new\"") != NULL;
        if (txt0 != NULL)
        {
            const char* p = txt0;
            while (job_rows_ok && (p = strstr(p, "\njob\t")) != NULL)
            {
                unsigned j = 0;
                unsigned bud = 0;
                unsigned s_old = 0;
                unsigned s_new = 0;
                char ord[32] = { 0 };
                char st_old[16] = { 0 };
                char st_new[16] = { 0 };
                const int m = sscanf(p + 1, "job\t%u\t%31[^\t]\t%u\t%u\t%u\t%15[^\t]\t%15[^\n]", &j, ord, &bud, &s_old, &s_new, st_old, st_new);
                job_rows_ok = m == 7 && j == jobs_seen && bud == 900 &&
                              s_old >= 1 && s_old <= 0xFFFFFF && s_new >= 1 && s_new <= 0xFFFFFF && s_old != s_new &&
                              strcmp(st_old, "old") == 0 && strcmp(st_new, "new") == 0;
                if (strcmp(ord, "old-first") == 0)
                {
                    old_first += 1;
                }
                else if (strcmp(ord, "new-first") == 0)
                {
                    new_first += 1;
                }
                else
                {
                    job_rows_ok = false;
                }
                jobs_seen += 1;
                p += 5;
            }
        }
        ok = expect(job_rows_ok && jobs_seen == 12 && old_first == 6 && new_first == 6,
                    "compare-plan produces 12 equal-budget alternating jobs (6 old-first, 6 new-first) with distinct non-zero seeds and separate stores") && ok;
        free(txt0);
        free(mat0);

        ok = expect(test_compare_aggregate_12_jobs(binary, cplan0, hash_v0, thash_v0, hash_v1, thash_v1, mhash0, directory),
                    "compare-aggregate 12-job snapshot checks") && ok;

        // Snapshot index 1 starts new-first.
        char* cp1[] = {
            (char*)binary, "compare-plan", "--cohort-id", "g2-2027-01-02", "--revision", "9c96aa4712",
            "--snapshot-index", "1", "--old-tools-record", rec_v0, "--new-tools-record", rec_v1,
            "--modes", (char*)modes, "--old-known", (char*)known, "--new-known", (char*)known,
            "--out-tsv", cplan1, NULL,
        };
        ok = expect(run_command(cp1, out, sizeof(out), &len, &rc) && rc == 0, "compare-plan snapshot-index 1 succeeds") && ok;
        char* const txt1 = read_file(cplan1, NULL);
        ok = expect(txt1 != NULL && strstr(txt1, "\njob\t0\tnew-first\t900\t") != NULL, "snapshot-index 1 alternates starting order to new-first") && ok;
        free(txt1);

        // Explicit seed wrap at 16777215 keeps non-zero distinct seeds.
        char* cpw[] = {
            (char*)binary, "compare-plan", "--cohort-id", "g2-wrap", "--jobs-per-snapshot", "2", "--job-budget", "60",
            "--seed", "16777215", "--modes", (char*)modes, "--old-known", (char*)known, "--new-known", (char*)known,
            "--out-tsv", cplan_wrap, NULL,
        };
        ok = expect(run_command(cpw, out, sizeof(out), &len, &rc) && rc == 0, "compare-plan seed 16777215 wrap succeeds") && ok;
        char* const txtw = read_file(cplan_wrap, NULL);
        ok = expect(txtw != NULL && strstr(txtw, "\njob\t0\told-first\t30\t16777215\t1\told\tnew\n") != NULL &&
                    strstr(txtw, "\njob\t1\tnew-first\t30\t2\t3\told\tnew\n") != NULL,
                    "compare-plan wraps explicit seed 16777215 cleanly without zeros or collisions") && ok;
        free(txtw);

        // Negative controls: odd budget, odd job count, >16 cpus, one-sided tools-record, identical version hashes, missing cohort-id.
        char* bad_odd_b[] = { (char*)binary, "compare-plan", "--cohort-id", "c", "--job-budget", "1801", "--modes", (char*)modes, "--old-known", (char*)known, "--new-known", (char*)known, NULL };
        char* bad_odd_j[] = { (char*)binary, "compare-plan", "--cohort-id", "c", "--jobs-per-snapshot", "3", "--modes", (char*)modes, "--old-known", (char*)known, "--new-known", (char*)known, NULL };
        char* bad_cpus[] = { (char*)binary, "compare-plan", "--cohort-id", "c", "--cpus", "17", "--modes", (char*)modes, "--old-known", (char*)known, "--new-known", (char*)known, NULL };
        char* bad_half_rec[] = { (char*)binary, "compare-plan", "--cohort-id", "c", "--old-tools-record", rec_v0, "--modes", (char*)modes, "--old-known", (char*)known, "--new-known", (char*)known, NULL };
        char* bad_same_v[] = { (char*)binary, "compare-plan", "--cohort-id", "c", "--old-version", "v0", "--new-version", "v0", "--modes", (char*)modes, "--old-known", (char*)known, "--new-known", (char*)known, NULL };
        char* bad_no_id[] = { (char*)binary, "compare-plan", "--modes", (char*)modes, "--old-known", (char*)known, "--new-known", (char*)known, NULL };
        ok = expect(run_command(bad_odd_b, out, sizeof(out), &len, &rc) && rc != 0, "compare-plan rejects odd job-budget") && ok;
        ok = expect(run_command(bad_odd_j, out, sizeof(out), &len, &rc) && rc != 0, "compare-plan rejects odd jobs-per-snapshot") && ok;
        ok = expect(run_command(bad_cpus, out, sizeof(out), &len, &rc) && rc != 0, "compare-plan rejects --cpus 17 (consistent 1..16 range)") && ok;
        ok = expect(run_command(bad_half_rec, out, sizeof(out), &len, &rc) && rc != 0, "compare-plan rejects one-sided --old-tools-record") && ok;
        ok = expect(run_command(bad_same_v, out, sizeof(out), &len, &rc) && rc != 0, "compare-plan rejects identical version hashes") && ok;
        ok = expect(run_command(bad_no_id, out, sizeof(out), &len, &rc) && rc != 0, "compare-plan rejects missing cohort-id") && ok;
    }
    return ok;
}

static bool test_compare_four_way(const char* binary, const char* directory)
{
    bool ok = true;
    static const char old_h[] = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
    static const char new_h[] = "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb";
    static const char old_th[] = "1111111111111111111111111111111111111111111111111111111111111111";
    static const char new_th[] = "2222222222222222222222222222222222222222222222222222222222222222";
    static const char drift_th[] = "3333333333333333333333333333333333333333333333333333333333333333";
    static const char mod_h[] = "dddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddd";
    static const char drift_h[] = "cccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccc";
    static const char all_tools[] = "gen,calls,tokfuzz,csmith,fuzz";
    static const char all_profs[] = "v3/base/plain,v3/v3/plain";
    char man_path[POLICY_MAX_PATH];
    char snap_path[POLICY_MAX_PATH];
    char def_path[POLICY_MAX_PATH];
    char out_tsv[POLICY_MAX_PATH];
    char out_md[POLICY_MAX_PATH];
    char ck_tsv[POLICY_MAX_PATH];
    char ck_md[POLICY_MAX_PATH];
    const bool joined = join_path(man_path, sizeof(man_path), directory, "cmp-manifest.tsv") &&
                        join_path(snap_path, sizeof(snap_path), directory, "cmp-snapshots.tsv") &&
                        join_path(def_path, sizeof(def_path), directory, "cmp-defects.tsv") &&
                        join_path(out_tsv, sizeof(out_tsv), directory, "cmp-out.tsv") &&
                        join_path(out_md, sizeof(out_md), directory, "cmp-out.md") &&
                        join_path(ck_tsv, sizeof(ck_tsv), directory, "cmp-ck.tsv") &&
                        join_path(ck_md, sizeof(ck_md), directory, "cmp-ck.md");
    ok = expect(joined, "compare scratch paths") && ok;
    if (joined)
    {
        // 1. Fresh prospective cohort registration (0 snapshots, 0 defects) is valid in both checkpoint and compare.
        char manifest[2048];
        snprintf(manifest, sizeof(manifest),
                 "cohort_id\tg2-prospective-2027-01-02\n"
                 "freeze_utc\t1800000000\n"
                 "entry_start_utc\t1800000000\n"
                 "entry_end_utc\t1800604800\n"
                 "detect_end_utc\t1801209600\n"
                 "snapshot_end_utc\t1800691200\n"
                 "snapshot_interval_sec\t21600\n"
                 "old_version\tv0\n"
                 "old_revision\t886c9a1408\n"
                 "old_version_hash\t%s\n"
                 "old_tools_hash\t%s\n"
                 "new_version\tv1\n"
                 "new_revision\t9c96aa4712\n"
                 "new_version_hash\t%s\n"
                 "new_tools_hash\t%s\n"
                 "cpus_per_job\t4\n"
                 "budget_per_snapshot_sec\t10800\n"
                 "discover_pct\t90\n"
                 "shrink_pct\t10\n"
                 "min_exposed\t50\n",
                 old_h, old_th, new_h, new_th);
        ok = expect(write_file(man_path, manifest) &&
                    write_file(snap_path, "# snapshot_id\tcohort_id\tsnapshot_index\ttimestamp_utc\trevision\told_version_hash\tnew_version_hash\told_tools_hash\tnew_tools_hash\tmodes_hash\tcpus\told_budget_sec\tnew_budget_sec\told_cpu_h\tnew_cpu_h\torder\tjobs_planned\tjobs_complete\teffective_tools\teffective_profiles\tscoring_eligible\tstatus\n") &&
                    write_file(def_path, "# defect_id\tcanonical_id\tdomain\tpopulation\tstatus\treported_utc\texposed_snapshots\texposed_snapshot_ids\tfull_budget\tjudged\told_found\tnew_found\told_found_snapshot\tnew_found_snapshot\told_miss_reason\tnew_miss_reason\tnote\n"),
                    "write empty prospective cohort files") && ok;
        int rc = -1;
        ok = expect(run_compare_ex(binary, "compare-checkpoint", man_path, snap_path, def_path, false, ck_tsv, ck_md, &rc) && rc == 0,
                    "empty prospective cohort checkpoint succeeds") && ok;
        ok = expect(run_compare(binary, man_path, snap_path, def_path, out_tsv, out_md, &rc) && rc == 0, "empty prospective cohort compare succeeds") && ok;
        char* empty_tsv = read_file(out_tsv, NULL);
        char* empty_md = read_file(out_md, NULL);
        char* empty_ck = read_file(ck_tsv, NULL);
        ok = expect(empty_tsv != NULL && empty_md != NULL && empty_ck != NULL &&
                    strstr(empty_ck, "# blinded_checkpoint\t1\n") != NULL &&
                    strstr(empty_ck, "# cpus_per_job\t4\n") != NULL &&
                    strstr(empty_ck, "# checkpoint_decision\tempty\n") != NULL &&
                    strstr(empty_tsv, "# comparison_valid\t1\n") != NULL &&
                    strstr(empty_tsv, "# cpus_per_job\t4\n") != NULL &&
                    strstr(empty_tsv, "# allocated_cpu_h_per_snapshot\t12.0000\n") != NULL &&
                    strstr(empty_tsv, "# complete_snapshots\t0\n") != NULL &&
                    strstr(empty_tsv, "compiler\tfull\tall\tolder\t0\t0\t0\t0\t0\t0.0000\t0.0000\t0.0000\t0.0000\t0.0000\t0.0000\t0.0000\t0.0000\t0.0000\tno_data\tempty\t0\t0\t0\n") != NULL &&
                    strstr(empty_md, "# Comparative Four-Way Report (`g2-prospective-2027-01-02`)") != NULL,
                    "empty prospective cohort report and checkpoint have valid metadata") && ok;
        free(empty_tsv);
        free(empty_md);
        free(empty_ck);

        // 2. Full four-way cohort: 4 complete snapshots (slots 0..3; snap-00 and snap-01 share rev0 across
        // distinct slots) + partial (slot 4) + lost (slot 5) + smoke (slot 6) + day-8 complete (slot 28).
        static const char cid[] = "g2-prospective-2027-01-02";
        char snaps[6144];
        snprintf(snaps, sizeof(snaps),
                 "# snapshots\n"
                 "snap-00\t%s\t0\t1800000000\trev0\t%s\t%s\t%s\t%s\t%s\t4\t10800\t10800\t12.000000\t12.000000\tbalanced\t12\t12\t%s\t%s\t1\tcomplete\n"
                 "snap-01\t%s\t1\t1800021600\trev0\t%s\t%s\t%s\t%s\t%s\t4\t10800\t10800\t12.000000\t12.000000\tbalanced\t12\t12\t%s\t%s\t1\tcomplete\n"
                 "snap-02\t%s\t2\t1800043200\trev2\t%s\t%s\t%s\t%s\t%s\t4\t10800\t10800\t12.000000\t12.000000\tbalanced\t12\t12\t%s\t%s\t1\tcomplete\n"
                 "snap-03\t%s\t3\t1800064800\trev3\t%s\t%s\t%s\t%s\t%s\t4\t10800\t10800\t12.000000\t12.000000\tbalanced\t12\t12\t%s\t%s\t1\tcomplete\n"
                 "snap-04\t%s\t4\t1800086400\trev4\t%s\t%s\t%s\t%s\t%s\t4\t9900\t9900\t11.000000\t11.000000\told-first\t12\t11\t%s\t%s\t0\tpartial\n"
                 "snap-05\t%s\t5\t1800108000\trev5\t%s\t%s\t%s\t%s\t%s\t4\t0\t0\t0.000000\t0.000000\told-first\t12\t0\tnone\tnone\t0\tlost\n"
                 "snap-06\t%s\t6\t1800129600\trev6\t%s\t%s\t%s\t%s\t%s\t4\t10800\t10800\t1.000000\t1.000000\tbalanced\t12\t12\tgen\t%s\t0\tsmoke\n"
                 "snap-07\t%s\t28\t1800604800\trev7\t%s\t%s\t%s\t%s\t%s\t4\t10800\t10800\t12.000000\t12.000000\tbalanced\t12\t12\t%s\t%s\t1\tcomplete\n",
                 cid, old_h, new_h, old_th, new_th, mod_h, all_tools, all_profs,
                 cid, old_h, new_h, old_th, new_th, mod_h, all_tools, all_profs,
                 cid, old_h, new_h, old_th, new_th, mod_h, all_tools, all_profs,
                 cid, old_h, new_h, old_th, new_th, mod_h, all_tools, all_profs,
                 cid, old_h, new_h, old_th, new_th, mod_h, all_tools, all_profs,
                 cid, old_h, new_h, old_th, new_th, mod_h,
                 cid, old_h, new_h, old_th, new_th, mod_h, all_profs,
                 cid, old_h, new_h, old_th, new_th, mod_h, all_tools, all_profs);

        // 2a. Exact 50-defect Newcombe 1998 fixture (both=36, only_old=2, only_new=12, neither=0) + secondary populations/strata.
        char defs[65536];
        size_t pos = 0;
        pos += (size_t)snprintf(defs + pos, sizeof(defs) - pos, "# defects\n");
        for (uint32_t i = 0; i < 36; i += 1)
        {
            pos += (size_t)snprintf(defs + pos, sizeof(defs) - pos,
                                    "D-B%02u\t-\tcompiler\tolder\tconfirmed\t1800100000\t2\tsnap-00,snap-01\t1\t1\t1\t1\tsnap-00\tsnap-01\t-\t-\tboth found\n", i);
        }
        for (uint32_t i = 0; i < 12; i += 1)
        {
            const char* const st = i == 0 ? "provisional" : "confirmed";
            pos += (size_t)snprintf(defs + pos, sizeof(defs) - pos,
                                    "D-N%02u\t-\tcompiler\tolder\t%s\t1800100000\t2\tsnap-00,snap-01\t1\t1\t0\t1\t-\tsnap-01\tno_row\t-\tg2 table hit\n", i, st);
        }
        (void)snprintf(defs + pos, sizeof(defs) - pos,
                       "D-O00\t-\tcompiler\tolder\tconfirmed\t1800100000\t2\tsnap-00,snap-01\t1\t1\t1\t0\tsnap-00\t-\t-\tnot_enough_time\tdiluted wide share\n"
                       "D-O01\t-\tcompiler\tolder\tconfirmed\t1800100000\t2\tsnap-00,snap-01\t1\t1\t1\t0\tsnap-01\t-\t-\tnot_generated\tseed missed edge\n"
                       "D-ALIAS\tD-B00\tcompiler\tolder\tconfirmed\t1800100000\t0\t-\t0\t1\t0\t0\t-\t-\t-\t-\tmerged duplicate\n"
                       "D-UNEXP\t-\tcompiler\tolder\tconfirmed\t1800100000\t0\tsnap-05\t0\t1\t0\t0\t-\t-\tnot_exposed\tnot_exposed\tonly on lost snap\n"
                       "D-UNJUD\t-\tcompiler\tolder\tconfirmed\t1800100000\t2\tsnap-00,snap-01\t1\t0\t0\t0\t-\t-\t-\t-\tpending triage\n"
                       "D-LATE-OLD\t-\tcompiler\tolder\tconfirmed\t1800700000\t2\tsnap-00,snap-01\t1\t1\t0\t1\t-\tsnap-01\tno_row\t-\tolder reported during follow-up is late\n"
                       "D-LATE-INT\t-\tcompiler\tintroduced\tconfirmed\t1801300000\t4\tsnap-00,snap-01,snap-02,snap-03\t1\t1\t0\t1\t-\tsnap-01\tno_row\t-\tafter detect_end\n"
                       "D-PART\t-\tcompiler\tolder\tconfirmed\t1800100000\t1\tsnap-00,snap-04\t0\t1\t0\t0\t-\t-\tnot_observed\tnot_observed\tpartial budget\n"
                       "D-INTRO\t-\tcompiler\tintroduced\tconfirmed\t1800800000\t4\tsnap-00,snap-01,snap-02,snap-03\t1\t1\t0\t1\t-\tsnap-03\tno_row\t-\tnew merge bug with 4 complete snaps\n"
                       "D-INTRO-D8\t-\tcompiler\tintroduced\tconfirmed\t1800800000\t1\tsnap-07\t0\t1\t0\t1\t-\tsnap-07\tno_row\t-\tday-8 introduced partial snap\n"
                       "D-STOP\t-\tcompiler\tstopped\tconfirmed\t1800200000\t1\tpr:7301@abc1234\t1\t1\t1\t1\tpr:7301@abc1234\tpr:7301@abc1234\t-\t-\tstopped in pr\n"
                       "D-LINK\t-\tlinker\tolder\tconfirmed\t1800200000\t2\tsnap-00,snap-01\t1\t1\t0\t0\t-\t-\tno_row\tno_row\tlinker apart\n");
        ok = expect(write_file(snap_path, snaps) && write_file(def_path, defs), "write full synthetic four-way cohort") && ok;

        // Blinded checkpoint at n=50: ready_to_score with ZERO table/CI/gain/loss leakage.
        ok = expect(run_compare_ex(binary, "compare-checkpoint", man_path, snap_path, def_path, false, ck_tsv, ck_md, &rc) && rc == 0,
                    "blinded checkpoint at n=50 succeeds") && ok;
        char* ck50_tsv = read_file(ck_tsv, NULL);
        char* ck50_md = read_file(ck_md, NULL);
        ok = expect(ck50_tsv != NULL && ck50_md != NULL &&
                    strstr(ck50_tsv, "# primary_exposed_judged\t50\n") != NULL &&
                    strstr(ck50_tsv, "# checkpoint_decision\tready_to_score\n") != NULL &&
                    strstr(ck50_tsv, "compiler\tfull\tall\tolder\t50\t1\t1\t1\tready_to_score\n") != NULL &&
                    strstr(ck50_tsv, "both") == NULL && strstr(ck50_tsv, "only_old") == NULL &&
                    strstr(ck50_tsv, "only_new") == NULL && strstr(ck50_tsv, "gain") == NULL &&
                    strstr(ck50_tsv, "newcombe") == NULL && strstr(ck50_tsv, "D-O00") == NULL &&
                    strstr(ck50_md, "only_new") == NULL && strstr(ck50_md, "gain") == NULL,
                    "blinded checkpoint at n=50 returns ready_to_score without leaking outcomes or intervals") && ok;
        free(ck50_tsv);
        free(ck50_md);

        // Final scoring at n=50 succeeds without --final-after-extension.
        ok = expect(run_compare(binary, man_path, snap_path, def_path, out_tsv, out_md, &rc) && rc == 0, "full comparative four-way report at n=50 succeeds") && ok;
        char* full_tsv = read_file(out_tsv, NULL);
        char* full_md = read_file(out_md, NULL);
        ok = expect(full_tsv != NULL && full_md != NULL &&
                    strstr(full_tsv, "# comparison_valid\t1\n") != NULL &&
                    strstr(full_tsv, "# complete_snapshots\t5\n") != NULL &&
                    strstr(full_tsv, "# lost_snapshots\t2\n") != NULL &&
                    strstr(full_tsv, "# smoke_snapshots\t1\n") != NULL &&
                    strstr(full_tsv, "# order_balanced\t1\n") != NULL &&
                    strstr(full_tsv, "# old_cpu_h\t60.000000\n") != NULL &&
                    strstr(full_tsv, "# new_cpu_h\t60.000000\n") != NULL &&
                    strstr(full_tsv, "# merged_aliases\t1\n") != NULL &&
                    strstr(full_tsv, "compiler\tfull\tall\tolder\t50\t36\t2\t12\t0\t0.7600\t") != NULL &&
                    strstr(full_tsv, "\t0.2000\t0.0569\t0.3404\tgain\tready\t1\t1\t1\n") != NULL &&
                    strstr(full_tsv, "compiler\tfull\tconfirmed\tolder\t49\t36\t2\t11\t0\t") != NULL &&
                    strstr(full_tsv, "compiler\tpartial\tall\tolder\t1\t0\t0\t0\t1\t") != NULL &&
                    strstr(full_tsv, "compiler\tfull\tall\tintroduced\t1\t0\t0\t1\t0\t") != NULL &&
                    strstr(full_tsv, "compiler\tpartial\tall\tintroduced\t1\t0\t0\t1\t0\t") != NULL &&
                    strstr(full_tsv, "compiler\tfull\tall\tstopped\t1\t1\t0\t0\t0\t") != NULL &&
                    strstr(full_tsv, "linker\tfull\tall\tolder\t1\t0\t0\t0\t1\t") != NULL &&
                    strstr(full_tsv, "extend_7d") == NULL &&
                    strstr(full_tsv, "# miss_reason\tcompiler\tfull\tolder\told\tno_row\t12\n") != NULL &&
                    strstr(full_tsv, "# miss_reason\tcompiler\tfull\tolder\tnew\tnot_enough_time\t1\n") != NULL &&
                    strstr(full_tsv, "# miss_reason\tcompiler\tpartial\tolder\told\tnot_observed\t1\n") != NULL &&
                    strstr(full_tsv, "# loss\tD-O00\tcompiler\tfull\tolder\tconfirmed\tnot_enough_time\tdiluted wide share\n") != NULL &&
                    strstr(full_tsv, "# loss\tD-O01\tcompiler\tfull\tolder\tconfirmed\tnot_generated\tseed missed edge\n") != NULL &&
                    strstr(full_md, "## Losses explained one by one (`only_old`)") != NULL &&
                    strstr(full_md, "diluted wide share") != NULL,
                    "four-way report matches Newcombe [0.0569, 0.3404], excludes lost/partial/smoke snaps, treats follow-up older report as late, and never prints extend_7d beside gain") && ok;
        free(full_tsv);
        free(full_md);

        // 2b. Finding 4: Exact 49/50 boundary (49 older + 1 introduced = still 49, NOT 50!) and 10 all-only_new counterexample.
        char defs49[65536];
        size_t pos49 = 0;
        pos49 += (size_t)snprintf(defs49 + pos49, sizeof(defs49) - pos49, "# 49 older + 1 introduced\n");
        for (uint32_t i = 0; i < 36; i += 1)
        {
            pos49 += (size_t)snprintf(defs49 + pos49, sizeof(defs49) - pos49,
                                      "D-B%02u\t-\tcompiler\tolder\tconfirmed\t1800100000\t2\tsnap-00,snap-01\t1\t1\t1\t1\tsnap-00\tsnap-01\t-\t-\tboth\n", i);
        }
        for (uint32_t i = 0; i < 11; i += 1)
        {
            pos49 += (size_t)snprintf(defs49 + pos49, sizeof(defs49) - pos49,
                                      "D-N%02u\t-\tcompiler\tolder\tconfirmed\t1800100000\t2\tsnap-00,snap-01\t1\t1\t0\t1\t-\tsnap-01\tno_row\t-\tg2\n", i);
        }
        (void)snprintf(defs49 + pos49, sizeof(defs49) - pos49,
                       "D-O00\t-\tcompiler\tolder\tconfirmed\t1800100000\t2\tsnap-00,snap-01\t1\t1\t1\t0\tsnap-00\t-\t-\tnot_enough_time\tloss0\n"
                       "D-O01\t-\tcompiler\tolder\tconfirmed\t1800100000\t2\tsnap-00,snap-01\t1\t1\t1\t0\tsnap-01\t-\t-\tnot_generated\tloss1\n"
                       "D-INT\t-\tcompiler\tintroduced\tconfirmed\t1800500000\t4\tsnap-00,snap-01,snap-02,snap-03\t1\t1\t0\t1\t-\tsnap-02\tno_row\t-\tseparate pop\n");
        ok = expect(write_file(def_path, defs49), "write 49-older + 1-introduced cohort") && ok;
        ok = expect(run_compare_ex(binary, "compare-checkpoint", man_path, snap_path, def_path, false, ck_tsv, ck_md, &rc) && rc == 0,
                    "blinded checkpoint at n=49 succeeds") && ok;
        char* ck49_tsv = read_file(ck_tsv, NULL);
        ok = expect(ck49_tsv != NULL &&
                    strstr(ck49_tsv, "# primary_exposed_judged\t49\n") != NULL &&
                    strstr(ck49_tsv, "# checkpoint_decision\textend_7d\n") != NULL &&
                    strstr(ck49_tsv, "only_new") == NULL && strstr(ck49_tsv, "gain") == NULL && strstr(ck49_tsv, "newcombe") == NULL,
                    "49 older + 1 introduced stays at 49 (populations never summed) -> blinded extend_7d with zero result leakage") && ok;
        free(ck49_tsv);
        (void)unlink(out_tsv);
        ok = expect(expect_compare_rejected(binary, man_path, snap_path, def_path, out_tsv, "search compare refuses to unblind at n=49 without --final-after-extension") &&
                    access(out_tsv, F_OK) != 0,
                    "unblinded table is not written at n=49") && ok;

        // 10 all-only_new defects: checkpoint prints extend_7d with zero gain/CI leakage; compare blocks until --final-after-extension.
        char defs10[8192];
        size_t pos10 = 0;
        for (uint32_t i = 0; i < 10; i += 1)
        {
            pos10 += (size_t)snprintf(defs10 + pos10, sizeof(defs10) - pos10,
                                      "D-G%02u\t-\tcompiler\tolder\tconfirmed\t1800100000\t2\tsnap-00,snap-01\t1\t1\t0\t1\t-\tsnap-01\tno_row\t-\tg2 only\n", i);
        }
        ok = expect(write_file(def_path, defs10), "write 10 all-only_new cohort") && ok;
        ok = expect(run_compare_ex(binary, "compare-checkpoint", man_path, snap_path, def_path, false, ck_tsv, ck_md, &rc) && rc == 0,
                    "blinded checkpoint at n=10 succeeds") && ok;
        char* ck10_tsv = read_file(ck_tsv, NULL);
        ok = expect(ck10_tsv != NULL &&
                    strstr(ck10_tsv, "# primary_exposed_judged\t10\n") != NULL &&
                    strstr(ck10_tsv, "# checkpoint_decision\textend_7d\n") != NULL &&
                    strstr(ck10_tsv, "gain") == NULL && strstr(ck10_tsv, "0.6075") == NULL && strstr(ck10_tsv, "only_new") == NULL,
                    "n=10 all-only_new checkpoint hides gain/0.6075 and outputs blinded extend_7d") && ok;
        free(ck10_tsv);
        (void)unlink(out_tsv);
        ok = expect(expect_compare_rejected(binary, man_path, snap_path, def_path, out_tsv, "search compare blocks n=10 all-only_new before extension") &&
                    access(out_tsv, F_OK) != 0,
                    "n=10 all-only_new refuses to print gain before extension") && ok;
        ok = expect(run_compare_ex(binary, "compare", man_path, snap_path, def_path, true, out_tsv, out_md, &rc) && rc == 0,
                    "search compare --final-after-extension scores n=10 after extension") && ok;
        char* fin10 = read_file(out_tsv, NULL);
        ok = expect(fin10 != NULL && strstr(fin10, "\tgain\tunderpowered_final\t") != NULL && strstr(fin10, "extend_7d") == NULL,
                    "post-extension scoring labels sample underpowered_final (never extend_7d beside gain)") && ok;
        free(fin10);

        // Partial-only 10 all-only_new defects (full_budget=0, primary_n=0, total_n=10) AND linker-only 10 all-only_new
        // defects MUST STAY BLINDED before extension (never treated as empty registration!).
        char defs_part10[8192];
        size_t pos_p10 = 0;
        for (uint32_t i = 0; i < 10; i += 1)
        {
            pos_p10 += (size_t)snprintf(defs_part10 + pos_p10, sizeof(defs_part10) - pos_p10,
                                        "D-P%02u\t-\tcompiler\tolder\tconfirmed\t1800100000\t1\tsnap-01\t0\t1\t0\t1\t-\tsnap-01\tno_row\t-\tpartial only_new\n", i);
        }
        ok = expect(write_file(def_path, defs_part10), "write partial-only 10 all-only_new cohort") && ok;
        ok = expect(run_compare_ex(binary, "compare-checkpoint", man_path, snap_path, def_path, false, ck_tsv, ck_md, &rc) && rc == 0,
                    "blinded checkpoint on partial-only n=10 succeeds") && ok;
        char* ck_p10 = read_file(ck_tsv, NULL);
        ok = expect(ck_p10 != NULL &&
                    strstr(ck_p10, "# primary_exposed_judged\t0\n") != NULL &&
                    strstr(ck_p10, "# total_exposed_judged\t10\n") != NULL &&
                    strstr(ck_p10, "# checkpoint_decision\textend_7d\n") != NULL &&
                    strstr(ck_p10, "gain") == NULL && strstr(ck_p10, "0.6075") == NULL,
                    "partial-only n=10 checkpoint reports extend_7d with zero leakage") && ok;
        free(ck_p10);
        (void)unlink(out_tsv);
        ok = expect(expect_compare_rejected(binary, man_path, snap_path, def_path, out_tsv, "search compare blocks partial-only n=10 before extension") &&
                    access(out_tsv, F_OK) != 0,
                    "partial-only n=10 refuses to leak gain before extension") && ok;

        char defs_link10[8192];
        size_t pos_l10 = 0;
        for (uint32_t i = 0; i < 10; i += 1)
        {
            pos_l10 += (size_t)snprintf(defs_link10 + pos_l10, sizeof(defs_link10) - pos_l10,
                                        "D-L%02u\t-\tlinker\tolder\tconfirmed\t1800100000\t2\tsnap-00,snap-01\t1\t1\t0\t1\t-\tsnap-01\tno_row\t-\tlinker only_new\n", i);
        }
        ok = expect(write_file(def_path, defs_link10), "write linker-only 10 all-only_new cohort") && ok;
        ok = expect(run_compare_ex(binary, "compare-checkpoint", man_path, snap_path, def_path, false, ck_tsv, ck_md, &rc) && rc == 0,
                    "blinded checkpoint on linker-only n=10 succeeds") && ok;
        char* ck_l10 = read_file(ck_tsv, NULL);
        ok = expect(ck_l10 != NULL &&
                    strstr(ck_l10, "# primary_exposed_judged\t0\n") != NULL &&
                    strstr(ck_l10, "# total_exposed_judged\t10\n") != NULL &&
                    strstr(ck_l10, "# checkpoint_decision\textend_7d\n") != NULL &&
                    strstr(ck_l10, "gain") == NULL && strstr(ck_l10, "0.6075") == NULL,
                    "linker-only n=10 checkpoint reports extend_7d with zero leakage") && ok;
        free(ck_l10);
        (void)unlink(out_tsv);
        ok = expect(expect_compare_rejected(binary, man_path, snap_path, def_path, out_tsv, "search compare blocks linker-only n=10 before extension") &&
                    access(out_tsv, F_OK) != 0,
                    "linker-only n=10 refuses to leak gain before extension") && ok;

        // 2c. Flip ONLY snap-01 from complete to lost in the 50-defect fixture -> MUST be rejected!
        char snaps_lost1[6144];
        snprintf(snaps_lost1, sizeof(snaps_lost1),
                 "snap-00\t%s\t0\t1800000000\trev0\t%s\t%s\t%s\t%s\t%s\t4\t10800\t10800\t12.000000\t12.000000\tbalanced\t12\t12\t%s\t%s\t1\tcomplete\n"
                 "snap-01\t%s\t1\t1800021600\trev0\t%s\t%s\t%s\t%s\t%s\t4\t0\t0\t0.000000\t0.000000\told-first\t12\t0\tnone\tnone\t0\tlost\n"
                 "snap-02\t%s\t2\t1800043200\trev2\t%s\t%s\t%s\t%s\t%s\t4\t10800\t10800\t12.000000\t12.000000\tbalanced\t12\t12\t%s\t%s\t1\tcomplete\n"
                 "snap-03\t%s\t3\t1800064800\trev3\t%s\t%s\t%s\t%s\t%s\t4\t10800\t10800\t12.000000\t12.000000\tbalanced\t12\t12\t%s\t%s\t1\tcomplete\n"
                 "snap-04\t%s\t4\t1800086400\trev4\t%s\t%s\t%s\t%s\t%s\t4\t9900\t9900\t11.000000\t11.000000\told-first\t12\t11\t%s\t%s\t0\tpartial\n"
                 "snap-05\t%s\t5\t1800108000\trev5\t%s\t%s\t%s\t%s\t%s\t4\t0\t0\t0.000000\t0.000000\told-first\t12\t0\tnone\tnone\t0\tlost\n"
                 "snap-06\t%s\t6\t1800129600\trev6\t%s\t%s\t%s\t%s\t%s\t4\t10800\t10800\t1.000000\t1.000000\tbalanced\t12\t12\tgen\t%s\t0\tsmoke\n"
                 "snap-07\t%s\t28\t1800604800\trev7\t%s\t%s\t%s\t%s\t%s\t4\t10800\t10800\t12.000000\t12.000000\tbalanced\t12\t12\t%s\t%s\t1\tcomplete\n",
                 cid, old_h, new_h, old_th, new_th, mod_h, all_tools, all_profs,
                 cid, old_h, new_h, old_th, new_th, mod_h,
                 cid, old_h, new_h, old_th, new_th, mod_h, all_tools, all_profs,
                 cid, old_h, new_h, old_th, new_th, mod_h, all_tools, all_profs,
                 cid, old_h, new_h, old_th, new_th, mod_h, all_tools, all_profs,
                 cid, old_h, new_h, old_th, new_th, mod_h,
                 cid, old_h, new_h, old_th, new_th, mod_h, all_profs,
                 cid, old_h, new_h, old_th, new_th, mod_h, all_tools, all_profs);
        ok = expect(write_file(snap_path, snaps_lost1) && write_file(def_path, defs) &&
                    expect_compare_rejected(binary, man_path, snap_path, def_path, out_tsv,
                                            "flipping snap-01 to lost invalidates 50-defect fixture claiming 2 exposures/full_budget/snap-01 finds"),
                    "lost snap-01 counterexample") && ok;

        // 3. Version drift AND tool-binary drift mid-cohort both invalidate comparison (PROTOCOL.md A5/A8).
        char drift_snaps[6144];
        snprintf(drift_snaps, sizeof(drift_snaps),
                 "snap-00\t%s\t0\t1800000000\trev0\t%s\t%s\t%s\t%s\t%s\t4\t10800\t10800\t12.0\t12.0\tbalanced\t12\t12\t%s\t%s\t1\tcomplete\n"
                 "snap-01\t%s\t1\t1800021600\trev0\t%s\t%s\t%s\t%s\t%s\t4\t10800\t10800\t12.0\t12.0\tbalanced\t12\t12\t%s\t%s\t1\tcomplete\n"
                 "snap-02\t%s\t2\t1800043200\trev2\t%s\t%s\t%s\t%s\t%s\t4\t10800\t10800\t12.0\t12.0\tbalanced\t12\t12\t%s\t%s\t1\tcomplete\n"
                 "snap-03\t%s\t3\t1800064800\trev3\t%s\t%s\t%s\t%s\t%s\t4\t10800\t10800\t12.0\t12.0\tbalanced\t12\t12\t%s\t%s\t1\tcomplete\n"
                 "snap-04\t%s\t4\t1800086400\trev4\t%s\t%s\t%s\t%s\t%s\t4\t9900\t9900\t11.0\t11.0\told-first\t12\t11\t%s\t%s\t0\tpartial\n"
                 "snap-05\t%s\t5\t1800108000\trev5\t%s\t%s\t%s\t%s\t%s\t4\t0\t0\t0.0\t0.0\told-first\t12\t0\tnone\tnone\t0\tlost\n"
                 "snap-06\t%s\t6\t1800129600\trev6\t%s\t%s\t%s\t%s\t%s\t4\t10800\t10800\t1.0\t1.0\tbalanced\t12\t12\tgen\t%s\t0\tsmoke\n"
                 "snap-07\t%s\t28\t1800604800\trev7\t%s\t%s\t%s\t%s\t%s\t4\t10800\t10800\t12.0\t12.0\tbalanced\t12\t12\t%s\t%s\t1\tcomplete\n",
                 cid, old_h, new_h, old_th, new_th, mod_h, all_tools, all_profs,
                 cid, old_h, drift_h, old_th, new_th, mod_h, all_tools, all_profs,
                 cid, old_h, new_h, old_th, new_th, mod_h, all_tools, all_profs,
                 cid, old_h, new_h, old_th, new_th, mod_h, all_tools, all_profs,
                 cid, old_h, new_h, old_th, new_th, mod_h, all_tools, all_profs,
                 cid, old_h, new_h, old_th, new_th, mod_h,
                 cid, old_h, new_h, old_th, new_th, mod_h, all_profs,
                 cid, old_h, new_h, old_th, new_th, mod_h, all_tools, all_profs);
        ok = expect(write_file(snap_path, drift_snaps) && write_file(def_path, defs) &&
                    run_compare(binary, man_path, snap_path, def_path, out_tsv, NULL, &rc) && rc == 0,
                    "version-drift cohort still renders report with invalidated decision") && ok;
        char* drift_tsv = read_file(out_tsv, NULL);
        ok = expect(drift_tsv != NULL &&
                    strstr(drift_tsv, "# comparison_valid\t0\n") != NULL &&
                    strstr(drift_tsv, "# version_drift_snapshots\t1\n") != NULL &&
                    strstr(drift_tsv, "\tinvalid_version_drift\t") != NULL &&
                    strstr(drift_tsv, "\tgain\t") == NULL,
                    "version drift flips comparison_valid=0 and blocks gain claims") && ok;
        free(drift_tsv);

        // Tools-hash drift alone (same source version hashes, different binary tools_hash!) also invalidates comparison.
        snprintf(drift_snaps, sizeof(drift_snaps),
                 "snap-00\t%s\t0\t1800000000\trev0\t%s\t%s\t%s\t%s\t%s\t4\t10800\t10800\t12.0\t12.0\tbalanced\t12\t12\t%s\t%s\t1\tcomplete\n"
                 "snap-01\t%s\t1\t1800021600\trev0\t%s\t%s\t%s\t%s\t%s\t4\t10800\t10800\t12.0\t12.0\tbalanced\t12\t12\t%s\t%s\t1\tcomplete\n"
                 "snap-02\t%s\t2\t1800043200\trev2\t%s\t%s\t%s\t%s\t%s\t4\t10800\t10800\t12.0\t12.0\tbalanced\t12\t12\t%s\t%s\t1\tcomplete\n"
                 "snap-03\t%s\t3\t1800064800\trev3\t%s\t%s\t%s\t%s\t%s\t4\t10800\t10800\t12.0\t12.0\tbalanced\t12\t12\t%s\t%s\t1\tcomplete\n"
                 "snap-04\t%s\t4\t1800086400\trev4\t%s\t%s\t%s\t%s\t%s\t4\t9900\t9900\t11.0\t11.0\told-first\t12\t11\t%s\t%s\t0\tpartial\n"
                 "snap-05\t%s\t5\t1800108000\trev5\t%s\t%s\t%s\t%s\t%s\t4\t0\t0\t0.0\t0.0\told-first\t12\t0\tnone\tnone\t0\tlost\n"
                 "snap-06\t%s\t6\t1800129600\trev6\t%s\t%s\t%s\t%s\t%s\t4\t10800\t10800\t1.0\t1.0\tbalanced\t12\t12\tgen\t%s\t0\tsmoke\n"
                 "snap-07\t%s\t28\t1800604800\trev7\t%s\t%s\t%s\t%s\t%s\t4\t10800\t10800\t12.0\t12.0\tbalanced\t12\t12\t%s\t%s\t1\tcomplete\n",
                 cid, old_h, new_h, old_th, new_th, mod_h, all_tools, all_profs,
                 cid, old_h, new_h, old_th, drift_th, mod_h, all_tools, all_profs,
                 cid, old_h, new_h, old_th, new_th, mod_h, all_tools, all_profs,
                 cid, old_h, new_h, old_th, new_th, mod_h, all_tools, all_profs,
                 cid, old_h, new_h, old_th, new_th, mod_h, all_tools, all_profs,
                 cid, old_h, new_h, old_th, new_th, mod_h,
                 cid, old_h, new_h, old_th, new_th, mod_h, all_profs,
                 cid, old_h, new_h, old_th, new_th, mod_h, all_tools, all_profs);
        ok = expect(write_file(snap_path, drift_snaps) && write_file(def_path, defs) &&
                    run_compare(binary, man_path, snap_path, def_path, out_tsv, NULL, &rc) && rc == 0,
                    "tools-hash drift renders report with invalidated decision") && ok;
        drift_tsv = read_file(out_tsv, NULL);
        ok = expect(drift_tsv != NULL &&
                    strstr(drift_tsv, "# comparison_valid\t0\n") != NULL &&
                    strstr(drift_tsv, "\tinvalid_version_drift\t") != NULL &&
                    strstr(drift_tsv, "\tgain\t") == NULL,
                    "tools-hash drift with unchanged version_hash flips comparison_valid=0") && ok;
        free(drift_tsv);

        // 4. Negative controls: restore valid snapshots, then break each invariant one at a time.
        ok = expect(write_file(snap_path, snaps), "restore valid snapshots") && ok;
        char bad_def[1024];
        char bad_snap[1024];
        char bad_man[2048];
        // Pre-freeze defect MUST be rejected!
        snprintf(bad_def, sizeof(bad_def), "D-PRE\t-\tcompiler\tolder\tconfirmed\t1799999999\t2\tsnap-00,snap-01\t1\t1\t0\t1\t-\tsnap-01\tno_row\t-\tpre-freeze\n");
        ok = expect(write_file(def_path, bad_def) && expect_compare_rejected(binary, man_path, snap_path, def_path, out_tsv, "compare rejects pre-freeze defect"), "pre-freeze check") && ok;
        // Finding claimed on lost snapshot MUST be rejected!
        snprintf(bad_def, sizeof(bad_def), "D-LF\t-\tcompiler\tolder\tconfirmed\t1800100000\t1\tsnap-00,snap-05\t0\t1\t0\t1\t-\tsnap-05\tno_row\t-\tlost find\n");
        ok = expect(write_file(def_path, bad_def) && expect_compare_rejected(binary, man_path, snap_path, def_path, out_tsv, "compare rejects hit attributed to lost snapshot"), "lost find check") && ok;
        // Finding claimed on smoke snapshot MUST be rejected!
        snprintf(bad_def, sizeof(bad_def), "D-SF\t-\tcompiler\tolder\tconfirmed\t1800100000\t1\tsnap-00,snap-06\t0\t1\t0\t1\t-\tsnap-06\tno_row\t-\tsmoke find\n");
        ok = expect(write_file(def_path, bad_def) && expect_compare_rejected(binary, man_path, snap_path, def_path, out_tsv, "compare rejects hit attributed to smoke snapshot"), "smoke find check") && ok;
        // Full budget claimed while a containing snapshot is partial MUST be rejected!
        snprintf(bad_def, sizeof(bad_def), "D-FB\t-\tcompiler\tolder\tconfirmed\t1800100000\t1\tsnap-00,snap-04\t1\t1\t1\t1\tsnap-00\tsnap-00\t-\t-\tfull with partial\n");
        ok = expect(write_file(def_path, bad_def) && expect_compare_rejected(binary, man_path, snap_path, def_path, out_tsv, "compare rejects full_budget=1 with partial snapshot"), "full_budget partial check") && ok;
        // Older defect exposed on day-8 snapshot (> entry_end_utc) MUST be rejected!
        snprintf(bad_def, sizeof(bad_def), "D-D8\t-\tcompiler\tolder\tconfirmed\t1800100000\t2\tsnap-00,snap-07\t1\t1\t1\t1\tsnap-00\tsnap-07\t-\t-\tday8 older\n");
        ok = expect(write_file(def_path, bad_def) && expect_compare_rejected(binary, man_path, snap_path, def_path, out_tsv, "compare rejects older defect bound to day-8 snapshot"), "day8 older check") && ok;
        // Introduced defect claiming full_budget=1 with only 2 snapshots (< 4) MUST be rejected!
        snprintf(bad_def, sizeof(bad_def), "D-I2\t-\tcompiler\tintroduced\tconfirmed\t1800200000\t2\tsnap-00,snap-01\t1\t1\t0\t1\t-\tsnap-01\tno_row\t-\tonly 2 snaps\n");
        ok = expect(write_file(def_path, bad_def) && expect_compare_rejected(binary, man_path, snap_path, def_path, out_tsv, "compare rejects introduced full_budget=1 with <4 snapshots"), "introduced <4 check") && ok;
        // Intervening lost snapshot hidden from older defect's exposed_snapshot_ids MUST reject full_budget=1!
        ok = expect(write_file(snap_path, snaps_lost1), "write snaps_lost1 for intervening check") && ok;
        snprintf(bad_def, sizeof(bad_def), "D-HIDE\t-\tcompiler\tolder\tconfirmed\t1800100000\t2\tsnap-00,snap-02\t1\t1\t1\t1\tsnap-00\tsnap-02\t-\t-\thidden lost snap-01\n");
        ok = expect(write_file(def_path, bad_def) && expect_compare_rejected(binary, man_path, snap_path, def_path, out_tsv, "compare rejects full_budget=1 hiding intervening lost snapshot"), "intervening lost check") && ok;
        // Missing 6h slot (slot 1 omitted entirely, not even marked lost!) MUST reject full_budget=1 for both older and introduced!
        char snaps_missing1[3072];
        snprintf(snaps_missing1, sizeof(snaps_missing1),
                 "snap-00\t%s\t0\t1800000000\trev0\t%s\t%s\t%s\t%s\t%s\t4\t10800\t10800\t12.0\t12.0\tbalanced\t12\t12\t%s\t%s\t1\tcomplete\n"
                 "snap-02\t%s\t2\t1800043200\trev2\t%s\t%s\t%s\t%s\t%s\t4\t10800\t10800\t12.0\t12.0\tbalanced\t12\t12\t%s\t%s\t1\tcomplete\n"
                 "snap-03\t%s\t3\t1800064800\trev3\t%s\t%s\t%s\t%s\t%s\t4\t10800\t10800\t12.0\t12.0\tbalanced\t12\t12\t%s\t%s\t1\tcomplete\n"
                 "snap-04\t%s\t4\t1800086400\trev4\t%s\t%s\t%s\t%s\t%s\t4\t10800\t10800\t12.0\t12.0\tbalanced\t12\t12\t%s\t%s\t1\tcomplete\n",
                 cid, old_h, new_h, old_th, new_th, mod_h, all_tools, all_profs,
                 cid, old_h, new_h, old_th, new_th, mod_h, all_tools, all_profs,
                 cid, old_h, new_h, old_th, new_th, mod_h, all_tools, all_profs,
                 cid, old_h, new_h, old_th, new_th, mod_h, all_tools, all_profs);
        ok = expect(write_file(snap_path, snaps_missing1), "write snaps_missing1") && ok;
        snprintf(bad_def, sizeof(bad_def), "D-MOLD\t-\tcompiler\tolder\tconfirmed\t1800100000\t2\tsnap-00,snap-02\t1\t1\t1\t1\tsnap-00\tsnap-02\t-\t-\tmissing slot 1 older\n");
        ok = expect(write_file(def_path, bad_def) && expect_compare_rejected(binary, man_path, snap_path, def_path, out_tsv, "compare rejects older full_budget=1 with omitted slot 1"), "missing slot older check") && ok;
        snprintf(bad_def, sizeof(bad_def), "D-MINT\t-\tcompiler\tintroduced\tconfirmed\t1800100000\t4\tsnap-00,snap-02,snap-03,snap-04\t1\t1\t0\t1\t-\tsnap-04\tno_row\t-\tmissing slot 1 intro\n");
        ok = expect(write_file(def_path, bad_def) && expect_compare_rejected(binary, man_path, snap_path, def_path, out_tsv, "compare rejects introduced full_budget=1 across omitted slot 1"), "missing slot introduced check") && ok;
        // Duplicate 6h time slot (snap-01..03 sharing snap-00's timestamp) MUST be rejected!
        char snaps_dupslot[3072];
        snprintf(snaps_dupslot, sizeof(snaps_dupslot),
                 "snap-00\t%s\t0\t1800000000\trev0\t%s\t%s\t%s\t%s\t%s\t4\t10800\t10800\t12.0\t12.0\tbalanced\t12\t12\t%s\t%s\t1\tcomplete\n"
                 "snap-01\t%s\t0\t1800000000\trev1\t%s\t%s\t%s\t%s\t%s\t4\t10800\t10800\t12.0\t12.0\tbalanced\t12\t12\t%s\t%s\t1\tcomplete\n",
                 cid, old_h, new_h, old_th, new_th, mod_h, all_tools, all_profs,
                 cid, old_h, new_h, old_th, new_th, mod_h, all_tools, all_profs);
        ok = expect(write_file(def_path, "# empty\n") && write_file(snap_path, snaps_dupslot) &&
                    expect_compare_rejected(binary, man_path, snap_path, def_path, out_tsv, "compare rejects duplicate 6h snapshot slot"), "duplicate slot check") && ok;
        // Mismatched timestamp vs slot_index (slot 1 with slot-0 timestamp) MUST be rejected!
        snprintf(snaps_dupslot, sizeof(snaps_dupslot),
                 "snap-00\t%s\t0\t1800000000\trev0\t%s\t%s\t%s\t%s\t%s\t4\t10800\t10800\t12.0\t12.0\tbalanced\t12\t12\t%s\t%s\t1\tcomplete\n"
                 "snap-01\t%s\t1\t1800000000\trev1\t%s\t%s\t%s\t%s\t%s\t4\t10800\t10800\t12.0\t12.0\tbalanced\t12\t12\t%s\t%s\t1\tcomplete\n",
                 cid, old_h, new_h, old_th, new_th, mod_h, all_tools, all_profs,
                 cid, old_h, new_h, old_th, new_th, mod_h, all_tools, all_profs);
        ok = expect(write_file(snap_path, snaps_dupslot) &&
                    expect_compare_rejected(binary, man_path, snap_path, def_path, out_tsv, "compare rejects snapshot timestamp outside its declared 6h slot"), "slot timestamp check") && ok;
        // Foreign cohort_id in snapshots.tsv MUST be rejected!
        snprintf(bad_snap, sizeof(bad_snap), "snap-for\tother-cohort\t0\t1800000000\trev0\t%s\t%s\t%s\t%s\t%s\t4\t10800\t10800\t12.0\t12.0\tbalanced\t12\t12\t%s\t%s\t1\tcomplete\n", old_h, new_h, old_th, new_th, mod_h, all_tools, all_profs);
        ok = expect(write_file(snap_path, bad_snap) &&
                    expect_compare_rejected(binary, man_path, snap_path, def_path, out_tsv, "compare rejects foreign cohort_id snapshot row"), "foreign cohort check") && ok;
        // 1-CPU complete snapshot (12 x 900s = 10800s wall = 3 allocated CPU-h) MUST NOT qualify a 4-CPU cohort (12 CPU-h),
        // while a 1-CPU cohort accepts it (checking allocation, not equality of observed child CPU times)!
        snprintf(bad_snap, sizeof(bad_snap), "snap-1cpu\t%s\t0\t1800000000\trev0\t%s\t%s\t%s\t%s\t%s\t1\t10800\t10800\t2.750000\t2.910000\tbalanced\t12\t12\t%s\t%s\t1\tcomplete\n", cid, old_h, new_h, old_th, new_th, mod_h, all_tools, all_profs);
        ok = expect(write_file(snap_path, bad_snap) &&
                    expect_compare_rejected(binary, man_path, snap_path, def_path, out_tsv, "1-CPU 10800s snapshot is rejected against 4-CPU cohort manifest"), "1-CPU vs 4-CPU cohort check") && ok;
        char man_1cpu[2048];
        snprintf(man_1cpu, sizeof(man_1cpu),
                 "cohort_id\t%s\nfreeze_utc\t1800000000\nentry_start_utc\t1800000000\nentry_end_utc\t1800604800\n"
                 "detect_end_utc\t1801209600\nsnapshot_end_utc\t1800691200\nsnapshot_interval_sec\t21600\n"
                 "old_version\tv0\nold_revision\t886c9a1408\nold_version_hash\t%s\nold_tools_hash\t%s\n"
                 "new_version\tv1\nnew_revision\t9c96aa4712\nnew_version_hash\t%s\nnew_tools_hash\t%s\n"
                 "cpus_per_job\t1\nbudget_per_snapshot_sec\t10800\ndiscover_pct\t90\nshrink_pct\t10\nmin_exposed\t50\n",
                 cid, old_h, old_th, new_h, new_th);
        ok = expect(write_file(man_path, man_1cpu) && run_compare(binary, man_path, snap_path, def_path, out_tsv, NULL, &rc) && rc == 0,
                    "1-CPU cohort accepts 1-CPU snapshot even when observed child CPU times differ (2.75 vs 2.91)") && ok;
        ok = expect(write_file(man_path, manifest) && write_file(snap_path, snaps), "restore 4-CPU manifest and valid snapshots") && ok;
        // Loss without explanation note MUST be rejected!
        snprintf(bad_def, sizeof(bad_def), "D-LOSS\t-\tcompiler\tolder\tconfirmed\t1800100000\t2\tsnap-00,snap-01\t1\t1\t1\t0\tsnap-00\t-\t-\tnot_generated\t-\n");
        ok = expect(write_file(def_path, bad_def) && expect_compare_rejected(binary, man_path, snap_path, def_path, out_tsv, "compare rejects only_old loss without explanation"), "loss note check") && ok;
        // Invalid miss reason MUST be rejected!
        snprintf(bad_def, sizeof(bad_def), "D-MISS\t-\tcompiler\tolder\tconfirmed\t1800100000\t2\tsnap-00,snap-01\t1\t1\t0\t1\t-\tsnap-01\tbogus_reason\t-\tnote\n");
        ok = expect(write_file(def_path, bad_def) && expect_compare_rejected(binary, man_path, snap_path, def_path, out_tsv, "compare rejects unknown miss_reason"), "miss reason check") && ok;
        // Unexposed defect claiming found=1 MUST be rejected!
        snprintf(bad_def, sizeof(bad_def), "D-BADU\t-\tcompiler\tolder\tconfirmed\t1800100000\t0\t-\t0\t1\t1\t0\tsnap-00\t-\t-\tnot_exposed\tnote\n");
        ok = expect(write_file(def_path, bad_def) && expect_compare_rejected(binary, man_path, snap_path, def_path, out_tsv, "compare rejects unexposed defect with old_found=1"), "unexposed check") && ok;
        // Unjudged defect claiming found=1 MUST be rejected!
        snprintf(bad_def, sizeof(bad_def), "D-BADJ\t-\tcompiler\tolder\tconfirmed\t1800100000\t2\tsnap-00,snap-01\t1\t0\t0\t1\t-\tsnap-01\t-\t-\tnote\n");
        ok = expect(write_file(def_path, bad_def) && expect_compare_rejected(binary, man_path, snap_path, def_path, out_tsv, "compare rejects unjudged defect with new_found=1"), "unjudged check") && ok;
        // Dangling canonical_id alias MUST be rejected!
        snprintf(bad_def, sizeof(bad_def), "D-A1\tD-NOPE\tcompiler\tolder\tconfirmed\t1800100000\t0\t-\t0\t1\t0\t0\t-\t-\t-\t-\tbad alias\n");
        ok = expect(write_file(def_path, bad_def) && expect_compare_rejected(binary, man_path, snap_path, def_path, out_tsv, "compare rejects dangling canonical_id alias"), "alias check") && ok;
        // Snapshot after snapshot_end_utc MUST be rejected!
        snprintf(bad_snap, sizeof(bad_snap), "snap-late\t%s\t32\t1800691200\trev0\t%s\t%s\t%s\t%s\t%s\t4\t10800\t10800\t12.0\t12.0\tbalanced\t12\t12\t%s\t%s\t1\tcomplete\n", cid, old_h, new_h, old_th, new_th, mod_h, all_tools, all_profs);
        ok = expect(write_file(def_path, "# empty\n") && write_file(snap_path, bad_snap) &&
                    expect_compare_rejected(binary, man_path, snap_path, def_path, out_tsv, "compare rejects snapshot at/after snapshot_end_utc"), "snapshot_end_utc check") && ok;
        // Unequal budgets on complete snapshot MUST be rejected!
        snprintf(bad_snap, sizeof(bad_snap), "snap-eq\t%s\t0\t1800000000\trev0\t%s\t%s\t%s\t%s\t%s\t4\t10800\t5400\t12.0\t6.0\tbalanced\t12\t12\t%s\t%s\t1\tcomplete\n", cid, old_h, new_h, old_th, new_th, mod_h, all_tools, all_profs);
        ok = expect(write_file(snap_path, bad_snap) &&
                    expect_compare_rejected(binary, man_path, snap_path, def_path, out_tsv, "compare rejects unequal budgets on complete snapshot"), "unequal budget check") && ok;
        // Complete snapshot with non-scoring or subset tools MUST be rejected!
        snprintf(bad_snap, sizeof(bad_snap), "snap-sub\t%s\t0\t1800000000\trev0\t%s\t%s\t%s\t%s\t%s\t4\t10800\t10800\t12.0\t12.0\tbalanced\t12\t12\tgen\t%s\t1\tcomplete\n", cid, old_h, new_h, old_th, new_th, mod_h, all_profs);
        ok = expect(write_file(snap_path, bad_snap) &&
                    expect_compare_rejected(binary, man_path, snap_path, def_path, out_tsv, "compare rejects complete snapshot with partial tool set"), "partial tools snapshot check") && ok;
        // Identical version hashes in manifest MUST be rejected!
        snprintf(bad_man, sizeof(bad_man),
                 "cohort_id\tbad-same\nfreeze_utc\t1800000000\nentry_start_utc\t1800000000\nentry_end_utc\t1800604800\n"
                 "detect_end_utc\t1801209600\nsnapshot_end_utc\t1800691200\nsnapshot_interval_sec\t21600\n"
                 "old_version\tv0\nold_revision\tr0\nold_version_hash\t%s\nold_tools_hash\t%s\n"
                 "new_version\tv1\nnew_revision\tr1\nnew_version_hash\t%s\nnew_tools_hash\t%s\n"
                 "cpus_per_job\t4\nbudget_per_snapshot_sec\t10800\ndiscover_pct\t90\nshrink_pct\t10\nmin_exposed\t50\n",
                 old_h, old_th, old_h, new_th);
        ok = expect(write_file(man_path, bad_man) && write_file(snap_path, "# empty\n") &&
                    expect_compare_rejected(binary, man_path, snap_path, def_path, out_tsv, "compare rejects identical old/new hashes in manifest"), "same-hash manifest check") && ok;
    }
    return ok;
}

int main(int argc, char** argv)
{
    bool ok = true;
    const char* const binary = argc >= 2 ? argv[1] : "build/search";
    char directory[POLICY_MAX_PATH];
    directory[0] = '\0';
    const char* tmp = getenv("TMPDIR");
    if (tmp == NULL || *tmp == '\0')
    {
        tmp = "/tmp";
    }
    const int made = snprintf(directory, sizeof(directory), "%s/search-policy.XXXXXX", tmp);
    const bool created = made > 0 && (size_t)made < sizeof(directory) && mkdtemp(directory) != NULL;
    ok = expect(created, "temporary directory created") && ok;
    if (created)
    {
        char modes_path[POLICY_MAX_PATH];
        char known_path[POLICY_MAX_PATH];
        const bool found_modes = resolve_repo_file(modes_path, sizeof(modes_path), "src/samples/compiler/search/modes.tsv");
        const bool found_known = resolve_repo_file(known_path, sizeof(known_path), "src/samples/compiler/search/known.tsv");
        ok = expect(found_modes, "real modes.tsv found") && ok;
        ok = expect(found_known, "real known.tsv found") && ok;
        if (found_modes && found_known)
        {
            ok = expect(test_host_and_self(binary), "host and --self-test") && ok;
            ok = expect(test_known_policy(binary, modes_path, known_path, directory), "known.tsv policy") && ok;
            ok = expect(test_plan(binary, modes_path, known_path, directory), "plan") && ok;
            ok = expect(test_cohort(binary, directory), "cohort") && ok;
            ok = expect(test_compare_plan_and_versions(binary, modes_path, known_path, directory), "compare-plan and versions") && ok;
            ok = expect(test_compare_four_way(binary, directory), "compare four-way report") && ok;
        }
        remove_tree(directory);
    }
    printf("search-policy: %s\n", ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}
