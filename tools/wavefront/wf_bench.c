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
//   - --pair: interleaves several commands round by round (rotating the start slot) for paired comparisons.
#define _GNU_SOURCE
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
                while (n > 0u && (sib_info[n - 1u] == '\n' || sib_info[n - 1u] == '\r')) sib_info[--n] = '\0';
                // "2,10" or "2-3": the sibling is the listed CPU that is not `cpu`.
                const char* q = sib_info;
                while (*q != '\0')
                {
                    char* end = NULL;
                    const long v = strtol(q, &end, 10);
                    if (end == q) break;
                    if (v != cpu) *sibling = (int)v;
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
                    for (int i = 0; i < 8; i += 1) *total += v[i];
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
    if (cpu >= 0) (void)wfb_cpu_jiffies(cpu, &s->busy0, &s->total0);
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
        while (*p == ' ' || *p == '\t' || *p == ':') p += 1;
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
                if (*p == '\\' && p[1] != '\0') p += 1;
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
        while (*p == ' ' || *p == '\t' || *p == ':') p += 1;
        bool quoted = false;
        if (*p == '"') { quoted = true; p += 1; }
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
        if (comma != NULL) *comma = '\0';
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
                    if (strcmp(res.ev[i].name, ev_name) != 0) continue;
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
                    if (pcnt < res.min_pcnt) res.min_pcnt = pcnt;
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
        if (reps > 1) { pargv[n++] = (char*)"-r"; pargv[n++] = rbuf; }
        pargv[n++] = (char*)"-e";
        pargv[n++] = (char*)events;
        pargv[n++] = (char*)"--";
        for (int i = 0; cmd[i] != NULL && n < 254; i += 1) pargv[n++] = cmd[i];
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
                    if (r < 0) { if (errno == EINTR) continue; break; }
                    if (r == 0) break;
                    len += (size_t)r;
                }
                if (!done)
                {
                    buf[len] = '\0';
                    close(pipefd[0]);

                    int status = 0;
                    while (waitpid(pid, &status, 0) < 0) { if (errno != EINTR) break; }
                    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0)
                    {
                        fprintf(stderr, "wf_bench: perf stat failed:\n%s\n", buf);
                        free(buf);
                        result = false;
                    }
                    else
                    {
                        *out = wfb_parse_perf_json(buf, events, 99.5);
                        if (raw_out != NULL) *raw_out = buf;
                        else free(buf);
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
            while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = '\0';
            if (n == 0) continue;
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
                while (*p == ' ' || *p == '\t') p += 1;
                if (*p == '\0') break;
                if (*p == '\'' || *p == '"')
                {
                    char q = *p++;
                    argv[na++] = p;
                    while (*p != '\0' && *p != q) p += 1;
                    if (*p != '\0') *p++ = '\0';
                }
                else
                {
                    argv[na++] = p;
                    while (*p != '\0' && *p != ' ' && *p != '\t') p += 1;
                    if (*p != '\0') *p++ = '\0';
                }
            }
            if (na == 0) { free(copy); free(argv); continue; }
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
        if (r.maxrss_kb > max_rss) max_rss = r.maxrss_kb;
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

static int wfb_self_test(void)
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
                        printf("wf_bench --self-test: 7/7 PASS (single=100.00%%, repeat=99.85%%, mux, missing, ns-as-share, NaN, zero runtime REJECTED)\n");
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

#define WFB_MAX_VARIANTS 8
#define WFB_MAX_REPS 1024

// --pair: variants separated by ":::" after "--", each "LABEL cmd args...". Each round starts one
// slot later (A B C, B C A, C A B, ...), so every variant runs in every slot and none follows itself
// more than another; every sample is printed in run order, then medians and per-round ratios of
// each variant against the first.
static int wfb_pair_main(char** groups, int ngroups_args, int reps, uint64_t src_bytes, FILE* raw, int sibling, double sib_max)
{
    int result;
    bool done = false;
    char** var_argv[WFB_MAX_VARIANTS];
    const char* var_label[WFB_MAX_VARIANTS];
    int nv = 0;
    int i = 0;
    while (i < ngroups_args && nv < WFB_MAX_VARIANTS)
    {
        var_label[nv] = groups[i];
        var_argv[nv] = groups + i + 1;
        int j = i + 1;
        while (j < ngroups_args && strcmp(groups[j], ":::") != 0) j += 1;
        groups[j < ngroups_args ? j : ngroups_args] = NULL;
        nv += 1;
        i = j + 1;
    }
    if (nv < 1 || reps < 1)
    {
        result = 2;
    }
    else
    {
        static uint64_t walls[WFB_MAX_VARIANTS][WFB_MAX_REPS];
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
        }
        if (!done)
        {
            WfbSibling sw;
            wfb_sibling_begin(&sw, sibling);
            for (int r = 0; !done && r < reps; r += 1)
            {
                for (int k = 0; k < nv; k += 1)
                {
                    const int v = (r + k) % nv;
                    WfbRun cur;
                    if (!wfb_spawn_wait4(var_argv[v], &cur))
                    {
                        result = 1;
                        done = true;
                        break;
                    }
                    walls[v][r] = cur.wall_ns;
                    fprintf(raw, "sample round=%d slot=%d label=%s wall_ns=%llu faults=%ld rss_kb=%ld\n", r, k, var_label[v],
                            (unsigned long long)cur.wall_ns, cur.faults, cur.maxrss_kb);
                }
            }
            if (!done)
            {
                const double sib_pct = wfb_sibling_end(&sw);
                if (sibling >= 0) printf("pair | rounds=%d | sibling cpu%d busy %.2f%%\n", reps, sibling, sib_pct);
                else printf("pair | rounds=%d | no SMT sibling online\n", reps);
                for (int v = 0; v < nv; v += 1)
                {
                    const double med = wfb_median_u64(walls[v], reps) * 1e-6;
                    printf("  %-24s med=%8.3f ms", var_label[v], med);
                    if (src_bytes > 0u) printf(" (%5.3f GB/s)", (double)src_bytes / (med * 1e6));
                    if (v > 0)
                    {
                        double ratio[WFB_MAX_REPS];
                        for (int r = 0; r < reps; r += 1) ratio[r] = (double)walls[v][r] / (double)walls[0][r];
                        qsort(ratio, (size_t)reps, sizeof(double), wfb_cmp_double);
                        printf(" | per-round ratio to %s: median %.4f (quartiles %.4f %.4f)", var_label[0], ratio[reps / 2], ratio[reps / 4], ratio[(3 * reps) / 4]);
                    }
                    printf("\n");
                }
                result = wfb_sibling_ok(sib_pct, sib_max, sibling) ? 0 : 3;
            }
        }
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
    uint64_t src_bytes = 0u;
    double sib_max = 2.0;
    bool pair = false;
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
            result = wfb_self_test();
            done = true;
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
        if (reps < 1) reps = 1;
        if (reps > WFB_MAX_REPS) reps = WFB_MAX_REPS;
        if (cwd != NULL && chdir(cwd) != 0)
        {
            perror("chdir");
            result = 1;
        }
        else
        {
            // Internal: run a command list once, unpinned and untimed (the child of list mode's perf stat).
            if (run_list_once != NULL)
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
                                const int rc = wfb_pair_main(argv + cmd_idx, argc - cmd_idx, reps, src_bytes, raw, sibling, sib_max);
                                if (raw != stdout) fclose(raw);
                                result = rc;
                            }
                        }
                        else
                        {
                            const char* const ev_core = "task-clock,cycles:u,cycles:k,instructions:u,branch-misses:u,page-faults";
                            uint64_t walls[WFB_MAX_REPS];
                            long faults[WFB_MAX_REPS], rss[WFB_MAX_REPS];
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
                                    fprintf(stderr, "usage: wf_bench [--self-test] [--cpu N] [--reps N] [--perf-reps K] [--bytes B] [--label S] [-C dir] [--raw FILE] [--sibling-max PCT] [--perproc-list file | -- cmd... | --pair -- LABEL cmd... ::: LABEL cmd...]\n");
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
                                    if (raw_path != NULL) fprintf(raw, "sample round=%d label=%s wall_ns=%llu faults=%ld rss_kb=%ld\n", r, label, (unsigned long long)cur.wall_ns, cur.faults, cur.maxrss_kb);
                                }
                                if (!done)
                                {
                                    const double sib_pct = wfb_sibling_end(&sw);
                                    uint64_t sorted[WFB_MAX_REPS];
                                    memcpy(sorted, walls, (size_t)reps * sizeof(uint64_t));
                                    qsort(sorted, (size_t)reps, sizeof(uint64_t), wfb_cmp_u64);
                                    qsort(faults, (size_t)reps, sizeof(long), wfb_cmp_long);
                                    qsort(rss, (size_t)reps, sizeof(long), wfb_cmp_long);
                                    const double med_ms = wfb_median_u64(walls, reps) * 1e-6;
                                    const double gbs = (src_bytes > 0u && med_ms > 0.0) ? ((double)src_bytes / (med_ms * 1e6)) : 0.0;

                                    if (sibling >= 0) printf("%-26s | cpu=%d(sib=%s, busy %.2f%%)", label, cpu, sib, sib_pct);
                                    else printf("%-26s | cpu=%d(no SMT sibling online)", label, cpu);
                                    if (list_path != NULL) printf(" | units=%4u", list.count);
                                    printf(" | first=%7.3f ms | med=%7.3f ms (min=%7.3f max=%7.3f)", (double)first_r.wall_ns * 1e-6, med_ms,
                                           (double)sorted[0] * 1e-6, (double)sorted[reps - 1] * 1e-6);
                                    if (src_bytes > 0u) printf(" | %5.3f GB/s", gbs);
                                    printf(" | flt=%5ld | rss=%6ld KB", faults[reps / 2], rss[reps / 2]);

                                    if (perf_reps > 0)
                                    {
                                        // List mode counts the whole list through this binary's --run-list-once (perf follows children).
                                        char self_path[4096];
                                        const ssize_t sl = readlink("/proc/self/exe", self_path, sizeof(self_path) - 1u);
                                        if (sl > 0) self_path[sl] = '\0';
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
                                                    if (rf != NULL) { fputs(praw, rf); fclose(rf); }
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
                                        if (raw != stdout) fclose(raw);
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
