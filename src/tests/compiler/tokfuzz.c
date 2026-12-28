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
//   wf_tokfuzz [run] [options] [FILE.c...]
//   wf_tokfuzz replay SEED:INDEX [options] [FILE.c...]
//   wf_tokfuzz self-test [--cc BIN] [--opt BIN]
//
// Options:
//   --cc BIN           buster-cc binary (default: build/buster-cc)
//   --opt BIN          buster-opt binary (default: build/buster-opt)
//   --seed N           PRNG seed (uint64, default: 1)
//   --seconds N        wall-clock budget in seconds (default: 10 when --cases is unset)
//   --cases N          exact number of mutants to test (0..N-1; repeatable for a seed)
//   --jobs N           parallel worker processes (default: CPU affinity count, capped at 4)
//   --list FILE        TSV of units: NAME<tab>PATH[<tab>FLAG...]
//   --flag ARG         extra compiler flag for positional files (repeatable)
//   --max-bytes N      skip input files larger than N bytes (default: 262144, 0 = unlimited)
//   --max-findings N   stop after N findings (default: 20, 0 = unlimited)
//   --timeout N        per-compile timeout in seconds (default: 10)
//   --dir DIR          directory for saved failing mutants and logs (kept when set)
//   --print-mutant     in replay mode, print the mutated source to stdout
//
// Layout: PRNG and helpers; C tokenizer; mutation planner and writer; driver runner and verdict
// normalizer; input loader; parallel campaign runner and reporting; planted-fault self-test; main.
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
    char* flags[BUSTER_TF_MAX_FLAGS];
    uint32_t flag_count;
    TfToken* tokens;
    uint32_t token_count;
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

typedef struct TfFinding TfFinding;
struct TfFinding
{
    uint64_t case_index;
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
    _Atomic uint32_t finding_count;
    _Atomic bool stop;
    TfFinding findings[BUSTER_TF_MAX_FINDINGS];
};

typedef struct TfCfg TfCfg;
struct TfCfg
{
    char self[PATH_MAX];
    const char* cc_bin[4];
    uint32_t cc_words;
    const char* opt_bin[4];
    uint32_t opt_words;
    const char* list_path;
    const char* out_dir;
    char work_dir[PATH_MAX];
    bool own_work_dir;
    bool print_mutant;
    uint64_t seed;
    uint64_t cases;
    bool has_cases;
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
// 1. PRNG, time, and file helpers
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
    size_t written = 0u;
    while (ok && written < size)
    {
        const ssize_t w = write(fd, (const char*)data + written, size - written);
        if (w <= 0)
        {
            ok = false;
        }
        else
        {
            written += (size_t)w;
        }
    }
    if (fd >= 0)
    {
        ok = close(fd) == 0 && ok;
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
// 3. Mutation planner and emitter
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

static void tf_plan_case(const TfCfg* cfg, uint64_t case_index, TfPlan* plan)
{
    static const char* const mut_names[TF_MUT_COUNT] = { "drop", "repeat", "swap", "replace", "insert" };
    memset(plan, 0, sizeof(*plan));
    uint64_t rng = tf_mix64(cfg->seed ^ UINT64_C(0x9e3779b97f4a7c15)) ^ tf_mix64(case_index + 1u);
    plan->unit_idx = tf_rng_bound(&rng, cfg->unit_count);
    const TfUnit* const u = &cfg->units[plan->unit_idx];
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

static TfSaid tf_ask_driver(const char* const* driver_words, uint32_t driver_word_count, bool is_opt, const TfUnit* u, const char* src, const char* obj, const char* log_path, uint32_t timeout_sec)
{
    char* argv[BUSTER_TF_MAX_FLAGS + 24u];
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
// 5. Input loading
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
    cfg->units = NULL;
    cfg->unit_count = 0u;
    cfg->unit_cap = 0u;
}

// ---------------------------------------------------------------------------
// 6. Campaign runner and reporting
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

static void tf_print_finding(const TfCfg* cfg, const TfFinding* f)
{
    const TfUnit* const u = &cfg->units[f->unit_idx];
    printf("DIFF [%s] seed=%" PRIu64 ":%" PRIu64 " unit=%s edit=%s\n", tf_diff_word(f->kind), cfg->seed, f->case_index, u->name, f->desc);
    printf("  cc:  %s (rc=%d)%s%s\n", tf_outcome_word(f->cc.outcome), f->cc.rc, f->cc.message[0] != '\0' ? ": " : "", f->cc.message);
    printf("  opt: %s (rc=%d)%s%s\n", tf_outcome_word(f->opt.outcome), f->opt.rc, f->opt.message[0] != '\0' ? ": " : "", f->opt.message);
    if (f->saved_path[0] != '\0')
    {
        printf("  file: %s\n", f->saved_path);
    }
}

static void tf_run_worker(const TfCfg* cfg, TfShared* shared, uint32_t worker_id, double deadline)
{
    const struct rlimit no_core = { 0u, 0u };
    (void)setrlimit(RLIMIT_CORE, &no_core);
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
        if (cfg->has_cases && idx >= cfg->cases)
        {
            break;
        }
        TfPlan plan;
        tf_plan_case(cfg, idx, &plan);
        const TfUnit* const u = &cfg->units[plan.unit_idx];
        char* mutant = NULL;
        size_t mutant_len = 0u;
        if (!tf_emit_mutant(u, &plan, &mutant, &mutant_len))
        {
            atomic_store(&shared->stop, true);
            break;
        }
        const bool wrote = tf_write_file(src, mutant, mutant_len);
        if (wrote)
        {
            const TfSaid cc = tf_ask_driver(cfg->cc_bin, cfg->cc_words, false, u, src, cc_obj, cc_log, cfg->timeout_sec);
            const TfSaid opt = tf_ask_driver(cfg->opt_bin, cfg->opt_words, true, u, src, opt_obj, opt_log, cfg->timeout_sec);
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
            else
            {
                const uint32_t slot = atomic_fetch_add(&shared->finding_count, 1u);
                if (slot < BUSTER_TF_MAX_FINDINGS)
                {
                    TfFinding* const f = &shared->findings[slot];
                    f->case_index = idx;
                    f->unit_idx = plan.unit_idx;
                    f->kind = diff;
                    f->cc = cc;
                    f->opt = opt;
                    snprintf(f->desc, sizeof(f->desc), "%s", plan.desc);
                    f->saved_path[0] = '\0';
                    if (cfg->out_dir != NULL)
                    {
                        snprintf(f->saved_path, sizeof(f->saved_path), "%s/finding_%" PRIu64 "_%" PRIu64 ".c", cfg->out_dir, cfg->seed, idx);
                        (void)tf_write_file(f->saved_path, mutant, mutant_len);
                    }
                }
                if (cfg->max_findings > 0u && slot + 1u >= cfg->max_findings)
                {
                    atomic_store(&shared->stop, true);
                }
            }
            atomic_fetch_add(&shared->done_cases, 1u);
        }
        free(mutant);
    }
    (void)unlink(src);
    (void)unlink(cc_obj);
    (void)unlink(opt_obj);
    (void)unlink(cc_log);
    (void)unlink(opt_log);
}

static int tf_cmp_finding(const void* a, const void* b)
{
    const TfFinding* const fa = (const TfFinding*)a;
    const TfFinding* const fb = (const TfFinding*)b;
    return fa->case_index < fb->case_index ? -1 : fa->case_index > fb->case_index ? 1 : 0;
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
    if (tf_load_inputs(cfg) && tf_prepare_dirs(cfg))
    {
        TfShared* const shared = mmap(NULL, sizeof(TfShared), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
        if (shared != MAP_FAILED)
        {
            memset(shared, 0, sizeof(*shared));
            const double start = tf_now_sec();
            const double deadline = start + cfg->seconds;
            const uint32_t jobs = cfg->jobs < 1u ? 1u : cfg->jobs > BUSTER_TF_MAX_JOBS ? BUSTER_TF_MAX_JOBS : cfg->jobs;
            pid_t pids[BUSTER_TF_MAX_JOBS];
            uint32_t spawned = 0u;
            if (jobs == 1u)
            {
                tf_run_worker(cfg, shared, 0u, deadline);
            }
            else
            {
                for (uint32_t w = 0u; w < jobs; w += 1u)
                {
                    const pid_t pid = fork();
                    if (pid == 0)
                    {
                        tf_run_worker(cfg, shared, w, deadline);
                        _exit(0);
                    }
                    else if (pid > 0)
                    {
                        pids[spawned++] = pid;
                    }
                }
                for (uint32_t w = 0u; w < spawned; w += 1u)
                {
                    int st = 0;
                    while (waitpid(pids[w], &st, 0) < 0 && errno == EINTR)
                    {
                    }
                }
            }
            const double elapsed = tf_now_sec() - start;
            const uint64_t done = atomic_load(&shared->done_cases);
            const uint64_t acc = atomic_load(&shared->both_accept);
            const uint64_t ref = atomic_load(&shared->both_refuse);
            const uint32_t total_findings = atomic_load(&shared->finding_count);
            const uint32_t stored = total_findings < BUSTER_TF_MAX_FINDINGS ? total_findings : BUSTER_TF_MAX_FINDINGS;
            if (stored > 1u)
            {
                qsort(shared->findings, stored, sizeof(TfFinding), tf_cmp_finding);
            }
            for (uint32_t i = 0u; i < stored; i += 1u)
            {
                tf_print_finding(cfg, &shared->findings[i]);
            }
            const double rate = elapsed > 0.0 ? (double)done / elapsed : 0.0;
            printf("wf_tokfuzz: seed=%" PRIu64 " units=%u cases=%" PRIu64 " accept=%" PRIu64 " refuse=%" PRIu64 " findings=%u elapsed=%.2fs rate=%.1f/s\n",
                   cfg->seed, cfg->unit_count, done, acc, ref, total_findings, elapsed, rate);
            rc = total_findings == 0u && done > 0u ? 0 : 1;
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
    unsigned long long seed_val = 0u;
    unsigned long long idx_val = 0u;
    if (sscanf(spec, "%llu:%llu", &seed_val, &idx_val) != 2)
    {
        fprintf(stderr, "wf_tokfuzz: replay expects SEED:INDEX, got '%s'\n", spec);
    }
    else
    {
        cfg->seed = (uint64_t)seed_val;
        if (tf_load_inputs(cfg) && tf_prepare_dirs(cfg))
        {
            TfPlan plan;
            tf_plan_case(cfg, (uint64_t)idx_val, &plan);
            const TfUnit* const u = &cfg->units[plan.unit_idx];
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
                    const TfSaid opt = tf_ask_driver(cfg->opt_bin, cfg->opt_words, true, u, src, opt_obj, opt_log, cfg->timeout_sec);
                    const TfDiffKind diff = tf_compare_said(&cc, &opt);
                    TfFinding f = { .case_index = (uint64_t)idx_val, .unit_idx = plan.unit_idx, .kind = diff, .cc = cc, .opt = opt };
                    snprintf(f.desc, sizeof(f.desc), "%s", plan.desc);
                    f.saved_path[0] = '\0';
                    tf_print_finding(cfg, &f);
                    rc = diff == TF_DIFF_NONE ? 0 : 1;
                }
                free(mutant);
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
// 7. Faulty driver wrapper and self-test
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
    char err_path[PATH_MAX];
    snprintf(err_path, sizeof(err_path), "/tmp/wf_tokfuzz_fault_%d.err", (int)getpid());
    int rc = tf_exec(driver_argv, err_path, BUSTER_TF_DEFAULT_TIMEOUT);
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
        if (out_obj != NULL)
        {
            (void)tf_write_file(out_obj, "FAKEOBJ", 7u);
        }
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
    return rc;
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
        char log[PATH_MAX];
        snprintf(sample, sizeof(sample), "%s/sample.c", dir);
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

        // 1. Clean control: real buster-cc vs buster-opt -O2 on 40 cases must be clean.
        if (ok)
        {
            char* av[] = { (char*)cfg->self, "run", "--cc", (char*)cfg->cc_bin[0], "--opt", (char*)cfg->opt_bin[0], "--seed", "7", "--cases", "40", "--jobs", "2", sample, NULL };
            ok = tf_self_expect("clean control", av, 0, "findings=0", log, NULL, 0u);
        }

        // 2. Planted fault: opt swallows refusals -> must detect split and be repeatable across jobs=1 vs jobs=2.
        char out1[8192] = { 0 };
        char out2[8192] = { 0 };
        if (ok)
        {
            char* av1[] = { (char*)cfg->self, "run", "--cc", (char*)cfg->cc_bin[0], "--opt-fault", "swallow", "--opt", (char*)cfg->opt_bin[0], "--seed", "7", "--cases", "30", "--jobs", "1", "--max-findings", "3", sample, NULL };
            char* av2[] = { (char*)cfg->self, "run", "--cc", (char*)cfg->cc_bin[0], "--opt-fault", "swallow", "--opt", (char*)cfg->opt_bin[0], "--seed", "7", "--cases", "30", "--jobs", "2", "--max-findings", "3", sample, NULL };
            ok = tf_self_expect("planted swallow (jobs=1)", av1, 1, "DIFF [split]", log, out1, sizeof(out1)) &&
                 tf_self_expect("planted swallow (jobs=2)", av2, 1, "DIFF [split]", log, out2, sizeof(out2));
            if (ok)
            {
                const char* const p1 = strstr(out1, "DIFF [split] seed=");
                const char* const p2 = strstr(out2, "DIFF [split] seed=");
                char spec1[64] = { 0 };
                char spec2[64] = { 0 };
                if (p1 == NULL || p2 == NULL || sscanf(p1, "DIFF [split] seed=%63s", spec1) != 1 || sscanf(p2, "DIFF [split] seed=%63s", spec2) != 1 || strcmp(spec1, spec2) != 0)
                {
                    fprintf(stderr, "wf_tokfuzz self-test FAIL (repeatability): jobs=1 got '%s', jobs=2 got '%s'\n", spec1, spec2);
                    ok = false;
                }
                else
                {
                    // 3. Replay the exact reported SEED:INDEX and verify it reproduces the same split.
                    char* av_rep[] = { (char*)cfg->self, "replay", spec1, "--cc", (char*)cfg->cc_bin[0], "--opt-fault", "swallow", "--opt", (char*)cfg->opt_bin[0], sample, NULL };
                    ok = tf_self_expect("replay planted split", av_rep, 1, "DIFF [split]", log, NULL, 0u);
                }
            }
        }

        // 4. Planted fault: opt prints a different error message -> must detect message-diff.
        if (ok)
        {
            char* av[] = { (char*)cfg->self, "run", "--cc", (char*)cfg->cc_bin[0], "--opt-fault", "message", "--opt", (char*)cfg->opt_bin[0], "--seed", "7", "--cases", "30", "--jobs", "2", "--max-findings", "1", sample, NULL };
            ok = tf_self_expect("planted message-diff", av, 1, "DIFF [message-diff]", log, NULL, 0u);
        }

        // 5. Planted fault: opt crashes -> must detect crash.
        if (ok)
        {
            char* av[] = { (char*)cfg->self, "run", "--cc", (char*)cfg->cc_bin[0], "--opt-fault", "crash", "--opt", (char*)cfg->opt_bin[0], "--seed", "7", "--cases", "30", "--jobs", "2", "--max-findings", "1", sample, NULL };
            ok = tf_self_expect("planted crash", av, 1, "DIFF [crash]", log, NULL, 0u);
        }

        // 6. --seconds mode runs and finishes cleanly.
        if (ok)
        {
            char* av[] = { (char*)cfg->self, "run", "--cc", (char*)cfg->cc_bin[0], "--opt", (char*)cfg->opt_bin[0], "--seed", "11", "--seconds", "0.3", "--jobs", "2", sample, NULL };
            ok = tf_self_expect("--seconds mode", av, 0, "findings=0", log, NULL, 0u);
        }

        // 7. Directive preservation: verify no token in sample_src starts inside '#define' or '#if'.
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

        tf_remove_flat_dir(dir);
    }
    if (ok)
    {
        printf("wf_tokfuzz self-test: PASS (clean control, planted split/message-diff/crash, seed repeatability, replay, --seconds, directive skip)\n");
    }
    return ok ? 0 : 1;
}

// ---------------------------------------------------------------------------
// 8. Main and CLI parsing
// ---------------------------------------------------------------------------

static void tf_usage(void)
{
    fprintf(stderr,
            "usage: wf_tokfuzz [run] [options] [FILE.c...]\n"
            "       wf_tokfuzz replay SEED:INDEX [options] [FILE.c...]\n"
            "       wf_tokfuzz self-test [--cc BIN] [--opt BIN]\n"
            "options: --cc BIN --opt BIN --seed N --seconds N --cases N --jobs N\n"
            "         --list FILE --flag ARG --max-bytes N --max-findings N\n"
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
            }
            else if (strcmp(a, "--opt") == 0 && argi < argc)
            {
                opt_path = argv[argi++];
            }
            else if (strcmp(a, "--opt-fault") == 0 && argi < argc)
            {
                opt_fault = argv[argi++];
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
            }
            else if (strcmp(a, "--jobs") == 0 && argi < argc)
            {
                cfg.jobs = (uint32_t)strtoul(argv[argi++], NULL, 10);
            }
            else if (strcmp(a, "--list") == 0 && argi < argc)
            {
                cfg.list_path = argv[argi++];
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
        if (parse_ok)
        {
            if (!cfg.has_cases && !cfg.has_seconds)
            {
                cfg.has_seconds = true;
            }
            cfg.pos_files = pos;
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
            if (strcmp(cmd, "self-test") == 0)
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
        }
        else
        {
            tf_usage();
        }
        free(pos);
    }
    return rc;
}
