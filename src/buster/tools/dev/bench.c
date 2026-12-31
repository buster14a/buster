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
//     wfb_pair_summarize (medians by state), wfb_pair_main (runs), wfb_pair_print (summary), wfb_self_test_pair.
//     wfb_pair_split counts every arm given: more than BUSTER_WFB_MAX_VARIANTS exits 2 before any run (#5929).
//   - --pair --copies N (#5789): the same bytes in another file time up to 1.1% apart on the 9700X (where the file's
//     page-cache pages sit in physical memory), so each arm's executable is copied to N fresh files of equal path
//     length (wfb_make_copies, wfb_copy_file), every copy is a unit of the rounds, and each arm is reported as the
//     mean of its copies' medians with the copies' spread, the first arm's being the run's control
//     (wfb_copies_summarize, wfb_self_test_copies). The copies are removed at the end (wfb_remove_copies).
//   - --pair --both-orders (#7191): four arms A1 B1 B2 A2 (A1==A2 and B1==B2 on original argv; all four may be plain),
//     two runs per file (--repeat 2), 2..8 sets (--copies N, at most 32 files) and 2..1024 counted rounds. Each counted
//     round runs every set i in increasing order as F (A1 A1 B1 B1 B2 B2 A2 A2) then R (B2 B2 A2 A2 A1 A1 B1 B1) on even
//     zero-based rounds and R then F on odd rounds, using the same four files within each set. Only the second run of
//     each pair counts. Produces one combined B/A comparison per metric (time and optional --core-cycles) with
//     between-files Student-t CI over the n sets (df = n - 1) and between-rounds 20% trimmed Student-t CI over the R
//     rounds, plus strict raw-file readback and validation (--read-raw FILE).
//   - --check-placements BIN1 BIN2... [::: HEAD1 HEAD2...]: reads ELF64 .symtab from each linked executable or PIE
//     (ET_EXEC/ET_DYN; rejects relocatable objects ET_REL) and fails unless every hot function (WfbHotSet) has pairwise
//     distinct (addr & 0xfff) within each arm and, given two arms, equal ones between them at each pad (#5237). In front
//     of the binaries, --linker takes buster-ld's functions, and --line-places N asks for N places in the 64-byte line.
//   - --corpora: the seven pinned corpora, a run of this tool each (tools/dev/bench_corpora.c, #5992). `--corpora check` only
//     compares them with tools/dev/corpora.h.
//   - --sweep: a change against its merge base on the 9700X at eight placements, for the 1% gate
//     (tools/dev/bench_sweep.c).
//   - --linker: the same for buster-ld, at four, with relinks through its daemon (tools/dev/bench_linker.c).
//   - --check-builds: whether those two can still build an old and a new revision (tools/dev/bench_builds.c).
//   - --build-times: whether a change makes the build itself slower (tools/dev/bench_times.c).
#define _GNU_SOURCE
#include <elf.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <glob.h>
#include <limits.h>
#include <math.h>
#include <sched.h>
#include <spawn.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <linux/perf_event.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "hot_functions.h"
#include "revisions.h"
#include "scratch.h"

extern char** environ;

typedef struct WfbRun WfbRun;
struct WfbRun
{
    uint64_t wall_ns;
    uint64_t cycles;
    uint64_t cycles_u;
    uint64_t cycles_k;
    long maxrss_kb;
    long faults;
    bool has_cycles;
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

// CPU-wide hardware cycle counter group (cycles:u + cycles:k on the pinned core, capturing user, kernel and process
// exit across posix_spawnp..wait4 without perf_event_exit_task truncation; #6180 M0).
typedef struct WfbCoreCycles WfbCoreCycles;
struct WfbCoreCycles
{
    int fd_user;
    int fd_kern;
    bool active;
};

static bool wfb_core_cycles_open(int cpu, WfbCoreCycles* out)
{
    out->fd_user = -1;
    out->fd_kern = -1;
    out->active = false;
    struct perf_event_attr pe;
    memset(&pe, 0, sizeof(pe));
    pe.type = PERF_TYPE_HARDWARE;
    pe.size = (uint32_t)sizeof(pe);
    pe.config = PERF_COUNT_HW_CPU_CYCLES;
    pe.exclude_kernel = 1;
    pe.exclude_hv = 1;
    pe.read_format = PERF_FORMAT_GROUP | PERF_FORMAT_TOTAL_TIME_ENABLED | PERF_FORMAT_TOTAL_TIME_RUNNING;
    const int fd_u = (int)syscall(SYS_perf_event_open, &pe, -1, cpu, -1, PERF_FLAG_FD_CLOEXEC);
    if (fd_u < 0)
    {
        fprintf(stderr, "wf_bench: --core-cycles: perf_event_open(cycles:u, cpu=%d) failed: %s\n", cpu, strerror(errno));
    }
    else
    {
        pe.exclude_user = 1;
        pe.exclude_kernel = 0;
        const int fd_k = (int)syscall(SYS_perf_event_open, &pe, -1, cpu, fd_u, PERF_FLAG_FD_CLOEXEC);
        if (fd_k < 0)
        {
            fprintf(stderr, "wf_bench: --core-cycles: perf_event_open(cycles:k, cpu=%d) failed: %s\n", cpu, strerror(errno));
            close(fd_u);
        }
        else
        {
            out->fd_user = fd_u;
            out->fd_kern = fd_k;
            out->active = true;
        }
    }
    return out->active;
}

static void wfb_core_cycles_close(WfbCoreCycles* cc)
{
    if (cc->fd_kern >= 0)
    {
        close(cc->fd_kern);
        cc->fd_kern = -1;
    }
    if (cc->fd_user >= 0)
    {
        close(cc->fd_user);
        cc->fd_user = -1;
    }
    cc->active = false;
}

// Reads {cycles:u, cycles:k, time_enabled, time_running} from the CPU-wide group in one syscall.
static bool wfb_core_cycles_read(const WfbCoreCycles* cc, uint64_t out[4])
{
    uint64_t raw[5];
    memset(raw, 0, sizeof(raw));
    ssize_t got = -1;
    do
    {
        got = read(cc->fd_user, raw, sizeof(raw));
    }
    while (got < 0 && errno == EINTR);
    const bool ok = got == (ssize_t)sizeof(raw) && raw[0] == 2u;
    if (ok)
    {
        out[0] = raw[3];
        out[1] = raw[4];
        out[2] = raw[1];
        out[3] = raw[2];
    }
    return ok;
}

// Validates and computes the delta of two whole-core cycle readings, rejecting multiplexing (< 99.5% running) or zero
// runtime just as wfb_parse_perf_json does.
static bool wfb_core_cycles_delta(const uint64_t before[4], const uint64_t after[4], uint64_t* cyc_u, uint64_t* cyc_k, double* pcnt_out)
{
    bool ok = false;
    *cyc_u = 0u;
    *cyc_k = 0u;
    *pcnt_out = 0.0;
    if (after[0] >= before[0] && after[1] >= before[1] && after[2] > before[2] && after[3] >= before[3])
    {
        const uint64_t d_en = after[2] - before[2];
        const uint64_t d_run = after[3] - before[3];
        if (d_run <= d_en)
        {
            const double pcnt = 100.0 * (double)d_run / (double)d_en;
            *pcnt_out = pcnt;
            if (isfinite(pcnt) && pcnt >= 99.5 && pcnt <= 100.0001)
            {
                *cyc_u = after[0] - before[0];
                *cyc_k = after[1] - before[1];
                ok = (*cyc_u + *cyc_k) > 0u;
            }
        }
    }
    return ok;
}

static bool wfb_spawn_wait4_env(char* const* argv, char* const* envp, const WfbCoreCycles* cc, WfbRun* out)
{
    bool result = false;
    bool done = false;
    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_addopen(&fa, STDOUT_FILENO, "/dev/null", O_WRONLY, 0);

    uint64_t c0[4] = { 0 };
    uint64_t c1[4] = { 0 };
    const bool track_cycles = cc != NULL && cc->active;
    if (track_cycles && !wfb_core_cycles_read(cc, c0))
    {
        posix_spawn_file_actions_destroy(&fa);
        fprintf(stderr, "wf_bench: --core-cycles: failed reading counter before spawn\n");
        done = true;
    }
    if (!done)
    {
        const uint64_t t0 = wfb_now_ns();
        pid_t pid = 0;
        const int rc = posix_spawnp(&pid, argv[0], &fa, NULL, argv, envp != NULL ? envp : environ);
        if (rc != 0)
        {
            posix_spawn_file_actions_destroy(&fa);
            fprintf(stderr, "wf_bench: posix_spawnp(%s) failed: %s\n", argv[0], strerror(rc));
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
                    done = true;
                    break;
                }
            }
            if (!done)
            {
                const uint64_t t1 = wfb_now_ns();
                const bool c1_ok = !track_cycles || wfb_core_cycles_read(cc, c1);
                posix_spawn_file_actions_destroy(&fa);
                if (!WIFEXITED(status) || WEXITSTATUS(status) != 0)
                {
                    fprintf(stderr, "wf_bench: command '%s' failed (status=%d)\n", argv[0], status);
                }
                else if (!c1_ok)
                {
                    fprintf(stderr, "wf_bench: --core-cycles: failed reading counter after wait4\n");
                }
                else
                {
                    uint64_t du = 0u;
                    uint64_t dk = 0u;
                    double pcnt = 100.0;
                    if (track_cycles && !wfb_core_cycles_delta(c0, c1, &du, &dk, &pcnt))
                    {
                        fprintf(stderr, "wf_bench: --core-cycles: counter REJECTED (running=%.2f%%)\n", pcnt);
                    }
                    else
                    {
                        if (out != NULL)
                        {
                            out->wall_ns = t1 - t0;
                            out->cycles_u = du;
                            out->cycles_k = dk;
                            out->cycles = du + dk;
                            out->maxrss_kb = ru.ru_maxrss;
                            out->faults = ru.ru_minflt + ru.ru_majflt;
                            out->has_cycles = track_cycles;
                        }
                        result = true;
                    }
                }
            }
        }
    }
    return result;
}

static bool wfb_spawn_wait4(char* const* argv, WfbRun* out)
{
    return wfb_spawn_wait4_env(argv, NULL, NULL, out);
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
// --copies: fresh files of each arm's executable, at most this many an arm and BUSTER_WFB_MAX_UNITS in all.
#define BUSTER_WFB_MAX_COPIES 8
#define BUSTER_WFB_MAX_UNITS 32
// --both-orders (#7191): 4 arms (A1 B1 B2 A2), 2 orders (F and R), 2 runs per file in a row, at least 2 sets and 2 rounds.
#define BUSTER_WFB_BOTH_ARMS 4
#define BUSTER_WFB_MAX_ORDERS 2
#define BUSTER_WFB_BOTH_MIN_SETS 2
#define BUSTER_WFB_BOTH_MIN_ROUNDS 2
#define BUSTER_WFB_COPY_BYTES (UINT64_C(1) << 20)
// Arguments --self-test forwards through a copy: past the 254 an earlier draft kept, as musl's 1,336 sources are.
#define BUSTER_WFB_SELF_TEST_ARGS 1500u
#define BUSTER_WFB_MAX_STATE_SAMPLES (BUSTER_WFB_MAX_REPS * BUSTER_WFB_MAX_REPEAT * BUSTER_WFB_MAX_ORDERS)
#define BUSTER_WFB_MAX_PAIR_SAMPLES ((BUSTER_WFB_MAX_REPS + 1) * BUSTER_WFB_MAX_REPEAT * BUSTER_WFB_MAX_UNITS * BUSTER_WFB_MAX_ORDERS)
// The predecessor of the first run of a --pair invocation: no arm of ours ran before it.
#define BUSTER_WFB_PREV_NONE 255u

// Output file state enforced by --pair --out-state new|existing (#6180 M0).
typedef enum WfbOutState
{
    WFB_OUT_NONE = 0,
    WFB_OUT_NEW = 1,
    WFB_OUT_EXISTING = 2,
} WfbOutState;

// One timed run of --pair, in run order. `arm` is the unit that ran (an arm, or with --copies one copy of an arm) and
// `prev` the unit whose process ran just before this one. `order` is 0 (F) or 1 (R) in --both-orders mode.
typedef struct WfbPairSample WfbPairSample;
struct WfbPairSample
{
    uint64_t wall_ns;
    uint64_t cycles;
    uint64_t cycles_u;
    uint64_t cycles_k;
    uint32_t round;
    uint8_t arm;
    uint8_t prev;
    uint8_t order;
};

// The counted samples of one unit in one state (after itself, or after another unit).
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

// One arm over its copies (--copies): the mean of its copies' medians in each state, and the smallest and largest
// of its copies' after-itself medians. `self_copies` and `other_copies` count the copies that had a sample.
typedef struct WfbCopySummary WfbCopySummary;
struct WfbCopySummary
{
    double self_mean_ns;
    double other_mean_ns;
    double self_min_ns;
    double self_max_ns;
    uint32_t self_copies;
    uint32_t other_copies;
};

// 95% confidence interval for a paired ratio (arm / base).
typedef struct WfbRatioCI WfbRatioCI;
struct WfbRatioCI
{
    double ratio;
    double low;
    double high;
    bool ok;
};

// What --pair runs: rounds after the warm-up round, runs of a unit in a row, fresh copies of each arm (0: none, the
// arms' own files) and where they go, the source size for GB/s, the raw stream, output state enforcement, whole-core
// cycle counting and the SMT sibling check.
typedef struct WfbPairConfig WfbPairConfig;
struct WfbPairConfig
{
    int cpu;
    int reps;
    int repeat;
    int copies;
    const char* copy_dir;
    uint64_t src_bytes;
    FILE* raw;
    const char* raw_path;
    const char* sweep_receipt;
    int sibling;
    double sib_max;
    WfbOutState out_state;
    bool core_cycles;
    bool equalize_stack;
    bool both_orders;
};

// The unit at `position` of a --pair round: units run in the order given, each `repeat` times in a row
// (A A B B C C with the default 2). The order is the same every round: rotating the start slot, as
// --pair once did, makes a two-arm round start with the arm the previous round ended with, so the
// rounds alternate between states (#5266). Which state a sample is in is read from its predecessor.
// With --copies, unit u is copy u / arms of arm u % arms: every arm's first copy, then every arm's second.
static uint32_t wfb_pair_order(uint32_t position, uint32_t repeat)
{
    const uint32_t result = position / repeat;
    return result;
}

#define BUSTER_WFB_SWEEP_ORDER_ALT "alternating-sets"

typedef enum WfbSweepReceiptOrder WfbSweepReceiptOrder;
enum WfbSweepReceiptOrder
{
    WFB_SWEEP_RECEIPT_NONE = 0,
    WFB_SWEEP_RECEIPT_LEGACY,
    WFB_SWEEP_RECEIPT_ALT,
    WFB_SWEEP_RECEIPT_INVALID,
};

// Ordinary --sweep order (#7192): even sets (0, 2) run main, head, head-again, main-again; odd sets (1, 3) run
// head-again, main-again, main, head so any slow place in the quartet hits main and head equally. With
// alternating=false, matches legacy fixed order (every set runs main, head, head-again, main-again).
static uint32_t wfb_pair_order_sweep(uint32_t position, uint32_t repeat, bool alternating)
{
    const uint32_t pair_index = position / repeat;
    const uint32_t set = pair_index / 4u;
    const uint32_t place = pair_index % 4u;
    const uint32_t arm = (alternating && (set & 1u) != 0u) ? (place ^ 2u) : place;
    return set * 4u + arm;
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

// Splits each unit's counted samples by state: after a run of the same unit, or after another unit's
// (or, for the very first run, after none). Round 0 is warm-up: its first timed run reads high while
// the machine settles, so no round-0 sample is counted. When `use_cycles` is true, summarizes whole-core cycles.
static void wfb_pair_summarize_metric(const WfbPairSample* samples, uint32_t sample_count, uint32_t arm_count, bool use_cycles, WfbArmSummary* out)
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
            const uint64_t val = use_cycles ? sample->cycles : sample->wall_ns;
            if (counted && sample->prev == arm && self_count < BUSTER_WFB_MAX_STATE_SAMPLES)
            {
                self_values[self_count] = val;
                self_count += 1u;
            }
            else if (counted && sample->prev != arm && other_count < BUSTER_WFB_MAX_STATE_SAMPLES)
            {
                other_values[other_count] = val;
                other_count += 1u;
            }
        }
        out[arm].self = wfb_arm_state(self_values, self_count);
        out[arm].other = wfb_arm_state(other_values, other_count);
    }
}

static void wfb_pair_summarize(const WfbPairSample* samples, uint32_t sample_count, uint32_t arm_count, WfbArmSummary* out)
{
    wfb_pair_summarize_metric(samples, sample_count, arm_count, false, out);
}

// Median user and kernel cycles for one unit in the after-itself state (or after-other if no self sample exists).
static void wfb_pair_unit_uk_medians(const WfbPairSample* samples, uint32_t sample_count, uint32_t unit, double* u_med, double* k_med)
{
    static uint64_t u_vals[BUSTER_WFB_MAX_STATE_SAMPLES];
    static uint64_t k_vals[BUSTER_WFB_MAX_STATE_SAMPLES];
    uint32_t n = 0u;
    for (uint32_t i = 0u; i < sample_count; i += 1u)
    {
        const WfbPairSample* s = &samples[i];
        if (s->round > 0u && s->arm == unit && s->prev == unit && n < BUSTER_WFB_MAX_STATE_SAMPLES)
        {
            u_vals[n] = s->cycles_u;
            k_vals[n] = s->cycles_k;
            n += 1u;
        }
    }
    if (n == 0u)
    {
        for (uint32_t i = 0u; i < sample_count; i += 1u)
        {
            const WfbPairSample* s = &samples[i];
            if (s->round > 0u && s->arm == unit && n < BUSTER_WFB_MAX_STATE_SAMPLES)
            {
                u_vals[n] = s->cycles_u;
                k_vals[n] = s->cycles_k;
                n += 1u;
            }
        }
    }
    *u_med = n > 0u ? wfb_arm_state(u_vals, n).median_ns : 0.0;
    *k_med = n > 0u ? wfb_arm_state(k_vals, n).median_ns : 0.0;
}

// Each arm's copies taken together (--copies): unit copy * arm_count + arm is that arm's copy. An arm's figure is
// the mean of its copies' medians, so that each file weighs the same however its samples fall.
static void wfb_copies_summarize(const WfbArmSummary* units, uint32_t arm_count, uint32_t copy_count, WfbCopySummary* out)
{
    for (uint32_t arm = 0u; arm < arm_count; arm += 1u)
    {
        WfbCopySummary sum;
        memset(&sum, 0, sizeof(sum));
        double self_total = 0.0;
        double other_total = 0.0;
        for (uint32_t copy = 0u; copy < copy_count; copy += 1u)
        {
            const WfbArmSummary* unit = &units[copy * arm_count + arm];
            if (unit->self.count > 0u)
            {
                self_total += unit->self.median_ns;
                sum.self_min_ns = (sum.self_copies == 0u || unit->self.median_ns < sum.self_min_ns) ? unit->self.median_ns : sum.self_min_ns;
                sum.self_max_ns = (sum.self_copies == 0u || unit->self.median_ns > sum.self_max_ns) ? unit->self.median_ns : sum.self_max_ns;
                sum.self_copies += 1u;
            }
            if (unit->other.count > 0u)
            {
                other_total += unit->other.median_ns;
                sum.other_copies += 1u;
            }
        }
        sum.self_mean_ns = (sum.self_copies > 0u) ? self_total / (double)sum.self_copies : 0.0;
        sum.other_mean_ns = (sum.other_copies > 0u) ? other_total / (double)sum.other_copies : 0.0;
        out[arm] = sum;
    }
}

// Two-sided 95% Student-t critical value t_{0.975, df} for df >= 1 (exact table for 1..30 with linear interpolation on
// fractional Welch degrees of freedom, Cornish-Fisher expansion above 30).
static double wfb_student_t975(double df)
{
    static const double table[31] = {
        0.0,
        12.706204736432095, 4.302652729911275, 3.182446305284263, 2.7764451051977987, 2.5705818366147395,
        2.4469118487916806, 2.3646242510102993, 2.3060041350333704, 2.2621571627409915, 2.2281388519649385,
        2.200985160082949, 2.1788128296634177, 2.1603686564610127, 2.1447866879169273, 2.131449545559323,
        2.1199052992210112, 2.1098155778331806, 2.10092204024096, 2.093024054408263, 2.0859634472658364,
        2.079613844727662, 2.0738730679040147, 2.0686576104190406, 2.0638985616280205, 2.059538552753294,
        2.055529438642871, 2.0518305164802833, 2.048407141795244, 2.045229642132703, 2.0422724563012373,
    };
    double t = table[1];
    if (df <= 1.0)
    {
        t = table[1];
    }
    else if (df < 30.0)
    {
        const uint32_t lo = (uint32_t)df;
        const double frac = df - (double)lo;
        t = table[lo] + frac * (table[lo + 1u] - table[lo]);
    }
    else
    {
        const double z = 1.959963984540054;
        const double z2 = z * z;
        const double z3 = z2 * z;
        const double z5 = z3 * z2;
        const double z7 = z5 * z2;
        t = z + (z3 + z) / (4.0 * df) + (5.0 * z5 + 16.0 * z3 + 3.0 * z) / (96.0 * df * df) +
            (3.0 * z7 + 19.0 * z5 + 17.0 * z3 - 15.0 * z) / (384.0 * df * df * df);
    }
    return t;
}

// 95% confidence interval for paired log-ratios via 20% trimmed mean and winsorized variance (Tukey & McLaughlin,
// matching bench_linker.c's linker_interval, with exact t_{0.975, df}).
static WfbRatioCI wfb_trimmed_log_ci(double* log_vals, uint32_t count)
{
    WfbRatioCI ci = { .ratio = NAN, .low = NAN, .high = NAN, .ok = false };
    if (count >= 2u)
    {
        qsort(log_vals, (size_t)count, sizeof(double), wfb_cmp_double);
        const uint32_t cut = count >= 5u ? count / 5u : 0u;
        const uint32_t left = count - 2u * cut;
        double sum = 0.0;
        for (uint32_t i = cut; i < count - cut; i += 1u)
        {
            sum += log_vals[i];
        }
        const double trimmed = sum / (double)left;
        const double low_v = log_vals[cut];
        const double high_v = log_vals[count - 1u - cut];
        const double win_sum = (double)cut * (low_v + high_v) + sum;
        const double win_mean = win_sum / (double)count;
        double sq = (double)cut * ((low_v - win_mean) * (low_v - win_mean) + (high_v - win_mean) * (high_v - win_mean));
        for (uint32_t i = cut; i < count - cut; i += 1u)
        {
            const double d = log_vals[i] - win_mean;
            sq += d * d;
        }
        const double se = sqrt(sq / (double)(count - 1u)) * sqrt((double)count) / (double)left;
        const double reach = wfb_student_t975((double)(left - 1u)) * se;
        ci.ratio = exp(trimmed);
        ci.low = exp(trimmed - reach);
        ci.high = exp(trimmed + reach);
        ci.ok = isfinite(ci.low) && isfinite(ci.high);
    }
    return ci;
}

// Collects the after-itself value (or round median when repeat > 2) for `unit` in each counted round 1..max_round.
static void wfb_unit_round_self(const WfbPairSample* samples, uint32_t sample_count, uint32_t unit, bool use_cycles, double* round_val, bool* round_has, uint32_t max_round)
{
    for (uint32_t r = 0u; r <= max_round; r += 1u)
    {
        round_val[r] = 0.0;
        round_has[r] = false;
    }
    for (uint32_t r = 1u; r <= max_round; r += 1u)
    {
        uint64_t vals[BUSTER_WFB_MAX_REPEAT];
        uint32_t n = 0u;
        for (uint32_t i = 0u; i < sample_count; i += 1u)
        {
            const WfbPairSample* s = &samples[i];
            if (s->round == r && s->arm == unit && s->prev == unit && n < BUSTER_WFB_MAX_REPEAT)
            {
                vals[n] = use_cycles ? s->cycles : s->wall_ns;
                n += 1u;
            }
        }
        if (n > 0u)
        {
            round_val[r] = wfb_arm_state(vals, n).median_ns;
            round_has[r] = round_val[r] > 0.0;
        }
    }
}

// Paired-round 95% CI for single-file (copies == 0) arms: 20% trimmed mean of paired-round after-itself log-ratios
// and its exact Tukey-McLaughlin Student-t interval. The returned .ratio is the exact estimand of [.low, .high].
static WfbRatioCI wfb_pair_ratio_ci_rounds(const WfbPairSample* samples, uint32_t sample_count, uint32_t base_unit, uint32_t arm_unit, uint32_t max_round, bool use_cycles)
{
    WfbRatioCI ci = { .ratio = NAN, .low = NAN, .high = NAN, .ok = false };
    const uint32_t lim = max_round <= (uint32_t)BUSTER_WFB_MAX_REPS ? max_round : (uint32_t)BUSTER_WFB_MAX_REPS;
    static double base_v[BUSTER_WFB_MAX_REPS + 1];
    static double arm_v[BUSTER_WFB_MAX_REPS + 1];
    static bool base_ok[BUSTER_WFB_MAX_REPS + 1];
    static bool arm_ok[BUSTER_WFB_MAX_REPS + 1];
    static double log_r[BUSTER_WFB_MAX_REPS];
    wfb_unit_round_self(samples, sample_count, base_unit, use_cycles, base_v, base_ok, lim);
    wfb_unit_round_self(samples, sample_count, arm_unit, use_cycles, arm_v, arm_ok, lim);
    uint32_t n = 0u;
    for (uint32_t r = 1u; r <= lim; r += 1u)
    {
        if (base_ok[r] && arm_ok[r])
        {
            log_r[n] = log(arm_v[r] / base_v[r]);
            n += 1u;
        }
    }
    if (n >= 2u)
    {
        ci = wfb_trimmed_log_ci(log_r, n);
    }
    return ci;
}

// Between-copy 95% CI for multi-copy arms (--copies >= 2): two-sample Welch Student-t interval on the log of each
// copy's after-itself median. Captures physical page-cache placement variance across fresh files (#5789); the returned
// .ratio is the ratio of copy geometric means exp(mean(log arm) - mean(log base)), matching [.low, .high].
static WfbRatioCI wfb_pair_ratio_ci_copies_welch(const WfbArmSummary* units, uint32_t arm_count, uint32_t copy_count, uint32_t arm)
{
    WfbRatioCI ci = { .ratio = NAN, .low = NAN, .high = NAN, .ok = false };
    if (copy_count >= 2u)
    {
        double l0[BUSTER_WFB_MAX_COPIES];
        double la[BUSTER_WFB_MAX_COPIES];
        uint32_t n0 = 0u;
        uint32_t na = 0u;
        double sum0 = 0.0;
        double suma = 0.0;
        for (uint32_t c = 0u; c < copy_count; c += 1u)
        {
            const WfbArmState* s0 = &units[c * arm_count].self;
            const WfbArmState* sa = &units[c * arm_count + arm].self;
            if (s0->count > 0u && s0->median_ns > 0.0)
            {
                l0[n0] = log(s0->median_ns);
                sum0 += l0[n0];
                n0 += 1u;
            }
            if (sa->count > 0u && sa->median_ns > 0.0)
            {
                la[na] = log(sa->median_ns);
                suma += la[na];
                na += 1u;
            }
        }
        if (n0 >= 2u && na >= 2u)
        {
            const double mean0 = sum0 / (double)n0;
            const double meana = suma / (double)na;
            double sq0 = 0.0;
            double sqa = 0.0;
            for (uint32_t i = 0u; i < n0; i += 1u)
            {
                const double d = l0[i] - mean0;
                sq0 += d * d;
            }
            for (uint32_t i = 0u; i < na; i += 1u)
            {
                const double d = la[i] - meana;
                sqa += d * d;
            }
            const double v0 = (sq0 / (double)(n0 - 1u)) / (double)n0;
            const double va = (sqa / (double)(na - 1u)) / (double)na;
            const double v = v0 + va;
            double reach = 0.0;
            if (v > 0.0)
            {
                const double denom = (v0 * v0) / (double)(n0 - 1u) + (va * va) / (double)(na - 1u);
                const double df = denom > 0.0 ? (v * v) / denom : (double)(n0 + na - 2u);
                reach = wfb_student_t975(df) * sqrt(v);
            }
            const double diff = meana - mean0;
            ci.ratio = exp(diff);
            ci.low = exp(diff - reach);
            ci.high = exp(diff + reach);
            ci.ok = isfinite(ci.ratio) && isfinite(ci.low) && isfinite(ci.high);
        }
    }
    return ci;
}

// Paired-round 95% CI across fixed rounds for --copies >= 1: 20% trimmed mean of each round's log-ratio of copy
// geometric means, with Winsorized variance and exact Student-t. Captures round-to-round variance independently of
// between-copy spread; .ratio is the exact estimand of [.low, .high].
static WfbRatioCI wfb_pair_ratio_ci_copies_rounds(const WfbPairSample* samples, uint32_t sample_count, uint32_t arm_count, uint32_t copy_count, uint32_t arm, uint32_t max_round, bool use_cycles)
{
    WfbRatioCI ci = { .ratio = NAN, .low = NAN, .high = NAN, .ok = false };
    if (copy_count >= 1u)
    {
        const uint32_t lim = max_round <= (uint32_t)BUSTER_WFB_MAX_REPS ? max_round : (uint32_t)BUSTER_WFB_MAX_REPS;
        static double r_log0[BUSTER_WFB_MAX_REPS + 1];
        static double r_loga[BUSTER_WFB_MAX_REPS + 1];
        static uint32_t r_cnt0[BUSTER_WFB_MAX_REPS + 1];
        static uint32_t r_cnta[BUSTER_WFB_MAX_REPS + 1];
        static double unit_v[BUSTER_WFB_MAX_REPS + 1];
        static bool unit_ok[BUSTER_WFB_MAX_REPS + 1];
        for (uint32_t r = 0u; r <= lim; r += 1u)
        {
            r_log0[r] = 0.0;
            r_loga[r] = 0.0;
            r_cnt0[r] = 0u;
            r_cnta[r] = 0u;
        }
        for (uint32_t c = 0u; c < copy_count; c += 1u)
        {
            wfb_unit_round_self(samples, sample_count, c * arm_count, use_cycles, unit_v, unit_ok, lim);
            for (uint32_t r = 1u; r <= lim; r += 1u)
            {
                if (unit_ok[r])
                {
                    r_log0[r] += log(unit_v[r]);
                    r_cnt0[r] += 1u;
                }
            }
            wfb_unit_round_self(samples, sample_count, c * arm_count + arm, use_cycles, unit_v, unit_ok, lim);
            for (uint32_t r = 1u; r <= lim; r += 1u)
            {
                if (unit_ok[r])
                {
                    r_loga[r] += log(unit_v[r]);
                    r_cnta[r] += 1u;
                }
            }
        }
        static double log_r[BUSTER_WFB_MAX_REPS];
        uint32_t nr = 0u;
        for (uint32_t r = 1u; r <= lim; r += 1u)
        {
            if (r_cnt0[r] == copy_count && r_cnta[r] == copy_count)
            {
                log_r[nr] = (r_loga[r] - r_log0[r]) / (double)copy_count;
                nr += 1u;
            }
        }
        if (nr >= 2u)
        {
            ci = wfb_trimmed_log_ci(log_r, nr);
        }
    }
    return ci;
}

// Ratio of two arms' medians in one state; NaN when either has no sample in it or the base median is not positive.
static double wfb_state_ratio(const WfbArmState* arm, const WfbArmState* base)
{
    const double result = (arm->count > 0u && base->count > 0u && base->median_ns > 0.0) ? arm->median_ns / base->median_ns : NAN;
    return result;
}

// Ratio of two copy means, with the same NaN rule.
static double wfb_mean_ratio(double arm_ns, uint32_t arm_copies, double base_ns, uint32_t base_copies)
{
    const double result = (arm_copies > 0u && base_copies > 0u && base_ns > 0.0) ? arm_ns / base_ns : NAN;
    return result;
}

// The copies' spread: the largest after-itself median over the smallest, less one; NaN under two copies.
static double wfb_copy_spread(const WfbCopySummary* sum)
{
    const double result = (sum->self_copies > 1u && sum->self_min_ns > 0.0) ? sum->self_max_ns / sum->self_min_ns - 1.0 : NAN;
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

static void wfb_print_cycles_state(const char* name, const WfbArmState* state)
{
    if (state->count > 0u)
    {
        printf("after %s med=%8.3fM (q1 %.3fM q3 %.3fM, n=%u)", name, state->median_ns * 1e-6, state->q1_ns * 1e-6, state->q3_ns * 1e-6, state->count);
    }
    else
    {
        printf("after %s med=       -M (n=0)", name);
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

static void wfb_print_ci_stat(const char* label, const WfbRatioCI* ci)
{
    if (ci != NULL && ci->ok)
    {
        printf(" | %s %.4f [%.4f, %.4f]", label, ci->ratio, ci->low, ci->high);
    }
}

// One raw line of --pair: `kind` is "warmup" (round 0) or "sample". The fields up to rss_kb are those
// src/buster/tools/ci/bench-run.c, src/buster/tools/dev/opt_bench.c and the records' scripts read; --copies appends the
// copy of this run's arm and of the run before it ("-" before the first), and --core-cycles appends whole-core cycles
// after that, so those readers keep working.
static int wfb_format_sample(char* out, size_t cap, const char* kind, uint32_t round, uint32_t slot, const char* label, const char* prev_label, bool self, const WfbRun* run,
                             int copy, int prev_copy)
{
    int length = snprintf(out, cap, "%s round=%u slot=%u label=%s prev=%s state=%s wall_ns=%llu faults=%ld rss_kb=%ld", kind, round, slot, label, prev_label,
                          self ? "self" : "other", (unsigned long long)run->wall_ns, run->faults, run->maxrss_kb);
    if (copy >= 0 && length > 0 && (size_t)length < cap)
    {
        char prev_text[16];
        if (prev_copy >= 0)
        {
            snprintf(prev_text, sizeof(prev_text), "%d", prev_copy);
        }
        else
        {
            snprintf(prev_text, sizeof(prev_text), "-");
        }
        length += snprintf(out + length, cap - (size_t)length, " copy=%d prev_copy=%s", copy, prev_text);
    }
    if (run->has_cycles && length > 0 && (size_t)length < cap)
    {
        length += snprintf(out + length, cap - (size_t)length, " cycles=%llu cycles_u=%llu cycles_k=%llu",
                           (unsigned long long)run->cycles, (unsigned long long)run->cycles_u, (unsigned long long)run->cycles_k);
    }
    return length;
}

// Resolves a command as posix_spawnp does: a name with a slash is a path, any other is looked up in PATH.
static bool wfb_resolve_command(const char* name, char* out, size_t cap)
{
    bool found = false;
    if (strchr(name, '/') != NULL)
    {
        found = (size_t)snprintf(out, cap, "%s", name) < cap;
    }
    else
    {
        const char* path = getenv("PATH");
        const char* cursor = (path != NULL && path[0] != '\0') ? path : "/usr/local/bin:/usr/bin:/bin";
        while (!found && cursor != NULL)
        {
            const char* colon = strchr(cursor, ':');
            const size_t length = (colon != NULL) ? (size_t)(colon - cursor) : strlen(cursor);
            const int written = (length == 0u) ? snprintf(out, cap, "./%s", name) : snprintf(out, cap, "%.*s/%s", (int)length, cursor, name);
            found = written > 0 && (size_t)written < cap && access(out, X_OK) == 0;
            cursor = (colon != NULL) ? colon + 1 : NULL;
        }
    }
    return found;
}

// The path of unit `unit`'s copy. Every copy's path has the same length, so that the file name and argv[0], which
// the kernel puts on the new process's stack, leave the stack at the same offset in every arm's process (#445).
static void wfb_copy_path(char* out, size_t cap, const char* dir, uint32_t pid, uint32_t unit)
{
    snprintf(out, cap, "%s/wf_bench-%08x-%02u", dir, pid, unit);
}

// Copies `source` to a new file `target` (O_EXCL, mode 0755) with read and write, never a reflink: a new inode, whose
// page-cache pages the kernel allocates now, wherever free memory is.
static bool wfb_copy_file(const char* source, const char* target)
{
    bool ok = false;
    const int in = open(source, O_RDONLY | O_CLOEXEC);
    if (in < 0)
    {
        fprintf(stderr, "wf_bench: --copies: cannot open '%s': %s\n", source, strerror(errno));
    }
    else
    {
        const int out = open(target, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0755);
        if (out < 0)
        {
            fprintf(stderr, "wf_bench: --copies: cannot create '%s': %s\n", target, strerror(errno));
        }
        else
        {
            char* buffer = (char*)malloc(BUSTER_WFB_COPY_BYTES);
            bool failed = buffer == NULL;
            uint64_t copied = 0u;
            while (!failed)
            {
                const ssize_t got = read(in, buffer, BUSTER_WFB_COPY_BYTES);
                if (got < 0 && errno == EINTR)
                {
                    continue;
                }
                if (got <= 0)
                {
                    failed = got < 0;
                    break;
                }
                ssize_t put = 0;
                while (!failed && put < got)
                {
                    const ssize_t n = write(out, buffer + put, (size_t)(got - put));
                    if (n < 0 && errno == EINTR)
                    {
                        continue;
                    }
                    failed = n <= 0;
                    put += (n > 0) ? n : 0;
                }
                copied += (uint64_t)got;
            }
            free(buffer);
            // A file still open for writing cannot be executed (ETXTBSY): close it before any spawn.
            const bool closed = close(out) == 0;
            ok = !failed && closed && copied > 0u;
            if (!ok)
            {
                fprintf(stderr, "wf_bench: --copies: copying '%s' to '%s' failed\n", source, target);
                (void)unlink(target);
            }
        }
        close(in);
    }
    return ok;
}

// Makes `copies` fresh files of each of the `arm_count` sources in `dir`, unit copy * arm_count + arm, and writes
// their paths to paths[unit]. On failure removes what it made and returns false.
static bool wfb_make_copies(const char* dir, const char* const* sources, uint32_t arm_count, uint32_t copies, char (*paths)[4096])
{
    bool ok = true;
    const uint32_t pid = (uint32_t)getpid();
    uint32_t made = 0u;
    for (uint32_t unit = 0u; ok && unit < arm_count * copies; unit += 1u)
    {
        wfb_copy_path(paths[unit], sizeof(paths[unit]), dir, pid, unit);
        ok = wfb_copy_file(sources[unit % arm_count], paths[unit]);
        made += ok ? 1u : 0u;
    }
    if (!ok)
    {
        for (uint32_t unit = 0u; unit < made; unit += 1u)
        {
            (void)unlink(paths[unit]);
        }
    }
    return ok;
}

// The argv of a copy: the arm's whole argv, however long (musl's corpus passes 1,336 sources), with argv[0] the
// copy's path. Allocated with malloc; NULL when out of memory.
static char** wfb_copy_argv(char* const* arm_argv, char* path)
{
    size_t count = 0u;
    while (arm_argv[count] != NULL)
    {
        count += 1u;
    }
    char** result = (char**)malloc((count + 2u) * sizeof(char*));
    if (result != NULL)
    {
        result[0] = path;
        for (size_t i = 1u; i < count; i += 1u)
        {
            result[i] = arm_argv[i];
        }
        result[count > 0u ? count : 1u] = NULL;
    }
    return result;
}

static void wfb_remove_copies(char (*paths)[4096], uint32_t count)
{
    for (uint32_t unit = 0u; unit < count; unit += 1u)
    {
        if (unlink(paths[unit]) != 0)
        {
            fprintf(stderr, "wf_bench: --copies: cannot remove '%s': %s\n", paths[unit], strerror(errno));
        }
    }
}

// Output file state tracking per arm for --out-state new|existing (#6180 M0).
typedef struct WfbPairOut WfbPairOut;
struct WfbPairOut
{
    WfbOutState state;
    uint32_t arm_count;
    char priv_dir[4096];
    bool has_priv_dir;
    char paths[BUSTER_WFB_MAX_VARIANTS][4096];
    char canon_paths[BUSTER_WFB_MAX_VARIANTS][4096];
    dev_t devs[BUSTER_WFB_MAX_VARIANTS];
    ino_t inos[BUSTER_WFB_MAX_VARIANTS];
    bool has_ino[BUSTER_WFB_MAX_VARIANTS];
    off_t expected_size[BUSTER_WFB_MAX_VARIANTS];
    bool placeholder[BUSTER_WFB_MAX_VARIANTS];
    bool created_by_us[BUSTER_WFB_MAX_VARIANTS];
    bool active_owned[BUSTER_WFB_MAX_VARIANTS];
    char** rewritten_argv[BUSTER_WFB_MAX_VARIANTS];
    char* rewritten_arg[BUSTER_WFB_MAX_VARIANTS];
};

// Canonicalizes `path` read-only via realpath(parent) + basename without mutating any filesystem entry.
// Returns 0 on success, 2 on invalid path syntax, 1 if parent cannot be resolved or buffer is too small.
static int wfb_pair_canon_path(const char* path, const char* context, char* canon_out, size_t canon_cap)
{
    int rc = 0;
    canon_out[0] = '\0';
    const size_t len = strlen(path);
    if (len == 0u || path[len - 1u] == '/')
    {
        fprintf(stderr, "wf_bench: %s: invalid path '%s'\n", context, path);
        rc = 2;
    }
    else
    {
        const char* slash = strrchr(path, '/');
        const char* base = (slash != NULL) ? slash + 1 : path;
        char parent_buf[4096];
        const char* parent = ".";
        if (slash == path)
        {
            parent = "/";
        }
        else if (slash != NULL)
        {
            const size_t plen = (size_t)(slash - path);
            if (plen >= sizeof(parent_buf))
            {
                fprintf(stderr, "wf_bench: %s: parent path too long\n", context);
                rc = 1;
            }
            else
            {
                memcpy(parent_buf, path, plen);
                parent_buf[plen] = '\0';
                parent = parent_buf;
            }
        }
        if (rc == 0 && (base[0] == '\0' || strcmp(base, ".") == 0 || strcmp(base, "..") == 0))
        {
            fprintf(stderr, "wf_bench: %s: invalid file name '%s'\n", context, path);
            rc = 2;
        }
        char canon_parent[4096];
        if (rc == 0 && realpath(parent, canon_parent) == NULL)
        {
            fprintf(stderr, "wf_bench: %s: cannot resolve parent directory of '%s': %s\n", context, path, strerror(errno));
            rc = 1;
        }
        if (rc == 0)
        {
            const int n = (strcmp(canon_parent, "/") == 0) ? snprintf(canon_out, canon_cap, "/%s", base) : snprintf(canon_out, canon_cap, "%s/%s", canon_parent, base);
            if (n <= 0 || (size_t)n >= canon_cap)
            {
                fprintf(stderr, "wf_bench: %s: canonical path too long\n", context);
                rc = 1;
            }
        }
    }
    return rc;
}

// Read-only preflight and canonicalization of one arm's output path before any child runs or --raw is opened.
// In new mode, records `*new_exists_out` rather than aborting immediately so --raw alias checks still see the
// canonical path and inode of an existing target. Never creates, truncates or unlinks any path.
static int wfb_pair_out_resolve(const char* path, WfbOutState state, uint32_t arm, char* canon_out, size_t canon_cap, bool* has_ino, dev_t* dev_out, ino_t* ino_out, bool* new_exists_out)
{
    char ctx[64];
    snprintf(ctx, sizeof(ctx), "--out-state (arm %u)", arm);
    *has_ino = false;
    *dev_out = 0;
    *ino_out = 0;
    *new_exists_out = false;
    int rc = wfb_pair_canon_path(path, ctx, canon_out, canon_cap);
    if (rc == 0)
    {
        struct stat lst;
        const int lrc = lstat(path, &lst);
        if (state == WFB_OUT_NEW)
        {
            if (lrc == 0)
            {
                *new_exists_out = true;
                if (S_ISLNK(lst.st_mode))
                {
                    char resolved[4096];
                    struct stat st;
                    if (realpath(path, resolved) != NULL && stat(path, &st) == 0 && S_ISREG(st.st_mode))
                    {
                        const int rn = snprintf(canon_out, canon_cap, "%s", resolved);
                        if (rn > 0 && (size_t)rn < canon_cap)
                        {
                            *has_ino = true;
                            *dev_out = st.st_dev;
                            *ino_out = st.st_ino;
                        }
                    }
                }
                else if (S_ISREG(lst.st_mode))
                {
                    *has_ino = true;
                    *dev_out = lst.st_dev;
                    *ino_out = lst.st_ino;
                }
            }
            else if (errno != ENOENT)
            {
                fprintf(stderr, "wf_bench: --out-state new: cannot stat '%s' (arm %u): %s\n", path, arm, strerror(errno));
                rc = 1;
            }
        }
        else if (state == WFB_OUT_EXISTING)
        {
            if (lrc == 0)
            {
                if (S_ISLNK(lst.st_mode))
                {
                    char resolved[4096];
                    struct stat st;
                    if (realpath(path, resolved) != NULL && stat(path, &st) == 0 && S_ISREG(st.st_mode))
                    {
                        const int rn = snprintf(canon_out, canon_cap, "%s", resolved);
                        if (rn <= 0 || (size_t)rn >= canon_cap)
                        {
                            fprintf(stderr, "wf_bench: --out-state existing: resolved path too long (arm %u)\n", arm);
                            rc = 1;
                        }
                        else
                        {
                            *has_ino = true;
                            *dev_out = st.st_dev;
                            *ino_out = st.st_ino;
                        }
                    }
                    else
                    {
                        fprintf(stderr, "wf_bench: --out-state existing: refusing dangling or non-regular symlink '%s' (arm %u)\n", path, arm);
                        rc = 2;
                    }
                }
                else if (S_ISREG(lst.st_mode))
                {
                    *has_ino = true;
                    *dev_out = lst.st_dev;
                    *ino_out = lst.st_ino;
                }
                else
                {
                    fprintf(stderr, "wf_bench: --out-state existing: '%s' is not a regular file (arm %u)\n", path, arm);
                    rc = 2;
                }
            }
            else if (errno != ENOENT)
            {
                fprintf(stderr, "wf_bench: --out-state existing: cannot stat '%s' (arm %u): %s\n", path, arm, strerror(errno));
                rc = 1;
            }
        }
    }
    return rc;
}

// Read-only resolution of `--raw` before opening it, so aliasing an arm's output path (by spelling, symlink or hard
// link) is rejected without truncating a refused or benchmark output file. Non-regular targets like /dev/null remain
// allowed; dangling symlinks are refused because fopen("w") would follow them.
static int wfb_pair_raw_resolve(const char* raw_path, char* canon_out, size_t canon_cap, bool* has_ino, dev_t* dev_out, ino_t* ino_out)
{
    *has_ino = false;
    *dev_out = 0;
    *ino_out = 0;
    int rc = wfb_pair_canon_path(raw_path, "--raw", canon_out, canon_cap);
    if (rc == 0)
    {
        struct stat lst;
        const int lrc = lstat(raw_path, &lst);
        if (lrc == 0)
        {
            if (S_ISLNK(lst.st_mode))
            {
                char resolved[4096];
                struct stat st;
                if (realpath(raw_path, resolved) != NULL)
                {
                    const int rn = snprintf(canon_out, canon_cap, "%s", resolved);
                    if (rn <= 0 || (size_t)rn >= canon_cap)
                    {
                        fprintf(stderr, "wf_bench: --raw: resolved path too long\n");
                        rc = 1;
                    }
                    else if (stat(raw_path, &st) == 0 && S_ISREG(st.st_mode))
                    {
                        *has_ino = true;
                        *dev_out = st.st_dev;
                        *ino_out = st.st_ino;
                    }
                }
                else
                {
                    fprintf(stderr, "wf_bench: --raw: refusing dangling symlink '%s'\n", raw_path);
                    rc = 2;
                }
            }
            else if (S_ISREG(lst.st_mode))
            {
                *has_ino = true;
                *dev_out = lst.st_dev;
                *ino_out = lst.st_ino;
            }
        }
        else if (errno != ENOENT)
        {
            fprintf(stderr, "wf_bench: --raw: cannot stat '%s': %s\n", raw_path, strerror(errno));
            rc = 1;
        }
    }
    return rc;
}

// Extracts or substitutes each arm's output path ({out} placeholder or -o PATH / -oPATH), preflights every arm and
// optional `--raw` path read-only (canonicalizing parents, checking --raw and existing-mode inode/path aliases, and
// refusing pre-existing files in new mode without mutating them), and for existing mode pre-creates each arm's output
// and re-checks inode uniqueness. Returns 0 on success, 2 on usage/argument/alias error, 1 on runtime/setup error.
static int wfb_pair_out_setup(WfbPairOut* po, WfbOutState state, const char* dir, const char* raw_path, uint32_t arm_count, char** const* raw_argvs, char*** out_argvs)
{
    int rc = 0;
    memset(po, 0, sizeof(*po));
    po->state = state;
    po->arm_count = arm_count;
    int placeholder_idx[BUSTER_WFB_MAX_VARIANTS];
    size_t arm_argc[BUSTER_WFB_MAX_VARIANTS];
    const char* explicit_paths[BUSTER_WFB_MAX_VARIANTS];
    bool new_exists[BUSTER_WFB_MAX_VARIANTS];
    memset(new_exists, 0, sizeof(new_exists));
    bool need_priv_dir = false;
    // Pass 1: parse all arms read-only before creating any directory or touching any file.
    for (uint32_t a = 0u; rc == 0 && a < arm_count; a += 1u)
    {
        out_argvs[a] = raw_argvs[a];
        placeholder_idx[a] = -1;
        explicit_paths[a] = NULL;
        char* const* argv = raw_argvs[a];
        size_t argc = 0u;
        uint32_t placeholder_count = 0u;
        while (argv[argc] != NULL)
        {
            const char* ph = strstr(argv[argc], "{out}");
            if (ph != NULL)
            {
                placeholder_idx[a] = (int)argc;
                placeholder_count += 1u;
                if (strstr(ph + 5, "{out}") != NULL)
                {
                    placeholder_count += 1u;
                }
            }
            else if (strcmp(argv[argc], "-o") == 0 && argv[argc + 1u] != NULL)
            {
                explicit_paths[a] = argv[argc + 1u];
            }
            else if (strncmp(argv[argc], "-o", 2u) == 0 && argv[argc][2] != '\0')
            {
                explicit_paths[a] = argv[argc] + 2;
            }
            argc += 1u;
        }
        arm_argc[a] = argc;
        if (placeholder_count > 1u)
        {
            fprintf(stderr, "wf_bench: --out-state allows at most one {out} placeholder per arm (arm %u)\n", a);
            rc = 2;
        }
        else if (placeholder_idx[a] >= 0)
        {
            need_priv_dir = true;
        }
        else if (explicit_paths[a] == NULL || explicit_paths[a][0] == '\0')
        {
            fprintf(stderr, "wf_bench: --out-state requires -o PATH or {out} in every arm (missing in arm %u)\n", a);
            rc = 2;
        }
    }
    // Pass 2: allocate a fresh private mkdtemp directory for {out} placeholders and materialize arm paths.
    if (rc == 0 && need_priv_dir)
    {
        const int dn = snprintf(po->priv_dir, sizeof(po->priv_dir), "%s/wf_bench_out-XXXXXX", dir);
        if (dn <= 0 || (size_t)dn >= sizeof(po->priv_dir) || mkdtemp(po->priv_dir) == NULL)
        {
            fprintf(stderr, "wf_bench: --out-state: cannot create private output directory in '%s': %s\n", dir, strerror(errno));
            po->priv_dir[0] = '\0';
            rc = 1;
        }
        else
        {
            po->has_priv_dir = true;
        }
    }
    for (uint32_t a = 0u; rc == 0 && a < arm_count; a += 1u)
    {
        if (placeholder_idx[a] >= 0)
        {
            const int n = snprintf(po->paths[a], sizeof(po->paths[a]), "%s/arm-%02u.o", po->priv_dir, a);
            struct stat st;
            if (n <= 0 || (size_t)n >= sizeof(po->paths[a]))
            {
                fprintf(stderr, "wf_bench: --out-state: output path too long\n");
                rc = 1;
            }
            else if (lstat(po->paths[a], &st) == 0 || errno != ENOENT)
            {
                fprintf(stderr, "wf_bench: --out-state: generated path '%s' is not fresh\n", po->paths[a]);
                rc = 1;
            }
            else
            {
                char* const* argv = raw_argvs[a];
                const char* tok = argv[placeholder_idx[a]];
                const char* at = strstr(tok, "{out}");
                const size_t prefix = (size_t)(at - tok);
                const char* suffix = at + 5;
                const size_t new_len = prefix + strlen(po->paths[a]) + strlen(suffix) + 1u;
                char* sub = (char*)malloc(new_len);
                char** copy = (char**)malloc((arm_argc[a] + 1u) * sizeof(char*));
                if (sub == NULL || copy == NULL)
                {
                    free(sub);
                    free(copy);
                    fprintf(stderr, "wf_bench: --out-state: out of memory\n");
                    rc = 1;
                }
                else
                {
                    snprintf(sub, new_len, "%.*s%s%s", (int)prefix, tok, po->paths[a], suffix);
                    for (size_t i = 0u; i <= arm_argc[a]; i += 1u)
                    {
                        copy[i] = argv[i];
                    }
                    copy[placeholder_idx[a]] = sub;
                    po->rewritten_arg[a] = sub;
                    po->rewritten_argv[a] = copy;
                    po->placeholder[a] = true;
                    out_argvs[a] = copy;
                }
            }
        }
        else
        {
            const int n = snprintf(po->paths[a], sizeof(po->paths[a]), "%s", explicit_paths[a]);
            if (n <= 0 || (size_t)n >= sizeof(po->paths[a]))
            {
                fprintf(stderr, "wf_bench: --out-state: output path too long\n");
                rc = 1;
            }
        }
    }
    // Pass 3: read-only preflight of every arm and --raw alias check before opening --raw or spawning any child.
    for (uint32_t a = 0u; rc == 0 && a < arm_count; a += 1u)
    {
        rc = wfb_pair_out_resolve(po->paths[a], state, a, po->canon_paths[a], sizeof(po->canon_paths[a]), &po->has_ino[a], &po->devs[a], &po->inos[a], &new_exists[a]);
    }
    char raw_canon[4096];
    raw_canon[0] = '\0';
    bool raw_has_ino = false;
    dev_t raw_dev = 0;
    ino_t raw_ino = 0;
    if (rc == 0 && raw_path != NULL && raw_path[0] != '\0')
    {
        rc = wfb_pair_raw_resolve(raw_path, raw_canon, sizeof(raw_canon), &raw_has_ino, &raw_dev, &raw_ino);
        for (uint32_t a = 0u; rc == 0 && a < arm_count; a += 1u)
        {
            const bool same_canon = strcmp(raw_canon, po->canon_paths[a]) == 0;
            const bool same_ino = raw_has_ino && po->has_ino[a] && raw_dev == po->devs[a] && raw_ino == po->inos[a];
            if (same_canon || same_ino)
            {
                fprintf(stderr, "wf_bench: --raw '%s' aliases output of arm %u ('%s')\n", raw_path, a, po->paths[a]);
                rc = 2;
            }
        }
    }
    if (rc == 0 && state == WFB_OUT_NEW)
    {
        for (uint32_t a = 0u; rc == 0 && a < arm_count; a += 1u)
        {
            if (new_exists[a])
            {
                fprintf(stderr, "wf_bench: --out-state new: '%s' already exists before run (arm %u)\n", po->paths[a], a);
                rc = 1;
            }
        }
    }
    if (rc == 0 && state == WFB_OUT_EXISTING)
    {
        for (uint32_t a = 0u; rc == 0 && a < arm_count; a += 1u)
        {
            for (uint32_t b = 0u; rc == 0 && b < a; b += 1u)
            {
                const bool same_canon = strcmp(po->canon_paths[a], po->canon_paths[b]) == 0;
                const bool same_ino = po->has_ino[a] && po->has_ino[b] && po->devs[a] == po->devs[b] && po->inos[a] == po->inos[b];
                if (same_canon || same_ino)
                {
                    fprintf(stderr, "wf_bench: --out-state existing requires a distinct output file per arm (arms %u and %u alias '%s' and '%s')\n",
                            b, a, po->paths[b], po->paths[a]);
                    rc = 2;
                }
            }
        }
    }
    // Pass 4: for existing mode, pre-create every arm's output once, then re-resolve all final output paths and --raw
    // so aliases created during pre-creation (e.g., hard links or symlinks to an initially absent --raw path) are
    // caught before --raw is opened or truncated.
    if (rc == 0 && state == WFB_OUT_EXISTING)
    {
        for (uint32_t a = 0u; rc == 0 && a < arm_count; a += 1u)
        {
            if (po->placeholder[a])
            {
                // Placeholder lives inside our private mkdtemp directory and was verified absent.
                po->created_by_us[a] = true;
            }
            if (!wfb_spawn_wait4(out_argvs[a], NULL))
            {
                fprintf(stderr, "wf_bench: --out-state existing: failed to pre-create '%s' for arm %u\n", po->paths[a], a);
                rc = 1;
            }
            else
            {
                struct stat st;
                if (stat(po->paths[a], &st) != 0 || !S_ISREG(st.st_mode) || st.st_size <= 0)
                {
                    fprintf(stderr, "wf_bench: --out-state existing: pre-created '%s' for arm %u is missing or empty\n", po->paths[a], a);
                    rc = 1;
                }
            }
        }
        for (uint32_t a = 0u; rc == 0 && a < arm_count; a += 1u)
        {
            rc = wfb_pair_out_resolve(po->paths[a], state, a, po->canon_paths[a], sizeof(po->canon_paths[a]), &po->has_ino[a], &po->devs[a], &po->inos[a], &new_exists[a]);
            if (rc == 0)
            {
                struct stat st;
                if (!po->has_ino[a] || stat(po->paths[a], &st) != 0 || !S_ISREG(st.st_mode) || st.st_size <= 0)
                {
                    fprintf(stderr, "wf_bench: --out-state existing: post-creation '%s' for arm %u is missing or empty\n", po->paths[a], a);
                    rc = 1;
                }
                else
                {
                    po->expected_size[a] = st.st_size;
                    po->devs[a] = st.st_dev;
                    po->inos[a] = st.st_ino;
                }
            }
        }
        for (uint32_t a = 0u; rc == 0 && a < arm_count; a += 1u)
        {
            for (uint32_t b = 0u; rc == 0 && b < a; b += 1u)
            {
                const bool same_canon = strcmp(po->canon_paths[a], po->canon_paths[b]) == 0;
                const bool same_ino = po->has_ino[a] && po->has_ino[b] && po->devs[a] == po->devs[b] && po->inos[a] == po->inos[b];
                if (same_canon || same_ino)
                {
                    fprintf(stderr, "wf_bench: --out-state existing: arms %u and %u alias after pre-creation ('%s' and '%s')\n",
                            b, a, po->paths[b], po->paths[a]);
                    rc = 2;
                }
            }
        }
        if (rc == 0 && raw_path != NULL && raw_path[0] != '\0')
        {
            rc = wfb_pair_raw_resolve(raw_path, raw_canon, sizeof(raw_canon), &raw_has_ino, &raw_dev, &raw_ino);
            for (uint32_t a = 0u; rc == 0 && a < arm_count; a += 1u)
            {
                const bool same_canon = strcmp(raw_canon, po->canon_paths[a]) == 0;
                const bool same_ino = raw_has_ino && po->has_ino[a] && raw_dev == po->devs[a] && raw_ino == po->inos[a];
                if (same_canon || same_ino)
                {
                    fprintf(stderr, "wf_bench: --raw '%s' aliases output of arm %u ('%s') after pre-creation\n", raw_path, a, po->paths[a]);
                    rc = 2;
                }
            }
        }
    }
    return rc;
}

static bool wfb_pair_out_before(WfbPairOut* po, uint32_t arm)
{
    bool ok = true;
    if (po->state == WFB_OUT_NEW)
    {
        struct stat st;
        if (lstat(po->paths[arm], &st) == 0 || errno != ENOENT)
        {
            fprintf(stderr, "wf_bench: --out-state new: '%s' exists before run (arm %u)\n", po->paths[arm], arm);
            po->active_owned[arm] = false;
            ok = false;
        }
        else
        {
            // Only {out} paths inside wf_bench's private mkdtemp directory are exclusively controlled by the harness;
            // explicit -o paths are never deleted on child failure because another process could have created them.
            po->active_owned[arm] = po->placeholder[arm];
        }
    }
    else if (po->state == WFB_OUT_EXISTING)
    {
        struct stat st;
        if (stat(po->paths[arm], &st) != 0 || !S_ISREG(st.st_mode) || st.st_size != po->expected_size[arm])
        {
            fprintf(stderr, "wf_bench: --out-state existing: '%s' missing or size mismatch before run (arm %u, want %lld)\n",
                    po->paths[arm], arm, (long long)po->expected_size[arm]);
            ok = false;
        }
    }
    return ok;
}

static bool wfb_pair_out_after(WfbPairOut* po, uint32_t arm)
{
    bool ok = true;
    if (po->state == WFB_OUT_NEW)
    {
        struct stat lst;
        if (lstat(po->paths[arm], &lst) != 0 || !S_ISREG(lst.st_mode) || lst.st_size <= 0)
        {
            fprintf(stderr, "wf_bench: --out-state new: run did not produce regular nonempty '%s' (arm %u)\n", po->paths[arm], arm);
            ok = false;
        }
        else if (unlink(po->paths[arm]) != 0)
        {
            fprintf(stderr, "wf_bench: --out-state new: cannot remove '%s': %s\n", po->paths[arm], strerror(errno));
            ok = false;
        }
        else
        {
            po->active_owned[arm] = false;
        }
    }
    else if (po->state == WFB_OUT_EXISTING)
    {
        struct stat st;
        if (stat(po->paths[arm], &st) != 0 || !S_ISREG(st.st_mode) || st.st_size != po->expected_size[arm])
        {
            fprintf(stderr, "wf_bench: --out-state existing: '%s' size changed after run (arm %u, got %lld want %lld)\n",
                    po->paths[arm], arm, (long long)(stat(po->paths[arm], &st) == 0 ? st.st_size : -1), (long long)po->expected_size[arm]);
            ok = false;
        }
    }
    return ok;
}

static void wfb_pair_out_cleanup(WfbPairOut* po)
{
    for (uint32_t a = 0u; a < po->arm_count; a += 1u)
    {
        if (po->created_by_us[a])
        {
            if (po->paths[a][0] != '\0')
            {
                (void)unlink(po->paths[a]);
            }
            po->created_by_us[a] = false;
        }
        else if (po->active_owned[a])
        {
            struct stat lst;
            if (po->paths[a][0] != '\0' && lstat(po->paths[a], &lst) == 0 && (S_ISREG(lst.st_mode) || S_ISLNK(lst.st_mode)))
            {
                (void)unlink(po->paths[a]);
            }
            po->active_owned[a] = false;
        }
        free(po->rewritten_argv[a]);
        free(po->rewritten_arg[a]);
        po->rewritten_argv[a] = NULL;
        po->rewritten_arg[a] = NULL;
    }
    if (po->has_priv_dir)
    {
        (void)rmdir(po->priv_dir);
        po->has_priv_dir = false;
    }
}

// Opens `--raw` without O_TRUNC, validates the opened descriptor's (st_dev, st_ino) against every arm's current
// output file before truncating a regular log, and wraps it in a stdio FILE*. Returns 0 on success, 2 on alias
// refusal (without truncating the target), or 1 on open/fstat/ftruncate/fdopen error.
static int wfb_pair_open_raw(const char* raw_path, const WfbPairOut* po, FILE** out_file)
{
    int rc = 0;
    *out_file = NULL;
    const int fd = open(raw_path, O_WRONLY | O_CREAT, 0666);
    if (fd < 0)
    {
        perror("open raw");
        rc = 1;
    }
    else
    {
        struct stat raw_st;
        if (fstat(fd, &raw_st) != 0)
        {
            perror("fstat raw");
            rc = 1;
        }
        else if (po->state != WFB_OUT_NONE && S_ISREG(raw_st.st_mode))
        {
            for (uint32_t a = 0u; rc == 0 && a < po->arm_count; a += 1u)
            {
                bool alias = po->has_ino[a] && raw_st.st_dev == po->devs[a] && raw_st.st_ino == po->inos[a];
                if (!alias && po->paths[a][0] != '\0')
                {
                    struct stat out_st;
                    if (stat(po->paths[a], &out_st) == 0 && S_ISREG(out_st.st_mode) &&
                        raw_st.st_dev == out_st.st_dev && raw_st.st_ino == out_st.st_ino)
                    {
                        alias = true;
                    }
                }
                if (alias)
                {
                    fprintf(stderr, "wf_bench: --raw '%s' shares inode with output of arm %u ('%s')\n", raw_path, a, po->paths[a]);
                    rc = 2;
                }
            }
        }
        if (rc == 0 && S_ISREG(raw_st.st_mode) && ftruncate(fd, 0) != 0)
        {
            perror("ftruncate raw");
            rc = 1;
        }
        if (rc == 0)
        {
            FILE* f = fdopen(fd, "w");
            if (f == NULL)
            {
                perror("fdopen raw");
                rc = 1;
            }
            else
            {
                *out_file = f;
            }
        }
        if (rc != 0)
        {
            close(fd);
        }
    }
    return rc;
}

// The summary of --pair: a line a unit with its medians after itself and after another unit, and the ratio of each to
// the first unit's in the same state; with --copies, then a line an arm: the mean of its copies' medians, its ratio to
// the first arm's, each copy's ratio to that mean, and the copies' spread, the base arm's being the run's control. On
// fixed-round runs (not shortened --sweep passes), prints matched 95% confidence intervals separately beside their own
// point estimates: paired-trim (single-file), copy-gmean (between-copy Welch for --copies >= 2) and round-trim
// (paired-round copy geometric-mean trimmed). With --core-cycles, prints whole-core cycles alongside time.
static void wfb_pair_print(const WfbPairConfig* config, const char* const* labels, uint32_t arm_count, const WfbPairSample* samples, uint32_t sample_count,
                           const WfbArmSummary* summary, const WfbArmSummary* cyc_summary, uint32_t unit_count, double sib_pct)
{
    const bool fixed_rounds = config->sweep_receipt == NULL;
    printf("pair | rounds=%d after warm-up round 0 | %d runs of each arm in a row", config->reps, config->repeat);
    if (config->copies > 0)
    {
        printf(" | %d fresh copies of each arm in %s", config->copies, config->copy_dir);
    }
    if (config->out_state == WFB_OUT_NEW)
    {
        printf(" | out=new");
    }
    else if (config->out_state == WFB_OUT_EXISTING)
    {
        printf(" | out=existing");
    }
    if (config->core_cycles)
    {
        printf(" | core-cycles=on");
    }
    if (config->sibling >= 0)
    {
        printf(" | sibling cpu%d busy %.2f%%\n", config->sibling, sib_pct);
    }
    else
    {
        printf(" | no SMT sibling online\n");
    }
    for (uint32_t unit = 0u; unit < unit_count; unit += 1u)
    {
        const WfbArmSummary* arm = &summary[unit];
        char name[96];
        if (config->copies > 0)
        {
            snprintf(name, sizeof(name), "%s copy %u", labels[unit % arm_count], unit / arm_count);
        }
        else
        {
            snprintf(name, sizeof(name), "%s", labels[unit]);
        }
        printf("  %-24s ", name);
        // GB/s follows the state it is computed from: after itself, or after other when no run followed itself.
        const bool gbs_self = arm->self.count > 0u;
        const bool gbs_other = !gbs_self && arm->other.count > 0u;
        wfb_print_state("itself", &arm->self);
        if (config->src_bytes > 0u && gbs_self && arm->self.median_ns > 0.0)
        {
            printf(" %5.3f GB/s", (double)config->src_bytes / arm->self.median_ns);
        }
        printf(" | ");
        wfb_print_state("other", &arm->other);
        if (config->src_bytes > 0u && gbs_other && arm->other.median_ns > 0.0)
        {
            printf(" %5.3f GB/s", (double)config->src_bytes / arm->other.median_ns);
        }
        if (unit > 0u)
        {
            const double sr = wfb_state_ratio(&arm->self, &summary[0].self);
            printf(" | to %s%s: ", labels[0], config->copies > 0 ? " copy 0" : "");
            wfb_print_ratio("itself", sr);
            printf(", ");
            wfb_print_ratio("other", wfb_state_ratio(&arm->other, &summary[0].other));
            if (fixed_rounds && config->copies == 0)
            {
                const WfbRatioCI sci = wfb_pair_ratio_ci_rounds(samples, sample_count, 0u, unit, (uint32_t)config->reps, false);
                wfb_print_ci_stat("paired-trim", &sci);
            }
        }
        printf("\n");
    }
    if (config->core_cycles && cyc_summary != NULL)
    {
        printf("cycles | whole-core cycles (user+kernel+exit on cpu%d)\n", config->cpu);
        for (uint32_t unit = 0u; unit < unit_count; unit += 1u)
        {
            const WfbArmSummary* arm = &cyc_summary[unit];
            double u_med = 0.0;
            double k_med = 0.0;
            wfb_pair_unit_uk_medians(samples, sample_count, unit, &u_med, &k_med);
            char name[96];
            if (config->copies > 0)
            {
                snprintf(name, sizeof(name), "%s copy %u", labels[unit % arm_count], unit / arm_count);
            }
            else
            {
                snprintf(name, sizeof(name), "%s", labels[unit]);
            }
            printf("  %-24s ", name);
            wfb_print_cycles_state("itself", &arm->self);
            printf(" (u=%7.3fM k=%6.3fM)", u_med * 1e-6, k_med * 1e-6);
            if (unit > 0u)
            {
                const double sr = wfb_state_ratio(&arm->self, &cyc_summary[0].self);
                printf(" | to %s%s: ", labels[0], config->copies > 0 ? " copy 0" : "");
                wfb_print_ratio("itself", sr);
                printf(", ");
                wfb_print_ratio("other", wfb_state_ratio(&arm->other, &cyc_summary[0].other));
                if (fixed_rounds && config->copies == 0)
                {
                    const WfbRatioCI sci = wfb_pair_ratio_ci_rounds(samples, sample_count, 0u, unit, (uint32_t)config->reps, true);
                    wfb_print_ci_stat("paired-trim", &sci);
                }
            }
            printf("\n");
        }
    }
    if (config->copies > 0)
    {
        WfbCopySummary copies[BUSTER_WFB_MAX_VARIANTS];
        memset(copies, 0, sizeof(copies));
        wfb_copies_summarize(summary, arm_count, (uint32_t)config->copies, copies);
        printf("copies | each arm: the mean of its %d copies' medians, and its copies' spread (largest after-itself median over the smallest)\n", config->copies);
        for (uint32_t arm = 0u; arm < arm_count; arm += 1u)
        {
            const WfbCopySummary* sum = &copies[arm];
            printf("  %-24s after itself mean=%8.3f ms", labels[arm], sum->self_mean_ns * 1e-6);
            if (config->src_bytes > 0u && sum->self_mean_ns > 0.0)
            {
                printf(" %5.3f GB/s", (double)config->src_bytes / sum->self_mean_ns);
            }
            printf(" | after other mean=%8.3f ms", sum->other_mean_ns * 1e-6);
            if (arm > 0u)
            {
                const double sr = wfb_mean_ratio(sum->self_mean_ns, sum->self_copies, copies[0].self_mean_ns, copies[0].self_copies);
                printf(" | to %s: ", labels[0]);
                wfb_print_ratio("itself", sr);
                printf(", ");
                wfb_print_ratio("other", wfb_mean_ratio(sum->other_mean_ns, sum->other_copies, copies[0].other_mean_ns, copies[0].other_copies));
                if (fixed_rounds)
                {
                    if (config->copies >= 2)
                    {
                        const WfbRatioCI cg = wfb_pair_ratio_ci_copies_welch(summary, arm_count, (uint32_t)config->copies, arm);
                        wfb_print_ci_stat("copy-gmean", &cg);
                    }
                    const WfbRatioCI rt = wfb_pair_ratio_ci_copies_rounds(samples, sample_count, arm_count, (uint32_t)config->copies, arm, (uint32_t)config->reps, false);
                    wfb_print_ci_stat("round-trim", &rt);
                }
            }
            printf(" | copies after itself to %s's mean:", labels[0]);
            for (uint32_t copy = 0u; copy < (uint32_t)config->copies; copy += 1u)
            {
                const WfbArmState* state = &summary[copy * arm_count + arm].self;
                const double ratio = wfb_mean_ratio(state->median_ns, state->count, copies[0].self_mean_ns, copies[0].self_copies);
                if (isfinite(ratio))
                {
                    printf(" %.4f", ratio);
                }
                else
                {
                    printf(" -");
                }
            }
            const double spread = wfb_copy_spread(sum);
            if (isfinite(spread))
            {
                printf(" | spread %.2f%%\n", spread * 100.0);
            }
            else
            {
                printf(" | spread -\n");
            }
        }
        if (config->core_cycles && cyc_summary != NULL)
        {
            WfbCopySummary cyc_copies[BUSTER_WFB_MAX_VARIANTS];
            memset(cyc_copies, 0, sizeof(cyc_copies));
            wfb_copies_summarize(cyc_summary, arm_count, (uint32_t)config->copies, cyc_copies);
            printf("copies-cycles | each arm: mean of %d copies' whole-core cycle medians\n", config->copies);
            for (uint32_t arm = 0u; arm < arm_count; arm += 1u)
            {
                const WfbCopySummary* sum = &cyc_copies[arm];
                printf("  %-24s after itself mean=%8.3fM", labels[arm], sum->self_mean_ns * 1e-6);
                if (arm > 0u)
                {
                    const double sr = wfb_mean_ratio(sum->self_mean_ns, sum->self_copies, cyc_copies[0].self_mean_ns, cyc_copies[0].self_copies);
                    printf(" | to %s: ", labels[0]);
                    wfb_print_ratio("itself", sr);
                    printf(", ");
                    wfb_print_ratio("other", wfb_mean_ratio(sum->other_mean_ns, sum->other_copies, cyc_copies[0].other_mean_ns, cyc_copies[0].other_copies));
                    if (fixed_rounds)
                    {
                        if (config->copies >= 2)
                        {
                            const WfbRatioCI cg = wfb_pair_ratio_ci_copies_welch(cyc_summary, arm_count, (uint32_t)config->copies, arm);
                            wfb_print_ci_stat("copy-gmean", &cg);
                        }
                        const WfbRatioCI rt = wfb_pair_ratio_ci_copies_rounds(samples, sample_count, arm_count, (uint32_t)config->copies, arm, (uint32_t)config->reps, true);
                        wfb_print_ci_stat("round-trim", &rt);
                    }
                }
                const double spread = wfb_copy_spread(sum);
                if (isfinite(spread))
                {
                    printf(" | spread %.2f%%\n", spread * 100.0);
                }
                else
                {
                    printf(" | spread -\n");
                }
            }
        }
        const double control = wfb_copy_spread(&copies[0]);
        if (isfinite(control))
        {
            printf("control | %s's copies spread %.2f%%: a ratio within that of 1 is within what the same bytes read from another file\n", labels[0], control * 100.0);
        }
        else
        {
            printf("control | one copy of each arm: an arm that repeats %s's command is the files' A/A control\n", labels[0]);
        }
    }
}

// Counted second-run values for one metric in --both-orders mode (#7191), indexed as [order][set][arm][round],
// where order 0 is F (A1 B1 B2 A2), order 1 is R (B2 A2 A1 B1), arm 0..3 is A1, B1, B2, A2, and round is 0..rounds-1.
typedef struct WfbBothOrdersMetric WfbBothOrdersMetric;
struct WfbBothOrdersMetric
{
    uint64_t values[BUSTER_WFB_MAX_ORDERS][BUSTER_WFB_MAX_COPIES][BUSTER_WFB_BOTH_ARMS][BUSTER_WFB_MAX_REPS];
};

typedef struct WfbBothOrdersData WfbBothOrdersData;
struct WfbBothOrdersData
{
    uint32_t sets;
    uint32_t rounds;
    bool has_cycles;
    char labels[BUSTER_WFB_BOTH_ARMS][64];
    WfbBothOrdersMetric wall;
    WfbBothOrdersMetric cycles;
    WfbBothOrdersMetric cycles_u;
    WfbBothOrdersMetric cycles_k;
};

typedef struct WfbBothOrdersCI WfbBothOrdersCI;
struct WfbBothOrdersCI
{
    WfbRatioCI files;
    WfbRatioCI rounds;
    bool ok;
};

typedef struct WfbBothOrdersStep WfbBothOrdersStep;
struct WfbBothOrdersStep
{
    uint32_t set;
    uint32_t order;
    uint32_t k0;
    uint32_t arm;
    uint32_t unit;
    uint32_t rep;
    uint32_t pos;
};

static const char* const wfb_both_arm_names[BUSTER_WFB_BOTH_ARMS] = {
    "A1",
    "B1",
    "B2",
    "A2",
};

// Maps raw round (0 = warmup, 1..R = counted rounds) and 0-based slot (0..16*sets-1) in --both-orders mode to the
// scheduled set, order (0=F, 1=R), position k0 within the order, logical arm (0=A1, 1=B1, 2=B2, 3=A2), unit
// (set*4 + arm), repetition (0=other, 1=self), and chronological paired position pos = 8*set + 4*(order XOR (r%2)) + k0.
static WfbBothOrdersStep wfb_both_orders_step(uint32_t raw_round, uint32_t slot)
{
    const uint32_t set = slot / 16u;
    const uint32_t in_set = slot % 16u;
    const uint32_t half = in_set / 8u;
    const uint32_t parity = (raw_round > 0u) ? ((raw_round - 1u) & 1u) : 0u;
    const uint32_t order = half ^ parity;
    const uint32_t in_order = in_set % 8u;
    const uint32_t k0 = in_order / 2u;
    const uint32_t rep = in_order & 1u;
    const uint32_t arm = (order == 0u) ? k0 : ((k0 + 2u) & 3u);
    const WfbBothOrdersStep step = {
        .set = set,
        .order = order,
        .k0 = k0,
        .arm = arm,
        .unit = set * (uint32_t)BUSTER_WFB_BOTH_ARMS + arm,
        .rep = rep,
        .pos = slot / 2u,
    };
    return step;
}

static bool wfb_argv_equal(char* const* a, char* const* b)
{
    size_t i = 0u;
    bool equal = a != NULL && b != NULL;
    while (equal && a[i] != NULL && b[i] != NULL)
    {
        equal = strcmp(a[i], b[i]) == 0;
        i += 1u;
    }
    if (equal)
    {
        equal = a[i] == NULL && b[i] == NULL;
    }
    return equal;
}

static bool wfb_both_orders_validate_args(int nv, const char* const* var_label, char** const* var_argv, const WfbPairConfig* config)
{
    bool ok = false;
    if (config->sweep_receipt != NULL)
    {
        fprintf(stderr, "wf_bench: --both-orders cannot be used with --sweep-receipt\n");
    }
    else if (config->repeat != 2)
    {
        fprintf(stderr, "wf_bench: --both-orders requires --repeat 2, got %d\n", config->repeat);
    }
    else if (config->copies < BUSTER_WFB_BOTH_MIN_SETS || config->copies > BUSTER_WFB_MAX_COPIES)
    {
        fprintf(stderr, "wf_bench: --both-orders requires --copies N from %d to %d (sets of 4 files, at most %d files), got %d\n",
                BUSTER_WFB_BOTH_MIN_SETS, BUSTER_WFB_MAX_COPIES, BUSTER_WFB_MAX_UNITS, config->copies);
    }
    else if (config->reps < BUSTER_WFB_BOTH_MIN_ROUNDS || config->reps > BUSTER_WFB_MAX_REPS)
    {
        fprintf(stderr, "wf_bench: --both-orders requires --reps R from %d to %d, got %d\n",
                BUSTER_WFB_BOTH_MIN_ROUNDS, BUSTER_WFB_MAX_REPS, config->reps);
    }
    else if (nv != BUSTER_WFB_BOTH_ARMS)
    {
        fprintf(stderr, "wf_bench: --both-orders requires exactly 4 arms (A1 B1 B2 A2), got %d\n", nv);
    }
    else
    {
        bool cmds_ok = true;
        for (int v = 0; cmds_ok && v < BUSTER_WFB_BOTH_ARMS; v += 1)
        {
            if (var_label[v] == NULL || strcmp(var_label[v], wfb_both_arm_names[v]) != 0)
            {
                fprintf(stderr, "wf_bench: --both-orders requires arm %d to be named '%s' (exact A1 B1 B2 A2 order), got '%s'\n",
                        v, wfb_both_arm_names[v], var_label[v] != NULL ? var_label[v] : "");
                cmds_ok = false;
            }
            else if (var_argv[v][0] == NULL)
            {
                fprintf(stderr, "wf_bench: --both-orders: empty command for arm %s\n", wfb_both_arm_names[v]);
                cmds_ok = false;
            }
        }
        if (cmds_ok)
        {
            const bool a_match = wfb_argv_equal(var_argv[0], var_argv[3]);
            const bool b_match = wfb_argv_equal(var_argv[1], var_argv[2]);
            if (!a_match && !b_match)
            {
                fprintf(stderr, "wf_bench: --both-orders requires A1==A2 and B1==B2 on original full commands\n");
            }
            else if (!a_match)
            {
                fprintf(stderr, "wf_bench: --both-orders requires A1 and A2 to run the exact same command\n");
            }
            else if (!b_match)
            {
                fprintf(stderr, "wf_bench: --both-orders requires B1 and B2 to run the exact same command\n");
            }
            else
            {
                ok = true;
            }
        }
    }
    return ok;
}

static double wfb_both_orders_contrast(double a1, double b1, double b2, double a2)
{
    const double result = 0.5 * (log(b1) + log(b2) - log(a1) - log(a2));
    return result;
}

static double wfb_median_u64_exact(const uint64_t* values, uint32_t count)
{
    double med = NAN;
    if (count > 0u && count <= (uint32_t)BUSTER_WFB_MAX_REPS)
    {
        uint64_t sorted[BUSTER_WFB_MAX_REPS];
        memcpy(sorted, values, (size_t)count * sizeof(uint64_t));
        qsort(sorted, (size_t)count, sizeof(uint64_t), wfb_cmp_u64);
        const uint32_t mid = count / 2u;
        med = (count % 2u == 1u) ? (double)sorted[mid] : 0.5 * ((double)sorted[mid - 1u] + (double)sorted[mid]);
    }
    return med;
}

// Per-set median contrasts (set_y[0..sets-1]) and per-round mean contrasts (round_y[0..rounds-1]) for one order's
// counted second-run matrix values[set][arm][round].
static bool wfb_both_orders_order_contrasts(const uint64_t values[BUSTER_WFB_MAX_COPIES][BUSTER_WFB_BOTH_ARMS][BUSTER_WFB_MAX_REPS],
                                            uint32_t sets, uint32_t rounds, double set_y[BUSTER_WFB_MAX_COPIES], double round_y[BUSTER_WFB_MAX_REPS])
{
    bool ok = sets >= (uint32_t)BUSTER_WFB_BOTH_MIN_SETS && sets <= (uint32_t)BUSTER_WFB_MAX_COPIES &&
              rounds >= (uint32_t)BUSTER_WFB_BOTH_MIN_ROUNDS && rounds <= (uint32_t)BUSTER_WFB_MAX_REPS;
    for (uint32_t i = 0u; ok && i < sets; i += 1u)
    {
        double med[BUSTER_WFB_BOTH_ARMS];
        for (uint32_t f = 0u; ok && f < (uint32_t)BUSTER_WFB_BOTH_ARMS; f += 1u)
        {
            for (uint32_t r = 0u; ok && r < rounds; r += 1u)
            {
                ok = values[i][f][r] > 0u;
            }
            if (ok)
            {
                med[f] = wfb_median_u64_exact(values[i][f], rounds);
                ok = isfinite(med[f]) && med[f] > 0.0;
            }
        }
        if (ok)
        {
            set_y[i] = wfb_both_orders_contrast(med[0], med[1], med[2], med[3]);
            ok = isfinite(set_y[i]);
        }
    }
    for (uint32_t r = 0u; ok && r < rounds; r += 1u)
    {
        double sum = 0.0;
        for (uint32_t i = 0u; i < sets; i += 1u)
        {
            sum += wfb_both_orders_contrast((double)values[i][0][r], (double)values[i][1][r], (double)values[i][2][r], (double)values[i][3][r]);
        }
        round_y[r] = sum / (double)sets;
        ok = isfinite(round_y[r]);
    }
    return ok;
}

// One-sample 95% Student-t interval over the n set contrasts z[0..sets-1] with df = sets - 1.
static WfbRatioCI wfb_both_orders_files_ci(const double* z, uint32_t sets)
{
    WfbRatioCI ci = { .ratio = NAN, .low = NAN, .high = NAN, .ok = false };
    if (sets >= (uint32_t)BUSTER_WFB_BOTH_MIN_SETS)
    {
        double sum = 0.0;
        for (uint32_t i = 0u; i < sets; i += 1u)
        {
            sum += z[i];
        }
        const double zbar = sum / (double)sets;
        double ss = 0.0;
        for (uint32_t i = 0u; i < sets; i += 1u)
        {
            const double diff = z[i] - zbar;
            ss += diff * diff;
        }
        const double se = sqrt(ss / ((double)sets * (double)(sets - 1u)));
        const double radius = wfb_student_t975((double)(sets - 1u)) * se;
        ci.ratio = exp(zbar);
        ci.low = exp(zbar - radius);
        ci.high = exp(zbar + radius);
        ci.ok = isfinite(ci.ratio) && isfinite(ci.low) && isfinite(ci.high);
    }
    return ci;
}

// Combined two-order B/A estimator (equal weight on F and R): between-files Student-t over the n sets (df = n - 1)
// and between-rounds 20% trimmed Student-t over the R counted rounds (wfb_trimmed_log_ci).
static WfbBothOrdersCI wfb_both_orders_estimate_metric(const WfbBothOrdersMetric* metric, uint32_t sets, uint32_t rounds)
{
    WfbBothOrdersCI res;
    memset(&res, 0, sizeof(res));
    res.files = (WfbRatioCI){ .ratio = NAN, .low = NAN, .high = NAN, .ok = false };
    res.rounds = (WfbRatioCI){ .ratio = NAN, .low = NAN, .high = NAN, .ok = false };
    double set_f[BUSTER_WFB_MAX_COPIES];
    double set_r[BUSTER_WFB_MAX_COPIES];
    double round_f[BUSTER_WFB_MAX_REPS];
    double round_r[BUSTER_WFB_MAX_REPS];
    if (wfb_both_orders_order_contrasts(metric->values[0], sets, rounds, set_f, round_f) &&
        wfb_both_orders_order_contrasts(metric->values[1], sets, rounds, set_r, round_r))
    {
        double z[BUSTER_WFB_MAX_COPIES];
        for (uint32_t i = 0u; i < sets; i += 1u)
        {
            z[i] = 0.5 * (set_f[i] + set_r[i]);
        }
        double d[BUSTER_WFB_MAX_REPS];
        for (uint32_t r = 0u; r < rounds; r += 1u)
        {
            d[r] = 0.5 * (round_f[r] + round_r[r]);
        }
        res.files = wfb_both_orders_files_ci(z, sets);
        res.rounds = wfb_trimmed_log_ci(d, rounds);
        res.ok = res.files.ok && res.rounds.ok;
    }
    return res;
}

static int wfb_format_both_orders_first(char* out, size_t cap, uint32_t set, uint32_t arm, const char* label, const WfbRun* run)
{
    int length = snprintf(out, cap, "first order=initial set=%u arm=%s label=%s wall_ns=%llu faults=%ld rss_kb=%ld",
                          set, wfb_both_arm_names[arm], label, (unsigned long long)run->wall_ns, run->faults, run->maxrss_kb);
    if (run->has_cycles && length > 0 && (size_t)length < cap)
    {
        length += snprintf(out + length, cap - (size_t)length, " cycles=%llu cycles_u=%llu cycles_k=%llu",
                           (unsigned long long)run->cycles, (unsigned long long)run->cycles_u, (unsigned long long)run->cycles_k);
    }
    return length;
}

static int wfb_format_both_orders_sample(char* out, size_t cap, const char* kind, uint32_t round, uint32_t slot, const WfbBothOrdersStep* step,
                                         const char* label, uint32_t prev_set, uint32_t prev_arm, const char* prev_label, bool self, const WfbRun* run)
{
    const char order_ch = (step->order == 0u) ? 'F' : 'R';
    int length = snprintf(out, cap, "%s round=%u order=%c set=%u slot=%u arm=%s label=%s prev_set=%u prev_arm=%s prev=%s state=%s wall_ns=%llu faults=%ld rss_kb=%ld",
                          kind, round, order_ch, step->set, slot, wfb_both_arm_names[step->arm], label, prev_set, wfb_both_arm_names[prev_arm], prev_label,
                          self ? "self" : "other", (unsigned long long)run->wall_ns, run->faults, run->maxrss_kb);
    if (run->has_cycles && length > 0 && (size_t)length < cap)
    {
        length += snprintf(out + length, cap - (size_t)length, " cycles=%llu cycles_u=%llu cycles_k=%llu",
                           (unsigned long long)run->cycles, (unsigned long long)run->cycles_u, (unsigned long long)run->cycles_k);
    }
    return length;
}

static bool wfb_parse_u64_exact(const char* s, uint64_t* out)
{
    bool ok = s != NULL && s[0] >= '0' && s[0] <= '9';
    if (ok)
    {
        for (size_t i = 0u; ok && s[i] != '\0'; i += 1u)
        {
            ok = s[i] >= '0' && s[i] <= '9';
        }
        if (ok)
        {
            char* end = NULL;
            errno = 0;
            const unsigned long long v = strtoull(s, &end, 10);
            ok = errno == 0 && end != s && *end == '\0';
            if (ok)
            {
                *out = (uint64_t)v;
            }
        }
    }
    return ok;
}

static bool wfb_parse_u32_exact(const char* s, uint32_t* out)
{
    uint64_t v = 0u;
    const bool ok = wfb_parse_u64_exact(s, &v) && v <= (uint64_t)UINT32_MAX;
    if (ok)
    {
        *out = (uint32_t)v;
    }
    return ok;
}

static bool wfb_parse_nonneg_long_exact(const char* s, long* out)
{
    uint64_t v = 0u;
    const bool ok = wfb_parse_u64_exact(s, &v) && v <= (uint64_t)LONG_MAX;
    if (ok)
    {
        *out = (long)v;
    }
    return ok;
}

static bool wfb_parse_kv(const char* tok, const char* key, const char** val_out)
{
    const size_t klen = strlen(key);
    const bool ok = tok != NULL && strncmp(tok, key, klen) == 0 && tok[klen] == '=' && tok[klen + 1u] != '\0';
    if (ok)
    {
        *val_out = tok + klen + 1u;
    }
    return ok;
}

static bool wfb_parse_arm_name(const char* s, uint32_t* out)
{
    bool ok = false;
    for (uint32_t a = 0u; !ok && a < (uint32_t)BUSTER_WFB_BOTH_ARMS; a += 1u)
    {
        if (strcmp(s, wfb_both_arm_names[a]) == 0)
        {
            *out = a;
            ok = true;
        }
    }
    return ok;
}

// Splits one raw line on single ASCII spaces, clearing `toks` first so stale pointers from prior lines cannot persist.
// Rejects empty lines, tabs, CR, leading/trailing/consecutive spaces, control/non-ASCII characters, or extra tokens.
static int wfb_split_spaces(char* line, char** toks, int max_toks)
{
    memset(toks, 0, (size_t)max_toks * sizeof(char*));
    int count = -1;
    const size_t len = strlen(line);
    bool valid = len > 0u && line[0] != ' ' && line[len - 1u] != ' ';
    int n = 0;
    size_t i = 0u;
    while (valid && i < len)
    {
        if (n >= max_toks)
        {
            valid = false;
        }
        else
        {
            toks[n] = line + i;
            n += 1;
            while (valid && i < len && line[i] != ' ')
            {
                const unsigned char ch = (unsigned char)line[i];
                valid = ch > 0x20u && ch < 0x7fu;
                i += 1u;
            }
            if (valid && i < len)
            {
                line[i] = '\0';
                i += 1u;
                valid = i < len && line[i] != ' ';
            }
        }
    }
    if (valid)
    {
        count = n;
    }
    return count;
}

// Reads one newline-terminated raw line byte by byte so embedded NUL bytes (and any hidden bytes following them),
// overlong lines, and non-newline-terminated final lines/footers are all rejected.
static bool wfb_both_orders_read_line(FILE* f, char* buf, size_t cap, uint32_t* line_no, bool* eof_out, char* err, size_t err_cap)
{
    bool ok = true;
    *eof_out = false;
    buf[0] = '\0';
    int ch = fgetc(f);
    if (ch == EOF)
    {
        if (ferror(f))
        {
            snprintf(err, err_cap, "I/O error reading raw file after line %u", *line_no);
            ok = false;
        }
        else
        {
            *eof_out = true;
        }
    }
    else
    {
        *line_no += 1u;
        size_t len = 0u;
        bool saw_nl = false;
        bool saw_nul = false;
        bool too_long = false;
        while (ch != EOF)
        {
            if (ch == '\0')
            {
                saw_nul = true;
            }
            else if (ch == '\n')
            {
                saw_nl = true;
                break;
            }
            else if (len + 1u < cap)
            {
                buf[len] = (char)ch;
                len += 1u;
            }
            else
            {
                too_long = true;
            }
            ch = fgetc(f);
        }
        buf[len] = '\0';
        if (ferror(f))
        {
            snprintf(err, err_cap, "I/O error reading line %u", *line_no);
            ok = false;
        }
        else if (saw_nul)
        {
            snprintf(err, err_cap, "line %u: embedded NUL byte in raw file", *line_no);
            ok = false;
        }
        else if (too_long)
        {
            snprintf(err, err_cap, "line %u: line exceeds %zu bytes", *line_no, cap - 1u);
            ok = false;
        }
        else if (!saw_nl)
        {
            snprintf(err, err_cap, "line %u: missing trailing newline", *line_no);
            ok = false;
        }
    }
    return ok;
}

// Bounds-checked parser for trailing run metrics: wall_ns, faults, rss_kb and (when has_cycles) cycles, cycles_u,
// cycles_k with cycles > 0 and cycles_u + cycles_k == cycles. Checks token count before indexing any metric field.
static bool wfb_parse_run_metrics(char* const* toks, int nt, int base_idx, bool has_cycles,
                                  uint64_t* wall_out, uint64_t* cyc_out, uint64_t* u_out, uint64_t* k_out)
{
    const int need = base_idx + (has_cycles ? 6 : 3);
    bool ok = base_idx >= 0 && nt == need;
    if (ok)
    {
        const char* v_wall = NULL;
        const char* v_flt = NULL;
        const char* v_rss = NULL;
        uint64_t wall_ns = 0u;
        long faults = 0;
        long rss_kb = 0;
        ok = wfb_parse_kv(toks[base_idx], "wall_ns", &v_wall) && wfb_parse_u64_exact(v_wall, &wall_ns) && wall_ns > 0u &&
             wfb_parse_kv(toks[base_idx + 1], "faults", &v_flt) && wfb_parse_nonneg_long_exact(v_flt, &faults) &&
             wfb_parse_kv(toks[base_idx + 2], "rss_kb", &v_rss) && wfb_parse_nonneg_long_exact(v_rss, &rss_kb);
        uint64_t cyc = 0u;
        uint64_t cyc_u = 0u;
        uint64_t cyc_k = 0u;
        if (ok && has_cycles)
        {
            const char* v_c = NULL;
            const char* v_u = NULL;
            const char* v_k = NULL;
            ok = wfb_parse_kv(toks[base_idx + 3], "cycles", &v_c) && wfb_parse_kv(toks[base_idx + 4], "cycles_u", &v_u) &&
                 wfb_parse_kv(toks[base_idx + 5], "cycles_k", &v_k) && wfb_parse_u64_exact(v_c, &cyc) &&
                 wfb_parse_u64_exact(v_u, &cyc_u) && wfb_parse_u64_exact(v_k, &cyc_k) && cyc > 0u && cyc_u <= cyc && (cyc - cyc_u) == cyc_k;
        }
        if (ok)
        {
            *wall_out = wall_ns;
            *cyc_out = cyc;
            *u_out = cyc_u;
            *k_out = cyc_k;
        }
    }
    return ok;
}

// Strictly parses and validates a --both-orders raw stream line by line: header (requiring exact canonical A1 B1 B2 A2
// labels), 4*sets first lines (order=initial), 16*sets warmup lines (round 0), rounds*16*sets sample lines in exact
// alternating F/R order with verified predecessor and self/other state, and the closing both-orders-end footer at EOF.
// Populates `data` with counted second-run values only.
static bool wfb_both_orders_read_raw_stream(FILE* f, uint32_t want_sets, uint32_t want_rounds, bool require_cycles,
                                            WfbBothOrdersData* data, char* err, size_t err_cap)
{
    bool ok = true;
    memset(data, 0, sizeof(*data));
    err[0] = '\0';
    char line[1024];
    char* toks[24];
    memset(toks, 0, sizeof(toks));
    uint32_t line_no = 0u;
    bool eof = false;

    // 1. Header line.
    ok = wfb_both_orders_read_line(f, line, sizeof(line), &line_no, &eof, err, err_cap);
    if (ok && eof)
    {
        snprintf(err, err_cap, "empty raw file: missing both-orders header");
        ok = false;
    }
    if (ok)
    {
        const int nt = wfb_split_spaces(line, toks, 24);
        const char* v_sets = NULL;
        const char* v_rounds = NULL;
        const char* v_rep = NULL;
        const char* v_cyc = NULL;
        const char* v_lbl[BUSTER_WFB_BOTH_ARMS] = { NULL, NULL, NULL, NULL };
        uint32_t sets = 0u;
        uint32_t rounds = 0u;
        uint32_t rep = 0u;
        uint32_t cyc_flag = 0u;
        const bool hdr_ok = nt == 9 && strcmp(toks[0], "both-orders") == 0 &&
                            wfb_parse_kv(toks[1], "sets", &v_sets) && wfb_parse_u32_exact(v_sets, &sets) &&
                            wfb_parse_kv(toks[2], "rounds", &v_rounds) && wfb_parse_u32_exact(v_rounds, &rounds) &&
                            wfb_parse_kv(toks[3], "repeat", &v_rep) && wfb_parse_u32_exact(v_rep, &rep) &&
                            wfb_parse_kv(toks[4], "core_cycles", &v_cyc) && wfb_parse_u32_exact(v_cyc, &cyc_flag) &&
                            wfb_parse_kv(toks[5], "a1", &v_lbl[0]) && strcmp(v_lbl[0], wfb_both_arm_names[0]) == 0 &&
                            wfb_parse_kv(toks[6], "b1", &v_lbl[1]) && strcmp(v_lbl[1], wfb_both_arm_names[1]) == 0 &&
                            wfb_parse_kv(toks[7], "b2", &v_lbl[2]) && strcmp(v_lbl[2], wfb_both_arm_names[2]) == 0 &&
                            wfb_parse_kv(toks[8], "a2", &v_lbl[3]) && strcmp(v_lbl[3], wfb_both_arm_names[3]) == 0 &&
                            rep == 2u && (cyc_flag == 0u || cyc_flag == 1u) &&
                            sets >= (uint32_t)BUSTER_WFB_BOTH_MIN_SETS && sets <= (uint32_t)BUSTER_WFB_MAX_COPIES &&
                            rounds >= (uint32_t)BUSTER_WFB_BOTH_MIN_ROUNDS && rounds <= (uint32_t)BUSTER_WFB_MAX_REPS;
        if (!hdr_ok)
        {
            snprintf(err, err_cap, "line %u: invalid or mislabeled both-orders header", line_no);
            ok = false;
        }
        else if (want_sets != 0u && sets != want_sets)
        {
            snprintf(err, err_cap, "line %u: header declares sets=%u, expected %u", line_no, sets, want_sets);
            ok = false;
        }
        else if (want_rounds != 0u && rounds != want_rounds)
        {
            snprintf(err, err_cap, "line %u: header declares rounds=%u, expected %u", line_no, rounds, want_rounds);
            ok = false;
        }
        else if (require_cycles && cyc_flag == 0u)
        {
            snprintf(err, err_cap, "line %u: raw file has core_cycles=0, but --core-cycles was requested", line_no);
            ok = false;
        }
        else
        {
            data->sets = sets;
            data->rounds = rounds;
            data->has_cycles = cyc_flag == 1u;
            for (uint32_t a = 0u; a < (uint32_t)BUSTER_WFB_BOTH_ARMS; a += 1u)
            {
                snprintf(data->labels[a], sizeof(data->labels[a]), "%s", wfb_both_arm_names[a]);
            }
        }
    }

    // 2. Initial untimed `first` lines: 4*sets lines, one per file in set then arm order, each with order=initial.
    const uint32_t sets = data->sets;
    const uint32_t rounds = data->rounds;
    const bool has_cycles = data->has_cycles;
    uint32_t prev_set = 0u;
    uint32_t prev_arm = 0u;
    const uint32_t first_count = sets * (uint32_t)BUSTER_WFB_BOTH_ARMS;
    const int want_first_toks = has_cycles ? 11 : 8;
    for (uint32_t u = 0u; ok && u < first_count; u += 1u)
    {
        const uint32_t exp_set = u / (uint32_t)BUSTER_WFB_BOTH_ARMS;
        const uint32_t exp_arm = u % (uint32_t)BUSTER_WFB_BOTH_ARMS;
        ok = wfb_both_orders_read_line(f, line, sizeof(line), &line_no, &eof, err, err_cap);
        if (ok && eof)
        {
            snprintf(err, err_cap, "truncated raw file: missing first line for set=%u arm=%s", exp_set, wfb_both_arm_names[exp_arm]);
            ok = false;
        }
        if (ok)
        {
            const int nt = wfb_split_spaces(line, toks, 24);
            const char* v_ord = NULL;
            const char* v_set = NULL;
            const char* v_arm = NULL;
            const char* v_lbl = NULL;
            uint32_t got_set = 0u;
            uint32_t got_arm = 0u;
            uint64_t wall_ns = 0u;
            uint64_t cyc = 0u;
            uint64_t cyc_u = 0u;
            uint64_t cyc_k = 0u;
            const bool first_ok = nt == want_first_toks && strcmp(toks[0], "first") == 0 &&
                                  wfb_parse_kv(toks[1], "order", &v_ord) && strcmp(v_ord, "initial") == 0 &&
                                  wfb_parse_kv(toks[2], "set", &v_set) && wfb_parse_u32_exact(v_set, &got_set) && got_set == exp_set &&
                                  wfb_parse_kv(toks[3], "arm", &v_arm) && wfb_parse_arm_name(v_arm, &got_arm) && got_arm == exp_arm &&
                                  wfb_parse_kv(toks[4], "label", &v_lbl) && strcmp(v_lbl, data->labels[exp_arm]) == 0 &&
                                  wfb_parse_run_metrics(toks, nt, 5, has_cycles, &wall_ns, &cyc, &cyc_u, &cyc_k);
            if (!first_ok)
            {
                snprintf(err, err_cap, "line %u: malformed or misplaced first line (expected order=initial set=%u arm=%s)",
                         line_no, exp_set, wfb_both_arm_names[exp_arm]);
                ok = false;
            }
            else
            {
                prev_set = exp_set;
                prev_arm = exp_arm;
            }
        }
    }

    // 3. Warmup (round 0) and counted rounds (1..rounds), 16*sets runs per round.
    const uint32_t round_runs = sets * 16u;
    const int want_sample_toks = has_cycles ? 17 : 14;
    for (uint32_t raw_r = 0u; ok && raw_r <= rounds; raw_r += 1u)
    {
        const char* const exp_kind = (raw_r == 0u) ? "warmup" : "sample";
        for (uint32_t slot = 0u; ok && slot < round_runs; slot += 1u)
        {
            const WfbBothOrdersStep step = wfb_both_orders_step(raw_r, slot);
            const char exp_order = (step.order == 0u) ? 'F' : 'R';
            const char* const exp_state = (step.rep == 1u) ? "self" : "other";
            ok = wfb_both_orders_read_line(f, line, sizeof(line), &line_no, &eof, err, err_cap);
            if (ok && eof)
            {
                snprintf(err, err_cap, "truncated raw file: missing %s round=%u slot=%u (order=%c set=%u arm=%s, declared rounds=%u)",
                         exp_kind, raw_r, slot, exp_order, step.set, wfb_both_arm_names[step.arm], rounds);
                ok = false;
            }
            if (ok)
            {
                const int nt = wfb_split_spaces(line, toks, 24);
                const char* v_round = NULL;
                const char* v_order = NULL;
                const char* v_set = NULL;
                const char* v_slot = NULL;
                const char* v_arm = NULL;
                const char* v_lbl = NULL;
                const char* v_pset = NULL;
                const char* v_parm = NULL;
                const char* v_plbl = NULL;
                const char* v_state = NULL;
                uint32_t got_round = 0u;
                uint32_t got_set = 0u;
                uint32_t got_slot = 0u;
                uint32_t got_arm = 0u;
                uint32_t got_pset = 0u;
                uint32_t got_parm = 0u;
                uint64_t wall_ns = 0u;
                uint64_t cyc = 0u;
                uint64_t cyc_u = 0u;
                uint64_t cyc_k = 0u;
                const bool pred_self = prev_set == step.set && prev_arm == step.arm;
                const bool row_ok = nt == want_sample_toks && strcmp(toks[0], exp_kind) == 0 &&
                                    wfb_parse_kv(toks[1], "round", &v_round) && wfb_parse_u32_exact(v_round, &got_round) && got_round == raw_r &&
                                    wfb_parse_kv(toks[2], "order", &v_order) && v_order[0] == exp_order && v_order[1] == '\0' &&
                                    wfb_parse_kv(toks[3], "set", &v_set) && wfb_parse_u32_exact(v_set, &got_set) && got_set == step.set &&
                                    wfb_parse_kv(toks[4], "slot", &v_slot) && wfb_parse_u32_exact(v_slot, &got_slot) && got_slot == slot &&
                                    wfb_parse_kv(toks[5], "arm", &v_arm) && wfb_parse_arm_name(v_arm, &got_arm) && got_arm == step.arm &&
                                    wfb_parse_kv(toks[6], "label", &v_lbl) && strcmp(v_lbl, data->labels[step.arm]) == 0 &&
                                    wfb_parse_kv(toks[7], "prev_set", &v_pset) && wfb_parse_u32_exact(v_pset, &got_pset) && got_pset == prev_set &&
                                    wfb_parse_kv(toks[8], "prev_arm", &v_parm) && wfb_parse_arm_name(v_parm, &got_parm) && got_parm == prev_arm &&
                                    wfb_parse_kv(toks[9], "prev", &v_plbl) && strcmp(v_plbl, data->labels[prev_arm]) == 0 &&
                                    wfb_parse_kv(toks[10], "state", &v_state) && strcmp(v_state, exp_state) == 0 && pred_self == (step.rep == 1u) &&
                                    wfb_parse_run_metrics(toks, nt, 11, has_cycles, &wall_ns, &cyc, &cyc_u, &cyc_k);
                if (!row_ok)
                {
                    if (nt > 0 && strcmp(toks[0], "both-orders-end") == 0)
                    {
                        snprintf(err, err_cap, "line %u: incomplete rounds (reached both-orders-end before %s round=%u slot=%u, declared rounds=%u)",
                                 line_no, exp_kind, raw_r, slot, rounds);
                    }
                    else
                    {
                        snprintf(err, err_cap, "line %u: invalid, missing, duplicate or misplaced %s (expected round=%u order=%c set=%u slot=%u arm=%s prev_set=%u prev_arm=%s state=%s)",
                                 line_no, exp_kind, raw_r, exp_order, step.set, slot, wfb_both_arm_names[step.arm], prev_set, wfb_both_arm_names[prev_arm], exp_state);
                    }
                    ok = false;
                }
                else
                {
                    if (raw_r > 0u && step.rep == 1u)
                    {
                        const uint32_t r0 = raw_r - 1u;
                        data->wall.values[step.order][step.set][step.arm][r0] = wall_ns;
                        if (has_cycles)
                        {
                            data->cycles.values[step.order][step.set][step.arm][r0] = cyc;
                            data->cycles_u.values[step.order][step.set][step.arm][r0] = cyc_u;
                            data->cycles_k.values[step.order][step.set][step.arm][r0] = cyc_k;
                        }
                    }
                    prev_set = step.set;
                    prev_arm = step.arm;
                }
            }
        }
    }

    // 4. Closing footer line followed immediately by EOF.
    if (ok)
    {
        ok = wfb_both_orders_read_line(f, line, sizeof(line), &line_no, &eof, err, err_cap);
        if (ok && eof)
        {
            snprintf(err, err_cap, "truncated raw file: missing both-orders-end footer after line %u", line_no);
            ok = false;
        }
        if (ok)
        {
            const int nt = wfb_split_spaces(line, toks, 24);
            const char* v_sets = NULL;
            const char* v_rounds = NULL;
            const char* v_warm = NULL;
            const char* v_samp = NULL;
            uint32_t end_sets = 0u;
            uint32_t end_rounds = 0u;
            uint32_t end_warm = 0u;
            uint32_t end_samp = 0u;
            const uint32_t exp_warm = sets * 16u;
            const uint32_t exp_samp = rounds * sets * 16u;
            const bool end_ok = nt == 5 && strcmp(toks[0], "both-orders-end") == 0 &&
                                wfb_parse_kv(toks[1], "sets", &v_sets) && wfb_parse_u32_exact(v_sets, &end_sets) && end_sets == sets &&
                                wfb_parse_kv(toks[2], "rounds", &v_rounds) && wfb_parse_u32_exact(v_rounds, &end_rounds) && end_rounds == rounds &&
                                wfb_parse_kv(toks[3], "warmup", &v_warm) && wfb_parse_u32_exact(v_warm, &end_warm) && end_warm == exp_warm &&
                                wfb_parse_kv(toks[4], "samples", &v_samp) && wfb_parse_u32_exact(v_samp, &end_samp) && end_samp == exp_samp;
            if (!end_ok)
            {
                snprintf(err, err_cap, "line %u: invalid or mismatched both-orders-end footer (expected sets=%u rounds=%u warmup=%u samples=%u)",
                         line_no, sets, rounds, exp_warm, exp_samp);
                ok = false;
            }
        }
    }
    if (ok)
    {
        ok = wfb_both_orders_read_line(f, line, sizeof(line), &line_no, &eof, err, err_cap);
        if (ok && !eof)
        {
            snprintf(err, err_cap, "line %u: unexpected trailing content after both-orders-end footer", line_no);
            ok = false;
        }
    }
    return ok;
}

static bool wfb_both_orders_read_raw_file(const char* path, uint32_t want_sets, uint32_t want_rounds, bool require_cycles,
                                          WfbBothOrdersData* data, char* err, size_t err_cap)
{
    bool ok = false;
    FILE* f = fopen(path, "r");
    if (f == NULL)
    {
        snprintf(err, err_cap, "cannot open '%s': %s", path, strerror(errno));
    }
    else
    {
        ok = wfb_both_orders_read_raw_stream(f, want_sets, want_rounds, require_cycles, data, err, err_cap);
        if (fclose(f) != 0 && ok)
        {
            snprintf(err, err_cap, "error closing '%s': %s", path, strerror(errno));
            ok = false;
        }
    }
    return ok;
}

// Prints one combined B/A comparison per metric (time, and whole-core cycles when present), with each interval's own
// matching point estimate beside its [low, high] bounds. No per-B-arm comparison against the first arm is printed.
static void wfb_both_orders_print(const WfbBothOrdersData* data, const WfbBothOrdersCI* wall_ci, const WfbBothOrdersCI* cyc_ci,
                                  const WfbPairConfig* config, double sib_pct, const char* source_path)
{
    const uint32_t sets = data->sets;
    const uint32_t rounds = data->rounds;
    const uint32_t cut = rounds >= 5u ? rounds / 5u : 0u;
    const uint32_t retained = rounds - 2u * cut;
    const uint32_t files = sets * (uint32_t)BUSTER_WFB_BOTH_ARMS;
    printf("pair | both-orders (F=A1,B1,B2,A2 R=B2,A2,A1,B1) | rounds=%u after warm-up round 0 | sets=%u (%u files) | 2 runs in a row",
           rounds, sets, files);
    if (source_path != NULL)
    {
        printf(" | read-raw=%s", source_path);
    }
    else if (config != NULL)
    {
        printf(" | copy-dir=%s", config->copy_dir);
        if (config->out_state == WFB_OUT_NEW)
        {
            printf(" | out=new");
        }
        else if (config->out_state == WFB_OUT_EXISTING)
        {
            printf(" | out=existing");
        }
    }
    if (data->has_cycles)
    {
        printf(" | core-cycles=on");
    }
    if (source_path == NULL && config != NULL)
    {
        if (config->sibling >= 0)
        {
            printf(" | sibling cpu%d busy %.2f%%", config->sibling, sib_pct);
        }
        else
        {
            printf(" | no SMT sibling online");
        }
    }
    printf("\n");
    const uint64_t src_bytes = (config != NULL) ? config->src_bytes : 0u;
    for (uint32_t arm = 0u; arm < (uint32_t)BUSTER_WFB_BOTH_ARMS; arm += 1u)
    {
        double f_sum = 0.0;
        double r_sum = 0.0;
        double f_min = 0.0;
        double f_max = 0.0;
        double r_min = 0.0;
        double r_max = 0.0;
        for (uint32_t i = 0u; i < sets; i += 1u)
        {
            const double mf = wfb_median_u64_exact(data->wall.values[0][i][arm], rounds);
            const double mr = wfb_median_u64_exact(data->wall.values[1][i][arm], rounds);
            f_sum += mf;
            r_sum += mr;
            f_min = (i == 0u || mf < f_min) ? mf : f_min;
            f_max = (i == 0u || mf > f_max) ? mf : f_max;
            r_min = (i == 0u || mr < r_min) ? mr : r_min;
            r_max = (i == 0u || mr > r_max) ? mr : r_max;
        }
        const double f_mean = f_sum / (double)sets;
        const double r_mean = r_sum / (double)sets;
        const double f_spread = f_min > 0.0 ? (f_max / f_min - 1.0) * 100.0 : NAN;
        const double r_spread = r_min > 0.0 ? (r_max / r_min - 1.0) * 100.0 : NAN;
        printf("  %-24s F mean=%8.3f ms (spread %.2f%%) | R mean=%8.3f ms (spread %.2f%%)",
               wfb_both_arm_names[arm], f_mean * 1e-6, f_spread, r_mean * 1e-6, r_spread);
        if (src_bytes > 0u && f_mean > 0.0 && r_mean > 0.0)
        {
            printf(" | %5.3f GB/s", (double)src_bytes / (0.5 * (f_mean + r_mean)));
        }
        printf("\n");
    }
    printf("both-orders | time   | B/A | between-files %.6f [%.6f, %.6f] (n=%u sets, df=%u) | between-rounds %.6f [%.6f, %.6f] (R=%u rounds, k=%u, df=%u)\n",
           wall_ci->files.ratio, wall_ci->files.low, wall_ci->files.high, sets, sets - 1u,
           wall_ci->rounds.ratio, wall_ci->rounds.low, wall_ci->rounds.high, rounds, cut, retained - 1u);
    if (data->has_cycles && cyc_ci != NULL && cyc_ci->ok)
    {
        for (uint32_t arm = 0u; arm < (uint32_t)BUSTER_WFB_BOTH_ARMS; arm += 1u)
        {
            double f_sum = 0.0;
            double r_sum = 0.0;
            double u_sum = 0.0;
            double k_sum = 0.0;
            for (uint32_t i = 0u; i < sets; i += 1u)
            {
                f_sum += wfb_median_u64_exact(data->cycles.values[0][i][arm], rounds);
                r_sum += wfb_median_u64_exact(data->cycles.values[1][i][arm], rounds);
                u_sum += 0.5 * (wfb_median_u64_exact(data->cycles_u.values[0][i][arm], rounds) + wfb_median_u64_exact(data->cycles_u.values[1][i][arm], rounds));
                k_sum += 0.5 * (wfb_median_u64_exact(data->cycles_k.values[0][i][arm], rounds) + wfb_median_u64_exact(data->cycles_k.values[1][i][arm], rounds));
            }
            printf("  %-24s F mean=%8.3fM | R mean=%8.3fM (u=%7.3fM k=%6.3fM)\n",
                   wfb_both_arm_names[arm], (f_sum / (double)sets) * 1e-6, (r_sum / (double)sets) * 1e-6, (u_sum / (double)sets) * 1e-6, (k_sum / (double)sets) * 1e-6);
        }
        printf("both-orders | cycles | B/A | between-files %.6f [%.6f, %.6f] (n=%u sets, df=%u) | between-rounds %.6f [%.6f, %.6f] (R=%u rounds, k=%u, df=%u)\n",
               cyc_ci->files.ratio, cyc_ci->files.low, cyc_ci->files.high, sets, sets - 1u,
               cyc_ci->rounds.ratio, cyc_ci->rounds.low, cyc_ci->rounds.high, rounds, cut, retained - 1u);
    }
}

static int wfb_both_orders_read_cmd(const char* path, uint32_t want_sets, uint32_t want_rounds, bool require_cycles, uint64_t src_bytes)
{
    int result = 1;
    WfbBothOrdersData* data = (WfbBothOrdersData*)calloc(1u, sizeof(WfbBothOrdersData));
    if (data == NULL)
    {
        fprintf(stderr, "wf_bench: --read-raw: out of memory\n");
    }
    else
    {
        char err[512];
        if (!wfb_both_orders_read_raw_file(path, want_sets, want_rounds, require_cycles, data, err, sizeof(err)))
        {
            fprintf(stderr, "wf_bench: --both-orders --read-raw REJECTED (%s): %s\n", path, err);
        }
        else
        {
            const WfbBothOrdersCI wall_ci = wfb_both_orders_estimate_metric(&data->wall, data->sets, data->rounds);
            WfbBothOrdersCI cyc_ci;
            memset(&cyc_ci, 0, sizeof(cyc_ci));
            if (data->has_cycles)
            {
                cyc_ci = wfb_both_orders_estimate_metric(&data->cycles, data->sets, data->rounds);
            }
            if (!wall_ci.ok || (data->has_cycles && !cyc_ci.ok))
            {
                fprintf(stderr, "wf_bench: --both-orders --read-raw: failed to compute intervals for '%s'\n", path);
            }
            else
            {
                const WfbPairConfig cfg = {
                    .src_bytes = src_bytes,
                    .sibling = -1,
                    .core_cycles = data->has_cycles,
                    .both_orders = true,
                };
                wfb_both_orders_print(data, &wall_ci, data->has_cycles ? &cyc_ci : NULL, &cfg, 0.0, path);
                result = 0;
            }
        }
        free(data);
    }
    return result;
}

// Splits --pair's arguments into arms at each ":::", which becomes the NULL that ends the arm's argv. Returns how many
// arms the arguments hold and keeps the first BUSTER_WFB_MAX_VARIANTS of them: the caller refuses a larger count (#5929).
static int wfb_pair_split(char** groups, int ngroups_args, const char** labels, char*** argvs)
{
    int count = 0;
    int i = 0;
    while (i < ngroups_args)
    {
        int j = i + 1;
        while (j < ngroups_args && strcmp(groups[j], ":::") != 0)
        {
            j += 1;
        }
        groups[j < ngroups_args ? j : ngroups_args] = NULL;
        if (count < BUSTER_WFB_MAX_VARIANTS)
        {
            labels[count] = groups[i];
            argvs[count] = groups + i + 1;
        }
        count += 1;
        i = j + 1;
    }
    return count;
}

#define BUSTER_WFB_STACK_PAD_PREFIX "BUSTER_SWEEP_PAD_"
#define BUSTER_WFB_STACK_PAD_CHUNK 65536u
#define BUSTER_WFB_STACK_PAD_MAX_EXTRA 1024u

// Per-unit environments equalizing the initial Linux stack footprint (argc + envc pointers, and exec_path + argv + envp
// string bytes) when paired mixed-comparison arms have different command lines or path lengths (#445, #7190). Preserves
// every entry of base_envp verbatim, chooses non-colliding pad indices, and splits large deltas below Linux's per-string
// execve limit (MAX_ARG_STRLEN = 131072). When all units already match, every unit keeps base_envp directly.
typedef struct WfbPairEnv WfbPairEnv;
struct WfbPairEnv
{
    char** envps[BUSTER_WFB_MAX_UNITS];
    char** pads[BUSTER_WFB_MAX_UNITS];
    uint32_t pad_counts[BUSTER_WFB_MAX_UNITS];
    uint32_t unit_count;
    bool padded;
};

static void wfb_pair_stack_footprint(const char* exec_path, char* const* argv, char* const* envp, size_t* out_ptrs, size_t* out_bytes)
{
    size_t ptrs = 0u;
    size_t bytes = strlen(exec_path) + 1u;
    for (size_t i = 0u; argv[i] != NULL; i += 1u)
    {
        ptrs += 1u;
        bytes += strlen(argv[i]) + 1u;
    }
    if (envp != NULL)
    {
        for (size_t i = 0u; envp[i] != NULL; i += 1u)
        {
            ptrs += 1u;
            bytes += strlen(envp[i]) + 1u;
        }
    }
    *out_ptrs = ptrs;
    *out_bytes = bytes;
}

static void wfb_pair_env_cleanup(WfbPairEnv* pe)
{
    if (pe->padded)
    {
        for (uint32_t u = 0u; u < pe->unit_count; u += 1u)
        {
            if (pe->pads[u] != NULL)
            {
                for (uint32_t j = 0u; j < pe->pad_counts[u]; j += 1u)
                {
                    free(pe->pads[u][j]);
                }
                free(pe->pads[u]);
            }
            free(pe->envps[u]);
            pe->pads[u] = NULL;
            pe->envps[u] = NULL;
            pe->pad_counts[u] = 0u;
        }
        pe->padded = false;
    }
}

static bool wfb_pair_env_setup(WfbPairEnv* pe, char** const* unit_argv, uint32_t unit_count, char* const* base_envp)
{
    bool ok = true;
    memset(pe, 0, sizeof(*pe));
    pe->unit_count = unit_count;
    size_t argcs[BUSTER_WFB_MAX_UNITS];
    size_t arg_bytes[BUSTER_WFB_MAX_UNITS];
    memset(argcs, 0, sizeof(argcs));
    memset(arg_bytes, 0, sizeof(arg_bytes));
    size_t max_argc = 0u;
    bool differs = false;
    for (uint32_t u = 0u; u < unit_count; u += 1u)
    {
        char resolved[4096];
        const char* const exec_path = wfb_resolve_command(unit_argv[u][0], resolved, sizeof(resolved)) ? resolved : unit_argv[u][0];
        wfb_pair_stack_footprint(exec_path, unit_argv[u], NULL, &argcs[u], &arg_bytes[u]);
        max_argc = argcs[u] > max_argc ? argcs[u] : max_argc;
        differs = differs || (u > 0u && (argcs[u] != argcs[0] || arg_bytes[u] != arg_bytes[0]));
    }
    if (!differs)
    {
        for (uint32_t u = 0u; u < unit_count; u += 1u)
        {
            pe->envps[u] = (char**)base_envp;
        }
    }
    else
    {
        const size_t prefix_name_len = strlen(BUSTER_WFB_STACK_PAD_PREFIX);
        size_t base_count = 0u;
        uint64_t next_idx = 0u;
        if (base_envp != NULL)
        {
            for (size_t i = 0u; base_envp[i] != NULL; i += 1u)
            {
                base_count += 1u;
                if (strncmp(base_envp[i], BUSTER_WFB_STACK_PAD_PREFIX, prefix_name_len) == 0)
                {
                    const char* const num = base_envp[i] + prefix_name_len;
                    char* end = NULL;
                    const unsigned long long parsed = strtoull(num, &end, 10);
                    if (end > num && *end == '=' && parsed < UINT64_MAX && (uint64_t)parsed + 1u > next_idx)
                    {
                        next_idx = (uint64_t)parsed + 1u;
                    }
                }
            }
        }
        size_t min_total[BUSTER_WFB_MAX_UNITS];
        memset(min_total, 0, sizeof(min_total));
        size_t target_total = 0u;
        uint32_t extra = 0u;
        bool fits = false;
        while (ok && !fits)
        {
            target_total = 0u;
            for (uint32_t u = 0u; ok && u < unit_count; u += 1u)
            {
                const size_t argc_gap = max_argc - argcs[u];
                if (argc_gap > 65536u || extra > BUSTER_WFB_STACK_PAD_MAX_EXTRA)
                {
                    ok = false;
                }
                else
                {
                    const uint32_t pad_n = (uint32_t)argc_gap + 1u + extra;
                    if (next_idx > UINT64_MAX - (uint64_t)pad_n)
                    {
                        ok = false;
                    }
                    else
                    {
                        pe->pad_counts[u] = pad_n;
                        size_t pad_min = 0u;
                        for (uint32_t j = 0u; j < pad_n; j += 1u)
                        {
                            pad_min += (size_t)snprintf(NULL, 0, "%s%llu=", BUSTER_WFB_STACK_PAD_PREFIX, (unsigned long long)(next_idx + (uint64_t)j)) + 1u;
                        }
                        min_total[u] = arg_bytes[u] + pad_min;
                        target_total = min_total[u] > target_total ? min_total[u] : target_total;
                    }
                }
            }
            fits = ok;
            for (uint32_t u = 0u; fits && u < unit_count; u += 1u)
            {
                const size_t need = target_total - min_total[u];
                const size_t cap = (size_t)pe->pad_counts[u] * (size_t)BUSTER_WFB_STACK_PAD_CHUNK;
                if (need > cap)
                {
                    fits = false;
                }
            }
            if (ok && !fits)
            {
                extra += 1u;
            }
        }
        pe->padded = ok;
        for (uint32_t u = 0u; ok && u < unit_count; u += 1u)
        {
            const uint32_t pad_n = pe->pad_counts[u];
            pe->envps[u] = (char**)calloc(base_count + pad_n + 1u, sizeof(char*));
            pe->pads[u] = (char**)calloc(pad_n, sizeof(char*));
            if (pe->envps[u] == NULL || pe->pads[u] == NULL)
            {
                ok = false;
            }
            else
            {
                size_t out_i = 0u;
                if (base_envp != NULL)
                {
                    for (size_t i = 0u; base_envp[i] != NULL; i += 1u)
                    {
                        pe->envps[u][out_i] = base_envp[i];
                        out_i += 1u;
                    }
                }
                size_t rem = target_total - min_total[u];
                for (uint32_t j = 0u; ok && j < pad_n; j += 1u)
                {
                    const size_t fill = rem > BUSTER_WFB_STACK_PAD_CHUNK ? BUSTER_WFB_STACK_PAD_CHUNK : rem;
                    rem -= fill;
                    const unsigned long long var_idx = (unsigned long long)(next_idx + (uint64_t)j);
                    const int head_len = snprintf(NULL, 0, "%s%llu=", BUSTER_WFB_STACK_PAD_PREFIX, var_idx);
                    char* const entry = head_len > 0 ? (char*)malloc((size_t)head_len + fill + 1u) : NULL;
                    if (entry == NULL)
                    {
                        ok = false;
                    }
                    else
                    {
                        snprintf(entry, (size_t)head_len + 1u, "%s%llu=", BUSTER_WFB_STACK_PAD_PREFIX, var_idx);
                        if (fill > 0u)
                        {
                            memset(entry + head_len, 'x', fill);
                        }
                        entry[(size_t)head_len + fill] = '\0';
                        pe->pads[u][j] = entry;
                        pe->envps[u][out_i] = entry;
                        out_i += 1u;
                    }
                }
                pe->envps[u][out_i] = NULL;
            }
        }
        if (!ok)
        {
            wfb_pair_env_cleanup(pe);
        }
    }
    return ok;
}

// Classifies a --sweep-receipt prefix unambiguously before spawning anything (#7192):
// - NULL -> NONE
// - Valid space-separated tokens with no order= or rounds= -> LEGACY (preserves fixed schedule)
// - Valid tokens ending in exact order=alternating-sets (single order= token, no rounds=) -> ALT
// - Any malformed whitespace/control/overlong text, unknown/duplicate/misplaced order=, embedded rounds=,
//   or invalid/duplicate copies= token -> INVALID (fail closed with exit 2).
static WfbSweepReceiptOrder wfb_sweep_receipt_order(const char* receipt, int* copies_out)
{
    WfbSweepReceiptOrder order = WFB_SWEEP_RECEIPT_NONE;
    int parsed_copies = -1;
    if (receipt != NULL)
    {
        const size_t len = strlen(receipt);
        char copy[480];
        bool ok = len > 0u && len < sizeof(copy);
        if (ok)
        {
            memcpy(copy, receipt, len + 1u);
            char* toks[16];
            const int nt = wfb_split_spaces(copy, toks, 16);
            ok = nt > 0;
            bool saw_alt = false;
            bool saw_copies = false;
            for (int i = 0; ok && i < nt; i += 1)
            {
                const char* val = NULL;
                if (strncmp(toks[i], "rounds=", 7u) == 0)
                {
                    ok = false;
                }
                else if (strncmp(toks[i], "order=", 6u) == 0)
                {
                    ok = !saw_alt && i == nt - 1 && strcmp(toks[i] + 6u, BUSTER_WFB_SWEEP_ORDER_ALT) == 0;
                    saw_alt = ok;
                }
                else if (strncmp(toks[i], "copies=", 7u) == 0)
                {
                    uint32_t cval = 0u;
                    ok = !saw_copies && wfb_parse_kv(toks[i], "copies", &val) && wfb_parse_u32_exact(val, &cval) && cval <= (uint32_t)INT_MAX;
                    if (ok)
                    {
                        parsed_copies = (int)cval;
                        saw_copies = true;
                    }
                }
            }
            order = !ok ? WFB_SWEEP_RECEIPT_INVALID : saw_alt ? WFB_SWEEP_RECEIPT_ALT : WFB_SWEEP_RECEIPT_LEGACY;
        }
        else
        {
            order = WFB_SWEEP_RECEIPT_INVALID;
        }
    }
    if (copies_out != NULL)
    {
        *copies_out = parsed_copies;
    }
    return order;
}

// Only the sweep's first pass can end before the requested number of rounds (tools/dev/bench_sweep.c).
static bool wfs_pair_clear(const WfbPairConfig* config, const char* const* labels, int arms, const WfbPairSample* samples, int rounds);

// --pair: variants separated by ":::" after "--", each "LABEL cmd args...". With --copies N, each arm's executable
// is first copied to N fresh files in --copy-dir (wfb_make_copies) and every copy is a unit of its own; without it the
// arms are the units. After one untimed run of each unit ("first"), round 0 (warm-up, printed as "warmup") and rounds
// 1..reps run every unit `repeat` times in a row, in order (wfb_pair_order). Every run is printed in run order with
// the unit before it and its state; wfb_pair_print summarizes them. The after-itself ratio is the one a build lives
// in: a build starts the same compiler again and again. The copies are removed at the end.
static int wfb_pair_main(char** groups, int ngroups_args, const WfbPairConfig* config)
{
    int result = 0;
    bool done = false;
    char** var_argv[BUSTER_WFB_MAX_VARIANTS];
    char** eff_argv[BUSTER_WFB_MAX_VARIANTS];
    const char* var_label[BUSTER_WFB_MAX_VARIANTS];
    bool bad_delims = false;
    if (config->both_orders)
    {
        bad_delims = ngroups_args <= 0 || strcmp(groups[0], ":::") == 0 || strcmp(groups[ngroups_args - 1], ":::") == 0;
        for (int i = 0; !bad_delims && i + 1 < ngroups_args; i += 1)
        {
            if (strcmp(groups[i], ":::") == 0 && strcmp(groups[i + 1], ":::") == 0)
            {
                bad_delims = true;
            }
        }
    }
    const int nv = bad_delims ? 0 : wfb_pair_split(groups, ngroups_args, var_label, var_argv);
    const int copies = config->copies;
    const uint32_t unit_count = (uint32_t)nv * (uint32_t)(copies > 0 ? copies : 1);
    bool arms_ok = nv >= 1 && nv <= BUSTER_WFB_MAX_VARIANTS;
    for (int v = 0; arms_ok && v < nv; v += 1)
    {
        arms_ok = arms_ok && var_argv[v][0] != NULL;
    }
    if (config->both_orders)
    {
        if (bad_delims)
        {
            fprintf(stderr, "wf_bench: --both-orders: unexpected leading, trailing or empty ':::' delimiter\n");
            result = 2;
            done = true;
        }
        else if (!wfb_both_orders_validate_args(nv, var_label, var_argv, config))
        {
            result = 2;
            done = true;
        }
    }
    else if (!arms_ok || config->reps < 1 || config->reps > BUSTER_WFB_MAX_REPS || config->repeat < 1 || config->repeat > BUSTER_WFB_MAX_REPEAT ||
             copies < 0 || copies > BUSTER_WFB_MAX_COPIES || unit_count > BUSTER_WFB_MAX_UNITS)
    {
        fprintf(stderr, "wf_bench: --pair takes 1 to %d arms of LABEL cmd..., and with --copies N at most %d copies in all\n", BUSTER_WFB_MAX_VARIANTS, BUSTER_WFB_MAX_UNITS);
        result = 2;
        done = true;
    }
    int receipt_copies = -1;
    const WfbSweepReceiptOrder receipt_order = (!done && !config->both_orders) ? wfb_sweep_receipt_order(config->sweep_receipt, &receipt_copies) : WFB_SWEEP_RECEIPT_NONE;
    if (!done && !config->both_orders && receipt_order != WFB_SWEEP_RECEIPT_NONE)
    {
        const bool sweep_shape = nv == 4 && config->repeat == 2 && (copies == 2 || copies == 4) &&
                                 strcmp(var_label[0], "main") == 0 && strcmp(var_label[1], "head") == 0 &&
                                 strcmp(var_label[2], "head-again") == 0 && strcmp(var_label[3], "main-again") == 0;
        if (receipt_order == WFB_SWEEP_RECEIPT_INVALID)
        {
            fprintf(stderr, "wf_bench: --sweep-receipt has an invalid or unsupported order token\n");
            result = 2;
            done = true;
        }
        else if (receipt_order == WFB_SWEEP_RECEIPT_ALT && (!sweep_shape || (receipt_copies >= 0 && receipt_copies != copies)))
        {
            fprintf(stderr, "wf_bench: --sweep-receipt order=%s requires 4 sweep arms, --repeat 2 and matching --copies 2 or 4\n", BUSTER_WFB_SWEEP_ORDER_ALT);
            result = 2;
            done = true;
        }
        else if (receipt_order == WFB_SWEEP_RECEIPT_LEGACY && receipt_copies >= 0 && receipt_copies != copies)
        {
            fprintf(stderr, "wf_bench: --sweep-receipt copies=%d does not match --copies %d\n", receipt_copies, copies);
            result = 2;
            done = true;
        }
    }
    if (!done)
    {
        WfbPairOut pair_out;
        memset(&pair_out, 0, sizeof(pair_out));
        for (int v = 0; v < nv; v += 1)
        {
            eff_argv[v] = var_argv[v];
        }
        if (config->out_state != WFB_OUT_NONE)
        {
            const int out_rc = wfb_pair_out_setup(&pair_out, config->out_state, config->copy_dir, config->raw_path, (uint32_t)nv, var_argv, eff_argv);
            if (out_rc != 0)
            {
                result = out_rc;
                done = true;
            }
        }
        WfbCoreCycles cc = { .fd_user = -1, .fd_kern = -1, .active = false };
        if (!done && config->core_cycles && !wfb_core_cycles_open(config->cpu, &cc))
        {
            result = 1;
            done = true;
        }
        static char copy_paths[BUSTER_WFB_MAX_UNITS][4096];
        char** unit_argv[BUSTER_WFB_MAX_UNITS];
        memset(unit_argv, 0, sizeof(unit_argv));
        bool copies_made = false;
        if (!done && copies > 0)
        {
            char sources[BUSTER_WFB_MAX_VARIANTS][4096];
            const char* source_ptrs[BUSTER_WFB_MAX_VARIANTS];
            bool resolved = true;
            for (int v = 0; v < nv && resolved; v += 1)
            {
                resolved = wfb_resolve_command(eff_argv[v][0], sources[v], sizeof(sources[v]));
                if (!resolved)
                {
                    fprintf(stderr, "wf_bench: --copies: cannot find '%s'\n", eff_argv[v][0]);
                }
                source_ptrs[v] = sources[v];
            }
            copies_made = resolved && wfb_make_copies(config->copy_dir, source_ptrs, (uint32_t)nv, (uint32_t)copies, copy_paths);
            bool argv_ok = copies_made;
            for (uint32_t unit = 0u; argv_ok && unit < unit_count; unit += 1u)
            {
                unit_argv[unit] = wfb_copy_argv(eff_argv[unit % (uint32_t)nv], copy_paths[unit]);
                argv_ok = unit_argv[unit] != NULL;
            }
            if (!argv_ok)
            {
                result = 1;
                done = true;
            }
        }
        else if (!done)
        {
            for (uint32_t unit = 0u; unit < unit_count; unit += 1u)
            {
                unit_argv[unit] = eff_argv[unit];
            }
        }
        WfbPairEnv pair_env;
        memset(&pair_env, 0, sizeof(pair_env));
        if (!done)
        {
            if (config->equalize_stack)
            {
                if (!wfb_pair_env_setup(&pair_env, unit_argv, unit_count, environ))
                {
                    fprintf(stderr, "wf_bench: --pair: out of memory preparing environments\n");
                    result = 1;
                    done = true;
                }
            }
            else
            {
                pair_env.unit_count = unit_count;
                for (uint32_t unit = 0u; unit < unit_count; unit += 1u)
                {
                    pair_env.envps[unit] = environ;
                }
            }
        }
        FILE* raw = config->raw;
        bool own_raw = false;
        if (!done && raw == NULL)
        {
            if (config->raw_path != NULL)
            {
                const int raw_rc = wfb_pair_open_raw(config->raw_path, &pair_out, &raw);
                if (raw_rc != 0)
                {
                    result = raw_rc;
                    done = true;
                }
                else
                {
                    own_raw = true;
                }
            }
            else
            {
                raw = stdout;
            }
        }
        WfbBothOrdersData* bo_data = NULL;
        if (!done && config->both_orders)
        {
            bo_data = (WfbBothOrdersData*)calloc(1u, sizeof(WfbBothOrdersData));
            if (bo_data == NULL)
            {
                fprintf(stderr, "wf_bench: --both-orders: out of memory\n");
                result = 1;
                done = true;
            }
            else
            {
                bo_data->sets = (uint32_t)copies;
                bo_data->rounds = (uint32_t)config->reps;
                bo_data->has_cycles = cc.active;
                for (uint32_t a = 0u; a < (uint32_t)BUSTER_WFB_BOTH_ARMS; a += 1u)
                {
                    snprintf(bo_data->labels[a], sizeof(bo_data->labels[a]), "%s", var_label[a]);
                }
                if (fprintf(raw, "both-orders sets=%u rounds=%u repeat=2 core_cycles=%u a1=%s b1=%s b2=%s a2=%s\n",
                            bo_data->sets, bo_data->rounds, bo_data->has_cycles ? 1u : 0u,
                            bo_data->labels[0], bo_data->labels[1], bo_data->labels[2], bo_data->labels[3]) < 0)
                {
                    result = 1;
                    done = true;
                }
            }
        }
        static WfbPairSample samples[BUSTER_WFB_MAX_PAIR_SAMPLES];
        uint32_t sample_count = 0u;
        uint32_t prev = BUSTER_WFB_PREV_NONE;
        for (uint32_t unit = 0u; !done && unit < unit_count; unit += 1u)
        {
            const uint32_t arm_idx = unit % (uint32_t)nv;
            WfbRun first;
            if (!wfb_pair_out_before(&pair_out, arm_idx) || !wfb_spawn_wait4_env(unit_argv[unit], pair_env.envps[unit], cc.active ? &cc : NULL, &first) ||
                !wfb_pair_out_after(&pair_out, arm_idx))
            {
                result = 1;
                done = true;
                break;
            }
            if (config->both_orders)
            {
                if (first.wall_ns == 0u || (cc.active && (!first.has_cycles || first.cycles == 0u)))
                {
                    fprintf(stderr, "wf_bench: --both-orders: zero timing or cycle sample on first run\n");
                    result = 1;
                    done = true;
                    break;
                }
                char line[512];
                wfb_format_both_orders_first(line, sizeof(line), unit / (uint32_t)BUSTER_WFB_BOTH_ARMS, arm_idx, var_label[arm_idx], &first);
                if (fprintf(raw, "%s\n", line) < 0)
                {
                    result = 1;
                    done = true;
                    break;
                }
            }
            else
            {
                fprintf(raw, "first label=%s wall_ns=%llu faults=%ld", var_label[arm_idx], (unsigned long long)first.wall_ns, first.faults);
                if (copies > 0)
                {
                    fprintf(raw, " copy=%u", unit / (uint32_t)nv);
                }
                if (first.has_cycles)
                {
                    fprintf(raw, " cycles=%llu cycles_u=%llu cycles_k=%llu",
                            (unsigned long long)first.cycles, (unsigned long long)first.cycles_u, (unsigned long long)first.cycles_k);
                }
                fprintf(raw, "\n");
            }
            prev = unit;
        }
        if (!done && config->both_orders)
        {
            const uint32_t round_runs = bo_data->sets * 16u;
            WfbSibling sw;
            wfb_sibling_begin(&sw, config->sibling);
            for (uint32_t r = 0u; !done && r <= bo_data->rounds; r += 1u)
            {
                for (uint32_t slot = 0u; slot < round_runs; slot += 1u)
                {
                    const WfbBothOrdersStep step = wfb_both_orders_step(r, slot);
                    WfbRun cur;
                    if (!wfb_pair_out_before(&pair_out, step.arm) || !wfb_spawn_wait4_env(unit_argv[step.unit], pair_env.envps[step.unit], cc.active ? &cc : NULL, &cur) ||
                        !wfb_pair_out_after(&pair_out, step.arm))
                    {
                        result = 1;
                        done = true;
                        break;
                    }
                    const bool self = prev == step.unit;
                    if (cur.wall_ns == 0u || (cc.active && (!cur.has_cycles || cur.cycles == 0u)) || sample_count >= (uint32_t)BUSTER_WFB_MAX_PAIR_SAMPLES ||
                        prev == BUSTER_WFB_PREV_NONE || self != (step.rep == 1u))
                    {
                        fprintf(stderr, "wf_bench: --both-orders: sample invariant or capacity check failed at round=%u slot=%u\n", r, slot);
                        result = 1;
                        done = true;
                        break;
                    }
                    WfbPairSample* sample = &samples[sample_count];
                    sample->wall_ns = cur.wall_ns;
                    sample->cycles = cur.cycles;
                    sample->cycles_u = cur.cycles_u;
                    sample->cycles_k = cur.cycles_k;
                    sample->round = r;
                    sample->arm = (uint8_t)step.unit;
                    sample->prev = (uint8_t)prev;
                    sample->order = (uint8_t)step.order;
                    sample_count += 1u;
                    if (r > 0u && step.rep == 1u)
                    {
                        const uint32_t r0 = r - 1u;
                        bo_data->wall.values[step.order][step.set][step.arm][r0] = cur.wall_ns;
                        if (cc.active)
                        {
                            bo_data->cycles.values[step.order][step.set][step.arm][r0] = cur.cycles;
                            bo_data->cycles_u.values[step.order][step.set][step.arm][r0] = cur.cycles_u;
                            bo_data->cycles_k.values[step.order][step.set][step.arm][r0] = cur.cycles_k;
                        }
                    }
                    const uint32_t prev_set = prev / (uint32_t)BUSTER_WFB_BOTH_ARMS;
                    const uint32_t prev_arm = prev % (uint32_t)BUSTER_WFB_BOTH_ARMS;
                    char line[512];
                    wfb_format_both_orders_sample(line, sizeof(line), (r == 0u) ? "warmup" : "sample", r, slot, &step,
                                                  var_label[step.arm], prev_set, prev_arm, var_label[prev_arm], self, &cur);
                    if (fprintf(raw, "%s\n", line) < 0)
                    {
                        result = 1;
                        done = true;
                        break;
                    }
                    prev = step.unit;
                }
            }
            if (!done)
            {
                const uint32_t exp_warm = bo_data->sets * 16u;
                const uint32_t exp_samp = bo_data->rounds * bo_data->sets * 16u;
                if (fprintf(raw, "both-orders-end sets=%u rounds=%u warmup=%u samples=%u\n", bo_data->sets, bo_data->rounds, exp_warm, exp_samp) < 0 ||
                    fflush(raw) != 0 || ferror(raw))
                {
                    result = 1;
                }
                else
                {
                    const double sib_pct = wfb_sibling_end(&sw);
                    const WfbBothOrdersCI wall_ci = wfb_both_orders_estimate_metric(&bo_data->wall, bo_data->sets, bo_data->rounds);
                    WfbBothOrdersCI cyc_ci;
                    memset(&cyc_ci, 0, sizeof(cyc_ci));
                    if (bo_data->has_cycles)
                    {
                        cyc_ci = wfb_both_orders_estimate_metric(&bo_data->cycles, bo_data->sets, bo_data->rounds);
                    }
                    if (!wall_ci.ok || (bo_data->has_cycles && !cyc_ci.ok))
                    {
                        fprintf(stderr, "wf_bench: --both-orders: failed to compute intervals\n");
                        result = 1;
                    }
                    else
                    {
                        wfb_both_orders_print(bo_data, &wall_ci, bo_data->has_cycles ? &cyc_ci : NULL, config, sib_pct, NULL);
                        result = wfb_sibling_ok(sib_pct, config->sib_max, config->sibling) ? 0 : 3;
                    }
                }
            }
        }
        else if (!done)
        {
            const bool sweep_alt = receipt_order == WFB_SWEEP_RECEIPT_ALT;
            const uint32_t round_runs = unit_count * (uint32_t)config->repeat;
            WfbSibling sw;
            wfb_sibling_begin(&sw, config->sibling);
            int rounds = config->reps;
            for (int r = 0; !done && r <= rounds; r += 1)
            {
                for (uint32_t slot = 0u; slot < round_runs; slot += 1u)
                {
                    const uint32_t v = sweep_alt ? wfb_pair_order_sweep(slot, (uint32_t)config->repeat, true) : wfb_pair_order(slot, (uint32_t)config->repeat);
                    const uint32_t arm_idx = v % (uint32_t)nv;
                    WfbRun cur;
                    if (!wfb_pair_out_before(&pair_out, arm_idx) || !wfb_spawn_wait4_env(unit_argv[v], pair_env.envps[v], cc.active ? &cc : NULL, &cur) ||
                        !wfb_pair_out_after(&pair_out, arm_idx))
                    {
                        result = 1;
                        done = true;
                        break;
                    }
                    WfbPairSample* sample = &samples[sample_count];
                    sample->wall_ns = cur.wall_ns;
                    sample->cycles = cur.cycles;
                    sample->cycles_u = cur.cycles_u;
                    sample->cycles_k = cur.cycles_k;
                    sample->round = (uint32_t)r;
                    sample->arm = (uint8_t)v;
                    sample->prev = (uint8_t)prev;
                    sample->order = 0u;
                    sample_count += 1u;
                    const char* prev_label = (prev == BUSTER_WFB_PREV_NONE) ? "-" : var_label[prev % (uint32_t)nv];
                    const int copy = (copies > 0) ? (int)(v / (uint32_t)nv) : -1;
                    const int prev_copy = (copies > 0 && prev != BUSTER_WFB_PREV_NONE) ? (int)(prev / (uint32_t)nv) : -1;
                    char line[512];
                    wfb_format_sample(line, sizeof(line), (r == 0) ? "warmup" : "sample", (uint32_t)r, slot, var_label[arm_idx], prev_label, prev == v, &cur, copy, prev_copy);
                    fprintf(raw, "%s\n", line);
                    prev = v;
                }
                if (!done && sweep_alt && wfs_pair_clear(config, var_label, nv, samples, r))
                {
                    rounds = r;
                }
            }
            if (!done)
            {
                const double sib_pct = wfb_sibling_end(&sw);
                static WfbArmSummary summary[BUSTER_WFB_MAX_UNITS];
                static WfbArmSummary cyc_summary[BUSTER_WFB_MAX_UNITS];
                wfb_pair_summarize(samples, sample_count, unit_count, summary);
                if (config->core_cycles)
                {
                    wfb_pair_summarize_metric(samples, sample_count, unit_count, true, cyc_summary);
                }
                WfbPairConfig measured = *config;
                measured.reps = rounds;
                wfb_pair_print(&measured, var_label, (uint32_t)nv, samples, sample_count, summary, config->core_cycles ? cyc_summary : NULL, unit_count, sib_pct);
                result = wfb_sibling_ok(sib_pct, config->sib_max, config->sibling) ? 0 : 3;
                if (result == 0 && config->sweep_receipt != NULL)
                {
                    if (fprintf(raw, "%s rounds=%d\n", config->sweep_receipt, rounds) < 0 || fflush(raw) != 0 || ferror(raw))
                    {
                        result = 1;
                    }
                }
            }
        }
        free(bo_data);
        if (own_raw && fclose(raw) != 0 && result == 0)
        {
            result = 1;
        }
        wfb_core_cycles_close(&cc);
        wfb_pair_env_cleanup(&pair_env);
        wfb_pair_out_cleanup(&pair_out);
        if (copies_made)
        {
            wfb_remove_copies(copy_paths, unit_count);
        }
        for (uint32_t unit = 0u; copies > 0 && unit < unit_count; unit += 1u)
        {
            free(unit_argv[unit]);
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

// Points stderr at /dev/null while a self-test provokes a message it expects. Returns the saved descriptor for
// wfb_restore_stderr, or -1 when stderr was left as it is, which only leaves the message visible.
static int wfb_silence_stderr(void)
{
    fflush(stderr);
    int saved = dup(STDERR_FILENO);
    const int null_fd = open("/dev/null", O_WRONLY | O_CLOEXEC);
    if (saved >= 0 && (null_fd < 0 || dup2(null_fd, STDERR_FILENO) < 0))
    {
        close(saved);
        saved = -1;
    }
    if (null_fd >= 0)
    {
        close(null_fd);
    }
    return saved;
}

static void wfb_restore_stderr(int saved)
{
    if (saved >= 0)
    {
        fflush(stderr);
        (void)dup2(saved, STDERR_FILENO);
        close(saved);
    }
}

// The arm limit: BUSTER_WFB_MAX_VARIANTS arms all split out with their own label and command, and one more is counted
// rather than dropped. wfb_pair_main, given that one more, returns 2 and runs nothing: every run that starts writes a line
// to the raw stream or fails with 1, so an empty stream and a 2 mean no arm ran (#5929).
static int wfb_self_test_pair_arms(void)
{
    bool ok = true;
    for (int arms = BUSTER_WFB_MAX_VARIANTS; arms <= BUSTER_WFB_MAX_VARIANTS + 1; arms += 1)
    {
        char names[BUSTER_WFB_MAX_VARIANTS + 1][16];
        char command[] = "true";
        char separator[] = ":::";
        char* groups[3 * (BUSTER_WFB_MAX_VARIANTS + 1)];
        for (int arm = 0; arm < arms; arm += 1)
        {
            snprintf(names[arm], sizeof(names[arm]), "arm%d", arm);
            groups[3 * arm] = names[arm];
            groups[3 * arm + 1] = command;
            groups[3 * arm + 2] = separator;
        }
        const char* labels[BUSTER_WFB_MAX_VARIANTS];
        char** argvs[BUSTER_WFB_MAX_VARIANTS];
        ok = ok && wfb_pair_split(groups, 3 * arms - 1, labels, argvs) == arms;
        for (int arm = 0; ok && arm < BUSTER_WFB_MAX_VARIANTS; arm += 1)
        {
            ok = labels[arm] == names[arm] && argvs[arm][0] == command && argvs[arm][1] == NULL;
        }
    }
    int refused = -1;
    long raw_bytes = -1;
    FILE* raw = tmpfile();
    if (raw != NULL)
    {
        char label[] = "arm";
        char command[] = "/bin/true";
        char separator[] = ":::";
        char* groups[3 * (BUSTER_WFB_MAX_VARIANTS + 1)];
        for (int arm = 0; arm <= BUSTER_WFB_MAX_VARIANTS; arm += 1)
        {
            groups[3 * arm] = label;
            groups[3 * arm + 1] = command;
            groups[3 * arm + 2] = separator;
        }
        const WfbPairConfig config = {
            .reps = 1,
            .repeat = 1,
            .copies = 0,
            .copy_dir = "/tmp",
            .src_bytes = 0u,
            .raw = raw,
            .sibling = -1,
            .sib_max = 100.0,
        };
        const int saved_stderr = wfb_silence_stderr();
        refused = wfb_pair_main(groups, 3 * (BUSTER_WFB_MAX_VARIANTS + 1) - 1, &config);
        wfb_restore_stderr(saved_stderr);
        raw_bytes = ftell(raw);
        fclose(raw);
    }
    const bool refusal_ok = refused == 2 && raw_bytes == 0;
    if (!ok)
    {
        fprintf(stderr, "FAIL self-test (--pair arm limit): %d arms or one more did not split as given\n", BUSTER_WFB_MAX_VARIANTS);
    }
    else if (!refusal_ok)
    {
        fprintf(stderr, "FAIL self-test (--pair arm limit): %d arms returned %d with %ld raw bytes (want 2 and 0)\n", BUSTER_WFB_MAX_VARIANTS + 1, refused, raw_bytes);
    }
    else
    {
        printf("wf_bench --self-test: --pair arm limit 2/2 PASS (%d arms split, one more is counted; %d arms return 2 and run nothing)\n", BUSTER_WFB_MAX_VARIANTS, BUSTER_WFB_MAX_VARIANTS + 1);
    }
    return (ok && refusal_ok) ? 0 : 1;
}

// Verifies stack-footprint equalization (wfb_pair_env_setup) for equal commands, differing argc/path lengths with
// existing BUSTER_SWEEP_PAD_* preserved, differing arg lengths, large deltas chunked below MAX_ARG_STRLEN, mixed
// --equalize-stack execution, and standalone --pair preserving the environment verbatim even with unlike arguments.
static int wfb_self_test_pair_env(void)
{
    bool ok = true;
    char* const base_env[] = {
        (char*)"PATH=/usr/bin:/bin",
        (char*)"BUSTER_SWEEP_PAD_0=keep",
        (char*)"KEEP=yes",
        NULL,
    };
    // 1. Equal commands and paths: no padding allocated, base_env kept directly.
    char* eq0[] = { (char*)"/bin/sh", (char*)"-c", (char*)"true", (char*)"-O0", NULL };
    char* eq1[] = { (char*)"/bin/sh", (char*)"-c", (char*)"true", (char*)"-O0", NULL };
    char** eq_units[2] = { eq0, eq1 };
    WfbPairEnv pe;
    ok = ok && wfb_pair_env_setup(&pe, eq_units, 2u, base_env) && !pe.padded && pe.envps[0] == base_env && pe.envps[1] == base_env;
    wfb_pair_env_cleanup(&pe);

    // 2. Differing argc and executable path lengths: base_env (including BUSTER_SWEEP_PAD_0=keep) is preserved verbatim
    // and new non-colliding pad vars equalize ptrs and bytes.
    char* d0[] = { (char*)"/bin/sh", (char*)"-c", (char*)"a.c", NULL };
    char* d1[] = { (char*)"/usr/bin/sh", (char*)"-c", (char*)"a.c", (char*)"-O0", NULL };
    char** diff_units[2] = { d0, d1 };
    if (ok && wfb_pair_env_setup(&pe, diff_units, 2u, base_env))
    {
        size_t ptrs[2] = { 0u, 0u };
        size_t bytes[2] = { 0u, 0u };
        wfb_pair_stack_footprint(d0[0], d0, pe.envps[0], &ptrs[0], &bytes[0]);
        wfb_pair_stack_footprint(d1[0], d1, pe.envps[1], &ptrs[1], &bytes[1]);
        bool kept = true;
        for (uint32_t u = 0u; u < 2u; u += 1u)
        {
            uint32_t pad0_hits = 0u;
            bool saw_keep = false;
            bool saw_pad1 = false;
            for (size_t i = 0u; pe.envps[u][i] != NULL; i += 1u)
            {
                if (strncmp(pe.envps[u][i], "BUSTER_SWEEP_PAD_0=", 19u) == 0)
                {
                    pad0_hits += 1u;
                    saw_keep = saw_keep || strcmp(pe.envps[u][i], "BUSTER_SWEEP_PAD_0=keep") == 0;
                }
                if (strncmp(pe.envps[u][i], "BUSTER_SWEEP_PAD_1=", 19u) == 0)
                {
                    saw_pad1 = true;
                }
            }
            kept = kept && pad0_hits == 1u && saw_keep && saw_pad1;
        }
        ok = pe.padded && ptrs[0] == ptrs[1] && bytes[0] == bytes[1] && kept;
        wfb_pair_env_cleanup(&pe);
    }
    else
    {
        ok = false;
    }

    // 3. Same argc, differing argument lengths (e.g. -o /tmp/a.o vs -o /tmp/longer_output_name.o).
    char* l0[] = { (char*)"/bin/sh", (char*)"-o", (char*)"/tmp/a.o", NULL };
    char* l1[] = { (char*)"/bin/sh", (char*)"-o", (char*)"/tmp/much_longer_output_name.o", NULL };
    char** len_units[2] = { l0, l1 };
    if (ok && wfb_pair_env_setup(&pe, len_units, 2u, base_env))
    {
        size_t ptrs[2] = { 0u, 0u };
        size_t bytes[2] = { 0u, 0u };
        wfb_pair_stack_footprint(l0[0], l0, pe.envps[0], &ptrs[0], &bytes[0]);
        wfb_pair_stack_footprint(l1[0], l1, pe.envps[1], &ptrs[1], &bytes[1]);
        ok = pe.padded && ptrs[0] == ptrs[1] && bytes[0] == bytes[1];
        wfb_pair_env_cleanup(&pe);
    }
    else
    {
        ok = false;
    }

    // 4. Large argument byte delta (> Linux's 131072-byte MAX_ARG_STRLEN): splits across multiple pad variables so no
    // single environment string exceeds execve's per-string limit while ptrs and bytes still match.
    char* const big_a = (char*)malloc(80001u);
    char* const big_b = (char*)malloc(80001u);
    if (ok && big_a != NULL && big_b != NULL)
    {
        memset(big_a, 'a', 80000u);
        memset(big_b, 'b', 80000u);
        big_a[80000u] = '\0';
        big_b[80000u] = '\0';
        char* h0[] = { (char*)"/bin/sh", (char*)"-c", (char*)"x", NULL };
        char* h1[] = { (char*)"/bin/sh", (char*)"-c", big_a, big_b, NULL };
        char** huge_units[2] = { h0, h1 };
        if (wfb_pair_env_setup(&pe, huge_units, 2u, base_env))
        {
            size_t ptrs[2] = { 0u, 0u };
            size_t bytes[2] = { 0u, 0u };
            wfb_pair_stack_footprint(h0[0], h0, pe.envps[0], &ptrs[0], &bytes[0]);
            wfb_pair_stack_footprint(h1[0], h1, pe.envps[1], &ptrs[1], &bytes[1]);
            bool under_limit = true;
            for (uint32_t u = 0u; u < 2u; u += 1u)
            {
                for (size_t i = 0u; pe.envps[u][i] != NULL; i += 1u)
                {
                    if (strlen(pe.envps[u][i]) + 1u >= 131072u)
                    {
                        under_limit = false;
                    }
                }
            }
            ok = pe.padded && ptrs[0] == ptrs[1] && bytes[0] == bytes[1] && under_limit && pe.pad_counts[0] >= 3u;
            wfb_pair_env_cleanup(&pe);
        }
        else
        {
            ok = false;
        }
    }
    else
    {
        ok = false;
    }
    free(big_a);
    free(big_b);

    // 5. End-to-end --pair execution in a small, controlled child environment (never dumping inherited env): with
    // equalize_stack=true, mixed arms keep controlled vars and add matching stack padding; with equalize_stack=false
    // (standalone --pair), unequal arms preserve the controlled environment verbatim.
    if (ok)
    {
        const char* const tmp = getenv("TMPDIR");
        char dir[4096];
        snprintf(dir, sizeof(dir), "%s/wf_bench-env-test-XXXXXX", (tmp != NULL && tmp[0] != '\0') ? tmp : "/tmp");
        if (mkdtemp(dir) != NULL)
        {
            char rec0[4200];
            char rec1[4200];
            char raw0[4200];
            char raw1[4200];
            snprintf(rec0, sizeof(rec0), "%s/a0.txt", dir);
            snprintf(rec1, sizeof(rec1), "%s/a1.txt", dir);
            snprintf(raw0, sizeof(raw0), "%s/u0.txt", dir);
            snprintf(raw1, sizeof(raw1), "%s/u1.txt", dir);
            char script[256];
            snprintf(script, sizeof(script), "out=$1; shift; printf '%%s\\n' \"$#\" \"${KEEP+set}:${KEEP-}\" \"${BUSTER_SWEEP_PAD_0+set}:${BUSTER_SWEEP_PAD_0-}\" \"${BUSTER_SWEEP_PAD_1+set}:${#BUSTER_SWEEP_PAD_1}\" \"${BUSTER_SWEEP_PAD_2+set}:${#BUSTER_SWEEP_PAD_2}\" > \"$out\"");
            char env_script[128];
            snprintf(env_script, sizeof(env_script), "out=$1; env | LC_ALL=C sort > \"$out\"");
            char sh[] = "/bin/sh";
            char sc[] = "-c";
            char sep[] = ":::";
            char l_a[] = "short";
            char l_b[] = "long";
            char wfb[] = "wfb";
            char extra[] = "-O0";
            char* eq_groups[] = { l_a, sh, sc, script, wfb, rec0, sep, l_b, sh, sc, script, wfb, rec1, extra, NULL };
            char* plain_groups[] = { l_a, sh, sc, env_script, wfb, raw0, sep, l_b, sh, sc, env_script, wfb, raw1, extra, NULL };
            fflush(NULL);
            const pid_t child = fork();
            if (child == 0)
            {
                clearenv();
                setenv("PATH", "/usr/bin:/bin", 1);
                setenv("KEEP", "yes", 1);
                setenv("BUSTER_SWEEP_PAD_0", "userval", 1);
                FILE* r_eq = tmpfile();
                FILE* r_plain = tmpfile();
                int rc_eq = 1;
                int rc_plain = 1;
                if (r_eq != NULL && r_plain != NULL)
                {
                    const WfbPairConfig cfg_eq = {
                        .cpu = 0,
                        .reps = 1,
                        .repeat = 1,
                        .copies = 0,
                        .copy_dir = dir,
                        .src_bytes = 0u,
                        .raw = r_eq,
                        .sibling = -1,
                        .sib_max = 100.0,
                        .equalize_stack = true,
                    };
                    const WfbPairConfig cfg_plain = {
                        .cpu = 0,
                        .reps = 1,
                        .repeat = 1,
                        .copies = 0,
                        .copy_dir = dir,
                        .src_bytes = 0u,
                        .raw = r_plain,
                        .sibling = -1,
                        .sib_max = 100.0,
                        .equalize_stack = false,
                    };
                    const int saved_stderr = wfb_silence_stderr();
                    fflush(stdout);
                    const int saved_stdout = dup(STDOUT_FILENO);
                    const int devnull = open("/dev/null", O_WRONLY);
                    if (saved_stdout >= 0 && devnull >= 0)
                    {
                        (void)dup2(devnull, STDOUT_FILENO);
                    }
                    if (devnull >= 0)
                    {
                        close(devnull);
                    }
                    rc_eq = wfb_pair_main(eq_groups, (int)(sizeof(eq_groups) / sizeof(eq_groups[0])) - 1, &cfg_eq);
                    rc_plain = wfb_pair_main(plain_groups, (int)(sizeof(plain_groups) / sizeof(plain_groups[0])) - 1, &cfg_plain);
                    if (saved_stdout >= 0)
                    {
                        fflush(stdout);
                        (void)dup2(saved_stdout, STDOUT_FILENO);
                        close(saved_stdout);
                    }
                    wfb_restore_stderr(saved_stderr);
                }
                if (r_eq != NULL)
                {
                    fclose(r_eq);
                }
                if (r_plain != NULL)
                {
                    fclose(r_plain);
                }
                _exit(rc_eq == 0 && rc_plain == 0 ? 0 : 1);
            }
            int st = 0;
            const bool ran = child > 0 && waitpid(child, &st, 0) == child && WIFEXITED(st) && WEXITSTATUS(st) == 0;
            FILE* f0 = fopen(rec0, "r");
            FILE* f1 = fopen(rec1, "r");
            FILE* u0 = fopen(raw0, "r");
            FILE* u1 = fopen(raw1, "r");
            char b0[128] = "";
            char b1[128] = "";
            char e0[2048] = "";
            char e1[2048] = "";
            const size_t n0 = f0 != NULL ? fread(b0, 1u, sizeof(b0) - 1u, f0) : 0u;
            const size_t n1 = f1 != NULL ? fread(b1, 1u, sizeof(b1) - 1u, f1) : 0u;
            const size_t m0 = u0 != NULL ? fread(e0, 1u, sizeof(e0) - 1u, u0) : 0u;
            const size_t m1 = u1 != NULL ? fread(e1, 1u, sizeof(e1) - 1u, u1) : 0u;
            b0[n0] = '\0';
            b1[n1] = '\0';
            e0[m0] = '\0';
            e1[m1] = '\0';
            if (f0 != NULL)
            {
                fclose(f0);
            }
            if (f1 != NULL)
            {
                fclose(f1);
            }
            if (u0 != NULL)
            {
                fclose(u0);
            }
            if (u1 != NULL)
            {
                fclose(u1);
            }
            const char* const first_pad = strstr(e0, "BUSTER_SWEEP_PAD_");
            const bool one_pad_only = first_pad != NULL && strncmp(first_pad, "BUSTER_SWEEP_PAD_0=userval\n", 27u) == 0 &&
                                      strstr(first_pad + 27u, "BUSTER_SWEEP_PAD_") == NULL;
            // Equalized run keeps KEEP=yes and BUSTER_SWEEP_PAD_0=userval, adding PAD_1/PAD_2 (arm 0: 0/0; arm 1: 16).
            // Standalone run keeps controlled env verbatim with zero extra BUSTER_SWEEP_PAD_* variables.
            ok = ran && strcmp(b0, "0\nset:yes\nset:userval\nset:0\nset:0\n") == 0 &&
                 strcmp(b1, "1\nset:yes\nset:userval\nset:16\n:0\n") == 0 &&
                 m0 > 0u && m0 < sizeof(e0) - 1u && m0 == m1 && memcmp(e0, e1, m0) == 0 &&
                 strstr(e0, "KEEP=yes\n") != NULL && one_pad_only;
            (void)unlink(rec0);
            (void)unlink(rec1);
            (void)unlink(raw0);
            (void)unlink(raw1);
            (void)rmdir(dir);
        }
        else
        {
            ok = false;
        }
    }
    if (!ok)
    {
        fprintf(stderr, "FAIL self-test (--pair stack-footprint equalization)\n");
    }
    else
    {
        printf("wf_bench --self-test: --pair stack equalization 6/6 PASS (equal commands unpadded; differing argc, path length and arg length equalized preserving existing env; >131 KiB delta chunked below MAX_ARG_STRLEN; mixed child padded; standalone --pair env untouched)\n");
    }
    return ok ? 0 : 1;
}

// Runs of wfb_self_test_scratch, each with a temporary directory that has a file in it.
typedef enum WfbScratchCase
{
    WFB_SCRATCH_KILLED,         // SIGKILL ends it: the directory goes
    WFB_SCRATCH_KILLED_PROGRAM, // while a program that it started makes files there: that ends too, at its next file
    WFB_SCRATCH_KILLED_BESIDE,  // with an older directory of the name that its own would get then: that one stays
    WFB_SCRATCH_KILLED_RENAMED, // between the directory's new name and its removal, with another directory of the old name: that one stays
    WFB_SCRATCH_ENDED,          // removes its own, makes another of that name and dies: that one stays
    WFB_SCRATCH_UNREMOVED,      // can't remove its own, and another has the old name since: the watcher removes the first alone
    WFB_SCRATCH_DEAD_WATCHER,   // its watcher has died: a normal end, and no SIGPIPE
    WFB_SCRATCH_NO_WATCHER,     // its watcher can't start: it knows, and removes the directory itself
    WFB_SCRATCH_NO_SOCKET,      // the same without a descriptor left
    WFB_SCRATCH_CASES,
} WfbScratchCase;

static void wfb_scratch_run(WfbScratchCase kind, const char* dir, const char* file)
{
    // What it says on stderr of a watcher that it can't have is expected.
    const int null = open("/dev/null", O_WRONLY);
    (void)dup2(null, 2);
    const struct rlimit no_files = { .rlim_cur = 0u, .rlim_max = 0u };
    bool ok = null >= 0 && close(open(file, O_WRONLY | O_CREAT, 0600)) == 0 && (kind != WFB_SCRATCH_NO_SOCKET || setrlimit(RLIMIT_NOFILE, &no_files) == 0);
    const WfScratch scratch = wf_scratch_watch(dir, kind == WFB_SCRATCH_NO_WATCHER);
    ok = ok && (scratch.fd >= 0) == (kind != WFB_SCRATCH_NO_WATCHER && kind != WFB_SCRATCH_NO_SOCKET);
    if (ok && kind == WFB_SCRATCH_KILLED_PROGRAM)
    {
        // Its number in DIR.pid once it writes. It ends at the first file that it can't make.
        const pid_t child = fork();
        if (child == 0)
        {
            execl("/bin/sh", "sh", "-c", "i=0; while : > \"$1/$i\"; do [ $i = 9 ] && echo $$ > \"$1.pid\"; i=$((i + 1)); done", "sh", dir, (char*)NULL);
            _exit(127);
        }
        char pid_path[4200];
        snprintf(pid_path, sizeof(pid_path), "%s.pid", dir);
        const struct timespec pause = { .tv_nsec = 10000000 };
        for (uint32_t i = 0u; i < 500u && access(pid_path, F_OK) != 0; i += 1u)
        {
            (void)nanosleep(&pause, NULL);
        }
    }
    if (ok && kind == WFB_SCRATCH_DEAD_WATCHER)
    {
        ok = kill(scratch.watcher, SIGKILL) == 0;
        // Until its end of the socket is closed, so that a write would raise SIGPIPE.
        char byte;
        ok = recv(scratch.fd, &byte, sizeof(byte), 0) == 0 && ok;
    }
    if (ok && (kind == WFB_SCRATCH_KILLED_RENAMED || kind == WFB_SCRATCH_UNREMOVED))
    {
        wf_scratch_tries = 0;
        ok = !wf_scratch_remove(dir, &scratch.made) && access(dir, F_OK) != 0 && mkdir(dir, 0700) == 0;
        ok = ok && (kind != WFB_SCRATCH_UNREMOVED || !wf_scratch_end(scratch, dir));
    }
    else if (ok && kind >= WFB_SCRATCH_ENDED)
    {
        if (kind == WFB_SCRATCH_NO_SOCKET)
        {
            // nftw needs descriptors: the hard limit is 0, so the parent looks only at how this ends.
            _exit(0);
        }
        ok = wf_scratch_end(scratch, dir) && access(dir, F_OK) != 0;
        ok = ok && (kind != WFB_SCRATCH_ENDED || mkdir(dir, 0700) == 0);
    }
    if (ok && kind <= WFB_SCRATCH_ENDED)
    {
        (void)raise(SIGKILL);
    }
    _exit(ok ? 0 : 1);
}

// tools/dev/scratch.h: what becomes of the temporary directory of a run that ends in each of these ways, and that one that has removed it leaves
// no process behind. Names the first that is wrong, or returns NULL.
static const char* wfb_self_test_scratch(const char* tmp)
{
    static const char* const names[WFB_SCRATCH_CASES] = {
        "killed", "killed while its program writes", "killed beside a directory of its second name", "killed after the rename", "ended", "ended without removing it", "ended after its watcher died", "without a watcher",
        "without a socket for one",
    };
    const struct timespec pause = { .tv_nsec = 10000000 };
    // What a run leaves behind becomes a child of this process, as it does of CI's supervisor.
    const char* wrong = prctl(PR_SET_CHILD_SUBREAPER, 1) == 0 ? NULL : "none, since this process can't adopt what they leave";
    for (uint32_t kind = 0u; kind < WFB_SCRATCH_CASES && wrong == NULL; kind += 1u)
    {
        char dir[4096];
        char file[4200];
        char pid_path[4200];
        char moved[4200];
        snprintf(dir, sizeof(dir), "%s/wf_bench-self-test-XXXXXX", tmp);
        const bool made = mkdtemp(dir) != NULL;
        snprintf(file, sizeof(file), "%s/file", dir);
        snprintf(pid_path, sizeof(pid_path), "%s.pid", dir);
        snprintf(moved, sizeof(moved), "%s.removed", dir);
        const bool beside = kind == WFB_SCRATCH_KILLED_BESIDE;
        const bool ready = made && (!beside || mkdir(moved, 0700) == 0);
        const pid_t pid = ready ? fork() : -1;
        if (pid == 0)
        {
            wfb_scratch_run((WfbScratchCase)kind, dir, file);
        }
        int status = 0;
        const bool waited = pid > 0 && waitpid(pid, &status, 0) == pid;
        const bool killed = kind <= WFB_SCRATCH_ENDED;
        bool ok = waited && (killed ? WIFSIGNALED(status) && WTERMSIG(status) == SIGKILL : WIFEXITED(status) && WEXITSTATUS(status) == 0);
        const bool leaves = kind < WFB_SCRATCH_ENDED || kind == WFB_SCRATCH_UNREMOVED;
        ok = ok && (leaves || (waitpid(-1, NULL, WNOHANG) < 0 && errno == ECHILD));
        const bool stays = kind == WFB_SCRATCH_KILLED_RENAMED || kind == WFB_SCRATCH_ENDED || kind == WFB_SCRATCH_UNREMOVED || kind == WFB_SCRATCH_NO_SOCKET;
        for (uint32_t i = 0u; i < (stays ? 20u : 500u) && access(dir, F_OK) == 0; i += 1u)
        {
            (void)nanosleep(&pause, NULL);
        }
        for (uint32_t i = 0u; i < 500u && !beside && access(moved, F_OK) == 0; i += 1u)
        {
            (void)nanosleep(&pause, NULL);
        }
        ok = ok && (access(dir, F_OK) == 0) == stays && (access(moved, F_OK) == 0) == beside;
        if (kind == WFB_SCRATCH_KILLED_PROGRAM)
        {
            FILE* const stream = fopen(pid_path, "r");
            int program = 0;
            ok = stream != NULL && fscanf(stream, "%d", &program) == 1 && ok;
            if (stream != NULL)
            {
                fclose(stream);
            }
            // Dead, or not reaped yet by this machine's init: its command line is gone then.
            char line[64];
            snprintf(line, sizeof(line), "/proc/%d/cmdline", program);
            bool runs = true;
            for (uint32_t i = 0u; i < 500u && runs; i += 1u)
            {
                FILE* const command = fopen(line, "r");
                runs = command != NULL && fgetc(command) != EOF;
                if (command != NULL)
                {
                    fclose(command);
                }
                (void)nanosleep(&pause, NULL);
            }
            ok = ok && !runs;
            (void)unlink(pid_path);
        }
        if (made)
        {
            // The one that stays, if any, with its file.
            (void)unlink(file);
            (void)rmdir(dir);
            (void)rmdir(moved);
        }
        while (leaves && waitpid(-1, NULL, 0) > 0)
        {
        }
        wrong = ok ? NULL : names[kind];
    }
    (void)prctl(PR_SET_CHILD_SUBREAPER, 0);
    return wrong;
}

// --copies, three cases. (1) Two arms of two copies each, with the file bias of buster#5749's sqlite3.c record shaped:
// main's copies read 1.000 and 1.027 ms after themselves, head's 0.995 and 1.010 ms, every run 3% slower after
// another unit and round 0 2% slower again. The arms' means read head/main 0.9891 and main's copies spread 2.70%, while
// a one-file pair of these files reads anywhere from 0.9688 to 1.0100. Every copy must count one sample in each state
// a round. (2) The raw line of a copy still parses with src/buster/tools/ci/bench-run.c's format, and carries its copy
// fields.
// (3) wfb_make_copies makes byte-identical executable files with distinct inodes and paths of one length, and
// wfb_remove_copies removes them. (4) A copy gets its arm's whole argv: a fresh copy of sh, given 1,500 arguments
// past its script (more than the 254 an earlier draft kept), exits 0 only if every one arrived in order.
static int wfb_self_test_copies(void)
{
    int result = 1;
    static WfbPairSample samples[128];
    const uint64_t self_ns[4] = {
        1000000u,
        995000u,
        1027000u,
        1010000u,
    };
    uint64_t other_ns[4];
    uint64_t round0_ns[4];
    for (uint32_t unit = 0u; unit < 4u; unit += 1u)
    {
        other_ns[unit] = self_ns[unit] + self_ns[unit] * 3u / 100u;
        round0_ns[unit] = other_ns[unit] + other_ns[unit] * 2u / 100u;
    }
    uint8_t order[8];
    for (uint32_t position = 0u; position < 8u; position += 1u)
    {
        order[position] = (uint8_t)wfb_pair_order(position, BUSTER_WFB_DEFAULT_REPEAT);
    }
    WfbArmSummary units[4];
    WfbCopySummary arms[2];
    const uint32_t count = wfb_self_test_sequence(samples, 7u, order, 8u, false, self_ns, other_ns, round0_ns, 3u);
    wfb_pair_summarize(samples, count, 4u, units);
    wfb_copies_summarize(units, 2u, 2u, arms);
    const double ratio = wfb_mean_ratio(arms[1].self_mean_ns, arms[1].self_copies, arms[0].self_mean_ns, arms[0].self_copies);
    const double other_ratio = wfb_mean_ratio(arms[1].other_mean_ns, arms[1].other_copies, arms[0].other_mean_ns, arms[0].other_copies);
    const double spread = wfb_copy_spread(&arms[0]);
    const double want_ratio = (995000.0 + 1010000.0) / (1000000.0 + 1027000.0);
    bool counts = arms[0].self_copies == 2u && arms[1].self_copies == 2u && arms[0].other_copies == 2u && arms[1].other_copies == 2u;
    for (uint32_t unit = 0u; unit < 4u; unit += 1u)
    {
        counts = counts && units[unit].self.count == 7u && units[unit].other.count == 7u;
    }
    const bool summary_ok = counts && fabs(ratio - want_ratio) < 1e-12 && fabs(other_ratio - want_ratio) < 1e-12 && fabs(spread - 0.027) < 1e-12;
    const double one_file_low = (double)self_ns[1] / (double)self_ns[2];
    const double one_file_high = (double)self_ns[3] / (double)self_ns[0];

    char line[512];
    const WfbRun run = {
        .wall_ns = 12345678u,
        .maxrss_kb = 4096,
        .faults = 321,
    };
    wfb_format_sample(line, sizeof(line), "sample", 3u, 5u, "main", "main", true, &run, 1, 1);
    unsigned round = 0u;
    char label[64];
    char previous[64];
    char state[16];
    unsigned long long wall_ns = 0u;
    const int matched = sscanf(line, "sample round=%u slot=%*u label=%63s prev=%63s state=%15s wall_ns=%llu", &round, label, previous, state, &wall_ns);
    const bool line_ok = matched == 5 && round == 3u && strcmp(label, "main") == 0 && strcmp(previous, "main") == 0 && strcmp(state, "self") == 0 && wall_ns == 12345678u &&
                         strstr(line, " rss_kb=4096 copy=1 prev_copy=1") != NULL;
    wfb_format_sample(line, sizeof(line), "warmup", 0u, 0u, "main", "-", false, &run, 0, -1);
    const bool first_ok = strstr(line, " state=other ") != NULL && strstr(line, " copy=0 prev_copy=-") != NULL;

    bool files_ok = false;
    bool forward_ok = false;
    const char* tmp = getenv("TMPDIR");
    char dir[4096];
    snprintf(dir, sizeof(dir), "%s/wf_bench-self-test-XXXXXX", (tmp != NULL && tmp[0] != '\0') ? tmp : "/tmp");
    if (mkdtemp(dir) != NULL)
    {
        static char paths[3][4096];
        const char* const sources[1] = {
            "/proc/self/exe",
        };
        if (wfb_make_copies(dir, sources, 1u, 3u, paths))
        {
            struct stat self_st;
            struct stat st[3];
            // The caller runs these copies. Its umask may withhold execute permission from everyone else.
            files_ok = stat("/proc/self/exe", &self_st) == 0;
            for (uint32_t i = 0u; files_ok && i < 3u; i += 1u)
            {
                files_ok = stat(paths[i], &st[i]) == 0 && st[i].st_size == self_st.st_size && (st[i].st_mode & S_IXUSR) != 0 && st[i].st_ino != self_st.st_ino &&
                           strlen(paths[i]) == strlen(paths[0]);
                for (uint32_t j = 0u; files_ok && j < i; j += 1u)
                {
                    files_ok = st[i].st_ino != st[j].st_ino;
                }
            }
            FILE* a = fopen("/proc/self/exe", "rb");
            FILE* b = fopen(paths[2], "rb");
            bool same = a != NULL && b != NULL;
            while (same)
            {
                const int ca = fgetc(a);
                const int cb = fgetc(b);
                same = ca == cb;
                if (ca == EOF)
                {
                    break;
                }
            }
            files_ok = files_ok && same;
            if (a != NULL)
            {
                fclose(a);
            }
            if (b != NULL)
            {
                fclose(b);
            }
            wfb_remove_copies(paths, 3u);
            for (uint32_t i = 0u; i < 3u; i += 1u)
            {
                files_ok = files_ok && access(paths[i], F_OK) != 0;
            }
        }
        char sh_path[4096];
        if (wfb_resolve_command("sh", sh_path, sizeof(sh_path)))
        {
            static char shell_copy[1][4096];
            const char* const shell_source[1] = {
                sh_path,
            };
            if (wfb_make_copies(dir, shell_source, 1u, 1u, shell_copy))
            {
                static char numbers[BUSTER_WFB_SELF_TEST_ARGS][16];
                static char* arm[BUSTER_WFB_SELF_TEST_ARGS + 5u];
                arm[0] = (char*)"sh";
                arm[1] = (char*)"-c";
                arm[2] = (char*)"[ \"$#\" -eq 1500 ] && [ \"$1\" = a0 ] && [ \"${750}\" = a749 ] && [ \"${1500}\" = a1499 ]";
                arm[3] = (char*)"wfb";
                for (uint32_t i = 0u; i < BUSTER_WFB_SELF_TEST_ARGS; i += 1u)
                {
                    snprintf(numbers[i], sizeof(numbers[i]), "a%u", i);
                    arm[4u + i] = numbers[i];
                }
                arm[4u + BUSTER_WFB_SELF_TEST_ARGS] = NULL;
                char** forwarded = wfb_copy_argv(arm, shell_copy[0]);
                forward_ok = forwarded != NULL && forwarded[0] == shell_copy[0] && forwarded[4u + BUSTER_WFB_SELF_TEST_ARGS - 1u] == numbers[BUSTER_WFB_SELF_TEST_ARGS - 1u] &&
                             forwarded[4u + BUSTER_WFB_SELF_TEST_ARGS] == NULL && wfb_spawn_wait4(forwarded, NULL);
                free(forwarded);
                wfb_remove_copies(shell_copy, 1u);
            }
        }
        files_ok = rmdir(dir) == 0 && files_ok;
    }
    const char* const scratch_wrong = wfb_self_test_scratch(tmp != NULL && tmp[0] != '\0' ? tmp : "/tmp");
    char resolved[4096];
    const bool resolve_ok = wfb_resolve_command("sh", resolved, sizeof(resolved)) && strchr(resolved, '/') != NULL &&
                            wfb_resolve_command("/proc/self/exe", resolved, sizeof(resolved)) && strcmp(resolved, "/proc/self/exe") == 0;
    if (!summary_ok)
    {
        fprintf(stderr, "FAIL self-test copies 1 (arms over copies): ratio %.6f (want %.6f), after other %.6f, main's spread %.4f (want 0.0270), counts %u %u %u %u\n", ratio,
                want_ratio, other_ratio, spread, units[0].self.count, units[1].self.count, units[2].self.count, units[3].self.count);
    }
    else if (!line_ok || !first_ok)
    {
        fprintf(stderr, "FAIL self-test copies 2 (raw line): '%s'\n", line);
    }
    else if (!files_ok || !resolve_ok)
    {
        fprintf(stderr, "FAIL self-test copies 3 (fresh files in %s): files %d, command lookup %d\n", dir, (int)files_ok, (int)resolve_ok);
    }
    else if (scratch_wrong != NULL)
    {
        fprintf(stderr, "FAIL self-test copies 5: the temporary directory of a run that is %s\n", scratch_wrong);
    }
    else if (!forward_ok)
    {
        fprintf(stderr, "FAIL self-test copies 4 (a copy of sh did not get all %u arguments)\n", BUSTER_WFB_SELF_TEST_ARGS);
    }
    else
    {
        printf("wf_bench --self-test: --copies 5/5 PASS (two arms of two copies: head/main %.4f over the copies' means where one file each reads %.4f to %.4f, "
               "main's copies spread %.2f%%; raw lines keep bench-run.c's fields; fresh files are byte-identical with distinct inodes and removed; "
               "a copy of sh got all %u arguments; nine ends of a run leave its temporary directory as they should)\n",
               ratio, one_file_low, one_file_high, spread * 100.0, BUSTER_WFB_SELF_TEST_ARGS);
        result = 0;
    }
    return result;
}

#define BUSTER_WFB_MAX_PLACEMENTS 16u
#define BUSTER_WFB_MAX_PLACEMENT_ARMS 2u
#define BUSTER_WFB_HOT_SYM_COUNT 10u
#define BUSTER_WFB_HOT_ENGINE_REQUIRED 7u
#define BUSTER_WFB_HOT_CXX_REQUIRED 7u
#define BUSTER_WFB_HOT_LINKER_REQUIRED 4u
#define BUSTER_WFB_MAX_ELF_BYTES (UINT64_C(256) << 20)

// The functions whose page offsets a program's placements must vary. Every binary has the first `required`; all have one
// after them, or none. The names end with the array or with a NULL.
typedef struct WfbHotSet WfbHotSet;
struct WfbHotSet
{
    const char* names[BUSTER_WFB_HOT_SYM_COUNT];
    uint32_t required;
    const char* note; // what a pass says besides
};

// buster-cc or buster-wf, buster-opt, buster-cxx, and buster-ld.
static const WfbHotSet wfb_hot_driver = { { BUSTER_WF_HOT_ENGINE }, BUSTER_WFB_HOT_ENGINE_REQUIRED, "; none of buster-opt's own functions: in a buster-opt, its walks are UNCHECKED" };
static const WfbHotSet wfb_hot_optimizer = { { BUSTER_WF_HOT_OPTIMIZER }, BUSTER_WFB_HOT_SYM_COUNT, "" };
static const WfbHotSet wfb_hot_cxx = { { BUSTER_WF_HOT_CXX }, BUSTER_WFB_HOT_CXX_REQUIRED, "" };
static const WfbHotSet wfb_hot_linker = { { BUSTER_WF_HOT_LINKER }, BUSTER_WFB_HOT_LINKER_REQUIRED, "" };

static uint32_t wfb_hot_count(const WfbHotSet* set)
{
    uint32_t count = 0u;
    while (count < BUSTER_WFB_HOT_SYM_COUNT && set->names[count] != NULL)
    {
        count += 1u;
    }
    return count;
}

// Reads the virtual addresses of the set's functions from an in-memory ELF64 little-endian image, which must have the
// required ones: 0 for another that it doesn't have.
static bool wfb_parse_elf_hot_addrs(const uint8_t* buf, size_t len, const WfbHotSet* set, uint64_t addrs[BUSTER_WFB_HOT_SYM_COUNT], char* err, size_t err_cap)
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
                            for (uint32_t k = 0u; k < wfb_hot_count(set); k += 1u)
                            {
                                if (strcmp(name, set->names[k]) == 0)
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
                const uint32_t required_mask = (1u << set->required) - 1u;
                if ((found_mask & required_mask) == required_mask)
                {
                    ok = true;
                }
                else
                {
                    for (uint32_t k = 0u; k < set->required; k += 1u)
                    {
                        if ((found_mask & (1u << k)) == 0u)
                        {
                            snprintf(err, err_cap, "missing required symbol '%s'", set->names[k]);
                            break;
                        }
                    }
                }
            }
        }
    }
    return ok;
}

static bool wfb_read_elf_hot_addrs(const char* path, const WfbHotSet* set, uint64_t addrs[BUSTER_WFB_HOT_SYM_COUNT], char* err, size_t err_cap)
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
                    ok = wfb_parse_elf_hot_addrs(buf, size, set, addrs, err, err_cap);
                }
                free(buf);
            }
        }
        close(fd);
    }
    return ok;
}

// Verifies pairwise distinct (addr & 0xfff) for every symbol of the set across `count` placement binaries, and at least
// `line_places` different places of each in its 64-byte line.
static bool wfb_verify_placements(const uint64_t addrs[][BUSTER_WFB_HOT_SYM_COUNT], const WfbHotSet* set, uint32_t line_places, const char* const* paths, uint32_t count, FILE* out, FILE* err_out)
{
    bool ok = true;
    for (uint32_t i = 0u; i < count; i += 1u)
    {
        if (out != NULL)
        {
            fprintf(out, "placement[%u] %s:\n", i, paths[i]);
            for (uint32_t k = 0u; k < wfb_hot_count(set); k += 1u)
            {
                const uint64_t a = addrs[i][k];
                if (a != 0u)
                {
                    fprintf(out, "  %-28s 0x%016llx (page_off=0x%03llx line_off=0x%02llx)\n",
                            set->names[k], (unsigned long long)a, (unsigned long long)(a & 0xfffu), (unsigned long long)(a & 0x3fu));
                }
            }
        }
    }
    uint32_t min_line_distinct = count;
    uint32_t checked = 0u;
    for (uint32_t k = 0u; k < wfb_hot_count(set); k += 1u)
    {
        uint32_t present = 0u;
        for (uint32_t i = 0u; i < count; i += 1u)
        {
            present += addrs[i][k] != 0u ? 1u : 0u;
        }
        if (present == 0u)
        {
            continue;
        }
        if (present != count)
        {
            if (err_out != NULL)
            {
                fprintf(err_out, "wf_bench: only %u of %u placements have %s\n", present, count, set->names[k]);
            }
            ok = false;
            continue;
        }
        checked += 1u;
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
                                set->names[k], i, paths[i], (unsigned long long)ai, j, paths[j], (unsigned long long)aj,
                                (unsigned long long)(ai & 0xfffu));
                    }
                    ok = false;
                }
            }
        }
        if (line_distinct < line_places)
        {
            if (err_out != NULL)
            {
                fprintf(err_out, "wf_bench: %s has %u places in its 64-byte line, and %u were asked for\n", set->names[k], line_distinct, line_places);
            }
            ok = false;
        }
        if (line_distinct < min_line_distinct)
        {
            min_line_distinct = line_distinct;
        }
    }
    if (ok && out != NULL)
    {
        fprintf(out, "check-placements: PASS (%u binaries, %u/%u symbols have %u distinct addr & 0xfff; min distinct addr & 0x3f = %u%s)\n",
                count, checked, checked, count, min_line_distinct, set->note);
    }
    return ok;
}

// Verifies that base and head, built at the same `count` pads in the same order, have equal (addr & 0xfff) for every
// symbol at each pad: a function the change moved is timed at another placement than the base's, so that pad's ratio
// holds the layout's effect as well as the code's (#5237).
static bool wfb_verify_placement_arms(const uint64_t base[][BUSTER_WFB_HOT_SYM_COUNT], const uint64_t head[][BUSTER_WFB_HOT_SYM_COUNT], const WfbHotSet* set,
                                      const char* const* base_paths, const char* const* head_paths, uint32_t count, FILE* out, FILE* err_out)
{
    bool ok = true;
    uint32_t checked = 0u;
    for (uint32_t i = 0u; i < count; i += 1u)
    {
        for (uint32_t k = 0u; k < wfb_hot_count(set); k += 1u)
        {
            const uint64_t base_off = base[i][k] & 0xfffu;
            const uint64_t head_off = head[i][k] & 0xfffu;
            checked += i == 0u && base[i][k] != 0u ? 1u : 0u;
            if (base_off != head_off || (base[i][k] == 0u) != (head[i][k] == 0u))
            {
                if (err_out != NULL)
                {
                    fprintf(err_out, "wf_bench: placement MISMATCH for %s: base [%u] %s has addr & 0xfff == 0x%03llx, head [%u] %s has 0x%03llx\n",
                            set->names[k], i, base_paths[i], (unsigned long long)base_off, i, head_paths[i], (unsigned long long)head_off);
                }
                ok = false;
            }
        }
    }
    if (ok && out != NULL)
    {
        fprintf(out, "check-placements: PASS (base and head have equal addr & 0xfff for %u/%u symbols at each of %u pads)\n", checked, checked, count);
    }
    return ok;
}

// --check-placements BIN1 BIN2... [::: HEAD1 HEAD2...]: one arm's placements must differ from one another; with a
// second arm after ":::", its own must differ too, and each must match the first arm's at the same position. Every
// check runs even when an earlier one failed, so one run names every collision and mismatch.
static int wfb_check_placements_cmd(const char* const* args, uint32_t arg_count, const WfbHotSet* set, uint32_t line_places)
{
    int result = 1;
    const char* const* arm_paths[BUSTER_WFB_MAX_PLACEMENT_ARMS] = {
        args,
        NULL,
    };
    uint32_t arm_sizes[BUSTER_WFB_MAX_PLACEMENT_ARMS] = {
        0u,
        0u,
    };
    uint32_t arm_count = 1u;
    for (uint32_t i = 0u; i < arg_count; i += 1u)
    {
        if (strcmp(args[i], ":::") != 0)
        {
            if (arm_count <= BUSTER_WFB_MAX_PLACEMENT_ARMS)
            {
                arm_sizes[arm_count - 1u] += 1u;
            }
        }
        else
        {
            if (arm_count < BUSTER_WFB_MAX_PLACEMENT_ARMS)
            {
                arm_paths[arm_count] = args + i + 1u;
            }
            arm_count += 1u;
        }
    }
    const uint32_t count = arm_sizes[0];
    if (arm_count > BUSTER_WFB_MAX_PLACEMENT_ARMS || count < 2u || count > BUSTER_WFB_MAX_PLACEMENTS || (arm_count == 2u && arm_sizes[1] != count))
    {
        fprintf(stderr, "wf_bench: --check-placements takes 2 to %u binaries, or as many of the base, ::: and as many of the head at the same pads; got %u arms of %u and %u\n",
                BUSTER_WFB_MAX_PLACEMENTS, arm_count, arm_sizes[0], arm_sizes[1]);
        result = 2;
    }
    else
    {
        uint64_t addrs[BUSTER_WFB_MAX_PLACEMENT_ARMS][BUSTER_WFB_MAX_PLACEMENTS][BUSTER_WFB_HOT_SYM_COUNT];
        bool read_ok = true;
        for (uint32_t arm = 0u; arm < arm_count; arm += 1u)
        {
            for (uint32_t i = 0u; read_ok && i < count; i += 1u)
            {
                char err[256];
                if (!wfb_read_elf_hot_addrs(arm_paths[arm][i], set, addrs[arm][i], err, sizeof(err)))
                {
                    fprintf(stderr, "wf_bench: --check-placements: %s: %s\n", arm_paths[arm][i], err);
                    read_ok = false;
                }
            }
        }
        bool verified = read_ok;
        for (uint32_t arm = 0u; read_ok && arm < arm_count; arm += 1u)
        {
            verified = wfb_verify_placements(addrs[arm], set, line_places, arm_paths[arm], count, stdout, stderr) && verified;
        }
        if (read_ok && arm_count == 2u)
        {
            verified = wfb_verify_placement_arms(addrs[0], addrs[1], set, arm_paths[0], arm_paths[1], count, stdout, stderr) && verified;
        }
        result = verified ? 0 : 1;
    }
    return result;
}

// The set for programs that are some driver of C: buster-opt's as soon as one of them has a function that only buster-opt has. So one of its functions
// that has another name now, or a program that isn't a buster-opt among those that are, is missing and not overlooked.
static const WfbHotSet* wfb_hot_set_of(const char* const* args, uint32_t arg_count)
{
    const WfbHotSet* set = &wfb_hot_driver;
    for (uint32_t i = 0u; i < arg_count; i += 1u)
    {
        uint64_t addrs[BUSTER_WFB_HOT_SYM_COUNT] = { 0 };
        char err[256];
        if (strcmp(args[i], ":::") != 0)
        {
            // What it lacks doesn't matter here, nor whether it can be read: the check itself says so.
            (void)wfb_read_elf_hot_addrs(args[i], &wfb_hot_optimizer, addrs, err, sizeof(err));
        }
        for (uint32_t k = 0u; k < wfb_hot_count(&wfb_hot_optimizer); k += 1u)
        {
            bool shared = false;
            for (uint32_t n = 0u; n < wfb_hot_count(&wfb_hot_driver); n += 1u)
            {
                shared = shared || strcmp(wfb_hot_optimizer.names[k], wfb_hot_driver.names[n]) == 0;
            }
            set = addrs[k] != 0u && !shared ? &wfb_hot_optimizer : set;
        }
    }
    return set;
}

// Builds a minimal valid ELF64 image in `buf` with the first `sym_count` functions of the set for --self-test. One whose address is 0 is
// only named there and not defined.
static size_t wfb_make_test_elf(uint8_t* buf, size_t cap, uint16_t e_type, const WfbHotSet* set, const uint64_t addrs[BUSTER_WFB_HOT_SYM_COUNT], uint32_t sym_count)
{
    size_t total = 0u;
    const size_t str_off = sizeof(Elf64_Ehdr);
    size_t str_len = 1u;
    uint32_t name_offs[BUSTER_WFB_HOT_SYM_COUNT];
    for (uint32_t k = 0u; k < sym_count; k += 1u)
    {
        name_offs[k] = (uint32_t)str_len;
        str_len += strlen(set->names[k]) + 1u;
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
            memcpy(buf + str_off + name_offs[k], set->names[k], strlen(set->names[k]) + 1u);
            Elf64_Sym sym;
            memset(&sym, 0, sizeof(sym));
            sym.st_name = name_offs[k];
            sym.st_info = ELF64_ST_INFO(STB_LOCAL, STT_FUNC);
            sym.st_shndx = addrs[k] != 0u ? 1u : SHN_UNDEF;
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

// The command's refusals: each argument list must return 2, the usage status. The paths name no file, so a list that
// was taken as well-formed would return 1 from the reader instead.
static bool wfb_self_test_placement_args(void)
{
    static const char* const lists[][8] = {
        {
            NULL,
        },
        {
            "/nonexistent/b0",
            NULL,
        },
        {
            "/nonexistent/b0",
            ":::",
            "/nonexistent/h0",
            NULL,
        },
        {
            "/nonexistent/b0",
            "/nonexistent/b1",
            ":::",
            "/nonexistent/h0",
            NULL,
        },
        {
            "/nonexistent/b0",
            "/nonexistent/b1",
            ":::",
            "/nonexistent/h0",
            "/nonexistent/h1",
            "/nonexistent/h2",
            NULL,
        },
        {
            "/nonexistent/b0",
            "/nonexistent/b1",
            ":::",
            NULL,
        },
        {
            ":::",
            "/nonexistent/h0",
            "/nonexistent/h1",
            NULL,
        },
        {
            "/nonexistent/b0",
            "/nonexistent/b1",
            ":::",
            "/nonexistent/h0",
            "/nonexistent/h1",
            ":::",
            "/nonexistent/x0",
            "/nonexistent/x1",
        },
    };
    const char* const well_formed[5] = {
        "/nonexistent/b0",
        "/nonexistent/b1",
        ":::",
        "/nonexistent/h0",
        "/nonexistent/h1",
    };
    const char* too_many[BUSTER_WFB_MAX_PLACEMENTS + 1u];
    for (uint32_t i = 0u; i < BUSTER_WFB_MAX_PLACEMENTS + 1u; i += 1u)
    {
        too_many[i] = "/nonexistent/b";
    }
    const int saved_stderr = wfb_silence_stderr();
    bool ok = wfb_check_placements_cmd(well_formed, 5u, &wfb_hot_driver, 0u) == 1 && wfb_check_placements_cmd(too_many, BUSTER_WFB_MAX_PLACEMENTS + 1u, &wfb_hot_driver, 0u) == 2;
    for (uint32_t list = 0u; list < sizeof(lists) / sizeof(lists[0]); list += 1u)
    {
        uint32_t count = 0u;
        while (count < 8u && lists[list][count] != NULL)
        {
            count += 1u;
        }
        ok = wfb_check_placements_cmd(lists[list], count, &wfb_hot_driver, 0u) == 2 && ok;
    }
    wfb_restore_stderr(saved_stderr);
    return ok;
}

// Writes the test's program for `set` with `addrs` to `path`.
static bool wfb_write_test_elf(const char* path, const WfbHotSet* set, const uint64_t addrs[BUSTER_WFB_HOT_SYM_COUNT])
{
    uint8_t elf[2048];
    const size_t size = wfb_make_test_elf(elf, sizeof(elf), ET_EXEC, set, addrs, wfb_hot_count(set));
    FILE* const file = size > 0u ? fopen(path, "wb") : NULL;
    const bool written = file != NULL && fwrite(elf, 1u, size, file) == size;
    return file != NULL && fclose(file) == 0 && written;
}

// What `--check-placements` without a list makes of the drivers of C: two buster-cc and two buster-opt pass, each by its own list. A buster-opt
// is one by any function that only it has, so two whose walk has another name are refused, and so is a buster-cc beside one.
static bool wfb_self_test_placement_sets(const uint64_t a0[BUSTER_WFB_HOT_SYM_COUNT], const uint64_t a1[BUSTER_WFB_HOT_SYM_COUNT])
{
    char room[] = "/tmp/wf-bench-places.XXXXXX";
    const bool made = mkdtemp(room) != NULL;
    bool ok = made;
    char paths[6][64];
    uint32_t named = 0u; // the paths that are set, whether their files were written whole, in part or not at all
    const char* const names[6] = { "cc0", "cc1", "opt0", "opt1", "renamed0", "renamed1" };
    for (uint32_t i = 0u; ok && i < 6u; i += 1u)
    {
        uint64_t addrs[BUSTER_WFB_HOT_SYM_COUNT];
        memcpy(addrs, i % 2u == 0u ? a0 : a1, sizeof(addrs));
        // The renamed ones have only one of buster-opt's own left, the walk over bodies.
        for (uint32_t k = 0u; i >= 4u && k < BUSTER_WFB_HOT_SYM_COUNT; k += 1u)
        {
            const char* const name = wfb_hot_optimizer.names[k];
            addrs[k] = strcmp(name, "wf_sink_walk_expr") == 0 || strcmp(name, "wf_eval_expr_base") == 0 || strcmp(name, "wf_lower_function_body_base") == 0 || strcmp(name, "wf_opt_ssa_finalize") == 0 ? 0u : addrs[k];
        }
        snprintf(paths[i], sizeof(paths[i]), "%s/%s", room, names[i]);
        named = i + 1u;
        ok = wfb_write_test_elf(paths[i], i < 2u ? &wfb_hot_driver : &wfb_hot_optimizer, addrs);
    }
    static const struct
    {
        uint32_t first;
        uint32_t second;
        bool optimizer;
        int status;
    } cases[] = {
        { 0u, 1u, false, 0 },
        { 2u, 3u, true, 0 },
        { 4u, 5u, true, 1 },
        { 0u, 3u, true, 1 },
        { 2u, 1u, true, 1 },
    };
    for (uint32_t c = 0u; ok && c < sizeof(cases) / sizeof(cases[0]); c += 1u)
    {
        const char* const pair[2] = { paths[cases[c].first], paths[cases[c].second] };
        const WfbHotSet* const set = wfb_hot_set_of(pair, 2u);
        fflush(NULL);
        const pid_t child = fork();
        if (child == 0)
        {
            (void)wfb_silence_stderr();
            (void)dup2(2, 1);
            const int found = wfb_check_placements_cmd(pair, 2u, set, 0u);
            fflush(NULL);
            _exit(found);
        }
        int status = 0;
        ok = child > 0 && waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == cases[c].status && (set == &wfb_hot_optimizer) == cases[c].optimizer;
    }
    for (uint32_t i = 0u; i < named; i += 1u)
    {
        (void)unlink(paths[i]);
    }
    if (made)
    {
        ok = rmdir(room) == 0 && ok;
    }
    return ok;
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
        0x401270u,
        0x401250u,
        0x5630f0u,
        0x563ad0u,
        0x5696e0u,
    };
    const uint64_t a1[BUSTER_WFB_HOT_SYM_COUNT] = {
        0x486290u,
        0x4857d0u,
        0x48a890u,
        0x489650u,
        0x488010u,
        0x401660u,
        0x401640u,
        0x564690u,
        0x565070u,
        0x56a780u,
    };
    const uint64_t a2[BUSTER_WFB_HOT_SYM_COUNT] = {
        0x086690u,
        0x085bd0u,
        0x08bc90u,
        0x08aa50u,
        0x088410u,
        0x001a60u,
        0x001a40u,
    };
    // Exact p0 vs p2096 blind spot: +0x1000 page shift preserves all low 12 bits!
    const uint64_t a_dup[BUSTER_WFB_HOT_SYM_COUNT] = {
        0x4cb280u,
        0x4ca7c0u,
        0x4cf6c0u,
        0x4ce480u,
        0x4cd000u,
        0x402270u,
        0x402250u,
    };
    const size_t n0 = wfb_make_test_elf(elf0, sizeof(elf0), ET_EXEC, &wfb_hot_driver, a0, BUSTER_WFB_HOT_ENGINE_REQUIRED);
    const size_t n1 = wfb_make_test_elf(elf1, sizeof(elf1), ET_EXEC, &wfb_hot_driver, a1, BUSTER_WFB_HOT_ENGINE_REQUIRED);
    const size_t n2 = wfb_make_test_elf(elf2_pie, sizeof(elf2_pie), ET_DYN, &wfb_hot_driver, a2, BUSTER_WFB_HOT_ENGINE_REQUIRED);
    const size_t nr = wfb_make_test_elf(elf_rel, sizeof(elf_rel), ET_REL, &wfb_hot_driver, a1, BUSTER_WFB_HOT_ENGINE_REQUIRED);
    const size_t nd = wfb_make_test_elf(elf_dup, sizeof(elf_dup), ET_EXEC, &wfb_hot_driver, a_dup, BUSTER_WFB_HOT_ENGINE_REQUIRED);
    const size_t ns = wfb_make_test_elf(elf_short, sizeof(elf_short), ET_EXEC, &wfb_hot_driver, a0, BUSTER_WFB_HOT_ENGINE_REQUIRED - 1u);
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
                          wfb_parse_elf_hot_addrs(elf0, n0, &wfb_hot_driver, parsed[0], err, sizeof(err)) &&
                          wfb_parse_elf_hot_addrs(elf1, n1, &wfb_hot_driver, parsed[1], err, sizeof(err)) &&
                          wfb_parse_elf_hot_addrs(elf2_pie, n2, &wfb_hot_driver, parsed[2], err, sizeof(err)) &&
                          wfb_parse_elf_hot_addrs(elf0, n0, &wfb_hot_driver, parsed_dup[0], err, sizeof(err)) &&
                          wfb_parse_elf_hot_addrs(elf_dup, nd, &wfb_hot_driver, parsed_dup[1], err, sizeof(err));
    const bool ok_distinct = ok_parse && wfb_verify_placements(parsed, &wfb_hot_driver, 0u, labels3, 3u, NULL, NULL);
    const bool ok_reject_rel = nr > 0u && !wfb_parse_elf_hot_addrs(elf_rel, nr, &wfb_hot_driver, tmp, err, sizeof(err));
    const bool ok_reject_page_shift = ok_parse && !wfb_verify_placements(parsed_dup, &wfb_hot_driver, 0u, labels2, 2u, NULL, NULL);
    // Base and head at two pads: a head whose every function moved by whole pages keeps the base's page offsets and
    // passes; one whose last warm function sits 16 bytes further at the second pad alone does not, though its own
    // placements still differ from each other.
    uint64_t base_arm[2][BUSTER_WFB_HOT_SYM_COUNT];
    uint64_t head_arm[2][BUSTER_WFB_HOT_SYM_COUNT];
    uint64_t moved_arm[2][BUSTER_WFB_HOT_SYM_COUNT];
    for (uint32_t k = 0u; k < BUSTER_WFB_HOT_SYM_COUNT; k += 1u)
    {
        base_arm[0][k] = a0[k];
        base_arm[1][k] = a1[k];
        head_arm[0][k] = a0[k] + 0x1000u;
        head_arm[1][k] = a1[k] + 0x3000u;
        moved_arm[0][k] = head_arm[0][k];
        moved_arm[1][k] = head_arm[1][k] + (k == BUSTER_WFB_HOT_ENGINE_REQUIRED - 1u ? 16u : 0u);
    }
    const bool ok_arms = wfb_verify_placement_arms(base_arm, head_arm, &wfb_hot_driver, labels2, labels2, 2u, NULL, NULL);
    const bool ok_reject_moved = wfb_verify_placements(moved_arm, &wfb_hot_driver, 0u, labels2, 2u, NULL, NULL) && !wfb_verify_placement_arms(base_arm, moved_arm, &wfb_hot_driver, labels2, labels2, 2u, NULL, NULL);
    // Two buster-opt. Each of its functions counts: one that stands still at both pads is refused, and so is one that has another name in one
    // program or in all. Between base and head, one that is gone isn't at the place of one at the start of a page.
    uint64_t opt[2][BUSTER_WFB_HOT_SYM_COUNT];
    const uint32_t opt_count = wfb_hot_count(&wfb_hot_optimizer);
    const size_t no0 = wfb_make_test_elf(elf0, sizeof(elf0), ET_EXEC, &wfb_hot_optimizer, a0, opt_count);
    const size_t no1 = wfb_make_test_elf(elf1, sizeof(elf1), ET_EXEC, &wfb_hot_optimizer, a1, opt_count);
    const bool ok_opt = opt_count == BUSTER_WFB_HOT_SYM_COUNT && no0 > 0u && no1 > 0u && wfb_parse_elf_hot_addrs(elf0, no0, &wfb_hot_optimizer, opt[0], err, sizeof(err)) &&
                        wfb_parse_elf_hot_addrs(elf1, no1, &wfb_hot_optimizer, opt[1], err, sizeof(err)) && memcmp(opt[1], a1, sizeof(a1)) == 0 &&
                        wfb_verify_placements(opt, &wfb_hot_optimizer, 0u, labels2, 2u, NULL, NULL);
    bool ok_reject_opt = ok_opt;
    bool ok_reject_absent = ok_opt;
    bool ok_reject_aligned = ok_opt;
    for (uint32_t k = 0u; k < opt_count; k += 1u)
    {
        uint64_t still[2][BUSTER_WFB_HOT_SYM_COUNT];
        memcpy(still[0], a0, sizeof(a0));
        memcpy(still[1], a1, sizeof(a1));
        still[1][k] = still[0][k] + 0x1000u;
        ok_reject_opt = ok_reject_opt && !wfb_verify_placements(still, &wfb_hot_optimizer, 0u, labels2, 2u, NULL, NULL);
        still[1][k] = 0u;
        const size_t without = wfb_make_test_elf(elf0, sizeof(elf0), ET_EXEC, &wfb_hot_optimizer, still[1], opt_count);
        ok_reject_absent = ok_reject_absent && without > 0u && !wfb_parse_elf_hot_addrs(elf0, without, &wfb_hot_optimizer, tmp, err, sizeof(err)) &&
                           strstr(err, wfb_hot_optimizer.names[k]) != NULL && !wfb_verify_placements(still, &wfb_hot_optimizer, 0u, labels2, 2u, NULL, NULL);
        memcpy(still[1], still[0], sizeof(still[0]));
        still[0][k] = 0x56a000u;
        still[1][k] = 0u;
        ok_reject_aligned = ok_reject_aligned && !wfb_verify_placement_arms(still, still + 1, &wfb_hot_optimizer, labels2, labels2, 1u, NULL, NULL);
    }
    const bool ok_chosen = wfb_self_test_placement_sets(a0, a1);
    const bool ok_reject_args = wfb_self_test_placement_args();
    // The linker's functions, at four places 16 bytes apart: a pass with four places in the line, and not with whole lines
    // between them, which differ in the page alone.
    uint64_t linker[2][4][BUSTER_WFB_HOT_SYM_COUNT];
    const char* const labels4[4] = {
        "p0",
        "p1",
        "p2",
        "p3",
    };
    bool ok_linker = true;
    for (uint32_t i = 0u; i < 8u; i += 1u)
    {
        uint64_t moved[BUSTER_WFB_HOT_SYM_COUNT];
        for (uint32_t k = 0u; k < BUSTER_WFB_HOT_SYM_COUNT; k += 1u)
        {
            moved[k] = a0[k] + (i < 4u ? 16u : 64u) * (i % 4u);
        }
        const size_t size = wfb_make_test_elf(elf0, sizeof(elf0), ET_EXEC, &wfb_hot_linker, moved, wfb_hot_count(&wfb_hot_linker));
        ok_linker = size > 0u && wfb_parse_elf_hot_addrs(elf0, size, &wfb_hot_linker, linker[i / 4u][i % 4u], err, sizeof(err)) && ok_linker;
    }
    ok_linker = ok_linker && wfb_verify_placements(linker[0], &wfb_hot_linker, 4u, labels4, 4u, NULL, NULL) && wfb_verify_placements(linker[1], &wfb_hot_linker, 0u, labels4, 4u, NULL, NULL);
    const bool ok_reject_lines = ok_linker && !wfb_verify_placements(linker[1], &wfb_hot_linker, 2u, labels4, 4u, NULL, NULL);
    const size_t few = wfb_make_test_elf(elf0, sizeof(elf0), ET_EXEC, &wfb_hot_linker, a0, BUSTER_WFB_HOT_LINKER_REQUIRED - 1u);
    const bool ok_reject_linker = few > 0u && n1 > 0u && !wfb_parse_elf_hot_addrs(elf0, few, &wfb_hot_linker, tmp, err, sizeof(err)) &&
                                  !wfb_parse_elf_hot_addrs(elf1, no1, &wfb_hot_linker, tmp, err, sizeof(err));
    // C++'s list has seven functions. A program with others than these is read to its end too, and refused.
    const size_t of_cxx = wfb_make_test_elf(elf0, sizeof(elf0), ET_EXEC, &wfb_hot_cxx, a0, wfb_hot_count(&wfb_hot_cxx));
    const bool ok_cxx = of_cxx > 0u && wfb_parse_elf_hot_addrs(elf0, of_cxx, &wfb_hot_cxx, tmp, err, sizeof(err)) && tmp[0] == a0[0] && !wfb_parse_elf_hot_addrs(elf1, no1, &wfb_hot_cxx, tmp, err, sizeof(err));
    const bool ok_reject_missing = !wfb_parse_elf_hot_addrs(elf_short, ns, &wfb_hot_driver, tmp, err, sizeof(err));
    const bool ok_reject_trunc = !wfb_parse_elf_hot_addrs(elf0, 32u, &wfb_hot_driver, tmp, err, sizeof(err));
    if (!ok_parse || !ok_distinct || !ok_reject_rel || !ok_reject_page_shift || !ok_reject_missing || !ok_reject_trunc || !ok_arms || !ok_reject_moved || !ok_reject_args || !ok_opt ||
        !ok_reject_opt || !ok_reject_absent || !ok_reject_aligned || !ok_chosen || !ok_linker || !ok_reject_lines || !ok_reject_linker || !ok_cxx)
    {
        fprintf(stderr, "FAIL self-test placements (parse=%d distinct=%d reject_rel=%d reject_page_shift=%d reject_missing=%d reject_trunc=%d arms_match=%d reject_moved=%d reject_args=%d opt=%d reject_opt=%d reject_absent=%d reject_aligned=%d chosen=%d linker=%d reject_lines=%d reject_linker=%d cxx=%d)\n",
                (int)ok_parse, (int)ok_distinct, (int)ok_reject_rel, (int)ok_reject_page_shift, (int)ok_reject_missing, (int)ok_reject_trunc, (int)ok_arms, (int)ok_reject_moved, (int)ok_reject_args,
                (int)ok_opt, (int)ok_reject_opt, (int)ok_reject_absent, (int)ok_reject_aligned, (int)ok_chosen, (int)ok_linker, (int)ok_reject_lines, (int)ok_reject_linker, (int)ok_cxx);
    }
    else
    {
        printf("wf_bench --self-test: --check-placements 18/18 PASS (ET_EXEC + ET_DYN distinct low-12 + sub-line, base and head at equal offsets, buster-opt's ten functions, its list for programs that have one of them, the linker's at four places in the line; ET_REL, +0x1000 collision, missing symbol, truncated ELF, head function moved 16 bytes at one pad, each of buster-opt's unmoved, missing in one binary, in all or in one arm, whole lines between the linker's where places in the line were asked for, a driver taken for a linker, too few, too many, uneven, empty and third arms REJECTED)\n");
        result = 0;
    }
    return result;
}

// Writes `len` bytes to `path` and captures its (st_dev, st_ino) for survival assertions.
static bool wfb_test_write_file(const char* path, const char* bytes, size_t len, dev_t* dev_out, ino_t* ino_out)
{
    bool ok = false;
    const int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0)
    {
        const bool wrote = write(fd, bytes, len) == (ssize_t)len;
        const bool closed = close(fd) == 0;
        struct stat st;
        if (wrote && closed && lstat(path, &st) == 0 && S_ISREG(st.st_mode))
        {
            *dev_out = st.st_dev;
            *ino_out = st.st_ino;
            ok = true;
        }
    }
    return ok;
}

// Verifies `path` still exists as a regular file with the exact (st_dev, st_ino), size and contents.
static bool wfb_test_file_intact(const char* path, const char* bytes, size_t len, dev_t dev, ino_t ino)
{
    bool ok = false;
    struct stat st;
    if (lstat(path, &st) == 0 && S_ISREG(st.st_mode) && st.st_dev == dev && st.st_ino == ino && (size_t)st.st_size == len)
    {
        const int fd = open(path, O_RDONLY);
        if (fd >= 0)
        {
            char buf[64];
            if (len <= sizeof(buf) && read(fd, buf, len) == (ssize_t)len && memcmp(buf, bytes, len) == 0)
            {
                ok = true;
            }
            close(fd);
        }
    }
    return ok;
}

// Captures wfb_pair_print output into `buf` (NUL-terminated) so self-tests can inspect fixed-round vs sweep output.
static bool wfb_test_capture_pair_print(const WfbPairConfig* cfg, const char* const* labels, uint32_t arm_count, const WfbPairSample* samples, uint32_t sample_count,
                                        const WfbArmSummary* summary, uint32_t unit_count, char* buf, size_t cap)
{
    bool ok = false;
    buf[0] = '\0';
    FILE* tmp = tmpfile();
    if (tmp != NULL)
    {
        fflush(stdout);
        const int saved = dup(STDOUT_FILENO);
        if (saved >= 0)
        {
            if (dup2(fileno(tmp), STDOUT_FILENO) >= 0)
            {
                wfb_pair_print(cfg, labels, arm_count, samples, sample_count, summary, NULL, unit_count, 0.0);
                fflush(stdout);
                (void)dup2(saved, STDOUT_FILENO);
                if (fseek(tmp, 0L, SEEK_SET) == 0)
                {
                    const size_t got = fread(buf, 1u, cap - 1u, tmp);
                    buf[got] = '\0';
                    ok = got > 0u;
                }
            }
            close(saved);
        }
        fclose(tmp);
    }
    return ok;
}

// Spawns a child with stdout and stderr sent to /dev/null and returns its exit status (-1 on spawn/wait error).
static int wfb_test_spawn_rc(char* const* argv)
{
    int rc = -1;
    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_addopen(&fa, STDOUT_FILENO, "/dev/null", O_WRONLY, 0);
    posix_spawn_file_actions_addopen(&fa, STDERR_FILENO, "/dev/null", O_WRONLY, 0);
    pid_t pid = 0;
    if (posix_spawnp(&pid, argv[0], &fa, NULL, argv, environ) == 0)
    {
        int status = 0;
        while (wait4(pid, &status, 0, NULL) < 0 && errno == EINTR)
        {
        }
        if (WIFEXITED(status))
        {
            rc = WEXITSTATUS(status);
        }
    }
    posix_spawn_file_actions_destroy(&fa);
    return rc;
}

// #6180 M0: self-tests for whole-core cycle validation, matched 95% paired ratio CIs (rounds, discordant fixture,
// multi-copy Welch & round-trim, shortened-sweep suppression), and --out-state new|existing safety, CLI --raw
// preflight ordering, and alias rejection.
static int wfb_self_test_pair_m0(void)
{
    int result = 1;
    // 1. Whole-core cycles delta & multiplexing rejection (7 cases).
    uint64_t du = 0u;
    uint64_t dk = 0u;
    double pcnt = 0.0;
    const uint64_t b0[4] = { 1000u, 200u, 50000u, 50000u };
    const uint64_t a_ok[4] = { 45825000u, 3870000u, 150000u, 150000u };
    const uint64_t a_near[4] = { 45825000u, 3870000u, 150000u, 149600u };
    const uint64_t a_mux[4] = { 45825000u, 3870000u, 150000u, 149000u };
    const uint64_t a_zero_en[4] = { 45825000u, 3870000u, 50000u, 50000u };
    const uint64_t a_gt[4] = { 45825000u, 3870000u, 150000u, 150001u };
    const uint64_t a_back[4] = { 999u, 3870000u, 150000u, 150000u };
    const uint64_t a_zero_cyc[4] = { 1000u, 200u, 150000u, 150000u };
    const bool cyc_ok = wfb_core_cycles_delta(b0, a_ok, &du, &dk, &pcnt) && du == 45824000u && dk == 3869800u && fabs(pcnt - 100.0) < 1e-6 &&
                        wfb_core_cycles_delta(b0, a_near, &du, &dk, &pcnt) && fabs(pcnt - 99.6) < 1e-6 &&
                        !wfb_core_cycles_delta(b0, a_mux, &du, &dk, &pcnt) &&
                        !wfb_core_cycles_delta(b0, a_zero_en, &du, &dk, &pcnt) &&
                        !wfb_core_cycles_delta(b0, a_gt, &du, &dk, &pcnt) &&
                        !wfb_core_cycles_delta(b0, a_back, &du, &dk, &pcnt) &&
                        !wfb_core_cycles_delta(b0, a_zero_cyc, &du, &dk, &pcnt);

    // 2. Student-t table, paired-round trimmed CI, discordant 5-round counterexample, multi-copy Welch & round-trim CIs,
    // shortened-sweep suppression, and raw formatting.
    const bool t_ok = fabs(wfb_student_t975(10.0) - 2.22813885196) < 1e-6 && fabs(wfb_student_t975(100.0) - 1.9839715) < 1e-4 &&
                      wfb_student_t975(4.0) > wfb_student_t975(10.0) && wfb_student_t975(10.0) > wfb_student_t975(100.0);
    static WfbPairSample r_samples[256];
    uint32_t rn = 0u;
    for (uint32_t r = 1u; r <= 25u; r += 1u)
    {
        const uint64_t base_ns = 10000000u + (r % 5u) * 10000u;
        const int64_t jitter = ((int64_t)(r % 3u) - 1) * 5000;
        const uint64_t head_ns = (r == 25u) ? (base_ns * 140u / 100u) : (uint64_t)((int64_t)(base_ns * 105u / 100u) + jitter);
        r_samples[rn++] = (WfbPairSample){ .wall_ns = base_ns, .cycles = base_ns * 5u, .cycles_u = base_ns * 4u, .cycles_k = base_ns, .round = r, .arm = 0u, .prev = 0u };
        r_samples[rn++] = (WfbPairSample){ .wall_ns = head_ns, .cycles = head_ns * 5u, .cycles_u = head_ns * 4u, .cycles_k = head_ns, .round = r, .arm = 1u, .prev = 1u };
    }
    const WfbRatioCI r_ci = wfb_pair_ratio_ci_rounds(r_samples, rn, 0u, 1u, 25u, false);
    const WfbRatioCI rc_ci = wfb_pair_ratio_ci_rounds(r_samples, rn, 0u, 1u, 25u, true);

    // Deliberately discordant 5-round fixture: marginal median ratio is 0.2000 while 20%-trimmed paired log-ratio is
    // 1.0000 [1.0000, 1.0000]. Both must be printed under their own labels so no CI attaches to an unrelated estimand.
    const uint64_t d_base[5] = { 10000000u, 20000000u, 100000000u, 101000000u, 102000000u };
    const uint64_t d_head[5] = { 10000000u, 20000000u, 100000000u, 1000000000u, 1000000u };
    WfbPairSample d_samples[10];
    for (uint32_t r = 0u; r < 5u; r += 1u)
    {
        d_samples[2u * r] = (WfbPairSample){ .wall_ns = d_base[r], .round = r + 1u, .arm = 0u, .prev = 0u };
        d_samples[2u * r + 1u] = (WfbPairSample){ .wall_ns = d_head[r], .round = r + 1u, .arm = 1u, .prev = 1u };
    }
    WfbArmSummary d_sum[2];
    wfb_pair_summarize(d_samples, 10u, 2u, d_sum);
    const double d_marginal = wfb_state_ratio(&d_sum[1].self, &d_sum[0].self);
    const WfbRatioCI d_ci = wfb_pair_ratio_ci_rounds(d_samples, 10u, 0u, 1u, 5u, false);
    const char* d_labels[2] = { "base", "head" };
    WfbPairConfig d_cfg = { .cpu = 0, .reps = 5, .repeat = 2, .copies = 0, .copy_dir = "/tmp", .sibling = -1, .sib_max = 100.0 };
    char print_buf[8192];
    const bool d_print_fixed = wfb_test_capture_pair_print(&d_cfg, d_labels, 2u, d_samples, 10u, d_sum, 2u, print_buf, sizeof(print_buf)) &&
                               strstr(print_buf, "after itself 0.2000, after other - | paired-trim 1.0000 [1.0000, 1.0000]") != NULL;
    d_cfg.sweep_receipt = "sweep-done";
    const bool d_print_sweep = wfb_test_capture_pair_print(&d_cfg, d_labels, 2u, d_samples, 10u, d_sum, 2u, print_buf, sizeof(print_buf)) &&
                               strstr(print_buf, "after itself 0.2000, after other -") != NULL && strstr(print_buf, "paired-trim") == NULL;
    const bool round_ci_ok = r_ci.ok && r_ci.low <= r_ci.ratio && r_ci.ratio <= r_ci.high && r_ci.low < 1.05 && r_ci.high > 1.05 && (r_ci.high - r_ci.low) < 0.01 &&
                             rc_ci.ok && fabs(rc_ci.ratio - r_ci.ratio) < 1e-9 && fabs(rc_ci.low - r_ci.low) < 1e-9 && fabs(rc_ci.high - r_ci.high) < 1e-9 &&
                             fabs(d_marginal - 0.20) < 1e-12 && d_ci.ok && fabs(d_ci.ratio - 1.0) < 1e-12 && fabs(d_ci.low - 1.0) < 1e-12 && fabs(d_ci.high - 1.0) < 1e-12 &&
                             d_print_fixed && d_print_sweep;

    static WfbPairSample c_samples[512];
    uint32_t cn = 0u;
    const uint64_t copy_base[4] = { 10000000u, 10040000u, 9980000u, 10020000u };
    const uint64_t copy_head[4] = { 10510000u, 10550000u, 10470000u, 10520000u };
    for (uint32_t r = 1u; r <= 11u; r += 1u)
    {
        const int64_t r_shift = ((int64_t)(r % 3u) - 1) * 20000;
        for (uint32_t c = 0u; c < 4u; c += 1u)
        {
            const uint32_t u0 = c * 2u;
            const uint32_t u1 = c * 2u + 1u;
            const uint64_t v0 = copy_base[c];
            const uint64_t v1 = (uint64_t)((int64_t)copy_head[c] + r_shift);
            c_samples[cn++] = (WfbPairSample){ .wall_ns = v0, .cycles = v0 * 4u, .round = r, .arm = (uint8_t)u0, .prev = (uint8_t)u0 };
            c_samples[cn++] = (WfbPairSample){ .wall_ns = v1, .cycles = v1 * 4u, .round = r, .arm = (uint8_t)u1, .prev = (uint8_t)u1 };
        }
    }
    WfbArmSummary c_units[8];
    wfb_pair_summarize(c_samples, cn, 8u, c_units);
    const WfbRatioCI c_welch = wfb_pair_ratio_ci_copies_welch(c_units, 2u, 4u, 1u);
    const WfbRatioCI c_round = wfb_pair_ratio_ci_copies_rounds(c_samples, cn, 2u, 4u, 1u, 11u, false);
    WfbPairConfig c_cfg = { .cpu = 0, .reps = 11, .repeat = 2, .copies = 4, .copy_dir = "/tmp", .sibling = -1, .sib_max = 100.0 };
    const bool c_print_fixed = wfb_test_capture_pair_print(&c_cfg, d_labels, 2u, c_samples, cn, c_units, 8u, print_buf, sizeof(print_buf)) &&
                               strstr(print_buf, " | copy-gmean ") != NULL && strstr(print_buf, " | round-trim ") != NULL;
    c_cfg.sweep_receipt = "sweep-done";
    const bool c_print_sweep = wfb_test_capture_pair_print(&c_cfg, d_labels, 2u, c_samples, cn, c_units, 8u, print_buf, sizeof(print_buf)) &&
                               strstr(print_buf, "copy-gmean") == NULL && strstr(print_buf, "round-trim") == NULL;
    // Zero copy spread with non-zero round jitter: copy-gmean interval collapses to its ratio while round-trim stays wide.
    static WfbPairSample z_samples[256];
    uint32_t zn = 0u;
    for (uint32_t r = 1u; r <= 11u; r += 1u)
    {
        const uint64_t v1 = (r % 2u == 0u) ? 10300000u : 10700000u;
        for (uint32_t c = 0u; c < 4u; c += 1u)
        {
            z_samples[zn++] = (WfbPairSample){ .wall_ns = 10000000u, .round = r, .arm = (uint8_t)(c * 2u), .prev = (uint8_t)(c * 2u) };
            z_samples[zn++] = (WfbPairSample){ .wall_ns = v1, .round = r, .arm = (uint8_t)(c * 2u + 1u), .prev = (uint8_t)(c * 2u + 1u) };
        }
    }
    WfbArmSummary z_units[8];
    wfb_pair_summarize(z_samples, zn, 8u, z_units);
    const WfbRatioCI z_welch = wfb_pair_ratio_ci_copies_welch(z_units, 2u, 4u, 1u);
    const WfbRatioCI z_round = wfb_pair_ratio_ci_copies_rounds(z_samples, zn, 2u, 4u, 1u, 11u, false);
    const bool copy_ci_ok = c_welch.ok && c_welch.low < c_welch.ratio && c_welch.ratio < c_welch.high && c_welch.low > 1.04 && c_welch.high < 1.06 &&
                            c_round.ok && c_round.low < c_round.ratio && c_round.ratio < c_round.high && c_round.low > 1.04 && c_round.high < 1.06 &&
                            c_print_fixed && c_print_sweep &&
                            z_welch.ok && fabs(z_welch.high - z_welch.low) < 1e-12 && z_round.ok && (z_round.high - z_round.low) > 0.01;

    char line[512];
    const WfbRun cyc_run = { .wall_ns = 9000000u, .cycles = 48500000u, .cycles_u = 44800000u, .cycles_k = 3700000u, .maxrss_kb = 8192, .faults = 290, .has_cycles = true };
    wfb_format_sample(line, sizeof(line), "sample", 2u, 1u, "head", "head", true, &cyc_run, 0, 0);
    unsigned r_out = 0u;
    unsigned long long w_out = 0u;
    char l_out[32];
    char p_out[32];
    char s_out[16];
    const bool fmt_ok = sscanf(line, "sample round=%u slot=%*u label=%31s prev=%31s state=%15s wall_ns=%llu", &r_out, l_out, p_out, s_out, &w_out) == 5 &&
                        w_out == 9000000u && strstr(line, " copy=0 prev_copy=0 cycles=48500000 cycles_u=44800000 cycles_k=3700000") != NULL;

    // 3. --out-state new and existing enforcement, non-destructive refusals, and canonical/inode alias controls.
    bool out_ok = false;
    const char* tmp = getenv("TMPDIR");
    char dir[4096];
    snprintf(dir, sizeof(dir), "%s/wf_bench-out-test-XXXXXX", (tmp != NULL && tmp[0] != '\0') ? tmp : "/tmp");
    if (mkdtemp(dir) != NULL)
    {
        FILE* raw = tmpfile();
        if (raw != NULL)
        {
            const int saved_stderr = wfb_silence_stderr();
            const int saved_stdout = dup(STDOUT_FILENO);
            const int devnull = open("/dev/null", O_WRONLY);
            if (saved_stdout >= 0 && devnull >= 0)
            {
                (void)dup2(devnull, STDOUT_FILENO);
            }
            if (devnull >= 0)
            {
                close(devnull);
            }
            char sh[] = "/bin/sh";
            char sc[] = "-c";
            char sep[] = ":::";
            char l0[] = "a0";
            char l1[] = "a1";
            char und[] = "_";
            char ph[] = "{out}";
            char flag_o[] = "-o";
            WfbPairConfig cfg = { .cpu = 0, .reps = 2, .repeat = 2, .copies = 0, .copy_dir = dir, .raw = raw, .sibling = -1, .sib_max = 100.0, .out_state = WFB_OUT_NEW, .core_cycles = false };

            // Case A: --out-state new with {out}: child fails if file already exists, writes 12 bytes.
            char cmd_new[] = "[ ! -e \"$1\" ] && printf '0123456789ab' > \"$1\"";
            char* g_new[] = { l0, sh, sc, cmd_new, und, ph, sep, l1, sh, sc, cmd_new, und, ph, NULL };
            const bool new_pass = wfb_pair_main(g_new, (int)(sizeof(g_new) / sizeof(g_new[0])) - 1, &cfg) == 0;

            // Case B: --out-state new refuses pre-existing explicit -o path AND preserves exact contents and inode.
            char pre_path[4200];
            snprintf(pre_path, sizeof(pre_path), "%s/preexisting.o", dir);
            dev_t pre_dev = 0;
            ino_t pre_ino = 0;
            const bool pre_made = wfb_test_write_file(pre_path, "keep-me-123", 11u, &pre_dev, &pre_ino);
            char cmd_ign[] = "printf 'ZZZZZZ' > \"$2\"";
            char* g_pre[] = { l0, sh, sc, cmd_ign, und, flag_o, pre_path, NULL };
            const bool new_reject_pre = pre_made && wfb_pair_main(g_pre, (int)(sizeof(g_pre) / sizeof(g_pre[0])) - 1, &cfg) == 1 &&
                                        wfb_test_file_intact(pre_path, "keep-me-123", 11u, pre_dev, pre_ino);

            // Case C: --out-state new preflight catches pre-existing arm 1 before arm 0 runs (arm 0 stays absent, arm 1 intact).
            char fresh0_path[4200];
            snprintf(fresh0_path, sizeof(fresh0_path), "%s/fresh0.o", dir);
            char* g_pre_arm1[] = { l0, sh, sc, cmd_ign, und, flag_o, fresh0_path, sep, l1, sh, sc, cmd_ign, und, flag_o, pre_path, NULL };
            struct stat st_chk;
            const bool new_preflight_arm1 = wfb_pair_main(g_pre_arm1, (int)(sizeof(g_pre_arm1) / sizeof(g_pre_arm1[0])) - 1, &cfg) == 1 &&
                                            lstat(fresh0_path, &st_chk) != 0 && errno == ENOENT &&
                                            wfb_test_file_intact(pre_path, "keep-me-123", 11u, pre_dev, pre_ino);
            (void)unlink(pre_path);

            // Case D1: --out-state new earlier-arm failure cleans up harness-owned {out} partial artifact and private dir,
            // while NEVER unlinking an unowned file that appeared at arm 1's explicit path.
            char ext1_path[4200];
            snprintf(ext1_path, sizeof(ext1_path), "%s/ext1.o", dir);
            char cmd_fail_ph[4400];
            snprintf(cmd_fail_ph, sizeof(cmd_fail_ph), "printf 'part' > \"$1\"; printf 'keep-ext' > '%s'; exit 1", ext1_path);
            char* g_fail_ph[] = { l0, sh, sc, cmd_fail_ph, und, ph, sep, l1, sh, sc, cmd_ign, und, flag_o, ext1_path, NULL };
            const bool new_fail_ph_rc = wfb_pair_main(g_fail_ph, (int)(sizeof(g_fail_ph) / sizeof(g_fail_ph[0])) - 1, &cfg) == 1;
            struct stat st_ext1;
            const bool new_fail_ph_keep = new_fail_ph_rc && lstat(ext1_path, &st_ext1) == 0 &&
                                          wfb_test_file_intact(ext1_path, "keep-ext", 8u, st_ext1.st_dev, st_ext1.st_ino);
            (void)unlink(ext1_path);

            // Case D2: --out-state new leaves an ambiguous explicit -o file untouched on child failure (cannot prove the
            // failed child rather than another process created it).
            char ambig_path[4200];
            snprintf(ambig_path, sizeof(ambig_path), "%s/ambig.o", dir);
            char cmd_fail_exp[] = "printf 'ambig-keep' > \"$2\"; exit 1";
            char* g_fail_exp[] = { l0, sh, sc, cmd_fail_exp, und, flag_o, ambig_path, NULL };
            const bool new_fail_exp_rc = wfb_pair_main(g_fail_exp, (int)(sizeof(g_fail_exp) / sizeof(g_fail_exp[0])) - 1, &cfg) == 1;
            struct stat st_ambig;
            const bool new_fail_exp_keep = new_fail_exp_rc && lstat(ambig_path, &st_ambig) == 0 &&
                                           wfb_test_file_intact(ambig_path, "ambig-keep", 10u, st_ambig.st_dev, st_ambig.st_ino);
            (void)unlink(ambig_path);

            // Case D3: --out-state new uses lstat, refusing a symlink created at -o PATH without deleting symlink or target.
            char sym_tgt[4200];
            char sym_out[4200];
            snprintf(sym_tgt, sizeof(sym_tgt), "%s/symtgt.o", dir);
            snprintf(sym_out, sizeof(sym_out), "%s/symout.o", dir);
            dev_t st_dev = 0;
            ino_t st_ino = 0;
            const bool st_made = wfb_test_write_file(sym_tgt, "target-ok", 9u, &st_dev, &st_ino);
            char cmd_mksym[4400];
            snprintf(cmd_mksym, sizeof(cmd_mksym), "ln -s '%s' \"$2\"", sym_tgt);
            char* g_mksym[] = { l0, sh, sc, cmd_mksym, und, flag_o, sym_out, NULL };
            struct stat st_link;
            const bool new_reject_sym_out = st_made && wfb_pair_main(g_mksym, (int)(sizeof(g_mksym) / sizeof(g_mksym[0])) - 1, &cfg) == 1 &&
                                            lstat(sym_out, &st_link) == 0 && S_ISLNK(st_link.st_mode) &&
                                            wfb_test_file_intact(sym_tgt, "target-ok", 9u, st_dev, st_ino);
            (void)unlink(sym_out);
            (void)unlink(sym_tgt);

            // Case E: --out-state existing with {out}: distinct pre-created sizes per arm (6 B vs 14 B).
            char cmd_ex0[] = "printf 'abcdef' > \"$1\"";
            char cmd_ex1[] = "printf '0123456789abcd' > \"$1\"";
            char* g_ex[] = { l0, sh, sc, cmd_ex0, und, ph, sep, l1, sh, sc, cmd_ex1, und, ph, NULL };
            cfg.out_state = WFB_OUT_EXISTING;
            const bool ex_pass = wfb_pair_main(g_ex, (int)(sizeof(g_ex) / sizeof(g_ex[0])) - 1, &cfg) == 0;

            // Case F: --out-state existing fails if file size changes after pre-creation.
            char cmd_grow[] = "printf 'abc' >> \"$1\"";
            char* g_grow[] = { l0, sh, sc, cmd_grow, und, ph, NULL };
            const bool ex_reject_grow = wfb_pair_main(g_grow, (int)(sizeof(g_grow) / sizeof(g_grow[0])) - 1, &cfg) == 1;

            // Case G/H/I/J: --out-state existing refuses equal-size path-spelling, symlink, hard-link, and dangling-symlink
            // aliases (exit 2) without truncating or modifying the pre-existing target file.
            char real_path[4200];
            char dot_path[4200];
            char sym_path[4200];
            char hard_path[4200];
            char dang_path[4200];
            char ghost_path[4200];
            snprintf(real_path, sizeof(real_path), "%s/alias.o", dir);
            snprintf(dot_path, sizeof(dot_path), "%s/./alias.o", dir);
            snprintf(sym_path, sizeof(sym_path), "%s/sym.o", dir);
            snprintf(hard_path, sizeof(hard_path), "%s/hard.o", dir);
            snprintf(dang_path, sizeof(dang_path), "%s/dangling.o", dir);
            snprintf(ghost_path, sizeof(ghost_path), "%s/ghost.o", dir);
            dev_t al_dev = 0;
            ino_t al_ino = 0;
            const bool al_made = wfb_test_write_file(real_path, "abcdef", 6u, &al_dev, &al_ino) &&
                                 symlink(real_path, sym_path) == 0 && link(real_path, hard_path) == 0 &&
                                 symlink(ghost_path, dang_path) == 0;
            char* g_dot[] = { l0, sh, sc, cmd_ign, und, flag_o, real_path, sep, l1, sh, sc, cmd_ign, und, flag_o, dot_path, NULL };
            const bool ex_reject_dot = al_made && wfb_pair_main(g_dot, (int)(sizeof(g_dot) / sizeof(g_dot[0])) - 1, &cfg) == 2 &&
                                       wfb_test_file_intact(real_path, "abcdef", 6u, al_dev, al_ino);
            char* g_sym[] = { l0, sh, sc, cmd_ign, und, flag_o, real_path, sep, l1, sh, sc, cmd_ign, und, flag_o, sym_path, NULL };
            const bool ex_reject_sym = al_made && wfb_pair_main(g_sym, (int)(sizeof(g_sym) / sizeof(g_sym[0])) - 1, &cfg) == 2 &&
                                       wfb_test_file_intact(real_path, "abcdef", 6u, al_dev, al_ino);
            char* g_hard[] = { l0, sh, sc, cmd_ign, und, flag_o, real_path, sep, l1, sh, sc, cmd_ign, und, flag_o, hard_path, NULL };
            const bool ex_reject_hard = al_made && wfb_pair_main(g_hard, (int)(sizeof(g_hard) / sizeof(g_hard[0])) - 1, &cfg) == 2 &&
                                        wfb_test_file_intact(real_path, "abcdef", 6u, al_dev, al_ino);
            char* g_dang[] = { l0, sh, sc, cmd_ign, und, flag_o, dang_path, sep, l1, sh, sc, cmd_ign, und, flag_o, ghost_path, NULL };
            const bool ex_reject_dang = al_made && wfb_pair_main(g_dang, (int)(sizeof(g_dang) / sizeof(g_dang[0])) - 1, &cfg) == 2 &&
                                        lstat(ghost_path, &st_chk) != 0 && errno == ENOENT;
            (void)unlink(dang_path);
            (void)unlink(hard_path);
            (void)unlink(sym_path);
            (void)unlink(real_path);

            // Case K: --out-state refuses an arm with no -o or {out} (exit 2).
            char cmd_true[] = "true";
            char* g_no_out[] = { l0, sh, sc, cmd_true, NULL };
            const bool reject_no_out = wfb_pair_main(g_no_out, (int)(sizeof(g_no_out) / sizeof(g_no_out[0])) - 1, &cfg) == 2;

            // Case L (CLI-level via /proc/self/exe): --raw preflight runs before opening --raw so aliasing a refused
            // new-mode output or an existing-mode output (direct, ./ spelling, hard link) exits 2 and preserves the
            // sentinel's exact contents and inode, while an explicit independent --raw log path succeeds.
            char self_path[4096];
            const ssize_t sl = readlink("/proc/self/exe", self_path, sizeof(self_path) - 1u);
            bool cli_raw_ok = false;
            if (sl > 0)
            {
                self_path[sl] = '\0';
                const int cur_cpu = sched_getcpu();
                char cpu_str[16];
                snprintf(cpu_str, sizeof(cpu_str), "%d", cur_cpu >= 0 ? cur_cpu : 0);
                char sent_path[4200];
                char sent_dot[4200];
                char sent_hard[4200];
                char raw_indep[4200];
                snprintf(sent_path, sizeof(sent_path), "%s/sentinel.o", dir);
                snprintf(sent_dot, sizeof(sent_dot), "%s/./sentinel.o", dir);
                snprintf(sent_hard, sizeof(sent_hard), "%s/sentinel_hard.o", dir);
                snprintf(raw_indep, sizeof(raw_indep), "%s/indep.raw", dir);
                dev_t sent_dev = 0;
                ino_t sent_ino = 0;
                const bool sent_made = wfb_test_write_file(sent_path, "sentinel-raw-123", 16u, &sent_dev, &sent_ino) &&
                                       link(sent_path, sent_hard) == 0;
                char f_pair[] = "--pair";
                char f_cpu[] = "--cpu";
                char f_reps[] = "--reps";
                char f_two[] = "2";
                char f_sib[] = "--sibling-max";
                char f_hun[] = "100";
                char f_cdir[] = "--copy-dir";
                char f_ost[] = "--out-state";
                char f_new[] = "new";
                char f_ex[] = "existing";
                char f_raw[] = "--raw";
                char f_dd[] = "--";
                char* cli_same[] = { self_path, f_pair, f_cpu, cpu_str, f_reps, f_two, f_sib, f_hun, f_ost, f_new, f_raw, sent_path, f_dd, l0, sh, sc, cmd_ign, und, flag_o, sent_path, NULL };
                const bool l1_same = sent_made && wfb_test_spawn_rc(cli_same) == 2 &&
                                     wfb_test_file_intact(sent_path, "sentinel-raw-123", 16u, sent_dev, sent_ino);
                char* cli_hard[] = { self_path, f_pair, f_cpu, cpu_str, f_reps, f_two, f_sib, f_hun, f_ost, f_new, f_raw, sent_hard, f_dd, l0, sh, sc, cmd_ign, und, flag_o, sent_dot, NULL };
                const bool l2_hard = sent_made && wfb_test_spawn_rc(cli_hard) == 2 &&
                                     wfb_test_file_intact(sent_path, "sentinel-raw-123", 16u, sent_dev, sent_ino);
                char* cli_ex_raw[] = { self_path, f_pair, f_cpu, cpu_str, f_reps, f_two, f_sib, f_hun, f_ost, f_ex, f_raw, sent_hard, f_dd, l0, sh, sc, cmd_ign, und, flag_o, sent_path, NULL };
                const bool l3_ex = sent_made && wfb_test_spawn_rc(cli_ex_raw) == 2 &&
                                   wfb_test_file_intact(sent_path, "sentinel-raw-123", 16u, sent_dev, sent_ino);
                char* cli_ok[] = { self_path, f_pair, f_cpu, cpu_str, f_reps, f_two, f_sib, f_hun, f_cdir, dir, f_ost, f_new, f_raw, raw_indep, f_dd, l0, sh, sc, cmd_new, und, ph, NULL };
                bool l4_indep = wfb_test_spawn_rc(cli_ok) == 0;
                if (l4_indep)
                {
                    FILE* rf = fopen(raw_indep, "r");
                    char rbuf[4096];
                    size_t rgot = 0u;
                    if (rf != NULL)
                    {
                        rgot = fread(rbuf, 1u, sizeof(rbuf) - 1u, rf);
                        fclose(rf);
                    }
                    rbuf[rgot] = '\0';
                    l4_indep = strstr(rbuf, "sample round=1 ") != NULL;
                }
                // Post-creation alias controls: --raw is initially absent, and the existing-mode pre-create command
                // writes its explicit output and hard-links or symlinks it to --raw. Must exit 2 and preserve both
                // contents and inode without truncating.
                char post_out[4200];
                char post_raw[4200];
                char post_sym_out[4200];
                char post_sym_raw[4200];
                char cmd_post_hard[4400];
                char cmd_post_sym[4400];
                snprintf(post_out, sizeof(post_out), "%s/post_out.o", dir);
                snprintf(post_raw, sizeof(post_raw), "%s/post_raw.raw", dir);
                snprintf(post_sym_out, sizeof(post_sym_out), "%s/post_sym_out.o", dir);
                snprintf(post_sym_raw, sizeof(post_sym_raw), "%s/post_sym.raw", dir);
                snprintf(cmd_post_hard, sizeof(cmd_post_hard), "printf 'post-create-keep' > \"$2\" && ln \"$2\" '%s'", post_raw);
                snprintf(cmd_post_sym, sizeof(cmd_post_sym), "printf 'post-sym-keep-16' > \"$2\" && ln -s \"$2\" '%s'", post_sym_raw);
                char* cli_post_hard[] = { self_path, f_pair, f_cpu, cpu_str, f_reps, f_two, f_sib, f_hun, f_ost, f_ex, f_raw, post_raw, f_dd, l0, sh, sc, cmd_post_hard, und, flag_o, post_out, NULL };
                struct stat st_po;
                struct stat st_pr;
                const bool l5_post_hard = wfb_test_spawn_rc(cli_post_hard) == 2 &&
                                          lstat(post_out, &st_po) == 0 && lstat(post_raw, &st_pr) == 0 &&
                                          st_po.st_dev == st_pr.st_dev && st_po.st_ino == st_pr.st_ino &&
                                          wfb_test_file_intact(post_out, "post-create-keep", 16u, st_po.st_dev, st_po.st_ino);
                char* cli_post_sym[] = { self_path, f_pair, f_cpu, cpu_str, f_reps, f_two, f_sib, f_hun, f_ost, f_ex, f_raw, post_sym_raw, f_dd, l0, sh, sc, cmd_post_sym, und, flag_o, post_sym_out, NULL };
                struct stat st_pso;
                struct stat st_psr;
                const bool l6_post_sym = wfb_test_spawn_rc(cli_post_sym) == 2 &&
                                         lstat(post_sym_out, &st_pso) == 0 && lstat(post_sym_raw, &st_psr) == 0 &&
                                         S_ISLNK(st_psr.st_mode) &&
                                         wfb_test_file_intact(post_sym_out, "post-sym-keep-16", 16u, st_pso.st_dev, st_pso.st_ino);
                (void)unlink(post_sym_raw);
                (void)unlink(post_sym_out);
                (void)unlink(post_raw);
                (void)unlink(post_out);
                (void)unlink(raw_indep);
                (void)unlink(sent_hard);
                (void)unlink(sent_path);
                cli_raw_ok = l1_same && l2_hard && l3_ex && l4_indep && l5_post_hard && l6_post_sym;
            }

            if (saved_stdout >= 0)
            {
                fflush(stdout);
                (void)dup2(saved_stdout, STDOUT_FILENO);
                close(saved_stdout);
            }
            wfb_restore_stderr(saved_stderr);
            fclose(raw);
            // Verify zero stray private dirs or placeholder files remain in dir.
            const bool dir_clean = rmdir(dir) == 0;
            out_ok = new_pass && new_reject_pre && new_preflight_arm1 && new_fail_ph_keep && new_fail_exp_keep &&
                     new_reject_sym_out && ex_pass && ex_reject_grow && ex_reject_dot && ex_reject_sym &&
                     ex_reject_hard && ex_reject_dang && reject_no_out && cli_raw_ok && dir_clean;
        }
        else
        {
            (void)rmdir(dir);
        }
    }
    if (!cyc_ok || !t_ok || !round_ci_ok || !copy_ci_ok || !fmt_ok || !out_ok)
    {
        fprintf(stderr, "FAIL self-test pair-m0 (cyc=%d t=%d round_ci=%d copy_ci=%d fmt=%d out=%d)\n",
                (int)cyc_ok, (int)t_ok, (int)round_ci_ok, (int)copy_ci_ok, (int)fmt_ok, (int)out_ok);
    }
    else
    {
        printf("wf_bench --self-test: --pair M0 (out-state, core-cycles, matched 95%% CIs) 6/6 PASS (cycles delta 7/7, paired-trim [%.4f, %.4f] + discordant 0.20 vs 1.00, copy-gmean [%.4f, %.4f] + round-trim [%.4f, %.4f] + sweep suppression, raw format compatible, out-state new/existing + 17 refusal/alias/CLI-raw controls)\n",
               r_ci.low, r_ci.high, c_welch.low, c_welch.high, c_round.low, c_round.high);
        result = 0;
    }
    return result;
}

typedef enum WfbBothFixtureKind
{
    WFB_BF_FLAT = 0,
    WFB_BF_RISING = 1,
    WFB_BF_SLOW0 = 2,
    WFB_BF_SLOW1 = 3,
    WFB_BF_SLOW2 = 4,
    WFB_BF_SLOW3 = 5,
    WFB_BF_UNEQUAL = 6,
    WFB_BF_FILES = 7,
    WFB_BF_ASYMMETRIC = 8,
    WFB_BF_RECORD_DEBUG = 9,
    WFB_BF_RECORD_CONTROL = 10,
} WfbBothFixtureKind;

typedef struct WfbBothOracleRow WfbBothOracleRow;
struct WfbBothOracleRow
{
    const char* name;
    WfbBothFixtureKind kind;
    bool forward_only;
    double t_fr;
    double t_flo;
    double t_fhi;
    double t_rr;
    double t_rlo;
    double t_rhi;
    double c_fr;
    double c_flo;
    double c_fhi;
    double c_rr;
    double c_rlo;
    double c_rhi;
};

static uint64_t wfb_test_both_counted_val(WfbBothFixtureKind kind, bool is_cycles, uint32_t i, uint32_t r, uint32_t f, uint32_t o, uint32_t k0, uint32_t p)
{
    const bool b = f == 1u || f == 2u;
    const double j = (double)i - 3.5;
    const double S = is_cycles ? 40000000.0 : 10000000.0;
    const double Q_def = is_cycles ? 1.076 : 1.102;
    const double U_def = is_cycles ? 0.00075 : 0.0004;
    const double V_def = is_cycles ? 0.00015 : 0.00025;
    double s_use = S;
    double q = Q_def;
    double a = 0.0;
    double u = 0.0;
    double v = 0.0;
    double mult = 1.0;
    bool four_times_t = false;
    if (kind == WFB_BF_RISING)
    {
        mult = exp((double)p * (is_cycles ? 0.00045 : 0.00030));
    }
    else if (kind >= WFB_BF_SLOW0 && kind <= WFB_BF_SLOW3)
    {
        const uint32_t slow_slot = (uint32_t)(kind - WFB_BF_SLOW0);
        u = U_def;
        v = V_def;
        mult = (k0 == slow_slot) ? 1.007 : 1.0;
    }
    else if (kind == WFB_BF_UNEQUAL)
    {
        static const double slot_m[4] = {
            1.004,
            0.997,
            1.006,
            1.001,
        };
        u = U_def;
        v = V_def;
        mult = slot_m[k0];
    }
    else if (kind == WFB_BF_FILES)
    {
        static const double file_m[4] = {
            1.001,
            1.003,
            0.999,
            1.008,
        };
        static const double file_s[4] = {
            0.0007,
            -0.0005,
            0.0011,
            -0.0013,
        };
        v = V_def;
        mult = file_m[f] * exp(file_s[f] * j);
    }
    else if (kind == WFB_BF_ASYMMETRIC)
    {
        u = U_def;
        v = V_def;
        const int rem = (int)((3u * r + 5u * f + 2u * i + 7u * o) % 13u) - 6;
        const double ex = 0.00055 * (double)rem + ((b && r > 9u) ? 0.006 : 0.0) + ((f == 3u && r == 2u) ? 0.04 : 0.0);
        mult = exp(ex);
    }
    else if (kind == WFB_BF_RECORD_DEBUG)
    {
        s_use = 10000000.0;
        q = 1.102;
        a = 0.0;
        u = 0.0004;
        v = 0.00025;
        mult = (k0 == 0u) ? 1.007 : 1.0;
        four_times_t = is_cycles;
    }
    else if (kind == WFB_BF_RECORD_CONTROL)
    {
        s_use = 10000000.0;
        q = 1.0;
        a = 0.002;
        u = 0.0011;
        v = 0.0007;
        mult = (k0 == 0u) ? 1.007 : 1.0;
        four_times_t = is_cycles;
    }
    const double d = a + j * u + ((double)r - 7.0) * v;
    const double base = s_use * (b ? (q * exp(0.5 * d)) : exp(-0.5 * d)) * mult;
    const uint64_t rounded = (uint64_t)floor(base + 0.5);
    const uint64_t result = four_times_t ? (rounded * UINT64_C(4)) : rounded;
    return result;
}

// Writes a complete synthetic --both-orders raw stream with distinct positive sentinels in first, warmup and
// rep=0 (state=other) runs so accidentally counting any of them fails every numeric check.
static bool wfb_test_both_write_raw(FILE* f, uint32_t sets, uint32_t rounds, bool has_cycles, WfbBothFixtureKind kind)
{
    bool ok = fprintf(f, "both-orders sets=%u rounds=%u repeat=2 core_cycles=%u a1=A1 b1=B1 b2=B2 a2=A2\n",
                      sets, rounds, has_cycles ? 1u : 0u) > 0;
    uint32_t prev_set = 0u;
    uint32_t prev_arm = 0u;
    const uint32_t first_count = sets * (uint32_t)BUSTER_WFB_BOTH_ARMS;
    for (uint32_t u = 0u; ok && u < first_count; u += 1u)
    {
        const uint32_t set = u / (uint32_t)BUSTER_WFB_BOTH_ARMS;
        const uint32_t arm = u % (uint32_t)BUSTER_WFB_BOTH_ARMS;
        const uint64_t cyc = UINT64_C(98888888) + (uint64_t)arm * 101u + (uint64_t)set * 17u;
        const uint64_t cyc_u = (cyc * 3u) / 4u;
        const WfbRun run = {
            .wall_ns = UINT64_C(19111111) + (uint64_t)arm * 101u + (uint64_t)set * 17u,
            .cycles = has_cycles ? cyc : 0u,
            .cycles_u = has_cycles ? cyc_u : 0u,
            .cycles_k = has_cycles ? (cyc - cyc_u) : 0u,
            .maxrss_kb = 4096,
            .faults = 120,
            .has_cycles = has_cycles,
        };
        char line[512];
        wfb_format_both_orders_first(line, sizeof(line), set, arm, wfb_both_arm_names[arm], &run);
        ok = fprintf(f, "%s\n", line) > 0;
        prev_set = set;
        prev_arm = arm;
    }
    const uint32_t round_runs = sets * 16u;
    for (uint32_t raw_r = 0u; ok && raw_r <= rounds; raw_r += 1u)
    {
        const char* const kind_str = (raw_r == 0u) ? "warmup" : "sample";
        for (uint32_t slot = 0u; ok && slot < round_runs; slot += 1u)
        {
            const WfbBothOrdersStep step = wfb_both_orders_step(raw_r, slot);
            const uint32_t r0 = (raw_r > 0u) ? (raw_r - 1u) : 0u;
            const uint32_t expected_k0 = (step.order == 0u) ? step.arm : ((step.arm + 2u) & 3u);
            const uint32_t expected_p = 8u * step.set + 4u * (step.order ^ (r0 & 1u)) + expected_k0;
            ok = step.k0 == expected_k0 && (raw_r == 0u || step.pos == expected_p);
            uint64_t wall_ns = 0u;
            uint64_t cyc = 0u;
            if (raw_r == 0u)
            {
                wall_ns = UINT64_C(2222222) + (uint64_t)step.arm * 13u + (uint64_t)step.set * 7u;
                cyc = UINT64_C(7777777) + (uint64_t)step.arm * 13u + (uint64_t)step.set * 7u;
            }
            else if (step.rep == 0u)
            {
                wall_ns = UINT64_C(1111111) + (uint64_t)step.arm;
                cyc = UINT64_C(8888888) + (uint64_t)step.arm;
            }
            else
            {
                wall_ns = wfb_test_both_counted_val(kind, false, step.set, r0, step.arm, step.order, step.k0, step.pos);
                cyc = wfb_test_both_counted_val(kind, true, step.set, r0, step.arm, step.order, step.k0, step.pos);
            }
            const uint64_t cyc_u = (cyc * 3u) / 4u;
            const WfbRun run = {
                .wall_ns = wall_ns,
                .cycles = has_cycles ? cyc : 0u,
                .cycles_u = has_cycles ? cyc_u : 0u,
                .cycles_k = has_cycles ? (cyc - cyc_u) : 0u,
                .maxrss_kb = 4096,
                .faults = 120,
                .has_cycles = has_cycles,
            };
            const bool self = prev_set == step.set && prev_arm == step.arm;
            char line[512];
            wfb_format_both_orders_sample(line, sizeof(line), kind_str, raw_r, slot, &step, wfb_both_arm_names[step.arm],
                                          prev_set, prev_arm, wfb_both_arm_names[prev_arm], self, &run);
            ok = ok && fprintf(f, "%s\n", line) > 0;
            prev_set = step.set;
            prev_arm = step.arm;
        }
    }
    if (ok)
    {
        ok = fprintf(f, "both-orders-end sets=%u rounds=%u warmup=%u samples=%u\n",
                     sets, rounds, sets * 16u, rounds * sets * 16u) > 0 && fflush(f) == 0;
    }
    return ok;
}

static bool wfb_test_ci_close(const WfbRatioCI* got, double want_r, double want_lo, double want_hi)
{
    const double tol = 0.0000005;
    const bool ok = got->ok && fabs(got->ratio - want_r) <= tol && fabs(got->low - want_lo) <= tol && fabs(got->high - want_hi) <= tol;
    return ok;
}

static bool wfb_test_capture_both_print(const WfbBothOrdersData* data, const WfbBothOrdersCI* wall_ci, const WfbBothOrdersCI* cyc_ci, char* buf, size_t cap)
{
    bool ok = false;
    buf[0] = '\0';
    FILE* tmp = tmpfile();
    if (tmp != NULL)
    {
        fflush(stdout);
        const int saved = dup(STDOUT_FILENO);
        if (saved >= 0)
        {
            if (dup2(fileno(tmp), STDOUT_FILENO) >= 0)
            {
                const WfbPairConfig cfg = {
                    .sibling = -1,
                    .core_cycles = data->has_cycles,
                    .both_orders = true,
                };
                wfb_both_orders_print(data, wall_ci, cyc_ci, &cfg, 0.0, "fixture");
                fflush(stdout);
                (void)dup2(saved, STDOUT_FILENO);
                if (fseek(tmp, 0L, SEEK_SET) == 0)
                {
                    const size_t got = fread(buf, 1u, cap - 1u, tmp);
                    buf[got] = '\0';
                    ok = got > 0u;
                }
            }
            close(saved);
        }
        fclose(tmp);
    }
    return ok;
}

static int wfb_test_spawn_capture_io(char* const* argv, char* out, size_t out_cap, char* err, size_t err_cap)
{
    int rc = -1;
    if (out != NULL && out_cap > 0u)
    {
        out[0] = '\0';
    }
    if (err != NULL && err_cap > 0u)
    {
        err[0] = '\0';
    }
    FILE* tmp_out = (out != NULL && out_cap > 0u) ? tmpfile() : NULL;
    FILE* tmp_err = (err != NULL && err_cap > 0u) ? tmpfile() : NULL;
    const bool out_ok = (out == NULL || out_cap == 0u) || tmp_out != NULL;
    const bool err_ok = (err == NULL || err_cap == 0u) || tmp_err != NULL;
    if (out_ok && err_ok)
    {
        posix_spawn_file_actions_t fa;
        posix_spawn_file_actions_init(&fa);
        if (tmp_out != NULL)
        {
            posix_spawn_file_actions_adddup2(&fa, fileno(tmp_out), STDOUT_FILENO);
        }
        else
        {
            posix_spawn_file_actions_addopen(&fa, STDOUT_FILENO, "/dev/null", O_WRONLY, 0);
        }
        if (tmp_err != NULL)
        {
            posix_spawn_file_actions_adddup2(&fa, fileno(tmp_err), STDERR_FILENO);
        }
        else
        {
            posix_spawn_file_actions_addopen(&fa, STDERR_FILENO, "/dev/null", O_WRONLY, 0);
        }
        pid_t pid = 0;
        if (posix_spawnp(&pid, argv[0], &fa, NULL, argv, environ) == 0)
        {
            int status = 0;
            while (wait4(pid, &status, 0, NULL) < 0 && errno == EINTR)
            {
            }
            if (WIFEXITED(status))
            {
                rc = WEXITSTATUS(status);
            }
        }
        posix_spawn_file_actions_destroy(&fa);
        if (tmp_out != NULL && fseek(tmp_out, 0L, SEEK_SET) == 0)
        {
            const size_t got = fread(out, 1u, out_cap - 1u, tmp_out);
            out[got] = '\0';
        }
        if (tmp_err != NULL && fseek(tmp_err, 0L, SEEK_SET) == 0)
        {
            const size_t got = fread(err, 1u, err_cap - 1u, tmp_err);
            err[got] = '\0';
        }
    }
    if (tmp_out != NULL)
    {
        fclose(tmp_out);
    }
    if (tmp_err != NULL)
    {
        fclose(tmp_err);
    }
    return rc;
}

static bool wfb_test_dir_empty(const char* path)
{
    bool empty = false;
    DIR* d = opendir(path);
    if (d != NULL)
    {
        empty = true;
        for (struct dirent* ent = readdir(d); empty && ent != NULL; ent = readdir(d))
        {
            if (strcmp(ent->d_name, ".") != 0 && strcmp(ent->d_name, "..") != 0)
            {
                empty = false;
            }
        }
        closedir(d);
    }
    return empty;
}

static bool wfb_test_file_contains(const char* path, const char* needle)
{
    bool found = false;
    FILE* f = fopen(path, "r");
    if (f != NULL)
    {
        char line[1024];
        while (!found && fgets(line, (int)sizeof(line), f) != NULL)
        {
            if (strstr(line, needle) != NULL)
            {
                found = true;
            }
        }
        fclose(f);
    }
    return found;
}

static bool wfb_test_write_blobs_file(const char* path, const char* const* ptrs, const size_t* lens, uint32_t count)
{
    bool ok = false;
    FILE* f = fopen(path, "wb");
    if (f != NULL)
    {
        ok = true;
        for (uint32_t i = 0u; ok && i < count; i += 1u)
        {
            ok = fwrite(ptrs[i], 1u, lens[i], f) == lens[i];
        }
        ok = fclose(f) == 0 && ok;
    }
    return ok;
}

static void wfb_test_swap_b2_a2_token(char* line, const char* prefix)
{
    char* p = strstr(line, prefix);
    if (p != NULL)
    {
        char* val = p + strlen(prefix);
        if (val[0] == 'B' && val[1] == '2' && (val[2] == ' ' || val[2] == '\n' || val[2] == '\0'))
        {
            val[0] = 'A';
        }
        else if (val[0] == 'A' && val[1] == '2' && (val[2] == ' ' || val[2] == '\n' || val[2] == '\0'))
        {
            val[0] = 'B';
        }
    }
}

// Helper for raw corruption tests: loads a valid raw file into lines, mutates according to `mut` (0..31), writes
// `out_path` with exact byte lengths (supporting embedded NUL and missing-newline cases), and verifies both direct
// wfb_both_orders_read_raw_file and CLI --read-raw reject it.
static bool wfb_test_check_corrupt_raw(const char* base_path, const char* out_path, const char* self_path,
                                       uint32_t sets, uint32_t rounds, bool has_cycles, uint32_t mut, WfbBothOrdersData* scratch)
{
    bool ok = false;
    FILE* bf = fopen(base_path, "r");
    if (bf != NULL)
    {
        char lines_buf[256][512];
        char* lines[256];
        memset(lines, 0, sizeof(lines));
        uint32_t count = 0u;
        while (count < 256u && fgets(lines_buf[count], (int)sizeof(lines_buf[count]), bf) != NULL)
        {
            lines[count] = lines_buf[count];
            count += 1u;
        }
        fclose(bf);
        const uint32_t first_idx = 1u;
        const uint32_t warmup_idx = 1u + sets * 4u;
        const uint32_t r1_idx = warmup_idx + sets * 16u;
        const uint32_t r2_idx = r1_idx + sets * 16u;
        const uint32_t r3_idx = r2_idx + sets * 16u;
        const uint32_t end_idx = r3_idx + sets * 16u;
        const char* out_ptrs[260];
        size_t out_lens[260];
        memset(out_ptrs, 0, sizeof(out_ptrs));
        memset(out_lens, 0, sizeof(out_lens));
        uint32_t out_n = 0u;
        char extra_line[560];
        extra_line[0] = '\0';
        bool built = sets == 2u && rounds == 3u && count == end_idx + 1u && count <= 256u && lines[0] != NULL;
        if (built)
        {
            for (uint32_t i = 0u; i < count; i += 1u)
            {
                out_ptrs[i] = lines[i];
                out_lens[i] = strlen(lines[i]);
            }
            out_n = count;
            if (mut == 0u || mut == 3u || mut == 15u || mut == 16u)
            {
                // Drop one line: mid-round-2 sample (0), last sample of round 3 (3), warmup (15), or first (16).
                const uint32_t drop = (mut == 0u) ? (r2_idx + 5u) : ((mut == 3u) ? (end_idx - 1u) : ((mut == 15u) ? (warmup_idx + 2u) : first_idx));
                out_n = 0u;
                for (uint32_t i = 0u; i < count; i += 1u)
                {
                    if (i != drop)
                    {
                        out_ptrs[out_n] = lines[i];
                        out_lens[out_n] = strlen(lines[i]);
                        out_n += 1u;
                    }
                }
            }
            else if (mut == 1u || mut == 2u)
            {
                // Missing final round completely, with footer kept (1) or EOF after round 2 (2).
                out_n = r3_idx;
                if (mut == 1u)
                {
                    out_ptrs[out_n] = lines[end_idx];
                    out_lens[out_n] = strlen(lines[end_idx]);
                    out_n += 1u;
                }
            }
            else if (mut == 4u || mut == 5u)
            {
                // One order only in round 2 (4) or set 1 missing R-order in round 1 (5).
                const uint32_t lo = (mut == 4u) ? r2_idx : r1_idx;
                const uint32_t hi = (mut == 4u) ? r3_idx : r2_idx;
                const char* const needle = (mut == 4u) ? " order=F " : " order=R set=1 ";
                out_n = 0u;
                for (uint32_t i = 0u; i < count; i += 1u)
                {
                    if (!(i >= lo && i < hi && strstr(lines[i], needle) != NULL))
                    {
                        out_ptrs[out_n] = lines[i];
                        out_lens[out_n] = strlen(lines[i]);
                        out_n += 1u;
                    }
                }
            }
            else if (mut == 6u)
            {
                // Duplicate counted sample in round 1.
                out_n = 0u;
                for (uint32_t i = 0u; i < count; i += 1u)
                {
                    out_ptrs[out_n] = lines[i];
                    out_lens[out_n] = strlen(lines[i]);
                    out_n += 1u;
                    if (i == r1_idx + 1u)
                    {
                        out_ptrs[out_n] = lines[i];
                        out_lens[out_n] = strlen(lines[i]);
                        out_n += 1u;
                    }
                }
            }
            else if (mut == 7u)
            {
                // Misplaced / swapped samples in round 1.
                const char* tp = out_ptrs[r1_idx + 1u];
                const size_t tl = out_lens[r1_idx + 1u];
                out_ptrs[r1_idx + 1u] = out_ptrs[r1_idx + 3u];
                out_lens[r1_idx + 1u] = out_lens[r1_idx + 3u];
                out_ptrs[r1_idx + 3u] = tp;
                out_lens[r1_idx + 3u] = tl;
            }
            else if (mut == 8u)
            {
                // Wrong order parity in round 2 (swap F and R halves of set 0).
                for (uint32_t k = 0u; k < 8u; k += 1u)
                {
                    const char* tp = out_ptrs[r2_idx + k];
                    const size_t tl = out_lens[r2_idx + k];
                    out_ptrs[r2_idx + k] = out_ptrs[r2_idx + 8u + k];
                    out_lens[r2_idx + k] = out_lens[r2_idx + 8u + k];
                    out_ptrs[r2_idx + 8u + k] = tp;
                    out_lens[r2_idx + 8u + k] = tl;
                }
            }
            else if (mut == 9u || mut == 11u || mut == 23u)
            {
                // In-place single-byte corruption: order=X (9), wrong prev_arm (11), header repeat=1 (23).
                const uint32_t idx = (mut == 23u) ? 0u : (r1_idx + 1u);
                const char* const pat = (mut == 9u) ? " order=F " : ((mut == 11u) ? " prev_arm=A1 " : " repeat=2 ");
                const size_t off = (mut == 9u) ? 7u : ((mut == 11u) ? 10u : 8u);
                const char repl = (mut == 9u) ? 'X' : ((mut == 11u) ? 'B' : '1');
                char* p = strstr(lines[idx], pat);
                built = p != NULL;
                if (built)
                {
                    p[off] = repl;
                }
            }
            else if (mut == 10u || mut == 20u)
            {
                // Wrong state: state=other on counted second repeat (10) or state=self on first repeat (20).
                const uint32_t idx = (mut == 10u) ? (r1_idx + 1u) : r1_idx;
                const char* const old_s = (mut == 10u) ? " state=self " : " state=other ";
                const char* const new_s = (mut == 10u) ? " state=other " : " state=self ";
                char* p = strstr(lines[idx], old_s);
                built = p != NULL;
                if (built)
                {
                    const int n = snprintf(extra_line, sizeof(extra_line), "%.*s%s%s", (int)(p - lines[idx]), lines[idx], new_s, p + strlen(old_s));
                    out_ptrs[idx] = extra_line;
                    out_lens[idx] = n > 0 ? (size_t)n : 0u;
                }
            }
            else if (mut == 12u || mut == 13u)
            {
                // Zero (12) or negative (13) wall_ns value.
                char* p = strstr(lines[r1_idx + 1u], " wall_ns=");
                char* q = p != NULL ? strchr(p + 9, ' ') : NULL;
                built = p != NULL && q != NULL;
                if (built)
                {
                    const int n = snprintf(extra_line, sizeof(extra_line), "%.*s wall_ns=%s%s",
                                           (int)(p - lines[r1_idx + 1u]), lines[r1_idx + 1u], (mut == 12u) ? "0" : "-100", q);
                    out_ptrs[r1_idx + 1u] = extra_line;
                    out_lens[r1_idx + 1u] = n > 0 ? (size_t)n : 0u;
                }
            }
            else if (mut == 14u || mut == 21u || mut == 22u)
            {
                // Cycle corruptions: cycles_u+cycles_k!=cycles (14), zero cycles (21), missing cycle fields (22).
                const char* const key = (mut == 14u) ? " cycles_k=" : " cycles=";
                const char* const tail = (mut == 14u) ? " cycles_k=1\n" : ((mut == 21u) ? " cycles=0 cycles_u=0 cycles_k=0\n" : "\n");
                char* p = strstr(lines[r1_idx + 1u], key);
                built = has_cycles && p != NULL;
                if (built)
                {
                    const int n = snprintf(extra_line, sizeof(extra_line), "%.*s%s", (int)(p - lines[r1_idx + 1u]), lines[r1_idx + 1u], tail);
                    out_ptrs[r1_idx + 1u] = extra_line;
                    out_lens[r1_idx + 1u] = n > 0 ? (size_t)n : 0u;
                }
            }
            else if (mut == 17u)
            {
                // Warmup line tagged as sample.
                built = strncmp(lines[warmup_idx], "warmup ", 7u) == 0;
                if (built)
                {
                    const int n = snprintf(extra_line, sizeof(extra_line), "sample %s", lines[warmup_idx] + 7);
                    out_ptrs[warmup_idx] = extra_line;
                    out_lens[warmup_idx] = n > 0 ? (size_t)n : 0u;
                }
            }
            else if (mut == 18u)
            {
                // Trailing extra line after both-orders-end footer.
                const int n = snprintf(extra_line, sizeof(extra_line), "extra=1\n");
                out_ptrs[out_n] = extra_line;
                out_lens[out_n] = n > 0 ? (size_t)n : 0u;
                out_n += 1u;
            }
            else if (mut == 19u)
            {
                // Trailing garbage token appended to a sample line.
                const size_t len = out_lens[r1_idx + 1u];
                built = len > 1u && lines[r1_idx + 1u][len - 1u] == '\n';
                if (built)
                {
                    const int n = snprintf(extra_line, sizeof(extra_line), "%.*s bogus=1\n", (int)(len - 1u), lines[r1_idx + 1u]);
                    out_ptrs[r1_idx + 1u] = extra_line;
                    out_lens[r1_idx + 1u] = n > 0 ? (size_t)n : 0u;
                }
            }
            else if (mut == 24u)
            {
                // Mislabeled header (b2=A2 a2=B2) with every line's label= and prev= matching that wrong mapping.
                char* p = strstr(lines[0], " b2=B2 a2=A2\n");
                built = p != NULL;
                if (built)
                {
                    p[4] = 'A';
                    p[10] = 'B';
                    for (uint32_t i = 1u; i < end_idx; i += 1u)
                    {
                        wfb_test_swap_b2_a2_token(lines[i], " label=");
                        wfb_test_swap_b2_a2_token(lines[i], " prev=");
                    }
                }
            }
            else if (mut == 25u)
            {
                // Non-newline-terminated footer.
                built = out_lens[end_idx] > 1u && lines[end_idx][out_lens[end_idx] - 1u] == '\n';
                if (built)
                {
                    out_lens[end_idx] -= 1u;
                }
            }
            else if (mut == 26u || mut == 27u)
            {
                // Embedded NUL byte + hidden extra bytes inside a sample line (26) or footer line (27).
                const uint32_t idx = (mut == 26u) ? (r1_idx + 1u) : end_idx;
                const char* const hidden = " hidden=1\n";
                const size_t hlen = strlen(hidden);
                const size_t len = out_lens[idx];
                built = len > 1u && lines[idx][len - 1u] == '\n' && len + hlen < sizeof(extra_line);
                if (built)
                {
                    memcpy(extra_line, lines[idx], len - 1u);
                    extra_line[len - 1u] = '\0';
                    memcpy(extra_line + len, hidden, hlen);
                    out_ptrs[idx] = extra_line;
                    out_lens[idx] = len + hlen;
                }
            }
            else if (mut == 28u || mut == 29u)
            {
                // Short cycle-enabled first row (28) or sample row (29) truncated well before cycle token indices.
                const uint32_t idx = (mut == 28u) ? first_idx : (r1_idx + 1u);
                const char* const trunc = (mut == 28u) ? "first order=initial set=0 arm=A1\n" : "sample round=1 order=F set=0 slot=1\n";
                built = has_cycles;
                if (built)
                {
                    const int n = snprintf(extra_line, sizeof(extra_line), "%s", trunc);
                    out_ptrs[idx] = extra_line;
                    out_lens[idx] = n > 0 ? (size_t)n : 0u;
                }
            }
            else if (mut == 30u || mut == 31u)
            {
                // Wrong order=F (30) or missing order=initial (31) on first line.
                char* p = strstr(lines[first_idx], " order=initial ");
                built = p != NULL;
                if (built)
                {
                    const char* const mid = (mut == 30u) ? " order=F " : " ";
                    const int n = snprintf(extra_line, sizeof(extra_line), "%.*s%s%s", (int)(p - lines[first_idx]), lines[first_idx], mid, p + 15);
                    out_ptrs[first_idx] = extra_line;
                    out_lens[first_idx] = n > 0 ? (size_t)n : 0u;
                }
            }
            else
            {
                built = false;
            }
        }
        if (built && wfb_test_write_blobs_file(out_path, out_ptrs, out_lens, out_n))
        {
            char err[512];
            const bool direct_rejected = !wfb_both_orders_read_raw_file(out_path, sets, rounds, has_cycles, scratch, err, sizeof(err)) && err[0] != '\0';
            bool cli_rejected = true;
            if (self_path != NULL && self_path[0] != '\0')
            {
                char f_pair[] = "--pair";
                char f_bo[] = "--both-orders";
                char f_rr[] = "--read-raw";
                char* cli[] = { (char*)self_path, f_pair, f_bo, f_rr, (char*)out_path, NULL };
                cli_rejected = wfb_test_spawn_rc(cli) == 1;
            }
            ok = direct_rejected && cli_rejected;
        }
    }
    return ok;
}

// #7191: self-tests for --pair --both-orders:
//   1. All 13 synthetic fixtures (26 oracle rows for T and C, checked to 0.0000005 unrounded) through the real raw
//      parser and estimator, reproducing #7191's three-row table to 4 decimals and distinct 6-decimal centres on asymmetric-FR.
//   2. Full 8-set x 1024-round capacity (32 files, 131,072 counted-round samples) through the raw parser without truncation.
//   3. Live execution with --copies 2 --reps 3 and {out} (--out-state new and existing): verifies exact run count and
//      alternating F/R order against literal file-identity tables independent of wfb_both_orders_step, exact live vs
//      --read-raw summary equality (catching first-vs-second repeat selection bugs), and order=initial raw lines.
//   4. Pre-spawn refusals (all-plain swapped/repeated names, right names with mismatched commands, trailing/leading/empty
//      ':::', differing explicit -o, wrong arm count, overflowing/bad --reps, bad --repeat/--copies, missing --pair,
//      --sweep-receipt, invalid --read-raw combos): all exit 2 with zero spawns, zero copies, and untouched output/raw.
//   5. Actual raw-file corruption refusals (32 mutations including mislabeled header with matching labels, non-newline
//      footer, embedded NUL + hidden bytes, short cycle-enabled first/sample rows, missing/wrong order=initial, missing
//      final round, single-order round, missing/duplicate/misplaced samples, plus CLI constraint mismatches).
static int wfb_self_test_both_orders(void)
{
    int result = 1;
    static const WfbBothOracleRow oracle[] = {
        { "flat-FR", WFB_BF_FLAT, false, 1.102000, 1.102000, 1.102000, 1.102000, 1.102000, 1.102000, 1.076000, 1.076000, 1.076000, 1.076000, 1.076000, 1.076000 },
        { "rising-FR", WFB_BF_RISING, false, 1.102000, 1.102000, 1.102000, 1.102000, 1.102000, 1.102000, 1.076000, 1.076000, 1.076000, 1.076000, 1.076000, 1.076000 },
        { "slow0-FR", WFB_BF_SLOW0, false, 1.102000, 1.101098, 1.102903, 1.102000, 1.101088, 1.102913, 1.076000, 1.074349, 1.077654, 1.076000, 1.075465, 1.076535 },
        { "slow1-FR", WFB_BF_SLOW1, false, 1.102000, 1.101098, 1.102903, 1.102000, 1.101088, 1.102913, 1.076000, 1.074349, 1.077654, 1.076000, 1.075465, 1.076535 },
        { "slow2-FR", WFB_BF_SLOW2, false, 1.102000, 1.101098, 1.102903, 1.102000, 1.101088, 1.102913, 1.076000, 1.074349, 1.077654, 1.076000, 1.075465, 1.076535 },
        { "slow3-FR", WFB_BF_SLOW3, false, 1.102000, 1.101098, 1.102903, 1.102000, 1.101088, 1.102913, 1.076000, 1.074349, 1.077654, 1.076000, 1.075465, 1.076535 },
        { "unequal-FR", WFB_BF_UNEQUAL, false, 1.102000, 1.101098, 1.102903, 1.102000, 1.101088, 1.102913, 1.076000, 1.074349, 1.077654, 1.076000, 1.075465, 1.076535 },
        { "files-FR", WFB_BF_FILES, false, 1.098165, 1.096816, 1.099515, 1.098165, 1.097256, 1.099075, 1.072255, 1.070939, 1.073574, 1.072255, 1.071723, 1.072788 },
        { "asymmetric-FR", WFB_BF_ASYMMETRIC, false, 1.103475, 1.102623, 1.104328, 1.103419, 1.099527, 1.107325, 1.077531, 1.075876, 1.079188, 1.077373, 1.073931, 1.080827 },
        { "record-debug-F", WFB_BF_RECORD_DEBUG, true, 1.098163, 1.097264, 1.099063, 1.098163, 1.097254, 1.099073, 1.098163, 1.097264, 1.099063, 1.098163, 1.097254, 1.099073 },
        { "record-control-F", WFB_BF_RECORD_CONTROL, true, 0.998513, 0.996267, 1.000765, 0.998513, 0.996201, 1.000831, 0.998513, 0.996267, 1.000765, 0.998513, 0.996201, 1.000831 },
        { "record-debug-FR", WFB_BF_RECORD_DEBUG, false, 1.102000, 1.101098, 1.102903, 1.102000, 1.101088, 1.102913, 1.102000, 1.101098, 1.102903, 1.102000, 1.101088, 1.102913 },
        { "record-control-FR", WFB_BF_RECORD_CONTROL, false, 1.002002, 0.999747, 1.004262, 1.002002, 0.999681, 1.004328, 1.002002, 0.999747, 1.004262, 1.002002, 0.999681, 1.004328 },
    };
    const uint32_t oracle_count = (uint32_t)(sizeof(oracle) / sizeof(oracle[0]));
    WfbBothOrdersData* data = (WfbBothOrdersData*)calloc(1u, sizeof(WfbBothOrdersData));
    bool numeric_ok = data != NULL;
    bool table_ok = false;
    bool print_ok = false;
    WfbBothOrdersCI tbl_debug_f;
    WfbBothOrdersCI tbl_ctrl_f;
    WfbBothOrdersCI tbl_debug_fr;
    memset(&tbl_debug_f, 0, sizeof(tbl_debug_f));
    memset(&tbl_ctrl_f, 0, sizeof(tbl_ctrl_f));
    memset(&tbl_debug_fr, 0, sizeof(tbl_debug_fr));

    // 1. Numeric fixtures (26 oracle rows: 13 cases x time & cycles).
    printf("wf_bench --self-test: --both-orders numeric oracle (n=8 sets, R=15 rounds, tol=0.0000005):\n");
    for (uint32_t idx = 0u; numeric_ok && idx < oracle_count; idx += 1u)
    {
        const WfbBothOracleRow* row = &oracle[idx];
        FILE* f = tmpfile();
        char err[512];
        if (f == NULL || !wfb_test_both_write_raw(f, 8u, 15u, true, row->kind))
        {
            numeric_ok = false;
        }
        else
        {
            rewind(f);
            numeric_ok = wfb_both_orders_read_raw_stream(f, 8u, 15u, true, data, err, sizeof(err));
        }
        if (f != NULL)
        {
            fclose(f);
        }
        if (numeric_ok)
        {
            WfbBothOrdersCI t_ci;
            WfbBothOrdersCI c_ci;
            memset(&t_ci, 0, sizeof(t_ci));
            memset(&c_ci, 0, sizeof(c_ci));
            if (row->forward_only)
            {
                // Historical forward-only bias demonstration reusing the exact estimator components on order 0.
                double set_y[BUSTER_WFB_MAX_COPIES];
                double round_y[BUSTER_WFB_MAX_REPS];
                if (wfb_both_orders_order_contrasts(data->wall.values[0], 8u, 15u, set_y, round_y))
                {
                    t_ci.files = wfb_both_orders_files_ci(set_y, 8u);
                    t_ci.rounds = wfb_trimmed_log_ci(round_y, 15u);
                    t_ci.ok = t_ci.files.ok && t_ci.rounds.ok;
                }
                if (wfb_both_orders_order_contrasts(data->cycles.values[0], 8u, 15u, set_y, round_y))
                {
                    c_ci.files = wfb_both_orders_files_ci(set_y, 8u);
                    c_ci.rounds = wfb_trimmed_log_ci(round_y, 15u);
                    c_ci.ok = c_ci.files.ok && c_ci.rounds.ok;
                }
            }
            else
            {
                t_ci = wfb_both_orders_estimate_metric(&data->wall, 8u, 15u);
                c_ci = wfb_both_orders_estimate_metric(&data->cycles, 8u, 15u);
            }
            const bool t_ok = wfb_test_ci_close(&t_ci.files, row->t_fr, row->t_flo, row->t_fhi) &&
                              wfb_test_ci_close(&t_ci.rounds, row->t_rr, row->t_rlo, row->t_rhi);
            const bool c_ok = wfb_test_ci_close(&c_ci.files, row->c_fr, row->c_flo, row->c_fhi) &&
                              wfb_test_ci_close(&c_ci.rounds, row->c_rr, row->c_rlo, row->c_rhi);
            printf("  %-18s T  files %.6f [%.6f, %.6f]  rounds %.6f [%.6f, %.6f]\n",
                   row->name, t_ci.files.ratio, t_ci.files.low, t_ci.files.high, t_ci.rounds.ratio, t_ci.rounds.low, t_ci.rounds.high);
            printf("  %-18s C  files %.6f [%.6f, %.6f]  rounds %.6f [%.6f, %.6f]\n",
                   row->name, c_ci.files.ratio, c_ci.files.low, c_ci.files.high, c_ci.rounds.ratio, c_ci.rounds.low, c_ci.rounds.high);
            if (!t_ok || !c_ok)
            {
                fprintf(stderr, "FAIL self-test both-orders oracle mismatch on %s (t_ok=%d c_ok=%d)\n", row->name, (int)t_ok, (int)c_ok);
                numeric_ok = false;
            }
            if (strcmp(row->name, "record-debug-F") == 0)
            {
                tbl_debug_f = t_ci;
            }
            else if (strcmp(row->name, "record-control-F") == 0)
            {
                tbl_ctrl_f = t_ci;
            }
            else if (strcmp(row->name, "record-debug-FR") == 0)
            {
                tbl_debug_fr = t_ci;
            }
            else if (strcmp(row->name, "asymmetric-FR") == 0)
            {
                char pbuf[8192];
                print_ok = wfb_test_capture_both_print(data, &t_ci, &c_ci, pbuf, sizeof(pbuf)) &&
                           strstr(pbuf, "both-orders | time   | B/A | between-files 1.103475 [1.102623, 1.104328] (n=8 sets, df=7) | between-rounds 1.103419 [1.099527, 1.107325] (R=15 rounds, k=3, df=8)") != NULL &&
                           strstr(pbuf, "both-orders | cycles | B/A | between-files 1.077531 [1.075876, 1.079188] (n=8 sets, df=7) | between-rounds 1.077373 [1.073931, 1.080827] (R=15 rounds, k=3, df=8)") != NULL &&
                           strstr(pbuf, "to A1") == NULL && strstr(pbuf, "copy-gmean") == NULL && strstr(pbuf, "round-trim") == NULL && strstr(pbuf, "paired-trim") == NULL;
            }
        }
    }
    if (numeric_ok)
    {
        char r1[128];
        char r2[128];
        char r3[128];
        snprintf(r1, sizeof(r1), "%.4f [%.4f, %.4f] | %.4f [%.4f, %.4f]",
                 tbl_debug_f.files.ratio, tbl_debug_f.files.low, tbl_debug_f.files.high,
                 tbl_debug_f.rounds.ratio, tbl_debug_f.rounds.low, tbl_debug_f.rounds.high);
        snprintf(r2, sizeof(r2), "%.4f [%.4f, %.4f] | %.4f [%.4f, %.4f]",
                 tbl_ctrl_f.files.ratio, tbl_ctrl_f.files.low, tbl_ctrl_f.files.high,
                 tbl_ctrl_f.rounds.ratio, tbl_ctrl_f.rounds.low, tbl_ctrl_f.rounds.high);
        snprintf(r3, sizeof(r3), "%.4f [%.4f, %.4f] | %.4f [%.4f, %.4f]",
                 tbl_debug_fr.files.ratio, tbl_debug_fr.files.low, tbl_debug_fr.files.high,
                 tbl_debug_fr.rounds.ratio, tbl_debug_fr.rounds.low, tbl_debug_fr.rounds.high);
        table_ok = strcmp(r1, "1.0982 [1.0973, 1.0991] | 1.0982 [1.0973, 1.0991]") == 0 && tbl_debug_f.files.high <= 1.10 && tbl_debug_f.rounds.high <= 1.10 &&
                   strcmp(r2, "0.9985 [0.9963, 1.0008] | 0.9985 [0.9962, 1.0008]") == 0 && tbl_ctrl_f.files.low <= 1.0 && tbl_ctrl_f.files.high >= 1.0 &&
                   tbl_ctrl_f.rounds.low <= 1.0 && tbl_ctrl_f.rounds.high >= 1.0 &&
                   strcmp(r3, "1.1020 [1.1011, 1.1029] | 1.1020 [1.1011, 1.1029]") == 0 && tbl_debug_fr.files.high > 1.10 && tbl_debug_fr.rounds.high > 1.10;
        printf("wf_bench --self-test: #7191 table (4 decimals):\n");
        printf("  forward-only -g1    | %s | passes, wrongly (<=1.10)\n", r1);
        printf("  forward-only ctrl   | %s | holds 1.00\n", r2);
        printf("  both-orders -g1     | %s | fails, rightly (>1.10)\n", r3);
    }

    // 2. Full capacity check: 8 sets (32 files) x 1024 counted rounds = 131,072 counted-round samples without truncation.
    bool cap_ok = (uint32_t)BUSTER_WFB_MAX_PAIR_SAMPLES >= (uint32_t)(BUSTER_WFB_MAX_REPS + 1) * 2u * (uint32_t)BUSTER_WFB_MAX_UNITS * 2u &&
                  (uint32_t)BUSTER_WFB_MAX_STATE_SAMPLES >= (uint32_t)BUSTER_WFB_MAX_REPS * 2u * 2u &&
                  BUSTER_WFB_MAX_COPIES * BUSTER_WFB_BOTH_ARMS == BUSTER_WFB_MAX_UNITS && data != NULL;
    if (cap_ok)
    {
        FILE* cf = tmpfile();
        char err[512];
        if (cf == NULL || !wfb_test_both_write_raw(cf, 8u, 1024u, true, WFB_BF_FLAT))
        {
            cap_ok = false;
        }
        else
        {
            rewind(cf);
            cap_ok = wfb_both_orders_read_raw_stream(cf, 8u, 1024u, true, data, err, sizeof(err));
            if (cap_ok)
            {
                const WfbBothOrdersCI wt = wfb_both_orders_estimate_metric(&data->wall, 8u, 1024u);
                const WfbBothOrdersCI wc = wfb_both_orders_estimate_metric(&data->cycles, 8u, 1024u);
                const uint64_t last_t = wfb_test_both_counted_val(WFB_BF_FLAT, false, 7u, 1023u, 3u, 1u, 1u, 61u);
                const uint64_t last_c = wfb_test_both_counted_val(WFB_BF_FLAT, true, 7u, 1023u, 3u, 1u, 1u, 61u);
                cap_ok = wfb_test_ci_close(&wt.files, 1.102, 1.102, 1.102) && wfb_test_ci_close(&wt.rounds, 1.102, 1.102, 1.102) &&
                         wfb_test_ci_close(&wc.files, 1.076, 1.076, 1.076) && wfb_test_ci_close(&wc.rounds, 1.076, 1.076, 1.076) &&
                         data->wall.values[1][7][3][1023] == last_t && data->cycles.values[1][7][3][1023] == last_c;
            }
        }
        if (cf != NULL)
        {
            fclose(cf);
        }
    }

    // 3, 4, 5. Live execution order/count/file-identity, pre-spawn refusals, and corrupt raw-file refusals.
    bool live_ok = false;
    bool refuse_ok = false;
    bool corrupt_ok = false;
    char self_path[4096];
    const ssize_t sl = readlink("/proc/self/exe", self_path, sizeof(self_path) - 1u);
    if (sl > 0)
    {
        self_path[sl] = '\0';
    }
    else
    {
        self_path[0] = '\0';
    }
    const char* tmp = getenv("TMPDIR");
    char dir[4096];
    snprintf(dir, sizeof(dir), "%s/wf_bench-both-test-XXXXXX", (tmp != NULL && tmp[0] != '\0') ? tmp : "/tmp");
    if (data != NULL && self_path[0] != '\0' && mkdtemp(dir) != NULL)
    {
        const int cur_cpu = sched_getcpu();
        char cpu_str[16];
        snprintf(cpu_str, sizeof(cpu_str), "%d", cur_cpu >= 0 ? cur_cpu : 0);

        // 3. Live run: sets=2, reps=3 -> 8 first + 32 warmup + 96 counted-round runs = 136 runs.
        char log_new[4200];
        char raw_new[4200];
        char raw_ex[4200];
        snprintf(log_new, sizeof(log_new), "%s/live_new.log", dir);
        snprintf(raw_new, sizeof(raw_new), "%s/live_new.raw", dir);
        snprintf(raw_ex, sizeof(raw_ex), "%s/live_ex.raw", dir);
        char probe_new[4400];
        snprintf(probe_new, sizeof(probe_new), "printf '%%s %%s\\n' \"$1\" \"$(readlink /proc/$$/exe)\" >> '%s' && printf '0123456789ab' > \"$2\"", log_new);
        char probe_ex[] = "printf 'abcdef012345' > \"$2\"";
        char f_pair[] = "--pair";
        char f_bo[] = "--both-orders";
        char f_cpu[] = "--cpu";
        char f_reps[] = "--reps";
        char f_rep[] = "--repeat";
        char f_cop[] = "--copies";
        char f_cdir[] = "--copy-dir";
        char f_sib[] = "--sibling-max";
        char f_hun[] = "100";
        char f_ost[] = "--out-state";
        char f_new[] = "new";
        char f_ex[] = "existing";
        char f_raw[] = "--raw";
        char f_rr[] = "--read-raw";
        char f_cc[] = "--core-cycles";
        char f_sr[] = "--sweep-receipt";
        char f_dd[] = "--";
        char sep[] = ":::";
        char sh[] = "/bin/sh";
        char sc[] = "-c";
        char und[] = "_";
        char tag_a[] = "A";
        char tag_b[] = "B";
        char ph[] = "{out}";
        char l_a1[] = "A1";
        char l_b1[] = "B1";
        char l_b2[] = "B2";
        char l_a2[] = "A2";
        char n0[] = "0";
        char n1[] = "1";
        char n2[] = "2";
        char n3[] = "3";
        char n9[] = "9";
        char n1025[] = "1025";

        char* live_new_cli[] = {
            self_path, f_pair, f_bo, f_cpu, cpu_str, f_reps, n3, f_cop, n2, f_cdir, dir, f_sib, f_hun, f_ost, f_new, f_raw, raw_new, f_dd,
            l_a1, sh, sc, probe_new, und, tag_a, ph, sep,
            l_b1, sh, sc, probe_new, und, tag_b, ph, sep,
            l_b2, sh, sc, probe_new, und, tag_b, ph, sep,
            l_a2, sh, sc, probe_new, und, tag_a, ph, NULL,
        };
        char* live_ex_cli[] = {
            self_path, f_pair, f_bo, f_cpu, cpu_str, f_reps, n2, f_cop, n2, f_cdir, dir, f_sib, f_hun, f_ost, f_ex, f_raw, raw_ex, f_dd,
            l_a1, sh, sc, probe_ex, und, tag_a, ph, sep,
            l_b1, sh, sc, probe_ex, und, tag_a, ph, sep,
            l_b2, sh, sc, probe_ex, und, tag_a, ph, sep,
            l_a2, sh, sc, probe_ex, und, tag_a, ph, NULL,
        };
        char* read_new_cli[] = { self_path, f_pair, f_bo, f_rr, raw_new, f_cop, n2, f_reps, n3, NULL };
        char* read_ex_cli[] = { self_path, f_pair, f_bo, f_rr, raw_ex, f_cop, n2, f_reps, n2, NULL };
        char live_new_out[4096];
        char read_new_out[4096];
        char live_ex_out[4096];
        char read_ex_out[4096];
        bool new_ran = wfb_test_spawn_capture_io(live_new_cli, live_new_out, sizeof(live_new_out), NULL, 0u) == 0 &&
                       wfb_test_spawn_capture_io(read_new_cli, read_new_out, sizeof(read_new_out), NULL, 0u) == 0;
        bool ex_ran = wfb_test_spawn_capture_io(live_ex_cli, live_ex_out, sizeof(live_ex_out), NULL, 0u) == 0 &&
                      wfb_test_spawn_capture_io(read_ex_cli, read_ex_out, sizeof(read_ex_out), NULL, 0u) == 0;
        // Exact production-vs-production equality: live summary must match --read-raw of its own saved raw file
        // byte-for-byte from the first arm line through the 6-decimal intervals (catches rep=0 vs rep=1 bugs).
        if (new_ran)
        {
            const char* lb = strstr(live_new_out, "\n  A1 ");
            const char* rb = strstr(read_new_out, "\n  A1 ");
            new_ran = lb != NULL && rb != NULL && strstr(lb, "both-orders | time   | B/A | between-files ") != NULL && strcmp(lb, rb) == 0 &&
                      wfb_test_file_contains(raw_new, "first order=initial set=0 arm=A1 label=A1 ") &&
                      wfb_test_file_contains(raw_new, "warmup round=0 order=F set=0 slot=0 arm=A1 label=A1 ") &&
                      wfb_test_file_contains(raw_new, "sample round=1 order=F set=0 slot=0 arm=A1 label=A1 ") &&
                      wfb_test_file_contains(raw_new, "sample round=2 order=R set=0 slot=0 arm=B2 label=B2 ") &&
                      wfb_test_file_contains(raw_new, "sample round=3 order=F set=0 slot=0 arm=A1 label=A1 ");
        }
        if (ex_ran)
        {
            const char* lb = strstr(live_ex_out, "\n  A1 ");
            const char* rb = strstr(read_ex_out, "\n  A1 ");
            ex_ran = lb != NULL && rb != NULL && strstr(lb, "both-orders | time   | B/A | between-files ") != NULL && strcmp(lb, rb) == 0;
        }
        if (new_ran)
        {
            // Verify exact 136 runs, exact alternating F/R order, and identical 4 copy files per set across F and R
            // using literal expected unit schedules completely independent of wfb_both_orders_step.
            static const uint8_t fr_units[32] = {
                0u, 0u, 1u, 1u, 2u, 2u, 3u, 3u, 2u, 2u, 3u, 3u, 0u, 0u, 1u, 1u,
                4u, 4u, 5u, 5u, 6u, 6u, 7u, 7u, 6u, 6u, 7u, 7u, 4u, 4u, 5u, 5u,
            };
            static const uint8_t rf_units[32] = {
                2u, 2u, 3u, 3u, 0u, 0u, 1u, 1u, 0u, 0u, 1u, 1u, 2u, 2u, 3u, 3u,
                6u, 6u, 7u, 7u, 4u, 4u, 5u, 5u, 4u, 4u, 5u, 5u, 6u, 6u, 7u, 7u,
            };
            FILE* lf = fopen(log_new, "r");
            if (lf == NULL)
            {
                new_ran = false;
            }
            else
            {
                char seen_paths[8][512];
                memset(seen_paths, 0, sizeof(seen_paths));
                char line[600];
                uint32_t idx = 0u;
                while (new_ran && fgets(line, (int)sizeof(line), lf) != NULL)
                {
                    char tag[16];
                    char exe[512];
                    if (sscanf(line, "%15s %511s", tag, exe) != 2)
                    {
                        new_ran = false;
                        break;
                    }
                    uint32_t exp_unit = 0u;
                    if (idx < 8u)
                    {
                        exp_unit = idx;
                        snprintf(seen_paths[exp_unit], sizeof(seen_paths[exp_unit]), "%s", exe);
                        for (uint32_t prev_u = 0u; prev_u < exp_unit; prev_u += 1u)
                        {
                            new_ran = new_ran && strcmp(seen_paths[prev_u], exe) != 0;
                        }
                    }
                    else if (idx < 136u)
                    {
                        const uint32_t run_idx = idx - 8u;
                        const uint32_t raw_r = run_idx / 32u;
                        const uint32_t slot = run_idx % 32u;
                        exp_unit = (raw_r == 2u) ? (uint32_t)rf_units[slot] : (uint32_t)fr_units[slot];
                        new_ran = new_ran && strcmp(seen_paths[exp_unit], exe) == 0;
                    }
                    else
                    {
                        new_ran = false;
                    }
                    const uint32_t exp_arm = exp_unit % 4u;
                    const char* const exp_tag = (exp_arm == 1u || exp_arm == 2u) ? "B" : "A";
                    new_ran = new_ran && strcmp(tag, exp_tag) == 0;
                    idx += 1u;
                }
                fclose(lf);
                new_ran = new_ran && idx == 136u;
            }
        }
        char err[512];
        live_ok = new_ran && ex_ran && wfb_both_orders_read_raw_file(raw_new, 2u, 3u, false, data, err, sizeof(err)) &&
                  wfb_both_orders_read_raw_file(raw_ex, 2u, 2u, false, data, err, sizeof(err));
        (void)unlink(log_new);
        (void)unlink(raw_new);
        (void)unlink(raw_ex);

        // 4. Positive control + pre-spawn refusals. Targeted name, delimiter, and command-mismatch refusals use valid
        //    {out} output arguments (identical to the positive control) and assert exact stderr diagnostics so they
        //    cannot pass for an unrelated --out-state alias error. Output-sentinel safety is verified separately.
        char marker[4200];
        char raw_sent[4200];
        char out_sent[4200];
        char pos_raw[4200];
        char ref_copy_dir[4200];
        snprintf(marker, sizeof(marker), "%s/must_not_exist", dir);
        snprintf(raw_sent, sizeof(raw_sent), "%s/refuse_sentinel.raw", dir);
        snprintf(out_sent, sizeof(out_sent), "%s/refuse_sentinel.o", dir);
        snprintf(pos_raw, sizeof(pos_raw), "%s/pos_ctrl.raw", dir);
        snprintf(ref_copy_dir, sizeof(ref_copy_dir), "%s/ref_copies", dir);
        dev_t sent_dev = 0;
        ino_t sent_ino = 0;
        dev_t out_dev = 0;
        ino_t out_ino = 0;
        bool r_ok = mkdir(ref_copy_dir, 0700) == 0 &&
                    wfb_test_write_file(raw_sent, "untouched-raw", 13u, &sent_dev, &sent_ino) &&
                    wfb_test_write_file(out_sent, "untouched-out", 13u, &out_dev, &out_ino);
        char cmd_mark[4400];
        snprintf(cmd_mark, sizeof(cmd_mark), "echo RAN > '%s' && printf '0123456789ab' > \"$2\"", marker);
        char cmd_ok[] = "printf '0123456789ab' > \"$2\"";
        char arg_x[] = "X";
        char arg_y[] = "Y";
        char arg_o[] = "-o";
        char l_plain[] = "plain";
        char n_huge[] = "999999999999999999999999999";
        char n_bad[] = "5abc";
        char out_a1[4200];
        char out_a2[4200];
        snprintf(out_a1, sizeof(out_a1), "%s/a1.o", dir);
        snprintf(out_a2, sizeof(out_a2), "%s/a2.o", dir);

        // 4a. Positive control: canonical A1 B1 B2 A2 with valid {out} and identical plain commands must succeed (rc=0).
        char* pos_plain_ctrl[] = {
            self_path, f_pair, f_bo, f_cpu, cpu_str, f_reps, n2, f_cop, n2, f_cdir, ref_copy_dir, f_sib, f_hun, f_ost, f_ex, f_raw, pos_raw, f_dd,
            l_a1, sh, sc, cmd_ok, und, arg_o, ph, sep, l_b1, sh, sc, cmd_ok, und, arg_o, ph, sep,
            l_b2, sh, sc, cmd_ok, und, arg_o, ph, sep, l_a2, sh, sc, cmd_ok, und, arg_o, ph, NULL,
        };
        r_ok = r_ok && wfb_test_spawn_rc(pos_plain_ctrl) == 0 && wfb_test_dir_empty(ref_copy_dir);
        (void)unlink(pos_raw);

        // 4b. All-plain identical commands with valid {out} and swapped/repeated/non-canonical names or bad ':::'.
        char* ref_plain_swap[] = {
            self_path, f_pair, f_bo, f_cpu, cpu_str, f_reps, n2, f_cop, n2, f_cdir, ref_copy_dir, f_sib, f_hun, f_ost, f_ex, f_raw, raw_sent, f_dd,
            l_a1, sh, sc, cmd_mark, und, arg_o, ph, sep, l_b1, sh, sc, cmd_mark, und, arg_o, ph, sep,
            l_a2, sh, sc, cmd_mark, und, arg_o, ph, sep, l_b2, sh, sc, cmd_mark, und, arg_o, ph, NULL,
        };
        char* ref_plain_aabb[] = {
            self_path, f_pair, f_bo, f_cpu, cpu_str, f_reps, n2, f_cop, n2, f_cdir, ref_copy_dir, f_sib, f_hun, f_ost, f_ex, f_raw, raw_sent, f_dd,
            l_a1, sh, sc, cmd_mark, und, arg_o, ph, sep, l_a2, sh, sc, cmd_mark, und, arg_o, ph, sep,
            l_b1, sh, sc, cmd_mark, und, arg_o, ph, sep, l_b2, sh, sc, cmd_mark, und, arg_o, ph, NULL,
        };
        char* ref_plain_dup[] = {
            self_path, f_pair, f_bo, f_cpu, cpu_str, f_reps, n2, f_cop, n2, f_cdir, ref_copy_dir, f_sib, f_hun, f_ost, f_ex, f_raw, raw_sent, f_dd,
            l_a1, sh, sc, cmd_mark, und, arg_o, ph, sep, l_b1, sh, sc, cmd_mark, und, arg_o, ph, sep,
            l_b1, sh, sc, cmd_mark, und, arg_o, ph, sep, l_a2, sh, sc, cmd_mark, und, arg_o, ph, NULL,
        };
        char* ref_plain_noncanon[] = {
            self_path, f_pair, f_bo, f_cpu, cpu_str, f_reps, n2, f_cop, n2, f_cdir, ref_copy_dir, f_sib, f_hun, f_ost, f_ex, f_raw, raw_sent, f_dd,
            l_plain, sh, sc, cmd_mark, und, arg_o, ph, sep, l_plain, sh, sc, cmd_mark, und, arg_o, ph, sep,
            l_plain, sh, sc, cmd_mark, und, arg_o, ph, sep, l_plain, sh, sc, cmd_mark, und, arg_o, ph, NULL,
        };
        char* ref_trail_delim[] = {
            self_path, f_pair, f_bo, f_cpu, cpu_str, f_reps, n2, f_cop, n2, f_cdir, ref_copy_dir, f_sib, f_hun, f_ost, f_ex, f_raw, raw_sent, f_dd,
            l_a1, sh, sc, cmd_mark, und, arg_o, ph, sep, l_b1, sh, sc, cmd_mark, und, arg_o, ph, sep,
            l_b2, sh, sc, cmd_mark, und, arg_o, ph, sep, l_a2, sh, sc, cmd_mark, und, arg_o, ph, sep, NULL,
        };
        char* ref_lead_delim[] = {
            self_path, f_pair, f_bo, f_cpu, cpu_str, f_reps, n2, f_cop, n2, f_cdir, ref_copy_dir, f_sib, f_hun, f_ost, f_ex, f_raw, raw_sent, f_dd,
            sep, l_a1, sh, sc, cmd_mark, und, arg_o, ph, sep, l_b1, sh, sc, cmd_mark, und, arg_o, ph, sep,
            l_b2, sh, sc, cmd_mark, und, arg_o, ph, sep, l_a2, sh, sc, cmd_mark, und, arg_o, ph, NULL,
        };
        char* ref_empty_delim[] = {
            self_path, f_pair, f_bo, f_cpu, cpu_str, f_reps, n2, f_cop, n2, f_cdir, ref_copy_dir, f_sib, f_hun, f_ost, f_ex, f_raw, raw_sent, f_dd,
            l_a1, sh, sc, cmd_mark, und, arg_o, ph, sep, sep, l_b1, sh, sc, cmd_mark, und, arg_o, ph, sep,
            l_b2, sh, sc, cmd_mark, und, arg_o, ph, sep, l_a2, sh, sc, cmd_mark, und, arg_o, ph, NULL,
        };
        // 4c. Canonical A1 B1 B2 A2 labels with valid {out} and mismatched commands (A1!=A2, B1!=B2, both, differing -o).
        char* ref_a_diff[] = {
            self_path, f_pair, f_bo, f_cpu, cpu_str, f_reps, n2, f_cop, n2, f_cdir, ref_copy_dir, f_sib, f_hun, f_ost, f_ex, f_raw, raw_sent, f_dd,
            l_a1, sh, sc, cmd_mark, und, arg_o, ph, tag_a, sep, l_b1, sh, sc, cmd_mark, und, arg_o, ph, tag_b, sep,
            l_b2, sh, sc, cmd_mark, und, arg_o, ph, tag_b, sep, l_a2, sh, sc, cmd_mark, und, arg_o, ph, arg_x, NULL,
        };
        char* ref_b_diff[] = {
            self_path, f_pair, f_bo, f_cpu, cpu_str, f_reps, n2, f_cop, n2, f_cdir, ref_copy_dir, f_sib, f_hun, f_ost, f_ex, f_raw, raw_sent, f_dd,
            l_a1, sh, sc, cmd_mark, und, arg_o, ph, tag_a, sep, l_b1, sh, sc, cmd_mark, und, arg_o, ph, tag_b, sep,
            l_b2, sh, sc, cmd_mark, und, arg_o, ph, arg_y, sep, l_a2, sh, sc, cmd_mark, und, arg_o, ph, tag_a, NULL,
        };
        char* ref_ab_diff[] = {
            self_path, f_pair, f_bo, f_cpu, cpu_str, f_reps, n2, f_cop, n2, f_cdir, ref_copy_dir, f_sib, f_hun, f_ost, f_ex, f_raw, raw_sent, f_dd,
            l_a1, sh, sc, cmd_mark, und, arg_o, ph, tag_a, sep, l_b1, sh, sc, cmd_mark, und, arg_o, ph, tag_b, sep,
            l_b2, sh, sc, cmd_mark, und, arg_o, ph, arg_y, sep, l_a2, sh, sc, cmd_mark, und, arg_o, ph, arg_x, NULL,
        };
        char* ref_out_diff[] = {
            self_path, f_pair, f_bo, f_cpu, cpu_str, f_reps, n2, f_cop, n2, f_cdir, ref_copy_dir, f_ost, f_new, f_raw, raw_sent, f_dd,
            l_a1, sh, sc, cmd_mark, und, arg_o, out_a1, sep, l_b1, sh, sc, cmd_mark, und, arg_o, ph, sep,
            l_b2, sh, sc, cmd_mark, und, arg_o, ph, sep, l_a2, sh, sc, cmd_mark, und, arg_o, out_a2, NULL,
        };
        // 4d. Separate output-sentinel safety checks: (1) --out-state new with pre-existing out_sent + swapped names
        //     must still exit 2 for canonical arm names before --out-state new's exit-1 check; (2) --out-state existing
        //     with canonical names + identical commands + shared explicit out_sent rejects via output-alias safety.
        char* ref_sent_new_swap[] = {
            self_path, f_pair, f_bo, f_cpu, cpu_str, f_reps, n2, f_cop, n2, f_cdir, ref_copy_dir, f_ost, f_new, f_raw, raw_sent, f_dd,
            l_a1, sh, sc, cmd_mark, und, arg_o, out_sent, sep, l_b1, sh, sc, cmd_mark, und, arg_o, out_sent, sep,
            l_a2, sh, sc, cmd_mark, und, arg_o, out_sent, sep, l_b2, sh, sc, cmd_mark, und, arg_o, out_sent, NULL,
        };
        char* ref_alias_existing[] = {
            self_path, f_pair, f_bo, f_cpu, cpu_str, f_reps, n2, f_cop, n2, f_cdir, ref_copy_dir, f_ost, f_ex, f_raw, raw_sent, f_dd,
            l_a1, sh, sc, cmd_mark, und, arg_o, out_sent, sep, l_b1, sh, sc, cmd_mark, und, arg_o, out_sent, sep,
            l_b2, sh, sc, cmd_mark, und, arg_o, out_sent, sep, l_a2, sh, sc, cmd_mark, und, arg_o, out_sent, NULL,
        };
        // 4e. Wrong arm counts (2, 3, 5).
        char* ref_2arms[] = {
            self_path, f_pair, f_bo, f_cpu, cpu_str, f_reps, n2, f_cop, n2, f_cdir, ref_copy_dir, f_dd,
            l_a1, sh, sc, cmd_mark, sep, l_b1, sh, sc, cmd_mark, NULL,
        };
        char* ref_3arms[] = {
            self_path, f_pair, f_bo, f_cpu, cpu_str, f_reps, n2, f_cop, n2, f_cdir, ref_copy_dir, f_dd,
            l_a1, sh, sc, cmd_mark, sep, l_b1, sh, sc, cmd_mark, sep, l_b2, sh, sc, cmd_mark, NULL,
        };
        char* ref_5arms[] = {
            self_path, f_pair, f_bo, f_cpu, cpu_str, f_reps, n2, f_cop, n2, f_cdir, ref_copy_dir, f_dd,
            l_a1, sh, sc, cmd_mark, sep, l_b1, sh, sc, cmd_mark, sep, l_b2, sh, sc, cmd_mark, sep,
            l_a2, sh, sc, cmd_mark, sep, arg_x, sh, sc, cmd_mark, NULL,
        };
        // 4f. Parameter refusals: --repeat 1/3, --copies omitted/1/9, --reps 0/1/1025/overflow/bad, missing --pair, --sweep-receipt, --read-raw combos.
        char* ref_rep1[] = {
            self_path, f_pair, f_bo, f_cpu, cpu_str, f_reps, n2, f_rep, n1, f_cop, n2, f_cdir, ref_copy_dir, f_dd,
            l_a1, sh, sc, cmd_mark, sep, l_b1, sh, sc, cmd_mark, sep, l_b2, sh, sc, cmd_mark, sep, l_a2, sh, sc, cmd_mark, NULL,
        };
        char* ref_rep3[] = {
            self_path, f_pair, f_bo, f_cpu, cpu_str, f_reps, n2, f_rep, n3, f_cop, n2, f_cdir, ref_copy_dir, f_dd,
            l_a1, sh, sc, cmd_mark, sep, l_b1, sh, sc, cmd_mark, sep, l_b2, sh, sc, cmd_mark, sep, l_a2, sh, sc, cmd_mark, NULL,
        };
        char* ref_cop0[] = {
            self_path, f_pair, f_bo, f_cpu, cpu_str, f_reps, n2, f_cdir, ref_copy_dir, f_dd,
            l_a1, sh, sc, cmd_mark, sep, l_b1, sh, sc, cmd_mark, sep, l_b2, sh, sc, cmd_mark, sep, l_a2, sh, sc, cmd_mark, NULL,
        };
        char* ref_cop1[] = {
            self_path, f_pair, f_bo, f_cpu, cpu_str, f_reps, n2, f_cop, n1, f_cdir, ref_copy_dir, f_dd,
            l_a1, sh, sc, cmd_mark, sep, l_b1, sh, sc, cmd_mark, sep, l_b2, sh, sc, cmd_mark, sep, l_a2, sh, sc, cmd_mark, NULL,
        };
        char* ref_cop9[] = {
            self_path, f_pair, f_bo, f_cpu, cpu_str, f_reps, n2, f_cop, n9, f_cdir, ref_copy_dir, f_dd,
            l_a1, sh, sc, cmd_mark, sep, l_b1, sh, sc, cmd_mark, sep, l_b2, sh, sc, cmd_mark, sep, l_a2, sh, sc, cmd_mark, NULL,
        };
        char* ref_r0[] = {
            self_path, f_pair, f_bo, f_cpu, cpu_str, f_reps, n0, f_cop, n2, f_cdir, ref_copy_dir, f_dd,
            l_a1, sh, sc, cmd_mark, sep, l_b1, sh, sc, cmd_mark, sep, l_b2, sh, sc, cmd_mark, sep, l_a2, sh, sc, cmd_mark, NULL,
        };
        char* ref_r1[] = {
            self_path, f_pair, f_bo, f_cpu, cpu_str, f_reps, n1, f_cop, n2, f_cdir, ref_copy_dir, f_dd,
            l_a1, sh, sc, cmd_mark, sep, l_b1, sh, sc, cmd_mark, sep, l_b2, sh, sc, cmd_mark, sep, l_a2, sh, sc, cmd_mark, NULL,
        };
        char* ref_r1025[] = {
            self_path, f_pair, f_bo, f_cpu, cpu_str, f_reps, n1025, f_cop, n2, f_cdir, ref_copy_dir, f_dd,
            l_a1, sh, sc, cmd_mark, sep, l_b1, sh, sc, cmd_mark, sep, l_b2, sh, sc, cmd_mark, sep, l_a2, sh, sc, cmd_mark, NULL,
        };
        char* ref_rhuge[] = {
            self_path, f_pair, f_bo, f_cpu, cpu_str, f_reps, n_huge, f_cop, n2, f_cdir, ref_copy_dir, f_raw, raw_sent, f_dd,
            l_a1, sh, sc, cmd_mark, sep, l_b1, sh, sc, cmd_mark, sep, l_b2, sh, sc, cmd_mark, sep, l_a2, sh, sc, cmd_mark, NULL,
        };
        char* ref_rbad[] = {
            self_path, f_pair, f_bo, f_cpu, cpu_str, f_reps, n_bad, f_cop, n2, f_cdir, ref_copy_dir, f_raw, raw_sent, f_dd,
            l_a1, sh, sc, cmd_mark, sep, l_b1, sh, sc, cmd_mark, sep, l_b2, sh, sc, cmd_mark, sep, l_a2, sh, sc, cmd_mark, NULL,
        };
        char* ref_nopair[] = { self_path, f_bo, f_dd, sh, sc, cmd_mark, NULL };
        char* ref_sweep[] = {
            self_path, f_pair, f_bo, f_cpu, cpu_str, f_reps, n2, f_cop, n2, f_sr, arg_x, f_cdir, ref_copy_dir, f_dd,
            l_a1, sh, sc, cmd_mark, sep, l_b1, sh, sc, cmd_mark, sep, l_b2, sh, sc, cmd_mark, sep, l_a2, sh, sc, cmd_mark, NULL,
        };
        char* ref_rr_nobo[] = { self_path, f_pair, f_rr, raw_sent, NULL };
        char* ref_rr_raw[] = { self_path, f_pair, f_bo, f_rr, raw_sent, f_raw, raw_sent, NULL };
        char* ref_rr_rhuge[] = { self_path, f_pair, f_bo, f_rr, raw_sent, f_reps, n_huge, NULL };
        char** const refuse_cmds[] = {
            ref_plain_swap, ref_plain_aabb, ref_plain_dup, ref_plain_noncanon,
            ref_trail_delim, ref_lead_delim, ref_empty_delim,
            ref_a_diff, ref_b_diff, ref_ab_diff, ref_out_diff,
            ref_sent_new_swap, ref_alias_existing,
            ref_2arms, ref_3arms, ref_5arms,
            ref_rep1, ref_rep3, ref_cop0, ref_cop1, ref_cop9, ref_r0, ref_r1, ref_r1025, ref_rhuge, ref_rbad,
            ref_nopair, ref_sweep, ref_rr_nobo, ref_rr_raw, ref_rr_rhuge,
        };
        static const char* const refuse_errs[] = {
            "requires arm 2 to be named 'B2'",
            "requires arm 1 to be named 'B1'",
            "requires arm 2 to be named 'B2'",
            "requires arm 0 to be named 'A1'",
            "unexpected leading, trailing or empty ':::' delimiter",
            "unexpected leading, trailing or empty ':::' delimiter",
            "unexpected leading, trailing or empty ':::' delimiter",
            "requires A1 and A2 to run the exact same command",
            "requires B1 and B2 to run the exact same command",
            "requires A1==A2 and B1==B2 on original full commands",
            "requires A1 and A2 to run the exact same command",
            "requires arm 2 to be named 'B2'",
            "--out-state existing requires a distinct output file per arm",
            "requires exactly 4 arms (A1 B1 B2 A2)",
            "requires exactly 4 arms (A1 B1 B2 A2)",
            "requires exactly 4 arms (A1 B1 B2 A2)",
            "--pair --both-orders requires --repeat 2",
            "--pair --both-orders requires --repeat 2",
            "--pair --both-orders requires --repeat 2, --copies 2..8",
            "--pair --both-orders requires --repeat 2, --copies 2..8",
            "--copies takes a count from 1 to 8",
            "--both-orders requires --reps R from 2 to 1024",
            "--both-orders requires --reps R from 2 to 1024",
            "--both-orders requires --reps R from 2 to 1024",
            "--both-orders requires --reps R from 2 to 1024",
            "--both-orders requires --reps R from 2 to 1024",
            "--both-orders needs --pair",
            "--pair --both-orders requires --repeat 2",
            "--read-raw needs --pair --both-orders",
            "--read-raw reads a saved raw file",
            "--both-orders requires --reps R from 2 to 1024",
        };
        const uint32_t refuse_count = (uint32_t)(sizeof(refuse_cmds) / sizeof(refuse_cmds[0]));
        r_ok = r_ok && refuse_count == (uint32_t)(sizeof(refuse_errs) / sizeof(refuse_errs[0]));
        for (uint32_t c = 0u; r_ok && c < refuse_count; c += 1u)
        {
            struct stat st_m;
            char errbuf[1024];
            const int rc = wfb_test_spawn_capture_io(refuse_cmds[c], NULL, 0u, errbuf, sizeof(errbuf));
            r_ok = rc == 2 && strstr(errbuf, refuse_errs[c]) != NULL &&
                   lstat(marker, &st_m) != 0 && errno == ENOENT && wfb_test_dir_empty(ref_copy_dir);
        }
        refuse_ok = r_ok && wfb_test_file_intact(raw_sent, "untouched-raw", 13u, sent_dev, sent_ino) &&
                    wfb_test_file_intact(out_sent, "untouched-out", 13u, out_dev, out_ino) && rmdir(ref_copy_dir) == 0;
        (void)unlink(out_sent);
        (void)unlink(raw_sent);

        // 5. Corrupt raw-file refusals (32 mutations + 3 CLI constraint mismatches).
        char valid_raw[4200];
        char valid_nocyc[4200];
        char valid_2r[4200];
        char bad_raw[4200];
        snprintf(valid_raw, sizeof(valid_raw), "%s/valid_3r.raw", dir);
        snprintf(valid_nocyc, sizeof(valid_nocyc), "%s/valid_nocyc.raw", dir);
        snprintf(valid_2r, sizeof(valid_2r), "%s/valid_2r.raw", dir);
        snprintf(bad_raw, sizeof(bad_raw), "%s/corrupt.raw", dir);
        FILE* vf = fopen(valid_raw, "w");
        bool c_ok = vf != NULL && wfb_test_both_write_raw(vf, 2u, 3u, true, WFB_BF_FLAT);
        if (vf != NULL)
        {
            c_ok = fclose(vf) == 0 && c_ok;
        }
        FILE* ncf = fopen(valid_nocyc, "w");
        c_ok = c_ok && ncf != NULL && wfb_test_both_write_raw(ncf, 2u, 3u, false, WFB_BF_FLAT);
        if (ncf != NULL)
        {
            c_ok = fclose(ncf) == 0 && c_ok;
        }
        FILE* f2r = fopen(valid_2r, "w");
        c_ok = c_ok && f2r != NULL && wfb_test_both_write_raw(f2r, 2u, 2u, true, WFB_BF_FLAT);
        if (f2r != NULL)
        {
            c_ok = fclose(f2r) == 0 && c_ok;
        }
        char* cli_valid[] = { self_path, f_pair, f_bo, f_rr, valid_raw, f_cop, n2, f_reps, n3, f_cc, NULL };
        char* cli_miss_final[] = { self_path, f_pair, f_bo, f_rr, valid_2r, f_cop, n2, f_reps, n3, f_cc, NULL };
        char* cli_bad_sets[] = { self_path, f_pair, f_bo, f_rr, valid_raw, f_cop, n3, f_reps, n3, NULL };
        char* cli_no_cyc[] = { self_path, f_pair, f_bo, f_rr, valid_nocyc, f_cc, NULL };
        c_ok = c_ok && wfb_test_spawn_rc(cli_valid) == 0 &&
               wfb_test_spawn_rc(cli_miss_final) == 1 &&
               wfb_test_spawn_rc(cli_bad_sets) == 1 &&
               wfb_test_spawn_rc(cli_no_cyc) == 1;
        for (uint32_t mut = 0u; c_ok && mut < 32u; mut += 1u)
        {
            c_ok = wfb_test_check_corrupt_raw(valid_raw, bad_raw, self_path, 2u, 3u, true, mut, data);
        }
        (void)unlink(bad_raw);
        (void)unlink(valid_2r);
        (void)unlink(valid_nocyc);
        (void)unlink(valid_raw);
        corrupt_ok = c_ok && rmdir(dir) == 0;
    }
    free(data);

    if (!numeric_ok || !table_ok || !print_ok || !cap_ok || !live_ok || !refuse_ok || !corrupt_ok)
    {
        fprintf(stderr, "FAIL self-test both-orders (numeric=%d table=%d print=%d cap=%d live=%d refuse=%d corrupt=%d)\n",
                (int)numeric_ok, (int)table_ok, (int)print_ok, (int)cap_ok, (int)live_ok, (int)refuse_ok, (int)corrupt_ok);
    }
    else
    {
        printf("wf_bench --self-test: --pair --both-orders 7/7 PASS (26/26 oracle rows for T & C within 5e-7, #7191 3-row table exact to 4 decimals, asymmetric-FR distinct 6-decimal centres printed without per-B-arm ratio, 8-set x 1024-round capacity without truncation, live 2x3 literal file-identity order + {out} new/existing + exact live-vs-readback summary equality, positive plain control + 31 pre-spawn CLI refusals exit 2 with exact diagnostics/zero spawns/zero copies and untouched output/raw, 35 corrupt/mismatched raw-file refusals exit 1)\n");
        result = 0;
    }
    return result;
}

#include "bench_corpora.c"
#include "bench_line.c"
#include "bench_sweep.c"
#include "bench_linker.c"
#include "bench_builds.c"
#include "bench_times.c"

int main(int argc, char** argv)
{
    int result;
    bool done = false;
    int cpu = 2;
    int reps = 11;
    bool reps_set = false;
    bool reps_ok = true;
    int perf_reps = 0;
    int repeat = BUSTER_WFB_DEFAULT_REPEAT;
    bool repeat_set = false;
    int copies = 0;
    bool copies_set = false;
    const char* copy_dir = NULL;
    uint64_t src_bytes = 0u;
    double sib_max = 2.0;
    bool pair = false;
    bool both_orders = false;
    WfbOutState out_state = WFB_OUT_NONE;
    bool core_cycles = false;
    bool equalize_stack = false;
    bool check_placements = false;
    int check_idx = -1;
    const WfbHotSet* check_set = NULL;
    uint32_t check_line_places = 0u;
    const char* label = "run";
    const char* cwd = NULL;
    const char* list_path = NULL;
    const char* run_list_once = NULL;
    const char* perf_raw_path = NULL;
    const char* raw_path = NULL;
    const char* read_raw_path = NULL;
    const char* sweep_receipt = NULL;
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
                result = wfb_self_test_pair_arms();
            }
            if (result == 0)
            {
                result = wfb_self_test_pair_env();
            }
            if (result == 0)
            {
                result = wfb_self_test_copies();
            }
            if (result == 0)
            {
                result = wfb_self_test_placements();
            }
            if (result == 0)
            {
                result = wfb_self_test_pair_m0();
            }
            if (result == 0)
            {
                result = wfb_self_test_both_orders();
            }
            if (result == 0)
            {
                result = wfb_self_test_sweep();
            }
            if (result == 0)
            {
                result = wfb_self_test_linker();
            }
            if (result == 0)
            {
                result = wfb_self_test_times();
            }
            done = true;
            break;
        }
        else if (strcmp(argv[i], "--line") == 0 && i == 1)
        {
            result = wfl_main(argc - 2, argv + 2);
            done = true;
            break;
        }
        else if (strcmp(argv[i], "--sweep") == 0 && i == 1)
        {
            result = wfs_main(argv[0], argc - 2, argv + 2);
            done = true;
            break;
        }
        else if (strcmp(argv[i], "--linker") == 0 && i == 1)
        {
            result = linker_main(argv[0], argc - 2, argv + 2);
            done = true;
            break;
        }
        else if (strcmp(argv[i], "--build-times") == 0 && i == 1)
        {
            result = times_main(argv[0], argc - 2, argv + 2);
            done = true;
            break;
        }
        else if (strcmp(argv[i], "--check-builds") == 0 && i == 1 && (argc == 3 || argc == 4))
        {
            result = builds_check(argv[2], argc == 4 ? argv[3] : "HEAD");
            done = true;
            break;
        }
        else if (strcmp(argv[i], "--corpora") == 0 && (argc == 2 || (argc == 3 && strcmp(argv[2], "check") == 0)))
        {
            result = wfb_corpora_main(argv[0], argc == 3, NULL);
            done = true;
            break;
        }
        else if (strcmp(argv[i], "--check-placements") == 0)
        {
            check_placements = true;
            check_idx = i + 1;
            if (check_idx < argc && strcmp(argv[check_idx], "--linker") == 0)
            {
                check_set = &wfb_hot_linker;
                check_idx += 1;
            }
            if (check_idx + 1 < argc && strcmp(argv[check_idx], "--line-places") == 0)
            {
                check_line_places = (uint32_t)strtoul(argv[check_idx + 1], NULL, 10);
                check_idx += 2;
            }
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
            const char* text = argv[++i];
            char* end = NULL;
            errno = 0;
            const long value = strtol(text, &end, 10);
            reps_set = true;
            reps_ok = errno == 0 && end != text && *end == '\0' && value >= 1L && value <= (long)BUSTER_WFB_MAX_REPS;
            if (errno == ERANGE)
            {
                reps = (value == LONG_MAX) ? BUSTER_WFB_MAX_REPS : 1;
            }
            else if (end == text || value < 1L)
            {
                reps = 1;
            }
            else if (value > (long)BUSTER_WFB_MAX_REPS)
            {
                reps = BUSTER_WFB_MAX_REPS;
            }
            else
            {
                reps = (int)value;
            }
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
            repeat_set = true;
        }
        else if (strcmp(argv[i], "--copies") == 0 && i + 1 < argc)
        {
            const char* text = argv[++i];
            char* end = NULL;
            const long value = strtol(text, &end, 10);
            if (end == text || *end != '\0' || value < 1 || value > BUSTER_WFB_MAX_COPIES)
            {
                fprintf(stderr, "wf_bench: --copies takes a count from 1 to %d, not '%s'\n", BUSTER_WFB_MAX_COPIES, text);
                result = 2;
                done = true;
                break;
            }
            copies = (int)value;
            copies_set = true;
        }
        else if (strcmp(argv[i], "--copy-dir") == 0 && i + 1 < argc)
        {
            copy_dir = argv[++i];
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
        else if (strcmp(argv[i], "--read-raw") == 0)
        {
            if (i + 1 >= argc)
            {
                fprintf(stderr, "wf_bench: --read-raw requires a file path\n");
                result = 2;
                done = true;
                break;
            }
            read_raw_path = argv[++i];
        }
        else if (strcmp(argv[i], "--sibling-max") == 0 && i + 1 < argc)
        {
            sib_max = atof(argv[++i]);
        }
        else if (strcmp(argv[i], "--sweep-receipt") == 0 && i + 1 < argc)
        {
            sweep_receipt = argv[++i];
        }
        else if (strcmp(argv[i], "--out-state") == 0 && i + 1 < argc)
        {
            const char* mode = argv[++i];
            if (strcmp(mode, "new") == 0)
            {
                out_state = WFB_OUT_NEW;
            }
            else if (strcmp(mode, "existing") == 0)
            {
                out_state = WFB_OUT_EXISTING;
            }
            else
            {
                fprintf(stderr, "wf_bench: --out-state takes 'new' or 'existing', not '%s'\n", mode);
                result = 2;
                done = true;
                break;
            }
        }
        else if (strcmp(argv[i], "--core-cycles") == 0)
        {
            core_cycles = true;
        }
        else if (strcmp(argv[i], "--equalize-stack") == 0)
        {
            equalize_stack = true;
        }
        else if (strcmp(argv[i], "--pair") == 0)
        {
            pair = true;
        }
        else if (strcmp(argv[i], "--both-orders") == 0)
        {
            both_orders = true;
        }
        else if (strcmp(argv[i], "--") == 0)
        {
            cmd_idx = i + 1;
            break;
        }
    }
    if (!done)
    {
        if (!both_orders)
        {
            if (reps < 1)
            {
                reps = 1;
            }
            if (reps > BUSTER_WFB_MAX_REPS)
            {
                reps = BUSTER_WFB_MAX_REPS;
            }
        }
        if (copy_dir == NULL)
        {
            const char* tmp = getenv("TMPDIR");
            copy_dir = (tmp != NULL && tmp[0] != '\0') ? tmp : "/tmp";
        }
        // A relative --copy-dir is read before -C changes the directory.
        char copy_dir_abs[4096];
        if (copy_dir[0] != '/' && realpath(copy_dir, copy_dir_abs) != NULL)
        {
            copy_dir = copy_dir_abs;
        }
        if ((copies > 0 || out_state != WFB_OUT_NONE || core_cycles) && !pair)
        {
            fprintf(stderr, "wf_bench: --copies, --out-state and --core-cycles need --pair\n");
            result = 2;
        }
        else if (equalize_stack && !pair)
        {
            fprintf(stderr, "wf_bench: --equalize-stack needs --pair\n");
            result = 2;
        }
        else if (both_orders && !pair)
        {
            fprintf(stderr, "wf_bench: --both-orders needs --pair\n");
            result = 2;
        }
        else if (read_raw_path != NULL && (!pair || !both_orders))
        {
            fprintf(stderr, "wf_bench: --read-raw needs --pair --both-orders\n");
            result = 2;
        }
        else if (both_orders && reps_set && (!reps_ok || reps < BUSTER_WFB_BOTH_MIN_ROUNDS || reps > BUSTER_WFB_MAX_REPS))
        {
            fprintf(stderr, "wf_bench: --both-orders requires --reps R from %d to %d\n", BUSTER_WFB_BOTH_MIN_ROUNDS, BUSTER_WFB_MAX_REPS);
            result = 2;
        }
        else if (read_raw_path != NULL && (raw_path != NULL || out_state != WFB_OUT_NONE || sweep_receipt != NULL || equalize_stack || cmd_idx >= 0))
        {
            fprintf(stderr, "wf_bench: --read-raw reads a saved raw file and cannot be combined with commands, --raw, --out-state, --equalize-stack or --sweep-receipt\n");
            result = 2;
        }
        else if (read_raw_path != NULL && ((copies_set && (copies < BUSTER_WFB_BOTH_MIN_SETS || copies > BUSTER_WFB_MAX_COPIES)) || (repeat_set && repeat != 2)))
        {
            fprintf(stderr, "wf_bench: --both-orders --read-raw requires --copies in %d..%d and --repeat 2 when specified\n",
                    BUSTER_WFB_BOTH_MIN_SETS, BUSTER_WFB_MAX_COPIES);
            result = 2;
        }
        else if (both_orders && read_raw_path == NULL &&
                 (sweep_receipt != NULL || repeat != 2 || copies < BUSTER_WFB_BOTH_MIN_SETS || copies > BUSTER_WFB_MAX_COPIES ||
                  reps < BUSTER_WFB_BOTH_MIN_ROUNDS || reps > BUSTER_WFB_MAX_REPS || cmd_idx < 0 || cmd_idx >= argc))
        {
            fprintf(stderr, "wf_bench: --pair --both-orders requires --repeat 2, --copies %d..%d, --reps %d..%d, no --sweep-receipt, and -- A1 cmd... ::: B1 cmd... ::: B2 cmd... ::: A2 cmd...\n",
                    BUSTER_WFB_BOTH_MIN_SETS, BUSTER_WFB_MAX_COPIES, BUSTER_WFB_BOTH_MIN_ROUNDS, BUSTER_WFB_MAX_REPS);
            result = 2;
        }
        else if (cwd != NULL && chdir(cwd) != 0)
        {
            perror("chdir");
            result = 1;
        }
        else
        {
            // Internal: run a command list once, unpinned and untimed (the child of list mode's perf stat).
            if (read_raw_path != NULL)
            {
                result = wfb_both_orders_read_cmd(read_raw_path, copies_set ? (uint32_t)copies : 0u, reps_set ? (uint32_t)reps : 0u, core_cycles, src_bytes);
            }
            else if (check_placements)
            {
                result = wfb_check_placements_cmd((const char* const*)(argv + check_idx), (uint32_t)(argc - check_idx), check_set != NULL ? check_set : wfb_hot_set_of((const char* const*)(argv + check_idx), (uint32_t)(argc - check_idx)), check_line_places);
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
                    if (!pair && raw_path != NULL)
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
                                const WfbPairConfig config = {
                                    .cpu = cpu,
                                    .reps = reps,
                                    .repeat = repeat,
                                    .copies = copies,
                                    .copy_dir = copy_dir,
                                    .src_bytes = src_bytes,
                                    .raw = raw_path != NULL ? NULL : stdout,
                                    .raw_path = raw_path,
                                    .sweep_receipt = sweep_receipt,
                                    .sibling = sibling,
                                    .sib_max = sib_max,
                                    .out_state = out_state,
                                    .core_cycles = core_cycles,
                                    .equalize_stack = equalize_stack,
                                    .both_orders = both_orders,
                                };
                                result = wfb_pair_main(argv + cmd_idx, argc - cmd_idx, &config);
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
                                    fprintf(stderr, "usage: wf_bench [--self-test] [--corpora [check]] [--sweep build DIR INPUTS [REV] | send DIR OWNER TITLE LINK | report DIR] [--linker, with the same steps] [--build-times, with them too but without INPUTS] [--check-builds DIR [REV]] [--check-placements [--linker] [--line-places N] BIN1 BIN2... [::: HEAD1 HEAD2...]] [--cpu N] [--reps N] [--perf-reps K] [--bytes B] [--label S] [-C dir] [--raw FILE] [--sibling-max PCT] [--perproc-list file | -- cmd... | --pair [--both-orders [--read-raw FILE]] [--repeat N] [--copies N] [--copy-dir DIR] [--out-state new|existing] [--core-cycles] -- LABEL cmd... ::: LABEL cmd...]\n");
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
