// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2027 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Hosted search coordinator, comparative freeze harness, deduplicating reporter and cohort evaluator (#5715, G1/G2).
//
//   search host
//   search version-hash [--version v0|v1] [--version-root DIR] [--known FILE] [--modes FILE]
//   search tool-record [--version v0|v1] [--version-root DIR] [--known FILE] [--search BIN]
//                 [--wf-gen BIN] [--wf-calls BIN] [--wf-tokfuzz BIN] [--wf-opt-diff BIN] [--out FILE]
//   search plan   [--version v0|v1] [--repo OWNER/REPO] [--branch NAME] [--revision SHA] [--run-id N]
//                 [--attempt N] [--guaranteed N] [--spare N] [--budget S] [--seed N] [--modes FILE]
//                 [--known FILE] [--version-root DIR] [--queue-count N] [--api-base URL]
//                 [--out-matrix FILE] [--out-tsv FILE] [--github-output FILE]
//   search run    --seed N --out-dir DIR [--version v0|v1] [--slot N] [--attempt N] [--budget S]
//                 [--modes FILE] [--known FILE] [--version-root DIR] [--tools-record FILE]
//                 [--tools-hash HEX] [--host auto|v3|vector] [--revision SHA] [--version-hash HEX]
//                 [--modes-hash HEX] [--corpus DIR] [--wf-gen BIN] [--wf-calls BIN] [--wf-tokfuzz BIN]
//                 [--tokfuzz-list FILE] [--wf-opt-diff BIN] [--wf-fuzz BIN] [--clang BIN] [--gcc BIN]
//                 [--csmith BIN] [--csmith-include DIR] [--tools LIST] [--profiles LIST] [--jobs N]
//                 [--batch-cases N] [--max-batches N] [--strict-tools] [--strict-scoring]
//   search report --out-dir DIR (--in-dir DIR)... [--in-root DIR] [--plan FILE] [--repo OWNER/REPO]
//                 [--revision SHA] [--known FILE] [--api-base URL] [--issues-file FILE] [--max-issues N]
//                 [--dry-run] [--label NAME]
//   search cohort --defects FILE [--out FILE]
//   search compare-plan --cohort-id ID [--revision SHA] [--snapshot-index N] [--run-id N] [--attempt N]
//                 [--jobs-per-snapshot N] [--job-budget S] [--cpus N] [--old-version v0|v1]
//                 [--new-version v0|v1] [--old-version-root DIR] [--new-version-root DIR]
//                 [--old-known FILE] [--new-known FILE] [--old-tools-record FILE] [--new-tools-record FILE]
//                 [--modes FILE] [--seed N] [--out-tsv FILE] [--out-matrix FILE]
//   search compare-run --cohort-id ID --snapshot-id ID --out-dir DIR --old-seed N --new-seed N
//                 --budget S --order old-first|new-first [--job N] [--old-tools-record FILE]
//                 [--new-tools-record FILE] [--old-search BIN] [--new-search BIN] [--allow-smoke] [run options...]
//   search compare-aggregate --plan FILE --snapshot-id ID --timestamp-utc N (--in-root DIR | --in-dir DIR...)
//                 [--out-row FILE] [--out-summary FILE] [--allow-smoke]
//   search compare-checkpoint --manifest FILE --snapshots FILE --defects FILE [--out-tsv FILE] [--out-md FILE]
//   search compare --manifest FILE --snapshots FILE --defects FILE [--final-after-extension]
//                 [--out-tsv FILE] [--out-md FILE]
//   search --self-test
//
// Every driver invocation reads its exact argv from src/samples/compiler/search/modes.tsv (one tab per word), so
// joining drivers under #7187 updates only that table without changing the frozen search version_hash. Known failures
// match by tool, kind, cause glob and normalized diagnostic message glob from src/samples/compiler/search/known.tsv —
// never by case number — and each observation row in a case is classified independently so a known refusal or fallback
// never hides a wrong result.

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
#include <sys/resource.h>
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
#define BUSTER_SEARCH_MAX_IN_DIRS 128
#define BUSTER_SEARCH_MAX_JOBS 16
#define BUSTER_SEARCH_MAX_PAGES 200
#define BUSTER_SEARCH_BUCKET_WITNESSES 16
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

static size_t search_utf8_valid_len(const unsigned char* p)
{
    size_t n = 0;
    const unsigned char c0 = p[0];
    if (c0 < 0x80)
    {
        n = 1;
    }
    else if (c0 >= 0xC2 && c0 <= 0xDF && (p[1] & 0xC0) == 0x80)
    {
        n = 2;
    }
    else if (c0 >= 0xE0 && c0 <= 0xEF && (p[1] & 0xC0) == 0x80 && (p[2] & 0xC0) == 0x80)
    {
        const bool overlong = c0 == 0xE0 && p[1] < 0xA0;
        const bool surrogate = c0 == 0xED && p[1] >= 0xA0;
        n = (!overlong && !surrogate) ? 3 : 0;
    }
    else if (c0 >= 0xF0 && c0 <= 0xF4 && (p[1] & 0xC0) == 0x80 && (p[2] & 0xC0) == 0x80 && (p[3] & 0xC0) == 0x80)
    {
        const bool overlong = c0 == 0xF0 && p[1] < 0x90;
        const bool too_high = c0 == 0xF4 && p[1] >= 0x90;
        n = (!overlong && !too_high) ? 4 : 0;
    }
    return n;
}

static void search_buf_append_json(SearchBuf* b, const char* text)
{
    search_buf_putc(b, '"');
    const unsigned char* p = (const unsigned char*)(text != NULL ? text : "");
    while (*p != '\0')
    {
        const unsigned char c = *p;
        if (c == '"' || c == '\\')
        {
            search_buf_putc(b, '\\');
            search_buf_putc(b, (char)c);
            p += 1;
        }
        else if (c == '\b')
        {
            search_buf_puts(b, "\\b");
            p += 1;
        }
        else if (c == '\f')
        {
            search_buf_puts(b, "\\f");
            p += 1;
        }
        else if (c == '\n')
        {
            search_buf_puts(b, "\\n");
            p += 1;
        }
        else if (c == '\r')
        {
            search_buf_puts(b, "\\r");
            p += 1;
        }
        else if (c == '\t')
        {
            search_buf_puts(b, "\\t");
            p += 1;
        }
        else if (c < 0x20)
        {
            char esc[8];
            snprintf(esc, sizeof(esc), "\\u%04x", (unsigned)c);
            search_buf_puts(b, esc);
            p += 1;
        }
        else if (c < 0x80)
        {
            search_buf_putc(b, (char)c);
            p += 1;
        }
        else
        {
            const size_t ulen = search_utf8_valid_len(p);
            if (ulen > 0)
            {
                search_buf_append(b, (const char*)p, ulen);
                p += ulen;
            }
            else
            {
                char esc[8];
                snprintf(esc, sizeof(esc), "\\u%04x", (unsigned)c);
                search_buf_puts(b, esc);
                p += 1;
            }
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

static double search_children_cpu_sec(void)
{
    struct rusage ru;
    double seconds = 0.0;
    if (getrusage(RUSAGE_CHILDREN, &ru) == 0)
    {
        seconds = (double)ru.ru_utime.tv_sec + (double)ru.ru_utime.tv_usec * 1e-6 +
                  (double)ru.ru_stime.tv_sec + (double)ru.ru_stime.tv_usec * 1e-6;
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

typedef enum SearchVersion
{
    SEARCH_VERSION_V0 = 0,
    SEARCH_VERSION_V1 = 1,
} SearchVersion;

static bool search_parse_version(const char* text, SearchVersion* out)
{
    bool ok = false;
    if (text != NULL && strcmp(text, "v0") == 0)
    {
        *out = SEARCH_VERSION_V0;
        ok = true;
    }
    else if (text != NULL && strcmp(text, "v1") == 0)
    {
        *out = SEARCH_VERSION_V1;
        ok = true;
    }
    return ok;
}

static const char* search_version_name(SearchVersion v)
{
    return v == SEARCH_VERSION_V1 ? "v1" : "v0";
}

// Frozen search version hash (PROTOCOL.md A5 & #7187 contract): hashes the version's policy tag,
// known.tsv, and the frozen search/generator sources, deliberately excluding modes.tsv so renaming
// or joining drivers under #7187 never changes version_hash.
static bool search_version_hash_for(SearchVersion version, const char* version_root, const char* known_path, char hex[65])
{
    static const char tag_v0[] =
        "buster-search-version-0\n"
        "budget-split=90/10\n"
        "seed-rule=24bit-nonzero\n"
        "tools=gen,calls,tokfuzz,csmith,fuzz\n"
        "bucket-witnesses=16\n";
    static const char tag_v1[] =
        "buster-search-version-1\n"
        "budget-split=90/10\n"
        "seed-rule=24bit-nonzero\n"
        "tools=gen,calls,tokfuzz,csmith,fuzz\n"
        "gen-modes=init,expr,wide,abi-v1,scope-v1,pp-v1,batch-v1,num-v1,limit-v1\n"
        "calls-modes=random,abi-v1,scope-v1,pp-v1,batch-v1,num-v1,limit-v1\n"
        "limit-reloc=plain\n"
        "g2-cycle-offset=seed+pass\n"
        "bucket-witnesses=16\n";
    static const char* const sources[] = {
        "src/buster/tools/ci/search.c",
        "src/tests/compiler/search.h",
        "src/tests/compiler/gen_model.h",
        "src/tests/compiler/gen.c",
        "src/tests/compiler/calls.c",
        "src/tests/compiler/tokfuzz.c",
        "src/tests/compiler/opt/diff.c",
        "src/tests/compiler/fuzz.c",
    };
    const char* const tag = version == SEARCH_VERSION_V1 ? tag_v1 : tag_v0;
    const size_t tag_len = version == SEARCH_VERSION_V1 ? sizeof(tag_v1) - 1 : sizeof(tag_v0) - 1;
    const char* const root = version_root != NULL && version_root[0] != '\0' ? version_root : ".";
    PerfSha256 h = perf_sha256_start();
    bool ok = perf_sha256_add(&h, (PerfBytes){
                                      .data = (const unsigned char*)tag,
                                      .size = tag_len,
                                  });
    ok = ok && search_sha256_file_into(&h, known_path);
    for (uint32_t i = 0; ok && i < sizeof(sources) / sizeof(sources[0]); i += 1)
    {
        char fpath[PATH_MAX];
        const int n = snprintf(fpath, sizeof(fpath), "%s/%s", root, sources[i]);
        ok = n > 0 && (size_t)n < sizeof(fpath);
        if (ok)
        {
            const unsigned char sep = '\0';
            ok = perf_sha256_add(&h, (PerfBytes){
                                         .data = (const unsigned char*)sources[i],
                                         .size = strlen(sources[i]),
                                     }) &&
                 perf_sha256_add(&h, (PerfBytes){
                                         .data = &sep,
                                         .size = 1,
                                     }) &&
                 search_sha256_file_into(&h, fpath);
        }
    }
    if (ok)
    {
        perf_sha256_finish(&h, hex);
    }
    return ok;
}

// Separate hash of the snapshot's per-mode command mapping (modes.tsv).
static bool search_modes_hash(const char* modes_path, char hex[65])
{
    static const char tag[] = "buster-search-modes-0\n";
    PerfSha256 h = perf_sha256_start();
    bool ok = perf_sha256_add(&h, (PerfBytes){
                                      .data = (const unsigned char*)tag,
                                      .size = sizeof(tag) - 1,
                                  });
    ok = ok && search_sha256_file_into(&h, modes_path);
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

static bool search_is_hex(char c)
{
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

static bool search_is_sha256_hex(const char* text)
{
    bool ok = text != NULL && strlen(text) == 64;
    for (size_t i = 0; ok && i < 64; i += 1)
    {
        ok = search_is_hex(text[i]);
    }
    return ok;
}

static bool search_is_simple_token(const char* text)
{
    bool ok = text != NULL && text[0] != '\0';
    for (const char* p = text; ok && *p != '\0'; p += 1)
    {
        const unsigned char c = (unsigned char)*p;
        ok = c > 0x20 && c < 0x7F && c != '\t' && c != '\n' && c != '\r';
    }
    return ok;
}

static bool search_resolve_exec_path(const char* bin, char out[PATH_MAX])
{
    bool ok = false;
    if (out != NULL)
    {
        out[0] = '\0';
    }
    if (bin != NULL && bin[0] != '\0' && out != NULL)
    {
        struct stat st;
        if (strchr(bin, '/') != NULL)
        {
            if (stat(bin, &st) == 0 && S_ISREG(st.st_mode) && access(bin, X_OK) == 0)
            {
                const int n = snprintf(out, PATH_MAX, "%s", bin);
                ok = n > 0 && (size_t)n < PATH_MAX;
            }
        }
        else
        {
            const char* const path_env = getenv("PATH");
            if (path_env != NULL)
            {
                const char* p = path_env;
                while (!ok && *p != '\0')
                {
                    const char* const colon = strchr(p, ':');
                    const size_t dlen = colon != NULL ? (size_t)(colon - p) : strlen(p);
                    char cand[PATH_MAX];
                    const int n = dlen == 0
                                      ? snprintf(cand, sizeof(cand), "./%s", bin)
                                      : snprintf(cand, sizeof(cand), "%.*s/%s", (int)dlen, p, bin);
                    if (n > 0 && (size_t)n < sizeof(cand) &&
                        stat(cand, &st) == 0 && S_ISREG(st.st_mode) && access(cand, X_OK) == 0)
                    {
                        snprintf(out, PATH_MAX, "%s", cand);
                        ok = true;
                    }
                    p = colon != NULL ? colon + 1 : p + dlen;
                }
            }
        }
    }
    return ok;
}

static bool search_self_exe_path(const char* argv0, char out[PATH_MAX])
{
    bool ok = false;
    if (out != NULL)
    {
        out[0] = '\0';
        const ssize_t n = readlink("/proc/self/exe", out, PATH_MAX - 1);
        struct stat st;
        if (n > 0 && (size_t)n < PATH_MAX)
        {
            out[n] = '\0';
            ok = stat(out, &st) == 0 && S_ISREG(st.st_mode) && access(out, X_OK) == 0;
        }
        if (!ok && argv0 != NULL)
        {
            ok = search_resolve_exec_path(argv0, out);
        }
    }
    return ok;
}

static bool search_sha256_file_hex(const char* path, char hex[65])
{
    struct stat st;
    PerfSha256 h = perf_sha256_start();
    const bool ok = path != NULL && stat(path, &st) == 0 && S_ISREG(st.st_mode) &&
                    search_sha256_file_into(&h, path);
    if (ok)
    {
        perf_sha256_finish(&h, hex);
    }
    return ok;
}

typedef struct SearchToolRecord SearchToolRecord;
struct SearchToolRecord
{
    SearchVersion version;
    char version_hash[65];
    char known_sha256[65];
    char search_sha256[65];
    char wf_gen_sha256[65];
    char wf_calls_sha256[65];
    char wf_tokfuzz_sha256[65];
    char wf_opt_diff_sha256[65];
    char tools_hash[65];
};

static bool search_compute_tools_hash(const SearchToolRecord* r, char hex[65])
{
    char buf[1024];
    const int n = snprintf(buf, sizeof(buf),
                           "buster-search-tools-record-0\n"
                           "version\t%s\n"
                           "version_hash\t%s\n"
                           "known_sha256\t%s\n"
                           "search_sha256\t%s\n"
                           "wf_gen_sha256\t%s\n"
                           "wf_calls_sha256\t%s\n"
                           "wf_tokfuzz_sha256\t%s\n"
                           "wf_opt_diff_sha256\t%s\n",
                           search_version_name(r->version), r->version_hash, r->known_sha256,
                           r->search_sha256, r->wf_gen_sha256, r->wf_calls_sha256,
                           r->wf_tokfuzz_sha256, r->wf_opt_diff_sha256);
    return n > 0 && (size_t)n < sizeof(buf) && search_sha256_bytes(buf, (size_t)n, hex);
}

static bool search_load_tool_record(const char* path, SearchToolRecord* r)
{
    memset(r, 0, sizeof(*r));
    char* const text = search_read_file(path, NULL);
    bool ok = text != NULL;
    uint32_t seen = 0;
    char* p = text;
    while (ok && p != NULL && *p != '\0')
    {
        char* const nl = strchr(p, '\n');
        if (nl != NULL)
        {
            *nl = '\0';
        }
        ok = strchr(p, '\r') == NULL;
        if (ok && p[0] != '#' && p[0] != '\0')
        {
            char* const tab = strchr(p, '\t');
            ok = tab != NULL && strchr(tab + 1, '\t') == NULL;
            if (ok)
            {
                *tab = '\0';
                const char* const val = tab + 1;
                uint32_t bit = 32;
                if (strcmp(p, "version") == 0)
                {
                    bit = 0;
                    ok = search_parse_version(val, &r->version);
                }
                else if (strcmp(p, "version_hash") == 0)
                {
                    bit = 1;
                    ok = search_is_sha256_hex(val);
                    snprintf(r->version_hash, sizeof(r->version_hash), "%s", val);
                }
                else if (strcmp(p, "known_sha256") == 0)
                {
                    bit = 2;
                    ok = search_is_sha256_hex(val);
                    snprintf(r->known_sha256, sizeof(r->known_sha256), "%s", val);
                }
                else if (strcmp(p, "search_sha256") == 0)
                {
                    bit = 3;
                    ok = search_is_sha256_hex(val);
                    snprintf(r->search_sha256, sizeof(r->search_sha256), "%s", val);
                }
                else if (strcmp(p, "wf_gen_sha256") == 0)
                {
                    bit = 4;
                    ok = search_is_sha256_hex(val);
                    snprintf(r->wf_gen_sha256, sizeof(r->wf_gen_sha256), "%s", val);
                }
                else if (strcmp(p, "wf_calls_sha256") == 0)
                {
                    bit = 5;
                    ok = search_is_sha256_hex(val);
                    snprintf(r->wf_calls_sha256, sizeof(r->wf_calls_sha256), "%s", val);
                }
                else if (strcmp(p, "wf_tokfuzz_sha256") == 0)
                {
                    bit = 6;
                    ok = search_is_sha256_hex(val);
                    snprintf(r->wf_tokfuzz_sha256, sizeof(r->wf_tokfuzz_sha256), "%s", val);
                }
                else if (strcmp(p, "wf_opt_diff_sha256") == 0)
                {
                    bit = 7;
                    ok = search_is_sha256_hex(val);
                    snprintf(r->wf_opt_diff_sha256, sizeof(r->wf_opt_diff_sha256), "%s", val);
                }
                else if (strcmp(p, "tools_hash") == 0)
                {
                    bit = 8;
                    ok = search_is_sha256_hex(val);
                    snprintf(r->tools_hash, sizeof(r->tools_hash), "%s", val);
                }
                else
                {
                    ok = false;
                }
                if (ok)
                {
                    ok = bit < 9 && (seen & ((uint32_t)1 << bit)) == 0;
                    seen |= (uint32_t)1 << bit;
                }
            }
        }
        if (nl == NULL)
        {
            break;
        }
        p = nl + 1;
    }
    char computed[65] = { 0 };
    ok = ok && seen == (((uint32_t)1 << 9) - 1) &&
         search_compute_tools_hash(r, computed) &&
         strcmp(computed, r->tools_hash) == 0;
    free(text);
    return ok;
}

static bool search_verify_one_tool(const char* label, const char* bin, const char* expected_sha, char resolved[PATH_MAX])
{
    char actual[65] = { 0 };
    bool ok = search_resolve_exec_path(bin, resolved) && search_sha256_file_hex(resolved, actual);
    if (!ok)
    {
        fprintf(stderr, "search: frozen tool %s unavailable (%s)\n", label, bin != NULL ? bin : "(null)");
    }
    else if (strcmp(actual, expected_sha) != 0)
    {
        fprintf(stderr, "search: frozen tool %s SHA-256 mismatch for %s (expected %s, got %s)\n",
                label, resolved, expected_sha, actual);
        ok = false;
    }
    return ok;
}

static bool search_verify_tools_against_record(
    const SearchToolRecord* r,
    const char* known_path,
    const char* search_bin,
    const char* wf_gen,
    const char* wf_calls,
    const char* wf_tokfuzz,
    const char* wf_opt_diff,
    char res_search[PATH_MAX],
    char res_gen[PATH_MAX],
    char res_calls[PATH_MAX],
    char res_tokfuzz[PATH_MAX],
    char res_opt_diff[PATH_MAX])
{
    char known_sha[65] = { 0 };
    bool ok = search_sha256_file_hex(known_path, known_sha);
    if (!ok)
    {
        fprintf(stderr, "search: frozen known.tsv unavailable (%s)\n", known_path != NULL ? known_path : "(null)");
    }
    else if (strcmp(known_sha, r->known_sha256) != 0)
    {
        fprintf(stderr, "search: frozen known.tsv SHA-256 mismatch (expected %s, got %s)\n", r->known_sha256, known_sha);
        ok = false;
    }
    ok = ok &&
         search_verify_one_tool("search", search_bin, r->search_sha256, res_search) &&
         search_verify_one_tool("wf_gen", wf_gen, r->wf_gen_sha256, res_gen) &&
         search_verify_one_tool("wf_calls", wf_calls, r->wf_calls_sha256, res_calls) &&
         search_verify_one_tool("wf_tokfuzz", wf_tokfuzz, r->wf_tokfuzz_sha256, res_tokfuzz) &&
         search_verify_one_tool("wf_opt_diff", wf_opt_diff, r->wf_opt_diff_sha256, res_opt_diff);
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
        (void)setpgid(pid, pid);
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
                    (void)kill(pid, SIGTERM);
                    struct timespec grace = {
                        .tv_sec = 0,
                        .tv_nsec = 200000000,
                    };
                    (void)nanosleep(&grace, NULL);
                    (void)kill(-pid, SIGKILL);
                    (void)kill(pid, SIGKILL);
                }
                else
                {
                    if (killed)
                    {
                        (void)kill(-pid, SIGKILL);
                        (void)kill(pid, SIGKILL);
                    }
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
           strcmp(kind, "timeout") == 0 ||
           strcmp(kind, "bad-outcome") == 0;
}

static bool search_tool_is_valid(const char* tool)
{
    return strcmp(tool, "*") == 0 ||
           strcmp(tool, "wf_gen") == 0 ||
           strcmp(tool, "wf_calls") == 0 ||
           strcmp(tool, "wf_tokfuzz") == 0 ||
           strcmp(tool, "wf_opt_diff") == 0 ||
           strcmp(tool, "wf_fuzz") == 0;
}

static bool search_kind_is_valid(const char* kind)
{
    return search_kind_is_defect(kind) ||
           strcmp(kind, "split") == 0 ||
           strcmp(kind, "refused") == 0 ||
           strcmp(kind, "fallback") == 0 ||
           strcmp(kind, "message-diff") == 0 ||
           strcmp(kind, "reference") == 0 ||
           strcmp(kind, "invalid") == 0 ||
           strcmp(kind, "disagree") == 0;
}

static bool search_glob_has_literal(const char* pat)
{
    uint32_t lit = 0;
    for (const char* p = pat != NULL ? pat : ""; *p != '\0'; p += 1)
    {
        if (*p != '*' && *p != '?')
        {
            lit += 1;
        }
    }
    return lit >= 3;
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
//   - TOOL and KIND must belong to the known vocabularies; no wildcard KIND ("*").
//   - Defect kinds (wrong, crash, malformed, beside, model, timeout, bad-outcome) and reportable
//     wf_tokfuzz splits may ONLY be suppressed by known_defect with a real #NNNN issue ref and a
//     diagnostic glob containing at least 3 literal characters.
//   - known_defect always requires a real #NNNN issue ref and a specific diagnostic pattern.
//   - known_gap / known_fallback may ONLY match refused, fallback or message-diff.
//   - oracle_split may ONLY match disagree or wf_calls split; reference_crash ONLY reference or invalid.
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
            ok = ok && search_tool_is_valid(cols[0]) && search_kind_is_valid(cols[1]) && search_parse_disp(cols[4], &disp);
            ok = ok &&
                 strlen(cols[0]) < sizeof(known->rules[0].tool) &&
                 strlen(cols[1]) < sizeof(known->rules[0].kind) &&
                 strlen(cols[2]) < sizeof(known->rules[0].cause_glob) &&
                 strlen(cols[3]) < sizeof(known->rules[0].msg_glob) &&
                 strlen(cols[5]) < sizeof(known->rules[0].ref) &&
                 strlen(cols[6]) < sizeof(known->rules[0].note);
            if (ok)
            {
                const bool defect_kind = search_kind_is_defect(cols[1]);
                const bool tokfuzz_split = strcmp(cols[1], "split") == 0 && (strcmp(cols[0], "wf_tokfuzz") == 0 || strcmp(cols[0], "*") == 0);
                if (defect_kind || tokfuzz_split)
                {
                    ok = disp == SEARCH_DISP_KNOWN_DEFECT && search_is_issue_ref(cols[5]) && search_glob_has_literal(cols[3]);
                }
                else if (disp == SEARCH_DISP_KNOWN_DEFECT)
                {
                    ok = search_is_issue_ref(cols[5]) && search_glob_has_literal(cols[3]);
                }
                else if (disp == SEARCH_DISP_KNOWN_GAP || disp == SEARCH_DISP_KNOWN_FALLBACK)
                {
                    ok = strcmp(cols[1], "refused") == 0 || strcmp(cols[1], "fallback") == 0 || strcmp(cols[1], "message-diff") == 0;
                }
                else if (disp == SEARCH_DISP_ORACLE_SPLIT)
                {
                    ok = strcmp(cols[1], "disagree") == 0 || (strcmp(cols[0], "wf_calls") == 0 && strcmp(cols[1], "split") == 0);
                }
                else if (disp == SEARCH_DISP_REFERENCE_CRASH)
                {
                    ok = strcmp(cols[1], "reference") == 0 || strcmp(cols[1], "invalid") == 0;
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

// Normalizes volatile case-specific details (temp file paths, line/column numbers, hex literals/addresses,
// generated function/struct slot numbers, byte dumps and argument positions) while preserving the structural
// error or mismatch description so repeated hits across cases, seeds and runs normalize cleanly.
static void search_normalize_message(const char* raw, char* out, size_t cap)
{
    SearchBuf b = { 0 };
    const char* p = raw != NULL ? raw : "";
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')
    {
        p += 1;
    }
    // Strip leading "/tmp/.../file.c:12:3: error: " compiler path prefix, never across " | " segments.
    const char* const err_tok = strstr(p, ": error: ");
    const char* const bar = strstr(p, " | ");
    const char* const first_colon = strchr(p, ':');
    if (err_tok != NULL && (bar == NULL || err_tok < bar) && (p[0] == '/' || (first_colon != NULL && first_colon < err_tok)))
    {
        p = err_tok + 9;
    }
    const char* const ubsan_pos = strstr(p, "runtime error: ");
    const char* const opt_ver_pos = strstr(p, "--opt-verify:");
    const bool norm_vals = ubsan_pos != NULL || opt_ver_pos != NULL;
    const char* const norm_vals_after = ubsan_pos != NULL ? ubsan_pos + 15 : opt_ver_pos;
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
        else if (strncmp(p, "--cases ", 8) == 0 && p[8] >= '0' && p[8] <= '9')
        {
            search_buf_puts(&b, "--cases <RANGE>");
            p += 8;
            while ((*p >= '0' && *p <= '9') || *p == '.')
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
        else if (p[0] == '/' && (strncmp(p, "/tmp/", 5) == 0 || strncmp(p, "/dev/shm/", 9) == 0 || strncmp(p, "/home/", 6) == 0 || strncmp(p, "/runner/", 8) == 0))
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
        else if (norm_vals && p >= norm_vals_after &&
                 ((p[0] >= '0' && p[0] <= '9') || (p[0] == '-' && p[1] >= '0' && p[1] <= '9')) &&
                 (b.len == 0 || !isalnum((unsigned char)b.data[b.len - 1])))
        {
            search_buf_puts(&b, "<N>");
            if (*p == '-')
            {
                p += 1;
            }
            while (*p >= '0' && *p <= '9')
            {
                p += 1;
            }
        }
        else if (norm_vals && p >= norm_vals_after &&
                 (p[0] == 'v' || p[0] == 'b' || p[0] == '%') && p[1] >= '0' && p[1] <= '9' &&
                 (b.len == 0 || !isalnum((unsigned char)b.data[b.len - 1])))
        {
            search_buf_putc(&b, p[0]);
            search_buf_puts(&b, "<N>");
            p += 1;
            while (*p >= '0' && *p <= '9')
            {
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

static bool search_is_generic_mismatch(const char* tool, const char* kind, const char* norm_msg)
{
    const bool tool_ok = strcmp(tool, "wf_gen") == 0 || strcmp(tool, "wf_calls") == 0;
    const bool kind_ok = strcmp(kind, "wrong") == 0;
    const bool msg_ok = strncmp(norm_msg, "bytes from ", 11) == 0 ||
                        strncmp(norm_msg, "the size is ", 12) == 0 ||
                        strncmp(norm_msg, "argument ", 9) == 0 ||
                        strcmp(norm_msg, "wrong") == 0;
    return tool_ok && kind_ok && msg_ok;
}

static bool search_is_c_keyword(const char* tok, size_t len)
{
    static const char* const kws[] = {
        "auto", "break", "case", "char", "const", "continue", "default", "do", "double", "else",
        "enum", "extern", "float", "for", "goto", "if", "inline", "int", "long", "register",
        "restrict", "return", "short", "signed", "sizeof", "static", "struct", "switch", "typedef",
        "union", "unsigned", "void", "volatile", "while", "_Alignas", "_Alignof", "_Atomic", "_Bool",
        "_Complex", "_Generic", "_Imaginary", "_Noreturn", "_Static_assert", "_Thread_local",
        "__attribute__", "__extension__", "__int128", "_Float16", "_Float128",
    };
    bool found = false;
    for (uint32_t i = 0; i < (uint32_t)(sizeof(kws) / sizeof(kws[0])) && !found; i += 1)
    {
        found = strlen(kws[i]) == len && memcmp(kws[i], tok, len) == 0;
    }
    return found;
}

// Computes a canonical structural SHA-256 signature of a C reproducer by preserving C keywords,
// type keywords, operators, punctuation, and numeric literal type/conversion classes (plain/unsigned/long
// integers vs float/double/long-double constants vs char/string literals) while normalizing user
// identifiers and literal values. Distinct shrunk bugs (e.g. '+' vs '*', or '{1}' vs '{2.9}' in init-O0)
// produce distinct signatures while repeats across seeds, variable names, and same-type values collapse.
static void search_program_struct_sig(const char* program, char sig[65])
{
    SearchBuf b = { 0 };
    const char* p = program != NULL ? program : "";
    while (*p != '\0')
    {
        if (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')
        {
            p += 1;
        }
        else if (p[0] == '/' && p[1] == '/')
        {
            p += 2;
            while (*p != '\0' && *p != '\n')
            {
                p += 1;
            }
        }
        else if (p[0] == '/' && p[1] == '*')
        {
            p += 2;
            while (*p != '\0' && !(p[0] == '*' && p[1] == '/'))
            {
                p += 1;
            }
            p += (p[0] == '*' && p[1] == '/') ? 2 : 0;
        }
        else if (*p == '"' || *p == '\'')
        {
            const char q = *p++;
            search_buf_putc(&b, q == '"' ? 'S' : 'C');
            search_buf_putc(&b, ' ');
            while (*p != '\0' && *p != q)
            {
                if (*p == '\\' && p[1] != '\0')
                {
                    p += 2;
                }
                else
                {
                    p += 1;
                }
            }
            if (*p == q)
            {
                p += 1;
            }
        }
        else if (isalpha((unsigned char)*p) || *p == '_')
        {
            const char* const start = p;
            while (isalnum((unsigned char)*p) || *p == '_')
            {
                p += 1;
            }
            const size_t len = (size_t)(p - start);
            if (search_is_c_keyword(start, len))
            {
                search_buf_append(&b, start, len);
            }
            else
            {
                search_buf_puts(&b, "ID");
            }
            search_buf_putc(&b, ' ');
        }
        else if (isdigit((unsigned char)*p) || (p[0] == '.' && isdigit((unsigned char)p[1])))
        {
            const char* const start = p;
            while (isalnum((unsigned char)*p) || *p == '.' || *p == '_')
            {
                if ((*p == 'e' || *p == 'E' || *p == 'p' || *p == 'P') && (p[1] == '+' || p[1] == '-'))
                {
                    p += 2;
                }
                else
                {
                    p += 1;
                }
            }
            const size_t nlen = (size_t)(p - start);
            const bool is_hex = nlen >= 2 && start[0] == '0' && (start[1] == 'x' || start[1] == 'X');
            bool is_float = false;
            uint32_t u_cnt = 0;
            uint32_t l_cnt = 0;
            for (size_t k = 0; k < nlen; k += 1)
            {
                const char ch = start[k];
                if (ch == '.' || (is_hex ? (ch == 'p' || ch == 'P') : (ch == 'e' || ch == 'E')))
                {
                    is_float = true;
                }
                if (ch == 'u' || ch == 'U')
                {
                    u_cnt += 1;
                }
                if (ch == 'l' || ch == 'L')
                {
                    l_cnt += 1;
                }
            }
            if (is_float)
            {
                const char last = nlen > 0 ? start[nlen - 1] : '\0';
                if (last == 'f' || last == 'F')
                {
                    search_buf_puts(&b, "FF ");
                }
                else if (last == 'l' || last == 'L')
                {
                    search_buf_puts(&b, "FL ");
                }
                else
                {
                    search_buf_puts(&b, "FD ");
                }
            }
            else
            {
                search_buf_puts(&b, "NI");
                if (u_cnt > 0)
                {
                    search_buf_putc(&b, 'U');
                }
                if (l_cnt >= 2)
                {
                    search_buf_puts(&b, "LL");
                }
                else if (l_cnt == 1)
                {
                    search_buf_putc(&b, 'L');
                }
                search_buf_putc(&b, ' ');
            }
        }
        else
        {
            size_t olen = 1;
            if ((p[0] == '<' && p[1] == '<' && p[2] == '=') || (p[0] == '>' && p[1] == '>' && p[2] == '=') ||
                (p[0] == '.' && p[1] == '.' && p[2] == '.'))
            {
                olen = 3;
            }
            else if ((p[0] == '<' && p[1] == '<') || (p[0] == '>' && p[1] == '>') ||
                     (p[0] == '<' && p[1] == '=') || (p[0] == '>' && p[1] == '=') ||
                     (p[0] == '=' && p[1] == '=') || (p[0] == '!' && p[1] == '=') ||
                     (p[0] == '&' && p[1] == '&') || (p[0] == '|' && p[1] == '|') ||
                     (p[0] == '-' && p[1] == '>') || (p[0] == '+' && p[1] == '+') ||
                     (p[0] == '-' && p[1] == '-') ||
                     ((p[0] == '+' || p[0] == '-' || p[0] == '*' || p[0] == '/' || p[0] == '%' ||
                       p[0] == '&' || p[0] == '|' || p[0] == '^') && p[1] == '='))
            {
                olen = 2;
            }
            search_buf_append(&b, p, olen);
            search_buf_putc(&b, ' ');
            p += olen;
        }
    }
    (void)search_sha256_bytes(search_buf_str(&b), b.len, sig);
    search_buf_free(&b);
}

static void search_compute_key(const char* tool, const char* kind, const char* cause, const char* norm_msg, const char* struct_sig, char key[65])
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
    if (struct_sig != NULL && struct_sig[0] != '\0')
    {
        search_buf_putc(&b, '\t');
        search_buf_puts(&b, struct_sig);
    }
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
                else if (*p == 'b')
                {
                    search_buf_putc(out, '\b');
                    p += 1;
                }
                else if (*p == 'f')
                {
                    search_buf_putc(out, '\f');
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
                    search_buf_putc(out, (cp > 0 && cp < 128) ? (char)cp : '?');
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

static bool search_write_curl_auth(const char* path, const char* token)
{
    bool ok = false;
    const int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd >= 0)
    {
        SearchBuf cfg = { 0 };
        search_buf_puts(&cfg, "header = \"Authorization: Bearer ");
        for (const char* p = token; *p != '\0'; p += 1)
        {
            if (*p == '"' || *p == '\\')
            {
                search_buf_putc(&cfg, '\\');
            }
            if (*p != '\r' && *p != '\n')
            {
                search_buf_putc(&cfg, *p);
            }
        }
        search_buf_puts(&cfg, "\"\n");
        if (!cfg.oom)
        {
            size_t off = 0;
            ok = true;
            while (ok && off < cfg.len)
            {
                const ssize_t w = write(fd, cfg.data + off, cfg.len - off);
                if (w > 0)
                {
                    off += (size_t)w;
                }
                else if (w < 0 && errno == EINTR)
                {
                    continue;
                }
                else
                {
                    ok = false;
                }
            }
        }
        search_buf_free(&cfg);
        ok = close(fd) == 0 && ok;
    }
    return ok;
}

// Performs an HTTP GET or POST via curl without a shell. Uses a 0600 -K config file so GH_TOKEN
// never appears in /proc/<pid>/cmdline, retries transient 429/5xx responses only when allow_retry
// is true (idempotent GETs and read-only GraphQL queries), and logs errors.
static int search_http_call(const char* method, const char* url, const char* body_file, const char* tmp_dir, bool allow_retry, char** out_body)
{
    char resp_path[PATH_MAX];
    char code_path[PATH_MAX];
    char err_path[PATH_MAX];
    char auth_path[PATH_MAX];
    snprintf(resp_path, sizeof(resp_path), "%s/http.body", tmp_dir);
    snprintf(code_path, sizeof(code_path), "%s/http.code", tmp_dir);
    snprintf(err_path, sizeof(err_path), "%s/http.err", tmp_dir);
    snprintf(auth_path, sizeof(auth_path), "%s/http.auth", tmp_dir);
    const char* const token = search_github_token();
    const bool has_auth = token != NULL && search_write_curl_auth(auth_path, token);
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
    if (has_auth)
    {
        argv[n++] = "-K";
        argv[n++] = auth_path;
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
    int code = -1;
    char* body_buf = NULL;
    const uint32_t max_attempts = allow_retry ? 3 : 1;
    for (uint32_t attempt = 0; attempt < max_attempts; attempt += 1)
    {
        free(body_buf);
        body_buf = NULL;
        code = -1;
        bool timed = false;
        const int st = search_exec(argv, code_path, err_path, 30, &timed);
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
            body_buf = search_read_file(resp_path, NULL);
        }
        const bool transient = code <= 0 || code == 429 || (code >= 500 && code <= 599);
        if (!allow_retry || !transient || attempt + 1 >= max_attempts)
        {
            break;
        }
        struct timespec backoff = {
            .tv_sec = 0,
            .tv_nsec = (attempt + 1) * 150000000L,
        };
        (void)nanosleep(&backoff, NULL);
    }
    if (has_auth)
    {
        (void)unlink(auth_path);
    }
    if (code < 200 || code >= 300)
    {
        char* const err_text = search_read_file(err_path, NULL);
        fprintf(stderr, "search http: %s %s failed (code=%d): %.200s %.200s\n",
                method, url, code,
                err_text != NULL ? err_text : "",
                body_buf != NULL ? body_buf : "");
        free(err_text);
    }
    if (out_body != NULL)
    {
        *out_body = body_buf;
    }
    else
    {
        free(body_buf);
    }
    return code;
}

// ---------------------------------------------------------------------------
// 5. Subcommand: plan
// ---------------------------------------------------------------------------

typedef struct SearchPlanCfg SearchPlanCfg;
struct SearchPlanCfg
{
    SearchVersion version;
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
    const char* version_root;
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
            search_buf_puts(&query, "{ repository(owner:");
            search_buf_append_json(&query, owner);
            search_buf_puts(&query, ", name:");
            search_buf_append_json(&query, name);
            search_buf_puts(&query, ") { mergeQueue(branch:");
            search_buf_append_json(&query, cfg->branch);
            search_buf_puts(&query, ") { entries(first:1) { totalCount } } } }");
            search_buf_puts(&payload, "{\"query\":");
            search_buf_append_json(&payload, search_buf_str(&query));
            search_buf_puts(&payload, "}");
            char url[512];
            snprintf(url, sizeof(url), "%s/graphql", cfg->api_base);
            char* body = NULL;
            if (!query.oom && !payload.oom && search_write_file(req_path, search_buf_str(&payload), payload.len))
            {
                const int code = search_http_call("POST", url, req_path, tmp_dir, true, &body);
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
        .version = SEARCH_VERSION_V0,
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
        .version_root = ".",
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
        else if (strcmp(k, "--version") == 0)
        {
            ok = search_parse_version(v, &cfg.version);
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
        else if (strcmp(k, "--version-root") == 0)
        {
            cfg.version_root = v;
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
    char mhash[65] = { 0 };
    ok = ok &&
         search_load_modes(cfg.modes_path, &modes) &&
         search_load_known(cfg.known_path, &known) &&
         search_version_hash_for(cfg.version, cfg.version_root, cfg.known_path, vhash) &&
         search_modes_hash(cfg.modes_path, mhash);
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
        char hdr[768];
        snprintf(hdr, sizeof(hdr),
                 "revision\t%s\nattempt\t%u\nversion_hash\t%s\nmodes_hash\t%s\nqueue_state\t%s\nqueue_count\t%" PRIu64 "\nguaranteed\t%u\nspare_active\t%u\ntotal_slots\t%u\nbudget\t%u\n",
                 cfg.revision, cfg.attempt, vhash, mhash, qstate, qknown ? qcount : 0, cfg.guaranteed, spare_active, total, cfg.budget);
        search_buf_puts(&tsv, hdr);
        const uint32_t salt = cfg.version == SEARCH_VERSION_V1 ? 1 : 0;
        for (uint32_t s = 0; s < total; s += 1)
        {
            const uint32_t seed = cfg.fixed_seed != 0
                                      ? ((cfg.fixed_seed + s - 1) % BUSTER_SEARCH_SEED_MASK) + 1
                                      : search_derive_seed(cfg.revision, cfg.run_id, cfg.attempt, s, salt);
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
                fprintf(gf, "matrix=%s\nversion_hash=%s\nmodes_hash=%s\nqueue_state=%s\nqueue_count=%" PRIu64 "\ntotal_slots=%u\n",
                        search_buf_str(&matrix), vhash, mhash, qstate, qknown ? qcount : 0, total);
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
    char bucket_key[65];
    char struct_key[65];
    char tool[32];
    char kind[32];
    char cause[64];
    char profile[96];
    char level[8];
    char mode_cmd[512];
    char* token;
    char norm_msg[512];
    char message[1024];
    char* program;
    char artifact[PATH_MAX];
    char profiles_seen[512];
    uint32_t batch_seed;
    char batch_mode[16];
    char batch_range[32];
    char* replay_cmd;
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

typedef struct SearchBatchCtx SearchBatchCtx;
struct SearchBatchCtx
{
    uint32_t seed;
    const char* mode;
    const char* range;
    const char* tokfuzz_list;
};

static void search_cand_list_free(SearchCandList* l)
{
    for (uint32_t i = 0; i < l->count; i += 1)
    {
        free(l->items[i].token);
        free(l->items[i].program);
        free(l->items[i].replay_cmd);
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

static SearchCandidate* search_cand_upsert(SearchCandList* l, const SearchCandidate* incoming, uint32_t bucket_cap, bool* out_overflow)
{
    SearchCandidate* slot = NULL;
    SearchCandidate* first_struct = NULL;
    uint32_t bucket_count = 0;
    uint32_t struct_count = 0;
    bool overflow = false;
    for (uint32_t i = 0; i < l->count && slot == NULL; i += 1)
    {
        if (strcmp(l->items[i].key, incoming->key) == 0)
        {
            slot = &l->items[i];
        }
        else if (bucket_cap > 0 && incoming->bucket_key[0] != '\0' && strcmp(l->items[i].bucket_key, incoming->bucket_key) == 0)
        {
            bucket_count += 1;
            if (incoming->struct_key[0] != '\0' && strcmp(l->items[i].struct_key, incoming->struct_key) == 0)
            {
                struct_count += 1;
                if (first_struct == NULL)
                {
                    first_struct = &l->items[i];
                }
            }
        }
    }
    if (slot == NULL && bucket_cap > 0)
    {
        if (first_struct != NULL && (struct_count >= 2 || bucket_count >= bucket_cap))
        {
            slot = first_struct;
        }
        else if (bucket_count >= bucket_cap)
        {
            overflow = true;
        }
    }
    if (slot != NULL)
    {
        slot->hits += incoming->hits;
        search_append_unique_csv(slot->profiles_seen, sizeof(slot->profiles_seen), incoming->profiles_seen);
        const size_t cur_len = slot->program != NULL ? strlen(slot->program) : 0;
        const size_t new_len = incoming->program != NULL ? strlen(incoming->program) : 0;
        const bool prefer_new = (incoming->shrunk && !slot->shrunk) ||
                                (incoming->shrunk == slot->shrunk && new_len > 0 && (cur_len == 0 || new_len < cur_len));
        if (prefer_new)
        {
            char* const prog_copy = strdup(incoming->program != NULL ? incoming->program : "");
            char* const tok_copy = strdup(incoming->token != NULL ? incoming->token : "");
            char* const rep_copy = strdup(incoming->replay_cmd != NULL ? incoming->replay_cmd : "");
            if (prog_copy != NULL && tok_copy != NULL && rep_copy != NULL)
            {
                free(slot->program);
                free(slot->token);
                free(slot->replay_cmd);
                slot->program = prog_copy;
                slot->token = tok_copy;
                slot->replay_cmd = rep_copy;
                snprintf(slot->key, sizeof(slot->key), "%s", incoming->key);
                snprintf(slot->bucket_key, sizeof(slot->bucket_key), "%s", incoming->bucket_key);
                snprintf(slot->struct_key, sizeof(slot->struct_key), "%s", incoming->struct_key);
                snprintf(slot->profile, sizeof(slot->profile), "%s", incoming->profile);
                snprintf(slot->level, sizeof(slot->level), "%s", incoming->level);
                snprintf(slot->mode_cmd, sizeof(slot->mode_cmd), "%s", incoming->mode_cmd);
                snprintf(slot->norm_msg, sizeof(slot->norm_msg), "%s", incoming->norm_msg);
                snprintf(slot->message, sizeof(slot->message), "%s", incoming->message);
                snprintf(slot->artifact, sizeof(slot->artifact), "%s", incoming->artifact);
                slot->batch_seed = incoming->batch_seed;
                snprintf(slot->batch_mode, sizeof(slot->batch_mode), "%s", incoming->batch_mode);
                snprintf(slot->batch_range, sizeof(slot->batch_range), "%s", incoming->batch_range);
                slot->shrunk = slot->shrunk || incoming->shrunk;
            }
            else
            {
                free(prog_copy);
                free(tok_copy);
                free(rep_copy);
            }
        }
    }
    else if (!overflow)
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
            char* const prog_copy = strdup(incoming->program != NULL ? incoming->program : "");
            char* const tok_copy = strdup(incoming->token != NULL ? incoming->token : "");
            char* const rep_copy = strdup(incoming->replay_cmd != NULL ? incoming->replay_cmd : "");
            if (prog_copy != NULL && tok_copy != NULL && rep_copy != NULL)
            {
                l->items[l->count] = *incoming;
                l->items[l->count].program = prog_copy;
                l->items[l->count].token = tok_copy;
                l->items[l->count].replay_cmd = rep_copy;
                if (l->items[l->count].profiles_seen[0] == '\0')
                {
                    snprintf(l->items[l->count].profiles_seen, sizeof(l->items[l->count].profiles_seen), "%s", incoming->profile);
                }
                slot = &l->items[l->count];
                l->count += 1;
            }
            else
            {
                free(prog_copy);
                free(tok_copy);
                free(rep_copy);
            }
        }
    }
    if (out_overflow != NULL)
    {
        *out_overflow = overflow;
    }
    return slot;
}

typedef struct SearchRunStats SearchRunStats;
struct SearchRunStats
{
    uint64_t batches;
    uint64_t complete_batches;
    uint64_t incomplete_batches;
    uint64_t setup_errors;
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
    uint64_t bucket_overflow;
    uint64_t shrunk_count;
    uint64_t fuzz_execs;
};

typedef struct SearchRunCfg SearchRunCfg;
struct SearchRunCfg
{
    SearchVersion version;
    uint32_t slot;
    uint32_t attempt;
    uint32_t seed;
    uint32_t budget;
    uint32_t jobs;
    uint32_t batch_cases;
    uint32_t max_batches;
    const char* modes_path;
    const char* known_path;
    const char* version_root;
    bool has_version_root;
    const char* tools_record;
    const char* tools_hash;
    const char* host_opt;
    const char* revision;
    const char* version_hash;
    const char* modes_hash;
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
    bool strict_tools;
    bool strict_scoring;
};

static bool search_bin_available(const char* bin)
{
    char resolved[PATH_MAX];
    return search_resolve_exec_path(bin, resolved);
}

static bool search_validate_tools_csv(const char* csv)
{
    static const char* const known_tools[5] = { "gen", "calls", "tokfuzz", "csmith", "fuzz" };
    bool ok = csv != NULL && csv[0] != '\0';
    if (ok && strcmp(csv, "all") != 0)
    {
        const char* p = csv;
        while (ok && *p != '\0')
        {
            const char* const comma = strchr(p, ',');
            const size_t len = comma != NULL ? (size_t)(comma - p) : strlen(p);
            bool matched = false;
            for (uint32_t i = 0; !matched && i < 5; i += 1)
            {
                if (strlen(known_tools[i]) == len && memcmp(p, known_tools[i], len) == 0)
                {
                    matched = true;
                }
            }
            ok = len > 0 && matched;
            if (comma != NULL)
            {
                ok = ok && comma[1] != '\0';
                p = comma + 1;
            }
            else
            {
                p += len;
            }
        }
    }
    return ok;
}

static void search_append_csv_item(char* out, size_t cap, const char* item)
{
    const size_t cur = strlen(out);
    if (cur + 1 < cap)
    {
        snprintf(out + cur, cap - cur, "%s%s", cur > 0 ? "," : "", item);
    }
}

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

static bool search_is_reportable_kind(const char* tool, const char* kind)
{
    return search_kind_is_defect(kind) || (strcmp(tool, "wf_tokfuzz") == 0 && strcmp(kind, "split") == 0);
}

static void search_extract_cases_range(const char* message, const char* fallback_range, char out[32])
{
    out[0] = '\0';
    const char* const p = message != NULL ? strstr(message, "--cases ") : NULL;
    if (p != NULL && p[8] >= '0' && p[8] <= '9')
    {
        const char* const s = p + 8;
        size_t len = 0;
        while ((s[len] >= '0' && s[len] <= '9') || s[len] == '.')
        {
            len += 1;
        }
        if (len > 0 && len < 32)
        {
            memcpy(out, s, len);
            out[len] = '\0';
        }
    }
    if (out[0] == '\0' && fallback_range != NULL)
    {
        snprintf(out, 32, "%s", fallback_range);
    }
}

static bool search_append_tokfuzz_unit_args(SearchBuf* b, const char* list_path, const char* token)
{
    bool resolved = false;
    const char* const c1 = token != NULL ? strchr(token, ':') : NULL;
    const char* const c2 = c1 != NULL ? strrchr(token, ':') : NULL;
    if (list_path != NULL && list_path[0] != '\0' && c1 != NULL && c2 != NULL && c2 > c1 + 1)
    {
        const size_t ulen = (size_t)(c2 - (c1 + 1));
        char* const text = search_read_file(list_path, NULL);
        if (text != NULL)
        {
            char* p = text;
            while (*p != '\0' && !resolved)
            {
                char* const nl = strchr(p, '\n');
                if (nl != NULL)
                {
                    *nl = '\0';
                }
                if (p[0] != '#' && p[0] != '\0')
                {
                    char* rest = p;
                    const char* const name = strsep(&rest, "\t");
                    const char* const path = rest != NULL ? strsep(&rest, "\t") : NULL;
                    if (name != NULL && path != NULL && path[0] != '\0' && strlen(name) == ulen && memcmp(name, c1 + 1, ulen) == 0)
                    {
                        search_buf_puts(b, " --unit-file ");
                        search_buf_puts(b, path);
                        while (rest != NULL)
                        {
                            const char* const fl = strsep(&rest, "\t");
                            if (fl != NULL && fl[0] != '\0')
                            {
                                search_buf_puts(b, " --flag ");
                                search_buf_puts(b, fl);
                            }
                        }
                        resolved = true;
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
    return resolved;
}

static char* search_build_replay_cmd(
    const SearchRunCfg* cfg,
    const char* tool,
    const char* kind,
    const char* profile,
    const char* level,
    const char* token,
    const char* message,
    const char* artifact,
    const SearchBatchCtx* bctx)
{
    SearchBuf b = { 0 };
    if (strcmp(tool, "wf_gen") == 0)
    {
        if (strcmp(kind, "beside") == 0 && bctx != NULL && bctx->seed != 0 && bctx->mode != NULL && bctx->mode[0] != '\0')
        {
            char unit_range[32];
            char seed_s[32];
            search_extract_cases_range(message, bctx->range, unit_range);
            snprintf(seed_s, sizeof(seed_s), "%u", bctx->seed);
            search_buf_puts(&b, cfg->wf_gen);
            search_buf_puts(&b, " run --mode ");
            search_buf_puts(&b, bctx->mode);
            search_buf_puts(&b, " --cases ");
            search_buf_puts(&b, unit_range[0] != '\0' ? unit_range : "1..30");
            search_buf_puts(&b, " --seed ");
            search_buf_puts(&b, seed_s);
            search_buf_puts(&b, " --modes ");
            search_buf_puts(&b, cfg->modes_path);
            search_buf_puts(&b, " --profile ");
            search_buf_puts(&b, profile);
            search_buf_puts(&b, " --level ");
            search_buf_puts(&b, level);
        }
        else
        {
            search_buf_puts(&b, cfg->wf_gen);
            search_buf_puts(&b, " replay ");
            search_buf_puts(&b, token);
            search_buf_puts(&b, " --modes ");
            search_buf_puts(&b, cfg->modes_path);
            search_buf_puts(&b, " --profile ");
            search_buf_puts(&b, profile);
            search_buf_puts(&b, " --level ");
            search_buf_puts(&b, level);
        }
    }
    else if (strcmp(tool, "wf_calls") == 0)
    {
        if (strcmp(kind, "beside") == 0 && bctx != NULL && bctx->seed != 0 && bctx->mode != NULL && bctx->mode[0] != '\0')
        {
            char host[32];
            char target[32];
            char reloc[32];
            char unit_range[32];
            char seed_s[32];
            const bool split_ok = search_split_profile(profile, host, target, reloc);
            search_extract_cases_range(message, bctx->range, unit_range);
            snprintf(seed_s, sizeof(seed_s), "%u", bctx->seed);
            search_buf_puts(&b, cfg->wf_calls);
            search_buf_puts(&b, " run --config ");
            search_buf_puts(&b, split_ok ? target : "base");
            if (strcmp(bctx->mode, "base") != 0 && strcmp(bctx->mode, "v3") != 0 && strcmp(bctx->mode, "v4") != 0)
            {
                search_buf_puts(&b, " --mode ");
                search_buf_puts(&b, bctx->mode);
            }
            search_buf_puts(&b, " --cases ");
            search_buf_puts(&b, unit_range[0] != '\0' ? unit_range : "1..24");
            search_buf_puts(&b, " --seed ");
            search_buf_puts(&b, seed_s);
            search_buf_puts(&b, " --modes ");
            search_buf_puts(&b, cfg->modes_path);
            search_buf_puts(&b, " --profile ");
            search_buf_puts(&b, profile);
        }
        else
        {
            search_buf_puts(&b, cfg->wf_calls);
            search_buf_puts(&b, " replay ");
            search_buf_puts(&b, token);
            search_buf_puts(&b, " --modes ");
            search_buf_puts(&b, cfg->modes_path);
            search_buf_puts(&b, " --profile ");
            search_buf_puts(&b, profile);
        }
    }
    else if (strcmp(tool, "wf_tokfuzz") == 0)
    {
        search_buf_puts(&b, cfg->wf_tokfuzz);
        search_buf_puts(&b, " replay ");
        search_buf_puts(&b, token);
        const char* const list_path = bctx != NULL ? bctx->tokfuzz_list : NULL;
        const bool resolved = search_append_tokfuzz_unit_args(&b, list_path, token);
        if (!resolved && list_path != NULL && list_path[0] != '\0')
        {
            search_buf_puts(&b, " --list ");
            search_buf_puts(&b, list_path);
        }
        search_buf_puts(&b, " --modes ");
        search_buf_puts(&b, cfg->modes_path);
        search_buf_puts(&b, " --profile ");
        search_buf_puts(&b, profile);
        search_buf_puts(&b, " --clang ");
        search_buf_puts(&b, cfg->clang);
        search_buf_puts(&b, " --gcc ");
        search_buf_puts(&b, cfg->gcc);
    }
    else if (strcmp(tool, "wf_opt_diff") == 0)
    {
        const char* const colon = strchr(token, ':');
        const char* const seed_str = colon != NULL ? colon + 1 : token;
        search_buf_puts(&b, cfg->wf_opt_diff);
        search_buf_puts(&b, " csmith --seeds ");
        search_buf_puts(&b, seed_str);
        search_buf_puts(&b, "..");
        search_buf_puts(&b, seed_str);
        search_buf_puts(&b, " --modes ");
        search_buf_puts(&b, cfg->modes_path);
        search_buf_puts(&b, " --profile ");
        search_buf_puts(&b, profile);
        search_buf_puts(&b, " --allow-refusals");
    }
    else if (strcmp(tool, "wf_fuzz") == 0)
    {
        search_buf_puts(&b, cfg->wf_fuzz != NULL ? cfg->wf_fuzz : "build/wf_fuzz_opt_v3");
        search_buf_puts(&b, " ");
        search_buf_puts(&b, artifact != NULL && artifact[0] != '\0' ? artifact : "<crash-input-file>");
    }
    if (b.data == NULL)
    {
        search_buf_puts(&b, "");
    }
    return b.data;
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
    const SearchBatchCtx* bctx,
    bool* out_setup_error)
{
    const char* const kind = kind_in;
    char norm_msg[512];
    char bucket_key[65];
    char struct_key[65];
    char key[65];
    search_normalize_message(message, norm_msg, sizeof(norm_msg));
    search_compute_key(tool, kind, cause, norm_msg, NULL, bucket_key);
    snprintf(struct_key, sizeof(struct_key), "%s", bucket_key);
    snprintf(key, sizeof(key), "%s", bucket_key);
    if (strcmp(kind, "setup-error") == 0)
    {
        stats->obs_total += 1;
        stats->setup_errors += 1;
        if (out_setup_error != NULL)
        {
            *out_setup_error = true;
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
            search_buf_puts(&row, "setup_error\t-\t");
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
    else
    {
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
        bool bucket_overflow = false;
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
            const bool generic_wrong = search_is_generic_mismatch(tool, kind, norm_msg);
            const bool needs_shrink = (strcmp(tool, "wf_gen") == 0 && strcmp(kind, "beside") != 0) ||
                                      (strcmp(tool, "wf_calls") == 0 && strcmp(kind, "beside") != 0) ||
                                      strcmp(tool, "wf_fuzz") == 0;
            if (generic_wrong && program != NULL && program[0] != '\0')
            {
                char ssig[65];
                search_program_struct_sig(program, ssig);
                search_compute_key(tool, kind, cause, norm_msg, ssig, struct_key);
                if (needs_shrink)
                {
                    char raw_sig[65];
                    (void)search_sha256_bytes(program, strlen(program), raw_sig);
                    search_compute_key(tool, kind, cause, norm_msg, raw_sig, key);
                }
                else
                {
                    snprintf(key, sizeof(key), "%s", struct_key);
                }
            }
            char* const rep_cmd = search_build_replay_cmd(cfg, tool, kind, profile, level, token, message, artifact, bctx);
            SearchCandidate incoming = { 0 };
            snprintf(incoming.key, sizeof(incoming.key), "%s", key);
            snprintf(incoming.bucket_key, sizeof(incoming.bucket_key), "%s", bucket_key);
            snprintf(incoming.struct_key, sizeof(incoming.struct_key), "%s", struct_key);
            snprintf(incoming.tool, sizeof(incoming.tool), "%s", tool);
            snprintf(incoming.kind, sizeof(incoming.kind), "%s", kind);
            snprintf(incoming.cause, sizeof(incoming.cause), "%s", cause);
            snprintf(incoming.profile, sizeof(incoming.profile), "%s", profile);
            snprintf(incoming.level, sizeof(incoming.level), "%s", level);
            snprintf(incoming.mode_cmd, sizeof(incoming.mode_cmd), "%s", mode_cmd);
            incoming.token = (char*)(token != NULL ? token : "");
            snprintf(incoming.norm_msg, sizeof(incoming.norm_msg), "%s", norm_msg);
            snprintf(incoming.message, sizeof(incoming.message), "%s", message);
            incoming.program = (char*)(program != NULL ? program : "");
            snprintf(incoming.artifact, sizeof(incoming.artifact), "%s", artifact != NULL ? artifact : "");
            snprintf(incoming.profiles_seen, sizeof(incoming.profiles_seen), "%s", profile);
            if (bctx != NULL)
            {
                incoming.batch_seed = bctx->seed;
                snprintf(incoming.batch_mode, sizeof(incoming.batch_mode), "%s", bctx->mode != NULL ? bctx->mode : "");
                if (strcmp(kind, "beside") == 0)
                {
                    search_extract_cases_range(message, bctx->range, incoming.batch_range);
                }
                else
                {
                    snprintf(incoming.batch_range, sizeof(incoming.batch_range), "%s", bctx->range != NULL ? bctx->range : "");
                }
            }
            incoming.replay_cmd = rep_cmd;
            incoming.hits = 1;
            incoming.needs_shrink = needs_shrink;
            const uint32_t bcap = generic_wrong ? BUSTER_SEARCH_BUCKET_WITNESSES : 0;
            (void)search_cand_upsert(cands, &incoming, bcap, &bucket_overflow);
            if (bucket_overflow)
            {
                stats->bucket_overflow += 1;
            }
            free(rep_cmd);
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
            search_buf_append_tsv(&row, bucket_overflow ? "bucket_overflow" : search_disp_name(disp));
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
    const SearchBatchCtx* bctx,
    bool* out_setup_error)
{
    size_t len = 0;
    char* const text = search_read_file(events_path, &len);
    bool saw_total = false;
    if (out_setup_error != NULL)
    {
        *out_setup_error = false;
    }
    if (text != NULL)
    {
        char* p = text;
        while (*p != '\0')
        {
            char* const nl = strchr(p, '\n');
            if (nl == NULL)
            {
                // Ignore any torn unterminated trailing line left by a mid-write timeout kill.
                break;
            }
            *nl = '\0';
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
                if (c == 5 && rest == NULL)
                {
                    char* const tok = search_unescape_tsv(cols[0]);
                    char* const kind = search_unescape_tsv(cols[1]);
                    char* const cause = search_unescape_tsv(cols[2]);
                    char* const msg = search_unescape_tsv(cols[3]);
                    char* const prog = search_unescape_tsv(cols[4]);
                    search_record_observation(cfg, known, events_out, cands, stats,
                                              tool, profile, level, mode_cmd,
                                              tok, kind, cause, msg, prog, NULL, bctx, out_setup_error);
                    free(tok);
                    free(kind);
                    free(cause);
                    free(msg);
                    free(prog);
                }
            }
            p = nl + 1;
        }
        free(text);
    }
    return saw_total;
}

static char* search_format_fuzz_artifact(const char* path)
{
    size_t raw_len = 0;
    char* const raw = path != NULL && path[0] != '\0' ? search_read_file(path, &raw_len) : NULL;
    char* formatted = NULL;
    if (raw != NULL)
    {
        bool is_text = true;
        size_t i = 0;
        while (i < raw_len && is_text)
        {
            const unsigned char c = (unsigned char)raw[i];
            if (c == 0 || (c < 0x20 && c != '\t' && c != '\n' && c != '\r') || c == 0x7F)
            {
                is_text = false;
            }
            else if (c < 0x80)
            {
                i += 1;
            }
            else
            {
                const size_t ulen = search_utf8_valid_len((const unsigned char*)raw + i);
                if (ulen == 0 || i + ulen > raw_len)
                {
                    is_text = false;
                }
                else
                {
                    i += ulen;
                }
            }
        }
        if (is_text)
        {
            const size_t take = raw_len > 16384 ? 16384 : raw_len;
            formatted = malloc(take + 1);
            if (formatted != NULL)
            {
                memcpy(formatted, raw, take);
                formatted[take] = '\0';
            }
        }
        else
        {
            static const char b64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
            SearchBuf b = { 0 };
            char hdr[160];
            const size_t take = raw_len > 4096 ? 4096 : raw_len;
            snprintf(hdr, sizeof(hdr), "/* binary wf_fuzz crash input (%zu bytes%s); decode base64 to replay */\n/* base64: ",
                     raw_len, raw_len > take ? ", first 4096 bytes shown" : "");
            search_buf_puts(&b, hdr);
            for (size_t off = 0; off < take; off += 3)
            {
                const uint32_t b0 = (unsigned char)raw[off];
                const uint32_t b1 = off + 1 < take ? (unsigned char)raw[off + 1] : 0;
                const uint32_t b2 = off + 2 < take ? (unsigned char)raw[off + 2] : 0;
                const uint32_t tri = (b0 << 16) | (b1 << 8) | b2;
                search_buf_putc(&b, b64[(tri >> 18) & 63]);
                search_buf_putc(&b, b64[(tri >> 12) & 63]);
                search_buf_putc(&b, off + 1 < take ? b64[(tri >> 6) & 63] : '=');
                search_buf_putc(&b, off + 2 < take ? b64[tri & 63] : '=');
            }
            search_buf_puts(&b, " */\n/* hex:");
            const size_t htake = take > 256 ? 256 : take;
            for (size_t off = 0; off < htake; off += 1)
            {
                char h[4];
                snprintf(h, sizeof(h), " %02x", (unsigned)(unsigned char)raw[off]);
                search_buf_puts(&b, h);
            }
            search_buf_puts(&b, " */\n");
            formatted = b.data;
        }
        free(raw);
    }
    return formatted;
}

static void search_parse_fuzz_crash(const char* log_text, char cause[64], char message[512])
{
    snprintf(cause, 64, "%s", "fuzz-crash");
    snprintf(message, 512, "%s", "libFuzzer crash");
    if (log_text != NULL)
    {
        const char* const ver = strstr(log_text, "--opt-verify: ");
        const char* const asan_sum = strstr(log_text, "SUMMARY: AddressSanitizer: ");
        const char* const asan = strstr(log_text, "ERROR: AddressSanitizer: ");
        const char* const ubsan = strstr(log_text, "runtime error: ");
        if (ver != NULL)
        {
            snprintf(cause, 64, "%s", "opt-verify");
            snprintf(message, 512, "%.*s", (int)strcspn(ver, "\r\n"), ver);
        }
        else if (asan_sum != NULL)
        {
            snprintf(cause, 64, "%s", "asan");
            snprintf(message, 512, "%.*s", (int)strcspn(asan_sum, "\r\n"), asan_sum);
        }
        else if (asan != NULL)
        {
            snprintf(cause, 64, "%s", "asan");
            snprintf(message, 512, "%.*s", (int)strcspn(asan, "\r\n"), asan);
        }
        else if (ubsan != NULL)
        {
            const char* line_start = ubsan;
            while (line_start > log_text && line_start[-1] != '\n')
            {
                line_start -= 1;
            }
            snprintf(cause, 64, "%s", "ubsan");
            snprintf(message, 512, "%.*s", (int)strcspn(line_start, "\r\n"), line_start);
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

static bool search_run_fuzz_slice(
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
        "-rss_limit_mb=4096",
        "-max_len=8192",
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
    const bool setup_fail = timed || st < 0 || st == 127;
    const bool log_san_hit = log != NULL && (strstr(log, "runtime error: ") != NULL || strstr(log, "ERROR: AddressSanitizer: ") != NULL);
    if (!setup_fail && (st != 0 || log_san_hit))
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
        char* const prog = search_format_fuzz_artifact(artifact);
        char profile[64];
        char token[128];
        snprintf(profile, sizeof(profile), "%s/base/plain", host);
        snprintf(token, sizeof(token), "fuzz:%u:%u", seed, batch_idx);
        const SearchBatchCtx bctx = {
            .seed = seed,
            .mode = "fuzz",
            .range = "",
        };
        search_record_observation(cfg, known, events_out, cands, stats,
                                  "wf_fuzz", profile, "O2", cfg->wf_fuzz,
                                  token, "crash", cause, message, prog != NULL ? prog : "", artifact, &bctx, NULL);
        free(prog);
    }
    free(log);
    return !setup_fail;
}

typedef struct SearchTask SearchTask;
struct SearchTask
{
    uint32_t tool_kind; // 0=gen, 1=calls, 2=tokfuzz, 3=csmith, 4=fuzz
    uint32_t profile_idx;
    uint32_t sub_idx; // gen: mode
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
        if (strcmp(c->tool, "wf_gen") == 0 && strcmp(c->kind, "beside") != 0 && access(cfg->wf_gen, X_OK) == 0)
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
        else if (strcmp(c->tool, "wf_calls") == 0 && strcmp(c->kind, "beside") != 0 && access(cfg->wf_calls, X_OK) == 0)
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
            const uint32_t fuzz_time = slice > 15 ? 10 : (slice > 5 ? slice - 5 : 1);
            const uint32_t exec_limit = fuzz_time + 10;
            snprintf(min_path, sizeof(min_path), "%s/shrink-fuzz-%u.bin", work_dir, i);
            snprintf(exact_arg, sizeof(exact_arg), "-exact_artifact_path=%s", min_path);
            snprintf(time_arg, sizeof(time_arg), "-max_total_time=%u", fuzz_time);
            char* argv[] = {
                (char*)cfg->wf_fuzz, "-minimize_crash=1", time_arg, "-timeout=20",
                "-rss_limit_mb=4096", exact_arg, c->artifact, NULL,
            };
            bool timed = false;
            (void)search_exec(argv, log_path, NULL, exec_limit, &timed);
            if (!timed && access(min_path, R_OK) == 0)
            {
                char* const min_prog = search_format_fuzz_artifact(min_path);
                if (min_prog != NULL && min_prog[0] != '\0' && (c->program == NULL || strlen(min_prog) < strlen(c->program)))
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
                    if (nl == NULL)
                    {
                        break;
                    }
                    *nl = '\0';
                    if (strncmp(p, "total\t", 6) != 0 && *p != '\0')
                    {
                        char* rest = p;
                        const char* cols[5];
                        uint32_t k = 0;
                        while (k < 5 && rest != NULL)
                        {
                            cols[k++] = strsep(&rest, "\t");
                        }
                        if (k == 5 && rest == NULL)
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
                                free(c->token);
                                c->token = st_tok;
                                snprintf(c->message, sizeof(c->message), "%s", st_msg);
                                snprintf(c->norm_msg, sizeof(c->norm_msg), "%s", nm);
                                search_compute_key(c->tool, c->kind, c->cause, c->norm_msg, NULL, c->bucket_key);
                                free(c->program);
                                c->program = st_prog;
                                char* const new_rep = search_build_replay_cmd(cfg, c->tool, c->kind, c->profile, c->level, c->token, c->message, c->artifact, NULL);
                                if (new_rep != NULL)
                                {
                                    free(c->replay_cmd);
                                    c->replay_cmd = new_rep;
                                }
                                c->shrunk = true;
                                stats->shrunk_count += 1;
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
                    p = nl + 1;
                }
                free(text);
            }
        }
    }
    // Always compute the final canonical key from the (shrunk or fallback) structural signature so
    // distinct pre-shrink witnesses that reduce to the same reproducer merge with summed hits while
    // distinct literal/type/operator faults remain separate.
    SearchCandList merged = { 0 };
    for (uint32_t i = 0; i < cands->count; i += 1)
    {
        SearchCandidate* const c = &cands->items[i];
        search_compute_key(c->tool, c->kind, c->cause, c->norm_msg, NULL, c->bucket_key);
        if (search_is_generic_mismatch(c->tool, c->kind, c->norm_msg) && c->program != NULL && c->program[0] != '\0')
        {
            char ssig[65];
            search_program_struct_sig(c->program, ssig);
            search_compute_key(c->tool, c->kind, c->cause, c->norm_msg, ssig, c->struct_key);
            snprintf(c->key, sizeof(c->key), "%s", c->struct_key);
        }
        else
        {
            snprintf(c->struct_key, sizeof(c->struct_key), "%s", c->bucket_key);
            snprintf(c->key, sizeof(c->key), "%s", c->bucket_key);
        }
        (void)search_cand_upsert(&merged, c, 0, NULL);
    }
    search_cand_list_free(cands);
    *cands = merged;
}

static bool search_write_candidates_tsv(const char* path, const SearchCandList* cands)
{
    SearchBuf b = { 0 };
    search_buf_puts(&b, "# key\thits\ttool\tkind\tcause\tprofile\tprofiles_seen\tlevel\tmode_cmd\ttoken\tnorm_msg\tmessage\tshrunk\tbatch_seed\tbatch_mode\tbatch_range\treplay_cmd\tprogram\n");
    for (uint32_t i = 0; i < cands->count; i += 1)
    {
        const SearchCandidate* const c = &cands->items[i];
        char hits_buf[32];
        char bseed_buf[32];
        snprintf(hits_buf, sizeof(hits_buf), "%" PRIu64, c->hits);
        snprintf(bseed_buf, sizeof(bseed_buf), "%u", c->batch_seed);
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
        search_buf_append_tsv(&b, c->token != NULL ? c->token : "");
        search_buf_putc(&b, '\t');
        search_buf_append_tsv(&b, c->norm_msg);
        search_buf_putc(&b, '\t');
        search_buf_append_tsv(&b, c->message);
        search_buf_putc(&b, '\t');
        search_buf_puts(&b, c->shrunk ? "1" : "0");
        search_buf_putc(&b, '\t');
        search_buf_append_tsv(&b, bseed_buf);
        search_buf_putc(&b, '\t');
        search_buf_append_tsv(&b, c->batch_mode);
        search_buf_putc(&b, '\t');
        search_buf_append_tsv(&b, c->batch_range);
        search_buf_putc(&b, '\t');
        search_buf_append_tsv(&b, c->replay_cmd != NULL ? c->replay_cmd : "");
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
        .version = SEARCH_VERSION_V0,
        .attempt = 1,
        .budget = 1800,
        .jobs = search_default_jobs(),
        .modes_path = "src/samples/compiler/search/modes.tsv",
        .known_path = "src/samples/compiler/search/known.tsv",
        .version_root = ".",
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
    if (getenv("GITHUB_RUN_ATTEMPT") != NULL)
    {
        uint64_t a = 1;
        if (search_parse_u64(getenv("GITHUB_RUN_ATTEMPT"), &a) && a >= 1 && a <= 1000)
        {
            cfg.attempt = (uint32_t)a;
        }
    }
    bool ok = true;
    for (int i = 2; ok && i < argc; )
    {
        const char* const k = argv[i];
        if (strcmp(k, "--strict-tools") == 0)
        {
            cfg.strict_tools = true;
            i += 1;
            continue;
        }
        if (strcmp(k, "--strict-scoring") == 0)
        {
            cfg.strict_scoring = true;
            cfg.strict_tools = true;
            i += 1;
            continue;
        }
        const char* const v = i + 1 < argc ? argv[i + 1] : NULL;
        uint64_t num = 0;
        ok = v != NULL;
        if (!ok)
        {
            fprintf(stderr, "search run: missing value for %s\n", k);
        }
        else if (strcmp(k, "--version") == 0)
        {
            ok = search_parse_version(v, &cfg.version);
        }
        else if (strcmp(k, "--slot") == 0)
        {
            ok = search_parse_u64(v, &num) && num < 1000;
            cfg.slot = (uint32_t)num;
        }
        else if (strcmp(k, "--attempt") == 0)
        {
            ok = search_parse_u64(v, &num) && num >= 1 && num <= 1000;
            cfg.attempt = (uint32_t)num;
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
            ok = search_parse_u64(v, &num) && num >= 1 && num <= BUSTER_SEARCH_MAX_JOBS;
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
        else if (strcmp(k, "--version-root") == 0)
        {
            cfg.version_root = v;
            cfg.has_version_root = true;
        }
        else if (strcmp(k, "--tools-record") == 0)
        {
            cfg.tools_record = v;
        }
        else if (strcmp(k, "--tools-hash") == 0)
        {
            ok = search_is_sha256_hex(v);
            cfg.tools_hash = v;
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
        else if (strcmp(k, "--modes-hash") == 0)
        {
            cfg.modes_hash = v;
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
            ok = search_validate_tools_csv(v);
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
        i += 2;
    }
    ok = ok && cfg.seed != 0 && cfg.out_dir != NULL;
    SearchModes modes;
    SearchKnown known;
    SearchToolRecord tool_rec = { 0 };
    bool tools_verified = false;
    char computed_vhash[65] = { 0 };
    char computed_thash[65] = "none";
    char computed_mhash[65] = { 0 };
    char self_exe[PATH_MAX] = { 0 };
    char res_search[PATH_MAX] = { 0 };
    char res_gen[PATH_MAX] = { 0 };
    char res_calls[PATH_MAX] = { 0 };
    char res_tokfuzz[PATH_MAX] = { 0 };
    char res_opt_diff[PATH_MAX] = { 0 };
    ok = ok &&
         search_load_modes(cfg.modes_path, &modes) &&
         search_load_known(cfg.known_path, &known) &&
         search_modes_hash(cfg.modes_path, computed_mhash);
    if (ok && cfg.tools_record != NULL)
    {
        ok = search_load_tool_record(cfg.tools_record, &tool_rec) &&
             tool_rec.version == cfg.version &&
             search_self_exe_path(argv[0], self_exe) &&
             search_verify_tools_against_record(&tool_rec, cfg.known_path, self_exe,
                                                cfg.wf_gen, cfg.wf_calls, cfg.wf_tokfuzz, cfg.wf_opt_diff,
                                                res_search, res_gen, res_calls, res_tokfuzz, res_opt_diff);
        if (ok && cfg.has_version_root)
        {
            char root_vhash[65] = { 0 };
            ok = search_version_hash_for(cfg.version, cfg.version_root, cfg.known_path, root_vhash) &&
                 strcmp(root_vhash, tool_rec.version_hash) == 0;
            if (!ok)
            {
                fprintf(stderr, "search run: version-root hash does not match tools record (%s)\n", tool_rec.version_hash);
            }
        }
        if (ok && cfg.tools_hash != NULL && strcmp(cfg.tools_hash, tool_rec.tools_hash) != 0)
        {
            fprintf(stderr, "search run: tools-hash mismatch (supplied %s, record %s)\n", cfg.tools_hash, tool_rec.tools_hash);
            ok = false;
        }
        if (ok)
        {
            snprintf(computed_vhash, sizeof(computed_vhash), "%s", tool_rec.version_hash);
            snprintf(computed_thash, sizeof(computed_thash), "%s", tool_rec.tools_hash);
            cfg.wf_gen = res_gen;
            cfg.wf_calls = res_calls;
            cfg.wf_tokfuzz = res_tokfuzz;
            cfg.wf_opt_diff = res_opt_diff;
            tools_verified = true;
        }
    }
    else if (ok)
    {
        if (cfg.tools_hash != NULL)
        {
            fprintf(stderr, "search run: --tools-hash requires --tools-record\n");
            ok = false;
        }
        ok = ok && search_version_hash_for(cfg.version, cfg.version_root, cfg.known_path, computed_vhash);
    }
    if (ok && cfg.version_hash != NULL && strcmp(cfg.version_hash, computed_vhash) != 0)
    {
        fprintf(stderr, "search run: version-hash mismatch (supplied %s, computed %s)\n", cfg.version_hash, computed_vhash);
        ok = false;
    }
    if (ok && cfg.modes_hash != NULL && strcmp(cfg.modes_hash, computed_mhash) != 0)
    {
        fprintf(stderr, "search run: modes-hash mismatch (supplied %s, computed %s)\n", cfg.modes_hash, computed_mhash);
        ok = false;
    }
    if (ok)
    {
        const char* const host = strcmp(cfg.host_opt, "auto") == 0 ? (search_host_is_vector() ? "vector" : "v3") : cfg.host_opt;
        const char* const vhash = computed_vhash;
        const char* const thash = computed_thash;
        const char* const mhash = computed_mhash;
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
        snprintf(tf_list_auto, sizeof(tf_list_auto), "%s/tokfuzz-units.tsv", cfg.out_dir);
        ok = search_mkdir_p(cfg.out_dir) && search_mkdir_p(work_dir);

        uint32_t active_profiles[BUSTER_SEARCH_MAX_MODES];
        uint32_t ap_count = 0;
        uint32_t host_profile_total = 0;
        char effective_profiles[512] = { 0 };
        for (uint32_t i = 0; ok && i < modes.count; i += 1)
        {
            if (strcmp(modes.profiles[i].host, host) == 0)
            {
                host_profile_total += 1;
                if (search_csv_contains(cfg.profiles_filter, modes.profiles[i].name))
                {
                    active_profiles[ap_count++] = i;
                    search_append_csv_item(effective_profiles, sizeof(effective_profiles), modes.profiles[i].name);
                }
            }
        }
        if (effective_profiles[0] == '\0')
        {
            snprintf(effective_profiles, sizeof(effective_profiles), "none");
        }
        const bool all_host_profiles = host_profile_total > 0 && ap_count == host_profile_total;
        const bool want_gen = search_csv_contains(cfg.tools_filter, "gen");
        const bool want_calls = search_csv_contains(cfg.tools_filter, "calls");
        const bool want_tokfuzz = search_csv_contains(cfg.tools_filter, "tokfuzz");
        const bool want_csmith = search_csv_contains(cfg.tools_filter, "csmith");
        const bool want_fuzz = search_csv_contains(cfg.tools_filter, "fuzz");
        const bool use_gen = want_gen && search_bin_available(cfg.wf_gen);
        const bool use_calls = want_calls && search_bin_available(cfg.wf_calls);
        bool use_tokfuzz = want_tokfuzz && search_bin_available(cfg.wf_tokfuzz);
        const char* tf_list = cfg.tokfuzz_list;
        if (ok && use_tokfuzz && tf_list == NULL)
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
        else if (use_tokfuzz && access(tf_list, R_OK) != 0)
        {
            use_tokfuzz = false;
        }
        const bool use_csmith = want_csmith && search_bin_available(cfg.wf_opt_diff) &&
                                search_bin_available(cfg.csmith) && access(cfg.csmith_include, R_OK) == 0;
        const bool use_fuzz = want_fuzz && cfg.wf_fuzz != NULL && search_bin_available(cfg.wf_fuzz);
        char effective_tools[128] = { 0 };
        char missing_tools[128] = { 0 };
        if (use_gen)
        {
            search_append_csv_item(effective_tools, sizeof(effective_tools), "gen");
        }
        else if (want_gen)
        {
            search_append_csv_item(missing_tools, sizeof(missing_tools), "gen");
        }
        if (use_calls)
        {
            search_append_csv_item(effective_tools, sizeof(effective_tools), "calls");
        }
        else if (want_calls)
        {
            search_append_csv_item(missing_tools, sizeof(missing_tools), "calls");
        }
        if (use_tokfuzz)
        {
            search_append_csv_item(effective_tools, sizeof(effective_tools), "tokfuzz");
        }
        else if (want_tokfuzz)
        {
            search_append_csv_item(missing_tools, sizeof(missing_tools), "tokfuzz");
        }
        if (use_csmith)
        {
            search_append_csv_item(effective_tools, sizeof(effective_tools), "csmith");
        }
        else if (want_csmith)
        {
            search_append_csv_item(missing_tools, sizeof(missing_tools), "csmith");
        }
        if (use_fuzz)
        {
            search_append_csv_item(effective_tools, sizeof(effective_tools), "fuzz");
        }
        else if (want_fuzz)
        {
            search_append_csv_item(missing_tools, sizeof(missing_tools), "fuzz");
        }
        if (effective_tools[0] == '\0')
        {
            snprintf(effective_tools, sizeof(effective_tools), "none");
        }
        if (missing_tools[0] == '\0')
        {
            snprintf(missing_tools, sizeof(missing_tools), "none");
        }
        const bool scoring_eligible = tools_verified &&
                                      strcmp(effective_tools, "gen,calls,tokfuzz,csmith,fuzz") == 0 &&
                                      strcmp(missing_tools, "none") == 0 &&
                                      all_host_profiles &&
                                      cfg.max_batches == 0 &&
                                      cfg.batch_cases == 0;
        if (ok && cfg.strict_tools)
        {
            if (strcmp(missing_tools, "none") != 0)
            {
                fprintf(stderr, "search run: required tool(s) unavailable: %s\n", missing_tools);
                ok = false;
            }
            if (ap_count == 0)
            {
                fprintf(stderr, "search run: no active host profiles for %s\n", host);
                ok = false;
            }
            if (!search_bin_available(cfg.clang) || !search_bin_available(cfg.gcc))
            {
                fprintf(stderr, "search run: reference compiler unavailable (clang=%s gcc=%s)\n", cfg.clang, cfg.gcc);
                ok = false;
            }
        }
        if (ok && cfg.strict_scoring && !scoring_eligible)
        {
            fprintf(stderr, "search run: workload is not scoring-eligible (tools_verified=%u tools=%s missing=%s all_profiles=%u max_batches=%u batch_cases=%u)\n",
                    tools_verified ? 1 : 0, effective_tools, missing_tools, all_host_profiles ? 1 : 0, cfg.max_batches, cfg.batch_cases);
            ok = false;
        }
        FILE* const events_out = ok ? fopen(events_path, "wb") : NULL;
        ok = ok && events_out != NULL;
        if (ok)
        {
            fputs("# tool\tprofile\tlevel\ttoken\tkind\tcause\tdisposition\tref\tkey\tnorm_msg\tmessage\n", events_out);
            SearchTask tasks[512];
            uint32_t task_count = 0;
            for (uint32_t p = 0; p < ap_count && task_count < 480; p += 1)
            {
                const uint32_t pi = active_profiles[p];
                const bool calls_ok = use_calls && (strcmp(modes.profiles[pi].target, "base") == 0 ||
                                                    strcmp(modes.profiles[pi].target, "v3") == 0 ||
                                                    strcmp(modes.profiles[pi].target, "v4") == 0);
                const bool plain_reloc = strcmp(modes.profiles[pi].reloc, "plain") == 0;
                if (cfg.version == SEARCH_VERSION_V1)
                {
                    for (uint32_t m = 0; m < 6 && task_count < 480; m += 1)
                    {
                        if (m == 5 && !plain_reloc)
                        {
                            continue;
                        }
                        if (use_gen)
                        {
                            tasks[task_count++] = (SearchTask){
                                .tool_kind = 0,
                                .profile_idx = pi,
                                .sub_idx = 3 + m,
                            };
                        }
                        if (calls_ok)
                        {
                            tasks[task_count++] = (SearchTask){
                                .tool_kind = 1,
                                .profile_idx = pi,
                                .sub_idx = 1 + m,
                            };
                        }
                    }
                }
                if (use_gen && task_count < 500)
                {
                    tasks[task_count++] = (SearchTask){
                        .tool_kind = 0,
                        .profile_idx = pi,
                        .sub_idx = 0,
                    };
                }
                if (calls_ok && task_count < 500)
                {
                    tasks[task_count++] = (SearchTask){
                        .tool_kind = 1,
                        .profile_idx = pi,
                        .sub_idx = 0,
                    };
                }
                if (use_tokfuzz && task_count < 500)
                {
                    tasks[task_count++] = (SearchTask){
                        .tool_kind = 2,
                        .profile_idx = pi,
                        .sub_idx = 0,
                    };
                }
                if (use_csmith && task_count < 500)
                {
                    tasks[task_count++] = (SearchTask){
                        .tool_kind = 3,
                        .profile_idx = pi,
                        .sub_idx = 0,
                    };
                }
                if (use_fuzz && p == 0 && task_count < 500)
                {
                    tasks[task_count++] = (SearchTask){
                        .tool_kind = 4,
                        .profile_idx = pi,
                        .sub_idx = 0,
                    };
                }
                if (use_gen && task_count + 2 <= 500)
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
            const double start_cpu = search_children_cpu_sec();
            const uint32_t discover_sec = cfg.budget >= 10 ? (cfg.budget * 9) / 10 : (cfg.budget > 1 ? cfg.budget - 1 : 1);
            const double discover_deadline = start_mono + (double)discover_sec;
            const double total_deadline = start_mono + (double)cfg.budget;
            SearchCandList cands = { 0 };
            SearchRunStats stats = { 0 };
            uint32_t batch = 0;
            static const char* const gen_modes[9] = {
                "init", "expr", "wide", "abi-v1", "scope-v1", "pp-v1", "batch-v1", "num-v1", "limit-v1",
            };
            static const char* const calls_modes[7] = {
                "", "abi-v1", "scope-v1", "pp-v1", "batch-v1", "num-v1", "limit-v1",
            };
            static const char* const lv_names[4] = { "O0", "O1", "O2", "O3" };
            while (task_count > 0 && search_now_mono() < discover_deadline && (cfg.max_batches == 0 || batch < cfg.max_batches))
            {
                const double rem = discover_deadline - search_now_mono();
                if (rem < 1.0)
                {
                    break;
                }
                const bool tail_guard = cfg.budget >= 240 && batch > 0 && rem < 60.0;
                if (tail_guard && !use_fuzz)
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
                bool batch_complete = true;
                bool batch_setup_err = false;
                static const uint32_t g2_cycles[6] = { 56, 320, 576, 384, 896, 384 };
                if (tail_guard)
                {
                    const uint32_t fslice = slice > 20 ? 20 : slice;
                    batch_complete = search_run_fuzz_slice(&cfg, &known, events_out, &cands, &stats, host, work_dir, batch, bseed, fslice);
                }
                else if (task->tool_kind == 0)
                {
                    const uint32_t gm = task->sub_idx < 9 ? task->sub_idx : (task->sub_idx % 3);
                    const uint32_t lv = (pass + task->profile_idx + gm + cfg.slot) % 4;
                    const uint32_t def_cases = gm < 3 ? (cfg.budget < 60 ? 20 : 200) :
                                               (gm == 6 || gm == 8) ? (cfg.budget < 60 ? 8 : 32) :
                                               (cfg.budget < 60 ? 16 : 96);
                    const uint32_t ncases = cfg.batch_cases > 0 ? cfg.batch_cases : def_cases;
                    const uint32_t start_case = gm >= 3 ? (((bseed + pass * ncases) % g2_cycles[gm - 3]) + 1) : 1;
                    char range[32];
                    char seed_s[32];
                    char jobs_s[16];
                    snprintf(range, sizeof(range), "%u..%u", start_case, start_case + ncases - 1);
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
                    const SearchBatchCtx bctx = {
                        .seed = bseed,
                        .mode = gen_modes[gm],
                        .range = range,
                    };
                    // Always consume any completed observations written before a timeout.
                    const bool got_total = search_consume_events_file(&cfg, &known, events_out, &cands, &stats,
                                                                      "wf_gen", prof->name, lv_names[lv], prof->cmd_display[lv], ev_file, &bctx, &batch_setup_err);
                    batch_complete = !timed && got_total && !batch_setup_err;
                }
                else if (task->tool_kind == 1)
                {
                    const uint32_t cm = task->sub_idx < 7 ? task->sub_idx : 0;
                    const uint32_t def_cases = cm == 0 ? (cfg.budget < 60 ? 15 : 80) :
                                               (cm == 4 || cm == 6) ? (cfg.budget < 60 ? 6 : 24) :
                                               (cfg.budget < 60 ? 12 : 48);
                    const uint32_t ncases = cfg.batch_cases > 0 ? cfg.batch_cases : def_cases;
                    const uint32_t start_case = cm > 0 ? (((bseed + pass * ncases) % g2_cycles[cm - 1]) + 1) : 1;
                    char range[32];
                    char seed_s[32];
                    snprintf(range, sizeof(range), "%u..%u", start_case, start_case + ncases - 1);
                    snprintf(seed_s, sizeof(seed_s), "%u", bseed);
                    char* cmd[32];
                    uint32_t k = 0;
                    cmd[k++] = (char*)cfg.wf_calls;
                    cmd[k++] = "run";
                    cmd[k++] = "--config";
                    cmd[k++] = (char*)prof->target;
                    if (cm > 0)
                    {
                        cmd[k++] = "--mode";
                        cmd[k++] = (char*)calls_modes[cm];
                    }
                    cmd[k++] = "--cases";
                    cmd[k++] = range;
                    cmd[k++] = "--seed";
                    cmd[k++] = seed_s;
                    cmd[k++] = "--modes";
                    cmd[k++] = (char*)cfg.modes_path;
                    cmd[k++] = "--profile";
                    cmd[k++] = (char*)prof->name;
                    cmd[k++] = "--no-shrink";
                    cmd[k++] = "--jobs";
                    cmd[k++] = "1";
                    cmd[k++] = "--clang";
                    cmd[k++] = (char*)cfg.clang;
                    cmd[k++] = "--gcc";
                    cmd[k++] = (char*)cfg.gcc;
                    cmd[k++] = "--events";
                    cmd[k++] = ev_file;
                    cmd[k] = NULL;
                    bool timed = false;
                    (void)search_exec(cmd, log_file, NULL, slice, &timed);
                    const SearchBatchCtx bctx = {
                        .seed = bseed,
                        .mode = cm > 0 ? calls_modes[cm] : prof->target,
                        .range = range,
                    };
                    const bool got_total = search_consume_events_file(&cfg, &known, events_out, &cands, &stats,
                                                                      "wf_calls", prof->name, "O0+O2", prof->cmd_display[2], ev_file, &bctx, &batch_setup_err);
                    batch_complete = !timed && got_total && !batch_setup_err;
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
                        "--clang", (char*)cfg.clang, "--gcc", (char*)cfg.gcc,
                        "--list", (char*)tf_list, "--seed", seed_s, "--cases", cnt_s, "--jobs", jobs_s,
                        "--max-findings", "0", "--events", ev_file, NULL,
                    };
                    bool timed = false;
                    (void)search_exec(cmd, log_file, NULL, slice, &timed);
                    const SearchBatchCtx bctx = {
                        .seed = bseed,
                        .mode = "tokfuzz",
                        .range = cnt_s,
                        .tokfuzz_list = tf_list,
                    };
                    const bool got_total = search_consume_events_file(&cfg, &known, events_out, &cands, &stats,
                                                                      "wf_tokfuzz", prof->name, "O0+O2", prof->cmd_display[2], ev_file, &bctx, &batch_setup_err);
                    batch_complete = !timed && got_total && !batch_setup_err;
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
                    const SearchBatchCtx bctx = {
                        .seed = bseed,
                        .mode = "csmith",
                        .range = range,
                    };
                    const bool got_total = search_consume_events_file(&cfg, &known, events_out, &cands, &stats,
                                                                      "wf_opt_diff", prof->name, "O0..O3", prof->cmd_display[2], ev_file, &bctx, &batch_setup_err);
                    batch_complete = !timed && got_total && !batch_setup_err;
                }
                else
                {
                    const uint32_t fslice = slice > 20 ? 20 : (cfg.budget < 60 && slice > 4 ? 4 : slice);
                    batch_complete = search_run_fuzz_slice(&cfg, &known, events_out, &cands, &stats, host, work_dir, batch, bseed, fslice);
                }
                stats.batches += 1;
                if (batch_complete)
                {
                    stats.complete_batches += 1;
                }
                else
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
            const double child_cpu_sec = search_children_cpu_sec() - start_cpu;
            const double child_cpu_clean = child_cpu_sec > 0.0 ? child_cpu_sec : 0.0;
            ok = fclose(events_out) == 0 && ok;
            ok = ok && search_write_candidates_tsv(cands_path, &cands);
            SearchBuf run_tsv = { 0 };
            char rbuf[2560];
            snprintf(rbuf, sizeof(rbuf),
                     "revision\t%s\nversion\t%s\nversion_hash\t%s\ntools_hash\t%s\nmodes_hash\t%s\nhost\t%s\nslot\t%u\nattempt\t%u\nseed\t%u\nbudget_sec\t%u\njobs\t%u\n"
                     "discover_sec\t%.2f\nshrink_sec\t%.2f\nwall_sec\t%.2f\ncpu_hours\t%.4f\nchild_cpu_sec\t%.3f\nchild_cpu_hours\t%.6f\n"
                     "effective_tools\t%s\nmissing_tools\t%s\neffective_profiles\t%s\nall_host_profiles\t%u\n"
                     "max_batches\t%u\nbatch_cases\t%u\nscoring_eligible\t%u\n"
                     "batches\t%" PRIu64 "\ncomplete_batches\t%" PRIu64 "\nincomplete_batches\t%" PRIu64 "\nsetup_errors\t%" PRIu64 "\n"
                     "cases_total\t%" PRIu64 "\ncases_compared\t%" PRIu64 "\n"
                     "fuzz_execs\t%" PRIu64 "\nobs_total\t%" PRIu64 "\nknown_gap\t%" PRIu64 "\nknown_fallback\t%" PRIu64 "\n"
                     "known_defect\t%" PRIu64 "\noracle_split\t%" PRIu64 "\nreference_crash\t%" PRIu64 "\n"
                     "new_refused\t%" PRIu64 "\nnew_fallback\t%" PRIu64 "\nnew_reportable_hits\t%" PRIu64 "\n"
                     "bucket_overflow\t%" PRIu64 "\n"
                     "unique_candidates\t%u\nshrunk_candidates\t%" PRIu64 "\n",
                     cfg.revision, search_version_name(cfg.version), vhash, thash, mhash, host, cfg.slot, cfg.attempt, cfg.seed, cfg.budget, cfg.jobs,
                     discover_elapsed, shrink_elapsed, wall_elapsed, (wall_elapsed * (double)cfg.jobs) / 3600.0,
                     child_cpu_clean, child_cpu_clean / 3600.0,
                     effective_tools, missing_tools, effective_profiles, all_host_profiles ? 1 : 0,
                     cfg.max_batches, cfg.batch_cases, scoring_eligible ? 1 : 0,
                     stats.batches, stats.complete_batches, stats.incomplete_batches, stats.setup_errors,
                     stats.cases_total, stats.cases_compared,
                     stats.fuzz_execs, stats.obs_total, stats.known_gap, stats.known_fallback,
                     stats.known_defect, stats.oracle_split, stats.reference_crash,
                     stats.new_refused, stats.new_fallback, stats.new_reportable_hits,
                     stats.bucket_overflow,
                     cands.count, stats.shrunk_count);
            search_buf_puts(&run_tsv, rbuf);
            ok = ok && search_write_file(run_path, search_buf_str(&run_tsv), run_tsv.len);
            SearchBuf sum = { 0 };
            snprintf(rbuf, sizeof(rbuf),
                     "### Search slot %u (%s, attempt %u, seed %u)\n\n"
                     "- Revision: `%s` · Version: `%.12s` · Modes: `%.12s`\n"
                     "- Wall: `%.1fs` (discover `%.1fs`, shrink `%.1fs`), batches: `%" PRIu64 "` (`%" PRIu64 "` complete, `%" PRIu64 "` incomplete, `%" PRIu64 "` setup errors)\n"
                     "- Cases: `%" PRIu64 "` total (`%" PRIu64 "` compared, `%" PRIu64 "` fuzz execs)\n"
                     "- Observations: `%" PRIu64 "` (`%" PRIu64 "` known gap, `%" PRIu64 "` known fallback, `%" PRIu64 "` known defect, "
                     "`%" PRIu64 "` oracle split, `%" PRIu64 "` reference crash, `%" PRIu64 "` unlisted refusal, `%" PRIu64 "` unlisted fallback)\n"
                     "- New reportable candidates: `%u` unique (`%" PRIu64 "` hits, `%" PRIu64 "` shrunk, `%" PRIu64 "` bucket overflow)\n",
                     cfg.slot, host, cfg.attempt, cfg.seed, cfg.revision, vhash, mhash,
                     wall_elapsed, discover_elapsed, shrink_elapsed, stats.batches, stats.complete_batches, stats.incomplete_batches, stats.setup_errors,
                     stats.cases_total, stats.cases_compared, stats.fuzz_execs,
                     stats.obs_total, stats.known_gap, stats.known_fallback, stats.known_defect,
                     stats.oracle_split, stats.reference_crash, stats.new_refused, stats.new_fallback,
                     cands.count, stats.new_reportable_hits, stats.shrunk_count, stats.bucket_overflow);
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
    const char* plan_path;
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

typedef struct SearchPlanSlot SearchPlanSlot;
struct SearchPlanSlot
{
    uint32_t slot;
    uint32_t spare;
    uint32_t seed;
    uint32_t budget;
};

typedef struct SearchPlanMeta SearchPlanMeta;
struct SearchPlanMeta
{
    bool loaded;
    char revision[64];
    char version_hash[65];
    char modes_hash[65];
    uint32_t attempt;
    uint32_t budget;
    uint32_t total_slots;
    SearchPlanSlot slots[BUSTER_SEARCH_MAX_IN_DIRS];
    uint32_t slot_count;
};

typedef struct SearchSlotMeta SearchSlotMeta;
struct SearchSlotMeta
{
    const char* dir;
    bool has_run_tsv;
    bool has_slot;
    bool has_seed;
    bool has_budget;
    bool has_jobs;
    bool has_batches;
    bool has_complete_batches;
    bool has_incomplete_batches;
    bool has_setup_errors;
    bool has_cases_total;
    bool has_cases_compared;
    bool has_child_cpu_hours;
    bool has_max_batches;
    bool has_batch_cases;
    bool has_unique_candidates;
    bool has_shrunk_candidates;
    uint32_t slot;
    uint32_t attempt;
    uint32_t seed;
    uint32_t budget_sec;
    uint32_t jobs;
    uint64_t batches;
    uint64_t complete_batches;
    uint64_t incomplete_batches;
    uint64_t setup_errors;
    uint64_t bucket_overflow;
    uint64_t cases_total;
    uint64_t cases_compared;
    uint64_t unique_candidates;
    uint64_t shrunk_candidates;
    double wall_sec;
    double cpu_hours;
    double child_cpu_sec;
    double child_cpu_hours;
    char version[16];
    char revision[64];
    char version_hash[65];
    char tools_hash[65];
    char modes_hash[65];
    char effective_tools[128];
    char missing_tools[128];
    char effective_profiles[512];
    bool all_host_profiles;
    bool has_all_host_profiles;
    uint32_t max_batches;
    uint32_t batch_cases;
    bool scoring_eligible;
    bool has_scoring_eligible;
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
                const char* cols[18];
                uint32_t c = 0;
                while (c < 18 && rest != NULL)
                {
                    cols[c++] = strsep(&rest, "\t");
                }
                if (c == 18 || c == 14)
                {
                    const bool ext = c == 18;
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
                    char* const bmode = ext ? search_unescape_tsv(cols[14]) : strdup("");
                    char* const brange = ext ? search_unescape_tsv(cols[15]) : strdup("");
                    char* const rcmd = ext ? search_unescape_tsv(cols[16]) : strdup("");
                    char* const prog = search_unescape_tsv(ext ? cols[17] : cols[13]);
                    uint64_t hits = 1;
                    uint64_t bseed = 0;
                    (void)search_parse_u64(cols[1], &hits);
                    if (ext)
                    {
                        (void)search_parse_u64(cols[13], &bseed);
                    }
                    snprintf(item.key, sizeof(item.key), "%s", key);
                    item.hits = hits > 0 ? hits : 1;
                    snprintf(item.tool, sizeof(item.tool), "%s", tool);
                    snprintf(item.kind, sizeof(item.kind), "%s", kind);
                    snprintf(item.cause, sizeof(item.cause), "%s", cause);
                    snprintf(item.profile, sizeof(item.profile), "%s", prof);
                    snprintf(item.profiles_seen, sizeof(item.profiles_seen), "%s", seen);
                    snprintf(item.level, sizeof(item.level), "%s", lv);
                    snprintf(item.mode_cmd, sizeof(item.mode_cmd), "%s", mcmd);
                    item.token = tok;
                    snprintf(item.norm_msg, sizeof(item.norm_msg), "%s", nmsg);
                    snprintf(item.message, sizeof(item.message), "%s", msg);
                    item.shrunk = strcmp(cols[12], "1") == 0;
                    item.batch_seed = (uint32_t)bseed;
                    snprintf(item.batch_mode, sizeof(item.batch_mode), "%s", bmode != NULL ? bmode : "");
                    snprintf(item.batch_range, sizeof(item.batch_range), "%s", brange != NULL ? brange : "");
                    item.replay_cmd = rcmd;
                    item.program = prog;
                    (void)search_cand_upsert(cands, &item, 0, NULL);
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
                    free(bmode);
                    free(brange);
                    free(rcmd);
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

static bool search_read_plan_meta(const char* path, SearchPlanMeta* meta)
{
    memset(meta, 0, sizeof(*meta));
    meta->attempt = 1;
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
            char* const tab = strchr(p, '\t');
            if (tab != NULL)
            {
                *tab = '\0';
                const char* const val = tab + 1;
                uint64_t num = 0;
                if (strcmp(p, "revision") == 0)
                {
                    snprintf(meta->revision, sizeof(meta->revision), "%s", val);
                }
                else if (strcmp(p, "attempt") == 0 && search_parse_u64(val, &num) && num >= 1 && num <= 1000)
                {
                    meta->attempt = (uint32_t)num;
                }
                else if (strcmp(p, "version_hash") == 0)
                {
                    snprintf(meta->version_hash, sizeof(meta->version_hash), "%s", val);
                }
                else if (strcmp(p, "modes_hash") == 0)
                {
                    snprintf(meta->modes_hash, sizeof(meta->modes_hash), "%s", val);
                }
                else if (strcmp(p, "budget") == 0 && search_parse_u64(val, &num) && num <= UINT32_MAX)
                {
                    meta->budget = (uint32_t)num;
                }
                else if (strcmp(p, "total_slots") == 0 && search_parse_u64(val, &num) && num <= BUSTER_SEARCH_MAX_IN_DIRS)
                {
                    meta->total_slots = (uint32_t)num;
                }
                else if (strcmp(p, "slot") == 0 && meta->slot_count < BUSTER_SEARCH_MAX_IN_DIRS)
                {
                    char* rest = (char*)val;
                    const char* const sid = strsep(&rest, "\t");
                    const char* const sp = rest != NULL ? strsep(&rest, "\t") : NULL;
                    const char* const sd = rest != NULL ? strsep(&rest, "\t") : NULL;
                    const char* const bg = rest != NULL ? strsep(&rest, "\t") : NULL;
                    uint64_t v_slot = 0;
                    uint64_t v_spare = 0;
                    uint64_t v_seed = 0;
                    uint64_t v_budget = 0;
                    if (search_parse_u64(sid, &v_slot) && v_slot < 1000 &&
                        search_parse_u64(sp, &v_spare) && v_spare <= 1 &&
                        search_parse_u64(sd, &v_seed) && v_seed >= 1 && v_seed <= BUSTER_SEARCH_SEED_MASK &&
                        search_parse_u64(bg, &v_budget) && v_budget <= UINT32_MAX)
                    {
                        meta->slots[meta->slot_count++] = (SearchPlanSlot){
                            .slot = (uint32_t)v_slot,
                            .spare = (uint32_t)v_spare,
                            .seed = (uint32_t)v_seed,
                            .budget = (uint32_t)v_budget,
                        };
                    }
                }
            }
            if (nl == NULL)
            {
                break;
            }
            p = nl + 1;
        }
        if (meta->total_slots == 0)
        {
            meta->total_slots = meta->slot_count;
        }
        meta->loaded = meta->total_slots > 0 && meta->slot_count == meta->total_slots;
        ok = meta->loaded;
        free(text);
    }
    return ok;
}

static bool search_slot_matches_plan_row(const SearchSlotMeta* m, const SearchPlanMeta* plan, const SearchPlanSlot* ps)
{
    const bool rev_ok = plan->revision[0] == '\0' || strcmp(m->revision, plan->revision) == 0;
    const bool vh_ok = plan->version_hash[0] == '\0' || strcmp(m->version_hash, plan->version_hash) == 0;
    const bool mh_ok = plan->modes_hash[0] == '\0' || strcmp(m->modes_hash, plan->modes_hash) == 0;
    return m->has_run_tsv && m->has_slot && m->slot == ps->slot &&
           m->attempt >= plan->attempt &&
           m->has_seed && m->seed == ps->seed &&
           m->has_budget && m->budget_sec == ps->budget &&
           rev_ok && vh_ok && mh_ok;
}

static bool search_parse_nonneg_double(const char* text, double* out);

static void search_read_slot_meta(const char* dir, SearchSlotMeta* meta)
{
    memset(meta, 0, sizeof(*meta));
    meta->dir = dir;
    meta->attempt = 1;
    char rp[PATH_MAX];
    snprintf(rp, sizeof(rp), "%s/run.tsv", dir);
    char* const text = search_read_file(rp, NULL);
    bool saw_complete = false;
    if (text != NULL)
    {
        meta->has_run_tsv = true;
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
                if (strcmp(p, "revision") == 0)
                {
                    snprintf(meta->revision, sizeof(meta->revision), "%s", val);
                }
                else if (strcmp(p, "version_hash") == 0)
                {
                    snprintf(meta->version_hash, sizeof(meta->version_hash), "%s", val);
                }
                else if (strcmp(p, "tools_hash") == 0)
                {
                    snprintf(meta->tools_hash, sizeof(meta->tools_hash), "%s", val);
                }
                else if (strcmp(p, "modes_hash") == 0)
                {
                    snprintf(meta->modes_hash, sizeof(meta->modes_hash), "%s", val);
                }
                else if (strcmp(p, "slot") == 0 && search_parse_u64(val, &num) && num < 1000)
                {
                    meta->slot = (uint32_t)num;
                    meta->has_slot = true;
                }
                else if (strcmp(p, "attempt") == 0 && search_parse_u64(val, &num) && num >= 1 && num <= 1000)
                {
                    meta->attempt = (uint32_t)num;
                }
                else if (strcmp(p, "seed") == 0 && search_parse_u64(val, &num) && num <= UINT32_MAX)
                {
                    meta->seed = (uint32_t)num;
                    meta->has_seed = true;
                }
                else if (strcmp(p, "budget_sec") == 0 && search_parse_u64(val, &num) && num <= UINT32_MAX)
                {
                    meta->budget_sec = (uint32_t)num;
                    meta->has_budget = true;
                }
                else if (strcmp(p, "jobs") == 0 && search_parse_u64(val, &num) && num >= 1 && num <= BUSTER_SEARCH_MAX_JOBS)
                {
                    meta->jobs = (uint32_t)num;
                    meta->has_jobs = true;
                }
                else if (strcmp(p, "batches") == 0 && search_parse_u64(val, &num))
                {
                    meta->batches = num;
                    meta->has_batches = true;
                }
                else if (strcmp(p, "complete_batches") == 0 && search_parse_u64(val, &num))
                {
                    meta->complete_batches = num;
                    meta->has_complete_batches = true;
                    saw_complete = true;
                }
                else if (strcmp(p, "incomplete_batches") == 0 && search_parse_u64(val, &num))
                {
                    meta->incomplete_batches = num;
                    meta->has_incomplete_batches = true;
                }
                else if (strcmp(p, "setup_errors") == 0 && search_parse_u64(val, &num))
                {
                    meta->setup_errors = num;
                    meta->has_setup_errors = true;
                }
                else if (strcmp(p, "bucket_overflow") == 0 && search_parse_u64(val, &num))
                {
                    meta->bucket_overflow = num;
                }
                else if (strcmp(p, "cases_total") == 0 && search_parse_u64(val, &num))
                {
                    meta->cases_total = num;
                    meta->has_cases_total = true;
                }
                else if (strcmp(p, "cases_compared") == 0 && search_parse_u64(val, &num))
                {
                    meta->cases_compared = num;
                    meta->has_cases_compared = true;
                }
                else if (strcmp(p, "unique_candidates") == 0 && search_parse_u64(val, &num))
                {
                    meta->unique_candidates = num;
                    meta->has_unique_candidates = true;
                }
                else if (strcmp(p, "shrunk_candidates") == 0 && search_parse_u64(val, &num))
                {
                    meta->shrunk_candidates = num;
                    meta->has_shrunk_candidates = true;
                }
                else if (strcmp(p, "wall_sec") == 0)
                {
                    meta->wall_sec = strtod(val, NULL);
                }
                else if (strcmp(p, "cpu_hours") == 0)
                {
                    meta->cpu_hours = strtod(val, NULL);
                }
                else if (strcmp(p, "child_cpu_sec") == 0)
                {
                    meta->child_cpu_sec = strtod(val, NULL);
                }
                else if (strcmp(p, "child_cpu_hours") == 0)
                {
                    double cch = 0.0;
                    if (search_parse_nonneg_double(val, &cch))
                    {
                        meta->child_cpu_hours = cch;
                        meta->has_child_cpu_hours = true;
                    }
                }
                else if (strcmp(p, "version") == 0)
                {
                    snprintf(meta->version, sizeof(meta->version), "%s", val);
                }
                else if (strcmp(p, "effective_tools") == 0)
                {
                    snprintf(meta->effective_tools, sizeof(meta->effective_tools), "%s", val);
                }
                else if (strcmp(p, "missing_tools") == 0)
                {
                    snprintf(meta->missing_tools, sizeof(meta->missing_tools), "%s", val);
                }
                else if (strcmp(p, "effective_profiles") == 0)
                {
                    snprintf(meta->effective_profiles, sizeof(meta->effective_profiles), "%s", val);
                }
                else if (strcmp(p, "all_host_profiles") == 0 && search_parse_u64(val, &num) && num <= 1)
                {
                    meta->all_host_profiles = num == 1;
                    meta->has_all_host_profiles = true;
                }
                else if (strcmp(p, "max_batches") == 0 && search_parse_u64(val, &num) && num <= UINT32_MAX)
                {
                    meta->max_batches = (uint32_t)num;
                    meta->has_max_batches = true;
                }
                else if (strcmp(p, "batch_cases") == 0 && search_parse_u64(val, &num) && num <= UINT32_MAX)
                {
                    meta->batch_cases = (uint32_t)num;
                    meta->has_batch_cases = true;
                }
                else if (strcmp(p, "scoring_eligible") == 0 && search_parse_u64(val, &num) && num <= 1)
                {
                    meta->scoring_eligible = num == 1;
                    meta->has_scoring_eligible = true;
                }
            }
            if (nl == NULL)
            {
                break;
            }
            p = nl + 1;
        }
        if (!saw_complete && meta->batches >= meta->incomplete_batches)
        {
            meta->complete_batches = meta->batches - meta->incomplete_batches;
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
        bool finished = false;
        for (uint32_t page = 1; ok && page <= BUSTER_SEARCH_MAX_PAGES; page += 1)
        {
            char url[512];
            snprintf(url, sizeof(url), "%s/repos/%s/issues?state=open&sort=created&direction=asc&per_page=100&page=%u",
                     cfg->api_base, cfg->repo, page);
            char* body = NULL;
            const int code = search_http_call("GET", url, NULL, tmp_dir, true, &body);
            uint32_t items = 0;
            ok = code == 200 && body != NULL && search_parse_issues_page(body, set, &items);
            free(body);
            if (ok && items < 100)
            {
                finished = true;
                break;
            }
        }
        if (ok && !finished)
        {
            fprintf(stderr, "search report: open-issues pagination hit page limit (%u) without terminating; refusing truncated dedup\n",
                    (unsigned)BUSTER_SEARCH_MAX_PAGES);
            ok = false;
        }
    }
    return ok;
}

static void search_buf_puts_defused(SearchBuf* b, const char* text)
{
    const char* p = text != NULL ? text : "";
    const size_t mlen = strlen(BUSTER_SEARCH_KEY_MARKER);
    while (*p != '\0')
    {
        const char* const hit = strstr(p, BUSTER_SEARCH_KEY_MARKER);
        if (hit == NULL)
        {
            search_buf_puts(b, p);
            break;
        }
        search_buf_append(b, p, (size_t)(hit - p));
        search_buf_puts(b, "<!-- [escaped] buster-search-key: ");
        p = hit + mlen;
    }
}

static uint32_t search_fence_len_for(const char* text, size_t len)
{
    uint32_t max_run = 0;
    uint32_t cur = 0;
    for (size_t i = 0; i < len; i += 1)
    {
        if (text[i] == '`')
        {
            cur += 1;
            if (cur > max_run)
            {
                max_run = cur;
            }
        }
        else
        {
            cur = 0;
        }
    }
    return max_run >= 3 ? max_run + 1 : 3;
}

static void search_build_issue_body(const SearchCandidate* c, const char* revision, const char* vhash, const char* mhash, SearchBuf* body)
{
    char line[768];
    search_buf_puts(body, "## Classification (required)\n\n");
    search_buf_puts(body, "- [x] It concerns the wavefront engine (#4961)\n\n");
    search_buf_puts(body, "## Summary\n\n");
    snprintf(line, sizeof(line), "Hosted version-0 search (#5715, G1) found a new `%s` (`%s`) in `%s`.\n\n", c->kind, c->cause, c->tool);
    search_buf_puts(body, line);
    snprintf(line, sizeof(line),
             "- **Revision:** `%s`\n- **Version hash:** `%s`\n- **Modes hash:** `%s`\n- **Profiles seen:** `%s`\n- **Mode command:** `%s`\n- **Observed hits:** `%" PRIu64 "` (%s)\n",
             revision,
             vhash != NULL && vhash[0] != '\0' ? vhash : "unknown",
             mhash != NULL && mhash[0] != '\0' ? mhash : "unknown",
             c->profiles_seen, c->mode_cmd, c->hits, c->shrunk ? "shrunk" : "unshrunk");
    search_buf_puts(body, line);
    search_buf_puts(body, "- **Token:** `");
    search_buf_puts_defused(body, c->token != NULL ? c->token : "");
    search_buf_puts(body, "`\n");
    if (c->batch_seed > 0)
    {
        snprintf(line, sizeof(line), "- **Batch context:** seed `%u`, mode `%s`, range `%s`\n",
                 c->batch_seed, c->batch_mode[0] != '\0' ? c->batch_mode : "-", c->batch_range[0] != '\0' ? c->batch_range : "-");
        search_buf_puts(body, line);
    }
    search_buf_puts(body, "- **Diagnostic:** `");
    search_buf_puts_defused(body, c->message);
    search_buf_puts(body, "`\n- **Normalized signature:** `");
    search_buf_puts_defused(body, c->norm_msg);
    search_buf_puts(body, "`\n\n");
    if (c->replay_cmd != NULL && c->replay_cmd[0] != '\0')
    {
        const size_t rlen = strlen(c->replay_cmd);
        const uint32_t rfence = search_fence_len_for(c->replay_cmd, rlen);
        search_buf_puts(body, "## Replay\n\n");
        for (uint32_t f = 0; f < rfence; f += 1)
        {
            search_buf_putc(body, '`');
        }
        search_buf_puts(body, "sh\n");
        search_buf_puts_defused(body, c->replay_cmd);
        search_buf_putc(body, '\n');
        for (uint32_t f = 0; f < rfence; f += 1)
        {
            search_buf_putc(body, '`');
        }
        search_buf_puts(body, "\n\n");
    }
    const char* const prog = c->program != NULL ? c->program : "";
    const size_t plen = strlen(prog);
    const size_t show = plen > 16384 ? 16384 : plen;
    const uint32_t fence = search_fence_len_for(prog, show);
    search_buf_puts(body, "## Reproducer\n\n");
    for (uint32_t f = 0; f < fence; f += 1)
    {
        search_buf_putc(body, '`');
    }
    search_buf_puts(body, "c\n");
    char* const snippet = malloc(show + 1);
    if (snippet != NULL)
    {
        memcpy(snippet, prog, show);
        snippet[show] = '\0';
        search_buf_puts_defused(body, snippet);
        free(snippet);
    }
    if (show == 0 || prog[show - 1] != '\n')
    {
        search_buf_putc(body, '\n');
    }
    for (uint32_t f = 0; f < fence; f += 1)
    {
        search_buf_putc(body, '`');
    }
    search_buf_puts(body, "\n\n");
    search_buf_puts(body, BUSTER_SEARCH_KEY_MARKER);
    search_buf_puts(body, c->key);
    search_buf_puts(body, " -->\n");
}

typedef enum SearchPostResult SearchPostResult;
enum SearchPostResult
{
    SEARCH_POST_CREATED = 0,
    SEARCH_POST_REJECTED = 1,
    SEARCH_POST_AMBIGUOUS = 2,
};

static SearchPostResult search_post_issue(const SearchReportCfg* cfg, const SearchCandidate* c, const char* revision, const char* vhash, const char* mhash, const char* tmp_dir, uint64_t* out_number)
{
    SearchBuf title = { 0 };
    SearchBuf body = { 0 };
    SearchBuf payload = { 0 };
    char tbuf[256];
    snprintf(tbuf, sizeof(tbuf), "Search: %s %s (%s): %.100s", c->tool, c->kind, c->cause, c->norm_msg);
    search_buf_puts(&title, tbuf);
    search_build_issue_body(c, revision, vhash, mhash, &body);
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
    SearchPostResult result = SEARCH_POST_REJECTED;
    char* resp = NULL;
    if (!payload.oom && search_write_file(req_path, search_buf_str(&payload), payload.len))
    {
        // Never blindly retry a non-idempotent issue creation POST; reconcile ambiguous outcomes by marker.
        const int code = search_http_call("POST", url, req_path, tmp_dir, false, &resp);
        char html_url[256];
        if (code == 201 && resp != NULL && search_parse_created_issue(resp, out_number, html_url, sizeof(html_url)))
        {
            result = SEARCH_POST_CREATED;
        }
        else if (code >= 400 && code < 500)
        {
            result = SEARCH_POST_REJECTED;
        }
        else
        {
            result = SEARCH_POST_AMBIGUOUS;
        }
    }
    free(resp);
    search_buf_free(&title);
    search_buf_free(&body);
    search_buf_free(&payload);
    return result;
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
            else if (strcmp(k, "--plan") == 0)
            {
                cfg.plan_path = v;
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
                char run_check[PATH_MAX];
                snprintf(scanned[cfg.in_dir_count], PATH_MAX, "%s/%s", cfg.in_root, ent->d_name);
                snprintf(cand_check, sizeof(cand_check), "%s/candidates.tsv", scanned[cfg.in_dir_count]);
                snprintf(run_check, sizeof(run_check), "%s/run.tsv", scanned[cfg.in_dir_count]);
                if (access(cand_check, R_OK) == 0 || access(run_check, R_OK) == 0)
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
    SearchPlanMeta plan = { 0 };
    if (ok && cfg.plan_path != NULL)
    {
        ok = search_read_plan_meta(cfg.plan_path, &plan);
    }
    ok = ok && cfg.out_dir != NULL && search_mkdir_p(cfg.out_dir) && search_load_known(cfg.known_path, &known);
    if (ok)
    {
        // When --plan is supplied, accept only slot artifacts matching a planned row's
        // (slot, seed, budget, revision, version_hash, modes_hash), picking the highest attempt
        // among matching artifacts so partial reruns reuse identical planned work while changed-plan
        // reruns reject stale attempts.
        SearchSlotMeta selected[BUSTER_SEARCH_MAX_IN_DIRS];
        uint32_t sel_count = 0;
        uint32_t ignored_stale_slots = 0;
        if (plan.loaded)
        {
            bool has_match[BUSTER_SEARCH_MAX_IN_DIRS] = { 0 };
            SearchSlotMeta matched[BUSTER_SEARCH_MAX_IN_DIRS];
            memset(matched, 0, sizeof(matched));
            for (uint32_t d = 0; d < cfg.in_dir_count; d += 1)
            {
                SearchSlotMeta m;
                search_read_slot_meta(cfg.in_dirs[d], &m);
                int plan_idx = -1;
                for (uint32_t pi = 0; pi < plan.slot_count && plan_idx < 0; pi += 1)
                {
                    if (search_slot_matches_plan_row(&m, &plan, &plan.slots[pi]))
                    {
                        plan_idx = (int)pi;
                    }
                }
                if (plan_idx >= 0)
                {
                    if (!has_match[plan_idx] || m.attempt >= matched[plan_idx].attempt)
                    {
                        matched[plan_idx] = m;
                        has_match[plan_idx] = true;
                    }
                }
                else
                {
                    ignored_stale_slots += 1;
                }
            }
            for (uint32_t pi = 0; pi < plan.slot_count; pi += 1)
            {
                if (has_match[pi] && sel_count < BUSTER_SEARCH_MAX_IN_DIRS)
                {
                    selected[sel_count++] = matched[pi];
                }
            }
        }
        else
        {
            for (uint32_t d = 0; d < cfg.in_dir_count; d += 1)
            {
                SearchSlotMeta m;
                search_read_slot_meta(cfg.in_dirs[d], &m);
                int existing = -1;
                if (m.has_slot)
                {
                    for (uint32_t s = 0; s < sel_count && existing < 0; s += 1)
                    {
                        if (selected[s].has_slot && selected[s].slot == m.slot)
                        {
                            existing = (int)s;
                        }
                    }
                }
                if (existing >= 0)
                {
                    if (m.attempt >= selected[existing].attempt)
                    {
                        selected[existing] = m;
                    }
                }
                else if (sel_count < BUSTER_SEARCH_MAX_IN_DIRS)
                {
                    selected[sel_count++] = m;
                }
            }
        }
        SearchCandList cands = { 0 };
        SearchOpenSet open_set = { 0 };
        char revision[64] = { 0 };
        char vhash[65] = { 0 };
        char mhash[65] = { 0 };
        uint64_t total_cases = 0;
        uint64_t total_compared = 0;
        uint64_t total_complete_batches = 0;
        uint64_t total_incomplete_batches = 0;
        uint64_t total_setup_errors = 0;
        uint64_t total_bucket_overflow = 0;
        uint32_t partial_slots = 0;
        uint32_t empty_slots = 0;
        double total_cpu_hours = 0.0;
        if (cfg.revision != NULL)
        {
            snprintf(revision, sizeof(revision), "%s", cfg.revision);
        }
        else if (plan.loaded && plan.revision[0] != '\0')
        {
            snprintf(revision, sizeof(revision), "%s", plan.revision);
        }
        if (plan.loaded)
        {
            snprintf(vhash, sizeof(vhash), "%s", plan.version_hash);
            snprintf(mhash, sizeof(mhash), "%s", plan.modes_hash);
        }
        for (uint32_t s = 0; ok && s < sel_count; s += 1)
        {
            const SearchSlotMeta* const m = &selected[s];
            if (revision[0] == '\0' && m->revision[0] != '\0')
            {
                snprintf(revision, sizeof(revision), "%s", m->revision);
            }
            if (vhash[0] == '\0' && m->version_hash[0] != '\0')
            {
                snprintf(vhash, sizeof(vhash), "%s", m->version_hash);
            }
            if (mhash[0] == '\0' && m->modes_hash[0] != '\0')
            {
                snprintf(mhash, sizeof(mhash), "%s", m->modes_hash);
            }
            total_cases += m->cases_total;
            total_compared += m->cases_compared;
            total_complete_batches += m->complete_batches;
            total_incomplete_batches += m->incomplete_batches;
            total_setup_errors += m->setup_errors;
            total_bucket_overflow += m->bucket_overflow;
            total_cpu_hours += m->cpu_hours;
            if (!m->has_run_tsv || m->complete_batches == 0)
            {
                empty_slots += 1;
            }
            if (m->incomplete_batches > 0 || m->setup_errors > 0)
            {
                partial_slots += 1;
            }
            char cp[PATH_MAX];
            snprintf(cp, sizeof(cp), "%s/candidates.tsv", m->dir);
            if (access(cp, R_OK) == 0)
            {
                ok = search_load_candidates_tsv(cp, &cands);
            }
            else if (m->incomplete_batches == 0 && m->setup_errors == 0)
            {
                partial_slots += 1;
            }
        }
        const uint32_t expected_slots = plan.loaded ? plan.total_slots : sel_count;
        const uint32_t missing_slots = plan.loaded && plan.total_slots > sel_count ? plan.total_slots - sel_count : 0;
        const char* const run_status = (missing_slots > 0 || empty_slots > 0 || sel_count == 0) ? "incomplete"
                                       : (partial_slots > 0 || total_incomplete_batches > 0 || total_setup_errors > 0) ? "partial"
                                       : "complete";
        if (revision[0] == '\0')
        {
            snprintf(revision, sizeof(revision), "%s", getenv("GITHUB_SHA") != NULL ? getenv("GITHUB_SHA") : "unknown");
        }
        char tmp_dir[PATH_MAX];
        snprintf(tmp_dir, sizeof(tmp_dir), "%s/http", cfg.out_dir);
        ok = ok && search_mkdir_p(tmp_dir) && search_fetch_open_issues(&cfg, tmp_dir, &open_set);
        SearchBuf report = { 0 };
        SearchBuf summary = { 0 };
        char meta_hdr[640];
        snprintf(meta_hdr, sizeof(meta_hdr),
                 "# run_status\t%s\n# expected_slots\t%u\n# received_slots\t%u\n# missing_slots\t%u\n"
                 "# ignored_stale_slots\t%u\n# partial_slots\t%u\n# empty_slots\t%u\n"
                 "# complete_batches\t%" PRIu64 "\n# incomplete_batches\t%" PRIu64 "\n# bucket_overflow\t%" PRIu64 "\n"
                 "# version_hash\t%s\n# modes_hash\t%s\n",
                 run_status, expected_slots, sel_count, missing_slots, ignored_stale_slots, partial_slots, empty_slots,
                 total_complete_batches, total_incomplete_batches, total_bucket_overflow,
                 vhash[0] != '\0' ? vhash : "unknown", mhash[0] != '\0' ? mhash : "unknown");
        search_buf_puts(&report, meta_hdr);
        search_buf_puts(&report, "# key\taction\tissue\thits\ttool\tkind\tcause\tprofiles\ttoken\tnorm_msg\n");
        uint32_t opened = 0;
        uint32_t already_open = 0;
        uint32_t known_filtered = 0;
        uint32_t would_open = 0;
        uint32_t capped = 0;
        uint32_t unresolved = 0;
        uint32_t post_errors = 0;
        for (uint32_t k = 0; ok && k < cands.count; k += 1)
        {
            const SearchCandidate* const c = &cands.items[k];
            const SearchKnownRule* const kr_norm = search_match_known(&known, c->tool, c->kind, c->cause, c->norm_msg);
            const SearchKnownRule* const kr = kr_norm != NULL ? kr_norm : search_match_known(&known, c->tool, c->kind, c->cause, c->message);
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
                    const SearchPostResult pr = search_post_issue(&cfg, c, revision, vhash, mhash, tmp_dir, &created);
                    if (pr == SEARCH_POST_CREATED)
                    {
                        (void)search_open_set_add(&open_set, c->key, created);
                        snprintf(issue_col, sizeof(issue_col), "#%" PRIu64, created);
                        opened += 1;
                    }
                    else if (pr == SEARCH_POST_AMBIGUOUS)
                    {
                        // Reconcile lost-response / 5xx POST by refreshing open issues and checking the marker.
                        SearchOpenSet refreshed = { 0 };
                        const bool got_refresh = search_fetch_open_issues(&cfg, tmp_dir, &refreshed);
                        const uint64_t found = got_refresh ? search_open_set_find(&refreshed, c->key) : 0;
                        if (found > 0)
                        {
                            (void)search_open_set_add(&open_set, c->key, found);
                            snprintf(issue_col, sizeof(issue_col), "#%" PRIu64, found);
                            opened += 1;
                        }
                        else
                        {
                            action = "unresolved";
                            unresolved += 1;
                            post_errors += 1;
                        }
                        search_open_set_free(&refreshed);
                    }
                    else
                    {
                        action = "post_failed";
                        post_errors += 1;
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
            search_buf_append_tsv(&report, c->token != NULL ? c->token : "");
            search_buf_putc(&report, '\t');
            search_buf_append_tsv(&report, c->norm_msg);
            search_buf_putc(&report, '\n');
        }
        char sbuf[1536];
        snprintf(sbuf, sizeof(sbuf),
                 "## Hosted search report (version 0, #5715 G1)\n\n"
                 "- **Run status:** `%s` · **Revision:** `%s` · **Version:** `%.12s` · **Modes:** `%.12s`\n"
                 "- **Slots:** `%u/%u` received (`%u` missing, `%u` stale ignored, `%u` partial, `%u` empty) · **Batches:** `%" PRIu64 "` complete, `%" PRIu64 "` incomplete, `%" PRIu64 "` setup errors\n"
                 "- **Cases:** `%" PRIu64 "` total (`%" PRIu64 "` compared) · **CPU hours:** `%.3f` · **Bucket overflow:** `%" PRIu64 "`\n"
                 "- **Unique candidates:** `%u` (`%u` opened, `%u` already open, `%u` known, `%u` would open, `%u` capped, `%u` unresolved, `%u` post failed)\n",
                 run_status, revision, vhash[0] != '\0' ? vhash : "unknown", mhash[0] != '\0' ? mhash : "unknown",
                 sel_count, expected_slots, missing_slots, ignored_stale_slots, partial_slots, empty_slots,
                 total_complete_batches, total_incomplete_batches, total_setup_errors,
                 total_cases, total_compared, total_cpu_hours, total_bucket_overflow,
                 cands.count, opened, already_open, known_filtered, would_open, capped, unresolved, post_errors - unresolved);
        search_buf_puts(&summary, sbuf);
        char rep_path[PATH_MAX];
        char sum_path[PATH_MAX];
        snprintf(rep_path, sizeof(rep_path), "%s/report.tsv", cfg.out_dir);
        snprintf(sum_path, sizeof(sum_path), "%s/summary.md", cfg.out_dir);
        ok = ok && search_write_file(rep_path, search_buf_str(&report), report.len);
        ok = ok && search_write_file(sum_path, search_buf_str(&summary), summary.len);
        ok = ok && post_errors == 0;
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
        w.low = k == 0 ? 0.0 : (center - margin < 0.0 ? 0.0 : center - margin);
        w.high = k == n ? 1.0 : (center + margin > 1.0 ? 1.0 : center + margin);
    }
    return w;
}

typedef struct SearchNewcombe SearchNewcombe;
struct SearchNewcombe
{
    double diff;
    double low;
    double high;
};

// Newcombe's hybrid score interval for paired proportions (Statistics in Medicine 17, 1998,
// pp. 2635-2650, method 10), computing new_rate - old_rate at 95% confidence.
static SearchNewcombe search_newcombe_paired_95(uint64_t both, uint64_t only_old, uint64_t only_new, uint64_t neither)
{
    SearchNewcombe r = {
        .diff = 0.0,
        .low = 0.0,
        .high = 0.0,
    };
    const uint64_t n_u = both + only_old + only_new + neither;
    if (n_u > 0)
    {
        const double a = (double)both;
        const double b = (double)only_new;
        const double c = (double)only_old;
        const double d = (double)neither;
        const double n = (double)n_u;
        const SearchWilson w1 = search_wilson_95(both + only_new, n_u);
        const SearchWilson w2 = search_wilson_95(both + only_old, n_u);
        const double p1 = w1.rate;
        const double p2 = w2.rate;
        const double product = (a + b) * (c + d) * (a + c) * (b + d);
        double phi = 0.0;
        if (product > 0.0)
        {
            const double cross = a * d - b * c;
            const double corrected = cross > n * 0.5 ? cross - n * 0.5 : (cross >= 0.0 ? 0.0 : cross);
            phi = corrected / sqrt(product);
        }
        const double d1_lo = p1 - w1.low;
        const double d2_hi = w2.high - p2;
        const double d1_hi = w1.high - p1;
        const double d2_lo = p2 - w2.low;
        const double var_lo = d1_lo * d1_lo - 2.0 * phi * d1_lo * d2_hi + d2_hi * d2_hi;
        const double var_hi = d1_hi * d1_hi - 2.0 * phi * d1_hi * d2_lo + d2_lo * d2_lo;
        const double lo = (p1 - p2) - sqrt(var_lo > 0.0 ? var_lo : 0.0);
        const double hi = (p1 - p2) + sqrt(var_hi > 0.0 ? var_hi : 0.0);
        r.diff = p1 - p2;
        r.low = lo < -1.0 ? -1.0 : lo;
        r.high = hi > 1.0 ? 1.0 : hi;
    }
    return r;
}

typedef struct SearchPopStats SearchPopStats;
struct SearchPopStats
{
    uint64_t exposed_judged;
    uint64_t detected;
    uint64_t unexposed;
    uint64_t unjudged;
    uint64_t within_1h;
    uint64_t within_6h;
    uint64_t within_24h;
    uint64_t within_72h;
    double* lags;
    double* cpus;
    uint32_t lag_count;
    uint32_t lag_cap;
};

static bool search_pop_push_lag(SearchPopStats* ps, double lag_h, double cpu_h)
{
    bool ok = true;
    if (ps->lag_count == ps->lag_cap)
    {
        const uint32_t next = ps->lag_cap == 0 ? 64 : ps->lag_cap * 2;
        double* const nl = realloc(ps->lags, (size_t)next * sizeof(double));
        double* const nc = nl != NULL ? realloc(ps->cpus, (size_t)next * sizeof(double)) : NULL;
        if (nl != NULL)
        {
            ps->lags = nl;
        }
        if (nc != NULL)
        {
            ps->cpus = nc;
        }
        ok = nl != NULL && nc != NULL;
        if (ok)
        {
            ps->lag_cap = next;
        }
    }
    if (ok)
    {
        ps->lags[ps->lag_count] = lag_h;
        ps->cpus[ps->lag_count] = cpu_h;
        ps->lag_count += 1;
    }
    return ok;
}

static bool search_parse_nonneg_double(const char* text, double* out)
{
    char* end = NULL;
    errno = 0;
    const bool has_start = text != NULL && text[0] != '\0' && text[0] != ' ' && text[0] != '\t';
    const double val = has_start ? strtod(text, &end) : 0.0;
    const bool ok = has_start && end != text && *end == '\0' && errno == 0 && isfinite(val) && val >= 0.0;
    if (ok)
    {
        *out = val;
    }
    return ok;
}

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
                ok = c == 9 && rest == NULL;
                if (ok)
                {
                    int pidx = strcmp(cols[1], "stopped") == 0 ? 0 : strcmp(cols[1], "introduced") == 0 ? 1 : strcmp(cols[1], "older") == 0 ? 2 : -1;
                    uint64_t exposed = 0;
                    uint64_t detected = 0;
                    uint64_t t_intro = 0;
                    uint64_t t_det = 0;
                    uint64_t judged = 0;
                    double cpu_h = 0.0;
                    ok = pidx >= 0 &&
                         cols[0][0] != '\0' &&
                         search_parse_u64(cols[2], &exposed) && exposed <= 1 &&
                         search_parse_u64(cols[3], &detected) && detected <= 1 &&
                         search_parse_u64(cols[4], &t_intro) &&
                         search_parse_u64(cols[5], &t_det) &&
                         search_parse_nonneg_double(cols[6], &cpu_h) &&
                         search_parse_u64(cols[7], &judged) && judged <= 1 &&
                         !(detected == 1 && (exposed == 0 || judged == 0)) &&
                         !(detected == 1 && t_det < t_intro);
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
                                const double lag_h = (double)(t_det - t_intro) / 3600.0;
                                ps->within_1h += lag_h <= 1.0 ? 1 : 0;
                                ps->within_6h += lag_h <= 6.0 ? 1 : 0;
                                ps->within_24h += lag_h <= 24.0 ? 1 : 0;
                                ps->within_72h += lag_h <= 72.0 ? 1 : 0;
                                ok = search_pop_push_lag(ps, lag_h, cpu_h);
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
            search_buf_puts(&out, "population\texposed_judged\tdetected\tmissed\trate\twilson95_lo\twilson95_hi\tunexposed\tunjudged\tmedian_lag_h\tmedian_cpu_h\twithin_1h\twithin_6h\twithin_24h\twithin_72h\n");
            for (uint32_t i = 0; i < 3; i += 1)
            {
                SearchPopStats* const ps = &pops[i];
                const SearchWilson w = search_wilson_95(ps->detected, ps->exposed_judged);
                const double med_lag = search_median_double(ps->lags, ps->lag_count);
                const double med_cpu = search_median_double(ps->cpus, ps->lag_count);
                const double denom = ps->exposed_judged > 0 ? (double)ps->exposed_judged : 1.0;
                char row[320];
                snprintf(row, sizeof(row), "%s\t%" PRIu64 "\t%" PRIu64 "\t%" PRIu64 "\t%.4f\t%.4f\t%.4f\t%" PRIu64 "\t%" PRIu64 "\t%.2f\t%.2f\t%.4f\t%.4f\t%.4f\t%.4f\n",
                         pop_names[i], ps->exposed_judged, ps->detected, ps->exposed_judged - ps->detected,
                         w.rate, w.low, w.high, ps->unexposed, ps->unjudged, med_lag, med_cpu,
                         ps->exposed_judged > 0 ? (double)ps->within_1h / denom : 0.0,
                         ps->exposed_judged > 0 ? (double)ps->within_6h / denom : 0.0,
                         ps->exposed_judged > 0 ? (double)ps->within_24h / denom : 0.0,
                         ps->exposed_judged > 0 ? (double)ps->within_72h / denom : 0.0);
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
        for (uint32_t i = 0; i < 3; i += 1)
        {
            free(pops[i].lags);
            free(pops[i].cpus);
        }
        free(text);
    }
    return ok ? 0 : 1;
}

// ---------------------------------------------------------------------------
// 8b. Subcommands: version-hash, tool-record, compare-plan, compare-run, compare (#5715 G2)
// ---------------------------------------------------------------------------

static uint32_t search_derive_compare_seed(
    const char* cohort_id,
    const char* revision,
    uint32_t snapshot_index,
    uint64_t run_id,
    uint32_t attempt,
    uint32_t job_index,
    const char* version_hash,
    uint32_t salt)
{
    char input[384];
    char hex[65] = { 0 };
    snprintf(input, sizeof(input), "buster-compare-seed:%s:%s:%u:%" PRIu64 ":%u:%u:%s:%u",
             cohort_id != NULL ? cohort_id : "cohort",
             revision != NULL ? revision : "main",
             snapshot_index, run_id, attempt, job_index,
             version_hash != NULL ? version_hash : "", salt);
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

static int search_cmd_version_hash(int argc, char** argv)
{
    SearchVersion version = SEARCH_VERSION_V0;
    const char* version_root = ".";
    const char* known_path = "src/samples/compiler/search/known.tsv";
    const char* modes_path = "src/samples/compiler/search/modes.tsv";
    bool ok = true;
    for (int i = 2; ok && i < argc; i += 2)
    {
        const char* const k = argv[i];
        const char* const v = i + 1 < argc ? argv[i + 1] : NULL;
        ok = v != NULL;
        if (!ok)
        {
            fprintf(stderr, "search version-hash: missing value for %s\n", k);
        }
        else if (strcmp(k, "--version") == 0)
        {
            ok = search_parse_version(v, &version);
        }
        else if (strcmp(k, "--version-root") == 0)
        {
            version_root = v;
        }
        else if (strcmp(k, "--known") == 0)
        {
            known_path = v;
        }
        else if (strcmp(k, "--modes") == 0)
        {
            modes_path = v;
        }
        else
        {
            fprintf(stderr, "search version-hash: unknown option %s\n", k);
            ok = false;
        }
    }
    SearchModes modes;
    SearchKnown known;
    char vhash[65] = { 0 };
    char mhash[65] = { 0 };
    ok = ok &&
         search_load_modes(modes_path, &modes) &&
         search_load_known(known_path, &known) &&
         search_version_hash_for(version, version_root, known_path, vhash) &&
         search_modes_hash(modes_path, mhash);
    if (ok)
    {
        printf("version\t%s\nversion_hash\t%s\nmodes_hash\t%s\n",
               search_version_name(version), vhash, mhash);
    }
    return ok ? 0 : 1;
}

static int search_cmd_tool_record(int argc, char** argv)
{
    SearchVersion version = SEARCH_VERSION_V0;
    const char* version_root = ".";
    const char* known_path = "src/samples/compiler/search/known.tsv";
    const char* search_bin = NULL;
    const char* wf_gen = "build/wf_gen";
    const char* wf_calls = "build/wf_calls";
    const char* wf_tokfuzz = "build/wf_tokfuzz";
    const char* wf_opt_diff = "build/wf_opt_diff";
    const char* out_path = NULL;
    bool ok = true;
    for (int i = 2; ok && i < argc; i += 2)
    {
        const char* const k = argv[i];
        const char* const v = i + 1 < argc ? argv[i + 1] : NULL;
        ok = v != NULL;
        if (!ok)
        {
            fprintf(stderr, "search tool-record: missing value for %s\n", k);
        }
        else if (strcmp(k, "--version") == 0)
        {
            ok = search_parse_version(v, &version);
        }
        else if (strcmp(k, "--version-root") == 0)
        {
            version_root = v;
        }
        else if (strcmp(k, "--known") == 0)
        {
            known_path = v;
        }
        else if (strcmp(k, "--search") == 0)
        {
            search_bin = v;
        }
        else if (strcmp(k, "--wf-gen") == 0)
        {
            wf_gen = v;
        }
        else if (strcmp(k, "--wf-calls") == 0)
        {
            wf_calls = v;
        }
        else if (strcmp(k, "--wf-tokfuzz") == 0)
        {
            wf_tokfuzz = v;
        }
        else if (strcmp(k, "--wf-opt-diff") == 0)
        {
            wf_opt_diff = v;
        }
        else if (strcmp(k, "--out") == 0)
        {
            out_path = v;
        }
        else
        {
            fprintf(stderr, "search tool-record: unknown option %s\n", k);
            ok = false;
        }
    }
    SearchKnown known;
    SearchToolRecord rec = {
        .version = version,
    };
    char self_bin[PATH_MAX] = { 0 };
    char r_search[PATH_MAX] = { 0 };
    char r_gen[PATH_MAX] = { 0 };
    char r_calls[PATH_MAX] = { 0 };
    char r_tokfuzz[PATH_MAX] = { 0 };
    char r_opt_diff[PATH_MAX] = { 0 };
    if (ok && search_bin == NULL)
    {
        ok = search_self_exe_path(argv[0], self_bin);
        search_bin = self_bin;
    }
    ok = ok &&
         search_load_known(known_path, &known) &&
         search_version_hash_for(version, version_root, known_path, rec.version_hash) &&
         search_sha256_file_hex(known_path, rec.known_sha256) &&
         search_resolve_exec_path(search_bin, r_search) && search_sha256_file_hex(r_search, rec.search_sha256) &&
         search_resolve_exec_path(wf_gen, r_gen) && search_sha256_file_hex(r_gen, rec.wf_gen_sha256) &&
         search_resolve_exec_path(wf_calls, r_calls) && search_sha256_file_hex(r_calls, rec.wf_calls_sha256) &&
         search_resolve_exec_path(wf_tokfuzz, r_tokfuzz) && search_sha256_file_hex(r_tokfuzz, rec.wf_tokfuzz_sha256) &&
         search_resolve_exec_path(wf_opt_diff, r_opt_diff) && search_sha256_file_hex(r_opt_diff, rec.wf_opt_diff_sha256) &&
         search_compute_tools_hash(&rec, rec.tools_hash);
    if (ok)
    {
        char buf[1024];
        const int n = snprintf(buf, sizeof(buf),
                               "version\t%s\n"
                               "version_hash\t%s\n"
                               "known_sha256\t%s\n"
                               "search_sha256\t%s\n"
                               "wf_gen_sha256\t%s\n"
                               "wf_calls_sha256\t%s\n"
                               "wf_tokfuzz_sha256\t%s\n"
                               "wf_opt_diff_sha256\t%s\n"
                               "tools_hash\t%s\n",
                               search_version_name(rec.version), rec.version_hash, rec.known_sha256,
                               rec.search_sha256, rec.wf_gen_sha256, rec.wf_calls_sha256,
                               rec.wf_tokfuzz_sha256, rec.wf_opt_diff_sha256, rec.tools_hash);
        ok = n > 0 && (size_t)n < sizeof(buf);
        if (ok && out_path != NULL)
        {
            ok = search_write_file(out_path, buf, (size_t)n);
        }
        else if (ok)
        {
            fputs(buf, stdout);
        }
    }
    return ok ? 0 : 1;
}

typedef struct SearchComparePlanCfg SearchComparePlanCfg;
struct SearchComparePlanCfg
{
    const char* cohort_id;
    const char* revision;
    uint32_t snapshot_index;
    uint64_t run_id;
    uint32_t attempt;
    uint32_t jobs_per_snapshot;
    uint32_t job_budget;
    uint32_t cpus;
    SearchVersion old_version;
    SearchVersion new_version;
    const char* old_version_root;
    const char* new_version_root;
    bool has_old_version_root;
    bool has_new_version_root;
    const char* old_known_path;
    const char* new_known_path;
    const char* old_tools_record;
    const char* new_tools_record;
    const char* modes_path;
    uint32_t fixed_seed;
    const char* out_tsv;
    const char* out_matrix;
};

static int search_cmd_compare_plan(int argc, char** argv)
{
    SearchComparePlanCfg cfg = {
        .revision = getenv("GITHUB_SHA") != NULL ? getenv("GITHUB_SHA") : "unknown",
        .run_id = 1,
        .attempt = 1,
        .jobs_per_snapshot = 12,
        .job_budget = 1800,
        .cpus = 4,
        .old_version = SEARCH_VERSION_V0,
        .new_version = SEARCH_VERSION_V1,
        .old_version_root = ".",
        .new_version_root = ".",
        .old_known_path = "src/samples/compiler/search/known.tsv",
        .new_known_path = "src/samples/compiler/search/known.tsv",
        .modes_path = "src/samples/compiler/search/modes.tsv",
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
            fprintf(stderr, "search compare-plan: missing value for %s\n", k);
        }
        else if (strcmp(k, "--cohort-id") == 0)
        {
            ok = search_is_simple_token(v);
            cfg.cohort_id = v;
        }
        else if (strcmp(k, "--revision") == 0)
        {
            ok = search_is_simple_token(v);
            cfg.revision = v;
        }
        else if (strcmp(k, "--snapshot-index") == 0)
        {
            ok = search_parse_u64(v, &num) && num <= 10000;
            cfg.snapshot_index = (uint32_t)num;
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
        else if (strcmp(k, "--jobs-per-snapshot") == 0)
        {
            ok = search_parse_u64(v, &num) && num >= 2 && num <= 48 && (num % 2) == 0;
            cfg.jobs_per_snapshot = (uint32_t)num;
        }
        else if (strcmp(k, "--job-budget") == 0)
        {
            ok = search_parse_u64(v, &num) && num >= 4 && num <= 7200 && (num % 2) == 0;
            cfg.job_budget = (uint32_t)num;
        }
        else if (strcmp(k, "--cpus") == 0)
        {
            ok = search_parse_u64(v, &num) && num >= 1 && num <= BUSTER_SEARCH_MAX_JOBS;
            cfg.cpus = (uint32_t)num;
        }
        else if (strcmp(k, "--old-version") == 0)
        {
            ok = search_parse_version(v, &cfg.old_version);
        }
        else if (strcmp(k, "--new-version") == 0)
        {
            ok = search_parse_version(v, &cfg.new_version);
        }
        else if (strcmp(k, "--old-version-root") == 0)
        {
            cfg.old_version_root = v;
            cfg.has_old_version_root = true;
        }
        else if (strcmp(k, "--new-version-root") == 0)
        {
            cfg.new_version_root = v;
            cfg.has_new_version_root = true;
        }
        else if (strcmp(k, "--old-known") == 0)
        {
            cfg.old_known_path = v;
        }
        else if (strcmp(k, "--new-known") == 0)
        {
            cfg.new_known_path = v;
        }
        else if (strcmp(k, "--old-tools-record") == 0)
        {
            cfg.old_tools_record = v;
        }
        else if (strcmp(k, "--new-tools-record") == 0)
        {
            cfg.new_tools_record = v;
        }
        else if (strcmp(k, "--modes") == 0)
        {
            cfg.modes_path = v;
        }
        else if (strcmp(k, "--seed") == 0)
        {
            ok = search_parse_seed(v, &cfg.fixed_seed);
        }
        else if (strcmp(k, "--out-tsv") == 0)
        {
            cfg.out_tsv = v;
        }
        else if (strcmp(k, "--out-matrix") == 0)
        {
            cfg.out_matrix = v;
        }
        else
        {
            fprintf(stderr, "search compare-plan: unknown option %s\n", k);
            ok = false;
        }
    }
    ok = ok && cfg.cohort_id != NULL && cfg.cohort_id[0] != '\0' &&
         ((cfg.old_tools_record == NULL) == (cfg.new_tools_record == NULL));
    SearchModes modes;
    SearchKnown old_known;
    SearchKnown new_known;
    SearchToolRecord old_rec = { 0 };
    SearchToolRecord new_rec = { 0 };
    char old_vhash[65] = { 0 };
    char new_vhash[65] = { 0 };
    char old_thash[65] = "none";
    char new_thash[65] = "none";
    char mhash[65] = { 0 };
    ok = ok &&
         search_load_modes(cfg.modes_path, &modes) &&
         search_load_known(cfg.old_known_path, &old_known) &&
         search_load_known(cfg.new_known_path, &new_known) &&
         search_modes_hash(cfg.modes_path, mhash);
    if (ok && cfg.old_tools_record != NULL)
    {
        char old_ksha[65] = { 0 };
        char new_ksha[65] = { 0 };
        ok = search_load_tool_record(cfg.old_tools_record, &old_rec) &&
             search_load_tool_record(cfg.new_tools_record, &new_rec) &&
             old_rec.version == cfg.old_version &&
             new_rec.version == cfg.new_version &&
             search_sha256_file_hex(cfg.old_known_path, old_ksha) &&
             search_sha256_file_hex(cfg.new_known_path, new_ksha) &&
             strcmp(old_ksha, old_rec.known_sha256) == 0 &&
             strcmp(new_ksha, new_rec.known_sha256) == 0;
        if (ok && cfg.has_old_version_root)
        {
            char chk[65] = { 0 };
            ok = search_version_hash_for(cfg.old_version, cfg.old_version_root, cfg.old_known_path, chk) &&
                 strcmp(chk, old_rec.version_hash) == 0;
        }
        if (ok && cfg.has_new_version_root)
        {
            char chk[65] = { 0 };
            ok = search_version_hash_for(cfg.new_version, cfg.new_version_root, cfg.new_known_path, chk) &&
                 strcmp(chk, new_rec.version_hash) == 0;
        }
        if (ok)
        {
            snprintf(old_vhash, sizeof(old_vhash), "%s", old_rec.version_hash);
            snprintf(new_vhash, sizeof(new_vhash), "%s", new_rec.version_hash);
            snprintf(old_thash, sizeof(old_thash), "%s", old_rec.tools_hash);
            snprintf(new_thash, sizeof(new_thash), "%s", new_rec.tools_hash);
        }
    }
    else if (ok)
    {
        ok = search_version_hash_for(cfg.old_version, cfg.old_version_root, cfg.old_known_path, old_vhash) &&
             search_version_hash_for(cfg.new_version, cfg.new_version_root, cfg.new_known_path, new_vhash);
    }
    if (ok && strcmp(old_vhash, new_vhash) == 0)
    {
        fprintf(stderr, "search compare-plan: old and new version hashes are identical (%s)\n", old_vhash);
        ok = false;
    }
    if (ok && cfg.old_tools_record != NULL && strcmp(old_thash, new_thash) == 0)
    {
        fprintf(stderr, "search compare-plan: old and new tools hashes are identical (%s)\n", old_thash);
        ok = false;
    }
    if (ok)
    {
        const uint32_t half_budget = cfg.job_budget / 2;
        const uint32_t discover_each = half_budget >= 10 ? (half_budget * 9) / 10 : (half_budget > 1 ? half_budget - 1 : 1);
        const uint32_t shrink_each = half_budget - discover_each;
        const uint32_t snapshot_wall_each = cfg.jobs_per_snapshot * half_budget;
        const double snapshot_cpu_each = ((double)snapshot_wall_each * (double)cfg.cpus) / 3600.0;
        const double snapshot_discover_cpu_each = ((double)cfg.jobs_per_snapshot * (double)discover_each * (double)cfg.cpus) / 3600.0;
        const double snapshot_shrink_cpu_each = ((double)cfg.jobs_per_snapshot * (double)shrink_each * (double)cfg.cpus) / 3600.0;
        SearchBuf tsv = { 0 };
        SearchBuf matrix = { 0 };
        char hdr[1792];
        snprintf(hdr, sizeof(hdr),
                 "cohort_id\t%s\nrevision\t%s\nsnapshot_index\t%u\nrun_id\t%" PRIu64 "\nattempt\t%u\n"
                 "old_version\t%s\nold_version_hash\t%s\nold_tools_hash\t%s\n"
                 "new_version\t%s\nnew_version_hash\t%s\nnew_tools_hash\t%s\nmodes_hash\t%s\n"
                 "jobs_per_snapshot\t%u\njob_budget_sec\t%u\nper_version_budget_sec\t%u\n"
                 "discover_sec_each\t%u\nshrink_sec_each\t%u\ncpus\t%u\n"
                 "snapshot_wall_sec_each\t%u\nsnapshot_cpu_hours_each\t%.4f\n"
                 "snapshot_discover_cpu_hours_each\t%.4f\nsnapshot_shrink_cpu_hours_each\t%.4f\n"
                 "stores\told,new\n",
                 cfg.cohort_id, cfg.revision, cfg.snapshot_index, cfg.run_id, cfg.attempt,
                 search_version_name(cfg.old_version), old_vhash, old_thash,
                 search_version_name(cfg.new_version), new_vhash, new_thash, mhash,
                 cfg.jobs_per_snapshot, cfg.job_budget, half_budget,
                 discover_each, shrink_each, cfg.cpus,
                 snapshot_wall_each, snapshot_cpu_each,
                 snapshot_discover_cpu_each, snapshot_shrink_cpu_each);
        search_buf_puts(&tsv, hdr);
        search_buf_puts(&matrix, "{\"include\":[");
        for (uint32_t j = 0; j < cfg.jobs_per_snapshot; j += 1)
        {
            const char* const order = ((cfg.snapshot_index + j) % 2 == 0) ? "old-first" : "new-first";
            uint32_t old_seed = cfg.fixed_seed != 0
                                    ? ((cfg.fixed_seed + (2 * j) - 1) % BUSTER_SEARCH_SEED_MASK) + 1
                                    : search_derive_compare_seed(cfg.cohort_id, cfg.revision, cfg.snapshot_index, cfg.run_id, cfg.attempt, j, old_vhash, 0);
            uint32_t new_seed = cfg.fixed_seed != 0
                                    ? ((cfg.fixed_seed + (2 * j)) % BUSTER_SEARCH_SEED_MASK) + 1
                                    : search_derive_compare_seed(cfg.cohort_id, cfg.revision, cfg.snapshot_index, cfg.run_id, cfg.attempt, j, new_vhash, 1);
            if (new_seed == old_seed)
            {
                new_seed = (new_seed % BUSTER_SEARCH_SEED_MASK) + 1;
            }
            char row[320];
            snprintf(row, sizeof(row), "job\t%u\t%s\t%u\t%u\t%u\told\tnew\n",
                     j, order, half_budget, old_seed, new_seed);
            search_buf_puts(&tsv, row);
            snprintf(row, sizeof(row),
                     "%s{\"job\":%u,\"order\":\"%s\",\"budget_each\":%u,\"old_seed\":%u,\"new_seed\":%u,\"old_store\":\"old\",\"new_store\":\"new\"}",
                     j > 0 ? "," : "", j, order, half_budget, old_seed, new_seed);
            search_buf_puts(&matrix, row);
        }
        search_buf_puts(&matrix, "]}");
        ok = !tsv.oom && !matrix.oom;
        if (ok && cfg.out_tsv != NULL)
        {
            ok = search_write_file(cfg.out_tsv, search_buf_str(&tsv), tsv.len);
        }
        if (ok && cfg.out_matrix != NULL)
        {
            ok = search_write_file(cfg.out_matrix, search_buf_str(&matrix), matrix.len);
        }
        if (ok && cfg.out_tsv == NULL && cfg.out_matrix == NULL)
        {
            fputs(search_buf_str(&tsv), stdout);
        }
        search_buf_free(&tsv);
        search_buf_free(&matrix);
    }
    return ok ? 0 : 1;
}

typedef struct SearchCompareRunCfg SearchCompareRunCfg;
struct SearchCompareRunCfg
{
    const char* cohort_id;
    const char* snapshot_id;
    const char* revision;
    uint64_t timestamp_utc;
    uint32_t job;
    uint32_t slot;
    bool has_slot;
    uint32_t attempt;
    SearchVersion old_version;
    SearchVersion new_version;
    const char* old_version_root;
    const char* new_version_root;
    bool has_old_version_root;
    bool has_new_version_root;
    const char* old_known_path;
    const char* new_known_path;
    const char* old_tools_record;
    const char* new_tools_record;
    const char* old_search;
    const char* new_search;
    const char* expected_old_hash;
    const char* expected_new_hash;
    const char* expected_old_tools_hash;
    const char* expected_new_tools_hash;
    const char* expected_modes_hash;
    const char* modes_path;
    uint32_t old_seed;
    uint32_t new_seed;
    uint32_t budget;
    const char* order;
    const char* out_dir;
    const char* old_corpus;
    const char* new_corpus;
    const char* host_opt;
    uint32_t jobs;
    uint32_t batch_cases;
    uint32_t max_batches;
    const char* tools_filter;
    const char* profiles_filter;
    bool allow_smoke;
    const char* old_wf_gen;
    const char* new_wf_gen;
    const char* old_wf_calls;
    const char* new_wf_calls;
    const char* old_wf_tokfuzz;
    const char* new_wf_tokfuzz;
    const char* tokfuzz_list;
    const char* old_wf_opt_diff;
    const char* new_wf_opt_diff;
    const char* old_wf_fuzz;
    const char* new_wf_fuzz;
    const char* clang;
    const char* gcc;
    const char* csmith;
    const char* csmith_include;
};

static bool search_same_resolved_path(const char* a, const char* b)
{
    bool same = strcmp(a, b) == 0;
    if (!same)
    {
        char* const ra = realpath(a, NULL);
        char* const rb = realpath(b, NULL);
        if (ra != NULL && rb != NULL)
        {
            same = strcmp(ra, rb) == 0;
        }
        free(ra);
        free(rb);
    }
    return same;
}

static bool search_exec_compare_arm(
    const char* arm_search_bin,
    const char* arm_wf_gen,
    const char* arm_wf_calls,
    const char* arm_wf_tokfuzz,
    const char* arm_wf_opt_diff,
    const SearchCompareRunCfg* cfg,
    bool is_new,
    const char* arm_out_dir,
    const char* arm_corpus,
    const char* vhash,
    const char* thash,
    const char* mhash,
    const char* log_path,
    int* out_rc)
{
    char slot_s[16];
    char att_s[16];
    char seed_s[32];
    char bud_s[16];
    char jobs_s[16];
    char bcases_s[16];
    char mbatch_s[16];
    snprintf(slot_s, sizeof(slot_s), "%u", cfg->has_slot ? cfg->slot : cfg->job);
    snprintf(att_s, sizeof(att_s), "%u", cfg->attempt);
    snprintf(seed_s, sizeof(seed_s), "%u", is_new ? cfg->new_seed : cfg->old_seed);
    snprintf(bud_s, sizeof(bud_s), "%u", cfg->budget);
    snprintf(jobs_s, sizeof(jobs_s), "%u", cfg->jobs);
    snprintf(bcases_s, sizeof(bcases_s), "%u", cfg->batch_cases);
    snprintf(mbatch_s, sizeof(mbatch_s), "%u", cfg->max_batches);
    char* argv[96];
    uint32_t k = 0;
    argv[k++] = (char*)arm_search_bin;
    argv[k++] = "run";
    argv[k++] = "--strict-tools";
    if (!cfg->allow_smoke)
    {
        argv[k++] = "--strict-scoring";
    }
    argv[k++] = "--version";
    argv[k++] = (char*)search_version_name(is_new ? cfg->new_version : cfg->old_version);
    argv[k++] = "--slot";
    argv[k++] = slot_s;
    argv[k++] = "--attempt";
    argv[k++] = att_s;
    argv[k++] = "--seed";
    argv[k++] = seed_s;
    argv[k++] = "--budget";
    argv[k++] = bud_s;
    argv[k++] = "--jobs";
    argv[k++] = jobs_s;
    argv[k++] = "--modes";
    argv[k++] = (char*)cfg->modes_path;
    argv[k++] = "--known";
    argv[k++] = (char*)(is_new ? cfg->new_known_path : cfg->old_known_path);
    const char* const arm_rec = is_new ? cfg->new_tools_record : cfg->old_tools_record;
    const bool pass_vroot = arm_rec == NULL || (is_new ? cfg->has_new_version_root : cfg->has_old_version_root);
    if (pass_vroot)
    {
        argv[k++] = "--version-root";
        argv[k++] = (char*)(is_new ? cfg->new_version_root : cfg->old_version_root);
    }
    if (arm_rec != NULL)
    {
        argv[k++] = "--tools-record";
        argv[k++] = (char*)arm_rec;
        argv[k++] = "--tools-hash";
        argv[k++] = (char*)thash;
    }
    argv[k++] = "--host";
    argv[k++] = (char*)cfg->host_opt;
    argv[k++] = "--revision";
    argv[k++] = (char*)cfg->revision;
    argv[k++] = "--version-hash";
    argv[k++] = (char*)vhash;
    argv[k++] = "--modes-hash";
    argv[k++] = (char*)mhash;
    argv[k++] = "--out-dir";
    argv[k++] = (char*)arm_out_dir;
    argv[k++] = "--corpus";
    argv[k++] = (char*)arm_corpus;
    argv[k++] = "--wf-gen";
    argv[k++] = (char*)arm_wf_gen;
    argv[k++] = "--wf-calls";
    argv[k++] = (char*)arm_wf_calls;
    argv[k++] = "--wf-tokfuzz";
    argv[k++] = (char*)arm_wf_tokfuzz;
    argv[k++] = "--wf-opt-diff";
    argv[k++] = (char*)arm_wf_opt_diff;
    argv[k++] = "--clang";
    argv[k++] = (char*)cfg->clang;
    argv[k++] = "--gcc";
    argv[k++] = (char*)cfg->gcc;
    argv[k++] = "--csmith";
    argv[k++] = (char*)cfg->csmith;
    argv[k++] = "--csmith-include";
    argv[k++] = (char*)cfg->csmith_include;
    argv[k++] = "--tools";
    argv[k++] = (char*)cfg->tools_filter;
    if (cfg->profiles_filter != NULL)
    {
        argv[k++] = "--profiles";
        argv[k++] = (char*)cfg->profiles_filter;
    }
    if (cfg->tokfuzz_list != NULL)
    {
        argv[k++] = "--tokfuzz-list";
        argv[k++] = (char*)cfg->tokfuzz_list;
    }
    const char* const arm_fuzz = is_new ? cfg->new_wf_fuzz : cfg->old_wf_fuzz;
    if (arm_fuzz != NULL)
    {
        argv[k++] = "--wf-fuzz";
        argv[k++] = (char*)arm_fuzz;
    }
    if (cfg->batch_cases > 0)
    {
        argv[k++] = "--batch-cases";
        argv[k++] = bcases_s;
    }
    if (cfg->max_batches > 0)
    {
        argv[k++] = "--max-batches";
        argv[k++] = mbatch_s;
    }
    argv[k] = NULL;
    bool timed = false;
    const uint32_t timeout_sec = cfg->budget + 120;
    const int rc = search_exec(argv, log_path, NULL, timeout_sec, &timed);
    *out_rc = rc;
    return !timed && rc == 0;
}

static bool search_arm_meta_matches(
    const SearchSlotMeta* meta,
    const char* revision,
    SearchVersion version,
    const char* vhash,
    const char* thash,
    const char* mhash,
    uint32_t expected_slot,
    uint32_t expected_jobs,
    uint32_t seed,
    uint32_t budget)
{
    const bool expected_scoring =
        search_is_sha256_hex(meta->tools_hash) &&
        strcmp(meta->effective_tools, "gen,calls,tokfuzz,csmith,fuzz") == 0 &&
        strcmp(meta->missing_tools, "none") == 0 &&
        meta->all_host_profiles &&
        meta->max_batches == 0 &&
        meta->batch_cases == 0;
    return meta->has_run_tsv &&
           meta->has_slot && meta->slot == expected_slot &&
           meta->has_jobs && meta->jobs == expected_jobs &&
           meta->has_budget && meta->budget_sec == budget &&
           meta->has_seed && meta->seed == seed &&
           meta->has_batches && meta->batches > 0 &&
           meta->has_complete_batches && meta->complete_batches == meta->batches &&
           meta->has_incomplete_batches && meta->incomplete_batches == 0 &&
           meta->has_setup_errors && meta->setup_errors == 0 &&
           meta->has_child_cpu_hours &&
           meta->has_cases_total &&
           meta->has_cases_compared && meta->cases_compared <= meta->cases_total &&
           meta->has_unique_candidates &&
           meta->has_shrunk_candidates &&
           meta->has_max_batches &&
           meta->has_batch_cases &&
           meta->has_scoring_eligible &&
           meta->scoring_eligible == expected_scoring &&
           meta->has_all_host_profiles &&
           strcmp(meta->revision, revision) == 0 &&
           strcmp(meta->version, search_version_name(version)) == 0 &&
           strcmp(meta->version_hash, vhash) == 0 &&
           strcmp(meta->tools_hash, thash) == 0 &&
           strcmp(meta->modes_hash, mhash) == 0 &&
           strcmp(meta->missing_tools, "none") == 0 &&
           meta->effective_tools[0] != '\0' && strcmp(meta->effective_tools, "none") != 0 &&
           meta->effective_profiles[0] != '\0' && strcmp(meta->effective_profiles, "none") != 0;
}

static int search_cmd_compare_run(int argc, char** argv)
{
    SearchCompareRunCfg cfg = {
        .revision = getenv("GITHUB_SHA") != NULL ? getenv("GITHUB_SHA") : "unknown",
        .timestamp_utc = (uint64_t)time(NULL),
        .attempt = 1,
        .old_version = SEARCH_VERSION_V0,
        .new_version = SEARCH_VERSION_V1,
        .old_version_root = ".",
        .new_version_root = ".",
        .old_known_path = "src/samples/compiler/search/known.tsv",
        .new_known_path = "src/samples/compiler/search/known.tsv",
        .modes_path = "src/samples/compiler/search/modes.tsv",
        .host_opt = "auto",
        .jobs = search_default_jobs(),
        .tools_filter = "all",
        .old_wf_gen = "build/wf_gen",
        .new_wf_gen = "build/wf_gen",
        .old_wf_calls = "build/wf_calls",
        .new_wf_calls = "build/wf_calls",
        .old_wf_tokfuzz = "build/wf_tokfuzz",
        .new_wf_tokfuzz = "build/wf_tokfuzz",
        .old_wf_opt_diff = "build/wf_opt_diff",
        .new_wf_opt_diff = "build/wf_opt_diff",
        .clang = "clang",
        .gcc = "gcc",
        .csmith = "csmith",
        .csmith_include = "/usr/include/csmith",
    };
    bool ok = true;
    for (int i = 2; ok && i < argc; )
    {
        const char* const k = argv[i];
        if (strcmp(k, "--allow-smoke") == 0)
        {
            cfg.allow_smoke = true;
            i += 1;
            continue;
        }
        const char* const v = i + 1 < argc ? argv[i + 1] : NULL;
        uint64_t num = 0;
        ok = v != NULL;
        if (!ok)
        {
            fprintf(stderr, "search compare-run: missing value for %s\n", k);
        }
        else if (strcmp(k, "--cohort-id") == 0)
        {
            ok = search_is_simple_token(v);
            cfg.cohort_id = v;
        }
        else if (strcmp(k, "--snapshot-id") == 0)
        {
            ok = search_is_simple_token(v) && strchr(v, ',') == NULL;
            cfg.snapshot_id = v;
        }
        else if (strcmp(k, "--revision") == 0)
        {
            ok = search_is_simple_token(v);
            cfg.revision = v;
        }
        else if (strcmp(k, "--timestamp-utc") == 0)
        {
            ok = search_parse_u64(v, &cfg.timestamp_utc) && cfg.timestamp_utc > 0;
        }
        else if (strcmp(k, "--job") == 0)
        {
            ok = search_parse_u64(v, &num) && num < 1000;
            cfg.job = (uint32_t)num;
        }
        else if (strcmp(k, "--slot") == 0)
        {
            ok = search_parse_u64(v, &num) && num < 1000;
            cfg.slot = (uint32_t)num;
            cfg.has_slot = true;
        }
        else if (strcmp(k, "--attempt") == 0)
        {
            ok = search_parse_u64(v, &num) && num >= 1 && num <= 1000;
            cfg.attempt = (uint32_t)num;
        }
        else if (strcmp(k, "--old-version") == 0)
        {
            ok = search_parse_version(v, &cfg.old_version);
        }
        else if (strcmp(k, "--new-version") == 0)
        {
            ok = search_parse_version(v, &cfg.new_version);
        }
        else if (strcmp(k, "--old-version-root") == 0)
        {
            cfg.old_version_root = v;
            cfg.has_old_version_root = true;
        }
        else if (strcmp(k, "--new-version-root") == 0)
        {
            cfg.new_version_root = v;
            cfg.has_new_version_root = true;
        }
        else if (strcmp(k, "--old-known") == 0)
        {
            cfg.old_known_path = v;
        }
        else if (strcmp(k, "--new-known") == 0)
        {
            cfg.new_known_path = v;
        }
        else if (strcmp(k, "--old-tools-record") == 0)
        {
            cfg.old_tools_record = v;
        }
        else if (strcmp(k, "--new-tools-record") == 0)
        {
            cfg.new_tools_record = v;
        }
        else if (strcmp(k, "--search") == 0)
        {
            cfg.old_search = v;
            cfg.new_search = v;
        }
        else if (strcmp(k, "--old-search") == 0)
        {
            cfg.old_search = v;
        }
        else if (strcmp(k, "--new-search") == 0)
        {
            cfg.new_search = v;
        }
        else if (strcmp(k, "--expected-old-hash") == 0)
        {
            ok = search_is_sha256_hex(v);
            cfg.expected_old_hash = v;
        }
        else if (strcmp(k, "--expected-new-hash") == 0)
        {
            ok = search_is_sha256_hex(v);
            cfg.expected_new_hash = v;
        }
        else if (strcmp(k, "--expected-old-tools-hash") == 0)
        {
            ok = search_is_sha256_hex(v);
            cfg.expected_old_tools_hash = v;
        }
        else if (strcmp(k, "--expected-new-tools-hash") == 0)
        {
            ok = search_is_sha256_hex(v);
            cfg.expected_new_tools_hash = v;
        }
        else if (strcmp(k, "--expected-modes-hash") == 0)
        {
            ok = search_is_sha256_hex(v);
            cfg.expected_modes_hash = v;
        }
        else if (strcmp(k, "--modes") == 0)
        {
            cfg.modes_path = v;
        }
        else if (strcmp(k, "--old-seed") == 0)
        {
            ok = search_parse_seed(v, &cfg.old_seed);
        }
        else if (strcmp(k, "--new-seed") == 0)
        {
            ok = search_parse_seed(v, &cfg.new_seed);
        }
        else if (strcmp(k, "--budget") == 0)
        {
            ok = search_parse_u64(v, &num) && num >= 2 && num <= 3600;
            cfg.budget = (uint32_t)num;
        }
        else if (strcmp(k, "--order") == 0)
        {
            ok = strcmp(v, "old-first") == 0 || strcmp(v, "new-first") == 0;
            cfg.order = v;
        }
        else if (strcmp(k, "--out-dir") == 0)
        {
            cfg.out_dir = v;
        }
        else if (strcmp(k, "--old-corpus") == 0)
        {
            cfg.old_corpus = v;
        }
        else if (strcmp(k, "--new-corpus") == 0)
        {
            cfg.new_corpus = v;
        }
        else if (strcmp(k, "--host") == 0)
        {
            ok = strcmp(v, "auto") == 0 || strcmp(v, "v3") == 0 || strcmp(v, "vector") == 0;
            cfg.host_opt = v;
        }
        else if (strcmp(k, "--jobs") == 0)
        {
            ok = search_parse_u64(v, &num) && num >= 1 && num <= BUSTER_SEARCH_MAX_JOBS;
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
        else if (strcmp(k, "--tools") == 0)
        {
            ok = search_validate_tools_csv(v);
            cfg.tools_filter = v;
        }
        else if (strcmp(k, "--profiles") == 0)
        {
            cfg.profiles_filter = v;
        }
        else if (strcmp(k, "--wf-gen") == 0)
        {
            cfg.old_wf_gen = v;
            cfg.new_wf_gen = v;
        }
        else if (strcmp(k, "--old-wf-gen") == 0)
        {
            cfg.old_wf_gen = v;
        }
        else if (strcmp(k, "--new-wf-gen") == 0)
        {
            cfg.new_wf_gen = v;
        }
        else if (strcmp(k, "--wf-calls") == 0)
        {
            cfg.old_wf_calls = v;
            cfg.new_wf_calls = v;
        }
        else if (strcmp(k, "--old-wf-calls") == 0)
        {
            cfg.old_wf_calls = v;
        }
        else if (strcmp(k, "--new-wf-calls") == 0)
        {
            cfg.new_wf_calls = v;
        }
        else if (strcmp(k, "--wf-tokfuzz") == 0)
        {
            cfg.old_wf_tokfuzz = v;
            cfg.new_wf_tokfuzz = v;
        }
        else if (strcmp(k, "--old-wf-tokfuzz") == 0)
        {
            cfg.old_wf_tokfuzz = v;
        }
        else if (strcmp(k, "--new-wf-tokfuzz") == 0)
        {
            cfg.new_wf_tokfuzz = v;
        }
        else if (strcmp(k, "--tokfuzz-list") == 0)
        {
            cfg.tokfuzz_list = v;
        }
        else if (strcmp(k, "--wf-opt-diff") == 0)
        {
            cfg.old_wf_opt_diff = v;
            cfg.new_wf_opt_diff = v;
        }
        else if (strcmp(k, "--old-wf-opt-diff") == 0)
        {
            cfg.old_wf_opt_diff = v;
        }
        else if (strcmp(k, "--new-wf-opt-diff") == 0)
        {
            cfg.new_wf_opt_diff = v;
        }
        else if (strcmp(k, "--wf-fuzz") == 0)
        {
            cfg.old_wf_fuzz = v;
            cfg.new_wf_fuzz = v;
        }
        else if (strcmp(k, "--old-wf-fuzz") == 0)
        {
            cfg.old_wf_fuzz = v;
        }
        else if (strcmp(k, "--new-wf-fuzz") == 0)
        {
            cfg.new_wf_fuzz = v;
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
        else
        {
            fprintf(stderr, "search compare-run: unknown option %s\n", k);
            ok = false;
        }
        i += 2;
    }
    ok = ok && cfg.cohort_id != NULL && cfg.snapshot_id != NULL && cfg.out_dir != NULL &&
         cfg.order != NULL && cfg.old_seed != 0 && cfg.new_seed != 0 && cfg.budget >= 2;
    if (ok && cfg.has_slot && cfg.slot != cfg.job)
    {
        fprintf(stderr, "search compare-run: --slot (%u) must match --job (%u)\n", cfg.slot, cfg.job);
        ok = false;
    }
    if (ok && cfg.old_seed == cfg.new_seed)
    {
        fprintf(stderr, "search compare-run: old-seed and new-seed must differ (%u)\n", cfg.old_seed);
        ok = false;
    }
    if (ok && ((cfg.old_tools_record == NULL) != (cfg.new_tools_record == NULL)))
    {
        fprintf(stderr, "search compare-run: supply both --old-tools-record and --new-tools-record or neither\n");
        ok = false;
    }
    if (ok && !cfg.allow_smoke && cfg.old_tools_record == NULL)
    {
        fprintf(stderr, "search compare-run: scoring runs require --old-tools-record and --new-tools-record (pass --allow-smoke for non-scoring probes)\n");
        ok = false;
    }
    if (ok && cfg.old_tools_record == NULL && (cfg.expected_old_tools_hash != NULL || cfg.expected_new_tools_hash != NULL))
    {
        fprintf(stderr, "search compare-run: --expected-*-tools-hash requires --old-tools-record and --new-tools-record\n");
        ok = false;
    }
    if (ok && !cfg.allow_smoke &&
        (strcmp(cfg.tools_filter, "all") != 0 ||
         (cfg.profiles_filter != NULL && strcmp(cfg.profiles_filter, "all") != 0) ||
         cfg.max_batches > 0 || cfg.batch_cases > 0))
    {
        fprintf(stderr, "search compare-run: filtered or capped runs require --allow-smoke and are non-scoring\n");
        ok = false;
    }
    SearchModes modes;
    SearchKnown old_known;
    SearchKnown new_known;
    SearchToolRecord old_rec = { 0 };
    SearchToolRecord new_rec = { 0 };
    char old_vhash[65] = { 0 };
    char new_vhash[65] = { 0 };
    char old_thash[65] = "none";
    char new_thash[65] = "none";
    char mhash[65] = { 0 };
    char self_bin[PATH_MAX] = { 0 };
    char old_res_search[PATH_MAX] = { 0 };
    char old_res_gen[PATH_MAX] = { 0 };
    char old_res_calls[PATH_MAX] = { 0 };
    char old_res_tokfuzz[PATH_MAX] = { 0 };
    char old_res_opt_diff[PATH_MAX] = { 0 };
    char new_res_search[PATH_MAX] = { 0 };
    char new_res_gen[PATH_MAX] = { 0 };
    char new_res_calls[PATH_MAX] = { 0 };
    char new_res_tokfuzz[PATH_MAX] = { 0 };
    char new_res_opt_diff[PATH_MAX] = { 0 };
    ok = ok &&
         search_self_exe_path(argv[0], self_bin) &&
         search_load_modes(cfg.modes_path, &modes) &&
         search_load_known(cfg.old_known_path, &old_known) &&
         search_load_known(cfg.new_known_path, &new_known) &&
         search_modes_hash(cfg.modes_path, mhash);
    if (ok && cfg.old_tools_record != NULL)
    {
        const char* const old_s = cfg.old_search != NULL ? cfg.old_search : self_bin;
        const char* const new_s = cfg.new_search != NULL ? cfg.new_search : self_bin;
        ok = search_load_tool_record(cfg.old_tools_record, &old_rec) &&
             search_load_tool_record(cfg.new_tools_record, &new_rec) &&
             old_rec.version == cfg.old_version &&
             new_rec.version == cfg.new_version &&
             search_verify_tools_against_record(&old_rec, cfg.old_known_path, old_s,
                                                cfg.old_wf_gen, cfg.old_wf_calls, cfg.old_wf_tokfuzz, cfg.old_wf_opt_diff,
                                                old_res_search, old_res_gen, old_res_calls, old_res_tokfuzz, old_res_opt_diff) &&
             search_verify_tools_against_record(&new_rec, cfg.new_known_path, new_s,
                                                cfg.new_wf_gen, cfg.new_wf_calls, cfg.new_wf_tokfuzz, cfg.new_wf_opt_diff,
                                                new_res_search, new_res_gen, new_res_calls, new_res_tokfuzz, new_res_opt_diff);
        if (ok && cfg.has_old_version_root)
        {
            char chk[65] = { 0 };
            ok = search_version_hash_for(cfg.old_version, cfg.old_version_root, cfg.old_known_path, chk) &&
                 strcmp(chk, old_rec.version_hash) == 0;
            if (!ok)
            {
                fprintf(stderr, "search compare-run: old version-root hash does not match old tools record\n");
            }
        }
        if (ok && cfg.has_new_version_root)
        {
            char chk[65] = { 0 };
            ok = search_version_hash_for(cfg.new_version, cfg.new_version_root, cfg.new_known_path, chk) &&
                 strcmp(chk, new_rec.version_hash) == 0;
            if (!ok)
            {
                fprintf(stderr, "search compare-run: new version-root hash does not match new tools record\n");
            }
        }
        if (ok)
        {
            snprintf(old_vhash, sizeof(old_vhash), "%s", old_rec.version_hash);
            snprintf(new_vhash, sizeof(new_vhash), "%s", new_rec.version_hash);
            snprintf(old_thash, sizeof(old_thash), "%s", old_rec.tools_hash);
            snprintf(new_thash, sizeof(new_thash), "%s", new_rec.tools_hash);
        }
    }
    else if (ok)
    {
        ok = search_version_hash_for(cfg.old_version, cfg.old_version_root, cfg.old_known_path, old_vhash) &&
             search_version_hash_for(cfg.new_version, cfg.new_version_root, cfg.new_known_path, new_vhash);
        if (ok)
        {
            snprintf(old_res_search, sizeof(old_res_search), "%s", cfg.old_search != NULL ? cfg.old_search : self_bin);
            snprintf(new_res_search, sizeof(new_res_search), "%s", cfg.new_search != NULL ? cfg.new_search : self_bin);
            snprintf(old_res_gen, sizeof(old_res_gen), "%s", cfg.old_wf_gen);
            snprintf(new_res_gen, sizeof(new_res_gen), "%s", cfg.new_wf_gen);
            snprintf(old_res_calls, sizeof(old_res_calls), "%s", cfg.old_wf_calls);
            snprintf(new_res_calls, sizeof(new_res_calls), "%s", cfg.new_wf_calls);
            snprintf(old_res_tokfuzz, sizeof(old_res_tokfuzz), "%s", cfg.old_wf_tokfuzz);
            snprintf(new_res_tokfuzz, sizeof(new_res_tokfuzz), "%s", cfg.new_wf_tokfuzz);
            snprintf(old_res_opt_diff, sizeof(old_res_opt_diff), "%s", cfg.old_wf_opt_diff);
            snprintf(new_res_opt_diff, sizeof(new_res_opt_diff), "%s", cfg.new_wf_opt_diff);
        }
    }
    if (ok && strcmp(old_vhash, new_vhash) == 0)
    {
        fprintf(stderr, "search compare-run: old and new version hashes are identical (%s)\n", old_vhash);
        ok = false;
    }
    if (ok && cfg.old_tools_record != NULL && strcmp(old_thash, new_thash) == 0)
    {
        fprintf(stderr, "search compare-run: old and new tools hashes are identical (%s)\n", old_thash);
        ok = false;
    }
    if (ok && cfg.expected_old_hash != NULL && strcmp(cfg.expected_old_hash, old_vhash) != 0)
    {
        fprintf(stderr, "search compare-run: old version hash mismatch (expected %s, got %s)\n", cfg.expected_old_hash, old_vhash);
        ok = false;
    }
    if (ok && cfg.expected_new_hash != NULL && strcmp(cfg.expected_new_hash, new_vhash) != 0)
    {
        fprintf(stderr, "search compare-run: new version hash mismatch (expected %s, got %s)\n", cfg.expected_new_hash, new_vhash);
        ok = false;
    }
    if (ok && cfg.expected_old_tools_hash != NULL && strcmp(cfg.expected_old_tools_hash, old_thash) != 0)
    {
        fprintf(stderr, "search compare-run: old tools hash mismatch (expected %s, got %s)\n", cfg.expected_old_tools_hash, old_thash);
        ok = false;
    }
    if (ok && cfg.expected_new_tools_hash != NULL && strcmp(cfg.expected_new_tools_hash, new_thash) != 0)
    {
        fprintf(stderr, "search compare-run: new tools hash mismatch (expected %s, got %s)\n", cfg.expected_new_tools_hash, new_thash);
        ok = false;
    }
    if (ok && cfg.expected_modes_hash != NULL && strcmp(cfg.expected_modes_hash, mhash) != 0)
    {
        fprintf(stderr, "search compare-run: modes hash mismatch (expected %s, got %s)\n", cfg.expected_modes_hash, mhash);
        ok = false;
    }
    char old_dir[PATH_MAX];
    char new_dir[PATH_MAX];
    char old_corp_buf[PATH_MAX];
    char new_corp_buf[PATH_MAX];
    char old_log[PATH_MAX];
    char new_log[PATH_MAX];
    char paired_path[PATH_MAX];
    if (ok)
    {
        snprintf(old_dir, sizeof(old_dir), "%s/old", cfg.out_dir);
        snprintf(new_dir, sizeof(new_dir), "%s/new", cfg.out_dir);
        snprintf(old_corp_buf, sizeof(old_corp_buf), "%s/corpus-old", cfg.out_dir);
        snprintf(new_corp_buf, sizeof(new_corp_buf), "%s/corpus-new", cfg.out_dir);
        snprintf(old_log, sizeof(old_log), "%s/old.log", cfg.out_dir);
        snprintf(new_log, sizeof(new_log), "%s/new.log", cfg.out_dir);
        snprintf(paired_path, sizeof(paired_path), "%s/paired.tsv", cfg.out_dir);
        const char* const old_corp = cfg.old_corpus != NULL ? cfg.old_corpus : old_corp_buf;
        const char* const new_corp = cfg.new_corpus != NULL ? cfg.new_corpus : new_corp_buf;
        ok = search_mkdir_p(cfg.out_dir) && search_mkdir_p(old_dir) && search_mkdir_p(new_dir) &&
             search_mkdir_p(old_corp) && search_mkdir_p(new_corp);
        if (ok && search_same_resolved_path(old_corp, new_corp))
        {
            fprintf(stderr, "search compare-run: old and new corpus stores must be separate\n");
            ok = false;
        }
        if (ok)
        {
            char old_run_tsv[PATH_MAX];
            char new_run_tsv[PATH_MAX];
            snprintf(old_run_tsv, sizeof(old_run_tsv), "%s/run.tsv", old_dir);
            snprintf(new_run_tsv, sizeof(new_run_tsv), "%s/run.tsv", new_dir);
            (void)unlink(old_run_tsv);
            (void)unlink(new_run_tsv);
            const bool new_first = strcmp(cfg.order, "new-first") == 0;
            int old_rc = -1;
            int new_rc = -1;
            bool old_exec_ok = false;
            bool new_exec_ok = false;
            if (new_first)
            {
                new_exec_ok = search_exec_compare_arm(new_res_search, new_res_gen, new_res_calls, new_res_tokfuzz, new_res_opt_diff,
                                                      &cfg, true, new_dir, new_corp, new_vhash, new_thash, mhash, new_log, &new_rc);
                old_exec_ok = search_exec_compare_arm(old_res_search, old_res_gen, old_res_calls, old_res_tokfuzz, old_res_opt_diff,
                                                      &cfg, false, old_dir, old_corp, old_vhash, old_thash, mhash, old_log, &old_rc);
            }
            else
            {
                old_exec_ok = search_exec_compare_arm(old_res_search, old_res_gen, old_res_calls, old_res_tokfuzz, old_res_opt_diff,
                                                      &cfg, false, old_dir, old_corp, old_vhash, old_thash, mhash, old_log, &old_rc);
                new_exec_ok = search_exec_compare_arm(new_res_search, new_res_gen, new_res_calls, new_res_tokfuzz, new_res_opt_diff,
                                                      &cfg, true, new_dir, new_corp, new_vhash, new_thash, mhash, new_log, &new_rc);
            }
            SearchSlotMeta old_meta;
            SearchSlotMeta new_meta;
            search_read_slot_meta(old_dir, &old_meta);
            search_read_slot_meta(new_dir, &new_meta);
            const bool old_complete = old_exec_ok &&
                                      search_arm_meta_matches(&old_meta, cfg.revision, cfg.old_version, old_vhash, old_thash, mhash, cfg.job, cfg.jobs, cfg.old_seed, cfg.budget);
            const bool new_complete = new_exec_ok &&
                                      search_arm_meta_matches(&new_meta, cfg.revision, cfg.new_version, new_vhash, new_thash, mhash, cfg.job, cfg.jobs, cfg.new_seed, cfg.budget);
            const bool workload_match = old_complete && new_complete &&
                                        strcmp(old_meta.effective_tools, new_meta.effective_tools) == 0 &&
                                        strcmp(old_meta.effective_profiles, new_meta.effective_profiles) == 0 &&
                                        old_meta.all_host_profiles == new_meta.all_host_profiles &&
                                        old_meta.scoring_eligible == new_meta.scoring_eligible;
            const bool scoring_eligible = workload_match && old_meta.scoring_eligible && new_meta.scoring_eligible;
            const char* const eff_tools = workload_match ? old_meta.effective_tools : "mismatch";
            const char* const eff_profs = workload_match ? old_meta.effective_profiles : "mismatch";
            const char* const status = workload_match ? (scoring_eligible ? "complete" : "smoke")
                                       : (old_complete || new_complete) ? "partial" : "lost";
            SearchBuf paired = { 0 };
            char buf[3584];
            snprintf(buf, sizeof(buf),
                     "cohort_id\t%s\nsnapshot_id\t%s\njob\t%u\nslot\t%u\njobs\t%u\nrevision\t%s\ntimestamp_utc\t%" PRIu64 "\norder\t%s\n"
                     "budget_sec_each\t%u\nold_version\t%s\nold_version_hash\t%s\nold_tools_hash\t%s\nold_seed\t%u\n"
                     "new_version\t%s\nnew_version_hash\t%s\nnew_tools_hash\t%s\nnew_seed\t%u\nmodes_hash\t%s\n"
                     "effective_tools\t%s\neffective_profiles\t%s\nall_host_profiles\t%u\n"
                     "old_effective_tools\t%s\nnew_effective_tools\t%s\n"
                     "old_missing_tools\t%s\nnew_missing_tools\t%s\n"
                     "max_batches\t%u\nbatch_cases\t%u\n"
                     "old_scoring_eligible\t%u\nnew_scoring_eligible\t%u\nscoring_eligible\t%u\n"
                     "old_rc\t%d\nnew_rc\t%d\nold_complete\t%u\nnew_complete\t%u\nstatus\t%s\n"
                     "old_wall_sec\t%.2f\nnew_wall_sec\t%.2f\nold_cpu_hours\t%.4f\nnew_cpu_hours\t%.4f\n"
                     "old_child_cpu_hours\t%.6f\nnew_child_cpu_hours\t%.6f\n"
                     "old_cases_total\t%" PRIu64 "\nnew_cases_total\t%" PRIu64 "\n",
                     cfg.cohort_id, cfg.snapshot_id, cfg.job, cfg.job, cfg.jobs, cfg.revision, cfg.timestamp_utc, cfg.order,
                     cfg.budget, search_version_name(cfg.old_version), old_vhash, old_thash, cfg.old_seed,
                     search_version_name(cfg.new_version), new_vhash, new_thash, cfg.new_seed, mhash,
                     eff_tools, eff_profs, (workload_match && old_meta.all_host_profiles) ? 1 : 0,
                     old_meta.effective_tools[0] != '\0' ? old_meta.effective_tools : "none",
                     new_meta.effective_tools[0] != '\0' ? new_meta.effective_tools : "none",
                     old_meta.missing_tools[0] != '\0' ? old_meta.missing_tools : "unknown",
                     new_meta.missing_tools[0] != '\0' ? new_meta.missing_tools : "unknown",
                     cfg.max_batches, cfg.batch_cases,
                     old_meta.scoring_eligible ? 1 : 0, new_meta.scoring_eligible ? 1 : 0, scoring_eligible ? 1 : 0,
                     old_rc, new_rc, old_complete ? 1 : 0, new_complete ? 1 : 0, status,
                     old_meta.wall_sec, new_meta.wall_sec, old_meta.cpu_hours, new_meta.cpu_hours,
                     old_meta.child_cpu_hours, new_meta.child_cpu_hours,
                     old_meta.cases_total, new_meta.cases_total);
            search_buf_puts(&paired, buf);
            ok = !paired.oom &&
                 search_write_file(paired_path, search_buf_str(&paired), paired.len) &&
                 workload_match && (scoring_eligible || cfg.allow_smoke);
            search_buf_free(&paired);
        }
    }
    return ok ? 0 : 1;
}

typedef struct SearchComparePlanJob SearchComparePlanJob;
struct SearchComparePlanJob
{
    uint32_t job;
    char order[16];
    uint32_t budget;
    uint32_t old_seed;
    uint32_t new_seed;
};

typedef struct SearchComparePlanMeta SearchComparePlanMeta;
struct SearchComparePlanMeta
{
    char cohort_id[128];
    char revision[64];
    uint32_t snapshot_index;
    SearchVersion old_version;
    char old_version_hash[65];
    char old_tools_hash[65];
    SearchVersion new_version;
    char new_version_hash[65];
    char new_tools_hash[65];
    char modes_hash[65];
    uint32_t jobs_per_snapshot;
    uint32_t per_version_budget_sec;
    uint32_t snapshot_wall_sec_each;
    uint32_t cpus;
    SearchComparePlanJob jobs[BUSTER_SEARCH_MAX_IN_DIRS];
    uint32_t job_count;
};

static bool search_read_compare_plan(const char* path, SearchComparePlanMeta* plan)
{
    memset(plan, 0, sizeof(*plan));
    char* const text = search_read_file(path, NULL);
    bool ok = text != NULL;
    uint32_t seen = 0;
    uint32_t old_first = 0;
    uint32_t new_first = 0;
    char* p = text;
    while (ok && p != NULL && *p != '\0')
    {
        char* const nl = strchr(p, '\n');
        if (nl != NULL)
        {
            *nl = '\0';
        }
        ok = strchr(p, '\r') == NULL;
        if (ok && p[0] != '#' && p[0] != '\0')
        {
            char* const tab = strchr(p, '\t');
            ok = tab != NULL;
            if (ok)
            {
                *tab = '\0';
                const char* const val = tab + 1;
                uint64_t num = 0;
                if (strcmp(p, "job") == 0)
                {
                    char* rest = (char*)val;
                    const char* cols[7];
                    uint32_t c = 0;
                    while (c < 7 && rest != NULL)
                    {
                        cols[c++] = strsep(&rest, "\t");
                    }
                    uint64_t jid = 0;
                    uint64_t bud = 0;
                    uint32_t s_old = 0;
                    uint32_t s_new = 0;
                    ok = c == 7 && rest == NULL && plan->job_count < BUSTER_SEARCH_MAX_IN_DIRS &&
                         search_parse_u64(cols[0], &jid) && jid == plan->job_count &&
                         (strcmp(cols[1], "old-first") == 0 || strcmp(cols[1], "new-first") == 0) &&
                         search_parse_u64(cols[2], &bud) && bud >= 2 && bud <= 3600 &&
                         search_parse_seed(cols[3], &s_old) && search_parse_seed(cols[4], &s_new) &&
                         s_old != s_new && strcmp(cols[5], "old") == 0 && strcmp(cols[6], "new") == 0;
                    if (ok)
                    {
                        SearchComparePlanJob* const dst = &plan->jobs[plan->job_count++];
                        dst->job = (uint32_t)jid;
                        snprintf(dst->order, sizeof(dst->order), "%s", cols[1]);
                        dst->budget = (uint32_t)bud;
                        dst->old_seed = s_old;
                        dst->new_seed = s_new;
                        old_first += strcmp(cols[1], "old-first") == 0 ? 1 : 0;
                        new_first += strcmp(cols[1], "new-first") == 0 ? 1 : 0;
                    }
                }
                else if (strcmp(p, "cohort_id") == 0)
                {
                    ok = search_is_simple_token(val) && strlen(val) < sizeof(plan->cohort_id) && (seen & (1u << 0)) == 0;
                    snprintf(plan->cohort_id, sizeof(plan->cohort_id), "%s", val);
                    seen |= 1u << 0;
                }
                else if (strcmp(p, "revision") == 0)
                {
                    ok = search_is_simple_token(val) && strlen(val) < sizeof(plan->revision) && (seen & (1u << 1)) == 0;
                    snprintf(plan->revision, sizeof(plan->revision), "%s", val);
                    seen |= 1u << 1;
                }
                else if (strcmp(p, "snapshot_index") == 0)
                {
                    ok = search_parse_u64(val, &num) && num <= UINT32_MAX && (seen & (1u << 2)) == 0;
                    plan->snapshot_index = (uint32_t)num;
                    seen |= 1u << 2;
                }
                else if (strcmp(p, "old_version") == 0)
                {
                    ok = search_parse_version(val, &plan->old_version) && (seen & (1u << 3)) == 0;
                    seen |= 1u << 3;
                }
                else if (strcmp(p, "old_version_hash") == 0)
                {
                    ok = search_is_sha256_hex(val) && (seen & (1u << 4)) == 0;
                    snprintf(plan->old_version_hash, sizeof(plan->old_version_hash), "%s", val);
                    seen |= 1u << 4;
                }
                else if (strcmp(p, "new_version") == 0)
                {
                    ok = search_parse_version(val, &plan->new_version) && (seen & (1u << 5)) == 0;
                    seen |= 1u << 5;
                }
                else if (strcmp(p, "new_version_hash") == 0)
                {
                    ok = search_is_sha256_hex(val) && (seen & (1u << 6)) == 0;
                    snprintf(plan->new_version_hash, sizeof(plan->new_version_hash), "%s", val);
                    seen |= 1u << 6;
                }
                else if (strcmp(p, "modes_hash") == 0)
                {
                    ok = search_is_sha256_hex(val) && (seen & (1u << 7)) == 0;
                    snprintf(plan->modes_hash, sizeof(plan->modes_hash), "%s", val);
                    seen |= 1u << 7;
                }
                else if (strcmp(p, "jobs_per_snapshot") == 0)
                {
                    ok = search_parse_u64(val, &num) && num >= 2 && (num % 2) == 0 && num <= BUSTER_SEARCH_MAX_IN_DIRS && (seen & (1u << 8)) == 0;
                    plan->jobs_per_snapshot = (uint32_t)num;
                    seen |= 1u << 8;
                }
                else if (strcmp(p, "per_version_budget_sec") == 0)
                {
                    ok = search_parse_u64(val, &num) && num >= 2 && num <= 3600 && (seen & (1u << 9)) == 0;
                    plan->per_version_budget_sec = (uint32_t)num;
                    seen |= 1u << 9;
                }
                else if (strcmp(p, "snapshot_wall_sec_each") == 0)
                {
                    ok = search_parse_u64(val, &num) && num > 0 && num <= UINT32_MAX && (seen & (1u << 10)) == 0;
                    plan->snapshot_wall_sec_each = (uint32_t)num;
                    seen |= 1u << 10;
                }
                else if (strcmp(p, "cpus") == 0)
                {
                    ok = search_parse_u64(val, &num) && num >= 1 && num <= BUSTER_SEARCH_MAX_JOBS && (seen & ((uint32_t)1 << 11)) == 0;
                    plan->cpus = (uint32_t)num;
                    seen |= (uint32_t)1 << 11;
                }
                else if (strcmp(p, "old_tools_hash") == 0)
                {
                    ok = (search_is_sha256_hex(val) || strcmp(val, "none") == 0) && (seen & ((uint32_t)1 << 12)) == 0;
                    snprintf(plan->old_tools_hash, sizeof(plan->old_tools_hash), "%s", val);
                    seen |= (uint32_t)1 << 12;
                }
                else if (strcmp(p, "new_tools_hash") == 0)
                {
                    ok = (search_is_sha256_hex(val) || strcmp(val, "none") == 0) && (seen & ((uint32_t)1 << 13)) == 0;
                    snprintf(plan->new_tools_hash, sizeof(plan->new_tools_hash), "%s", val);
                    seen |= (uint32_t)1 << 13;
                }
            }
        }
        if (nl == NULL)
        {
            break;
        }
        p = nl + 1;
    }
    const bool old_t_none = strcmp(plan->old_tools_hash, "none") == 0;
    const bool new_t_none = strcmp(plan->new_tools_hash, "none") == 0;
    ok = ok && seen == (((uint32_t)1 << 14) - 1) &&
         strcmp(plan->old_version_hash, plan->new_version_hash) != 0 &&
         old_t_none == new_t_none &&
         (old_t_none || strcmp(plan->old_tools_hash, plan->new_tools_hash) != 0) &&
         plan->job_count == plan->jobs_per_snapshot &&
         plan->snapshot_wall_sec_each == plan->jobs_per_snapshot * plan->per_version_budget_sec &&
         old_first == new_first;
    for (uint32_t i = 0; ok && i < plan->job_count; i += 1)
    {
        ok = plan->jobs[i].budget == plan->per_version_budget_sec;
    }
    free(text);
    return ok;
}

typedef struct SearchPairedMeta SearchPairedMeta;
struct SearchPairedMeta
{
    bool has_paired_tsv;
    char cohort_id[128];
    char snapshot_id[64];
    bool has_job;
    uint32_t job;
    bool has_slot;
    uint32_t slot;
    bool has_jobs;
    uint32_t jobs;
    char revision[64];
    char order[16];
    uint32_t budget_sec_each;
    char old_version[16];
    char old_version_hash[65];
    char old_tools_hash[65];
    uint32_t old_seed;
    char new_version[16];
    char new_version_hash[65];
    char new_tools_hash[65];
    uint32_t new_seed;
    char modes_hash[65];
    char effective_tools[128];
    char effective_profiles[512];
    bool has_scoring_eligible;
    bool scoring_eligible;
    bool old_complete;
    bool new_complete;
    char status[16];
    double old_child_cpu_hours;
    double new_child_cpu_hours;
};

static bool search_read_paired_meta(const char* dir, SearchPairedMeta* pm)
{
    memset(pm, 0, sizeof(*pm));
    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%s/paired.tsv", dir);
    char* const text = search_read_file(path, NULL);
    bool ok = text != NULL;
    if (ok)
    {
        pm->has_paired_tsv = true;
        char* p = text;
        while (ok && *p != '\0')
        {
            char* const nl = strchr(p, '\n');
            if (nl != NULL)
            {
                *nl = '\0';
            }
            ok = strchr(p, '\r') == NULL;
            if (ok && p[0] != '#' && p[0] != '\0')
            {
                char* const tab = strchr(p, '\t');
                if (tab != NULL)
                {
                    *tab = '\0';
                    const char* const val = tab + 1;
                    uint64_t num = 0;
                    if (strcmp(p, "cohort_id") == 0)
                    {
                        snprintf(pm->cohort_id, sizeof(pm->cohort_id), "%s", val);
                    }
                    else if (strcmp(p, "snapshot_id") == 0)
                    {
                        snprintf(pm->snapshot_id, sizeof(pm->snapshot_id), "%s", val);
                    }
                    else if (strcmp(p, "job") == 0 && search_parse_u64(val, &num) && num < 1000)
                    {
                        pm->job = (uint32_t)num;
                        pm->has_job = true;
                    }
                    else if (strcmp(p, "slot") == 0 && search_parse_u64(val, &num) && num < 1000)
                    {
                        pm->slot = (uint32_t)num;
                        pm->has_slot = true;
                    }
                    else if (strcmp(p, "jobs") == 0 && search_parse_u64(val, &num) && num >= 1 && num <= BUSTER_SEARCH_MAX_JOBS)
                    {
                        pm->jobs = (uint32_t)num;
                        pm->has_jobs = true;
                    }
                    else if (strcmp(p, "revision") == 0)
                    {
                        snprintf(pm->revision, sizeof(pm->revision), "%s", val);
                    }
                    else if (strcmp(p, "order") == 0)
                    {
                        snprintf(pm->order, sizeof(pm->order), "%s", val);
                    }
                    else if (strcmp(p, "budget_sec_each") == 0 && search_parse_u64(val, &num) && num <= UINT32_MAX)
                    {
                        pm->budget_sec_each = (uint32_t)num;
                    }
                    else if (strcmp(p, "old_version") == 0)
                    {
                        snprintf(pm->old_version, sizeof(pm->old_version), "%s", val);
                    }
                    else if (strcmp(p, "old_version_hash") == 0)
                    {
                        snprintf(pm->old_version_hash, sizeof(pm->old_version_hash), "%s", val);
                    }
                    else if (strcmp(p, "old_tools_hash") == 0)
                    {
                        snprintf(pm->old_tools_hash, sizeof(pm->old_tools_hash), "%s", val);
                    }
                    else if (strcmp(p, "old_seed") == 0 && search_parse_u64(val, &num) && num <= UINT32_MAX)
                    {
                        pm->old_seed = (uint32_t)num;
                    }
                    else if (strcmp(p, "new_version") == 0)
                    {
                        snprintf(pm->new_version, sizeof(pm->new_version), "%s", val);
                    }
                    else if (strcmp(p, "new_version_hash") == 0)
                    {
                        snprintf(pm->new_version_hash, sizeof(pm->new_version_hash), "%s", val);
                    }
                    else if (strcmp(p, "new_tools_hash") == 0)
                    {
                        snprintf(pm->new_tools_hash, sizeof(pm->new_tools_hash), "%s", val);
                    }
                    else if (strcmp(p, "new_seed") == 0 && search_parse_u64(val, &num) && num <= UINT32_MAX)
                    {
                        pm->new_seed = (uint32_t)num;
                    }
                    else if (strcmp(p, "modes_hash") == 0)
                    {
                        snprintf(pm->modes_hash, sizeof(pm->modes_hash), "%s", val);
                    }
                    else if (strcmp(p, "effective_tools") == 0)
                    {
                        snprintf(pm->effective_tools, sizeof(pm->effective_tools), "%s", val);
                    }
                    else if (strcmp(p, "effective_profiles") == 0)
                    {
                        snprintf(pm->effective_profiles, sizeof(pm->effective_profiles), "%s", val);
                    }
                    else if (strcmp(p, "scoring_eligible") == 0 && search_parse_u64(val, &num) && num <= 1)
                    {
                        pm->scoring_eligible = num == 1;
                        pm->has_scoring_eligible = true;
                    }
                    else if (strcmp(p, "old_complete") == 0 && search_parse_u64(val, &num) && num <= 1)
                    {
                        pm->old_complete = num == 1;
                    }
                    else if (strcmp(p, "new_complete") == 0 && search_parse_u64(val, &num) && num <= 1)
                    {
                        pm->new_complete = num == 1;
                    }
                    else if (strcmp(p, "status") == 0)
                    {
                        snprintf(pm->status, sizeof(pm->status), "%s", val);
                    }
                    else if (strcmp(p, "old_child_cpu_hours") == 0)
                    {
                        (void)search_parse_nonneg_double(val, &pm->old_child_cpu_hours);
                    }
                    else if (strcmp(p, "new_child_cpu_hours") == 0)
                    {
                        (void)search_parse_nonneg_double(val, &pm->new_child_cpu_hours);
                    }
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

static int search_cmd_compare_aggregate(int argc, char** argv)
{
    const char* plan_path = NULL;
    const char* in_root = NULL;
    const char* in_dirs[BUSTER_SEARCH_MAX_IN_DIRS];
    uint32_t in_dir_count = 0;
    const char* snapshot_id = NULL;
    uint64_t timestamp_utc = 0;
    const char* out_row = NULL;
    const char* out_summary = NULL;
    bool allow_smoke = false;
    bool ok = true;
    for (int i = 2; ok && i < argc; )
    {
        const char* const k = argv[i];
        if (strcmp(k, "--allow-smoke") == 0)
        {
            allow_smoke = true;
            i += 1;
            continue;
        }
        const char* const v = i + 1 < argc ? argv[i + 1] : NULL;
        ok = v != NULL;
        if (!ok)
        {
            fprintf(stderr, "search compare-aggregate: missing value for %s\n", k);
        }
        else if (strcmp(k, "--plan") == 0)
        {
            plan_path = v;
        }
        else if (strcmp(k, "--in-root") == 0)
        {
            in_root = v;
        }
        else if (strcmp(k, "--in-dir") == 0)
        {
            ok = in_dir_count < BUSTER_SEARCH_MAX_IN_DIRS;
            if (ok)
            {
                in_dirs[in_dir_count++] = v;
            }
        }
        else if (strcmp(k, "--snapshot-id") == 0)
        {
            ok = search_is_simple_token(v) && strchr(v, ',') == NULL;
            snapshot_id = v;
        }
        else if (strcmp(k, "--timestamp-utc") == 0)
        {
            ok = search_parse_u64(v, &timestamp_utc) && timestamp_utc > 0;
        }
        else if (strcmp(k, "--out-row") == 0)
        {
            out_row = v;
        }
        else if (strcmp(k, "--out-summary") == 0)
        {
            out_summary = v;
        }
        else
        {
            fprintf(stderr, "search compare-aggregate: unknown option %s\n", k);
            ok = false;
        }
        i += 2;
    }
    ok = ok && plan_path != NULL && snapshot_id != NULL && timestamp_utc > 0 && (in_root != NULL || in_dir_count > 0);
    SearchComparePlanMeta plan;
    ok = ok && search_read_compare_plan(plan_path, &plan);
    char* dirs[BUSTER_SEARCH_MAX_IN_DIRS * 2];
    uint32_t dir_count = 0;
    bool exit_ok = false;
    if (ok)
    {
        for (uint32_t i = 0; ok && i < in_dir_count; i += 1)
        {
            dirs[dir_count] = strdup(in_dirs[i]);
            ok = dirs[dir_count] != NULL;
            dir_count += ok ? 1 : 0;
        }
        if (ok && in_root != NULL)
        {
            DIR* const d = opendir(in_root);
            ok = d != NULL;
            const struct dirent* ent = NULL;
            while (ok && (ent = readdir(d)) != NULL)
            {
                if (ent->d_name[0] == '.')
                {
                    continue;
                }
                char child[PATH_MAX];
                const int n = snprintf(child, sizeof(child), "%s/%s", in_root, ent->d_name);
                struct stat st;
                if (n > 0 && (size_t)n < sizeof(child) && stat(child, &st) == 0 && S_ISDIR(st.st_mode))
                {
                    ok = dir_count < BUSTER_SEARCH_MAX_IN_DIRS * 2;
                    if (ok)
                    {
                        dirs[dir_count] = strdup(child);
                        ok = dirs[dir_count] != NULL;
                        dir_count += ok ? 1 : 0;
                    }
                }
            }
            if (d != NULL)
            {
                closedir(d);
            }
        }
        if (ok)
        {
            uint32_t seen_count[BUSTER_SEARCH_MAX_IN_DIRS] = { 0 };
            bool job_valid[BUSTER_SEARCH_MAX_IN_DIRS] = { 0 };
            bool job_scoring[BUSTER_SEARCH_MAX_IN_DIRS] = { 0 };
            double job_old_cpu[BUSTER_SEARCH_MAX_IN_DIRS] = { 0 };
            double job_new_cpu[BUSTER_SEARCH_MAX_IN_DIRS] = { 0 };
            uint32_t duplicate_jobs = 0;
            uint32_t mismatched_jobs = 0;
            uint32_t partial_jobs = 0;
            bool any_activity = false;
            char common_tools[128] = { 0 };
            char common_profiles[512] = { 0 };
            bool mixed_all_host_profiles = false;
            bool all_jobs_all_profiles = true;
            for (uint32_t i = 0; i < dir_count; i += 1)
            {
                SearchPairedMeta pm;
                const bool got_pm = search_read_paired_meta(dirs[i], &pm);
                char old_dir[PATH_MAX];
                char new_dir[PATH_MAX];
                snprintf(old_dir, sizeof(old_dir), "%s/old", dirs[i]);
                snprintf(new_dir, sizeof(new_dir), "%s/new", dirs[i]);
                SearchSlotMeta om;
                SearchSlotMeta nm;
                search_read_slot_meta(old_dir, &om);
                search_read_slot_meta(new_dir, &nm);
                if (got_pm || om.has_run_tsv || nm.has_run_tsv)
                {
                    any_activity = true;
                }
                if (!got_pm || !pm.has_job || pm.job >= plan.jobs_per_snapshot)
                {
                    mismatched_jobs += 1;
                    continue;
                }
                const uint32_t j = pm.job;
                seen_count[j] += 1;
                if (seen_count[j] > 1)
                {
                    duplicate_jobs += 1;
                    job_valid[j] = false;
                    continue;
                }
                const SearchComparePlanJob* const pj = &plan.jobs[j];
                const bool meta_plan_ok =
                    strcmp(pm.cohort_id, plan.cohort_id) == 0 &&
                    strcmp(pm.snapshot_id, snapshot_id) == 0 &&
                    strcmp(pm.revision, plan.revision) == 0 &&
                    strcmp(pm.order, pj->order) == 0 &&
                    pm.budget_sec_each == pj->budget &&
                    pm.has_slot && pm.slot == pj->job &&
                    pm.has_jobs && pm.jobs == plan.cpus &&
                    strcmp(pm.old_version, search_version_name(plan.old_version)) == 0 &&
                    strcmp(pm.new_version, search_version_name(plan.new_version)) == 0 &&
                    strcmp(pm.old_version_hash, plan.old_version_hash) == 0 &&
                    strcmp(pm.new_version_hash, plan.new_version_hash) == 0 &&
                    strcmp(pm.old_tools_hash, plan.old_tools_hash) == 0 &&
                    strcmp(pm.new_tools_hash, plan.new_tools_hash) == 0 &&
                    strcmp(pm.modes_hash, plan.modes_hash) == 0 &&
                    pm.old_seed == pj->old_seed &&
                    pm.new_seed == pj->new_seed &&
                    pm.has_scoring_eligible;
                if (!meta_plan_ok)
                {
                    mismatched_jobs += 1;
                    continue;
                }
                const bool old_arm_ok = pm.old_complete &&
                                        search_arm_meta_matches(&om, plan.revision, plan.old_version, plan.old_version_hash,
                                                                plan.old_tools_hash, plan.modes_hash, pj->job, plan.cpus, pj->old_seed, pj->budget);
                const bool new_arm_ok = pm.new_complete &&
                                        search_arm_meta_matches(&nm, plan.revision, plan.new_version, plan.new_version_hash,
                                                                plan.new_tools_hash, plan.modes_hash, pj->job, plan.cpus, pj->new_seed, pj->budget);
                const bool arms_parity = old_arm_ok && new_arm_ok &&
                                         strcmp(om.effective_tools, nm.effective_tools) == 0 &&
                                         strcmp(om.effective_profiles, nm.effective_profiles) == 0 &&
                                         om.all_host_profiles == nm.all_host_profiles &&
                                         om.scoring_eligible == nm.scoring_eligible &&
                                         strcmp(pm.effective_tools, om.effective_tools) == 0 &&
                                         strcmp(pm.effective_profiles, om.effective_profiles) == 0 &&
                                         pm.scoring_eligible == (om.scoring_eligible && nm.scoring_eligible) &&
                                         ((pm.scoring_eligible && strcmp(pm.status, "complete") == 0) ||
                                          (!pm.scoring_eligible && strcmp(pm.status, "smoke") == 0));
                if (!arms_parity)
                {
                    partial_jobs += 1;
                    continue;
                }
                if (common_tools[0] == '\0')
                {
                    snprintf(common_tools, sizeof(common_tools), "%s", om.effective_tools);
                }
                else if (strcmp(common_tools, om.effective_tools) != 0)
                {
                    mismatched_jobs += 1;
                    continue;
                }
                if (common_profiles[0] == '\0')
                {
                    snprintf(common_profiles, sizeof(common_profiles), "%s", om.effective_profiles);
                }
                else if (strcmp(common_profiles, om.effective_profiles) != 0)
                {
                    if (all_jobs_all_profiles && om.all_host_profiles)
                    {
                        mixed_all_host_profiles = true;
                    }
                    else
                    {
                        mismatched_jobs += 1;
                        continue;
                    }
                }
                if (!om.all_host_profiles)
                {
                    all_jobs_all_profiles = false;
                }
                job_valid[j] = true;
                job_scoring[j] = om.scoring_eligible;
                job_old_cpu[j] = om.child_cpu_hours;
                job_new_cpu[j] = nm.child_cpu_hours;
            }
            uint32_t valid_count = 0;
            uint32_t scoring_jobs = 0;
            uint32_t smoke_jobs = 0;
            uint32_t missing_jobs = 0;
            uint32_t old_first_ok = 0;
            uint32_t new_first_ok = 0;
            double old_cpu_sum = 0.0;
            double new_cpu_sum = 0.0;
            for (uint32_t j = 0; j < plan.jobs_per_snapshot; j += 1)
            {
                if (seen_count[j] == 1 && job_valid[j])
                {
                    valid_count += 1;
                    old_cpu_sum += job_old_cpu[j];
                    new_cpu_sum += job_new_cpu[j];
                    old_first_ok += strcmp(plan.jobs[j].order, "old-first") == 0 ? 1 : 0;
                    new_first_ok += strcmp(plan.jobs[j].order, "new-first") == 0 ? 1 : 0;
                    if (job_scoring[j])
                    {
                        scoring_jobs += 1;
                    }
                    else
                    {
                        smoke_jobs += 1;
                    }
                }
                else if (seen_count[j] == 0)
                {
                    missing_jobs += 1;
                }
            }
            const bool all_valid = valid_count == plan.jobs_per_snapshot &&
                                   missing_jobs == 0 &&
                                   duplicate_jobs == 0 &&
                                   mismatched_jobs == 0 &&
                                   partial_jobs == 0 &&
                                   old_first_ok == new_first_ok;
            const bool scoring_eligible = all_valid &&
                                          scoring_jobs == plan.jobs_per_snapshot &&
                                          all_jobs_all_profiles &&
                                          search_is_sha256_hex(plan.old_tools_hash) &&
                                          search_is_sha256_hex(plan.new_tools_hash) &&
                                          strcmp(plan.old_tools_hash, plan.new_tools_hash) != 0 &&
                                          strcmp(common_tools, "gen,calls,tokfuzz,csmith,fuzz") == 0;
            const char* const status = scoring_eligible ? "complete"
                                       : all_valid ? "smoke"
                                       : (any_activity || valid_count > 0 || partial_jobs > 0 || duplicate_jobs > 0 || mismatched_jobs > 0) ? "partial"
                                       : "lost";
            const char* const order_label = all_valid ? "balanced" : (old_first_ok >= new_first_ok ? "old-first" : "new-first");
            const char* const tools_out = common_tools[0] != '\0' ? common_tools : "none";
            const char* const profs_out = mixed_all_host_profiles ? "all-host-profiles"
                                          : (common_profiles[0] != '\0' ? common_profiles : "none");
            const uint64_t agg_budget = (uint64_t)valid_count * (uint64_t)plan.per_version_budget_sec;
            SearchBuf row = { 0 };
            char buf[2560];
            snprintf(buf, sizeof(buf),
                     "%s\t%s\t%u\t%" PRIu64 "\t%s\t%s\t%s\t%s\t%s\t%s\t%u\t%" PRIu64 "\t%" PRIu64 "\t%.6f\t%.6f\t%s\t%u\t%u\t%s\t%s\t%u\t%s\n",
                     snapshot_id, plan.cohort_id, plan.snapshot_index, timestamp_utc, plan.revision,
                     plan.old_version_hash, plan.new_version_hash, plan.old_tools_hash, plan.new_tools_hash, plan.modes_hash,
                     plan.cpus, agg_budget, agg_budget, old_cpu_sum, new_cpu_sum, order_label,
                     plan.jobs_per_snapshot, valid_count, tools_out, profs_out, scoring_eligible ? 1 : 0, status);
            search_buf_puts(&row, buf);
            SearchBuf sum = { 0 };
            snprintf(buf, sizeof(buf),
                     "cohort_id\t%s\nsnapshot_id\t%s\nsnapshot_index\t%u\ncpus\t%u\nrevision\t%s\ntimestamp_utc\t%" PRIu64 "\n"
                     "old_version_hash\t%s\nnew_version_hash\t%s\nold_tools_hash\t%s\nnew_tools_hash\t%s\nmodes_hash\t%s\n"
                     "jobs_planned\t%u\njobs_complete\t%u\nscoring_jobs\t%u\nsmoke_jobs\t%u\n"
                     "missing_jobs\t%u\nduplicate_jobs\t%u\nmismatched_jobs\t%u\npartial_jobs\t%u\n"
                     "old_first_complete\t%u\nnew_first_complete\t%u\norder\t%s\n"
                     "budget_sec_each\t%" PRIu64 "\nallocated_cpu_hours_each\t%.4f\nold_cpu_h\t%.6f\nnew_cpu_h\t%.6f\n"
                     "effective_tools\t%s\neffective_profiles\t%s\nscoring_eligible\t%u\nstatus\t%s\n",
                     plan.cohort_id, snapshot_id, plan.snapshot_index, plan.cpus, plan.revision, timestamp_utc,
                     plan.old_version_hash, plan.new_version_hash, plan.old_tools_hash, plan.new_tools_hash, plan.modes_hash,
                     plan.jobs_per_snapshot, valid_count, scoring_jobs, smoke_jobs,
                     missing_jobs, duplicate_jobs, mismatched_jobs, partial_jobs,
                     old_first_ok, new_first_ok, order_label,
                     agg_budget, ((double)agg_budget * (double)plan.cpus) / 3600.0, old_cpu_sum, new_cpu_sum,
                     tools_out, profs_out, scoring_eligible ? 1 : 0, status);
            search_buf_puts(&sum, buf);
            ok = !row.oom && !sum.oom;
            if (ok && out_row != NULL)
            {
                ok = search_write_file(out_row, search_buf_str(&row), row.len);
            }
            else if (ok)
            {
                fputs(search_buf_str(&row), stdout);
            }
            if (ok && out_summary != NULL)
            {
                ok = search_write_file(out_summary, search_buf_str(&sum), sum.len);
            }
            exit_ok = ok && (strcmp(status, "complete") == 0 || (allow_smoke && strcmp(status, "smoke") == 0));
            search_buf_free(&row);
            search_buf_free(&sum);
        }
    }
    for (uint32_t i = 0; i < dir_count; i += 1)
    {
        free(dirs[i]);
    }
    return exit_ok ? 0 : 1;
}

#define BUSTER_SEARCH_MISS_REASONS 7
#define BUSTER_SEARCH_MAX_COMPARE_ROWS 4096

static const char* const search_miss_reason_names[BUSTER_SEARCH_MISS_REASONS] = {
    "no_row",
    "not_generated",
    "wrong_outcome",
    "not_exercised",
    "not_observed",
    "not_exposed",
    "not_enough_time",
};

static int search_find_miss_reason(const char* text)
{
    int idx = -1;
    for (int i = 0; idx < 0 && i < BUSTER_SEARCH_MISS_REASONS; i += 1)
    {
        if (text != NULL && strcmp(text, search_miss_reason_names[i]) == 0)
        {
            idx = i;
        }
    }
    return idx;
}

typedef struct SearchCompareManifest SearchCompareManifest;
struct SearchCompareManifest
{
    char cohort_id[128];
    uint64_t freeze_utc;
    uint64_t entry_start_utc;
    uint64_t entry_end_utc;
    uint64_t detect_end_utc;
    uint64_t snapshot_end_utc;
    uint64_t snapshot_interval_sec;
    SearchVersion old_version;
    char old_revision[64];
    char old_version_hash[65];
    char old_tools_hash[65];
    SearchVersion new_version;
    char new_revision[64];
    char new_version_hash[65];
    char new_tools_hash[65];
    uint64_t cpus_per_job;
    uint64_t budget_per_snapshot_sec;
    uint64_t discover_pct;
    uint64_t shrink_pct;
    uint64_t min_exposed;
};

static bool search_parse_compare_manifest(const char* path, SearchCompareManifest* m)
{
    memset(m, 0, sizeof(*m));
    char* const text = search_read_file(path, NULL);
    bool ok = text != NULL;
    uint32_t seen = 0;
    char* p = text;
    while (ok && p != NULL && *p != '\0')
    {
        char* const nl = strchr(p, '\n');
        if (nl != NULL)
        {
            *nl = '\0';
        }
        ok = strchr(p, '\r') == NULL;
        if (ok && p[0] != '#' && p[0] != '\0')
        {
            char* const tab = strchr(p, '\t');
            ok = tab != NULL && strchr(tab + 1, '\t') == NULL;
            if (ok)
            {
                *tab = '\0';
                const char* const val = tab + 1;
                uint32_t bit = 32;
                if (strcmp(p, "cohort_id") == 0)
                {
                    bit = 0;
                    ok = search_is_simple_token(val) && strlen(val) < sizeof(m->cohort_id);
                    snprintf(m->cohort_id, sizeof(m->cohort_id), "%s", val);
                }
                else if (strcmp(p, "freeze_utc") == 0)
                {
                    bit = 1;
                    ok = search_parse_u64(val, &m->freeze_utc) && m->freeze_utc > 0;
                }
                else if (strcmp(p, "entry_start_utc") == 0)
                {
                    bit = 2;
                    ok = search_parse_u64(val, &m->entry_start_utc);
                }
                else if (strcmp(p, "entry_end_utc") == 0)
                {
                    bit = 3;
                    ok = search_parse_u64(val, &m->entry_end_utc);
                }
                else if (strcmp(p, "detect_end_utc") == 0)
                {
                    bit = 4;
                    ok = search_parse_u64(val, &m->detect_end_utc);
                }
                else if (strcmp(p, "snapshot_end_utc") == 0)
                {
                    bit = 5;
                    ok = search_parse_u64(val, &m->snapshot_end_utc);
                }
                else if (strcmp(p, "snapshot_interval_sec") == 0)
                {
                    bit = 6;
                    ok = search_parse_u64(val, &m->snapshot_interval_sec) && m->snapshot_interval_sec == 21600;
                }
                else if (strcmp(p, "old_version") == 0)
                {
                    bit = 7;
                    ok = search_parse_version(val, &m->old_version);
                }
                else if (strcmp(p, "old_revision") == 0)
                {
                    bit = 8;
                    ok = search_is_simple_token(val) && strlen(val) < sizeof(m->old_revision);
                    snprintf(m->old_revision, sizeof(m->old_revision), "%s", val);
                }
                else if (strcmp(p, "old_version_hash") == 0)
                {
                    bit = 9;
                    ok = search_is_sha256_hex(val);
                    snprintf(m->old_version_hash, sizeof(m->old_version_hash), "%s", val);
                }
                else if (strcmp(p, "new_version") == 0)
                {
                    bit = 10;
                    ok = search_parse_version(val, &m->new_version);
                }
                else if (strcmp(p, "new_revision") == 0)
                {
                    bit = 11;
                    ok = search_is_simple_token(val) && strlen(val) < sizeof(m->new_revision);
                    snprintf(m->new_revision, sizeof(m->new_revision), "%s", val);
                }
                else if (strcmp(p, "new_version_hash") == 0)
                {
                    bit = 12;
                    ok = search_is_sha256_hex(val);
                    snprintf(m->new_version_hash, sizeof(m->new_version_hash), "%s", val);
                }
                else if (strcmp(p, "budget_per_snapshot_sec") == 0)
                {
                    bit = 13;
                    ok = search_parse_u64(val, &m->budget_per_snapshot_sec) && m->budget_per_snapshot_sec > 0;
                }
                else if (strcmp(p, "discover_pct") == 0)
                {
                    bit = 14;
                    ok = search_parse_u64(val, &m->discover_pct) && m->discover_pct == 90;
                }
                else if (strcmp(p, "shrink_pct") == 0)
                {
                    bit = 15;
                    ok = search_parse_u64(val, &m->shrink_pct) && m->shrink_pct == 10;
                }
                else if (strcmp(p, "min_exposed") == 0)
                {
                    bit = 16;
                    ok = search_parse_u64(val, &m->min_exposed) && m->min_exposed >= 1;
                }
                else if (strcmp(p, "old_tools_hash") == 0)
                {
                    bit = 17;
                    ok = search_is_sha256_hex(val);
                    snprintf(m->old_tools_hash, sizeof(m->old_tools_hash), "%s", val);
                }
                else if (strcmp(p, "new_tools_hash") == 0)
                {
                    bit = 18;
                    ok = search_is_sha256_hex(val);
                    snprintf(m->new_tools_hash, sizeof(m->new_tools_hash), "%s", val);
                }
                else if (strcmp(p, "cpus_per_job") == 0)
                {
                    bit = 19;
                    ok = search_parse_u64(val, &m->cpus_per_job) && m->cpus_per_job >= 1 && m->cpus_per_job <= BUSTER_SEARCH_MAX_JOBS;
                }
                else
                {
                    ok = false;
                }
                if (ok)
                {
                    ok = bit < 20 && (seen & ((uint32_t)1 << bit)) == 0;
                    seen |= ((uint32_t)1 << bit);
                }
            }
        }
        if (nl == NULL)
        {
            break;
        }
        p = nl + 1;
    }
    const uint64_t day = 86400;
    ok = ok && seen == (((uint32_t)1 << 20) - 1) &&
         strcmp(m->old_version_hash, m->new_version_hash) != 0 &&
         strcmp(m->old_tools_hash, m->new_tools_hash) != 0 &&
         m->entry_start_utc >= m->freeze_utc &&
         m->entry_end_utc >= m->entry_start_utc + 7 * day &&
         m->detect_end_utc >= m->entry_end_utc + 7 * day &&
         m->snapshot_end_utc >= m->entry_end_utc + day &&
         m->snapshot_end_utc <= m->detect_end_utc;
    free(text);
    return ok;
}

typedef struct SearchSnapRow SearchSnapRow;
struct SearchSnapRow
{
    char id[64];
    uint64_t slot_index;
    uint64_t timestamp_utc;
    bool complete;
    bool eligible;
    bool drifted;
};

typedef struct SearchSnapSummary SearchSnapSummary;
struct SearchSnapSummary
{
    uint64_t total_rows;
    uint64_t complete_snapshots;
    uint64_t lost_snapshots;
    uint64_t smoke_snapshots;
    uint64_t version_drift_snapshots;
    uint64_t old_first_count;
    uint64_t new_first_count;
    uint64_t balanced_count;
    double old_cpu_h;
    double new_cpu_h;
    bool comparison_valid;
    SearchSnapRow* rows;
    uint32_t row_count;
};

static void search_snap_summary_free(SearchSnapSummary* s)
{
    free(s->rows);
    s->rows = NULL;
    s->row_count = 0;
}

static const SearchSnapRow* search_find_snap_row(const SearchSnapSummary* s, const char* id)
{
    const SearchSnapRow* found = NULL;
    for (uint32_t i = 0; found == NULL && i < s->row_count; i += 1)
    {
        if (strcmp(s->rows[i].id, id) == 0)
        {
            found = &s->rows[i];
        }
    }
    return found;
}

static const SearchSnapRow* search_find_snap_by_slot(const SearchSnapSummary* s, uint64_t slot_index)
{
    const SearchSnapRow* found = NULL;
    for (uint32_t i = 0; found == NULL && i < s->row_count; i += 1)
    {
        if (s->rows[i].slot_index == slot_index)
        {
            found = &s->rows[i];
        }
    }
    return found;
}

static bool search_parse_compare_snapshots(const char* path, const SearchCompareManifest* m, SearchSnapSummary* s)
{
    memset(s, 0, sizeof(*s));
    s->comparison_valid = true;
    char* const text = search_read_file(path, NULL);
    s->rows = calloc(BUSTER_SEARCH_MAX_COMPARE_ROWS, sizeof(SearchSnapRow));
    bool ok = text != NULL && s->rows != NULL;
    char* p = text;
    while (ok && p != NULL && *p != '\0')
    {
        char* const nl = strchr(p, '\n');
        if (nl != NULL)
        {
            *nl = '\0';
        }
        ok = strchr(p, '\r') == NULL;
        if (ok && p[0] != '#' && p[0] != '\0')
        {
            char* rest = p;
            const char* cols[22];
            uint32_t c = 0;
            while (c < 22 && rest != NULL)
            {
                cols[c++] = strsep(&rest, "\t");
            }
            uint64_t slot_idx = 0;
            uint64_t ts = 0;
            uint64_t snap_cpus = 0;
            uint64_t old_b = 0;
            uint64_t new_b = 0;
            double old_c = 0.0;
            double new_c = 0.0;
            uint64_t j_plan = 0;
            uint64_t j_comp = 0;
            uint64_t sc_elig = 0;
            ok = c == 22 && rest == NULL &&
                 search_is_simple_token(cols[0]) && strchr(cols[0], ',') == NULL && strlen(cols[0]) < 64 &&
                 strcmp(cols[1], m->cohort_id) == 0 &&
                 search_parse_u64(cols[2], &slot_idx) &&
                 search_parse_u64(cols[3], &ts) && ts >= m->entry_start_utc && ts < m->snapshot_end_utc &&
                 (ts - m->entry_start_utc) / m->snapshot_interval_sec == slot_idx &&
                 m->entry_start_utc + (slot_idx + 1) * m->snapshot_interval_sec <= m->snapshot_end_utc &&
                 search_is_simple_token(cols[4]) &&
                 search_is_sha256_hex(cols[5]) &&
                 search_is_sha256_hex(cols[6]) &&
                 (search_is_sha256_hex(cols[7]) || strcmp(cols[7], "none") == 0) &&
                 (search_is_sha256_hex(cols[8]) || strcmp(cols[8], "none") == 0) &&
                 search_is_sha256_hex(cols[9]) &&
                 search_parse_u64(cols[10], &snap_cpus) && snap_cpus >= 1 && snap_cpus <= BUSTER_SEARCH_MAX_JOBS &&
                 search_parse_u64(cols[11], &old_b) &&
                 search_parse_u64(cols[12], &new_b) &&
                 search_parse_nonneg_double(cols[13], &old_c) &&
                 search_parse_nonneg_double(cols[14], &new_c) &&
                 (strcmp(cols[15], "balanced") == 0 || strcmp(cols[15], "old-first") == 0 || strcmp(cols[15], "new-first") == 0) &&
                 search_parse_u64(cols[16], &j_plan) && j_plan >= 2 && (j_plan % 2) == 0 &&
                 search_parse_u64(cols[17], &j_comp) && j_comp <= j_plan &&
                 search_is_simple_token(cols[18]) &&
                 search_is_simple_token(cols[19]) &&
                 search_parse_u64(cols[20], &sc_elig) && sc_elig <= 1 &&
                 (strcmp(cols[21], "complete") == 0 || strcmp(cols[21], "partial") == 0 ||
                  strcmp(cols[21], "lost") == 0 || strcmp(cols[21], "smoke") == 0) &&
                 s->row_count < BUSTER_SEARCH_MAX_COMPARE_ROWS &&
                 search_find_snap_row(s, cols[0]) == NULL &&
                 search_find_snap_by_slot(s, slot_idx) == NULL;
            if (ok)
            {
                s->total_rows += 1;
                const bool drifted = strcmp(cols[5], m->old_version_hash) != 0 ||
                                     strcmp(cols[6], m->new_version_hash) != 0 ||
                                     strcmp(cols[7], m->old_tools_hash) != 0 ||
                                     strcmp(cols[8], m->new_tools_hash) != 0;
                const bool is_complete = strcmp(cols[21], "complete") == 0;
                const bool is_smoke = strcmp(cols[21], "smoke") == 0;
                if (drifted)
                {
                    s->version_drift_snapshots += 1;
                    s->comparison_valid = false;
                }
                if (is_complete)
                {
                    ok = snap_cpus == m->cpus_per_job &&
                         old_b == new_b && old_b == m->budget_per_snapshot_sec &&
                         search_is_sha256_hex(cols[7]) && search_is_sha256_hex(cols[8]) &&
                         j_comp == j_plan && sc_elig == 1 &&
                         strcmp(cols[15], "balanced") == 0 &&
                         strcmp(cols[18], "gen,calls,tokfuzz,csmith,fuzz") == 0;
                    if (ok && !drifted)
                    {
                        s->complete_snapshots += 1;
                        s->old_cpu_h += old_c;
                        s->new_cpu_h += new_c;
                        s->balanced_count += 1;
                    }
                }
                else if (is_smoke)
                {
                    ok = sc_elig == 0;
                    s->smoke_snapshots += 1;
                }
                else
                {
                    ok = sc_elig == 0;
                    s->lost_snapshots += 1;
                }
                if (ok)
                {
                    SearchSnapRow* const dst = &s->rows[s->row_count++];
                    snprintf(dst->id, sizeof(dst->id), "%s", cols[0]);
                    dst->slot_index = slot_idx;
                    dst->timestamp_utc = ts;
                    dst->complete = is_complete;
                    dst->eligible = is_complete && !drifted;
                    dst->drifted = drifted;
                }
            }
        }
        if (nl == NULL)
        {
            break;
        }
        p = nl + 1;
    }
    free(text);
    return ok;
}

typedef struct SearchFourWayCell SearchFourWayCell;
struct SearchFourWayCell
{
    uint64_t both;
    uint64_t only_old;
    uint64_t only_new;
    uint64_t neither;
    uint64_t old_miss[BUSTER_SEARCH_MISS_REASONS];
    uint64_t new_miss[BUSTER_SEARCH_MISS_REASONS];
};

typedef struct SearchCompareLoss SearchCompareLoss;
struct SearchCompareLoss
{
    char defect_id[64];
    char domain[16];
    char stratum[16];
    char population[16];
    char status[16];
    char new_miss_reason[32];
    char note[256];
};

typedef struct SearchCompareRow SearchCompareRow;
struct SearchCompareRow
{
    char defect_id[64];
    char canonical_id[64];
    int domain;
    int pop;
    bool confirmed;
    uint64_t reported_utc;
    bool is_late;
    uint64_t exposed_snapshots;
    bool full_budget;
    bool judged;
    bool old_found;
    bool new_found;
    int old_miss;
    int new_miss;
    char note[256];
};

typedef struct SearchCompareTable SearchCompareTable;
struct SearchCompareTable
{
    // [domain: 0=compiler, 1=linker][stratum: 0=full, 1=partial][inclusion: 0=all, 1=confirmed][pop: 0=stopped, 1=introduced, 2=older]
    SearchFourWayCell cells[2][2][2][3];
    // [domain][inclusion][pop]
    uint64_t unexposed[2][2][3];
    uint64_t unjudged[2][2][3];
    uint64_t late[2][2][3];
    uint64_t merged_aliases;
    SearchCompareLoss* losses;
    uint32_t loss_count;
    uint32_t loss_cap;
};

static bool search_compare_push_loss(SearchCompareTable* t, const SearchCompareLoss* loss)
{
    bool ok = true;
    if (t->loss_count == t->loss_cap)
    {
        const uint32_t next = t->loss_cap == 0 ? 32 : t->loss_cap * 2;
        SearchCompareLoss* const grown = realloc(t->losses, (size_t)next * sizeof(SearchCompareLoss));
        ok = grown != NULL;
        if (ok)
        {
            t->losses = grown;
            t->loss_cap = next;
        }
    }
    if (ok)
    {
        t->losses[t->loss_count++] = *loss;
    }
    return ok;
}

static bool search_validate_defect_snap_ids(
    const char* csv,
    int pop,
    const SearchCompareManifest* m,
    const SearchSnapSummary* snaps,
    uint64_t* out_complete,
    uint64_t* out_noncomplete,
    uint64_t* out_total,
    uint64_t* out_min_slot,
    uint64_t* out_max_slot,
    const char* old_found_snap,
    bool* out_old_in_list,
    const char* new_found_snap,
    bool* out_new_in_list)
{
    *out_complete = 0;
    *out_noncomplete = 0;
    *out_total = 0;
    *out_min_slot = UINT64_MAX;
    *out_max_slot = 0;
    *out_old_in_list = false;
    *out_new_in_list = false;
    const SearchSnapRow* seen[64];
    uint32_t seen_n = 0;
    bool ok = csv != NULL && csv[0] != '\0' && strcmp(csv, "-") != 0;
    const char* p = csv;
    while (ok && *p != '\0')
    {
        const char* const comma = strchr(p, ',');
        const size_t len = comma != NULL ? (size_t)(comma - p) : strlen(p);
        char id[64];
        ok = len > 0 && len < sizeof(id) && seen_n < 64;
        if (ok)
        {
            memcpy(id, p, len);
            id[len] = '\0';
            const SearchSnapRow* const sr = search_find_snap_row(snaps, id);
            ok = sr != NULL;
            for (uint32_t i = 0; ok && i < seen_n; i += 1)
            {
                ok = seen[i] != sr;
            }
            if (ok)
            {
                seen[seen_n++] = sr;
                const uint64_t max_snap_end = pop == 2 ? m->entry_end_utc : m->snapshot_end_utc;
                ok = sr->timestamp_utc >= m->entry_start_utc &&
                     m->entry_start_utc + (sr->slot_index + 1) * m->snapshot_interval_sec <= max_snap_end;
            }
            if (ok)
            {
                *out_total += 1;
                if (sr->slot_index < *out_min_slot)
                {
                    *out_min_slot = sr->slot_index;
                }
                if (sr->slot_index > *out_max_slot)
                {
                    *out_max_slot = sr->slot_index;
                }
                if (sr->complete)
                {
                    *out_complete += 1;
                    if (old_found_snap != NULL && strcmp(old_found_snap, sr->id) == 0)
                    {
                        *out_old_in_list = true;
                    }
                    if (new_found_snap != NULL && strcmp(new_found_snap, sr->id) == 0)
                    {
                        *out_new_in_list = true;
                    }
                }
                else
                {
                    *out_noncomplete += 1;
                }
            }
        }
        if (comma != NULL)
        {
            ok = ok && comma[1] != '\0';
            p = comma + 1;
        }
        else
        {
            p += len;
        }
    }
    return ok;
}

static bool search_parse_compare_defects(
    const char* path,
    const SearchCompareManifest* m,
    const SearchSnapSummary* snaps,
    SearchCompareTable* t)
{
    static const char* const dom_names[2] = { "compiler", "linker" };
    static const char* const pop_names[3] = { "stopped", "introduced", "older" };
    memset(t, 0, sizeof(*t));
    char* const text = search_read_file(path, NULL);
    SearchCompareRow* const rows = calloc(BUSTER_SEARCH_MAX_COMPARE_ROWS, sizeof(SearchCompareRow));
    uint32_t row_count = 0;
    bool ok = text != NULL && rows != NULL;
    char* p = text;
    while (ok && p != NULL && *p != '\0')
    {
        char* const nl = strchr(p, '\n');
        if (nl != NULL)
        {
            *nl = '\0';
        }
        ok = strchr(p, '\r') == NULL;
        if (ok && p[0] != '#' && p[0] != '\0')
        {
            char* rest = p;
            const char* cols[17];
            uint32_t c = 0;
            while (c < 17 && rest != NULL)
            {
                cols[c++] = strsep(&rest, "\t");
            }
            const int dom = c >= 3 ? (strcmp(cols[2], "compiler") == 0 ? 0 : strcmp(cols[2], "linker") == 0 ? 1 : -1) : -1;
            const int pop = c >= 4 ? (strcmp(cols[3], "stopped") == 0 ? 0 : strcmp(cols[3], "introduced") == 0 ? 1 : strcmp(cols[3], "older") == 0 ? 2 : -1) : -1;
            const bool status_ok = c >= 5 && (strcmp(cols[4], "confirmed") == 0 || strcmp(cols[4], "provisional") == 0);
            uint64_t rep_utc = 0;
            uint64_t exp_snaps = 0;
            uint64_t full_b = 0;
            uint64_t judged = 0;
            uint64_t old_f = 0;
            uint64_t new_f = 0;
            ok = c == 17 && rest == NULL && row_count < BUSTER_SEARCH_MAX_COMPARE_ROWS &&
                 search_is_simple_token(cols[0]) && strlen(cols[0]) < 64 &&
                 search_is_simple_token(cols[1]) && strlen(cols[1]) < 64 &&
                 dom >= 0 && pop >= 0 && status_ok &&
                 search_parse_u64(cols[5], &rep_utc) && rep_utc >= m->entry_start_utc &&
                 search_parse_u64(cols[6], &exp_snaps) &&
                 search_is_simple_token(cols[7]) && strlen(cols[7]) < 1024 &&
                 search_parse_u64(cols[8], &full_b) && full_b <= 1 &&
                 search_parse_u64(cols[9], &judged) && judged <= 1 &&
                 search_parse_u64(cols[10], &old_f) && old_f <= 1 &&
                 search_parse_u64(cols[11], &new_f) && new_f <= 1 &&
                 search_is_simple_token(cols[12]) && strlen(cols[12]) < 64 &&
                 search_is_simple_token(cols[13]) && strlen(cols[13]) < 64;
            for (uint32_t i = 0; ok && i < row_count; i += 1)
            {
                ok = strcmp(rows[i].defect_id, cols[0]) != 0;
            }
            if (ok)
            {
                SearchCompareRow* const r = &rows[row_count++];
                snprintf(r->defect_id, sizeof(r->defect_id), "%s", cols[0]);
                snprintf(r->canonical_id, sizeof(r->canonical_id), "%s", cols[1]);
                r->domain = dom;
                r->pop = pop;
                r->confirmed = strcmp(cols[4], "confirmed") == 0;
                r->reported_utc = rep_utc;
                r->is_late = pop == 1 ? (rep_utc > m->detect_end_utc) : (rep_utc > m->entry_end_utc);
                r->exposed_snapshots = exp_snaps;
                r->full_budget = full_b == 1;
                r->judged = judged == 1;
                r->old_found = old_f == 1;
                r->new_found = new_f == 1;
                r->old_miss = strcmp(cols[14], "-") == 0 ? -1 : search_find_miss_reason(cols[14]);
                r->new_miss = strcmp(cols[15], "-") == 0 ? -1 : search_find_miss_reason(cols[15]);
                snprintf(r->note, sizeof(r->note), "%s", cols[16]);
                const bool is_alias = strcmp(r->canonical_id, "-") != 0;
                if (is_alias)
                {
                    ok = !r->old_found && !r->new_found && r->exposed_snapshots == 0 && !r->full_budget &&
                         strcmp(cols[7], "-") == 0 && strcmp(cols[12], "-") == 0 && strcmp(cols[13], "-") == 0 &&
                         strcmp(cols[14], "-") == 0 && strcmp(cols[15], "-") == 0;
                }
                else if (r->is_late)
                {
                    ok = (strcmp(cols[14], "-") == 0 || r->old_miss >= 0) &&
                         (strcmp(cols[15], "-") == 0 || r->new_miss >= 0);
                }
                else if (!r->judged)
                {
                    ok = !r->old_found && !r->new_found &&
                         strcmp(cols[12], "-") == 0 && strcmp(cols[13], "-") == 0 &&
                         strcmp(cols[14], "-") == 0 && strcmp(cols[15], "-") == 0;
                    if (ok && r->pop != 0 && strcmp(cols[7], "-") != 0)
                    {
                        uint64_t comp_n = 0;
                        uint64_t noncomp_n = 0;
                        uint64_t tot_n = 0;
                        uint64_t min_t = 0;
                        uint64_t max_t = 0;
                        bool old_in = false;
                        bool new_in = false;
                        ok = search_validate_defect_snap_ids(cols[7], r->pop, m, snaps,
                                                             &comp_n, &noncomp_n, &tot_n, &min_t, &max_t,
                                                             NULL, &old_in, NULL, &new_in) &&
                             r->exposed_snapshots == comp_n;
                    }
                }
                else if (r->exposed_snapshots == 0)
                {
                    ok = !r->old_found && !r->new_found && !r->full_budget &&
                         strcmp(cols[12], "-") == 0 && strcmp(cols[13], "-") == 0 &&
                         (strcmp(cols[14], "-") == 0 || r->old_miss == 5) &&
                         (strcmp(cols[15], "-") == 0 || r->new_miss == 5);
                    if (ok && strcmp(cols[7], "-") != 0)
                    {
                        uint64_t comp_n = 0;
                        uint64_t noncomp_n = 0;
                        uint64_t tot_n = 0;
                        uint64_t min_t = 0;
                        uint64_t max_t = 0;
                        bool old_in = false;
                        bool new_in = false;
                        ok = r->pop != 0 &&
                             search_validate_defect_snap_ids(cols[7], r->pop, m, snaps,
                                                             &comp_n, &noncomp_n, &tot_n, &min_t, &max_t,
                                                             NULL, &old_in, NULL, &new_in) &&
                             comp_n == 0;
                    }
                }
                else
                {
                    const bool old_r_ok = r->old_found ? strcmp(cols[14], "-") == 0 : r->old_miss >= 0;
                    const bool new_r_ok = r->new_found ? strcmp(cols[15], "-") == 0 : r->new_miss >= 0;
                    const bool loss_note_ok = !(r->old_found && !r->new_found) || (r->note[0] != '\0' && strcmp(r->note, "-") != 0);
                    ok = old_r_ok && new_r_ok && loss_note_ok;
                    if (ok && r->pop == 0)
                    {
                        ok = r->exposed_snapshots == 1 &&
                             strncmp(cols[7], "pr:", 3) == 0 && cols[7][3] != '\0' && strchr(cols[7], ',') == NULL &&
                             (r->old_found ? strcmp(cols[12], cols[7]) == 0 : strcmp(cols[12], "-") == 0) &&
                             (r->new_found ? strcmp(cols[13], cols[7]) == 0 : strcmp(cols[13], "-") == 0);
                    }
                    else if (ok)
                    {
                        uint64_t comp_n = 0;
                        uint64_t noncomp_n = 0;
                        uint64_t tot_n = 0;
                        uint64_t min_t = 0;
                        uint64_t max_t = 0;
                        bool old_in = false;
                        bool new_in = false;
                        ok = search_validate_defect_snap_ids(cols[7], r->pop, m, snaps,
                                                             &comp_n, &noncomp_n, &tot_n, &min_t, &max_t,
                                                             r->old_found ? cols[12] : NULL, &old_in,
                                                             r->new_found ? cols[13] : NULL, &new_in);
                        ok = ok && comp_n > 0 && r->exposed_snapshots == comp_n &&
                             (r->pop != 1 || tot_n <= 4) &&
                             (r->old_found ? old_in : strcmp(cols[12], "-") == 0) &&
                             (r->new_found ? new_in : strcmp(cols[13], "-") == 0);
                        if (ok && r->full_budget)
                        {
                            ok = noncomp_n == 0 && (r->pop != 1 || comp_n == 4);
                            const uint64_t lo_slot = r->pop == 2 ? 0 : min_t;
                            for (uint64_t s = lo_slot; ok && s <= max_t; s += 1)
                            {
                                const SearchSnapRow* const sr = search_find_snap_by_slot(snaps, s);
                                ok = sr != NULL && sr->complete;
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
    for (uint32_t i = 0; ok && i < row_count; i += 1)
    {
        const SearchCompareRow* const r = &rows[i];
        if (strcmp(r->canonical_id, "-") != 0)
        {
            bool found_target = false;
            for (uint32_t j = 0; j < row_count && !found_target; j += 1)
            {
                if (i != j && strcmp(rows[j].defect_id, r->canonical_id) == 0 &&
                    strcmp(rows[j].canonical_id, "-") == 0 && rows[j].domain == r->domain)
                {
                    found_target = true;
                }
            }
            ok = found_target;
            t->merged_aliases += found_target ? 1 : 0;
        }
        else if (r->is_late)
        {
            t->late[r->domain][0][r->pop] += 1;
            if (r->confirmed)
            {
                t->late[r->domain][1][r->pop] += 1;
            }
        }
        else if (!r->judged)
        {
            t->unjudged[r->domain][0][r->pop] += 1;
            if (r->confirmed)
            {
                t->unjudged[r->domain][1][r->pop] += 1;
            }
        }
        else if (r->exposed_snapshots == 0)
        {
            t->unexposed[r->domain][0][r->pop] += 1;
            if (r->confirmed)
            {
                t->unexposed[r->domain][1][r->pop] += 1;
            }
        }
        else
        {
            const int st = r->full_budget ? 0 : 1;
            const int max_inc = r->confirmed ? 2 : 1;
            for (int inc = 0; inc < max_inc; inc += 1)
            {
                SearchFourWayCell* const cell = &t->cells[r->domain][st][inc][r->pop];
                if (r->old_found && r->new_found)
                {
                    cell->both += 1;
                }
                else if (r->old_found && !r->new_found)
                {
                    cell->only_old += 1;
                    cell->new_miss[r->new_miss] += 1;
                }
                else if (!r->old_found && r->new_found)
                {
                    cell->only_new += 1;
                    cell->old_miss[r->old_miss] += 1;
                }
                else
                {
                    cell->neither += 1;
                    cell->old_miss[r->old_miss] += 1;
                    cell->new_miss[r->new_miss] += 1;
                }
            }
            if (r->old_found && !r->new_found)
            {
                SearchCompareLoss loss = { 0 };
                snprintf(loss.defect_id, sizeof(loss.defect_id), "%s", r->defect_id);
                snprintf(loss.domain, sizeof(loss.domain), "%s", dom_names[r->domain]);
                snprintf(loss.stratum, sizeof(loss.stratum), "%s", r->full_budget ? "full" : "partial");
                snprintf(loss.population, sizeof(loss.population), "%s", pop_names[r->pop]);
                snprintf(loss.status, sizeof(loss.status), "%s", r->confirmed ? "confirmed" : "provisional");
                snprintf(loss.new_miss_reason, sizeof(loss.new_miss_reason), "%s", search_miss_reason_names[r->new_miss]);
                snprintf(loss.note, sizeof(loss.note), "%s", r->note);
                ok = search_compare_push_loss(t, &loss);
            }
        }
    }
    free(rows);
    free(text);
    return ok;
}

static uint64_t search_compare_primary_exposed(const SearchCompareTable* tbl)
{
    uint64_t best = 0;
    for (int pop = 0; pop < 3; pop += 1)
    {
        const SearchFourWayCell* const c = &tbl->cells[0][0][0][pop];
        const uint64_t n = c->both + c->only_old + c->only_new + c->neither;
        if (n > best)
        {
            best = n;
        }
    }
    return best;
}

static uint64_t search_compare_total_exposed(const SearchCompareTable* tbl)
{
    uint64_t total = 0;
    for (int dom = 0; dom < 2; dom += 1)
    {
        for (int st = 0; st < 2; st += 1)
        {
            for (int pop = 0; pop < 3; pop += 1)
            {
                const SearchFourWayCell* const c = &tbl->cells[dom][st][0][pop];
                total += c->both + c->only_old + c->only_new + c->neither;
            }
        }
    }
    return total;
}

static const char* search_compare_checkpoint_status(uint64_t n, uint64_t min_exposed)
{
    return n == 0 ? "empty" : n < min_exposed ? "extend_7d" : "ready_to_score";
}

static const char* search_compare_decision(bool comparison_valid, uint64_t n, const SearchNewcombe* nc)
{
    return !comparison_valid ? "invalid_version_drift"
           : n == 0 ? "no_data"
           : nc->low > 0.0 ? "gain"
           : nc->high < 0.0 ? "loss"
           : "no_difference";
}

static const char* search_compare_sample_status(uint64_t n, uint64_t min_exposed, bool final_after_extension)
{
    return n == 0 ? "empty"
           : n >= min_exposed ? "ready"
           : final_after_extension ? "underpowered_final"
           : "below_min_exposed";
}

static int search_cmd_compare_checkpoint(int argc, char** argv)
{
    const char* manifest_path = NULL;
    const char* snapshots_path = NULL;
    const char* defects_path = NULL;
    const char* out_tsv = NULL;
    const char* out_md = NULL;
    bool ok = true;
    for (int i = 2; ok && i < argc; i += 2)
    {
        const char* const k = argv[i];
        const char* const v = i + 1 < argc ? argv[i + 1] : NULL;
        ok = v != NULL;
        if (!ok)
        {
            fprintf(stderr, "search compare-checkpoint: missing value for %s\n", k);
        }
        else if (strcmp(k, "--manifest") == 0)
        {
            manifest_path = v;
        }
        else if (strcmp(k, "--snapshots") == 0)
        {
            snapshots_path = v;
        }
        else if (strcmp(k, "--defects") == 0)
        {
            defects_path = v;
        }
        else if (strcmp(k, "--out-tsv") == 0)
        {
            out_tsv = v;
        }
        else if (strcmp(k, "--out-md") == 0)
        {
            out_md = v;
        }
        else
        {
            fprintf(stderr, "search compare-checkpoint: unknown option %s\n", k);
            ok = false;
        }
    }
    ok = ok && manifest_path != NULL && snapshots_path != NULL && defects_path != NULL;
    SearchCompareManifest m;
    SearchSnapSummary snaps = { 0 };
    SearchCompareTable tbl = { 0 };
    ok = ok &&
         search_parse_compare_manifest(manifest_path, &m) &&
         search_parse_compare_snapshots(snapshots_path, &m, &snaps) &&
         search_parse_compare_defects(defects_path, &m, &snaps, &tbl);
    if (ok)
    {
        static const char* const dom_names[2] = { "compiler", "linker" };
        static const char* const strat_names[2] = { "full", "partial" };
        static const char* const inc_names[2] = { "all", "confirmed" };
        static const char* const pop_names[3] = { "stopped", "introduced", "older" };
        const uint64_t primary_n = search_compare_primary_exposed(&tbl);
        const uint64_t total_n = search_compare_total_exposed(&tbl);
        const char* const decision = !snaps.comparison_valid
                                         ? "invalid_version_drift"
                                         : total_n == 0 ? "empty"
                                         : primary_n < m.min_exposed ? "extend_7d"
                                         : "ready_to_score";
        const bool order_balanced = snaps.old_first_count == snaps.new_first_count;
        SearchBuf tsv = { 0 };
        SearchBuf md = { 0 };
        char buf[1536];
        snprintf(buf, sizeof(buf),
                 "# blinded_checkpoint\t1\n# cohort_id\t%s\n# freeze_utc\t%" PRIu64 "\n# entry_start_utc\t%" PRIu64 "\n"
                 "# entry_end_utc\t%" PRIu64 "\n# detect_end_utc\t%" PRIu64 "\n# snapshot_end_utc\t%" PRIu64 "\n"
                 "# old_tools_hash\t%s\n# new_tools_hash\t%s\n# cpus_per_job\t%" PRIu64 "\n"
                 "# allocated_cpu_h_per_snapshot\t%.4f\n# min_exposed\t%" PRIu64 "\n# comparison_valid\t%u\n# complete_snapshots\t%" PRIu64 "\n"
                 "# lost_snapshots\t%" PRIu64 "\n# smoke_snapshots\t%" PRIu64 "\n# version_drift_snapshots\t%" PRIu64 "\n"
                 "# order_balanced\t%u\n# old_cpu_h\t%.6f\n# new_cpu_h\t%.6f\n# merged_aliases\t%" PRIu64 "\n"
                 "# primary_exposed_judged\t%" PRIu64 "\n# total_exposed_judged\t%" PRIu64 "\n# checkpoint_decision\t%s\n"
                 "domain\tstratum\tinclusion\tpopulation\texposed_judged\tunexposed\tunjudged\tlate\tcheckpoint_status\n",
                 m.cohort_id, m.freeze_utc, m.entry_start_utc, m.entry_end_utc, m.detect_end_utc, m.snapshot_end_utc,
                 m.old_tools_hash, m.new_tools_hash, m.cpus_per_job,
                 ((double)m.budget_per_snapshot_sec * (double)m.cpus_per_job) / 3600.0,
                 m.min_exposed, snaps.comparison_valid ? 1 : 0, snaps.complete_snapshots,
                 snaps.lost_snapshots, snaps.smoke_snapshots, snaps.version_drift_snapshots,
                 order_balanced ? 1 : 0, snaps.old_cpu_h, snaps.new_cpu_h, tbl.merged_aliases,
                 primary_n, total_n, decision);
        search_buf_puts(&tsv, buf);

        snprintf(buf, sizeof(buf),
                 "# Blinded A8 Extension Checkpoint (`%s`)\n\n"
                 "- **Decision:** `%s` (`primary_exposed_judged=%" PRIu64 "`, `min_exposed=%" PRIu64 "`)\n"
                 "- **Snapshots:** `%" PRIu64 "` complete, `%" PRIu64 "` lost/partial, `%" PRIu64 "` smoke, `%" PRIu64 "` version-drift (`comparison_valid=%u`, `order_balanced=%u`) · **CPU hours:** old=`%.4f`, new=`%.4f` · **Merged aliases:** `%" PRIu64 "`\n"
                 "- **Blinding:** Per-version detection outcomes, intervals and losses are withheld at the checkpoint.\n\n"
                 "| Domain | Stratum | Inclusion | Population | Exposed | Unexposed | Unjudged | Late | Checkpoint |\n"
                 "| --- | --- | --- | --- | ---: | ---: | ---: | ---: | --- |\n",
                 m.cohort_id, decision, primary_n, m.min_exposed,
                 snaps.complete_snapshots, snaps.lost_snapshots, snaps.smoke_snapshots, snaps.version_drift_snapshots,
                 snaps.comparison_valid ? 1 : 0, order_balanced ? 1 : 0,
                 snaps.old_cpu_h, snaps.new_cpu_h, tbl.merged_aliases);
        search_buf_puts(&md, buf);

        for (int dom = 0; dom < 2; dom += 1)
        {
            for (int st = 0; st < 2; st += 1)
            {
                for (int inc = 0; inc < 2; inc += 1)
                {
                    for (int pop = 0; pop < 3; pop += 1)
                    {
                        const SearchFourWayCell* const c = &tbl.cells[dom][st][inc][pop];
                        const uint64_t n = c->both + c->only_old + c->only_new + c->neither;
                        const uint64_t unexp = st == 0 ? tbl.unexposed[dom][inc][pop] : 0;
                        const uint64_t unjud = st == 0 ? tbl.unjudged[dom][inc][pop] : 0;
                        const uint64_t late_n = st == 0 ? tbl.late[dom][inc][pop] : 0;
                        const char* const cstat = search_compare_checkpoint_status(n, m.min_exposed);
                        snprintf(buf, sizeof(buf),
                                 "%s\t%s\t%s\t%s\t%" PRIu64 "\t%" PRIu64 "\t%" PRIu64 "\t%" PRIu64 "\t%s\n",
                                 dom_names[dom], strat_names[st], inc_names[inc], pop_names[pop],
                                 n, unexp, unjud, late_n, cstat);
                        search_buf_puts(&tsv, buf);
                        if (n > 0 || unexp > 0 || unjud > 0 || late_n > 0 || (dom == 0 && st == 0 && inc == 0))
                        {
                            snprintf(buf, sizeof(buf),
                                     "| %s | %s | %s | %s | %" PRIu64 " | %" PRIu64 " | %" PRIu64 " | %" PRIu64 " | `%s` |\n",
                                     dom_names[dom], strat_names[st], inc_names[inc], pop_names[pop],
                                     n, unexp, unjud, late_n, cstat);
                            search_buf_puts(&md, buf);
                        }
                    }
                }
            }
        }
        ok = !tsv.oom && !md.oom;
        if (ok && out_tsv != NULL)
        {
            ok = search_write_file(out_tsv, search_buf_str(&tsv), tsv.len);
        }
        else if (ok)
        {
            fputs(search_buf_str(&tsv), stdout);
        }
        if (ok && out_md != NULL)
        {
            ok = search_write_file(out_md, search_buf_str(&md), md.len);
        }
        search_buf_free(&tsv);
        search_buf_free(&md);
    }
    search_snap_summary_free(&snaps);
    free(tbl.losses);
    return ok ? 0 : 1;
}

static int search_cmd_compare(int argc, char** argv)
{
    const char* manifest_path = NULL;
    const char* snapshots_path = NULL;
    const char* defects_path = NULL;
    const char* out_tsv = NULL;
    const char* out_md = NULL;
    bool final_after_extension = false;
    bool ok = true;
    for (int i = 2; ok && i < argc; )
    {
        const char* const k = argv[i];
        if (strcmp(k, "--final-after-extension") == 0)
        {
            final_after_extension = true;
            i += 1;
            continue;
        }
        const char* const v = i + 1 < argc ? argv[i + 1] : NULL;
        ok = v != NULL;
        if (!ok)
        {
            fprintf(stderr, "search compare: missing value for %s\n", k);
        }
        else if (strcmp(k, "--manifest") == 0)
        {
            manifest_path = v;
        }
        else if (strcmp(k, "--snapshots") == 0)
        {
            snapshots_path = v;
        }
        else if (strcmp(k, "--defects") == 0)
        {
            defects_path = v;
        }
        else if (strcmp(k, "--out-tsv") == 0)
        {
            out_tsv = v;
        }
        else if (strcmp(k, "--out-md") == 0)
        {
            out_md = v;
        }
        else
        {
            fprintf(stderr, "search compare: unknown option %s\n", k);
            ok = false;
        }
        i += 2;
    }
    ok = ok && manifest_path != NULL && snapshots_path != NULL && defects_path != NULL;
    SearchCompareManifest m;
    SearchSnapSummary snaps = { 0 };
    SearchCompareTable tbl = { 0 };
    ok = ok &&
         search_parse_compare_manifest(manifest_path, &m) &&
         search_parse_compare_snapshots(snapshots_path, &m, &snaps) &&
         search_parse_compare_defects(defects_path, &m, &snaps, &tbl);
    if (ok)
    {
        const uint64_t primary_n = search_compare_primary_exposed(&tbl);
        const uint64_t total_n = search_compare_total_exposed(&tbl);
        if (snaps.comparison_valid && total_n > 0 && primary_n < m.min_exposed && !final_after_extension)
        {
            fprintf(stderr,
                    "search compare: blinded A8 checkpoint active (primary_exposed_judged=%" PRIu64 ", total_exposed_judged=%" PRIu64
                    " < min_exposed=%" PRIu64 "); run compare-checkpoint or pass --final-after-extension after the 7-day extension\n",
                    primary_n, total_n, m.min_exposed);
            ok = false;
        }
    }
    if (ok)
    {
        static const char* const dom_names[2] = { "compiler", "linker" };
        static const char* const strat_names[2] = { "full", "partial" };
        static const char* const inc_names[2] = { "all", "confirmed" };
        static const char* const pop_names[3] = { "stopped", "introduced", "older" };
        const bool order_balanced = snaps.old_first_count == snaps.new_first_count;
        SearchBuf tsv = { 0 };
        SearchBuf md = { 0 };
        char buf[2048];
        const double alloc_cpu_h = ((double)m.budget_per_snapshot_sec * (double)m.cpus_per_job) / 3600.0;
        snprintf(buf, sizeof(buf),
                 "# cohort_id\t%s\n# freeze_utc\t%" PRIu64 "\n# entry_start_utc\t%" PRIu64 "\n# entry_end_utc\t%" PRIu64 "\n"
                 "# detect_end_utc\t%" PRIu64 "\n# snapshot_end_utc\t%" PRIu64 "\n# snapshot_interval_sec\t%" PRIu64 "\n"
                 "# old_version\t%s\n# old_revision\t%s\n# old_version_hash\t%s\n# old_tools_hash\t%s\n"
                 "# new_version\t%s\n# new_revision\t%s\n# new_version_hash\t%s\n# new_tools_hash\t%s\n"
                 "# cpus_per_job\t%" PRIu64 "\n# budget_per_snapshot_sec\t%" PRIu64 "\n# allocated_cpu_h_per_snapshot\t%.4f\n# min_exposed\t%" PRIu64 "\n"
                 "# comparison_valid\t%u\n# complete_snapshots\t%" PRIu64 "\n# lost_snapshots\t%" PRIu64 "\n"
                 "# smoke_snapshots\t%" PRIu64 "\n# version_drift_snapshots\t%" PRIu64 "\n# order_balanced\t%u\n"
                 "# old_cpu_h\t%.6f\n# new_cpu_h\t%.6f\n# merged_aliases\t%" PRIu64 "\n"
                 "domain\tstratum\tinclusion\tpopulation\texposed_judged\tboth\tonly_old\tonly_new\tneither\t"
                 "old_rate\told_lo\told_hi\tnew_rate\tnew_lo\tnew_hi\tdiff\tnewcombe95_lo\tnewcombe95_hi\t"
                 "decision\tsample_status\tunexposed\tunjudged\tlate\n",
                 m.cohort_id, m.freeze_utc, m.entry_start_utc, m.entry_end_utc,
                 m.detect_end_utc, m.snapshot_end_utc, m.snapshot_interval_sec,
                 search_version_name(m.old_version), m.old_revision, m.old_version_hash, m.old_tools_hash,
                 search_version_name(m.new_version), m.new_revision, m.new_version_hash, m.new_tools_hash,
                 m.cpus_per_job, m.budget_per_snapshot_sec, alloc_cpu_h, m.min_exposed,
                 snaps.comparison_valid ? 1 : 0, snaps.complete_snapshots, snaps.lost_snapshots,
                 snaps.smoke_snapshots, snaps.version_drift_snapshots, order_balanced ? 1 : 0,
                 snaps.old_cpu_h, snaps.new_cpu_h, tbl.merged_aliases);
        search_buf_puts(&tsv, buf);

        snprintf(buf, sizeof(buf),
                 "# Comparative Four-Way Report (`%s`)\n\n"
                 "- **Old version:** `%s` at `%s` (`%s`, tools `%s`)\n"
                 "- **New version:** `%s` at `%s` (`%s`, tools `%s`)\n"
                 "- **Prospective freeze:** `%" PRIu64 "` · Entry: `%" PRIu64 "`..`%" PRIu64 "` · Detect end: `%" PRIu64 "` · Snapshots end: `%" PRIu64 "`\n"
                 "- **Equal budget:** `%" PRIu64 "s` × `%" PRIu64 "` CPUs = `%.4f` allocated CPU-h per version per 6h snapshot (90%% discover / 10%% shrink) · **Min exposed:** `%" PRIu64 "`\n"
                 "- **Snapshots:** `%" PRIu64 "` complete, `%" PRIu64 "` lost/partial, `%" PRIu64 "` smoke, `%" PRIu64 "` version-drift (`comparison_valid=%u`, `order_balanced=%u`) · **Observed child CPU-h:** old=`%.4f`, new=`%.4f` · **Merged aliases:** `%" PRIu64 "`\n\n"
                 "## Four-way tables (populations kept separate)\n\n"
                 "| Domain | Stratum | Inclusion | Population | Exposed | Both | Only old | Only new | Neither | Old rate (95%% Wilson) | New rate (95%% Wilson) | Diff new-old (95%% Newcombe) | Decision | Sample | Unexposed | Unjudged | Late |\n"
                 "| --- | --- | --- | --- | ---: | ---: | ---: | ---: | ---: | --- | --- | --- | --- | --- | ---: | ---: | ---: |\n",
                 m.cohort_id, search_version_name(m.old_version), m.old_revision, m.old_version_hash, m.old_tools_hash,
                 search_version_name(m.new_version), m.new_revision, m.new_version_hash, m.new_tools_hash,
                 m.freeze_utc, m.entry_start_utc, m.entry_end_utc, m.detect_end_utc, m.snapshot_end_utc,
                 m.budget_per_snapshot_sec, m.cpus_per_job, alloc_cpu_h, m.min_exposed,
                 snaps.complete_snapshots, snaps.lost_snapshots, snaps.smoke_snapshots, snaps.version_drift_snapshots,
                 snaps.comparison_valid ? 1 : 0, order_balanced ? 1 : 0,
                 snaps.old_cpu_h, snaps.new_cpu_h, tbl.merged_aliases);
        search_buf_puts(&md, buf);

        for (int dom = 0; dom < 2; dom += 1)
        {
            for (int st = 0; st < 2; st += 1)
            {
                for (int inc = 0; inc < 2; inc += 1)
                {
                    for (int pop = 0; pop < 3; pop += 1)
                    {
                        const SearchFourWayCell* const c = &tbl.cells[dom][st][inc][pop];
                        const uint64_t n = c->both + c->only_old + c->only_new + c->neither;
                        const SearchWilson wo = search_wilson_95(c->both + c->only_old, n);
                        const SearchWilson wn = search_wilson_95(c->both + c->only_new, n);
                        const SearchNewcombe nc = search_newcombe_paired_95(c->both, c->only_old, c->only_new, c->neither);
                        const char* const dec = search_compare_decision(snaps.comparison_valid, n, &nc);
                        const char* const sstat = search_compare_sample_status(n, m.min_exposed, final_after_extension);
                        const uint64_t unexp = st == 0 ? tbl.unexposed[dom][inc][pop] : 0;
                        const uint64_t unjud = st == 0 ? tbl.unjudged[dom][inc][pop] : 0;
                        const uint64_t late_n = st == 0 ? tbl.late[dom][inc][pop] : 0;
                        snprintf(buf, sizeof(buf),
                                 "%s\t%s\t%s\t%s\t%" PRIu64 "\t%" PRIu64 "\t%" PRIu64 "\t%" PRIu64 "\t%" PRIu64 "\t"
                                 "%.4f\t%.4f\t%.4f\t%.4f\t%.4f\t%.4f\t%.4f\t%.4f\t%.4f\t%s\t%s\t%" PRIu64 "\t%" PRIu64 "\t%" PRIu64 "\n",
                                 dom_names[dom], strat_names[st], inc_names[inc], pop_names[pop],
                                 n, c->both, c->only_old, c->only_new, c->neither,
                                 wo.rate, wo.low, wo.high, wn.rate, wn.low, wn.high,
                                 nc.diff, nc.low, nc.high, dec, sstat, unexp, unjud, late_n);
                        search_buf_puts(&tsv, buf);
                        if (n > 0 || unexp > 0 || unjud > 0 || late_n > 0 || (dom == 0 && st == 0 && inc == 0))
                        {
                            snprintf(buf, sizeof(buf),
                                     "| %s | %s | %s | %s | %" PRIu64 " | %" PRIu64 " | %" PRIu64 " | %" PRIu64 " | %" PRIu64
                                     " | %.4f [%.4f, %.4f] | %.4f [%.4f, %.4f] | %+.4f [%+.4f, %+.4f] | `%s` | `%s` | %" PRIu64 " | %" PRIu64 " | %" PRIu64 " |\n",
                                     dom_names[dom], strat_names[st], inc_names[inc], pop_names[pop],
                                     n, c->both, c->only_old, c->only_new, c->neither,
                                     wo.rate, wo.low, wo.high, wn.rate, wn.low, wn.high,
                                     nc.diff, nc.low, nc.high, dec, sstat, unexp, unjud, late_n);
                            search_buf_puts(&md, buf);
                        }
                    }
                }
            }
        }

        // Miss-reason totals (all exposed judged defects, separated by domain, stratum and population).
        search_buf_puts(&md, "\n## Misses by reason (all exposed judged)\n\n| Domain | Stratum | Population | Side | Reason | Count |\n| --- | --- | --- | --- | --- | ---: |\n");
        bool any_miss = false;
        for (int dom = 0; dom < 2; dom += 1)
        {
            for (int st = 0; st < 2; st += 1)
            {
                for (int pop = 0; pop < 3; pop += 1)
                {
                    const SearchFourWayCell* const c = &tbl.cells[dom][st][0][pop];
                    for (int r = 0; r < BUSTER_SEARCH_MISS_REASONS; r += 1)
                    {
                        if (c->old_miss[r] > 0)
                        {
                            any_miss = true;
                            snprintf(buf, sizeof(buf), "# miss_reason\t%s\t%s\t%s\told\t%s\t%" PRIu64 "\n",
                                     dom_names[dom], strat_names[st], pop_names[pop], search_miss_reason_names[r], c->old_miss[r]);
                            search_buf_puts(&tsv, buf);
                            snprintf(buf, sizeof(buf), "| %s | %s | %s | old | `%s` | %" PRIu64 " |\n",
                                     dom_names[dom], strat_names[st], pop_names[pop], search_miss_reason_names[r], c->old_miss[r]);
                            search_buf_puts(&md, buf);
                        }
                        if (c->new_miss[r] > 0)
                        {
                            any_miss = true;
                            snprintf(buf, sizeof(buf), "# miss_reason\t%s\t%s\t%s\tnew\t%s\t%" PRIu64 "\n",
                                     dom_names[dom], strat_names[st], pop_names[pop], search_miss_reason_names[r], c->new_miss[r]);
                            search_buf_puts(&tsv, buf);
                            snprintf(buf, sizeof(buf), "| %s | %s | %s | new | `%s` | %" PRIu64 " |\n",
                                     dom_names[dom], strat_names[st], pop_names[pop], search_miss_reason_names[r], c->new_miss[r]);
                            search_buf_puts(&md, buf);
                        }
                    }
                }
            }
        }
        if (!any_miss)
        {
            search_buf_puts(&md, "| - | - | - | - | (none) | 0 |\n");
        }

        search_buf_puts(&md, "\n## Losses explained one by one (`only_old`)\n\n| Defect | Domain | Stratum | Population | Status | New miss reason | Explanation |\n| --- | --- | --- | --- | --- | --- | --- |\n");
        if (tbl.loss_count == 0)
        {
            search_buf_puts(&md, "| - | - | - | - | - | - | (none) |\n");
        }
        for (uint32_t i = 0; i < tbl.loss_count; i += 1)
        {
            const SearchCompareLoss* const l = &tbl.losses[i];
            snprintf(buf, sizeof(buf), "# loss\t%s\t%s\t%s\t%s\t%s\t%s\t%s\n",
                     l->defect_id, l->domain, l->stratum, l->population, l->status, l->new_miss_reason, l->note);
            search_buf_puts(&tsv, buf);
            snprintf(buf, sizeof(buf), "| `%s` | %s | %s | %s | %s | `%s` | %s |\n",
                     l->defect_id, l->domain, l->stratum, l->population, l->status, l->new_miss_reason, l->note);
            search_buf_puts(&md, buf);
        }

        ok = !tsv.oom && !md.oom;
        if (ok && out_tsv != NULL)
        {
            ok = search_write_file(out_tsv, search_buf_str(&tsv), tsv.len);
        }
        else if (ok)
        {
            fputs(search_buf_str(&tsv), stdout);
        }
        if (ok && out_md != NULL)
        {
            ok = search_write_file(out_md, search_buf_str(&md), md.len);
        }
        search_buf_free(&tsv);
        search_buf_free(&md);
    }
    search_snap_summary_free(&snaps);
    free(tbl.losses);
    return ok ? 0 : 1;
}

// ---------------------------------------------------------------------------
// 9. Built-in self-test and main
// ---------------------------------------------------------------------------

static int search_self_test(void)
{
    bool ok = true;
    // 1. Glob matching and literal requirement.
    ok = ok && search_glob_match("*-fPIC*", "error: -fPIC is incompatible");
    ok = ok && !search_glob_match("*-fPIC*", "error: -fPIE is incompatible");
    ok = ok && search_glob_match("a?c*e", "abc123e");
    ok = ok && search_glob_match("*", "anything");
    ok = ok && !search_glob_match("exact", "exact2");
    ok = ok && !search_glob_has_literal("**") && !search_glob_has_literal("?*") && search_glob_has_literal("*foo*");
    ok = ok && search_kind_is_defect("bad-outcome");

    // 2. Message normalization and structural signature stability vs separation.
    char n1[512];
    char n2[512];
    char n3[512];
    char k1[65];
    char k2[65];
    char k3[65];
    char s_add1[65];
    char s_add2[65];
    char s_mul[65];
    search_normalize_message("bytes from 0: 01 02 03 04, clang's ff 02 03 04", n1, sizeof(n1));
    search_normalize_message("bytes from 16: aa bb cc dd, clang's 11 22 33 44", n2, sizeof(n2));
    search_normalize_message("the size is 8, clang's 16", n3, sizeof(n3));
    search_program_struct_sig("int f1(void){int x=1;return x+2;}", s_add1);
    search_program_struct_sig("int f2(void){int y=9;return y+4;}", s_add2);
    search_program_struct_sig("int f3(void){int y=7;return y*3;}", s_mul);
    char s_i1[65], s_i2[65], s_f1[65], s_f2[65];
    search_program_struct_sig("static int o0[3] = {1};", s_i1);
    search_program_struct_sig("static int o1[3] = {3};", s_i2);
    search_program_struct_sig("static int o0[3] = {2.9};", s_f1);
    search_program_struct_sig("static int o1[3] = {4.5};", s_f2);
    ok = ok && strcmp(s_i1, s_i2) == 0 && strcmp(s_f1, s_f2) == 0 && strcmp(s_i1, s_f1) != 0;
    ok = ok && strcmp(s_add1, s_add2) == 0 && strcmp(s_add1, s_mul) != 0;
    search_compute_key("wf_gen", "wrong", "expr-O2", n1, s_add1, k1);
    search_compute_key("wf_gen", "wrong", "expr-O2", n2, s_add2, k2);
    search_compute_key("wf_gen", "wrong", "expr-O2", n2, s_mul, k3);
    ok = ok && strcmp(k1, k2) == 0 && strcmp(k1, k3) != 0;

    char c1[512];
    char c2[512];
    search_normalize_message("argument 1 (long) is 0x7ffc1111, not 0x3810", c1, sizeof(c1));
    search_normalize_message("argument 14 (long) is 0x7ffd9999, not 0x4242", c2, sizeof(c2));
    ok = ok && strcmp(c1, c2) == 0 && strcmp(c1, "argument <N> (long) is <HEX>, not <HEX>") == 0;

    char tfm[512];
    search_normalize_message("O0=foo:bar | O2=/dev/shm/wf_tokfuzz_123/w0.c:9: error: expected ';'", tfm, sizeof(tfm));
    ok = ok && strncmp(tfm, "O0=foo:bar | O2=<PATH>: error: expected ';'", 43) == 0;

    // 3. Seed derivation is always non-zero 24-bit and distinct across slots.
    const uint32_t s0 = search_derive_seed("abc123", 42, 1, 0, 0);
    const uint32_t s1 = search_derive_seed("abc123", 42, 1, 1, 0);
    ok = ok && s0 >= 1 && s0 <= BUSTER_SEARCH_SEED_MASK && s1 >= 1 && s1 <= BUSTER_SEARCH_SEED_MASK && s0 != s1;

    // 4. Open-issue key parser handles RFC 8259 \b/\f/\u0000 escapes, skips PRs, and extracts exact 64-hex keys.
    SearchOpenSet open_set = { 0 };
    uint32_t parsed_items = 0;
    char sample_json[1024];
    snprintf(sample_json, sizeof(sample_json),
             "[{\"number\":901,\"body\":\"hi\\b\\f\\u0000\\n<!-- buster-search-key: %s -->\\n\"},"
             "{\"number\":902,\"pull_request\":{},\"body\":\"<!-- buster-search-key: %s -->\"}]",
             k1, k3);
    ok = ok && search_parse_issues_page(sample_json, &open_set, &parsed_items);
    ok = ok && parsed_items == 2 && search_open_set_find(&open_set, k1) == 901 && search_open_set_find(&open_set, k3) == 0;
    search_open_set_free(&open_set);

    // 5. JSON emitter escapes invalid UTF-8 bytes cleanly.
    SearchBuf jbuf = { 0 };
    const char bad_utf8[5] = { 'a', (char)0xFF, (char)0x80, 'b', '\0' };
    search_buf_append_json(&jbuf, bad_utf8);
    ok = ok && strcmp(search_buf_str(&jbuf), "\"a\\u00ff\\u0080b\"") == 0;
    search_buf_free(&jbuf);

    // 6. Issue body defuses injected search key markers and enlarges backtick fences.
    SearchCandidate inj = { 0 };
    snprintf(inj.key, sizeof(inj.key), "%s", k1);
    snprintf(inj.tool, sizeof(inj.tool), "wf_gen");
    snprintf(inj.kind, sizeof(inj.kind), "wrong");
    snprintf(inj.cause, sizeof(inj.cause), "expr-O0");
    snprintf(inj.profiles_seen, sizeof(inj.profiles_seen), "v3/base/plain");
    snprintf(inj.mode_cmd, sizeof(inj.mode_cmd), "buster cc -O0");
    inj.token = "expr:1";
    snprintf(inj.message, sizeof(inj.message), "msg");
    snprintf(inj.norm_msg, sizeof(inj.norm_msg), "msg");
    char evil_prog[256];
    snprintf(evil_prog, sizeof(evil_prog), "```c\n<!-- buster-search-key: %s -->\n```", k3);
    inj.program = evil_prog;
    inj.hits = 1;
    SearchBuf body = { 0 };
    search_build_issue_body(&inj, "rev1", "vh1", "mh1", &body);
    SearchOpenSet body_set = { 0 };
    search_extract_keys_from_body(search_buf_str(&body), 55, &body_set);
    ok = ok && strstr(search_buf_str(&body), "````c\n") != NULL &&
         search_open_set_find(&body_set, k1) == 55 &&
         search_open_set_find(&body_set, k3) == 0;
    search_open_set_free(&body_set);
    search_buf_free(&body);

    // 7. Merge queue JSON parser.
    uint64_t qn = 99;
    ok = ok && search_parse_merge_queue_count("{\"data\":{\"repository\":{\"mergeQueue\":{\"entries\":{\"totalCount\":0}}}}}", &qn) && qn == 0;
    ok = ok && search_parse_merge_queue_count("{\"data\":{\"repository\":{\"mergeQueue\":{\"entries\":{\"totalCount\":3}}}}}", &qn) && qn == 3;
    ok = ok && search_parse_merge_queue_count("{\"data\":{\"repository\":{\"mergeQueue\":null}}}", &qn) && qn == 0;
    ok = ok && !search_parse_merge_queue_count("{\"errors\":[{\"message\":\"boom\"}]}", &qn);

    // 8. Wilson 95% score interval bounds (published Newcombe 1998 values) and paired Newcombe 1998 method 10.
    const SearchWilson w = search_wilson_95(4, 10);
    const SearchWilson w1 = search_wilson_95(81, 263);
    const SearchWilson w2 = search_wilson_95(15, 148);
    const SearchWilson w3 = search_wilson_95(0, 20);
    const SearchWilson w4 = search_wilson_95(20, 20);
    ok = ok && fabs(w.rate - 0.4) < 1e-6 && fabs(w.low - 0.1682) < 0.001 && fabs(w.high - 0.6873) < 0.001;
    ok = ok && fabs(w1.low - 0.2553) < 0.0001 && fabs(w1.high - 0.3662) < 0.0001;
    ok = ok && fabs(w2.low - 0.0624) < 0.0001 && fabs(w2.high - 0.1605) < 0.0001;
    ok = ok && w3.low == 0.0 && fabs(w3.high - 0.1611) < 0.0001;
    ok = ok && fabs(w4.low - 0.8389) < 0.0001 && w4.high == 1.0;
    const SearchNewcombe nc_pub = search_newcombe_paired_95(36, 2, 12, 0);
    const SearchNewcombe nc_a = search_newcombe_paired_95(30, 4, 14, 52);
    const SearchNewcombe nc_b = search_newcombe_paired_95(30, 14, 4, 52);
    const SearchNewcombe nc_eq = search_newcombe_paired_95(10, 0, 0, 10);
    const SearchNewcombe nc_zero = search_newcombe_paired_95(0, 0, 0, 0);
    ok = ok && fabs(nc_pub.diff - 0.2) < 1e-9 && fabs(nc_pub.low - 0.0569) < 0.0001 && fabs(nc_pub.high - 0.3404) < 0.0001;
    ok = ok && fabs(nc_a.low + nc_b.high) < 1e-12 && fabs(nc_a.high + nc_b.low) < 1e-12 && nc_a.low < 0.1 && nc_a.high > 0.1;
    ok = ok && nc_eq.diff == 0.0 && nc_eq.low < 0.0 && nc_eq.high > 0.0 && nc_zero.diff == 0.0 && nc_zero.low == 0.0 && nc_zero.high == 0.0;
    ok = ok && strcmp(search_compare_decision(true, 50, &nc_pub), "gain") == 0 &&
         strcmp(search_compare_decision(false, 50, &nc_pub), "invalid_version_drift") == 0 &&
         strcmp(search_compare_decision(true, 20, &nc_eq), "no_difference") == 0 &&
         strcmp(search_compare_decision(true, 0, &nc_zero), "no_data") == 0;
    const SearchNewcombe nc_loss = search_newcombe_paired_95(36, 12, 2, 0);
    ok = ok && strcmp(search_compare_decision(true, 50, &nc_loss), "loss") == 0;

    // 9. Full-bucket overflow isolates unseen structures in both length orders without mutating existing candidates,
    // and same-struct representative replacement keeps keys and evidence consistent.
    {
        static const char* const progs[16] = {
            "static int o0[3] = {1 + 2 + 3};",
            "static int o1[3] = {1 - 2};",
            "static int o2[3] = {1 * 2};",
            "static int o3[3] = {1 / 2};",
            "static int o4[3] = {1 % 2};",
            "static int o5[3] = {1 ^ 2};",
            "static int o6[3] = {1 & 2};",
            "static int o7[3] = {1 | 2};",
            "static int o8[3] = {1 << 2};",
            "static int o9[3] = {1 >> 2};",
            "static int o10[3] = {~1};",
            "static int o11[3] = {-1};",
            "static int o12[3] = {'a'};",
            "static int o13[3] = {sizeof(int)};",
            "static int o14[3] = {1 ? 2 : 3};",
            "static int o15[3] = {(short)7};",
        };
        char bkey[65];
        search_compute_key("wf_gen", "wrong", "init-O0", "bytes from <N>: <HEX>, clang's <HEX>", NULL, bkey);
        SearchCandList list = { 0 };
        for (uint32_t idx = 0; idx < 16; idx += 1)
        {
            char ssig[65];
            char rsig[65];
            SearchCandidate inc = { 0 };
            search_program_struct_sig(progs[idx], ssig);
            (void)search_sha256_bytes(progs[idx], strlen(progs[idx]), rsig);
            search_compute_key("wf_gen", "wrong", "init-O0", "bytes from <N>: <HEX>, clang's <HEX>", rsig, inc.key);
            snprintf(inc.bucket_key, sizeof(inc.bucket_key), "%s", bkey);
            search_compute_key("wf_gen", "wrong", "init-O0", "bytes from <N>: <HEX>, clang's <HEX>", ssig, inc.struct_key);
            snprintf(inc.tool, sizeof(inc.tool), "wf_gen");
            snprintf(inc.kind, sizeof(inc.kind), "wrong");
            snprintf(inc.cause, sizeof(inc.cause), "init-O0");
            snprintf(inc.profile, sizeof(inc.profile), "v3/base/plain");
            snprintf(inc.profiles_seen, sizeof(inc.profiles_seen), "v3/base/plain");
            snprintf(inc.level, sizeof(inc.level), "O0");
            snprintf(inc.mode_cmd, sizeof(inc.mode_cmd), "buster cc -O0");
            snprintf(inc.norm_msg, sizeof(inc.norm_msg), "bytes from <N>: <HEX>, clang's <HEX>");
            snprintf(inc.message, sizeof(inc.message), "bytes from 0: 01, clang's 02");
            inc.token = "init:tok";
            inc.replay_cmd = "wf_gen replay init:tok";
            inc.program = (char*)progs[idx];
            inc.hits = 1;
            bool ov = false;
            ok = ok && search_cand_upsert(&list, &inc, BUSTER_SEARCH_BUCKET_WITNESSES, &ov) != NULL && !ov;
        }
        char orig_key[65];
        char orig_skey[65];
        snprintf(orig_key, sizeof(orig_key), "%s", list.items[0].key);
        snprintf(orig_skey, sizeof(orig_skey), "%s", list.items[0].struct_key);
        static const char* const ov_progs[2] = {
            "static int o_long[3] = {1 + 2 + 3 + 4 + 5 + 6 + 7};",
            "static int x={2.9};",
        };
        static const char* const ov_profs[2] = { "v3/v3/plain", "v3/v4/pie" };
        for (uint32_t j = 0; j < 2; j += 1)
        {
            char ssig[65];
            char rsig[65];
            SearchCandidate inc = { 0 };
            search_program_struct_sig(ov_progs[j], ssig);
            (void)search_sha256_bytes(ov_progs[j], strlen(ov_progs[j]), rsig);
            search_compute_key("wf_gen", "wrong", "init-O0", "bytes from <N>: <HEX>, clang's <HEX>", rsig, inc.key);
            snprintf(inc.bucket_key, sizeof(inc.bucket_key), "%s", bkey);
            search_compute_key("wf_gen", "wrong", "init-O0", "bytes from <N>: <HEX>, clang's <HEX>", ssig, inc.struct_key);
            snprintf(inc.tool, sizeof(inc.tool), "wf_gen");
            snprintf(inc.kind, sizeof(inc.kind), "wrong");
            snprintf(inc.cause, sizeof(inc.cause), "init-O0");
            snprintf(inc.profile, sizeof(inc.profile), "%s", ov_profs[j]);
            snprintf(inc.profiles_seen, sizeof(inc.profiles_seen), "%s", ov_profs[j]);
            snprintf(inc.level, sizeof(inc.level), "O0");
            snprintf(inc.mode_cmd, sizeof(inc.mode_cmd), "buster cc -O0");
            snprintf(inc.norm_msg, sizeof(inc.norm_msg), "bytes from <N>: <HEX>, clang's <HEX>");
            snprintf(inc.message, sizeof(inc.message), "bytes from 0: 03, clang's 04");
            inc.token = "init:ov";
            inc.replay_cmd = "wf_gen replay init:ov";
            inc.program = (char*)ov_progs[j];
            inc.hits = 1;
            bool ov = false;
            ok = ok && search_cand_upsert(&list, &inc, BUSTER_SEARCH_BUCKET_WITNESSES, &ov) == NULL && ov;
        }
        // Repeat the original first input: count must reflect ONLY its own 2 hits and original profile/program/keys.
        {
            SearchCandidate rep = { 0 };
            snprintf(rep.key, sizeof(rep.key), "%s", orig_key);
            snprintf(rep.bucket_key, sizeof(rep.bucket_key), "%s", bkey);
            snprintf(rep.struct_key, sizeof(rep.struct_key), "%s", orig_skey);
            snprintf(rep.tool, sizeof(rep.tool), "wf_gen");
            snprintf(rep.kind, sizeof(rep.kind), "wrong");
            snprintf(rep.cause, sizeof(rep.cause), "init-O0");
            snprintf(rep.profile, sizeof(rep.profile), "v3/base/plain");
            snprintf(rep.profiles_seen, sizeof(rep.profiles_seen), "v3/base/plain");
            snprintf(rep.level, sizeof(rep.level), "O0");
            snprintf(rep.mode_cmd, sizeof(rep.mode_cmd), "buster cc -O0");
            snprintf(rep.norm_msg, sizeof(rep.norm_msg), "bytes from <N>: <HEX>, clang's <HEX>");
            snprintf(rep.message, sizeof(rep.message), "bytes from 0: 01, clang's 02");
            rep.token = "init:tok";
            rep.replay_cmd = "wf_gen replay init:tok";
            rep.program = (char*)progs[0];
            rep.hits = 1;
            bool ov = true;
            ok = ok && search_cand_upsert(&list, &rep, BUSTER_SEARCH_BUCKET_WITNESSES, &ov) == &list.items[0] && !ov;
        }
        ok = ok && list.count == 16 &&
             list.items[0].hits == 2 &&
             strcmp(list.items[0].profiles_seen, "v3/base/plain") == 0 &&
             strcmp(list.items[0].program, progs[0]) == 0 &&
             strcmp(list.items[0].key, orig_key) == 0 &&
             strcmp(list.items[0].struct_key, orig_skey) == 0;
        // Shorter same-struct witness at capacity merges into matching struct and updates key consistently.
        {
            static const char shorter_same[] = "static int z[3]={1+2+3};";
            char ssig[65];
            char rsig[65];
            SearchCandidate sh = { 0 };
            search_program_struct_sig(shorter_same, ssig);
            (void)search_sha256_bytes(shorter_same, strlen(shorter_same), rsig);
            search_compute_key("wf_gen", "wrong", "init-O0", "bytes from <N>: <HEX>, clang's <HEX>", rsig, sh.key);
            snprintf(sh.bucket_key, sizeof(sh.bucket_key), "%s", bkey);
            search_compute_key("wf_gen", "wrong", "init-O0", "bytes from <N>: <HEX>, clang's <HEX>", ssig, sh.struct_key);
            snprintf(sh.tool, sizeof(sh.tool), "wf_gen");
            snprintf(sh.kind, sizeof(sh.kind), "wrong");
            snprintf(sh.cause, sizeof(sh.cause), "init-O0");
            snprintf(sh.profile, sizeof(sh.profile), "v3/base/plain");
            snprintf(sh.profiles_seen, sizeof(sh.profiles_seen), "v3/base/plain");
            snprintf(sh.level, sizeof(sh.level), "O0");
            snprintf(sh.mode_cmd, sizeof(sh.mode_cmd), "buster cc -O0");
            snprintf(sh.norm_msg, sizeof(sh.norm_msg), "bytes from <N>: <HEX>, clang's <HEX>");
            snprintf(sh.message, sizeof(sh.message), "bytes from 0: 01, clang's 02");
            sh.token = "init:short";
            sh.replay_cmd = "wf_gen replay init:short";
            sh.program = (char*)shorter_same;
            sh.hits = 1;
            bool ov = true;
            ok = ok && search_cand_upsert(&list, &sh, BUSTER_SEARCH_BUCKET_WITNESSES, &ov) == &list.items[0] && !ov &&
                 list.items[0].hits == 3 &&
                 strcmp(list.items[0].key, sh.key) == 0 &&
                 strcmp(list.items[0].struct_key, orig_skey) == 0 &&
                 strcmp(list.items[0].program, shorter_same) == 0 &&
                 strcmp(list.items[0].token, "init:short") == 0;
        }
        search_cand_list_free(&list);
    }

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
    else if (strcmp(cmd, "version-hash") == 0)
    {
        status = search_cmd_version_hash(argc, argv);
    }
    else if (strcmp(cmd, "tool-record") == 0)
    {
        status = search_cmd_tool_record(argc, argv);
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
    else if (strcmp(cmd, "compare-plan") == 0)
    {
        status = search_cmd_compare_plan(argc, argv);
    }
    else if (strcmp(cmd, "compare-run") == 0)
    {
        status = search_cmd_compare_run(argc, argv);
    }
    else if (strcmp(cmd, "compare-aggregate") == 0)
    {
        status = search_cmd_compare_aggregate(argc, argv);
    }
    else if (strcmp(cmd, "compare-checkpoint") == 0)
    {
        status = search_cmd_compare_checkpoint(argc, argv);
    }
    else if (strcmp(cmd, "compare") == 0)
    {
        status = search_cmd_compare(argc, argv);
    }
    else if (strcmp(cmd, "--self-test") == 0 && argc == 2)
    {
        status = search_self_test();
    }
    else
    {
        fprintf(stderr, "usage: search host | version-hash ... | tool-record ... | plan ... | run ... | report ... | cohort ... | compare-plan ... | compare-run ... | compare-aggregate ... | compare-checkpoint ... | compare ... | --self-test\n");
    }
    return status;
}
