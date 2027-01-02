// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Token-mutation differential fuzzer for buster-cc vs buster-opt -O2 (#6325, part of #6089).
//
// Takes valid C source files, mutates one or two random tokens outside preprocessor directives
// (drop, repeat, swap, replace, insert), compiles each mutant with buster-cc and buster-opt -O2,
// and reports every mutant where only one driver refuses, their refusal messages differ, or either
// driver crashes, times out, or violates the exit/output contract.
//
// Each mutant is seeded from (seed, unit_name, unit_case) so adding or removing a unit in the input
// list never changes any other unit's mutants. With --select K/M, units are chosen by a hash of
// (seed, unit_name), so adding or removing a unit changes only that unit's own cases.
//
//   wf_tokfuzz [run] [options] [FILE.c...]
//   wf_tokfuzz replay SEED:UNIT:CASE [options] [FILE.c...]
//   wf_tokfuzz self-test [--cc BIN] [--opt BIN]
//
// Options:
//   --cc BIN           buster-cc binary (default: build/buster-cc)
//   --opt BIN          buster-opt binary (default: build/buster-opt)
//   --seed N           PRNG seed (uint64, default: 1)
//   --seconds N        wall-clock budget in seconds (default: 10 when --cases/--per-unit are unset)
//   --cases N          exact total number of mutants to test across selected units
//   --per-unit N       exact number of mutants to test per selected unit (0..N-1)
//   --select K/M       select units whose hash(seed, unit_name) % M < K
//   --jobs N           parallel worker processes (default: CPU affinity count, capped at 4)
//   --list FILE        TSV of units: NAME<tab>PATH[<tab>FLAG...]
//   --known FILE       TSV of known differences on main (each witness is checked; resolved rows fail)
//   --flag ARG         extra compiler flag for positional files (repeatable)
//   --max-bytes N      skip input files larger than N bytes (default: 262144, 0 = unlimited)
//   --max-findings N   stop after N unexpected findings (default: 20, 0 = unlimited)
//   --timeout N        per-compile timeout in seconds (default: 10)
//   --dir DIR          directory for saved failing mutants and logs (kept when set)
//   --print-mutant     in replay mode, print the mutated source to stdout
//
// Layout: PRNG and helpers; C tokenizer; mutation planner and emitter; driver runner and verdict
// normalizer; known-differences table; input loader and unit selector; parallel campaign runner and
// reporting; planted-fault self-test; main.
#define _GNU_SOURCE
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <limits.h>
#include <sched.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include "search.h"

#define BUSTER_TF_MAX_FLAGS 64u
#define BUSTER_TF_MAX_JOBS 32u
#define BUSTER_TF_MAX_PATCHES 4u
#define BUSTER_TF_MAX_FINDINGS 256u
#define BUSTER_TF_DEFAULT_MAX_BYTES 262144u
#define BUSTER_TF_DEFAULT_TIMEOUT 10u
#define BUSTER_TF_TIMEOUT_RC (128 + SIGALRM)
#define BUSTER_TF_COUNT(a) ((uint32_t)(sizeof(a) / sizeof((a)[0])))

typedef struct TfToken TfToken;
struct TfToken
{
    uint32_t offset;
    uint32_t length;
};

typedef struct TfUnit TfUnit;
struct TfUnit
{
    char* name;
    char* path;
    char* dir;
    char* text;
    size_t size;
    uint64_t name_hash;
    uint64_t order_key;
    char* flags[BUSTER_TF_MAX_FLAGS];
    uint32_t flag_count;
    TfToken* tokens;
    uint32_t token_count;
};

typedef struct TfSelItem TfSelItem;
struct TfSelItem
{
    uint32_t unit_idx;
    uint64_t order_key;
    const char* name;
};

typedef enum TfMutKind
{
    TF_MUT_DROP,
    TF_MUT_REPEAT,
    TF_MUT_SWAP,
    TF_MUT_REPLACE,
    TF_MUT_INSERT,
    TF_MUT_COUNT,
} TfMutKind;

typedef struct TfPatch TfPatch;
struct TfPatch
{
    uint32_t tok_idx;
    const char* rep;
    uint32_t rep_len;
    bool keep_after;
    bool repeat_orig;
};

typedef struct TfPlan TfPlan;
struct TfPlan
{
    uint32_t unit_idx;
    uint64_t unit_case;
    uint32_t edit_count;
    uint32_t patch_count;
    TfPatch patches[BUSTER_TF_MAX_PATCHES];
    char desc[256];
};

typedef enum TfOutcome
{
    TF_OUT_ACCEPT,
    TF_OUT_REFUSE,
    TF_OUT_CRASH,
    TF_OUT_TIMEOUT,
    TF_OUT_BAD,
} TfOutcome;

typedef struct TfSaid TfSaid;
struct TfSaid
{
    TfOutcome outcome;
    int rc;
    char message[512];
};

typedef enum TfDiffKind
{
    TF_DIFF_NONE,
    TF_DIFF_SPLIT,
    TF_DIFF_MESSAGE,
    TF_DIFF_CRASH,
    TF_DIFF_TIMEOUT,
    TF_DIFF_BAD,
} TfDiffKind;

typedef enum TfKnownScope
{
    TF_KNOWN_CASE,
    TF_KNOWN_MATCH,
} TfKnownScope;

typedef struct TfKnownRow TfKnownRow;
struct TfKnownRow
{
    uint32_t line_no;
    uint64_t seed;
    char unit_name[256];
    uint64_t unit_case;
    TfKnownScope scope;
    TfDiffKind kind;
    TfOutcome cc_outcome;
    char cc_pat[256];
    TfOutcome opt_outcome;
    char opt_pat[256];
    char issue[32];
    char note[256];
};

typedef struct TfFinding TfFinding;
struct TfFinding
{
    uint64_t order_key;
    uint64_t unit_case;
    uint32_t unit_idx;
    TfDiffKind kind;
    TfSaid cc;
    TfSaid opt;
    char desc[256];
    char saved_path[PATH_MAX];
};

typedef struct TfShared TfShared;
struct TfShared
{
    _Atomic uint64_t next_case;
    _Atomic uint64_t done_cases;
    _Atomic uint64_t both_accept;
    _Atomic uint64_t both_refuse;
    _Atomic uint64_t known_hits;
    _Atomic uint32_t finding_count;
    _Atomic uint32_t worker_errors;
    _Atomic bool hit_max_findings;
    _Atomic bool stop;
    TfFinding findings[BUSTER_TF_MAX_FINDINGS];
};

typedef struct TfCfg TfCfg;
struct TfCfg
{
    char self[PATH_MAX];
    const char* cc_bin[BUSTER_SEARCH_ARGS + 4];
    uint32_t cc_words;
    const char* opt_bin[BUSTER_SEARCH_ARGS + 4];
    uint32_t opt_words;
    bool opt_adds_o2;
    bool has_legacy_driver;
    const char* clang_bin;
    const char* gcc_bin;
    WfSearch search;
    const char* list_path;
    const char* unit_file_path;
    const char* known_path;
    const char* out_dir;
    const char* worker_fault;
    char work_dir[PATH_MAX];
    bool own_work_dir;
    bool print_mutant;
    uint64_t seed;
    uint64_t cases;
    bool has_cases;
    uint64_t per_unit;
    bool has_per_unit;
    uint32_t select_num;
    uint32_t select_den;
    bool has_select;
    double seconds;
    bool has_seconds;
    uint32_t jobs;
    uint32_t max_bytes;
    uint32_t max_findings;
    uint32_t timeout_sec;
    const char* extra_flags[BUSTER_TF_MAX_FLAGS];
    uint32_t extra_flag_count;
    const char** pos_files;
    uint32_t pos_file_count;
    TfUnit* units;
    uint32_t unit_count;
    uint32_t unit_cap;
    uint32_t* selected;
    uint32_t selected_count;
    TfKnownRow* known;
    uint32_t known_count;
    uint32_t known_cap;
};

// Curated C tokens for replace and insert mutations. None starts with '#' so a mutation
// never fabricates a preprocessor directive.
static const char* const tf_vocab[] = {
    "int",
    "void",
    "char",
    "short",
    "long",
    "unsigned",
    "signed",
    "float",
    "double",
    "_Bool",
    "__int128",
    "_Complex",
    "const",
    "volatile",
    "restrict",
    "_Atomic",
    "static",
    "extern",
    "inline",
    "typedef",
    "register",
    "auto",
    "struct",
    "union",
    "enum",
    "sizeof",
    "_Alignof",
    "_Generic",
    "_Static_assert",
    "__typeof__",
    "__auto_type",
    "return",
    "goto",
    "break",
    "continue",
    "if",
    "else",
    "switch",
    "case",
    "default",
    "for",
    "while",
    "do",
    "*",
    "&",
    "->",
    ".",
    "[",
    "]",
    "(",
    ")",
    "{",
    "}",
    ";",
    ",",
    ":",
    "?",
    "=",
    "==",
    "!=",
    "+=",
    "-=",
    "*=",
    "/=",
    "++",
    "--",
    "+",
    "-",
    "/",
    "%",
    "~",
    "!",
    "&&",
    "||",
    "<<",
    ">>",
    "<",
    ">",
    "<=",
    ">=",
    "^",
    "|",
    "...",
    "0",
    "1",
    "1.0",
    "\"s\"",
    "'a'",
    "wf_undef_tok",
};

// ---------------------------------------------------------------------------
// 1. PRNG, hashing, time, and file helpers
// ---------------------------------------------------------------------------

static double tf_now_sec(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

static uint64_t tf_mix64(uint64_t x)
{
    x += UINT64_C(0x9e3779b97f4a7c15);
    x = (x ^ (x >> 30)) * UINT64_C(0xbf58476d1ce4e5b9);
    x = (x ^ (x >> 27)) * UINT64_C(0x94d049bb133111eb);
    return x ^ (x >> 31);
}

static uint64_t tf_hash_name(const char* name)
{
    uint64_t h = UINT64_C(14695981039346656037);
    for (const unsigned char* p = (const unsigned char*)name; *p != '\0'; p += 1u)
    {
        h ^= (uint64_t)*p;
        h *= UINT64_C(1099511628211);
    }
    return tf_mix64(h);
}

static uint64_t tf_rng_next(uint64_t* state)
{
    *state += UINT64_C(0x9e3779b97f4a7c15);
    return tf_mix64(*state);
}

static uint32_t tf_rng_bound(uint64_t* state, uint32_t bound)
{
    return bound <= 1u ? 0u : (uint32_t)(tf_rng_next(state) % (uint64_t)bound);
}

static uint32_t tf_default_jobs(void)
{
    cpu_set_t set;
    CPU_ZERO(&set);
    int n = 1;
    if (sched_getaffinity(0, sizeof(set), &set) == 0)
    {
        n = CPU_COUNT(&set);
    }
    else
    {
        const long cpus = sysconf(_SC_NPROCESSORS_ONLN);
        n = cpus > 0 ? (int)cpus : 1;
    }
    return n < 1 ? 1u : n > 4 ? 4u : (uint32_t)n;
}

static bool tf_parse_u64_exact(const char* s, size_t len, uint64_t* out)
{
    bool ok = len > 0u && len <= 20u;
    uint64_t val = 0u;
    for (size_t i = 0u; ok && i < len; i += 1u)
    {
        if (s[i] < '0' || s[i] > '9')
        {
            ok = false;
        }
        else
        {
            const uint64_t digit = (uint64_t)(s[i] - '0');
            if (val > (UINT64_MAX - digit) / 10u)
            {
                ok = false;
            }
            else
            {
                val = val * 10u + digit;
            }
        }
    }
    if (ok)
    {
        *out = val;
    }
    return ok;
}

static bool tf_parse_spec(const char* spec, uint64_t* out_seed, char* out_unit, size_t unit_cap, uint64_t* out_case)
{
    const char* const c1 = strchr(spec, ':');
    const char* const c2 = c1 != NULL ? strrchr(spec, ':') : NULL;
    bool ok = c1 != NULL && c2 != NULL && c1 < c2;
    if (ok)
    {
        const size_t seed_len = (size_t)(c1 - spec);
        const size_t unit_len = (size_t)(c2 - (c1 + 1));
        const size_t case_len = strlen(c2 + 1);
        ok = unit_len > 0u && unit_len < unit_cap && tf_parse_u64_exact(spec, seed_len, out_seed) && tf_parse_u64_exact(c2 + 1, case_len, out_case);
        if (ok)
        {
            memcpy(out_unit, c1 + 1, unit_len);
            out_unit[unit_len] = '\0';
        }
    }
    return ok;
}

static bool tf_parse_ratio(const char* s, uint32_t* out_num, uint32_t* out_den)
{
    const char* const slash = strchr(s, '/');
    uint64_t num = 0u;
    uint64_t den = 0u;
    const bool ok = slash != NULL && tf_parse_u64_exact(s, (size_t)(slash - s), &num) && tf_parse_u64_exact(slash + 1, strlen(slash + 1), &den) && num > 0u && den > 0u && num <= den && den <= UINT32_MAX;
    if (ok)
    {
        *out_num = (uint32_t)num;
        *out_den = (uint32_t)den;
    }
    return ok;
}

static void tf_sanitize_name(const char* name, char* out, size_t cap)
{
    size_t j = 0u;
    for (size_t i = 0u; name[i] != '\0' && j + 1u < cap; i += 1u)
    {
        const unsigned char c = (unsigned char)name[i];
        const bool safe = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.';
        out[j++] = safe ? (char)c : '_';
    }
    out[j] = '\0';
}

static bool tf_path_exists(const char* path)
{
    struct stat st;
    return path != NULL && path[0] != '\0' && stat(path, &st) == 0;
}

static bool tf_mkdir_p(const char* dir)
{
    bool ok = true;
    char buf[PATH_MAX];
    const size_t n = strlen(dir);
    if (n == 0u || n >= sizeof(buf))
    {
        ok = false;
    }
    else
    {
        memcpy(buf, dir, n + 1u);
        for (size_t i = 1u; i < n && ok; i += 1u)
        {
            if (buf[i] == '/')
            {
                buf[i] = '\0';
                if (mkdir(buf, 0755) != 0 && errno != EEXIST)
                {
                    ok = false;
                }
                buf[i] = '/';
            }
        }
        if (ok)
        {
            ok = mkdir(buf, 0755) == 0 || errno == EEXIST;
        }
    }
    return ok;
}

static void tf_remove_flat_dir(const char* dir)
{
    DIR* const d = opendir(dir);
    const struct dirent* de = NULL;
    while (d != NULL && (de = readdir(d)) != NULL)
    {
        if (de->d_name[0] != '.')
        {
            (void)unlinkat(dirfd(d), de->d_name, 0);
        }
    }
    if (d != NULL)
    {
        (void)closedir(d);
    }
    (void)rmdir(dir);
}

static char* tf_read_file(const char* path, size_t max_bytes, size_t* out_size, bool* skipped_large)
{
    char* data = NULL;
    *out_size = 0u;
    if (skipped_large != NULL)
    {
        *skipped_large = false;
    }
    const int fd = open(path, O_RDONLY);
    struct stat st;
    if (fd >= 0 && fstat(fd, &st) == 0 && S_ISREG(st.st_mode))
    {
        if (max_bytes != 0u && (size_t)st.st_size > max_bytes)
        {
            if (skipped_large != NULL)
            {
                *skipped_large = true;
            }
        }
        else if (st.st_size >= 0)
        {
            const size_t size = (size_t)st.st_size;
            data = malloc(size + 1u);
            size_t got_total = 0u;
            while (data != NULL && got_total < size)
            {
                const ssize_t r = read(fd, data + got_total, size - got_total);
                if (r <= 0)
                {
                    free(data);
                    data = NULL;
                }
                else
                {
                    got_total += (size_t)r;
                }
            }
            if (data != NULL)
            {
                data[size] = '\0';
                *out_size = size;
            }
        }
    }
    if (fd >= 0)
    {
        (void)close(fd);
    }
    return data;
}

static bool tf_write_file(const char* path, const void* data, size_t size)
{
    const int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    bool ok = fd >= 0;
    int saved_err = ok ? 0 : errno;
    size_t written = 0u;
    while (ok && written < size)
    {
        const ssize_t w = write(fd, (const char*)data + written, size - written);
        if (w <= 0)
        {
            saved_err = w < 0 ? errno : EIO;
            ok = false;
        }
        else
        {
            written += (size_t)w;
        }
    }
    if (fd >= 0)
    {
        if (close(fd) != 0)
        {
            if (ok)
            {
                saved_err = errno;
            }
            ok = false;
        }
    }
    if (!ok)
    {
        errno = saved_err;
    }
    return ok;
}

static char* tf_dirname_dup(const char* path)
{
    const char* const slash = strrchr(path, '/');
    char* dir = NULL;
    if (slash == NULL)
    {
        dir = strdup(".");
    }
    else if (slash == path)
    {
        dir = strdup("/");
    }
    else
    {
        dir = strndup(path, (size_t)(slash - path));
    }
    return dir;
}

// ---------------------------------------------------------------------------
// 2. C tokenizer (skips comments and preprocessor directives)
// ---------------------------------------------------------------------------

static bool tf_is_ident_start(unsigned char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == '$';
}

static bool tf_is_ident_cont(unsigned char c)
{
    return tf_is_ident_start(c) || (c >= '0' && c <= '9');
}

static size_t tf_skip_string_or_char(const char* s, size_t n, size_t p, char quote)
{
    p += 1u;
    while (p < n)
    {
        if (s[p] == '\\' && p + 1u < n)
        {
            p += 2u;
        }
        else if (s[p] == quote)
        {
            p += 1u;
            break;
        }
        else if (s[p] == '\n')
        {
            break;
        }
        else
        {
            p += 1u;
        }
    }
    return p;
}

static size_t tf_skip_block_comment(const char* s, size_t n, size_t p, bool* saw_newline)
{
    p += 2u;
    while (p + 1u < n && !(s[p] == '*' && s[p + 1u] == '/'))
    {
        if (s[p] == '\n')
        {
            *saw_newline = true;
        }
        p += 1u;
    }
    if (p + 1u < n)
    {
        p += 2u;
    }
    else
    {
        p = n;
    }
    return p;
}

static size_t tf_skip_line_comment(const char* s, size_t n, size_t p)
{
    p += 2u;
    while (p < n)
    {
        if (s[p] == '\\' && p + 1u < n && s[p + 1u] == '\n')
        {
            p += 2u;
        }
        else if (s[p] == '\\' && p + 2u < n && s[p + 1u] == '\r' && s[p + 2u] == '\n')
        {
            p += 3u;
        }
        else if (s[p] == '\n')
        {
            break;
        }
        else
        {
            p += 1u;
        }
    }
    return p;
}

static size_t tf_skip_directive(const char* s, size_t n, size_t p)
{
    while (p < n)
    {
        if (s[p] == '\\' && p + 1u < n && s[p + 1u] == '\n')
        {
            p += 2u;
        }
        else if (s[p] == '\\' && p + 2u < n && s[p + 1u] == '\r' && s[p + 2u] == '\n')
        {
            p += 3u;
        }
        else if (s[p] == '/' && p + 1u < n && s[p + 1u] == '*')
        {
            bool dummy = false;
            p = tf_skip_block_comment(s, n, p, &dummy);
        }
        else if (s[p] == '/' && p + 1u < n && s[p + 1u] == '/')
        {
            p = tf_skip_line_comment(s, n, p);
        }
        else if (s[p] == '"' || s[p] == '\'')
        {
            p = tf_skip_string_or_char(s, n, p, s[p]);
        }
        else if (s[p] == '\n')
        {
            p += 1u;
            break;
        }
        else
        {
            p += 1u;
        }
    }
    return p;
}

static size_t tf_punct_len(const char* s, size_t n, size_t p)
{
    size_t len = 1u;
    if (p + 2u < n)
    {
        const char a = s[p];
        const char b = s[p + 1u];
        const char c = s[p + 2u];
        if ((a == '.' && b == '.' && c == '.') || (a == '<' && b == '<' && c == '=') || (a == '>' && b == '>' && c == '='))
        {
            len = 3u;
        }
    }
    if (len == 1u && p + 1u < n)
    {
        static const char* const two[] = {
            "->", "++", "--", "<<", ">>", "<=", ">=", "==", "!=", "&&", "||", "*=", "/=", "%=", "+=", "-=", "&=", "^=", "|=", "##", "<:", ":>", "<%", "%>",
        };
        for (uint32_t i = 0u; i < BUSTER_TF_COUNT(two); i += 1u)
        {
            if (s[p] == two[i][0] && s[p + 1u] == two[i][1])
            {
                len = 2u;
                break;
            }
        }
    }
    return len;
}

static bool tf_tokenize(const char* s, size_t n, TfToken** out_tokens, uint32_t* out_count)
{
    uint32_t cap = 256u;
    uint32_t count = 0u;
    TfToken* tokens = malloc((size_t)cap * sizeof(TfToken));
    bool ok = tokens != NULL;
    bool at_line_start = true;
    size_t p = 0u;
    while (ok && p < n)
    {
        const unsigned char c = (unsigned char)s[p];
        if (c == '\n')
        {
            at_line_start = true;
            p += 1u;
        }
        else if (c == ' ' || c == '\t' || c == '\r' || c == '\f' || c == '\v')
        {
            p += 1u;
        }
        else if (c == '/' && p + 1u < n && s[p + 1u] == '/')
        {
            p = tf_skip_line_comment(s, n, p);
        }
        else if (c == '/' && p + 1u < n && s[p + 1u] == '*')
        {
            bool saw_nl = false;
            p = tf_skip_block_comment(s, n, p, &saw_nl);
            if (saw_nl)
            {
                at_line_start = true;
            }
        }
        else if (at_line_start && c == '#')
        {
            p = tf_skip_directive(s, n, p);
            at_line_start = true;
        }
        else if (at_line_start && c == '%' && p + 1u < n && s[p + 1u] == ':')
        {
            p = tf_skip_directive(s, n, p);
            at_line_start = true;
        }
        else
        {
            const size_t start = p;
            at_line_start = false;
            if (c == '"' || c == '\'')
            {
                p = tf_skip_string_or_char(s, n, p, (char)c);
            }
            else if ((c == 'L' || c == 'u' || c == 'U') && p + 1u < n && (s[p + 1u] == '"' || s[p + 1u] == '\''))
            {
                p = tf_skip_string_or_char(s, n, p + 1u, s[p + 1u]);
            }
            else if (c == 'u' && p + 2u < n && s[p + 1u] == '8' && (s[p + 2u] == '"' || s[p + 2u] == '\''))
            {
                p = tf_skip_string_or_char(s, n, p + 2u, s[p + 2u]);
            }
            else if (tf_is_ident_start(c))
            {
                p += 1u;
                while (p < n && tf_is_ident_cont((unsigned char)s[p]))
                {
                    p += 1u;
                }
            }
            else if ((c >= '0' && c <= '9') || (c == '.' && p + 1u < n && s[p + 1u] >= '0' && s[p + 1u] <= '9'))
            {
                p += 1u;
                while (p < n)
                {
                    const unsigned char d = (unsigned char)s[p];
                    if ((d == 'e' || d == 'E' || d == 'p' || d == 'P') && p + 1u < n && (s[p + 1u] == '+' || s[p + 1u] == '-'))
                    {
                        p += 2u;
                    }
                    else if (tf_is_ident_cont(d) || d == '.')
                    {
                        p += 1u;
                    }
                    else
                    {
                        break;
                    }
                }
            }
            else if (c == '#')
            {
                // Skip stray '#' outside directives so mutations never reuse it.
                p += (p + 1u < n && s[p + 1u] == '#') ? 2u : 1u;
                continue;
            }
            else
            {
                p += tf_punct_len(s, n, p);
            }
            if (p > start)
            {
                if (count == cap)
                {
                    cap *= 2u;
                    TfToken* const grown = realloc(tokens, (size_t)cap * sizeof(TfToken));
                    if (grown == NULL)
                    {
                        ok = false;
                    }
                    else
                    {
                        tokens = grown;
                    }
                }
                if (ok)
                {
                    tokens[count] = (TfToken){ .offset = (uint32_t)start, .length = (uint32_t)(p - start) };
                    count += 1u;
                }
            }
        }
    }
    if (!ok)
    {
        free(tokens);
        tokens = NULL;
        count = 0u;
    }
    *out_tokens = tokens;
    *out_count = count;
    return ok;
}

// ---------------------------------------------------------------------------
// 3. Mutation planner and emitter (seeded strictly from seed + unit name + unit case)
// ---------------------------------------------------------------------------

static bool tf_patch_uses(const TfPlan* plan, uint32_t tok_idx)
{
    bool used = false;
    for (uint32_t i = 0u; i < plan->patch_count && !used; i += 1u)
    {
        used = plan->patches[i].tok_idx == tok_idx;
    }
    return used;
}

static bool tf_pick_unused_tok(uint64_t* rng, const TfPlan* plan, uint32_t tok_count, uint32_t anchor, bool local, uint32_t* out_idx)
{
    bool found = false;
    const uint32_t lo = local && anchor > 16u ? anchor - 16u : 0u;
    const uint32_t hi = local && anchor + 17u < tok_count ? anchor + 17u : tok_count;
    const uint32_t span = hi > lo ? hi - lo : 1u;
    for (uint32_t tries = 0u; tries < 16u && !found; tries += 1u)
    {
        const uint32_t cand = lo + tf_rng_bound(rng, span);
        if (!tf_patch_uses(plan, cand))
        {
            *out_idx = cand;
            found = true;
        }
    }
    return found;
}

static void tf_pick_token_text(uint64_t* rng, const TfUnit* u, const char** out_text, uint32_t* out_len)
{
    if ((tf_rng_next(rng) & 1u) == 0u && u->token_count > 0u)
    {
        const TfToken tok = u->tokens[tf_rng_bound(rng, u->token_count)];
        *out_text = u->text + tok.offset;
        *out_len = tok.length;
    }
    else
    {
        const char* const word = tf_vocab[tf_rng_bound(rng, BUSTER_TF_COUNT(tf_vocab))];
        *out_text = word;
        *out_len = (uint32_t)strlen(word);
    }
}

static void tf_plan_unit_case(uint64_t seed, const TfUnit* u, uint32_t unit_idx, uint64_t unit_case, TfPlan* plan)
{
    static const char* const mut_names[TF_MUT_COUNT] = { "drop", "repeat", "swap", "replace", "insert" };
    memset(plan, 0, sizeof(*plan));
    plan->unit_idx = unit_idx;
    plan->unit_case = unit_case;
    uint64_t rng = tf_mix64(seed ^ UINT64_C(0x9e3779b97f4a7c15)) ^ tf_mix64(u->name_hash ^ UINT64_C(0xbf58476d1ce4e5b9)) ^ tf_mix64(unit_case + 1u);
    const uint32_t want_edits = u->token_count >= 4u && tf_rng_bound(&rng, 100u) >= 65u ? 2u : 1u;
    uint32_t anchor = 0u;
    size_t desc_used = 0u;
    for (uint32_t e = 0u; e < want_edits && plan->patch_count < BUSTER_TF_MAX_PATCHES; e += 1u)
    {
        uint32_t idx = 0u;
        if (!tf_pick_unused_tok(&rng, plan, u->token_count, anchor, e > 0u, &idx))
        {
            break;
        }
        if (e == 0u)
        {
            anchor = idx;
        }
        TfMutKind kind = (TfMutKind)tf_rng_bound(&rng, TF_MUT_COUNT);
        if (kind == TF_MUT_SWAP && (u->token_count < 2u || plan->patch_count + 2u > BUSTER_TF_MAX_PATCHES))
        {
            kind = TF_MUT_REPLACE;
        }
        const TfToken orig = u->tokens[idx];
        if (kind == TF_MUT_DROP)
        {
            plan->patches[plan->patch_count++] = (TfPatch){ .tok_idx = idx, .rep = "", .rep_len = 0u, .keep_after = false, .repeat_orig = false };
            desc_used += (size_t)snprintf(plan->desc + desc_used, sizeof(plan->desc) - desc_used, "%s%s[%u:'%.*s']", e != 0u ? ", " : "", mut_names[kind], idx, (int)(orig.length > 20u ? 20u : orig.length), u->text + orig.offset);
            plan->edit_count += 1u;
        }
        else if (kind == TF_MUT_REPEAT)
        {
            plan->patches[plan->patch_count++] = (TfPatch){ .tok_idx = idx, .rep = NULL, .rep_len = 0u, .keep_after = false, .repeat_orig = true };
            desc_used += (size_t)snprintf(plan->desc + desc_used, sizeof(plan->desc) - desc_used, "%s%s[%u:'%.*s']", e != 0u ? ", " : "", mut_names[kind], idx, (int)(orig.length > 20u ? 20u : orig.length), u->text + orig.offset);
            plan->edit_count += 1u;
        }
        else if (kind == TF_MUT_SWAP)
        {
            uint32_t other = idx;
            bool picked = false;
            if ((tf_rng_next(&rng) & 1u) == 0u)
            {
                const uint32_t cand = idx + 1u < u->token_count ? idx + 1u : idx - 1u;
                if (!tf_patch_uses(plan, cand))
                {
                    other = cand;
                    picked = true;
                }
            }
            const uint32_t slo = idx > 16u ? idx - 16u : 0u;
            const uint32_t shi = idx + 17u < u->token_count ? idx + 17u : u->token_count;
            const uint32_t sspan = shi > slo ? shi - slo : 1u;
            for (uint32_t tries = 0u; tries < 16u && !picked; tries += 1u)
            {
                const uint32_t cand = slo + tf_rng_bound(&rng, sspan);
                if (cand != idx && !tf_patch_uses(plan, cand))
                {
                    other = cand;
                    picked = true;
                }
            }
            if (picked)
            {
                const TfToken tok_b = u->tokens[other];
                plan->patches[plan->patch_count++] = (TfPatch){ .tok_idx = idx, .rep = u->text + tok_b.offset, .rep_len = tok_b.length, .keep_after = false, .repeat_orig = false };
                plan->patches[plan->patch_count++] = (TfPatch){ .tok_idx = other, .rep = u->text + orig.offset, .rep_len = orig.length, .keep_after = false, .repeat_orig = false };
                desc_used += (size_t)snprintf(plan->desc + desc_used, sizeof(plan->desc) - desc_used, "%s%s[%u<->%u]", e != 0u ? ", " : "", mut_names[kind], idx, other);
                plan->edit_count += 1u;
            }
        }
        else if (kind == TF_MUT_REPLACE)
        {
            const char* rep = NULL;
            uint32_t rep_len = 0u;
            tf_pick_token_text(&rng, u, &rep, &rep_len);
            plan->patches[plan->patch_count++] = (TfPatch){ .tok_idx = idx, .rep = rep, .rep_len = rep_len, .keep_after = false, .repeat_orig = false };
            desc_used += (size_t)snprintf(plan->desc + desc_used, sizeof(plan->desc) - desc_used, "%s%s[%u:'%.*s'->'%.*s']", e != 0u ? ", " : "", mut_names[kind], idx, (int)(orig.length > 16u ? 16u : orig.length), u->text + orig.offset, (int)(rep_len > 16u ? 16u : rep_len), rep);
            plan->edit_count += 1u;
        }
        else
        {
            const char* rep = NULL;
            uint32_t rep_len = 0u;
            tf_pick_token_text(&rng, u, &rep, &rep_len);
            plan->patches[plan->patch_count++] = (TfPatch){ .tok_idx = idx, .rep = rep, .rep_len = rep_len, .keep_after = true, .repeat_orig = false };
            desc_used += (size_t)snprintf(plan->desc + desc_used, sizeof(plan->desc) - desc_used, "%s%s[%u:'%.*s']", e != 0u ? ", " : "", mut_names[kind], idx, (int)(rep_len > 16u ? 16u : rep_len), rep);
            plan->edit_count += 1u;
        }
    }
    // Sort patches by token index ascending (insertion sort on <= 4 items).
    for (uint32_t i = 1u; i < plan->patch_count; i += 1u)
    {
        const TfPatch key = plan->patches[i];
        uint32_t j = i;
        while (j > 0u && plan->patches[j - 1u].tok_idx > key.tok_idx)
        {
            plan->patches[j] = plan->patches[j - 1u];
            j -= 1u;
        }
        plan->patches[j] = key;
    }
}

static bool tf_emit_mutant(const TfUnit* u, const TfPlan* plan, char** out_buf, size_t* out_len)
{
    size_t cap = u->size + 64u;
    for (uint32_t i = 0u; i < plan->patch_count; i += 1u)
    {
        const TfPatch* const pa = &plan->patches[i];
        const TfToken tok = u->tokens[pa->tok_idx];
        cap += pa->rep_len + (size_t)tok.length * 2u + 8u;
    }
    char* const buf = malloc(cap + 1u);
    bool ok = buf != NULL;
    size_t used = 0u;
    size_t cursor = 0u;
    for (uint32_t i = 0u; ok && i < plan->patch_count; i += 1u)
    {
        const TfPatch* const pa = &plan->patches[i];
        const TfToken tok = u->tokens[pa->tok_idx];
        const size_t before = (size_t)tok.offset - cursor;
        if (before > 0u)
        {
            memcpy(buf + used, u->text + cursor, before);
            used += before;
        }
        if (pa->repeat_orig)
        {
            buf[used++] = ' ';
            memcpy(buf + used, u->text + tok.offset, tok.length);
            used += tok.length;
            buf[used++] = ' ';
            memcpy(buf + used, u->text + tok.offset, tok.length);
            used += tok.length;
            buf[used++] = ' ';
        }
        else if (pa->keep_after)
        {
            buf[used++] = ' ';
            memcpy(buf + used, pa->rep, pa->rep_len);
            used += pa->rep_len;
            buf[used++] = ' ';
            memcpy(buf + used, u->text + tok.offset, tok.length);
            used += tok.length;
            buf[used++] = ' ';
        }
        else if (pa->rep_len > 0u)
        {
            buf[used++] = ' ';
            memcpy(buf + used, pa->rep, pa->rep_len);
            used += pa->rep_len;
            buf[used++] = ' ';
        }
        else
        {
            buf[used++] = ' ';
        }
        cursor = (size_t)tok.offset + (size_t)tok.length;
    }
    if (ok)
    {
        const size_t tail = u->size - cursor;
        if (tail > 0u)
        {
            memcpy(buf + used, u->text + cursor, tail);
            used += tail;
        }
        buf[used] = '\0';
        *out_buf = buf;
        *out_len = used;
    }
    return ok;
}

// ---------------------------------------------------------------------------
// 4. Driver invocation and outcome normalization
// ---------------------------------------------------------------------------

static int tf_exec(char* const argv[], const char* log_path, uint32_t timeout_sec)
{
    const pid_t pid = fork();
    if (pid == 0)
    {
        const int in_fd = open("/dev/null", O_RDONLY);
        const int log_fd = open(log_path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (in_fd >= 0 && log_fd >= 0 && dup2(in_fd, STDIN_FILENO) >= 0 && dup2(log_fd, STDOUT_FILENO) >= 0 && dup2(log_fd, STDERR_FILENO) >= 0)
        {
            (void)close(in_fd);
            (void)close(log_fd);
            if (timeout_sec > 0u)
            {
                (void)alarm(timeout_sec);
            }
            (void)execvp(argv[0], argv);
        }
        _exit(127);
    }
    int status = -1;
    pid_t got = -1;
    do
    {
        got = pid > 0 ? waitpid(pid, &status, 0) : -1;
    }
    while (got < 0 && pid > 0 && errno == EINTR);
    return got != pid || pid <= 0 ? -1 : WIFEXITED(status) ? WEXITSTATUS(status) : WIFSIGNALED(status) ? 128 + WTERMSIG(status) : -1;
}

static TfOutcome tf_classify_outcome(int rc, bool has_obj, const char* msg)
{
    TfOutcome out = TF_OUT_BAD;
    if (rc == 0 && has_obj)
    {
        out = TF_OUT_ACCEPT;
    }
    else if (rc == 1 && !has_obj && msg[0] != '\0')
    {
        out = TF_OUT_REFUSE;
    }
    else if (rc == BUSTER_TF_TIMEOUT_RC)
    {
        out = TF_OUT_TIMEOUT;
    }
    else if (rc > 128)
    {
        out = TF_OUT_CRASH;
    }
    return out;
}

// Normalizes the first diagnostic line the same way gates_errors.c's wf_er_ask does:
// keeps ":LINE: error: MESSAGE" when located, or strips "wavefront [opt] compile failed (FILE): ".
static void tf_normalize_message(const char* src, const char* raw, char out[512])
{
    const char* const failed = strstr(raw, " failed (");
    const char* const after_failed = failed != NULL ? strstr(failed, "): ") : NULL;
    const size_t src_len = strlen(src);
    uint32_t line = 0u;
    int end = 0;
    const bool located = strncmp(raw, src, src_len) == 0 && sscanf(raw + src_len, ":%u: error: %n", &line, &end) == 1 && line > 0u && end > 0 && raw[src_len + (size_t)end] != '\0';
    if (located)
    {
        snprintf(out, 512u, "%s", raw + src_len);
    }
    else if (after_failed != NULL)
    {
        snprintf(out, 512u, "%s", after_failed + 3);
    }
    else
    {
        snprintf(out, 512u, "%s", raw);
    }
    out[strcspn(out, "\r\n")] = '\0';
}

static const char* tf_strip_line_prefix(const char* msg)
{
    const char* res = msg;
    if (msg[0] == ':')
    {
        const char* p = msg + 1;
        while (*p >= '0' && *p <= '9')
        {
            p += 1;
        }
        if (p > msg + 1 && p[0] == ':' && p[1] == ' ')
        {
            res = p + 2;
        }
    }
    return res;
}

static TfSaid tf_ask_driver(const char* const* driver_words, uint32_t driver_word_count, bool is_opt, const TfUnit* u, const char* src, const char* obj, const char* log_path, uint32_t timeout_sec)
{
    char* argv[BUSTER_TF_MAX_FLAGS + BUSTER_SEARCH_ARGS + 24];
    uint32_t k = 0u;
    for (uint32_t i = 0u; i < driver_word_count; i += 1u)
    {
        argv[k++] = (char*)driver_words[i];
    }
    if (is_opt)
    {
        argv[k++] = "-O2";
    }
    argv[k++] = "-w";
    argv[k++] = "-c";
    for (uint32_t i = 0u; i < u->flag_count; i += 1u)
    {
        argv[k++] = u->flags[i];
    }
    argv[k++] = "-iquote";
    argv[k++] = u->dir;
    argv[k++] = (char*)src;
    argv[k++] = "-o";
    argv[k++] = (char*)obj;
    argv[k] = NULL;
    (void)unlink(obj);
    TfSaid said = { .outcome = TF_OUT_BAD, .rc = -1 };
    said.rc = tf_exec(argv, log_path, timeout_sec);
    char raw[4096] = { 0 };
    FILE* const fp = fopen(log_path, "rb");
    if (fp != NULL)
    {
        (void)fread(raw, 1u, sizeof(raw) - 1u, fp);
        (void)fclose(fp);
    }
    tf_normalize_message(src, raw, said.message);
    said.outcome = tf_classify_outcome(said.rc, tf_path_exists(obj), said.message);
    (void)unlink(obj);
    return said;
}

static TfDiffKind tf_compare_said(const TfSaid* cc, const TfSaid* opt)
{
    TfDiffKind kind = TF_DIFF_NONE;
    if (cc->outcome == TF_OUT_CRASH || opt->outcome == TF_OUT_CRASH)
    {
        kind = TF_DIFF_CRASH;
    }
    else if (cc->outcome == TF_OUT_TIMEOUT || opt->outcome == TF_OUT_TIMEOUT)
    {
        kind = TF_DIFF_TIMEOUT;
    }
    else if (cc->outcome == TF_OUT_BAD || opt->outcome == TF_OUT_BAD)
    {
        kind = TF_DIFF_BAD;
    }
    else if (cc->outcome != opt->outcome)
    {
        kind = TF_DIFF_SPLIT;
    }
    else if (cc->outcome == TF_OUT_REFUSE && strcmp(cc->message, opt->message) != 0)
    {
        kind = TF_DIFF_MESSAGE;
    }
    return kind;
}

// ---------------------------------------------------------------------------
// 5. Known-differences table (--known FILE)
// ---------------------------------------------------------------------------

static bool tf_glob_match(const char* pat, const char* text)
{
    const char* p = pat;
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
        else if (*p == *t)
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

static bool tf_parse_known_pat(const char* field, bool is_match_scope, TfOutcome* out_outcome, char out_pat[256])
{
    bool ok = false;
    if (strcmp(field, "accepts") == 0)
    {
        *out_outcome = TF_OUT_ACCEPT;
        out_pat[0] = '\0';
        ok = true;
    }
    else if (strncmp(field, "refuses:", 8u) == 0 && field[8] != '\0')
    {
        const char* const pat = field + 8;
        const size_t len = strlen(pat);
        uint32_t literals = 0u;
        for (size_t i = 0u; i < len; i += 1u)
        {
            if (pat[i] != '*')
            {
                literals += 1u;
            }
        }
        if (len < 256u && literals > 0u && (!is_match_scope || literals >= 8u))
        {
            *out_outcome = TF_OUT_REFUSE;
            memcpy(out_pat, pat, len + 1u);
            ok = true;
        }
    }
    return ok;
}

static bool tf_said_matches_pat(const TfSaid* said, TfOutcome want_outcome, const char* pat)
{
    bool match = said->outcome == want_outcome;
    if (match && want_outcome == TF_OUT_REFUSE)
    {
        match = tf_glob_match(pat, tf_strip_line_prefix(said->message));
    }
    return match;
}

static bool tf_load_known(TfCfg* cfg)
{
    bool ok = true;
    if (cfg->known_path != NULL)
    {
        FILE* const fp = fopen(cfg->known_path, "r");
        ok = fp != NULL;
        if (!ok)
        {
            fprintf(stderr, "wf_tokfuzz: cannot open known list '%s'\n", cfg->known_path);
        }
        char line[4096];
        uint32_t line_no = 0u;
        while (ok && fgets(line, sizeof(line), fp) != NULL)
        {
            line_no += 1u;
            line[strcspn(line, "\r\n")] = '\0';
            if (line[0] == '\0' || line[0] == '#' || (line[0] == '/' && line[1] == '/'))
            {
                continue;
            }
            char* fields[8];
            uint32_t nf = 0u;
            char* p = line;
            while (p != NULL && nf < 8u)
            {
                fields[nf++] = p;
                char* const tab = strchr(p, '\t');
                if (tab != NULL)
                {
                    *tab = '\0';
                    p = tab + 1;
                }
                else
                {
                    p = NULL;
                }
            }
            TfKnownRow row = { .line_no = line_no };
            bool row_ok = nf >= 6u && tf_parse_spec(fields[0], &row.seed, row.unit_name, sizeof(row.unit_name), &row.unit_case);
            if (row_ok)
            {
                if (strcmp(fields[1], "case") == 0)
                {
                    row.scope = TF_KNOWN_CASE;
                }
                else if (strcmp(fields[1], "match") == 0)
                {
                    row.scope = TF_KNOWN_MATCH;
                }
                else
                {
                    row_ok = false;
                }
            }
            if (row_ok)
            {
                if (strcmp(fields[2], "split") == 0)
                {
                    row.kind = TF_DIFF_SPLIT;
                }
                else if (strcmp(fields[2], "message-diff") == 0)
                {
                    row.kind = TF_DIFF_MESSAGE;
                }
                else
                {
                    row_ok = false;
                }
            }
            if (row_ok)
            {
                const bool is_match = row.scope == TF_KNOWN_MATCH;
                row_ok = tf_parse_known_pat(fields[3], is_match, &row.cc_outcome, row.cc_pat) && tf_parse_known_pat(fields[4], is_match, &row.opt_outcome, row.opt_pat);
            }
            if (row_ok)
            {
                uint64_t issue_num = 0u;
                row_ok = fields[5][0] == '#' && strlen(fields[5]) < sizeof(row.issue) && tf_parse_u64_exact(fields[5] + 1, strlen(fields[5] + 1), &issue_num) && issue_num > 0u;
                if (row_ok)
                {
                    snprintf(row.issue, sizeof(row.issue), "%s", fields[5]);
                    snprintf(row.note, sizeof(row.note), "%s", nf >= 7u ? fields[6] : "");
                }
            }
            if (!row_ok)
            {
                fprintf(stderr, "wf_tokfuzz: %s:%u: invalid known row (expect SPEC\\tcase|match\\tsplit|message-diff\\tCC_PAT\\tOPT_PAT\\t#ISSUE[\\tNOTE])\n", cfg->known_path, line_no);
                ok = false;
            }
            else
            {
                if (cfg->known_count == cfg->known_cap)
                {
                    const uint32_t next_cap = cfg->known_cap == 0u ? 16u : cfg->known_cap * 2u;
                    TfKnownRow* const grown = realloc(cfg->known, (size_t)next_cap * sizeof(TfKnownRow));
                    if (grown == NULL)
                    {
                        ok = false;
                    }
                    else
                    {
                        cfg->known = grown;
                        cfg->known_cap = next_cap;
                    }
                }
                if (ok)
                {
                    cfg->known[cfg->known_count++] = row;
                }
            }
        }
        if (fp != NULL)
        {
            (void)fclose(fp);
        }
    }
    return ok;
}

static bool tf_matches_known(const TfCfg* cfg, uint64_t seed, const TfUnit* u, uint64_t unit_case, TfDiffKind diff, const TfSaid* cc, const TfSaid* opt)
{
    bool matched = false;
    for (uint32_t i = 0u; i < cfg->known_count && !matched; i += 1u)
    {
        const TfKnownRow* const row = &cfg->known[i];
        const bool scope_ok = row->scope == TF_KNOWN_MATCH || (row->seed == seed && row->unit_case == unit_case && strcmp(row->unit_name, u->name) == 0);
        if (scope_ok && row->kind == diff && tf_said_matches_pat(cc, row->cc_outcome, row->cc_pat) && tf_said_matches_pat(opt, row->opt_outcome, row->opt_pat))
        {
            matched = true;
        }
    }
    return matched;
}

// ---------------------------------------------------------------------------
// 6. Input loading and deterministic unit selection
// ---------------------------------------------------------------------------

static bool tf_add_unit(TfCfg* cfg, const char* name, const char* path, char* const* flags, uint32_t flag_count, uint32_t* skipped_large, uint32_t* skipped_small)
{
    bool ok = true;
    size_t size = 0u;
    bool too_large = false;
    char* const text = tf_read_file(path, cfg->max_bytes, &size, &too_large);
    if (too_large)
    {
        *skipped_large += 1u;
    }
    else if (text == NULL)
    {
        fprintf(stderr, "wf_tokfuzz: cannot read input '%s'\n", path);
        ok = false;
    }
    else
    {
        TfToken* tokens = NULL;
        uint32_t tok_count = 0u;
        if (!tf_tokenize(text, size, &tokens, &tok_count))
        {
            free(text);
            ok = false;
        }
        else if (tok_count < 2u)
        {
            free(tokens);
            free(text);
            *skipped_small += 1u;
        }
        else
        {
            if (cfg->unit_count == cfg->unit_cap)
            {
                const uint32_t next_cap = cfg->unit_cap == 0u ? 64u : cfg->unit_cap * 2u;
                TfUnit* const grown = realloc(cfg->units, (size_t)next_cap * sizeof(TfUnit));
                if (grown == NULL)
                {
                    free(tokens);
                    free(text);
                    ok = false;
                }
                else
                {
                    cfg->units = grown;
                    cfg->unit_cap = next_cap;
                }
            }
            if (ok)
            {
                TfUnit* const u = &cfg->units[cfg->unit_count];
                memset(u, 0, sizeof(*u));
                u->name = strdup(name);
                u->path = strdup(path);
                u->dir = tf_dirname_dup(path);
                u->text = text;
                u->size = size;
                u->name_hash = tf_hash_name(name);
                u->order_key = tf_mix64(cfg->seed ^ u->name_hash);
                u->tokens = tokens;
                u->token_count = tok_count;
                for (uint32_t i = 0u; i < flag_count && i < BUSTER_TF_MAX_FLAGS; i += 1u)
                {
                    u->flags[u->flag_count++] = strdup(flags[i]);
                }
                cfg->unit_count += 1u;
            }
        }
    }
    return ok;
}

static bool tf_load_list(TfCfg* cfg, const char* list_path, uint32_t* skipped_large, uint32_t* skipped_small)
{
    FILE* const fp = fopen(list_path, "r");
    bool ok = fp != NULL;
    if (!ok)
    {
        fprintf(stderr, "wf_tokfuzz: cannot open list '%s'\n", list_path);
    }
    char line[8192];
    while (ok && fgets(line, sizeof(line), fp) != NULL)
    {
        line[strcspn(line, "\r\n")] = '\0';
        if (line[0] == '\0' || line[0] == '#')
        {
            continue;
        }
        char* fields[BUSTER_TF_MAX_FLAGS + 2u];
        uint32_t nf = 0u;
        char* p = line;
        while (p != NULL && nf < BUSTER_TF_COUNT(fields))
        {
            fields[nf++] = p;
            char* const tab = strchr(p, '\t');
            if (tab != NULL)
            {
                *tab = '\0';
                p = tab + 1;
            }
            else
            {
                p = NULL;
            }
        }
        if (nf >= 2u)
        {
            char* flags[BUSTER_TF_MAX_FLAGS];
            uint32_t fc = 0u;
            for (uint32_t i = 2u; i < nf && fc < BUSTER_TF_MAX_FLAGS; i += 1u)
            {
                if (fields[i][0] != '\0')
                {
                    flags[fc++] = fields[i];
                }
            }
            ok = tf_add_unit(cfg, fields[0], fields[1], flags, fc, skipped_large, skipped_small);
        }
    }
    if (fp != NULL)
    {
        (void)fclose(fp);
    }
    return ok;
}

static int tf_cmp_sel_item(const void* a, const void* b)
{
    const TfSelItem* const sa = (const TfSelItem*)a;
    const TfSelItem* const sb = (const TfSelItem*)b;
    int cmp = sa->order_key < sb->order_key ? -1 : sa->order_key > sb->order_key ? 1 : 0;
    if (cmp == 0)
    {
        cmp = strcmp(sa->name, sb->name);
    }
    return cmp;
}

static bool tf_select_units(TfCfg* cfg)
{
    TfSelItem* const items = malloc((size_t)cfg->unit_count * sizeof(TfSelItem));
    uint32_t* const sel = malloc((size_t)cfg->unit_count * sizeof(uint32_t));
    bool ok = items != NULL && sel != NULL;
    uint32_t n = 0u;
    for (uint32_t i = 0u; ok && i < cfg->unit_count; i += 1u)
    {
        const TfUnit* const u = &cfg->units[i];
        const uint64_t sel_hash = tf_mix64(cfg->seed ^ u->name_hash ^ UINT64_C(0x517cc1b727220a95));
        if (!cfg->has_select || (sel_hash % (uint64_t)cfg->select_den) < (uint64_t)cfg->select_num)
        {
            items[n++] = (TfSelItem){ .unit_idx = i, .order_key = u->order_key, .name = u->name };
        }
    }
    if (ok && n == 0u)
    {
        fprintf(stderr, "wf_tokfuzz: --select %u/%u matched 0 of %u units\n", cfg->select_num, cfg->select_den, cfg->unit_count);
        ok = false;
    }
    if (ok)
    {
        if (n > 1u)
        {
            qsort(items, n, sizeof(TfSelItem), tf_cmp_sel_item);
        }
        for (uint32_t i = 0u; i < n; i += 1u)
        {
            sel[i] = items[i].unit_idx;
        }
        cfg->selected = sel;
        cfg->selected_count = n;
    }
    else
    {
        free(sel);
    }
    free(items);
    return ok;
}

static bool tf_find_unit_by_name(const TfCfg* cfg, const char* name, uint32_t* out_idx)
{
    bool found = false;
    for (uint32_t i = 0u; i < cfg->unit_count && !found; i += 1u)
    {
        if (strcmp(cfg->units[i].name, name) == 0)
        {
            *out_idx = i;
            found = true;
        }
    }
    return found;
}

static bool tf_load_inputs(TfCfg* cfg)
{
    uint32_t skipped_large = 0u;
    uint32_t skipped_small = 0u;
    bool ok = true;
    if (cfg->list_path != NULL)
    {
        ok = tf_load_list(cfg, cfg->list_path, &skipped_large, &skipped_small);
    }
    for (uint32_t i = 0u; ok && i < cfg->pos_file_count; i += 1u)
    {
        ok = tf_add_unit(cfg, cfg->pos_files[i], cfg->pos_files[i], (char* const*)cfg->extra_flags, cfg->extra_flag_count, &skipped_large, &skipped_small);
    }
    if (ok && cfg->unit_count == 0u)
    {
        fprintf(stderr, "wf_tokfuzz: no usable input files loaded (skipped %u large, %u with <2 tokens)\n", skipped_large, skipped_small);
        ok = false;
    }
    if (ok)
    {
        ok = tf_select_units(cfg);
    }
    return ok;
}

static void tf_free_inputs(TfCfg* cfg)
{
    for (uint32_t i = 0u; i < cfg->unit_count; i += 1u)
    {
        TfUnit* const u = &cfg->units[i];
        free(u->name);
        free(u->path);
        free(u->dir);
        free(u->text);
        free(u->tokens);
        for (uint32_t f = 0u; f < u->flag_count; f += 1u)
        {
            free(u->flags[f]);
        }
    }
    free(cfg->units);
    free(cfg->selected);
    free(cfg->known);
    cfg->units = NULL;
    cfg->unit_count = 0u;
    cfg->unit_cap = 0u;
    cfg->selected = NULL;
    cfg->selected_count = 0u;
    cfg->known = NULL;
    cfg->known_count = 0u;
    cfg->known_cap = 0u;
}

// ---------------------------------------------------------------------------
// 7. Campaign runner, witness verifier, and reporting
// ---------------------------------------------------------------------------

static const char* tf_outcome_word(TfOutcome o)
{
    static const char* const words[] = { "accepts", "refuses", "crashes", "times out", "fails" };
    return words[o];
}

static const char* tf_diff_word(TfDiffKind k)
{
    static const char* const words[] = { "ok", "split", "message-diff", "crash", "timeout", "bad-outcome" };
    return words[k];
}

static void tf_print_finding(const TfCfg* cfg, uint64_t seed, const TfFinding* f)
{
    const TfUnit* const u = &cfg->units[f->unit_idx];
    printf("DIFF [%s] replay=%" PRIu64 ":%s:%" PRIu64 " edit=%s\n", tf_diff_word(f->kind), seed, u->name, f->unit_case, f->desc);
    printf("  cc:  %s (rc=%d)%s%s\n", tf_outcome_word(f->cc.outcome), f->cc.rc, f->cc.message[0] != '\0' ? ": " : "", f->cc.message);
    printf("  opt: %s (rc=%d)%s%s\n", tf_outcome_word(f->opt.outcome), f->opt.rc, f->opt.message[0] != '\0' ? ": " : "", f->opt.message);
    if (f->saved_path[0] != '\0')
    {
        printf("  file: %s\n", f->saved_path);
    }
}

static int tf_ask_reference(const char* ref_bin, const TfUnit* u, const char* src, const char* log_path, uint32_t timeout_sec, bool* out_setup_error)
{
    char* argv[BUSTER_TF_MAX_FLAGS + 16];
    uint32_t k = 0;
    argv[k++] = (char*)ref_bin;
    argv[k++] = "-std=c17";
    argv[k++] = "-fsyntax-only";
    argv[k++] = "-w";
    for (uint32_t i = 0; i < u->flag_count; i += 1)
    {
        argv[k++] = u->flags[i];
    }
    argv[k++] = "-iquote";
    argv[k++] = u->dir;
    argv[k++] = (char*)src;
    argv[k] = NULL;
    const int rc = tf_exec(argv, log_path, timeout_sec);
    char raw[4096] = { 0 };
    FILE* const fp = fopen(log_path, "rb");
    if (fp != NULL)
    {
        (void)fread(raw, 1, sizeof(raw) - 1, fp);
        (void)fclose(fp);
    }
    const bool log_setup = rc != 0 && rc <= 128 &&
        (strstr(raw, "file not found") != NULL ||
         strstr(raw, "No such file or directory") != NULL ||
         strstr(raw, "unknown argument") != NULL ||
         strstr(raw, "unrecognized command-line option") != NULL);
    *out_setup_error = rc < 0 || rc == 127 || log_setup;
    return rc;
}

static const char* tf_confirm_split(const TfCfg* cfg, const TfUnit* u, const char* mutant, size_t mutant_len, char* note, size_t note_cap)
{
    const char* verdict = "setup-error";
    char src[PATH_MAX];
    char clog[PATH_MAX];
    char glog[PATH_MAX];
    snprintf(src, sizeof(src), "%s/confirm.c", cfg->work_dir);
    snprintf(clog, sizeof(clog), "%s/confirm_clang.log", cfg->work_dir);
    snprintf(glog, sizeof(glog), "%s/confirm_gcc.log", cfg->work_dir);
    note[0] = '\0';
    if (mutant == NULL || !tf_write_file(src, mutant, mutant_len))
    {
        snprintf(note, note_cap, "cannot write split confirmation input");
    }
    else
    {
        bool c_setup = false;
        bool g_setup = false;
        const int cst = tf_ask_reference(cfg->clang_bin, u, src, clog, cfg->timeout_sec, &c_setup);
        const int gst = tf_ask_reference(cfg->gcc_bin, u, src, glog, cfg->timeout_sec, &g_setup);
        if (c_setup || g_setup)
        {
            snprintf(note, note_cap, "reference setup failed (clang rc=%d, gcc rc=%d)", cst, gst);
            verdict = "setup-error";
        }
        else if (cst > 128 || gst > 128)
        {
            snprintf(note, note_cap, "reference crashed or timed out (clang rc=%d, gcc rc=%d)", cst, gst);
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
        else
        {
            verdict = "split";
        }
    }
    (void)unlink(src);
    (void)unlink(clog);
    (void)unlink(glog);
    return verdict;
}

// Whether a driver refused the mode of the run and not the unit, as buster-opt does with -fPIE until #7187's step 2 (#7076). It hasn't judged
// the unit then, and that the references refuse it, too, says nothing about the driver.
static bool tf_refuses_mode(const TfSaid* r)
{
    return r->outcome == TF_OUT_REFUSE && strstr(r->message, " is incompatible with -O0 fallback emission") != NULL;
}

static void tf_emit_event(const TfCfg* cfg, uint64_t seed, const TfFinding* f)
{
    if (cfg->search.output != NULL && f->kind != TF_DIFF_NONE)
    {
        const TfUnit* const u = &cfg->units[f->unit_idx];
        char token[320];
        char cause[64];
        char message[1400];
        char note[256] = { 0 };
        snprintf(token, sizeof(token), "%" PRIu64 ":%s:%" PRIu64, seed, u->name, f->unit_case);
        snprintf(cause, sizeof(cause), "O0:%s/O2:%s", tf_outcome_word(f->cc.outcome), tf_outcome_word(f->opt.outcome));
        snprintf(message, sizeof(message), "O0=%s | O2=%s", tf_strip_line_prefix(f->cc.message), tf_strip_line_prefix(f->opt.message));
        TfPlan plan;
        tf_plan_unit_case(seed, u, f->unit_idx, f->unit_case, &plan);
        char* mutant = NULL;
        size_t mutant_len = 0;
        const bool ok = tf_emit_mutant(u, &plan, &mutant, &mutant_len);
        const char* kind = tf_diff_word(f->kind);
        if (!ok || mutant == NULL)
        {
            kind = "setup-error";
            snprintf(note, sizeof(note), "failed to emit mutant for confirmation");
        }
        else if (f->kind == TF_DIFF_SPLIT)
        {
            kind = tf_confirm_split(cfg, u, mutant, mutant_len, note, sizeof(note));
            kind = strcmp(kind, "split") == 0 && (tf_refuses_mode(&f->cc) || tf_refuses_mode(&f->opt)) ? "refused" : kind;
        }
        if (note[0] != '\0')
        {
            const size_t cur = strlen(message);
            if (cur + strlen(note) + 4 < sizeof(message))
            {
                snprintf(message + cur, sizeof(message) - cur, " | %s", note);
            }
        }
        if (ok && mutant != NULL && mutant_len > 65536)
        {
            mutant[65536] = '\0';
        }
        wf_search_event(&cfg->search, token, kind, cause, message, ok && mutant != NULL ? mutant : "");
        free(mutant);
    }
}

// Replays every witness in --known FILE and fails if any unit is missing, no longer differs, or
// differs in another way.
static bool tf_verify_known(const TfCfg* cfg)
{
    bool ok = true;
    char src[PATH_MAX];
    char cc_obj[PATH_MAX];
    char opt_obj[PATH_MAX];
    char cc_log[PATH_MAX];
    char opt_log[PATH_MAX];
    snprintf(src, sizeof(src), "%s/witness.c", cfg->work_dir);
    snprintf(cc_obj, sizeof(cc_obj), "%s/witness_cc.o", cfg->work_dir);
    snprintf(opt_obj, sizeof(opt_obj), "%s/witness_opt.o", cfg->work_dir);
    snprintf(cc_log, sizeof(cc_log), "%s/witness_cc.err", cfg->work_dir);
    snprintf(opt_log, sizeof(opt_log), "%s/witness_opt.err", cfg->work_dir);
    for (uint32_t i = 0u; i < cfg->known_count; i += 1u)
    {
        const TfKnownRow* const row = &cfg->known[i];
        uint32_t unit_idx = 0u;
        if (!tf_find_unit_by_name(cfg, row->unit_name, &unit_idx))
        {
            fprintf(stderr, "wf_tokfuzz: %s:%u: witness unit '%s' (%" PRIu64 ":%s:%" PRIu64 ", %s) not found in input list\n", cfg->known_path, row->line_no, row->unit_name, row->seed, row->unit_name, row->unit_case, row->issue);
            ok = false;
            continue;
        }
        const TfUnit* const u = &cfg->units[unit_idx];
        TfPlan plan;
        tf_plan_unit_case(row->seed, u, unit_idx, row->unit_case, &plan);
        char* mutant = NULL;
        size_t mutant_len = 0u;
        if (!tf_emit_mutant(u, &plan, &mutant, &mutant_len))
        {
            fprintf(stderr, "wf_tokfuzz: allocation failed while checking witness %" PRIu64 ":%s:%" PRIu64 "\n", row->seed, row->unit_name, row->unit_case);
            ok = false;
            continue;
        }
        if (!tf_write_file(src, mutant, mutant_len))
        {
            fprintf(stderr, "wf_tokfuzz: cannot write witness file '%s': %s\n", src, strerror(errno));
            free(mutant);
            ok = false;
            continue;
        }
        const TfSaid cc = tf_ask_driver(cfg->cc_bin, cfg->cc_words, false, u, src, cc_obj, cc_log, cfg->timeout_sec);
        const TfSaid opt = tf_ask_driver(cfg->opt_bin, cfg->opt_words, cfg->opt_adds_o2, u, src, opt_obj, opt_log, cfg->timeout_sec);
        const TfDiffKind diff = tf_compare_said(&cc, &opt);
        if (diff == TF_DIFF_NONE)
        {
            printf("KNOWN RESOLVED [%s] replay=%" PRIu64 ":%s:%" PRIu64 " (%s): no longer differs (both %s); remove from %s\n", tf_diff_word(row->kind), row->seed, row->unit_name, row->unit_case, row->issue, tf_outcome_word(cc.outcome), cfg->known_path);
            ok = false;
        }
        else if (diff != row->kind || !tf_said_matches_pat(&cc, row->cc_outcome, row->cc_pat) || !tf_said_matches_pat(&opt, row->opt_outcome, row->opt_pat))
        {
            printf("KNOWN CHANGED [%s] replay=%" PRIu64 ":%s:%" PRIu64 " (%s): got [%s], update %s\n", tf_diff_word(row->kind), row->seed, row->unit_name, row->unit_case, row->issue, tf_diff_word(diff), cfg->known_path);
            printf("  cc:  %s (rc=%d)%s%s\n", tf_outcome_word(cc.outcome), cc.rc, cc.message[0] != '\0' ? ": " : "", cc.message);
            printf("  opt: %s (rc=%d)%s%s\n", tf_outcome_word(opt.outcome), opt.rc, opt.message[0] != '\0' ? ": " : "", opt.message);
            ok = false;
        }
        free(mutant);
    }
    (void)unlink(src);
    (void)unlink(cc_obj);
    (void)unlink(opt_obj);
    (void)unlink(cc_log);
    (void)unlink(opt_log);
    return ok;
}

static bool tf_run_worker(const TfCfg* cfg, TfShared* shared, uint32_t worker_id, uint64_t planned_cases, double deadline)
{
    const struct rlimit no_core = { 0u, 0u };
    (void)setrlimit(RLIMIT_CORE, &no_core);
    (void)signal(SIGXFSZ, SIG_IGN);
    char src[PATH_MAX];
    char cc_obj[PATH_MAX];
    char opt_obj[PATH_MAX];
    char cc_log[PATH_MAX];
    char opt_log[PATH_MAX];
    snprintf(src, sizeof(src), "%s/w%u.c", cfg->work_dir, worker_id);
    snprintf(cc_obj, sizeof(cc_obj), "%s/w%u_cc.o", cfg->work_dir, worker_id);
    snprintf(opt_obj, sizeof(opt_obj), "%s/w%u_opt.o", cfg->work_dir, worker_id);
    snprintf(cc_log, sizeof(cc_log), "%s/w%u_cc.err", cfg->work_dir, worker_id);
    snprintf(opt_log, sizeof(opt_log), "%s/w%u_opt.err", cfg->work_dir, worker_id);
    bool worker_ok = true;
    for (;;)
    {
        if (atomic_load(&shared->stop))
        {
            break;
        }
        if (cfg->has_seconds && tf_now_sec() >= deadline)
        {
            atomic_store(&shared->stop, true);
            break;
        }
        const uint64_t idx = atomic_fetch_add(&shared->next_case, 1u);
        if (planned_cases > 0u && idx >= planned_cases)
        {
            break;
        }
        if (cfg->worker_fault != NULL && strcmp(cfg->worker_fault, "die") == 0 && worker_id == 0u && idx >= 1u)
        {
            (void)raise(SIGKILL);
        }
        const uint32_t unit_idx = cfg->selected[(uint32_t)(idx % (uint64_t)cfg->selected_count)];
        const uint64_t unit_case = idx / (uint64_t)cfg->selected_count;
        const TfUnit* const u = &cfg->units[unit_idx];
        TfPlan plan;
        tf_plan_unit_case(cfg->seed, u, unit_idx, unit_case, &plan);
        char* mutant = NULL;
        size_t mutant_len = 0u;
        const bool alloc_fault = cfg->worker_fault != NULL && strcmp(cfg->worker_fault, "alloc") == 0 && idx == 2u;
        if (alloc_fault || !tf_emit_mutant(u, &plan, &mutant, &mutant_len))
        {
            fprintf(stderr, "wf_tokfuzz: worker %u: allocation failed emitting mutant %" PRIu64 ":%s:%" PRIu64 "\n", worker_id, cfg->seed, u->name, unit_case);
            atomic_fetch_add(&shared->worker_errors, 1u);
            atomic_store(&shared->stop, true);
            worker_ok = false;
            break;
        }
        if (!tf_write_file(src, mutant, mutant_len))
        {
            fprintf(stderr, "wf_tokfuzz: worker %u: cannot write mutant '%s' (%zu bytes): %s\n", worker_id, src, mutant_len, strerror(errno));
            free(mutant);
            atomic_fetch_add(&shared->worker_errors, 1u);
            atomic_store(&shared->stop, true);
            worker_ok = false;
            break;
        }
        const TfSaid cc = tf_ask_driver(cfg->cc_bin, cfg->cc_words, false, u, src, cc_obj, cc_log, cfg->timeout_sec);
        const TfSaid opt = tf_ask_driver(cfg->opt_bin, cfg->opt_words, cfg->opt_adds_o2, u, src, opt_obj, opt_log, cfg->timeout_sec);
        const TfDiffKind diff = tf_compare_said(&cc, &opt);
        if (diff == TF_DIFF_NONE)
        {
            if (cc.outcome == TF_OUT_ACCEPT)
            {
                atomic_fetch_add(&shared->both_accept, 1u);
            }
            else
            {
                atomic_fetch_add(&shared->both_refuse, 1u);
            }
        }
        else if (tf_matches_known(cfg, cfg->seed, u, unit_case, diff, &cc, &opt))
        {
            atomic_fetch_add(&shared->known_hits, 1u);
        }
        else
        {
            const uint32_t slot = atomic_fetch_add(&shared->finding_count, 1u);
            if (slot < BUSTER_TF_MAX_FINDINGS)
            {
                TfFinding* const f = &shared->findings[slot];
                f->order_key = u->order_key;
                f->unit_case = unit_case;
                f->unit_idx = unit_idx;
                f->kind = diff;
                f->cc = cc;
                f->opt = opt;
                snprintf(f->desc, sizeof(f->desc), "%s", plan.desc);
                f->saved_path[0] = '\0';
                if (cfg->out_dir != NULL)
                {
                    char safe_name[256];
                    tf_sanitize_name(u->name, safe_name, sizeof(safe_name));
                    snprintf(f->saved_path, sizeof(f->saved_path), "%s/finding_%" PRIu64 "_%s_%" PRIu64 ".c", cfg->out_dir, cfg->seed, safe_name, unit_case);
                    if (!tf_write_file(f->saved_path, mutant, mutant_len))
                    {
                        fprintf(stderr, "wf_tokfuzz: worker %u: cannot save finding '%s': %s\n", worker_id, f->saved_path, strerror(errno));
                        atomic_fetch_add(&shared->worker_errors, 1u);
                        atomic_store(&shared->stop, true);
                        worker_ok = false;
                    }
                }
            }
            if (cfg->max_findings > 0u && slot + 1u >= cfg->max_findings)
            {
                atomic_store(&shared->hit_max_findings, true);
                atomic_store(&shared->stop, true);
            }
        }
        atomic_fetch_add(&shared->done_cases, 1u);
        free(mutant);
        if (!worker_ok)
        {
            break;
        }
    }
    (void)unlink(src);
    (void)unlink(cc_obj);
    (void)unlink(opt_obj);
    (void)unlink(cc_log);
    (void)unlink(opt_log);
    return worker_ok;
}

static int tf_cmp_finding(const void* a, const void* b)
{
    const TfFinding* const fa = (const TfFinding*)a;
    const TfFinding* const fb = (const TfFinding*)b;
    int cmp = fa->unit_case < fb->unit_case ? -1 : fa->unit_case > fb->unit_case ? 1 : 0;
    if (cmp == 0)
    {
        cmp = fa->order_key < fb->order_key ? -1 : fa->order_key > fb->order_key ? 1 : 0;
    }
    if (cmp == 0)
    {
        cmp = fa->unit_idx < fb->unit_idx ? -1 : fa->unit_idx > fb->unit_idx ? 1 : 0;
    }
    return cmp;
}

static bool tf_prepare_dirs(TfCfg* cfg)
{
    bool ok = true;
    if (cfg->out_dir != NULL)
    {
        ok = tf_mkdir_p(cfg->out_dir);
        snprintf(cfg->work_dir, sizeof(cfg->work_dir), "%s", cfg->out_dir);
        cfg->own_work_dir = false;
    }
    else
    {
        snprintf(cfg->work_dir, sizeof(cfg->work_dir), "/dev/shm/wf_tokfuzz_XXXXXX");
        if (mkdtemp(cfg->work_dir) == NULL)
        {
            snprintf(cfg->work_dir, sizeof(cfg->work_dir), "/tmp/wf_tokfuzz_XXXXXX");
            ok = mkdtemp(cfg->work_dir) != NULL;
        }
        cfg->own_work_dir = ok;
    }
    return ok;
}

static int tf_cmd_run(TfCfg* cfg)
{
    int rc = 2;
    if (tf_load_inputs(cfg) && tf_load_known(cfg) && tf_prepare_dirs(cfg))
    {
        const bool known_ok = tf_verify_known(cfg);
        TfShared* const shared = mmap(NULL, sizeof(TfShared), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
        if (shared != MAP_FAILED)
        {
            memset(shared, 0, sizeof(*shared));
            const uint64_t planned_cases = cfg->has_cases ? cfg->cases : cfg->has_per_unit ? (uint64_t)cfg->selected_count * cfg->per_unit : 0u;
            const double start = tf_now_sec();
            const double deadline = start + cfg->seconds;
            const uint32_t jobs = cfg->jobs < 1u ? 1u : cfg->jobs > BUSTER_TF_MAX_JOBS ? BUSTER_TF_MAX_JOBS : cfg->jobs;
            pid_t pids[BUSTER_TF_MAX_JOBS];
            uint32_t spawned = 0u;
            bool worker_failed = false;
            bool fork_failed = false;
            if (jobs == 1u)
            {
                if (!tf_run_worker(cfg, shared, 0u, planned_cases, deadline))
                {
                    worker_failed = true;
                }
            }
            else
            {
                for (uint32_t w = 0u; w < jobs; w += 1u)
                {
                    const bool sim_fork_fail = cfg->worker_fault != NULL && strcmp(cfg->worker_fault, "fork") == 0 && w == 1u;
                    const pid_t pid = sim_fork_fail ? -1 : fork();
                    if (sim_fork_fail)
                    {
                        errno = EAGAIN;
                    }
                    if (pid == 0)
                    {
                        const bool ok = tf_run_worker(cfg, shared, w, planned_cases, deadline);
                        _exit(ok ? 0 : 2);
                    }
                    else if (pid > 0)
                    {
                        pids[spawned++] = pid;
                    }
                    else
                    {
                        fprintf(stderr, "wf_tokfuzz: fork failed for worker %u: %s\n", w, strerror(errno));
                        fork_failed = true;
                        atomic_store(&shared->stop, true);
                        break;
                    }
                }
                for (uint32_t w = 0u; w < spawned; w += 1u)
                {
                    int st = 0;
                    pid_t got = -1;
                    do
                    {
                        got = waitpid(pids[w], &st, 0);
                    }
                    while (got < 0 && errno == EINTR);
                    if (got != pids[w])
                    {
                        fprintf(stderr, "wf_tokfuzz: waitpid failed for worker %u: %s\n", w, strerror(errno));
                        worker_failed = true;
                    }
                    else if (WIFSIGNALED(st))
                    {
                        fprintf(stderr, "wf_tokfuzz: worker %u died by signal %d\n", w, WTERMSIG(st));
                        worker_failed = true;
                    }
                    else if (!WIFEXITED(st) || WEXITSTATUS(st) != 0)
                    {
                        fprintf(stderr, "wf_tokfuzz: worker %u exited with status %d\n", w, WIFEXITED(st) ? WEXITSTATUS(st) : -1);
                        worker_failed = true;
                    }
                }
            }
            const double elapsed = tf_now_sec() - start;
            const uint64_t done = atomic_load(&shared->done_cases);
            const uint64_t acc = atomic_load(&shared->both_accept);
            const uint64_t ref = atomic_load(&shared->both_refuse);
            const uint64_t known_hits = atomic_load(&shared->known_hits);
            const uint32_t total_findings = atomic_load(&shared->finding_count);
            const uint32_t worker_errors = atomic_load(&shared->worker_errors);
            const bool hit_max = atomic_load(&shared->hit_max_findings);
            const uint32_t stored = total_findings < BUSTER_TF_MAX_FINDINGS ? total_findings : BUSTER_TF_MAX_FINDINGS;
            if (stored > 1u)
            {
                qsort(shared->findings, stored, sizeof(TfFinding), tf_cmp_finding);
            }
            for (uint32_t i = 0u; i < stored; i += 1u)
            {
                tf_print_finding(cfg, cfg->seed, &shared->findings[i]);
                tf_emit_event(cfg, cfg->seed, &shared->findings[i]);
            }
            bool lost_cases = false;
            if (planned_cases > 0u && done < planned_cases && !hit_max && !cfg->has_seconds)
            {
                fprintf(stderr, "wf_tokfuzz: lost cases: completed %" PRIu64 " of %" PRIu64 " planned cases\n", done, planned_cases);
                lost_cases = true;
            }
            else if (done == 0u)
            {
                fprintf(stderr, "wf_tokfuzz: lost cases: 0 cases completed\n");
                lost_cases = true;
            }
            const double rate = elapsed > 0.0 ? (double)done / elapsed : 0.0;
            printf("wf_tokfuzz: seed=%" PRIu64 " units=%u/%u cases=%" PRIu64 " accept=%" PRIu64 " refuse=%" PRIu64 " known=%" PRIu64 " findings=%u elapsed=%.2fs rate=%.1f/s\n",
                   cfg->seed, cfg->selected_count, cfg->unit_count, done, acc, ref, known_hits, total_findings, elapsed, rate);
            if (fork_failed || worker_failed || worker_errors > 0u || lost_cases)
            {
                rc = 2;
            }
            else
            {
                wf_search_total(&cfg->search, done, done);
                rc = !known_ok || total_findings > 0u ? 1 : 0;
            }
            (void)munmap(shared, sizeof(TfShared));
        }
        if (cfg->own_work_dir)
        {
            tf_remove_flat_dir(cfg->work_dir);
        }
    }
    tf_free_inputs(cfg);
    return rc;
}

static int tf_cmd_replay(TfCfg* cfg, const char* spec)
{
    int rc = 2;
    uint64_t seed_val = 0u;
    uint64_t unit_case = 0u;
    char unit_name[256] = { 0 };
    if (!tf_parse_spec(spec, &seed_val, unit_name, sizeof(unit_name), &unit_case))
    {
        fprintf(stderr, "wf_tokfuzz: replay expects SEED:UNIT:CASE, got '%s'\n", spec);
    }
    else
    {
        cfg->seed = seed_val;
        bool loaded = false;
        if (cfg->unit_file_path != NULL)
        {
            uint32_t skipped_large = 0;
            uint32_t skipped_small = 0;
            loaded = tf_add_unit(cfg, unit_name, cfg->unit_file_path, (char* const*)cfg->extra_flags, cfg->extra_flag_count, &skipped_large, &skipped_small);
        }
        else
        {
            loaded = tf_load_inputs(cfg);
        }
        if (loaded && tf_load_known(cfg) && tf_prepare_dirs(cfg))
        {
            uint32_t unit_idx = 0u;
            if (!tf_find_unit_by_name(cfg, unit_name, &unit_idx))
            {
                fprintf(stderr, "wf_tokfuzz: unit '%s' not found in loaded inputs\n", unit_name);
            }
            else
            {
                const TfUnit* const u = &cfg->units[unit_idx];
                TfPlan plan;
                tf_plan_unit_case(seed_val, u, unit_idx, unit_case, &plan);
                char* mutant = NULL;
                size_t mutant_len = 0u;
                if (tf_emit_mutant(u, &plan, &mutant, &mutant_len))
                {
                    if (cfg->print_mutant)
                    {
                        (void)fwrite(mutant, 1u, mutant_len, stdout);
                    }
                    char src[PATH_MAX];
                    char cc_obj[PATH_MAX];
                    char opt_obj[PATH_MAX];
                    char cc_log[PATH_MAX];
                    char opt_log[PATH_MAX];
                    snprintf(src, sizeof(src), "%s/replay.c", cfg->work_dir);
                    snprintf(cc_obj, sizeof(cc_obj), "%s/replay_cc.o", cfg->work_dir);
                    snprintf(opt_obj, sizeof(opt_obj), "%s/replay_opt.o", cfg->work_dir);
                    snprintf(cc_log, sizeof(cc_log), "%s/replay_cc.err", cfg->work_dir);
                    snprintf(opt_log, sizeof(opt_log), "%s/replay_opt.err", cfg->work_dir);
                    if (tf_write_file(src, mutant, mutant_len))
                    {
                        const TfSaid cc = tf_ask_driver(cfg->cc_bin, cfg->cc_words, false, u, src, cc_obj, cc_log, cfg->timeout_sec);
                        const TfSaid opt = tf_ask_driver(cfg->opt_bin, cfg->opt_words, cfg->opt_adds_o2, u, src, opt_obj, opt_log, cfg->timeout_sec);
                        const TfDiffKind diff = tf_compare_said(&cc, &opt);
                        TfFinding f = { .order_key = u->order_key, .unit_case = unit_case, .unit_idx = unit_idx, .kind = diff, .cc = cc, .opt = opt };
                        snprintf(f.desc, sizeof(f.desc), "%s", plan.desc);
                        f.saved_path[0] = '\0';
                        tf_print_finding(cfg, seed_val, &f);
                        tf_emit_event(cfg, seed_val, &f);
                        wf_search_total(&cfg->search, 1, 1);
                        rc = diff == TF_DIFF_NONE ? 0 : 1;
                    }
                    else
                    {
                        fprintf(stderr, "wf_tokfuzz: cannot write replay file '%s': %s\n", src, strerror(errno));
                    }
                    free(mutant);
                }
            }
            if (cfg->own_work_dir)
            {
                tf_remove_flat_dir(cfg->work_dir);
            }
        }
        tf_free_inputs(cfg);
    }
    return rc;
}

// ---------------------------------------------------------------------------
// 8. Faulty driver wrapper and self-test
// ---------------------------------------------------------------------------

static int tf_cmd_fault(const char* kind, char* const* driver_argv)
{
    const char* out_obj = NULL;
    for (uint32_t i = 0u; driver_argv[i] != NULL; i += 1u)
    {
        if (strcmp(driver_argv[i], "-o") == 0 && driver_argv[i + 1u] != NULL)
        {
            out_obj = driver_argv[i + 1u];
        }
    }
    int rc = 2;
    if (out_obj == NULL)
    {
        fprintf(stderr, "wf_tokfuzz --fault: missing -o output path\n");
    }
    else
    {
        char err_path[PATH_MAX];
        snprintf(err_path, sizeof(err_path), "%s.fault.%d.err", out_obj, (int)getpid());
        rc = tf_exec(driver_argv, err_path, BUSTER_TF_DEFAULT_TIMEOUT);
        char raw[4096] = { 0 };
        FILE* const fp = fopen(err_path, "rb");
        if (fp != NULL)
        {
            (void)fread(raw, 1u, sizeof(raw) - 1u, fp);
            (void)fclose(fp);
        }
        (void)unlink(err_path);
        if (strcmp(kind, "swallow") == 0 && rc == 1)
        {
            (void)tf_write_file(out_obj, "FAKEOBJ", 7u);
            rc = 0;
        }
        else if (strcmp(kind, "message") == 0 && rc == 1)
        {
            fprintf(stderr, "wavefront opt compile failed (planted): planted different message\n");
        }
        else if (strcmp(kind, "crash") == 0 && rc == 1)
        {
            (void)raise(SIGABRT);
        }
        else if (raw[0] != '\0')
        {
            fputs(raw, stderr);
        }
    }
    return rc;
}

static int tf_exec_fsize(char* const argv[], const char* log_path, uint64_t fsize_limit)
{
    const pid_t pid = fork();
    if (pid == 0)
    {
        const int in_fd = open("/dev/null", O_RDONLY);
        const int log_fd = open(log_path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (in_fd >= 0 && log_fd >= 0 && dup2(in_fd, STDIN_FILENO) >= 0 && dup2(log_fd, STDOUT_FILENO) >= 0 && dup2(log_fd, STDERR_FILENO) >= 0)
        {
            (void)close(in_fd);
            (void)close(log_fd);
            const struct rlimit rl = { (rlim_t)fsize_limit, (rlim_t)fsize_limit };
            if (setrlimit(RLIMIT_FSIZE, &rl) == 0)
            {
                (void)alarm(30u);
                (void)execvp(argv[0], argv);
            }
        }
        _exit(127);
    }
    int status = -1;
    pid_t got = -1;
    do
    {
        got = pid > 0 ? waitpid(pid, &status, 0) : -1;
    }
    while (got < 0 && pid > 0 && errno == EINTR);
    return got != pid || pid <= 0 ? -1 : WIFEXITED(status) ? WEXITSTATUS(status) : WIFSIGNALED(status) ? 128 + WTERMSIG(status) : -1;
}

static bool tf_self_expect(const char* name, char* const argv[], int want_rc, const char* want_sub, const char* log_path, char* out_buf, size_t out_cap)
{
    const int rc = tf_exec(argv, log_path, 30u);
    char buf[8192] = { 0 };
    FILE* const fp = fopen(log_path, "rb");
    if (fp != NULL)
    {
        (void)fread(buf, 1u, sizeof(buf) - 1u, fp);
        (void)fclose(fp);
    }
    if (out_buf != NULL && out_cap > 0u)
    {
        snprintf(out_buf, out_cap, "%s", buf);
    }
    const bool ok = rc == want_rc && (want_sub == NULL || strstr(buf, want_sub) != NULL);
    if (!ok)
    {
        fprintf(stderr, "wf_tokfuzz self-test FAIL (%s): got rc=%d (want %d), output:\n%s\n", name, rc, want_rc, buf);
    }
    return ok;
}

static bool tf_self_test_list_invariance(const char* dir)
{
    static const char* const names[6] = { "grp/added", "grp/u0", "grp/u1", "grp/u2", "grp/u3", "grp/u4" };
    char paths[6][PATH_MAX];
    bool ok = true;
    for (uint32_t i = 0u; ok && i < 6u; i += 1u)
    {
        snprintf(paths[i], sizeof(paths[i]), "%s/inv_%u.c", dir, i);
        char src[256];
        const int n = snprintf(src, sizeof(src), "int fn_%u(int a, int b) { int s = a + b + %u; return s * 3 - a; }\n", i, i + 1u);
        ok = n > 0 && tf_write_file(paths[i], src, (size_t)n);
    }
    char list_base[PATH_MAX];
    char list_add[PATH_MAX];
    char list_rm[PATH_MAX];
    snprintf(list_base, sizeof(list_base), "%s/inv_base.tsv", dir);
    snprintf(list_add, sizeof(list_add), "%s/inv_add.tsv", dir);
    snprintf(list_rm, sizeof(list_rm), "%s/inv_rm.tsv", dir);
    if (ok)
    {
        char buf[4096];
        int n = snprintf(buf, sizeof(buf), "%s\t%s\n%s\t%s\n%s\t%s\n%s\t%s\n%s\t%s\n",
                         names[1], paths[1], names[2], paths[2], names[3], paths[3], names[4], paths[4], names[5], paths[5]);
        ok = n > 0 && tf_write_file(list_base, buf, (size_t)n);
        n = snprintf(buf, sizeof(buf), "%s\t%s\n%s\t%s\n%s\t%s\n%s\t%s\n%s\t%s\n%s\t%s\n",
                     names[0], paths[0], names[1], paths[1], names[2], paths[2], names[3], paths[3], names[4], paths[4], names[5], paths[5]);
        ok = ok && n > 0 && tf_write_file(list_add, buf, (size_t)n);
        n = snprintf(buf, sizeof(buf), "%s\t%s\n%s\t%s\n%s\t%s\n%s\t%s\n",
                     names[1], paths[1], names[3], paths[3], names[4], paths[4], names[5], paths[5]);
        ok = ok && n > 0 && tf_write_file(list_rm, buf, (size_t)n);
    }
    TfCfg cfg_base = { .seed = 6325u, .list_path = list_base, .has_select = true, .select_num = 1u, .select_den = 2u };
    TfCfg cfg_add = { .seed = 6325u, .list_path = list_add, .has_select = true, .select_num = 1u, .select_den = 2u };
    TfCfg cfg_rm = { .seed = 6325u, .list_path = list_rm, .has_select = true, .select_num = 1u, .select_den = 2u };
    ok = ok && tf_load_inputs(&cfg_base) && tf_load_inputs(&cfg_add) && tf_load_inputs(&cfg_rm);
    if (ok && (cfg_base.selected_count == 0u || cfg_base.selected_count == cfg_base.unit_count))
    {
        fprintf(stderr, "wf_tokfuzz self-test FAIL (list invariance): expected partial hash selection, got %u/%u\n", cfg_base.selected_count, cfg_base.unit_count);
        ok = false;
    }
    const char* const shared_names[4] = { "grp/u0", "grp/u2", "grp/u3", "grp/u4" };
    for (uint32_t i = 0u; ok && i < 4u; i += 1u)
    {
        uint32_t ib = 0u;
        uint32_t ia = 0u;
        uint32_t ir = 0u;
        ok = tf_find_unit_by_name(&cfg_base, shared_names[i], &ib) && tf_find_unit_by_name(&cfg_add, shared_names[i], &ia) && tf_find_unit_by_name(&cfg_rm, shared_names[i], &ir);
        if (ok)
        {
            bool sel_b = false;
            bool sel_a = false;
            bool sel_r = false;
            for (uint32_t k = 0u; k < cfg_base.selected_count; k += 1u)
            {
                sel_b = sel_b || cfg_base.selected[k] == ib;
            }
            for (uint32_t k = 0u; k < cfg_add.selected_count; k += 1u)
            {
                sel_a = sel_a || cfg_add.selected[k] == ia;
            }
            for (uint32_t k = 0u; k < cfg_rm.selected_count; k += 1u)
            {
                sel_r = sel_r || cfg_rm.selected[k] == ir;
            }
            if (sel_b != sel_a || sel_b != sel_r)
            {
                fprintf(stderr, "wf_tokfuzz self-test FAIL (list invariance): selection changed for '%s'\n", shared_names[i]);
                ok = false;
            }
            for (uint64_t c = 0u; ok && c < 3u; c += 1u)
            {
                TfPlan pb;
                TfPlan pa;
                TfPlan pr;
                tf_plan_unit_case(6325u, &cfg_base.units[ib], ib, c, &pb);
                tf_plan_unit_case(6325u, &cfg_add.units[ia], ia, c, &pa);
                tf_plan_unit_case(6325u, &cfg_rm.units[ir], ir, c, &pr);
                char* mb = NULL;
                char* ma = NULL;
                char* mr = NULL;
                size_t lb = 0u;
                size_t la = 0u;
                size_t lr = 0u;
                if (!tf_emit_mutant(&cfg_base.units[ib], &pb, &mb, &lb) || !tf_emit_mutant(&cfg_add.units[ia], &pa, &ma, &la) || !tf_emit_mutant(&cfg_rm.units[ir], &pr, &mr, &lr) || lb != la || lb != lr || memcmp(mb, ma, lb) != 0 || memcmp(mb, mr, lb) != 0)
                {
                    fprintf(stderr, "wf_tokfuzz self-test FAIL (list invariance): mutant changed for '%s':%" PRIu64 "\n", shared_names[i], c);
                    ok = false;
                }
                free(mb);
                free(ma);
                free(mr);
            }
        }
    }
    tf_free_inputs(&cfg_base);
    tf_free_inputs(&cfg_add);
    tf_free_inputs(&cfg_rm);
    return ok;
}

static int tf_cmd_self_test(const TfCfg* cfg)
{
    char dir[PATH_MAX];
    snprintf(dir, sizeof(dir), "/dev/shm/wf_tokfuzz_st_XXXXXX");
    bool ok = mkdtemp(dir) != NULL;
    if (!ok)
    {
        snprintf(dir, sizeof(dir), "/tmp/wf_tokfuzz_st_XXXXXX");
        ok = mkdtemp(dir) != NULL;
    }
    if (ok)
    {
        char sample[PATH_MAX];
        char big[PATH_MAX];
        char list[PATH_MAX];
        char list_plus[PATH_MAX];
        char known_file[PATH_MAX];
        char known_match[PATH_MAX];
        char known_wrong[PATH_MAX];
        char taken_dir[PATH_MAX];
        char log[PATH_MAX];
        snprintf(sample, sizeof(sample), "%s/sample.c", dir);
        snprintf(big, sizeof(big), "%s/big.c", dir);
        snprintf(list, sizeof(list), "%s/list.tsv", dir);
        snprintf(list_plus, sizeof(list_plus), "%s/list_plus.tsv", dir);
        snprintf(known_file, sizeof(known_file), "%s/known.tsv", dir);
        snprintf(known_match, sizeof(known_match), "%s/known_match.tsv", dir);
        snprintf(known_wrong, sizeof(known_wrong), "%s/known_wrong.tsv", dir);
        snprintf(taken_dir, sizeof(taken_dir), "%s/taken", dir);
        snprintf(log, sizeof(log), "%s/st.log", dir);
        // Valid C file with directives (which must never be mutated) and varied C constructs.
        static const char sample_src[] =
            "#define ADD_ONE(x) ((x) + 1)\n"
            "#if 1\n"
            "struct Pair { int a; int b; };\n"
            "#endif\n"
            "int sum_pairs(const struct Pair* p, int n)\n"
            "{\n"
            "    int total = 0;\n"
            "    for (int i = 0; i < n; i += 1)\n"
            "    {\n"
            "        total += ADD_ONE(p[i].a) + p[i].b;\n"
            "    }\n"
            "    return total;\n"
            "}\n";
        ok = tf_write_file(sample, sample_src, sizeof(sample_src) - 1u);
        if (ok)
        {
            char big_buf[4096];
            size_t pos = 0u;
            pos += (size_t)snprintf(big_buf + pos, sizeof(big_buf) - pos, "int big_fn(int x) {\n    int s = x;\n");
            for (uint32_t i = 0u; i < 90u && pos + 32u < sizeof(big_buf); i += 1u)
            {
                pos += (size_t)snprintf(big_buf + pos, sizeof(big_buf) - pos, "    s += (x ^ %u);\n", i);
            }
            pos += (size_t)snprintf(big_buf + pos, sizeof(big_buf) - pos, "    return s;\n}\n");
            ok = pos > 1500u && tf_write_file(big, big_buf, pos);
        }
        if (ok)
        {
            char buf[2048];
            int n = snprintf(buf, sizeof(buf), "st/sample\t%s\n", sample);
            ok = n > 0 && tf_write_file(list, buf, (size_t)n);
            n = snprintf(buf, sizeof(buf), "st/aaa_front\t%s\nst/sample\t%s\n", big, sample);
            ok = ok && n > 0 && tf_write_file(list_plus, buf, (size_t)n);
        }

        // 1. Clean control: real buster-cc vs buster-opt -O2 on 40 cases must be clean.
        if (ok)
        {
            char* av[] = { (char*)cfg->self, "run", "--cc", (char*)cfg->cc_bin[0], "--opt", (char*)cfg->opt_bin[0], "--list", list, "--seed", "7", "--cases", "40", "--jobs", "2", NULL };
            ok = tf_self_expect("clean control", av, 0, "findings=0", log, NULL, 0u);
        }

        // 2. Planted fault: opt swallows refusals -> must detect split, repeat across jobs=1 vs
        // jobs=2, replay identically even with a prepended unit in --list, and test --known.
        char out1[8192] = { 0 };
        char out2[8192] = { 0 };
        char spec1[256] = { 0 };
        if (ok)
        {
            char* av1[] = { (char*)cfg->self, "run", "--cc", (char*)cfg->cc_bin[0], "--opt-fault", "swallow", "--opt", (char*)cfg->opt_bin[0], "--list", list, "--seed", "7", "--cases", "30", "--jobs", "1", "--max-findings", "3", NULL };
            char* av2[] = { (char*)cfg->self, "run", "--cc", (char*)cfg->cc_bin[0], "--opt-fault", "swallow", "--opt", (char*)cfg->opt_bin[0], "--list", list, "--seed", "7", "--cases", "30", "--jobs", "2", "--max-findings", "3", NULL };
            ok = tf_self_expect("planted swallow (jobs=1)", av1, 1, "DIFF [split]", log, out1, sizeof(out1)) &&
                 tf_self_expect("planted swallow (jobs=2)", av2, 1, "DIFF [split]", log, out2, sizeof(out2));
            if (ok)
            {
                const char* const p1 = strstr(out1, "DIFF [split] replay=");
                const char* const p2 = strstr(out2, "DIFF [split] replay=");
                char spec2[256] = { 0 };
                if (p1 == NULL || p2 == NULL || sscanf(p1, "DIFF [split] replay=%255s", spec1) != 1 || sscanf(p2, "DIFF [split] replay=%255s", spec2) != 1 || strcmp(spec1, spec2) != 0 || strstr(spec1, ":st/sample:") == NULL)
                {
                    fprintf(stderr, "wf_tokfuzz self-test FAIL (repeatability): jobs=1 got '%s', jobs=2 got '%s'\n", spec1, spec2);
                    ok = false;
                }
                else if (strstr(out1, "lost cases") != NULL || strstr(out2, "lost cases") != NULL)
                {
                    fprintf(stderr, "wf_tokfuzz self-test FAIL (--max-findings reported lost cases)\n");
                    ok = false;
                }
                else
                {
                    // 3. Replay SEED:UNIT:CASE against a modified list that prepends another unit.
                    char* av_rep[] = { (char*)cfg->self, "replay", spec1, "--cc", (char*)cfg->cc_bin[0], "--opt-fault", "swallow", "--opt", (char*)cfg->opt_bin[0], "--list", list_plus, NULL };
                    ok = tf_self_expect("replay on shifted list", av_rep, 1, "DIFF [split]", log, NULL, 0u);
                }
            }
        }

        // 4. List invariance: adding/removing units never changes other units' selection or mutants.
        if (ok)
        {
            ok = tf_self_test_list_invariance(dir);
        }

        // 5. Known differences list: matching entry passes while fault is active, fails once fixed
        // or when the diff kind changes.
        if (ok)
        {
            char kbuf[1024];
            const char* const cc_line = strstr(out1, "  cc:  refuses (rc=1): ");
            char cc_msg[256] = { 0 };
            if (cc_line != NULL)
            {
                snprintf(cc_msg, sizeof(cc_msg), "%s", tf_strip_line_prefix(cc_line + 23));
                cc_msg[strcspn(cc_msg, "\r\n")] = '\0';
            }
            int n = snprintf(kbuf, sizeof(kbuf), "%s\tcase\tsplit\trefuses:*error*\taccepts\t#6325\tplanned swallow\n", spec1);
            ok = cc_msg[0] != '\0' && n > 0 && tf_write_file(known_file, kbuf, (size_t)n);
            n = snprintf(kbuf, sizeof(kbuf), "%s\tmatch\tsplit\trefuses:%s\taccepts\t#6325\tmatch swallow\n", spec1, cc_msg);
            ok = ok && n > 0 && tf_write_file(known_match, kbuf, (size_t)n);
            n = snprintf(kbuf, sizeof(kbuf), "%s\tcase\tmessage-diff\trefuses:*error*\trefuses:*error*\t#6325\twrong kind\n", spec1);
            ok = ok && n > 0 && tf_write_file(known_wrong, kbuf, (size_t)n);
            if (ok)
            {
                // Run only up to the witness case with --opt-fault swallow: extract unit_case from spec1.
                uint64_t ks = 0u;
                uint64_t kc = 0u;
                char ku[256] = { 0 };
                char cases_str[32];
                ok = tf_parse_spec(spec1, &ks, ku, sizeof(ku), &kc);
                snprintf(cases_str, sizeof(cases_str), "%" PRIu64, kc + 1u);
                char* av_pass[] = { (char*)cfg->self, "run", "--cc", (char*)cfg->cc_bin[0], "--opt-fault", "swallow", "--opt", (char*)cfg->opt_bin[0], "--list", list, "--known", known_file, "--seed", "7", "--cases", cases_str, "--jobs", "1", NULL };
                char* av_match[] = { (char*)cfg->self, "run", "--cc", (char*)cfg->cc_bin[0], "--opt-fault", "swallow", "--opt", (char*)cfg->opt_bin[0], "--list", list, "--known", known_match, "--seed", "7", "--cases", cases_str, "--jobs", "2", NULL };
                char* av_resolved[] = { (char*)cfg->self, "run", "--cc", (char*)cfg->cc_bin[0], "--opt", (char*)cfg->opt_bin[0], "--list", list, "--known", known_file, "--seed", "7", "--cases", cases_str, "--jobs", "1", NULL };
                char* av_changed[] = { (char*)cfg->self, "run", "--cc", (char*)cfg->cc_bin[0], "--opt-fault", "swallow", "--opt", (char*)cfg->opt_bin[0], "--list", list, "--known", known_wrong, "--seed", "7", "--cases", cases_str, "--jobs", "1", NULL };
                ok = ok &&
                     tf_self_expect("known case suppresses listed diff", av_pass, 0, "known=1 findings=0", log, NULL, 0u) &&
                     tf_self_expect("known match suppresses matching diff", av_match, 0, "known=1 findings=0", log, NULL, 0u) &&
                     tf_self_expect("known fails when resolved", av_resolved, 1, "KNOWN RESOLVED", log, NULL, 0u) &&
                     tf_self_expect("known fails when changed", av_changed, 1, "KNOWN CHANGED", log, NULL, 0u);
            }
        }

        // 6. Planted message-diff and crash faults.
        if (ok)
        {
            char* av_msg[] = { (char*)cfg->self, "run", "--cc", (char*)cfg->cc_bin[0], "--opt-fault", "message", "--opt", (char*)cfg->opt_bin[0], "--list", list, "--seed", "7", "--cases", "30", "--jobs", "2", "--max-findings", "1", NULL };
            char* av_cr[] = { (char*)cfg->self, "run", "--cc", (char*)cfg->cc_bin[0], "--opt-fault", "crash", "--opt", (char*)cfg->opt_bin[0], "--list", list, "--seed", "7", "--cases", "30", "--jobs", "2", "--max-findings", "1", NULL };
            ok = tf_self_expect("planted message-diff", av_msg, 1, "DIFF [message-diff]", log, NULL, 0u) &&
                 tf_self_expect("planted crash", av_cr, 1, "DIFF [crash]", log, NULL, 0u);
        }

        // 7. No lost cases: unwritable file (RLIMIT_FSIZE & read-only dir), failed allocation,
        // failed fork, and worker death must each fail the run.
        if (ok)
        {
            char* av_fsize[] = { (char*)cfg->self, "run", "--cc", (char*)cfg->cc_bin[0], "--opt", (char*)cfg->opt_bin[0], "--seed", "7", "--cases", "10", "--jobs", "2", big, NULL };
            const int rc_fsize = tf_exec_fsize(av_fsize, log, 1024u);
            if (rc_fsize != 2)
            {
                fprintf(stderr, "wf_tokfuzz self-test FAIL (RLIMIT_FSIZE): expected rc=2, got rc=%d\n", rc_fsize);
                ok = false;
            }
        }
        if (ok)
        {
            // A directory where the worker's file belongs refuses root's write as well, which 0555 doesn't.
            char taken[PATH_MAX + 16];
            snprintf(taken, sizeof(taken), "%s/w0.c", taken_dir);
            ok = mkdir(taken_dir, 0755) == 0 && mkdir(taken, 0755) == 0;
            if (ok)
            {
                char* av_ro[] = { (char*)cfg->self, "run", "--cc", (char*)cfg->cc_bin[0], "--opt", (char*)cfg->opt_bin[0], "--dir", taken_dir, "--seed", "7", "--cases", "5", "--jobs", "1", sample, NULL };
                ok = tf_self_expect("unwritable file", av_ro, 2, "cannot write mutant", log, NULL, 0u);
            }
            (void)rmdir(taken);
            (void)rmdir(taken_dir);
        }
        if (ok)
        {
            char* av_alloc[] = { (char*)cfg->self, "run", "--cc", (char*)cfg->cc_bin[0], "--opt", (char*)cfg->opt_bin[0], "--worker-fault", "alloc", "--seed", "7", "--cases", "10", "--jobs", "2", sample, NULL };
            char* av_fork[] = { (char*)cfg->self, "run", "--cc", (char*)cfg->cc_bin[0], "--opt", (char*)cfg->opt_bin[0], "--worker-fault", "fork", "--seed", "7", "--cases", "10", "--jobs", "2", sample, NULL };
            char* av_die[] = { (char*)cfg->self, "run", "--cc", (char*)cfg->cc_bin[0], "--opt", (char*)cfg->opt_bin[0], "--worker-fault", "die", "--seed", "7", "--cases", "10", "--jobs", "2", sample, NULL };
            ok = tf_self_expect("failed allocation", av_alloc, 2, "allocation failed", log, NULL, 0u) &&
                 tf_self_expect("failed fork", av_fork, 2, "fork failed", log, NULL, 0u) &&
                 tf_self_expect("worker dies", av_die, 2, "died by signal", log, NULL, 0u);
        }

        // 8. --seconds mode runs and finishes cleanly. The mutants go by the unit's name, which the list fixes: with the path of this run's
        // directory each run had others, and one in CI had two errors, of which the drivers name another one first.
        if (ok)
        {
            char* av[] = { (char*)cfg->self, "run", "--cc", (char*)cfg->cc_bin[0], "--opt", (char*)cfg->opt_bin[0], "--list", list, "--seed", "11", "--seconds", "0.3", "--jobs", "2", NULL };
            ok = tf_self_expect("--seconds mode", av, 0, "findings=0", log, NULL, 0u);
        }

        // 9. Directive preservation: verify no token in sample_src starts inside '#define' or '#if'.
        if (ok)
        {
            TfToken* toks = NULL;
            uint32_t cnt = 0u;
            const bool tok_ok = tf_tokenize(sample_src, sizeof(sample_src) - 1u, &toks, &cnt);
            const char* const body = strstr(sample_src, "struct Pair");
            const uint32_t body_off = body != NULL ? (uint32_t)(body - sample_src) : 0u;
            if (!tok_ok || cnt == 0u || toks[0].offset != body_off)
            {
                fprintf(stderr, "wf_tokfuzz self-test FAIL (directive skip): first token offset=%u (want %u)\n", cnt > 0u ? toks[0].offset : 0u, body_off);
                ok = false;
            }
            free(toks);
        }

        // 10. Mode-table multi-word commands and event observations (G1 / #7187 survival).
        if (ok)
        {
            char modes_file[PATH_MAX + 32];
            char events_file[PATH_MAX + 32];
            char modes_buf[2048];
            snprintf(modes_file, sizeof(modes_file), "%s/modes.tsv", dir);
            snprintf(events_file, sizeof(events_file), "%s/events.tsv", dir);
            const int n = snprintf(modes_buf, sizeof(modes_buf), "test/base/plain\tO0\t%s\n" "test/base/plain\tO2\t%s\t--fault\tswallow\t%s\t-O2\n", cfg->cc_bin[0], cfg->self, cfg->opt_bin[0]);
            ok = n > 0 && (size_t)n < sizeof(modes_buf) && tf_write_file(modes_file, modes_buf, (size_t)n);
            if (ok)
            {
                char* av_m[] = { (char*)cfg->self, "run", "--modes", modes_file, "--profile", "test/base/plain", "--events", events_file, "--list", list, "--seed", "7", "--cases", "30", "--jobs", "1", "--max-findings", "1", NULL };
                ok = tf_self_expect("mode table and events", av_m, 1, "DIFF [split]", log, NULL, 0);
            }
            if (ok)
            {
                size_t ev_len = 0;
                bool ev_large = false;
                char* const ev = tf_read_file(events_file, 0, &ev_len, &ev_large);
                ok = ev != NULL && strstr(ev, "\tsplit\tO0:refuses/O2:accepts\t") != NULL && strstr(ev, "\ntotal\t") != NULL;
                free(ev);
            }
        }

        // 11. In-context split confirmation: quoted local header resolves under -iquote (becomes refused,
        // not split), missing reference compiler becomes setup-error, and crashing reference becomes reference.
        // A driver that refuses the mode is refused, too, where the references refuse the unit (#7232).
        if (ok)
        {
            char qdir[PATH_MAX + 32];
            char qhdr[PATH_MAX + 48];
            char qsrc[PATH_MAX + 48];
            char qlist[PATH_MAX + 32];
            char qmodes[PATH_MAX + 32];
            char qrefuse[PATH_MAX + 32];
            char qcrash[PATH_MAX + 32];
            char qev_ok[PATH_MAX + 32];
            char qev_setup[PATH_MAX + 32];
            char qev_crash[PATH_MAX + 32];
            char qev_mode[PATH_MAX + 32];
            snprintf(qdir, sizeof(qdir), "%s/quoted", dir);
            snprintf(qhdr, sizeof(qhdr), "%s/pairs.h", qdir);
            snprintf(qsrc, sizeof(qsrc), "%s/uses_pairs.c", qdir);
            snprintf(qlist, sizeof(qlist), "%s/qlist.tsv", dir);
            snprintf(qmodes, sizeof(qmodes), "%s/qmodes.tsv", dir);
            snprintf(qrefuse, sizeof(qrefuse), "%s/refuse_opt.sh", dir);
            snprintf(qcrash, sizeof(qcrash), "%s/crash_clang.sh", dir);
            snprintf(qev_ok, sizeof(qev_ok), "%s/qev_ok.tsv", dir);
            snprintf(qev_setup, sizeof(qev_setup), "%s/qev_setup.tsv", dir);
            snprintf(qev_crash, sizeof(qev_crash), "%s/qev_crash.tsv", dir);
            snprintf(qev_mode, sizeof(qev_mode), "%s/qev_mode.tsv", dir);
            static const char hdr_text[] = "typedef int PairVal;\n";
            static const char src_text[] = "#include \"pairs.h\"\nPairVal pair_fn(PairVal a) { ; ; ; ; ; ; ; ; ; ; ; ; return a; }\n";
            static const char ref_sh[] = "#!/bin/sh\necho 'error: -fPIE is incompatible with -O0 fallback emission' >&2\nexit 1\n";
            static const char cr_sh[] = "#!/bin/sh\nkill -SEGV $$\n";
            char qlist_buf[PATH_MAX + 64];
            char qmodes_buf[2048];
            const int ln = snprintf(qlist_buf, sizeof(qlist_buf), "quoted/uses_pairs\t%s\n", qsrc);
            const int mn = snprintf(qmodes_buf, sizeof(qmodes_buf), "test/base/pie\tO0\t%s\n" "test/base/pie\tO2\t%s\n", cfg->cc_bin[0], qrefuse);
            ok = mkdir(qdir, 0755) == 0 &&
                 tf_write_file(qhdr, hdr_text, sizeof(hdr_text) - 1) &&
                 tf_write_file(qsrc, src_text, sizeof(src_text) - 1) &&
                 ln > 0 && tf_write_file(qlist, qlist_buf, (size_t)ln) &&
                 tf_write_file(qrefuse, ref_sh, sizeof(ref_sh) - 1) && chmod(qrefuse, 0755) == 0 &&
                 tf_write_file(qcrash, cr_sh, sizeof(cr_sh) - 1) && chmod(qcrash, 0755) == 0 &&
                 mn > 0 && tf_write_file(qmodes, qmodes_buf, (size_t)mn);
            if (ok)
            {
                char* av_ok[] = { (char*)cfg->self, "run", "--modes", qmodes, "--profile", "test/base/pie", "--events", qev_ok, "--list", qlist, "--seed", "1", "--cases", "12", "--jobs", "1", "--max-findings", "12", NULL };
                char* av_setup[] = { (char*)cfg->self, "run", "--modes", qmodes, "--profile", "test/base/pie", "--clang", "/nonexistent_buster_clang", "--events", qev_setup, "--list", qlist, "--seed", "1", "--cases", "12", "--jobs", "1", "--max-findings", "12", NULL };
                char* av_crash[] = { (char*)cfg->self, "run", "--modes", qmodes, "--profile", "test/base/pie", "--clang", qcrash, "--events", qev_crash, "--list", qlist, "--seed", "1", "--cases", "12", "--jobs", "1", "--max-findings", "12", NULL };
                char* av_mode[] = { (char*)cfg->self, "run", "--modes", qmodes, "--profile", "test/base/pie", "--clang", qrefuse, "--gcc", qrefuse, "--events", qev_mode, "--list", qlist, "--seed", "1", "--cases", "12", "--jobs", "1", "--max-findings", "12", NULL };
                ok = tf_self_expect("quoted header split confirm", av_ok, 1, "DIFF [split]", log, NULL, 0) &&
                     tf_self_expect("missing reference setup-error", av_setup, 1, "DIFF [split]", log, NULL, 0) &&
                     tf_self_expect("crashing reference confirm", av_crash, 1, "DIFF [split]", log, NULL, 0) &&
                     tf_self_expect("refused mode confirm", av_mode, 1, "DIFF [split]", log, NULL, 0);
            }
            if (ok)
            {
                size_t l1 = 0, l2 = 0, l3 = 0, l4 = 0;
                bool b1 = false, b2 = false, b3 = false, b4 = false;
                char* const e1 = tf_read_file(qev_ok, 0, &l1, &b1);
                char* const e2 = tf_read_file(qev_setup, 0, &l2, &b2);
                char* const e3 = tf_read_file(qev_crash, 0, &l3, &b3);
                char* const e4 = tf_read_file(qev_mode, 0, &l4, &b4);
                ok = e1 != NULL && strstr(e1, "\trefused\tO0:accepts/O2:refuses\t") != NULL &&
                     e2 != NULL && strstr(e2, "\tsetup-error\tO0:accepts/O2:refuses\t") != NULL && strstr(e2, "\tsplit\t") == NULL &&
                     e3 != NULL && strstr(e3, "\treference\tO0:accepts/O2:refuses\t") != NULL && strstr(e3, "\tsplit\t") == NULL &&
                     e4 != NULL && strstr(e4, "\trefused\tO0:accepts/O2:refuses\t") != NULL && strstr(e4, "\tsplit\t") == NULL;
                if (!ok)
                {
                    fprintf(stderr, "wf_tokfuzz self-test FAIL (in-context confirm): ok=%s setup=%s crash=%s mode=%s\n",
                            e1 != NULL ? e1 : "(null)", e2 != NULL ? e2 : "(null)", e3 != NULL ? e3 : "(null)", e4 != NULL ? e4 : "(null)");
                }
                free(e1);
                free(e2);
                free(e3);
                free(e4);
            }
            tf_remove_flat_dir(qdir);
        }

        tf_remove_flat_dir(dir);
    }
    if (ok)
    {
        printf("wf_tokfuzz self-test: PASS (clean control, list invariance, known list, planted split/message-diff/crash, lost-case checks, replay, --seconds, directive skip, mode table, in-context confirm)\n");
    }
    return ok ? 0 : 1;
}

// ---------------------------------------------------------------------------
// 9. Main and CLI parsing
// ---------------------------------------------------------------------------

static void tf_usage(void)
{
    fprintf(stderr,
            "usage: wf_tokfuzz [run] [options] [FILE.c...]\n"
            "       wf_tokfuzz replay SEED:UNIT:CASE [options] [FILE.c...]\n"
            "       wf_tokfuzz self-test [--cc BIN] [--opt BIN]\n"
            "options: --cc BIN --opt BIN --clang BIN --gcc BIN --modes FILE --profile NAME --events FILE\n"
            "         --seed N --seconds N --cases N --per-unit N --select K/M --jobs N\n"
            "         --list FILE --unit-file FILE --known FILE --flag ARG --max-bytes N --max-findings N\n"
            "         --timeout N --dir DIR --print-mutant\n");
}

int main(int argc, char** argv)
{
    int rc = 2;
    if (argc >= 4 && strcmp(argv[1], "--fault") == 0)
    {
        rc = tf_cmd_fault(argv[2], argv + 3);
    }
    else
    {
        TfCfg cfg = { 0 };
        const ssize_t self_len = readlink("/proc/self/exe", cfg.self, sizeof(cfg.self) - 1u);
        if (self_len > 0)
        {
            cfg.self[self_len] = '\0';
        }
        else
        {
            snprintf(cfg.self, sizeof(cfg.self), "%s", argv[0]);
        }
        const char* cc_path = "build/buster-cc";
        const char* opt_path = "build/buster-opt";
        const char* opt_fault = NULL;
        cfg.clang_bin = "clang";
        cfg.gcc_bin = "gcc";
        cfg.opt_adds_o2 = true;
        cfg.seed = 1u;
        cfg.seconds = 10.0;
        cfg.jobs = tf_default_jobs();
        cfg.max_bytes = BUSTER_TF_DEFAULT_MAX_BYTES;
        cfg.max_findings = 20u;
        cfg.timeout_sec = BUSTER_TF_DEFAULT_TIMEOUT;

        const char* cmd = "run";
        const char* replay_spec = NULL;
        int argi = 1;
        if (argi < argc && (strcmp(argv[argi], "run") == 0 || strcmp(argv[argi], "self-test") == 0 || strcmp(argv[argi], "replay") == 0))
        {
            cmd = argv[argi++];
            if (strcmp(cmd, "replay") == 0 && argi < argc)
            {
                replay_spec = argv[argi++];
            }
        }
        const char** pos = malloc((size_t)(argc + 1) * sizeof(const char*));
        bool parse_ok = pos != NULL;
        while (parse_ok && argi < argc)
        {
            const char* const a = argv[argi++];
            if (strcmp(a, "--cc") == 0 && argi < argc)
            {
                cc_path = argv[argi++];
                cfg.has_legacy_driver = true;
            }
            else if (strcmp(a, "--opt") == 0 && argi < argc)
            {
                opt_path = argv[argi++];
                cfg.has_legacy_driver = true;
            }
            else if (strcmp(a, "--opt-fault") == 0 && argi < argc)
            {
                opt_fault = argv[argi++];
                cfg.has_legacy_driver = true;
            }
            else if (strcmp(a, "--clang") == 0 && argi < argc)
            {
                cfg.clang_bin = argv[argi++];
            }
            else if (strcmp(a, "--gcc") == 0 && argi < argc)
            {
                cfg.gcc_bin = argv[argi++];
            }
            else if ((strcmp(a, "--modes") == 0 || strcmp(a, "--profile") == 0 || strcmp(a, "--events") == 0) && argi < argc)
            {
                parse_ok = wf_search_option(&cfg.search, a, argv[argi++]);
            }
            else if (strcmp(a, "--worker-fault") == 0 && argi < argc)
            {
                cfg.worker_fault = argv[argi++];
            }
            else if (strcmp(a, "--seed") == 0 && argi < argc)
            {
                cfg.seed = strtoull(argv[argi++], NULL, 10);
            }
            else if (strcmp(a, "--seconds") == 0 && argi < argc)
            {
                cfg.seconds = strtod(argv[argi++], NULL);
                cfg.has_seconds = true;
            }
            else if (strcmp(a, "--cases") == 0 && argi < argc)
            {
                cfg.cases = strtoull(argv[argi++], NULL, 10);
                cfg.has_cases = true;
                parse_ok = cfg.cases > 0u;
            }
            else if (strcmp(a, "--per-unit") == 0 && argi < argc)
            {
                cfg.per_unit = strtoull(argv[argi++], NULL, 10);
                cfg.has_per_unit = true;
                parse_ok = cfg.per_unit > 0u;
            }
            else if (strcmp(a, "--select") == 0 && argi < argc)
            {
                cfg.has_select = true;
                parse_ok = tf_parse_ratio(argv[argi++], &cfg.select_num, &cfg.select_den);
            }
            else if (strcmp(a, "--jobs") == 0 && argi < argc)
            {
                cfg.jobs = (uint32_t)strtoul(argv[argi++], NULL, 10);
            }
            else if (strcmp(a, "--list") == 0 && argi < argc)
            {
                cfg.list_path = argv[argi++];
            }
            else if (strcmp(a, "--unit-file") == 0 && argi < argc)
            {
                cfg.unit_file_path = argv[argi++];
            }
            else if (strcmp(a, "--known") == 0 && argi < argc)
            {
                cfg.known_path = argv[argi++];
            }
            else if (strcmp(a, "--flag") == 0 && argi < argc)
            {
                if (cfg.extra_flag_count < BUSTER_TF_MAX_FLAGS)
                {
                    cfg.extra_flags[cfg.extra_flag_count++] = argv[argi++];
                }
                else
                {
                    parse_ok = false;
                }
            }
            else if (strcmp(a, "--max-bytes") == 0 && argi < argc)
            {
                cfg.max_bytes = (uint32_t)strtoul(argv[argi++], NULL, 10);
            }
            else if (strcmp(a, "--max-findings") == 0 && argi < argc)
            {
                cfg.max_findings = (uint32_t)strtoul(argv[argi++], NULL, 10);
            }
            else if (strcmp(a, "--timeout") == 0 && argi < argc)
            {
                cfg.timeout_sec = (uint32_t)strtoul(argv[argi++], NULL, 10);
            }
            else if (strcmp(a, "--dir") == 0 && argi < argc)
            {
                cfg.out_dir = argv[argi++];
            }
            else if (strcmp(a, "--print-mutant") == 0)
            {
                cfg.print_mutant = true;
            }
            else if (a[0] == '-')
            {
                fprintf(stderr, "wf_tokfuzz: unknown option '%s'\n", a);
                parse_ok = false;
            }
            else
            {
                pos[cfg.pos_file_count++] = a;
            }
        }
        const bool is_self = strcmp(cmd, "self-test") == 0;
        const bool has_modes = cfg.search.modes != NULL || cfg.search.profile != NULL;
        if (parse_ok && cfg.has_cases && cfg.has_per_unit)
        {
            fprintf(stderr, "wf_tokfuzz: --cases and --per-unit cannot be combined\n");
            parse_ok = false;
        }
        if (parse_ok && has_modes && (cfg.has_legacy_driver || is_self))
        {
            fprintf(stderr, "wf_tokfuzz: --modes/--profile cannot be combined with --cc, --opt, --opt-fault or self-test\n");
            parse_ok = false;
        }
        if (parse_ok && cfg.search.events != NULL && (cfg.known_path != NULL || is_self))
        {
            fprintf(stderr, "wf_tokfuzz: --events cannot be combined with --known or self-test\n");
            parse_ok = false;
        }
        if (parse_ok)
        {
            if (wf_search_open(&cfg.search, has_modes ? 5 : 0))
            {
                if (!cfg.has_cases && !cfg.has_per_unit && !cfg.has_seconds)
                {
                    cfg.has_seconds = true;
                }
                cfg.pos_files = pos;
                if (has_modes)
                {
                    for (uint32_t i = 0; i < cfg.search.command[0].count; i += 1)
                    {
                        cfg.cc_bin[i] = cfg.search.command[0].words[i];
                    }
                    cfg.cc_words = cfg.search.command[0].count;
                    for (uint32_t i = 0; i < cfg.search.command[2].count; i += 1)
                    {
                        cfg.opt_bin[i] = cfg.search.command[2].words[i];
                    }
                    cfg.opt_words = cfg.search.command[2].count;
                    cfg.opt_adds_o2 = false;
                }
                else
                {
                    cfg.cc_bin[0] = cc_path;
                    cfg.cc_words = 1u;
                    if (opt_fault != NULL)
                    {
                        cfg.opt_bin[0] = cfg.self;
                        cfg.opt_bin[1] = "--fault";
                        cfg.opt_bin[2] = opt_fault;
                        cfg.opt_bin[3] = opt_path;
                        cfg.opt_words = 4u;
                    }
                    else
                    {
                        cfg.opt_bin[0] = opt_path;
                        cfg.opt_words = 1u;
                    }
                }
                if (is_self)
                {
                    rc = tf_cmd_self_test(&cfg);
                }
                else if (strcmp(cmd, "replay") == 0)
                {
                    if (replay_spec == NULL)
                    {
                        tf_usage();
                    }
                    else
                    {
                        rc = tf_cmd_replay(&cfg, replay_spec);
                    }
                }
                else
                {
                    rc = tf_cmd_run(&cfg);
                }
                if (!wf_search_close(&cfg.search))
                {
                    rc = 2;
                }
            }
        }
        else
        {
            tf_usage();
        }
        free(pos);
    }
    return rc;
}
