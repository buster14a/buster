// Cold (fresh process) compile timing of one corpus by several arms, interleaved ABBA, pinned to one CPU.
//   xcold ARGDIR CORPUS OUTROOT ROUNDS CPU MODE(batch|each) BIN[@CORPUS]...
// An arm with @CORPUS compiles that corpus instead: one interleaved run can compare a batch with its oracle.
// Prints per arm: min and median wall, median user+sys, minor faults and max RSS, and the median ratio to arm 0 with its 95% interval
// (bootstrap over the ABBA rounds). WF_RAW=FILE appends every sample: corpus, mode, round, arm, wall ms.
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <sched.h>
#include <spawn.h>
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
typedef struct { char** v; int n; } List;
static List load(const char* d, const char* c, const char* e) {
    char p[4096]; snprintf(p, sizeof p, "%s/%s.%s", d, c, e);
    int fd = open(p, O_RDONLY); struct stat st; if (fd < 0 || fstat(fd, &st)) { perror(p); exit(2); }
    char* b = malloc(st.st_size + 1); if (read(fd, b, st.st_size) != st.st_size) exit(2); b[st.st_size] = 0; close(fd);
    List l = {0}; for (off_t i = 0; i < st.st_size;) { l.v = realloc(l.v, (l.n + 2) * sizeof(char*)); l.v[l.n++] = b + i; i += strlen(b + i) + 1; } if (l.v) l.v[l.n] = 0; return l;
}
static uint64_t now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC_RAW, &t); return t.tv_sec * 1000000000ull + t.tv_nsec; }
static int cmp(const void* a, const void* b) { double x = *(double*)a, y = *(double*)b; return (x > y) - (x < y); }
static double med(double* v, int n) { double* w = malloc(n * sizeof *w); memcpy(w, v, n * sizeof *w); qsort(w, n, sizeof *w, cmp); double r = n & 1 ? w[n / 2] : 0.5 * (w[n / 2 - 1] + w[n / 2]); free(w); return r; }
static uint64_t rng = 0x9e3779b97f4a7c15ull;
static uint32_t rnd(uint32_t n) { rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return (uint32_t)((rng >> 32) * n >> 32); }
// The middle 95% of the medians of resampled rounds; a round is two neighbouring samples.
static void interval(double* q, int n, double* lo, double* hi) {
    enum { B = 4000 }; static double m[B]; double* w = malloc(n * sizeof *w);
    for (int b = 0; b < B; b++) { for (int i = 0; i + 1 < n; i += 2) { uint32_t r = rnd(n / 2) * 2; w[i] = q[r]; w[i + 1] = q[r + 1]; } m[b] = med(w, n); }
    qsort(m, B, sizeof *m, cmp); *lo = m[B / 40]; *hi = m[B - 1 - B / 40]; free(w);
}
static double mn(double* v, int n) { double r = v[0]; for (int i = 1; i < n; i++) if (v[i] < r) r = v[i]; return r; }
int main(int c, char** a) {
    if (c < 8) return 2;
    const char *dir = a[1], *corpus = a[2], *root = a[3]; int rounds = atoi(a[4]), cpu = atoi(a[5]); int each = !strcmp(a[6], "each"); int arms = c - 7;
    static List fls[16], uns[16]; static char cwds[16][4096]; const char* bins[16];
    for (int i = 0; i < arms && i < 16; i++) {
        char* at = strrchr(a[7 + i], '@'); char* b = strdup(a[7 + i]); if (at) b[at - a[7 + i]] = 0; const char* k = at ? at + 1 : corpus; char p[4096]; bins[i] = b;
        fls[i] = load(dir, k, "flags"); uns[i] = load(dir, k, "units"); snprintf(p, sizeof p, "%s/%s.cwd", dir, k); FILE* f = fopen(p, "r"); if (f) { if (!fgets(cwds[i], sizeof cwds[i], f)) cwds[i][0] = 0; fclose(f); }
    }
    cpu_set_t s; CPU_ZERO(&s); CPU_SET(cpu, &s); if (sched_setaffinity(0, sizeof s, &s)) perror("affinity");
    double *w[16], *u[16], *k[16], *mf[16], rss[16] = {0};
    for (int i = 0; i < arms; i++) { w[i] = calloc(rounds * 2, 8); u[i] = calloc(rounds * 2, 8); k[i] = calloc(rounds * 2, 8); mf[i] = calloc(rounds * 2, 8); }
    for (int r = -1; r < rounds * 2; r++) for (int j = 0; j < arms; j++) {
        int i = (r & 1) ? arms - 1 - j : j; List fl = fls[i], un = uns[i]; char* cwd = cwds[i]; char out[4096]; snprintf(out, sizeof out, "%s/%s.%d", root, corpus, i); mkdir(root, 0755); mkdir(out, 0755);
        char** av = malloc((fl.n + un.n + 6) * sizeof *av); uint64_t t = 0; double us = 0, ks = 0, fa = 0;
        for (int q = 0; q < (each ? un.n : 1); q++) {
            int n = 0; av[n++] = (char*)bins[i]; for (int z = 0; z < fl.n; z++) av[n++] = fl.v[z];
            char o[4096]; if (each) { av[n++] = un.v[q]; } else for (int z = 0; z < un.n; z++) av[n++] = un.v[z];
            const char* wd = out; if (cwd[0]) { wd = cwd; snprintf(o, sizeof o, "%s/out.o", out); av[n++] = "-o"; av[n++] = o; } av[n] = 0;
            posix_spawn_file_actions_t fa_; posix_spawn_file_actions_init(&fa_); posix_spawn_file_actions_addchdir_np(&fa_, wd);
            pid_t pid; struct rusage ru; int st; uint64_t t0 = now(); int e = posix_spawn(&pid, bins[i], &fa_, 0, av, environ); if (e) { fprintf(stderr, "spawn %s\n", strerror(e)); return 2; }
            wait4(pid, &st, 0, &ru); t += now() - t0; posix_spawn_file_actions_destroy(&fa_);
            if (st) { fprintf(stderr, "arm %d status %x unit %s\n", i, st, each ? un.v[q] : corpus); return 1; }
            us += ru.ru_utime.tv_sec * 1e3 + ru.ru_utime.tv_usec / 1e3; ks += ru.ru_stime.tv_sec * 1e3 + ru.ru_stime.tv_usec / 1e3; fa += ru.ru_minflt; if (ru.ru_maxrss > rss[i]) rss[i] = ru.ru_maxrss;
        }
        free(av); if (r >= 0) { w[i][r] = t / 1e6; u[i][r] = us; k[i][r] = ks; mf[i][r] = fa; }
    }
    int n = rounds * 2; for (int i = 0; i < arms; i++) {
        double* q = malloc(n * 8); for (int r = 0; r < n; r++) q[r] = w[i][r] / w[0][r];
        double lo, hi; interval(q, n, &lo, &hi);
        printf("%-9s arm%d min %8.3f med %8.3f ms  user %7.2f sys %6.2f  faults %7.0f rss %6.0f KiB  ratio %.4f [%.4f, %.4f] (min/min %.4f)  %s\n", corpus, i, mn(w[i], n), med(w[i], n), med(u[i], n), med(k[i], n), med(mf[i], n), rss[i], med(q, n), lo, hi, mn(w[i], n) / mn(w[0], n), a[7 + i]);
    }
    FILE* raw = getenv("WF_RAW") ? fopen(getenv("WF_RAW"), "a") : NULL;
    if (raw) { for (int r = 0; r < n; r++) for (int i = 0; i < arms; i++) fprintf(raw, "%s %s %d %d %.6f\n", corpus, a[6], r, i, w[i][r]); fclose(raw); }
    return 0;
}
