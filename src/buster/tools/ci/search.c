// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2027 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Version-0 hosted search coordinator, deduplicating issue reporter and operational cohort evaluator (#5715, G1).
//
//   search host
//   search plan   [--repo OWNER/REPO] [--branch NAME] [--revision SHA] [--run-id N] [--attempt N]
//                 [--guaranteed N] [--spare N] [--budget S] [--seed N] [--modes FILE] [--known FILE]
//                 [--queue-count N] [--api-base URL] [--out-matrix FILE] [--out-tsv FILE] [--github-output FILE]
//   search run    --seed N --out-dir DIR [--slot N] [--budget S] [--modes FILE] [--known FILE]
//                 [--host auto|v3|vector] [--revision SHA] [--version-hash HEX] [--corpus DIR]
//                 [--wf-gen BIN] [--wf-calls BIN] [--wf-tokfuzz BIN] [--wf-opt-diff BIN] [--wf-fuzz BIN]
//                 [--clang BIN] [--gcc BIN] [--csmith BIN] [--csmith-include DIR]
//                 [--tools LIST] [--profiles LIST] [--jobs N] [--batch-cases N] [--max-batches N]
//   search report --out-dir DIR (--in-dir DIR)... [--in-root DIR] [--repo OWNER/REPO] [--revision SHA]
//                 [--known FILE] [--api-base URL] [--issues-file FILE] [--max-issues N] [--dry-run] [--label NAME]
//   search cohort --defects FILE [--runs FILE] [--out FILE]
//   search --self-test
//
// Every driver invocation reads its exact argv from src/samples/compiler/search/modes.tsv (one tab per word), so
// joining drivers under #7187 updates only that table. Known failures match by tool, kind, cause glob and normalized
// diagnostic message glob from src/samples/compiler/search/known.tsv — never by case number — and each observation
// row in a case is classified independently so a known refusal or fallback never hides a wrong result.

#define _GNU_SOURCE
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <limits.h>
#include <math.h>
#include <sched.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include "../../sha256.c"

#define BUSTER_SEARCH_MAX_MODES 64
#define BUSTER_SEARCH_MAX_KNOWN 512
#define BUSTER_SEARCH_MAX_ARGS 16
#define BUSTER_SEARCH_LINE_CAP 4096
#define BUSTER_SEARCH_MAX_IN_DIRS 64
#define BUSTER_SEARCH_MAX_PAGES 50
#define BUSTER_SEARCH_KEY_HEX 64
#define BUSTER_SEARCH_SEED_MASK 0xFFFFFF
#define BUSTER_SEARCH_KEY_MARKER "<!-- buster-search-key: "
#define BUSTER_SEARCH_WILSON_Z 1.959963984540054

// ---------------------------------------------------------------------------
// 1. Dynamic byte buffer, SHA-256 and process helpers
// ---------------------------------------------------------------------------

typedef struct SearchBuf SearchBuf;
struct SearchBuf
{
    char* data;
    size_t len;
    size_t cap;
    bool oom;
};

static void search_buf_free(SearchBuf* b)
{
    free(b->data);
    b->data = NULL;
    b->len = 0;
    b->cap = 0;
    b->oom = false;
}

static bool search_buf_reserve(SearchBuf* b, size_t extra)
{
    bool ok = !b->oom;
    if (ok && b->len + extra + 1 > b->cap)
    {
        size_t next = b->cap == 0 ? 256 : b->cap * 2;
        while (next < b->len + extra + 1)
        {
            next *= 2;
        }
        char* const grown = realloc(b->data, next);
        ok = grown != NULL;
        if (ok)
        {
            b->data = grown;
            b->cap = next;
        }
        else
        {
            b->oom = true;
        }
    }
    return ok;
}

static void search_buf_append(SearchBuf* b, const char* data, size_t len)
{
    if (search_buf_reserve(b, len))
    {
        if (len > 0)
        {
            memcpy(b->data + b->len, data, len);
            b->len += len;
        }
        b->data[b->len] = '\0';
    }
}

static void search_buf_puts(SearchBuf* b, const char* text)
{
    if (text != NULL)
    {
        search_buf_append(b, text, strlen(text));
    }
}

static void search_buf_putc(SearchBuf* b, char c)
{
    search_buf_append(b, &c, 1);
}

static const char* search_buf_str(const SearchBuf* b)
{
    return b->data != NULL ? b->data : "";
}

static void search_buf_append_json(SearchBuf* b, const char* text)
{
    search_buf_putc(b, '"');
    for (const unsigned char* p = (const unsigned char*)(text != NULL ? text : ""); *p != '\0'; p += 1)
    {
        const unsigned char c = *p;
        if (c == '"' || c == '\\')
        {
            search_buf_putc(b, '\\');
            search_buf_putc(b, (char)c);
        }
        else if (c == '\n')
        {
            search_buf_puts(b, "\\n");
        }
        else if (c == '\r')
        {
            search_buf_puts(b, "\\r");
        }
        else if (c == '\t')
        {
            search_buf_puts(b, "\\t");
        }
        else if (c < 0x20)
        {
            char esc[8];
            snprintf(esc, sizeof(esc), "\\u%04x", (unsigned)c);
            search_buf_puts(b, esc);
        }
        else
        {
            search_buf_putc(b, (char)c);
        }
    }
    search_buf_putc(b, '"');
}

static void search_buf_append_tsv(SearchBuf* b, const char* text)
{
    for (const char* p = text != NULL ? text : ""; *p != '\0'; p += 1)
    {
        if (*p == '\\' || *p == '\n' || *p == '\t' || *p == '\r')
        {
            search_buf_putc(b, '\\');
            search_buf_putc(b, *p == '\n' ? 'n' : *p == '\t' ? 't' : *p == '\r' ? 'r' : '\\');
        }
        else
        {
            search_buf_putc(b, *p);
        }
    }
}

static char* search_unescape_tsv(const char* text)
{
    SearchBuf b = { 0 };
    for (const char* p = text != NULL ? text : ""; *p != '\0'; p += 1)
    {
        if (*p == '\\' && p[1] != '\0')
        {
            p += 1;
            const char c = *p == 'n' ? '\n' : *p == 't' ? '\t' : *p == 'r' ? '\r' : *p;
            search_buf_putc(&b, c);
        }
        else
        {
            search_buf_putc(&b, *p);
        }
    }
    if (b.data == NULL)
    {
        search_buf_puts(&b, "");
    }
    return b.data;
}

static double search_now_mono(void)
{
    struct timespec ts;
    double seconds = 0.0;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) == 0)
    {
        seconds = (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
    }
    return seconds;
}

static bool search_sha256_bytes(const void* data, size_t size, char hex[65])
{
    PerfSha256 h = perf_sha256_start();
    const bool ok = perf_sha256_add(&h, (PerfBytes){
                                            .data = (const unsigned char*)data,
                                            .size = size,
                                        });
    if (ok)
    {
        perf_sha256_finish(&h, hex);
    }
    return ok;
}

static bool search_sha256_file_into(PerfSha256* h, const char* path)
{
    FILE* const f = fopen(path, "rb");
    bool ok = f != NULL;
    unsigned char block[8192];
    while (ok)
    {
        const size_t got = fread(block, 1, sizeof(block), f);
        if (got > 0)
        {
            ok = perf_sha256_add(h, (PerfBytes){
                                        .data = block,
                                        .size = got,
                                    });
        }
        if (got < sizeof(block))
        {
            ok = ok && !ferror(f);
            break;
        }
    }
    if (f != NULL)
    {
        ok = fclose(f) == 0 && ok;
    }
    return ok;
}

static bool search_version_hash(const char* modes_path, const char* known_path, char hex[65])
{
    static const char tag[] = "buster-search-version-0\n";
    PerfSha256 h = perf_sha256_start();
    bool ok = perf_sha256_add(&h, (PerfBytes){
                                      .data = (const unsigned char*)tag,
                                      .size = sizeof(tag) - 1,
                                  });
    ok = ok && search_sha256_file_into(&h, modes_path);
    ok = ok && search_sha256_file_into(&h, known_path);
    if (ok)
    {
        perf_sha256_finish(&h, hex);
    }
    return ok;
}

static bool search_mkdir_p(const char* path)
{
    char copy[PATH_MAX];
    const int n = snprintf(copy, sizeof(copy), "%s", path);
    bool ok = n > 0 && (size_t)n < sizeof(copy);
    for (size_t i = 1; ok && copy[i] != '\0'; i += 1)
    {
        if (copy[i] == '/')
        {
            copy[i] = '\0';
            ok = mkdir(copy, 0755) == 0 || errno == EEXIST;
            copy[i] = '/';
        }
    }
    ok = ok && (mkdir(copy, 0755) == 0 || errno == EEXIST);
    return ok;
}

static char* search_read_file(const char* path, size_t* out_len)
{
    FILE* const f = fopen(path, "rb");
    SearchBuf b = { 0 };
    bool ok = f != NULL;
    char chunk[8192];
    while (ok)
    {
        const size_t got = fread(chunk, 1, sizeof(chunk), f);
        if (got > 0)
        {
            search_buf_append(&b, chunk, got);
            ok = !b.oom;
        }
        if (got < sizeof(chunk))
        {
            ok = ok && !ferror(f);
            break;
        }
    }
    if (f != NULL)
    {
        ok = fclose(f) == 0 && ok;
    }
    if (!ok)
    {
        search_buf_free(&b);
    }
    else if (b.data == NULL)
    {
        search_buf_puts(&b, "");
    }
    if (out_len != NULL)
    {
        *out_len = ok ? b.len : 0;
    }
    return ok ? b.data : NULL;
}

static bool search_write_file(const char* path, const char* data, size_t len)
{
    FILE* const f = fopen(path, "wb");
    bool ok = f != NULL;
    if (ok && len > 0)
    {
        ok = fwrite(data, 1, len, f) == len;
    }
    if (f != NULL)
    {
        ok = fclose(f) == 0 && ok;
    }
    return ok;
}

// Runs ARGV without a shell, redirecting stdout/stderr to OUT_PATH / ERR_PATH (or /dev/null if NULL).
// If TIMEOUT_SEC > 0, enforces an external wall timeout and kills the child process group on expiry.
static int search_exec(char* const argv[], const char* out_path, const char* err_path, uint32_t timeout_sec, bool* timed_out)
{
    if (timed_out != NULL)
    {
        *timed_out = false;
    }
    const pid_t pid = fork();
    if (pid == 0)
    {
        (void)setpgid(0, 0);
        const int in_fd = open("/dev/null", O_RDONLY);
        const int out_fd = open(out_path != NULL ? out_path : "/dev/null", O_WRONLY | O_CREAT | O_TRUNC, 0644);
        const int err_fd = err_path != NULL ? open(err_path, O_WRONLY | O_CREAT | O_TRUNC, 0644) : out_fd;
        if (in_fd >= 0 && out_fd >= 0 && err_fd >= 0 &&
            dup2(in_fd, STDIN_FILENO) >= 0 &&
            dup2(out_fd, STDOUT_FILENO) >= 0 &&
            dup2(err_fd, STDERR_FILENO) >= 0)
        {
            if (in_fd > 2)
            {
                (void)close(in_fd);
            }
            if (out_fd > 2)
            {
                (void)close(out_fd);
            }
            if (err_fd > 2 && err_fd != out_fd)
            {
                (void)close(err_fd);
            }
            (void)execvp(argv[0], argv);
        }
        _exit(127);
    }
    int result = -1;
    if (pid > 0)
    {
        const double deadline = timeout_sec > 0 ? search_now_mono() + (double)timeout_sec : 0.0;
        int status = 0;
        bool done = false;
        bool killed = false;
        while (!done)
        {
            const int flags = timeout_sec > 0 ? WNOHANG : 0;
            const pid_t got = waitpid(pid, &status, flags);
            if (got == pid)
            {
                done = true;
            }
            else if (got < 0 && errno != EINTR)
            {
                done = true;
                status = -1;
            }
            else if (got == 0)
            {
                if (!killed && search_now_mono() >= deadline)
                {
                    killed = true;
                    if (timed_out != NULL)
                    {
                        *timed_out = true;
                    }
                    (void)kill(-pid, SIGTERM);
                    struct timespec grace = {
                        .tv_sec = 0,
                        .tv_nsec = 200000000,
                    };
                    (void)nanosleep(&grace, NULL);
                    (void)kill(-pid, SIGKILL);
                }
                else
                {
                    struct timespec nap = {
                        .tv_sec = 0,
                        .tv_nsec = 50000000,
                    };
                    (void)nanosleep(&nap, NULL);
                }
            }
        }
        if (status >= 0)
        {
            result = WIFEXITED(status) ? WEXITSTATUS(status) : WIFSIGNALED(status) ? 128 + WTERMSIG(status) : -1;
        }
    }
    return result;
}

static uint32_t search_default_jobs(void)
{
    cpu_set_t set;
    uint32_t cpus = sched_getaffinity(0, sizeof(set), &set) == 0 ? (uint32_t)CPU_COUNT(&set) : 1;
    if (cpus > 4)
    {
        cpus = 4;
    }
    return cpus > 0 ? cpus : 1;
}

static bool search_parse_u64(const char* text, uint64_t* out)
{
    char* end = NULL;
    errno = 0;
    const unsigned long long v = text != NULL && *text >= '0' && *text <= '9' ? strtoull(text, &end, 10) : 0;
    const bool ok = text != NULL && *text >= '0' && *text <= '9' && end != text && *end == '\0' && errno == 0;
    if (ok)
    {
        *out = (uint64_t)v;
    }
    return ok;
}

static bool search_parse_seed(const char* text, uint32_t* out)
{
    uint64_t v = 0;
    const bool ok = search_parse_u64(text, &v) && v >= 1 && v <= BUSTER_SEARCH_SEED_MASK;
    if (ok)
    {
        *out = (uint32_t)v;
    }
    return ok;
}

static uint32_t search_derive_seed(const char* revision, uint64_t run_id, uint32_t attempt, uint32_t slot, uint32_t salt)
{
    char input[256];
    char hex[65];
    snprintf(input, sizeof(input), "buster-search-seed:%s:%" PRIu64 ":%u:%u:%u",
             revision != NULL ? revision : "main", run_id, attempt, slot, salt);
    (void)search_sha256_bytes(input, strlen(input), hex);
    uint32_t raw = 0;
    for (uint32_t i = 0; i < 6; i += 1)
    {
        const char c = hex[i];
        const uint32_t nib = (uint32_t)(c >= '0' && c <= '9' ? c - '0' : c - 'a' + 10);
        raw = (raw << 4) | nib;
    }
    raw &= BUSTER_SEARCH_SEED_MASK;
    return raw == 0 ? 1 : raw;
}

// ---------------------------------------------------------------------------
// 2. Host detection (matching src/buster/tools/ci/vector-probe.c)
// ---------------------------------------------------------------------------

static bool search_host_is_vector(void)
{
    __builtin_cpu_init();
    int ok = 1;
    ok &= __builtin_cpu_supports("x86-64-v4") != 0;
    ok &= __builtin_cpu_supports("avx512f") != 0;
    ok &= __builtin_cpu_supports("avx512bw") != 0;
    ok &= __builtin_cpu_supports("avx512vl") != 0;
    ok &= __builtin_cpu_supports("avx512dq") != 0;
    ok &= __builtin_cpu_supports("avx512cd") != 0;
    ok &= __builtin_cpu_supports("avx512vbmi") != 0;
    ok &= __builtin_cpu_supports("avx512vbmi2") != 0;
    ok &= __builtin_cpu_supports("avx512vpopcntdq") != 0;
    ok &= __builtin_cpu_supports("avx512bitalg") != 0;
    ok &= __builtin_cpu_supports("avx512vnni") != 0;
    ok &= __builtin_cpu_supports("gfni") != 0;
    ok &= __builtin_cpu_supports("vaes") != 0;
    ok &= __builtin_cpu_supports("aes") != 0;
    ok &= __builtin_cpu_supports("bmi") != 0;
    ok &= __builtin_cpu_supports("bmi2") != 0;
    ok &= __builtin_cpu_supports("lzcnt") != 0;
    ok &= __builtin_cpu_supports("popcnt") != 0;
    ok &= __builtin_cpu_supports("avx2") != 0;
    ok &= __builtin_cpu_supports("ssse3") != 0;
    ok &= __builtin_cpu_supports("sse4.1") != 0;
    ok &= __builtin_cpu_supports("xsave") != 0;
    return ok != 0;
}

// ---------------------------------------------------------------------------
// 3. Modes table, known-failure table, glob matcher and message normalizer
// ---------------------------------------------------------------------------

typedef struct SearchProfile SearchProfile;
struct SearchProfile
{
    char name[96];
    char host[32];
    char target[32];
    char reloc[32];
    uint32_t level_mask;
    char cmd_display[4][512];
};

typedef struct SearchModes SearchModes;
struct SearchModes
{
    SearchProfile profiles[BUSTER_SEARCH_MAX_MODES];
    uint32_t count;
};

static bool search_split_profile(const char* name, char host[32], char target[32], char reloc[32])
{
    const char* const s1 = strchr(name, '/');
    const char* const s2 = s1 != NULL ? strchr(s1 + 1, '/') : NULL;
    bool ok = s1 != NULL && s1 > name && s2 != NULL && s2 > s1 + 1 && s2[1] != '\0' && strchr(s2 + 1, '/') == NULL;
    if (ok)
    {
        const size_t l1 = (size_t)(s1 - name);
        const size_t l2 = (size_t)(s2 - (s1 + 1));
        const size_t l3 = strlen(s2 + 1);
        ok = l1 < 32 && l2 < 32 && l3 < 32;
        if (ok)
        {
            memcpy(host, name, l1);
            host[l1] = '\0';
            memcpy(target, s1 + 1, l2);
            target[l2] = '\0';
            memcpy(reloc, s2 + 1, l3 + 1);
        }
    }
    return ok;
}

static bool search_load_modes(const char* path, SearchModes* modes)
{
    memset(modes, 0, sizeof(*modes));
    FILE* const f = fopen(path, "r");
    bool ok = f != NULL;
    char line[BUSTER_SEARCH_LINE_CAP];
    while (ok && fgets(line, sizeof(line), f) != NULL)
    {
        char* const nl = strchr(line, '\n');
        ok = nl != NULL && strchr(line, '\r') == NULL;
        if (ok && line[0] != '#' && line[0] != '\n')
        {
            *nl = '\0';
            char* rest = line;
            const char* const profile = strsep(&rest, "\t");
            const char* const level = strsep(&rest, "\t");
            ok = profile != NULL && *profile != '\0' && strlen(profile) < 96 &&
                 level != NULL && level[0] == 'O' && level[1] >= '0' && level[1] <= '3' && level[2] == '\0' &&
                 rest != NULL && *rest != '\0';
            if (ok)
            {
                const uint32_t lv = (uint32_t)(level[1] - '0');
                uint32_t idx = modes->count;
                for (uint32_t i = 0; i < modes->count; i += 1)
                {
                    if (strcmp(modes->profiles[i].name, profile) == 0)
                    {
                        idx = i;
                        break;
                    }
                }
                if (idx == modes->count)
                {
                    ok = modes->count < BUSTER_SEARCH_MAX_MODES &&
                         search_split_profile(profile, modes->profiles[idx].host, modes->profiles[idx].target, modes->profiles[idx].reloc);
                    if (ok)
                    {
                        snprintf(modes->profiles[idx].name, sizeof(modes->profiles[idx].name), "%s", profile);
                        modes->count += 1;
                    }
                }
                if (ok)
                {
                    SearchProfile* const p = &modes->profiles[idx];
                    ok = ((p->level_mask >> lv) & 1) == 0;
                    p->level_mask |= (uint32_t)1 << lv;
                    uint32_t words = 0;
                    char display[512];
                    size_t dpos = 0;
                    while (ok && rest != NULL)
                    {
                        const char* const word = strsep(&rest, "\t");
                        ok = word != NULL && *word != '\0' && words < BUSTER_SEARCH_MAX_ARGS;
                        if (ok)
                        {
                            const int wrote = snprintf(display + dpos, sizeof(display) - dpos, "%s%s", words > 0 ? " " : "", word);
                            if (wrote > 0 && dpos + (size_t)wrote < sizeof(display))
                            {
                                dpos += (size_t)wrote;
                            }
                            words += 1;
                        }
                    }
                    display[dpos] = '\0';
                    snprintf(p->cmd_display[lv], sizeof(p->cmd_display[lv]), "%s", display);
                }
            }
        }
    }
    if (f != NULL)
    {
        ok = !ferror(f) && ok;
        ok = fclose(f) == 0 && ok;
    }
    ok = ok && modes->count > 0;
    for (uint32_t i = 0; ok && i < modes->count; i += 1)
    {
        ok = modes->profiles[i].level_mask == 15;
    }
    return ok;
}

typedef enum SearchDisp
{
    SEARCH_DISP_NONE = 0,
    SEARCH_DISP_KNOWN_GAP,
    SEARCH_DISP_KNOWN_FALLBACK,
    SEARCH_DISP_KNOWN_DEFECT,
    SEARCH_DISP_ORACLE_SPLIT,
    SEARCH_DISP_REFERENCE_CRASH,
} SearchDisp;

static const char* search_disp_name(SearchDisp d)
{
    static const char* const names[] = {
        "new",
        "known_gap",
        "known_fallback",
        "known_defect",
        "oracle_split",
        "reference_crash",
    };
    return names[(uint32_t)d];
}

typedef struct SearchKnownRule SearchKnownRule;
struct SearchKnownRule
{
    char tool[32];
    char kind[32];
    char cause_glob[96];
    char msg_glob[256];
    SearchDisp disp;
    char ref[32];
    char note[256];
};

typedef struct SearchKnown SearchKnown;
struct SearchKnown
{
    SearchKnownRule rules[BUSTER_SEARCH_MAX_KNOWN];
    uint32_t count;
};

// Iterative glob matcher supporting '*' and '?' in O(N*M) worst-case time without recursion.
static bool search_glob_match(const char* pattern, const char* text)
{
    const char* p = pattern;
    const char* t = text;
    const char* star_p = NULL;
    const char* star_t = NULL;
    bool ok = true;
    while (*t != '\0' && ok)
    {
        if (*p == '*')
        {
            star_p = p;
            p += 1;
            star_t = t;
        }
        else if (*p == '?' || *p == *t)
        {
            p += 1;
            t += 1;
        }
        else if (star_p != NULL)
        {
            p = star_p + 1;
            star_t += 1;
            t = star_t;
        }
        else
        {
            ok = false;
        }
    }
    while (ok && *p == '*')
    {
        p += 1;
    }
    return ok && *p == '\0';
}

static bool search_kind_is_defect(const char* kind)
{
    return strcmp(kind, "wrong") == 0 ||
           strcmp(kind, "crash") == 0 ||
           strcmp(kind, "malformed") == 0 ||
           strcmp(kind, "beside") == 0 ||
           strcmp(kind, "model") == 0 ||
           strcmp(kind, "timeout") == 0;
}

static bool search_parse_disp(const char* text, SearchDisp* out)
{
    SearchDisp d = SEARCH_DISP_NONE;
    if (strcmp(text, "known_gap") == 0)
    {
        d = SEARCH_DISP_KNOWN_GAP;
    }
    else if (strcmp(text, "known_fallback") == 0)
    {
        d = SEARCH_DISP_KNOWN_FALLBACK;
    }
    else if (strcmp(text, "known_defect") == 0)
    {
        d = SEARCH_DISP_KNOWN_DEFECT;
    }
    else if (strcmp(text, "oracle_split") == 0)
    {
        d = SEARCH_DISP_ORACLE_SPLIT;
    }
    else if (strcmp(text, "reference_crash") == 0)
    {
        d = SEARCH_DISP_REFERENCE_CRASH;
    }
    *out = d;
    return d != SEARCH_DISP_NONE;
}

static bool search_is_issue_ref(const char* ref)
{
    bool ok = ref != NULL && ref[0] == '#' && ref[1] >= '1' && ref[1] <= '9';
    for (size_t i = 1; ok && ref[i] != '\0'; i += 1)
    {
        ok = ref[i] >= '0' && ref[i] <= '9';
    }
    return ok;
}

// Loads known.tsv and enforces the G1 safety policy:
//   - No wildcard KIND ("*"); every rule names a specific kind.
//   - Defect kinds (wrong, crash, malformed, beside, model, timeout) may ONLY be suppressed by known_defect
//     with a real #NNNN issue ref and a non-wildcard diagnostic pattern.
//   - known_gap / known_fallback may ONLY match refused, fallback or message-diff.
static bool search_load_known(const char* path, SearchKnown* known)
{
    memset(known, 0, sizeof(*known));
    FILE* const f = fopen(path, "r");
    bool ok = f != NULL;
    char line[BUSTER_SEARCH_LINE_CAP];
    while (ok && fgets(line, sizeof(line), f) != NULL)
    {
        char* const nl = strchr(line, '\n');
        ok = nl != NULL && strchr(line, '\r') == NULL;
        if (ok && line[0] != '#' && line[0] != '\n')
        {
            *nl = '\0';
            char* rest = line;
            const char* cols[7];
            uint32_t c = 0;
            while (c < 7 && rest != NULL)
            {
                cols[c++] = strsep(&rest, "\t");
            }
            ok = c == 7 && rest == NULL && known->count < BUSTER_SEARCH_MAX_KNOWN;
            for (uint32_t i = 0; ok && i < 7; i += 1)
            {
                ok = cols[i] != NULL && cols[i][0] != '\0';
            }
            SearchDisp disp = SEARCH_DISP_NONE;
            ok = ok && search_parse_disp(cols[4], &disp);
            ok = ok && strcmp(cols[1], "*") != 0;
            if (ok)
            {
                const bool defect_kind = search_kind_is_defect(cols[1]);
                if (defect_kind)
                {
                    ok = disp == SEARCH_DISP_KNOWN_DEFECT && search_is_issue_ref(cols[5]) && strcmp(cols[3], "*") != 0;
                }
                else if (disp == SEARCH_DISP_KNOWN_GAP || disp == SEARCH_DISP_KNOWN_FALLBACK)
                {
                    ok = strcmp(cols[1], "refused") == 0 || strcmp(cols[1], "fallback") == 0 || strcmp(cols[1], "message-diff") == 0;
                }
            }
            if (ok)
            {
                SearchKnownRule* const r = &known->rules[known->count++];
                snprintf(r->tool, sizeof(r->tool), "%s", cols[0]);
                snprintf(r->kind, sizeof(r->kind), "%s", cols[1]);
                snprintf(r->cause_glob, sizeof(r->cause_glob), "%s", cols[2]);
                snprintf(r->msg_glob, sizeof(r->msg_glob), "%s", cols[3]);
                r->disp = disp;
                snprintf(r->ref, sizeof(r->ref), "%s", cols[5]);
                snprintf(r->note, sizeof(r->note), "%s", cols[6]);
            }
        }
    }
    if (f != NULL)
    {
        ok = !ferror(f) && ok;
        ok = fclose(f) == 0 && ok;
    }
    return ok;
}

static const SearchKnownRule* search_match_known(const SearchKnown* known, const char* tool, const char* kind, const char* cause, const char* message)
{
    const SearchKnownRule* found = NULL;
    for (uint32_t i = 0; i < known->count && found == NULL; i += 1)
    {
        const SearchKnownRule* const r = &known->rules[i];
        const bool tool_ok = strcmp(r->tool, "*") == 0 || strcmp(r->tool, tool) == 0;
        const bool kind_ok = strcmp(r->kind, kind) == 0;
        if (tool_ok && kind_ok && search_glob_match(r->cause_glob, cause) && search_glob_match(r->msg_glob, message))
        {
            found = r;
        }
    }
    return found;
}

static bool search_is_hex(char c)
{
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

// Normalizes volatile case-specific details (temp file paths, line/column numbers, hex literals/addresses,
// generated function/struct slot numbers, byte dumps and argument positions) while preserving the structural
// error or mismatch description so repeated hits across cases, seeds and runs hash to the same key.
static void search_normalize_message(const char* raw, char* out, size_t cap)
{
    SearchBuf b = { 0 };
    const char* p = raw != NULL ? raw : "";
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')
    {
        p += 1;
    }
    // Strip leading "/tmp/.../file.c:12:3: " or "file.c:12: " compiler path prefix.
    const char* const err_tok = strstr(p, ": error: ");
    if (err_tok != NULL && (p[0] == '/' || strchr(p, ':') < err_tok))
    {
        p = err_tok + 9;
    }
    while (*p != '\0')
    {
        if (strncmp(p, "bytes from ", 11) == 0)
        {
            search_buf_puts(&b, "bytes from <N>: <HEX>, clang's <HEX>");
            while (*p != '\0' && *p != '|' && *p != '\n')
            {
                p += 1;
            }
        }
        else if (strncmp(p, "the size is ", 12) == 0)
        {
            search_buf_puts(&b, "the size is <N>, clang's <N>");
            while (*p != '\0' && *p != '|' && *p != '\n')
            {
                p += 1;
            }
        }
        else if (strncmp(p, "argument ", 9) == 0 && p[9] >= '0' && p[9] <= '9')
        {
            search_buf_puts(&b, "argument <N>");
            p += 9;
            while (*p >= '0' && *p <= '9')
            {
                p += 1;
            }
        }
        else if (strncmp(p, "culprit=", 8) == 0)
        {
            search_buf_puts(&b, "culprit=<FN>");
            p += 8;
            while (*p != '\0' && *p != ' ' && *p != '\t' && *p != '\n')
            {
                p += 1;
            }
        }
        else if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X') && search_is_hex(p[2]))
        {
            search_buf_puts(&b, "<HEX>");
            p += 2;
            while (search_is_hex(*p))
            {
                p += 1;
            }
        }
        else if (p[0] == '/' && (strncmp(p, "/tmp/", 5) == 0 || strncmp(p, "/home/", 6) == 0 || strncmp(p, "/runner/", 8) == 0))
        {
            search_buf_puts(&b, "<PATH>");
            while (*p != '\0' && *p != ' ' && *p != '\t' && *p != ':' && *p != ')' && *p != '\'' && *p != '"')
            {
                p += 1;
            }
            while (*p == ':' && p[1] >= '0' && p[1] <= '9')
            {
                p += 1;
                while (*p >= '0' && *p <= '9')
                {
                    p += 1;
                }
            }
        }
        else if (strncmp(p, "func_", 5) == 0 && p[5] >= '0' && p[5] <= '9')
        {
            search_buf_puts(&b, "func_<N>");
            p += 5;
            while (*p >= '0' && *p <= '9')
            {
                p += 1;
            }
        }
        else if ((strncmp(p, "struct S", 8) == 0 || strncmp(p, "union S", 7) == 0) &&
                 isdigit((unsigned char)p[p[0] == 's' ? 8 : 7]))
        {
            const bool is_struct = p[0] == 's';
            search_buf_puts(&b, is_struct ? "struct S<N>" : "union S<N>");
            p += is_struct ? 8 : 7;
            while (*p >= '0' && *p <= '9')
            {
                p += 1;
            }
            if (*p == '_')
            {
                search_buf_putc(&b, '_');
                p += 1;
                while (*p >= '0' && *p <= '9')
                {
                    p += 1;
                }
                search_buf_puts(&b, "<N>");
            }
        }
        else if (p[0] == '\'' && (p[1] == 'c' || p[1] == 'f' || p[1] == 'g') && p[2] >= '0' && p[2] <= '9')
        {
            const char* q = p + 2;
            while (*q >= '0' && *q <= '9')
            {
                q += 1;
            }
            if (*q == '\'')
            {
                search_buf_putc(&b, '\'');
                search_buf_putc(&b, p[1]);
                search_buf_putc(&b, '\'');
                p = q + 1;
            }
            else
            {
                search_buf_putc(&b, *p);
                p += 1;
            }
        }
        else if (p[0] == '=' && p[1] == '=' && p[2] >= '0' && p[2] <= '9')
        {
            const char* q = p + 2;
            while (*q >= '0' && *q <= '9')
            {
                q += 1;
            }
            if (q[0] == '=' && q[1] == '=')
            {
                search_buf_puts(&b, "==PID==");
                p = q + 2;
            }
            else
            {
                search_buf_putc(&b, *p);
                p += 1;
            }
        }
        else if (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')
        {
            if (b.len > 0 && b.data[b.len - 1] != ' ')
            {
                search_buf_putc(&b, ' ');
            }
            p += 1;
        }
        else
        {
            search_buf_putc(&b, *p);
            p += 1;
        }
    }
    while (b.len > 0 && b.data[b.len - 1] == ' ')
    {
        b.data[--b.len] = '\0';
    }
    snprintf(out, cap, "%s", search_buf_str(&b));
    search_buf_free(&b);
}

static void search_compute_key(const char* tool, const char* kind, const char* cause, const char* norm_msg, char key[65])
{
    SearchBuf b = { 0 };
    search_buf_puts(&b, "v0\t");
    search_buf_puts(&b, tool);
    search_buf_putc(&b, '\t');
    search_buf_puts(&b, kind);
    search_buf_putc(&b, '\t');
    search_buf_puts(&b, cause);
    search_buf_putc(&b, '\t');
    search_buf_puts(&b, norm_msg);
    (void)search_sha256_bytes(search_buf_str(&b), b.len, key);
    search_buf_free(&b);
}

// ---------------------------------------------------------------------------
// 4. Minimal GitHub JSON scanners (no jq dependency, strict bounded parsing)
// ---------------------------------------------------------------------------

typedef struct SearchOpenKey SearchOpenKey;
struct SearchOpenKey
{
    char key[65];
    uint64_t issue_number;
};

typedef struct SearchOpenSet SearchOpenSet;
struct SearchOpenSet
{
    SearchOpenKey* items;
    uint32_t count;
    uint32_t cap;
};

static void search_open_set_free(SearchOpenSet* s)
{
    free(s->items);
    s->items = NULL;
    s->count = 0;
    s->cap = 0;
}

static uint64_t search_open_set_find(const SearchOpenSet* s, const char* key)
{
    uint64_t issue = 0;
    for (uint32_t i = 0; i < s->count && issue == 0; i += 1)
    {
        if (strcmp(s->items[i].key, key) == 0)
        {
            issue = s->items[i].issue_number;
        }
    }
    return issue;
}

static bool search_open_set_add(SearchOpenSet* s, const char* key, uint64_t issue_number)
{
    bool ok = true;
    if (search_open_set_find(s, key) == 0)
    {
        if (s->count == s->cap)
        {
            const uint32_t next = s->cap == 0 ? 32 : s->cap * 2;
            SearchOpenKey* const grown = realloc(s->items, (size_t)next * sizeof(SearchOpenKey));
            ok = grown != NULL;
            if (ok)
            {
                s->items = grown;
                s->cap = next;
            }
        }
        if (ok)
        {
            snprintf(s->items[s->count].key, sizeof(s->items[s->count].key), "%s", key);
            s->items[s->count].issue_number = issue_number;
            s->count += 1;
        }
    }
    return ok;
}

// Decodes a JSON string literal starting at *POS (pointing at opening '"') into OUT.
// Advances *POS past the closing '"'.
static bool search_json_string(const char** pos, SearchBuf* out)
{
    const char* p = *pos;
    bool ok = *p == '"';
    if (ok)
    {
        p += 1;
        while (*p != '\0' && *p != '"' && ok)
        {
            if (*p == '\\')
            {
                p += 1;
                if (*p == 'n')
                {
                    search_buf_putc(out, '\n');
                    p += 1;
                }
                else if (*p == 'r')
                {
                    search_buf_putc(out, '\r');
                    p += 1;
                }
                else if (*p == 't')
                {
                    search_buf_putc(out, '\t');
                    p += 1;
                }
                else if (*p == '"' || *p == '\\' || *p == '/')
                {
                    search_buf_putc(out, *p);
                    p += 1;
                }
                else if (*p == 'u' && search_is_hex(p[1]) && search_is_hex(p[2]) && search_is_hex(p[3]) && search_is_hex(p[4]))
                {
                    char hex[5] = { p[1], p[2], p[3], p[4], '\0' };
                    const unsigned long cp = strtoul(hex, NULL, 16);
                    search_buf_putc(out, cp < 128 ? (char)cp : '?');
                    p += 5;
                }
                else
                {
                    ok = false;
                }
            }
            else
            {
                search_buf_putc(out, *p);
                p += 1;
            }
        }
        ok = ok && *p == '"' && !out->oom;
        if (ok)
        {
            p += 1;
            *pos = p;
        }
    }
    return ok;
}

static void search_extract_keys_from_body(const char* body, uint64_t issue_number, SearchOpenSet* set)
{
    const size_t mlen = strlen(BUSTER_SEARCH_KEY_MARKER);
    const char* p = body != NULL ? body : "";
    while ((p = strstr(p, BUSTER_SEARCH_KEY_MARKER)) != NULL)
    {
        p += mlen;
        bool hex_ok = true;
        for (uint32_t i = 0; i < BUSTER_SEARCH_KEY_HEX && hex_ok; i += 1)
        {
            hex_ok = search_is_hex(p[i]);
        }
        if (hex_ok && strncmp(p + BUSTER_SEARCH_KEY_HEX, " -->", 4) == 0)
        {
            char key[65];
            for (uint32_t i = 0; i < BUSTER_SEARCH_KEY_HEX; i += 1)
            {
                key[i] = (char)tolower((unsigned char)p[i]);
            }
            key[64] = '\0';
            (void)search_open_set_add(set, key, issue_number);
            p += BUSTER_SEARCH_KEY_HEX + 4;
        }
    }
}

static void search_json_skip_ws(const char** pos)
{
    while (**pos == ' ' || **pos == '\t' || **pos == '\r' || **pos == '\n')
    {
        *pos += 1;
    }
}

// Skips any JSON value cleanly so nested objects/arrays inside an issue object do not confuse field matching.
static bool search_json_skip_value(const char** pos)
{
    search_json_skip_ws(pos);
    const char* p = *pos;
    bool ok = *p != '\0';
    if (ok && *p == '"')
    {
        SearchBuf dummy = { 0 };
        ok = search_json_string(&p, &dummy);
        search_buf_free(&dummy);
    }
    else if (ok && (*p == '{' || *p == '['))
    {
        int depth = 1;
        p += 1;
        while (*p != '\0' && depth > 0 && ok)
        {
            if (*p == '"')
            {
                SearchBuf dummy = { 0 };
                ok = search_json_string(&p, &dummy);
                search_buf_free(&dummy);
            }
            else if (*p == '{' || *p == '[')
            {
                depth += 1;
                p += 1;
            }
            else if (*p == '}' || *p == ']')
            {
                depth -= 1;
                p += 1;
            }
            else
            {
                p += 1;
            }
        }
        ok = ok && depth == 0;
    }
    else if (ok)
    {
        while (*p != '\0' && *p != ',' && *p != '}' && *p != ']' && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n')
        {
            p += 1;
        }
    }
    if (ok)
    {
        *pos = p;
    }
    return ok;
}

// Parses a GitHub REST issues array page JSON, recording every open issue's embedded buster-search-key markers.
static bool search_parse_issues_page(const char* json, SearchOpenSet* set, uint32_t* out_items)
{
    const char* p = json != NULL ? json : "";
    search_json_skip_ws(&p);
    bool ok = *p == '[';
    uint32_t count = 0;
    if (ok)
    {
        p += 1;
        search_json_skip_ws(&p);
        while (ok && *p != ']' && *p != '\0')
        {
            ok = *p == '{';
            if (ok)
            {
                p += 1;
                uint64_t number = 0;
                bool is_pr = false;
                SearchBuf body = { 0 };
                search_json_skip_ws(&p);
                while (ok && *p != '}' && *p != '\0')
                {
                    SearchBuf field = { 0 };
                    ok = search_json_string(&p, &field);
                    search_json_skip_ws(&p);
                    ok = ok && *p == ':';
                    if (ok)
                    {
                        p += 1;
                        search_json_skip_ws(&p);
                        if (strcmp(search_buf_str(&field), "number") == 0)
                        {
                            char* end = NULL;
                            const unsigned long long v = strtoull(p, &end, 10);
                            ok = end > p;
                            if (ok)
                            {
                                number = (uint64_t)v;
                                p = end;
                            }
                        }
                        else if (strcmp(search_buf_str(&field), "body") == 0 && *p == '"')
                        {
                            search_buf_free(&body);
                            ok = search_json_string(&p, &body);
                        }
                        else if (strcmp(search_buf_str(&field), "pull_request") == 0)
                        {
                            is_pr = strncmp(p, "null", 4) != 0;
                            ok = search_json_skip_value(&p);
                        }
                        else
                        {
                            ok = search_json_skip_value(&p);
                        }
                    }
                    search_buf_free(&field);
                    search_json_skip_ws(&p);
                    if (ok && *p == ',')
                    {
                        p += 1;
                        search_json_skip_ws(&p);
                    }
                }
                ok = ok && *p == '}';
                if (ok)
                {
                    p += 1;
                    count += 1;
                    if (!is_pr && number > 0 && body.len > 0)
                    {
                        search_extract_keys_from_body(search_buf_str(&body), number, set);
                    }
                }
                search_buf_free(&body);
            }
            search_json_skip_ws(&p);
            if (ok && *p == ',')
            {
                p += 1;
                search_json_skip_ws(&p);
            }
        }
        ok = ok && *p == ']';
    }
    if (out_items != NULL)
    {
        *out_items = count;
    }
    return ok;
}

static bool search_parse_created_issue(const char* json, uint64_t* out_number, char* out_url, size_t url_cap)
{
    const char* p = json != NULL ? json : "";
    search_json_skip_ws(&p);
    bool ok = *p == '{';
    uint64_t number = 0;
    if (out_url != NULL && url_cap > 0)
    {
        out_url[0] = '\0';
    }
    if (ok)
    {
        p += 1;
        search_json_skip_ws(&p);
        while (ok && *p != '}' && *p != '\0')
        {
            SearchBuf field = { 0 };
            ok = search_json_string(&p, &field);
            search_json_skip_ws(&p);
            ok = ok && *p == ':';
            if (ok)
            {
                p += 1;
                search_json_skip_ws(&p);
                if (strcmp(search_buf_str(&field), "number") == 0)
                {
                    char* end = NULL;
                    const unsigned long long v = strtoull(p, &end, 10);
                    ok = end > p;
                    if (ok)
                    {
                        number = (uint64_t)v;
                        p = end;
                    }
                }
                else if (strcmp(search_buf_str(&field), "html_url") == 0 && *p == '"')
                {
                    SearchBuf url = { 0 };
                    ok = search_json_string(&p, &url);
                    if (ok && out_url != NULL && url_cap > 0)
                    {
                        snprintf(out_url, url_cap, "%s", search_buf_str(&url));
                    }
                    search_buf_free(&url);
                }
                else
                {
                    ok = search_json_skip_value(&p);
                }
            }
            search_buf_free(&field);
            search_json_skip_ws(&p);
            if (ok && *p == ',')
            {
                p += 1;
                search_json_skip_ws(&p);
            }
        }
        ok = ok && *p == '}' && number > 0;
    }
    if (ok && out_number != NULL)
    {
        *out_number = number;
    }
    return ok;
}

static bool search_parse_merge_queue_count(const char* json, uint64_t* out_count)
{
    bool ok = json != NULL && strstr(json, "\"errors\"") == NULL && strstr(json, "\"data\"") != NULL;
    uint64_t count = 0;
    if (ok)
    {
        const char* const tc = strstr(json, "\"totalCount\"");
        if (tc != NULL)
        {
            const char* p = strchr(tc, ':');
            ok = p != NULL;
            if (ok)
            {
                p += 1;
                search_json_skip_ws(&p);
                char* end = NULL;
                const unsigned long long v = strtoull(p, &end, 10);
                ok = end > p;
                if (ok)
                {
                    count = (uint64_t)v;
                }
            }
        }
        else
        {
            const char* const mq = strstr(json, "\"mergeQueue\"");
            const char* p = mq != NULL ? strchr(mq, ':') : NULL;
            if (p != NULL)
            {
                p += 1;
                search_json_skip_ws(&p);
            }
            ok = p != NULL && strncmp(p, "null", 4) == 0;
            count = 0;
        }
    }
    if (ok && out_count != NULL)
    {
        *out_count = count;
    }
    return ok;
}

static const char* search_github_token(void)
{
    const char* tok = getenv("GH_TOKEN");
    if (tok == NULL || tok[0] == '\0')
    {
        tok = getenv("GITHUB_TOKEN");
    }
    return tok != NULL && tok[0] != '\0' ? tok : NULL;
}

// Performs an HTTP GET or POST via curl without a shell. Returns HTTP status code (e.g. 200, 201), or -1 on error.
static int search_http_call(const char* method, const char* url, const char* body_file, const char* tmp_dir, char** out_body)
{
    char resp_path[PATH_MAX];
    char code_path[PATH_MAX];
    char err_path[PATH_MAX];
    char auth_hdr[512];
    snprintf(resp_path, sizeof(resp_path), "%s/http.body", tmp_dir);
    snprintf(code_path, sizeof(code_path), "%s/http.code", tmp_dir);
    snprintf(err_path, sizeof(err_path), "%s/http.err", tmp_dir);
    const char* const token = search_github_token();
    char* argv[24];
    uint32_t n = 0;
    argv[n++] = "curl";
    argv[n++] = "-sS";
    argv[n++] = "-X";
    argv[n++] = (char*)method;
    argv[n++] = "-H";
    argv[n++] = "Accept: application/vnd.github+json";
    argv[n++] = "-H";
    argv[n++] = "X-GitHub-Api-Version: 2022-11-28";
    if (token != NULL)
    {
        snprintf(auth_hdr, sizeof(auth_hdr), "Authorization: Bearer %s", token);
        argv[n++] = "-H";
        argv[n++] = auth_hdr;
    }
    char data_arg[PATH_MAX + 2];
    if (body_file != NULL)
    {
        argv[n++] = "-H";
        argv[n++] = "Content-Type: application/json";
        argv[n++] = "--data-binary";
        snprintf(data_arg, sizeof(data_arg), "@%s", body_file);
        argv[n++] = data_arg;
    }
    argv[n++] = "-o";
    argv[n++] = resp_path;
    argv[n++] = "-w";
    argv[n++] = "%{http_code}";
    argv[n++] = (char*)url;
    argv[n] = NULL;
    bool timed = false;
    const int st = search_exec(argv, code_path, err_path, 30, &timed);
    int code = -1;
    if (st == 0 && !timed)
    {
        size_t clen = 0;
        char* const ctext = search_read_file(code_path, &clen);
        uint64_t parsed = 0;
        if (ctext != NULL && search_parse_u64(ctext, &parsed))
        {
            code = (int)parsed;
        }
        free(ctext);
        if (out_body != NULL)
        {
            *out_body = search_read_file(resp_path, NULL);
        }
    }
    return code;
}

// ---------------------------------------------------------------------------
// 5. Subcommand: plan
// ---------------------------------------------------------------------------

typedef struct SearchPlanCfg SearchPlanCfg;
struct SearchPlanCfg
{
    const char* repo;
    const char* branch;
    const char* revision;
    uint64_t run_id;
    uint32_t attempt;
    uint32_t guaranteed;
    uint32_t spare;
    uint32_t budget;
    uint32_t fixed_seed;
    const char* modes_path;
    const char* known_path;
    bool has_queue_count;
    uint64_t queue_count;
    const char* api_base;
    const char* out_matrix;
    const char* out_tsv;
    const char* github_output;
};

static bool search_query_merge_queue(const SearchPlanCfg* cfg, uint64_t* out_count)
{
    bool ok = false;
    char owner[128] = { 0 };
    char name[128] = { 0 };
    const char* const slash = strchr(cfg->repo, '/');
    if (slash != NULL && slash > cfg->repo && slash[1] != '\0' && (size_t)(slash - cfg->repo) < sizeof(owner) && strlen(slash + 1) < sizeof(name))
    {
        memcpy(owner, cfg->repo, (size_t)(slash - cfg->repo));
        snprintf(name, sizeof(name), "%s", slash + 1);
        char dir_tmpl[PATH_MAX];
        snprintf(dir_tmpl, sizeof(dir_tmpl), "%s/buster-plan.XXXXXX", getenv("TMPDIR") != NULL ? getenv("TMPDIR") : "/tmp");
        char* const tmp_dir = mkdtemp(dir_tmpl);
        if (tmp_dir != NULL)
        {
            char req_path[PATH_MAX];
            snprintf(req_path, sizeof(req_path), "%s/graphql.json", tmp_dir);
            SearchBuf query = { 0 };
            SearchBuf payload = { 0 };
            search_buf_puts(&query, "{ repository(owner:\"");
            search_buf_puts(&query, owner);
            search_buf_puts(&query, "\", name:\"");
            search_buf_puts(&query, name);
            search_buf_puts(&query, "\") { mergeQueue(branch:\"");
            search_buf_puts(&query, cfg->branch);
            search_buf_puts(&query, "\") { entries(first:1) { totalCount } } } }");
            search_buf_puts(&payload, "{\"query\":");
            search_buf_append_json(&payload, search_buf_str(&query));
            search_buf_puts(&payload, "}");
            char url[512];
            snprintf(url, sizeof(url), "%s/graphql", cfg->api_base);
            char* body = NULL;
            if (!payload.oom && search_write_file(req_path, search_buf_str(&payload), payload.len))
            {
                const int code = search_http_call("POST", url, req_path, tmp_dir, &body);
                ok = code == 200 && body != NULL && search_parse_merge_queue_count(body, out_count);
            }
            free(body);
            search_buf_free(&query);
            search_buf_free(&payload);
            (void)unlink(req_path);
            char p1[PATH_MAX], p2[PATH_MAX], p3[PATH_MAX];
            snprintf(p1, sizeof(p1), "%s/http.body", tmp_dir);
            snprintf(p2, sizeof(p2), "%s/http.code", tmp_dir);
            snprintf(p3, sizeof(p3), "%s/http.err", tmp_dir);
            (void)unlink(p1);
            (void)unlink(p2);
            (void)unlink(p3);
            (void)rmdir(tmp_dir);
        }
    }
    return ok;
}

static int search_cmd_plan(int argc, char** argv)
{
    SearchPlanCfg cfg = {
        .repo = "buster14a/buster",
        .branch = "main",
        .revision = getenv("GITHUB_SHA") != NULL ? getenv("GITHUB_SHA") : "unknown",
        .run_id = 1,
        .attempt = 1,
        .guaranteed = 2,
        .spare = 6,
        .budget = 1800,
        .modes_path = "src/samples/compiler/search/modes.tsv",
        .known_path = "src/samples/compiler/search/known.tsv",
        .api_base = "https://api.github.com",
    };
    if (getenv("GITHUB_RUN_ID") != NULL)
    {
        (void)search_parse_u64(getenv("GITHUB_RUN_ID"), &cfg.run_id);
    }
    if (getenv("GITHUB_RUN_ATTEMPT") != NULL)
    {
        uint64_t a = 1;
        if (search_parse_u64(getenv("GITHUB_RUN_ATTEMPT"), &a) && a > 0 && a <= 1000)
        {
            cfg.attempt = (uint32_t)a;
        }
    }
    bool ok = true;
    for (int i = 2; ok && i < argc; i += 2)
    {
        const char* const k = argv[i];
        const char* const v = i + 1 < argc ? argv[i + 1] : NULL;
        uint64_t num = 0;
        ok = v != NULL;
        if (!ok)
        {
            fprintf(stderr, "search plan: missing value for %s\n", k);
        }
        else if (strcmp(k, "--repo") == 0)
        {
            cfg.repo = v;
        }
        else if (strcmp(k, "--branch") == 0)
        {
            cfg.branch = v;
        }
        else if (strcmp(k, "--revision") == 0)
        {
            cfg.revision = v;
        }
        else if (strcmp(k, "--run-id") == 0)
        {
            ok = search_parse_u64(v, &cfg.run_id);
        }
        else if (strcmp(k, "--attempt") == 0)
        {
            ok = search_parse_u64(v, &num) && num >= 1 && num <= 1000;
            cfg.attempt = (uint32_t)num;
        }
        else if (strcmp(k, "--guaranteed") == 0)
        {
            ok = search_parse_u64(v, &num) && num >= 1 && num <= 8;
            cfg.guaranteed = (uint32_t)num;
        }
        else if (strcmp(k, "--spare") == 0)
        {
            ok = search_parse_u64(v, &num) && num <= 16;
            cfg.spare = (uint32_t)num;
        }
        else if (strcmp(k, "--budget") == 0)
        {
            ok = search_parse_u64(v, &num) && num >= 10 && num <= 7200;
            cfg.budget = (uint32_t)num;
        }
        else if (strcmp(k, "--seed") == 0)
        {
            ok = search_parse_seed(v, &cfg.fixed_seed);
        }
        else if (strcmp(k, "--modes") == 0)
        {
            cfg.modes_path = v;
        }
        else if (strcmp(k, "--known") == 0)
        {
            cfg.known_path = v;
        }
        else if (strcmp(k, "--queue-count") == 0)
        {
            ok = search_parse_u64(v, &cfg.queue_count);
            cfg.has_queue_count = ok;
        }
        else if (strcmp(k, "--api-base") == 0)
        {
            cfg.api_base = v;
        }
        else if (strcmp(k, "--out-matrix") == 0)
        {
            cfg.out_matrix = v;
        }
        else if (strcmp(k, "--out-tsv") == 0)
        {
            cfg.out_tsv = v;
        }
        else if (strcmp(k, "--github-output") == 0)
        {
            cfg.github_output = v;
        }
        else
        {
            fprintf(stderr, "search plan: unknown option %s\n", k);
            ok = false;
        }
    }
    SearchModes modes;
    SearchKnown known;
    char vhash[65] = { 0 };
    ok = ok && search_load_modes(cfg.modes_path, &modes) && search_load_known(cfg.known_path, &known) && search_version_hash(cfg.modes_path, cfg.known_path, vhash);
    if (ok)
    {
        uint64_t qcount = cfg.queue_count;
        const bool qknown = cfg.has_queue_count || search_query_merge_queue(&cfg, &qcount);
        const char* const qstate = !qknown ? "unknown" : qcount == 0 ? "empty" : "busy";
        const uint32_t spare_active = qknown && qcount == 0 ? cfg.spare : 0;
        const uint32_t total = cfg.guaranteed + spare_active;
        SearchBuf matrix = { 0 };
        SearchBuf tsv = { 0 };
        search_buf_puts(&matrix, "{\"include\":[");
        char hdr[512];
        snprintf(hdr, sizeof(hdr),
                 "revision\t%s\nversion_hash\t%s\nqueue_state\t%s\nqueue_count\t%" PRIu64 "\nguaranteed\t%u\nspare_active\t%u\ntotal_slots\t%u\nbudget\t%u\n",
                 cfg.revision, vhash, qstate, qknown ? qcount : 0, cfg.guaranteed, spare_active, total, cfg.budget);
        search_buf_puts(&tsv, hdr);
        for (uint32_t s = 0; s < total; s += 1)
        {
            const uint32_t seed = cfg.fixed_seed != 0
                                      ? ((cfg.fixed_seed + s - 1) % BUSTER_SEARCH_SEED_MASK) + 1
                                      : search_derive_seed(cfg.revision, cfg.run_id, cfg.attempt, s, 0);
            const uint32_t spare_flag = s >= cfg.guaranteed ? 1 : 0;
            char entry[256];
            snprintf(entry, sizeof(entry), "%s{\"slot\":%u,\"spare\":%u,\"seed\":%u,\"budget\":%u}",
                     s > 0 ? "," : "", s, spare_flag, seed, cfg.budget);
            search_buf_puts(&matrix, entry);
            snprintf(entry, sizeof(entry), "slot\t%u\t%u\t%u\t%u\n", s, spare_flag, seed, cfg.budget);
            search_buf_puts(&tsv, entry);
        }
        search_buf_puts(&matrix, "]}");
        if (cfg.out_matrix != NULL)
        {
            ok = search_write_file(cfg.out_matrix, search_buf_str(&matrix), matrix.len);
        }
        else
        {
            printf("%s\n", search_buf_str(&matrix));
        }
        if (ok && cfg.out_tsv != NULL)
        {
            ok = search_write_file(cfg.out_tsv, search_buf_str(&tsv), tsv.len);
        }
        if (ok && cfg.github_output != NULL)
        {
            FILE* const gf = fopen(cfg.github_output, "ab");
            ok = gf != NULL;
            if (ok)
            {
                fprintf(gf, "matrix=%s\nversion_hash=%s\nqueue_state=%s\nqueue_count=%" PRIu64 "\ntotal_slots=%u\n",
                        search_buf_str(&matrix), vhash, qstate, qknown ? qcount : 0, total);
                ok = fclose(gf) == 0;
            }
        }
        search_buf_free(&matrix);
        search_buf_free(&tsv);
    }
    return ok ? 0 : 1;
}

// ---------------------------------------------------------------------------
// 6. Subcommand: run (90% discovery + 10% targeted shrinking)
// ---------------------------------------------------------------------------

typedef struct SearchCandidate SearchCandidate;
struct SearchCandidate
{
    char key[65];
    char tool[32];
    char kind[32];
    char cause[64];
    char profile[96];
    char level[8];
    char mode_cmd[512];
    char token[512];
    char norm_msg[512];
    char message[1024];
    char* program;
    char artifact[PATH_MAX];
    char profiles_seen[512];
    uint64_t hits;
    bool needs_shrink;
    bool shrunk;
};

typedef struct SearchCandList SearchCandList;
struct SearchCandList
{
    SearchCandidate* items;
    uint32_t count;
    uint32_t cap;
};

static void search_cand_list_free(SearchCandList* l)
{
    for (uint32_t i = 0; i < l->count; i += 1)
    {
        free(l->items[i].program);
    }
    free(l->items);
    l->items = NULL;
    l->count = 0;
    l->cap = 0;
}

static void search_append_unique_csv(char* dst, size_t cap, const char* item)
{
    if (item != NULL && item[0] != '\0')
    {
        const size_t ilen = strlen(item);
        const char* p = dst;
        bool present = false;
        while (*p != '\0' && !present)
        {
            const char* const comma = strchr(p, ',');
            const size_t len = comma != NULL ? (size_t)(comma - p) : strlen(p);
            present = len == ilen && memcmp(p, item, ilen) == 0;
            p = comma != NULL ? comma + 1 : p + len;
        }
        if (!present)
        {
            const size_t cur = strlen(dst);
            if (cur + ilen + 2 < cap)
            {
                snprintf(dst + cur, cap - cur, "%s%s", cur > 0 ? "," : "", item);
            }
        }
    }
}

static SearchCandidate* search_cand_upsert(SearchCandList* l, const SearchCandidate* incoming)
{
    SearchCandidate* slot = NULL;
    for (uint32_t i = 0; i < l->count && slot == NULL; i += 1)
    {
        if (strcmp(l->items[i].key, incoming->key) == 0)
        {
            slot = &l->items[i];
        }
    }
    if (slot != NULL)
    {
        slot->hits += incoming->hits;
        search_append_unique_csv(slot->profiles_seen, sizeof(slot->profiles_seen), incoming->profiles_seen);
        const size_t cur_len = slot->program != NULL ? strlen(slot->program) : 0;
        const size_t new_len = incoming->program != NULL ? strlen(incoming->program) : 0;
        if (new_len > 0 && (cur_len == 0 || new_len < cur_len))
        {
            char* const copy = strdup(incoming->program);
            if (copy != NULL)
            {
                free(slot->program);
                slot->program = copy;
                snprintf(slot->token, sizeof(slot->token), "%s", incoming->token);
                snprintf(slot->profile, sizeof(slot->profile), "%s", incoming->profile);
                snprintf(slot->level, sizeof(slot->level), "%s", incoming->level);
                snprintf(slot->mode_cmd, sizeof(slot->mode_cmd), "%s", incoming->mode_cmd);
                snprintf(slot->message, sizeof(slot->message), "%s", incoming->message);
                snprintf(slot->artifact, sizeof(slot->artifact), "%s", incoming->artifact);
                slot->shrunk = slot->shrunk || incoming->shrunk;
            }
        }
    }
    else
    {
        bool ok = true;
        if (l->count == l->cap)
        {
            const uint32_t next = l->cap == 0 ? 16 : l->cap * 2;
            SearchCandidate* const grown = realloc(l->items, (size_t)next * sizeof(SearchCandidate));
            ok = grown != NULL;
            if (ok)
            {
                l->items = grown;
                l->cap = next;
            }
        }
        if (ok)
        {
            l->items[l->count] = *incoming;
            l->items[l->count].program = incoming->program != NULL ? strdup(incoming->program) : strdup("");
            if (l->items[l->count].profiles_seen[0] == '\0')
            {
                snprintf(l->items[l->count].profiles_seen, sizeof(l->items[l->count].profiles_seen), "%s", incoming->profile);
            }
            slot = &l->items[l->count];
            l->count += 1;
        }
    }
    return slot;
}

typedef struct SearchRunStats SearchRunStats;
struct SearchRunStats
{
    uint64_t batches;
    uint64_t incomplete_batches;
    uint64_t cases_total;
    uint64_t cases_compared;
    uint64_t obs_total;
    uint64_t known_gap;
    uint64_t known_fallback;
    uint64_t known_defect;
    uint64_t oracle_split;
    uint64_t reference_crash;
    uint64_t new_refused;
    uint64_t new_fallback;
    uint64_t new_reportable_hits;
    uint64_t shrunk_count;
    uint64_t fuzz_execs;
};

typedef struct SearchRunCfg SearchRunCfg;
struct SearchRunCfg
{
    uint32_t slot;
    uint32_t seed;
    uint32_t budget;
    uint32_t jobs;
    uint32_t batch_cases;
    uint32_t max_batches;
    const char* modes_path;
    const char* known_path;
    const char* host_opt;
    const char* revision;
    const char* version_hash;
    const char* out_dir;
    const char* corpus_dir;
    const char* wf_gen;
    const char* wf_calls;
    const char* wf_tokfuzz;
    const char* tokfuzz_list;
    const char* wf_opt_diff;
    const char* wf_fuzz;
    const char* clang;
    const char* gcc;
    const char* csmith;
    const char* csmith_include;
    const char* tools_filter;
    const char* profiles_filter;
};

static int search_cmp_str(const void* a, const void* b)
{
    return strcmp(*(const char* const*)a, *(const char* const*)b);
}

static bool search_build_tokfuzz_list(const char* out_path)
{
    static const char* const dirs[2] = {
        "src/samples/compiler/values",
        "src/samples/compiler/opt/exec",
    };
    static const char* const groups[2] = {
        "values",
        "opt_exec",
    };
    char** lines = NULL;
    uint32_t count = 0;
    uint32_t cap = 0;
    bool ok = true;
    for (uint32_t g = 0; ok && g < 2; g += 1)
    {
        DIR* const d = opendir(dirs[g]);
        const struct dirent* ent = NULL;
        while (ok && d != NULL && (ent = readdir(d)) != NULL)
        {
            const size_t nlen = strlen(ent->d_name);
            if (nlen > 2 && strcmp(ent->d_name + nlen - 2, ".c") == 0)
            {
                if (count == cap)
                {
                    const uint32_t next = cap == 0 ? 128 : cap * 2;
                    char** const grown = realloc(lines, (size_t)next * sizeof(char*));
                    ok = grown != NULL;
                    if (ok)
                    {
                        lines = grown;
                        cap = next;
                    }
                }
                if (ok)
                {
                    char row[PATH_MAX + 128];
                    snprintf(row, sizeof(row), "%s/%.*s\t%s/%s\n", groups[g], (int)(nlen - 2), ent->d_name, dirs[g], ent->d_name);
                    lines[count] = strdup(row);
                    ok = lines[count] != NULL;
                    count += ok ? 1 : 0;
                }
            }
        }
        if (d != NULL)
        {
            (void)closedir(d);
        }
    }
    if (ok && count > 1)
    {
        qsort(lines, count, sizeof(char*), search_cmp_str);
    }
    ok = ok && count > 0;
    FILE* const f = ok ? fopen(out_path, "wb") : NULL;
    ok = ok && f != NULL;
    for (uint32_t i = 0; ok && i < count; i += 1)
    {
        ok = fputs(lines[i], f) != EOF;
    }
    if (f != NULL)
    {
        ok = fclose(f) == 0 && ok;
    }
    for (uint32_t i = 0; i < count; i += 1)
    {
        free(lines[i]);
    }
    free(lines);
    return ok;
}

static bool search_csv_contains(const char* csv, const char* item)
{
    bool found = csv == NULL || strcmp(csv, "all") == 0;
    if (!found && item != NULL)
    {
        const size_t ilen = strlen(item);
        const char* p = csv;
        while (*p != '\0' && !found)
        {
            const char* const comma = strchr(p, ',');
            const size_t len = comma != NULL ? (size_t)(comma - p) : strlen(p);
            found = len == ilen && memcmp(p, item, ilen) == 0;
            p = comma != NULL ? comma + 1 : p + len;
        }
    }
    return found;
}

// Confirms a wf_tokfuzz driver split against clang and gcc (-fsyntax-only), isolating reference crashes.
static const char* search_confirm_tokfuzz_split(const SearchRunCfg* cfg, const char* work_dir, const char* program)
{
    const char* verdict = "split";
    char src[PATH_MAX];
    char clog[PATH_MAX];
    char glog[PATH_MAX];
    snprintf(src, sizeof(src), "%s/split-confirm.c", work_dir);
    snprintf(clog, sizeof(clog), "%s/split-clang.log", work_dir);
    snprintf(glog, sizeof(glog), "%s/split-gcc.log", work_dir);
    if (program != NULL && program[0] != '\0' && search_write_file(src, program, strlen(program)))
    {
        char* c_argv[] = { (char*)cfg->clang, "-std=c17", "-fsyntax-only", "-w", src, NULL };
        char* g_argv[] = { (char*)cfg->gcc, "-std=c17", "-fsyntax-only", "-w", src, NULL };
        bool ct = false;
        bool gt = false;
        const int cst = search_exec(c_argv, clog, NULL, 15, &ct);
        const int gst = search_exec(g_argv, glog, NULL, 15, &gt);
        if (ct || gt || cst < 0 || gst < 0 || cst > 128 || gst > 128)
        {
            verdict = "reference";
        }
        else if (cst == 0 && gst == 0)
        {
            verdict = "refused";
        }
        else if ((cst == 0) != (gst == 0))
        {
            verdict = "disagree";
        }
    }
    return verdict;
}

static bool search_is_reportable_kind(const char* tool, const char* kind)
{
    return search_kind_is_defect(kind) || (strcmp(tool, "wf_tokfuzz") == 0 && strcmp(kind, "split") == 0);
}

static void search_record_observation(
    const SearchRunCfg* cfg,
    const SearchKnown* known,
    FILE* events_out,
    SearchCandList* cands,
    SearchRunStats* stats,
    const char* tool,
    const char* profile,
    const char* level,
    const char* mode_cmd,
    const char* token,
    const char* kind_in,
    const char* cause,
    const char* message,
    const char* program,
    const char* artifact,
    const char* work_dir)
{
    const char* kind = kind_in;
    if (strcmp(tool, "wf_tokfuzz") == 0 && strcmp(kind, "split") == 0)
    {
        kind = search_confirm_tokfuzz_split(cfg, work_dir, program);
    }
    char norm_msg[512];
    char key[65];
    search_normalize_message(message, norm_msg, sizeof(norm_msg));
    search_compute_key(tool, kind, cause, norm_msg, key);
    const SearchKnownRule* const match = search_match_known(known, tool, kind, cause, norm_msg);
    const SearchKnownRule* const raw_match = match != NULL ? match : search_match_known(known, tool, kind, cause, message);
    SearchDisp disp = raw_match != NULL ? raw_match->disp : SEARCH_DISP_NONE;
    const char* const ref = raw_match != NULL ? raw_match->ref : "-";
    if (disp == SEARCH_DISP_NONE && strcmp(kind, "disagree") == 0)
    {
        disp = SEARCH_DISP_ORACLE_SPLIT;
    }
    else if (disp == SEARCH_DISP_NONE && (strcmp(kind, "reference") == 0 || strcmp(kind, "invalid") == 0))
    {
        disp = SEARCH_DISP_REFERENCE_CRASH;
    }
    stats->obs_total += 1;
    if (disp == SEARCH_DISP_KNOWN_GAP)
    {
        stats->known_gap += 1;
    }
    else if (disp == SEARCH_DISP_KNOWN_FALLBACK)
    {
        stats->known_fallback += 1;
    }
    else if (disp == SEARCH_DISP_KNOWN_DEFECT)
    {
        stats->known_defect += 1;
    }
    else if (disp == SEARCH_DISP_ORACLE_SPLIT)
    {
        stats->oracle_split += 1;
    }
    else if (disp == SEARCH_DISP_REFERENCE_CRASH)
    {
        stats->reference_crash += 1;
    }
    else if (search_is_reportable_kind(tool, kind))
    {
        stats->new_reportable_hits += 1;
        SearchCandidate incoming = { 0 };
        snprintf(incoming.key, sizeof(incoming.key), "%s", key);
        snprintf(incoming.tool, sizeof(incoming.tool), "%s", tool);
        snprintf(incoming.kind, sizeof(incoming.kind), "%s", kind);
        snprintf(incoming.cause, sizeof(incoming.cause), "%s", cause);
        snprintf(incoming.profile, sizeof(incoming.profile), "%s", profile);
        snprintf(incoming.level, sizeof(incoming.level), "%s", level);
        snprintf(incoming.mode_cmd, sizeof(incoming.mode_cmd), "%s", mode_cmd);
        snprintf(incoming.token, sizeof(incoming.token), "%s", token);
        snprintf(incoming.norm_msg, sizeof(incoming.norm_msg), "%s", norm_msg);
        snprintf(incoming.message, sizeof(incoming.message), "%s", message);
        incoming.program = (char*)(program != NULL ? program : "");
        snprintf(incoming.artifact, sizeof(incoming.artifact), "%s", artifact != NULL ? artifact : "");
        snprintf(incoming.profiles_seen, sizeof(incoming.profiles_seen), "%s", profile);
        incoming.hits = 1;
        incoming.needs_shrink = strcmp(tool, "wf_gen") == 0 || strcmp(tool, "wf_calls") == 0 || strcmp(tool, "wf_fuzz") == 0;
        (void)search_cand_upsert(cands, &incoming);
    }
    else if (strcmp(kind, "fallback") == 0)
    {
        stats->new_fallback += 1;
    }
    else
    {
        stats->new_refused += 1;
    }
    if (events_out != NULL)
    {
        SearchBuf row = { 0 };
        search_buf_append_tsv(&row, tool);
        search_buf_putc(&row, '\t');
        search_buf_append_tsv(&row, profile);
        search_buf_putc(&row, '\t');
        search_buf_append_tsv(&row, level);
        search_buf_putc(&row, '\t');
        search_buf_append_tsv(&row, token);
        search_buf_putc(&row, '\t');
        search_buf_append_tsv(&row, kind);
        search_buf_putc(&row, '\t');
        search_buf_append_tsv(&row, cause);
        search_buf_putc(&row, '\t');
        search_buf_append_tsv(&row, search_disp_name(disp));
        search_buf_putc(&row, '\t');
        search_buf_append_tsv(&row, ref);
        search_buf_putc(&row, '\t');
        search_buf_append_tsv(&row, key);
        search_buf_putc(&row, '\t');
        search_buf_append_tsv(&row, norm_msg);
        search_buf_putc(&row, '\t');
        search_buf_append_tsv(&row, message);
        search_buf_putc(&row, '\n');
        (void)fwrite(search_buf_str(&row), 1, row.len, events_out);
        search_buf_free(&row);
    }
}

static bool search_consume_events_file(
    const SearchRunCfg* cfg,
    const SearchKnown* known,
    FILE* events_out,
    SearchCandList* cands,
    SearchRunStats* stats,
    const char* tool,
    const char* profile,
    const char* level,
    const char* mode_cmd,
    const char* events_path,
    const char* work_dir)
{
    size_t len = 0;
    char* const text = search_read_file(events_path, &len);
    bool saw_total = false;
    if (text != NULL)
    {
        char* p = text;
        while (*p != '\0')
        {
            char* const nl = strchr(p, '\n');
            if (nl != NULL)
            {
                *nl = '\0';
            }
            if (strncmp(p, "total\t", 6) == 0)
            {
                char* rest = p + 6;
                const char* const f_cases = strsep(&rest, "\t");
                const char* const f_comp = rest;
                uint64_t cases = 0;
                uint64_t comp = 0;
                if (search_parse_u64(f_cases, &cases) && search_parse_u64(f_comp, &comp))
                {
                    stats->cases_total += cases;
                    stats->cases_compared += comp;
                    saw_total = true;
                }
            }
            else if (*p != '\0')
            {
                char* rest = p;
                const char* cols[5];
                uint32_t c = 0;
                while (c < 5 && rest != NULL)
                {
                    cols[c++] = strsep(&rest, "\t");
                }
                if (c == 5)
                {
                    char* const tok = search_unescape_tsv(cols[0]);
                    char* const kind = search_unescape_tsv(cols[1]);
                    char* const cause = search_unescape_tsv(cols[2]);
                    char* const msg = search_unescape_tsv(cols[3]);
                    char* const prog = search_unescape_tsv(cols[4]);
                    search_record_observation(cfg, known, events_out, cands, stats,
                                              tool, profile, level, mode_cmd,
                                              tok, kind, cause, msg, prog, NULL, work_dir);
                    free(tok);
                    free(kind);
                    free(cause);
                    free(msg);
                    free(prog);
                }
            }
            if (nl == NULL)
            {
                break;
            }
            p = nl + 1;
        }
        free(text);
    }
    return saw_total;
}

static void search_parse_fuzz_crash(const char* log_text, char cause[64], char message[512])
{
    snprintf(cause, 64, "%s", "fuzz-crash");
    snprintf(message, 512, "%s", "libFuzzer crash");
    if (log_text != NULL)
    {
        const char* const ver = strstr(log_text, "--opt-verify: ");
        const char* const asan = strstr(log_text, "ERROR: AddressSanitizer: ");
        const char* const ubsan = strstr(log_text, "runtime error: ");
        if (ver != NULL)
        {
            snprintf(cause, 64, "%s", "opt-verify");
            snprintf(message, 512, "%.*s", (int)strcspn(ver, "\r\n"), ver);
        }
        else if (asan != NULL)
        {
            snprintf(cause, 64, "%s", "asan");
            snprintf(message, 512, "%.*s", (int)strcspn(asan, "\r\n"), asan);
        }
        else if (ubsan != NULL)
        {
            snprintf(cause, 64, "%s", "ubsan");
            snprintf(message, 512, "%.*s", (int)strcspn(ubsan, "\r\n"), ubsan);
        }
        else
        {
            const char* const frame = strstr(log_text, "src/");
            if (frame != NULL)
            {
                snprintf(message, 512, "%.*s", (int)strcspn(frame, "\r\n"), frame);
            }
        }
    }
}

static uint64_t search_parse_fuzz_execs(const char* log_text)
{
    uint64_t execs = 0;
    const char* p = log_text != NULL ? strstr(log_text, "stat::number_of_executed_units: ") : NULL;
    if (p != NULL)
    {
        p += 32;
        execs = strtoull(p, NULL, 10);
    }
    return execs;
}

static void search_run_fuzz_slice(
    const SearchRunCfg* cfg,
    const SearchKnown* known,
    FILE* events_out,
    SearchCandList* cands,
    SearchRunStats* stats,
    const char* host,
    const char* work_dir,
    uint32_t batch_idx,
    uint32_t seed,
    uint32_t slice_sec)
{
    char prefix[PATH_MAX];
    char log_path[PATH_MAX];
    char time_arg[64];
    char seed_arg[64];
    char prefix_arg[PATH_MAX + 32];
    char corpus_local[PATH_MAX];
    const char* const corpus = cfg->corpus_dir != NULL ? cfg->corpus_dir : corpus_local;
    snprintf(corpus_local, sizeof(corpus_local), "%s/fuzz-corpus", cfg->out_dir);
    (void)search_mkdir_p(corpus);
    snprintf(prefix, sizeof(prefix), "%s/fuzz-%u-", work_dir, batch_idx);
    snprintf(log_path, sizeof(log_path), "%s/fuzz-%u.log", work_dir, batch_idx);
    snprintf(time_arg, sizeof(time_arg), "-max_total_time=%u", slice_sec > 0 ? slice_sec : 1);
    snprintf(seed_arg, sizeof(seed_arg), "-seed=%u", seed);
    snprintf(prefix_arg, sizeof(prefix_arg), "-artifact_prefix=%s", prefix);
    char* argv[] = {
        (char*)cfg->wf_fuzz,
        time_arg,
        seed_arg,
        prefix_arg,
        "-print_final_stats=1",
        "-timeout=20",
        (char*)corpus,
        NULL,
    };
    bool timed = false;
    const int st = search_exec(argv, log_path, NULL, slice_sec + 30, &timed);
    char* const log = search_read_file(log_path, NULL);
    const uint64_t execs = search_parse_fuzz_execs(log);
    stats->fuzz_execs += execs;
    stats->cases_total += execs;
    stats->cases_compared += execs;
    if (st != 0)
    {
        char artifact[PATH_MAX] = { 0 };
        DIR* const d = opendir(work_dir);
        char match_prefix[64];
        snprintf(match_prefix, sizeof(match_prefix), "fuzz-%u-", batch_idx);
        const struct dirent* ent = NULL;
        while (d != NULL && (ent = readdir(d)) != NULL && artifact[0] == '\0')
        {
            if (strncmp(ent->d_name, match_prefix, strlen(match_prefix)) == 0 && strstr(ent->d_name, ".log") == NULL)
            {
                snprintf(artifact, sizeof(artifact), "%s/%s", work_dir, ent->d_name);
            }
        }
        if (d != NULL)
        {
            (void)closedir(d);
        }
        char cause[64];
        char message[512];
        search_parse_fuzz_crash(log, cause, message);
        char* const prog = artifact[0] != '\0' ? search_read_file(artifact, NULL) : NULL;
        char profile[64];
        char token[128];
        snprintf(profile, sizeof(profile), "%s/base/plain", host);
        snprintf(token, sizeof(token), "fuzz:%u:%u", seed, batch_idx);
        search_record_observation(cfg, known, events_out, cands, stats,
                                  "wf_fuzz", profile, "O2", cfg->wf_fuzz,
                                  token, "crash", cause, message, prog != NULL ? prog : "", artifact, work_dir);
        free(prog);
    }
    free(log);
}

typedef struct SearchTask SearchTask;
struct SearchTask
{
    uint32_t tool_kind; // 0=gen, 1=calls, 2=tokfuzz, 3=csmith, 4=fuzz
    uint32_t profile_idx;
    uint32_t sub_idx; // gen: mode*4 + level
};

static void search_shrink_candidates(const SearchRunCfg* cfg, SearchCandList* cands, SearchRunStats* stats, const char* work_dir, double total_deadline)
{
    for (uint32_t i = 0; i < cands->count; i += 1)
    {
        const double rem = total_deadline - search_now_mono();
        if (rem < 2.0)
        {
            break;
        }
        SearchCandidate* const c = &cands->items[i];
        if (!c->needs_shrink || c->shrunk)
        {
            continue;
        }
        const uint32_t slice = rem > 60.0 ? 60 : (uint32_t)rem;
        char ev_path[PATH_MAX];
        char log_path[PATH_MAX];
        snprintf(ev_path, sizeof(ev_path), "%s/shrink-%u.tsv", work_dir, i);
        snprintf(log_path, sizeof(log_path), "%s/shrink-%u.log", work_dir, i);
        (void)unlink(ev_path);
        bool ran = false;
        if (strcmp(c->tool, "wf_gen") == 0 && access(cfg->wf_gen, X_OK) == 0)
        {
            char* argv[] = {
                (char*)cfg->wf_gen, "replay", c->token, "--shrink",
                "--modes", (char*)cfg->modes_path, "--profile", c->profile, "--level", c->level,
                "--clang", (char*)cfg->clang, "--gcc", (char*)cfg->gcc,
                "--events", ev_path, NULL,
            };
            bool timed = false;
            (void)search_exec(argv, log_path, NULL, slice, &timed);
            ran = !timed;
        }
        else if (strcmp(c->tool, "wf_calls") == 0 && access(cfg->wf_calls, X_OK) == 0)
        {
            char* argv[] = {
                (char*)cfg->wf_calls, "replay", c->token, "--shrink",
                "--modes", (char*)cfg->modes_path, "--profile", c->profile,
                "--clang", (char*)cfg->clang, "--gcc", (char*)cfg->gcc,
                "--events", ev_path, NULL,
            };
            bool timed = false;
            (void)search_exec(argv, log_path, NULL, slice, &timed);
            ran = !timed;
        }
        else if (strcmp(c->tool, "wf_fuzz") == 0 && c->artifact[0] != '\0' && access(cfg->wf_fuzz, X_OK) == 0)
        {
            char min_path[PATH_MAX];
            char exact_arg[PATH_MAX + 32];
            char time_arg[64];
            snprintf(min_path, sizeof(min_path), "%s/shrink-fuzz-%u.bin", work_dir, i);
            snprintf(exact_arg, sizeof(exact_arg), "-exact_artifact_path=%s", min_path);
            snprintf(time_arg, sizeof(time_arg), "-max_total_time=%u", slice > 10 ? 10 : slice);
            char* argv[] = { (char*)cfg->wf_fuzz, "-minimize_crash=1", time_arg, exact_arg, c->artifact, NULL };
            bool timed = false;
            (void)search_exec(argv, log_path, NULL, slice, &timed);
            size_t mlen = 0;
            char* const min_prog = search_read_file(min_path, &mlen);
            if (min_prog != NULL && mlen > 0 && (c->program == NULL || mlen < strlen(c->program)))
            {
                free(c->program);
                c->program = min_prog;
                c->shrunk = true;
                stats->shrunk_count += 1;
            }
            else
            {
                free(min_prog);
            }
        }
        if (ran)
        {
            char* const text = search_read_file(ev_path, NULL);
            if (text != NULL)
            {
                char* p = text;
                while (*p != '\0')
                {
                    char* const nl = strchr(p, '\n');
                    if (nl != NULL)
                    {
                        *nl = '\0';
                    }
                    if (strncmp(p, "total\t", 6) != 0 && *p != '\0')
                    {
                        char* rest = p;
                        const char* cols[5];
                        uint32_t k = 0;
                        while (k < 5 && rest != NULL)
                        {
                            cols[k++] = strsep(&rest, "\t");
                        }
                        if (k == 5)
                        {
                            char* const st_tok = search_unescape_tsv(cols[0]);
                            char* const st_kind = search_unescape_tsv(cols[1]);
                            char* const st_cause = search_unescape_tsv(cols[2]);
                            char* const st_msg = search_unescape_tsv(cols[3]);
                            char* const st_prog = search_unescape_tsv(cols[4]);
                            if (strcmp(st_kind, c->kind) == 0 && strcmp(st_cause, c->cause) == 0)
                            {
                                char nm[512];
                                search_normalize_message(st_msg, nm, sizeof(nm));
                                snprintf(c->token, sizeof(c->token), "%s", st_tok);
                                snprintf(c->message, sizeof(c->message), "%s", st_msg);
                                snprintf(c->norm_msg, sizeof(c->norm_msg), "%s", nm);
                                search_compute_key(c->tool, c->kind, c->cause, c->norm_msg, c->key);
                                free(c->program);
                                c->program = st_prog;
                                c->shrunk = true;
                                stats->shrunk_count += 1;
                                free(st_tok);
                                free(st_kind);
                                free(st_cause);
                                free(st_msg);
                                break;
                            }
                            free(st_tok);
                            free(st_kind);
                            free(st_cause);
                            free(st_msg);
                            free(st_prog);
                        }
                    }
                    if (nl == NULL)
                    {
                        break;
                    }
                    p = nl + 1;
                }
                free(text);
            }
        }
    }
    // Re-deduplicate in case two candidates shrank to the same canonical key.
    SearchCandList merged = { 0 };
    for (uint32_t i = 0; i < cands->count; i += 1)
    {
        (void)search_cand_upsert(&merged, &cands->items[i]);
    }
    search_cand_list_free(cands);
    *cands = merged;
}

static bool search_write_candidates_tsv(const char* path, const SearchCandList* cands)
{
    SearchBuf b = { 0 };
    search_buf_puts(&b, "# key\thits\ttool\tkind\tcause\tprofile\tprofiles_seen\tlevel\tmode_cmd\ttoken\tnorm_msg\tmessage\tshrunk\tprogram\n");
    for (uint32_t i = 0; i < cands->count; i += 1)
    {
        const SearchCandidate* const c = &cands->items[i];
        char hits_buf[32];
        snprintf(hits_buf, sizeof(hits_buf), "%" PRIu64, c->hits);
        search_buf_append_tsv(&b, c->key);
        search_buf_putc(&b, '\t');
        search_buf_append_tsv(&b, hits_buf);
        search_buf_putc(&b, '\t');
        search_buf_append_tsv(&b, c->tool);
        search_buf_putc(&b, '\t');
        search_buf_append_tsv(&b, c->kind);
        search_buf_putc(&b, '\t');
        search_buf_append_tsv(&b, c->cause);
        search_buf_putc(&b, '\t');
        search_buf_append_tsv(&b, c->profile);
        search_buf_putc(&b, '\t');
        search_buf_append_tsv(&b, c->profiles_seen);
        search_buf_putc(&b, '\t');
        search_buf_append_tsv(&b, c->level);
        search_buf_putc(&b, '\t');
        search_buf_append_tsv(&b, c->mode_cmd);
        search_buf_putc(&b, '\t');
        search_buf_append_tsv(&b, c->token);
        search_buf_putc(&b, '\t');
        search_buf_append_tsv(&b, c->norm_msg);
        search_buf_putc(&b, '\t');
        search_buf_append_tsv(&b, c->message);
        search_buf_putc(&b, '\t');
        search_buf_puts(&b, c->shrunk ? "1" : "0");
        search_buf_putc(&b, '\t');
        search_buf_append_tsv(&b, c->program != NULL ? c->program : "");
        search_buf_putc(&b, '\n');
    }
    const bool ok = !b.oom && search_write_file(path, search_buf_str(&b), b.len);
    search_buf_free(&b);
    return ok;
}

static int search_cmd_run(int argc, char** argv)
{
    SearchRunCfg cfg = {
        .budget = 1800,
        .jobs = search_default_jobs(),
        .modes_path = "src/samples/compiler/search/modes.tsv",
        .known_path = "src/samples/compiler/search/known.tsv",
        .host_opt = "auto",
        .revision = getenv("GITHUB_SHA") != NULL ? getenv("GITHUB_SHA") : "unknown",
        .wf_gen = "build/wf_gen",
        .wf_calls = "build/wf_calls",
        .wf_tokfuzz = "build/wf_tokfuzz",
        .wf_opt_diff = "build/wf_opt_diff",
        .clang = "clang",
        .gcc = "gcc",
        .csmith = "csmith",
        .csmith_include = "/usr/include/csmith",
        .tools_filter = "all",
    };
    bool ok = true;
    for (int i = 2; ok && i < argc; i += 2)
    {
        const char* const k = argv[i];
        const char* const v = i + 1 < argc ? argv[i + 1] : NULL;
        uint64_t num = 0;
        ok = v != NULL;
        if (!ok)
        {
            fprintf(stderr, "search run: missing value for %s\n", k);
        }
        else if (strcmp(k, "--slot") == 0)
        {
            ok = search_parse_u64(v, &num) && num < 1000;
            cfg.slot = (uint32_t)num;
        }
        else if (strcmp(k, "--seed") == 0)
        {
            ok = search_parse_seed(v, &cfg.seed);
        }
        else if (strcmp(k, "--budget") == 0)
        {
            ok = search_parse_u64(v, &num) && num >= 2 && num <= 7200;
            cfg.budget = (uint32_t)num;
        }
        else if (strcmp(k, "--jobs") == 0)
        {
            ok = search_parse_u64(v, &num) && num >= 1 && num <= 16;
            cfg.jobs = (uint32_t)num;
        }
        else if (strcmp(k, "--batch-cases") == 0)
        {
            ok = search_parse_u64(v, &num) && num >= 1 && num <= 5000;
            cfg.batch_cases = (uint32_t)num;
        }
        else if (strcmp(k, "--max-batches") == 0)
        {
            ok = search_parse_u64(v, &num) && num <= 10000;
            cfg.max_batches = (uint32_t)num;
        }
        else if (strcmp(k, "--modes") == 0)
        {
            cfg.modes_path = v;
        }
        else if (strcmp(k, "--known") == 0)
        {
            cfg.known_path = v;
        }
        else if (strcmp(k, "--host") == 0)
        {
            ok = strcmp(v, "auto") == 0 || strcmp(v, "v3") == 0 || strcmp(v, "vector") == 0;
            cfg.host_opt = v;
        }
        else if (strcmp(k, "--revision") == 0)
        {
            cfg.revision = v;
        }
        else if (strcmp(k, "--version-hash") == 0)
        {
            cfg.version_hash = v;
        }
        else if (strcmp(k, "--out-dir") == 0)
        {
            cfg.out_dir = v;
        }
        else if (strcmp(k, "--corpus") == 0)
        {
            cfg.corpus_dir = v;
        }
        else if (strcmp(k, "--wf-gen") == 0)
        {
            cfg.wf_gen = v;
        }
        else if (strcmp(k, "--wf-calls") == 0)
        {
            cfg.wf_calls = v;
        }
        else if (strcmp(k, "--wf-tokfuzz") == 0)
        {
            cfg.wf_tokfuzz = v;
        }
        else if (strcmp(k, "--tokfuzz-list") == 0)
        {
            cfg.tokfuzz_list = v;
        }
        else if (strcmp(k, "--wf-opt-diff") == 0)
        {
            cfg.wf_opt_diff = v;
        }
        else if (strcmp(k, "--wf-fuzz") == 0)
        {
            cfg.wf_fuzz = v;
        }
        else if (strcmp(k, "--clang") == 0)
        {
            cfg.clang = v;
        }
        else if (strcmp(k, "--gcc") == 0)
        {
            cfg.gcc = v;
        }
        else if (strcmp(k, "--csmith") == 0)
        {
            cfg.csmith = v;
        }
        else if (strcmp(k, "--csmith-include") == 0)
        {
            cfg.csmith_include = v;
        }
        else if (strcmp(k, "--tools") == 0)
        {
            cfg.tools_filter = v;
        }
        else if (strcmp(k, "--profiles") == 0)
        {
            cfg.profiles_filter = v;
        }
        else
        {
            fprintf(stderr, "search run: unknown option %s\n", k);
            ok = false;
        }
    }
    ok = ok && cfg.seed != 0 && cfg.out_dir != NULL;
    SearchModes modes;
    SearchKnown known;
    char computed_vhash[65] = { 0 };
    ok = ok && search_load_modes(cfg.modes_path, &modes) && search_load_known(cfg.known_path, &known) && search_version_hash(cfg.modes_path, cfg.known_path, computed_vhash);
    if (ok)
    {
        const char* const host = strcmp(cfg.host_opt, "auto") == 0 ? (search_host_is_vector() ? "vector" : "v3") : cfg.host_opt;
        const char* const vhash = cfg.version_hash != NULL ? cfg.version_hash : computed_vhash;
        char default_fuzz[64];
        snprintf(default_fuzz, sizeof(default_fuzz), "build/wf_fuzz_opt_%s", host);
        if (cfg.wf_fuzz == NULL && access(default_fuzz, X_OK) == 0)
        {
            cfg.wf_fuzz = default_fuzz;
        }
        char work_dir[PATH_MAX];
        char events_path[PATH_MAX];
        char cands_path[PATH_MAX];
        char run_path[PATH_MAX];
        char sum_path[PATH_MAX];
        char tf_list_auto[PATH_MAX];
        snprintf(work_dir, sizeof(work_dir), "%s/work", cfg.out_dir);
        snprintf(events_path, sizeof(events_path), "%s/events.tsv", cfg.out_dir);
        snprintf(cands_path, sizeof(cands_path), "%s/candidates.tsv", cfg.out_dir);
        snprintf(run_path, sizeof(run_path), "%s/run.tsv", cfg.out_dir);
        snprintf(sum_path, sizeof(sum_path), "%s/summary.md", cfg.out_dir);
        snprintf(tf_list_auto, sizeof(tf_list_auto), "%s/tokfuzz-units.tsv", work_dir);
        ok = search_mkdir_p(cfg.out_dir) && search_mkdir_p(work_dir);
        FILE* const events_out = ok ? fopen(events_path, "wb") : NULL;
        ok = ok && events_out != NULL;
        if (ok)
        {
            fputs("# tool\tprofile\tlevel\ttoken\tkind\tcause\tdisposition\tref\tkey\tnorm_msg\tmessage\n", events_out);
            SearchTask tasks[512];
            uint32_t task_count = 0;
            uint32_t active_profiles[BUSTER_SEARCH_MAX_MODES];
            uint32_t ap_count = 0;
            for (uint32_t i = 0; i < modes.count; i += 1)
            {
                if (strcmp(modes.profiles[i].host, host) == 0 && search_csv_contains(cfg.profiles_filter, modes.profiles[i].name))
                {
                    active_profiles[ap_count++] = i;
                }
            }
            const bool use_gen = search_csv_contains(cfg.tools_filter, "gen") && access(cfg.wf_gen, X_OK) == 0;
            const bool use_calls = search_csv_contains(cfg.tools_filter, "calls") && access(cfg.wf_calls, X_OK) == 0;
            bool use_tokfuzz = search_csv_contains(cfg.tools_filter, "tokfuzz") && access(cfg.wf_tokfuzz, X_OK) == 0;
            const char* tf_list = cfg.tokfuzz_list;
            if (use_tokfuzz && tf_list == NULL)
            {
                if (search_build_tokfuzz_list(tf_list_auto))
                {
                    tf_list = tf_list_auto;
                }
                else
                {
                    use_tokfuzz = false;
                }
            }
            const bool use_csmith = search_csv_contains(cfg.tools_filter, "csmith") && access(cfg.wf_opt_diff, X_OK) == 0;
            const bool use_fuzz = search_csv_contains(cfg.tools_filter, "fuzz") && cfg.wf_fuzz != NULL && access(cfg.wf_fuzz, X_OK) == 0;
            // Interleave tools across the task wheel so even short budgets exercise every enabled tool.
            for (uint32_t p = 0; p < ap_count && task_count < 500; p += 1)
            {
                const uint32_t pi = active_profiles[p];
                if (use_gen)
                {
                    tasks[task_count++] = (SearchTask){
                        .tool_kind = 0,
                        .profile_idx = pi,
                        .sub_idx = 0,
                    };
                }
                if (use_calls && (strcmp(modes.profiles[pi].target, "base") == 0 ||
                                  strcmp(modes.profiles[pi].target, "v3") == 0 ||
                                  strcmp(modes.profiles[pi].target, "v4") == 0))
                {
                    tasks[task_count++] = (SearchTask){
                        .tool_kind = 1,
                        .profile_idx = pi,
                        .sub_idx = 0,
                    };
                }
                if (use_tokfuzz)
                {
                    tasks[task_count++] = (SearchTask){
                        .tool_kind = 2,
                        .profile_idx = pi,
                        .sub_idx = 0,
                    };
                }
                if (use_csmith)
                {
                    tasks[task_count++] = (SearchTask){
                        .tool_kind = 3,
                        .profile_idx = pi,
                        .sub_idx = 0,
                    };
                }
                if (use_fuzz && p == 0)
                {
                    tasks[task_count++] = (SearchTask){
                        .tool_kind = 4,
                        .profile_idx = pi,
                        .sub_idx = 0,
                    };
                }
                if (use_gen)
                {
                    tasks[task_count++] = (SearchTask){
                        .tool_kind = 0,
                        .profile_idx = pi,
                        .sub_idx = 1,
                    };
                    tasks[task_count++] = (SearchTask){
                        .tool_kind = 0,
                        .profile_idx = pi,
                        .sub_idx = 2,
                    };
                }
            }
            const double start_mono = search_now_mono();
            const uint32_t discover_sec = cfg.budget >= 10 ? (cfg.budget * 9) / 10 : (cfg.budget > 1 ? cfg.budget - 1 : 1);
            const double discover_deadline = start_mono + (double)discover_sec;
            const double total_deadline = start_mono + (double)cfg.budget;
            SearchCandList cands = { 0 };
            SearchRunStats stats = { 0 };
            uint32_t batch = 0;
            static const char* const gen_modes[3] = { "init", "expr", "wide" };
            static const char* const lv_names[4] = { "O0", "O1", "O2", "O3" };
            while (task_count > 0 && search_now_mono() < discover_deadline && (cfg.max_batches == 0 || batch < cfg.max_batches))
            {
                const double rem = discover_deadline - search_now_mono();
                if (rem < 1.0)
                {
                    break;
                }
                const uint32_t pass = batch / task_count;
                const uint32_t t_idx = (cfg.slot * 3 + batch) % task_count;
                const SearchTask* const task = &tasks[t_idx];
                const SearchProfile* const prof = &modes.profiles[task->profile_idx];
                const uint32_t bseed = ((cfg.seed + batch * 7919 - 1) % BUSTER_SEARCH_SEED_MASK) + 1;
                const uint32_t slice = rem > 90.0 ? 90 : (uint32_t)rem;
                char ev_file[PATH_MAX];
                char log_file[PATH_MAX];
                snprintf(ev_file, sizeof(ev_file), "%s/b%u.tsv", work_dir, batch);
                snprintf(log_file, sizeof(log_file), "%s/b%u.log", work_dir, batch);
                (void)unlink(ev_file);
                bool saw_total = true;
                if (task->tool_kind == 0)
                {
                    const uint32_t gm = task->sub_idx % 3;
                    const uint32_t lv = (pass + task->profile_idx + gm + cfg.slot) % 4;
                    const uint32_t ncases = cfg.batch_cases > 0 ? cfg.batch_cases : (cfg.budget < 60 ? 20 : 200);
                    char range[32];
                    char seed_s[32];
                    char jobs_s[16];
                    snprintf(range, sizeof(range), "1..%u", ncases);
                    snprintf(seed_s, sizeof(seed_s), "%u", bseed);
                    snprintf(jobs_s, sizeof(jobs_s), "%u", cfg.jobs);
                    char* cmd[] = {
                        (char*)cfg.wf_gen, "run", "--mode", (char*)gen_modes[gm], "--cases", range,
                        "--seed", seed_s, "--modes", (char*)cfg.modes_path, "--profile", (char*)prof->name,
                        "--level", (char*)lv_names[lv], "--no-shrink", "--jobs", jobs_s,
                        "--clang", (char*)cfg.clang, "--gcc", (char*)cfg.gcc, "--events", ev_file, NULL,
                    };
                    bool timed = false;
                    (void)search_exec(cmd, log_file, NULL, slice, &timed);
                    saw_total = !timed && search_consume_events_file(&cfg, &known, events_out, &cands, &stats,
                                                                     "wf_gen", prof->name, lv_names[lv], prof->cmd_display[lv], ev_file, work_dir);
                }
                else if (task->tool_kind == 1)
                {
                    const uint32_t ncases = cfg.batch_cases > 0 ? cfg.batch_cases : (cfg.budget < 60 ? 15 : 80);
                    char range[32];
                    char seed_s[32];
                    snprintf(range, sizeof(range), "1..%u", ncases);
                    snprintf(seed_s, sizeof(seed_s), "%u", bseed);
                    char* cmd[] = {
                        (char*)cfg.wf_calls, "run", "--config", (char*)prof->target, "--cases", range,
                        "--seed", seed_s, "--modes", (char*)cfg.modes_path, "--profile", (char*)prof->name,
                        "--no-shrink", "--jobs", "1", "--clang", (char*)cfg.clang, "--gcc", (char*)cfg.gcc,
                        "--events", ev_file, NULL,
                    };
                    bool timed = false;
                    (void)search_exec(cmd, log_file, NULL, slice, &timed);
                    saw_total = !timed && search_consume_events_file(&cfg, &known, events_out, &cands, &stats,
                                                                     "wf_calls", prof->name, "O0+O2", prof->cmd_display[2], ev_file, work_dir);
                }
                else if (task->tool_kind == 2)
                {
                    const uint32_t ncases = cfg.batch_cases > 0 ? cfg.batch_cases : (cfg.budget < 60 ? 15 : 40);
                    char cnt_s[32];
                    char seed_s[32];
                    char jobs_s[16];
                    snprintf(cnt_s, sizeof(cnt_s), "%u", ncases);
                    snprintf(seed_s, sizeof(seed_s), "%u", bseed);
                    snprintf(jobs_s, sizeof(jobs_s), "%u", cfg.jobs);
                    char* cmd[] = {
                        (char*)cfg.wf_tokfuzz, "run", "--modes", (char*)cfg.modes_path, "--profile", (char*)prof->name,
                        "--list", (char*)tf_list, "--seed", seed_s, "--cases", cnt_s, "--jobs", jobs_s,
                        "--events", ev_file, NULL,
                    };
                    bool timed = false;
                    (void)search_exec(cmd, log_file, NULL, slice, &timed);
                    saw_total = !timed && search_consume_events_file(&cfg, &known, events_out, &cands, &stats,
                                                                     "wf_tokfuzz", prof->name, "O0+O2", prof->cmd_display[2], ev_file, work_dir);
                }
                else if (task->tool_kind == 3)
                {
                    const uint32_t span = cfg.batch_cases > 0 ? (cfg.batch_cases < 16 ? cfg.batch_cases : 16) : (cfg.budget < 60 ? 4 : 8);
                    const uint32_t s_start = 100000 + ((bseed % 900000) * 16) + batch * 16;
                    char range[64];
                    char jobs_s[16];
                    snprintf(range, sizeof(range), "%u..%u", s_start, s_start + span - 1);
                    snprintf(jobs_s, sizeof(jobs_s), "%u", cfg.jobs);
                    char* cmd[] = {
                        (char*)cfg.wf_opt_diff, "csmith", "--seeds", range, "--modes", (char*)cfg.modes_path,
                        "--profile", (char*)prof->name, "--allow-refusals", "--jobs", jobs_s,
                        "--clang", (char*)cfg.clang, "--csmith", (char*)cfg.csmith,
                        "--csmith-include", (char*)cfg.csmith_include, "--events", ev_file, NULL,
                    };
                    bool timed = false;
                    (void)search_exec(cmd, log_file, NULL, slice, &timed);
                    saw_total = !timed && search_consume_events_file(&cfg, &known, events_out, &cands, &stats,
                                                                     "wf_opt_diff", prof->name, "O0..O3", prof->cmd_display[2], ev_file, work_dir);
                }
                else
                {
                    const uint32_t fslice = slice > 20 ? 20 : (cfg.budget < 60 && slice > 4 ? 4 : slice);
                    search_run_fuzz_slice(&cfg, &known, events_out, &cands, &stats, host, work_dir, batch, bseed, fslice);
                }
                stats.batches += 1;
                if (!saw_total)
                {
                    stats.incomplete_batches += 1;
                }
                batch += 1;
            }
            const double discover_elapsed = search_now_mono() - start_mono;
            const double shrink_start = search_now_mono();
            search_shrink_candidates(&cfg, &cands, &stats, work_dir, total_deadline);
            const double shrink_elapsed = search_now_mono() - shrink_start;
            const double wall_elapsed = search_now_mono() - start_mono;
            ok = fclose(events_out) == 0 && ok;
            ok = ok && search_write_candidates_tsv(cands_path, &cands);
            SearchBuf run_tsv = { 0 };
            char rbuf[1024];
            snprintf(rbuf, sizeof(rbuf),
                     "revision\t%s\nversion_hash\t%s\nhost\t%s\nslot\t%u\nseed\t%u\nbudget_sec\t%u\n"
                     "discover_sec\t%.2f\nshrink_sec\t%.2f\nwall_sec\t%.2f\ncpu_hours\t%.4f\n"
                     "batches\t%" PRIu64 "\nincomplete_batches\t%" PRIu64 "\ncases_total\t%" PRIu64 "\ncases_compared\t%" PRIu64 "\n"
                     "fuzz_execs\t%" PRIu64 "\nobs_total\t%" PRIu64 "\nknown_gap\t%" PRIu64 "\nknown_fallback\t%" PRIu64 "\n"
                     "known_defect\t%" PRIu64 "\noracle_split\t%" PRIu64 "\nreference_crash\t%" PRIu64 "\n"
                     "new_refused\t%" PRIu64 "\nnew_fallback\t%" PRIu64 "\nnew_reportable_hits\t%" PRIu64 "\n"
                     "unique_candidates\t%u\nshrunk_candidates\t%" PRIu64 "\n",
                     cfg.revision, vhash, host, cfg.slot, cfg.seed, cfg.budget,
                     discover_elapsed, shrink_elapsed, wall_elapsed, (wall_elapsed * (double)cfg.jobs) / 3600.0,
                     stats.batches, stats.incomplete_batches, stats.cases_total, stats.cases_compared,
                     stats.fuzz_execs, stats.obs_total, stats.known_gap, stats.known_fallback,
                     stats.known_defect, stats.oracle_split, stats.reference_crash,
                     stats.new_refused, stats.new_fallback, stats.new_reportable_hits,
                     cands.count, stats.shrunk_count);
            search_buf_puts(&run_tsv, rbuf);
            ok = ok && search_write_file(run_path, search_buf_str(&run_tsv), run_tsv.len);
            SearchBuf sum = { 0 };
            snprintf(rbuf, sizeof(rbuf),
                     "### Search slot %u (%s, seed %u)\n\n"
                     "- Revision: `%s` · Version: `%.12s`\n"
                     "- Wall: `%.1fs` (discover `%.1fs`, shrink `%.1fs`), batches: `%" PRIu64 "` (`%" PRIu64 "` incomplete)\n"
                     "- Cases: `%" PRIu64 "` total (`%" PRIu64 "` compared, `%" PRIu64 "` fuzz execs)\n"
                     "- Observations: `%" PRIu64 "` (`%" PRIu64 "` known gap, `%" PRIu64 "` known fallback, `%" PRIu64 "` known defect, "
                     "`%" PRIu64 "` oracle split, `%" PRIu64 "` reference crash, `%" PRIu64 "` unlisted refusal, `%" PRIu64 "` unlisted fallback)\n"
                     "- New reportable candidates: `%u` unique (`%" PRIu64 "` hits, `%" PRIu64 "` shrunk)\n",
                     cfg.slot, host, cfg.seed, cfg.revision, vhash,
                     wall_elapsed, discover_elapsed, shrink_elapsed, stats.batches, stats.incomplete_batches,
                     stats.cases_total, stats.cases_compared, stats.fuzz_execs,
                     stats.obs_total, stats.known_gap, stats.known_fallback, stats.known_defect,
                     stats.oracle_split, stats.reference_crash, stats.new_refused, stats.new_fallback,
                     cands.count, stats.new_reportable_hits, stats.shrunk_count);
            search_buf_puts(&sum, rbuf);
            ok = ok && search_write_file(sum_path, search_buf_str(&sum), sum.len);
            search_buf_free(&run_tsv);
            search_buf_free(&sum);
            search_cand_list_free(&cands);
        }
    }
    return ok ? 0 : 1;
}

// ---------------------------------------------------------------------------
// 7. Subcommand: report (exact deduplication against open GitHub issues)
// ---------------------------------------------------------------------------

typedef struct SearchReportCfg SearchReportCfg;
struct SearchReportCfg
{
    const char* in_dirs[BUSTER_SEARCH_MAX_IN_DIRS];
    uint32_t in_dir_count;
    const char* in_root;
    const char* repo;
    const char* revision;
    const char* known_path;
    const char* api_base;
    const char* issues_file;
    const char* out_dir;
    const char* label;
    uint32_t max_issues;
    bool dry_run;
};

static bool search_load_candidates_tsv(const char* path, SearchCandList* cands)
{
    char* const text = search_read_file(path, NULL);
    bool ok = text != NULL;
    if (ok)
    {
        char* p = text;
        while (*p != '\0')
        {
            char* const nl = strchr(p, '\n');
            if (nl != NULL)
            {
                *nl = '\0';
            }
            if (p[0] != '#' && p[0] != '\0')
            {
                char* rest = p;
                const char* cols[14];
                uint32_t c = 0;
                while (c < 14 && rest != NULL)
                {
                    cols[c++] = strsep(&rest, "\t");
                }
                if (c == 14)
                {
                    SearchCandidate item = { 0 };
                    char* const key = search_unescape_tsv(cols[0]);
                    char* const tool = search_unescape_tsv(cols[2]);
                    char* const kind = search_unescape_tsv(cols[3]);
                    char* const cause = search_unescape_tsv(cols[4]);
                    char* const prof = search_unescape_tsv(cols[5]);
                    char* const seen = search_unescape_tsv(cols[6]);
                    char* const lv = search_unescape_tsv(cols[7]);
                    char* const mcmd = search_unescape_tsv(cols[8]);
                    char* const tok = search_unescape_tsv(cols[9]);
                    char* const nmsg = search_unescape_tsv(cols[10]);
                    char* const msg = search_unescape_tsv(cols[11]);
                    char* const prog = search_unescape_tsv(cols[13]);
                    uint64_t hits = 1;
                    (void)search_parse_u64(cols[1], &hits);
                    snprintf(item.key, sizeof(item.key), "%s", key);
                    item.hits = hits > 0 ? hits : 1;
                    snprintf(item.tool, sizeof(item.tool), "%s", tool);
                    snprintf(item.kind, sizeof(item.kind), "%s", kind);
                    snprintf(item.cause, sizeof(item.cause), "%s", cause);
                    snprintf(item.profile, sizeof(item.profile), "%s", prof);
                    snprintf(item.profiles_seen, sizeof(item.profiles_seen), "%s", seen);
                    snprintf(item.level, sizeof(item.level), "%s", lv);
                    snprintf(item.mode_cmd, sizeof(item.mode_cmd), "%s", mcmd);
                    snprintf(item.token, sizeof(item.token), "%s", tok);
                    snprintf(item.norm_msg, sizeof(item.norm_msg), "%s", nmsg);
                    snprintf(item.message, sizeof(item.message), "%s", msg);
                    item.shrunk = strcmp(cols[12], "1") == 0;
                    item.program = prog;
                    (void)search_cand_upsert(cands, &item);
                    free(key);
                    free(tool);
                    free(kind);
                    free(cause);
                    free(prof);
                    free(seen);
                    free(lv);
                    free(mcmd);
                    free(tok);
                    free(nmsg);
                    free(msg);
                    free(prog);
                }
            }
            if (nl == NULL)
            {
                break;
            }
            p = nl + 1;
        }
        free(text);
    }
    return ok;
}

static void search_read_run_meta(const char* path, char revision[64], char vhash[65], uint64_t* cases, uint64_t* compared, double* cpu_hours)
{
    char* const text = search_read_file(path, NULL);
    if (text != NULL)
    {
        char* p = text;
        while (*p != '\0')
        {
            char* const nl = strchr(p, '\n');
            if (nl != NULL)
            {
                *nl = '\0';
            }
            char* const tab = strchr(p, '\t');
            if (tab != NULL)
            {
                *tab = '\0';
                const char* const val = tab + 1;
                uint64_t num = 0;
                if (strcmp(p, "revision") == 0 && revision[0] == '\0')
                {
                    snprintf(revision, 64, "%s", val);
                }
                else if (strcmp(p, "version_hash") == 0 && vhash[0] == '\0')
                {
                    snprintf(vhash, 65, "%s", val);
                }
                else if (strcmp(p, "cases_total") == 0 && search_parse_u64(val, &num))
                {
                    *cases += num;
                }
                else if (strcmp(p, "cases_compared") == 0 && search_parse_u64(val, &num))
                {
                    *compared += num;
                }
                else if (strcmp(p, "cpu_hours") == 0)
                {
                    *cpu_hours += strtod(val, NULL);
                }
            }
            if (nl == NULL)
            {
                break;
            }
            p = nl + 1;
        }
        free(text);
    }
}

static bool search_fetch_open_issues(const SearchReportCfg* cfg, const char* tmp_dir, SearchOpenSet* set)
{
    bool ok = true;
    if (cfg->issues_file != NULL)
    {
        char* const json = search_read_file(cfg->issues_file, NULL);
        uint32_t items = 0;
        ok = json != NULL && search_parse_issues_page(json, set, &items);
        free(json);
    }
    else
    {
        for (uint32_t page = 1; ok && page <= BUSTER_SEARCH_MAX_PAGES; page += 1)
        {
            char url[512];
            snprintf(url, sizeof(url), "%s/repos/%s/issues?state=open&per_page=100&page=%u", cfg->api_base, cfg->repo, page);
            char* body = NULL;
            const int code = search_http_call("GET", url, NULL, tmp_dir, &body);
            uint32_t items = 0;
            ok = code == 200 && body != NULL && search_parse_issues_page(body, set, &items);
            free(body);
            if (ok && items < 100)
            {
                break;
            }
        }
    }
    return ok;
}

static void search_build_issue_body(const SearchCandidate* c, const char* revision, const char* vhash, SearchBuf* body)
{
    char line[512];
    search_buf_puts(body, "## Classification (required)\n\n");
    search_buf_puts(body, "- [x] It concerns the wavefront engine (#4961)\n\n");
    search_buf_puts(body, "## Summary\n\n");
    snprintf(line, sizeof(line), "Hosted version-0 search (#5715, G1) found a new `%s` (`%s`) in `%s`.\n\n", c->kind, c->cause, c->tool);
    search_buf_puts(body, line);
    snprintf(line, sizeof(line), "- **Revision:** `%s`\n- **Version hash:** `%s`\n- **Profiles seen:** `%s`\n- **Mode command:** `%s`\n- **Token:** `%s`\n- **Observed hits:** `%" PRIu64 "` (%s)\n",
             revision, vhash[0] != '\0' ? vhash : "unknown", c->profiles_seen, c->mode_cmd, c->token, c->hits, c->shrunk ? "shrunk" : "unshrunk");
    search_buf_puts(body, line);
    search_buf_puts(body, "- **Diagnostic:** `");
    search_buf_puts(body, c->message);
    search_buf_puts(body, "`\n- **Normalized signature:** `");
    search_buf_puts(body, c->norm_msg);
    search_buf_puts(body, "`\n\n## Reproducer\n\n```c\n");
    const char* const prog = c->program != NULL ? c->program : "";
    const size_t plen = strlen(prog);
    search_buf_append(body, prog, plen > 16384 ? 16384 : plen);
    if (plen == 0 || prog[(plen > 16384 ? 16384 : plen) - 1] != '\n')
    {
        search_buf_putc(body, '\n');
    }
    search_buf_puts(body, "```\n\n");
    search_buf_puts(body, BUSTER_SEARCH_KEY_MARKER);
    search_buf_puts(body, c->key);
    search_buf_puts(body, " -->\n");
}

static bool search_post_issue(const SearchReportCfg* cfg, const SearchCandidate* c, const char* revision, const char* vhash, const char* tmp_dir, uint64_t* out_number)
{
    SearchBuf title = { 0 };
    SearchBuf body = { 0 };
    SearchBuf payload = { 0 };
    char tbuf[256];
    snprintf(tbuf, sizeof(tbuf), "Search: %s %s (%s): %.100s", c->tool, c->kind, c->cause, c->norm_msg);
    search_buf_puts(&title, tbuf);
    search_build_issue_body(c, revision, vhash, &body);
    search_buf_puts(&payload, "{\"title\":");
    search_buf_append_json(&payload, search_buf_str(&title));
    search_buf_puts(&payload, ",\"body\":");
    search_buf_append_json(&payload, search_buf_str(&body));
    if (cfg->label != NULL && cfg->label[0] != '\0')
    {
        search_buf_puts(&payload, ",\"labels\":[");
        search_buf_append_json(&payload, cfg->label);
        search_buf_putc(&payload, ']');
    }
    search_buf_putc(&payload, '}');
    char req_path[PATH_MAX];
    snprintf(req_path, sizeof(req_path), "%s/issue-post.json", tmp_dir);
    char url[512];
    snprintf(url, sizeof(url), "%s/repos/%s/issues", cfg->api_base, cfg->repo);
    bool ok = !payload.oom && search_write_file(req_path, search_buf_str(&payload), payload.len);
    char* resp = NULL;
    if (ok)
    {
        const int code = search_http_call("POST", url, req_path, tmp_dir, &resp);
        char html_url[256];
        ok = code == 201 && resp != NULL && search_parse_created_issue(resp, out_number, html_url, sizeof(html_url));
    }
    free(resp);
    search_buf_free(&title);
    search_buf_free(&body);
    search_buf_free(&payload);
    return ok;
}

static int search_cmd_report(int argc, char** argv)
{
    SearchReportCfg cfg = {
        .repo = "buster14a/buster",
        .known_path = "src/samples/compiler/search/known.tsv",
        .api_base = "https://api.github.com",
        .max_issues = 10,
    };
    bool ok = true;
    int i = 2;
    while (ok && i < argc)
    {
        const char* const k = argv[i];
        if (strcmp(k, "--dry-run") == 0)
        {
            cfg.dry_run = true;
            i += 1;
        }
        else
        {
            const char* const v = i + 1 < argc ? argv[i + 1] : NULL;
            uint64_t num = 0;
            ok = v != NULL;
            if (!ok)
            {
                fprintf(stderr, "search report: missing value for %s\n", k);
            }
            else if (strcmp(k, "--in-dir") == 0)
            {
                ok = cfg.in_dir_count < BUSTER_SEARCH_MAX_IN_DIRS;
                if (ok)
                {
                    cfg.in_dirs[cfg.in_dir_count++] = v;
                }
            }
            else if (strcmp(k, "--in-root") == 0)
            {
                cfg.in_root = v;
            }
            else if (strcmp(k, "--repo") == 0)
            {
                cfg.repo = v;
            }
            else if (strcmp(k, "--revision") == 0)
            {
                cfg.revision = v;
            }
            else if (strcmp(k, "--known") == 0)
            {
                cfg.known_path = v;
            }
            else if (strcmp(k, "--api-base") == 0)
            {
                cfg.api_base = v;
            }
            else if (strcmp(k, "--issues-file") == 0)
            {
                cfg.issues_file = v;
            }
            else if (strcmp(k, "--out-dir") == 0)
            {
                cfg.out_dir = v;
            }
            else if (strcmp(k, "--label") == 0)
            {
                cfg.label = v;
            }
            else if (strcmp(k, "--max-issues") == 0)
            {
                ok = search_parse_u64(v, &num) && num <= 100;
                cfg.max_issues = (uint32_t)num;
            }
            else
            {
                fprintf(stderr, "search report: unknown option %s\n", k);
                ok = false;
            }
            i += 2;
        }
    }
    char scanned[BUSTER_SEARCH_MAX_IN_DIRS][PATH_MAX];
    if (ok && cfg.in_root != NULL)
    {
        DIR* const d = opendir(cfg.in_root);
        ok = d != NULL;
        const struct dirent* ent = NULL;
        while (ok && (ent = readdir(d)) != NULL)
        {
            if (ent->d_name[0] != '.' && cfg.in_dir_count < BUSTER_SEARCH_MAX_IN_DIRS)
            {
                char cand_check[PATH_MAX];
                snprintf(scanned[cfg.in_dir_count], PATH_MAX, "%s/%s", cfg.in_root, ent->d_name);
                snprintf(cand_check, sizeof(cand_check), "%s/candidates.tsv", scanned[cfg.in_dir_count]);
                if (access(cand_check, R_OK) == 0)
                {
                    cfg.in_dirs[cfg.in_dir_count] = scanned[cfg.in_dir_count];
                    cfg.in_dir_count += 1;
                }
            }
        }
        if (d != NULL)
        {
            (void)closedir(d);
        }
    }
    SearchKnown known;
    ok = ok && cfg.out_dir != NULL && search_mkdir_p(cfg.out_dir) && search_load_known(cfg.known_path, &known);
    if (ok)
    {
        SearchCandList cands = { 0 };
        SearchOpenSet open_set = { 0 };
        char revision[64] = { 0 };
        char vhash[65] = { 0 };
        uint64_t total_cases = 0;
        uint64_t total_compared = 0;
        double total_cpu_hours = 0.0;
        if (cfg.revision != NULL)
        {
            snprintf(revision, sizeof(revision), "%s", cfg.revision);
        }
        for (uint32_t d = 0; ok && d < cfg.in_dir_count; d += 1)
        {
            char cp[PATH_MAX];
            char rp[PATH_MAX];
            snprintf(cp, sizeof(cp), "%s/candidates.tsv", cfg.in_dirs[d]);
            snprintf(rp, sizeof(rp), "%s/run.tsv", cfg.in_dirs[d]);
            search_read_run_meta(rp, revision, vhash, &total_cases, &total_compared, &total_cpu_hours);
            ok = search_load_candidates_tsv(cp, &cands);
        }
        if (revision[0] == '\0')
        {
            snprintf(revision, sizeof(revision), "%s", getenv("GITHUB_SHA") != NULL ? getenv("GITHUB_SHA") : "unknown");
        }
        char tmp_dir[PATH_MAX];
        snprintf(tmp_dir, sizeof(tmp_dir), "%s/http", cfg.out_dir);
        ok = ok && search_mkdir_p(tmp_dir) && search_fetch_open_issues(&cfg, tmp_dir, &open_set);
        SearchBuf report = { 0 };
        SearchBuf summary = { 0 };
        search_buf_puts(&report, "# key\taction\tissue\thits\ttool\tkind\tcause\tprofiles\ttoken\tnorm_msg\n");
        uint32_t opened = 0;
        uint32_t already_open = 0;
        uint32_t known_filtered = 0;
        uint32_t would_open = 0;
        uint32_t capped = 0;
        for (uint32_t k = 0; ok && k < cands.count; k += 1)
        {
            const SearchCandidate* const c = &cands.items[k];
            const SearchKnownRule* const kr = search_match_known(&known, c->tool, c->kind, c->cause, c->norm_msg);
            const char* action = "opened";
            char issue_col[32] = "-";
            if (kr != NULL)
            {
                action = "known";
                snprintf(issue_col, sizeof(issue_col), "%s", kr->ref);
                known_filtered += 1;
            }
            else
            {
                const uint64_t existing = search_open_set_find(&open_set, c->key);
                if (existing > 0)
                {
                    action = "already_open";
                    snprintf(issue_col, sizeof(issue_col), "#%" PRIu64, existing);
                    already_open += 1;
                }
                else if (cfg.dry_run)
                {
                    action = "would_open";
                    would_open += 1;
                }
                else if (opened >= cfg.max_issues)
                {
                    action = "capped";
                    capped += 1;
                }
                else
                {
                    uint64_t created = 0;
                    ok = search_post_issue(&cfg, c, revision, vhash, tmp_dir, &created);
                    if (ok)
                    {
                        (void)search_open_set_add(&open_set, c->key, created);
                        snprintf(issue_col, sizeof(issue_col), "#%" PRIu64, created);
                        opened += 1;
                    }
                }
            }
            char hbuf[32];
            snprintf(hbuf, sizeof(hbuf), "%" PRIu64, c->hits);
            search_buf_append_tsv(&report, c->key);
            search_buf_putc(&report, '\t');
            search_buf_append_tsv(&report, action);
            search_buf_putc(&report, '\t');
            search_buf_append_tsv(&report, issue_col);
            search_buf_putc(&report, '\t');
            search_buf_append_tsv(&report, hbuf);
            search_buf_putc(&report, '\t');
            search_buf_append_tsv(&report, c->tool);
            search_buf_putc(&report, '\t');
            search_buf_append_tsv(&report, c->kind);
            search_buf_putc(&report, '\t');
            search_buf_append_tsv(&report, c->cause);
            search_buf_putc(&report, '\t');
            search_buf_append_tsv(&report, c->profiles_seen);
            search_buf_putc(&report, '\t');
            search_buf_append_tsv(&report, c->token);
            search_buf_putc(&report, '\t');
            search_buf_append_tsv(&report, c->norm_msg);
            search_buf_putc(&report, '\n');
        }
        char sbuf[1024];
        snprintf(sbuf, sizeof(sbuf),
                 "## Hosted search report (version 0, #5715 G1)\n\n"
                 "- **Revision:** `%s` · **Version:** `%.12s` · **Slots:** `%u`\n"
                 "- **Cases:** `%" PRIu64 "` total (`%" PRIu64 "` compared) · **CPU hours:** `%.3f`\n"
                 "- **Unique candidates:** `%u` (`%u` opened, `%u` already open, `%u` known, `%u` would open, `%u` capped)\n",
                 revision, vhash[0] != '\0' ? vhash : "unknown", cfg.in_dir_count,
                 total_cases, total_compared, total_cpu_hours,
                 cands.count, opened, already_open, known_filtered, would_open, capped);
        search_buf_puts(&summary, sbuf);
        char rep_path[PATH_MAX];
        char sum_path[PATH_MAX];
        snprintf(rep_path, sizeof(rep_path), "%s/report.tsv", cfg.out_dir);
        snprintf(sum_path, sizeof(sum_path), "%s/summary.md", cfg.out_dir);
        ok = ok && search_write_file(rep_path, search_buf_str(&report), report.len);
        ok = ok && search_write_file(sum_path, search_buf_str(&summary), summary.len);
        search_buf_free(&report);
        search_buf_free(&summary);
        search_open_set_free(&open_set);
        search_cand_list_free(&cands);
    }
    return ok ? 0 : 1;
}

// ---------------------------------------------------------------------------
// 8. Subcommand: cohort (PROTOCOL.md operational measure)
// ---------------------------------------------------------------------------

typedef struct SearchWilson SearchWilson;
struct SearchWilson
{
    double rate;
    double low;
    double high;
};

static SearchWilson search_wilson_95(uint64_t k, uint64_t n)
{
    SearchWilson w = {
        .rate = 0.0,
        .low = 0.0,
        .high = 0.0,
    };
    if (n > 0)
    {
        const double dn = (double)n;
        const double p = (double)k / dn;
        const double z = BUSTER_SEARCH_WILSON_Z;
        const double z2 = z * z;
        const double denom = 1.0 + z2 / dn;
        const double center = (p + z2 / (2.0 * dn)) / denom;
        const double margin = (z * sqrt((p * (1.0 - p) + z2 / (4.0 * dn)) / dn)) / denom;
        w.rate = p;
        w.low = center - margin < 0.0 ? 0.0 : center - margin;
        w.high = center + margin > 1.0 ? 1.0 : center + margin;
    }
    return w;
}

typedef struct SearchPopStats SearchPopStats;
struct SearchPopStats
{
    uint64_t exposed_judged;
    uint64_t detected;
    uint64_t unexposed;
    uint64_t unjudged;
    double lags[1024];
    double cpus[1024];
    uint32_t lag_count;
};

static int search_cmp_double(const void* a, const void* b)
{
    const double da = *(const double*)a;
    const double db = *(const double*)b;
    return da < db ? -1 : da > db ? 1 : 0;
}

static double search_median_double(double* values, uint32_t count)
{
    double med = 0.0;
    if (count > 0)
    {
        qsort(values, count, sizeof(double), search_cmp_double);
        med = (count % 2 == 1) ? values[count / 2] : 0.5 * (values[count / 2 - 1] + values[count / 2]);
    }
    return med;
}

static int search_cmd_cohort(int argc, char** argv)
{
    const char* defects_path = NULL;
    const char* out_path = NULL;
    bool ok = true;
    for (int i = 2; ok && i < argc; i += 2)
    {
        const char* const k = argv[i];
        const char* const v = i + 1 < argc ? argv[i + 1] : NULL;
        ok = v != NULL;
        if (ok && strcmp(k, "--defects") == 0)
        {
            defects_path = v;
        }
        else if (ok && strcmp(k, "--out") == 0)
        {
            out_path = v;
        }
        else
        {
            ok = false;
        }
    }
    char* const text = ok && defects_path != NULL ? search_read_file(defects_path, NULL) : NULL;
    ok = ok && text != NULL;
    if (ok)
    {
        SearchPopStats pops[3] = { 0 }; // 0=stopped, 1=introduced, 2=older
        static const char* const pop_names[3] = { "stopped", "introduced", "older" };
        char* p = text;
        while (ok && *p != '\0')
        {
            char* const nl = strchr(p, '\n');
            if (nl != NULL)
            {
                *nl = '\0';
            }
            if (p[0] != '#' && p[0] != '\0')
            {
                char* rest = p;
                const char* cols[9];
                uint32_t c = 0;
                while (c < 9 && rest != NULL)
                {
                    cols[c++] = strsep(&rest, "\t");
                }
                ok = c == 9;
                if (ok)
                {
                    int pidx = strcmp(cols[1], "stopped") == 0 ? 0 : strcmp(cols[1], "introduced") == 0 ? 1 : strcmp(cols[1], "older") == 0 ? 2 : -1;
                    uint64_t exposed = 0;
                    uint64_t detected = 0;
                    uint64_t t_intro = 0;
                    uint64_t t_det = 0;
                    uint64_t judged = 0;
                    ok = pidx >= 0 &&
                         search_parse_u64(cols[2], &exposed) && exposed <= 1 &&
                         search_parse_u64(cols[3], &detected) && detected <= 1 &&
                         search_parse_u64(cols[4], &t_intro) &&
                         search_parse_u64(cols[5], &t_det) &&
                         search_parse_u64(cols[7], &judged) && judged <= 1;
                    if (ok)
                    {
                        SearchPopStats* const ps = &pops[pidx];
                        if (judged == 0)
                        {
                            ps->unjudged += 1;
                        }
                        else if (exposed == 0)
                        {
                            ps->unexposed += 1;
                        }
                        else
                        {
                            ps->exposed_judged += 1;
                            if (detected == 1)
                            {
                                ps->detected += 1;
                                if (ps->lag_count < 1024)
                                {
                                    const double lag_h = t_det >= t_intro ? (double)(t_det - t_intro) / 3600.0 : 0.0;
                                    ps->lags[ps->lag_count] = lag_h;
                                    ps->cpus[ps->lag_count] = strtod(cols[6], NULL);
                                    ps->lag_count += 1;
                                }
                            }
                        }
                    }
                }
            }
            if (nl == NULL)
            {
                break;
            }
            p = nl + 1;
        }
        if (ok)
        {
            SearchBuf out = { 0 };
            search_buf_puts(&out, "population\texposed_judged\tdetected\tmissed\trate\twilson95_lo\twilson95_hi\tunexposed\tunjudged\tmedian_lag_h\tmedian_cpu_h\n");
            for (uint32_t i = 0; i < 3; i += 1)
            {
                SearchPopStats* const ps = &pops[i];
                const SearchWilson w = search_wilson_95(ps->detected, ps->exposed_judged);
                const double med_lag = search_median_double(ps->lags, ps->lag_count);
                const double med_cpu = search_median_double(ps->cpus, ps->lag_count);
                char row[256];
                snprintf(row, sizeof(row), "%s\t%" PRIu64 "\t%" PRIu64 "\t%" PRIu64 "\t%.4f\t%.4f\t%.4f\t%" PRIu64 "\t%" PRIu64 "\t%.2f\t%.2f\n",
                         pop_names[i], ps->exposed_judged, ps->detected, ps->exposed_judged - ps->detected,
                         w.rate, w.low, w.high, ps->unexposed, ps->unjudged, med_lag, med_cpu);
                search_buf_puts(&out, row);
            }
            if (out_path != NULL)
            {
                ok = search_write_file(out_path, search_buf_str(&out), out.len);
            }
            else
            {
                fputs(search_buf_str(&out), stdout);
            }
            search_buf_free(&out);
        }
        free(text);
    }
    return ok ? 0 : 1;
}

// ---------------------------------------------------------------------------
// 9. Built-in self-test and main
// ---------------------------------------------------------------------------

static int search_self_test(void)
{
    bool ok = true;
    // 1. Glob matching.
    ok = ok && search_glob_match("*-fPIC*", "error: -fPIC is incompatible");
    ok = ok && !search_glob_match("*-fPIC*", "error: -fPIE is incompatible");
    ok = ok && search_glob_match("a?c*e", "abc123e");
    ok = ok && search_glob_match("*", "anything");
    ok = ok && !search_glob_match("exact", "exact2");

    // 2. Message normalization and canonical key stability across volatile case details.
    char n1[512];
    char n2[512];
    char n3[512];
    char k1[65];
    char k2[65];
    char k3[65];
    search_normalize_message("bytes from 0: 01 02 03 04, clang's ff 02 03 04", n1, sizeof(n1));
    search_normalize_message("bytes from 16: aa bb cc dd, clang's 11 22 33 44", n2, sizeof(n2));
    search_normalize_message("the size is 8, clang's 16", n3, sizeof(n3));
    search_compute_key("wf_gen", "wrong", "expr-O2", n1, k1);
    search_compute_key("wf_gen", "wrong", "expr-O2", n2, k2);
    search_compute_key("wf_gen", "wrong", "expr-O2", n3, k3);
    ok = ok && strcmp(k1, k2) == 0 && strcmp(k1, k3) != 0;

    char c1[512];
    char c2[512];
    search_normalize_message("argument 1 (long) is 0x7ffc1111, not 0x3810", c1, sizeof(c1));
    search_normalize_message("argument 14 (long) is 0x7ffd9999, not 0x4242", c2, sizeof(c2));
    ok = ok && strcmp(c1, c2) == 0 && strcmp(c1, "argument <N> (long) is <HEX>, not <HEX>") == 0;

    // 3. Seed derivation is always non-zero 24-bit and distinct across slots.
    const uint32_t s0 = search_derive_seed("abc123", 42, 1, 0, 0);
    const uint32_t s1 = search_derive_seed("abc123", 42, 1, 1, 0);
    ok = ok && s0 >= 1 && s0 <= BUSTER_SEARCH_SEED_MASK && s1 >= 1 && s1 <= BUSTER_SEARCH_SEED_MASK && s0 != s1;

    // 4. Open-issue key parser skips PRs and extracts exact 64-hex keys.
    SearchOpenSet open_set = { 0 };
    uint32_t parsed_items = 0;
    char sample_json[512];
    snprintf(sample_json, sizeof(sample_json),
             "[{\"number\":901,\"body\":\"hi\\n<!-- buster-search-key: %s -->\\n\"},"
             "{\"number\":902,\"pull_request\":{},\"body\":\"<!-- buster-search-key: %s -->\"}]",
             k1, k3);
    ok = ok && search_parse_issues_page(sample_json, &open_set, &parsed_items);
    ok = ok && parsed_items == 2 && search_open_set_find(&open_set, k1) == 901 && search_open_set_find(&open_set, k3) == 0;
    search_open_set_free(&open_set);

    // 5. Merge queue JSON parser.
    uint64_t qn = 99;
    ok = ok && search_parse_merge_queue_count("{\"data\":{\"repository\":{\"mergeQueue\":{\"entries\":{\"totalCount\":0}}}}}", &qn) && qn == 0;
    ok = ok && search_parse_merge_queue_count("{\"data\":{\"repository\":{\"mergeQueue\":{\"entries\":{\"totalCount\":3}}}}}", &qn) && qn == 3;
    ok = ok && search_parse_merge_queue_count("{\"data\":{\"repository\":{\"mergeQueue\":null}}}", &qn) && qn == 0;
    ok = ok && !search_parse_merge_queue_count("{\"errors\":[{\"message\":\"boom\"}]}", &qn);

    // 6. Wilson 95% score interval bounds (4/10 -> [0.1682, 0.6873]).
    const SearchWilson w = search_wilson_95(4, 10);
    ok = ok && fabs(w.rate - 0.4) < 1e-6 && fabs(w.low - 0.1682) < 0.001 && fabs(w.high - 0.6873) < 0.001;

    printf("search --self-test: %s\n", ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}

int main(int argc, char** argv)
{
    int status = 2;
    const char* const cmd = argc >= 2 ? argv[1] : "";
    if (strcmp(cmd, "host") == 0 && argc == 2)
    {
        printf("%s\n", search_host_is_vector() ? "vector" : "v3");
        status = 0;
    }
    else if (strcmp(cmd, "plan") == 0)
    {
        status = search_cmd_plan(argc, argv);
    }
    else if (strcmp(cmd, "run") == 0)
    {
        status = search_cmd_run(argc, argv);
    }
    else if (strcmp(cmd, "report") == 0)
    {
        status = search_cmd_report(argc, argv);
    }
    else if (strcmp(cmd, "cohort") == 0)
    {
        status = search_cmd_cohort(argc, argv);
    }
    else if (strcmp(cmd, "--self-test") == 0 && argc == 2)
    {
        status = search_self_test();
    }
    else
    {
        fprintf(stderr, "usage: search host | plan ... | run ... | report ... | cohort ... | --self-test\n");
    }
    return status;
}
