// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Wavefront v3 measurement-hygiene benchmark harness (#4961):
//   - Pins ONCE to the target CPU (default CPU 2) via sched_setaffinity; verifies SMT sibling idle.
//   - Times fresh compiler processes directly via posix_spawn + wait4 (ZERO launcher inside timer).
//   - Parses `perf stat -j` by JSON key name ("pcnt-running", "counter-value", "event") across both
//     single-sample and repeated (-r N) outputs, rejecting missing events, zero event runtime, and any
//     running share that is not finite or lies outside [99.5, 100].
//   - Reports the SMT sibling's busy share over the timed window (from /proc/stat) and rejects a run
//     where it exceeds --sibling-max (default 2%).
//   - Keeps every sample in run order (--raw FILE) and labels the untimed warm-up run "first".
//   - --pair: interleaves several commands round by round for paired comparisons (#5266). A fresh process
//     runs faster after a run of its own binary than after another arm's, so each round runs every arm
//     --repeat times in a row (default 2): the first run follows another arm, the rest follow themselves.
//     Each sample carries the arm that ran before it; the summary reports, for each arm, the median after
//     itself (the state a build is in, the one gates use) and the median after another arm, and their
//     ratios to the first arm. Round 0 is warm-up and not counted. Layout: wfb_pair_order (who runs when),
//     wfb_pair_summarize (medians by state), wfb_pair_main (runs and prints), wfb_self_test_pair.
//   - --check-placements BIN1 BIN2...: reads ELF64 .symtab from each linked executable or PIE
//     (ET_EXEC/ET_DYN; rejects relocatable objects ET_REL) and fails unless all hot symbols
//     (wf_eval_expr, wf_lower_function_body_fast, wf_lex_tile_core, wf_pp_expand_raw_to_tile,
//     wf_encode_flush) have pairwise distinct (addr & 0xfff) (#5237).
#define _GNU_SOURCE
#include <elf.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <sched.h>
#include <spawn.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

extern char** environ;

typedef struct WfbRun WfbRun;
struct WfbRun
{
    uint64_t wall_ns;
    long maxrss_kb;
    long faults;
};

typedef struct WfbPerfEv WfbPerfEv;
struct WfbPerfEv
{
    char name[64];
    double value;
    double pcnt_running;
    bool valid;
};

typedef struct WfbPerfPass WfbPerfPass;
struct WfbPerfPass
{
    WfbPerfEv ev[16];
    uint32_t count;
    double min_pcnt;
    bool ok;
    char err[256];
};

static uint64_t wfb_now_ns(void)
{
    struct timespec ts;
    (void)clock_gettime(CLOCK_MONOTONIC_RAW, &ts);
    return (uint64_t)ts.tv_sec * UINT64_C(1000000000) + (uint64_t)ts.tv_nsec;
}

static int wfb_cmp_u64(const void* a, const void* b)
{
    const uint64_t va = *(const uint64_t*)a, vb = *(const uint64_t*)b;
    return (va < vb) ? -1 : (va > vb ? 1 : 0);
}

static int wfb_cmp_long(const void* a, const void* b)
{
    const long va = *(const long*)a, vb = *(const long*)b;
    return (va < vb) ? -1 : (va > vb ? 1 : 0);
}

static bool wfb_pin_cpu(int cpu, char* sib_info, size_t sib_cap, int* sibling)
{
    bool result;
    cpu_set_t set;
    CPU_ZERO(&set);
    CPU_SET(cpu, &set);
    if (sched_setaffinity(0, sizeof(set), &set) != 0)
    {
        perror("sched_setaffinity");
        result = false;
    }
    else
    {
        *sibling = -1;
        snprintf(sib_info, sib_cap, "unknown");
        char path[128];
        snprintf(path, sizeof(path), "/sys/devices/system/cpu/cpu%d/topology/thread_siblings_list", cpu);
        FILE* f = fopen(path, "r");
        if (f != NULL)
        {
            if (fgets(sib_info, (int)sib_cap, f) != NULL)
            {
                size_t n = strlen(sib_info);
                while (n > 0u && (sib_info[n - 1u] == '\n' || sib_info[n - 1u] == '\r'))
                {
                    sib_info[--n] = '\0';
                }
                // "2,10" or "2-3": the sibling is the listed CPU that is not `cpu`.
                const char* q = sib_info;
                while (*q != '\0')
                {
                    char* end = NULL;
                    const long v = strtol(q, &end, 10);
                    if (end == q)
                    {
                        break;
                    }
                    if (v != cpu)
                    {
                        *sibling = (int)v;
                    }
                    q = (*end == ',' || *end == '-') ? end + 1 : end;
                }
            }
            fclose(f);
        }
        result = true;
    }
    return result;
}

// Busy and total jiffies of one CPU from /proc/stat (user nice system idle iowait irq softirq steal).
static bool wfb_cpu_jiffies(int cpu, uint64_t* busy, uint64_t* total)
{
    bool found = false;
    *busy = 0u;
    *total = 0u;
    FILE* f = fopen("/proc/stat", "r");
    if (f != NULL)
    {
        char line[512];
        char want[32];
        snprintf(want, sizeof(want), "cpu%d ", cpu);
        while (!found && fgets(line, sizeof(line), f) != NULL)
        {
            if (strncmp(line, want, strlen(want)) == 0)
            {
                unsigned long long v[8] = { 0 };
                const int n = sscanf(line + strlen(want), "%llu %llu %llu %llu %llu %llu %llu %llu",
                                     &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6], &v[7]);
                if (n >= 4)
                {
                    for (int i = 0; i < 8; i += 1)
                    {
                        *total += v[i];
                    }
                    *busy = *total - v[3] - v[4];
                    found = true;
                }
            }
        }
        fclose(f);
    }
    return found;
}

typedef struct WfbSibling WfbSibling;
struct WfbSibling
{
    int cpu;
    uint64_t busy0;
    uint64_t total0;
};

static void wfb_sibling_begin(WfbSibling* s, int cpu)
{
    s->cpu = cpu;
    s->busy0 = 0u;
    s->total0 = 0u;
    if (cpu >= 0)
    {
        (void)wfb_cpu_jiffies(cpu, &s->busy0, &s->total0);
    }
}

// The sibling's busy share since wfb_sibling_begin, in percent (-1 if unknown).
static double wfb_sibling_end(const WfbSibling* s)
{
    double pct = -1.0;
    uint64_t busy1 = 0u, total1 = 0u;
    if (s->cpu >= 0 && wfb_cpu_jiffies(s->cpu, &busy1, &total1) && total1 > s->total0)
    {
        pct = 100.0 * (double)(busy1 - s->busy0) / (double)(total1 - s->total0);
    }
    return pct;
}

// Extract a JSON string value for key `"key"` on a single JSON line.
static bool wfb_json_get_str(const char* line, const char* key, char* out, size_t cap)
{
    bool result;
    char pat[96];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char* p = strstr(line, pat);
    if (p == NULL)
    {
        result = false;
    }
    else
    {
        p += strlen(pat);
        while (*p == ' ' || *p == '\t' || *p == ':')
        {
            p += 1;
        }
        if (*p != '"')
        {
            result = false;
        }
        else
        {
            p += 1;
            size_t n = 0u;
            while (*p != '\0' && *p != '"' && n + 1u < cap)
            {
                if (*p == '\\' && p[1] != '\0')
                {
                    p += 1;
                }
                out[n++] = *p++;
            }
            out[n] = '\0';
            result = *p == '"';
        }
    }
    return result;
}

// Extract a JSON numeric (or quoted numeric) value for key `"key"` on a single JSON line.
static bool wfb_json_get_num(const char* line, const char* key, double* out)
{
    bool result;
    char pat[96];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char* p = strstr(line, pat);
    if (p == NULL)
    {
        result = false;
    }
    else
    {
        p += strlen(pat);
        while (*p == ' ' || *p == '\t' || *p == ':')
        {
            p += 1;
        }
        bool quoted = false;
        if (*p == '"')
        {
            quoted = true;
            p += 1;
        }
        char* endp = NULL;
        errno = 0;
        const double v = strtod(p, &endp);
        if (errno != 0 || endp == p)
        {
            result = false;
        }
        else
        {
            if (quoted && *endp != '"')
            {
                result = false;
            }
            else
            {
                *out = v;
                result = true;
            }
        }
    }
    return result;
}

// Strictly parse `perf stat -j` stderr text against expected comma-separated event list.
// Works identically on single-sample and repeated (`-r N`) outputs because fields are read by JSON key name.
static WfbPerfPass wfb_parse_perf_json(const char* text, const char* expected_csv, double min_pcnt_req)
{
    WfbPerfPass result;
    bool done = false;
    WfbPerfPass res;
    memset(&res, 0, sizeof(res));
    res.min_pcnt = 100.0;
    res.ok = true;

    // Parse expected event names:
    char exp_copy[512];
    snprintf(exp_copy, sizeof(exp_copy), "%s", expected_csv);
    char* tok = exp_copy;
    while (tok != NULL && *tok != '\0' && res.count < 16u)
    {
        char* comma = strchr(tok, ',');
        if (comma != NULL)
        {
            *comma = '\0';
        }
        snprintf(res.ev[res.count].name, sizeof(res.ev[res.count].name), "%s", tok);
        res.count += 1u;
        tok = (comma != NULL) ? (comma + 1) : NULL;
    }

    const char* line = text;
    while (!done && line != NULL && *line != '\0')
    {
        const char* nl = strchr(line, '\n');
        const size_t llen = (nl != NULL) ? (size_t)(nl - line) : strlen(line);
        if (llen > 2u && llen < 2048u)
        {
            char buf[2048];
            memcpy(buf, line, llen);
            buf[llen] = '\0';
            char ev_name[64];
            if (wfb_json_get_str(buf, "event", ev_name, sizeof(ev_name)))
            {
                for (uint32_t i = 0u; i < res.count; i += 1u)
                {
                    if (strcmp(res.ev[i].name, ev_name) != 0)
                    {
                        continue;
                    }
                    double val = 0.0, pcnt = -1.0;
                    if (!wfb_json_get_num(buf, "counter-value", &val))
                    {
                        res.ok = false;
                        snprintf(res.err, sizeof(res.err), "non-numeric counter-value for event '%s'", ev_name);
                        result = res;
                        done = true;
                        break;
                    }
                    if (!wfb_json_get_num(buf, "pcnt-running", &pcnt))
                    {
                        res.ok = false;
                        snprintf(res.err, sizeof(res.err), "missing pcnt-running for event '%s'", ev_name);
                        result = res;
                        done = true;
                        break;
                    }
                    double runtime = 0.0;
                    if (!wfb_json_get_num(buf, "event-runtime", &runtime) || !(runtime > 0.0))
                    {
                        res.ok = false;
                        snprintf(res.err, sizeof(res.err), "missing or zero event-runtime for event '%s'", ev_name);
                        result = res;
                        done = true;
                        break;
                    }
                    if (!isfinite(pcnt) || !isfinite(val) || pcnt > 100.000001)
                    {
                        res.ok = false;
                        snprintf(res.err, sizeof(res.err), "event '%s': invalid running share %g", ev_name, pcnt);
                        result = res;
                        done = true;
                        break;
                    }
                    res.ev[i].value = val;
                    res.ev[i].pcnt_running = pcnt;
                    res.ev[i].valid = true;
                    if (pcnt < res.min_pcnt)
                    {
                        res.min_pcnt = pcnt;
                    }
                    if (pcnt < min_pcnt_req)
                    {
                        res.ok = false;
                        snprintf(res.err, sizeof(res.err), "event '%s' multiplexed: pcnt-running=%.2f%% < %.2f%%", ev_name, pcnt, min_pcnt_req);
                        result = res;
                        done = true;
                        break;
                    }
                    break;
                }
            }
        }
        line = (nl != NULL) ? (nl + 1) : NULL;
    }
    if (!done)
    {
        for (uint32_t i = 0u; i < res.count; i += 1u)
        {
            if (!res.ev[i].valid)
            {
                res.ok = false;
                snprintf(res.err, sizeof(res.err), "missing event '%s' in perf stat -j output", res.ev[i].name);
                result = res;
                done = true;
                break;
            }
        }
        if (!done)
        {
            result = res;
        }
    }
    return result;
}

static double wfb_perf_find(const WfbPerfPass* p, const char* name)
{
    double result;
    bool done = false;
    for (uint32_t i = 0u; i < p->count; i += 1u)
    {
        if (strcmp(p->ev[i].name, name) == 0)
        {
            result = p->ev[i].value;
            done = true;
            break;
        }
    }
    if (!done)
    {
        result = 0.0;
    }
    return result;
}

static bool wfb_spawn_wait4(char* const* argv, WfbRun* out)
{
    bool result;
    bool done = false;
    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_addopen(&fa, STDOUT_FILENO, "/dev/null", O_WRONLY, 0);

    const uint64_t t0 = wfb_now_ns();
    pid_t pid = 0;
    const int rc = posix_spawnp(&pid, argv[0], &fa, NULL, argv, environ);
    if (rc != 0)
    {
        posix_spawn_file_actions_destroy(&fa);
        fprintf(stderr, "wf_bench: posix_spawnp(%s) failed: %s\n", argv[0], strerror(rc));
        result = false;
    }
    else
    {
        int status = 0;
        struct rusage ru;
        memset(&ru, 0, sizeof(ru));
        while (wait4(pid, &status, 0, &ru) < 0)
        {
            if (errno != EINTR)
            {
                posix_spawn_file_actions_destroy(&fa);
                perror("wait4");
                result = false;
                done = true;
                break;
            }
        }
        if (!done)
        {
            const uint64_t t1 = wfb_now_ns();
            posix_spawn_file_actions_destroy(&fa);
            if (!WIFEXITED(status) || WEXITSTATUS(status) != 0)
            {
                fprintf(stderr, "wf_bench: command '%s' failed (status=%d)\n", argv[0], status);
                result = false;
            }
            else
            {
                if (out != NULL)
                {
                    out->wall_ns = t1 - t0;
                    out->maxrss_kb = ru.ru_maxrss;
                    out->faults = ru.ru_minflt + ru.ru_majflt;
                }
                result = true;
            }
        }
    }
    return result;
}

static bool wfb_run_perf_stat(char* const* cmd, const char* events, int reps, WfbPerfPass* out, char** raw_out)
{
    bool result;
    bool done = false;
    int pipefd[2];
    if (pipe(pipefd) != 0)
    {
        perror("pipe");
        result = false;
    }
    else
    {
        char* pargv[256];
        int n = 0;
        char rbuf[16];
        snprintf(rbuf, sizeof(rbuf), "%d", reps);
        pargv[n++] = (char*)"perf";
        pargv[n++] = (char*)"stat";
        pargv[n++] = (char*)"-j";
        if (reps > 1)
        {
            pargv[n++] = (char*)"-r";
            pargv[n++] = rbuf;
        }
        pargv[n++] = (char*)"-e";
        pargv[n++] = (char*)events;
        pargv[n++] = (char*)"--";
        for (int i = 0; cmd[i] != NULL && n < 254; i += 1)
        {
            pargv[n++] = cmd[i];
        }
        pargv[n] = NULL;

        posix_spawn_file_actions_t fa;
        posix_spawn_file_actions_init(&fa);
        posix_spawn_file_actions_addopen(&fa, STDOUT_FILENO, "/dev/null", O_WRONLY, 0);
        posix_spawn_file_actions_adddup2(&fa, pipefd[1], STDERR_FILENO);
        posix_spawn_file_actions_addclose(&fa, pipefd[0]);
        posix_spawn_file_actions_addclose(&fa, pipefd[1]);

        pid_t pid = 0;
        const int rc = posix_spawnp(&pid, "perf", &fa, NULL, pargv, environ);
        posix_spawn_file_actions_destroy(&fa);
        close(pipefd[1]);
        if (rc != 0)
        {
            close(pipefd[0]);
            fprintf(stderr, "wf_bench: perf spawn failed: %s\n", strerror(rc));
            result = false;
        }
        else
        {
            size_t cap = 16384u, len = 0u;
            char* buf = (char*)malloc(cap);
            if (buf == NULL)
            {
                close(pipefd[0]);
                result = false;
            }
            else
            {
                for (;;)
                {
                    if (len + 4096u > cap)
                    {
                        cap *= 2u;
                        buf = (char*)realloc(buf, cap);
                        if (buf == NULL)
                        {
                            close(pipefd[0]);
                            result = false;
                            done = true;
                            break;
                        }
                    }
                    const ssize_t r = read(pipefd[0], buf + len, cap - len - 1u);
                    if (r < 0)
                    {
                        if (errno == EINTR)
                        {
                            continue;
                        }
                        break;
                    }
                    if (r == 0)
                    {
                        break;
                    }
                    len += (size_t)r;
                }
                if (!done)
                {
                    buf[len] = '\0';
                    close(pipefd[0]);

                    int status = 0;
                    while (waitpid(pid, &status, 0) < 0)
                    {
                        if (errno != EINTR)
                        {
                            break;
                        }
                    }
                    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0)
                    {
                        fprintf(stderr, "wf_bench: perf stat failed:\n%s\n", buf);
                        free(buf);
                        result = false;
                    }
                    else
                    {
                        *out = wfb_parse_perf_json(buf, events, 99.5);
                        if (raw_out != NULL)
                        {
                            *raw_out = buf;
                        }
                        else
                        {
                            free(buf);
                        }
                        if (!out->ok)
                        {
                            fprintf(stderr, "wf_bench: perf validation REJECTED: %s\n", out->err);
                            result = false;
                        }
                        else
                        {
                            result = true;
                        }
                    }
                }
            }
        }
    }
    return result;
}

typedef struct WfbCmdList WfbCmdList;
struct WfbCmdList
{
    char** lines;
    char*** argvs;
    uint32_t count;
};

static bool wfb_load_cmd_list(const char* path, WfbCmdList* out)
{
    bool result;
    memset(out, 0, sizeof(*out));
    FILE* f = fopen(path, "r");
    if (f == NULL)
    {
        perror("fopen list");
        result = false;
    }
    else
    {
        uint32_t cap = 256u;
        out->lines = (char**)calloc(cap, sizeof(char*));
        out->argvs = (char***)calloc(cap, sizeof(char**));
        char* line = NULL;
        size_t lcap = 0u;
        ssize_t n = 0;
        while ((n = getline(&line, &lcap, f)) > 0)
        {
            while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r'))
            {
                line[--n] = '\0';
            }
            if (n == 0)
            {
                continue;
            }
            if (out->count >= cap)
            {
                cap *= 2u;
                out->lines = (char**)realloc(out->lines, cap * sizeof(char*));
                out->argvs = (char***)realloc(out->argvs, cap * sizeof(char**));
            }
            char* copy = strdup(line);
            char** argv = (char**)calloc(256u, sizeof(char*));
            int na = 0;
            char* p = copy;
            while (*p != '\0' && na < 255)
            {
                while (*p == ' ' || *p == '\t')
                {
                    p += 1;
                }
                if (*p == '\0')
                {
                    break;
                }
                if (*p == '\'' || *p == '"')
                {
                    char q = *p++;
                    argv[na++] = p;
                    while (*p != '\0' && *p != q)
                    {
                        p += 1;
                    }
                    if (*p != '\0')
                    {
                        *p++ = '\0';
                    }
                }
                else
                {
                    argv[na++] = p;
                    while (*p != '\0' && *p != ' ' && *p != '\t')
                    {
                        p += 1;
                    }
                    if (*p != '\0')
                    {
                        *p++ = '\0';
                    }
                }
            }
            if (na == 0)
            {
                free(copy);
                free(argv);
                continue;
            }
            argv[na] = NULL;
            out->lines[out->count] = copy;
            out->argvs[out->count] = argv;
            out->count += 1u;
        }
        free(line);
        fclose(f);
        result = out->count > 0u;
    }
    return result;
}

static bool wfb_run_list_once(const WfbCmdList* list, WfbRun* out)
{
    bool result;
    bool done = false;
    const uint64_t t0 = wfb_now_ns();
    long tot_faults = 0, max_rss = 0;
    for (uint32_t i = 0u; i < list->count; i += 1u)
    {
        WfbRun r;
        if (!wfb_spawn_wait4(list->argvs[i], &r))
        {
            result = false;
            done = true;
            break;
        }
        tot_faults += r.faults;
        if (r.maxrss_kb > max_rss)
        {
            max_rss = r.maxrss_kb;
        }
    }
    if (!done)
    {
        const uint64_t t1 = wfb_now_ns();
        out->wall_ns = t1 - t0;
        out->maxrss_kb = max_rss;
        out->faults = tot_faults;
        result = true;
    }
    return result;
}

static int wfb_self_test_perf(void)
{
    int result;
    bool done = false;
    const char* single_json =
        "{\"counter-value\" : \"56170000.000000\", \"unit\" : \"\", \"event\" : \"cycles:u\", \"event-runtime\" : 11400000, \"pcnt-running\" : 100.00}\n"
        "{\"counter-value\" : \"7360000.000000\", \"unit\" : \"\", \"event\" : \"cycles:k\", \"event-runtime\" : 11400000, \"pcnt-running\" : 100.00}\n"
        "{\"counter-value\" : \"113410000.000000\", \"unit\" : \"\", \"event\" : \"instructions:u\", \"event-runtime\" : 11400000, \"pcnt-running\" : 100.00}\n"
        "{\"counter-value\" : \"873600.000000\", \"unit\" : \"\", \"event\" : \"branch-misses:u\", \"event-runtime\" : 11400000, \"pcnt-running\" : 100.00}\n";
    const char* repeat_json =
        "{\"counter-value\" : \"56100000.000000\", \"unit\" : \"\", \"event\" : \"cycles:u\", \"variance\" : 0.12, \"event-runtime\" : 11412345, \"pcnt-running\" : 99.85}\n"
        "{\"counter-value\" : \"7310000.000000\", \"unit\" : \"\", \"event\" : \"cycles:k\", \"variance\" : 0.45, \"event-runtime\" : 11412345, \"pcnt-running\" : 99.85}\n"
        "{\"counter-value\" : \"113400000.000000\", \"unit\" : \"\", \"event\" : \"instructions:u\", \"variance\" : 0.00, \"event-runtime\" : 11412345, \"pcnt-running\" : 100.00}\n"
        "{\"counter-value\" : \"870000.000000\", \"unit\" : \"\", \"event\" : \"branch-misses:u\", \"variance\" : 0.21, \"event-runtime\" : 11412345, \"pcnt-running\" : 99.85}\n";
    const char* mux_json =
        "{\"counter-value\" : \"56100000.000000\", \"unit\" : \"\", \"event\" : \"cycles:u\", \"variance\" : 0.12, \"event-runtime\" : 8500000, \"pcnt-running\" : 74.82}\n"
        "{\"counter-value\" : \"7310000.000000\", \"unit\" : \"\", \"event\" : \"cycles:k\", \"variance\" : 0.45, \"event-runtime\" : 8500000, \"pcnt-running\" : 74.82}\n"
        "{\"counter-value\" : \"113400000.000000\", \"unit\" : \"\", \"event\" : \"instructions:u\", \"variance\" : 0.00, \"event-runtime\" : 8500000, \"pcnt-running\" : 74.82}\n"
        "{\"counter-value\" : \"870000.000000\", \"unit\" : \"\", \"event\" : \"branch-misses:u\", \"variance\" : 0.21, \"event-runtime\" : 8500000, \"pcnt-running\" : 74.82}\n";
    const char* missing_json =
        "{\"counter-value\" : \"56100000.000000\", \"unit\" : \"\", \"event\" : \"cycles:u\", \"event-runtime\" : 11400000, \"pcnt-running\" : 100.00}\n"
        "{\"counter-value\" : \"<not supported>\", \"unit\" : \"\", \"event\" : \"cycles:k\", \"event-runtime\" : 0, \"pcnt-running\" : 100.00}\n";
    const char* evs = "cycles:u,cycles:k,instructions:u,branch-misses:u";

    WfbPerfPass p1 = wfb_parse_perf_json(single_json, evs, 99.5);
    if (!p1.ok || fabs(p1.min_pcnt - 100.0) > 1e-6 || fabs(wfb_perf_find(&p1, "cycles:u") - 56170000.0) > 1.0)
    {
        fprintf(stderr, "FAIL self-test 1 (single sample): %s\n", p1.err);
        result = 1;
    }
    else
    {
        WfbPerfPass p2 = wfb_parse_perf_json(repeat_json, evs, 99.5);
        if (!p2.ok || fabs(p2.min_pcnt - 99.85) > 1e-6 || fabs(wfb_perf_find(&p2, "cycles:k") - 7310000.0) > 1.0)
        {
            fprintf(stderr, "FAIL self-test 2 (repeated -r N sample): %s\n", p2.err);
            result = 1;
        }
        else
        {
            WfbPerfPass p3 = wfb_parse_perf_json(mux_json, evs, 99.5);
            if (p3.ok)
            {
                fprintf(stderr, "FAIL self-test 3 (must reject pcnt-running 74.82%% < 99.5%%)\n");
                result = 1;
            }
            else
            {
                WfbPerfPass p4 = wfb_parse_perf_json(missing_json, evs, 99.5);
                if (p4.ok)
                {
                    fprintf(stderr, "FAIL self-test 4 (must reject <not supported> / missing event)\n");
                    result = 1;
                }
                else
                {
                    const char* ns_json =
                        "{\"counter-value\" : \"56100000.000000\", \"unit\" : \"\", \"event\" : \"cycles:u\", \"event-runtime\" : 11835881, \"pcnt-running\" : 11835881.00}\n"
                        "{\"counter-value\" : \"7310000.000000\", \"unit\" : \"\", \"event\" : \"cycles:k\", \"event-runtime\" : 11835881, \"pcnt-running\" : 100.00}\n"
                        "{\"counter-value\" : \"113400000.000000\", \"unit\" : \"\", \"event\" : \"instructions:u\", \"event-runtime\" : 11835881, \"pcnt-running\" : 100.00}\n"
                        "{\"counter-value\" : \"870000.000000\", \"unit\" : \"\", \"event\" : \"branch-misses:u\", \"event-runtime\" : 11835881, \"pcnt-running\" : 100.00}\n";
                    const char* nan_json =
                        "{\"counter-value\" : \"56100000.000000\", \"unit\" : \"\", \"event\" : \"cycles:u\", \"event-runtime\" : 11400000, \"pcnt-running\" : \"NaN\"}\n"
                        "{\"counter-value\" : \"7310000.000000\", \"unit\" : \"\", \"event\" : \"cycles:k\", \"event-runtime\" : 11400000, \"pcnt-running\" : 100.00}\n"
                        "{\"counter-value\" : \"113400000.000000\", \"unit\" : \"\", \"event\" : \"instructions:u\", \"event-runtime\" : 11400000, \"pcnt-running\" : 100.00}\n"
                        "{\"counter-value\" : \"870000.000000\", \"unit\" : \"\", \"event\" : \"branch-misses:u\", \"event-runtime\" : 11400000, \"pcnt-running\" : 100.00}\n";
                    const char* zero_json =
                        "{\"counter-value\" : \"56100000.000000\", \"unit\" : \"\", \"event\" : \"cycles:u\", \"event-runtime\" : 0, \"pcnt-running\" : 100.00}\n"
                        "{\"counter-value\" : \"7310000.000000\", \"unit\" : \"\", \"event\" : \"cycles:k\", \"event-runtime\" : 11400000, \"pcnt-running\" : 100.00}\n"
                        "{\"counter-value\" : \"113400000.000000\", \"unit\" : \"\", \"event\" : \"instructions:u\", \"event-runtime\" : 11400000, \"pcnt-running\" : 100.00}\n"
                        "{\"counter-value\" : \"870000.000000\", \"unit\" : \"\", \"event\" : \"branch-misses:u\", \"event-runtime\" : 11400000, \"pcnt-running\" : 100.00}\n";
                    const char* const bad[3] = { ns_json, nan_json, zero_json };
                    const char* const bad_name[3] = { "a running time read as a share", "a NaN share", "zero event runtime" };
                    for (uint32_t i = 0u; i < 3u; i += 1u)
                    {
                        WfbPerfPass pb = wfb_parse_perf_json(bad[i], evs, 99.5);
                        if (pb.ok)
                        {
                            fprintf(stderr, "FAIL self-test %u (must reject %s)\n", 5u + i, bad_name[i]);
                            result = 1;
                            done = true;
                            break;
                        }
                    }
                    if (!done)
                    {
                        printf("wf_bench --self-test: perf stat -j reader 7/7 PASS (single=100.00%%, repeat=99.85%%, mux, missing, ns-as-share, NaN, zero runtime REJECTED)\n");
                        result = 0;
                    }
                }
            }
        }
    }
    return result;
}

static int wfb_cmp_double(const void* a, const void* b)
{
    const double va = *(const double*)a, vb = *(const double*)b;
    return (va < vb) ? -1 : (va > vb ? 1 : 0);
}

static double wfb_median_u64(const uint64_t* v, int n)
{
    uint64_t tmp[4096];
    const int m = n < 4096 ? n : 4096;
    memcpy(tmp, v, (size_t)m * sizeof(uint64_t));
    qsort(tmp, (size_t)m, sizeof(uint64_t), wfb_cmp_u64);
    return (m % 2 == 1) ? (double)tmp[m / 2] : 0.5 * ((double)tmp[m / 2 - 1] + (double)tmp[m / 2]);
}

static bool wfb_sibling_ok(double pct, double max_pct, int sibling)
{
    bool ok = true;
    if (sibling >= 0 && pct > max_pct)
    {
        fprintf(stderr, "wf_bench: REJECTED: SMT sibling cpu%d was %.2f%% busy during the timed window (max %.2f%%)\n", sibling, pct, max_pct);
        ok = false;
    }
    return ok;
}

#define BUSTER_WFB_MAX_VARIANTS 8
#define BUSTER_WFB_MAX_REPS 1024
#define BUSTER_WFB_MAX_REPEAT 4
#define BUSTER_WFB_DEFAULT_REPEAT 2
#define BUSTER_WFB_MAX_STATE_SAMPLES (BUSTER_WFB_MAX_REPS * BUSTER_WFB_MAX_REPEAT)
#define BUSTER_WFB_MAX_PAIR_SAMPLES ((BUSTER_WFB_MAX_REPS + 1) * BUSTER_WFB_MAX_REPEAT * BUSTER_WFB_MAX_VARIANTS)
// The predecessor of the first run of a --pair invocation: no arm of ours ran before it.
#define BUSTER_WFB_PREV_NONE 255u

// One timed run of --pair, in run order. `prev` is the arm whose process ran just before this one.
typedef struct WfbPairSample WfbPairSample;
struct WfbPairSample
{
    uint64_t wall_ns;
    uint32_t round;
    uint8_t arm;
    uint8_t prev;
};

// The counted samples of one arm in one state (after itself, or after another arm).
typedef struct WfbArmState WfbArmState;
struct WfbArmState
{
    double median_ns;
    double q1_ns;
    double q3_ns;
    uint32_t count;
};

typedef struct WfbArmSummary WfbArmSummary;
struct WfbArmSummary
{
    WfbArmState self;
    WfbArmState other;
};

// The arm at `position` of a --pair round: arms run in the order given, each `repeat` times in a row
// (A A B B C C with the default 2). The order is the same every round: rotating the start slot, as
// --pair once did, makes a two-arm round start with the arm the previous round ended with, so the
// rounds alternate between states (#5266). Which state a sample is in is read from its predecessor.
static uint32_t wfb_pair_order(uint32_t position, uint32_t repeat)
{
    const uint32_t result = position / repeat;
    return result;
}

static WfbArmState wfb_arm_state(const uint64_t* values, uint32_t count)
{
    WfbArmState result;
    memset(&result, 0, sizeof(result));
    result.count = count;
    if (count > 0u)
    {
        uint64_t sorted[BUSTER_WFB_MAX_STATE_SAMPLES];
        memcpy(sorted, values, (size_t)count * sizeof(uint64_t));
        qsort(sorted, (size_t)count, sizeof(uint64_t), wfb_cmp_u64);
        const uint32_t middle = count / 2u;
        result.median_ns = (count % 2u == 1u) ? (double)sorted[middle] : 0.5 * ((double)sorted[middle - 1u] + (double)sorted[middle]);
        result.q1_ns = (double)sorted[count / 4u];
        result.q3_ns = (double)sorted[(3u * count) / 4u];
    }
    return result;
}

// Splits each arm's counted samples by state: after a run of the same arm, or after another arm's
// (or, for the very first run, after none). Round 0 is warm-up: its first timed run reads high while
// the machine settles, so no round-0 sample is counted.
static void wfb_pair_summarize(const WfbPairSample* samples, uint32_t sample_count, uint32_t arm_count, WfbArmSummary* out)
{
    static uint64_t self_values[BUSTER_WFB_MAX_STATE_SAMPLES];
    static uint64_t other_values[BUSTER_WFB_MAX_STATE_SAMPLES];
    for (uint32_t arm = 0u; arm < arm_count; arm += 1u)
    {
        uint32_t self_count = 0u;
        uint32_t other_count = 0u;
        for (uint32_t i = 0u; i < sample_count; i += 1u)
        {
            const WfbPairSample* sample = &samples[i];
            const bool counted = sample->round > 0u && sample->arm == arm;
            if (counted && sample->prev == arm && self_count < BUSTER_WFB_MAX_STATE_SAMPLES)
            {
                self_values[self_count] = sample->wall_ns;
                self_count += 1u;
            }
            else if (counted && sample->prev != arm && other_count < BUSTER_WFB_MAX_STATE_SAMPLES)
            {
                other_values[other_count] = sample->wall_ns;
                other_count += 1u;
            }
        }
        out[arm].self = wfb_arm_state(self_values, self_count);
        out[arm].other = wfb_arm_state(other_values, other_count);
    }
}

// Ratio of two arms' medians in one state; NaN when either has no sample in it or the base median is not positive.
static double wfb_state_ratio(const WfbArmState* arm, const WfbArmState* base)
{
    const double result = (arm->count > 0u && base->count > 0u && base->median_ns > 0.0) ? arm->median_ns / base->median_ns : NAN;
    return result;
}

static void wfb_print_state(const char* name, const WfbArmState* state)
{
    if (state->count > 0u)
    {
        printf("after %s med=%8.3f ms (q1 %.3f q3 %.3f, n=%u)", name, state->median_ns * 1e-6, state->q1_ns * 1e-6, state->q3_ns * 1e-6, state->count);
    }
    else
    {
        printf("after %s med=       - ms (n=0)", name);
    }
}

static void wfb_print_ratio(const char* name, double ratio)
{
    if (isfinite(ratio))
    {
        printf("after %s %.4f", name, ratio);
    }
    else
    {
        printf("after %s -", name);
    }
}

// --pair: variants separated by ":::" after "--", each "LABEL cmd args...". After one untimed run of
// each arm ("first"), round 0 (warm-up, printed as "warmup") and rounds 1..reps run every arm `repeat`
// times in a row, in the order given (wfb_pair_order). Every run is printed in run order with the arm
// before it and its state; the summary gives each arm's medians after itself and after another arm,
// and the ratio of each to the first arm's in the same state. The after-itself ratio is the one a
// build lives in: a build starts the same compiler again and again.
static int wfb_pair_main(char** groups, int ngroups_args, int reps, int repeat, uint64_t src_bytes, FILE* raw, int sibling, double sib_max)
{
    int result;
    bool done = false;
    char** var_argv[BUSTER_WFB_MAX_VARIANTS];
    const char* var_label[BUSTER_WFB_MAX_VARIANTS];
    int nv = 0;
    int i = 0;
    while (i < ngroups_args && nv < BUSTER_WFB_MAX_VARIANTS)
    {
        var_label[nv] = groups[i];
        var_argv[nv] = groups + i + 1;
        int j = i + 1;
        while (j < ngroups_args && strcmp(groups[j], ":::") != 0)
        {
            j += 1;
        }
        groups[j < ngroups_args ? j : ngroups_args] = NULL;
        nv += 1;
        i = j + 1;
    }
    if (nv < 1 || reps < 1 || repeat < 1 || repeat > BUSTER_WFB_MAX_REPEAT)
    {
        result = 2;
    }
    else
    {
        static WfbPairSample samples[BUSTER_WFB_MAX_PAIR_SAMPLES];
        uint32_t sample_count = 0u;
        uint32_t prev = BUSTER_WFB_PREV_NONE;
        for (int v = 0; v < nv; v += 1)
        {
            WfbRun first;
            if (!wfb_spawn_wait4(var_argv[v], &first))
            {
                result = 1;
                done = true;
                break;
            }
            fprintf(raw, "first label=%s wall_ns=%llu faults=%ld\n", var_label[v], (unsigned long long)first.wall_ns, first.faults);
            prev = (uint32_t)v;
        }
        if (!done)
        {
            const uint32_t round_runs = (uint32_t)nv * (uint32_t)repeat;
            WfbSibling sw;
            wfb_sibling_begin(&sw, sibling);
            for (int r = 0; !done && r <= reps; r += 1)
            {
                for (uint32_t slot = 0u; slot < round_runs; slot += 1u)
                {
                    const uint32_t v = wfb_pair_order(slot, (uint32_t)repeat);
                    WfbRun cur;
                    if (!wfb_spawn_wait4(var_argv[v], &cur))
                    {
                        result = 1;
                        done = true;
                        break;
                    }
                    WfbPairSample* sample = &samples[sample_count];
                    sample->wall_ns = cur.wall_ns;
                    sample->round = (uint32_t)r;
                    sample->arm = (uint8_t)v;
                    sample->prev = (uint8_t)prev;
                    sample_count += 1u;
                    const char* prev_label = (prev == BUSTER_WFB_PREV_NONE) ? "-" : var_label[prev];
                    const char* state = (prev == v) ? "self" : "other";
                    fprintf(raw, "%s round=%d slot=%u label=%s prev=%s state=%s wall_ns=%llu faults=%ld rss_kb=%ld\n", (r == 0) ? "warmup" : "sample", r, slot,
                            var_label[v], prev_label, state, (unsigned long long)cur.wall_ns, cur.faults, cur.maxrss_kb);
                    prev = v;
                }
            }
            if (!done)
            {
                const double sib_pct = wfb_sibling_end(&sw);
                WfbArmSummary summary[BUSTER_WFB_MAX_VARIANTS];
                wfb_pair_summarize(samples, sample_count, (uint32_t)nv, summary);
                printf("pair | rounds=%d after warm-up round 0 | %d runs of each arm in a row", reps, repeat);
                if (sibling >= 0)
                {
                    printf(" | sibling cpu%d busy %.2f%%\n", sibling, sib_pct);
                }
                else
                {
                    printf(" | no SMT sibling online\n");
                }
                for (int v = 0; v < nv; v += 1)
                {
                    const WfbArmSummary* arm = &summary[v];
                    printf("  %-24s ", var_label[v]);
                    // GB/s follows the state it is computed from: after itself, or after other when no run followed itself.
                    const bool gbs_self = arm->self.count > 0u;
                    const bool gbs_other = !gbs_self && arm->other.count > 0u;
                    wfb_print_state("itself", &arm->self);
                    if (src_bytes > 0u && gbs_self && arm->self.median_ns > 0.0)
                    {
                        printf(" %5.3f GB/s", (double)src_bytes / arm->self.median_ns);
                    }
                    printf(" | ");
                    wfb_print_state("other", &arm->other);
                    if (src_bytes > 0u && gbs_other && arm->other.median_ns > 0.0)
                    {
                        printf(" %5.3f GB/s", (double)src_bytes / arm->other.median_ns);
                    }
                    if (v > 0)
                    {
                        printf(" | to %s: ", var_label[0]);
                        wfb_print_ratio("itself", wfb_state_ratio(&arm->self, &summary[0].self));
                        printf(", ");
                        wfb_print_ratio("other", wfb_state_ratio(&arm->other, &summary[0].other));
                    }
                    printf("\n");
                }
                result = wfb_sibling_ok(sib_pct, sib_max, sibling) ? 0 : 3;
            }
        }
    }
    return result;
}

// Builds a --pair sequence from per-state times: rounds 0..rounds, arms in `order` (one entry per run of a round,
// `order_count` entries; when `rotate`, each round starts one entry later, as --pair once did), with arm a's run taking
// self_ns[a] after itself, other_ns[a] after another arm, and round0_ns[a] in round 0 after another arm.
static uint32_t wfb_self_test_sequence(WfbPairSample* out, uint32_t rounds, const uint8_t* order, uint32_t order_count, bool rotate,
                                       const uint64_t* self_ns, const uint64_t* other_ns, const uint64_t* round0_ns, uint32_t first_prev)
{
    uint32_t count = 0u;
    uint32_t prev = first_prev;
    for (uint32_t r = 0u; r <= rounds; r += 1u)
    {
        for (uint32_t k = 0u; k < order_count; k += 1u)
        {
            const uint32_t arm = order[rotate ? (r + k) % order_count : k];
            const bool self = prev == arm;
            WfbPairSample* sample = &out[count];
            sample->wall_ns = self ? self_ns[arm] : ((r == 0u) ? round0_ns[arm] : other_ns[arm]);
            sample->round = r;
            sample->arm = (uint8_t)arm;
            sample->prev = (uint8_t)prev;
            count += 1u;
            prev = arm;
        }
    }
    return count;
}

// The two-group pattern of #5266 (#5212's radbin_main.c receipts, shaped): the base runs 5.5% slower after the
// candidate than after itself, the candidate 3% slower after the base, and the base's round-0 sample reads 2% high.
// With the old one-run rotation the per-round ratios fall in two groups (0.896 and 0.973) and their median lands on
// round 0 (0.905); by state the ratios are 0.9450 after itself and 0.9226 after the other arm. The second case runs
// the default design (each arm twice in a row) and must count one sample of each arm in each state a round.
static int wfb_self_test_pair(void)
{
    int result;
    static WfbPairSample samples[64];
    const uint64_t self_ns[2] = {
        1000000u,
        945000u,
    };
    const uint64_t other_ns[2] = {
        1055000u,
        973350u,
    };
    const uint64_t round0_ns[2] = {
        1075000u,
        973350u,
    };
    const double want_self = 945000.0 / 1000000.0;
    const double want_other = 973350.0 / 1055000.0;
    const uint8_t rotated[2] = {
        0u,
        1u,
    };
    WfbArmSummary old_design[2];
    const uint32_t old_count = wfb_self_test_sequence(samples, 6u, rotated, 2u, true, self_ns, other_ns, round0_ns, 1u);
    wfb_pair_summarize(samples, old_count, 2u, old_design);
    const double old_self = wfb_state_ratio(&old_design[1].self, &old_design[0].self);
    const double old_other = wfb_state_ratio(&old_design[1].other, &old_design[0].other);
    // Rounds 1..6 alternate: each arm follows itself in three and the other arm in three; round 0 is not counted.
    const bool old_counts = old_design[0].self.count == 3u && old_design[0].other.count == 3u && old_design[1].self.count == 3u && old_design[1].other.count == 3u;
    // What --pair used to report for the same samples: the median of the seven per-round ratios.
    uint64_t round_ns[7][2];
    memset(round_ns, 0, sizeof(round_ns));
    for (uint32_t i = 0u; i < old_count; i += 1u)
    {
        round_ns[samples[i].round][samples[i].arm] = samples[i].wall_ns;
    }
    double round_ratio[7];
    for (uint32_t r = 0u; r < 7u; r += 1u)
    {
        round_ratio[r] = (double)round_ns[r][1] / (double)round_ns[r][0];
    }
    qsort(round_ratio, 7u, sizeof(double), wfb_cmp_double);
    const double per_round_median = round_ratio[3];
    uint8_t doubled[4];
    for (uint32_t position = 0u; position < 4u; position += 1u)
    {
        doubled[position] = (uint8_t)wfb_pair_order(position, BUSTER_WFB_DEFAULT_REPEAT);
    }
    WfbArmSummary new_design[2];
    const uint32_t new_count = wfb_self_test_sequence(samples, 7u, doubled, 4u, false, self_ns, other_ns, round0_ns, 1u);
    wfb_pair_summarize(samples, new_count, 2u, new_design);
    const double new_self = wfb_state_ratio(&new_design[1].self, &new_design[0].self);
    const double new_other = wfb_state_ratio(&new_design[1].other, &new_design[0].other);
    const bool new_counts = new_design[0].self.count == 7u && new_design[0].other.count == 7u && new_design[1].self.count == 7u && new_design[1].other.count == 7u;
    const bool old_ok = old_counts && fabs(old_self - want_self) < 1e-12 && fabs(old_other - want_other) < 1e-12;
    const bool new_ok = new_counts && fabs(new_self - want_self) < 1e-12 && fabs(new_other - want_other) < 1e-12;
    if (!old_ok)
    {
        fprintf(stderr, "FAIL self-test 8 (two-group pattern): after itself %.4f (want %.4f), after other %.4f (want %.4f), counts %u %u %u %u (want 3 each)\n", old_self, want_self,
                old_other, want_other, old_design[0].self.count, old_design[0].other.count, old_design[1].self.count, old_design[1].other.count);
        result = 1;
    }
    else if (!new_ok)
    {
        fprintf(stderr, "FAIL self-test 9 (each arm twice in a row): after itself %.4f, after other %.4f, counts %u %u %u %u (want 7 each)\n", new_self, new_other,
                new_design[0].self.count, new_design[0].other.count, new_design[1].self.count, new_design[1].other.count);
        result = 1;
    }
    else
    {
        printf("wf_bench --self-test: --pair by state 2/2 PASS (two-group pattern: after itself %.4f, after other %.4f, in the one-run rotation and with each arm twice in a row; "
               "the old per-round median read %.4f)\n", old_self, old_other, per_round_median);
        result = 0;
    }
    return result;
}

#define BUSTER_WFB_MAX_PLACEMENTS 16u
#define BUSTER_WFB_HOT_SYM_COUNT 5u
#define BUSTER_WFB_MAX_ELF_BYTES (UINT64_C(256) << 20)

static const char* const wfb_hot_syms[BUSTER_WFB_HOT_SYM_COUNT] = {
    "wf_eval_expr",
    "wf_lower_function_body_fast",
    "wf_lex_tile_core",
    "wf_pp_expand_raw_to_tile",
    "wf_encode_flush",
};

// Reads the virtual addresses of wfb_hot_syms[] from an in-memory ELF64 little-endian image.
static bool wfb_parse_elf_hot_addrs(const uint8_t* buf, size_t len, uint64_t addrs[BUSTER_WFB_HOT_SYM_COUNT], char* err, size_t err_cap)
{
    bool ok = false;
    memset(addrs, 0, sizeof(uint64_t) * BUSTER_WFB_HOT_SYM_COUNT);
    if (len < sizeof(Elf64_Ehdr))
    {
        snprintf(err, err_cap, "file too short for ELF64 header (%zu bytes)", len);
    }
    else
    {
        Elf64_Ehdr eh;
        memcpy(&eh, buf, sizeof(eh));
        const bool magic_ok = eh.e_ident[EI_MAG0] == ELFMAG0 && eh.e_ident[EI_MAG1] == ELFMAG1 &&
                              eh.e_ident[EI_MAG2] == ELFMAG2 && eh.e_ident[EI_MAG3] == ELFMAG3;
        if (!magic_ok || eh.e_ident[EI_CLASS] != ELFCLASS64 || eh.e_ident[EI_DATA] != ELFDATA2LSB)
        {
            snprintf(err, err_cap, "not a little-endian ELF64 binary");
        }
        else if (eh.e_type == ET_REL)
        {
            snprintf(err, err_cap, "relocatable object (ET_REL) has section-relative st_value, not linked addresses; pass linked executables or PIEs");
        }
        else if (eh.e_type != ET_EXEC && eh.e_type != ET_DYN)
        {
            snprintf(err, err_cap, "expected linked ELF64 executable or PIE (ET_EXEC/ET_DYN), got e_type=%u", (unsigned)eh.e_type);
        }
        else if (eh.e_shoff == 0u || eh.e_shnum == 0u || eh.e_shentsize != sizeof(Elf64_Shdr) ||
                 eh.e_shoff > (uint64_t)len || (uint64_t)eh.e_shnum > ((uint64_t)len - eh.e_shoff) / sizeof(Elf64_Shdr))
        {
            snprintf(err, err_cap, "invalid or truncated ELF64 section header table");
        }
        else
        {
            bool found_symtab = false;
            bool bad_symtab = false;
            uint32_t found_mask = 0u;
            for (uint32_t si = 0u; !found_symtab && si < (uint32_t)eh.e_shnum; si += 1u)
            {
                Elf64_Shdr sh;
                memcpy(&sh, buf + eh.e_shoff + (uint64_t)si * sizeof(Elf64_Shdr), sizeof(sh));
                if (sh.sh_type != SHT_SYMTAB)
                {
                    continue;
                }
                found_symtab = true;
                if (sh.sh_entsize != sizeof(Elf64_Sym) || sh.sh_offset > (uint64_t)len ||
                    sh.sh_size > (uint64_t)len - sh.sh_offset || sh.sh_link >= (uint32_t)eh.e_shnum)
                {
                    snprintf(err, err_cap, "invalid .symtab section bounds");
                    bad_symtab = true;
                }
                else
                {
                    Elf64_Shdr str_sh;
                    memcpy(&str_sh, buf + eh.e_shoff + (uint64_t)sh.sh_link * sizeof(Elf64_Shdr), sizeof(str_sh));
                    if (str_sh.sh_type != SHT_STRTAB || str_sh.sh_size == 0u ||
                        str_sh.sh_offset > (uint64_t)len || str_sh.sh_size > (uint64_t)len - str_sh.sh_offset)
                    {
                        snprintf(err, err_cap, "invalid linked .strtab section bounds");
                        bad_symtab = true;
                    }
                    else
                    {
                        const uint8_t* const strtab = buf + str_sh.sh_offset;
                        const size_t str_len = (size_t)str_sh.sh_size;
                        const uint64_t sym_count = sh.sh_size / sizeof(Elf64_Sym);
                        for (uint64_t idx = 0u; idx < sym_count; idx += 1u)
                        {
                            Elf64_Sym sym;
                            memcpy(&sym, buf + sh.sh_offset + idx * sizeof(Elf64_Sym), sizeof(sym));
                            if (sym.st_shndx == SHN_UNDEF || ELF64_ST_TYPE(sym.st_info) != STT_FUNC ||
                                sym.st_name == 0u || (size_t)sym.st_name >= str_len)
                            {
                                continue;
                            }
                            const uint8_t* const name_ptr = strtab + sym.st_name;
                            const size_t avail = str_len - (size_t)sym.st_name;
                            if (memchr(name_ptr, '\0', avail) == NULL)
                            {
                                continue;
                            }
                            const char* const name = (const char*)name_ptr;
                            for (uint32_t k = 0u; k < BUSTER_WFB_HOT_SYM_COUNT; k += 1u)
                            {
                                if (strcmp(name, wfb_hot_syms[k]) == 0)
                                {
                                    addrs[k] = sym.st_value;
                                    found_mask |= (1u << k);
                                    break;
                                }
                            }
                        }
                    }
                }
            }
            if (!found_symtab)
            {
                snprintf(err, err_cap, "missing .symtab (stripped binary?)");
            }
            else if (!bad_symtab)
            {
                const uint32_t all_mask = (1u << BUSTER_WFB_HOT_SYM_COUNT) - 1u;
                if (found_mask == all_mask)
                {
                    ok = true;
                }
                else
                {
                    for (uint32_t k = 0u; k < BUSTER_WFB_HOT_SYM_COUNT; k += 1u)
                    {
                        if ((found_mask & (1u << k)) == 0u)
                        {
                            snprintf(err, err_cap, "missing required hot symbol '%s'", wfb_hot_syms[k]);
                            break;
                        }
                    }
                }
            }
        }
    }
    return ok;
}

static bool wfb_read_elf_hot_addrs(const char* path, uint64_t addrs[BUSTER_WFB_HOT_SYM_COUNT], char* err, size_t err_cap)
{
    bool ok = false;
    const int fd = open(path, O_RDONLY);
    if (fd < 0)
    {
        snprintf(err, err_cap, "cannot open '%s': %s", path, strerror(errno));
    }
    else
    {
        struct stat st;
        if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size <= 0 || (uint64_t)st.st_size > BUSTER_WFB_MAX_ELF_BYTES)
        {
            snprintf(err, err_cap, "cannot stat regular binary '%s'", path);
        }
        else
        {
            const size_t size = (size_t)st.st_size;
            uint8_t* const buf = (uint8_t*)malloc(size);
            if (buf == NULL)
            {
                snprintf(err, err_cap, "out of memory reading '%s'", path);
            }
            else
            {
                size_t got = 0u;
                bool read_err = false;
                while (got < size)
                {
                    const ssize_t r = read(fd, buf + got, size - got);
                    if (r < 0)
                    {
                        if (errno == EINTR)
                        {
                            continue;
                        }
                        read_err = true;
                        break;
                    }
                    if (r == 0)
                    {
                        read_err = true;
                        break;
                    }
                    got += (size_t)r;
                }
                if (read_err)
                {
                    snprintf(err, err_cap, "short read on '%s'", path);
                }
                else
                {
                    ok = wfb_parse_elf_hot_addrs(buf, size, addrs, err, err_cap);
                }
                free(buf);
            }
        }
        close(fd);
    }
    return ok;
}

// Verifies pairwise distinct (addr & 0xfff) for every hot symbol across `count` placement binaries.
static bool wfb_verify_placements(const uint64_t addrs[][BUSTER_WFB_HOT_SYM_COUNT], const char* const* paths, uint32_t count, FILE* out, FILE* err_out)
{
    bool ok = true;
    for (uint32_t i = 0u; i < count; i += 1u)
    {
        if (out != NULL)
        {
            fprintf(out, "placement[%u] %s:\n", i, paths[i]);
            for (uint32_t k = 0u; k < BUSTER_WFB_HOT_SYM_COUNT; k += 1u)
            {
                const uint64_t a = addrs[i][k];
                fprintf(out, "  %-28s 0x%016llx (page_off=0x%03llx line_off=0x%02llx)\n",
                        wfb_hot_syms[k], (unsigned long long)a, (unsigned long long)(a & 0xfffu), (unsigned long long)(a & 0x3fu));
            }
        }
    }
    uint32_t min_line_distinct = count;
    for (uint32_t k = 0u; k < BUSTER_WFB_HOT_SYM_COUNT; k += 1u)
    {
        uint32_t line_distinct = 0u;
        for (uint32_t i = 0u; i < count; i += 1u)
        {
            const uint64_t ai = addrs[i][k];
            bool line_seen = false;
            for (uint32_t j = 0u; j < i; j += 1u)
            {
                if ((addrs[j][k] & 0x3fu) == (ai & 0x3fu))
                {
                    line_seen = true;
                }
            }
            if (!line_seen)
            {
                line_distinct += 1u;
            }
            for (uint32_t j = i + 1u; j < count; j += 1u)
            {
                const uint64_t aj = addrs[j][k];
                if ((ai & 0xfffu) == (aj & 0xfffu))
                {
                    if (err_out != NULL)
                    {
                        fprintf(err_out,
                                "wf_bench: placement COLLISION for %s: [%u] %s (0x%llx) and [%u] %s (0x%llx) share addr & 0xfff == 0x%03llx\n",
                                wfb_hot_syms[k], i, paths[i], (unsigned long long)ai, j, paths[j], (unsigned long long)aj,
                                (unsigned long long)(ai & 0xfffu));
                    }
                    ok = false;
                }
            }
        }
        if (line_distinct < min_line_distinct)
        {
            min_line_distinct = line_distinct;
        }
    }
    if (ok && out != NULL)
    {
        fprintf(out, "check-placements: PASS (%u binaries, %u/%u hot symbols have %u distinct addr & 0xfff; min distinct addr & 0x3f = %u)\n",
                count, BUSTER_WFB_HOT_SYM_COUNT, BUSTER_WFB_HOT_SYM_COUNT, count, min_line_distinct);
    }
    return ok;
}

static int wfb_check_placements_cmd(const char* const* paths, uint32_t count)
{
    int result = 1;
    if (count < 2u || count > BUSTER_WFB_MAX_PLACEMENTS)
    {
        fprintf(stderr, "wf_bench: --check-placements takes 2 to %u binaries, got %u\n", BUSTER_WFB_MAX_PLACEMENTS, count);
        result = 2;
    }
    else
    {
        uint64_t addrs[BUSTER_WFB_MAX_PLACEMENTS][BUSTER_WFB_HOT_SYM_COUNT];
        bool read_ok = true;
        for (uint32_t i = 0u; i < count; i += 1u)
        {
            char err[256];
            if (!wfb_read_elf_hot_addrs(paths[i], addrs[i], err, sizeof(err)))
            {
                fprintf(stderr, "wf_bench: --check-placements: %s: %s\n", paths[i], err);
                read_ok = false;
                break;
            }
        }
        if (read_ok && wfb_verify_placements(addrs, paths, count, stdout, stderr))
        {
            result = 0;
        }
    }
    return result;
}

// Builds a minimal valid ELF64 image in `buf` with up to BUSTER_WFB_HOT_SYM_COUNT symbols for --self-test.
static size_t wfb_make_test_elf(uint8_t* buf, size_t cap, uint16_t e_type, const uint64_t addrs[BUSTER_WFB_HOT_SYM_COUNT], uint32_t sym_count)
{
    size_t total = 0u;
    const size_t str_off = sizeof(Elf64_Ehdr);
    size_t str_len = 1u;
    uint32_t name_offs[BUSTER_WFB_HOT_SYM_COUNT];
    for (uint32_t k = 0u; k < sym_count; k += 1u)
    {
        name_offs[k] = (uint32_t)str_len;
        str_len += strlen(wfb_hot_syms[k]) + 1u;
    }
    const size_t sym_off = (str_off + str_len + 7u) & ~((size_t)7u);
    const size_t sym_size = (size_t)(sym_count + 1u) * sizeof(Elf64_Sym);
    const size_t sh_off = (sym_off + sym_size + 7u) & ~((size_t)7u);
    const size_t need = sh_off + 3u * sizeof(Elf64_Shdr);
    if (need <= cap)
    {
        memset(buf, 0, need);
        Elf64_Ehdr eh;
        memset(&eh, 0, sizeof(eh));
        eh.e_ident[EI_MAG0] = ELFMAG0;
        eh.e_ident[EI_MAG1] = ELFMAG1;
        eh.e_ident[EI_MAG2] = ELFMAG2;
        eh.e_ident[EI_MAG3] = ELFMAG3;
        eh.e_ident[EI_CLASS] = ELFCLASS64;
        eh.e_ident[EI_DATA] = ELFDATA2LSB;
        eh.e_ident[EI_VERSION] = EV_CURRENT;
        eh.e_type = e_type;
        eh.e_machine = EM_X86_64;
        eh.e_version = EV_CURRENT;
        eh.e_ehsize = sizeof(Elf64_Ehdr);
        eh.e_shoff = sh_off;
        eh.e_shentsize = sizeof(Elf64_Shdr);
        eh.e_shnum = 3u;
        memcpy(buf, &eh, sizeof(eh));
        for (uint32_t k = 0u; k < sym_count; k += 1u)
        {
            memcpy(buf + str_off + name_offs[k], wfb_hot_syms[k], strlen(wfb_hot_syms[k]) + 1u);
            Elf64_Sym sym;
            memset(&sym, 0, sizeof(sym));
            sym.st_name = name_offs[k];
            sym.st_info = ELF64_ST_INFO(STB_LOCAL, STT_FUNC);
            sym.st_shndx = 1u;
            sym.st_value = addrs[k];
            memcpy(buf + sym_off + (size_t)(k + 1u) * sizeof(Elf64_Sym), &sym, sizeof(sym));
        }
        Elf64_Shdr sh[3];
        memset(sh, 0, sizeof(sh));
        sh[1].sh_type = SHT_STRTAB;
        sh[1].sh_offset = str_off;
        sh[1].sh_size = str_len;
        sh[2].sh_type = SHT_SYMTAB;
        sh[2].sh_offset = sym_off;
        sh[2].sh_size = sym_size;
        sh[2].sh_link = 1u;
        sh[2].sh_entsize = sizeof(Elf64_Sym);
        memcpy(buf + sh_off, sh, sizeof(sh));
        total = need;
    }
    return total;
}

static int wfb_self_test_placements(void)
{
    int result = 1;
    uint8_t elf0[2048];
    uint8_t elf1[2048];
    uint8_t elf2_pie[2048];
    uint8_t elf_rel[2048];
    uint8_t elf_dup[2048];
    uint8_t elf_short[2048];
    const uint64_t a0[BUSTER_WFB_HOT_SYM_COUNT] = {
        0x4ca280u,
        0x4c97c0u,
        0x4ce6c0u,
        0x4cd480u,
        0x4cc000u,
    };
    const uint64_t a1[BUSTER_WFB_HOT_SYM_COUNT] = {
        0x486290u,
        0x4857d0u,
        0x48a890u,
        0x489650u,
        0x488010u,
    };
    const uint64_t a2[BUSTER_WFB_HOT_SYM_COUNT] = {
        0x086690u,
        0x085bd0u,
        0x08bc90u,
        0x08aa50u,
        0x088410u,
    };
    // Exact p0 vs p2096 blind spot: +0x1000 page shift preserves all low 12 bits!
    const uint64_t a_dup[BUSTER_WFB_HOT_SYM_COUNT] = {
        0x4cb280u,
        0x4ca7c0u,
        0x4cf6c0u,
        0x4ce480u,
        0x4cd000u,
    };
    const size_t n0 = wfb_make_test_elf(elf0, sizeof(elf0), ET_EXEC, a0, BUSTER_WFB_HOT_SYM_COUNT);
    const size_t n1 = wfb_make_test_elf(elf1, sizeof(elf1), ET_EXEC, a1, BUSTER_WFB_HOT_SYM_COUNT);
    const size_t n2 = wfb_make_test_elf(elf2_pie, sizeof(elf2_pie), ET_DYN, a2, BUSTER_WFB_HOT_SYM_COUNT);
    const size_t nr = wfb_make_test_elf(elf_rel, sizeof(elf_rel), ET_REL, a1, BUSTER_WFB_HOT_SYM_COUNT);
    const size_t nd = wfb_make_test_elf(elf_dup, sizeof(elf_dup), ET_EXEC, a_dup, BUSTER_WFB_HOT_SYM_COUNT);
    const size_t ns = wfb_make_test_elf(elf_short, sizeof(elf_short), ET_EXEC, a0, BUSTER_WFB_HOT_SYM_COUNT - 1u);
    uint64_t parsed[3][BUSTER_WFB_HOT_SYM_COUNT];
    uint64_t parsed_dup[2][BUSTER_WFB_HOT_SYM_COUNT];
    uint64_t tmp[BUSTER_WFB_HOT_SYM_COUNT];
    char err[256];
    const char* const labels3[3] = {
        "p0",
        "h16",
        "h1040_pie",
    };
    const char* const labels2[2] = {
        "p0",
        "p2096",
    };
    const bool ok_parse = n0 > 0u && n1 > 0u && n2 > 0u && nr > 0u && nd > 0u && ns > 0u &&
                          wfb_parse_elf_hot_addrs(elf0, n0, parsed[0], err, sizeof(err)) &&
                          wfb_parse_elf_hot_addrs(elf1, n1, parsed[1], err, sizeof(err)) &&
                          wfb_parse_elf_hot_addrs(elf2_pie, n2, parsed[2], err, sizeof(err)) &&
                          wfb_parse_elf_hot_addrs(elf0, n0, parsed_dup[0], err, sizeof(err)) &&
                          wfb_parse_elf_hot_addrs(elf_dup, nd, parsed_dup[1], err, sizeof(err));
    const bool ok_distinct = ok_parse && wfb_verify_placements(parsed, labels3, 3u, NULL, NULL);
    const bool ok_reject_rel = nr > 0u && !wfb_parse_elf_hot_addrs(elf_rel, nr, tmp, err, sizeof(err));
    const bool ok_reject_page_shift = ok_parse && !wfb_verify_placements(parsed_dup, labels2, 2u, NULL, NULL);
    const bool ok_reject_missing = !wfb_parse_elf_hot_addrs(elf_short, ns, tmp, err, sizeof(err));
    const bool ok_reject_trunc = !wfb_parse_elf_hot_addrs(elf0, 32u, tmp, err, sizeof(err));
    if (!ok_parse || !ok_distinct || !ok_reject_rel || !ok_reject_page_shift || !ok_reject_missing || !ok_reject_trunc)
    {
        fprintf(stderr, "FAIL self-test placements (parse=%d distinct=%d reject_rel=%d reject_page_shift=%d reject_missing=%d reject_trunc=%d)\n",
                (int)ok_parse, (int)ok_distinct, (int)ok_reject_rel, (int)ok_reject_page_shift, (int)ok_reject_missing, (int)ok_reject_trunc);
    }
    else
    {
        printf("wf_bench --self-test: --check-placements 6/6 PASS (ET_EXEC + ET_DYN distinct low-12 + sub-line, ET_REL, +0x1000 collision, missing symbol, truncated ELF REJECTED)\n");
        result = 0;
    }
    return result;
}

int main(int argc, char** argv)
{
    int result;
    bool done = false;
    int cpu = 2;
    int reps = 11;
    int perf_reps = 0;
    int repeat = BUSTER_WFB_DEFAULT_REPEAT;
    uint64_t src_bytes = 0u;
    double sib_max = 2.0;
    bool pair = false;
    bool check_placements = false;
    int check_idx = -1;
    const char* label = "run";
    const char* cwd = NULL;
    const char* list_path = NULL;
    const char* run_list_once = NULL;
    const char* perf_raw_path = NULL;
    const char* raw_path = NULL;
    int cmd_idx = -1;

    for (int i = 1; i < argc; i += 1)
    {
        if (strcmp(argv[i], "--self-test") == 0)
        {
            result = wfb_self_test_perf();
            if (result == 0)
            {
                result = wfb_self_test_pair();
            }
            if (result == 0)
            {
                result = wfb_self_test_placements();
            }
            done = true;
            break;
        }
        else if (strcmp(argv[i], "--check-placements") == 0)
        {
            check_placements = true;
            check_idx = i + 1;
            if (check_idx < argc && strcmp(argv[check_idx], "--") == 0)
            {
                check_idx += 1;
            }
            break;
        }
        else if (strcmp(argv[i], "--cpu") == 0 && i + 1 < argc)
        {
            cpu = atoi(argv[++i]);
        }
        else if (strcmp(argv[i], "--reps") == 0 && i + 1 < argc)
        {
            reps = atoi(argv[++i]);
        }
        else if (strcmp(argv[i], "--repeat") == 0 && i + 1 < argc)
        {
            const char* text = argv[++i];
            char* end = NULL;
            const long value = strtol(text, &end, 10);
            if (end == text || *end != '\0' || value < 1 || value > BUSTER_WFB_MAX_REPEAT)
            {
                fprintf(stderr, "wf_bench: --repeat takes a count from 1 to %d, not '%s'\n", BUSTER_WFB_MAX_REPEAT, text);
                result = 2;
                done = true;
                break;
            }
            repeat = (int)value;
        }
        else if (strcmp(argv[i], "--perf-reps") == 0 && i + 1 < argc)
        {
            perf_reps = atoi(argv[++i]);
        }
        else if (strcmp(argv[i], "--bytes") == 0 && i + 1 < argc)
        {
            src_bytes = strtoull(argv[++i], NULL, 10);
        }
        else if (strcmp(argv[i], "--label") == 0 && i + 1 < argc)
        {
            label = argv[++i];
        }
        else if (strcmp(argv[i], "-C") == 0 && i + 1 < argc)
        {
            cwd = argv[++i];
        }
        else if (strcmp(argv[i], "--perproc-list") == 0 && i + 1 < argc)
        {
            list_path = argv[++i];
        }
        else if (strcmp(argv[i], "--run-list-once") == 0 && i + 1 < argc)
        {
            run_list_once = argv[++i];
        }
        else if (strcmp(argv[i], "--perf-raw") == 0 && i + 1 < argc)
        {
            perf_raw_path = argv[++i];
        }
        else if (strcmp(argv[i], "--raw") == 0 && i + 1 < argc)
        {
            raw_path = argv[++i];
        }
        else if (strcmp(argv[i], "--sibling-max") == 0 && i + 1 < argc)
        {
            sib_max = atof(argv[++i]);
        }
        else if (strcmp(argv[i], "--pair") == 0)
        {
            pair = true;
        }
        else if (strcmp(argv[i], "--") == 0)
        {
            cmd_idx = i + 1;
            break;
        }
    }
    if (!done)
    {
        if (reps < 1)
        {
            reps = 1;
        }
        if (reps > BUSTER_WFB_MAX_REPS)
        {
            reps = BUSTER_WFB_MAX_REPS;
        }
        if (cwd != NULL && chdir(cwd) != 0)
        {
            perror("chdir");
            result = 1;
        }
        else
        {
            // Internal: run a command list once, unpinned and untimed (the child of list mode's perf stat).
            if (check_placements)
            {
                result = wfb_check_placements_cmd((const char* const*)(argv + check_idx), (uint32_t)(argc - check_idx));
            }
            else if (run_list_once != NULL)
            {
                WfbCmdList once;
                WfbRun r;
                result = (wfb_load_cmd_list(run_list_once, &once) && wfb_run_list_once(&once, &r)) ? 0 : 1;
            }
            else
            {
                char sib[64];
                int sibling = -1;
                if (!wfb_pin_cpu(cpu, sib, sizeof(sib), &sibling))
                {
                    result = 1;
                }
                else
                {
                    FILE* raw = stdout;
                    if (raw_path != NULL)
                    {
                        raw = fopen(raw_path, "w");
                        if (raw == NULL)
                        {
                            perror("fopen raw");
                            result = 1;
                            done = true;
                        }
                    }
                    if (!done)
                    {
                        if (pair)
                        {
                            if (cmd_idx < 0 || cmd_idx >= argc)
                            {
                                result = 2;
                            }
                            else
                            {
                                const int rc = wfb_pair_main(argv + cmd_idx, argc - cmd_idx, reps, repeat, src_bytes, raw, sibling, sib_max);
                                if (raw != stdout)
                                {
                                    fclose(raw);
                                }
                                result = rc;
                            }
                        }
                        else
                        {
                            const char* const ev_core = "task-clock,cycles:u,cycles:k,instructions:u,branch-misses:u,page-faults";
                            uint64_t walls[BUSTER_WFB_MAX_REPS];
                            long faults[BUSTER_WFB_MAX_REPS], rss[BUSTER_WFB_MAX_REPS];
                            WfbRun first_r;
                            char** cmd = NULL;
                            WfbCmdList list;
                            if (list_path != NULL)
                            {
                                if (!wfb_load_cmd_list(list_path, &list))
                                {
                                    result = 1;
                                    done = true;
                                }
                                else
                                {
                                    if (!wfb_run_list_once(&list, &first_r))
                                    {
                                        result = 1;
                                        done = true;
                                    }
                                }
                            }
                            else
                            {
                                if (cmd_idx < 0 || cmd_idx >= argc)
                                {
                                    fprintf(stderr, "usage: wf_bench [--self-test] [--check-placements BIN1 BIN2...] [--cpu N] [--reps N] [--perf-reps K] [--bytes B] [--label S] [-C dir] [--raw FILE] [--sibling-max PCT] [--perproc-list file | -- cmd... | --pair [--repeat N] -- LABEL cmd... ::: LABEL cmd...]\n");
                                    result = 2;
                                    done = true;
                                }
                                else
                                {
                                    cmd = argv + cmd_idx;
                                    if (!wfb_spawn_wait4(cmd, &first_r))
                                    {
                                        result = 1;
                                        done = true;
                                    }
                                }
                            }
                            if (!done)
                            {
                                WfbSibling sw;
                                wfb_sibling_begin(&sw, sibling);
                                for (int r = 0; r < reps; r += 1)
                                {
                                    WfbRun cur;
                                    const bool ok = (list_path != NULL) ? wfb_run_list_once(&list, &cur) : wfb_spawn_wait4(cmd, &cur);
                                    if (!ok)
                                    {
                                        result = 1;
                                        done = true;
                                        break;
                                    }
                                    walls[r] = cur.wall_ns;
                                    faults[r] = cur.faults;
                                    rss[r] = cur.maxrss_kb;
                                    if (raw_path != NULL)
                                    {
                                        fprintf(raw, "sample round=%d label=%s wall_ns=%llu faults=%ld rss_kb=%ld\n", r, label, (unsigned long long)cur.wall_ns, cur.faults, cur.maxrss_kb);
                                    }
                                }
                                if (!done)
                                {
                                    const double sib_pct = wfb_sibling_end(&sw);
                                    uint64_t sorted[BUSTER_WFB_MAX_REPS];
                                    memcpy(sorted, walls, (size_t)reps * sizeof(uint64_t));
                                    qsort(sorted, (size_t)reps, sizeof(uint64_t), wfb_cmp_u64);
                                    qsort(faults, (size_t)reps, sizeof(long), wfb_cmp_long);
                                    qsort(rss, (size_t)reps, sizeof(long), wfb_cmp_long);
                                    const double med_ms = wfb_median_u64(walls, reps) * 1e-6;
                                    const double gbs = (src_bytes > 0u && med_ms > 0.0) ? ((double)src_bytes / (med_ms * 1e6)) : 0.0;

                                    if (sibling >= 0)
                                    {
                                        printf("%-26s | cpu=%d(sib=%s, busy %.2f%%)", label, cpu, sib, sib_pct);
                                    }
                                    else
                                    {
                                        printf("%-26s | cpu=%d(no SMT sibling online)", label, cpu);
                                    }
                                    if (list_path != NULL)
                                    {
                                        printf(" | units=%4u", list.count);
                                    }
                                    printf(" | first=%7.3f ms | med=%7.3f ms (min=%7.3f max=%7.3f)", (double)first_r.wall_ns * 1e-6, med_ms,
                                           (double)sorted[0] * 1e-6, (double)sorted[reps - 1] * 1e-6);
                                    if (src_bytes > 0u)
                                    {
                                        printf(" | %5.3f GB/s", gbs);
                                    }
                                    printf(" | flt=%5ld | rss=%6ld KB", faults[reps / 2], rss[reps / 2]);

                                    if (perf_reps > 0)
                                    {
                                        // List mode counts the whole list through this binary's --run-list-once (perf follows children).
                                        char self_path[4096];
                                        const ssize_t sl = readlink("/proc/self/exe", self_path, sizeof(self_path) - 1u);
                                        if (sl > 0)
                                        {
                                            self_path[sl] = '\0';
                                        }
                                        char* list_cmd[] = { self_path, (char*)"--run-list-once", (char*)list_path, NULL };
                                        char** pcmd = (list_path != NULL) ? list_cmd : cmd;
                                        WfbPerfPass pcore;
                                        char* praw = NULL;
                                        if (list_path != NULL && sl <= 0)
                                        {
                                            result = 1;
                                            done = true;
                                        }
                                        else
                                        {
                                            if (!wfb_run_perf_stat(pcmd, ev_core, perf_reps, &pcore, perf_raw_path != NULL ? &praw : NULL))
                                            {
                                                result = 1;
                                                done = true;
                                            }
                                            else
                                            {
                                                if (perf_raw_path != NULL && praw != NULL)
                                                {
                                                    FILE* rf = fopen(perf_raw_path, "w");
                                                    if (rf != NULL)
                                                    {
                                                        fputs(praw, rf);
                                                        fclose(rf);
                                                    }
                                                    free(praw);
                                                }
                                                const double cu = wfb_perf_find(&pcore, "cycles:u");
                                                const double ck = wfb_perf_find(&pcore, "cycles:k");
                                                const double ins = wfb_perf_find(&pcore, "instructions:u");
                                                const double bm = wfb_perf_find(&pcore, "branch-misses:u");
                                                printf(" | cyc_u=%6.2fM cyc_k=%5.2fM ins=%6.2fM IPC=%.2f BM=%6.1fK run=%.2f%%",
                                                    cu * 1e-6, ck * 1e-6, ins * 1e-6, cu > 0.0 ? ins / cu : 0.0, bm * 1e-3, pcore.min_pcnt);
                                            }
                                        }
                                    }
                                    if (!done)
                                    {
                                        printf("\n");
                                        if (raw != stdout)
                                        {
                                            fclose(raw);
                                        }
                                        result = wfb_sibling_ok(sib_pct, sib_max, sibling) ? 0 : 3;
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
    }
    return result;
}
