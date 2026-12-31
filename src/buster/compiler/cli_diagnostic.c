// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The C drivers' errors (#6533). Only a failed unit reaches this file, after its outputs have been
// discarded. The driver stops there, so the engine, including its options and header cache, can run the
// probes. No probe runs the driver, opens the main input again or publishes anything.

#define BUSTER_WF_DIAG_LIMIT 20u
#define BUSTER_WF_DIAG_RETRIES (2u * BUSTER_WF_DIAG_LIMIT)
#define BUSTER_WF_DIAG_DEPTH 512u
#define BUSTER_WF_DIAG_PAREN "a '(' is never closed (expected ')')"
#define BUSTER_WF_DIAG_BRACE "a '{' is never closed (expected '}')"
#define BUSTER_WF_DIAG_CLOSER "unmatched closing '}'"
// How many braces a probe may be out by before it gives up.
#define BUSTER_WF_DIAG_BRACES 8u
// Room for a comment end, newline, final semicolon, a statement end and closer
// per open bracket, and one "#endif\n" per conditional.
#define BUSTER_WF_DIAG_SUFFIX (4u + 2u * BUSTER_WF_DIAG_DEPTH + 7u * sizeof(((WfEngine*)0)->pp_if_stack))
_Static_assert(BUSTER_WF_DIAG_RETRIES + BUSTER_WF_DIAG_SUFFIX <= BUSTER_WF_FRONT_TEXT_MORE, "the main file's text has room for them");
#define BUSTER_WF_DIAG_COLD __attribute__((noinline, cold BUSTER_WF_PLACED(".text.wf_diagnostic")))

// Both token spellings in an unexpected pair must agree with the source on either side of the
// break. A type keyword cannot end a statement here. The spelling in the message may be abbreviated.
BUSTER_WF_DIAG_COLD
static bool wf_diag_split_pair(const uint8_t* src, uint32_t prev, const uint8_t* at, const char* message, const char* after)
{
    const char* const right = message + sizeof("unexpected '") - 1u;
    const char* const left = after + sizeof("' after '") - 1u;
    const size_t nr = (size_t)(after - right);
    const size_t n = strlen(left);
    bool matches = false;
    if (nr != 0u && nr < BUSTER_WF_SRC_PAD && memcmp(at, right, nr) == 0 && !wf_is_name_byte(at[nr]) &&
        n > 1u && n - 1u <= prev && memcmp(src + prev - (n - 1u), left, n - 1u) == 0)
    {
        matches = (left[0] >= '0' && left[0] <= '9') || left[0] == ']' || left[0] == '}' ||
                  strcmp(left, "++'") == 0 || strcmp(left, "--'") == 0;
#if !BUSTER_WF_CXX
        if (!matches && wf_is_name_byte((uint8_t)left[0]))
        {
            matches = true;
            for (uint32_t i = 0u; i < BUSTER_WF_KW_COUNT; i += 1u)
            {
                if (strlen(wf_keywords[i]) == n - 1u && memcmp(wf_keywords[i], left, n - 1u) == 0)
                {
                    matches = wf_word_kind(i + 1u) == WF_TOK_KW_BREAK || wf_word_kind(i + 1u) == WF_TOK_KW_CONTINUE;
                    break;
                }
            }
        }
#endif
    }
    return matches;
}

// In "x = 1\nreturn x;" the pair check points at "return". The missing semicolon belongs after "1".
// Keep the token's own line unless the tokens actually straddle that break and the left one can end a
// statement. In particular "int\n3;" is an invalid declarator on the second line.
BUSTER_WF_DIAG_COLD
static uint32_t wf_diag_separator(const uint8_t* src, uint32_t start, const char* message)
{
    const bool semi = strncmp(message, "expected ';' after ", 19u) == 0;
    const char* const after = strncmp(message, "unexpected '", 12u) == 0 ? strstr(message + 12u, "' after '") : NULL;
    uint32_t result = start;
    if (start != 0u && (semi || after != NULL))
    {
        uint32_t prev = 0u;
        uint32_t parens = 0u;
        const uint8_t* at = wf_skip_blank_cold(src + wf_source_bom_len(src, start));
        while (at < src + start)
        {
            const uint32_t p = (uint32_t)(at - src);
            if (*at == '#')
            {
                prev = 0u;
                at = src + wf_guard_skip_line(src, p, start);
            }
            else
            {
                if (*at == '(')
                {
                    parens += 1u;
                }
                else if (*at == ')' && parens != 0u)
                {
                    parens -= 1u;
                }
                prev = *at == '"' || *at == '\'' ? (uint32_t)wf_spl_literal(src, p, start).end : p + 1u;
                at = src + prev;
            }
            at = wf_skip_blank_cold(at);
        }
        if (prev != 0u && parens == 0u)
        {
            const uint8_t last = src[prev - 1u];
            bool matches = semi && (last == ')' || last == ']' || last == '"' || last == '\'' || wf_is_name_byte(last));
            if (after != NULL)
            {
                matches = wf_diag_split_pair(src, prev, at, message, after);
            }
            if (matches)
            {
                result = prev - 1u;
            }
        }
    }
    return result;
}

// All edits are private to the failed unit. The engine's slab is overwritten by each probe.
// The upper bounds on inserted separators and on retries include edits for suppressed errors.
typedef struct WfDiagSource WfDiagSource;
struct WfDiagSource
{
    uint8_t* src;
    uint8_t* removed;
    uint8_t* view;
    uint32_t* ends;
    uint64_t* whole; // a bit for each line: whether a statement or a declaration ends there, or a block begins
    uint32_t len;
    uint32_t count;
    bool lost_names;
};

// Complete a prefix for the reader. A half-read function would otherwise hide even an error in its first
// statement. The stack holds the closing punctuation in nesting order. Skip literals, comments and whole
// directives with the front end's scanners. The arms of a conditional often open the same block (`#if A` `if( a ){` `#else` `if( b ){` `#endif`),
// and the compiler reads one of them: the first one that opens or closes something counts, and the others are passed over.
// The guess is useful only if the compiler confirms the message. LINES, if it isn't NULL, gets its `whole` for the lines up to the end.
BUSTER_WF_DIAG_COLD
static uint32_t wf_diag_suffix(const uint8_t* src, uint32_t end, uint8_t* suffix, uint32_t* paren, uint32_t* body_end, const WfDiagSource* lines)
{
    uint32_t stack[BUSTER_WF_DIAG_DEPTH];
    uint32_t depth = 0u;
    uint32_t before[sizeof(((WfEngine*)0)->pp_if_stack) + 1u]; // how many were open where each conditional began
    uint32_t groups = 0u;
    uint32_t passed = 0u; // the conditional whose other arms are passed over
    uint32_t n = 0u;
    uint32_t line = 0u;
    uint8_t last = ';';
    bool ok = true;
    for (uint32_t p = wf_source_bom_len(src, end); ok && p < end;)
    {
        if (lines != NULL && line < lines->count && p >= lines->ends[line])
        {
            // The lines that end inside a comment or a literal aren't cut.
            while (line + 1u < lines->count && p >= lines->ends[line + 1u])
            {
                line += 1u;
            }
            const bool whole = passed == 0u && (depth == 0u || src[stack[depth - 1u]] == '{') && (last == ';' || last == '{' || last == '}');
            lines->whole[line >> 6] |= (uint64_t)whole << (line & 63u);
            line += 1u;
        }
        const uint8_t c = src[p++];
        if (c == '/' && src[p] == '/')
        {
            p = wf_guard_skip_line(src, p + 1u, end);
        }
        else if (c == '/' && src[p] == '*')
        {
            p = wf_guard_skip_bc(src, p + 1u, end);
            if (p == end && src[end - 1u] != '/')
            {
                suffix[n++] = '*';
                suffix[n++] = '/';
            }
        }
        else if (c == '#')
        {
            bool open = false;
            p = (uint32_t)wf_skip_hash_gap_cold(src, p, end, &open);
            const uint8_t* const name = src + p;
            if ((memcmp(name, "if", 2u) == 0 && !wf_is_name_byte(name[2])) ||
                (memcmp(name, "ifdef", 5u) == 0 && !wf_is_name_byte(name[5])) ||
                (memcmp(name, "ifndef", 6u) == 0 && !wf_is_name_byte(name[6])))
            {
                groups += 1u;
                ok = groups <= sizeof(((WfEngine*)0)->pp_if_stack);
                before[ok ? groups : 0u] = depth;
            }
            else if (groups != 0u && passed == 0u && depth != before[groups] && memcmp(name, "el", 2u) == 0)
            {
                passed = groups; // #else, #elif
            }
            else if (groups != 0u && memcmp(name, "endif", 5u) == 0 && !wf_is_name_byte(name[5]))
            {
                passed = passed == groups ? 0u : passed;
                groups -= 1u;
            }
            p = wf_guard_skip_line(src, p, end);
        }
        else if (c == '"' || c == '\'')
        {
            p = (uint32_t)wf_spl_literal(src, p - 1u, end).end;
            last = passed == 0u ? c : last;
        }
        else if (c > ' ' && passed == 0u)
        {
            if (c == '(' || c == '[' || c == '{')
            {
                ok = depth < BUSTER_WF_DIAG_DEPTH;
                if (ok)
                {
                    stack[depth++] = p - 1u;
                }
            }
            else if (depth != 0u && (c == ')' || c == ']' || c == '}') &&
                     src[stack[depth - 1u]] == (c == ')' ? '(' : c == ']' ? '[' : '{'))
            {
                depth -= 1u;
                // For a forward jump, read through the real end of the function containing the cut.
                if (body_end != NULL && p > *body_end && c == '}' && depth == 0u)
                {
                    *body_end = p;
                    break;
                }
            }
            last = c;
        }
    }
    suffix[n++] = '\n';
    for (uint32_t i = 0u; ok && i < groups; i += 1u)
    {
        memcpy(suffix + n, "#endif\n", 7u);
        n += 7u;
    }
    while (depth != 0u)
    {
        const uint32_t pos = stack[--depth];
        const uint8_t close = src[pos] == '(' ? ')' : src[pos] == '[' ? ']' : '}';
        if (paren != NULL)
        {
            if (close == ')')
            {
                *paren = pos;
            }
            continue;
        }
        if (close == '}' && last != ';' && last != '}' && last != ',')
        {
            suffix[n++] = ';';
        }
        suffix[n++] = close;
        last = close;
    }
    if (paren == NULL && last != ';')
    {
        suffix[n++] = ';';
    }
    return ok ? n : 0u;
}

// Only the scanners use this view. The compiler always sees the original directive text,
// digraph spelling, comments and physical lines. Skip arms known to be dead without trying
// to interpret macro expressions here. Unknown conditions still need a matching probe.
BUSTER_WF_DIAG_COLD
static void wf_diag_view(WfDiagSource* unit)
{
    const uint8_t* const src = unit->src;
    const uint32_t len = unit->len;
    uint8_t* const view = unit->view;
    bool taken[sizeof(((WfEngine*)0)->pp_if_stack)];
    uint32_t depth = 0u;
    uint32_t hidden = 0u;
    memcpy(view, src, len);
    for (uint32_t p = wf_source_bom_len(src, len); p < len;)
    {
        p = (uint32_t)(wf_skip_blank_cold(src + p) - src);
        if (p >= len)
        {
            break;
        }
        const uint32_t start = p;
        const uint8_t c = src[p++];
        const uint8_t kind = wf_pp_digraph_kind(c, src[p]);
        if (kind != 0u)
        {
            view[start] = kind == WF_TOK_LBRACKET ? '[' : kind == WF_TOK_RBRACKET ? ']' :
                          kind == WF_TOK_LBRACE ? '{' : kind == WF_TOK_RBRACE ? '}' : '#';
            view[p++] = ' ';
        }
        if (view[start] == '#')
        {
            bool open = false;
            const uint32_t name = (uint32_t)wf_skip_hash_gap_cold(src, p, len, &open);
            const uint32_t end = wf_name_end_padded(src, name, len);
            const uint32_t n = end - name;
            const uint32_t arg = (uint32_t)wf_skip_hash_gap_cold(src, end, len, &open);
            p = arg;
            // A comment within a directive can contain unescaped newlines. Hide its
            // punctuation even when the probe ends on one of those lines.
            while (p < len && src[p] != '\n')
            {
                if (src[p] == '/' && src[p + 1u] == '/')
                {
                    p = wf_guard_skip_line(src, p, len);
                    break;
                }
                p = src[p] == '"' || src[p] == '\'' ? (uint32_t)wf_spl_literal(src, p, len).end : p + 1u;
                p = (uint32_t)wf_skip_hash_gap_cold(src, p, len, &open);
            }
            const uint8_t* const word = src + name;
            const bool elif = n == 4u && memcmp(word, "elif", 4u) == 0;
            const bool elifdef = (n == 7u && memcmp(word, "elifdef", 7u) == 0) ||
                                 (n == 8u && memcmp(word, "elifndef", 8u) == 0);
            const bool branch = elif || elifdef || (n == 4u && memcmp(word, "else", 4u) == 0);
            const bool close = n == 5u && memcmp(word, "endif", 5u) == 0;
            const bool begin = (n == 2u && memcmp(word, "if", 2u) == 0) || (n == 5u && memcmp(word, "ifdef", 5u) == 0) ||
                               (n == 6u && memcmp(word, "ifndef", 6u) == 0);
            if ((branch || close) && depth == hidden)
            {
                hidden = 0u;
            }
            if (close && depth != 0u)
            {
                depth -= 1u;
            }
            if (begin)
            {
                if (depth == sizeof(taken) / sizeof(taken[0]))
                {
                    break;
                }
                taken[depth++] = false;
            }
            if ((branch || begin) && depth != 0u && hidden == 0u)
            {
                const uint32_t next = arg < p ? (uint32_t)wf_skip_hash_gap_cold(src, arg + 1u, p, &open) : p;
                const bool constant = (n == 2u || elif) && (next == p || (src[next] == '/' && src[next + 1u] == '/'));
                if (taken[depth - 1u] || (constant && src[arg] == '0'))
                {
                    hidden = depth;
                }
                taken[depth - 1u] |= constant && src[arg] == '1';
            }
            memset(view + start + 1u, ' ', name - start - 1u);
            memset(view + end, ' ', p - end);
            if (p != end && src[p - 1u] == '\n')
            {
                view[p - 1u] = '\n';
            }
        }
        else
        {
            if (c == '"' || c == '\'')
            {
                p = (uint32_t)wf_spl_literal(src, start, len).end;
            }
            if (hidden != 0u)
            {
                memset(view + start, ' ', p - start);
            }
        }
    }
}

typedef struct WfDiagSite WfDiagSite;
struct WfDiagSite
{
    uint32_t line;
    uint32_t start;
    uint32_t end;
    uint32_t separator;
};

BUSTER_WF_DIAG_COLD
static bool wf_diag_compile(WfEngine* eng, const char* path, const uint8_t* src, uint32_t end, const uint8_t* suffix, uint32_t n, bool* failed)
{
    wf_engine_reset_warm(eng);
    // Reserve room in the unit before the path and the headers. A full replay needs no suffix.
    const bool ready = wf_load_source_buf_into_slab(eng, path, src, end + n);
    if (ready && n != 0u)
    {
        memcpy(eng->src_arena + end, suffix, n);
    }
    *failed = ready && !wf_compile_memory(eng, false);
    return ready && (!*failed || eng->fail_reason != NULL);
}

// Don't move past an error on the strength of a probe we couldn't run.
BUSTER_WF_DIAG_COLD
static bool wf_diag_match(WfEngine* eng, const char* path, const uint8_t* src, uint32_t end, const uint8_t* suffix, uint32_t n, const char* reason, bool* same)
{
    bool failed = false;
    const bool ready = n != 0u && wf_diag_compile(eng, path, src, end, suffix, n, &failed);
    *same = ready && failed && strcmp(eng->fail_reason, reason) == 0;
    return ready;
}

// The same with a brace more or fewer at the end, as long as the compiler says that the prefix needs it: the suffix can't know which arms of the
// conditionals the compiler reads. If the error is a `}` too many itself, one of the suffix's says so, too: then the prefix without it must fail.
BUSTER_WF_DIAG_COLD
static bool wf_diag_match_braces(WfEngine* eng, const char* path, const uint8_t* src, uint32_t end, uint8_t* suffix, uint32_t n, const char* reason, bool* same)
{
    const bool stray = strcmp(reason, BUSTER_WF_DIAG_CLOSER) == 0;
    bool ready = wf_diag_match(eng, path, src, end, suffix, n, reason, same);
    const bool failed = ready && eng->failed;
    const bool more = failed && !stray && strcmp(eng->fail_reason, BUSTER_WF_DIAG_BRACE) == 0;
    bool again = failed && *same == stray && (more || strcmp(eng->fail_reason, BUSTER_WF_DIAG_CLOSER) == 0);
    for (uint32_t i = 0u; again && i < BUSTER_WF_DIAG_BRACES; i += 1u)
    {
        uint32_t last = n;
        while (last != 0u && suffix[last - 1u] != '}')
        {
            last -= 1u;
        }
        if (more ? n == BUSTER_WF_DIAG_SUFFIX : last == 0u)
        {
            break;
        }
        suffix[more ? n : last - 1u] = more ? '}' : '\n';
        n = more ? n + 1u : last;
        bool found = false;
        ready = wf_diag_match(eng, path, src, end, suffix, n, reason, &found);
        *same = stray ? ready && eng->failed : found;
        again = ready && eng->failed && strcmp(eng->fail_reason, more ? BUSTER_WF_DIAG_BRACE : BUSTER_WF_DIAG_CLOSER) == 0;
    }
    return ready;
}

// Closing a correct function between a goto and its target creates the same message as a missing
// label in a later function. Count the match only if it survives the real closing brace as well.
BUSTER_WF_DIAG_COLD
static bool wf_diag_probe(WfEngine* eng, const char* path, const WfDiagSource* unit, uint32_t end, const char* reason, bool* same)
{
    const uint8_t* const src = unit->src;
    const uint32_t len = unit->len;
    uint8_t suffix[BUSTER_WF_DIAG_SUFFIX];
    // Leave an unmatched parenthesis open only after checking the whole source for a mate.
    uint32_t paren = end;
    const uint32_t n = wf_diag_suffix(unit->view, end, suffix, strcmp(reason, BUSTER_WF_DIAG_PAREN) == 0 ? &paren : NULL, NULL, NULL);
    bool ready = wf_diag_match_braces(eng, path, src, end, suffix, n, reason, same);
    if (ready && *same && strncmp(reason, "use of undeclared label", 23u) == 0 && memchr(suffix, '}', n) != NULL)
    {
        uint32_t body_end = end;
        const uint32_t m = wf_diag_suffix(unit->view, len, suffix, NULL, &body_end, NULL);
        ready = body_end > end && wf_diag_match(eng, path, src, body_end, suffix, m, reason, same);
    }
    return ready;
}

// The line from LO up to HI to cut the unit behind, near MID: one where a statement ends, if there is any. A cut inside an expression or a
// parameter list has errors of its own (`,);`), and the search would go past the real one.
BUSTER_WF_DIAG_COLD
static uint32_t wf_diag_cut(const WfDiagSource* unit, uint32_t lo, uint32_t mid, uint32_t hi)
{
    uint32_t up = mid;
    uint32_t down = mid;
    while (up < hi && ((unit->whole[up >> 6] >> (up & 63u)) & 1u) == 0u)
    {
        up += 1u;
    }
    while (up == hi && down > lo && ((unit->whole[(down - 1u) >> 6] >> ((down - 1u) & 63u)) & 1u) == 0u)
    {
        down -= 1u;
    }
    return up < hi ? up : down > lo ? down - 1u : mid;
}

// Bisect the logical line ends, counting physical lines for the answer. In particular test the final
// candidate even when it is EOF: closing the input can make the original error disappear.
BUSTER_WF_DIAG_COLD
static WfDiagSite wf_diag_search(WfEngine* eng, const char* path, const WfDiagSource* unit, const char* reason)
{
    const uint8_t* const src = unit->src;
    const uint32_t* const ends = unit->ends;
    const uint32_t len = unit->len;
    const uint32_t count = unit->count;
    WfDiagSite site = { 0 };
    bool same = false;
    uint32_t lo = 0u;
    uint32_t hi = count;
    bool ok = true;
    if (strcmp(reason, BUSTER_WF_DIAG_PAREN) == 0)
    {
        // Testing shorter inputs for an open parenthesis alone would blame a well-formed multiline
        // call. Start with the first '(' that has no mate in the entire source.
        uint8_t suffix[BUSTER_WF_DIAG_SUFFIX];
        uint32_t paren = len;
        ok = wf_diag_suffix(unit->view, len, suffix, &paren, NULL, NULL) != 0u && paren < len;
        while (lo < count && ends[lo] <= paren)
        {
            lo += 1u;
        }
        if (ok)
        {
            ok = wf_diag_probe(eng, path, unit, ends[lo], reason, &same) && same;
            hi = lo;
        }
    }
    if (ok && lo < hi)
    {
        uint8_t suffix[BUSTER_WF_DIAG_SUFFIX];
        memset(unit->whole, 0, ((size_t)count + 63u) / 64u * sizeof(uint64_t));
        (void)wf_diag_suffix(unit->view, len, suffix, NULL, NULL, unit);
    }
    while (ok && lo < hi)
    {
        const uint32_t mid = wf_diag_cut(unit, lo, lo + (hi - lo) / 2u, hi);
        ok = wf_diag_probe(eng, path, unit, ends[mid], reason, &same);
        if (same)
        {
            hi = mid;
        }
        else
        {
            lo = mid + 1u;
        }
#if BUSTER_WF_OPT
        // Some errors are found only by the ordinary reader when a function falls back to it.
        // If optimization of the prefixes skipped the check, let that reader try once on its
        // own. Keep the optimizer's predefines and storage, but leave capture off.
        if (ok && lo == count && eng->opt->initialized && eng->opt->capture_active)
        {
            wf_engine_reset_warm(eng);
            eng->opt->initialized = false;
            lo = 0u;
        }
#endif
    }
    // Every assignment to hi came from an exact match. An error in a forced include or command-line
    // definition may reproduce even without a byte of the input.
    if (ok && hi < count && (hi != 0u || (eng->cli_include_count == 0u && eng->cli_define_count == 0u) ||
                             (wf_diag_probe(eng, path, unit, 0u, reason, &same) && !same)))
    {
        site.start = hi == 0u ? 0u : ends[hi - 1u];
        site.end = ends[hi];
        site.line = 1u + wf_pp_count_newlines_avx512(src, site.end - 1u, false);
    }
    return site;
}

// The token-pair check can already have located the token in the unit's own text.
BUSTER_WF_DIAG_COLD
static WfDiagSite wf_diag_locate(WfEngine* eng, const char* path, const WfDiagSource* unit, const char** message)
{
    const uint8_t* const src = unit->src;
    WfDiagSite site = { 0 };
    if (strncmp(*message, "line ", 5u) == 0)
    {
        char* end = NULL;
        const unsigned long number = strtoul(*message + 5u, &end, 10);
        if (number > 0u && number <= UINT32_MAX && end[0] == ':' && end[1] == ' ')
        {
            site.line = (uint32_t)number;
            *message = end + 2u;
            for (uint32_t i = 1u; i < site.line && site.start < unit->len; i += 1u)
            {
                const uint8_t* const nl = memchr(src + site.start, '\n', unit->len - site.start);
                site.start = nl != NULL ? (uint32_t)(nl + 1u - src) : unit->len;
            }
            if (site.start < unit->len)
            {
                site.end = wf_guard_skip_line(src, site.start, unit->len);
            }
            else
            {
                site.line = 0u;
            }
        }
    }
    else if (unit->count != 0u)
    {
        site = wf_diag_search(eng, path, unit, *message);
    }
    if (site.line != 0u)
    {
        const uint32_t pos = wf_diag_separator(unit->view, site.start, *message);
        if (pos < site.start)
        {
            site.line = 1u + wf_pp_count_newlines_avx512(src, pos, false);
            site.separator = pos + (src[pos] == unit->view[pos] ? 1u : 2u);
        }
    }
    return site;
}

// Preserve physical lines, the surrounding braces and the statement's semicolon. Keep the
// removed spellings separately: references to a lost declaration are not independent errors.
BUSTER_WF_DIAG_COLD
static void wf_diag_blank(WfDiagSource* unit, uint32_t first, uint32_t end, bool may_declare)
{
    if (may_declare)
    {
        for (uint32_t p = first; p < end;)
        {
            p = (uint32_t)(wf_skip_blank_cold(unit->src + p) - unit->src);
            if (p >= end)
            {
                break;
            }
            if (unit->src[p] == '"' || unit->src[p] == '\'')
            {
                p = (uint32_t)wf_spl_literal(unit->src, p, end).end;
            }
            else
            {
                unit->removed[p] = unit->src[p];
                unit->lost_names = true;
                p += 1u;
            }
        }
    }
    for (uint32_t p = first; p < end; p += 1u)
    {
        if (unit->src[p] != '\n' && unit->src[p] != '\r')
        {
            unit->src[p] = ' ';
        }
    }
}

// A missing separator is better repaired than suppressed: it can be the only thing wrong
// with a declaration. Each retry can insert at most one byte. No newline changes its number.
BUSTER_WF_DIAG_COLD
static void wf_diag_insert(WfDiagSource* unit, uint32_t pos, uint8_t c)
{
    memmove(unit->src + pos + 1u, unit->src + pos, unit->len - pos);
    memmove(unit->removed + pos + 1u, unit->removed + pos, unit->len - pos);
    unit->src[pos] = c;
    unit->removed[pos] = 0u;
    unit->len += 1u;
    for (uint32_t i = 0u; i < unit->count; i += 1u)
    {
        unit->ends[i] += unit->ends[i] > pos ? 1u : 0u;
    }
}

// A control header and its body are separate candidates, even when both fit on one
// line. Leave the header in place when the body fails, so an else still has its if.
BUSTER_WF_DIAG_COLD
static bool wf_diag_control(const uint8_t* src, uint32_t first, uint32_t open)
{
    const uint32_t n = wf_name_end_padded(src, first, open) - first;
    const uint8_t* const s = src + first;
    return (n == 2u && memcmp(s, "if", n) == 0) || (n == 3u && memcmp(s, "for", n) == 0) ||
           (n == 5u && memcmp(s, "while", n) == 0) || (n == 6u && memcmp(s, "switch", n) == 0);
}

// Keep a simple declarator, including its type and pointer stars. Removing a required
// initializer (in particular __auto_type) would itself be a new error.
BUSTER_WF_DIAG_COLD
static bool wf_diag_declaration(const uint8_t* src, uint32_t first, uint32_t equal)
{
    const uint32_t type_end = wf_name_end_padded(src, first, equal);
    const uint8_t* name = wf_skip_blank_cold(src + type_end);
    bool named = false;
    bool ok = type_end > first && (type_end - first != 11u || memcmp(src + first, "__auto_type", 11u) != 0);
    while (ok && name < src + equal)
    {
        const uint32_t start = (uint32_t)(name - src);
        const uint32_t end = wf_name_end_padded(src, start, equal);
        named = start < end;
        ok = (named && (end - start != 11u || memcmp(name, "__auto_type", 11u) != 0)) || *name == '*';
        name = wf_skip_blank_cold(named ? src + end : name + 1u);
    }
    return ok && named && name == src + equal && src[equal + 1u] != '=';
}

typedef struct WfDiagStatement WfDiagStatement;
struct WfDiagStatement
{
    uint32_t first;
    uint32_t control;
    uint32_t equal;
    uint32_t comma;
    uint32_t semis;
    uint32_t questions;
    uint32_t separators[2];
};

// Do not erase the body of a loop or leave an orphaned else. In a for header the
// two semicolons are part of the syntax, and the initializer may declare a name.
BUSTER_WF_DIAG_COLD
static bool wf_diag_erase(WfDiagSource* unit, const WfDiagStatement* stmt, uint32_t end, const char* reason)
{
    uint8_t* const src = unit->src;
    const uint32_t first = stmt->first;
    bool changed = false;
    if (stmt->control < end)
    {
        const uint32_t arg = (uint32_t)(wf_skip_blank_cold(src + stmt->control + 1u) - src);
        const bool loop = memcmp(src + first, "for", 3u) == 0;
        // Preserve the initializer while clearing the condition and increment. A
        // variable it declares can hide an outer variable with another type.
        const bool tail = loop && stmt->semis == 2u &&
                          (wf_skip_blank_cold(src + stmt->separators[0] + 1u) != src + stmt->separators[1] ||
                           wf_skip_blank_cold(src + stmt->separators[1] + 1u) != src + end);
        const bool empty = loop && stmt->semis == 2u && !tail && arg == stmt->separators[0];
        const bool constant = !loop && src[arg] == '1' && wf_skip_blank_cold(src + arg + 1u) == src + end;
        if (arg < end && (!loop || stmt->semis == 2u) && !empty && !constant)
        {
            wf_diag_blank(unit, tail ? stmt->separators[0] + 1u : arg, end, loop && !tail);
            if (loop)
            {
                src[stmt->separators[0]] = ';';
                src[stmt->separators[1]] = ';';
            }
            else
            {
                src[arg] = '1';
            }
            changed = true;
        }
    }
    else
    {
        const uint32_t name_end = wf_name_end_padded(src, first, end);
        const bool ret = name_end == first + 6u && memcmp(src + first, "return", 6u) == 0;
        // A bad pair can straddle two declarations with a missing semicolon. Either
        // declarator might then be lost, just as in a comma-separated declaration.
        const bool init = !ret && stmt->equal < end && wf_diag_declaration(src, first, stmt->equal);
        const uint8_t* const next = wf_skip_blank_cold(src + name_end);
        const bool paren = *next == '(' && (stmt->equal < end || *wf_skip_blank_cold(next + 1u) == '*');
        const bool decl = name_end > first && (wf_is_name_byte(*next) || *next == '*' || paren);
        // A single name before '=' can also follow an anonymous struct's closing brace.
        // Never mark an undeclared assignment target or a name used on its right.
        const bool single = name_end > first && stmt->equal < end && next == src + stmt->equal;
        if (single && strstr(reason, "undeclared") == NULL)
        {
            memcpy(unit->removed + first, src + first, name_end - first);
            unit->lost_names = true;
        }
        const bool multiple = stmt->comma < end || strstr(reason, "unexpected '") != NULL;
        const bool names = !ret && decl && (!init || multiple);
        // The leading type name itself was not declared by this statement.
        const uint32_t start = init ? stmt->equal : first;
        const uint32_t record = names && !init ? name_end : start;
        const uint32_t stop = names && !multiple && stmt->equal < end ? stmt->equal : end;
        wf_diag_blank(unit, start, record, false);
        wf_diag_blank(unit, record, stop, names);
        wf_diag_blank(unit, stop, end, false);
        changed = true;
    }
    return changed;
}

// Find the statement, not the entire line. Where several end on that line, check the
// message at each candidate boundary. Never guess which side of a directive or brace failed.
BUSTER_WF_DIAG_COLD
static bool wf_diag_recover(WfEngine* eng, const char* path, WfDiagSource* unit, WfDiagSite site, const char* reason)
{
    const uint8_t* const src = unit->view;
    const uint32_t len = unit->len;
    WfDiagStatement stmt = { .first = len };
    uint8_t stack[BUSTER_WF_DIAG_DEPTH];
    uint32_t depth = 0u;
    uint32_t probes = 0u;
    const bool paren = strcmp(reason, BUSTER_WF_DIAG_PAREN) == 0;
    bool changed = false;
    // A missing 'while' after 'do { ... }' is still missing after masking the next statement.
    const bool structural = strstr(reason, "' after '}'") != NULL;
    for (uint32_t p = wf_source_bom_len(src, len); !changed && !structural && p < len;)
    {
        p = (uint32_t)(wf_skip_blank_cold(src + p) - src);
        if (site.separator != 0u && p >= site.separator)
        {
            // A token pair in a braced initializer can be missing a comma. The
            // previous token's line is still right, but inserting ';' is wrong.
            if (depth == 0u)
            {
                wf_diag_insert(unit, site.separator, ';');
                changed = true;
                break;
            }
            site.separator = 0u;
        }
        if (p >= len || (stmt.first == len && p >= site.end))
        {
            break;
        }
        const uint8_t c = src[p];
        if (c == '#')
        {
            const uint32_t end = wf_guard_skip_line(src, p, len);
            if (end > site.start)
            {
                if (p < site.end && (strcmp(reason, "#error directive") == 0 || strncmp(reason, "invalid preprocessing directive ", 32u) == 0))
                {
                    wf_diag_blank(unit, p, end, false);
                    changed = true;
                }
                break;
            }
            stmt.first = len;
            p = end;
            continue;
        }
        if (stmt.first == len)
        {
            // Preserve labels and the introducers of an unbraced statement.
            const uint32_t end = wf_name_end_padded(src, p, len);
            if (end > p)
            {
                const uint32_t next = (uint32_t)(wf_skip_blank_cold(src + end) - src);
                if (src[next] == ':' || (end == p + 4u && memcmp(src + p, "else", 4u) == 0) ||
                    (end == p + 2u && memcmp(src + p, "do", 2u) == 0))
                {
                    p = next + (src[next] == ':' ? 1u : 0u);
                    continue;
                }
            }
            stmt = (WfDiagStatement){ .first = p, .equal = len, .control = len, .comma = len };
        }
        if (c == '"' || c == '\'')
        {
            const WfSplLiteral lit = wf_spl_literal(src, p, len);
            if (lit.open)
            {
                // A missing quote ends at newline. The next semicolon belongs to
                // another statement, even when both statements are in the same block.
                if (depth == 0u && lit.end > site.start && p < site.end && strncmp(reason, "missing terminating ", 20u) == 0)
                {
                    wf_diag_blank(unit, stmt.first, (uint32_t)lit.end, stmt.equal < len);
                    unit->src[stmt.first] = ';';
                    changed = true;
                }
                break;
            }
            p = (uint32_t)lit.end;
            continue;
        }
        // Braces inside an expression belong to it (a compound literal, statement
        // expression or braced initializer). Never cut between them and the outer ';'.
        if (paren && depth == 1u && p >= site.start && stmt.control != len &&
            (c == '{' || (c == ';' && memcmp(src + stmt.first, "while", 5u) == 0)))
        {
            wf_diag_insert(unit, p, ')');
            changed = true;
            break;
        }
        if (paren && c == '{' && depth != 0u && p >= site.start)
        {
            break;
        }
        if (c == '(' || c == '[' || (c == '{' && (depth != 0u || stmt.equal != len)))
        {
            if (c == '(' && depth == 0u && wf_diag_control(src, stmt.first, p))
            {
                stmt.control = p;
            }
            if (depth == BUSTER_WF_DIAG_DEPTH)
            {
                break;
            }
            stack[depth++] = c == '(' ? ')' : c == '[' ? ']' : '}';
        }
        else if (depth != 0u && (c == ')' || c == ']' || c == '}'))
        {
            if (stack[--depth] != c)
            {
                break;
            }
        }
        else if (c == '?' && depth == 0u)
        {
            stmt.questions += 1u;
        }
        else if (c == ':' && depth == 0u && stmt.questions != 0u)
        {
            stmt.questions -= 1u;
        }
        else if (c == ':' && depth == 0u && memcmp(src + stmt.first, "case", 4u) == 0 && !wf_is_name_byte(src[stmt.first + 4u]))
        {
            stmt.first = len;
        }
        else if (c == '{' || c == '}')
        {
            stmt.first = len;
        }
        else if (c == '=' && depth == 0u && stmt.equal == len)
        {
            stmt.equal = p;
        }
        else if (c == ',' && depth == 0u && stmt.equal != len)
        {
            stmt.comma = p;
        }
        if (stmt.control != len && depth == 1u && c == ';')
        {
            if (stmt.semis < 2u)
            {
                stmt.separators[stmt.semis] = p;
            }
            stmt.semis += 1u;
        }
        const bool header = c == ')' && depth == 0u && stmt.control != len;
        if (header && memcmp(src + stmt.first, "for", 3u) == 0 && stmt.semis != 2u)
        {
            break;
        }
        if (header || (c == ';' && (depth == 0u || (paren && depth == 1u && p >= site.start && stmt.control == len))))
        {
            if (stmt.first < p && stmt.first < site.end && p >= site.start)
            {
                bool same = true;
                if (header || (p + 1u < site.end && wf_skip_blank_cold(src + p + 1u) < src + site.end))
                {
                    probes += 1u;
                    if (probes > BUSTER_WF_DIAG_LIMIT || !wf_diag_probe(eng, path, unit, p + 1u, reason, &same))
                    {
                        break;
                    }
                }
                if (same)
                {
                    changed = wf_diag_erase(unit, &stmt, p, reason);
                    break;
                }
            }
            stmt.first = len;
            depth = 0u;
        }
        p += 1u;
    }
    return changed;
}

typedef struct WfDiagError WfDiagError;
struct WfDiagError
{
    uint32_t line;
    char text[sizeof(((WfEngine*)0)->fail_text)];
};

BUSTER_WF_DIAG_COLD
static bool wf_diag_removed(const WfDiagSource* unit, const uint8_t* name, size_t n)
{
    const uint8_t* const gone = unit->removed;
    bool found = false;
    for (uint32_t p = 0u; !found && n != 0u && p + n <= unit->len; p += 1u)
    {
        const uint8_t* const start = memchr(gone + p, name[0], unit->len - p - n + 1u);
        if (start == NULL)
        {
            break;
        }
        p = (uint32_t)(start - gone);
        found = (p == 0u || !wf_is_name_byte(start[-1])) && !wf_is_name_byte(start[n]) && memcmp(start, name, n) == 0;
    }
    return found;
}

// A lost shadowing declaration may expose an outer name. Its type can then produce
// a new constraint error or a failed assertion, with no name in the message at all.
// Be conservative on a line that still mentions a possible lost declarator.
BUSTER_WF_DIAG_COLD
static bool wf_diag_depends(const WfDiagSource* unit, WfDiagSite site)
{
    const uint8_t* const src = unit->view;
    bool depends = false;
    uint32_t names = 0u;
    for (uint32_t p = site.start; !depends && p < site.end;)
    {
        p = (uint32_t)(wf_skip_blank_cold(src + p) - src);
        if (p >= site.end)
        {
            break;
        }
        if (src[p] == '"' || src[p] == '\'')
        {
            p = (uint32_t)wf_spl_literal(src, p, site.end).end;
        }
        else if (wf_is_name_byte(src[p]))
        {
            const uint32_t end = wf_name_end_padded(src, p, site.end);
            if (end == p)
            {
                break;
            }
            if (src[p] < '0' || src[p] > '9')
            {
                names += 1u;
                depends = names > 64u || wf_diag_removed(unit, src + p, end - p);
            }
            p = end;
        }
        else
        {
            p += 1u;
        }
    }
    return depends;
}

BUSTER_WF_DIAG_COLD
static bool wf_diag_quiet(const WfDiagSource* unit, const WfDiagError* errors, uint32_t count, WfDiagSite site, const char* message)
{
    bool quiet = false;
    for (uint32_t i = 0u; !quiet && i < count; i += 1u)
    {
        quiet = errors[i].line == site.line && strcmp(errors[i].text, message) == 0;
    }
    if (!quiet && unit->lost_names)
    {
        const bool missing = strstr(message, "undeclared") != NULL || strncmp(message, "unknown type name", 17u) == 0;
        if (missing || strncmp(message, "no member named", 15u) == 0)
        {
            const char* const quote = strchr(message, '\'');
            const char* const end = quote != NULL ? strchr(quote + 1u, '\'') : NULL;
            quiet = end != NULL && wf_diag_removed(unit, (const uint8_t*)quote + 1u, (size_t)(end - quote - 1));
        }
        // A missing binding cannot introduce a bad token pair, nor put a type's name where a value is due.
        const bool tokens = strncmp(message, "unexpected '", 12u) == 0 || strncmp(message, "expected an expression after '", 30u) == 0;
        if (!quiet && !missing && !tokens)
        {
            quiet = wf_diag_depends(unit, site);
        }
    }
    return quiet;
}

BUSTER_WF_DIAG_COLD
static void wf_diag_print(FILE* out, const char* path, const char* request, uint32_t line, const char* message)
{
    if (line != 0u)
    {
        if (request != NULL)
        {
            fprintf(out, "%s:%u: error: [request %s] %s\n", path, line, request, message);
        }
        else
        {
            fprintf(out, "%s:%u: error: %s\n", path, line, message);
        }
    }
    else if (request != NULL)
    {
        fprintf(out, "fatal error: wavefront compile failed (%s) [request %s]: %s\n", path, request, message);
    }
    else
    {
#if BUSTER_WF_OPT
        fprintf(out, "fatal error: wavefront opt compile failed (%s): %s\n", path, message);
#else
        fprintf(out, "fatal error: wavefront compile failed (%s): %s\n", path, message);
#endif
    }
}

BUSTER_WF_DIAG_COLD
static bool wf_diag_source_error(const char* reason)
{
    return strncmp(reason, "--opt-", 6u) != 0 && strstr(reason, "capacity exceeded") == NULL && strstr(reason, " exhausted") == NULL &&
           strstr(reason, "exceeds tile capacity") == NULL && strstr(reason, "out of memory") == NULL &&
           strstr(reason, "allocation failed") == NULL && strstr(reason, "text/reloc overflow") == NULL;
}

BUSTER_WF_DIAG_COLD
static void wf_diag_report(FILE* out, WfEngine* eng, const char* path, const char* request, WfDiagSource* unit)
{
#if BUSTER_WF_OPT
    const bool initialized = eng->opt->initialized;
#endif
    WfDiagError errors[BUSTER_WF_DIAG_LIMIT];
    uint32_t count = 0u;
    for (uint32_t attempt = 0u; attempt <= BUSTER_WF_DIAG_RETRIES; attempt += 1u)
    {
        // Both the location search and the next full compile can overwrite the engine's text.
        char saved[sizeof(eng->fail_text)];
        const char* reason = eng->fail_reason;
        if (reason == eng->fail_text)
        {
            memcpy(saved, reason, sizeof(saved));
            reason = saved;
        }
        if (unit->count != 0u)
        {
            wf_diag_view(unit);
        }
        const char* message = reason;
        const WfDiagSite site = wf_diag_locate(eng, path, unit, &message);
        if (site.line == 0u)
        {
            // Only the original error is trustworthy without a location. Later
            // failures can come from the repair itself.
            if (count == 0u)
            {
                wf_diag_print(out, path, request, 0u, message);
            }
            break;
        }
        if (count == 0u || !wf_diag_quiet(unit, errors, count, site, message))
        {
            wf_diag_print(out, path, request, site.line, message);
            errors[count].line = site.line;
            snprintf(errors[count].text, sizeof(errors[count].text), "%s", message);
            count += 1u;
        }
        // Only a failure of the complete edited unit may supply a further diagnostic. A
        // successful replay merely ends recovery; the caller still owns a failed compile.
        bool failed = false;
        const bool changed = count < BUSTER_WF_DIAG_LIMIT && attempt < BUSTER_WF_DIAG_RETRIES && unit->count != 0u &&
                             wf_diag_recover(eng, path, unit, site, reason);
#if BUSTER_WF_OPT
        // Use the reader that matched the prefix for statement probes, then replay
        // the complete unit with the original optimization settings.
        eng->opt->initialized = initialized;
#endif
        if (!changed || !wf_diag_compile(eng, path, unit->src, unit->len, NULL, 0u, &failed) || !failed ||
            !eng->failed || !wf_diag_source_error(eng->fail_reason))
        {
            break;
        }
    }
#if BUSTER_WF_OPT
    eng->opt->initialized = initialized;
#endif
}

BUSTER_WF_DIAG_COLD
static bool wf_diag_msg_less(const WfDiagMsg* a, const WfDiagMsg* b)
{
    bool less = false;
    if (a->file_rank != b->file_rank)
    {
        less = a->file_rank < b->file_rank;
    }
    else if (a->report_off != b->report_off)
    {
        less = a->report_off < b->report_off;
    }
    else if (a->spell_off != b->spell_off)
    {
        less = a->spell_off < b->spell_off;
    }
    else if (a->ctx_prev_off != b->ctx_prev_off)
    {
        less = a->ctx_prev_off < b->ctx_prev_off;
    }
    else if (a->ctx_next_off != b->ctx_next_off)
    {
        less = a->ctx_next_off < b->ctx_next_off;
    }
    else
    {
        less = a->rule < b->rule;
    }
    return less;
}

BUSTER_WF_DIAG_COLD
static void wf_diag_sift_down(WfDiagMsg* arr, uint32_t root, uint32_t end)
{
    const WfDiagMsg val = arr[root];
    uint32_t cur = root;
    while (cur * 2u + 1u < end)
    {
        uint32_t child = cur * 2u + 1u;
        if (child + 1u < end && wf_diag_msg_less(&arr[child], &arr[child + 1u]))
        {
            child += 1u;
        }
        if (wf_diag_msg_less(&val, &arr[child]))
        {
            arr[cur] = arr[child];
            cur = child;
        }
        else
        {
            break;
        }
    }
    arr[cur] = val;
}

// Iterative heapsort (no recursion, no qsort dependency outside cc_glibc.allow) for deterministic per-file order.
BUSTER_WF_DIAG_COLD
static void wf_diag_heapsort_cold(WfDiagMsg* arr, uint32_t n)
{
    if (n > 1u)
    {
        for (uint32_t start = n / 2u; start > 0u; start -= 1u)
        {
            wf_diag_sift_down(arr, start - 1u, n);
        }
        for (uint32_t end = n; end > 1u; end -= 1u)
        {
            const WfDiagMsg tmp = arr[0];
            arr[0] = arr[end - 1u];
            arr[end - 1u] = tmp;
            wf_diag_sift_down(arr, 0u, end - 1u);
        }
    }
}

// Publishes pending unit warnings in deterministic per-file order (main file first, then headers by unit span
// index, ascending byte offset within each file) with O(file_size) monotonic line counting.
BUSTER_WF_DIAG_COLD BUSTER_MAYBE_UNUSED
static void wf_cli_write_warnings_cold(FILE* out, const WfEngine* eng, const char* path, const char* request)
{
    WfDiagBuf* const buf = eng->diag_buf;
    if (buf != NULL && (buf->count != 0u || buf->overflow_count != 0u))
    {
        const WfDiagSrcMap* const sm = eng->diag_src;
        const uint32_t n = buf->count;
        // Publication ends this unit's warning collection. Sorting invalidates the indices in ht.
        // Before adding or rewinding warnings again, the next unit or diagnostic replay resets the table.
        wf_diag_heapsort_cold(buf->msgs, n);
        int32_t cur_file = -2;
        uint32_t cur_off = 0u;
        uint32_t cur_end = 0u;
        uint32_t cur_line = 1u;
        for (uint32_t i = 0u; i < n; i += 1u)
        {
            const WfDiagMsg* const m = &buf->msgs[i];
            const char* fpath = path;
            uint32_t fpath_len = (uint32_t)strlen(path);
            if (m->file_hdr >= 0 && sm != NULL && (uint32_t)m->file_hdr < sm->count)
            {
                const WfDiagSrcSpan* const sp = &sm->spans[m->file_hdr];
                fpath = (const char*)(eng->src_arena + sp->path_off);
                fpath_len = sp->path_len;
            }
            if (m->file_hdr != cur_file)
            {
                cur_file = m->file_hdr;
                cur_line = 1u;
                if (m->file_hdr < 0)
                {
                    cur_off = eng->inc_stack[0].src_start;
                    cur_end = eng->inc_stack[0].src_end;
                }
                else if (sm != NULL && (uint32_t)m->file_hdr < sm->count)
                {
                    cur_off = sm->spans[m->file_hdr].src_start;
                    cur_end = sm->spans[m->file_hdr].src_end;
                }
                else
                {
                    cur_off = 0u;
                    cur_end = 0u;
                }
            }
            uint32_t line = 0u;
            if (m->report_off >= cur_off && m->report_off < cur_end && cur_end <= eng->src_arena_cap)
            {
                cur_line += wf_pp_count_newlines_avx512(eng->src + cur_off, m->report_off - cur_off, false);
                cur_off = m->report_off;
                line = cur_line;
            }
            if (line != 0u)
            {
                if (request != NULL)
                {
                    fprintf(out, "%.*s:%u: warning: [request %s] %s\n", (int)fpath_len, fpath, line, request, m->message);
                }
                else
                {
                    fprintf(out, "%.*s:%u: warning: %s\n", (int)fpath_len, fpath, line, m->message);
                }
            }
            else if (request != NULL)
            {
                fprintf(out, "%.*s: warning: [request %s] %s\n", (int)fpath_len, fpath, request, m->message);
            }
            else
            {
                fprintf(out, "%.*s: warning: %s\n", (int)fpath_len, fpath, m->message);
            }
        }
        if (buf->overflow_count != 0u)
        {
            if (request != NULL)
            {
                fprintf(out, "%s: warning: [request %s] %u additional diagnostic(s) exceeded buffer capacity\n",
                        path, request, buf->overflow_count);
            }
            else
            {
                fprintf(out, "%s: warning: %u additional diagnostic(s) exceeded buffer capacity\n",
                        path, buf->overflow_count);
            }
        }
    }
}

// Fast-path no-op when a unit produced no warnings (no libc startup, no allocation, no I/O).
static inline __attribute__((always_inline)) BUSTER_MAYBE_UNUSED void wf_cli_publish_warnings(
    const WfEngine* eng, const char* path, const char* request)
{
    if (BUSTER_UNLIKELY(eng->diag_buf != NULL && (eng->diag_buf->count != 0u || eng->diag_buf->overflow_count != 0u)))
    {
        wf_libc_need();
        wf_cli_write_warnings_cold(stderr, eng, path, request);
    }
}

// The search for an error's place reads all of the unit's text, and the compile has checked it for lone carriage returns (#6654) only up to
// where it stopped: checks the rest, if there is any '\r'.
BUSTER_WF_DIAG_COLD BUSTER_MAYBE_UNUSED
static void wf_diag_check_returns(WfEngine* eng)
{
    WfIncFrame* const unit = &eng->inc_stack[0];
    if (unit->cr_end != 0u && unit->cr_end != BUSTER_WF_CR_DONE)
    {
        const uint32_t size = unit->src_end - unit->src_start;
        wf_normalize_lone_cr_cold(eng, eng->src_arena + unit->src_start, size, unit->cr_end - unit->src_start, size, eng->src_mapped_len != 0u);
        unit->cr_end = BUSTER_WF_CR_DONE;
    }
}

BUSTER_WF_DIAG_COLD BUSTER_MAYBE_UNUSED
static void wf_cli_write_error(FILE* out, WfEngine* eng, const char* path, const char* reason, const char* request)
{
    const WfDiagErrSite* const es = eng->diag_buf != NULL ? &eng->diag_buf->err : NULL;
    const WfDiagSrcMap* const sm = eng->diag_src;
    if (eng->failed && es != NULL && es->valid && es->file_hdr >= 0 &&
        sm != NULL && (uint32_t)es->file_hdr < sm->count && es->line != 0u &&
        es->message != NULL && (reason == es->message || strcmp(reason, es->message) == 0))
    {
        const WfDiagSrcSpan* const sp = &sm->spans[es->file_hdr];
        const char* const hpath = (const char*)(eng->src_arena + sp->path_off);
        if (request != NULL)
        {
            fprintf(out, "%.*s:%u: error: [request %s] %s\n", (int)sp->path_len, hpath, es->line, request, es->message);
        }
        else
        {
            fprintf(out, "%.*s:%u: error: %s\n", (int)sp->path_len, hpath, es->line, es->message);
        }
    }
    else if (eng->failed && eng->fail_from_diag && eng->diag_buf == NULL && strncmp(reason, "line ", 5u) != 0)
    {
        wf_diag_print(out, path, request, 0u, reason);
    }
    else if (eng->failed && eng->in_file == path && eng->src_len != 0u && reason == eng->fail_reason && wf_diag_source_error(reason))
    {
        wf_diag_check_returns(eng);
        const uint32_t len = (uint32_t)eng->src_len;
        const uint32_t lines = wf_pp_count_newlines_avx512(eng->src, len, false) + 1u;
        const size_t capacity = (size_t)len + BUSTER_WF_DIAG_RETRIES + BUSTER_WF_SRC_PAD;
        const size_t words = ((size_t)lines + 63u) / 64u;
        const size_t size = words * sizeof(uint64_t) + (size_t)lines * sizeof(uint32_t) + 3u * capacity + BUSTER_WF_DIAG_SUFFIX;
        uint64_t* const whole = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        WfDiagSource unit = { .src = eng->src, .view = eng->src, .len = len };
        if (whole != MAP_FAILED)
        {
            uint32_t* const ends = (uint32_t*)(whole + words);
            unit.whole = whole;
            unit.ends = ends;
            unit.removed = (uint8_t*)(ends + lines);
            unit.view = unit.removed + capacity;
            unit.src = unit.view + capacity;
            memcpy(unit.src, eng->src, len);
            uint32_t p = 0u;
            while (p < len && unit.count < lines)
            {
                p = wf_guard_skip_line(unit.src, p, len);
                ends[unit.count++] = p;
            }
        }
#if BUSTER_WF_OPT
        const bool report = eng->opt->cfg.opt_report;
        void (*const fallback)(const char*, uint32_t, const char*) = eng->opt->fell_back;
        eng->opt->cfg.opt_report = false;
        eng->opt->fell_back = NULL;
#endif
        // The manifest stores one pointer to the original diagnostic, even for a token pair.
        char original[sizeof(eng->fail_text)];
        const bool restore = reason == eng->fail_text;
        if (restore)
        {
            memcpy(original, reason, sizeof(original));
        }
        wf_diag_report(out, eng, path, request, &unit);
#if BUSTER_WF_OPT
        eng->opt->cfg.opt_report = report;
        eng->opt->fell_back = fallback;
#endif
        eng->failed = true;
        eng->fail_reason = reason;
        if (restore)
        {
            memcpy(eng->fail_text, original, sizeof(original));
        }
        if (whole != MAP_FAILED)
        {
            (void)munmap(whole, size);
        }
    }
    else
    {
        wf_diag_print(out, path, request, 0u, reason);
    }
}

// As at the other fprintf sites, bring up libc before reading stderr. Keep only the existing
// output setup in the callers. In particular the search's frame belongs to the failure path.
static inline __attribute__((always_inline)) BUSTER_MAYBE_UNUSED void wf_cli_report_failure(WfEngine* eng, const char* path, const char* reason, const char* request)
{
    wf_libc_need();
    wf_cli_write_error(stderr, eng, path, reason != NULL ? reason : "memory/io", request);
}
