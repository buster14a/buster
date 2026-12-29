// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// What a C++ file's text needs before the engine's lexer and preprocessor, which know C's forms, can read it (#6135).
//
// cxx_normalise runs once for each file, when it is loaded. C's scanners find literals on their own in many places (a
// directive's end, a skipped group, a macro's body, an include guard, an #if), and none of them knows a raw string or a
// digit separator. So a file that has one is rewritten into forms that all of them know, with every line where it was:
//   R"d(...)d"   becomes "\MPPPPPPPP", M the byte BUSTER_CXX_RAW_MARK and P the digits of its place in the text as it was loaded,
//                which stays: cxx_raw_spelling reads it there. Its line ends follow as splices
//   1'000        becomes 1$000: a word to every scanner, as `$` is in GNU's identifiers. cxx_number_restore undoes it
// The place stands in the string's own text because the preprocessor copies lines and literals: a table by offset would
// lose them. Few files need any of this, so what each file pays is cxx_scan_text, 64 bytes a step.
//
// Not read as C++ asks: a backslash at a line's end inside a raw string's prefix (`R\` and then `"(`) or beside a digit
// separator. The scan would have to look for them in every file, and no program has one.
//
// Layout: the scan (cxx_raw_prefix to cxx_scan_text); literals' and comments' ends; a raw string's text and place
// (cxx_raw_string_text, cxx_raw_spelling); the rewrite (cxx_rewrite_text, cxx_normalise); literals' suffixes and numbers'
// spellings.
#pragma once

#include <buster/compiler/engine.h>

// Behind a backslash, the byte that no string of a program has there, and the 4-bit digits of a place, '@' and up.
#define BUSTER_CXX_RAW_MARK 0x01u
#define BUSTER_CXX_RAW_DIGITS 8u

// Set from the dialect: from C++14 on a string may have one of the standard's suffixes, which have no `_`. The scanners
// that ask take no engine.
static bool cxx_standard_suffixes;
static bool cxx_calendar_suffixes; // `d` and `y`, from C++20

// The bytes before a quote at p that make it a raw string's, from its prefix on (`R`, `LR`, `uR`, `UR`, `u8R`), or 0.
static uint32_t cxx_raw_prefix(const uint8_t* s, uint32_t p)
{
    uint32_t n = 0u;
    if (p != 0u && s[p - 1u] == 'R')
    {
        n = 1u;
        if (p >= 2u && (s[p - 2u] == 'L' || s[p - 2u] == 'u' || s[p - 2u] == 'U'))
        {
            n = 2u;
        }
        else if (p >= 3u && s[p - 2u] == '8' && s[p - 3u] == 'u')
        {
            n = 3u;
        }
        n = p > n && (wf_ident_char_lut[s[p - n - 1u]] != 0u || s[p - n - 1u] >= 0x80u) ? 0u : n;
        // In `1.R"a"` the letter belongs to the number.
        n = n != 0u && p > n && (s[p - n - 1u] == '.' || wf_num_is_sign(s[p - n - 1u])) && wf_num_covers_cold(s, 0u, p - n, false) ? 0u : n;
    }
    return n;
}

// Where the `(` is of the raw string whose opening quote is at p, or 0 when no delimiter follows it as [lex.string] allows
// one: at most 16 characters without a blank, a parenthesis or a backslash. The closing quote of "R" is told by that.
static uint32_t cxx_raw_open(const uint8_t* s, uint32_t p, uint32_t n)
{
    uint32_t open = p + 1u;
    while (open < n && open - p <= 17u && s[open] != '(' && s[open] != ')' && s[open] != '\\' && s[open] > ' ')
    {
        open += 1u;
    }
    return open < n && open - p <= 17u && s[open] == '(' ? open : 0u;
}

// Whether a splice carries the line in front of `line`, a line's start, on into it.
static bool cxx_line_carried(const uint8_t* s, uint32_t line)
{
    uint32_t end = line != 0u ? line - 1u : 0u;
    while (end != 0u && (s[end - 1u] == '\r' || s[end - 1u] == ' ' || s[end - 1u] == '\t'))
    {
        end -= 1u;
    }
    return end != 0u && s[end - 1u] == '\\';
}

// Whether the apostrophe at p, in front of a hexadecimal digit, may stand in a number: behind a word that starts with a
// digit, or that goes on from the line before.
static bool cxx_is_separator(const uint8_t* s, uint32_t p)
{
    uint32_t q = p;
    while (q != 0u && (wf_ident_char_lut[s[q - 1u]] != 0u || s[q - 1u] == '$'))
    {
        q -= 1u;
    }
    return q != p && ((s[q] >= '0' && s[q] <= '9') || (q != 0u && s[q - 1u] == '\n' && cxx_line_carried(s, q)));
}

// What the text of p's own line in front of p says about it.
typedef enum CxxLine
{
    CXX_LINE_COMMENT, // a `//` comment has it
    CXX_LINE_PLAIN,   // no literal has it: there is no quote before it, nor a splice that carries on from the line before
    CXX_LINE_UNKNOWN,
} CxxLine;

// The first `//` of the line starts a comment unless a string, a character or a block comment may hold it, which takes a
// quote or a star before it, an end of a block comment behind it, or a line before it that a splice carries on.
static CxxLine cxx_line_before(const uint8_t* s, uint32_t p)
{
    uint32_t line = p;
    while (line != 0u && s[line - 1u] != '\n')
    {
        line -= 1u;
    }
    uint32_t at = line;
    while (at + 1u < p && s[at] != '"' && s[at] != '\'' && s[at] != '*' && !(s[at] == '/' && s[at + 1u] == '/'))
    {
        at += 1u;
    }
    bool comment = at + 1u < p && s[at] == '/' && s[at + 1u] == '/';
    for (uint32_t i = at + 2u; i < p && comment; i += 1u)
    {
        comment = !(s[i] == '/' && s[i - 1u] == '*');
    }
    bool plain = true;
    for (uint32_t i = line; i < p && plain; i += 1u)
    {
        plain = s[i] != '"' && s[i] != '\'';
    }
    return cxx_line_carried(s, line) ? CXX_LINE_UNKNOWN : (comment ? CXX_LINE_COMMENT : (plain ? CXX_LINE_PLAIN : CXX_LINE_UNKNOWN));
}

// Turns the separator at s[p] into a `$`. A large file is mapped read-only and gets its own copy of the page.
BUSTER_WF_COLD
static void cxx_patch_separator(uint8_t* s, uint32_t p, bool mapped)
{
    if (mapped)
    {
        (void)wf_sys_mprotect((void*)((uintptr_t)(s + p) & ~(uintptr_t)4095u), 4096u, PROT_READ | PROT_WRITE);
    }
    s[p] = '$';
}

// Reads the n bytes at s, which BUSTER_WF_SRC_PAD zeros follow, for raw strings and digit separators. A separator whose
// line says that no literal has it is rewritten where it stands: in a comment that does no harm. Returns whether the text
// needs cxx_rewrite_text: it has a raw string, or a separator that its line leaves open.
BUSTER_WF_WARM_FE
static bool cxx_scan_text(uint8_t* s, uint32_t n, bool separators, bool mapped)
{
    // Hexadecimal digits, by a character's low seven bits.
    static const uint8_t hexadecimal[128] __attribute__((aligned(64))) = { ['0' ... '9'] = 1u, ['A' ... 'F'] = 1u, ['a' ... 'f'] = 1u };
    const __m512i v_low = _mm512_load_si512((const void*)hexadecimal);
    const __m512i v_high = _mm512_load_si512((const void*)(hexadecimal + 64));
    const __m512i v_quote = _mm512_set1_epi8('"');
    const __m512i v_apostrophe = _mm512_set1_epi8('\'');
    const __m512i v_r = _mm512_set1_epi8('R');
    bool found = false;
    uint32_t i = 0u;
    while (i < n && !found)
    {
        // A quote behind an R, and an apostrophe in front of a digit.
        __mmask64 raw = 0u;
        __mmask64 separator = 0u;
        do
        {
            const __m512i here = _mm512_loadu_si512((const void*)(s + i + 1u));
            const __m512i digits = _mm512_permutex2var_epi8(v_low, _mm512_loadu_si512((const void*)(s + i + 2u)), v_high);
            raw = _mm512_mask_cmpeq_epi8_mask(_mm512_cmpeq_epi8_mask(here, v_quote), v_r, _mm512_loadu_si512((const void*)(s + i)));
            separator = _mm512_mask_test_epi8_mask(_mm512_cmpeq_epi8_mask(here, v_apostrophe), digits, digits);
            i += 64u;
        } while (_kortestz_mask64_u8(raw, separator) != 0u && i < n);
        for (uint64_t m = (uint64_t)raw | (uint64_t)separator; m != 0u && !found; m &= m - 1u)
        {
            const uint32_t p = i - 63u + (uint32_t)_tzcnt_u64(m);
            const bool raw_string = s[p] == '"' && cxx_raw_prefix(s, p) != 0u && cxx_raw_open(s, p, n) != 0u;
            if (raw_string || (s[p] == '\'' && separators && cxx_is_separator(s, p)))
            {
                const CxxLine line = cxx_line_before(s, p);
                if (!raw_string && line == CXX_LINE_PLAIN)
                {
                    cxx_patch_separator(s, p, mapped);
                }
                else
                {
                    found = line != CXX_LINE_COMMENT;
                }
            }
        }
    }
    return found;
}

// The place of the text's next character behind the one at p, over any splices ([lex.phases]/2), or n.
static inline uint32_t cxx_after(const uint8_t* s, uint32_t p, uint32_t n)
{
    return (uint32_t)wf_spl_skip(s, (uint64_t)p + 1u, n);
}

// The end of the string literal or character constant whose opening quote is at p: behind its closing quote, or at the
// newline that leaves it open.
static uint32_t cxx_quoted_end(const uint8_t* s, uint32_t p, uint32_t n)
{
    const uint8_t quote = s[p];
    uint32_t q = cxx_after(s, p, n);
    while (q < n && s[q] != quote && s[q] != '\n')
    {
        q = s[q] == '\\' ? cxx_after(s, q, n) : q;
        q = q < n && s[q] != '\n' ? cxx_after(s, q, n) : q;
    }
    return q < n && s[q] == quote ? q + 1u : q;
}

// The end of the comment whose second character is at q: its line's newline, or behind its `*` and `/`.
static uint32_t cxx_comment_end(const uint8_t* s, uint32_t q, uint32_t n)
{
    const bool line = s[q] == '/';
    uint32_t end = cxx_after(s, q, n);
    bool open = true;
    while (open && end < n)
    {
        const uint32_t next = cxx_after(s, end, n);
        const bool closes = !line && s[end] == '*' && next < n && s[next] == '/';
        open = line ? s[end] != '\n' : !closes;
        end = closes ? next + 1u : (open ? next : end);
    }
    return end;
}

// The raw string whose opening quote is at p: where its text starts and ends, and the place behind its closing quote.
// False when it has no delimiter as [lex.string] allows, or no end.
static bool cxx_raw_string_text(const uint8_t* s, uint32_t p, uint32_t n, uint32_t* out_from, uint32_t* out_to, uint32_t* out_end)
{
    const uint32_t open = cxx_raw_open(s, p, n);
    const uint32_t mark = open - (p + 1u);
    bool found = false;
    if (open != 0u)
    {
        for (uint32_t q = open + 1u; q + mark + 1u < n && !found; q += 1u)
        {
            const uint8_t* const next = (const uint8_t*)memchr(s + q, ')', n - q);
            q = next != NULL ? (uint32_t)(next - s) : n;
            if (q + mark + 1u < n && s[q + mark + 1u] == '"' && memcmp(s + q + 1u, s + p + 1u, mark) == 0)
            {
                *out_from = open + 1u;
                *out_to = q;
                *out_end = q + mark + 2u;
                found = true;
            }
        }
    }
    return found;
}

// The place of the raw string whose rewritten form has its opening quote at `quote`: of its R, in the text as it was
// loaded. UINT32_MAX for any other string.
static uint32_t cxx_raw_string_at(const WfEngine* eng, uint32_t quote)
{
    const uint8_t* const s = eng->src + quote;
    uint32_t result = UINT32_MAX;
    if (s[0] == '"' && s[1] == '\\' && s[2] == BUSTER_CXX_RAW_MARK)
    {
        result = 0u;
        for (uint32_t i = 0u; i < BUSTER_CXX_RAW_DIGITS; i += 1u)
        {
            result |= (uint32_t)(s[3u + i] - '@') << (4u * i);
        }
    }
    return result;
}

// The string literal's own spelling, from the R on and with its suffix, where its rewritten form has its opening quote at
// `quote`. Returns its length, at most capacity, or 0 when the string there was no raw one.
BUSTER_WF_COLD
static uint32_t cxx_raw_spelling(const WfEngine* eng, uint32_t quote, uint8_t* out, uint32_t capacity)
{
    const uint32_t place = cxx_raw_string_at(eng, quote);
    const uint32_t limit = eng->src_arena_cap;
    uint32_t from = 0u;
    uint32_t to = 0u;
    uint32_t behind = 0u;
    uint32_t result = 0u;
    if (place < limit && cxx_raw_string_text(eng->src, place + 1u, limit, &from, &to, &behind))
    {
        const uint32_t length = behind - place + cxx_literal_suffix(eng->src, behind, limit, true);
        result = length < capacity ? length : capacity;
        memcpy(out, eng->src + place, result);
    }
    return result;
}

typedef struct CxxRewriter CxxRewriter;
struct CxxRewriter
{
    uint8_t* out; // NULL while only counting
    uint32_t count;
    bool open; // a raw string has no end
};

static inline void cxx_rewrite_put(CxxRewriter* w, const uint8_t* bytes, uint32_t n)
{
    if (w->out != NULL)
    {
        memcpy(w->out + w->count, bytes, n);
    }
    w->count += n;
}

// The n bytes at s, whose place in the arena is `base`, with their raw strings and digit separators rewritten; returns
// whether there were any. It reads the text as C++'s phase 3 does, so that a quote in a comment, a string, a character or
// a number is none. Scalar: it runs only for the few files that cxx_scan_text picks.
BUSTER_WF_COLD
static bool cxx_rewrite_text(CxxRewriter* w, const uint8_t* s, uint32_t n, uint32_t base, bool separators)
{
    bool changed = false;
    uint32_t p = 0u;
    while (p < n)
    {
        const uint8_t c = s[p];
        const uint32_t next = cxx_after(s, p, n);
        const uint8_t d = next < n ? s[next] : 0u;
        uint32_t end = p + 1u;
        bool done = false;
        if (c == '/' && (d == '/' || d == '*'))
        {
            end = cxx_comment_end(s, next, n);
        }
        else if (c == '\'' || c == '"')
        {
            end = cxx_quoted_end(s, p, n);
        }
        else if ((c >= '0' && c <= '9') || (c == '.' && d >= '0' && d <= '9'))
        {
            // A pp-number, copied up to each separator.
            uint32_t last = p;
            bool number = true;
            while (number)
            {
                const uint32_t at = cxx_after(s, last, n);
                const uint8_t e = at < n ? s[at] : 0u;
                const uint8_t before = (uint8_t)(s[last] | 0x20u);
                const uint32_t behind = e == '\'' ? cxx_after(s, at, n) : n;
                const bool separator = separators && behind < n && wf_hex_lut[s[behind]] != 0u;
                if (separator)
                {
                    cxx_rewrite_put(w, s + p, at - p);
                    cxx_rewrite_put(w, (const uint8_t*)"$", 1u);
                    changed = true;
                    p = at + 1u;
                }
                number = separator || (at < n && (wf_ident_char_lut[e] != 0u || e == '.' || e == '$' || ((e == '+' || e == '-') && (before == 'e' || before == 'p'))));
                last = number ? at : last;
            }
            end = last + 1u;
        }
        else if (wf_ident_char_lut[c] != 0u || c == '$' || c >= 0x80u)
        {
            uint32_t last = p;
            uint32_t at = next;
            while (at < n && (wf_ident_char_lut[s[at]] != 0u || s[at] == '$' || s[at] >= 0x80u))
            {
                last = at;
                at = cxx_after(s, at, n);
            }
            end = last + 1u;
            uint32_t from = 0u;
            uint32_t to = 0u;
            uint32_t behind = 0u;
            const uint32_t prefix = end < n && s[end] == '"' ? cxx_raw_prefix(s, end) : 0u;
            if (prefix == 0u && at < n && (s[at] == '\'' || s[at] == '"'))
            {
                // u8 in front of a character: not a number with a separator.
                end = cxx_quoted_end(s, at, n);
            }
            const bool raw = prefix != 0u && prefix == end - p && cxx_raw_open(s, end, n) != 0u;
            const bool closed = raw && cxx_raw_string_text(s, end, n, &from, &to, &behind);
            w->open = w->open || (raw && !closed);
            if (closed)
            {
                cxx_rewrite_put(w, s + p, prefix - 1u);
                uint8_t mark[3u + BUSTER_CXX_RAW_DIGITS] = { '"', '\\', BUSTER_CXX_RAW_MARK };
                for (uint32_t i = 0u; i < BUSTER_CXX_RAW_DIGITS; i += 1u)
                {
                    mark[3u + i] = (uint8_t)('@' + (((base + end - 1u) >> (4u * i)) & 15u));
                }
                cxx_rewrite_put(w, mark, (uint32_t)sizeof(mark));
                for (const uint8_t* line = (const uint8_t*)memchr(s + from, '\n', to - from); line != NULL; line = (const uint8_t*)memchr(line + 1, '\n', (size_t)(s + to - line - 1)))
                {
                    cxx_rewrite_put(w, (const uint8_t*)"\\\n", 2u);
                }
                cxx_rewrite_put(w, (const uint8_t*)"\"", 1u);
                changed = true;
                done = true;
                end = behind;
            }
        }
        if (!done)
        {
            cxx_rewrite_put(w, s + p, end - p);
        }
        p = end;
    }
    return changed;
}

// Rewrites the raw strings and digit separators of the file at eng->src_arena[*io_start, + *io_length). When it needs
// cxx_rewrite_text it gets a new place in the arena, which *io_start and *io_length then name. The old text stays: it has the
// raw strings.
BUSTER_WF_WARM_FE
static void cxx_normalise(WfEngine* eng, uint32_t* io_start, uint32_t* io_length)
{
    uint8_t* const s = eng->src_arena + *io_start;
    const uint32_t n = *io_length;
    const bool separators = eng->cxx.dialect >= CXX_DIALECT_14;
    const bool mapped = n >= 65536u || *io_start < eng->src_mapped_len; // wf_pp_push_fd_cold's rule for headers
    if (BUSTER_UNLIKELY(cxx_scan_text(s, n, separators, mapped)))
    {
        CxxRewriter w = { 0 };
        const bool changed = cxx_rewrite_text(&w, s, n, *io_start, separators);
        if (w.open)
        {
            wf_fail_cold(eng, "a raw string has no end");
        }
        if (changed)
        {
            const uint32_t length = w.count;
            uint32_t start = wf_vfs_arena_alloc_cold(eng, length + BUSTER_WF_SRC_PAD, 64u);
            if (start == 0u)
            {
                start = wf_src_arena_alloc_cold(eng, length + BUSTER_WF_SRC_PAD);
            }
            if (!eng->failed)
            {
                w.out = eng->src_arena + start;
                w.count = 0u;
                (void)cxx_rewrite_text(&w, s, n, *io_start, separators);
                memset(eng->src_arena + start + length, 0, BUSTER_WF_SRC_PAD);
                *io_start = start;
                *io_length = length;
            }
        }
    }
}

// The n bytes of a pasted name and string, rewritten when they are a raw string: then *io_length bytes in the arena.
BUSTER_WF_COLD
static const uint8_t* cxx_pasted_text(WfEngine* eng, const uint8_t* text, uint32_t n, uint32_t* io_start, uint32_t* io_length)
{
    uint32_t quote = 0u;
    while (quote < n && text[quote] != '"')
    {
        quote += 1u;
    }
    const uint8_t* result = text;
    if (quote < n && cxx_raw_prefix(text, quote) != 0u && cxx_raw_open(text, quote, n) != 0u)
    {
        const uint32_t start = wf_src_arena_alloc_cold(eng, n + BUSTER_WF_SRC_PAD);
        if (!eng->failed)
        {
            memcpy(eng->src_arena + start, text, n);
            memset(eng->src_arena + start + n, 0, BUSTER_WF_SRC_PAD);
            *io_start = start;
            *io_length = n;
            cxx_normalise(eng, io_start, io_length);
            result = eng->src_arena + *io_start;
        }
    }
    return result;
}

// The length of the suffix at src[p], right behind the closing quote of a string or a character constant, as clang reads
// one: a name that starts with `_`, or behind a string one of the standard library's. Any other name there is a token of
// its own.
static uint32_t cxx_literal_suffix(const uint8_t* src, uint64_t p, uint64_t len, bool string)
{
    uint32_t n = 0u;
    while (p + n < len && wf_ident_char_lut[src[p + n]] != 0u)
    {
        n += 1u;
    }
    if (n != 0u && src[p] != '_')
    {
        static const char* const standard[] = { "h", "min", "s", "ms", "us", "ns", "il", "i", "if", "sv", "d", "y" };
        const uint32_t count = !string || !cxx_standard_suffixes ? 0u : (cxx_calendar_suffixes ? 12u : 10u);
        bool known = false;
        for (uint32_t i = 0u; i < count && !known; i += 1u)
        {
            known = strlen(standard[i]) == n && memcmp(standard[i], src + p, n) == 0;
        }
        n = known ? n : 0u;
    }
    return n;
}

// Puts back the separators of a number's spelling, for `#` and for the tape: the preprocessor keeps cxx_rewrite_text's `$`.
static void cxx_number_restore(uint8_t* text, uint32_t len)
{
    for (uint32_t i = 0u; i < len; i += 1u)
    {
        text[i] = text[i] == '$' ? (uint8_t)'\'' : text[i];
    }
}
