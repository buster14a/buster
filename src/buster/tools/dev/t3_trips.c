// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// T3.1 trip counts (#4969): instruments the scans the T3 census found in a preprocessed unit, so that a run of the
// program records how many elements each scan examined.
//
//   wf_t3_trips instrument UNIT.i CENSUS.tsv FIRST_ID OUT.c MAP.tsv
//       Rewrites UNIT.i into OUT.c. CENSUS.tsv is wf_opt_b1_test --file UNIT.i --t3-report's output for the same file;
//       its rows whose unit column is UNIT.i and whose verdict is `scan` are instrumented. Each gets a global id from
//       FIRST_ID up, appended to MAP.tsv with the census row. Prints the next free id.
//   wf_t3_trips report MAP.tsv COUNTS.tsv
//       Joins the counts a run wrote (WF_T3_OUT, src/buster/tools/dev/t3_trips_rt.c) with MAP.tsv and prints the
//       histogram of bytes examined per scan execution, by predicate form and in all.
//
// Mapping: B1 creates a loop's header at its keyword (`while`, `for`, `do`), so a function's k-th natural loop header
// in block order is its k-th loop keyword in the source, a do-while's closing `while` excluded. A function is skipped
// when its keyword count differs from its census loop count (loops made by goto) or it has a do without braces.
// Rewrite, a single statement for a single statement: the loop gets the prefix `switch (__t3_enter(G)) default: `,
// which flushes the previous execution's count, and its condition becomes `__t3_tick(G) && (C)`, which counts tests.
// A case label of an enclosing switch inside the loop would rebind to the prefix's switch, but such a loop has a
// second entry and the census never calls it a scan. The tool is a measurement harness, not part of the compiler.

#define _GNU_SOURCE
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define BUSTER_T3T_MAX_ROWS 65536u
#define BUSTER_T3T_FIELD_MAX 256u
#define BUSTER_T3T_BUCKETS 24u
#define BUSTER_T3T_BYTE_BUCKETS 10u

enum T3tTokKind
{
    T3T_TOK_IDENT = 0,
    T3T_TOK_PUNCT = 1,
    T3T_TOK_OTHER = 2,
};

typedef struct T3tTok T3tTok;
struct T3tTok
{
    uint32_t off;
    uint32_t len;
    uint32_t match;
    uint8_t kind;
    uint8_t pad0[3];
};

typedef struct T3tRow T3tRow;
struct T3tRow
{
    char unit[BUSTER_T3T_FIELD_MAX];
    char fn[BUSTER_T3T_FIELD_MAX];
    char rest[BUSTER_T3T_FIELD_MAX];
    uint32_t ordinal;
    bool scan;
};

typedef struct T3tEdit T3tEdit;
struct T3tEdit
{
    uint32_t off;
    uint32_t seq;
    char text[64];
};

typedef struct T3tFile T3tFile;
struct T3tFile
{
    char* text;
    size_t len;
    T3tTok* toks;
    uint32_t tok_count;
    T3tEdit* edits;
    uint32_t edit_count;
    uint32_t edit_cap;
};

static bool t3t_read_file(const char* path, char** out, size_t* out_len)
{
    bool ok = false;
    FILE* const f = fopen(path, "rb");
    if (f != NULL)
    {
        if (fseek(f, 0, SEEK_END) == 0)
        {
            const long n = ftell(f);
            if (n >= 0 && fseek(f, 0, SEEK_SET) == 0)
            {
                char* const buf = (char*)malloc((size_t)n + 1u);
                if (buf != NULL && fread(buf, 1u, (size_t)n, f) == (size_t)n)
                {
                    buf[n] = '\0';
                    *out = buf;
                    *out_len = (size_t)n;
                    ok = true;
                }
                else
                {
                    free(buf);
                }
            }
        }
        fclose(f);
    }
    return ok;
}

static bool t3t_is_ident_start(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == '$';
}

static bool t3t_is_ident_char(char c)
{
    return t3t_is_ident_start(c) || (c >= '0' && c <= '9');
}

// Tokens of preprocessed C: identifiers, single-character punctuators, and numbers, strings and character constants
// as opaque tokens; line markers are skipped.
static bool t3t_tokenize(T3tFile* f)
{
    size_t cap = f->len / 2u + 16u;
    f->toks = (T3tTok*)malloc(cap * sizeof(T3tTok));
    size_t i = 0u;
    bool line_start = true;
    uint32_t n = 0u;
    bool ok = f->toks != NULL;
    while (ok && i < f->len)
    {
        const char c = f->text[i];
        if (c == '\n')
        {
            line_start = true;
            i += 1u;
        }
        else if (c == ' ' || c == '\t' || c == '\r' || c == '\f' || c == '\v')
        {
            i += 1u;
        }
        else if (c == '#' && line_start)
        {
            while (i < f->len && f->text[i] != '\n')
            {
                i += 1u;
            }
        }
        else
        {
            line_start = false;
            const size_t start = i;
            uint8_t kind = T3T_TOK_OTHER;
            if (t3t_is_ident_start(c))
            {
                while (i < f->len && t3t_is_ident_char(f->text[i]))
                {
                    i += 1u;
                }
                kind = T3T_TOK_IDENT;
            }
            else if ((c >= '0' && c <= '9') || (c == '.' && i + 1u < f->len && f->text[i + 1u] >= '0' && f->text[i + 1u] <= '9'))
            {
                while (i < f->len && (t3t_is_ident_char(f->text[i]) || f->text[i] == '.' ||
                                      ((f->text[i] == '+' || f->text[i] == '-') &&
                                       (f->text[i - 1u] == 'e' || f->text[i - 1u] == 'E' || f->text[i - 1u] == 'p' || f->text[i - 1u] == 'P'))))
                {
                    i += 1u;
                }
            }
            else if (c == '"' || c == '\'')
            {
                i += 1u;
                while (i < f->len && f->text[i] != c && f->text[i] != '\n')
                {
                    i += f->text[i] == '\\' ? 2u : 1u;
                }
                i += 1u;
            }
            else
            {
                i += 1u;
                kind = T3T_TOK_PUNCT;
            }
            if (n == cap)
            {
                cap *= 2u;
                T3tTok* const grown = (T3tTok*)realloc(f->toks, cap * sizeof(T3tTok));
                ok = grown != NULL;
                f->toks = ok ? grown : f->toks;
            }
            if (ok)
            {
                f->toks[n].off = (uint32_t)start;
                f->toks[n].len = (uint32_t)((i < f->len ? i : f->len) - start);
                f->toks[n].match = UINT32_MAX;
                f->toks[n].kind = kind;
                n += 1u;
            }
        }
    }
    f->tok_count = n;
    return ok;
}

static bool t3t_is(const T3tFile* f, uint32_t t, const char* s)
{
    const size_t n = strlen(s);
    return t < f->tok_count && f->toks[t].len == n && memcmp(f->text + f->toks[t].off, s, n) == 0;
}

// Pair (), [] and {} with an explicit stack.
static bool t3t_match_brackets(T3tFile* f)
{
    uint32_t* const stack = (uint32_t*)malloc(((size_t)f->tok_count + 1u) * sizeof(uint32_t));
    uint32_t top = 0u;
    bool ok = stack != NULL;
    for (uint32_t t = 0u; t < f->tok_count && ok; t += 1u)
    {
        if (f->toks[t].kind == T3T_TOK_PUNCT)
        {
            const char c = f->text[f->toks[t].off];
            if (c == '(' || c == '[' || c == '{')
            {
                stack[top] = t;
                top += 1u;
            }
            else if (c == ')' || c == ']' || c == '}')
            {
                if (top == 0u)
                {
                    ok = false;
                }
                else
                {
                    top -= 1u;
                    f->toks[stack[top]].match = t;
                    f->toks[t].match = stack[top];
                }
            }
        }
    }
    free(stack);
    return ok && top == 0u;
}

static bool t3t_add_edit(T3tFile* f, uint32_t off, const char* text)
{
    bool ok = true;
    if (f->edit_count == f->edit_cap)
    {
        const uint32_t cap = f->edit_cap != 0u ? f->edit_cap * 2u : 256u;
        T3tEdit* const grown = (T3tEdit*)realloc(f->edits, (size_t)cap * sizeof(T3tEdit));
        ok = grown != NULL;
        if (ok)
        {
            f->edits = grown;
            f->edit_cap = cap;
        }
    }
    if (ok)
    {
        T3tEdit* const e = &f->edits[f->edit_count];
        e->off = off;
        e->seq = f->edit_count;
        snprintf(e->text, sizeof(e->text), "%s", text);
        f->edit_count += 1u;
    }
    return ok;
}

static int t3t_cmp_edit(const void* a, const void* b)
{
    const T3tEdit* const x = (const T3tEdit*)a;
    const T3tEdit* const y = (const T3tEdit*)b;
    int r = 0;
    if (x->off != y->off)
    {
        r = x->off < y->off ? -1 : 1;
    }
    else if (x->seq != y->seq)
    {
        r = x->seq < y->seq ? -1 : 1;
    }
    return r;
}

static uint32_t t3t_read_rows(const char* path, T3tRow* rows, uint32_t max_rows)
{
    uint32_t n = 0u;
    FILE* const f = fopen(path, "r");
    char line[4096];
    while (f != NULL && n < max_rows && fgets(line, (int)sizeof(line), f) != NULL)
    {
        size_t ll = strlen(line);
        while (ll > 0u && (line[ll - 1u] == '\n' || line[ll - 1u] == '\r'))
        {
            ll -= 1u;
            line[ll] = '\0';
        }
        char* fields[16];
        uint32_t nf = 0u;
        char* save = NULL;
        for (char* tok = strtok_r(line, "\t", &save); tok != NULL && nf < 16u; tok = strtok_r(NULL, "\t", &save))
        {
            fields[nf] = tok;
            nf += 1u;
        }
        if (nf >= 10u)
        {
            T3tRow* const r = &rows[n];
            snprintf(r->unit, sizeof(r->unit), "%s", fields[0]);
            snprintf(r->fn, sizeof(r->fn), "%s", fields[1]);
            r->ordinal = (uint32_t)strtoul(fields[2], NULL, 10);
            r->scan = strcmp(fields[5], "scan") == 0;
            // form, element size, IV kind, bounded or sentinel
            snprintf(r->rest, sizeof(r->rest), "%s\t%s\t%s\t%s", fields[6], fields[7], fields[8], fields[9]);
            n += 1u;
        }
    }
    if (f != NULL)
    {
        fclose(f);
    }
    return n;
}

// The function definitions at file scope: `{` at depth 0 right after a `)`, with no `=` since the last declaration.
// The name is the identifier before the first `(` that is not an attribute, asm or typeof.
static bool t3t_fn_name(const T3tFile* f, uint32_t decl_start, uint32_t brace, uint32_t* out_name)
{
    bool ok = brace > decl_start && t3t_is(f, brace - 1u, ")");
    uint32_t name = UINT32_MAX;
    for (uint32_t t = decl_start; t < brace && ok; t += 1u)
    {
        if (t3t_is(f, t, "="))
        {
            ok = false;
        }
        else if (t3t_is(f, t, "(") && name == UINT32_MAX)
        {
            const bool attr = t > decl_start && (t3t_is(f, t - 1u, "__attribute__") || t3t_is(f, t - 1u, "__asm__") ||
                                                 t3t_is(f, t - 1u, "asm") || t3t_is(f, t - 1u, "__typeof__") ||
                                                 t3t_is(f, t - 1u, "__declspec") || t3t_is(f, t - 1u, "_Alignas"));
            if (!attr && t > decl_start && f->toks[t - 1u].kind == T3T_TOK_IDENT)
            {
                name = t - 1u;
            }
            if (f->toks[t].match != UINT32_MAX)
            {
                t = f->toks[t].match;
            }
        }
        else if (t3t_is(f, t, "(") && f->toks[t].match != UINT32_MAX)
        {
            t = f->toks[t].match;
        }
    }
    *out_name = name;
    return ok && name != UINT32_MAX;
}

typedef struct T3tLoopTok T3tLoopTok;
struct T3tLoopTok
{
    uint32_t keyword;
    uint32_t cond_open;
    uint32_t cond_close;
    uint32_t for_first_semi;
    uint32_t for_second_semi;
    uint8_t kind;
};

#define BUSTER_T3T_MAX_LOOPS 4096u

// The loop keywords of a body in order, each with its condition's tokens. Returns false for a body the mapping
// cannot follow (an unbraced do, an unbalanced for header).
static bool t3t_body_loops(const T3tFile* f, uint32_t open, uint32_t close, T3tLoopTok* loops, uint32_t* out_count)
{
    uint32_t do_close[BUSTER_T3T_MAX_LOOPS];
    uint32_t do_index[BUSTER_T3T_MAX_LOOPS];
    uint32_t do_top = 0u;
    uint32_t n = 0u;
    bool ok = true;
    for (uint32_t t = open + 1u; t < close && ok; t += 1u)
    {
        if (f->toks[t].kind != T3T_TOK_IDENT)
        {
            continue;
        }
        const bool is_while = t3t_is(f, t, "while");
        const bool is_for = t3t_is(f, t, "for");
        const bool is_do = t3t_is(f, t, "do");
        if (!is_while && !is_for && !is_do)
        {
            continue;
        }
        if (is_while && do_top != 0u && t3t_is(f, t - 1u, "}") && t - 1u == do_close[do_top - 1u])
        {
            // A do-while's closing while: the condition of the loop its do opened.
            do_top -= 1u;
            T3tLoopTok* const lp = &loops[do_index[do_top]];
            lp->cond_open = t + 1u;
            ok = t3t_is(f, t + 1u, "(") && f->toks[t + 1u].match != UINT32_MAX;
            lp->cond_close = ok ? f->toks[t + 1u].match : 0u;
        }
        else if (n == BUSTER_T3T_MAX_LOOPS)
        {
            ok = false;
        }
        else
        {
            T3tLoopTok* const lp = &loops[n];
            memset(lp, 0, sizeof(*lp));
            lp->keyword = t;
            lp->kind = is_while ? 0u : is_for ? 1u : 2u;
            if (is_do)
            {
                ok = t3t_is(f, t + 1u, "{") && f->toks[t + 1u].match != UINT32_MAX && do_top < BUSTER_T3T_MAX_LOOPS;
                if (ok)
                {
                    do_close[do_top] = f->toks[t + 1u].match;
                    do_index[do_top] = n;
                    do_top += 1u;
                }
            }
            else
            {
                ok = t3t_is(f, t + 1u, "(") && f->toks[t + 1u].match != UINT32_MAX;
                if (ok)
                {
                    lp->cond_open = t + 1u;
                    lp->cond_close = f->toks[t + 1u].match;
                }
            }
            if (ok && is_for)
            {
                uint32_t semis = 0u;
                for (uint32_t u = lp->cond_open + 1u; u < lp->cond_close; u += 1u)
                {
                    if (t3t_is(f, u, ";"))
                    {
                        if (semis == 0u)
                        {
                            lp->for_first_semi = u;
                        }
                        else if (semis == 1u)
                        {
                            lp->for_second_semi = u;
                        }
                        semis += 1u;
                    }
                    else if ((t3t_is(f, u, "(") || t3t_is(f, u, "{") || t3t_is(f, u, "[")) && f->toks[u].match != UINT32_MAX)
                    {
                        u = f->toks[u].match;
                    }
                }
                ok = semis == 2u;
            }
            n += 1u;
        }
    }
    *out_count = n;
    return ok && do_top == 0u;
}

static bool t3t_instrument_loop(T3tFile* f, const T3tLoopTok* lp, uint32_t g)
{
    char pre[64];
    char tick[64];
    snprintf(pre, sizeof(pre), "switch (__t3_enter(%u)) default: ", g);
    snprintf(tick, sizeof(tick), "__t3_tick(%u) && (", g);
    bool ok = t3t_add_edit(f, f->toks[lp->keyword].off, pre);
    if (lp->kind == 1u)
    {
        const uint32_t a = lp->for_first_semi;
        const uint32_t b = lp->for_second_semi;
        if (b == a + 1u)
        {
            snprintf(tick, sizeof(tick), "__t3_tick(%u)", g);
            ok = ok && t3t_add_edit(f, f->toks[b].off, tick);
        }
        else
        {
            ok = ok && t3t_add_edit(f, f->toks[a].off + 1u, tick) && t3t_add_edit(f, f->toks[b].off, ")");
        }
    }
    else
    {
        ok = ok && t3t_add_edit(f, f->toks[lp->cond_open].off + 1u, tick) && t3t_add_edit(f, f->toks[lp->cond_close].off, ")");
    }
    return ok;
}

static int t3t_instrument(const char* in_path, const char* tsv_path, uint32_t first_id, const char* out_path, const char* map_path)
{
    int rc = 1;
    T3tFile f;
    memset(&f, 0, sizeof(f));
    T3tRow* const rows = (T3tRow*)calloc(BUSTER_T3T_MAX_ROWS, sizeof(T3tRow));
    T3tLoopTok* const loops = (T3tLoopTok*)malloc(BUSTER_T3T_MAX_LOOPS * sizeof(T3tLoopTok));
    FILE* const map = fopen(map_path, "a");
    if (rows == NULL || loops == NULL || map == NULL || !t3t_read_file(in_path, &f.text, &f.len) || !t3t_tokenize(&f) ||
        !t3t_match_brackets(&f))
    {
        fprintf(stderr, "wf_t3_trips: cannot read, tokenize or bracket-match %s\n", in_path);
    }
    else
    {
        const uint32_t row_count = t3t_read_rows(tsv_path, rows, BUSTER_T3T_MAX_ROWS);
        uint32_t g = first_id;
        uint32_t scans = 0u;
        uint32_t placed = 0u;
        uint32_t skipped_fns = 0u;
        uint32_t decl_start = 0u;
        bool ok = true;
        for (uint32_t t = 0u; t < f.tok_count && ok; t += 1u)
        {
            if (t3t_is(&f, t, ";"))
            {
                decl_start = t + 1u;
            }
            else if ((t3t_is(&f, t, "(") || t3t_is(&f, t, "[")) && f.toks[t].match != UINT32_MAX)
            {
                t = f.toks[t].match;
            }
            else if (t3t_is(&f, t, "{") && f.toks[t].match != UINT32_MAX)
            {
                uint32_t name = UINT32_MAX;
                const uint32_t close = f.toks[t].match;
                if (t3t_fn_name(&f, decl_start, t, &name))
                {
                    char fn[BUSTER_T3T_FIELD_MAX];
                    snprintf(fn, sizeof(fn), "%.*s", (int)f.toks[name].len, f.text + f.toks[name].off);
                    uint32_t census_loops = 0u;
                    uint32_t fn_scans = 0u;
                    for (uint32_t r = 0u; r < row_count; r += 1u)
                    {
                        if (strcmp(rows[r].unit, in_path) == 0 && strcmp(rows[r].fn, fn) == 0)
                        {
                            census_loops += 1u;
                            fn_scans += rows[r].scan ? 1u : 0u;
                        }
                    }
                    uint32_t nloops = 0u;
                    const bool mapped = t3t_body_loops(&f, t, close, loops, &nloops) && nloops == census_loops;
                    scans += fn_scans;
                    if (fn_scans != 0u && !mapped)
                    {
                        skipped_fns += 1u;
                        fprintf(stderr, "wf_t3_trips: %s: %s has %u loop keywords, the census %u loops; skipped\n", in_path,
                                fn, nloops, census_loops);
                    }
                    for (uint32_t r = 0u; r < row_count && mapped && ok; r += 1u)
                    {
                        if (rows[r].scan && strcmp(rows[r].unit, in_path) == 0 && strcmp(rows[r].fn, fn) == 0 &&
                            rows[r].ordinal < nloops)
                        {
                            ok = t3t_instrument_loop(&f, &loops[rows[r].ordinal], g);
                            char snippet[48];
                            snprintf(snippet, sizeof(snippet), "%.40s", f.text + f.toks[loops[rows[r].ordinal].keyword].off);
                            for (char* c = snippet; *c != '\0'; c += 1)
                            {
                                *c = (*c == '\n' || *c == '\t' || *c == '\r') ? ' ' : *c;
                            }
                            fprintf(map, "%u\t%s\t%s\t%u\t%s\t%s\n", g, in_path, fn, rows[r].ordinal, rows[r].rest, snippet);
                            g += 1u;
                            placed += 1u;
                        }
                    }
                }
                decl_start = close + 1u;
                t = close;
            }
        }
        FILE* const out = ok ? fopen(out_path, "w") : NULL;
        if (out != NULL)
        {
            qsort(f.edits, f.edit_count, sizeof(T3tEdit), t3t_cmp_edit);
            fprintf(out, "int __t3_enter(unsigned); int __t3_tick(unsigned);\n");
            size_t at = 0u;
            for (uint32_t e = 0u; e < f.edit_count; e += 1u)
            {
                fwrite(f.text + at, 1u, f.edits[e].off - at, out);
                fputs(f.edits[e].text, out);
                at = f.edits[e].off;
            }
            fwrite(f.text + at, 1u, f.len - at, out);
            fclose(out);
            fprintf(stderr, "wf_t3_trips: %s: %u scans, %u instrumented, %u functions skipped\n", in_path, scans, placed, skipped_fns);
            printf("%u\n", g);
            rc = 0;
        }
    }
    if (map != NULL)
    {
        fclose(map);
    }
    free(f.text);
    free(f.toks);
    free(f.edits);
    free(rows);
    free(loops);
    return rc;
}

// ---------------------------------------------------------------------------
// report: bytes examined per execution = tests x element size, by bucket.
// ---------------------------------------------------------------------------

typedef struct T3tStat T3tStat;
struct T3tStat
{
    char label[BUSTER_T3T_FIELD_MAX];
    uint64_t execs;
    uint64_t tests;
    uint64_t bytes[BUSTER_T3T_BYTE_BUCKETS];
};

static const char* const t3t_byte_bucket_names[BUSTER_T3T_BYTE_BUCKETS] = {
    "0", "1-8", "9-16", "17-32", "33-64", "65-128", "129-256", "257-1024", "1025-4096", ">4096",
};

// Tests-bucket b holds executions of 2^(b-1) < tests <= 2^b tests (b = 0: one test or none); with an element of
// 2^e bytes, the byte bound is 2^(b+e). The bucket boundaries are powers of two, so the mapping is exact.
static uint32_t t3t_byte_bucket(uint32_t tests_bucket, uint32_t elem_log2, bool zero)
{
    const uint32_t hi = tests_bucket + elem_log2;
    uint32_t b = 0u;
    if (zero)
    {
        b = 0u;
    }
    else if (hi <= 3u)
    {
        b = 1u;
    }
    else if (hi <= 8u)
    {
        b = hi - 2u;
    }
    else if (hi <= 10u)
    {
        b = 7u;
    }
    else if (hi <= 12u)
    {
        b = 8u;
    }
    else
    {
        b = 9u;
    }
    return b;
}

static void t3t_print_stat(const T3tStat* s)
{
    uint64_t over64 = 0u;
    for (uint32_t b = 5u; b < BUSTER_T3T_BYTE_BUCKETS; b += 1u)
    {
        over64 += s->bytes[b];
    }
    printf("%-28s execs=%llu tests=%llu past64=%.2f%%", s->label, (unsigned long long)s->execs, (unsigned long long)s->tests,
           s->execs != 0u ? 100.0 * (double)over64 / (double)s->execs : 0.0);
    for (uint32_t b = 0u; b < BUSTER_T3T_BYTE_BUCKETS; b += 1u)
    {
        printf(" %s:%llu", t3t_byte_bucket_names[b], (unsigned long long)s->bytes[b]);
    }
    printf("\n");
}

static int t3t_report(const char* map_path, const char* counts_path)
{
    int rc = 1;
    FILE* const map = fopen(map_path, "r");
    FILE* const counts = fopen(counts_path, "r");
    char (*rest)[BUSTER_T3T_FIELD_MAX] = calloc(BUSTER_T3T_MAX_ROWS, BUSTER_T3T_FIELD_MAX);
    char (*where)[BUSTER_T3T_FIELD_MAX] = calloc(BUSTER_T3T_MAX_ROWS, BUSTER_T3T_FIELD_MAX);
    T3tStat* const forms = (T3tStat*)calloc(8u, sizeof(T3tStat));
    if (map != NULL && counts != NULL && rest != NULL && where != NULL && forms != NULL)
    {
        char line[4096];
        while (fgets(line, (int)sizeof(line), map) != NULL)
        {
            char* save = NULL;
            char* f[10];
            uint32_t nf = 0u;
            for (char* tok = strtok_r(line, "\t\n", &save); tok != NULL && nf < 10u; tok = strtok_r(NULL, "\t\n", &save))
            {
                f[nf] = tok;
                nf += 1u;
            }
            const unsigned long g = nf >= 8u ? strtoul(f[0], NULL, 10) : BUSTER_T3T_MAX_ROWS;
            if (g < BUSTER_T3T_MAX_ROWS)
            {
                // form, element size, IV kind, bounded
                snprintf(rest[g], BUSTER_T3T_FIELD_MAX, "%s\t%s\t%s\t%s", f[4], f[5], f[6], f[7]);
                snprintf(where[g], BUSTER_T3T_FIELD_MAX, "%s:%s", f[2], f[3]);
            }
        }
        static const char* const form_names[4] = {
            "eq",
            "eq_set",
            "range",
            "table",
        };
        for (uint32_t k = 0u; k < 4u; k += 1u)
        {
            snprintf(forms[k].label, sizeof(forms[k].label), "form %s", form_names[k]);
        }
        snprintf(forms[4].label, sizeof(forms[4].label), "bounded");
        snprintf(forms[5].label, sizeof(forms[5].label), "sentinel");
        snprintf(forms[6].label, sizeof(forms[6].label), "all");
        printf("per scan (executions, tests, bytes examined per execution):\n");
        while (fgets(line, (int)sizeof(line), counts) != NULL)
        {
            char* save = NULL;
            char* tok = strtok_r(line, "\t\n", &save);
            const unsigned long g = tok != NULL ? strtoul(tok, NULL, 10) : BUSTER_T3T_MAX_ROWS;
            if (g >= BUSTER_T3T_MAX_ROWS || rest[g][0] == '\0')
            {
                continue;
            }
            T3tStat s;
            memset(&s, 0, sizeof(s));
            char form[32];
            unsigned esize = 1u;
            char ivk[16];
            char bnd[16];
            if (sscanf(rest[g], "%31s %u %15s %15s", form, &esize, ivk, bnd) != 4)
            {
                continue;
            }
            uint32_t elog = 0u;
            while ((1u << elog) < esize && elog < 3u)
            {
                elog += 1u;
            }
            snprintf(s.label, sizeof(s.label), "%.27s", where[g]);
            tok = strtok_r(NULL, "\t\n", &save);
            s.execs = tok != NULL ? strtoull(tok, NULL, 10) : 0u;
            tok = strtok_r(NULL, "\t\n", &save);
            s.tests = tok != NULL ? strtoull(tok, NULL, 10) : 0u;
            // Tests buckets: zero tests, then b = 0..BUCKETS-1.
            tok = strtok_r(NULL, "\t\n", &save);
            const uint64_t zero = tok != NULL ? strtoull(tok, NULL, 10) : 0u;
            s.bytes[0] += zero;
            for (uint32_t b = 0u; b < BUSTER_T3T_BUCKETS; b += 1u)
            {
                tok = strtok_r(NULL, "\t\n", &save);
                const uint64_t c = tok != NULL ? strtoull(tok, NULL, 10) : 0u;
                s.bytes[t3t_byte_bucket(b, elog, false)] += c;
            }
            t3t_print_stat(&s);
            uint32_t fk = 0u;
            while (fk < 4u && strcmp(form, form_names[fk]) != 0)
            {
                fk += 1u;
            }
            T3tStat* const dests[3] = {
                &forms[strcmp(bnd, "bounded") == 0 ? 4u : 5u],
                &forms[6],
                fk < 4u ? &forms[fk] : NULL,
            };
            for (uint32_t k = 0u; k < 3u; k += 1u)
            {
                T3tStat* const d = dests[k];
                if (d != NULL)
                {
                    d->execs += s.execs;
                    d->tests += s.tests;
                    for (uint32_t b = 0u; b < BUSTER_T3T_BYTE_BUCKETS; b += 1u)
                    {
                        d->bytes[b] += s.bytes[b];
                    }
                }
            }
        }
        printf("totals:\n");
        for (uint32_t k = 0u; k < 7u; k += 1u)
        {
            t3t_print_stat(&forms[k]);
        }
        rc = 0;
    }
    if (map != NULL)
    {
        fclose(map);
    }
    if (counts != NULL)
    {
        fclose(counts);
    }
    free(rest);
    free(where);
    free(forms);
    return rc;
}

int main(int argc, char** argv)
{
    int rc = 2;
    if (argc == 7 && strcmp(argv[1], "instrument") == 0)
    {
        rc = t3t_instrument(argv[2], argv[3], (uint32_t)strtoul(argv[4], NULL, 10), argv[5], argv[6]);
    }
    else if (argc == 4 && strcmp(argv[1], "report") == 0)
    {
        rc = t3t_report(argv[2], argv[3]);
    }
    else
    {
        fprintf(stderr, "usage: wf_t3_trips instrument UNIT.i CENSUS.tsv FIRST_ID OUT.c MAP.tsv\n"
                        "       wf_t3_trips report MAP.tsv COUNTS.tsv\n");
    }
    return rc;
}
