// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Graft against the engine it is built on (docs/commands/graft.md): for one command, the time of a compile from
// scratch by the reference driver and of graft's builds in the cases a developer meets. Every timed run is a fresh
// process pinned to one CPU; the cases are interleaved round by round, so that drift lands on all of them alike.
// After every graft build the objects are compared with the reference driver's for the same sources: a difference
// stops the run.
//
//   wf_graft_bench --graft BIN --ref BIN --work DIR --name NAME [--cpu N] [--rounds R] [--batch] [--sync]
//                  [--time-ref BIN] [--extra LABEL=BIN]...
//                  [--edit LABEL=FILE=ANCHOR]... [--line-edit LABEL=FILE=ANCHOR]... [--outer-edit LABEL=FILE=ANCHOR]...
//                  -- FLAGS... -c INPUT...
//
// --ref is the driver the objects are checked against and, unless --time-ref names another, the one timed from
// scratch (RAD expands __DATE__, which only graft's driver pins, so there the check uses graft's driver with no
// cache and the timing uses the production driver). --extra times one more driver from scratch, e.g. the engine
// before a change.
//
// --sync is for graft's client and server: after every graft build the bench asks the server to finish what it put
// off (`--graft-sync`), outside the build's time, so that no build is timed while the server is recording an index
// for an earlier one. What the server put off is reported in rows of its own: the wait after the first build and
// after an edit outside every function.
//
// An edit puts a statement after the first occurrence of ANCHOR in FILE (an anchor is a line of a function body that
// ends a statement); every round uses a statement it has not used, so every build meets a change. --line-edit puts
// the statement on a line of its own, which moves every later line of the file. --outer-edit appends a comment line
// after an anchor outside any body. The edited files are restored at the end.
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <sched.h>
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

enum
{
    MAX_EDITS = 12,
    MAX_CASES = 64,
    MAX_ROUNDS = 256,
    MAX_INPUTS = 2048,
};

typedef struct Edit Edit;
struct Edit
{
    const char* label;
    const char* file;
    const char* anchor;
    int kind; // 0 statement on the anchor's line, 1 statement on a new line, 2 comment line outside bodies
    uint8_t* pristine;
    size_t pristine_n;
    size_t at; // offset right after the anchor
};

typedef struct Case Case;
struct Case
{
    char name[96];
    uint32_t n;
    double wall_us[MAX_ROUNDS];
    double cpu_us[MAX_ROUNDS];
    char mode[64];
};

static Case cases[MAX_CASES];
static uint32_t ncases;
static int pin_cpu = -1;
static const char* work;
static char dir_graft[4096];
static char dir_ref[4096];
static char dir_check[4096];
static char dir_cache[4096];
static const char* inputs[MAX_INPUTS];
static uint32_t ninputs;
static bool batch;

static Case* case_of(const char* name)
{
    Case* c = NULL;
    for (uint32_t i = 0u; i < ncases && c == NULL; i += 1u)
    {
        if (strcmp(cases[i].name, name) == 0) c = &cases[i];
    }
    if (c == NULL && ncases < MAX_CASES)
    {
        c = &cases[ncases++];
        snprintf(c->name, sizeof(c->name), "%s", name);
    }
    return c;
}

static uint8_t* read_whole(const char* path, size_t* out_n)
{
    uint8_t* p = NULL;
    const int fd = open(path, O_RDONLY);
    if (fd >= 0)
    {
        struct stat st;
        if (fstat(fd, &st) == 0)
        {
            p = (uint8_t*)malloc((size_t)st.st_size + 1u);
            size_t got = 0u;
            while (p != NULL && got < (size_t)st.st_size)
            {
                const ssize_t r = read(fd, p + got, (size_t)st.st_size - got);
                if (r <= 0) break;
                got += (size_t)r;
            }
            if (p != NULL && got != (size_t)st.st_size)
            {
                free(p);
                p = NULL;
            }
            *out_n = got;
        }
        (void)close(fd);
    }
    return p;
}

static bool write_whole(const char* path, const uint8_t* p, size_t n)
{
    bool ok = false;
    const int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0)
    {
        size_t put = 0u;
        while (put < n)
        {
            const ssize_t w = write(fd, p + put, n - put);
            if (w <= 0) break;
            put += (size_t)w;
        }
        ok = put == n;
        if (close(fd) != 0) ok = false;
    }
    return ok;
}

static bool same_file(const char* a, const char* b)
{
    size_t na = 0u;
    size_t nb = 0u;
    uint8_t* const pa = read_whole(a, &na);
    uint8_t* const pb = read_whole(b, &nb);
    const bool same = pa != NULL && pb != NULL && na == nb && memcmp(pa, pb, na) == 0;
    free(pa);
    free(pb);
    return same;
}

// Runs argv in `dir`, pinned; gives wall and CPU time of the child, and the last "graft:" line of its stderr.
static int run_timed(const char* dir, char** argv, double* wall_us, double* cpu_us, char* mode, size_t mode_cap)
{
    int pfd[2];
    if (pipe(pfd) != 0) return 255;
    struct timespec t0;
    (void)clock_gettime(CLOCK_MONOTONIC, &t0);
    // vfork: the child borrows this process's memory until it execs, so starting it costs the same however much
    // source text the bench holds.
    const pid_t pid = vfork();
    if (pid == 0)
    {
        if (pin_cpu >= 0)
        {
            cpu_set_t set;
            CPU_ZERO(&set);
            CPU_SET(pin_cpu, &set);
            (void)sched_setaffinity(0, sizeof(set), &set);
        }
        if (chdir(dir) != 0) _exit(253);
        (void)dup2(pfd[1], 2);
        (void)close(pfd[0]);
        (void)close(pfd[1]);
        execv(argv[0], argv);
        _exit(254);
    }
    (void)close(pfd[1]);
    static char err[1 << 16];
    size_t got = 0u;
    while (pid > 0)
    {
        const ssize_t r = read(pfd[0], err + got, sizeof(err) - 1u - got);
        if (r <= 0) break;
        got += (size_t)r;
        if (got + 1u >= sizeof(err)) break;
    }
    err[got] = '\0';
    (void)close(pfd[0]);
    int status = 255;
    struct rusage ru;
    memset(&ru, 0, sizeof(ru));
    int st = 0;
    if (pid > 0 && wait4(pid, &st, 0, &ru) == pid && WIFEXITED(st)) status = WEXITSTATUS(st);
    struct timespec t1;
    (void)clock_gettime(CLOCK_MONOTONIC, &t1);
    *wall_us = (double)(t1.tv_sec - t0.tv_sec) * 1e6 + (double)(t1.tv_nsec - t0.tv_nsec) / 1e3;
    *cpu_us = (double)ru.ru_utime.tv_sec * 1e6 + (double)ru.ru_utime.tv_usec + (double)ru.ru_stime.tv_sec * 1e6 + (double)ru.ru_stime.tv_usec;
    if (mode != NULL)
    {
        mode[0] = '\0';
        const char* last = NULL;
        for (const char* q = err; (q = strstr(q, "graft: ")) != NULL; q += 7) last = q;
        if (last != NULL)
        {
            size_t n = 0u;
            const char* const sp = strstr(last, " total=");
            n = sp != NULL ? (size_t)(sp - last) : strcspn(last, "\n");
            if (n >= mode_cap) n = mode_cap - 1u;
            memcpy(mode, last, n);
            mode[n] = '\0';
            // How a patch reached the object, when the line says.
            const char* const how = strstr(last, " how=");
            if (how != NULL && n + 16u < mode_cap)
            {
                const size_t hn = strcspn(how + 5, " \n");
                snprintf(mode + n, mode_cap - n, " (%.*s)", (int)(hn < 8u ? hn : 8u), how + 5);
            }
            // A batch summary: keep the counts.
            if (strncmp(last, "graft: batch", 12u) == 0)
            {
                const char* const u = strstr(last, "units=");
                const size_t m = u != NULL ? strcspn(u, "\n") : 0u;
                if (u != NULL) snprintf(mode, mode_cap, "%.*s", (int)(m < mode_cap - 1u ? m : mode_cap - 1u), u);
            }
        }
    }
    if (status != 0 || getenv("WF_GRAFT_BENCH_VERBOSE") != NULL) fprintf(stderr, "%s", err);
    return status;
}

static void object_path(char* out, size_t cap, const char* dir, const char* input)
{
    const char* const slash = strrchr(input, '/');
    const char* const base = slash != NULL ? slash + 1 : input;
    size_t blen = strlen(base);
    if (blen >= 2u && base[blen - 2u] == '.' && base[blen - 1u] == 'c') blen -= 2u;
    snprintf(out, cap, "%s/%.*s.o", dir, (int)blen, base);
}

// The graft directory's objects against a reference compile of the sources as they are now.
static bool check_objects(char** ref_argv)
{
    double w = 0.0;
    double c = 0.0;
    if (run_timed(dir_check, ref_argv, &w, &c, NULL, 0u) != 0)
    {
        fprintf(stderr, "bench: the reference compile failed\n");
        return false;
    }
    bool ok = true;
    for (uint32_t i = 0u; i < ninputs && ok; i += 1u)
    {
        char a[4400];
        char b[4400];
        object_path(a, sizeof(a), dir_graft, inputs[i]);
        object_path(b, sizeof(b), dir_check, inputs[i]);
        if (!same_file(a, b))
        {
            fprintf(stderr, "bench: MISMATCH: %s differs from the reference compile\n", a);
            ok = false;
        }
    }
    return ok;
}

static void record(const char* name, double wall_us, double cpu_us, const char* mode)
{
    Case* const c = case_of(name);
    if (c != NULL && c->n < MAX_ROUNDS)
    {
        c->wall_us[c->n] = wall_us;
        c->cpu_us[c->n] = cpu_us;
        c->n += 1u;
        if (mode != NULL && mode[0] != '\0') snprintf(c->mode, sizeof(c->mode), "%s", mode);
    }
}

static int cmp_double(const void* a, const void* b)
{
    const double x = *(const double*)a;
    const double y = *(const double*)b;
    return x < y ? -1 : (x > y ? 1 : 0);
}

static void settle(void)
{
    // Past graft's 10 ms guard: an edit a developer saves is older than that when the build starts.
    const struct timespec pause = { 0, 20000000 };
    (void)nanosleep(&pause, NULL);
}

static bool apply_edit(const Edit* e, uint32_t serial)
{
    char text[256];
    int n = 0;
    if (e->kind == 0) n = snprintf(text, sizeof(text), " { volatile int graft_bench_v = %u; (void)graft_bench_v; }", serial + 1u);
    else if (e->kind == 1) n = snprintf(text, sizeof(text), "\n { volatile int graft_bench_v = %u; (void)graft_bench_v; }", serial + 1u);
    else n = snprintf(text, sizeof(text), "\n/* graft bench %u */", serial + 1u);
    uint8_t* const buf = (uint8_t*)malloc(e->pristine_n + (size_t)n);
    bool ok = buf != NULL;
    if (ok)
    {
        memcpy(buf, e->pristine, e->at);
        memcpy(buf + e->at, text, (size_t)n);
        memcpy(buf + e->at + (size_t)n, e->pristine + e->at, e->pristine_n - e->at);
        ok = write_whole(e->file, buf, e->pristine_n + (size_t)n);
        free(buf);
    }
    return ok;
}

int main(int argc, char** argv)
{
    const char* graft = NULL;
    const char* ref = NULL;
    const char* time_ref = NULL;
    const char* extra_label[4] = { NULL, NULL, NULL, NULL };
    const char* extra_bin[4] = { NULL, NULL, NULL, NULL };
    uint32_t nextra = 0u;
    const char* name = "unit";
    bool sync = false;
    uint32_t rounds = 15u;
    static Edit edits[MAX_EDITS];
    uint32_t nedits = 0u;
    int rest = argc;
    for (int i = 1; i < argc; i += 1)
    {
        if (strcmp(argv[i], "--") == 0) { rest = i + 1; break; }
        else if (strcmp(argv[i], "--graft") == 0 && i + 1 < argc) graft = argv[++i];
        else if (strcmp(argv[i], "--ref") == 0 && i + 1 < argc) ref = argv[++i];
        else if (strcmp(argv[i], "--time-ref") == 0 && i + 1 < argc) time_ref = argv[++i];
        else if (strcmp(argv[i], "--sync") == 0) sync = true;
        else if (strcmp(argv[i], "--extra") == 0 && i + 1 < argc && nextra < 4u)
        {
            char* const spec = strdup(argv[++i]);
            char* const eq = strchr(spec, '=');
            if (eq == NULL)
            {
                fprintf(stderr, "bench: --extra is LABEL=BIN\n");
                return 2;
            }
            *eq = '\0';
            extra_label[nextra] = spec;
            extra_bin[nextra] = eq + 1;
            nextra += 1u;
        }
        else if (strcmp(argv[i], "--work") == 0 && i + 1 < argc) work = argv[++i];
        else if (strcmp(argv[i], "--name") == 0 && i + 1 < argc) name = argv[++i];
        else if (strcmp(argv[i], "--cpu") == 0 && i + 1 < argc) pin_cpu = atoi(argv[++i]);
        else if (strcmp(argv[i], "--rounds") == 0 && i + 1 < argc) rounds = (uint32_t)strtoul(argv[++i], NULL, 10);
        else if (strcmp(argv[i], "--batch") == 0) batch = true;
        else if ((strcmp(argv[i], "--edit") == 0 || strcmp(argv[i], "--line-edit") == 0 || strcmp(argv[i], "--outer-edit") == 0) && i + 1 < argc &&
                 nedits < MAX_EDITS)
        {
            Edit* const e = &edits[nedits];
            e->kind = strcmp(argv[i], "--edit") == 0 ? 0 : (strcmp(argv[i], "--line-edit") == 0 ? 1 : 2);
            char* const spec = strdup(argv[++i]);
            char* const eq1 = strchr(spec, '=');
            char* const eq2 = eq1 != NULL ? strchr(eq1 + 1, '=') : NULL;
            if (eq1 == NULL || eq2 == NULL)
            {
                fprintf(stderr, "bench: an edit is LABEL=FILE=ANCHOR\n");
                return 2;
            }
            *eq1 = '\0';
            *eq2 = '\0';
            e->label = spec;
            e->file = eq1 + 1;
            e->anchor = eq2 + 1;
            nedits += 1u;
        }
    }
    if (graft == NULL || ref == NULL || work == NULL || rest >= argc)
    {
        fprintf(stderr, "usage: wf_graft_bench --graft BIN --ref BIN --work DIR --name NAME [--cpu N] [--rounds R] [--batch] "
                        "[--edit L=FILE=ANCHOR] [--line-edit L=FILE=ANCHOR] [--outer-edit L=FILE=ANCHOR] -- FLAGS... -c INPUT...\n");
        return 2;
    }
    if (rounds > MAX_ROUNDS) rounds = MAX_ROUNDS;
    snprintf(dir_graft, sizeof(dir_graft), "%s/graft", work);
    snprintf(dir_ref, sizeof(dir_ref), "%s/ref", work);
    snprintf(dir_check, sizeof(dir_check), "%s/check", work);
    snprintf(dir_cache, sizeof(dir_cache), "%s/cache", work);
    (void)mkdir(work, 0755);
    (void)mkdir(dir_graft, 0755);
    (void)mkdir(dir_ref, 0755);
    (void)mkdir(dir_check, 0755);
    (void)mkdir(dir_cache, 0755);

    // The command: flags, then the inputs after -c. One input gets -o so that both drivers write the same name.
    const int ncmd = argc - rest;
    bool after_c = false;
    for (int i = rest; i < argc; i += 1)
    {
        if (strcmp(argv[i], "-c") == 0) after_c = true;
        else if (after_c && argv[i][0] != '-' && ninputs < MAX_INPUTS) inputs[ninputs++] = argv[i];
    }
    if (ninputs == 0u || (ninputs > 1u) != batch)
    {
        fprintf(stderr, "bench: %u inputs after -c; --batch goes with more than one\n", ninputs);
        return 2;
    }
    char single_out[64];
    snprintf(single_out, sizeof(single_out), "unit.o");
    char** const ref_argv = (char**)calloc((size_t)ncmd + 16u, sizeof(char*));
    char** const g_argv = (char**)calloc((size_t)ncmd + 16u, sizeof(char*));
    char** const gs_argv = (char**)calloc((size_t)ncmd + 16u, sizeof(char*));
    int rn = 0;
    int gn = 0;
    int sn = 0;
    ref_argv[rn++] = (char*)ref;
    g_argv[gn++] = (char*)graft;
    g_argv[gn++] = (char*)"--graft-dir";
    g_argv[gn++] = dir_cache;
    g_argv[gn++] = (char*)"--graft-stats";
    gs_argv[sn++] = (char*)graft;
    gs_argv[sn++] = (char*)"--graft-dir";
    gs_argv[sn++] = dir_cache;
    gs_argv[sn++] = (char*)"--graft-stats";
    gs_argv[sn++] = (char*)"--graft-trust-stat";
    for (int i = rest; i < argc; i += 1)
    {
        ref_argv[rn++] = argv[i];
        g_argv[gn++] = argv[i];
        gs_argv[sn++] = argv[i];
    }
    if (!batch)
    {
        ref_argv[rn++] = (char*)"-o";
        ref_argv[rn++] = single_out;
        g_argv[gn++] = (char*)"-o";
        g_argv[gn++] = single_out;
        gs_argv[sn++] = (char*)"-o";
        gs_argv[sn++] = single_out;
        // check_objects compares by input name: for one unit both write unit.o, so name the input that way.
        inputs[0] = "unit.c";
    }

    for (uint32_t e = 0u; e < nedits; e += 1u)
    {
        Edit* const ed = &edits[e];
        ed->pristine = read_whole(ed->file, &ed->pristine_n);
        const uint8_t* const at = ed->pristine != NULL ? (const uint8_t*)memmem(ed->pristine, ed->pristine_n, ed->anchor, strlen(ed->anchor)) : NULL;
        if (at == NULL)
        {
            fprintf(stderr, "bench: the anchor of %s is not in %s\n", ed->label, ed->file);
            return 2;
        }
        ed->at = (size_t)(at - ed->pristine) + strlen(ed->anchor);
    }

    // The server's put-off work, waited for: `graft --graft-dir CACHE --graft-sync`.
    char* sync_argv[5] = { (char*)graft, (char*)"--graft-dir", dir_cache, (char*)"--graft-sync", NULL };
    int rc = 0;
    uint32_t serial = 0u;
    char mode[64];
    char label[128];
    for (uint32_t round = 0u; round < rounds && rc == 0; round += 1u)
    {
        double w = 0.0;
        double c = 0.0;
        double sw = 0.0;
        double sc = 0.0;
        // From scratch, by the reference driver.
        ref_argv[0] = (char*)(time_ref != NULL ? time_ref : ref);
        if (run_timed(dir_ref, ref_argv, &w, &c, NULL, 0u) != 0) { rc = 1; break; }
        record("wavefront from scratch", w, c, "");
        for (uint32_t x = 0u; x < nextra && rc == 0; x += 1u)
        {
            ref_argv[0] = (char*)extra_bin[x];
            if (run_timed(dir_ref, ref_argv, &w, &c, NULL, 0u) != 0) rc = 1;
            else record(extra_label[x], w, c, "");
        }
        ref_argv[0] = (char*)ref;
        if (rc != 0) break;
        // Graft's first build: an empty cache.
        {
            char cmd[4300];
            snprintf(cmd, sizeof(cmd), "rm -rf '%s' && mkdir -p '%s'", dir_cache, dir_cache);
            if (system(cmd) != 0) { rc = 1; break; }
        }
        settle();
        if (run_timed(dir_graft, g_argv, &w, &c, mode, sizeof(mode)) != 0) { rc = 1; break; }
        record("graft first build", w, c, mode);
        if (sync)
        {
            // Waited for at once, before the objects are compared: the wait is then all of what the server put off.
            if (run_timed(dir_graft, sync_argv, &sw, &sc, NULL, 0u) != 0) { rc = 1; break; }
            record("server: index recorded after the first build's answer", sw, sc, "");
        }
        if (!check_objects(ref_argv)) { rc = 1; break; }
        // Nothing changed.
        if (run_timed(dir_graft, g_argv, &w, &c, mode, sizeof(mode)) != 0) { rc = 1; break; }
        record("graft nothing changed, inputs read", w, c, mode);
        if (run_timed(dir_graft, gs_argv, &w, &c, mode, sizeof(mode)) != 0) { rc = 1; break; }
        if (run_timed(dir_graft, gs_argv, &w, &c, mode, sizeof(mode)) != 0) { rc = 1; break; }
        record("graft nothing changed, stat trusted", w, c, mode);
        // Edits: each twice, since in a batch the first edit of a unit gives it an index and the second is a patch.
        for (uint32_t e = 0u; e < nedits && rc == 0; e += 1u)
        {
            const Edit* const ed = &edits[e];
            for (uint32_t pass = 0u; pass < 2u && rc == 0; pass += 1u)
            {
                if (!apply_edit(ed, serial++)) { rc = 1; break; }
                settle();
                if (run_timed(dir_graft, g_argv, &w, &c, mode, sizeof(mode)) != 0) { rc = 1; break; }
                snprintf(label, sizeof(label), "graft %s, %s", ed->label, pass == 0u ? "first edit" : "next edit");
                record(label, w, c, mode);
                if (sync)
                {
                    if (run_timed(dir_graft, sync_argv, &sw, &sc, NULL, 0u) != 0) { rc = 1; break; }
                    if (ed->kind == 2 && pass == 0u)
                    {
                        snprintf(label, sizeof(label), "server: index recorded after the answer to: %s", ed->label);
                        record(label, sw, sc, "");
                    }
                }
                if (!check_objects(ref_argv)) { rc = 1; break; }
                if (pass == 1u)
                {
                    // The same, trusting stat for everything that did not change.
                    if (!apply_edit(ed, serial++)) { rc = 1; break; }
                    settle();
                    if (run_timed(dir_graft, gs_argv, &w, &c, mode, sizeof(mode)) != 0 || !check_objects(ref_argv)) { rc = 1; break; }
                    snprintf(label, sizeof(label), "graft %s, next edit, stat trusted", ed->label);
                    record(label, w, c, mode);
                    if (sync && run_timed(dir_graft, sync_argv, &sw, &sc, NULL, 0u) != 0) { rc = 1; break; }
                }
            }
            // Back to the file as it was (another change for graft; not timed).
            if (!write_whole(ed->file, ed->pristine, ed->pristine_n)) rc = 1;
            settle();
            if (rc == 0 && (run_timed(dir_graft, g_argv, &w, &c, mode, sizeof(mode)) != 0 || !check_objects(ref_argv))) rc = 1;
            if (rc == 0 && sync && run_timed(dir_graft, sync_argv, &sw, &sc, NULL, 0u) != 0) rc = 1;
        }
    }
    for (uint32_t e = 0u; e < nedits; e += 1u)
    {
        if (edits[e].pristine != NULL) (void)write_whole(edits[e].file, edits[e].pristine, edits[e].pristine_n);
    }

    // Results: medians, with the ratio to the reference's median.
    double ref_median = 0.0;
    printf("# %s: %u rounds, cpu %d%s\n", name, rounds, pin_cpu, rc == 0 ? "" : " (STOPPED: see stderr)");
    printf("%-52s %5s %12s %12s %12s %12s %8s  %s\n", "case", "n", "median us", "min us", "max us", "cpu med us", "x", "what graft did");
    for (uint32_t i = 0u; i < ncases; i += 1u)
    {
        Case* const cs = &cases[i];
        if (cs->n == 0u) continue;
        static double sorted[MAX_ROUNDS];
        static double sorted_cpu[MAX_ROUNDS];
        memcpy(sorted, cs->wall_us, cs->n * sizeof(double));
        memcpy(sorted_cpu, cs->cpu_us, cs->n * sizeof(double));
        qsort(sorted, cs->n, sizeof(double), cmp_double);
        qsort(sorted_cpu, cs->n, sizeof(double), cmp_double);
        const double median = sorted[cs->n / 2u];
        if (i == 0u) ref_median = median;
        printf("%-52s %5u %12.1f %12.1f %12.1f %12.1f %8.2f  %s\n", cs->name, cs->n, median, sorted[0], sorted[cs->n - 1u], sorted_cpu[cs->n / 2u],
               median > 0.0 ? ref_median / median : 0.0, cs->mode);
    }
    // Every sample, for the record.
    printf("# samples (wall us per round)\n");
    for (uint32_t i = 0u; i < ncases; i += 1u)
    {
        printf("%s", cases[i].name);
        for (uint32_t k = 0u; k < cases[i].n; k += 1u) printf("\t%.1f", cases[i].wall_us[k]);
        printf("\n");
    }
    return rc;
}
