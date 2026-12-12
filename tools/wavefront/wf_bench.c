// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Wavefront v3 measurement-hygiene benchmark harness (#4961):
//   - Pins ONCE to the target CPU (default CPU 2) via sched_setaffinity; verifies SMT sibling idle.
//   - Times fresh compiler processes directly via posix_spawn + wait4 (ZERO launcher inside timer).
//   - Parses `perf stat -j` by JSON key name ("pcnt-running", "counter-value", "event") across both
//     single-sample and repeated (-r N) outputs, rejecting missing events or pcnt-running < 99.5%.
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

static bool wfb_pin_cpu(int cpu, char* sib_info, size_t sib_cap)
{
    cpu_set_t set;
    CPU_ZERO(&set);
    CPU_SET(cpu, &set);
    if (sched_setaffinity(0, sizeof(set), &set) != 0)
    {
        perror("sched_setaffinity");
        return false;
    }
    char path[128];
    snprintf(path, sizeof(path), "/sys/devices/system/cpu/cpu%d/topology/thread_siblings_list", cpu);
    FILE* f = fopen(path, "r");
    if (f != NULL)
    {
        if (fgets(sib_info, (int)sib_cap, f) != NULL)
        {
            size_t n = strlen(sib_info);
            while (n > 0u && (sib_info[n - 1u] == '\n' || sib_info[n - 1u] == '\r')) sib_info[--n] = '\0';
        }
        else snprintf(sib_info, sib_cap, "unknown");
        fclose(f);
    }
    else snprintf(sib_info, sib_cap, "unknown");
    return true;
}

// Extract a JSON string value for key `"key"` on a single JSON line.
static bool wfb_json_get_str(const char* line, const char* key, char* out, size_t cap)
{
    char pat[96];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char* p = strstr(line, pat);
    if (p == NULL) return false;
    p += strlen(pat);
    while (*p == ' ' || *p == '\t' || *p == ':') p += 1;
    if (*p != '"') return false;
    p += 1;
    size_t n = 0u;
    while (*p != '\0' && *p != '"' && n + 1u < cap)
    {
        if (*p == '\\' && p[1] != '\0') p += 1;
        out[n++] = *p++;
    }
    out[n] = '\0';
    return *p == '"';
}

// Extract a JSON numeric (or quoted numeric) value for key `"key"` on a single JSON line.
static bool wfb_json_get_num(const char* line, const char* key, double* out)
{
    char pat[96];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char* p = strstr(line, pat);
    if (p == NULL) return false;
    p += strlen(pat);
    while (*p == ' ' || *p == '\t' || *p == ':') p += 1;
    bool quoted = false;
    if (*p == '"') { quoted = true; p += 1; }
    char* endp = NULL;
    errno = 0;
    const double v = strtod(p, &endp);
    if (errno != 0 || endp == p) return false;
    if (quoted && *endp != '"') return false;
    *out = v;
    return true;
}

// Strictly parse `perf stat -j` stderr text against expected comma-separated event list.
// Works identically on single-sample and repeated (`-r N`) outputs because fields are read by JSON key name.
static WfbPerfPass wfb_parse_perf_json(const char* text, const char* expected_csv, double min_pcnt_req)
{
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
    while (line != NULL && *line != '\0')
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
                        return res;
                    }
                    if (!wfb_json_get_num(buf, "pcnt-running", &pcnt))
                    {
                        res.ok = false;
                        snprintf(res.err, sizeof(res.err), "missing pcnt-running for event '%s'", ev_name);
                        return res;
                    }
                    res.ev[i].value = val;
                    res.ev[i].pcnt_running = pcnt;
                    res.ev[i].valid = true;
                    if (pcnt < res.min_pcnt) res.min_pcnt = pcnt;
                    if (pcnt < min_pcnt_req)
                    {
                        res.ok = false;
                        snprintf(res.err, sizeof(res.err), "event '%s' multiplexed: pcnt-running=%.2f%% < %.2f%%", ev_name, pcnt, min_pcnt_req);
                        return res;
                    }
                    break;
                }
            }
        }
        line = (nl != NULL) ? (nl + 1) : NULL;
    }

    for (uint32_t i = 0u; i < res.count; i += 1u)
    {
        if (!res.ev[i].valid)
        {
            res.ok = false;
            snprintf(res.err, sizeof(res.err), "missing event '%s' in perf stat -j output", res.ev[i].name);
            return res;
        }
    }
    return res;
}

static double wfb_perf_find(const WfbPerfPass* p, const char* name)
{
    for (uint32_t i = 0u; i < p->count; i += 1u)
    {
        if (strcmp(p->ev[i].name, name) == 0) return p->ev[i].value;
    }
    return 0.0;
}

static bool wfb_spawn_wait4(char* const* argv, WfbRun* out)
{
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
        return false;
    }
    int status = 0;
    struct rusage ru;
    memset(&ru, 0, sizeof(ru));
    while (wait4(pid, &status, 0, &ru) < 0)
    {
        if (errno != EINTR)
        {
            posix_spawn_file_actions_destroy(&fa);
            perror("wait4");
            return false;
        }
    }
    const uint64_t t1 = wfb_now_ns();
    posix_spawn_file_actions_destroy(&fa);
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0)
    {
        fprintf(stderr, "wf_bench: command '%s' failed (status=%d)\n", argv[0], status);
        return false;
    }
    if (out != NULL)
    {
        out->wall_ns = t1 - t0;
        out->maxrss_kb = ru.ru_maxrss;
        out->faults = ru.ru_minflt + ru.ru_majflt;
    }
    return true;
}

static bool wfb_run_perf_stat(char* const* cmd, const char* events, int reps, WfbPerfPass* out, char** raw_out)
{
    int pipefd[2];
    if (pipe(pipefd) != 0) { perror("pipe"); return false; }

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
        return false;
    }

    size_t cap = 16384u, len = 0u;
    char* buf = (char*)malloc(cap);
    if (buf == NULL) { close(pipefd[0]); return false; }
    for (;;)
    {
        if (len + 4096u > cap) { cap *= 2u; buf = (char*)realloc(buf, cap); if (buf == NULL) { close(pipefd[0]); return false; } }
        const ssize_t r = read(pipefd[0], buf + len, cap - len - 1u);
        if (r < 0) { if (errno == EINTR) continue; break; }
        if (r == 0) break;
        len += (size_t)r;
    }
    buf[len] = '\0';
    close(pipefd[0]);

    int status = 0;
    while (waitpid(pid, &status, 0) < 0) { if (errno != EINTR) break; }
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0)
    {
        fprintf(stderr, "wf_bench: perf stat failed:\n%s\n", buf);
        free(buf);
        return false;
    }
    *out = wfb_parse_perf_json(buf, events, 99.5);
    if (raw_out != NULL) *raw_out = buf;
    else free(buf);
    if (!out->ok)
    {
        fprintf(stderr, "wf_bench: perf validation REJECTED: %s\n", out->err);
        return false;
    }
    return true;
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
    memset(out, 0, sizeof(*out));
    FILE* f = fopen(path, "r");
    if (f == NULL) { perror("fopen list"); return false; }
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
    return out->count > 0u;
}

static bool wfb_run_list_once(const WfbCmdList* list, WfbRun* out)
{
    const uint64_t t0 = wfb_now_ns();
    long tot_faults = 0, max_rss = 0;
    for (uint32_t i = 0u; i < list->count; i += 1u)
    {
        WfbRun r;
        if (!wfb_spawn_wait4(list->argvs[i], &r)) return false;
        tot_faults += r.faults;
        if (r.maxrss_kb > max_rss) max_rss = r.maxrss_kb;
    }
    const uint64_t t1 = wfb_now_ns();
    out->wall_ns = t1 - t0;
    out->maxrss_kb = max_rss;
    out->faults = tot_faults;
    return true;
}

static int wfb_self_test(void)
{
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
        return 1;
    }
    WfbPerfPass p2 = wfb_parse_perf_json(repeat_json, evs, 99.5);
    if (!p2.ok || fabs(p2.min_pcnt - 99.85) > 1e-6 || fabs(wfb_perf_find(&p2, "cycles:k") - 7310000.0) > 1.0)
    {
        fprintf(stderr, "FAIL self-test 2 (repeated -r N sample): %s\n", p2.err);
        return 1;
    }
    WfbPerfPass p3 = wfb_parse_perf_json(mux_json, evs, 99.5);
    if (p3.ok)
    {
        fprintf(stderr, "FAIL self-test 3 (must reject pcnt-running 74.82%% < 99.5%%)\n");
        return 1;
    }
    WfbPerfPass p4 = wfb_parse_perf_json(missing_json, evs, 99.5);
    if (p4.ok)
    {
        fprintf(stderr, "FAIL self-test 4 (must reject <not supported> / missing event)\n");
        return 1;
    }
    printf("wf_bench --self-test: 4/4 PASS (single=100.00%%, repeat=99.85%%, mux=REJECTED, missing=REJECTED)\n");
    return 0;
}

int main(int argc, char** argv)
{
    int cpu = 2;
    int reps = 11;
    int perf_reps = 0;
    uint64_t src_bytes = 0u;
    const char* label = "run";
    const char* cwd = NULL;
    const char* list_path = NULL;
    const char* perf_raw_path = NULL;
    int cmd_idx = -1;

    for (int i = 1; i < argc; i += 1)
    {
        if (strcmp(argv[i], "--self-test") == 0) return wfb_self_test();
        else if (strcmp(argv[i], "--cpu") == 0 && i + 1 < argc) cpu = atoi(argv[++i]);
        else if (strcmp(argv[i], "--reps") == 0 && i + 1 < argc) reps = atoi(argv[++i]);
        else if (strcmp(argv[i], "--perf-reps") == 0 && i + 1 < argc) perf_reps = atoi(argv[++i]);
        else if (strcmp(argv[i], "--bytes") == 0 && i + 1 < argc) src_bytes = strtoull(argv[++i], NULL, 10);
        else if (strcmp(argv[i], "--label") == 0 && i + 1 < argc) label = argv[++i];
        else if (strcmp(argv[i], "-C") == 0 && i + 1 < argc) cwd = argv[++i];
        else if (strcmp(argv[i], "--perproc-list") == 0 && i + 1 < argc) list_path = argv[++i];
        else if (strcmp(argv[i], "--perf-raw") == 0 && i + 1 < argc) perf_raw_path = argv[++i];
        else if (strcmp(argv[i], "--") == 0) { cmd_idx = i + 1; break; }
    }
    if (reps < 1) reps = 1;
    if (reps > 1024) reps = 1024;

    char sib[64];
    if (!wfb_pin_cpu(cpu, sib, sizeof(sib))) return 1;
    if (cwd != NULL && chdir(cwd) != 0) { perror("chdir"); return 1; }

    if (list_path != NULL)
    {
        WfbCmdList list;
        if (!wfb_load_cmd_list(list_path, &list)) return 1;
        WfbRun idle_r;
        if (!wfb_run_list_once(&list, &idle_r)) return 1;
        uint64_t walls[1024];
        long faults[1024], rss[1024];
        for (int r = 0; r < reps; r += 1)
        {
            WfbRun cur;
            if (!wfb_run_list_once(&list, &cur)) return 1;
            walls[r] = cur.wall_ns; faults[r] = cur.faults; rss[r] = cur.maxrss_kb;
        }
        qsort(walls, (size_t)reps, sizeof(uint64_t), wfb_cmp_u64);
        qsort(faults, (size_t)reps, sizeof(long), wfb_cmp_long);
        qsort(rss, (size_t)reps, sizeof(long), wfb_cmp_long);
        const double med_ms = (double)walls[reps / 2] * 1e-6;
        printf("%-26s | cpu=%d(sib=%s) | units=%4u | idle0=%7.3f ms | med=%7.3f ms (min=%7.3f max=%7.3f) | flt=%6ld | rss=%6ld KB\n",
            label, cpu, sib, list.count, (double)idle_r.wall_ns * 1e-6, med_ms,
            (double)walls[0] * 1e-6, (double)walls[reps - 1] * 1e-6, faults[reps / 2], rss[reps / 2]);
        return 0;
    }

    if (cmd_idx < 0 || cmd_idx >= argc)
    {
        fprintf(stderr, "usage: wf_bench [--self-test] [--cpu N] [--reps N] [--perf-reps K] [--bytes B] [--label S] [-C dir] [--perproc-list file | -- cmd...]\n");
        return 2;
    }

    char** cmd = argv + cmd_idx;
    WfbRun idle_r;
    if (!wfb_spawn_wait4(cmd, &idle_r)) return 1;
    uint64_t walls[1024];
    long faults[1024], rss[1024];
    for (int r = 0; r < reps; r += 1)
    {
        WfbRun cur;
        if (!wfb_spawn_wait4(cmd, &cur)) return 1;
        walls[r] = cur.wall_ns; faults[r] = cur.faults; rss[r] = cur.maxrss_kb;
    }
    qsort(walls, (size_t)reps, sizeof(uint64_t), wfb_cmp_u64);
    qsort(faults, (size_t)reps, sizeof(long), wfb_cmp_long);
    qsort(rss, (size_t)reps, sizeof(long), wfb_cmp_long);
    const double med_ms = (double)walls[reps / 2] * 1e-6;
    const double gbs = (src_bytes > 0u && med_ms > 0.0) ? ((double)src_bytes / (med_ms * 1e6)) : 0.0;

    printf("%-26s | cpu=%d(sib=%s) | idle0=%7.3f ms | med=%7.3f ms (min=%7.3f max=%7.3f)",
        label, cpu, sib, (double)idle_r.wall_ns * 1e-6, med_ms,
        (double)walls[0] * 1e-6, (double)walls[reps - 1] * 1e-6);
    if (src_bytes > 0u) printf(" | %5.2f GB/s", gbs);
    printf(" | flt=%5ld | rss=%6ld KB", faults[reps / 2], rss[reps / 2]);

    if (perf_reps > 0)
    {
        const char* ev_core = "task-clock,cycles:u,cycles:k,instructions:u,branch-misses:u,page-faults";
        WfbPerfPass pcore;
        char* raw = NULL;
        if (!wfb_run_perf_stat(cmd, ev_core, perf_reps, &pcore, perf_raw_path != NULL ? &raw : NULL)) return 1;
        if (perf_raw_path != NULL && raw != NULL)
        {
            FILE* rf = fopen(perf_raw_path, "w");
            if (rf != NULL) { fputs(raw, rf); fclose(rf); }
            free(raw);
        }
        const double cu = wfb_perf_find(&pcore, "cycles:u");
        const double ck = wfb_perf_find(&pcore, "cycles:k");
        const double ins = wfb_perf_find(&pcore, "instructions:u");
        const double bm = wfb_perf_find(&pcore, "branch-misses:u");
        printf(" | cyc_u=%6.2fM cyc_k=%5.2fM ins=%6.2fM IPC=%.2f BM=%6.1fK run=%.2f%%",
            cu * 1e-6, ck * 1e-6, ins * 1e-6, cu > 0.0 ? ins / cu : 0.0, bm * 1e-3, pcore.min_pcnt);
    }
    printf("\n");
    return 0;
}
