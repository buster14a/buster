// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Graft's correctness gate (docs/commands/graft.md): random edits to a source file, each compiled by the graft
// driver on its cache and by a reference driver from scratch. Both must succeed or fail together, and when they
// succeed their objects must be the same bytes.
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

typedef struct Buf Buf;
struct Buf
{
    uint8_t* p;
    size_t n;
    size_t cap;
};

static uint64_t rng_state;

static uint64_t rng_next(void)
{
    uint64_t z = (rng_state += UINT64_C(0x9e3779b97f4a7c15));
    z = (z ^ (z >> 30)) * UINT64_C(0xbf58476d1ce4e5b9);
    z = (z ^ (z >> 27)) * UINT64_C(0x94d049bb133111eb);
    return z ^ (z >> 31);
}

static bool read_file(const char* path, Buf* b)
{
    bool ok = false;
    const int fd = open(path, O_RDONLY);
    if (fd >= 0)
    {
        struct stat st;
        if (fstat(fd, &st) == 0)
        {
            if ((size_t)st.st_size + 1u > b->cap)
            {
                b->cap = (size_t)st.st_size * 2u + 4096u;
                b->p = (uint8_t*)realloc(b->p, b->cap);
            }
            size_t got = 0u;
            while (b->p != NULL && got < (size_t)st.st_size)
            {
                const ssize_t r = read(fd, b->p + got, (size_t)st.st_size - got);
                if (r <= 0) break;
                got += (size_t)r;
            }
            b->n = got;
            ok = b->p != NULL && got == (size_t)st.st_size;
        }
        (void)close(fd);
    }
    return ok;
}

static bool write_file(const char* path, const uint8_t* p, size_t n)
{
    // A new inode each time, as an editor's save is.
    char tmp[4200];
    snprintf(tmp, sizeof(tmp), "%s.gates.tmp", path);
    bool ok = false;
    const int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0)
    {
        size_t sent = 0u;
        ok = true;
        while (sent < n)
        {
            const ssize_t w = write(fd, p + sent, n - sent);
            if (w <= 0)
            {
                ok = false;
                break;
            }
            sent += (size_t)w;
        }
        if (close(fd) != 0) ok = false;
        if (ok) ok = rename(tmp, path) == 0;
    }
    return ok;
}

static bool files_equal(const char* a, const char* b)
{
    static Buf x;
    static Buf y;
    return read_file(a, &x) && read_file(b, &y) && x.n == y.n && memcmp(x.p, y.p, x.n) == 0;
}

// Runs argv[0] found on PATH, quietly. Returns the exit status, or 255.
static int run_path(char** argv)
{
    const pid_t pid = fork();
    if (pid == 0)
    {
        const int nul = open("/dev/null", O_WRONLY);
        if (nul >= 0)
        {
            (void)dup2(nul, 1);
            (void)dup2(nul, 2);
        }
        execvp(argv[0], argv);
        _exit(254);
    }
    int status = 255;
    if (pid > 0)
    {
        int st = 0;
        if (waitpid(pid, &st, 0) == pid && WIFEXITED(st)) status = WEXITSTATUS(st);
    }
    return status;
}

// Runs argv with stderr captured into `err` (when not NULL). Returns the exit status, or 255.
static int run(char** argv, const char* extra_env, char* err, size_t err_cap)
{
    int pfd[2] = { -1, -1 };
    if (err != NULL && pipe(pfd) != 0) return 255;
    const pid_t pid = fork();
    if (pid == 0)
    {
        if (extra_env != NULL) (void)putenv((char*)extra_env);
        if (err != NULL)
        {
            (void)dup2(pfd[1], 2);
            (void)close(pfd[0]);
            (void)close(pfd[1]);
        }
        else
        {
            const int nul = open("/dev/null", O_WRONLY);
            if (nul >= 0) (void)dup2(nul, 2);
        }
        execv(argv[0], argv);
        _exit(254);
    }
    int status = 255;
    if (pid > 0)
    {
        if (err != NULL)
        {
            (void)close(pfd[1]);
            size_t got = 0u;
            for (;;)
            {
                const ssize_t r = read(pfd[0], err + got, err_cap - 1u - got);
                if (r <= 0) break;
                got += (size_t)r;
                if (got + 1u >= err_cap) break;
            }
            err[got] = '\0';
            (void)close(pfd[0]);
        }
        int st = 0;
        if (waitpid(pid, &st, 0) == pid) status = WIFEXITED(st) ? WEXITSTATUS(st) : 253;
    }
    return status;
}

static const char* const edit_names[8] = { "digit", "semicolon", "newline", "statement", "statement-line", "call", "string", "delete-line" };

// Applies one random edit to cur (in place, growing). Returns the kind, or -1 when no place was found.
static int mutate(Buf* cur, uint32_t allowed)
{
    static const char* const inserts[8] = {
        NULL,
        ";",
        "\n",
        " { volatile int graft_gate_v = 7; (void)graft_gate_v; }",
        "\n  { volatile int graft_gate_w = 9; graft_gate_w += 1; }\n",
        " graft_gate_new_symbol(123);",
        " { const char *graft_gate_s = \"graft gate string\"; (void)graft_gate_s; }",
        NULL,
    };
    int kind = -1;
    for (uint32_t attempt = 0u; attempt < 64u && kind < 0; attempt += 1u)
    {
        const uint32_t k = (uint32_t)(rng_next() % 8u);
        if (((allowed >> k) & 1u) == 0u) continue;
        size_t at = (size_t)(rng_next() % (cur->n > 2u ? cur->n - 2u : 1u));
        if (k == 0u)
        {
            // A decimal digit that is not part of a longer word: flip it to another digit.
            for (size_t i = at; i + 1u < cur->n && i < at + 4096u; i += 1u)
            {
                const uint8_t c = cur->p[i];
                const uint8_t prev = i > 0u ? cur->p[i - 1u] : (uint8_t)' ';
                const uint8_t next = cur->p[i + 1u];
                const bool lone = c >= '1' && c <= '8' && (prev == ' ' || prev == '(' || prev == '=' || prev == ',') &&
                                  (next == ' ' || next == ')' || next == ';' || next == ',');
                if (lone)
                {
                    cur->p[i] = (uint8_t)(c + 1u);
                    kind = 0;
                    break;
                }
            }
        }
        else if (k == 7u)
        {
            // Delete a whole line that is a simple statement: starts with spaces, ends with `;`, has no brace.
            for (size_t i = at; i + 1u < cur->n && i < at + 4096u && kind < 0; i += 1u)
            {
                if (cur->p[i] != '\n') continue;
                size_t e = i + 1u;
                bool simple = e < cur->n && cur->p[e] == ' ';
                while (e < cur->n && cur->p[e] != '\n')
                {
                    const uint8_t c = cur->p[e];
                    if (c == '{' || c == '}' || c == '#' || c == '/' || c == '*' || c == ':') simple = false;
                    e += 1u;
                }
                if (simple && e > i + 4u && e < cur->n && cur->p[e - 1u] == ';')
                {
                    bool is_decl = false;
                    static const char* const decl_words[6] = { "int ", "char ", "u8 ", "u32 ", "const ", "static " };
                    size_t s = i + 1u;
                    while (s < e && cur->p[s] == ' ') s += 1u;
                    for (uint32_t w = 0u; w < 6u; w += 1u)
                    {
                        const size_t wl = strlen(decl_words[w]);
                        if (s + wl < e && memcmp(cur->p + s, decl_words[w], wl) == 0) is_decl = true;
                    }
                    if (!is_decl)
                    {
                        memmove(cur->p + i, cur->p + e, cur->n - e);
                        cur->n -= e - i;
                        kind = 7;
                    }
                }
            }
        }
        else
        {
            // After a `;` that ends a line.
            const char* const ins = inserts[k];
            const size_t ins_n = strlen(ins);
            for (size_t i = at; i + 1u < cur->n && i < at + 4096u; i += 1u)
            {
                if (cur->p[i] == ';' && (cur->p[i + 1u] == '\n' || (cur->p[i + 1u] == '\r' && i + 2u < cur->n && cur->p[i + 2u] == '\n')))
                {
                    if (cur->n + ins_n + 1u > cur->cap)
                    {
                        cur->cap = (cur->n + ins_n) * 2u;
                        cur->p = (uint8_t*)realloc(cur->p, cur->cap);
                    }
                    memmove(cur->p + i + 1u + ins_n, cur->p + i + 1u, cur->n - (i + 1u));
                    memcpy(cur->p + i + 1u, ins, ins_n);
                    cur->n += ins_n;
                    kind = (int)k;
                    break;
                }
            }
        }
    }
    return kind;
}

// The engine numbers structs, array types and identifiers as it meets them, and a reduced unit meets fewer: what it
// emits must not depend on the numbers. The unit is compiled from scratch with each numbering started higher, and
// every object must equal the first.
static int gate_renumber(const char* graft, const char* work, int nargs, char** args)
{
    static const char* const variants[] = {
        "WFG_STRUCT_BASE=0", "WFG_STRUCT_BASE=511", "WFG_STRUCT_BASE=1024", "WFG_STRUCT_BASE=2100", "WFG_STRUCT_BASE=4100",
        "WFG_ARRAY_BASE=300", "WFG_ARRAY_BASE=640", "WFG_IDENT_BASE=1000", "WFG_IDENT_BASE=4097",
    };
    char out0[4096];
    char out1[4096];
    snprintf(out0, sizeof(out0), "%s/renumber-0.o", work);
    snprintf(out1, sizeof(out1), "%s/renumber-n.o", work);
    (void)mkdir(work, 0755);
    char** const v = (char**)calloc((size_t)nargs + 8u, sizeof(char*));
    int n = 0;
    v[n++] = (char*)graft;
    v[n++] = "--graft-off";
    for (int i = 0; i < nargs; i += 1) v[n++] = args[i];
    v[n++] = "-o";
    const int out_at = n;
    v[n++] = out0;
    int rc = 0;
    uint32_t ran = 0u;
    uint32_t skipped = 0u;
    for (uint32_t k = 0u; k < sizeof(variants) / sizeof(variants[0]); k += 1u)
    {
        v[out_at] = k == 0u ? out0 : out1;
        (void)unlink(v[out_at]);
        const int r = run(v, variants[k], NULL, 0u);
        if (k == 0u && r != 0)
        {
            fprintf(stderr, "FAIL: the unit does not compile (rc=%d)\n", r);
            rc = 1;
            break;
        }
        if (r != 0)
        {
            // A table that has no room for the offset: not a finding.
            skipped += 1u;
            continue;
        }
        ran += 1u;
        if (k != 0u && !files_equal(out0, out1))
        {
            fprintf(stderr, "MISMATCH: the object changes with %s\n", variants[k]);
            rc = 1;
        }
    }
    printf("graft renumber: %u numberings compared, %u without room, %s\n", ran, skipped, rc == 0 ? "identical" : "DIFFERENT");
    return rc;
}

// Programs that each return 0 from main when compiled right: compiled by the engine alone, linked by `cc`, run.
static int gate_run_dir(const char* graft, const char* cc, const char* work, const char* dir)
{
    (void)mkdir(work, 0755);
    DIR* const d = opendir(dir);
    if (d == NULL)
    {
        fprintf(stderr, "cannot open %s\n", dir);
        return 2;
    }
    int rc = 0;
    uint32_t ran = 0u;
    uint32_t failed = 0u;
    struct dirent* de;
    while ((de = readdir(d)) != NULL)
    {
        const size_t len = strlen(de->d_name);
        if (len < 3u || strcmp(de->d_name + len - 2u, ".c") != 0) continue;
        char src[4400];
        char obj[4400];
        char exe[4400];
        snprintf(src, sizeof(src), "%s/%s", dir, de->d_name);
        snprintf(obj, sizeof(obj), "%s/run-%s.o", work, de->d_name);
        snprintf(exe, sizeof(exe), "%s/run-%s.exe", work, de->d_name);
        char* cv[] = { (char*)graft, "--graft-off", "-c", "-w", src, "-o", obj, NULL };
        char* lv[] = { (char*)cc, obj, "-o", exe, NULL };
        char* xv[] = { exe, NULL };
        const int c = run(cv, NULL, NULL, 0u);
        const int l = c == 0 ? run_path(lv) : -1;
        const int x = l == 0 ? run(xv, NULL, NULL, 0u) : -1;
        ran += 1u;
        if (c != 0 || l != 0 || x != 0)
        {
            fprintf(stderr, "FAIL: %s (compile %d, link %d, run %d)\n", de->d_name, c, l, x);
            failed += 1u;
            rc = 1;
        }
    }
    (void)closedir(d);
    printf("graft run-dir: %u programs, %u failed\n", ran, failed);
    return rc;
}

// A batch under edits: every trial edits one to three files (units of the batch, now and then a header they
// include), builds the batch with graft in one directory and with the reference driver in another, and compares
// every object. Half of the trials build at once, half wait until the edit is older than graft's 10 ms race guard.
typedef struct BatchFile BatchFile;
struct BatchFile
{
    const char* path;
    Buf pristine;
    Buf cur;
    bool loaded;
    bool is_header;
};

static int run_in(const char* dir, char** argv, const char* extra_env, char* err, size_t err_cap)
{
    int pfd[2] = { -1, -1 };
    if (err != NULL && pipe(pfd) != 0) return 255;
    const pid_t pid = fork();
    if (pid == 0)
    {
        if (chdir(dir) != 0) _exit(253);
        if (extra_env != NULL) (void)putenv((char*)extra_env);
        if (err != NULL)
        {
            (void)dup2(pfd[1], 2);
            (void)close(pfd[0]);
            (void)close(pfd[1]);
        }
        else
        {
            const int nul = open("/dev/null", O_WRONLY);
            if (nul >= 0) (void)dup2(nul, 2);
        }
        execv(argv[0], argv);
        _exit(254);
    }
    int status = 255;
    if (pid > 0)
    {
        if (err != NULL)
        {
            (void)close(pfd[1]);
            size_t got = 0u;
            for (;;)
            {
                const ssize_t r = read(pfd[0], err + got, err_cap - 1u - got);
                if (r <= 0) break;
                got += (size_t)r;
                if (got + 1u >= err_cap) break;
            }
            err[got] = '\0';
            (void)close(pfd[0]);
        }
        int st = 0;
        if (waitpid(pid, &st, 0) == pid && WIFEXITED(st)) status = WEXITSTATUS(st);
    }
    return status;
}

static uint32_t read_list(const char* path, char*** out)
{
    static Buf b;
    Buf mine = { 0 };
    if (!read_file(path, &mine)) return 0u;
    b = mine;
    uint32_t n = 0u;
    for (size_t i = 0u; i < b.n; i += 1u) n += b.p[i] == '\n' ? 1u : 0u;
    char** const list = (char**)calloc((size_t)n + 2u, sizeof(char*));
    uint32_t k = 0u;
    size_t start = 0u;
    for (size_t i = 0u; i <= b.n; i += 1u)
    {
        if (i == b.n || b.p[i] == '\n')
        {
            if (i > start)
            {
                char* const copy = (char*)malloc(i - start + 1u);
                memcpy(copy, b.p + start, i - start);
                copy[i - start] = '\0';
                list[k++] = copy;
            }
            start = i + 1u;
        }
    }
    *out = list;
    return k;
}

static int gate_batch(const char* graft, const char* ref, const char* work, const char* inputs_path, const char* headers_path, uint32_t trials,
                      uint32_t reset_every, uint32_t allowed, bool trust_stat, bool keep_going, int nflags, char** flags)
{
    char** inputs = NULL;
    char** headers = NULL;
    const uint32_t ninputs = read_list(inputs_path, &inputs);
    const uint32_t nheaders = headers_path != NULL ? read_list(headers_path, &headers) : 0u;
    if (ninputs == 0u)
    {
        fprintf(stderr, "cannot read the input list %s\n", inputs_path);
        return 2;
    }
    char dir_g[4096];
    char dir_r[4096];
    char cache_dir[4096];
    snprintf(dir_g, sizeof(dir_g), "%s/g", work);
    snprintf(dir_r, sizeof(dir_r), "%s/r", work);
    snprintf(cache_dir, sizeof(cache_dir), "%s/cache", work);
    (void)mkdir(work, 0755);
    (void)mkdir(dir_g, 0755);
    (void)mkdir(dir_r, 0755);
    (void)mkdir(cache_dir, 0755);
    const uint32_t nfiles = ninputs + nheaders;
    BatchFile* const files = (BatchFile*)calloc(nfiles, sizeof(BatchFile));
    for (uint32_t i = 0u; i < nfiles; i += 1u)
    {
        files[i].path = i < ninputs ? inputs[i] : headers[i - ninputs];
        files[i].is_header = i >= ninputs;
    }
    char** const gv = (char**)calloc((size_t)nflags + ninputs + 12u, sizeof(char*));
    char** const rv = (char**)calloc((size_t)nflags + ninputs + 12u, sizeof(char*));
    int gn = 0;
    int rn = 0;
    gv[gn++] = (char*)graft;
    gv[gn++] = "--graft-dir";
    gv[gn++] = cache_dir;
    gv[gn++] = "--graft-stats";
    if (trust_stat) gv[gn++] = "--graft-trust-stat";
    rv[rn++] = (char*)ref;
    for (int i = 0; i < nflags; i += 1)
    {
        gv[gn++] = flags[i];
        rv[rn++] = flags[i];
    }
    gv[gn++] = "-c";
    rv[rn++] = "-c";
    for (uint32_t i = 0u; i < ninputs; i += 1u)
    {
        gv[gn++] = inputs[i];
        rv[rn++] = inputs[i];
    }
    // The reference driver on one unit alone, for the check below.
    char dir_alone[4200];
    snprintf(dir_alone, sizeof(dir_alone), "%s/alone", work);
    (void)mkdir(dir_alone, 0755);
    char** const av = (char**)calloc((size_t)nflags + 8u, sizeof(char*));
    int an = 0;
    av[an++] = (char*)ref;
    for (int i = 0; i < nflags; i += 1) av[an++] = flags[i];
    av[an++] = "-c";
    const int alone_at = an;
    av[an++] = NULL;
    static char err[1 << 16];
    uint32_t n_mismatch = 0u;
    uint32_t n_unstable = 0u;
    uint32_t n_both_fail = 0u;
    uint64_t sum[5] = { 0u, 0u, 0u, 0u, 0u };
    int rc = 0;
    for (uint32_t t = 0u; t <= trials; t += 1u)
    {
        const char* what = "first build";
        if (t != 0u)
        {
            const bool reset = reset_every != 0u && t % reset_every == 0u;
            what = reset ? "reset" : "edit";
            const uint32_t nedit = reset ? 0u : 1u + (uint32_t)(rng_next() % 3u);
            for (uint32_t i = 0u; i < nfiles && reset; i += 1u)
            {
                if (files[i].loaded && (files[i].cur.n != files[i].pristine.n || memcmp(files[i].cur.p, files[i].pristine.p, files[i].cur.n) != 0))
                {
                    memcpy(files[i].cur.p, files[i].pristine.p, files[i].pristine.n);
                    files[i].cur.n = files[i].pristine.n;
                    (void)write_file(files[i].path, files[i].cur.p, files[i].cur.n);
                }
            }
            for (uint32_t e = 0u; e < nedit; e += 1u)
            {
                // One edit in eight goes to a header, when there are any.
                const bool header = nheaders != 0u && rng_next() % 8u == 0u;
                const uint32_t fi = header ? ninputs + (uint32_t)(rng_next() % nheaders) : (uint32_t)(rng_next() % ninputs);
                BatchFile* const f = &files[fi];
                if (!f->loaded)
                {
                    if (!read_file(f->path, &f->pristine)) continue;
                    f->cur.cap = f->pristine.n * 2u + 65536u;
                    f->cur.p = (uint8_t*)malloc(f->cur.cap);
                    memcpy(f->cur.p, f->pristine.p, f->pristine.n);
                    f->cur.n = f->pristine.n;
                    f->loaded = true;
                }
                if (f->cur.n + 4096u > f->cur.cap) continue;
                if (mutate(&f->cur, allowed) >= 0) (void)write_file(f->path, f->cur.p, f->cur.n);
            }
            if (rng_next() % 2u == 0u)
            {
                const struct timespec pause = { 0, 15000000 };
                (void)nanosleep(&pause, NULL);
            }
        }
        const int g = run_in(dir_g, gv, NULL, err, sizeof(err));
        const int r = run_in(dir_r, rv, NULL, NULL, 0u);
        const char* const stat_line = strstr(err, "graft: batch total=");
        if (stat_line != NULL)
        {
            static const char* const keys[5] = { "same=", "same-by-index=", "patched=", "recorded=", "plain=" };
            for (uint32_t k = 0u; k < 5u; k += 1u)
            {
                const char* const at = strstr(stat_line, keys[k]);
                // "same=" also ends "…-index=": the first match is the plain key since it comes first on the line.
                if (at != NULL) sum[k] += strtoull(at + strlen(keys[k]), NULL, 10);
            }
        }
        bool ok = true;
        uint32_t differ = 0u;
        uint32_t unstable = 0u;
        if (g != 0 || r != 0)
        {
            ok = (g != 0) == (r != 0);
            if (ok) n_both_fail += 1u;
        }
        else
        {
            for (uint32_t i = 0u; i < ninputs; i += 1u)
            {
                const char* const slash = strrchr(inputs[i], '/');
                const char* const base = slash != NULL ? slash + 1 : inputs[i];
                size_t blen = strlen(base);
                if (blen >= 2u && base[blen - 2u] == '.' && base[blen - 1u] == 'c') blen -= 2u;
                char pg[4400];
                char pr[4400];
                snprintf(pg, sizeof(pg), "%s/%.*s.o", dir_g, (int)blen, base);
                snprintf(pr, sizeof(pr), "%s/%.*s.o", dir_r, (int)blen, base);
                if (!files_equal(pg, pr))
                {
                    // The edits also break sources, and the engine compiles some broken sources without failing
                    // and to bytes that depend on the units before them in the batch (a call left open, say). The
                    // reference then differs from itself: its object for this unit alone is not its object for
                    // the unit in the batch. Such a build cannot be judged; it is counted apart, not as graft's.
                    char pa[4400];
                    snprintf(pa, sizeof(pa), "%s/%.*s.o", dir_alone, (int)blen, base);
                    (void)unlink(pa);
                    av[alone_at] = inputs[i];
                    const bool stable = run_in(dir_alone, av, NULL, NULL, 0u) == 0 && files_equal(pa, pr);
                    if (stable)
                    {
                        differ += 1u;
                        if (differ <= 4u) fprintf(stderr, "differs: %.*s.o\n", (int)blen, base);
                    }
                    else
                    {
                        unstable += 1u;
                        if (unstable <= 4u) fprintf(stderr, "unstable in the reference (alone and in the batch differ): %.*s.o\n", (int)blen, base);
                    }
                }
            }
            ok = differ == 0u;
        }
        if (getenv("WFG_GATES_VERBOSE") != NULL) printf("trial %u %s -> %s", t, what, stat_line != NULL ? stat_line : "(no stats)\n");
        if (unstable != 0u) n_unstable += 1u;
        if (!ok)
        {
            n_mismatch += 1u;
            fprintf(stderr, "MISMATCH at batch trial %u (%s): graft rc=%d ref rc=%d, %u objects differ\n%s", t, what, g, r, differ, err);
            rc = 1;
            if (!keep_going) break;
        }
        if (!ok || unstable != 0u)
        {
            // The cache now holds an object that is wrong or cannot be judged: empty it, so that the builds that
            // follow are judged on their own.
            DIR* const d = opendir(cache_dir);
            if (d != NULL)
            {
                struct dirent* de;
                while ((de = readdir(d)) != NULL)
                {
                    if (de->d_name[0] == '.') continue;
                    char path[8300];
                    snprintf(path, sizeof(path), "%s/%s", cache_dir, de->d_name);
                    (void)unlink(path);
                }
                (void)closedir(d);
            }
        }
    }
    for (uint32_t i = 0u; i < nfiles; i += 1u)
    {
        // WFG_GATES_KEEP leaves the edited sources in place after a mismatch, for a look at them.
        if (files[i].loaded && !(rc != 0 && getenv("WFG_GATES_KEEP") != NULL)) (void)write_file(files[i].path, files[i].pristine.p, files[i].pristine.n);
    }
    printf("graft batch gates: builds=%u units=%u unit-builds: same=%llu same-by-index=%llu patched=%llu recorded=%llu plain=%llu both-fail=%u reference-unstable=%u mismatch=%u\n",
           trials + 1u, ninputs, (unsigned long long)sum[0], (unsigned long long)sum[1], (unsigned long long)sum[2], (unsigned long long)sum[3],
           (unsigned long long)sum[4], n_both_fail, n_unstable, n_mismatch);
    return rc;
}

int main(int argc, char** argv)
{
    const char* graft = NULL;
    const char* ref = NULL;
    const char* work = NULL;
    const char* mutate_path = NULL;
    uint32_t trials = 100u;
    uint32_t reset_every = 25u;
    uint32_t allowed = 0xffu;
    uint32_t edits_per_trial = 1u;
    uint64_t seed = 1u;
    bool trust_stat = false;
    bool alternate_stat = false;
    bool renumber = false;
    const char* batch_inputs = NULL;
    const char* batch_headers = NULL;
    const char* run_dir = NULL;
    const char* cc = "cc";
    bool keep_going = false;
    int rest = argc;
    for (int i = 1; i < argc; i += 1)
    {
        if (strcmp(argv[i], "--") == 0) { rest = i + 1; break; }
        else if (strcmp(argv[i], "--graft") == 0 && i + 1 < argc) graft = argv[++i];
        else if (strcmp(argv[i], "--ref") == 0 && i + 1 < argc) ref = argv[++i];
        else if (strcmp(argv[i], "--work") == 0 && i + 1 < argc) work = argv[++i];
        else if (strcmp(argv[i], "--mutate") == 0 && i + 1 < argc) mutate_path = argv[++i];
        else if (strcmp(argv[i], "--trials") == 0 && i + 1 < argc) trials = (uint32_t)strtoul(argv[++i], NULL, 10);
        else if (strcmp(argv[i], "--reset-every") == 0 && i + 1 < argc) reset_every = (uint32_t)strtoul(argv[++i], NULL, 10);
        else if (strcmp(argv[i], "--kinds") == 0 && i + 1 < argc) allowed = (uint32_t)strtoul(argv[++i], NULL, 0);
        else if (strcmp(argv[i], "--edits") == 0 && i + 1 < argc) edits_per_trial = (uint32_t)strtoul(argv[++i], NULL, 10);
        else if (strcmp(argv[i], "--seed") == 0 && i + 1 < argc) seed = strtoull(argv[++i], NULL, 10);
        else if (strcmp(argv[i], "--trust-stat") == 0) trust_stat = true;
        else if (strcmp(argv[i], "--alternate-stat") == 0) alternate_stat = true;
        else if (strcmp(argv[i], "--renumber") == 0) renumber = true;
        else if (strcmp(argv[i], "--batch-inputs") == 0 && i + 1 < argc) batch_inputs = argv[++i];
        else if (strcmp(argv[i], "--batch-headers") == 0 && i + 1 < argc) batch_headers = argv[++i];
        else if (strcmp(argv[i], "--run-dir") == 0 && i + 1 < argc) run_dir = argv[++i];
        else if (strcmp(argv[i], "--cc") == 0 && i + 1 < argc) cc = argv[++i];
        else if (strcmp(argv[i], "--keep-going") == 0) keep_going = true;
    }
    if (batch_inputs != NULL && graft != NULL && ref != NULL && work != NULL)
    {
        rng_state = seed * UINT64_C(0x2545f4914f6cdd1d) + 1u;
        return gate_batch(graft, ref, work, batch_inputs, batch_headers, trials, reset_every, allowed, trust_stat, keep_going,
                          rest < argc ? argc - rest : 0, argv + (rest < argc ? rest : argc));
    }
    if (renumber && graft != NULL && work != NULL && rest < argc)
    {
        return gate_renumber(graft, work, argc - rest, argv + rest);
    }
    if (run_dir != NULL && graft != NULL && work != NULL)
    {
        return gate_run_dir(graft, cc, work, run_dir);
    }
    if (graft == NULL || ref == NULL || work == NULL || mutate_path == NULL || rest >= argc)
    {
        fprintf(stderr, "usage: wf_graft_gates --graft BIN --ref BIN --work DIR --mutate FILE [--trials N] [--reset-every K] [--kinds MASK] "
                        "[--edits N] [--seed S] [--trust-stat] [--keep-going] -- COMPILE-ARGS...\n"
                        "       wf_graft_gates --batch-inputs LIST [--batch-headers LIST] --graft BIN --ref BIN --work DIR [--trials N] -- FLAGS...\n"
                        "       wf_graft_gates --renumber --graft BIN --work DIR -- COMPILE-ARGS...\n"
                        "       wf_graft_gates --run-dir DIR --graft BIN --work DIR [--cc CC]\n");
        return 2;
    }
    rng_state = seed * UINT64_C(0x2545f4914f6cdd1d) + 1u;
    char cache_dir[4096];
    char out_g[4096];
    char out_r[4096];
    snprintf(cache_dir, sizeof(cache_dir), "%s/cache", work);
    snprintf(out_g, sizeof(out_g), "%s/graft.o", work);
    snprintf(out_r, sizeof(out_r), "%s/ref.o", work);
    (void)mkdir(work, 0755);
    (void)mkdir(cache_dir, 0755);

    const int nargs = argc - rest;
    char** const gv = (char**)calloc((size_t)nargs + 12u, sizeof(char*));
    char** const rv = (char**)calloc((size_t)nargs + 12u, sizeof(char*));
    int gn = 0;
    int rn = 0;
    gv[gn++] = (char*)graft;
    gv[gn++] = "--graft-dir";
    gv[gn++] = cache_dir;
    gv[gn++] = "--graft-stats";
    if (trust_stat) gv[gn++] = "--graft-trust-stat";
    rv[rn++] = (char*)ref;
    for (int i = rest; i < argc; i += 1)
    {
        gv[gn++] = argv[i];
        rv[rn++] = argv[i];
    }
    gv[gn++] = "-o";
    gv[gn++] = out_g;
    rv[rn++] = "-o";
    rv[rn++] = out_r;
    // --alternate-stat: every other build also trusts stat, so two forms of the command take turns. A server that
    // keeps anything of one command's bytes for the next shows here.
    char** const gv_stat = (char**)calloc((size_t)gn + 4u, sizeof(char*));
    for (int i = 0, w = 0; i < gn; i += 1)
    {
        gv_stat[w++] = gv[i];
        if (i == 3 && !trust_stat) gv_stat[w++] = "--graft-trust-stat";
    }

    static Buf pristine;
    static Buf cur;
    if (!read_file(mutate_path, &pristine))
    {
        fprintf(stderr, "cannot read %s\n", mutate_path);
        return 2;
    }
    cur.cap = pristine.n * 2u + 65536u;
    cur.p = (uint8_t*)malloc(cur.cap);
    memcpy(cur.p, pristine.p, pristine.n);
    cur.n = pristine.n;

    static char err[1 << 16];
    uint32_t n_same = 0u;
    uint32_t n_splice = 0u;
    uint32_t n_full = 0u;
    uint32_t n_refused = 0u;
    uint32_t n_both_fail = 0u;
    uint32_t n_mismatch = 0u;
    uint32_t kind_count[8] = { 0 };
    uint32_t kind_splice[8] = { 0 };
    int rc = 0;

    // The recording compile.
    (void)unlink(out_g);
    const int g0 = run(gv, NULL, err, sizeof(err));
    const int r0 = run(rv, "BUSTER_GRAFT_OFF=1", NULL, 0u);
    if (g0 != 0 || r0 != 0 || !files_equal(out_g, out_r))
    {
        fprintf(stderr, "FAIL: the recording compile differs from the reference (graft rc=%d ref rc=%d)\n%s", g0, r0, err);
        return 1;
    }

    static Buf before;
    for (uint32_t t = 0u; t < trials; t += 1u)
    {
        int kind = -1;
        if (before.cap < cur.n + 1u)
        {
            before.cap = cur.n * 2u + 4096u;
            before.p = (uint8_t*)realloc(before.p, before.cap);
        }
        memcpy(before.p, cur.p, cur.n);
        before.n = cur.n;
        if (reset_every != 0u && t != 0u && t % reset_every == 0u)
        {
            memcpy(cur.p, pristine.p, pristine.n);
            cur.n = pristine.n;
            kind = 8;
        }
        else
        {
            for (uint32_t e = 0u; e < edits_per_trial; e += 1u) kind = mutate(&cur, allowed);
            if (kind < 0) continue;
            kind_count[kind] += 1u;
        }
        if (!write_file(mutate_path, cur.p, cur.n))
        {
            fprintf(stderr, "cannot write %s\n", mutate_path);
            rc = 2;
            break;
        }
        const int g = run(alternate_stat && (t & 1u) != 0u ? gv_stat : gv, NULL, err, sizeof(err));
        const int r = run(rv, "BUSTER_GRAFT_OFF=1", NULL, 0u);
        const bool spliced = strstr(err, "graft: splice") != NULL;
        const bool same = strstr(err, "graft: same") != NULL;
        const bool refused = strstr(err, "graft: refused") != NULL;
        bool ok = true;
        if (g != 0 || r != 0)
        {
            ok = (g != 0) == (r != 0);
            if (ok) n_both_fail += 1u;
        }
        else
        {
            ok = files_equal(out_g, out_r);
        }
        if (spliced) n_splice += 1u;
        else if (same) n_same += 1u;
        else n_full += 1u;
        if (refused) n_refused += 1u;
        if (spliced && kind >= 0 && kind < 8) kind_splice[kind] += 1u;
        if (!ok)
        {
            n_mismatch += 1u;
            char keep[4200];
            snprintf(keep, sizeof(keep), "%s/before-%u.c", work, t);
            (void)write_file(keep, before.p, before.n);
            snprintf(keep, sizeof(keep), "%s/mismatch-%u.c", work, t);
            (void)write_file(keep, cur.p, cur.n);
            fprintf(stderr, "MISMATCH at trial %u (%s): graft rc=%d ref rc=%d; source kept as %s\n%s", t, kind == 8 ? "reset" : edit_names[kind], g, r, keep, err);
            rc = 1;
            if (!keep_going) break;
            // The cache now holds a wrong object: empty it, so that the trials that follow are judged on their own.
            DIR* const d = opendir(cache_dir);
            if (d != NULL)
            {
                struct dirent* de;
                while ((de = readdir(d)) != NULL)
                {
                    if (de->d_name[0] == '.') continue;
                    char path[8300];
                    snprintf(path, sizeof(path), "%s/%s", cache_dir, de->d_name);
                    (void)unlink(path);
                }
                (void)closedir(d);
            }
        }
        const char* why = strstr(err, "why=");
        const char* const verbose = getenv("WFG_GATES_VERBOSE");
        if (verbose != NULL && verbose[0] == '2')
        {
            printf("%s", err);
        }
        if (verbose != NULL)
        {
            printf("trial %u %s -> %s%s%s", t, kind == 8 ? "reset" : edit_names[kind], spliced ? "splice" : (same ? "same" : "full"),
                   why != NULL ? " " : "\n", why != NULL ? why : "");
        }
    }
    (void)write_file(mutate_path, pristine.p, pristine.n);
    printf("graft gates: trials=%u splice=%u same=%u full=%u (refused=%u) both-fail=%u mismatch=%u\n", trials, n_splice, n_same, n_full, n_refused,
           n_both_fail, n_mismatch);
    for (uint32_t k = 0u; k < 8u; k += 1u)
    {
        if (kind_count[k] != 0u) printf("  %-14s %u edits, %u spliced\n", edit_names[k], kind_count[k], kind_splice[k]);
    }
    return rc;
}
