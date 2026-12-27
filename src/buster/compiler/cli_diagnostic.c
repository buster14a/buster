// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The C drivers' first error (#6533). Only a failed unit reaches this file, after its outputs have been
// discarded. The driver stops there, so the engine, including its options and header cache, can run the
// probes. No probe runs the driver, opens the main input again or publishes anything.

#define BUSTER_WF_DIAG_DEPTH 512u
#define BUSTER_WF_DIAG_PAREN "a '(' is never closed (expected ')')"
#define BUSTER_WF_DIAG_SUFFIX (4u + 2u * BUSTER_WF_DIAG_DEPTH + 7u * sizeof(((WfEngine*)0)->pp_if_stack))
#define BUSTER_WF_DIAG_COLD __attribute__((noinline, cold, section(".text.wf_diagnostic")))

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
                    matches = wf_kw_tok_kind[i + 1u] == WF_TOK_KW_BREAK || wf_kw_tok_kind[i + 1u] == WF_TOK_KW_CONTINUE;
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

// Complete a prefix for the reader. A half-read function would otherwise hide even an error in its first
// statement. The stack holds the closing punctuation in nesting order. Skip literals, comments and whole
// directives with the front end's scanners. The guess is useful only if the compiler confirms the message.
BUSTER_WF_DIAG_COLD
static uint32_t wf_diag_suffix(const uint8_t* src, uint32_t end, uint8_t* suffix, uint32_t* paren, uint32_t* body_end)
{
    uint32_t stack[BUSTER_WF_DIAG_DEPTH];
    uint32_t depth = 0u;
    uint32_t groups = 0u;
    uint32_t n = 0u;
    uint8_t last = ';';
    bool ok = true;
    for (uint32_t p = wf_source_bom_len(src, end); ok && p < end;)
    {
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
            }
            else if (groups != 0u && memcmp(name, "endif", 5u) == 0 && !wf_is_name_byte(name[5]))
            {
                groups -= 1u;
            }
            p = wf_guard_skip_line(src, p, end);
        }
        else if (c == '"' || c == '\'')
        {
            p = (uint32_t)wf_spl_literal(src, p - 1u, end).end;
            last = c;
        }
        else if (c > ' ')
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

// Return false on a probe we couldn't run. That must stop the search, since counting it as a different
// diagnostic could move the answer past the error.
BUSTER_WF_DIAG_COLD
static bool wf_diag_match(WfEngine* eng, const char* path, const uint8_t* src, uint32_t end, const uint8_t* suffix, uint32_t n, const char* reason, bool* same)
{
    wf_engine_reset_warm(eng);
    // The copy has room for a suffix beyond even the last line. Reserve that room in the unit as well,
    // before the path and the headers, then replace those last n bytes with the actual punctuation.
    bool ready = n != 0u && wf_load_source_buf_into_slab(eng, path, src, end + n);
    if (ready)
    {
        memcpy(eng->src_arena + end, suffix, n);
        const bool built = wf_compile_memory(eng, false);
        ready = built || eng->fail_reason != NULL;
        *same = ready && !built && strcmp(eng->fail_reason, reason) == 0;
    }
    return ready;
}

// Closing a correct function between a goto and its target creates the same message as a missing
// label in a later function. Count the match only if it survives the real closing brace as well.
BUSTER_WF_DIAG_COLD
static bool wf_diag_probe(WfEngine* eng, const char* path, const uint8_t* src, uint32_t len, uint32_t end, const char* reason, bool* same)
{
    uint8_t suffix[BUSTER_WF_DIAG_SUFFIX];
    // Leave an unmatched parenthesis open only after checking the whole source for a mate.
    uint32_t paren = end;
    const uint32_t n = wf_diag_suffix(src, end, suffix, strcmp(reason, BUSTER_WF_DIAG_PAREN) == 0 ? &paren : NULL, NULL);
    bool ready = wf_diag_match(eng, path, src, end, suffix, n, reason, same);
    if (ready && *same && strncmp(reason, "use of undeclared label", 23u) == 0 && memchr(suffix, '}', n) != NULL)
    {
        uint32_t body_end = end;
        const uint32_t m = wf_diag_suffix(src, len, suffix, NULL, &body_end);
        ready = body_end > end && wf_diag_match(eng, path, src, body_end, suffix, m, reason, same);
    }
    return ready;
}

// Bisect the logical line ends, counting physical lines for the answer. In particular test the final
// candidate even when it is EOF: closing the input can make the original error disappear.
BUSTER_WF_DIAG_COLD
static uint32_t wf_diag_search(WfEngine* eng, const char* path, const char* reason)
{
    const uint32_t len = (uint32_t)eng->src_len;
    const uint32_t lines = wf_pp_count_newlines_avx512(eng->src, len) + 1u;
    const size_t size = (size_t)lines * sizeof(uint32_t) + len + BUSTER_WF_SRC_PAD + BUSTER_WF_DIAG_SUFFIX;
    uint32_t* const ends = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    uint32_t line = 0u;
    if (ends != MAP_FAILED)
    {
        uint8_t* const src = (uint8_t*)(ends + lines);
        memcpy(src, eng->src, len);
        uint32_t count = 0u;
        uint32_t p = 0u;
        while (p < len && count < lines)
        {
            p = wf_guard_skip_line(src, p, len);
            ends[count++] = p;
        }
#if BUSTER_WF_OPT
        eng->opt->cfg.opt_report = false;
        eng->opt->fell_back = NULL;
#endif
        bool same = false;
        uint32_t lo = 0u;
        uint32_t hi = count;
        bool ok = p == len;
        if (ok && strcmp(reason, BUSTER_WF_DIAG_PAREN) == 0)
        {
            // Testing shorter inputs for an open parenthesis alone would blame a well-formed multiline
            // call. Start with the first '(' that has no mate in the entire source.
            uint8_t suffix[BUSTER_WF_DIAG_SUFFIX];
            uint32_t paren = len;
            ok = wf_diag_suffix(src, len, suffix, &paren, NULL) != 0u && paren < len;
            while (lo < count && ends[lo] <= paren)
            {
                lo += 1u;
            }
            if (ok)
            {
                ok = wf_diag_probe(eng, path, src, len, ends[lo], reason, &same) && same;
                hi = lo;
            }
        }
        while (ok && lo < hi)
        {
            const uint32_t mid = lo + (hi - lo) / 2u;
            ok = wf_diag_probe(eng, path, src, len, ends[mid], reason, &same);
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
                                 (wf_diag_probe(eng, path, src, len, 0u, reason, &same) && !same)))
        {
            const uint32_t start = hi == 0u ? 0u : ends[hi - 1u];
            const uint32_t pos = wf_diag_separator(src, start, reason);
            line = 1u + wf_pp_count_newlines_avx512(src, pos == start ? ends[hi] - 1u : pos);
        }
        (void)munmap(ends, size);
    }
    return line;
}

BUSTER_WF_DIAG_COLD BUSTER_MAYBE_UNUSED
static void wf_cli_write_error(FILE* out, WfEngine* eng, const char* path, const char* reason, const char* request)
{
    uint32_t line = 0u;
    const char* message = reason;
    if (eng->failed && eng->in_file == path && eng->src_len != 0u && reason == eng->fail_reason)
    {
        if (strncmp(reason, "line ", 5u) == 0)
        {
            // The token-pair check already found its token in the unit's own text.
            char* end = NULL;
            const unsigned long number = strtoul(reason + 5u, &end, 10);
            if (number > 0u && number <= UINT32_MAX && end[0] == ':' && end[1] == ' ')
            {
                line = (uint32_t)number;
                message = end + 2u;
                uint32_t start = 0u;
                for (uint32_t i = 1u; i < line && start < eng->src_len; i += 1u)
                {
                    const uint8_t* const nl = memchr(eng->src + start, '\n', eng->src_len - start);
                    start = nl != NULL ? (uint32_t)(nl + 1u - eng->src) : (uint32_t)eng->src_len;
                }
                const uint32_t pos = wf_diag_separator(eng->src, start, message);
                if (pos < start)
                {
                    line = 1u + wf_pp_count_newlines_avx512(eng->src, pos);
                }
            }
        }
        // Resource limits and optimizer refusals are not errors in a line of C.
        else if (strncmp(reason, "--opt-", 6u) != 0 && strstr(reason, "capacity exceeded") == NULL)
        {
            // A probe that fails with a name of its own overwrites fail_text. The manifest report
            // still needs the original after this function returns.
            char saved[sizeof(eng->fail_text)];
            const bool named = reason == eng->fail_text;
            if (named)
            {
                memcpy(saved, reason, sizeof(saved));
            }
            line = wf_diag_search(eng, path, named ? saved : reason);
            if (named)
            {
                memcpy(eng->fail_text, saved, sizeof(saved));
            }
        }
    }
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

// As at the other fprintf sites, bring up libc before reading stderr. Keep only the existing
// output setup in the callers. In particular the search's frame belongs to the failure path.
static inline __attribute__((always_inline)) BUSTER_MAYBE_UNUSED void wf_cli_report_failure(WfEngine* eng, const char* path, const char* reason, const char* request)
{
    wf_libc_need();
    wf_cli_write_error(stderr, eng, path, reason != NULL ? reason : "memory/io", request);
}
