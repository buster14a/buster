// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Wavefront optimizing-path M0 benchmark, verification, and non-parametric statistics tool (#5521, #5520):
//   - --self-test: unit-tests --check-m0's options, Wilcoxon signed-rank exact/asymptotic p-values, deterministic bootstrap 95% CI,
//     geometric mean, and wf_bench --pair --raw parser.
//   - --pair-run: CPU-pinned (default CPU 2) SMT-sibling-checked interleaved paired runner with round-by-round
//     turn-order rotation (A,B then B,A), optional pre-run reset command (e.g. speedtest1 DB cleanup outside the
//     timer), strict exit-status checking, raw TSV logging, Wilcoxon signed-rank p-value, and 10,000-resample
//     bootstrap 95% CI of paired B/A median ratio.
//   - --wf-bench-aa FILE: parses wf_bench --pair --raw (state=self) output for same-binary compile-time A/A
//     noise analysis (median ratio, Wilcoxon p, bootstrap 95% CI, max drift).
//   - --check-m0: builds and checksum-verifies all M0.1 suites (array_loops, track2 + guard-page probes,
//     optional Lua 5.4.8 33u x 3 link orders x 5 scripts, optional SQLite speedtest1 --verify) under CI clang
//     (-O0/-O2/-O3 x86-64 & znver5) and Wavefront -O0 (buster-cc). Its last line names the suites that passed, failed
//     and didn't run, and --profile full fails unless all four passed (#5633).
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <math.h>
#include <sched.h>
#include <spawn.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

extern char** environ;

#define BUSTER_WOB_MAX_SAMPLES 4096u
#define BUSTER_WOB_MAX_ARGS 256u
#define BUSTER_WOB_BOOT_RESAMPLES 10000u

typedef struct WobStats WobStats;
struct WobStats
{
    uint32_t n;
    double med_a;
    double med_b;
    double iqr_a;
    double iqr_b;
    double ratio_med;
    double ci_lo;
    double ci_hi;
    double wilcoxon_p;
    double max_abs_pct;
};

static uint64_t wob_now_ns(void)
{
    struct timespec ts;
    (void)clock_gettime(CLOCK_MONOTONIC_RAW, &ts);
    return (uint64_t)ts.tv_sec * UINT64_C(1000000000) + (uint64_t)ts.tv_nsec;
}

static int wob_cmp_double(const void* a, const void* b)
{
    const double va = *(const double*)a;
    const double vb = *(const double*)b;
    return (va < vb) ? -1 : (va > vb ? 1 : 0);
}

static double wob_quantile_sorted(const double* s, uint32_t n, double q)
{
    double result = 0.0;
    if (n > 0u)
    {
        const double pos = q * (double)(n - 1u);
        const uint32_t lo = (uint32_t)pos;
        const uint32_t hi = (lo + 1u < n) ? (lo + 1u) : lo;
        const double frac = pos - (double)lo;
        result = s[lo] * (1.0 - frac) + s[hi] * frac;
    }
    return result;
}

static double wob_median(const double* v, uint32_t n)
{
    double result = 0.0;
    if (n > 0u && n <= BUSTER_WOB_MAX_SAMPLES)
    {
        double tmp[BUSTER_WOB_MAX_SAMPLES];
        memcpy(tmp, v, (size_t)n * sizeof(double));
        qsort(tmp, n, sizeof(double), wob_cmp_double);
        result = wob_quantile_sorted(tmp, n, 0.5);
    }
    return result;
}

static uint64_t wob_splitmix64(uint64_t* state)
{
    uint64_t z = (*state += UINT64_C(0x9E3779B97F4A7C15));
    z = (z ^ (z >> 30)) * UINT64_C(0xBF58476D1CE4E5B9);
    z = (z ^ (z >> 27)) * UINT64_C(0x94D049BB133111EB);
    return z ^ (z >> 31);
}

typedef struct WobDiffEntry WobDiffEntry;
struct WobDiffEntry
{
    double abs_d;
    int sign;
};

static int wob_cmp_diff(const void* a, const void* b)
{
    const double va = ((const WobDiffEntry*)a)->abs_d;
    const double vb = ((const WobDiffEntry*)b)->abs_d;
    return (va < vb) ? -1 : (va > vb ? 1 : 0);
}

// Two-sided Wilcoxon signed-rank p-value over paired differences d_i = b_i - a_i.
// Uses exact dynamic-programming distribution for zero-tie n <= 25, and tie-adjusted continuity-corrected
// normal approximation otherwise.
static double wob_wilcoxon_p(const double* a, const double* b, uint32_t n)
{
    double pval = 1.0;
    WobDiffEntry diffs[BUSTER_WOB_MAX_SAMPLES];
    uint32_t m = 0u;
    for (uint32_t i = 0u; i < n && i < BUSTER_WOB_MAX_SAMPLES; i += 1u)
    {
        const double d = b[i] - a[i];
        if (d != 0.0)
        {
            diffs[m].abs_d = fabs(d);
            diffs[m].sign = d > 0.0 ? 1 : -1;
            m += 1u;
        }
    }
    if (m > 0u)
    {
        qsort(diffs, m, sizeof(WobDiffEntry), wob_cmp_diff);
        double w_pos = 0.0;
        double w_neg = 0.0;
        double tie_corr = 0.0;
        bool has_ties = false;
        uint32_t i = 0u;
        while (i < m)
        {
            uint32_t j = i + 1u;
            while (j < m && diffs[j].abs_d == diffs[i].abs_d)
            {
                j += 1u;
            }
            const uint32_t t = j - i;
            if (t > 1u)
            {
                has_ties = true;
                tie_corr += (double)t * ((double)t * (double)t - 1.0);
            }
            const double avg_rank = 0.5 * ((double)(i + 1u) + (double)j);
            for (uint32_t k = i; k < j; k += 1u)
            {
                if (diffs[k].sign > 0)
                {
                    w_pos += avg_rank;
                }
                else
                {
                    w_neg += avg_rank;
                }
            }
            i = j;
        }
        const double w_min = w_pos < w_neg ? w_pos : w_neg;
        if (!has_ties && m <= 25u)
        {
            const uint32_t max_sum = (m * (m + 1u)) / 2u;
            const uint32_t w_int = (uint32_t)llround(w_min);
            double dp[352];
            memset(dp, 0, sizeof(dp));
            dp[0] = 1.0;
            for (uint32_t r = 1u; r <= m; r += 1u)
            {
                const uint32_t lim = (r * (r + 1u)) / 2u;
                for (uint32_t s = lim; s >= r; s -= 1u)
                {
                    dp[s] += dp[s - r];
                }
            }
            double tail = 0.0;
            for (uint32_t s = 0u; s <= w_int && s <= max_sum; s += 1u)
            {
                tail += dp[s];
            }
            const double two_sided = 2.0 * tail / ldexp(1.0, (int)m);
            pval = two_sided > 1.0 ? 1.0 : two_sided;
        }
        else
        {
            const double mean = 0.25 * (double)m * (double)(m + 1u);
            const double var = ((double)m * (double)(m + 1u) * (double)(2u * m + 1u) - 0.5 * tie_corr) / 24.0;
            if (var > 0.0)
            {
                const double diff = fabs(w_min - mean);
                const double z = (diff > 0.5 ? (diff - 0.5) : 0.0) / sqrt(var);
                pval = erfc(z / sqrt(2.0));
                if (pval > 1.0)
                {
                    pval = 1.0;
                }
            }
        }
    }
    return pval;
}

static bool wob_compute_stats(const double* a, const double* b, uint32_t n, WobStats* out)
{
    bool ok = false;
    memset(out, 0, sizeof(*out));
    if (n > 0u && n <= BUSTER_WOB_MAX_SAMPLES)
    {
        double sa[BUSTER_WOB_MAX_SAMPLES];
        double sb[BUSTER_WOB_MAX_SAMPLES];
        double ratios[BUSTER_WOB_MAX_SAMPLES];
        memcpy(sa, a, (size_t)n * sizeof(double));
        memcpy(sb, b, (size_t)n * sizeof(double));
        qsort(sa, n, sizeof(double), wob_cmp_double);
        qsort(sb, n, sizeof(double), wob_cmp_double);
        out->n = n;
        out->med_a = wob_quantile_sorted(sa, n, 0.5);
        out->med_b = wob_quantile_sorted(sb, n, 0.5);
        out->iqr_a = wob_quantile_sorted(sa, n, 0.75) - wob_quantile_sorted(sa, n, 0.25);
        out->iqr_b = wob_quantile_sorted(sb, n, 0.75) - wob_quantile_sorted(sb, n, 0.25);
        double max_pct = 0.0;
        for (uint32_t i = 0u; i < n; i += 1u)
        {
            ratios[i] = a[i] > 0.0 ? (b[i] / a[i]) : 0.0;
            const double pct = fabs(ratios[i] - 1.0) * 100.0;
            if (pct > max_pct)
            {
                max_pct = pct;
            }
        }
        out->ratio_med = out->med_a > 0.0 ? (out->med_b / out->med_a) : 0.0;
        out->max_abs_pct = max_pct;
        out->wilcoxon_p = wob_wilcoxon_p(a, b, n);

        // Deterministic percentile bootstrap 95% CI of ratio of medians (med(B*) / med(A*)) on paired indices.
        double* const boot = (double*)malloc(BUSTER_WOB_BOOT_RESAMPLES * sizeof(double));
        if (boot != NULL)
        {
            uint64_t rng = UINT64_C(0x2026121955210001);
            double ba[BUSTER_WOB_MAX_SAMPLES];
            double bb[BUSTER_WOB_MAX_SAMPLES];
            for (uint32_t r = 0u; r < BUSTER_WOB_BOOT_RESAMPLES; r += 1u)
            {
                for (uint32_t i = 0u; i < n; i += 1u)
                {
                    const uint32_t idx = (uint32_t)(wob_splitmix64(&rng) % n);
                    ba[i] = a[idx];
                    bb[i] = b[idx];
                }
                const double ma = wob_median(ba, n);
                const double mb = wob_median(bb, n);
                boot[r] = ma > 0.0 ? (mb / ma) : 0.0;
            }
            qsort(boot, BUSTER_WOB_BOOT_RESAMPLES, sizeof(double), wob_cmp_double);
            out->ci_lo = wob_quantile_sorted(boot, BUSTER_WOB_BOOT_RESAMPLES, 0.025);
            out->ci_hi = wob_quantile_sorted(boot, BUSTER_WOB_BOOT_RESAMPLES, 0.975);
            free(boot);
            ok = true;
        }
    }
    return ok;
}

static double wob_geomean(const double* v, uint32_t n)
{
    double result = 0.0;
    if (n > 0u)
    {
        double sum_log = 0.0;
        bool valid = true;
        for (uint32_t i = 0u; i < n; i += 1u)
        {
            if (v[i] <= 0.0)
            {
                valid = false;
                break;
            }
            sum_log += log(v[i]);
        }
        if (valid)
        {
            result = exp(sum_log / (double)n);
        }
    }
    return result;
}

static bool wob_pin_cpu(int cpu, int* sibling_out)
{
    bool ok = false;
    *sibling_out = -1;
    cpu_set_t set;
    CPU_ZERO(&set);
    CPU_SET(cpu, &set);
    if (sched_setaffinity(0, sizeof(set), &set) == 0)
    {
        char path[128];
        snprintf(path, sizeof(path), "/sys/devices/system/cpu/cpu%d/topology/thread_siblings_list", cpu);
        FILE* const f = fopen(path, "r");
        if (f != NULL)
        {
            char buf[64];
            if (fgets(buf, sizeof(buf), f) != NULL)
            {
                const char* p = buf;
                while (*p != '\0')
                {
                    char* end = NULL;
                    const long v = strtol(p, &end, 10);
                    if (end == p)
                    {
                        break;
                    }
                    if (v != cpu)
                    {
                        *sibling_out = (int)v;
                    }
                    p = (*end == ',' || *end == '-') ? end + 1 : end;
                }
            }
            fclose(f);
        }
        ok = true;
    }
    else
    {
        perror("sched_setaffinity");
    }
    return ok;
}

static bool wob_cpu_jiffies(int cpu, uint64_t* busy, uint64_t* total)
{
    bool found = false;
    *busy = 0u;
    *total = 0u;
    FILE* const f = fopen("/proc/stat", "r");
    if (f != NULL)
    {
        char line[512];
        char want[32];
        snprintf(want, sizeof(want), "cpu%d ", cpu);
        const size_t wlen = strlen(want);
        while (!found && fgets(line, sizeof(line), f) != NULL)
        {
            if (strncmp(line, want, wlen) == 0)
            {
                unsigned long long v[8] = { 0 };
                const int n = sscanf(line + wlen, "%llu %llu %llu %llu %llu %llu %llu %llu",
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

static int wob_run_argv(char* const* argv, const char* cwd, const char* stdout_path, const char* stderr_path, uint64_t* wall_ns_out)
{
    int exit_code = -1;
    const uint64_t t0 = wob_now_ns();
    const pid_t pid = fork();
    if (pid == 0)
    {
        if (cwd != NULL && cwd[0] != '\0' && chdir(cwd) != 0)
        {
            _exit(126);
        }
        const int fd_in = open("/dev/null", O_RDONLY);
        const int fd_out = open(stdout_path != NULL ? stdout_path : "/dev/null", O_WRONLY | O_CREAT | O_TRUNC, 0644);
        int fd_err = STDERR_FILENO;
        if (stderr_path != NULL)
        {
            fd_err = open(stderr_path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        }
        if (fd_in >= 0 && fd_out >= 0 && fd_err >= 0 &&
            dup2(fd_in, STDIN_FILENO) >= 0 && dup2(fd_out, STDOUT_FILENO) >= 0 &&
            (fd_err == STDERR_FILENO || dup2(fd_err, STDERR_FILENO) >= 0))
        {
            execvp(argv[0], argv);
        }
        _exit(127);
    }
    if (pid > 0)
    {
        int status = 0;
        if (waitpid(pid, &status, 0) == pid && WIFEXITED(status))
        {
            exit_code = WEXITSTATUS(status);
        }
    }
    const uint64_t t1 = wob_now_ns();
    if (wall_ns_out != NULL)
    {
        *wall_ns_out = t1 - t0;
    }
    return exit_code;
}

static bool wob_run_shell(const char* cmd, uint64_t* wall_ns_out)
{
    char* av[] = { "bash", "-c", (char*)cmd, NULL };
    return wob_run_argv(av, NULL, "/dev/null", "/dev/null", wall_ns_out) == 0;
}

typedef struct WobRoundPair WobRoundPair;
struct WobRoundPair
{
    uint32_t round;
    double ms_a;
    double ms_b;
    bool has_a;
    bool has_b;
};

static int wob_cmp_round_pair(const void* a, const void* b)
{
    const uint32_t ra = ((const WobRoundPair*)a)->round;
    const uint32_t rb = ((const WobRoundPair*)b)->round;
    return (ra < rb) ? -1 : (ra > rb ? 1 : 0);
}

static bool wob_parse_u32_field(const char* line, const char* key, uint32_t* val_out)
{
    bool ok = false;
    const size_t klen = strlen(key);
    const char* p = line;
    while (p != NULL && *p != '\0')
    {
        const char* const hit = strstr(p, key);
        if (hit == NULL)
        {
            break;
        }
        if (hit == line || hit[-1] == ' ' || hit[-1] == '\t')
        {
            const char* const num = hit + klen;
            if (num[0] >= '0' && num[0] <= '9')
            {
                char* end = NULL;
                const unsigned long v = strtoul(num, &end, 10);
                if (end != num && (*end == ' ' || *end == '\t' || *end == '\n' || *end == '\r' || *end == '\0') && v <= UINT32_MAX)
                {
                    *val_out = (uint32_t)v;
                    ok = true;
                }
            }
            break;
        }
        p = hit + 1;
    }
    return ok;
}

static bool wob_parse_wf_bench_raw(const char* path, WobStats* stats_out, char* arm0_out, size_t arm0_cap, char* arm1_out, size_t arm1_cap)
{
    bool ok = false;
    FILE* const f = fopen(path, "r");
    if (f != NULL)
    {
        WobRoundPair pairs[BUSTER_WOB_MAX_SAMPLES];
        uint32_t npairs = 0u;
        bool valid = true;
        arm0_out[0] = '\0';
        arm1_out[0] = '\0';
        char line[1024];
        while (valid && fgets(line, sizeof(line), f) != NULL)
        {
            // Exact wf_bench --pair --raw line format (src/buster/tools/dev/bench.c):
            //   sample round=N slot=S label=LABEL prev=PREV state=self wall_ns=NS faults=F rss_kb=R
            // Skip "first ...", "warmup ...", and "state=other".
            if (strncmp(line, "sample ", 7u) != 0 || strstr(line, " state=self") == NULL)
            {
                continue;
            }
            uint32_t round = 0u;
            const char* const lbl_p = strstr(line, " label=");
            const char* const ns_p = strstr(line, " wall_ns=");
            if (!wob_parse_u32_field(line, "round=", &round) || round == 0u || lbl_p == NULL || ns_p == NULL)
            {
                valid = false;
                break;
            }
            char arm[128];
            const char* const q = lbl_p + 7;
            size_t len = 0u;
            while (q[len] != '\0' && q[len] != ' ' && q[len] != '\t' && q[len] != '\n' && q[len] != '\r' && len + 1u < sizeof(arm))
            {
                arm[len] = q[len];
                len += 1u;
            }
            arm[len] = '\0';
            char* ns_end = NULL;
            const double wall_ns = strtod(ns_p + 9, &ns_end);
            const double ms = wall_ns * 1e-6;
            if (len == 0u || ns_end == ns_p + 9 || !isfinite(ms) || ms <= 0.0)
            {
                valid = false;
                break;
            }
            int arm_idx = -1;
            if (arm0_out[0] == '\0' || strcmp(arm, arm0_out) == 0)
            {
                if (arm0_out[0] == '\0')
                {
                    snprintf(arm0_out, arm0_cap, "%s", arm);
                }
                arm_idx = 0;
            }
            else if (arm1_out[0] == '\0' || strcmp(arm, arm1_out) == 0)
            {
                if (arm1_out[0] == '\0')
                {
                    snprintf(arm1_out, arm1_cap, "%s", arm);
                }
                arm_idx = 1;
            }
            else
            {
                // More than two distinct arm labels in a paired A/A raw file.
                valid = false;
                break;
            }

            uint32_t slot = npairs;
            for (uint32_t i = 0u; i < npairs; i += 1u)
            {
                if (pairs[i].round == round)
                {
                    slot = i;
                    break;
                }
            }
            if (slot == npairs)
            {
                if (npairs >= BUSTER_WOB_MAX_SAMPLES)
                {
                    valid = false;
                    break;
                }
                pairs[npairs++] = (WobRoundPair){
                    .round = round,
                    .ms_a = 0.0,
                    .ms_b = 0.0,
                    .has_a = false,
                    .has_b = false,
                };
            }
            if (arm_idx == 0)
            {
                if (pairs[slot].has_a)
                {
                    // Duplicate (round, arm0) entry.
                    valid = false;
                    break;
                }
                pairs[slot].has_a = true;
                pairs[slot].ms_a = ms;
            }
            else
            {
                if (pairs[slot].has_b)
                {
                    // Duplicate (round, arm1) entry.
                    valid = false;
                    break;
                }
                pairs[slot].has_b = true;
                pairs[slot].ms_b = ms;
            }
        }
        fclose(f);
        if (valid && npairs > 0u)
        {
            qsort(pairs, npairs, sizeof(WobRoundPair), wob_cmp_round_pair);
            double a_vals[BUSTER_WOB_MAX_SAMPLES];
            double b_vals[BUSTER_WOB_MAX_SAMPLES];
            for (uint32_t i = 0u; i < npairs; i += 1u)
            {
                if (!pairs[i].has_a || !pairs[i].has_b)
                {
                    // Incomplete round: never shift later pairs to fill a missing sample.
                    valid = false;
                    break;
                }
                a_vals[i] = pairs[i].ms_a;
                b_vals[i] = pairs[i].ms_b;
            }
            if (valid)
            {
                ok = wob_compute_stats(a_vals, b_vals, npairs, stats_out);
            }
        }
    }
    return ok;
}

static bool wob_write_temp_raw(const char* content, char* path_out, size_t cap)
{
    bool ok = false;
    char tmpl[] = "/tmp/wob_selftest_XXXXXX";
    const int fd = mkstemp(tmpl);
    if (fd >= 0)
    {
        FILE* const fp = fdopen(fd, "w");
        if (fp != NULL)
        {
            fputs(content, fp);
            fclose(fp);
            snprintf(path_out, cap, "%s", tmpl);
            ok = true;
        }
        else
        {
            close(fd);
            unlink(tmpl);
        }
    }
    return ok;
}

static bool wob_files_equal(const char* p1, const char* p2)
{
    bool eq = false;
    FILE* const f1 = fopen(p1, "rb");
    FILE* const f2 = fopen(p2, "rb");
    if (f1 != NULL && f2 != NULL)
    {
        uint8_t b1[4096];
        uint8_t b2[4096];
        eq = true;
        for (;;)
        {
            const size_t n1 = fread(b1, 1, sizeof(b1), f1);
            const size_t n2 = fread(b2, 1, sizeof(b2), f2);
            if (n1 != n2 || (n1 > 0u && memcmp(b1, b2, n1) != 0))
            {
                eq = false;
                break;
            }
            if (n1 == 0u)
            {
                break;
            }
        }
    }
    if (f1 != NULL)
    {
        fclose(f1);
    }
    if (f2 != NULL)
    {
        fclose(f2);
    }
    return eq;
}

static bool wob_self_test(void)
{
    bool ok = true;
    // 1. Exact Wilcoxon test: 10 strictly positive pairs -> 2 / 2^10 = 0.001953125
    const double a1[10] = { 10, 10, 10, 10, 10, 10, 10, 10, 10, 10 };
    const double b1[10] = { 11, 12, 13, 14, 15, 16, 17, 18, 19, 20 };
    const double p1 = wob_wilcoxon_p(a1, b1, 10u);
    if (fabs(p1 - (2.0 / 1024.0)) > 1e-12)
    {
        fprintf(stderr, "self-test FAIL: exact wilcoxon p1=%.12f expected %.12f\n", p1, 2.0 / 1024.0);
        ok = false;
    }
    // 2. Symmetric null pairs: p == 1.0
    const double a2[8] = { 10, 10, 10, 10, 10, 10, 10, 10 };
    const double b2[8] = { 11, 9, 12, 8, 13, 7, 14, 6 };
    const double p2 = wob_wilcoxon_p(a2, b2, 8u);
    if (fabs(p2 - 1.0) > 1e-12)
    {
        fprintf(stderr, "self-test FAIL: symmetric wilcoxon p2=%.12f expected 1.0\n", p2);
        ok = false;
    }
    // 3. 25 strictly separated pairs -> exact p = 2 / 2^25 < 1e-7, CI > 1.04
    double a3[25];
    double b3[25];
    for (uint32_t i = 0u; i < 25u; i += 1u)
    {
        a3[i] = 100.0 + (double)(i % 3u) * 0.1;
        b3[i] = 105.0 + (double)(i % 3u) * 0.1 + (double)i * 0.001;
    }
    WobStats st;
    if (!wob_compute_stats(a3, b3, 25u, &st) || st.wilcoxon_p > 1e-6 || st.ci_lo <= 1.04 || st.ci_hi >= 1.06)
    {
        fprintf(stderr, "self-test FAIL: stats25 p=%.9f ci=[%.4f,%.4f]\n", st.wilcoxon_p, st.ci_lo, st.ci_hi);
        ok = false;
    }
    // 4. Geomean check: geomean(1, 4, 16) = 4.0
    const double gvals[3] = { 1.0, 4.0, 16.0 };
    if (fabs(wob_geomean(gvals, 3u) - 4.0) > 1e-12)
    {
        fprintf(stderr, "self-test FAIL: geomean\n");
        ok = false;
    }
    // 5. wf_bench --raw parser test: out-of-order rounds still pair strictly by round=.
    char tmp_raw[128];
    char arm0[64];
    char arm1[64];
    WobStats raw_st;
    if (!wob_write_temp_raw(
            "first label=a0 wall_ns=9999000 faults=100\n"
            "first label=a1 wall_ns=9998000 faults=100\n"
            "warmup round=0 slot=0 label=a0 prev=a1 state=other wall_ns=8900000 faults=100 rss_kb=1000\n"
            "warmup round=0 slot=1 label=a0 prev=a0 state=self wall_ns=8800000 faults=100 rss_kb=1000\n"
            "sample round=2 slot=1 label=a0 prev=a0 state=self wall_ns=9000000 faults=100 rss_kb=1000\n"
            "sample round=1 slot=1 label=a0 prev=a0 state=self wall_ns=8000000 faults=100 rss_kb=1000\n"
            "sample round=1 slot=3 label=a1 prev=a1 state=self wall_ns=8000000 faults=100 rss_kb=1000\n"
            "sample round=2 slot=3 label=a1 prev=a1 state=self wall_ns=9000000 faults=100 rss_kb=1000\n",
            tmp_raw, sizeof(tmp_raw)))
    {
        ok = false;
    }
    else
    {
        // Paired by round: (8.0, 8.0) and (9.0, 9.0) -> identical pairs, max_abs_pct == 0.0, p == 1.0!
        if (!wob_parse_wf_bench_raw(tmp_raw, &raw_st, arm0, sizeof(arm0), arm1, sizeof(arm1)) ||
            raw_st.n != 2u || strcmp(arm0, "a0") != 0 || strcmp(arm1, "a1") != 0 ||
            fabs(raw_st.med_a - 8.5) > 1e-9 || fabs(raw_st.med_b - 8.5) > 1e-9 ||
            raw_st.max_abs_pct > 1e-9 || fabs(raw_st.wilcoxon_p - 1.0) > 1e-9)
        {
            fprintf(stderr, "self-test FAIL: wf_bench round-matched raw parser n=%u med_a=%.4f med_b=%.4f max_pct=%.4f p=%.4f\n",
                    raw_st.n, raw_st.med_a, raw_st.med_b, raw_st.max_abs_pct, raw_st.wilcoxon_p);
            ok = false;
        }
        unlink(tmp_raw);
    }
    // 6. Missing row on one arm must be rejected (cannot silently shift round 2 onto round 1).
    if (!wob_write_temp_raw(
            "sample round=1 slot=1 label=a0 prev=a0 state=self wall_ns=8000000 faults=100 rss_kb=1000\n"
            "sample round=2 slot=1 label=a0 prev=a0 state=self wall_ns=9000000 faults=100 rss_kb=1000\n"
            "sample round=2 slot=3 label=a1 prev=a1 state=self wall_ns=9000000 faults=100 rss_kb=1000\n"
            "sample round=3 slot=1 label=a0 prev=a0 state=self wall_ns=8500000 faults=100 rss_kb=1000\n"
            "sample round=3 slot=3 label=a1 prev=a1 state=self wall_ns=8500000 faults=100 rss_kb=1000\n",
            tmp_raw, sizeof(tmp_raw)))
    {
        ok = false;
    }
    else
    {
        if (wob_parse_wf_bench_raw(tmp_raw, &raw_st, arm0, sizeof(arm0), arm1, sizeof(arm1)))
        {
            fprintf(stderr, "self-test FAIL: missing arm row in round 1 was not rejected\n");
            ok = false;
        }
        unlink(tmp_raw);
    }
    // 7. Duplicate (round, label) row must be rejected.
    if (!wob_write_temp_raw(
            "sample round=1 slot=1 label=a0 prev=a0 state=self wall_ns=8000000 faults=100 rss_kb=1000\n"
            "sample round=1 slot=2 label=a0 prev=a0 state=self wall_ns=8100000 faults=100 rss_kb=1000\n"
            "sample round=1 slot=3 label=a1 prev=a1 state=self wall_ns=8000000 faults=100 rss_kb=1000\n",
            tmp_raw, sizeof(tmp_raw)))
    {
        ok = false;
    }
    else
    {
        if (wob_parse_wf_bench_raw(tmp_raw, &raw_st, arm0, sizeof(arm0), arm1, sizeof(arm1)))
        {
            fprintf(stderr, "self-test FAIL: duplicate (round, label) row was not rejected\n");
            ok = false;
        }
        unlink(tmp_raw);
    }
    // 8. >2 distinct arm labels must be rejected.
    if (!wob_write_temp_raw(
            "sample round=1 slot=1 label=a0 prev=a0 state=self wall_ns=8000000 faults=100 rss_kb=1000\n"
            "sample round=1 slot=2 label=a1 prev=a1 state=self wall_ns=8000000 faults=100 rss_kb=1000\n"
            "sample round=1 slot=3 label=a2 prev=a2 state=self wall_ns=8000000 faults=100 rss_kb=1000\n",
            tmp_raw, sizeof(tmp_raw)))
    {
        ok = false;
    }
    else
    {
        if (wob_parse_wf_bench_raw(tmp_raw, &raw_st, arm0, sizeof(arm0), arm1, sizeof(arm1)))
        {
            fprintf(stderr, "self-test FAIL: third distinct arm label was not rejected\n");
            ok = false;
        }
        unlink(tmp_raw);
    }
    if (ok)
    {
        printf("wf_opt_bench --self-test: PASS (8/8)\n");
    }
    return ok;
}

static int wob_cmd_pair_run(int argc, char** argv)
{
    int rc = 2;
    int cpu = 2;
    uint32_t reps = 25u;
    double sibling_max = 2.0;
    const char* raw_path = NULL;
    const char* pre_cmd = NULL;
    const char* label_a = "A";
    const char* label_b = "B";
    char* cmd_a[BUSTER_WOB_MAX_ARGS];
    char* cmd_b[BUSTER_WOB_MAX_ARGS];
    uint32_t na = 0u;
    uint32_t nb = 0u;
    int split = -1;

    for (int i = 2; i < argc; i += 1)
    {
        if (strcmp(argv[i], "--") == 0)
        {
            split = i + 1;
            break;
        }
        else if (strcmp(argv[i], "--cpu") == 0 && i + 1 < argc)
        {
            cpu = atoi(argv[++i]);
        }
        else if (strcmp(argv[i], "--reps") == 0 && i + 1 < argc)
        {
            reps = (uint32_t)strtoul(argv[++i], NULL, 10);
        }
        else if (strcmp(argv[i], "--sibling-max") == 0 && i + 1 < argc)
        {
            sibling_max = strtod(argv[++i], NULL);
        }
        else if (strcmp(argv[i], "--raw") == 0 && i + 1 < argc)
        {
            raw_path = argv[++i];
        }
        else if (strcmp(argv[i], "--pre-cmd") == 0 && i + 1 < argc)
        {
            pre_cmd = argv[++i];
        }
        else if (strcmp(argv[i], "--label-a") == 0 && i + 1 < argc)
        {
            label_a = argv[++i];
        }
        else if (strcmp(argv[i], "--label-b") == 0 && i + 1 < argc)
        {
            label_b = argv[++i];
        }
    }
    if (split > 0 && reps > 0u && reps <= BUSTER_WOB_MAX_SAMPLES)
    {
        bool in_b = false;
        for (int i = split; i < argc; i += 1)
        {
            if (strcmp(argv[i], ":::") == 0)
            {
                in_b = true;
            }
            else if (!in_b && na + 1u < BUSTER_WOB_MAX_ARGS)
            {
                cmd_a[na++] = argv[i];
            }
            else if (in_b && nb + 1u < BUSTER_WOB_MAX_ARGS)
            {
                cmd_b[nb++] = argv[i];
            }
        }
        cmd_a[na] = NULL;
        cmd_b[nb] = NULL;
    }
    if (na == 0u || nb == 0u || reps == 0u || reps > BUSTER_WOB_MAX_SAMPLES)
    {
        fprintf(stderr, "usage: wf_opt_bench --pair-run [--cpu N] [--reps N] [--pre-cmd CMD] [--raw FILE] [--label-a L] [--label-b L] -- cmdA... ::: cmdB...\n");
    }
    else
    {
        int sibling = -1;
        if (wob_pin_cpu(cpu, &sibling))
        {
            uint64_t sib_b0 = 0u;
            uint64_t sib_t0 = 0u;
            const bool have_sib = sibling >= 0 && wob_cpu_jiffies(sibling, &sib_b0, &sib_t0);
            bool ok = true;

            // Untimed warmup round (both arms once).
            if (pre_cmd != NULL && !wob_run_shell(pre_cmd, NULL))
            {
                fprintf(stderr, "fatal: pre-cmd failed during warmup A\n");
                ok = false;
            }
            if (ok && wob_run_argv(cmd_a, NULL, "/dev/null", "/dev/null", NULL) != 0)
            {
                fprintf(stderr, "fatal: arm A failed during warmup\n");
                ok = false;
            }
            if (ok && pre_cmd != NULL && !wob_run_shell(pre_cmd, NULL))
            {
                fprintf(stderr, "fatal: pre-cmd failed during warmup B\n");
                ok = false;
            }
            if (ok && wob_run_argv(cmd_b, NULL, "/dev/null", "/dev/null", NULL) != 0)
            {
                fprintf(stderr, "fatal: arm B failed during warmup\n");
                ok = false;
            }

            double a_ms[BUSTER_WOB_MAX_SAMPLES];
            double b_ms[BUSTER_WOB_MAX_SAMPLES];
            FILE* raw_fp = NULL;
            if (ok && raw_path != NULL)
            {
                raw_fp = fopen(raw_path, "w");
                if (raw_fp != NULL)
                {
                    fprintf(raw_fp, "round\torder\t%s_ms\t%s_ms\tratio\n", label_a, label_b);
                }
            }
            for (uint32_t r = 0u; r < reps && ok; r += 1u)
            {
                const bool a_first = (r & 1u) == 0u;
                uint64_t ns_a = 0u;
                uint64_t ns_b = 0u;
                for (uint32_t step = 0u; step < 2u && ok; step += 1u)
                {
                    const bool run_a = (step == 0u) ? a_first : !a_first;
                    if (pre_cmd != NULL && !wob_run_shell(pre_cmd, NULL))
                    {
                        fprintf(stderr, "fatal: pre-cmd failed at round %u\n", r);
                        ok = false;
                        break;
                    }
                    uint64_t ns = 0u;
                    const int status = wob_run_argv(run_a ? cmd_a : cmd_b, NULL, "/dev/null", "/dev/null", &ns);
                    if (status != 0)
                    {
                        fprintf(stderr, "fatal: arm %s exited %d at round %u\n", run_a ? label_a : label_b, status, r);
                        ok = false;
                        break;
                    }
                    if (run_a)
                    {
                        ns_a = ns;
                    }
                    else
                    {
                        ns_b = ns;
                    }
                }
                if (ok)
                {
                    a_ms[r] = (double)ns_a / 1e6;
                    b_ms[r] = (double)ns_b / 1e6;
                    if (raw_fp != NULL)
                    {
                        fprintf(raw_fp, "%u\t%s\t%.6f\t%.6f\t%.6f\n",
                                r, a_first ? "AB" : "BA", a_ms[r], b_ms[r], b_ms[r] / a_ms[r]);
                    }
                }
            }
            if (raw_fp != NULL)
            {
                fclose(raw_fp);
            }
            if (ok && have_sib)
            {
                uint64_t sib_b1 = 0u;
                uint64_t sib_t1 = 0u;
                if (wob_cpu_jiffies(sibling, &sib_b1, &sib_t1) && sib_t1 > sib_t0)
                {
                    const double busy_pct = 100.0 * (double)(sib_b1 - sib_b0) / (double)(sib_t1 - sib_t0);
                    if (busy_pct > sibling_max)
                    {
                        fprintf(stderr, "fatal: SMT sibling cpu%d busy %.2f%% > %.2f%%\n", sibling, busy_pct, sibling_max);
                        ok = false;
                    }
                }
            }
            WobStats st;
            if (ok && wob_compute_stats(a_ms, b_ms, reps, &st))
            {
                printf("pair_summary\tlabel_a=%s\tlabel_b=%s\tn=%u\tmed_a_ms=%.6f\tmed_b_ms=%.6f\tiqr_a_ms=%.6f\tiqr_b_ms=%.6f\tratio=%.6f\tci95=[%.6f,%.6f]\twilcoxon_p=%.6g\tmax_abs_pct=%.3f\tsibling=%d\n",
                       label_a, label_b, st.n, st.med_a, st.med_b, st.iqr_a, st.iqr_b,
                       st.ratio_med, st.ci_lo, st.ci_hi, st.wilcoxon_p, st.max_abs_pct, sibling);
                rc = 0;
            }
            else
            {
                rc = 1;
            }
        }
        else
        {
            rc = 1;
        }
    }
    return rc;
}

static int wob_cmd_wf_bench_aa(int argc, char** argv)
{
    int rc = 2;
    if (argc == 3)
    {
        WobStats st;
        char arm0[64];
        char arm1[64];
        if (wob_parse_wf_bench_raw(argv[2], &st, arm0, sizeof(arm0), arm1, sizeof(arm1)))
        {
            printf("wf_bench_aa\tfile=%s\tarm0=%s\tarm1=%s\tn=%u\tmed0_ms=%.6f\tmed1_ms=%.6f\tratio=%.6f\tci95=[%.6f,%.6f]\twilcoxon_p=%.6g\tmax_abs_pct=%.3f\n",
                   argv[2], arm0, arm1, st.n, st.med_a, st.med_b,
                   st.ratio_med, st.ci_lo, st.ci_hi, st.wilcoxon_p, st.max_abs_pct);
            rc = 0;
        }
        else
        {
            fprintf(stderr, "fatal: could not parse paired state=self samples from %s\n", argv[2]);
            rc = 1;
        }
    }
    else
    {
        fprintf(stderr, "usage: wf_opt_bench --wf-bench-aa WF_BENCH_RAW_FILE\n");
    }
    return rc;
}

static bool wob_check_array_loops(const char* repo, const char* clang_bin, const char* wf_cc, const char* host_arch, const char* tmp)
{
    bool ok = true;
    char harness_c[PATH_MAX];
    char loops_c[PATH_MAX];
    char inc_dir[PATH_MAX];
    char host_march[64];
    snprintf(harness_c, sizeof(harness_c), "%s/src/samples/compiler/opt/bench/array_loops_harness.c", repo);
    snprintf(loops_c, sizeof(loops_c), "%s/src/samples/compiler/opt/bench/array_loops.c", repo);
    snprintf(inc_dir, sizeof(inc_dir), "-I%s/src/samples/compiler/opt/bench", repo);
    snprintf(host_march, sizeof(host_march), "-march=%s", host_arch);

    char harness_o[PATH_MAX];
    snprintf(harness_o, sizeof(harness_o), "%s/al_harness.o", tmp);
    char* av_h[] = { (char*)clang_bin, "-O2", host_march, "-Wall", "-Wextra", "-Werror", inc_dir, "-c", harness_c, "-o", harness_o, NULL };
    if (wob_run_argv(av_h, repo, "/dev/null", NULL, NULL) != 0)
    {
        fprintf(stderr, "[M0.1 array_loops] FAIL: build harness\n");
        ok = false;
    }

    static const struct
    {
        const char* tag;
        bool is_wf;
        const char* opt;
        bool use_host_arch;
    } cfgs[] = {
        { "clang_O0_v1", false, "-O0", false },
        { "clang_O2_v1", false, "-O2", false },
        { "clang_O3_v1", false, "-O3", false },
        { "clang_O0_host", false, "-O0", true },
        { "clang_O2_host", false, "-O2", true },
        { "clang_O3_host", false, "-O3", true },
        { "wf_O0", true, "-O0", false },
    };

    char ref_out[PATH_MAX];
    snprintf(ref_out, sizeof(ref_out), "%s/al_check_clang_O0_v1.txt", tmp);
    for (size_t i = 0; i < sizeof(cfgs) / sizeof(cfgs[0]) && ok; i += 1)
    {
        char obj[PATH_MAX];
        char exe[PATH_MAX];
        char out[PATH_MAX];
        snprintf(obj, sizeof(obj), "%s/al_%s.o", tmp, cfgs[i].tag);
        snprintf(exe, sizeof(exe), "%s/al_%s", tmp, cfgs[i].tag);
        snprintf(out, sizeof(out), "%s/al_check_%s.txt", tmp, cfgs[i].tag);
        int comp_rc = -1;
        if (cfgs[i].is_wf)
        {
            char* av_c[] = { (char*)wf_cc, "-c", inc_dir, loops_c, "-o", obj, NULL };
            comp_rc = wob_run_argv(av_c, repo, "/dev/null", NULL, NULL);
        }
        else
        {
            char* av_c[] = { (char*)clang_bin, (char*)cfgs[i].opt,
                             cfgs[i].use_host_arch ? host_march : (char*)"-march=x86-64",
                             "-ffp-contract=off", "-Wall", "-Wextra", "-Werror", inc_dir, "-c", loops_c, "-o", obj, NULL };
            comp_rc = wob_run_argv(av_c, repo, "/dev/null", NULL, NULL);
        }
        if (comp_rc != 0)
        {
            fprintf(stderr, "[M0.1 array_loops] FAIL: compile %s\n", cfgs[i].tag);
            ok = false;
            break;
        }
        char* av_l[] = { (char*)clang_bin, "-no-pie", harness_o, obj, "-o", exe, "-lm", NULL };
        char* av_r[] = { exe, "check", NULL };
        if (wob_run_argv(av_l, repo, "/dev/null", NULL, NULL) != 0 ||
            wob_run_argv(av_r, repo, out, NULL, NULL) != 0)
        {
            fprintf(stderr, "[M0.1 array_loops] FAIL: link/run %s\n", cfgs[i].tag);
            ok = false;
            break;
        }
        if (i > 0u && !wob_files_equal(ref_out, out))
        {
            fprintf(stderr, "[M0.1 array_loops] FAIL: checksum mismatch on %s\n", cfgs[i].tag);
            ok = false;
            break;
        }
    }
    if (ok)
    {
        printf("  [M0.1 array_loops] PASS: 28/28 kernels bit-equal across clang (-O0/-O2/-O3 x86-64 & %s) + wf -O0\n", host_arch);
    }
    return ok;
}

static bool wob_check_track2(const char* repo, const char* clang_bin, const char* wf_cc, const char* host_arch, const char* tmp)
{
    bool ok = true;
    char inc_dir[PATH_MAX];
    char harness_c[PATH_MAX];
    char plain_c[PATH_MAX];
    char leg_c[PATH_MAX];
    char c17_c[PATH_MAX];
    char hand_c[PATH_MAX];
    char host_march[64];
    snprintf(inc_dir, sizeof(inc_dir), "-I%s/src/samples/compiler/opt/bench", repo);
    snprintf(harness_c, sizeof(harness_c), "%s/src/samples/compiler/opt/bench/track2_harness.c", repo);
    snprintf(plain_c, sizeof(plain_c), "%s/src/samples/compiler/opt/bench/track2_plain.c", repo);
    snprintf(leg_c, sizeof(leg_c), "%s/src/samples/compiler/opt/bench/track2_legality.c", repo);
    snprintf(c17_c, sizeof(c17_c), "%s/src/samples/compiler/opt/bench/track2_c17_static.c", repo);
    snprintf(hand_c, sizeof(hand_c), "%s/src/samples/compiler/opt/bench/track2_hand.c", repo);
    snprintf(host_march, sizeof(host_march), "-march=%s", host_arch);

    char hand_o[PATH_MAX];
    char hand_nofma_o[PATH_MAX];
    snprintf(hand_o, sizeof(hand_o), "%s/t2_hand.o", tmp);
    snprintf(hand_nofma_o, sizeof(hand_nofma_o), "%s/t2_hand_nofma.o", tmp);
    char* av_h1[] = { (char*)clang_bin, "-O3", host_march, "-Wall", "-Wextra", "-Werror", inc_dir, "-c", hand_c, "-o", hand_o, NULL };
    char* av_h2[] = { (char*)clang_bin, "-O3", host_march, "-ffp-contract=off", "-DBUSTER_T2_NOFMA=1",
                      "-Wall", "-Wextra", "-Werror", inc_dir, "-c", hand_c, "-o", hand_nofma_o, NULL };
    if (wob_run_argv(av_h1, repo, "/dev/null", NULL, NULL) != 0 ||
        wob_run_argv(av_h2, repo, "/dev/null", NULL, NULL) != 0)
    {
        fprintf(stderr, "[M0.1 track2] FAIL: build hand AVX-512 ceilings\n");
        ok = false;
    }

    static const struct
    {
        const char* tag;
        bool is_wf;
        const char* opt;
        bool use_host_arch;
    } cfgs[] = {
        { "clang_O0_v1", false, "-O0", false },
        { "clang_O2_v1", false, "-O2", false },
        { "clang_O3_v1", false, "-O3", false },
        { "clang_O0_host", false, "-O0", true },
        { "clang_O2_host", false, "-O2", true },
        { "clang_O3_host", false, "-O3", true },
        { "wf_O0", true, "-O0", false },
    };

    for (size_t i = 0; i < sizeof(cfgs) / sizeof(cfgs[0]) && ok; i += 1)
    {
        char plain_o[PATH_MAX];
        char plain_nf_o[PATH_MAX];
        char leg_o[PATH_MAX];
        char c17_o[PATH_MAX];
        char h_o[PATH_MAX];
        char exe[PATH_MAX];
        snprintf(plain_o, sizeof(plain_o), "%s/t2_plain_%s.o", tmp, cfgs[i].tag);
        snprintf(plain_nf_o, sizeof(plain_nf_o), "%s/t2_plain_nf_%s.o", tmp, cfgs[i].tag);
        snprintf(leg_o, sizeof(leg_o), "%s/t2_leg_%s.o", tmp, cfgs[i].tag);
        snprintf(c17_o, sizeof(c17_o), "%s/t2_c17_%s.o", tmp, cfgs[i].tag);
        snprintf(h_o, sizeof(h_o), "%s/t2_h_%s.o", tmp, cfgs[i].tag);
        snprintf(exe, sizeof(exe), "%s/t2_%s", tmp, cfgs[i].tag);

        if (cfgs[i].is_wf)
        {
            char* av_p[] = { (char*)wf_cc, "-c", inc_dir, plain_c, "-o", plain_o, NULL };
            char* av_pnf[] = { (char*)wf_cc, "-c", "-DBUSTER_T2_NOFMA=1", inc_dir, plain_c, "-o", plain_nf_o, NULL };
            char* av_lg[] = { (char*)wf_cc, "-c", inc_dir, leg_c, "-o", leg_o, NULL };
            char* av_c17[] = { (char*)wf_cc, "-c", inc_dir, c17_c, "-o", c17_o, NULL };
            char* av_ho[] = { (char*)clang_bin, "-O2", host_march, "-DBUSTER_T2_HAVE_C17_STATIC=1",
                              "-Wall", "-Wextra", "-Werror", inc_dir, "-c", harness_c, "-o", h_o, NULL };
            char* av_lk[] = { (char*)clang_bin, "-no-pie", h_o, plain_o, plain_nf_o, leg_o, c17_o, hand_o, hand_nofma_o, "-o", exe, "-lm", NULL };
            char* av_run[] = { exe, "check", NULL };
            if (wob_run_argv(av_p, repo, "/dev/null", NULL, NULL) != 0 ||
                wob_run_argv(av_pnf, repo, "/dev/null", NULL, NULL) != 0 ||
                wob_run_argv(av_lg, repo, "/dev/null", NULL, NULL) != 0 ||
                wob_run_argv(av_c17, repo, "/dev/null", NULL, NULL) != 0 ||
                wob_run_argv(av_ho, repo, "/dev/null", NULL, NULL) != 0 ||
                wob_run_argv(av_lk, repo, "/dev/null", NULL, NULL) != 0 ||
                wob_run_argv(av_run, repo, "/dev/null", NULL, NULL) != 0)
            {
                fprintf(stderr, "[M0.1 track2] FAIL: %s\n", cfgs[i].tag);
                ok = false;
            }
        }
        else
        {
            char* const march_arg = cfgs[i].use_host_arch ? host_march : (char*)"-march=x86-64";
            char* av_p[] = { (char*)clang_bin, (char*)cfgs[i].opt, march_arg, "-Wall", "-Wextra", "-Werror",
                             inc_dir, "-c", plain_c, "-o", plain_o, NULL };
            char* av_pnf[] = { (char*)clang_bin, (char*)cfgs[i].opt, march_arg, "-ffp-contract=off",
                               "-DBUSTER_T2_NOFMA=1", "-Wall", "-Wextra", "-Werror", inc_dir, "-c", plain_c, "-o", plain_nf_o, NULL };
            char* av_lg[] = { (char*)clang_bin, (char*)cfgs[i].opt, march_arg, "-Wall", "-Wextra", "-Werror",
                              inc_dir, "-c", leg_c, "-o", leg_o, NULL };
            char* av_c17[] = { (char*)clang_bin, (char*)cfgs[i].opt, march_arg, "-Wall", "-Wextra", "-Werror",
                               inc_dir, "-c", c17_c, "-o", c17_o, NULL };
            char* av_ho[] = { (char*)clang_bin, "-O2", host_march, "-DBUSTER_T2_HAVE_C17_STATIC=1",
                              "-Wall", "-Wextra", "-Werror", inc_dir, "-c", harness_c, "-o", h_o, NULL };
            char* av_lk[] = { (char*)clang_bin, "-no-pie", h_o, plain_o, plain_nf_o, leg_o, c17_o, hand_o, hand_nofma_o, "-o", exe, "-lm", NULL };
            char* av_run[] = { exe, "check", NULL };
            if (wob_run_argv(av_p, repo, "/dev/null", NULL, NULL) != 0 ||
                wob_run_argv(av_pnf, repo, "/dev/null", NULL, NULL) != 0 ||
                wob_run_argv(av_lg, repo, "/dev/null", NULL, NULL) != 0 ||
                wob_run_argv(av_c17, repo, "/dev/null", NULL, NULL) != 0 ||
                wob_run_argv(av_ho, repo, "/dev/null", NULL, NULL) != 0 ||
                wob_run_argv(av_lk, repo, "/dev/null", NULL, NULL) != 0 ||
                wob_run_argv(av_run, repo, "/dev/null", NULL, NULL) != 0)
            {
                fprintf(stderr, "[M0.1 track2] FAIL: %s\n", cfgs[i].tag);
                ok = false;
            }
        }
    }
    if (ok)
    {
        printf("  [M0.1 track2] PASS: T1-T5 plain + legality + c17 [static N] + guard-page probes across clang (-O0/-O2/-O3 x86-64 & %s) + wf -O0\n", host_arch);
    }
    return ok;
}

static bool wob_extract_verify_hash(const char* path, char* out, size_t cap)
{
    bool found = false;
    out[0] = '\0';
    FILE* const f = fopen(path, "r");
    if (f != NULL)
    {
        char line[512];
        while (fgets(line, sizeof(line), f) != NULL)
        {
            if (strstr(line, "Verification") != NULL || strstr(line, "verify") != NULL)
            {
                const char* const colon = strchr(line, ':');
                if (colon != NULL)
                {
                    const char* p = colon + 1;
                    while (*p == ' ' || *p == '\t')
                    {
                        p += 1;
                    }
                    size_t n = strlen(p);
                    while (n > 0u && (p[n - 1u] == '\n' || p[n - 1u] == '\r' || p[n - 1u] == ' '))
                    {
                        n -= 1u;
                    }
                    if (n > 0u)
                    {
                        snprintf(out, cap, "%.*s", (int)n, p);
                        found = true;
                    }
                }
            }
        }
        fclose(f);
    }
    return found;
}

static bool wob_check_speedtest1(const char* repo, const char* clang_bin, const char* wf_cc,
                                 const char* sqlite_dir, const char* speedtest_c, const char* host_arch, const char* tmp)
{
    bool ok = true;
    char sqlite_c[PATH_MAX];
    char inc_sq[PATH_MAX];
    char host_march[64];
    snprintf(sqlite_c, sizeof(sqlite_c), "%s/sqlite3.c", sqlite_dir);
    snprintf(inc_sq, sizeof(inc_sq), "-I%s", sqlite_dir);
    snprintf(host_march, sizeof(host_march), "-march=%s", host_arch);

    static const struct
    {
        const char* tag;
        bool is_wf;
        const char* opt;
        bool use_host_arch;
    } cfgs[] = {
        { "clang_O0_v1", false, "-O0", false },
        { "clang_O2_v1", false, "-O2", false },
        { "clang_O3_v1", false, "-O3", false },
        { "clang_O2_host", false, "-O2", true },
        { "clang_O3_host", false, "-O3", true },
        { "wf_O0", true, "-O0", false },
    };

    char ref_hash[128];
    ref_hash[0] = '\0';
    for (size_t i = 0; i < sizeof(cfgs) / sizeof(cfgs[0]) && ok; i += 1)
    {
        char sq_o[PATH_MAX];
        char st_o[PATH_MAX];
        char exe[PATH_MAX];
        char db[PATH_MAX];
        char out[PATH_MAX];
        char clean_cmd[PATH_MAX + 64];
        snprintf(sq_o, sizeof(sq_o), "%s/st_sqlite3_%s.o", tmp, cfgs[i].tag);
        snprintf(st_o, sizeof(st_o), "%s/st_speedtest1_%s.o", tmp, cfgs[i].tag);
        snprintf(exe, sizeof(exe), "%s/speedtest1_%s", tmp, cfgs[i].tag);
        snprintf(db, sizeof(db), "%s/speedtest1_%s.db", tmp, cfgs[i].tag);
        snprintf(out, sizeof(out), "%s/speedtest1_%s.out", tmp, cfgs[i].tag);
        int rc1 = -1;
        int rc2 = -1;
        if (cfgs[i].is_wf)
        {
            char* av1[] = { (char*)wf_cc, "-c", "-w", "-DSQLITE_OMIT_LOAD_EXTENSION", "-DSQLITE_THREADSAFE=0",
                            "-DSQLITE_ENABLE_MEMSYS5", "-DSQLITE_ENABLE_RTREE", inc_sq, sqlite_c, "-o", sq_o, NULL };
            char* av2[] = { (char*)wf_cc, "-c", "-w", "-DSQLITE_OMIT_LOAD_EXTENSION", "-DSQLITE_THREADSAFE=0",
                            "-DSQLITE_ENABLE_MEMSYS5", "-DSQLITE_ENABLE_RTREE", inc_sq, (char*)speedtest_c, "-o", st_o, NULL };
            rc1 = wob_run_argv(av1, repo, "/dev/null", NULL, NULL);
            rc2 = wob_run_argv(av2, repo, "/dev/null", NULL, NULL);
        }
        else
        {
            char* const march_arg = cfgs[i].use_host_arch ? host_march : (char*)"-march=x86-64";
            char* av1[] = { (char*)clang_bin, (char*)cfgs[i].opt, march_arg, "-w", "-DSQLITE_OMIT_LOAD_EXTENSION",
                            "-DSQLITE_THREADSAFE=0", "-DSQLITE_ENABLE_MEMSYS5", "-DSQLITE_ENABLE_RTREE",
                            inc_sq, "-c", sqlite_c, "-o", sq_o, NULL };
            char* av2[] = { (char*)clang_bin, (char*)cfgs[i].opt, march_arg, "-w", "-DSQLITE_OMIT_LOAD_EXTENSION",
                            "-DSQLITE_THREADSAFE=0", "-DSQLITE_ENABLE_MEMSYS5", "-DSQLITE_ENABLE_RTREE",
                            inc_sq, "-c", (char*)speedtest_c, "-o", st_o, NULL };
            rc1 = wob_run_argv(av1, repo, "/dev/null", NULL, NULL);
            rc2 = wob_run_argv(av2, repo, "/dev/null", NULL, NULL);
        }
        char* av_lk[] = { (char*)clang_bin, "-no-pie", sq_o, st_o, "-o", exe, "-lm", "-ldl", NULL };
        snprintf(clean_cmd, sizeof(clean_cmd), "rm -f '%s' '%s-wal' '%s-shm' '%s-journal'", db, db, db, db);
        char* av_run[] = { exe, "--verify", "--shrink-memory", "--reprepare", "--stats",
                           "--journal", "wal", "--size", "5", "--heap", "40000000", "64",
                           "--testset", "mix1", db, NULL };
        char hash[128];
        if (rc1 != 0 || rc2 != 0 ||
            wob_run_argv(av_lk, repo, "/dev/null", NULL, NULL) != 0 ||
            !wob_run_shell(clean_cmd, NULL) ||
            wob_run_argv(av_run, tmp, out, NULL, NULL) != 0 ||
            !wob_extract_verify_hash(out, hash, sizeof(hash)))
        {
            fprintf(stderr, "[M0.1 speedtest1] FAIL: build/run/verify %s\n", cfgs[i].tag);
            ok = false;
            break;
        }
        if (i == 0u)
        {
            snprintf(ref_hash, sizeof(ref_hash), "%s", hash);
        }
        else if (strcmp(ref_hash, hash) != 0)
        {
            fprintf(stderr, "[M0.1 speedtest1] FAIL: verify hash mismatch %s (%s != %s)\n", cfgs[i].tag, hash, ref_hash);
            ok = false;
            break;
        }
    }
    if (ok)
    {
        printf("  [M0.1 speedtest1] PASS: verify hash=%s across clang (-O0/-O2/-O3 x86-64 & %s) + wf -O0\n", ref_hash, host_arch);
    }
    return ok;
}

static bool wob_check_lua(const char* repo, const char* clang_bin, const char* wf_cc,
                          const char* lua_src, const char* lua_scripts, const char* host_arch, const char* tmp)
{
    bool ok = true;
    static const char* const units[33] = {
        "lapi", "lauxlib", "lbaselib", "lcode", "lcorolib", "lctype", "ldblib", "ldebug", "ldo", "ldump", "lfunc",
        "lgc", "linit", "liolib", "llex", "lmathlib", "lmem", "loadlib", "lobject", "lopcodes", "loslib", "lparser",
        "lstate", "lstring", "lstrlib", "ltable", "ltablib", "ltm", "lua", "lundump", "lutf8lib", "lvm", "lzio",
    };
    static const char* const scripts[5] = { "arithmetic", "calls", "closures", "strings", "tables" };
    char host_march[64];
    snprintf(host_march, sizeof(host_march), "-march=%s", host_arch);

    // wf_gates' exact 3 link orders (alpha, reverse, deterministic Fisher-Yates seed 20261212).
    uint32_t perm[3][33];
    for (uint32_t i = 0u; i < 33u; i += 1u)
    {
        perm[0][i] = i;
        perm[1][i] = 32u - i;
        perm[2][i] = i;
    }
    uint64_t rng = UINT64_C(20261212);
    for (uint32_t i = 33u; i > 1u; i -= 1u)
    {
        rng = rng * UINT64_C(6364136223846793005) + UINT64_C(1442695040888963407);
        const uint32_t j = (uint32_t)((rng >> 32) % i);
        const uint32_t t = perm[2][i - 1u];
        perm[2][i - 1u] = perm[2][j];
        perm[2][j] = t;
    }

    static const struct
    {
        const char* tag;
        bool is_wf;
        const char* opt;
        bool use_host_arch;
    } cfgs[] = {
        { "clang_O0_v1", false, "-O0", false },
        { "clang_O2_v1", false, "-O2", false },
        { "clang_O3_v1", false, "-O3", false },
        { "clang_O2_host", false, "-O2", true },
        { "clang_O3_host", false, "-O3", true },
        { "wf_O0", true, "-O0", false },
    };

    char ref_outs[5][PATH_MAX];
    for (size_t c = 0; c < sizeof(cfgs) / sizeof(cfgs[0]) && ok; c += 1)
    {
        char obj_dir[PATH_MAX];
        snprintf(obj_dir, sizeof(obj_dir), "%s/lua_%s", tmp, cfgs[c].tag);
        (void)mkdir(obj_dir, 0755);
        char objs[33][PATH_MAX];
        for (uint32_t u = 0u; u < 33u && ok; u += 1u)
        {
            char src[PATH_MAX];
            snprintf(src, sizeof(src), "%s/%s.c", lua_src, units[u]);
            snprintf(objs[u], sizeof(objs[u]), "%s/%s.o", obj_dir, units[u]);
            int rc = -1;
            if (cfgs[c].is_wf)
            {
                char* av[] = { (char*)wf_cc, "-w", "-std=gnu99", "-DLUA_COMPAT_5_3", "-DLUA_USE_LINUX",
                               "-c", src, "-o", objs[u], NULL };
                rc = wob_run_argv(av, repo, "/dev/null", NULL, NULL);
            }
            else
            {
                char* const march_arg = cfgs[c].use_host_arch ? host_march : (char*)"-march=x86-64";
                char* av[] = { (char*)clang_bin, (char*)cfgs[c].opt, march_arg, "-w", "-std=gnu99",
                               "-DLUA_COMPAT_5_3", "-DLUA_USE_LINUX", "-c", src, "-o", objs[u], NULL };
                rc = wob_run_argv(av, repo, "/dev/null", NULL, NULL);
            }
            if (rc != 0)
            {
                fprintf(stderr, "[M0.1 lua] FAIL: compile %s %s\n", cfgs[c].tag, units[u]);
                ok = false;
            }
        }
        for (uint32_t ord = 0u; ord < 3u && ok; ord += 1u)
        {
            char exe[PATH_MAX];
            snprintf(exe, sizeof(exe), "%s/lua_%s_ord%u", tmp, cfgs[c].tag, ord);
            char* av_lk[48];
            uint32_t k = 0u;
            av_lk[k++] = (char*)clang_bin;
            av_lk[k++] = "-no-pie";
            for (uint32_t u = 0u; u < 33u; u += 1u)
            {
                av_lk[k++] = objs[perm[ord][u]];
            }
            av_lk[k++] = "-lm";
            av_lk[k++] = "-ldl";
            av_lk[k++] = "-o";
            av_lk[k++] = exe;
            av_lk[k] = NULL;
            if (wob_run_argv(av_lk, repo, "/dev/null", NULL, NULL) != 0)
            {
                fprintf(stderr, "[M0.1 lua] FAIL: link %s ord%u\n", cfgs[c].tag, ord);
                ok = false;
                break;
            }
            for (uint32_t s = 0u; s < 5u && ok; s += 1u)
            {
                char sp[PATH_MAX];
                char out[PATH_MAX];
                snprintf(sp, sizeof(sp), "%s/%s.lua", lua_scripts, scripts[s]);
                snprintf(out, sizeof(out), "%s/lua_%s_ord%u_%s.out", tmp, cfgs[c].tag, ord, scripts[s]);
                char* av_r[] = { exe, sp, NULL };
                if (wob_run_argv(av_r, tmp, out, NULL, NULL) != 0)
                {
                    fprintf(stderr, "[M0.1 lua] FAIL: run %s ord%u %s\n", cfgs[c].tag, ord, scripts[s]);
                    ok = false;
                    break;
                }
                if (c == 0u && ord == 0u)
                {
                    snprintf(ref_outs[s], sizeof(ref_outs[s]), "%s", out);
                }
                else if (!wob_files_equal(ref_outs[s], out))
                {
                    fprintf(stderr, "[M0.1 lua] FAIL: output mismatch %s ord%u %s\n", cfgs[c].tag, ord, scripts[s]);
                    ok = false;
                    break;
                }
            }
        }
    }
    if (ok)
    {
        printf("  [M0.1 lua] PASS: 33u x 3 link orders x 5 scripts byte-equal across clang (-O0/-O2/-O3 x86-64 & %s) + wf -O0\n", host_arch);
    }
    return ok;
}

enum WobSuite
{
    WOB_SUITE_ARRAY_LOOPS,
    WOB_SUITE_TRACK2,
    WOB_SUITE_SPEEDTEST1,
    WOB_SUITE_LUA,
    WOB_SUITE_COUNT,
};

static const char* const wob_suite_names[WOB_SUITE_COUNT] = { "array_loops", "track2", "speedtest1", "lua" };

typedef struct WobM0 WobM0;
struct WobM0
{
    const char* repo;
    const char* clang_bin;
    const char* wf_cc;
    const char* host_arch;
    const char* sqlite_dir;
    const char* speedtest_c;
    const char* lua_src;
    const char* lua_scripts;
    const char* tmp;
    const char* profile;
};

// Reads --check-m0's options. An unknown one, one without its operand, and half of a suite's inputs are refused (#5633): what
// is wrong, with the argument in *AT, or NULL.
static const char* wob_m0_options(int argc, char* const* argv, WobM0* m0, const char** at)
{
    const struct
    {
        const char* name;
        const char** value;
    } options[] = {
        { "--repo", &m0->repo },
        { "--clang", &m0->clang_bin },
        { "--wf-cc", &m0->wf_cc },
        { "--host-arch", &m0->host_arch },
        { "--sqlite", &m0->sqlite_dir },
        { "--speedtest", &m0->speedtest_c },
        { "--lua", &m0->lua_src },
        { "--lua-scripts", &m0->lua_scripts },
        { "--tmp", &m0->tmp },
        { "--profile", &m0->profile },
    };
    const char* wrong = NULL;
    for (int i = 2; i < argc && wrong == NULL; i += 2)
    {
        const char** value = NULL;
        for (size_t o = 0; o < sizeof(options) / sizeof(options[0]); o += 1)
        {
            value = strcmp(argv[i], options[o].name) == 0 ? options[o].value : value;
        }
        *at = argv[i];
        if (value == NULL)
        {
            wrong = "unknown option";
        }
        else if (i + 1 >= argc || argv[i + 1][0] == '\0' || strncmp(argv[i + 1], "--", 2u) == 0)
        {
            wrong = "needs an operand";
        }
        else
        {
            *value = argv[i + 1];
        }
    }
    if (wrong != NULL)
    {
        // The argument is named already.
    }
    else if ((m0->sqlite_dir == NULL) != (m0->speedtest_c == NULL))
    {
        *at = m0->sqlite_dir != NULL ? "--sqlite" : "--speedtest";
        wrong = "--sqlite and --speedtest need each other";
    }
    else if (m0->lua_scripts != NULL && m0->lua_src == NULL)
    {
        *at = "--lua-scripts";
        wrong = "needs --lua";
    }
    else if (m0->profile != NULL && strcmp(m0->profile, "full") != 0)
    {
        *at = m0->profile;
        wrong = "unknown profile; full is the only one";
    }
    else if (m0->profile != NULL && (m0->sqlite_dir == NULL || m0->lua_src == NULL))
    {
        *at = "--profile full";
        wrong = "needs --sqlite, --speedtest and --lua";
    }
    return wrong;
}

static bool wob_self_test_m0_options(void)
{
    static const struct
    {
        const char* wrong; // a part of the message, or NULL for options that are taken
        char* args[8];
    } cases[] = {
        { NULL, { NULL } },
        { NULL, { "--repo", ".", "--lua", "L", "--lua-scripts", "S" } },
        { NULL, { "--profile", "full", "--sqlite", "D", "--speedtest", "F", "--lua", "L" } },
        { "unknown option", { "--sqlite-dir", "D" } },
        { "unknown option", { "--lua", "L", "--speedtest1", "F" } },
        { "unknown option", { "stray" } },
        { "operand", { "--lua" } },
        { "operand", { "--lua", "" } },
        { "operand", { "--lua", "--repo", "." } },
        { "each other", { "--sqlite", "D" } },
        { "each other", { "--speedtest", "F", "--lua", "L" } },
        { "needs --lua", { "--lua-scripts", "S" } },
        { "unknown profile", { "--profile", "core" } },
        { "needs --sqlite", { "--profile", "full" } },
        { "needs --sqlite", { "--profile", "full", "--lua", "L" } },
        { "needs --sqlite", { "--profile", "full", "--sqlite", "D", "--speedtest", "F" } },
    };
    bool ok = true;
    for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c += 1)
    {
        char* argv[10] = { "wf_opt_bench", "--check-m0" };
        int argc = 2;
        for (size_t a = 0; a < 8u && cases[c].args[a] != NULL; a += 1)
        {
            argv[argc++] = cases[c].args[a];
        }
        WobM0 m0 = { 0 };
        const char* at = NULL;
        const char* const wrong = wob_m0_options(argc, argv, &m0, &at);
        if (cases[c].wrong == NULL ? wrong != NULL : wrong == NULL || strstr(wrong, cases[c].wrong) == NULL)
        {
            fprintf(stderr, "self-test FAIL: --check-m0 options %zu: %s\n", c, wrong != NULL ? wrong : "taken");
            ok = false;
        }
    }
    return ok;
}

// The absolute path of *PATH in OUT, which *PATH then names: the suites run in other directories. NULL stays NULL.
static bool wob_m0_absolute(const char* option, const char** path, char out[static PATH_MAX])
{
    bool ok = true;
    if (*path != NULL)
    {
        ok = realpath(*path, out) != NULL;
        if (ok)
        {
            *path = out;
        }
        else
        {
            fprintf(stderr, "wf_opt_bench --check-m0: %s %s: %s\n", option, *path, strerror(errno));
        }
    }
    return ok;
}

static void wob_m0_print_suites(const char* label, const bool* suites)
{
    const char* separator = " ";
    printf("%s", label);
    for (uint32_t s = 0u; s < WOB_SUITE_COUNT; s += 1u)
    {
        if (suites[s])
        {
            printf("%s%s", separator, wob_suite_names[s]);
            separator = ", ";
        }
    }
    printf("%s", strcmp(separator, " ") == 0 ? " none" : "");
}

static int wob_cmd_check_m0(int argc, char** argv)
{
    int rc = 2;
    WobM0 m0 = { .repo = ".", .clang_bin = "clang", .host_arch = "znver5" };
    static char repo[PATH_MAX], clang_bin[PATH_MAX], wf_cc[PATH_MAX], sqlite_dir[PATH_MAX], speedtest_c[PATH_MAX], lua_src[PATH_MAX], lua_scripts[PATH_MAX], tmp[PATH_MAX];
    static char default_wf_cc[PATH_MAX + 64], default_scripts[PATH_MAX + 64], default_tmp[64];
    const char* at = NULL;
    const char* const wrong = wob_m0_options(argc, argv, &m0, &at);
    if (wrong != NULL)
    {
        fprintf(stderr, "wf_opt_bench --check-m0: %s: %s\n", at, wrong);
    }
    bool ok = wrong == NULL && wob_m0_absolute("--repo", &m0.repo, repo);
    if (ok && m0.wf_cc == NULL)
    {
        snprintf(default_wf_cc, sizeof(default_wf_cc), "%s/build/buster-cc", m0.repo);
        m0.wf_cc = default_wf_cc;
    }
    if (ok && m0.lua_src != NULL && m0.lua_scripts == NULL)
    {
        snprintf(default_scripts, sizeof(default_scripts), "%s/src/samples/compiler/lua", m0.repo);
        m0.lua_scripts = default_scripts;
    }
    if (ok && m0.tmp == NULL)
    {
        snprintf(default_tmp, sizeof(default_tmp), "/tmp/wf_opt_m0_check_%d", (int)getpid());
        m0.tmp = default_tmp;
    }
    // A bare clang is looked up on PATH.
    ok = ok && (strchr(m0.clang_bin, '/') == NULL || wob_m0_absolute("--clang", &m0.clang_bin, clang_bin));
    ok = ok && wob_m0_absolute("--wf-cc", &m0.wf_cc, wf_cc);
    ok = ok && wob_m0_absolute("--sqlite", &m0.sqlite_dir, sqlite_dir);
    ok = ok && wob_m0_absolute("--speedtest", &m0.speedtest_c, speedtest_c);
    ok = ok && wob_m0_absolute("--lua", &m0.lua_src, lua_src);
    ok = ok && wob_m0_absolute("--lua-scripts", &m0.lua_scripts, lua_scripts);
    // The directory is removed at the end, so it has to be a new one.
    if (ok && mkdir(m0.tmp, 0755) != 0)
    {
        fprintf(stderr, "wf_opt_bench --check-m0: can't make the directory %s: %s\n", m0.tmp, strerror(errno));
        ok = false;
    }
    if (ok && wob_m0_absolute("--tmp", &m0.tmp, tmp))
    {
        bool passed[WOB_SUITE_COUNT] = { false };
        bool failed[WOB_SUITE_COUNT] = { false };
        bool not_run[WOB_SUITE_COUNT] = { false };
        bool all = true;
        for (uint32_t s = 0u; s < WOB_SUITE_COUNT; s += 1u)
        {
            const bool selected = s == WOB_SUITE_SPEEDTEST1 ? m0.sqlite_dir != NULL : s != WOB_SUITE_LUA || m0.lua_src != NULL;
            not_run[s] = !selected || !ok;
            if (!not_run[s])
            {
                switch ((enum WobSuite)s)
                {
                    case WOB_SUITE_ARRAY_LOOPS: ok = wob_check_array_loops(m0.repo, m0.clang_bin, m0.wf_cc, m0.host_arch, m0.tmp); break;
                    case WOB_SUITE_TRACK2: ok = wob_check_track2(m0.repo, m0.clang_bin, m0.wf_cc, m0.host_arch, m0.tmp); break;
                    case WOB_SUITE_SPEEDTEST1: ok = wob_check_speedtest1(m0.repo, m0.clang_bin, m0.wf_cc, m0.sqlite_dir, m0.speedtest_c, m0.host_arch, m0.tmp); break;
                    case WOB_SUITE_LUA: ok = wob_check_lua(m0.repo, m0.clang_bin, m0.wf_cc, m0.lua_src, m0.lua_scripts, m0.host_arch, m0.tmp); break;
                    case WOB_SUITE_COUNT: ok = false; break;
                }
                passed[s] = ok;
                failed[s] = !ok;
            }
            all = all && passed[s];
        }
        ok = ok && (m0.profile == NULL || all);
        printf("=== M0.1 SUITES CHECK: %s;", ok ? "PASS" : "FAIL");
        wob_m0_print_suites(" passed:", passed);
        wob_m0_print_suites("; failed:", failed);
        wob_m0_print_suites("; not run:", not_run);
        printf(" ===\n");
        rc = ok ? 0 : 1;
        char rm_cmd[PATH_MAX + 32];
        snprintf(rm_cmd, sizeof(rm_cmd), "rm -rf '%s'", m0.tmp);
        (void)wob_run_shell(rm_cmd, NULL);
    }
    return rc;
}

int main(int argc, char** argv)
{
    int rc = 2;
    if (argc >= 2 && strcmp(argv[1], "--self-test") == 0)
    {
        rc = wob_self_test_m0_options() && wob_self_test() ? 0 : 1;
    }
    else if (argc >= 2 && strcmp(argv[1], "--pair-run") == 0)
    {
        rc = wob_cmd_pair_run(argc, argv);
    }
    else if (argc >= 2 && strcmp(argv[1], "--wf-bench-aa") == 0)
    {
        rc = wob_cmd_wf_bench_aa(argc, argv);
    }
    else if (argc >= 2 && strcmp(argv[1], "--check-m0") == 0)
    {
        rc = wob_cmd_check_m0(argc, argv);
    }
    else
    {
        fprintf(stderr, "usage: wf_opt_bench --self-test | --pair-run ... | --wf-bench-aa RAW | --check-m0 [--repo DIR] [--clang PATH] [--wf-cc PATH] [--host-arch ARCH] [--sqlite DIR --speedtest FILE] [--lua DIR [--lua-scripts DIR]] [--profile full] [--tmp NEW_DIR]\n");
    }
    return rc;
}
