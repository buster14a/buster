// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The syntax shared by both readers of buster-opt (#6126). On the captured copy only, turn
// _Foreach into for and take the clauses out of the token stream. Keep their meaning and the
// statement boundaries for B1. The ordinary reader can then emit exactly the serial fallback.
#pragma once

typedef struct WfSpmdCarry WfSpmdCarry;
struct WfSpmdCarry
{
    WfSpmdCarry* next;
    uint32_t name;
    uint32_t binding;
    uint32_t var;
    uint32_t home;
    uint8_t op; // assignment token, plain '=' means last
    bool reduce;
    bool written;
};

struct WfSpmdLoop
{
    WfSpmdLoop* next;
    WfSpmdCarry* carries;
    uint32_t* bindings;
    uint8_t* storage; // typedef or extern at a declaration, zero for an ordinary local
    uint32_t start;
    uint32_t body;
    uint32_t end;
    uint32_t line;
    uint32_t index;
    uint32_t var;
    uint32_t iv;
    uint32_t draft;
    uint32_t access;
    int64_t step;
    uint32_t width;
    uint32_t lanes;
    bool unsigned_index;
    bool strict;
    bool nested;
    bool checked;
};

static bool wf_spmd_required(const WfSpmdLoop* loop)
{
    bool required = false;
    for (; loop != NULL; loop = loop->next)
    {
        required = required || loop->strict || loop->width != 0u;
    }
    return required;
}

static bool wf_spmd_width(uint32_t n)
{
    return n >= 4u && n <= 64u && (n & (n - 1u)) == 0u;
}

static bool wf_spmd_word(const WfEngine* eng, uint32_t id, const char* word)
{
    const size_t n = strlen(word);
    return id <= eng->ident_count && eng->ident_str_len[id] == n && memcmp(wf_ident_ptr(eng, id), word, n) == 0;
}

static void wf_spmd_error(WfEngine* eng, const WfSpmdLoop* loop, uint32_t name, const char* reason)
{
    if (!eng->failed)
    {
        // The driver recognizes the known line and does not have to
        // replay the unit to find it. A replay resets fallback_diag.
        char* const text = eng->fail_text;
        if (name == 0u)
        {
            name = loop->index;
        }
        const char* const expression = name != 0u ? (const char*)wf_ident_ptr(eng, name) : "_Foreach";
        const int length = name != 0u ? (int)eng->ident_str_len[name] : 8;
        snprintf(text, sizeof(eng->fail_text), "line %u: _Foreach, %.*s: %.80s", loop->line, length > 40 ? 40 : length, expression, reason);
        wf_fail_cold(eng, text);
    }
}

static WfSpmdCarry* wf_spmd_carry(WfEngine* eng, WfSpmdLoop* loop, uint32_t id)
{
    WfSpmdCarry* c = loop->carries;
    while (c != NULL && c->name != id)
    {
        c = c->next;
    }
    if (c == NULL)
    {
        c = wf_grow_alloc_cold(eng, sizeof(*c));
        if (c == NULL)
        {
            wf_spmd_error(eng, loop, id, "no room for a carried variable");
        }
        else
        {
            *c = (WfSpmdCarry){
                .next = loop->carries,
                .name = id,
                .home = UINT32_MAX,
            };
            loop->carries = c;
        }
    }
    return c;
}

static uint32_t wf_spmd_clauses(WfEngine* eng, WfSpmdLoop* loop, uint32_t p, uint32_t end)
{
    const uint8_t* const k = eng->tile->kind;
    const uint32_t* const d = eng->tile->data;
    while (!eng->failed && p < end && k[p] == WF_TOK_IDENT)
    {
        const uint32_t id = d[p];
        const bool gang = wf_spmd_word(eng, id, "_Gang");
        if (wf_spmd_word(eng, id, "_Strict"))
        {
            if (loop->strict)
            {
                wf_spmd_error(eng, loop, id, "duplicate clause");
            }
            loop->strict = true;
            p += 1u;
        }
        else if (gang || wf_spmd_word(eng, id, "_Reduce"))
        {
            p += 1u;
            const uint32_t after = p < end && k[p] == WF_TOK_LPAREN ? wf_group_end(k, p, end) : p;
            if (after < p + 3u || k[after - 1u] != WF_TOK_RPAREN)
            {
                wf_spmd_error(eng, loop, id, "expected a parenthesized clause");
            }
            else if (gang)
            {
                int64_t n = 0;
                if (loop->width != 0u || !wf_try_const_expr_cold(eng, p + 1u, after - 1u, &n) ||
                    n < 0 || n > 64 || !wf_spmd_width((uint32_t)n))
                {
                    wf_spmd_error(eng, loop, id, "expected one _Gang of 4, 8, 16, 32 or 64 lanes");
                }
                loop->width = (uint32_t)n;
            }
            else if (after < p + 5u || (k[p + 1u] != WF_TOK_PLUS && k[p + 1u] != WF_TOK_STAR) || k[p + 2u] != WF_TOK_COLON)
            {
                wf_spmd_error(eng, loop, id, "expected _Reduce(+ : names) or _Reduce(* : names)");
            }
            else
            {
                const uint8_t op = k[p + 1u] == WF_TOK_PLUS ? WF_TOK_ADD_ASSIGN : WF_TOK_MUL_ASSIGN;
                for (uint32_t q = p + 3u; q < after - 1u && !eng->failed; q += 2u)
                {
                    if (k[q] != WF_TOK_IDENT || (q + 2u != after && (k[q + 1u] != WF_TOK_COMMA || q + 3u >= after)))
                    {
                        wf_spmd_error(eng, loop, id, "expected a list of names");
                    }
                    else
                    {
                        WfSpmdCarry* const c = wf_spmd_carry(eng, loop, d[q]);
                        if (c != NULL)
                        {
                            if (c->reduce)
                            {
                                wf_spmd_error(eng, loop, c->name, "duplicate _Reduce variable");
                            }
                            c->op = op;
                            c->reduce = true;
                        }
                    }
                }
            }
            p = after;
        }
        else
        {
            break;
        }
    }
    return p;
}

static BUSTER_WF_COLD void wf_spmd_capture(WfEngine* eng, WfOptFnDesc* fn, uint32_t base)
{
    WfOptUnitStore* const s = &eng->opt->store;
    uint8_t* const k = s->tok_kind + fn->tok_off;
    uint32_t* const d = s->tok_data + fn->data_off;
    const uint32_t n = fn->tok_count;
    WfSpmdLoop** link = &fn->spmd;
    uint32_t outer_end = 0u;
    uint32_t out = 0u;
    uint32_t line = 0u;
    for (uint32_t i = 0u; i < n && !eng->failed;)
    {
        if (k[i] == WF_TOK_IDENT && d[i] == s->foreach_id)
        {
            const uint32_t open = i + 1u;
            const uint32_t off = d[open];
            const uint32_t number = off <= eng->src_len ? 1u + wf_pp_count_newlines_avx512(eng->src, off, eng->cur_cr_end >= off) : 1u;
            WfSpmdLoop* const loop = wf_grow_alloc_cold(eng, sizeof(*loop));
            if (loop == NULL)
            {
                wf_fail_cold(eng, "no room for _Foreach");
                break;
            }
            *loop = (WfSpmdLoop){
                .start = out,
                .line = number,
                .nested = i < outer_end,
            };
            if (fn->fenv_access)
            {
                wf_spmd_error(eng, loop, 0u, "FENV_ACCESS ON in this function");
                break;
            }
            const uint32_t after = open < n && k[open] == WF_TOK_LPAREN ? wf_group_end(k, open, n) : open;
            if (after <= open + 1u || after >= n || k[after - 1u] != WF_TOK_RPAREN)
            {
                wf_spmd_error(eng, loop, 0u, "expected (init; condition; step)");
                break;
            }
            const uint32_t body = wf_spmd_clauses(eng, loop, base + after, base + n - 1u) - base;
            if (body >= n - 1u || (loop->nested && body != after))
            {
                wf_spmd_error(eng, loop, 0u, "expected a body, with no gang or clauses on an inner loop");
                break;
            }
            if (!loop->nested)
            {
                outer_end = wf_whole_stmt_end_cold(eng, base + body, base + n - 1u) - base;
                *link = loop;
                link = &loop->next;
            }
            k[i] = WF_TOK_KW_FOR;
            // Keep any dynamic __LINE__ spans at their new positions.
            for (; i < after; i += 1u)
            {
                while (line < fn->line_span_count && s->line_spans[fn->line_span_off + line].rel_tok <= i)
                {
                    s->line_spans[fn->line_span_off + line].rel_tok = out;
                    line += 1u;
                }
                k[out] = k[i];
                d[out++] = d[i];
            }
            loop->body = out;
            // Inner loops lose no clauses, so the length of the body
            // is unchanged. The call check precedes either B1 reader.
            loop->end = out + (outer_end - body);
            i = body;
        }
        else
        {
            while (line < fn->line_span_count && s->line_spans[fn->line_span_off + line].rel_tok <= i)
            {
                s->line_spans[fn->line_span_off + line].rel_tok = out;
                line += 1u;
            }
            k[out] = k[i];
            d[out++] = d[i++];
        }
    }
    if (!eng->failed)
    {
        fn->tok_count = out;
        memset(k + out, 0, 4u);
        memset(d + out, 0, 16u);
    }
}
