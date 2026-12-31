// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Wavefront Stage 1 V3: Adaptive 128 B Comment/#if Warp + In-Register VPERMB Op Merge + Branch-Free VPCOMPRESSB Lexer.
#pragma once

#include <buster/compiler/engine.h>

#define BUSTER_WF_CLS_STR 0x81u
#define BUSTER_WF_CLS_CHAR 0x82u
#define BUSTER_WF_CLS_HASH 0x83u
#define BUSTER_WF_CLS_BSLASH 0x84u
#define BUSTER_WF_CLS_RARE 0x85u
#define BUSTER_WF_CLS_SLASH 0x86u

#define BUSTER_WF_CLS_DUP 0x40u
#if BUSTER_WF_CXX
// `<:` in C++, until the bytes behind it say whether it is a digraph ([lex.pptoken]/3.2). No token's kind.
#define BUSTER_WF_CLS_LT_COLON 13u
#endif

// Bytes a plain 3-byte character constant may hold between its quotes: ASCII other than a quote (an empty or '''
// constant, #5419), a backslash, which starts an escape, and a physical line end. A byte above 0x7f is a signed
// char, not UTF-8, and takes the rare path too (#5451).
static const uint8_t wf_char3_mid_lut[256] = {
    [0x00 ... 0x09] = 1u, [0x0b ... 0x0c] = 1u, [0x0e ... 0x26] = 1u,
    [0x28 ... 0x5b] = 1u, [0x5d ... 0x7f] = 1u,
};

// Control bytes: NUL (which the source pad is), tab, LF, VT and FF are white space (#5914). A carriage return is an event in a text that may
// have lone ones, which wf_on_cr_cold then turns into newlines, and white space behind that (#6654).
#define BUSTER_WF_ASCII_LOW(carriage_return)                                                                                   \
    {                                                                                                                          \
        [0] = 0,                                                                                                               \
        [1 ... 8] = BUSTER_WF_CLS_RARE,                                                                                        \
        [9 ... 12] = 0,                                                                                                        \
        [13] = (carriage_return),                                                                                              \
        [14 ... 31] = BUSTER_WF_CLS_RARE,                                                                                      \
        [' '] = 0,                                                                                                             \
        ['!'] = WF_TOK_LNOT,                                                                                                   \
        ['"'] = BUSTER_WF_CLS_STR,                                                                                             \
        ['#'] = BUSTER_WF_CLS_HASH,                                                                                            \
        ['$'] = WF_TOK_IDENT,                                                                                                  \
        ['%'] = BUSTER_WF_CLS_RARE,                                                                                            \
        ['&'] = WF_TOK_AMP,                                                                                                    \
        ['\''] = BUSTER_WF_CLS_CHAR,                                                                                           \
        ['('] = WF_TOK_LPAREN,                                                                                                 \
        [')'] = WF_TOK_RPAREN,                                                                                                 \
        ['*'] = WF_TOK_STAR,                                                                                                   \
        ['+'] = WF_TOK_PLUS | BUSTER_WF_CLS_DUP,                                                                               \
        [','] = WF_TOK_COMMA,                                                                                                  \
        ['-'] = WF_TOK_MINUS | BUSTER_WF_CLS_DUP,                                                                              \
        ['.'] = WF_TOK_DOT,                                                                                                    \
        ['/'] = BUSTER_WF_CLS_SLASH,                                                                                           \
        ['0' ... '9'] = WF_TOK_INT,                                                                                            \
        [':'] = WF_TOK_COLON,                                                                                                  \
        [';'] = WF_TOK_SEMI,                                                                                                   \
        ['<'] = WF_TOK_LT | BUSTER_WF_CLS_DUP,                                                                                 \
        ['='] = WF_TOK_ASSIGN,                                                                                                 \
        ['>'] = WF_TOK_GT | BUSTER_WF_CLS_DUP,                                                                                 \
        ['?'] = WF_TOK_QUESTION,                                                                                               \
    }
static const uint8_t wf_ascii_lut_lo[2][64] __attribute__((aligned(64))) = { BUSTER_WF_ASCII_LOW(BUSTER_WF_CLS_RARE), BUSTER_WF_ASCII_LOW(0) };

BUSTER_WF_PRESERVE_COLD static void wf_on_cr_cold(WfEngine* eng, uint64_t at);

// The lines behind the last one that was asked for are counted tile by tile (wf_pp_count_on), as long as that is no farther back than some tiles.
#define BUSTER_WF_COUNT_ON 524288u
BUSTER_WF_WARM_FE static void wf_pp_count_on(WfEngine* eng);

// A text that has shown a '\r' is read only where it is checked for lone ones (#6654), and what is checked goes on for so many bytes behind
// the place where it is read: a token, a splice or a short line is in it as a whole, whatever its reader looks at.
#define BUSTER_WF_CR_AHEAD 4096u

// Whether the text up to `to` and BUSTER_WF_CR_AHEAD more has to be checked: the caller then calls wf_on_cr_cold and reads the place again.
// `returns` is not 0 if the caller sees a '\r' there, which may be the text's first.
static inline __attribute__((always_inline)) bool wf_cr_unchecked(const WfEngine* eng, uint64_t returns, uint64_t to)
{
    return (returns | (uint64_t)eng->cur_cr_end) != 0u && to + BUSTER_WF_CR_AHEAD > (uint64_t)eng->cur_cr_end;
}

// The carriage returns in v, near the start of a directive, that may be lone ones: none in a text that has shown one, since the loops that find
// the directives have checked the text there.
static inline __attribute__((always_inline)) uint64_t wf_lone_returns(const WfEngine* eng, __m512i v)
{
    return (uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('\r')) & ((uint64_t)(eng->cur_cr_end != 0u) - 1u);
}

// Whether one of the 256 bytes at s is a carriage return (cr) without a newline (lf) behind it: not 0 then.
static inline __attribute__((always_inline)) uint64_t wf_lone_returns_256(const uint8_t* s, __m512i cr, __m512i lf)
{
    __mmask64 lone = 0u;
#pragma clang loop unroll(full)
    for (uint32_t i = 0u; i < 256u; i += 64u)
    {
        const __mmask64 returns = _mm512_cmpeq_epi8_mask(_mm512_loadu_si512((const void*)(s + i)), cr);
        lone = _kor_mask64(lone, _mm512_mask_cmpneq_epi8_mask(returns, _mm512_loadu_si512((const void*)(s + i + 1u)), lf));
    }
    return (uint64_t)lone;
}

// Where a check may end: behind the last of the 64 bytes at s that is no blank, line end or `\`, since a carriage return can change
// what stands before it in a splice. 0 if there is none.
static inline __attribute__((always_inline)) uint32_t wf_cr_border(const uint8_t* s, __m512i blank, __m512i backslash)
{
    const __m512i v = _mm512_loadu_si512((const void*)s);
    return 64u - (uint32_t)_lzcnt_u64((uint64_t)_mm512_mask_cmpneq_epi8_mask(_mm512_cmpgt_epu8_mask(v, blank), v, backslash));
}

// A vector of that byte, made in this place: a loop that is about to use it once in a while keeps its registers for what it always needs.
static inline __attribute__((always_inline)) __m512i wf_bytes_here(uint32_t byte)
{
    __asm__ volatile("" : "+r"(byte));
    return _mm512_set1_epi8((char)byte);
}

// The loops that read a text from front to back check it for lone carriage returns just in front of themselves, about 1 KiB at a time and
// without a call, while they find none: the bytes come from memory once, on their way to the loop. False if wf_on_cr_cold has to do it.
static inline __attribute__((always_inline)) bool wf_cr_step(WfEngine* eng)
{
    const uint8_t* const at = eng->src + eng->cur_cr_end;
    bool clean = false;
    if (BUSTER_LIKELY((uint64_t)eng->cur_cr_end + 1024u < (uint64_t)eng->cur_src_end))
    {
        const __m512i cr = wf_bytes_here('\r');
        const __m512i lf = wf_bytes_here('\n');
        uint64_t lone = 0u;
#pragma clang loop unroll(disable)
        for (uint32_t i = 0u; i < 1024u; i += 256u)
        {
            lone |= wf_lone_returns_256(at + i, cr, lf);
#pragma clang loop unroll(full)
            for (uint32_t k = 0u; k < 256u; k += 64u)
            {
                _mm_prefetch((const char*)(at + 2048u + i + k), _MM_HINT_T0);
            }
        }
        const uint32_t border = wf_cr_border(at + 960u, wf_bytes_here(' '), wf_bytes_here('\\'));
        clean = lone == 0u && border != 0u;
        if (BUSTER_LIKELY(clean))
        {
            eng->cur_cr_end += 960u + border;
            eng->inc_stack[eng->inc_depth].cr_end = eng->cur_cr_end;
        }
    }
    return clean;
}

// Checks the text that wf_cr_unchecked asks for, for the 64 bytes at pos.
static inline __attribute__((always_inline)) void wf_cr_check_to(WfEngine* eng, uint64_t pos)
{
    bool clean = true;
    while (clean && pos + 64u + BUSTER_WF_CR_AHEAD > (uint64_t)eng->cur_cr_end)
    {
        clean = wf_cr_step(eng);
    }
    if (BUSTER_UNLIKELY(!clean))
    {
        wf_on_cr_cold(eng, pos);
    }
}

// pos, a place farther on in a line that a loop reads: what it may look at there is checked.
static inline __attribute__((always_inline)) uint64_t wf_cr_checked_at(WfEngine* eng, uint64_t pos)
{
    if (BUSTER_UNLIKELY(wf_cr_unchecked(eng, 0u, pos)))
    {
        wf_on_cr_cold(eng, pos);
    }
    return pos;
}

// The rest of the text, if a part of it is checked.
static inline __attribute__((always_inline)) void wf_cr_finish(WfEngine* eng)
{
    if (BUSTER_UNLIKELY(eng->cur_cr_end - 1u < BUSTER_WF_CR_DONE - 1u))
    {
        wf_on_cr_cold(eng, eng->cur_src_end);
    }
}

BUSTER_WF_PRESERVE_FE_COLD static void wf_cr_check_line_cold(WfEngine* eng, uint64_t at);

static const uint8_t wf_ascii_lut_hi[64] __attribute__((aligned(64))) = {
    BUSTER_WF_CLS_RARE, WF_TOK_IDENT, WF_TOK_IDENT, WF_TOK_IDENT,
    WF_TOK_IDENT, WF_TOK_IDENT, WF_TOK_IDENT, WF_TOK_IDENT,
    WF_TOK_IDENT, WF_TOK_IDENT, WF_TOK_IDENT, WF_TOK_IDENT,
    WF_TOK_IDENT, WF_TOK_IDENT, WF_TOK_IDENT, WF_TOK_IDENT,
    WF_TOK_IDENT, WF_TOK_IDENT, WF_TOK_IDENT, WF_TOK_IDENT,
    WF_TOK_IDENT, WF_TOK_IDENT, WF_TOK_IDENT, WF_TOK_IDENT,
    WF_TOK_IDENT, WF_TOK_IDENT, WF_TOK_IDENT, WF_TOK_LBRACKET,
    BUSTER_WF_CLS_BSLASH, WF_TOK_RBRACKET, WF_TOK_BITXOR, WF_TOK_IDENT,
    BUSTER_WF_CLS_RARE, WF_TOK_IDENT, WF_TOK_IDENT, WF_TOK_IDENT,
    WF_TOK_IDENT, WF_TOK_IDENT, WF_TOK_IDENT, WF_TOK_IDENT,
    WF_TOK_IDENT, WF_TOK_IDENT, WF_TOK_IDENT, WF_TOK_IDENT,
    WF_TOK_IDENT, WF_TOK_IDENT, WF_TOK_IDENT, WF_TOK_IDENT,
    WF_TOK_IDENT, WF_TOK_IDENT, WF_TOK_IDENT, WF_TOK_IDENT,
    WF_TOK_IDENT, WF_TOK_IDENT, WF_TOK_IDENT, WF_TOK_IDENT,
    WF_TOK_IDENT, WF_TOK_IDENT, WF_TOK_IDENT, WF_TOK_LBRACE,
    WF_TOK_BITOR | BUSTER_WF_CLS_DUP, WF_TOK_RBRACE, WF_TOK_BITNOT, BUSTER_WF_CLS_RARE,
};

static const uint8_t wf_iota64[64] __attribute__((aligned(64))) = {
    0,  1,  2,  3,  4,  5,  6,  7,  8,  9,  10, 11, 12, 13, 14, 15,
    16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31,
    32, 33, 34, 35, 36, 37, 38, 39, 40, 41, 42, 43, 44, 45, 46, 47,
    48, 49, 50, 51, 52, 53, 54, 55, 56, 57, 58, 59, 60, 61, 62, 63,
};

static const uint8_t wf_shift1_64[64] __attribute__((aligned(64))) = {
    1,  2,  3,  4,  5,  6,  7,  8,  9,  10, 11, 12, 13, 14, 15, 16,
    17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32,
    33, 34, 35, 36, 37, 38, 39, 40, 41, 42, 43, 44, 45, 46, 47, 48,
    49, 50, 51, 52, 53, 54, 55, 56, 57, 58, 59, 60, 61, 62, 63, 64,
};

// Each bit denotes one possible second byte of an operator. The two tables can be
// looked up in parallel with classification. '/' already takes the comment path, and '%' the rare one (its digraphs,
// #5303). The bit assignments in wf_op_second also encode '->', and the digraphs '<:' '<%' ':>', without a separate
// test; no other pair of these bytes matches ('::', ':<', '<>' stay two tokens).
static const uint8_t wf_op_first[128] __attribute__((aligned(64))) = {
    ['='] = 1, ['!'] = 1, ['*'] = 1, ['^'] = 1,
    ['+'] = 1 | 2, ['-'] = 1 | 4 | 8, ['>'] = 1 | 8, ['<'] = 1 | 16,
    ['&'] = 1 | 32, ['|'] = 1 | 64, [':'] = 8,
};
static const uint8_t wf_op_second[128] __attribute__((aligned(64))) = {
    ['='] = 1, ['+'] = 2, ['-'] = 4, ['>'] = 8, ['<'] = 16, ['&'] = 32, ['|'] = 64, [':'] = 16,
};

// The 18 operator pairs the tables match and the digraphs '<:' and ':>' have distinct (cls + v_next) & 127 indices
// ('&' carries no BUSTER_WF_CLS_DUP so that '&=' leaves '<:' its slot). '<%' is fixed up by the rare path's '%'.
#define BUSTER_WF_M_LO(c, ch) ((((uint32_t)(c) + (uint32_t)(ch)) & 127u))
#define BUSTER_WF_M_HI(c, ch) ((((uint32_t)(c) + (uint32_t)(ch)) & 127u) - 64u)
static const uint8_t wf_op_merge_lo[64] __attribute__((aligned(64))) = {
    [BUSTER_WF_M_LO(WF_TOK_PLUS | BUSTER_WF_CLS_DUP, '+')]  = WF_TOK_INC,
    [BUSTER_WF_M_LO(WF_TOK_MINUS | BUSTER_WF_CLS_DUP, '-')] = WF_TOK_DEC,
    [BUSTER_WF_M_LO(WF_TOK_BITOR | BUSTER_WF_CLS_DUP, '=')] = WF_TOK_OR_ASSIGN,
#if BUSTER_WF_CXX
    [BUSTER_WF_M_LO(WF_TOK_LT | BUSTER_WF_CLS_DUP, ':')]    = BUSTER_WF_CLS_LT_COLON,
#else
    [BUSTER_WF_M_LO(WF_TOK_LT | BUSTER_WF_CLS_DUP, ':')]    = WF_TOK_LBRACKET,
#endif
    [BUSTER_WF_M_LO(WF_TOK_LT | BUSTER_WF_CLS_DUP, '<')]    = WF_TOK_SHL,
    [BUSTER_WF_M_LO(WF_TOK_LT | BUSTER_WF_CLS_DUP, '=')]    = WF_TOK_LE,
    [BUSTER_WF_M_LO(WF_TOK_GT | BUSTER_WF_CLS_DUP, '=')]    = WF_TOK_GE,
    [BUSTER_WF_M_LO(WF_TOK_GT | BUSTER_WF_CLS_DUP, '>')]    = WF_TOK_SHR,
    [BUSTER_WF_M_LO(WF_TOK_PLUS | BUSTER_WF_CLS_DUP, '=')]  = WF_TOK_ADD_ASSIGN,
    [BUSTER_WF_M_LO(WF_TOK_MINUS | BUSTER_WF_CLS_DUP, '=')] = WF_TOK_SUB_ASSIGN,
    [BUSTER_WF_M_LO(WF_TOK_MINUS | BUSTER_WF_CLS_DUP, '>')] = WF_TOK_ARROW,
};

static const uint8_t wf_op_merge_hi[64] __attribute__((aligned(64))) = {
    [BUSTER_WF_M_HI(WF_TOK_AMP, '&')]                       = WF_TOK_LAND,
    [BUSTER_WF_M_HI(WF_TOK_AMP, '=')]                       = WF_TOK_AND_ASSIGN,
    [BUSTER_WF_M_HI(WF_TOK_COLON, '>')]                     = WF_TOK_RBRACKET,
    [BUSTER_WF_M_HI(WF_TOK_ASSIGN, '=')]                    = WF_TOK_EQ,
    [BUSTER_WF_M_HI(WF_TOK_BITOR | BUSTER_WF_CLS_DUP, '|')] = WF_TOK_LOR,
    [BUSTER_WF_M_HI(WF_TOK_BITXOR, '=')]                    = WF_TOK_XOR_ASSIGN,
    [BUSTER_WF_M_HI(WF_TOK_STAR, '=')]                      = WF_TOK_MUL_ASSIGN,
    [BUSTER_WF_M_HI(WF_TOK_SLASH, '=')]                     = WF_TOK_DIV_ASSIGN,
    [BUSTER_WF_M_HI(WF_TOK_LNOT, '=')]                      = WF_TOK_NE,
};
#undef BUSTER_WF_M_LO
#undef BUSTER_WF_M_HI

// 256-byte LUT for fast identifier scanning inside #define / long-word fallback (zero 4-range branch chains!).
static const uint8_t wf_ident_char_lut[256] __attribute__((aligned(64))) = {
    ['0'] = 1, ['1'] = 1, ['2'] = 1, ['3'] = 1, ['4'] = 1, ['5'] = 1, ['6'] = 1, ['7'] = 1, ['8'] = 1, ['9'] = 1,
    ['A'] = 1, ['B'] = 1, ['C'] = 1, ['D'] = 1, ['E'] = 1, ['F'] = 1, ['G'] = 1, ['H'] = 1, ['I'] = 1, ['J'] = 1,
    ['K'] = 1, ['L'] = 1, ['M'] = 1, ['N'] = 1, ['O'] = 1, ['P'] = 1, ['Q'] = 1, ['R'] = 1, ['S'] = 1, ['T'] = 1,
    ['U'] = 1, ['V'] = 1, ['W'] = 1, ['X'] = 1, ['Y'] = 1, ['Z'] = 1, ['_'] = 1,
    ['a'] = 1, ['b'] = 1, ['c'] = 1, ['d'] = 1, ['e'] = 1, ['f'] = 1, ['g'] = 1, ['h'] = 1, ['i'] = 1, ['j'] = 1,
    ['k'] = 1, ['l'] = 1, ['m'] = 1, ['n'] = 1, ['o'] = 1, ['p'] = 1, ['q'] = 1, ['r'] = 1, ['s'] = 1, ['t'] = 1,
    ['u'] = 1, ['v'] = 1, ['w'] = 1, ['x'] = 1, ['y'] = 1, ['z'] = 1,
    ['$'] = 1, // a letter in names, as in clang and gcc (#6198)
};

// A name byte is above its signed lower bound. The two ASCII candidates for each index are 64 apart.
// '$' shares a slot with 'd', and '0'..'9' with 'p'..'y'. A digit clears the bound by exactly one,
// every other name byte by at least two. Negative bytes never clear it.
static inline __attribute__((always_inline)) __m512i wf_name_bound(__m512i v)
{
    static const int8_t bound[64] __attribute__((aligned(64))) = {
        127,  63,  63,  63,  63,  63,  63,  63,
         63,  63,  63,  63,  63,  63,  63,  63,
         63,  63,  63,  63,  63,  63,  63,  63,
         63,  63,  63, 127, 127, 127, 127,  63,
        127,  63,  63,  63,   0,  63,  63,  63,
         63,  63,  63,  63,  63,  63,  63,  63,
         47,  48,  49,  50,  51,  52,  53,  54,
         55,  56,  63, 127, 127, 127, 127, 127,
    };
    return _mm512_permutexvar_epi8(v, _mm512_load_si512(bound));
}

static inline __attribute__((always_inline)) __mmask64 wf_name_mask(__m512i v)
{
    return _mm512_cmpgt_epi8_mask(v, wf_name_bound(v));
}

static inline __attribute__((always_inline)) __mmask64 wf_name_start_mask(__m512i v)
{
    return _mm512_cmpgt_epi8_mask(_mm512_subs_epi8(v, _mm512_set1_epi8(1)), wf_name_bound(v));
}

// The mask through the first backslash covers the whole block when there is none. A newline cannot
// share the backslash's lane, so any intersection puts the first newline strictly before it.
static inline bool wf_newline_before_backslash(uint64_t newlines, uint64_t backslashes)
{
    return (newlines & _blsmsk_u64(backslashes)) != 0u;
}

// What the tile's words are made of.
static inline bool wf_is_word_byte(uint8_t c)
{
    return wf_ident_char_lut[c] != 0u;
}

// The bytes that may stand before an escaped newline: a backslash, and the blanks clang and gcc accept behind it (#5980).
static const uint8_t wf_nl_tail_lut[256] = {
    ['\\'] = 1,
    [' '] = 1,
    ['\t'] = 1,
    ['\v'] = 1,
    ['\f'] = 1,
};

// Whether the newline (LF or CR LF) before the physical line that starts at `line` may be escaped.
static inline __attribute__((always_inline)) bool wf_newline_maybe_escaped(const uint8_t* src, uint64_t line)
{
    const uint8_t b = src[line - 2u];
    return wf_nl_tail_lut[BUSTER_UNLIKELY(b == '\r') && line > 2u ? src[line - 3u] : b] != 0u;
}

BUSTER_WF_PRESERVE_TAIL_COLD static uint64_t wf_blank_splice_cold(WfEngine* eng, uint64_t line);

// Starting inside a // comment, only a newline that is neither spliced
// nor immediately followed by another // returns control to the lexer.
// Single 64B load per iteration (replaces 3 overlapping unaligned loads).
static inline __attribute__((always_inline)) uint64_t wf_warp_line(WfEngine* eng, uint64_t pos, uint64_t len)
{
    const uint8_t* const src = eng->src;
    const __m512i vnl = _mm512_set1_epi8('\n');
    const __m512i vcr = _mm512_set1_epi8('\r');
    const __m512i slash = _mm512_set1_epi8('/');
    while (pos < len)
    {
        const __m512i v = _mm512_loadu_si512(src + pos);
        const uint64_t nl = (uint64_t)_mm512_cmpeq_epi8_mask(v, vnl);
        const uint64_t cr = (uint64_t)_mm512_cmpeq_epi8_mask(v, vcr);
        if ((nl | cr) != 0u)
        {
            if (BUSTER_UNLIKELY(wf_cr_unchecked(eng, cr, pos + 64u)))
            {
                wf_on_cr_cold(eng, pos);
                continue;
            }
            const uint64_t sl = (uint64_t)_mm512_cmpeq_epi8_mask(v, slash);
            const uint64_t more = nl & (sl >> 1) & (sl >> 2);
            const uint64_t stop = nl & ~more;
            if (stop != 0u)
            {
                pos += (uint64_t)__builtin_ctzll(stop) + 1u;
                if (pos >= len)
                {
                    break;
                }
                if (wf_newline_maybe_escaped(src, pos))
                {
                    const uint64_t next = wf_blank_splice_cold(eng, pos);
                    if (next != 0u)
                    {
                        pos = next;
                        continue;
                    }
                }
                if (src[pos] == '/' && src[pos + 1u] == '/')
                {
                    pos += 2u;
                    continue;
                }
                break;
            }
        }
        pos += 64u;
    }
    return pos < len ? pos : len;
}

static const uint8_t wf_hex_lut[256] __attribute__((aligned(64))) = {
    ['0'] = 1,  ['1'] = 2,  ['2'] = 3,  ['3'] = 4,  ['4'] = 5,
    ['5'] = 6,  ['6'] = 7,  ['7'] = 8,  ['8'] = 9,  ['9'] = 10,
    ['a'] = 11, ['b'] = 12, ['c'] = 13, ['d'] = 14, ['e'] = 15, ['f'] = 16,
    ['A'] = 11, ['B'] = 12, ['C'] = 13, ['D'] = 14, ['E'] = 15, ['F'] = 16,
};

// Warm hex / octal / >8-digit / suffixed integer parser (returns uint32_t for #if/#define fast use).
BUSTER_WF_PRESERVE_WARM_FE
static uint32_t wf_parse_int_slow(const uint8_t* p, uint32_t len)
{
    uint64_t val = 0;
    if (BUSTER_LIKELY(len >= 2u && p[0] == '0' && (p[1] == 'x' || p[1] == 'X')))
    {
        for (uint32_t i = 2u; i < len; i += 1u)
        {
            const uint32_t d = wf_hex_lut[p[i]];
            if (d == 0u)
            {
                break;
            }
            val = (val << 4) | (uint64_t)(d - 1u);
        }
    }
    else if (len >= 2u && p[0] == '0' && (p[1] == 'b' || p[1] == 'B'))
    {
        for (uint32_t i = 2u; i < len; i += 1u)
        {
            if (p[i] == '0' || p[i] == '1')
            {
                val = (val << 1) | (uint64_t)(p[i] - '0');
            }
            else
            {
                break;
            }
        }
    }
    else if (len >= 2u && p[0] == '0' && p[1] >= '0' && p[1] <= '7')
    {
        for (uint32_t i = 1u; i < len; i += 1u)
        {
            const uint8_t c = p[i];
            if (c >= '0' && c <= '7')
            {
                val = (val << 3) | (uint64_t)(c - '0');
            }
            else
            {
                break;
            }
        }
    }
    else
    {
        for (uint32_t i = 0u; i < len; i += 1u)
        {
            const uint8_t c = p[i];
            if (c >= '0' && c <= '9')
            {
                val = val * 10u + (uint64_t)(c - '0');
            }
            else
            {
                break;
            }
        }
    }
    return (uint32_t)val;
}

// Full C17 integer / scientific-float literal parser (cold/warm path for U/L/LL/ULL, >INT32_MAX, 0x80000000+, 1e10).
// Reads a decimal constant whose digits make an integer below 2^53, with a power of ten within 10^22, into OUT: that is
// one IEEE operation on two exact doubles, so it rounds once, to the nearest double (Clinger 1990). Returns whether it is
// one. The rest, hexadecimal constants and longer digit strings among them, are wf_real_parse's (compiler/number.c).
BUSTER_WF_PRESERVE_FE_COLD
static bool wf_parse_short_double(const char* text, double* out, const char** end)
{
    static const double powers[23] = {1e0, 1e1, 1e2, 1e3, 1e4, 1e5, 1e6, 1e7, 1e8, 1e9, 1e10, 1e11,
                                      1e12, 1e13, 1e14, 1e15, 1e16, 1e17, 1e18, 1e19, 1e20, 1e21, 1e22};
    const uint8_t* p = (const uint8_t*)text;
    uint64_t digits = 0u;
    uint32_t digit_count = 0u;
    uint32_t seen = 0u;
    int32_t scale = 0;
    bool exact = !(p[0] == '0' && (p[1] | 0x20u) == 'x');
    while ((uint32_t)(*p - '0') <= 9u)
    {
        seen += 1u;
        if (digits != 0u || *p != '0')
        {
            exact = exact && digit_count < 18u;
            digits = digits * 10u + (uint64_t)(*p - '0');
            digit_count += 1u;
        }
        p += 1;
    }
    if (*p == '.')
    {
        p += 1;
        while ((uint32_t)(*p - '0') <= 9u)
        {
            seen += 1u;
            scale -= 1;
            if (digits != 0u || *p != '0')
            {
                exact = exact && digit_count < 18u;
                digits = digits * 10u + (uint64_t)(*p - '0');
                digit_count += 1u;
            }
            p += 1;
        }
    }
    if ((*p | 0x20u) == 'e')
    {
        const uint8_t* q = p + 1;
        const bool negative = *q == '-';
        q += (*q == '-' || *q == '+') ? 1 : 0;
        if ((uint32_t)(*q - '0') <= 9u)
        {
            int32_t exponent = 0;
            while ((uint32_t)(*q - '0') <= 9u)
            {
                exponent = exponent < 100000 ? exponent * 10 + (int32_t)(*q - '0') : exponent;
                q += 1;
            }
            scale += negative ? -exponent : exponent;
            p = q;
        }
    }
    const bool zero = exact && seen != 0u && digits == 0u;
    const bool result = zero || (exact && seen != 0u && digits < (UINT64_C(1) << 53) && scale >= -22 && scale <= 22);
    if (result)
    {
        *out = zero ? 0.0 : (scale < 0 ? (double)digits / powers[-scale] : (double)digits * powers[scale]);
        *end = (const char*)p;
    }
    return result;
}

// Whether a literal's suffix is an imaginary-constant suffix: one i/I/j/J, optionally with one f/F/l/L in either order.
// Such a constant stays a pp-number token, which lowering turns into a complex value (#5562).
static inline bool wf_imaginary_suffix(const char* text, uint32_t len)
{
    bool imaginary = false;
    bool scale = false;
    bool ok = len != 0u;
    for (uint32_t i = 0u; ok && i < len; i += 1u)
    {
        const char c = text[i];
        if (c == 'i' || c == 'I' || c == 'j' || c == 'J')
        {
            ok = !imaginary;
            imaginary = true;
        }
        else if (c == 'f' || c == 'F' || c == 'l' || c == 'L')
        {
            ok = !scale;
            scale = true;
        }
        else
        {
            ok = false;
        }
    }
    return ok && imaginary;
}

// Whether a pp-number spelling ends in an imaginary-constant suffix (1.0i, 1.0iF, 1.0fi, 1i, 0x1p0i, ...).
static inline bool wf_pp_number_is_imaginary(const uint8_t* text, uint32_t len)
{
    bool result = false;
    if (len != 0u && ((text[0] >= '0' && text[0] <= '9') || text[0] == '.'))
    {
        uint32_t s = len;
        while (s > 0u)
        {
            const uint8_t c = text[s - 1u];
            if (c != 'f' && c != 'F' && c != 'l' && c != 'L' && c != 'i' && c != 'I' && c != 'j' && c != 'J')
            {
                break;
            }
            s -= 1u;
        }
        result = s < len && wf_imaginary_suffix((const char*)text + s, len - s);
    }
    return result;
}

// Appends a binary128 literal's value to f128_lit_pool and returns its index (#5600).
BUSTER_WF_COLD
static uint64_t wf_f128_lit_put_cold(WfEngine* eng, WfF128 value)
{
    uint64_t result = 0u;
    if (eng->f128_lit_count == eng->f128_lit_cap)
    {
        const uint32_t cap = eng->f128_lit_cap == 0u ? 64u : eng->f128_lit_cap * 2u;
        WfF128* const grown = (WfF128*)realloc(eng->f128_lit_pool, (size_t)cap * sizeof(WfF128));
        if (grown != NULL)
        {
            eng->f128_lit_pool = grown;
            eng->f128_lit_cap = cap;
        }
    }
    if (eng->f128_lit_count < eng->f128_lit_cap)
    {
        result = eng->f128_lit_count;
        eng->f128_lit_pool[eng->f128_lit_count] = value;
        eng->f128_lit_count += 1u;
    }
    else
    {
        wf_fail_cold(eng, "binary128 literal pool exhausted");
    }
    return result;
}

// Whether a floating constant's spelling ends in a binary128 suffix: GNU `q`/`Q` or TS 18661-3 `f128`/`F128`.
static inline bool wf_float_suffix_is_f128(const char* text, uint32_t len)
{
    const char last = len > 0u ? text[len - 1u] : '\0';
    return last == 'q' || last == 'Q' ||
           (len > 4u && (text[len - 4u] == 'f' || text[len - 4u] == 'F') && text[len - 3u] == '1' && text[len - 2u] == '2' &&
            last == '8');
}

// Whether c is a C23 digit-separator follower (digit or nondigit: [0-9A-Za-z_], excluding GNU '$').
static inline bool wf_num_is_digit_sep_next(uint8_t c)
{
    return (uint8_t)(c - '0') <= 9u || (uint8_t)((c | 32u) - 'a') <= 25u || c == '_';
}

// The first error clang reports for a C17/C23 numeric constant, as its NumericLiteralParser reads one: radix, digits,
// a period and exponent, then the integer or floating suffix. The check is cold and runs only for a constant whose
// shape is already being rejected or deferred as WF_TOK_PP_NUMBER; a well-formed constant on a fast path pays nothing.
typedef enum WfNumDiagKind
{
    WF_NUM_DIAG_NONE,
    WF_NUM_DIAG_EXPONENT,
    WF_NUM_DIAG_DIGIT,
    WF_NUM_DIAG_SUFFIX,
    WF_NUM_DIAG_HEX_EXPONENT,
    WF_NUM_DIAG_HEX_SIGNIFICAND,
    WF_NUM_DIAG_TOO_LARGE,
    WF_NUM_DIAG_SEP_START,
    WF_NUM_DIAG_SEP_END,
    WF_NUM_DIAG_SEP_ADJ,
} WfNumDiagKind;

typedef struct WfNumDiag WfNumDiag;
struct WfNumDiag
{
    uint32_t offset;
    uint8_t kind;
    uint8_t character;
    uint8_t radix;
    bool floating;
};

typedef struct WfNumInfo WfNumInfo;
struct WfNumInfo
{
    uint32_t digits_end;
    uint8_t radix;
    uint8_t l_cnt;
    bool floating;
    bool is_unsigned;
    bool imaginary;
};

typedef struct WfNumScan WfNumScan;
struct WfNumScan
{
    const uint8_t* bytes;
    uint32_t length;
    uint32_t at;
    WfNumDiag error;
};

static inline uint8_t wf_num_byte(const WfNumScan* scan, uint32_t at)
{
    return at < scan->length ? scan->bytes[at] : 0u;
}

static inline bool wf_num_digit(uint8_t c)
{
    return c >= '0' && c <= '9';
}

static inline bool wf_num_hex_digit(uint8_t c)
{
    return wf_num_digit(c) || ((c | 32u) >= 'a' && (c | 32u) <= 'f');
}

static void wf_num_scan_error(WfNumScan* scan, uint8_t kind, uint32_t offset)
{
    if (scan->error.kind == WF_NUM_DIAG_NONE)
    {
        scan->error.kind = kind;
        scan->error.offset = offset;
    }
}

static uint32_t wf_num_skip_digits(const WfNumScan* scan, uint32_t at, uint32_t radix, bool allow_seps)
{
    uint32_t i = at;
    bool digit = true;
    while (i < scan->length && digit)
    {
        const uint8_t c = scan->bytes[i];
        digit = radix == 16u ? wf_num_hex_digit(c) : (c >= '0' && c < (uint8_t)('0' + radix));
        if (digit)
        {
            i += 1u;
        }
        else if (allow_seps && c == '\'' && i > at && i + 1u < scan->length)
        {
            const uint8_t next = scan->bytes[i + 1u];
            digit = radix == 16u ? wf_num_hex_digit(next) : (next >= '0' && next < (uint8_t)('0' + radix));
            i += digit ? 2u : 0u;
        }
    }
    return i;
}

static void wf_num_check_bad_sep(WfNumScan* scan, uint32_t radix)
{
    const uint8_t next = wf_num_byte(scan, scan->at + 1u);
    if (next == '\'')
    {
        wf_num_scan_error(scan, WF_NUM_DIAG_SEP_ADJ, scan->at);
    }
    else if ((radix == 2u && wf_num_hex_digit(next)) ||
             ((radix == 8u || radix == 10u) && wf_num_hex_digit(next) && (next | 32u) != 'e'))
    {
        wf_num_scan_error(scan, WF_NUM_DIAG_DIGIT, scan->at + 1u);
        scan->error.character = next;
        scan->error.radix = (uint8_t)radix;
    }
    else
    {
        wf_num_scan_error(scan, WF_NUM_DIAG_SEP_END, scan->at);
    }
}

static bool wf_num_has_digits(uint32_t from, uint32_t to)
{
    return from < to;
}

// A decimal or octal constant's rest from a digit outside its radix: a hexadecimal digit is a wrong digit, while a
// period or decimal exponent makes a decimal floating constant.
static void wf_num_decimal_or_octal(WfNumScan* scan, uint32_t* radix, bool* saw_period, bool* saw_exponent, bool allow_seps)
{
    const uint8_t c = wf_num_byte(scan, scan->at);
    if (allow_seps && c == '\'')
    {
        wf_num_check_bad_sep(scan, *radix);
    }
    else if (wf_num_hex_digit(c) && (c | 32u) != 'e')
    {
        wf_num_scan_error(scan, WF_NUM_DIAG_DIGIT, scan->at);
        scan->error.character = c;
        scan->error.radix = (uint8_t)*radix;
    }
    else
    {
        if (c == '.')
        {
            scan->at += 1u;
            *radix = 10u;
            *saw_period = true;
            if (allow_seps && wf_num_byte(scan, scan->at) == '\'')
            {
                wf_num_scan_error(scan, WF_NUM_DIAG_SEP_START, scan->at);
            }
            else
            {
                scan->at = wf_num_skip_digits(scan, scan->at, 10u, allow_seps);
                if (allow_seps && wf_num_byte(scan, scan->at) == '\'')
                {
                    wf_num_check_bad_sep(scan, 10u);
                }
            }
        }
        if (scan->error.kind == WF_NUM_DIAG_NONE && (wf_num_byte(scan, scan->at) | 32u) == 'e')
        {
            const uint32_t exponent = scan->at;
            scan->at += 1u;
            *radix = 10u;
            *saw_exponent = true;
            const uint8_t sign = wf_num_byte(scan, scan->at);
            scan->at += (sign == '+' || sign == '-') ? 1u : 0u;
            if (allow_seps && wf_num_byte(scan, scan->at) == '\'')
            {
                wf_num_scan_error(scan, WF_NUM_DIAG_SEP_START, scan->at);
            }
            else
            {
                const uint32_t digits = wf_num_skip_digits(scan, scan->at, 10u, allow_seps);
                if (wf_num_has_digits(scan->at, digits))
                {
                    scan->at = digits;
                    if (allow_seps && wf_num_byte(scan, scan->at) == '\'')
                    {
                        wf_num_check_bad_sep(scan, 10u);
                    }
                }
                else
                {
                    wf_num_scan_error(scan, WF_NUM_DIAG_EXPONENT, exponent);
                }
            }
        }
    }
}

// A constant starting with 0: hexadecimal, binary, or octal, which a period or decimal exponent makes decimal.
static void wf_num_zero(WfNumScan* scan, uint32_t* radix, bool* saw_period, bool* saw_exponent, bool allow_seps)
{
    scan->at = 1u;
    const uint8_t c1 = (uint8_t)(wf_num_byte(scan, 1u) | 32u);
    const uint8_t c2 = wf_num_byte(scan, 2u);
    if (c1 == 'x' && (wf_num_hex_digit(c2) || c2 == '.'))
    {
        *radix = 16u;
        scan->at = wf_num_skip_digits(scan, 2u, 16u, allow_seps);
        bool significand = wf_num_has_digits(2u, scan->at);
        if (allow_seps && wf_num_byte(scan, scan->at) == '\'')
        {
            wf_num_check_bad_sep(scan, 16u);
        }
        else if (wf_num_byte(scan, scan->at) == '.')
        {
            scan->at += 1u;
            *saw_period = true;
            if (allow_seps && wf_num_byte(scan, scan->at) == '\'')
            {
                wf_num_scan_error(scan, WF_NUM_DIAG_SEP_START, scan->at);
            }
            else
            {
                const uint32_t fraction = scan->at;
                scan->at = wf_num_skip_digits(scan, fraction, 16u, allow_seps);
                significand = significand || wf_num_has_digits(fraction, scan->at);
                if (allow_seps && wf_num_byte(scan, scan->at) == '\'')
                {
                    wf_num_check_bad_sep(scan, 16u);
                }
            }
        }
        if (scan->error.kind != WF_NUM_DIAG_NONE)
        {
        }
        else if (!significand)
        {
            wf_num_scan_error(scan, WF_NUM_DIAG_HEX_SIGNIFICAND, scan->at);
        }
        else if ((wf_num_byte(scan, scan->at) | 32u) == 'p')
        {
            const uint32_t exponent = scan->at;
            scan->at += 1u;
            *saw_exponent = true;
            const uint8_t sign = wf_num_byte(scan, scan->at);
            scan->at += (sign == '+' || sign == '-') ? 1u : 0u;
            if (allow_seps && wf_num_byte(scan, scan->at) == '\'')
            {
                wf_num_scan_error(scan, WF_NUM_DIAG_SEP_START, scan->at);
            }
            else
            {
                const uint32_t end = wf_num_skip_digits(scan, scan->at, 10u, allow_seps);
                if (!wf_num_has_digits(scan->at, end))
                {
                    wf_num_scan_error(scan, WF_NUM_DIAG_EXPONENT, exponent);
                }
                else
                {
                    scan->at = end;
                    if (allow_seps && wf_num_byte(scan, scan->at) == '\'')
                    {
                        wf_num_check_bad_sep(scan, 10u);
                    }
                }
            }
        }
        else if (*saw_period)
        {
            wf_num_scan_error(scan, WF_NUM_DIAG_HEX_EXPONENT, scan->at);
        }
    }
    else if (c1 == 'b' && (c2 == '0' || c2 == '1'))
    {
        *radix = 2u;
        scan->at = wf_num_skip_digits(scan, 2u, 2u, allow_seps);
        const uint8_t c = wf_num_byte(scan, scan->at);
        if (allow_seps && c == '\'')
        {
            wf_num_check_bad_sep(scan, 2u);
        }
        else if (scan->at != scan->length && wf_num_hex_digit(c))
        {
            wf_num_scan_error(scan, WF_NUM_DIAG_DIGIT, scan->at);
            scan->error.character = c;
            scan->error.radix = 2u;
        }
    }
    else
    {
        *radix = 8u;
        scan->at = wf_num_skip_digits(scan, 0u, 8u, allow_seps);
        if (scan->at != scan->length)
        {
            // A decimal digit past the octal ones goes on as a decimal floating constant's if a period or exponent
            // follows them.
            const uint8_t cur = wf_num_byte(scan, scan->at);
            const bool maybe_dec = wf_num_digit(cur) || (allow_seps && cur == '\'' && wf_num_digit(wf_num_byte(scan, scan->at + 1u)));
            if (maybe_dec)
            {
                const uint32_t end = wf_num_skip_digits(scan, 0u, 10u, allow_seps);
                const uint8_t after = wf_num_byte(scan, end);
                scan->at = after == '.' || (after | 32u) == 'e' ? end : scan->at;
                *radix = after == '.' || (after | 32u) == 'e' ? 10u : *radix;
            }
            wf_num_decimal_or_octal(scan, radix, saw_period, saw_exponent, allow_seps);
        }
    }
}

BUSTER_WF_COLD
static bool wf_num_diagnose_ext_cold(const uint8_t* bytes, uint32_t length, bool allow_seps, WfNumDiag* diagnostic, WfNumInfo* out_info)
{
    WfNumScan scan;
    scan.bytes = bytes;
    scan.length = length;
    scan.at = 0u;
    scan.error.offset = 0u;
    scan.error.kind = WF_NUM_DIAG_NONE;
    scan.error.character = 0u;
    scan.error.radix = 10u;
    scan.error.floating = false;
    uint32_t radix = 10u;
    bool saw_period = false;
    bool saw_exponent = false;
    if (length != 0u && bytes[0] == '0')
    {
        wf_num_zero(&scan, &radix, &saw_period, &saw_exponent, allow_seps);
    }
    else
    {
        scan.at = wf_num_skip_digits(&scan, 0u, 10u, allow_seps);
        if (scan.at != length)
        {
            wf_num_decimal_or_octal(&scan, &radix, &saw_period, &saw_exponent, allow_seps);
        }
    }
    const uint32_t digits_end = scan.at;
    const bool floating = saw_period || saw_exponent;
    bool size = false;
    uint8_t l_cnt = 0u;
    bool is_unsigned = false;
    bool imaginary = false;
    bool reading = scan.error.kind == WF_NUM_DIAG_NONE;
    while (reading && scan.at < length)
    {
        const uint8_t c = bytes[scan.at];
        const uint8_t lower = (uint8_t)(c | 32u);
        uint32_t step = 0u;
        if (lower == 'f' && floating && !size)
        {
            // f, or the TS 18661-3 binary128 suffix f128 (#5600).
            const bool f128 = scan.at + 3u < length && bytes[scan.at + 1u] == '1' && bytes[scan.at + 2u] == '2' &&
                              bytes[scan.at + 3u] == '8';
            step = f128 ? 4u : 1u;
            size = true;
        }
        else if (lower == 'q' && floating && !size)
        {
            // GNU's binary128 suffix (#5600).
            step = 1u;
            size = true;
        }
        else if (lower == 'u' && !floating && !is_unsigned)
        {
            step = 1u;
            is_unsigned = true;
        }
        else if (lower == 'l' && !size && !(floating && scan.at + 1u < length && bytes[scan.at + 1u] == c))
        {
            step = scan.at + 1u < length && bytes[scan.at + 1u] == c ? 2u : 1u;
            l_cnt = (uint8_t)step;
            size = true;
        }
        else if ((lower == 'i' || lower == 'j') && !imaginary)
        {
            step = 1u;
            imaginary = true;
        }
        reading = step != 0u;
        scan.at += step;
    }
    if (scan.error.kind == WF_NUM_DIAG_NONE && scan.at != length)
    {
        wf_num_scan_error(&scan, WF_NUM_DIAG_SUFFIX, digits_end);
        scan.error.floating = floating;
    }
    else if (scan.error.kind == WF_NUM_DIAG_NONE && !floating)
    {
        // Past 64 bits no integer type holds it (clang's integer literals are no wider than unsigned long long).
        const uint32_t first = radix == 16u || radix == 2u ? 2u : 0u;
        uint64_t value = 0u;
        bool fits = true;
        for (uint32_t i = first; i < digits_end; i += 1u)
        {
            const uint8_t c = bytes[i];
            if (c != '\'')
            {
                const uint32_t digit = wf_num_digit(c) ? (uint32_t)(c - '0') : (uint32_t)((c | 32u) - 'a' + 10u);
                fits = fits && (digit >= radix || value <= (UINT64_MAX - digit) / radix);
                value = digit < radix ? value * radix + digit : value;
            }
        }
        if (!fits)
        {
            wf_num_scan_error(&scan, WF_NUM_DIAG_TOO_LARGE, 0u);
        }
    }
    *diagnostic = scan.error;
    if (out_info != NULL)
    {
        out_info->digits_end = digits_end;
        out_info->radix = (uint8_t)radix;
        out_info->l_cnt = l_cnt;
        out_info->floating = floating;
        out_info->is_unsigned = is_unsigned;
        out_info->imaginary = imaginary;
    }
    return scan.error.kind != WF_NUM_DIAG_NONE;
}

BUSTER_WF_COLD
static bool wf_num_diagnose_cold(const uint8_t* bytes, uint32_t length, WfNumDiag* diagnostic)
{
    return wf_num_diagnose_ext_cold(bytes, length, false, diagnostic, NULL);
}

BUSTER_WF_COLD
static void wf_num_diag_fail_cold(WfEngine* eng, const uint8_t* bytes, uint32_t length, const WfNumDiag* error)
{
    char* const out = eng->fail_text;
    const uint32_t cap = (uint32_t)sizeof(eng->fail_text);
    const char* reason = "invalid numeric constant";
    if (error->kind == WF_NUM_DIAG_EXPONENT)
    {
        reason = "exponent has no digits";
    }
    else if (error->kind == WF_NUM_DIAG_HEX_EXPONENT)
    {
        reason = "hexadecimal floating constant requires an exponent";
    }
    else if (error->kind == WF_NUM_DIAG_HEX_SIGNIFICAND)
    {
        reason = "hexadecimal floating constant requires a significand";
    }
    else if (error->kind == WF_NUM_DIAG_TOO_LARGE)
    {
        reason = "integer literal is too large to be represented in any integer type";
    }
    else if (error->kind == WF_NUM_DIAG_SEP_START)
    {
        reason = "digit separator cannot appear at start of digit sequence";
    }
    else if (error->kind == WF_NUM_DIAG_SEP_END)
    {
        reason = "digit separator cannot appear at end of digit sequence";
    }
    else if (error->kind == WF_NUM_DIAG_SEP_ADJ)
    {
        reason = "adjacent digit separators are not allowed";
    }
    else if (error->kind == WF_NUM_DIAG_DIGIT)
    {
        const char* const radix = error->radix == 2u ? "binary" : (error->radix == 8u ? "octal" : "decimal");
        uint32_t used = wf_str_put(out, cap, 0u, "invalid digit '", (uint32_t)(sizeof("invalid digit '") - 1u));
        const char character = (char)error->character;
        used = wf_str_put(out, cap, used, &character, 1u);
        used = wf_str_put(out, cap, used, "' in ", (uint32_t)(sizeof("' in ") - 1u));
        used = wf_str_put(out, cap, used, radix, (uint32_t)strlen(radix));
        (void)wf_str_put(out, cap, used, " constant", (uint32_t)(sizeof(" constant") - 1u));
        reason = out;
    }
    else if (error->kind == WF_NUM_DIAG_SUFFIX)
    {
        const uint32_t start = error->offset < length ? error->offset : length;
        uint32_t used = wf_str_put(out, cap, 0u, "invalid suffix '", (uint32_t)(sizeof("invalid suffix '") - 1u));
        used = wf_str_put(out, cap, used, (const char*)bytes + start, length - start);
        used = wf_str_put(out, cap, used, "' on ", (uint32_t)(sizeof("' on ") - 1u));
        const char* const kind = error->floating ? "floating" : "integer";
        used = wf_str_put(out, cap, used, kind, (uint32_t)strlen(kind));
        (void)wf_str_put(out, cap, used, " constant", (uint32_t)(sizeof(" constant") - 1u));
        reason = out;
    }
    wf_fail_cold(eng, reason);
}

// Diagnoses a malformed numeric constant spelling when it becomes a token. False if the spelling is a well-formed
// constant (including a valid imaginary one, which lowering turns into a complex value, #5562).
BUSTER_WF_COLD
static bool wf_diagnose_numeric_cold(WfEngine* eng, const uint8_t* bytes, uint32_t length)
{
    WfNumDiag error;
    const bool bad = wf_num_diagnose_ext_cold(bytes, length, wf_pp_digit_seps_enabled(eng), &error, NULL);
    if (bad)
    {
        wf_num_diag_fail_cold(eng, bytes, length, &error);
    }
    return bad;
}

static void wf_parse_float_literal(WfEngine* eng, const char* text, uint32_t len, uint64_t* out_bits, uint8_t* out_kind,
                                   uint16_t* out_hi, uint32_t* out_end_off)
{
    const char last = len > 0u ? text[len - 1u] : '\0';
    const bool is_ld = last == 'l' || last == 'L';
    const bool is_f32 = last == 'f' || last == 'F';
    const char* endp = text;
    uint64_t bits = 0u;
    uint16_t hi = 0u;
    uint8_t kind = WF_FLOAT_LIT_DOUBLE;
    if (BUSTER_UNLIKELY(wf_float_suffix_is_f128(text, len)))
    {
        bits = wf_f128_lit_put_cold(eng, wf_real_parse(WF_REAL_F128, text, &endp).f128);
        kind = WF_FLOAT_LIT_FLOAT128;
        // The suffix is part of the constant when the number ends right before it.
        const uint32_t suffix_len = (last == 'q' || last == 'Q') ? 1u : 4u;
        endp = endp == text + len - suffix_len ? text + len : endp;
    }
    else if (is_ld)
    {
        wf_ldouble_split(wf_real_parse(WF_REAL_F80, text, &endp).f80, &bits, &hi);
        kind = WF_FLOAT_LIT_LONG_DOUBLE;
    }
    else
    {
        double dv = 0.0;
        const bool is_short = wf_parse_short_double(text, &dv, &endp);
        memcpy(&bits, &dv, 8u);
        if (is_f32)
        {
            // A double that lies in the middle of two floats was rounded there, so the float takes the digits again: a
            // constant is rounded once (#6263). Below 2^-126 the middles lie elsewhere, but no short constant is so small.
            const bool middle = (bits & UINT64_C(0x1fffffff)) == UINT64_C(0x10000000);
            const float fv = is_short && !middle ? (float)dv : wf_real_parse(WF_REAL_F32, text, &endp).f32;
            uint32_t fb = 0u;
            memcpy(&fb, &fv, 4u);
            bits = (uint64_t)fb;
            kind = WF_FLOAT_LIT_FLOAT;
        }
        else if (!is_short)
        {
            dv = wf_real_parse(WF_REAL_F64, text, &endp).f64;
            memcpy(&bits, &dv, 8u);
        }
    }
    *out_bits = bits;
    *out_kind = kind;
    *out_hi = hi;
    *out_end_off = (uint32_t)(endp - text);
}

// Decimal and hexadecimal floating constants longer than the hot prefix parse in a cold copy of their whole
// spelling. C17 places no 60-byte cap on a floating constant; a long exponent or suffix must keep its value and type.
#define BUSTER_WF_FLOAT_SPELLING_MAX 4095u
BUSTER_WF_COLD
static void wf_parse_float_spelling_cold(WfEngine* eng, const uint8_t* text, uint32_t len, uint64_t* out_bits,
                                         uint8_t* out_kind, uint16_t* out_hi, uint32_t* out_end_off)
{
    char copy[BUSTER_WF_FLOAT_SPELLING_MAX + 1u];
    const uint32_t n = len <= BUSTER_WF_FLOAT_SPELLING_MAX ? len : BUSTER_WF_FLOAT_SPELLING_MAX;
    memcpy(copy, text, n);
    copy[n] = '\0';
    if (len <= BUSTER_WF_FLOAT_SPELLING_MAX)
    {
        wf_parse_float_literal(eng, copy, len, out_bits, out_kind, out_hi, out_end_off);
    }
    else
    {
        // A spelling past the standard logical-line limit is never certified from a truncated copy.
        *out_bits = 0u;
        *out_kind = WF_FLOAT_LIT_DOUBLE;
        *out_hi = 0u;
        *out_end_off = 0u;
    }
}

// The source offset behind tile token I, a run of word characters. Its length is a byte, and 255 stands for any length from
// there on, as the digits of the least double's exact value have.
static inline uint32_t wf_tile_word_end(const WfEngine* eng, const WfTile* tile, uint32_t i)
{
    uint32_t end = tile->data[i] + (uint32_t)tile->tok_len[i];
    if (BUSTER_UNLIKELY(tile->tok_len[i] == 255u))
    {
        while (wf_ident_char_lut[eng->src[end]] != 0u)
        {
            end += 1u;
        }
    }
    return end;
}

// Whether c is a sign, which a pp-number takes behind an e, E, p or P.
static inline bool wf_num_is_sign(uint8_t c)
{
    return ((uint32_t)(c - '+') & ~2u) == 0u;
}

// The end of the pp-number (C17/C23 6.4.8) that src[p - 1] is part of. The source's zero padding ends one at the file's end.
static uint64_t wf_num_end(const uint8_t* src, uint64_t p, bool digit_seps)
{
    bool more = true;
    while (more)
    {
        const uint8_t c = src[p];
        const uint8_t before = (uint8_t)(src[p - 1u] | 0x20u);
        if (digit_seps && c == '\'' && wf_num_is_digit_sep_next(src[p + 1u]))
        {
            p += 2u;
        }
        else if (wf_ident_char_lut[c] != 0u || c == '.' || (wf_num_is_sign(c) && (before == 'e' || before == 'p')))
        {
            p += 1u;
        }
        else
        {
            more = false;
        }
    }
    return p;
}

// Token idx, a number of len bytes at p, ends in an e or a p with a sign behind it, which is part of the number whatever its
// radix (#5913): `0x1e+1` is one invalid pp-number. Unless it is the first of the three tokens of a constant such as `1e-5f`
// (split_exp), which the caller joins, it becomes a WF_TOK_NUMBER_HEAD at its place, and true is returned. The tokens behind it
// can't be dropped yet, since the names among them wait to be interned: wf_number_tails_cold does that.
BUSTER_WF_PRESERVE_END_COLD
static bool wf_num_head_cold(WfTile* tile, uint32_t idx, const uint8_t* p, uint32_t len, bool split_exp)
{
    uint64_t word = len + 1u;
    while (wf_ident_char_lut[p[word]] != 0u)
    {
        word += 1u;
    }
    const bool head = !split_exp || wf_num_end(p, len + 1u, false) != word;
    if (head)
    {
        tile->kind[idx] = WF_TOK_NUMBER_HEAD;
        tile->exp_hole |= 2u;
    }
    return head;
}

BUSTER_WF_PRESERVE_WARM_FE
static void wf_parse_int_slow_ext(WfEngine* eng, WfTile* tile, uint32_t idx, const uint8_t* p, uint32_t len)
{
    while (BUSTER_UNLIKELY(len >= 255u) && wf_ident_char_lut[p[len]] != 0u)
    {
        len += 1u; // as wf_tile_word_end
    }
    // The exponent of a literal merged below: it stays WF_TOK_OTHER for the compaction to drop.
    if (!BUSTER_UNLIKELY(tile->kind[idx] != WF_TOK_INT))
    {
        uint64_t val = 0u;
        uint32_t i = 0u;
        bool is_hex = false;
        bool is_oct_bin = false;
        bool malformed = false;
        bool leading_zero_digits = false;
        if (len >= 2u && p[0] == '0' && (p[1] == 'x' || p[1] == 'X'))
        {
            is_hex = true;
            for (i = 2u; i < len; i += 1u)
            {
                const uint32_t d = wf_hex_lut[p[i]];
                if (d == 0u)
                {
                    break;
                }
                val = (val << 4) | (uint64_t)(d - 1u);
            }
            malformed = i == 2u;
        }
        else if (len >= 2u && p[0] == '0' && (p[1] == 'b' || p[1] == 'B'))
        {
            is_oct_bin = true;
            for (i = 2u; i < len; i += 1u)
            {
                if (p[i] == '0' || p[i] == '1')
                {
                    val = (val << 1) | (uint64_t)(p[i] - '0');
                }
                else
                {
                    break;
                }
            }
            malformed = i == 2u;
        }
        else if (len >= 2u && p[0] == '0' && p[1] >= '0' && p[1] <= '7')
        {
            is_oct_bin = true;
            for (i = 1u; i < len; i += 1u)
            {
                const uint8_t c = p[i];
                if (c >= '0' && c <= '7')
                {
                    val = (val << 3) | (uint64_t)(c - '0');
                }
                else
                {
                    break;
                }
            }
            if (i < len && (p[i] == '8' || p[i] == '9'))
            {
                // A leading-zero spelling with 8 or 9 is invalid octal unless a decimal exponent follows the decimal
                // digit run, which makes it a legacy decimal floating constant (`078e1`).
                uint32_t j = i;
                while (j < len && p[j] >= '0' && p[j] <= '9')
                {
                    j += 1u;
                }
                if (j < len && (p[j] == 'e' || p[j] == 'E'))
                {
                    i = j;
                }
                else
                {
                    malformed = true;
                    i = j;
                }
            }
        }
        else
        {
            for (i = 0u; i < len; i += 1u)
            {
                const uint8_t c = p[i];
                if (c >= '0' && c <= '9')
                {
                    val = val * 10u + (uint64_t)(c - '0');
                }
                else
                {
                    break;
                }
            }
            leading_zero_digits = len >= 2u && p[0] == '0' && i > 1u;
        }

        // Scientific float literal without decimal point (e.g. 1e10, 1e-5, 1e5f, 0x1p3, 0x1p-3):
        const bool is_exp_ch = (i < len) && ((!is_hex && (p[i] == 'e' || p[i] == 'E')) || (is_hex && (p[i] == 'p' || p[i] == 'P')));
        // A signed exponent was lexed as two more tokens (`1e` `-` `5f`). The exponent is found by its bytes, not its
        // kind: the tile's numbers are parsed by length class, so `5f` may already be a WF_TOK_PP_NUMBER here (#4961).
        const bool split_exp = is_exp_ch && i + 1u == len && (p[len] == '+' || p[len] == '-') && idx + 2u < tile->count &&
                               (tile->kind[idx + 1u] == WF_TOK_PLUS || tile->kind[idx + 1u] == WF_TOK_MINUS) &&
                               (uint32_t)(p[len + 1u] - '0') <= 9u;
        const bool exp_has_digit = is_exp_ch && ((i + 1u < len && p[i + 1u] >= '0' && p[i + 1u] <= '9') || split_exp);
        const bool signed_end = wf_num_is_sign(p[len]) && ((p[len - 1u] | 0x20u) == 'e' || (p[len - 1u] | 0x20u) == 'p');
        if (BUSTER_UNLIKELY(signed_end) && wf_num_head_cold(tile, idx, p, len, split_exp))
        {
        }
        else if (exp_has_digit)
        {
            uint32_t flen = len;
            if (split_exp)
            {
                const uint32_t elen = wf_tile_word_end(eng, tile, idx + 2u) - tile->data[idx + 2u];
                flen = len + 1u + elen;
                // The sign and the exponent leave the token stream: left in, they end the expression after the literal.
                tile->kind[idx + 1u] = WF_TOK_OTHER;
                tile->kind[idx + 2u] = WF_TOK_OTHER;
                tile->saw_float = true;
                tile->exp_hole |= 1u;
            }
            uint64_t bits = 0u;
            uint8_t kind = WF_FLOAT_LIT_DOUBLE;
            uint16_t hi = 0u;
            uint32_t end_off = 0u;
            if (BUSTER_UNLIKELY(flen > 60u))
            {
                wf_parse_float_spelling_cold(eng, p, flen, &bits, &kind, &hi, &end_off);
            }
            else
            {
                char buf[64];
                memcpy(buf, p, flen);
                buf[flen] = '\0';
                wf_parse_float_literal(eng, buf, flen, &bits, &kind, &hi, &end_off);
            }
            bool valid = end_off == flen;
            bool imaginary = false;
            if (!valid && end_off < flen)
            {
                const uint32_t rem = flen - end_off;
                const uint8_t sc = p[end_off];
                if (rem == 1u && (sc == 'f' || sc == 'F' || sc == 'l' || sc == 'L'))
                {
                    valid = true;
                }
                else if (wf_imaginary_suffix((const char*)p + end_off, rem))
                {
                    imaginary = true;
                }
            }
            if (imaginary || !valid)
            {
                tile->kind[idx] = WF_TOK_PP_NUMBER;
                tile->data[idx] = wf_intern_one(eng, p, flen, NULL);
                tile->tok_len[idx] = (uint8_t)(flen < 255u ? flen : 255u);
            }
            else if (BUSTER_LIKELY(eng->f64_count < eng->f64_cap) || wf_grow_f64_pool_cold(eng, eng->f64_count + 1u))
            {
                const uint32_t fid = wf_literal_slot(eng, &eng->f64_count);
                eng->f64_pool[fid] = bits;
                eng->f64_kind[fid] = kind;
                eng->f64_ld_hi[fid] = hi;
                wf_lit_src_put(eng, eng->f64_src, fid, (uint32_t)(p - eng->src));
                tile->kind[idx] = WF_TOK_FLOAT;
                tile->data[idx] = fid;
            }
            else
            {
                wf_fail_cold(eng, "floating-point literal pool exhausted");
            }
        }
        else
        {
            malformed = malformed || leading_zero_digits;
            const uint32_t digits_end = i;
            bool has_u = false;
            uint32_t l_cnt = 0u;
            uint8_t l_case = 0u;
            bool l_after_u = false;
            bool suffix_ok = true;
            bool has_non_suffix = false;
            for (; i < len; i += 1u)
            {
                const uint8_t c = p[i];
                if (c == 'u' || c == 'U')
                {
                    suffix_ok = suffix_ok && !has_u;
                    has_u = true;
                }
                else if (c == 'l' || c == 'L')
                {
                    if (l_cnt == 0u)
                    {
                        l_case = c;
                        l_after_u = has_u;
                        l_cnt = 1u;
                    }
                    else if (l_cnt == 1u && c == l_case && has_u == l_after_u)
                    {
                        l_cnt = 2u;
                    }
                    else
                    {
                        suffix_ok = false;
                    }
                }
                else
                {
                    has_non_suffix = true;
                }
            }
            bool bad = malformed || has_non_suffix || !suffix_ok;
            if (!bad)
            {
                // Only a constant long enough to pass 2^64 can be too large; check its full spelling cold.
                bool long_digits = false;
                if (is_hex)
                {
                    long_digits = digits_end - 2u > 16u;
                }
                else if (is_oct_bin && len >= 2u && (p[1] == 'b' || p[1] == 'B'))
                {
                    long_digits = digits_end - 2u > 64u;
                }
                else if (is_oct_bin)
                {
                    long_digits = digits_end - 1u > 21u;
                }
                else
                {
                    long_digits = digits_end > 19u;
                }
                if (long_digits)
                {
                    WfNumDiag error;
                    bad = wf_num_diagnose_cold(p, len, &error);
                }
            }
            if (bad)
            {
                tile->kind[idx] = WF_TOK_PP_NUMBER;
                tile->data[idx] = wf_intern_one(eng, p, len, NULL);
            }
            else
            {
                const bool has_l = (l_cnt != 0u);

                if (!has_u && !has_l && val <= UINT64_C(0x7fffffff))
                {
                    if (p[0] == '0' && len > 1u)
                    {
                        // A leading-zero, hex, octal or binary constant spells its value differently: keep its
                        // source spelling in a WF_TOK_SPELL token at the source offset, with no pool entry (#5448).
                        tile->kind[idx] = WF_TOK_SPELL;
                        tile->data[idx] = (uint32_t)(p - eng->src);
                    }
                    else
                    {
                        tile->data[idx] = (uint32_t)val;
                    }
                }
                else
                {
                    uint32_t ty;
                    if (has_l || val > UINT64_C(0xffffffff))
                    {
                        const bool is_u = has_u || ((is_hex || is_oct_bin) && val > UINT64_C(0x7fffffffffffffff)) || val > UINT64_C(0x7fffffffffffffff);
                        ty = wf_ty_scalar(3u, is_u);
                    }
                    else if (has_u || ((is_hex || is_oct_bin) && val > UINT64_C(0x7fffffff)))
                    {
                        ty = wf_ty_scalar(2u, true);
                    }
                    else
                    {
                        // Decimal > INT32_MAX and <= UINT32_MAX has type `long` (64-bit signed) in C17 LP64!
                        ty = wf_ty_scalar(3u, false);
                    }

                    if (BUSTER_LIKELY(eng->i64_count < BUSTER_WF_MAX_I64_POOL))
                    {
                        const uint32_t iid = wf_literal_slot(eng, &eng->i64_count);
                        eng->i64_pool[iid] = val;
                        eng->i64_type[iid] = ty;
                        eng->i64_is_ll[iid] = (l_cnt >= 2u) ? 1u : 0u;
                        wf_lit_src_put(eng, eng->i64_src, iid, (uint32_t)(p - eng->src));
                        tile->kind[idx] = WF_TOK_INT64;
                        tile->data[idx] = iid;
                    }
                    else
                    {
                        wf_fail_cold(eng, "64-bit integer literal pool exhausted");
                        tile->data[idx] = (uint32_t)val;
                    }
                }
            }
        }
    }
}

// Fast >=3-digit parser: branchless 3..8-digit decimal SWAR64 + branchless 1..8-digit hex SWAR64/PEXT!
static inline __attribute__((always_inline)) bool wf_parse_int_3p_fast(const uint8_t* p, uint32_t len, uint32_t* out_val)
{
    bool result;
    bool done = false;
    if (BUSTER_LIKELY(p[0] != '0' && len >= 3u && len <= 8u))
    {
        uint64_t raw;
        memcpy(&raw, p, 8u);
        uint64_t d = (raw - UINT64_C(0x3030303030303030)) << ((8u - len) << 3);
        if (BUSTER_LIKELY(((d | (d + UINT64_C(0x7676767676767676))) & UINT64_C(0x8080808080808080)) == 0u))
        {
            d = ((d * UINT64_C(2561)) >> 8) & UINT64_C(0x00ff00ff00ff00ff);
            d = ((d * UINT64_C(6553601)) >> 16) & UINT64_C(0x0000ffff0000ffff);
            *out_val = (uint32_t)d * 10000u + (uint32_t)(d >> 32);
            result = true;
            done = true;
        }
    }
    else if (BUSTER_LIKELY(p[0] == '0' && len >= 3u && (p[1] | 0x20u) == 'x' && len <= 10u))
    {
        uint64_t raw;
        memcpy(&raw, p + 2u, 8u);
        const uint32_t sh = (10u - len) << 3;
        const uint64_t rsh = raw << sh;
        const uint64_t t = rsh | _bzhi_u64(UINT64_C(0x3030303030303030), sh);
        const uint64_t th = t | UINT64_C(0x8080808080808080);
        const uint64_t is_d = (th - UINT64_C(0x3030303030303030)) & ~(th - UINT64_C(0x3a3a3a3a3a3a3a3a));
        const uint64_t lh = t | UINT64_C(0xa0a0a0a0a0a0a0a0);
        const uint64_t is_a = (lh - UINT64_C(0x6161616161616161)) & ~(lh - UINT64_C(0x6767676767676767));
        if (BUSTER_LIKELY((t & UINT64_C(0x8080808080808080)) == 0u &&
                             ((is_d | is_a) & UINT64_C(0x8080808080808080)) == UINT64_C(0x8080808080808080)))
        {
            const uint64_t s = __builtin_bswap64(rsh);
            const uint64_t nib = (s & UINT64_C(0x0f0f0f0f0f0f0f0f)) +
                                 (((s & UINT64_C(0x4040404040404040)) >> 6) * 9u);
            const uint32_t v = (uint32_t)_pext_u64(nib, UINT64_C(0x0f0f0f0f0f0f0f0f));
            if (BUSTER_LIKELY((v & UINT32_C(0x80000000)) == 0u))
            {
                *out_val = v;
                result = true;
                done = true;
            }
        }
    }
    if (!done)
    {
        result = false;
    }
    return result;
}

// Fast >=2-digit decimal parser: 2/3-digit fast paths + 4..8-digit SWAR64!
static inline __attribute__((always_inline)) uint32_t wf_parse_int_2p(const uint8_t* p, uint32_t len)
{
    uint32_t result;
    bool done = false;
    if (BUSTER_LIKELY(p[0] != '0'))
    {
        if (len == 2u && (uint8_t)(p[1] - '0') <= 9u)
        {
            result = (uint32_t)(p[0] - '0') * 10u + (uint32_t)(p[1] - '0');
            done = true;
        }
        else
        {
            if (len == 3u && (uint8_t)(p[1] - '0') <= 9u && (uint8_t)(p[2] - '0') <= 9u)
            {
                result = (uint32_t)(p[0] - '0') * 100u + (uint32_t)(p[1] - '0') * 10u + (uint32_t)(p[2] - '0');
                done = true;
            }
            else
            {
                if (BUSTER_LIKELY(len >= 2u && len <= 8u))
                {
                    uint64_t raw;
                    memcpy(&raw, p, 8u);
                    uint64_t d = (raw - UINT64_C(0x3030303030303030)) << ((8u - len) << 3);
                    if (BUSTER_LIKELY(((d | (d + UINT64_C(0x7676767676767676))) & UINT64_C(0x8080808080808080)) == 0u))
                    {
                        d = ((d * UINT64_C(2561)) >> 8) & UINT64_C(0x00ff00ff00ff00ff);
                        d = ((d * UINT64_C(6553601)) >> 16) & UINT64_C(0x0000ffff0000ffff);
                        result = (uint32_t)d * 10000u + (uint32_t)(d >> 32);
                        done = true;
                    }
                }
            }
        }
    }
    if (!done)
    {
        result = wf_parse_int_slow(p, len);
    }
    return result;
}

// Fast decimal parser for #define integer constants.
static inline __attribute__((always_inline)) uint32_t wf_parse_int_fast(const uint8_t* p, uint32_t len)
{
    uint32_t result;
    if (BUSTER_LIKELY(len == 1u))
    {
        result = (uint32_t)(p[0] - '0');
    }
    else
    {
        result = wf_parse_int_2p(p, len);
    }
    return result;
}

// Whether the newline before the physical line that starts at `line` is escaped: a splice (C17 5.1.1.2 phase 2),
// `\` LF or `\` CR LF, with the blanks clang and gcc accept behind the backslash (#5980), so the line continues the
// logical line before it.
static inline bool wf_newline_escaped(const uint8_t* src, uint64_t floor, uint64_t line)
{
    uint64_t p = line;
    const bool newline = p > floor && src[p - 1u] == '\n';
    p -= newline ? 1u : 0u;
    p -= newline && p > floor && src[p - 1u] == '\r' ? 1u : 0u;
    while (newline && p > floor && src[p - 1u] != '\\' && wf_nl_tail_lut[src[p - 1u]] != 0u)
    {
        p -= 1u;
    }
    return newline && p > floor && src[p - 1u] == '\\';
}

#if BUSTER_WF_ENABLE_TRACE
// Test hook: with --no-text-memory a text with trigraphs, or one whose splices have to move, isn't made writable, so a mapped one stays read-only.
static bool wf_test_no_text_memory;
#endif

// Lets the current file's text be rewritten in place from `at` on. A big file is mapped read-only, a header (wf_pp_load_header_cold) as well as
// the unit itself, and only the pages written get a copy (MAP_PRIVATE). False if there is no memory for that: the compile has failed then, and the
// text has to stay as it is.
BUSTER_WF_PRESERVE_FE_COLD
static bool wf_src_make_writable_cold(WfEngine* eng, uint64_t at)
{
    bool writable = true;
    if (eng->inc_depth == 0u ? eng->src_mapped_len != 0u : eng->cur_src_start >= eng->src_map_limit)
    {
        const uintptr_t lo = (uintptr_t)(eng->src + at) & ~(uintptr_t)4095u;
        const uintptr_t hi = ((uintptr_t)(eng->src + eng->cur_src_end) + 4095u) & ~(uintptr_t)4095u;
#if BUSTER_WF_ENABLE_TRACE
        const bool ask = !wf_test_no_text_memory;
#else
        const bool ask = true;
#endif
        writable = ask && wf_sys_mprotect((void*)lo, (size_t)(hi - lo), PROT_READ | PROT_WRITE) == 0;
        if (!writable)
        {
            wf_fail_cold(eng, "no memory to rewrite the splices in");
        }
    }
    return writable;
}

// Checks the text up to the end of the logical line at `at`, for the functions that move splices to it.
BUSTER_WF_PRESERVE_FE_COLD
static void wf_cr_check_line_cold(WfEngine* eng, uint64_t at)
{
    uint64_t p = at;
    bool more = eng->cur_cr_end != 0u;
    while (more && p < (uint64_t)eng->cur_src_end)
    {
        if (wf_cr_unchecked(eng, 0u, p))
        {
            wf_on_cr_cold(eng, p);
        }
        const uint64_t end = eng->cur_cr_end < eng->cur_src_end ? eng->cur_cr_end : eng->cur_src_end;
        const uint8_t* const newline = memchr(eng->src + p, '\n', end - p);
        p = newline != NULL ? (uint64_t)(newline - eng->src) + 1u : end;
        more = newline == NULL || wf_newline_escaped(eng->src, at, p);
    }
    if (p < (uint64_t)eng->cur_src_end && wf_cr_unchecked(eng, 0u, p))
    {
        wf_on_cr_cold(eng, p);
    }
}

// The first byte at or after p that a splice doesn't remove.
static inline uint64_t wf_after_splices(const uint8_t* src, uint64_t p)
{
    uint64_t result = p;
    bool more = src[p] == '\\';
    while (more)
    {
        uint64_t q = result + 1u;
        while (src[q] == ' ' || src[q] == '\t' || src[q] == '\v' || src[q] == '\f')
        {
            q += 1u;
        }
        q += src[q] == '\r' ? 1u : 0u;
        const bool splice = src[q] == '\n';
        result = splice ? q + 1u : result;
        more = splice && src[result] == '\\';
    }
    return result;
}

// Where a skipped-group scan's check of logical lines (#5293) has got to: pos, and whether a token precedes pos on
// its logical line (token 2: not known yet, as at the scan's start, where the first check works it out). The checks
// only move it forward.
typedef struct WfSkipLine
{
    uint64_t pos;
    uint64_t accept;
    uint8_t token;
} WfSkipLine;

#define BUSTER_WF_SKIP_LINE_AT(start) ((WfSkipLine){ .pos = (start), .accept = UINT64_MAX, .token = 2u })

// Lexes from *io_pos to the '#' at hash_pos with comment, quote and splice state (C17 5.1.1.2 phases 2 and 3), for
// whether a token precedes the '#' on its logical line: *io_token, which is that answer for *io_pos on entry. A newline
// ends the logical line unless a splice removes it or a block comment holds it, as in clang. True when the '#' lies in a
// comment or literal; *io_pos is then where that construct starts, and *io_token its state there.
BUSTER_WF_COLD
static bool wf_lex_to_hash_cold(const uint8_t* src, uint64_t hash_pos, uint64_t* io_pos, bool* io_token, bool digit_seps)
{
    uint64_t p = *io_pos;
    bool token = *io_token;
    bool hidden = false;
    while (!hidden && p < hash_pos)
    {
        const uint8_t c = src[p];
        const uint64_t n = wf_after_splices(src, p + 1u);
        const uint64_t spliced = wf_after_splices(src, p);
        if (spliced > p)
        {
            p = spliced;
        }
        else if (c == '\n')
        {
            token = false;
            p += 1u;
        }
        else if (c == ' ' || c == '\t' || c == '\r' || c == '\f' || c == '\v')
        {
            p += 1u;
        }
        else if (c == '/' && src[n] == '*')
        {
            uint64_t r = wf_after_splices(src, n + 1u);
            while (r < hash_pos && !(src[r] == '*' && src[wf_after_splices(src, r + 1u)] == '/'))
            {
                r = wf_after_splices(src, r + 1u);
            }
            if (r < hash_pos)
            {
                p = wf_after_splices(src, r + 1u) + 1u;
            }
            else
            {
                hidden = true;
            }
        }
        else if (c == '/' && src[n] == '/')
        {
            uint64_t r = wf_after_splices(src, n + 1u);
            while (r < hash_pos && src[r] != '\n')
            {
                r = wf_after_splices(src, r + 1u);
            }
            hidden = r >= hash_pos;
            p = hidden ? p : r;
        }
        else if (digit_seps && (wf_num_digit(c) || (c == '.' && wf_num_digit(src[n]))))
        {
            uint8_t prev = c;
            p = n;
            bool more = true;
            while (more && p < hash_pos)
            {
                const uint8_t d = src[p];
                const uint64_t next = wf_after_splices(src, p + 1u);
                if (d == '\'' && next < hash_pos && wf_num_is_digit_sep_next(src[next]))
                {
                    prev = src[next];
                    p = wf_after_splices(src, next + 1u);
                }
                else if (wf_ident_char_lut[d] != 0u || d == '.' ||
                         (wf_num_is_sign(d) && ((prev | 32u) == 'e' || (prev | 32u) == 'p')))
                {
                    prev = d;
                    p = next;
                }
                else
                {
                    more = false;
                }
            }
            token = true;
        }
        else if (digit_seps && wf_ident_char_lut[c] != 0u)
        {
            p = n;
            while (p < hash_pos && wf_ident_char_lut[src[p]] != 0u)
            {
                p = wf_after_splices(src, p + 1u);
            }
            token = true;
        }
        else if (c == '"' || c == '\'')
        {
            uint64_t r = wf_after_splices(src, p + 1u);
            bool closed = false;
            while (!closed && r < hash_pos && src[r] != '\n')
            {
                closed = src[r] == c;
                const uint64_t after = wf_after_splices(src, r + 1u);
                r = (src[r] == '\\' && src[after] != '\n') ? wf_after_splices(src, after + 1u) : after;
            }
            hidden = !closed && r >= hash_pos;
            token = true;
            p = hidden ? p : r;
        }
        else
        {
            token = true;
            p += 1u;
        }
    }
    *io_pos = hidden ? p : hash_pos;
    *io_token = token;
    return hidden;
}

// #5293: a '#' at the start of a physical line whose newline before it is escaped is a directive only if
// nothing but whitespace and comments precedes it on its logical line (6.10p2, wf_lex_to_hash_cold). A '#' that this
// finds inside a comment or literal is no directive, and the next check lexes that construct again. A line after a `\`
// or CR comes here; one whose newline isn't escaped (a CR LF line end) leaves at once. Only a '#' after a splice lexes,
// so each group pays for its text about once.
BUSTER_WF_COLD
static bool wf_skip_hash_after_splice_cold(const uint8_t* src, uint64_t hash_pos, WfSkipLine* line, bool digit_seps)
{
    uint64_t start = hash_pos;
    while (start > 0u && (src[start - 1u] == ' ' || src[start - 1u] == '\t'))
    {
        start -= 1u;
    }
    const bool escaped = wf_newline_escaped(src, 0u, start);
    bool result = true;
    if (escaped)
    {
        uint64_t p = line->pos;
        const bool at_line = p == 0u || src[p - 1u] == '\0' || (src[p - 1u] == '\n' && !wf_newline_escaped(src, 0u, p));
        bool token = line->token == 2u ? !at_line : line->token != 0u;
        const bool hidden = wf_lex_to_hash_cold(src, hash_pos, &p, &token, digit_seps);
        result = !hidden && !token;
        line->pos = p;
        line->token = (uint8_t)(hidden ? token : true);
    }
    return result;
}

// Classifies a '#' a skipped-group scan meets at hash_pos (at or after floor): 0 when something but whitespace precedes
// it on its physical line, so it starts no directive; 1 when nothing does and the newline before that line can't be
// escaped; 2 when the newline may be escaped, and wf_skip_hash_after_splice_cold decides (#5293). The byte before the
// newline, or before its CR, is a `\` or a blank behind one then (#5980).
static inline __attribute__((always_inline)) uint32_t wf_skip_hash_class(const uint8_t* src, uint64_t floor, uint64_t hash_pos)
{
    uint64_t start = hash_pos;
    bool at_line = true;
    if (BUSTER_UNLIKELY(hash_pos > floor && src[hash_pos - 1u] != '\n'))
    {
        while (start > floor && (src[start - 1u] == ' ' || src[start - 1u] == '\t'))
        {
            start -= 1u;
        }
        at_line = start == floor || src[start - 1u] == '\n' || src[start - 1u] == '\0';
    }
    const bool maybe_spliced = start >= 2u && wf_newline_maybe_escaped(src, start);
    return at_line ? 1u + (uint32_t)maybe_spliced : 0u;
}

// Whether that '#' starts a directive: only whitespace precedes it on its physical line and, after a splice, only
// whitespace and comments on its logical line.
static inline __attribute__((always_inline)) bool wf_skip_hash_line_start(const uint8_t* src, uint64_t floor, uint64_t hash_pos, WfSkipLine* line, bool digit_seps)
{
    const uint32_t hash_class = wf_skip_hash_class(src, floor, hash_pos);
    return BUSTER_UNLIKELY(hash_class == 2u) ? wf_skip_hash_after_splice_cold(src, hash_pos, line, digit_seps) : hash_class != 0u;
}

static bool wf_is_macro_defined_src(WfEngine* eng, const uint8_t* name, uint32_t name_len);
static bool wf_is_macro_defined(WfEngine* eng, const uint8_t* name, uint32_t name_len);
static bool wf_try_get_macro_int_exact(WfEngine* eng, const uint8_t* name, uint32_t name_len, int64_t* out_val);
#define BUSTER_WF_DEF_KIND_EMPTY 0u
#define BUSTER_WF_DEF_KIND_INT 1u
#define BUSTER_WF_DEF_KIND_LAZY 2u
#define BUSTER_WF_DEF_KIND_FULL 3u
#define BUSTER_WF_DEF_BATCH_MAX 8u
static void wf_register_define(WfEngine* eng, const uint8_t* name, uint32_t name_len, uint8_t val_kind, uint32_t val_data);
static void wf_register_define_lazy(WfEngine* eng, const uint8_t* name, uint32_t name_len, uint32_t tok_start, uint32_t tok_count);
static void wf_register_define_empty(WfEngine* eng, const uint8_t* name, uint32_t name_len);
BUSTER_WF_WARM_FE static uint64_t wf_define_streak_batch(WfEngine* restrict eng, uint64_t pos0, uint64_t hp0);
BUSTER_WF_WARM_FE static uint64_t wf_late_define(WfEngine* restrict eng, uint64_t pos, uint64_t hp);
static void wf_unregister_define(WfEngine* eng, const uint8_t* name, uint32_t name_len);
BUSTER_WF_WARM_FE static void wf_pp_define_full_cold(WfEngine* eng, uint64_t name_start, uint32_t name_len, uint64_t after_name, uint64_t line_end);
BUSTER_WF_PRESERVE_END_COLD static void wf_pp_check_redef_fast_cold(WfEngine* eng, uint32_t mid, uint32_t dkind, uint32_t va, uint32_t vb);
BUSTER_WF_PRESERVE_END_COLD static void wf_pp_check_redef_raw_cold(WfEngine* eng, uint32_t mid, uint64_t after_name, uint32_t raw_len);
BUSTER_WF_WARM_FE static int64_t wf_pp_eval_if_cold(WfEngine* eng, uint64_t p, uint64_t end);
BUSTER_WF_WARM_FE static bool wf_pp_if_name_value(WfEngine* eng, const uint8_t* s, uint32_t ns, uint32_t len, uint32_t* io_i, int64_t* out_val);
BUSTER_WF_WARM_FE static bool wf_pp_if_call(WfEngine* eng, const uint8_t* s, uint32_t at, uint32_t len, uint32_t open, uint32_t n, bool counts, uint32_t* end, int64_t* out);
BUSTER_WF_END_OZ static bool wf_pp_if_call_has_form(WfEngine* eng, const uint8_t* name, uint32_t len, uint32_t args, const uint8_t* last, uint32_t last_len);
BUSTER_WF_END_OZ static bool wf_pp_if_name_is_operand(WfEngine* eng, const uint8_t* name, uint32_t len);
BUSTER_WF_END_OZ static bool wf_pp_if_name_is_macro(WfEngine* eng, const uint8_t* name, uint32_t len);
BUSTER_WF_END_OZ static bool wf_pp_if_dead_query_ok(WfEngine* eng, const uint8_t* name, uint32_t len, uint32_t query);
BUSTER_WF_WARM_FE static uint64_t wf_pp_handle_include_cold(WfEngine* eng, uint64_t q, uint64_t next, bool is_next);
BUSTER_WF_WARM_FE static void wf_pp_handle_pragma_cold(WfEngine* eng, uint64_t q, uint64_t next);
BUSTER_WF_WARM_FE static void wf_pp_handle_line_cold(WfEngine* eng, uint64_t q, uint64_t next);
BUSTER_WF_WARM_FE static bool wf_pp_pop_include_cold(WfEngine* eng);
BUSTER_WF_PRESERVE_TAIL_COLD static void wf_pp_end_name_cold(WfEngine* eng);
BUSTER_WF_PRESERVE_FE_COLD static bool wf_pp_is_c23_sep_at_cold(const uint8_t* src, uint64_t floor, uint64_t pos, uint64_t len);
BUSTER_WF_COLD static void wf_pp_parse_c23_num_cold(WfEngine* eng, const uint8_t* bytes, uint32_t len, uint32_t src_off, bool dot_touches_ident,
                                                    uint8_t* out_kind, uint8_t* out_len, uint32_t* out_data);
BUSTER_WF_PRESERVE_END_COLD static bool wf_pp_in_system_header_cold(const WfEngine* eng);
BUSTER_WF_WARM_FE static void wf_hdr_rec_abort_cold(WfEngine* eng);

// Phase 2 splices that cut a token (#5312, #5308). C17 5.1.1.2 deletes every backslash-newline before
// the source is cut into tokens, so a splice can fall inside an identifier, a number, a punctuator, a character
// constant, a comment opener or a directive name. The lexer and the directive scanners read a splice as a blank, which
// is right between tokens. Only the paths that already meet a splice test whether it joins what it cuts, each through
// an out-of-line function: wf_consume_special_rare (a splice between two lexed tokens; an escaped character constant
// longer than 4 bytes), wf_lex_tile (a round that stops at a splice), wf_handle_directive_slow_cold (a directive with
// a backslash before its newline), the multi-line #define path (a name that ends at a backslash; the body's splices
// are removed by wf_pp_define_full_cold), the flat #if evaluator (wf_if_skip_cmt_cold refuses the line, and
// wf_pp_eval_if_cold reads it with its splices removed) and wf_warp_inactive_if (a skipped group's unmatched directive
// name with a backslash in it). A splice that joins gets its logical line rewritten in place (wf_splice_rewrite_cold):
// every splice inside a token moves to that token's end. The line keeps its length and its newlines, so later lines
// keep their numbers and a token after the joined one keeps the physical line clang gives it. A file without such a
// splice is never written; the lexer's core loop is unchanged.
//
// A splice inside a string literal stays, since the literal's readers skip a backslash-newline, unless it cuts an escape
// (`"a\\` LF `b"` is `"a\b"`, #5775): a reader that pairs raw bytes takes `\\` for an escaped backslash.
// wf_consume_special_rare has a literal with a newline in it checked and rewritten (wf_lex_string_line_cold);
// wf_warp_directive_line, at a newline, and the include-guard scan read it again through its splices (wf_spl_literal).

#define BUSTER_WF_SPL_WORD 1u
#define BUSTER_WF_SPL_DIGIT 2u
#define BUSTER_WF_SPL_EXP 4u
#define BUSTER_WF_SPL_BLANK 8u

static const uint8_t wf_spl_cls[256] = {
    ['0' ... '9'] = BUSTER_WF_SPL_WORD | BUSTER_WF_SPL_DIGIT,
    ['A' ... 'D'] = BUSTER_WF_SPL_WORD,
    ['E'] = BUSTER_WF_SPL_WORD | BUSTER_WF_SPL_EXP,
    ['F' ... 'O'] = BUSTER_WF_SPL_WORD,
    ['P'] = BUSTER_WF_SPL_WORD | BUSTER_WF_SPL_EXP,
    ['Q' ... 'Z'] = BUSTER_WF_SPL_WORD,
    ['_'] = BUSTER_WF_SPL_WORD,
    ['a' ... 'd'] = BUSTER_WF_SPL_WORD,
    ['e'] = BUSTER_WF_SPL_WORD | BUSTER_WF_SPL_EXP,
    ['f' ... 'o'] = BUSTER_WF_SPL_WORD,
    ['p'] = BUSTER_WF_SPL_WORD | BUSTER_WF_SPL_EXP,
    ['q' ... 'z'] = BUSTER_WF_SPL_WORD,
    [0x80 ... 0xff] = BUSTER_WF_SPL_WORD,
    ['$'] = BUSTER_WF_SPL_WORD, // in a name (#6198), or a C++ digit separator (compiler/cxx/text.c)
    [' '] = BUSTER_WF_SPL_BLANK,
    ['\t'] = BUSTER_WF_SPL_BLANK,
    ['\v'] = BUSTER_WF_SPL_BLANK,
    ['\f'] = BUSTER_WF_SPL_BLANK,
    ['\r'] = BUSTER_WF_SPL_BLANK,
};

// The bytes of the splice at p (2 for LF, 3 for CRLF, and the blanks clang and gcc accept between the backslash and the
// newline, #5894), or 0.
static inline uint32_t wf_spl_len(const uint8_t* src, uint64_t p, uint64_t len)
{
    uint32_t k = 0u;
    if (p + 1u < len && src[p] == '\\')
    {
        uint64_t q = p + 1u;
        while (q < len && (src[q] == ' ' || src[q] == '\t' || src[q] == '\v' || src[q] == '\f'))
        {
            q += 1u;
        }
        if (q < len && src[q] == '\n')
        {
            k = (uint32_t)(q + 1u - p);
        }
        else if (q + 1u < len && src[q] == '\r' && src[q + 1u] == '\n')
        {
            k = (uint32_t)(q + 2u - p);
        }
    }
    return k;
}

// Whether a splice in [p, end), which holds only splices, has blanks before its newline.
static inline bool wf_spl_has_blank(const uint8_t* src, uint64_t p, uint64_t end)
{
    bool blank = false;
    while (p < end && !blank)
    {
        blank = src[p] == ' ' || src[p] == '\t' || src[p] == '\v' || src[p] == '\f';
        p += 1u;
    }
    return blank;
}

// The first position at or after p that does not start a splice.
static inline uint64_t wf_spl_skip(const uint8_t* src, uint64_t p, uint64_t len)
{
    uint32_t k = wf_spl_len(src, p, len);
    while (k != 0u)
    {
        p += k;
        k = wf_spl_len(src, p, len);
    }
    return p;
}

// The start of the splices that end at p, after lo: the byte before it is the one phase 2 leaves before p.
static inline uint64_t wf_spl_skip_back(const uint8_t* src, uint64_t p, uint64_t lo)
{
    bool more = p > lo + 2u && src[p - 1u] == '\n';
    while (more)
    {
        uint64_t q = p - 1u;
        q -= src[q - 1u] == '\r' ? 1u : 0u;
        while (q > lo + 1u && (src[q - 1u] == ' ' || src[q - 1u] == '\t' || src[q - 1u] == '\v' || src[q - 1u] == '\f'))
        {
            q -= 1u;
        }
        const bool splice = q > lo + 1u && src[q - 1u] == '\\';
        p = splice ? q - 1u : p;
        more = splice && p > lo + 2u && src[p - 1u] == '\n';
    }
    return p;
}

// Whether bytes a and b, with only splices between them, may belong to one token: a word or number going on, a literal
// prefix before its quote, a name before '(' (a function-like #define), a pp-number's '.', exponent sign or digit after
// it, a comment opener or a multi-character punctuator. It may say yes for two tokens (`x.y`, `a+1`); the rewrite then
// moves nothing.
static inline bool wf_splice_joins(uint8_t a, uint8_t b)
{
    const uint8_t ca = wf_spl_cls[a];
    const uint8_t cb = wf_spl_cls[b];
    const bool word_a = (ca & BUSTER_WF_SPL_WORD) != 0u;
    const bool word_b = (cb & BUSTER_WF_SPL_WORD) != 0u;
    const bool assign_a = a == '+' || a == '-' || a == '*' || a == '/' || a == '%' || a == '&' || a == '|' || a == '^' || a == '!' || a == '<' || a == '>' || a == '=';
    const bool double_a = a == '+' || a == '-' || a == '<' || a == '>' || a == '&' || a == '|' || a == '#';
    bool joins = word_a && (word_b || b == '(' || b == '\'' || b == '"' || b == '.');
    joins = joins || (a == '.' && (word_b || b == '.' || b == '\''));
    joins = joins || (a == '\'' && word_b);
    joins = joins || ((ca & BUSTER_WF_SPL_EXP) != 0u && (b == '+' || b == '-'));
    joins = joins || ((a == '+' || a == '-') && ((cb & BUSTER_WF_SPL_DIGIT) != 0u || b == '\''));
    joins = joins || (a == '/' && (b == '/' || b == '*'));
    joins = joins || (a == '*' && b == '/');
    joins = joins || (a == '-' && b == '>');
    joins = joins || (a == '<' && (b == ':' || b == '%')) || ((a == ':' || a == '%') && b == '>') || (a == '%' && b == ':'); // digraphs (#5937)
    joins = joins || (b == '=' && assign_a);
    joins = joins || (a == b && double_a);
#if BUSTER_WF_CXX
    joins = joins || (a == ':' && b == ':') || ((a == '.' || a == '>') && b == '*') || (a == '=' && b == '>');
#endif
    return joins;
}

// Reverses the bytes in [a, b).
static void wf_spl_reverse(uint8_t* src, uint64_t a, uint64_t b)
{
    while (a + 1u < b)
    {
        const uint8_t t = src[a];
        src[a] = src[b - 1u];
        src[b - 1u] = t;
        a += 1u;
        b -= 1u;
    }
}

// A literal read through its splices: end is the position after its closing quote and any splices there, or the
// newline that ends its line while it is open; last is its last byte. cut: a splice stands inside an escape (#5775),
// between its backslash and the character it escapes (`\\` LF `n`), where a reader that pairs raw bytes takes the
// splice's backslash for that character, or before one of its digits (`\1\` LF `2`); or a splice has blanks before its
// newline, which the literal's readers would keep.
typedef struct
{
    uint64_t end;
    uint64_t last;
    bool cut;
    bool open;
} WfSplLiteral;

// Reads the character constant or string literal whose quote is at p.
BUSTER_WF_PRESERVE_FE_COLD
static WfSplLiteral wf_spl_literal(const uint8_t* src, uint64_t p, uint64_t len)
{
    const uint8_t quote = src[p];
    WfSplLiteral lit = { .end = wf_spl_skip(src, p + 1u, len), .last = p, .cut = false, .open = true };
    // The digits the last escape may still take, and whether they are octal.
    uint32_t digits = 0u;
    bool octal = false;
    while (lit.open && lit.end < len && src[lit.end] != '\n')
    {
        const uint8_t ch = src[lit.end];
        const bool digit = digits != 0u && (octal ? (ch >= '0' && ch <= '7') : wf_hex_lut[ch] != 0u);
        lit.cut = lit.cut || (digit && lit.end != lit.last + 1u) || wf_spl_has_blank(src, lit.last + 1u, lit.end);
        digits = digit ? digits - 1u : 0u;
        lit.last = lit.end;
        lit.end = wf_spl_skip(src, lit.end + 1u, len);
        if (ch == '\\' && lit.end < len && src[lit.end] != '\n')
        {
            lit.cut = lit.cut || lit.end != lit.last + 1u;
            lit.last = lit.end;
            const uint8_t e = src[lit.last];
            octal = e >= '0' && e <= '7';
            digits = octal ? 2u : (e == 'x' ? UINT32_MAX : (e == 'u' ? 4u : (e == 'U' ? 8u : 0u)));
            lit.end = wf_spl_skip(src, lit.end + 1u, len);
        }
        else if (ch == quote)
        {
            lit.open = false;
        }
    }
#if BUSTER_WF_CXX
    // A suffix is part of the literal: the word behind it, read over its splices.
    if (!lit.open && lit.end < len && (wf_spl_cls[src[lit.end]] & BUSTER_WF_SPL_WORD) != 0u)
    {
        uint8_t word[16] = { 0 };
        uint32_t n = 0u;
        uint64_t last = lit.last;
        uint64_t p = lit.end;
        bool cut = lit.end != lit.last + 1u;
        while (p < len && (wf_spl_cls[src[p]] & BUSTER_WF_SPL_WORD) != 0u)
        {
            word[n < 15u ? n : 15u] = src[p];
            n += 1u;
            cut = cut || (n > 1u && p != last + 1u);
            last = p;
            p = wf_spl_skip(src, p + 1u, len);
        }
        if (cxx_literal_suffix(word, 0u, n < 15u ? n : 15u, quote == '"') != 0u)
        {
            lit.cut = lit.cut || cut;
            lit.last = last;
            lit.end = p;
        }
    }
#endif
    return lit;
}

// Whether src[at] goes on a pp-number that starts before it (at or after floor). What a number holds may stand in front
// of one too (`a.5`), so without C23 digit separators the text is read from behind the last byte a number can't hold.
// In C23 mode, when an apostrophe or splice immediately precedes that run (`' '1'L"b"` vs `' 1'L"b"`), scanning forward
// from the logical line start avoids crossing into a preceding character constant or comment.
BUSTER_WF_COLD_END
static bool wf_num_covers_cold(const uint8_t* src, uint64_t floor, uint64_t at, bool digit_seps)
{
    uint64_t p = at;
    bool more = true;
    while (more && p > floor)
    {
        const uint8_t c = src[p - 1u];
        const uint8_t before = p >= floor + 2u ? (uint8_t)(src[p - 2u] | 0x20u) : 0u;
        more = wf_ident_char_lut[c] != 0u || c == '.' ||
               (wf_num_is_sign(c) && (before == 'e' || before == 'p'));
        p -= more ? 1u : 0u;
    }
    bool covers = false;
    const uint64_t before_p = digit_seps ? wf_spl_skip_back(src, p, floor) : p;
    const bool need_line_scan = digit_seps && (before_p < p || (before_p > floor && src[before_p - 1u] == '\''));
    if (!need_line_scan)
    {
        while (p < at && !covers)
        {
            if (wf_num_digit(src[p]) || (src[p] == '.' && wf_num_digit(src[p + 1u])))
            {
                p = wf_num_end(src, p + 1u, digit_seps);
                covers = p > at;
            }
            else if (src[p] == '.')
            {
                p += src[p + 1u] == '.' && src[p + 2u] == '.' ? 3u : 1u;
            }
            else
            {
                // A name, or a sign.
                p += 1u;
                while (p < at && wf_ident_char_lut[src[p - 1u]] != 0u && wf_ident_char_lut[src[p]] != 0u)
                {
                    p += 1u;
                }
            }
        }
    }
    else
    {
        uint64_t line = p;
        while (line > floor && !(src[line - 1u] == '\n' && !wf_newline_escaped(src, floor, line)))
        {
            line -= 1u;
        }
        // If a multi-line block comment closes on this line before p (with no '/*' before it on this line),
        // start from the logical line that opened that comment so quotes inside it do not desync the scan.
        uint64_t first_close = p;
        bool saw_open = false;
        for (uint64_t s = line; s + 1u < p && !saw_open && first_close == p; s += 1u)
        {
            if (src[s] == '/' && src[s + 1u] == '*')
            {
                saw_open = true;
            }
            else if (src[s] == '*' && src[s + 1u] == '/')
            {
                first_close = s;
            }
        }
        if (!saw_open && first_close < p && line > floor)
        {
            uint64_t back = line;
            bool found_open = false;
            while (back > floor + 1u && !found_open)
            {
                back -= 1u;
                found_open = src[back - 1u] == '/' && src[back] == '*';
            }
            if (found_open)
            {
                line = back - 1u;
                while (line > floor && !(src[line - 1u] == '\n' && !wf_newline_escaped(src, floor, line)))
                {
                    line -= 1u;
                }
            }
        }
        uint64_t q = line;
        while (q < at && !covers)
        {
            q = wf_spl_skip(src, q, at + 1u);
            if (q >= at)
            {
                break;
            }
            const uint8_t c = src[q];
            const uint64_t n = wf_spl_skip(src, q + 1u, at + 1u);
            const uint8_t c1 = n < at ? src[n] : 0u;
            if (c == '/' && c1 == '*')
            {
                q = wf_spl_skip(src, n + 1u, at + 1u);
                while (q < at)
                {
                    const uint64_t nq = wf_spl_skip(src, q + 1u, at + 1u);
                    if (src[q] == '*' && nq < at && src[nq] == '/')
                    {
                        q = wf_spl_skip(src, nq + 1u, at + 1u);
                        break;
                    }
                    q = nq;
                }
            }
            else if (c == '/' && c1 == '/')
            {
                q = n + 1u;
                while (q < at && !(src[q] == '\n' && !wf_newline_escaped(src, floor, q + 1u)))
                {
                    q += 1u;
                }
                q += q < at ? 1u : 0u;
            }
            else if (c == '"' || c == '\'')
            {
                q = wf_spl_literal(src, q, at + 1u).end;
            }
            else if (wf_num_digit(c) || (c == '.' && wf_num_digit(c1)))
            {
                uint8_t prev = c;
                q = n;
                bool more_n = true;
                while (more_n && q <= at)
                {
                    const uint8_t d = src[q];
                    const uint64_t next_q = wf_spl_skip(src, q + 1u, at + 2u);
                    if (d == '\'' && wf_num_is_digit_sep_next(src[next_q]))
                    {
                        prev = src[next_q];
                        q = wf_spl_skip(src, next_q + 1u, at + 2u);
                    }
                    else if (wf_ident_char_lut[d] != 0u || d == '.' ||
                             (wf_num_is_sign(d) && ((prev | 32u) == 'e' || (prev | 32u) == 'p')))
                    {
                        prev = d;
                        q = next_q;
                    }
                    else
                    {
                        more_n = false;
                    }
                }
                covers = q > at;
            }
            else if (wf_ident_char_lut[c] != 0u)
            {
                q = n;
                while (q < at && wf_ident_char_lut[src[q]] != 0u)
                {
                    q = wf_spl_skip(src, q + 1u, at + 1u);
                }
            }
            else if (c == '.')
            {
                const uint64_t n2 = n < at ? wf_spl_skip(src, n + 1u, at + 1u) : at;
                q = (c1 == '.' && n2 < at && src[n2] == '.') ? wf_spl_skip(src, n2 + 1u, at + 1u) : n;
            }
            else
            {
                q = n;
            }
        }
    }
    return covers;
}

// A block comment's end when a splice cuts its `*/` (#5969, #6654). '*', '\n' and '\r' all satisfy (b & 0xd8) == 0x08,
// so a scan that looks for a slash behind any of them costs the exact same two vector ops. Only a hit whose byte before
// the slash is not '*' comes to wf_comment_spliced_close_cold.
static inline __attribute__((always_inline)) __mmask64 wf_star_or_newline(__m512i v)
{
    return _mm512_cmpeq_epi8_mask(_mm512_and_si512(v, _mm512_set1_epi8((char)0xd8)), _mm512_set1_epi8(0x08));
}

// Whether only splices stand between the slash and a star of the comment whose text starts at `from`: the star's
// position, or 0.
BUSTER_WF_PRESERVE_FE_COLD
static uint64_t wf_comment_spliced_star_cold(const uint8_t* src, uint64_t from, uint64_t slash)
{
    const uint64_t p = wf_spl_skip_back(src, slash, from);
    return p != slash && p > from && src[p - 1u] == '*' ? p - 1u : 0u;
}

static bool wf_spl_compact(WfEngine* eng, uint64_t ps, uint64_t pe, bool front, bool* io_writable);

// Closes the comment there, if it does close: moves the splices behind the `*/` in place, so that every later reader
// finds the pair, and returns the position behind it, or 0.
BUSTER_WF_PRESERVE_FE_COLD
static uint64_t wf_comment_spliced_close_cold(WfEngine* eng, uint64_t from, uint64_t slash)
{
    if (BUSTER_UNLIKELY(slash > from && wf_cr_unchecked(eng, eng->src[slash - 1u] == '\r', slash)))
    {
        wf_on_cr_cold(eng, slash - 1u);
    }
    uint64_t result = 0u;
    if (slash > from && eng->src[slash - 1u] == '\n')
    {
        const uint64_t star = wf_comment_spliced_star_cold(eng->src, from, slash);
        bool writable = false;
        if (star != 0u)
        {
            (void)wf_spl_compact(eng, star, slash + 1u, false, &writable);
            result = star + 2u;
        }
    }
    return result;
}

// Joins a comment opener that a splice cuts on a directive's line, whose readers look for the pair: moves the splices
// between the slash and the star or second slash behind it. Returns whether there was one.
BUSTER_WF_PRESERVE_FE_COLD
static bool wf_comment_spliced_open_cold(WfEngine* eng, uint64_t slash, uint64_t len)
{
    if (BUSTER_UNLIKELY(slash + 1u < len && eng->src[slash + 1u] == '\\'))
    {
        uint64_t k = slash + 2u;
        while (k < len && wf_nl_tail_lut[eng->src[k]] != 0u && eng->src[k] != '\\')
        {
            k += 1u;
        }
        if (k < len && wf_cr_unchecked(eng, eng->src[k] == '\r', k + 1u))
        {
            wf_on_cr_cold(eng, k);
        }
    }
    const uint64_t p = wf_spl_skip(eng->src, slash + 1u, len);
    const bool opens = p != slash + 1u && p < len && (eng->src[p] == '*' || eng->src[p] == '/');
    bool writable = false;
    return opens && wf_spl_compact(eng, slash, p + 1u, false, &writable);
}

// The splices with blanks before their newline (#5980) on the logical line from the backslash at `at`: moves the blanks to
// the line's end in place, where they part no tokens, so that every reader finds a backslash right before its newline.
// The line keeps its length and the order of its newlines and tokens.
BUSTER_WF_PRESERVE_TAIL_COLD
static bool wf_blank_splices_move_cold(WfEngine* eng, uint64_t at)
{
    wf_cr_check_line_cold(eng, at);
    uint8_t* const src = eng->src;
    const uint64_t len = (uint64_t)eng->cur_src_end;
    const bool writable = wf_src_make_writable_cold(eng, at);
    uint64_t r = at;
    uint64_t w = at;
    while (writable && r < len && src[r] != '\n')
    {
        const uint32_t k = wf_spl_len(src, r, len);
        if (k != 0u)
        {
            const bool cr = src[r + k - 2u] == '\r';
            src[w] = '\\';
            src[w + 1u] = cr ? '\r' : '\n';
            src[w + 2u] = cr ? '\n' : src[w + 2u];
            w += cr ? 3u : 2u;
            r += k;
        }
        else
        {
            src[w] = src[r];
            w += 1u;
            r += 1u;
        }
    }
    if (writable)
    {
        const bool cr = r < len && w > at && src[w - 1u] == '\r';
        w -= cr ? 1u : 0u;
        memset(src + w, ' ', r - (cr ? 1u : 0u) - w);
        if (cr)
        {
            src[r - 1u] = '\r';
        }
    }
    return writable;
}

// The physical line that starts at `line`, behind a newline that may be escaped: where it starts once its splice has no
// blanks, or 0 if the newline isn't escaped, or if the blanks can't be moved.
BUSTER_WF_PRESERVE_TAIL_COLD
static uint64_t wf_blank_splice_cold(WfEngine* eng, uint64_t line)
{
    const uint8_t* const src = eng->src;
    uint64_t result = 0u;
    if (src[line - 1u] == '\n' && wf_newline_escaped(src, eng->cur_src_start, line))
    {
        uint64_t at = line - (src[line - 2u] == '\r' ? 3u : 2u);
        const bool blank = src[at] != '\\';
        while (src[at] != '\\')
        {
            at -= 1u;
        }
        const bool moved = !blank || wf_blank_splices_move_cold(eng, at);
        result = moved ? at + (src[at + 1u] == '\r' ? 3u : 2u) : 0u;
    }
    return result;
}

static inline __attribute__((always_inline)) uint64_t wf_escaped_mask_fast(uint64_t bs, uint64_t* io_prev_esc)
{
    const uint64_t prev_esc = *io_prev_esc;
    const uint64_t bs_no_esc = bs & ~prev_esc;
    const uint64_t starts = bs_no_esc & ~(bs_no_esc << 1);
    const uint64_t even_starts = starts & UINT64_C(0x5555555555555555);
    const uint64_t odd_starts = starts & UINT64_C(0xAAAAAAAAAAAAAAAA);
    const uint64_t even_carries = bs_no_esc + even_starts;
    const uint64_t odd_carries = bs_no_esc + odd_starts;
    const uint64_t even_end = even_carries & ~bs_no_esc;
    const uint64_t odd_end = odd_carries & ~bs_no_esc;
    const uint64_t odd_len_end = (even_end & UINT64_C(0xAAAAAAAAAAAAAAAA)) |
                                 (odd_end & UINT64_C(0x5555555555555555));
    *io_prev_esc = (uint64_t)(odd_carries < bs_no_esc);
    return odd_len_end | prev_esc;
}

// The end of the literal on a directive's line whose quote is at p, once its splices have no blanks (#5980).
BUSTER_WF_PRESERVE_TAIL_COLD
static uint64_t wf_directive_literal_cold(WfEngine* eng, uint64_t p, uint64_t len)
{
    const uint8_t* const src = eng->src;
    uint64_t end = wf_spl_literal(src, p, len).end;
    bool blank = false;
    for (uint64_t q = p; q < end && !blank; q += 1u)
    {
        const uint32_t k = wf_spl_len(src, q, len);
        blank = k > 3u || (k == 3u && src[q + 1u] != '\r');
        if (blank)
        {
            (void)wf_blank_splices_move_cold(eng, q);
            end = wf_spl_literal(src, p, len).end;
        }
    }
    return end;
}

// The text is checked for lone carriage returns BUSTER_WF_CR_AHEAD bytes behind a directive's start (wf_handle_directive, and the loop over
// skipped groups), so only the way on along the line asks for more.
static inline __attribute__((always_inline)) uint64_t wf_warp_directive_text(WfEngine* eng, uint64_t pos, uint64_t len)
{
    const uint8_t* const src = eng->src;
    const __m512i vnl = _mm512_set1_epi8('\n');
    const __m512i vbs = _mm512_set1_epi8('\\');
    const __m512i vsl = _mm512_set1_epi8('/');
    const __m512i vdq = _mm512_set1_epi8('"');
    const __m512i vsq = _mm512_set1_epi8('\'');
    const __m512i vst = _mm512_set1_epi8('*');
    const __m512i vcr = _mm512_set1_epi8('\r');
    uint64_t safe_floor = pos;
    const uint64_t start_pos = pos;
    uint64_t result = len;
    while (pos < len)
    {
        const __m512i v = _mm512_loadu_si512((const void*)(src + pos));
        const uint64_t m_nl = (uint64_t)_mm512_cmpeq_epi8_mask(v, vnl);
        const uint64_t m_bs = (uint64_t)_mm512_cmpeq_epi8_mask(v, vbs);
        const uint64_t m_sl = (uint64_t)_mm512_cmpeq_epi8_mask(v, vsl);
        const uint64_t m_cr_raw = (uint64_t)_mm512_cmpeq_epi8_mask(v, vcr);
        if (BUSTER_UNLIKELY(m_cr_raw != 0u && eng->cur_cr_end == 0u))
        {
            wf_on_cr_cold(eng, pos);
            pos = start_pos;
            continue;
        }
        // Fast path 1: newline strictly before any '\' or '/' (quotes still stop at unescaped '\n').
        if (BUSTER_LIKELY(m_nl != 0u && (((m_bs | m_sl) & (_blsi_u64(m_nl) - 1u)) == 0u)))
        {
            const uint64_t ep = pos + (uint64_t)__builtin_ctzll(m_nl) + 1u;
            result = ep < len ? ep : len;
            break;
        }
        const uint64_t m_q = (uint64_t)_mm512_cmpeq_epi8_mask(v, vdq) |
                             (uint64_t)_mm512_cmpeq_epi8_mask(v, vsq);
        const uint64_t m_cr = (uint64_t)_mm512_cmpeq_epi8_mask(v, vcr);
        const uint64_t m_st = (uint64_t)_mm512_cmpeq_epi8_mask(v, vst);
        // Only '/' starting /* or // (or at lane 63), or before a splice, is a comment stop; ignore bare division '/'.
        const uint64_t m_cmt = m_sl & (((m_st | m_sl | m_bs) >> 1) | (UINT64_C(1) << 63));
        const uint64_t m_bad = m_q | m_cmt | m_cr;
        // Fast path 2: multi-line #define with \\\n splices and no quotes/comments/\r before the unspliced '\n'.
        const uint64_t unspliced_nl = m_nl & ~(m_bs << 1);
        if (BUSTER_LIKELY(m_bad == 0u))
        {
            if (unspliced_nl != 0u)
            {
                const uint64_t ep = pos + (uint64_t)__builtin_ctzll(unspliced_nl) + 1u;
                result = ep < len ? ep : len;
                break;
            }
            // Keep a trailing '\' at lane 63 for the next iteration so \\\n across chunks is exact.
            pos = wf_cr_checked_at(eng, pos + 64u - (m_bs >> 63));
            continue;
        }
        if (unspliced_nl != 0u && _blsi_u64(unspliced_nl) < _blsi_u64(m_bad))
        {
            const uint64_t ep = pos + (uint64_t)__builtin_ctzll(unspliced_nl) + 1u;
            result = ep < len ? ep : len;
            break;
        }
        const uint64_t ev = m_nl | m_bs | m_cmt | m_q;
        if (ev == 0u)
        {
            pos = wf_cr_checked_at(eng, pos + 64u);
            continue;
        }
        const uint64_t p = pos + (uint64_t)__builtin_ctzll(ev);
        if (p >= len)
        {
            break;
        }
        const uint8_t c = src[p];
        if (c == '\n')
        {
            result = p + 1u < len ? p + 1u : len;
            break;
        }
        if (c == '\\')
        {
            if (p + 1u < len && src[p + 1u] == '\n')
            {
                pos = p + 2u;
            }
            else if (p + 2u < len && src[p + 1u] == '\r' && src[p + 2u] == '\n')
            {
                pos = p + 3u;
            }
            else
            {
                pos = p + 1u;
            }
            pos = wf_cr_checked_at(eng, pos);
            continue;
        }
        if (c == '/')
        {
            if (BUSTER_UNLIKELY(src[p + 1u] == '\\') && wf_comment_spliced_open_cold(eng, p, len))
            {
                pos = p;
                continue;
            }
            if (p + 1u < len && src[p + 1u] == '*')
            {
                uint64_t q = p + 2u;
                bool closed = false;
                while (!closed && q + 128u <= len)
                {
                    const uint8_t* const b = src + q;
                    const __m512i v0 = _mm512_loadu_si512(b);
                    const __m512i v1 = _mm512_loadu_si512(b + 64u);
                    if (BUSTER_UNLIKELY(wf_cr_unchecked(eng, _mm512_cmpeq_epi8_mask(v0, vcr) | _mm512_cmpeq_epi8_mask(v1, vcr), q + 128u)))
                    {
                        wf_on_cr_cold(eng, q);
                        continue;
                    }
                    const __mmask64 s0 = wf_star_or_newline(v0);
                    const __mmask64 s1 = wf_star_or_newline(v1);
                    const uint64_t lo = _mm512_mask_cmpeq_epi8_mask(s0, _mm512_loadu_si512(b + 1u), vsl);
                    const uint64_t hi = _mm512_mask_cmpeq_epi8_mask(s1, _mm512_loadu_si512(b + 65u), vsl);
                    if ((lo | hi) != 0u)
                    {
                        const uint32_t off = lo != 0u ? (uint32_t)_tzcnt_u64(lo) : 64u + (uint32_t)_tzcnt_u64(hi);
                        const uint64_t slash = q + (uint64_t)off + 1u;
                        const uint64_t ep = BUSTER_LIKELY(src[slash - 1u] == '*') ? slash + 1u : wf_comment_spliced_close_cold(eng, p + 2u, slash);
                        closed = ep != 0u;
                        pos = ep < len ? ep : len;
                        q = slash + 1u;
                    }
                    else
                    {
                        q += 128u;
                    }
                }
                while (!closed && q < len)
                {
                    const __m512i cv = _mm512_loadu_si512((const void*)(src + q));
                    if (BUSTER_UNLIKELY(wf_cr_unchecked(eng, _mm512_cmpeq_epi8_mask(cv, vcr), q + 64u)))
                    {
                        wf_on_cr_cold(eng, q);
                        continue;
                    }
                    const uint64_t ms = (uint64_t)wf_star_or_newline(cv);
                    const uint64_t ml = (uint64_t)_mm512_cmpeq_epi8_mask(cv, vsl);
                    const uint64_t endm = ms & ((ml >> 1) | ((uint64_t)(q + 64u < len && src[q + 64u] == '/') << 63));
                    if (endm != 0u)
                    {
                        const uint64_t slash = q + (uint64_t)__builtin_ctzll(endm) + 1u;
                        const uint64_t ep = BUSTER_LIKELY(src[slash - 1u] == '*') ? slash + 1u : wf_comment_spliced_close_cold(eng, p + 2u, slash);
                        closed = ep != 0u;
                        pos = ep < len ? ep : len;
                        q = slash + 1u;
                    }
                    else
                    {
                        q += 64u;
                    }
                }
                if (!closed)
                {
                    wf_fail_cold(eng, "unterminated comment");
                    break;
                }
                safe_floor = pos;
                continue;
            }
            if (p + 1u < len && src[p + 1u] == '/')
            {
                // Single-line comment on directive line: scan to un-spliced newline.
                uint64_t q = p + 2u;
                while (q < len)
                {
                    const __m512i cv = _mm512_loadu_si512((const void*)(src + q));
                    if (BUSTER_UNLIKELY(wf_cr_unchecked(eng, _mm512_cmpeq_epi8_mask(cv, vcr), q + 64u)))
                    {
                        wf_on_cr_cold(eng, q);
                        continue;
                    }
                    const uint64_t cnl = (uint64_t)_mm512_cmpeq_epi8_mask(cv, vnl);
                    if (cnl != 0u)
                    {
                        const uint64_t line = q + (uint64_t)__builtin_ctzll(cnl) + 1u;
                        q = line <= len && wf_newline_maybe_escaped(src, line) ? wf_blank_splice_cold(eng, line) : 0u;
                        if (q == 0u)
                        {
                            result = line < len ? line : len;
                            break;
                        }
                        continue;
                    }
                    q += 64u;
                }
                break;
            }
            pos = wf_cr_checked_at(eng, p + 1u);
            safe_floor = pos;
            continue;
        }
        if (c == '\'' && wf_pp_digit_seps_enabled(eng) && wf_pp_is_c23_sep_at_cold(src, safe_floor, p, len))
        {
            pos = p + 1u;
            continue;
        }
        // String or char literal on directive line (vectorized 64B scan; stop at unescaped quote or '\n'):
        {
            const __m512i vqc = (c == '"') ? vdq : vsq;
            uint64_t q = p + 1u;
            uint64_t prev_esc = 0u;
            while (q < len)
            {
                const __m512i qv = _mm512_loadu_si512((const void*)(src + q));
                const uint64_t qm = (uint64_t)_mm512_cmpeq_epi8_mask(qv, vqc);
                const uint64_t qnl = (uint64_t)_mm512_cmpeq_epi8_mask(qv, vnl);
                const uint64_t qbs = (uint64_t)_mm512_cmpeq_epi8_mask(qv, vbs);
                const uint64_t qcr = (uint64_t)_mm512_cmpeq_epi8_mask(qv, vcr);
                if (BUSTER_UNLIKELY(wf_cr_unchecked(eng, qcr, q + 64u)))
                {
                    wf_on_cr_cold(eng, q);
                    continue;
                }
                if (BUSTER_UNLIKELY(qcr != 0u && qbs != 0u))
                {
                    // Rare CRLF line splice inside directive string: read it again through its splices.
                    q = wf_directive_literal_cold(eng, p, len);
                    break;
                }
                uint64_t stop;
                if (BUSTER_LIKELY((qbs | prev_esc) == 0u))
                {
                    stop = qm | qnl;
                }
                else
                {
                    const uint64_t esc = wf_escaped_mask_fast(qbs, &prev_esc);
                    stop = (qm | qnl) & ~esc;
                }
                if (stop != 0u)
                {
                    const uint32_t sb = (uint32_t)__builtin_ctzll(stop);
                    const uint64_t sp = q + (uint64_t)sb;
                    if (sp >= len)
                    {
                        q = len;
                        break;
                    }
                    // A newline ends the line unless it is spliced behind an escape's backslash (`\\` LF, #5775) or
                    // behind blanks (#5894): the literal is read again through its splices.
                    q = BUSTER_LIKELY(src[sp] == c) ? (sp + 1u) : wf_directive_literal_cold(eng, p, len);
                    break;
                }
                q += 64u;
            }
            pos = q < len ? q : len;
            safe_floor = pos;
        }
    }
    return result;
}

// The end of the directive's logical line, whose text goes on at pos.
BUSTER_WF_WARM_FE
static uint64_t wf_warp_directive_line(WfEngine* eng, uint64_t pos, uint64_t len)
{
    uint64_t result = pos;
    bool more = true;
    while (more)
    {
        result = wf_warp_directive_text(eng, pos, len);
        // A file that is one `#` has no two bytes before its end.
        pos = BUSTER_UNLIKELY(result >= 2u && wf_newline_maybe_escaped(eng->src, result)) ? wf_cr_checked_at(eng, wf_blank_splice_cold(eng, result)) : 0u;
        more = pos != 0u && pos < len;
    }
    return result;
}

// Single-pass >64B directive-line end scanner + ws/comment tail prover (#5490 M2):
// avoids scanning long trailing /* ... */ comments twice (once in wf_warp_directive_line and once in wf_pp_tail_is_ws_or_comment).
BUSTER_WF_WARM_FE
static uint64_t wf_warp_directive_line_tail(WfEngine* eng, uint64_t pos, uint64_t len, bool* out_tail_ok)
{
    const uint8_t* const src = eng->src;
    const __m512i vsp = _mm512_set1_epi8(' ');
    const __m512i vtb = _mm512_set1_epi8('\t');
    const __m512i vcr = _mm512_set1_epi8('\r');
    const __m512i vsl = _mm512_set1_epi8('/');
    uint64_t p = pos;
    uint64_t result = len;
    bool tail_ok = true;

    while (p < len)
    {
        const __m512i wv = _mm512_loadu_si512((const void*)(src + p));
        const uint64_t m_cr = (uint64_t)_mm512_cmpeq_epi8_mask(wv, vcr);
        if (BUSTER_UNLIKELY(wf_cr_unchecked(eng, m_cr, p + 64u)))
        {
            wf_on_cr_cold(eng, p);
            continue;
        }
        const uint64_t non_ws = ~(uint64_t)(_mm512_cmpeq_epi8_mask(wv, vsp) |
                                            _mm512_cmpeq_epi8_mask(wv, vtb) |
                                            m_cr);
        if (non_ws == 0u)
        {
            p += 64u;
            continue;
        }
        p += (uint64_t)__builtin_ctzll(non_ws);
        if (p >= len)
        {
            result = len;
            break;
        }
        const uint8_t c = src[p];
        if (c == '\n')
        {
            result = p + 1u < len ? p + 1u : len;
            break;
        }
        if (c == '/' && p + 1u < len)
        {
            if (src[p + 1u] == '*')
            {
                uint64_t q = p + 2u;
                bool closed = false;
                while (!closed && q + 1u < len)
                {
                    const uint64_t rem = (len - 1u) - q;
                    const uint64_t valid = rem >= 64u ? ~UINT64_C(0) : ((UINT64_C(1) << rem) - 1u);
                    const __m512i cv = _mm512_loadu_si512((const void*)(src + q));
                    if (BUSTER_UNLIKELY(wf_cr_unchecked(eng, _mm512_cmpeq_epi8_mask(cv, vcr) & valid, q + 64u)))
                    {
                        wf_on_cr_cold(eng, q);
                        continue;
                    }
                    const uint64_t ms = (uint64_t)wf_star_or_newline(cv) & valid;
                    uint64_t step = 64u;
                    if (ms != 0u)
                    {
                        const uint64_t ml = (uint64_t)_mm512_cmpeq_epi8_mask(cv, vsl);
                        const uint64_t endm = ms & ((ml >> 1) | ((uint64_t)(q + 64u < len && src[q + 64u] == '/') << 63));
                        if (endm != 0u)
                        {
                            const uint64_t slash = q + (uint64_t)__builtin_ctzll(endm) + 1u;
                            const uint64_t ep = BUSTER_LIKELY(src[slash - 1u] == '*') ? slash + 1u : wf_comment_spliced_close_cold(eng, p + 2u, slash);
                            closed = ep != 0u;
                            p = !closed ? p : (ep < len ? ep : len);
                            step = slash + 1u - q;
                        }
                    }
                    q += step;
                }
                if (!closed)
                {
                    wf_fail_cold(eng, "unterminated comment");
                    tail_ok = false;
                    result = len;
                    break;
                }
                continue;
            }
            if (src[p + 1u] == '/')
            {
                result = wf_warp_directive_line(eng, p, len);
                break;
            }
        }
        tail_ok = false;
        result = wf_warp_directive_line(eng, p, len);
        break;
    }
    *out_tail_ok = tail_ok;
    return result;
}

static inline __attribute__((always_inline)) uint64_t wf_pp_skip_ws(const uint8_t* src, uint64_t p, uint64_t end)
{
    while (p < end)
    {
        while (p < end && (src[p] == ' ' || src[p] == '\t'))
        {
            p += 1u;
        }
        if (p >= end)
        {
            break;
        }
        const uint8_t c = src[p];
        if (c == '\r' || c == '\n')
        {
            p += 1u;
            continue;
        }
        if (c == '\\' && p + 1u < end &&
            (src[p + 1u] == '\n' || (src[p + 1u] == '\r' && p + 2u < end && src[p + 2u] == '\n')))
        {
            p += (src[p + 1u] == '\r') ? 3u : 2u;
            continue;
        }
        if (c == '/' && p + 1u < end)
        {
            if (src[p + 1u] == '*')
            {
                p += 2u;
                while (p + 1u < end && !(src[p] == '*' && src[p + 1u] == '/'))
                {
                    p += 1u;
                }
                p = (p + 1u < end) ? (p + 2u) : end;
                continue;
            }
            if (src[p + 1u] == '/')
            {
                p = end;
                break;
            }
        }
        break;
    }
    return p;
}

static bool wf_try_eval_if_flat(WfEngine* eng, const uint8_t* s, uint32_t n, bool* out_true);

BUSTER_WF_WARM_FE
static uint64_t wf_skip_dir_line_end_fast(WfEngine* eng, uint64_t p, uint64_t len)
{
    const uint8_t* const src = eng->src;
    uint64_t result;
    bool done = false;
    if (BUSTER_LIKELY(p < len && src[p] == '\n'))
    {
        result = p + 1u;
    }
    else
    {
        const __m512i v = _mm512_loadu_si512((const void*)(src + p));
        const uint64_t m_nl = (uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('\n'));
        const __mmask64 m_bs = _mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('\\'));
        if (BUSTER_LIKELY(wf_newline_before_backslash(m_nl, (uint64_t)m_bs | wf_lone_returns(eng, v))))
        {
            const uint64_t nl_off = (uint64_t)__builtin_ctzll(m_nl);
            const uint64_t before = (m_nl & (0u - m_nl)) - 1u;
            const uint64_t m_sl = (uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('/')) & before;
            if (m_sl == 0u)
            {
                result = (p + nl_off + 1u < len) ? (p + nl_off + 1u) : len;
                done = true;
            }
            else
            {
                const uint64_t m_st = (uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('*')) & before;
                const uint64_t op = m_sl & (m_st >> 1);
                const uint64_t cl = (m_st << 1) & m_sl;
                const uint64_t lc = m_sl & (m_sl >> 1);
                if (op == 0u || (lc != 0u && (lc & (0u - lc)) < (op & (0u - op))) ||
                    ((64u - _lzcnt_u64(cl)) >= (64u - _lzcnt_u64(op)) + 3u && (op & (cl | (cl >> 2))) == 0u))
                {
                    result = (p + nl_off + 1u < len) ? (p + nl_off + 1u) : len;
                    done = true;
                }
            }
        }
        if (!done)
        {
            result = wf_warp_directive_line(eng, p, len);
        }
    }
    return result;
}

// Moves every splice in [ps, pe) to the range's end, or to its front when `front`, keeping the other bytes in order;
// blanks inside the splices stay in the first one moved, so that they part no tokens. Returns whether it moved any. The first move of a rewrite makes
// a read-only mapped source writable (MAP_PRIVATE: the page is copied); if that fails, so has the compile, and nothing moves.
static bool wf_spl_compact(WfEngine* eng, uint64_t ps, uint64_t pe, bool front, bool* io_writable)
{
    uint8_t* const src = eng->src;
    const uint64_t len = (uint64_t)eng->cur_src_end;
    uint64_t r = ps;
    uint32_t found = 0u;
    while (r < pe && found == 0u)
    {
        found = wf_spl_len(src, r, len);
        r += 1u;
    }
    if (found != 0u && !*io_writable)
    {
        *io_writable = wf_src_make_writable_cold(eng, ps);
        found = *io_writable ? found : 0u;
    }
    if (found != 0u)
    {
        uint64_t w = ps;
        uint32_t lf = 0u;
        uint32_t crlf = 0u;
        uint32_t blanks = 0u;
        r = ps;
        while (r < pe)
        {
            const uint32_t k = wf_spl_len(src, r, len);
            if (k == 0u)
            {
                src[w] = src[r];
                w += 1u;
                r += 1u;
            }
            else
            {
                const bool cr = src[r + k - 2u] == '\r';
                lf += cr ? 0u : 1u;
                crlf += cr ? 1u : 0u;
                blanks += k - (cr ? 3u : 2u);
                r += k;
            }
        }
        for (uint32_t i = 0u; i < lf + crlf; i += 1u)
        {
            const uint32_t gap = i == 0u ? blanks : 0u;
            src[w] = '\\';
            memset(src + w + 1u, ' ', gap);
            w += 1u + gap;
            if (i >= lf)
            {
                src[w] = '\r';
                w += 1u;
            }
            src[w] = '\n';
            w += 1u;
        }
        if (front)
        {
            // Rotate the splices to the front: reverse the range, then each part back.
            const uint64_t text_end = pe - 2u * lf - 3u * crlf - blanks;
            wf_spl_reverse(src, ps, pe);
            wf_spl_reverse(src, ps, ps + (pe - text_end));
            wf_spl_reverse(src, ps + (pe - text_end), pe);
        }
    }
    return found != 0u;
}

// Skips what phases 2 and 3 leave between a directive's '#' and its name: horizontal whitespace (including form feed
// and vertical tab), splices and block comments (whose newlines phase 3 replaces with a space). Stops at a name, a
// line comment's '/', a newline or the end; *out_unclosed says whether it stopped at EOF inside a block comment.
// Scalar: it runs only where a directive has one of those rare bytes after its '#' (#5308).
BUSTER_WF_PRESERVE_FE_COLD
static uint64_t wf_skip_hash_gap_cold(const uint8_t* src, uint64_t p, uint64_t len, bool* out_unclosed)
{
    bool done = false;
    bool unclosed = false;
    uint64_t result = p;
    while (!done)
    {
        p = wf_spl_skip(src, p, len);
        if (p >= len)
        {
            done = true;
        }
        else
        {
            const uint8_t c = src[p];
            if (c == ' ' || c == '\t' || c == '\v' || c == '\f' || c == '\0')
            {
                p += 1u;
            }
            else if (c == '/')
            {
                const uint64_t q = wf_spl_skip(src, p + 1u, len);
                if (q < len && src[q] == '*')
                {
                    uint64_t r = q + 1u;
                    bool closed = false;
                    while (!closed && r < len)
                    {
                        r = wf_spl_skip(src, r, len);
                        if (r < len && src[r] == '*')
                        {
                            const uint64_t s = wf_spl_skip(src, r + 1u, len);
                            if (s < len && src[s] == '/')
                            {
                                p = s + 1u;
                                closed = true;
                            }
                            else
                            {
                                r = s;
                            }
                        }
                        else if (r < len)
                        {
                            r += 1u;
                        }
                    }
                    if (!closed)
                    {
                        p = len;
                        done = true;
                        unclosed = true;
                    }
                }
                else
                {
                    done = true;
                }
            }
            else
            {
                done = true;
            }
        }
    }
    *out_unclosed = unclosed;
    result = p;
    return result;
}

// Rewrites the logical line from `start` so that no splice is left inside a token: each moves to the end of the token
// it cuts. `start` is a token boundary in text the lexer reads as code, or a directive's '#' when `directive`: a
// splice between the '#' and the name's end then moves in front of the '#', which stays first on its logical line and
// leaves every directive handler an unbroken `#name`, and an #include's header name is one token. A splice inside a
// string literal stays (wf_unescape_str_cold deletes it) unless one of the literal's splices cuts an escape (#5775),
// which the literal's readers would decode wrong: then all of them move past its closing quote. A prefixed literal here
// is one token with its prefix: its splices always move past its closing quote, so that the lexer reads the prefix and a
// short literal in one 64-byte block. A splice that ends a // comment's line or sits in a comment stays; one inside
// `//`, `/*` or `*/` moves past it. Returns whether any splice moved. Scalar: it runs only on a line where a splice
// joins or cuts an escape, and no corpus has one.
BUSTER_WF_PRESERVE_FE_COLD
static bool wf_splice_rewrite_cold(WfEngine* eng, uint64_t start, bool directive)
{
    wf_cr_check_line_cold(eng, start);
    const uint8_t* const src = eng->src;
    const uint64_t len = (uint64_t)eng->cur_src_end;
    bool moved = false;
    bool writable = false;
    uint64_t p = wf_spl_skip(src, start, len);
    if (directive && p < len && src[p] == '#')
    {
        const uint64_t hash = p;
        uint64_t last = p;
        uint8_t name[8] = { 0 };
        uint32_t nn = 0u;
        bool gap_unclosed = false;
        p = wf_skip_hash_gap_cold(src, p + 1u, len, &gap_unclosed);
        while (p < len && (wf_spl_cls[src[p]] & BUSTER_WF_SPL_WORD) != 0u)
        {
            if (nn < sizeof(name))
            {
                name[nn] = src[p];
            }
            nn += 1u;
            last = p;
            p = wf_spl_skip(src, p + 1u, len);
        }
        moved = wf_spl_compact(eng, hash, last + 1u, true, &writable) || moved;
        const bool include = (nn == 7u || nn == 12u) && memcmp(name, "include", 7u) == 0;
        if (include || (nn == 6u && memcmp(name, "import", 6u) == 0))
        {
            while (p < len && (src[p] == ' ' || src[p] == '\t'))
            {
                p = wf_spl_skip(src, p + 1u, len);
            }
            if (p < len && (src[p] == '<' || src[p] == '"'))
            {
                const uint8_t close = src[p] == '<' ? '>' : '"';
                const uint64_t hs = p;
                bool open = true;
                last = p;
                p = wf_spl_skip(src, p + 1u, len);
                while (open && p < len && src[p] != '\n')
                {
                    open = src[p] != close;
                    last = p;
                    p = wf_spl_skip(src, p + 1u, len);
                }
                moved = wf_spl_compact(eng, hs, last + 1u, false, &writable) || moved;
            }
        }
    }
    bool done = false;
    while (!done && p < len && src[p] != '\n')
    {
        const uint8_t c = src[p];
        const uint8_t cc = wf_spl_cls[c];
        const uint64_t ps = p;
        const uint64_t q = wf_spl_skip(src, p + 1u, len);
        const uint8_t c2 = q < len ? src[q] : 0u;
        uint64_t last = p;
        uint64_t pe = 0u;
        if ((cc & BUSTER_WF_SPL_BLANK) != 0u)
        {
            p = q;
        }
        else if (c == '/' && c2 == '/')
        {
            pe = q + 1u;
            done = true;
        }
        else if (c == '/' && c2 == '*')
        {
            // The opener, then the closer if this line has it; a comment that goes on past the line ends the scan.
            moved = wf_spl_compact(eng, ps, q + 1u, false, &writable) || moved;
            p = wf_spl_skip(src, q + 1u, len);
            bool open = true;
            while (open && p < len && src[p] != '\n')
            {
                const uint64_t r = wf_spl_skip(src, p + 1u, len);
                if (src[p] == '*' && r < len && src[r] == '/')
                {
                    moved = wf_spl_compact(eng, p, r + 1u, false, &writable) || moved;
                    open = false;
                    p = wf_spl_skip(src, r + 1u, len);
                }
                else
                {
                    p = r;
                }
            }
            done = open;
        }
        else if ((cc & BUSTER_WF_SPL_DIGIT) != 0u || (c == '.' && (wf_spl_cls[c2] & BUSTER_WF_SPL_DIGIT) != 0u))
        {
            // A pp-number (C17/C23 6.4.8): word characters, '.', C23 digit separators, and a sign after e, E, p or P.
            const bool digit_seps = wf_pp_digit_seps_enabled(eng);
            uint8_t prev = c;
            bool more = true;
            p = q;
            while (more && p < len)
            {
                const uint8_t d = src[p];
                if (digit_seps && d == '\'')
                {
                    const uint64_t r = wf_spl_skip(src, p + 1u, len);
                    if (r < len && wf_num_is_digit_sep_next(src[r]))
                    {
                        prev = src[r];
                        last = r;
                        p = wf_spl_skip(src, r + 1u, len);
                    }
                    else
                    {
                        more = false;
                    }
                }
                else
                {
                    more = (wf_spl_cls[d] & BUSTER_WF_SPL_WORD) != 0u || d == '.' ||
                           ((d == '+' || d == '-') && (wf_spl_cls[prev] & BUSTER_WF_SPL_EXP) != 0u);
                    if (more)
                    {
                        prev = d;
                        last = p;
                        p = wf_spl_skip(src, p + 1u, len);
                    }
                }
            }
            pe = last + 1u;
        }
        else if ((cc & BUSTER_WF_SPL_WORD) != 0u)
        {
            // An identifier. A literal prefix takes its literal, and a name takes a '(' that follows it.
            const uint8_t c0 = c;
            uint8_t c1 = 0u;
            uint32_t n = 0u;
            while (p < len && (wf_spl_cls[src[p]] & BUSTER_WF_SPL_WORD) != 0u)
            {
                c1 = n == 1u ? src[p] : c1;
                n += 1u;
                last = p;
                p = wf_spl_skip(src, p + 1u, len);
            }
            const bool prefix = (n == 1u && (c0 == 'L' || c0 == 'u' || c0 == 'U')) || (n == 2u && c0 == 'u' && c1 == '8');
            if (prefix && p < len && (src[p] == '\'' || src[p] == '"'))
            {
                const WfSplLiteral lit = wf_spl_literal(src, p, len);
                p = lit.end;
                last = lit.last;
            }
            else if (p < len && src[p] == '(')
            {
                last = p;
                p = wf_spl_skip(src, p + 1u, len);
            }
            pe = last + 1u;
        }
        else if (c == '\'')
        {
            const WfSplLiteral lit = wf_spl_literal(src, p, len);
            p = lit.end;
            pe = lit.last + 1u;
        }
        else if (c == '"')
        {
            const WfSplLiteral lit = wf_spl_literal(src, p, len);
            p = lit.end;
            // One left open (`"p\\` LF `\"q"` closes at the quote after its second backslash and opens another at the
            // last, #5775) is refused, or kept as a stray token, when the lexer reaches it (#5894).
            pe = lit.cut ? lit.last + 1u : 0u;
        }
        else
        {
            // A punctuator, longest first: ... <<= >>=, then the two-character ones.
            const uint64_t q2 = q < len ? wf_spl_skip(src, q + 1u, len) : len;
            const uint8_t c3 = q2 < len ? src[q2] : 0u;
#if BUSTER_WF_CXX
            const bool three = (c == '.' && c2 == '.' && c3 == '.') || ((c == '<' || c == '>') && c2 == c && c3 == '=') || (c == '-' && c2 == '>' && c3 == '*') || (c == '<' && c2 == '=' && c3 == '>');
            const bool scope = (c == ':' && c2 == ':') || (c == '.' && c2 == '*');
            // In `<::` without a `:` or a `>` next the `<` stands alone (cxx_lt_stands_alone).
            const uint64_t q3 = q2 < len ? wf_spl_skip(src, q2 + 1u, len) : len;
            const uint8_t c4 = q3 < len ? src[q3] : 0u;
            const bool alone = c == '<' && c2 == ':' && c3 == ':' && c4 != ':' && c4 != '>';
#else
            const bool three = (c == '.' && c2 == '.' && c3 == '.') || ((c == '<' || c == '>') && c2 == c && c3 == '=');
            const bool scope = false;
            const bool alone = false;
#endif
            const bool assign = c2 == '=' && (c == '+' || c == '-' || c == '*' || c == '/' || c == '%' || c == '&' || c == '|' || c == '^' || c == '!' || c == '<' || c == '>' || c == '=');
            const bool digraph = !alone && ((c == '<' && (c2 == ':' || c2 == '%')) || ((c == ':' || c == '%') && c2 == '>') || (c == '%' && c2 == ':'));
            const bool two = assign || scope || digraph || (c == '-' && c2 == '>') || (c == c2 && (c == '+' || c == '-' || c == '<' || c == '>' || c == '&' || c == '|' || c == '#'));
            last = three ? q2 : (two ? q : p);
            p = wf_spl_skip(src, last + 1u, len);
            pe = last + 1u;
        }
        if (pe > ps + 1u)
        {
            moved = wf_spl_compact(eng, ps, pe, false, &writable) || moved;
        }
    }
    return moved;
}

// Whether the line at p may hold a splice: a backslash before its first newline, or no newline in 64 bytes.
static inline bool wf_spl_line_may_splice(const uint8_t* src, uint64_t p)
{
    const __m512i v = _mm512_loadu_si512((const void*)(src + p));
    const uint64_t m_nl = (uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('\n'));
    const uint64_t m_bs = (uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('\\'));
    return !wf_newline_before_backslash(m_nl, m_bs);
}

// Finds the splices of the logical line at `start` 64 bytes at a time and rewrites the line (wf_splice_rewrite_cold)
// if one may join: wf_splice_joins on the bytes around it, or, for a directive, a splice before the name ends or in an
// #include's line. Returns whether the line changed.
BUSTER_WF_PRESERVE_FE_COLD
static bool wf_splice_line_cold(WfEngine* eng, uint64_t start, bool directive)
{
    wf_cr_check_line_cold(eng, start);
    const uint8_t* const src = eng->src;
    const uint64_t len = (uint64_t)eng->cur_src_end;
    bool join = false;
    bool include = false;
    if (directive)
    {
        // The masks below see only splices without blanks (#5980).
        (void)wf_warp_directive_line(eng, start + 1u, len);
        // A splice between the '#' and the name's first letter. In an #include, #include_next or #import line, whose
        // header name is one token, any splice.
        uint64_t h = start + 1u;
        bool scanning = true;
        while (scanning && h < len)
        {
            const uint32_t k = wf_spl_len(src, h, len);
            join = join || k != 0u;
            scanning = k != 0u || src[h] == ' ' || src[h] == '\t';
            h += k != 0u ? k : 1u;
        }
        h -= 1u;
        include = h + 7u <= len && (memcmp(src + h, "include", 7u) == 0 || memcmp(src + h, "import", 6u) == 0);
    }
    uint64_t p = start;
    uint64_t carry = 0u;
    bool line = true;
    while (line && !join && p < len)
    {
        const __m512i v0 = _mm512_loadu_si512((const void*)(src + p));
        const __m512i v1 = _mm512_loadu_si512((const void*)(src + p + 1u));
        const __m512i v2 = _mm512_loadu_si512((const void*)(src + p + 2u));
        const uint64_t bs = (uint64_t)_mm512_cmpeq_epi8_mask(v0, _mm512_set1_epi8('\\'));
        const uint64_t s_lf = bs & (uint64_t)_mm512_cmpeq_epi8_mask(v1, _mm512_set1_epi8('\n'));
        const uint64_t s_crlf = bs & (uint64_t)_mm512_cmpeq_epi8_mask(v1, _mm512_set1_epi8('\r')) & (uint64_t)_mm512_cmpeq_epi8_mask(v2, _mm512_set1_epi8('\n'));
        const uint64_t nl = (uint64_t)_mm512_cmpeq_epi8_mask(v0, _mm512_set1_epi8('\n'));
        const uint64_t end_nl = nl & ~((s_lf << 1) | (s_crlf << 2) | carry);
        const uint64_t in_line = end_nl != 0u ? _blsi_u64(end_nl) - 1u : ~UINT64_C(0);
        uint64_t splices = (s_lf | s_crlf) & in_line;
        join = join || (include && splices != 0u);
        while (splices != 0u && !join)
        {
            const uint64_t s = p + (uint64_t)_tzcnt_u64(splices);
            splices &= splices - 1u;
            const uint64_t after = wf_spl_skip(src, s, len);
            join = s > start && s < len && wf_splice_joins(src[s - 1u], after < len ? src[after] : 0u);
        }
        carry = (s_lf >> 63) | (s_crlf >> 62);
        line = end_nl == 0u;
        p += 64u;
    }
    bool changed = false;
    if (join)
    {
        changed = wf_splice_rewrite_cold(eng, start, directive);
    }
    return changed;
}

// A skipped group's directive that matched no name, with its name at q and its '#' at hpos: whether a splice cut the
// name (#5308: #endi\⏎f, #\⏎endif), which the rewrite joins so that the scan reads the directive again. Only a name
// with a backslash in its first 8 bytes is looked at.
BUSTER_WF_PRESERVE_FE_COLD
static bool wf_splice_skip_name_cold(WfEngine* eng, uint64_t q, uint64_t hpos)
{
    const __m128i v = _mm_loadu_si128((const __m128i*)(const void*)(eng->src + q));
    const uint32_t bs = (uint32_t)_mm_movemask_epi8(_mm_cmpeq_epi8(v, _mm_set1_epi8('\\')));
    return (bs & 0xffu) != 0u && wf_splice_rewrite_cold(eng, hpos, true);
}

// Bits 0..2 and 5 require a specific follower. A '#' qualifies unless followed by
// 'd', '%' followed by ':' qualifies as a '#' (the digraph, #5303), or by a backslash, which may start a splice in it (#5937), and either quote always stops the scan. Saturating
// the indices keeps high bytes from aliasing ASCII punctuation through the permutes.
static inline __attribute__((always_inline)) __m512i wf_skip_events(__m512i cur, __m512i next)
{
    static const uint8_t first[64] __attribute__((aligned(64))) = {
        ['/'] = 1 | 4, ['*'] = 2, ['#'] = 8, ['"'] = 16, ['\''] = 16, ['%'] = 32,
    };
    static const uint8_t follow[128] __attribute__((aligned(64))) = {
        ['*'] = 1, ['/'] = 2 | 4, ['d'] = 8, [':'] = 32, ['\\'] = 32,
    };
    const __m512i a = _mm512_permutexvar_epi8(_mm512_min_epu8(cur, _mm512_set1_epi8(63)), _mm512_load_si512(first));
    const __m512i b = _mm512_permutex2var_epi8(_mm512_load_si512(follow), _mm512_min_epu8(next, _mm512_set1_epi8(127)),
                                              _mm512_load_si512(follow + 64u));
    return _mm512_and_si512(a, _mm512_xor_si512(b, _mm512_set1_epi8(8 | 16)));
}

BUSTER_WF_PRESERVE_COLD
static void wf_hdr_guard_note_cold(WfEngine* eng, uint64_t after_pos, bool invalidate, bool underflow)
{
    const uint32_t dep = eng->inc_depth;
    if (dep > 0u)
    {
        if (underflow)
        {
            for (uint32_t d = 1u; d <= dep; d += 1u)
            {
                const int32_t ohi = eng->inc_stack[d].hdr_idx;
                if (ohi >= 0 && (uint32_t)ohi < eng->hdr_cache_count && !eng->hdr_cache[ohi].guard_checked)
                {
                    eng->hdr_cache[ohi].guard_endif_pos = UINT32_MAX;
                }
            }
        }
        else
        {
            const int32_t hi = eng->inc_stack[dep].hdr_idx;
            if (hi >= 0 && (uint32_t)hi < eng->hdr_cache_count)
            {
                WfHdrCacheEntry* const ce = &eng->hdr_cache[hi];
                if (!ce->guard_checked && !(ce->vfs_idx >= 0 && eng->vfs_entries[ce->vfs_idx].guard_checked))
                {
                    if (invalidate || ce->guard_endif_pos != 0u ||
                        after_pos < (uint64_t)ce->src_start || after_pos > (uint64_t)ce->src_end)
                    {
                        ce->guard_endif_pos = UINT32_MAX;
                    }
                    else
                    {
                        ce->guard_endif_pos = (uint32_t)after_pos;
                    }
                }
            }
        }
    }
}

// C17 6.10.1's grammar per physical file (#5294). pp_if_stack holds 1 for an arm entered by #if, #ifdef, #ifndef or
// #elif, and 2 for one entered by #else, so an #else or #elif after it is an error.
#define BUSTER_WF_COND_ENDIF 0u
#define BUSTER_WF_COND_ELSE 1u
#define BUSTER_WF_COND_ELIF 2u

BUSTER_WF_PRESERVE_COLD
static void wf_cond_misplaced_cold(WfEngine* eng, uint32_t dir, bool open)
{
    static const char* const without[3] = {
        "#endif without #if",
        "#else without #if",
        "#elif without #if",
    };
    static const char* const after[3] = {
        "#endif without #if",
        "#else after #else",
        "#elif after #else",
    };
    wf_fail_cold(eng, open ? after[dir] : without[dir]);
}

// An #endif ('n'), #else ('s') or #elif ('i'), named by its third byte, with no open level of its own file, or an #else
// or #elif after its level's #else.
BUSTER_WF_PRESERVE_COLD
static void wf_cond_else_misplaced_cold(WfEngine* eng, uint32_t name2, bool open)
{
    wf_cond_misplaced_cold(eng, name2 == 's' ? BUSTER_WF_COND_ELSE : (name2 == 'i' ? BUSTER_WF_COND_ELIF : BUSTER_WF_COND_ENDIF), open);
}

// An active #endif, #else or #elif closes the innermost level its own file opened: none, or one the including file
// opened (below the frame's if_depth_base), is an error, as is an #else or #elif after the level's #else.
static inline __attribute__((always_inline)) void wf_cond_close(WfEngine* eng, uint32_t dir)
{
    const uint32_t d = eng->pp_if_depth;
    const bool open = d > eng->inc_stack[eng->inc_depth].if_depth_base;
    if (__builtin_expect(!open || (dir != BUSTER_WF_COND_ENDIF && eng->pp_if_stack[d - 1u] == 2u), 0))
    {
        wf_cond_misplaced_cold(eng, dir, open);
    }
    eng->pp_if_depth = d - (open ? 1u : 0u);
}

// wf_handle_directive's form: a level at or below the frame's if_depth_base is caught where the guard note already
// tests pp_if_depth <= ib + 1, and no level at all where the pop already tests pp_if_depth > 0, so the valid path keeps
// its instructions. name2 is the directive's third byte.
static inline __attribute__((always_inline)) void wf_cond_pop_endif_fast(WfEngine* eng, uint32_t name2)
{
    const uint32_t d = eng->pp_if_depth;
    if (__builtin_expect(d > 0u, 1))
    {
        eng->pp_if_depth = d - 1u;
    }
    else
    {
        wf_cond_else_misplaced_cold(eng, name2, false);
    }
}

// Seen-#else bits for groups nested 64 or more levels into a skip (#5294): op 0 clears the bit of a group that opens,
// op 1 reads it for an #elif and op 2 reads and sets it for an #else. Returns the bit as it was.
#define BUSTER_WF_SKIP_DEEP_LEVELS (UINT64_C(1) << 23)

BUSTER_WF_PRESERVE_COLD
static bool wf_skip_else_deep_cold(WfEngine* eng, uint32_t nest, uint32_t op)
{
    bool result = false;
    const uint64_t level = (uint64_t)nest - 64u;
    if (eng->pp_skip_deep == NULL)
    {
        void* const m = mmap(NULL, (size_t)(BUSTER_WF_SKIP_DEEP_LEVELS / 8u), PROT_READ | PROT_WRITE,
                             MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
        eng->pp_skip_deep = m != MAP_FAILED ? (uint64_t*)m : NULL;
    }
    if (eng->pp_skip_deep == NULL || level >= BUSTER_WF_SKIP_DEEP_LEVELS)
    {
        wf_fail_cold(eng, "conditional nesting in a skipped group reaches 2^23 levels");
    }
    else
    {
        uint64_t* const w = &eng->pp_skip_deep[level >> 6];
        const uint64_t bit = UINT64_C(1) << (level & 63u);
        result = (*w & bit) != 0u;
        *w = op == 0u ? (*w & ~bit) : (op == 2u ? (*w | bit) : *w);
    }
    return result;
}

// The unit's main file ends inside a conditional (#5294); an included file's end is checked when it is popped. A
// _Pragma still waiting for its operand fails here too (#5303).
static inline __attribute__((always_inline)) void wf_cond_check_eof(WfEngine* eng)
{
    if (__builtin_expect(eng->pp_if_depth != 0u, 0))
    {
        wf_fail_cold(eng, "unterminated conditional directive");
    }
    if (BUSTER_UNLIKELY(eng->pp_pragma_pending))
    {
        // A _Pragma whose operand never came (#5303).
        wf_fail_cold(eng, "_Pragma takes a parenthesized string literal");
    }
}

// zero bytes. In a block with no overlapping pairs, the last /* or */
// determines the outgoing state regardless of how many comments we passed.
BUSTER_WF_COLD
static bool wf_warp_eval_elif_cold(WfEngine* eng, uint64_t q, uint64_t len, uint64_t* out_end)
{
    if (BUSTER_UNLIKELY(eng->inc_depth > 0u &&
                         eng->pp_if_depth <= eng->inc_stack[eng->inc_depth].if_depth_base))
    {
        wf_hdr_guard_note_cold(eng, 0u, true, false);
    }
    wf_census_dir(eng, WF_CDIR_ELIF);
    const uint64_t el_end = wf_skip_dir_line_end_fast(eng, q + 4u, len);
    bool ftrue = false;
    const bool cond_ok = wf_try_eval_if_flat(eng, eng->src + q + 4u, (uint32_t)(el_end - (q + 4u)), &ftrue)
                             ? ftrue
                             : (wf_pp_eval_if_cold(eng, q + 4u, el_end) != 0);
    if (cond_ok)
    {
        if (eng->pp_if_depth < 64u)
        {
            eng->pp_if_stack[eng->pp_if_depth++] = 1u;
        }
        else
        {
            wf_fail_cold(eng, "preprocessor #if nesting depth exceeded");
        }
    }
    *out_end = el_end;
    return cond_ok;
}

// Where a skip knows its text's state: `pos` lies outside comments and literals, `first` when only whitespace and
// comments stand before it on its logical line. `settled` is outside comments too, at `pos` or behind it, and every '#'
// before it has been taken or lies in a comment or a literal.
typedef struct WfSkipLex
{
    uint64_t pos;
    uint64_t settled;
    bool first;
    // The text ended inside a block comment.
    bool open;
} WfSkipLex;

// Lexes on to `to`, comments and literals whole, and returns whether what stands there is its line's first token. A quote
// ends with its line unless a splice continues it. When `to` lies inside a comment or a literal, `pos` ends behind it.
BUSTER_WF_PRESERVE_FE_COLD
static bool wf_skip_lex_to_cold(const uint8_t* src, uint64_t len, uint64_t to, WfSkipLex* lex, bool digit_seps)
{
    uint64_t p = wf_after_splices(src, lex->pos);
    bool first = lex->first;
    while (p < to)
    {
        const uint8_t c = src[p];
        const uint64_t n = wf_after_splices(src, p + 1u);
        if (c == '/' && src[n] == '*')
        {
            uint64_t r = wf_after_splices(src, n + 1u);
            while (r < len && !(src[r] == '*' && src[wf_after_splices(src, r + 1u)] == '/'))
            {
                r = wf_after_splices(src, r + 1u);
            }
            lex->open = r >= len;
            p = r < len ? wf_after_splices(src, wf_after_splices(src, r + 1u) + 1u) : len;
        }
        else if (c == '/' && src[n] == '/')
        {
            while (p < len && src[p] != '\n')
            {
                p = wf_after_splices(src, p + 1u);
            }
        }
        else if (digit_seps && (wf_num_digit(c) || (c == '.' && n < len && wf_num_digit(src[n]))))
        {
            uint8_t prev = c;
            p = n;
            bool more = true;
            while (more && p < to)
            {
                const uint8_t d = src[p];
                const uint64_t next = wf_after_splices(src, p + 1u);
                if (d == '\'' && next < len && wf_num_is_digit_sep_next(src[next]))
                {
                    prev = src[next];
                    p = wf_after_splices(src, next + 1u);
                }
                else if (wf_ident_char_lut[d] != 0u || d == '.' ||
                         (wf_num_is_sign(d) && ((prev | 32u) == 'e' || (prev | 32u) == 'p')))
                {
                    prev = d;
                    p = next;
                }
                else
                {
                    more = false;
                }
            }
            first = false;
        }
        else if (digit_seps && wf_ident_char_lut[c] != 0u)
        {
            p = n;
            while (p < to && wf_ident_char_lut[src[p]] != 0u)
            {
                p = wf_after_splices(src, p + 1u);
            }
            first = false;
        }
        else if (c == '"' || c == '\'')
        {
            bool closed = false;
            p = n;
            while (!closed && p < len && src[p] != '\n')
            {
                closed = src[p] == c;
                const uint64_t after = wf_after_splices(src, p + 1u);
                p = (src[p] == '\\' && src[after] != '\n') ? wf_after_splices(src, after + 1u) : after;
            }
            first = false;
        }
        else
        {
            const bool blank = c == ' ' || c == '\t' || c == '\r' || c == '\f' || c == '\v';
            first = c == '\n' || (blank && first);
            p = n;
        }
    }
    lex->pos = p;
    lex->settled = p;
    lex->first = first;
    return p == to && first;
}

// Whether a splice stands between one of the stars at `at` and a slash: a comment delimiter that no byte pair shows.
BUSTER_WF_PRESERVE_FE_COLD
static bool wf_skip_star_spliced_cold(const uint8_t* src, uint64_t stars, uint64_t at)
{
    bool found = false;
    for (; stars != 0u && !found; stars &= stars - 1u)
    {
        const uint64_t star = at + (uint64_t)_tzcnt_u64(stars);
        const uint64_t next = wf_after_splices(src, star + 1u);
        const uint64_t before = wf_spl_skip_back(src, star, 0u);
        found = (next != star + 1u && src[next] == '/') || (before != star && src[before - 1u] == '/');
    }
    return found;
}

// The position behind the block comment that is open at `from`, or `len`.
BUSTER_WF_PRESERVE_FE_COLD
static uint64_t wf_skip_comment_end_cold(const uint8_t* src, uint64_t len, uint64_t from)
{
    const __m512i vstar = _mm512_set1_epi8('*');
    const __m512i vslash = _mm512_set1_epi8('/');
    const __m512i vbackslash = _mm512_set1_epi8('\\');
    uint64_t result = len;
    bool closed = false;
    for (uint64_t p = from; p < len && !closed; p += 64u)
    {
        const __mmask64 star = _mm512_cmpeq_epi8_mask(_mm512_loadu_si512((const void*)(src + p)), vstar);
        const __m512i after = _mm512_loadu_si512((const void*)(src + p + 1u));
        uint64_t ends = (uint64_t)_kor_mask64(_mm512_mask_cmpeq_epi8_mask(star, after, vslash), _mm512_mask_cmpeq_epi8_mask(star, after, vbackslash));
        for (; ends != 0u && !closed; ends &= ends - 1u)
        {
            const uint64_t slash = wf_after_splices(src, p + (uint64_t)_tzcnt_u64(ends) + 1u);
            closed = src[slash] == '/' && slash < len;
            result = closed ? wf_after_splices(src, slash + 1u) : len;
        }
    }
    return result;
}

// Whether the '#' at hash_pos, first on its unspliced line, lies outside block comments. The nearest comment delimiter
// before it decides: after a close it does, after an open it doesn't, unless a quote or a line comment on the open's
// line may hide it, or its slash belongs to another delimiter: then the text is lexed. The comment that holds the '#'
// is settled to its end, so that the next '#' in it takes no look back.
BUSTER_WF_PRESERVE_FE_COLD
static bool wf_skip_outside_comment_cold(const uint8_t* src, uint64_t len, uint64_t hash_pos, WfSkipLex* lex, bool digit_seps)
{
    const __m512i vslash = _mm512_set1_epi8('/');
    const __m512i vbackslash = _mm512_set1_epi8('\\');
    const uint64_t from = lex->settled;
    bool outside = true;
    bool done = false;
    uint64_t p = hash_pos;
    while (p > from && !done)
    {
        const uint64_t at = p - from > 64u ? p - 64u : from;
        const __mmask64 in = (__mmask64)_bzhi_u64(~UINT64_C(0), (uint32_t)(p - at));
        const __mmask64 star = _mm512_mask_cmpeq_epi8_mask(in, _mm512_loadu_si512((const void*)(src + at)), _mm512_set1_epi8('*'));
        // A star at `from` has no slash before it in this text.
        const uint64_t opens = (uint64_t)_mm512_mask_cmpeq_epi8_mask(star, _mm512_loadu_si512((const void*)(src + at - 1u)), vslash) & ~(uint64_t)(at == from);
        const __m512i after = _mm512_loadu_si512((const void*)(src + at + 1u));
        const uint64_t closes = (uint64_t)_mm512_mask_cmpeq_epi8_mask(star, after, vslash);
        const __mmask64 splices = _kor_mask64(_mm512_cmpeq_epi8_mask(after, vbackslash), _mm512_mask_cmpeq_epi8_mask(star, _mm512_loadu_si512((const void*)(src + at - 1u)), _mm512_set1_epi8('\n')));
        if (BUSTER_UNLIKELY(!_kortestz_mask64_u8(splices, splices)) && wf_skip_star_spliced_cold(src, (uint64_t)star, at))
        {
            outside = wf_skip_lex_to_cold(src, len, hash_pos, lex, digit_seps);
            done = true;
        }
        else if ((opens | closes) != 0u)
        {
            const uint32_t b = 63u - (uint32_t)_lzcnt_u64(opens | closes);
            if (((opens >> b) & 1u) != 0u)
            {
                // The open's line up to its slash, when it lies in the 64 bytes before that.
                const uint64_t slash = at + b - 1u;
                const uint64_t w = slash - from > 64u ? slash - 64u : from;
                const __m512i v = _mm512_loadu_si512((const void*)(src + w));
                const uint64_t before = _bzhi_u64(~UINT64_C(0), (uint32_t)(slash - w));
                const uint64_t nl = (uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('\n')) & before;
                const uint64_t line = nl != 0u ? before & ~(~UINT64_C(0) >> _lzcnt_u64(nl)) : before;
                const uint64_t hides = (uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('"')) | (uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('\'')) |
                                       (uint64_t)_mm512_cmpeq_epi8_mask(v, vslash);
                const uint64_t ends = nl != 0u ? w + (63u - (uint32_t)_lzcnt_u64(nl)) : from;
                const bool known = (nl != 0u || w == from) && (hides & line) == 0u && ((closes >> b) & 1u) == 0u && src[slash - 1u] != '*' &&
                                   (nl == 0u || !wf_newline_maybe_escaped(src, ends + 1u));
                if (known)
                {
                    // The open may itself lie in a comment, so its line doesn't tell what comes first behind the close.
                    lex->settled = wf_skip_comment_end_cold(src, len, hash_pos);
                    outside = false;
                }
                else
                {
                    outside = wf_skip_lex_to_cold(src, len, hash_pos, lex, digit_seps);
                }
            }
            done = true;
        }
        p = at;
    }
    return outside;
}

// The position of the name behind the '#' at hash_pos when that may be a conditional directive's, else 0. `name` is the
// first byte behind it that is no blank. Every '#' that wf_warp_inactive_if's own test doesn't settle comes here:
// indented ones, those behind a comment or a splice, a comment, a splice, a form feed or a vertical tab before the name
// (phase 3 turns a comment into whitespace and counts both as horizontal whitespace), comments nearby.
BUSTER_WF_PRESERVE_FE_COLD
static uint64_t wf_skip_hash_name_cold(WfEngine* eng, const uint8_t* src, uint64_t len, uint64_t hash_pos, uint64_t name, WfSkipLex* lex)
{
    uint64_t result = 0u;
    if (lex->settled <= hash_pos)
    {
        uint64_t start = hash_pos;
        while (src[start - 1u] == ' ' || src[start - 1u] == '\t')
        {
            start -= 1u;
        }
        const uint8_t before = src[start - 1u];
        const bool spliced = wf_newline_escaped(src, 0u, start);
        const bool digit_seps = wf_pp_digit_seps_enabled(eng);
        bool directive = false;
        if (before == '\n' && !spliced)
        {
            directive = wf_skip_outside_comment_cold(src, len, hash_pos, lex, digit_seps);
        }
        else if (spliced || before == '/' || before == '\v' || before == '\f')
        {
            directive = wf_skip_lex_to_cold(src, len, hash_pos, lex, digit_seps);
        }
        if (directive)
        {
            lex->pos = hash_pos;
            lex->settled = hash_pos;
            lex->first = false;
            bool unclosed = false;
            const uint64_t q = wf_skip_hash_gap_cold(src, name, len, &unclosed);
            const uint8_t c = src[q];
            if (BUSTER_UNLIKELY(unclosed))
            {
                wf_fail_cold(eng, "unterminated comment");
            }
            result = (c == 'e' || c == 'i' || c == '\\') ? q : 0u;
        }
    }
    return result;
}

// Those of the stars at `at`, each first on its physical line, whose newline may be escaped.
BUSTER_WF_PRESERVE_TAIL_COLD
static uint64_t wf_skip_stars_escaped_cold(const uint8_t* src, uint64_t at, uint64_t stars)
{
    uint64_t result = 0u;
    for (; stars != 0u; stars &= stars - 1u)
    {
        result |= wf_newline_maybe_escaped(src, at + (uint64_t)_tzcnt_u64(stars)) ? _blsi_u64(stars) : 0u;
    }
    return result;
}

// Whether the text between `from`, which lies outside comments, and `to`, a line's start, may leave `to` inside a block
// comment: not without a '*' beside a slash, nor when the last such '*' closes one and opens none.
static inline __attribute__((always_inline)) bool wf_skip_maybe_in_comment(const uint8_t* src, uint64_t from, uint64_t to)
{
    const __m512i vstar = _mm512_set1_epi8('*');
    bool maybe = false;
    uint64_t p = to;
    while (p > from)
    {
        const uint64_t at = p - from > 64u ? p - 64u : from;
        const uint64_t stars = _bzhi_u64((uint64_t)_mm512_cmpeq_epi8_mask(_mm512_loadu_si512((const void*)(src + at)), vstar), (uint32_t)(p - at));
        p = at;
        if (stars != 0u)
        {
            const __m512i vslash = _mm512_set1_epi8('/');
            const __m512i vbackslash = _mm512_set1_epi8('\\');
            const __m512i next = _mm512_loadu_si512((const void*)(src + at + 1u));
            const __mmask64 slashes = _kor_mask64(_mm512_cmpeq_epi8_mask(next, vslash), _mm512_cmpeq_epi8_mask(_mm512_loadu_si512((const void*)(src + at - 1u)), vslash));
            // A splice may stand between the two: a backslash behind the star, or an escaped newline before it.
            const uint64_t first = stars & (uint64_t)_mm512_cmpeq_epi8_mask(_mm512_loadu_si512((const void*)(src + at - 1u)), _mm512_set1_epi8('\n'));
            uint64_t delimiters = stars & (uint64_t)_kor_mask64(slashes, _mm512_cmpeq_epi8_mask(next, vbackslash));
            if (BUSTER_UNLIKELY(first != 0u))
            {
                delimiters |= wf_skip_stars_escaped_cold(src, at, first);
            }
            if (delimiters != 0u)
            {
                const uint64_t star = at + (63u - (uint32_t)_lzcnt_u64(delimiters));
                maybe = src[star + 1u] != '/' || src[star - 1u] == '/' || (src[star - 1u] == '\n' && wf_newline_maybe_escaped(src, star));
                p = from;
            }
        }
    }
    return maybe;
}

// The file ends inside the skipped group whose text starts at `from` (#5294), or inside a comment there (#6185).
BUSTER_WF_PRESERVE_TAIL_COLD
static void wf_skip_unterminated_cold(WfEngine* eng, uint64_t from, uint64_t len)
{
    WfSkipLex lex = { .pos = from };
    (void)wf_skip_lex_to_cold(eng->src, len, len, &lex, wf_pp_digit_seps_enabled(eng));
    wf_fail_cold(eng, lex.open ? "unterminated comment" : "unterminated conditional directive");
}

// Bit k looks at the byte after position k in the block. Find the first nonblank after each '#' or '%' and drop
// those that cannot start a conditional. A carry from a marker crosses precisely its run of blanks. The byte of
// the next marker is itself a nonblank, so carries stop before they can meet. Stop at bit 63 even on a blank
// and let the caller finish that one run.
static inline __attribute__((always_inline)) uint64_t wf_skip_name_candidates(const uint8_t* block, uint64_t markers)
{
    // Only space and tab equal their entry, even with the index folded to six bits. For the other test the entry
    // gives the bits allowed after subtracting the byte value of backslash. After 'i', 'f' fits, and after 'e'
    // both 'l' and 'n' fit (16 and 18). A splice fits either as zero. Gaps and ':' allow any following byte.
    // This filter can pass extra pairs, e.g. "id", which wf_skip_prefix rejects.
    static const uint8_t starts[64] __attribute__((aligned(64))) = {
        [0] = 1u,
        [' '] = ' ',
        ['\t'] = '\t',
        ['i' & 63] = 'f' - '\\',
        ['e' & 63] = 'n' - '\\',
        ['/'] = 255u,
        ['\\' & 63] = 255u,
        ['\v'] = 255u,
        ['\f'] = 255u,
        [':'] = 255u,
    };
    const __m512i after = _mm512_loadu_si512((const void*)(block + 1u));
    const __m512i classes = _mm512_permutexvar_epi8(after, _mm512_load_si512(starts));
    const uint64_t blanks = (uint64_t)_mm512_cmpeq_epi8_mask(after, classes) & (UINT64_MAX >> 1u);
    const uint64_t targets = (blanks + markers) & ~blanks;
    const __m512i second = _mm512_loadu_si512((const void*)(block + 2u));
    const __m512i bits = _mm512_sub_epi8(second, _mm512_set1_epi8('\\'));
    const uint64_t want = (uint64_t)_mm512_cmpeq_epi8_mask(_mm512_or_si512(bits, classes), classes);
    return targets & (want | (UINT64_C(1) << 63u));
}

// Exact prefix test. Bits 0 and 1 start an e- or i-name, bit 2 starts a possible gap. Bits 3 and 4 say
// which names the byte can continue, including a splice in either name (#5308). A gap takes any next byte.
static inline uint32_t wf_skip_prefix(const uint8_t* name)
{
    static const uint8_t pair[256] = {
        ['e'] = 1u,
        ['i'] = 2u,
        ['f'] = 2u << 3,
        ['l'] = 1u << 3,
        ['n'] = 1u << 3,
        ['\\'] = 4u | (3u << 3),
        ['/'] = 4u,
        ['\v'] = 4u,
        ['\f'] = 4u,
    };
    return pair[name[0]] & ((pair[name[1]] >> 3u) | 4u);
}

// Whether src[p] ends a conditional directive's name in a skipped group: not an identifier byte, not a UTF-8/UCN
// continuation, and not a splice that joins an identifier continuation (such as `#ifdef\⏎x`, #6761).
static inline __attribute__((always_inline)) bool wf_skip_name_ends(const uint8_t* src, uint64_t p)
{
    const uint8_t c = src[p];
    bool ends = !wf_ident_char_lut[c] && c < 0x80u;
    if (BUSTER_UNLIKELY(ends && c == '\\'))
    {
        const uint64_t after = wf_after_splices(src, p);
        if (after == p)
        {
            ends = src[p + 1u] != 'u' && src[p + 1u] != 'U';
        }
        else
        {
            const uint8_t a = src[after];
            ends = !wf_ident_char_lut[a] && a < 0x80u && !(a == '\\' && (src[after + 1u] == 'u' || src[after + 1u] == 'U'));
        }
    }
    return ends;
}

// The directives of a conditional group, each at the number that a product gives its word.
enum
{
    WF_DIR_ELSE,
    WF_DIR_IF = 3,
    WF_DIR_IFNDEF,
    WF_DIR_IFDEF,
    WF_DIR_ELIF,
    WF_DIR_ENDIF,
    WF_DIR_OTHER,
};

// Which one the word at src[p] is.
static inline __attribute__((always_inline)) uint32_t wf_dir_word(const uint8_t* src, uint64_t p)
{
    static const uint64_t words[8] __attribute__((aligned(64))) = {
        [WF_DIR_ELSE] = UINT64_C(0x65736c65),
        [WF_DIR_IF] = UINT64_C(0x6669),
        [WF_DIR_IFNDEF] = UINT64_C(0x6665646e6669),
        [WF_DIR_IFDEF] = UINT64_C(0x6665646669),
        [WF_DIR_ELIF] = UINT64_C(0x66696c65),
        [WF_DIR_ENDIF] = UINT64_C(0x6669646e65),
    };
    uint64_t word = 0u;
    memcpy(&word, src + p, sizeof(word));
    const uint32_t len = (uint32_t)_tzcnt_u64(~(uint64_t)wf_name_mask(_mm512_loadu_si512((const void*)(src + p))));
    word = _bzhi_u64(word, (len < 8u ? len : 8u) * 8u); // which reads 8 bits of its count alone
    const uint32_t number = (uint32_t)((word * UINT64_C(0x389c1ccfafef1ac1)) >> 61);
    const bool ends = BUSTER_LIKELY(src[p + len] < (uint8_t)'\\') || wf_skip_name_ends(src, p + len);
    return words[number] == word && word != 0u && ends ? number : (uint32_t)WF_DIR_OTHER;
}

// mode 1: the group's #if or #elif was false, so an #elif or #else at its level may take an arm. Otherwise the taken arm
// ended at an #else or #elif, named by its third byte ('s' or 'i'), and the skip runs to the group's #endif (#5294).
static inline __attribute__((always_inline)) uint64_t wf_warp_inactive_if_impl(WfEngine* eng, uint64_t pos, uint64_t len, uint32_t mode, bool cr_seen_const)
{
    const bool allow_elif_else = mode == 1u;
    const uint8_t* const restrict src = eng->src;
    const uint64_t start_pos = pos;
    uint32_t nest = 0u;
    // pp_skip_else bit n: the group n levels into the skip has had its #else (#5294); level 0 is the group being
    // skipped, which has when its taken arm ended at an #else. Deeper groups keep theirs in pp_skip_deep.
    if (__builtin_expect(!allow_elif_else, 0))
    {
        // Level 0's bit is read only here, after a taken arm; with allow_elif_else its #else ends the skip.
        eng->pp_skip_else = mode == 's' ? 1u : 0u;
        if (__builtin_expect(eng->pp_if_stack[eng->pp_if_depth & 63u] == 2u, 0))
        {
            // The taken arm that this #else or #elif ends was entered by an #else (#5294): the caller has just
            // popped its level, whose byte stays behind.
            wf_cond_else_misplaced_cold(eng, mode, true);
        }
    }
    // Only a possible conditional needs a look back for comments to the last place known to lie outside one.
    // The source's BUSTER_WF_SRC_PAD zero bytes let the loads run past len.
    WfSkipLex lex = {
        .pos = pos,
        .settled = pos,
        .first = src[pos - 1u] == '\n',
    };
    bool done = false;
    __mmask64 stars = 0u; // whether there is any '*' since lex.settled
    const __m512i lookup = _mm512_broadcast_i32x4(
        cr_seen_const ? _mm_setr_epi8(1, 0, 0, '#', 0, '%', 0, 0, 0, 0, 0, 0, 0, 0, 0, 0)
                      : _mm_setr_epi8(1, 0, 0, '#', 0, '%', 0, 0, 0, 0, 0, 0, 0, '\r', 0, 0));
    const __m512i v_cr = _mm512_set1_epi8('\r');
    while (pos < len && !done)
    {
        if (cr_seen_const)
        {
            wf_cr_check_to(eng, pos);
        }
        const __m512i v = _mm512_loadu_si512((const void*)(src + pos));
        stars = _kor_mask64(stars, _mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('*')));
        uint64_t markers = (uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_shuffle_epi8(lookup, v));
        if (!cr_seen_const)
        {
            const uint64_t cr_m = (uint64_t)_mm512_mask_cmpeq_epi8_mask((__mmask64)markers, v, v_cr);
            if (BUSTER_UNLIKELY(cr_m != 0u))
            {
                if (eng->cur_cr_end == 0u)
                {
                    // The text's first one: this loop doesn't follow a limit, and few texts have it in a skipped group.
                    wf_on_cr_cold(eng, len);
                    continue;
                }
                markers &= ~cr_m;
            }
        }
        const uint64_t base = pos;
        pos += 64u;
        uint64_t names = wf_skip_name_candidates(src + base, markers);
        while (names != 0u && !done)
        {
            // The last marker up to and including this bit is the one that sent the carry.
            const uint64_t hpos = base + (63u - (uint64_t)_lzcnt_u64(markers & _blsmsk_u64(names)));
            const uint64_t name_bit = (uint64_t)_tzcnt_u64(names);
            uint64_t q = base + name_bit + 1u;
            names &= names - 1u;
            if (BUSTER_UNLIKELY(hpos >= len))
            {
                break;
            }
            if (BUSTER_UNLIKELY(src[hpos] == '%' || name_bit == 63u))
            {
                if (src[hpos] == '%')
                {
                    // A splice can split the digraph, blanks cannot (#5937).
                    q = wf_after_splices(src, hpos + 1u);
                    if (src[q] != ':')
                    {
                        continue;
                    }
                    q += 1u;
                }
                while (src[q] == ' ' || src[q] == '\t')
                {
                    q += 1u;
                }
            }
            const uint32_t prefix = wf_skip_prefix(src + q);
            if (prefix == 0u)
            {
                continue;
            }
            const bool plain = prefix != 4u && src[hpos - 1u] == '\n' && !wf_newline_maybe_escaped(src, hpos) && lex.settled <= hpos;
            if (BUSTER_UNLIKELY(!plain || (stars != 0u && wf_skip_maybe_in_comment(src, lex.settled, hpos))))
            {
                q = wf_skip_hash_name_cold(eng, src, len, hpos, q, &lex);
                if (BUSTER_UNLIKELY(eng->failed))
                {
                    pos = len;
                    done = true;
                    break;
                }
                if (q == 0u)
                {
                    if (lex.settled >= pos)
                    {
                        // The rest of these 64 bytes, and maybe more, lies in the comment or literal around this '#'.
                        pos = lex.settled;
                        break;
                    }
                    continue;
                }
            }
            lex.pos = hpos;
            lex.settled = hpos;
            lex.first = false;
            stars = _mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('*'));
            const uint32_t word = wf_dir_word(src, q);
            if (word >= WF_DIR_IF && word <= WF_DIR_IFDEF)
            {
                nest += 1u;
                if (__builtin_expect(nest < 64u, 1))
                {
                    eng->pp_skip_else &= ~(UINT64_C(1) << nest);
                }
                else
                {
                    (void)wf_skip_else_deep_cold(eng, nest, 0u);
                }
            }
            else if (BUSTER_UNLIKELY(word == WF_DIR_OTHER))
            {
                if (wf_splice_skip_name_cold(eng, q, hpos))
                {
                    pos = hpos;
                    lex.first = true;
                    break;
                }
            }
            else if (nest != 0u || !allow_elif_else)
            {
                if (word == WF_DIR_ENDIF)
                {
                    done = nest == 0u;
                    nest -= done ? 0u : 1u;
                    pos = done ? wf_skip_dir_line_end_fast(eng, q + 5u, len) : pos;
                }
                else
                {
                    // An #else or #elif that the skip passes over: none may follow its group's #else (#5294).
                    const bool is_else = word == WF_DIR_ELSE;
                    bool seen;
                    if (__builtin_expect(nest < 64u, 1))
                    {
                        const uint64_t bit = UINT64_C(1) << nest;
                        seen = (eng->pp_skip_else & bit) != 0u;
                        eng->pp_skip_else |= is_else ? bit : 0u;
                    }
                    else
                    {
                        seen = wf_skip_else_deep_cold(eng, nest, is_else ? 2u : 1u);
                    }
                    if (__builtin_expect(seen, 0))
                    {
                        wf_cond_misplaced_cold(eng, is_else ? BUSTER_WF_COND_ELSE : BUSTER_WF_COND_ELIF, true);
                    }
                }
            }
            else if (word == WF_DIR_ELIF)
            {
                uint64_t el_end = len;
                const bool cond_ok = wf_warp_eval_elif_cold(eng, q, len, &el_end);
                pos = el_end;
                if (BUSTER_UNLIKELY(eng->pp_if_counter_stop))
                {
                    // It read __COUNTER__ while text waits (#5317): stop the lex at its '#' and evaluate it there
                    // once the text is expanded (wf_lex_resume_elif_cold).
                    eng->pp_if_counter_stop = false;
                    eng->pp_elif_resume = true;
                    eng->lex_stopped_at_dir = true;
                    pos = hpos;
                    done = true;
                }
                else if (cond_ok)
                {
                    done = true;
                }
                else
                {
                    lex.pos = pos;
                    lex.settled = pos;
                    lex.first = true;
                    stars = 0u;
                    break;
                }
            }
            else
            {
                // The group ends, or its #else is taken.
                const bool is_else = word == WF_DIR_ELSE;
                pos = wf_skip_dir_line_end_fast(eng, q + (is_else ? 4u : 5u), len);
                if (BUSTER_UNLIKELY(eng->inc_depth > 0u && eng->pp_if_depth <= eng->inc_stack[eng->inc_depth].if_depth_base))
                {
                    wf_hdr_guard_note_cold(eng, is_else ? 0u : pos, is_else, false);
                }
                if (is_else)
                {
                    if (eng->pp_if_depth < 64u)
                    {
                        eng->pp_if_stack[eng->pp_if_depth++] = 2u;
                    }
                    else
                    {
                        wf_fail_cold(eng, "preprocessor #if nesting depth exceeded");
                    }
                    wf_census_dir(eng, WF_CDIR_ELSE);
                }
                done = true;
            }
        }
    }
    if (__builtin_expect(!done, 0))
    {
        wf_skip_unterminated_cold(eng, start_pos, len);
    }
    const uint64_t out_pos = pos < len ? pos : len;
#if BUSTER_WF_ENABLE_TRACE
    if (BUSTER_UNLIKELY(eng->census != NULL))
    {
        if (out_pos > start_pos)
        {
            eng->census->skip_group_bytes += out_pos - start_pos;
            uint64_t nl = 0u;
            for (uint64_t si = start_pos; si < out_pos; si += 1u)
            {
                if (src[si] == '\n')
                {
                    nl += 1u;
                }
            }
            eng->census->skip_group_lines += nl;
        }
    }
#endif
    return out_pos;
}

BUSTER_WF_COLD
static uint64_t wf_warp_inactive_if_cr_cold(WfEngine* eng, uint64_t pos, uint64_t len, uint32_t mode)
{
    return wf_warp_inactive_if_impl(eng, pos, len, mode, true);
}

BUSTER_WF_WARM_FE
static uint64_t wf_warp_inactive_if(WfEngine* eng, uint64_t pos, uint64_t len, uint32_t mode)
{
    return BUSTER_UNLIKELY(eng->cur_cr_end != 0u) ? wf_warp_inactive_if_cr_cold(eng, pos, len, mode)
                                             : wf_warp_inactive_if_impl(eng, pos, len, mode, false);
}

BUSTER_WF_WARM_FE
static uint64_t wf_scan_ident_end(const uint8_t* src, uint64_t p, uint64_t limit)
{
    uint64_t result;
    bool done = false;
    while (p < limit)
    {
        const __m512i v = _mm512_loadu_si512((const void*)(src + p));
        const uint64_t stop = ~(uint64_t)wf_name_mask(v);
        if (BUSTER_LIKELY(stop != 0u))
        {
            const uint64_t end = p + (uint64_t)__builtin_ctzll(stop);
            result = end < limit ? end : limit;
            done = true;
            break;
        }
        p += 64u;
    }
    if (!done)
    {
        result = limit;
    }
    return result;
}

// Whether nothing but blanks and comments stands from src[p], itself no blank or comment, to a directive line's end.
static inline bool wf_pp_line_ends(const uint8_t* src, uint64_t p, uint64_t next)
{
    return wf_pp_skip_ws(src, p, next) >= next;
}

// Whether src[p] begins an identifier: `$`, UTF-8 and a universal character name included, as in clang. The engine
// reads no macro names of the last two yet (#5915), and leaves the directive without effect.
BUSTER_WF_PRESERVE_COLD
static bool wf_pp_name_starts_cold(const uint8_t* src, uint64_t p, uint64_t next)
{
    const uint8_t c = p < next ? src[p] : 0u;
    return (wf_ident_char_lut[c] != 0u && (uint8_t)(c - '0') > 9u) || c >= 0x80u ||
           (c == '\\' && p + 1u < next && (src[p + 1u] == 'u' || src[p + 1u] == 'U'));
}

// The offset of the macro name behind an active #define, #undef, #ifdef or #ifndef, whose own name ends at q. A name
// that is missing or no identifier fails (#6340).
BUSTER_WF_PRESERVE_COLD
static uint64_t wf_pp_macro_name_cold(WfEngine* eng, uint64_t q, uint64_t next)
{
    const uint8_t* const src = eng->src;
    bool unclosed = false;
    const uint64_t p = wf_skip_hash_gap_cold(src, q, next, &unclosed);
    if (wf_pp_line_ends(src, p, next))
    {
        wf_fail_cold(eng, "macro name missing");
    }
    else if (!wf_pp_name_starts_cold(src, p, next))
    {
        wf_fail_cold(eng, "macro name must be an identifier");
    }
    return p;
}

// One past the name that starts at src[p], and any splices behind it. A '\\' is part of it only as the start of a universal
// character name; the splices between two characters are stepped over.
BUSTER_WF_PRESERVE_COLD
static uint64_t wf_pp_name_over_cold(const uint8_t* src, uint64_t p, uint64_t next)
{
    while (p < next && (wf_ident_char_lut[src[p]] != 0u || src[p] >= 0x80u || wf_pp_name_starts_cold(src, p, next)))
    {
        p = wf_spl_skip(src, p + 1u, next);
    }
    return p;
}

// Checks for trailing tokens after an active #ifdef or #ifndef macro name (#6761).
// Keeps ordinary GNU mode permissive and refuses in strict ANSI mode outside system headers,
// matching clang -std=c17 -pedantic-errors while accepting legal whitespace, comments and line splices.
BUSTER_WF_PRESERVE_COLD
static void wf_pp_cond_tail_cold(WfEngine* eng, uint64_t ns, uint64_t p, uint64_t next, bool is_ndef)
{
    const uint8_t* const src = eng->src;
    const uint64_t name_end = (p < next && (src[p] >= 0x80u || src[p] == '\\')) ? wf_pp_name_over_cold(src, ns, next) : p;
    bool unclosed = false;
    const uint64_t t = wf_skip_hash_gap_cold(src, name_end, next, &unclosed);
    if (unclosed)
    {
        wf_fail_cold(eng, "unterminated comment");
    }
    else if (t < next)
    {
        const uint8_t c = src[t];
        const bool is_eol = c == '\n' || (c == '\r' && (t + 1u >= next || src[t + 1u] == '\n'));
        bool is_line_cmt = false;
        if (c == '/')
        {
            const uint64_t s = wf_spl_skip(src, t + 1u, next);
            is_line_cmt = s < next && src[s] == '/';
        }
        if (!is_eol && !is_line_cmt)
        {
            if (eng->pp_inhibit_warnings || wf_pp_in_system_header_cold(eng))
            {
                // Let through, but do not record the header for another unit or search path (#6761).
                if (eng->hdr_rec_active)
                {
                    wf_hdr_rec_abort_cold(eng);
                }
            }
            else
            {
                wf_fail_cold(eng, is_ndef ? "extra tokens at end of #ifndef directive" : "extra tokens at end of #ifdef directive");
            }
        }
    }
}

// Whether the names at a[p, p_end) and b[q, q_end) are the same without their splices.
BUSTER_WF_PRESERVE_END_COLD
static bool wf_pp_name_same_cold(const uint8_t* a, uint64_t p, uint64_t p_end, const uint8_t* b, uint64_t q, uint64_t q_end)
{
    while (p < p_end && q < q_end && a[p] == b[q])
    {
        p = wf_spl_skip(a, p + 1u, p_end);
        q = wf_spl_skip(b, q + 1u, q_end);
    }
    return p >= p_end && q >= q_end;
}

// Checks the parameters of a function-like #define, whose '(' is at src[p - 1] (#6340, #6618). wf_pp_params_check takes
// the plain lists without duplicate candidates; comments, splices, `...`, `$`, duplicate names and long lists come here.
BUSTER_WF_PRESERVE_COLD
static void wf_pp_params_check_cold(WfEngine* eng, uint64_t p, uint64_t next)
{
    static const uint8_t va_args[] = "__VA_ARGS__";
    const uint8_t* const src = eng->src;
    const uint64_t list_start = p;
    const char* error = NULL;
    bool unclosed = false;
    bool open = true;
    bool first = true;
    uint64_t starts[64];
    uint64_t ends[64];
    uint32_t np = 0u;
    while (open)
    {
        p = wf_skip_hash_gap_cold(src, p, next, &unclosed);
        bool ellipsis = false;
        const bool named = wf_pp_name_starts_cold(src, p, next);
        if (named)
        {
            const uint64_t ps = p;
            const uint64_t pe = wf_pp_name_over_cold(src, p, next);
            if (wf_pp_name_same_cold(src, ps, pe, va_args, 0u, sizeof(va_args) - 1u))
            {
                error = "__VA_ARGS__ can only appear in the expansion of a C99 variadic macro";
            }
            for (uint32_t j = 0u; error == NULL && j < np; j += 1u)
            {
                if (wf_pp_name_same_cold(src, starts[j], ends[j], src, ps, pe))
                {
                    error = "duplicate macro parameter name";
                }
            }
            if (error == NULL && np == 64u)
            {
                // Rescan earlier parameters past the stack cache so >64 parameters still catch duplicates.
                bool u2 = false;
                uint64_t rp = wf_skip_hash_gap_cold(src, list_start, ps, &u2);
                while (error == NULL && rp < ps)
                {
                    if (wf_pp_name_starts_cold(src, rp, ps))
                    {
                        const uint64_t re = wf_pp_name_over_cold(src, rp, ps);
                        if (wf_pp_name_same_cold(src, rp, re, src, ps, pe))
                        {
                            error = "duplicate macro parameter name";
                        }
                        rp = re;
                    }
                    else
                    {
                        rp += 1u;
                    }
                    rp = wf_skip_hash_gap_cold(src, rp, ps, &u2);
                }
            }
            if (np < 64u)
            {
                starts[np] = ps;
                ends[np] = pe;
                np += 1u;
            }
            p = wf_skip_hash_gap_cold(src, pe, next, &unclosed);
        }
        if (error == NULL && p < next && src[p] == '.')
        {
            const uint64_t second = wf_spl_skip(src, p + 1u, next);
            const uint64_t third = wf_spl_skip(src, second + 1u, next);
            ellipsis = third < next && src[second] == '.' && src[third] == '.';
            p = ellipsis ? wf_skip_hash_gap_cold(src, third + 1u, next, &unclosed) : p;
        }
        const uint8_t c = p < next ? src[p] : 0u;
        if (error == NULL)
        {
            if (wf_pp_line_ends(src, p, next))
            {
                error = "missing ')' in macro parameter list";
            }
            else if (!named && !ellipsis && !(first && c == ')'))
            {
                error = "invalid token in macro parameter list";
            }
            else if (c != ')' && (ellipsis || c != ','))
            {
                error = ellipsis ? "missing ')' in macro parameter list" : "expected comma in macro parameter list";
            }
        }
        open = error == NULL && c == ',';
        first = false;
        p += 1u;
    }
    if (error != NULL)
    {
        wf_fail_cold(eng, error);
    }
}

// Whether a '#' may stand before src[name] in the body of the function-like macro whose parameters start at src[list] (#5921): a
// parameter, `__VA_ARGS__` for a `...` without a name, or `__VA_OPT__` in a variadic macro. The list is one that
// wf_pp_params_check accepted. *out_body is the place behind its ')'.
BUSTER_WF_PRESERVE_END_COLD
static bool wf_pp_names_param_cold(const uint8_t* src, uint64_t list, uint64_t name, uint64_t next, uint64_t* out_body)
{
    static const uint8_t va_args[] = "__VA_ARGS__";
    static const uint8_t va_opt[] = "__VA_OPT__";
    const uint64_t name_end = wf_pp_name_over_cold(src, name, next);
    bool unclosed = false;
    bool named = false;
    bool found = false;
    uint64_t p = wf_skip_hash_gap_cold(src, list, next, &unclosed);
    while (p < next && src[p] != ')')
    {
        if (wf_pp_name_starts_cold(src, p, next))
        {
            const uint64_t end = wf_pp_name_over_cold(src, p, next);
            found = found || wf_pp_name_same_cold(src, p, end, src, name, name_end);
            named = true;
            p = end;
        }
        else
        {
            if (src[p] == '.')
            {
                found = found || (!named && wf_pp_name_same_cold(src, name, name_end, va_args, 0u, sizeof(va_args) - 1u)) ||
                        wf_pp_name_same_cold(src, name, name_end, va_opt, 0u, sizeof(va_opt) - 1u);
                named = true; // the other two dots
            }
            else
            {
                named = false; // a comma
            }
            p += 1u;
        }
        p = wf_skip_hash_gap_cold(src, p, next, &unclosed);
    }
    *out_body = p < next ? p + 1u : next;
    return found && name < name_end;
}

// One past the preprocessing number that starts at src[p], and any splices behind it.
BUSTER_WF_PRESERVE_END_COLD
static uint64_t wf_pp_number_over_cold(const uint8_t* src, uint64_t p, uint64_t next, bool digit_seps)
{
    uint8_t last = 0u;
    bool more = true;
    while (more)
    {
        last = src[p];
        p = wf_spl_skip(src, p + 1u, next);
        const uint8_t c = p < next ? src[p] : 0u;
        const bool exponent = last == 'e' || last == 'E' || last == 'p' || last == 'P';
        if (c == '\'' && (digit_seps || BUSTER_WF_CXX))
        {
            const uint64_t q = wf_spl_skip(src, p + 1u, next);
            const uint8_t c1 = q < next ? src[q] : 0u;
            more = digit_seps ? wf_num_is_digit_sep_next(c1) : (wf_ident_char_lut[c1] != 0u);
            p = more ? q : p;
        }
        else
        {
            more = wf_ident_char_lut[c] != 0u || c == '.' || (exponent && (c == '+' || c == '-'));
        }
    }
    return p;
}

// Checks the '#' and '##' of a #define (#5921), whose text behind the name is src[p, next): no '##' at either end of the
// replacement list, and in a function-like macro a parameter behind each '#' (C17 6.10.3.2p1, 6.10.3.3p1). They hold for a
// macro that is never used, whose body nothing else reads. wf_pp_hashes_check settles nearly all of them by the text beside
// each; the others come here with everything that is wrong.
BUSTER_WF_PRESERVE_END_COLD
static void wf_pp_hashes_check_cold(WfEngine* eng, uint64_t p, uint64_t next)
{
    const uint8_t* const src = eng->src;
    const bool digit_seps = wf_pp_digit_seps_enabled(eng);
    const char* error = NULL;
    const bool function = src[p] == '(';
    const uint64_t list = p + 1u;
    bool unclosed = false;
    bool first = true;
    bool paste = false;
    if (function)
    {
        (void)wf_pp_names_param_cold(src, list, next, next, &p);
    }
    p = wf_skip_hash_gap_cold(src, p, next, &unclosed);
    while (error == NULL && !wf_pp_line_ends(src, p, next))
    {
        const uint8_t c = src[p];
        const uint64_t second = wf_spl_skip(src, p + 1u, next);
        const uint8_t c1 = second < next ? src[second] : 0u;
        paste = false;
        if (c == '"' || c == '\'')
        {
            p = wf_spl_literal(src, p, next).end;
        }
        else if ((uint8_t)(c - '0') <= 9u || (c == '.' && (uint8_t)(c1 - '0') <= 9u))
        {
            p = wf_pp_number_over_cold(src, p, next, digit_seps);
        }
        else if (wf_pp_name_starts_cold(src, p, next))
        {
            p = wf_pp_name_over_cold(src, p, next);
        }
        else if (c == '#' || (c == '%' && c1 == ':'))
        {
            // '#' and '##', or the digraphs '%:' and '%:%:'.
            p = c == '#' ? second : wf_spl_skip(src, second + 1u, next);
            const uint64_t fourth = c == '#' ? p : wf_spl_skip(src, p + 1u, next);
            paste = p < next && src[p] == c && (c == '#' || (fourth < next && src[fourth] == ':'));
            if (paste)
            {
                p = fourth + 1u;
                error = first ? "'##' cannot appear at start of macro expansion" : NULL;
            }
            else if (function)
            {
                uint64_t body = 0u;
                p = wf_skip_hash_gap_cold(src, p, next, &unclosed);
                error = wf_pp_names_param_cold(src, list, p, next, &body) ? NULL : "function-like macro '#' is not followed by a macro parameter";
            }
        }
        else
        {
            p = second;
        }
        first = false;
        p = wf_skip_hash_gap_cold(src, p, next, &unclosed);
    }
    if (error == NULL && paste)
    {
        error = "'##' cannot appear at end of macro expansion";
    }
    if (error != NULL)
    {
        wf_fail_cold(eng, error);
    }
}

// Refuses __VA_ARGS__ outside the replacement list of a C99 variadic (`...`) macro (C17 6.10.3p5, #6618).
// Called only when the macro's text has a "__" candidate (so 98% of #defines never enter this function).
BUSTER_WF_PRESERVE_END_COLD
static void wf_pp_va_args_check_cold(WfEngine* eng, uint64_t p, uint64_t next)
{
    static const uint8_t va_args[] = "__VA_ARGS__";
    const uint8_t* const src = eng->src;
    bool unclosed = false;
    bool has_c99_va = false;
    if (p < next && src[p] == '(')
    {
        p = wf_skip_hash_gap_cold(src, p + 1u, next, &unclosed);
        bool named = false;
        while (p < next && src[p] != ')')
        {
            if (wf_pp_name_starts_cold(src, p, next))
            {
                const uint64_t pe = wf_pp_name_over_cold(src, p, next);
                if (wf_pp_name_same_cold(src, p, pe, va_args, 0u, sizeof(va_args) - 1u))
                {
                    wf_fail_cold(eng, "__VA_ARGS__ can only appear in the expansion of a C99 variadic macro");
                }
                named = true;
                p = pe;
            }
            else if (src[p] == '.')
            {
                if (!named)
                {
                    has_c99_va = true;
                }
                named = true;
                p += 1u;
            }
            else
            {
                named = false;
                p += 1u;
            }
            p = wf_skip_hash_gap_cold(src, p, next, &unclosed);
        }
        p = p < next ? p + 1u : next;
    }
    if (!has_c99_va && !eng->failed)
    {
        const bool digit_seps = wf_pp_digit_seps_enabled(eng);
        p = wf_skip_hash_gap_cold(src, p, next, &unclosed);
        while (!eng->failed && !wf_pp_line_ends(src, p, next))
        {
            const uint8_t c = src[p];
            const uint64_t second = wf_spl_skip(src, p + 1u, next);
            const uint8_t c1 = second < next ? src[second] : 0u;
            if (c == '"' || c == '\'')
            {
                p = wf_spl_literal(src, p, next).end;
            }
            else if ((uint8_t)(c - '0') <= 9u || (c == '.' && (uint8_t)(c1 - '0') <= 9u))
            {
                p = wf_pp_number_over_cold(src, p, next, digit_seps);
            }
            else if (wf_pp_name_starts_cold(src, p, next))
            {
                const uint64_t pe = wf_pp_name_over_cold(src, p, next);
                if (wf_pp_name_same_cold(src, p, pe, va_args, 0u, sizeof(va_args) - 1u))
                {
                    wf_fail_cold(eng, "__VA_ARGS__ can only appear in the expansion of a C99 variadic macro");
                }
                p = pe;
            }
            else
            {
                p = second;
            }
            p = wf_skip_hash_gap_cold(src, p, next, &unclosed);
        }
    }
}

// One past the preprocessing token starting at src[p] (past any internal splices), for macro redefinition comparison (#6618).
BUSTER_WF_PRESERVE_END_COLD
static uint64_t wf_pp_redef_tok_over_cold(const uint8_t* src, uint64_t p, uint64_t next, bool digit_seps)
{
    uint64_t end = next;
    const uint8_t c0 = src[p];
    const uint64_t p1 = wf_spl_skip(src, p + 1u, next);
    const uint8_t c1 = p1 < next ? src[p1] : 0u;
    if (c0 == '"' || c0 == '\'')
    {
        end = wf_spl_literal(src, p, next).end;
    }
    else if ((uint8_t)(c0 - '0') <= 9u || (c0 == '.' && (uint8_t)(c1 - '0') <= 9u))
    {
        end = wf_pp_number_over_cold(src, p, next, digit_seps);
    }
    else if (wf_pp_name_starts_cold(src, p, next))
    {
        end = wf_pp_name_over_cold(src, p, next);
    }
    else
    {
        const uint64_t p2 = p1 < next ? wf_spl_skip(src, p1 + 1u, next) : next;
        const uint8_t c2 = p2 < next ? src[p2] : 0u;
        const uint64_t p3 = p2 < next ? wf_spl_skip(src, p2 + 1u, next) : next;
        const uint8_t c3 = p3 < next ? src[p3] : 0u;
        if (c0 == '%' && c1 == ':' && c2 == '%' && c3 == ':')
        {
            end = wf_spl_skip(src, p3 + 1u, next);
        }
        else if ((c0 == '.' && c1 == '.' && c2 == '.') ||
                 (c0 == '<' && c1 == '<' && c2 == '=') ||
                 (c0 == '>' && c1 == '>' && c2 == '='))
        {
            end = wf_spl_skip(src, p2 + 1u, next);
        }
#if BUSTER_WF_CXX
        else if ((c0 == '<' && c1 == '=' && c2 == '>') ||
                 (c0 == '-' && c1 == '>' && c2 == '*'))
        {
            end = wf_spl_skip(src, p2 + 1u, next);
        }
#endif
        else if ((c0 == '-' && (c1 == '>' || c1 == '-' || c1 == '=')) ||
                 (c0 == '+' && (c1 == '+' || c1 == '=')) ||
                 (c0 == '<' && (c1 == '<' || c1 == '=' || c1 == ':' || c1 == '%')) ||
                 (c0 == '>' && (c1 == '>' || c1 == '=')) ||
                 (c0 == '=' && c1 == '=') ||
                 (c0 == '!' && c1 == '=') ||
                 (c0 == '&' && (c1 == '&' || c1 == '=')) ||
                 (c0 == '|' && (c1 == '|' || c1 == '=')) ||
                 (c0 == '*' && c1 == '=') ||
                 (c0 == '/' && c1 == '=') ||
                 (c0 == '%' && (c1 == '=' || c1 == '>' || c1 == ':')) ||
                 (c0 == '^' && c1 == '=') ||
                 (c0 == '#' && c1 == '#') ||
                 (c0 == ':' && c1 == '>')
#if BUSTER_WF_CXX
                 || (c0 == ':' && c1 == ':') || (c0 == '.' && c1 == '*')
#endif
                 )
        {
            end = p2;
        }
        else
        {
            end = p1;
        }
    }
    return end;
}

// Whether two raw macro definitions (starting immediately after the macro name) are identical per C17 6.10.3p2 (#6618):
// same object/function kind, identical parameter spelling/variadicness, and identical replacement-list tokens and
// internal whitespace separation (leading/trailing whitespace and splice boundaries ignored). Zero allocation.
BUSTER_WF_PRESERVE_END_COLD
static bool wf_pp_redef_raw_same_cold(const uint8_t* a, uint64_t alen, const uint8_t* b, uint64_t blen, bool digit_seps)
{
    bool same = true;
    const bool a_func = alen > 0u && a[0] == '(';
    const bool b_func = blen > 0u && b[0] == '(';
    uint64_t pa = 0u;
    uint64_t pb = 0u;
    bool ua = false;
    bool ub = false;
    if (a_func != b_func)
    {
        same = false;
    }
    else if (a_func)
    {
        pa = wf_skip_hash_gap_cold(a, 1u, alen, &ua);
        pb = wf_skip_hash_gap_cold(b, 1u, blen, &ub);
        bool in_params = true;
        while (same && in_params)
        {
            const bool ea = pa >= alen || a[pa] == ')';
            const bool eb = pb >= blen || b[pb] == ')';
            if (ea || eb)
            {
                same = ea && eb;
                pa = pa < alen ? pa + 1u : alen;
                pb = pb < blen ? pb + 1u : blen;
                in_params = false;
            }
            else if (wf_pp_name_starts_cold(a, pa, alen) && wf_pp_name_starts_cold(b, pb, blen))
            {
                const uint64_t pae = wf_pp_name_over_cold(a, pa, alen);
                const uint64_t pbe = wf_pp_name_over_cold(b, pb, blen);
                same = wf_pp_name_same_cold(a, pa, pae, b, pb, pbe);
                pa = wf_skip_hash_gap_cold(a, pae, alen, &ua);
                pb = wf_skip_hash_gap_cold(b, pbe, blen, &ub);
            }
            else if (a[pa] == b[pb] && (a[pa] == ',' || a[pa] == '.'))
            {
                pa = wf_skip_hash_gap_cold(a, pa + 1u, alen, &ua);
                pb = wf_skip_hash_gap_cold(b, pb + 1u, blen, &ub);
            }
            else
            {
                same = false;
            }
        }
    }
    bool first_tok = true;
    while (same)
    {
        const uint64_t sa = wf_spl_skip(a, pa, alen);
        const uint64_t sb = wf_spl_skip(b, pb, blen);
        pa = wf_skip_hash_gap_cold(a, sa, alen, &ua);
        pb = wf_skip_hash_gap_cold(b, sb, blen, &ub);
        const bool gap_a = pa > sa;
        const bool gap_b = pb > sb;
        const bool enda = wf_pp_line_ends(a, pa, alen);
        const bool endb = wf_pp_line_ends(b, pb, blen);
        if (enda || endb)
        {
            same = enda && endb;
            break;
        }
        if (!first_tok && gap_a != gap_b)
        {
            same = false;
            break;
        }
        const uint64_t tae = wf_pp_redef_tok_over_cold(a, pa, alen, digit_seps);
        const uint64_t tbe = wf_pp_redef_tok_over_cold(b, pb, blen, digit_seps);
        same = wf_pp_name_same_cold(a, pa, tae, b, pb, tbe);
        pa = tae;
        pb = tbe;
        first_tok = false;
    }
    return same;
}

// An active line whose directive name is none C17 6.10 defines, nor one of the GNU directives clang accepts and this
// engine ignores (`#warning`, `#ident`, `#sccs`, `#assert`, `#unassert`): an invalid preprocessing directive, which
// clang refuses (#5564). A `#` with nothing but blanks and comments behind it is the null directive; one with anything
// else there, as `#@`, is none (#6340).
BUSTER_WF_PRESERVE_COLD
static void wf_pp_unknown_directive_cold(WfEngine* eng, const uint8_t* name, uint32_t len, uint64_t next)
{
    const bool known = (len == 7u && memcmp(name, "warning", 7u) == 0) || (len == 5u && memcmp(name, "ident", 5u) == 0) ||
                       (len == 4u && memcmp(name, "sccs", 4u) == 0) || (len == 6u && memcmp(name, "assert", 6u) == 0) ||
                       (len == 8u && memcmp(name, "unassert", 8u) == 0);
    if (len == 5u || len == 4u)
    {
        // The string of an #ident or #sccs is read only to refuse one left open, as clang does (#5894).
        const uint64_t end = (uint64_t)eng->cur_src_end;
        uint64_t p = wf_pp_skip_ws(eng->src, (uint64_t)(name - eng->src) + len, end);
        while (p < end && wf_ident_char_lut[eng->src[p]] != 0u) // an encoding prefix
        {
            p += 1u;
        }
        if (known && p < end && eng->src[p] == '"' && wf_spl_literal(eng->src, p, end).open)
        {
            wf_fail_cold(eng, wf_stray_reason('"'));
        }
    }
    if (len == 0u)
    {
        if (!wf_pp_line_ends(eng->src, (uint64_t)(name - eng->src), next))
        {
            wf_fail_cold(eng, "invalid preprocessing directive");
        }
    }
    else if (!known && !eng->failed)
    {
        const uint32_t cap = (uint32_t)sizeof(eng->fail_text) - 1u;
        const char* const head = "invalid preprocessing directive '#";
        const uint32_t hl = (uint32_t)strlen(head);
        const uint32_t nl = len < cap - hl - 1u ? len : cap - hl - 1u;
        memcpy(eng->fail_text, head, hl);
        memcpy(eng->fail_text + hl, name, nl);
        eng->fail_text[hl + nl] = '\'';
        eng->fail_text[hl + nl + 1u] = '\0';
        wf_fail_cold(eng, eng->fail_text);
    }
}

BUSTER_WF_PRESERVE_WARM_FE
static uint64_t wf_handle_directive_slow_cold(WfEngine* eng, uint64_t pos, uint64_t q, uint64_t next, uint32_t fkind)
{
    const uint8_t* const src = eng->src;
    const uint64_t len = (uint64_t)eng->cur_src_end;
    enum
    {
        DIR_NONE,
        DIR_DEFINE,
        DIR_IFDEF,
        DIR_IFNDEF,
        DIR_IF,
        DIR_ENDIF,
        DIR_ELSE,
        DIR_ERROR,
        DIR_INCLUDE,
        DIR_INCLUDE_NEXT,
        DIR_UNDEF,
        DIR_PRAGMA,
        DIR_LINE,
    };
    uint32_t kind = DIR_NONE;
    bool is_elif = false;
    bool unclosed = false;
    uint32_t unknown_len = 0u;
    uint64_t unknown_at = 0u;
    if (fkind != 0u)
    {
        if (next == 0u)
        {
            next = wf_warp_directive_line(eng, q, len);
        }
        kind = fkind <= 3u ? fkind : DIR_IF;
    }
    else
    {
        q = pos + 1u;
        while (q < len && (src[q] == ' ' || src[q] == '\t'))
        {
            q += 1u;
        }
        if (q < len && (src[q] == '\v' || src[q] == '\f' || src[q] == '\0' || src[q] == '/' || src[q] == '\\'))
        {
            q = wf_skip_hash_gap_cold(src, q, len, &unclosed);
            if (BUSTER_UNLIKELY(unclosed))
            {
                wf_fail_cold(eng, "unterminated comment");
            }
        }
        next = wf_warp_directive_line(eng, q, len);
        const uint64_t ds = q;
        if (q < len && src[q] >= '0' && src[q] <= '9')
        {
            // A GNU line marker: `# 100 "file" [flags]` is `#line 100 "file"` (#5613).
            kind = DIR_LINE;
        }
        else
        {
            while (q < next && wf_ident_char_lut[src[q]] != 0u)
            {
                q += 1u;
            }
            const uint32_t dlen = (uint32_t)(q - ds);
            if (dlen >= 2u)
            {
                switch (src[ds])
                {
                    case 'e':
                        if (dlen == 5u && memcmp(src + ds, "endif", 5u) == 0)
                        {
                            kind = DIR_ENDIF;
                        }
                        else if (dlen == 4u && (memcmp(src + ds, "else", 4u) == 0 || memcmp(src + ds, "elif", 4u) == 0))
                        {
                            kind = DIR_ELSE;
                            is_elif = src[ds + 2u] == 'i';
                        }
                        else if (dlen == 5u && memcmp(src + ds, "error", 5u) == 0)
                        {
                            kind = DIR_ERROR;
                        }
                        break;
                    case 'd':
                        if (dlen == 6u && memcmp(src + ds, "define", 6u) == 0)
                        {
                            kind = DIR_DEFINE;
                        }
                        break;
                    case 'i':
                        if (dlen == 5u && memcmp(src + ds, "ifdef", 5u) == 0)
                        {
                            kind = DIR_IFDEF;
                        }
                        else if (dlen == 6u && memcmp(src + ds, "ifndef", 6u) == 0)
                        {
                            kind = DIR_IFNDEF;
                        }
                        else if (dlen == 2u && src[ds + 1u] == 'f')
                        {
                            kind = DIR_IF;
                        }
                        else if (dlen == 7u && memcmp(src + ds, "include", 7u) == 0)
                        {
                            kind = DIR_INCLUDE;
                        }
                        else if (dlen == 12u && memcmp(src + ds, "include_next", 12u) == 0)
                        {
                            kind = DIR_INCLUDE_NEXT;
                        }
                        break;
                    case 'u':
                        if (dlen == 5u && memcmp(src + ds, "undef", 5u) == 0)
                        {
                            kind = DIR_UNDEF;
                        }
                        break;
                    case 'p':
                        if (dlen == 6u && memcmp(src + ds, "pragma", 6u) == 0)
                        {
                            kind = DIR_PRAGMA;
                        }
                        break;
                    case 'l':
                        if (dlen == 4u && memcmp(src + ds, "line", 4u) == 0)
                        {
                            kind = DIR_LINE;
                        }
                        break;
                    default:
                        break;
                }
            }
            if (BUSTER_UNLIKELY(src[q] == '$' || src[q] == '\\' || src[q] >= 0x80u) && wf_pp_name_starts_cold(src, q, next))
            {
                kind = DIR_NONE; // `#define$X` and `#undef\u00e9` name no directive
            }
            unknown_len = kind == DIR_NONE ? dlen : 0u;
            unknown_at = ds;
        }
    }

    // Each of these directives stops the lex once the tile already holds tokens.
    const bool stops = kind == DIR_DEFINE || kind == DIR_INCLUDE || kind == DIR_INCLUDE_NEXT || kind == DIR_UNDEF ||
                       kind == DIR_PRAGMA || kind == DIR_LINE;
    // A splice that joins inside the line (#5312): rewrite it, and go on from pos, where a splice moved before the '#'
    // or the '#' itself now starts it.
    const bool rewritten = !unclosed && wf_spl_line_may_splice(src, pos) && wf_splice_line_cold(eng, pos, true);
    uint64_t result = next;
    if (rewritten)
    {
        result = pos;
    }
    else if (stops && eng->tile->count > eng->lex_start_count)
    {
        eng->lex_stopped_at_dir = true;
        result = pos;
    }
    else
    {
        switch (kind)
        {
            case DIR_ENDIF:
                if (BUSTER_LIKELY(eng->inc_depth > 0u))
                {
                    const uint32_t ib = eng->inc_stack[eng->inc_depth].if_depth_base;
                    if (BUSTER_UNLIKELY(eng->pp_if_depth <= ib + 1u))
                    {
                        wf_hdr_guard_note_cold(eng, next, false, eng->pp_if_depth <= ib);
                    }
                }
                wf_cond_close(eng, BUSTER_WF_COND_ENDIF);
                break;
            case DIR_ELSE:
                if (BUSTER_LIKELY(eng->inc_depth > 0u))
                {
                    const uint32_t ib = eng->inc_stack[eng->inc_depth].if_depth_base;
                    if (BUSTER_UNLIKELY(eng->pp_if_depth <= ib + 1u))
                    {
                        wf_hdr_guard_note_cold(eng, 0u, true, eng->pp_if_depth <= ib);
                    }
                }
                wf_cond_close(eng, is_elif ? BUSTER_WF_COND_ELIF : BUSTER_WF_COND_ELSE);
                result = wf_warp_inactive_if(eng, next, len, is_elif ? 'i' : 's');
                break;
            case DIR_ERROR:
                wf_fail_cold(eng, "#error directive"); // a malformed #if before it stays the error (#5916)
                break;
            case DIR_DEFINE:
            {
                const uint64_t ns = wf_pp_macro_name_cold(eng, q, next); // past splices and comments too (#5968)
                const uint64_t p = wf_scan_ident_end(src, ns, next);
                const uint32_t nlen = (uint32_t)(p - ns);
                if (nlen > 0u && !eng->failed)
                {
                    wf_pp_define_full_cold(eng, ns, nlen, p, next);
                }
                break;
            }
            case DIR_IFDEF:
            case DIR_IFNDEF:
            {
                const uint64_t ns = wf_pp_macro_name_cold(eng, q, next);
                const uint64_t p = wf_scan_ident_end(src, ns, next);
                if (BUSTER_UNLIKELY(eng->pp_strict_ansi && !eng->failed))
                {
                    wf_pp_cond_tail_cold(eng, ns, p, next, kind == DIR_IFNDEF);
                }
                if (BUSTER_UNLIKELY(eng->failed))
                {
                    result = next;
                }
                else if (wf_is_macro_defined_src(eng, src + ns, (uint32_t)(p - ns)) == (kind == DIR_IFDEF))
                {
                    if (eng->pp_if_depth < 64u)
                    {
                        eng->pp_if_stack[eng->pp_if_depth++] = 1u;
                    }
                }
                else
                {
                    result = wf_warp_inactive_if(eng, next, len, 1u);
                }
                break;
            }
            case DIR_IF:
            {
                uint64_t p = wf_pp_skip_ws(src, q, next);
                int64_t cond = 0;
                if (p < next && (src[p] == '0' || src[p] == '1') &&
                    (p + 1u == next || src[p + 1u] == ' ' || src[p + 1u] == '\t' || src[p + 1u] == '\r' || src[p + 1u] == '\n' || src[p + 1u] == '/'))
                {
                    const uint64_t tail = wf_pp_skip_ws(src, p + 1u, next);
                    if (tail == next)
                    {
                        cond = (int64_t)(src[p] - '0');
                    }
                    else
                    {
                        bool ftrue = false;
                        cond = wf_try_eval_if_flat(eng, src + p, (uint32_t)(next - p), &ftrue)
                                   ? (int64_t)ftrue
                                   : wf_pp_eval_if_cold(eng, q, next);
                    }
                }
                else
                {
                    bool ftrue = false;
                    cond = (p < next && wf_try_eval_if_flat(eng, src + p, (uint32_t)(next - p), &ftrue))
                               ? (int64_t)ftrue
                               : wf_pp_eval_if_cold(eng, q, next);
                }
                if (BUSTER_UNLIKELY(eng->pp_if_counter_stop))
                {
                    // It read __COUNTER__ while text waits (#5317): stop at its '#', as #define does.
                    eng->pp_if_counter_stop = false;
                    eng->lex_stopped_at_dir = true;
                    result = pos;
                }
                else if (cond != 0)
                {
                    if (eng->pp_if_depth < 64u)
                    {
                        eng->pp_if_stack[eng->pp_if_depth++] = 1u;
                    }
                }
                else
                {
                    result = wf_warp_inactive_if(eng, next, len, 1u);
                }
                break;
            }
            case DIR_INCLUDE:
            case DIR_INCLUDE_NEXT:
                result = wf_pp_handle_include_cold(eng, q, next, kind == DIR_INCLUDE_NEXT);
                break;
            case DIR_UNDEF:
            {
                const uint64_t ns = wf_pp_macro_name_cold(eng, q, next);
                const uint64_t p = wf_scan_ident_end(src, ns, next);
                if (p > ns && !eng->failed)
                {
                    wf_unregister_define(eng, src + ns, (uint32_t)(p - ns));
                }
                break;
            }
            case DIR_PRAGMA:
                wf_pp_handle_pragma_cold(eng, q, next);
                break;
            case DIR_LINE:
                wf_pp_handle_line_cold(eng, q, next);
                break;
            default:
                wf_pp_unknown_directive_cold(eng, src + unknown_at, unknown_len, next);
                break;
        }
    }
    return result;
}

BUSTER_WF_WARM_FE __attribute__((noinline))
static bool wf_pp_tail_is_ws_or_comment(const uint8_t* src, uint64_t p, uint64_t line_end)
{
    bool result = true;
    const __m512i vsp = _mm512_set1_epi8(' ');
    const __m512i vtb = _mm512_set1_epi8('\t');
    const __m512i vcr = _mm512_set1_epi8('\r');
    const __m512i vst = _mm512_set1_epi8('*');
    const __m512i vsl = _mm512_set1_epi8('/');
    while (p < line_end)
    {
        const uint64_t rem_ws = line_end - p;
        const __m512i wv = _mm512_loadu_si512((const void*)(src + p));
        const uint64_t non_ws = ~(uint64_t)(_mm512_cmpeq_epi8_mask(wv, vsp) |
                                            _mm512_cmpeq_epi8_mask(wv, vtb) |
                                            _mm512_cmpeq_epi8_mask(wv, vcr));
        const uint64_t ws_lim = rem_ws < 64u ? rem_ws : 64u;
        const uint64_t ws_valid = ws_lim == 64u ? ~UINT64_C(0) : ((UINT64_C(1) << ws_lim) - 1u);
        const uint64_t nw_hit = non_ws & ws_valid;
        if (nw_hit == 0u)
        {
            p += ws_lim;
            continue;
        }
        p += (uint64_t)__builtin_ctzll(nw_hit);
        const uint8_t c = src[p];
        if (c == '/' && p + 1u < line_end)
        {
            if (src[p + 1u] == '/')
            {
                break;
            }
            if (src[p + 1u] == '*')
            {
                // Vectorized 64B AVX-512 /* ... */ closer scan (#5490 M2).
                p += 2u;
                bool closed = false;
                while (p + 1u < line_end)
                {
                    const uint64_t rem = (line_end - 1u) - p;
                    const uint64_t valid = rem >= 64u ? ~UINT64_C(0) : ((UINT64_C(1) << rem) - 1u);
                    const __m512i cv = _mm512_loadu_si512((const void*)(src + p));
                    const uint64_t ms = (uint64_t)_mm512_cmpeq_epi8_mask(cv, vst) & valid;
                    if (ms != 0u)
                    {
                        const uint64_t ml = (uint64_t)_mm512_cmpeq_epi8_mask(cv, vsl);
                        const uint64_t endm = ms & ((ml >> 1) | ((uint64_t)(p + 64u < line_end && src[p + 64u] == '/') << 63));
                        if (endm != 0u)
                        {
                            p += (uint64_t)__builtin_ctzll(endm) + 2u;
                            closed = true;
                            break;
                        }
                    }
                    p += 64u;
                }
                if (!closed)
                {
                    result = false;
                    break;
                }
                continue;
            }
        }
        result = false;
        break;
    }
    return result;
}

// The bytes of the splice at s[i] for the flat #if evaluator to skip, or 0: none, or one that may join (#5312), where
// the evaluator stops and refuses the line, and wf_pp_eval_if_cold reads it with its splices removed.
BUSTER_WF_PRESERVE_FE_COLD
static uint32_t wf_if_splice_skip_cold(const uint8_t* s, uint32_t i, uint32_t n)
{
    const uint32_t k = wf_spl_len(s, i, n);
    const uint64_t after = wf_spl_skip(s, i, n);
    const bool joins = i > 0u && wf_splice_joins(s[i - 1u], after < n ? s[after] : 0u);
    return joins ? 0u : k;
}

static inline uint32_t wf_if_ws_run_end(const uint8_t* s, uint32_t i, uint32_t n);

BUSTER_WF_PRESERVE_FE_COLD
static uint32_t wf_if_skip_cmt_cold(const uint8_t* s, uint32_t i, uint32_t n)
{
    uint32_t result;
    bool done = false;
    while (i < n)
    {
        const uint8_t c = s[i];
        if (c == ' ' || c == '\t')
        {
            i = wf_if_ws_run_end(s, i + 1u, n);
            continue;
        }
        if (c == '\r' || c == '\n')
        {
            i += 1u;
            continue;
        }
        if (c == '\\' && i + 1u < n)
        {
            // A splice after a blank joins nothing; any other may (#5312): wf_if_splice_skip_cold tells.
            const uint32_t k = s[i + 1u] == '\n' ? 2u : ((s[i + 1u] == '\r' && i + 2u < n && s[i + 2u] == '\n') ? 3u : 0u);
            if (k != 0u && (i == 0u || s[i - 1u] == ' ' || s[i - 1u] == '\t' || wf_if_splice_skip_cold(s, i, n) != 0u))
            {
                i += k;
                continue;
            }
        }
        if (c == '/' && i + 1u < n)
        {
            if (s[i + 1u] == '/')
            {
                result = n;
                done = true;
                break;
            }
            if (s[i + 1u] == '*')
            {
                i += 2u;
                while (i + 1u < n && !(s[i] == '*' && s[i + 1u] == '/'))
                {
                    i += 1u;
                }
                i = (i + 1u < n) ? (i + 2u) : n;
                continue;
            }
        }
        break;
    }
    if (!done)
    {
        result = i;
    }
    return result;
}

// The first byte at or after i (before n) that is not a space or a tab, or n.
static inline uint32_t wf_if_ws_run_end(const uint8_t* s, uint32_t i, uint32_t n)
{
    const __m512i vsp = _mm512_set1_epi8(' ');
    const __m512i vtab = _mm512_set1_epi8('\t');
    uint32_t r = n;
    while (i < n)
    {
        const __m512i v = _mm512_loadu_si512((const void*)(s + i));
        const uint64_t ws = (uint64_t)_kor_mask64(_mm512_cmpeq_epi8_mask(v, vsp), _mm512_cmpeq_epi8_mask(v, vtab));
        if (~ws != 0u)
        {
            const uint32_t e = i + (uint32_t)_tzcnt_u64(~ws);
            r = e < n ? e : n;
            break;
        }
        i += 64u;
    }
    return r;
}

// The end of the identifier or number characters ([A-Za-z0-9_$]) starting at i, or n. Source, spliced
// lines and pasted tokens all have at least 64 readable bytes past their end. Only bytes before n count.
static inline uint32_t wf_name_end_padded(const uint8_t* s, uint32_t i, uint32_t n)
{
    uint32_t r = n;
    while (i < n)
    {
        const __m512i v = _mm512_loadu_si512((const void*)(s + i));
        const uint64_t stop = ~(uint64_t)wf_name_mask(v);
        if (stop != 0u)
        {
            const uint32_t e = i + (uint32_t)_tzcnt_u64(stop);
            r = e < n ? e : n;
            break;
        }
        i += 64u;
    }
    return r;
}

static inline uint32_t wf_if_skip_ws(const uint8_t* s, uint32_t i, uint32_t n)
{
    if (i < n && (s[i] == ' ' || s[i] == '\t'))
    {
        i += 1u;
        if (i < n && (s[i] == ' ' || s[i] == '\t'))
        {
            i = wf_if_ws_run_end(s, i + 1u, n);
        }
    }
    if (BUSTER_UNLIKELY(i < n && (s[i] == '/' || s[i] == '\\' || s[i] == '\r' || s[i] == '\n')))
    {
        i = wf_if_skip_cmt_cold(s, i, n);
    }
    return i;
}

BUSTER_WF_WARM_FE
static bool wf_if_parse_atom_val(WfEngine* eng, const uint8_t* s, uint32_t* io_i, uint32_t n, int64_t* out_val)
{
    bool result;
    bool done = false;
    uint32_t i = *io_i;
    const uint32_t ns = i;
    i = wf_name_end_padded(s, i, n);
    uint32_t len = i - ns;
    *io_i = i;
    if (len == 0u)
    {
        result = false;
    }
    else
    {
        if ((uint8_t)(s[ns] - '0') <= 9u)
        {
            while (len > 1u && (s[ns + len - 1u] == 'L' || s[ns + len - 1u] == 'l'))
            {
                len -= 1u;
            }
            uint32_t u32 = 0u;
            if (BUSTER_UNLIKELY(i < n && s[i] == '\'' && wf_pp_digit_seps_enabled(eng)))
            {
                result = false;
                done = true;
            }
            else if (len == 1u)
            {
                u32 = (uint32_t)(s[ns] - '0');
            }
            else if (i < n && wf_num_is_sign(s[i]) && (s[i - 1u] | 0x20u) == 'e')
            {
                // The sign is part of the number (#5913), which wf_pp_eval_if_cold refuses.
                result = false;
                done = true;
            }
            else if (len == 2u && s[ns] != '0' && (uint8_t)(s[ns + 1u] - '0') <= 9u)
            {
                u32 = (uint32_t)(s[ns] - '0') * 10u + (uint32_t)(s[ns + 1u] - '0');
            }
            else if (len >= 3u && wf_parse_int_3p_fast(s + ns, len, &u32))
            {
            }
            else if (len >= 9u && len <= 10u && s[ns] != '0')
            {
                uint64_t acc = 0u;
                for (uint32_t k = 0u; k < len; k += 1u)
                {
                    const uint32_t d = (uint32_t)(s[ns + k] - '0');
                    if (d > 9u)
                    {
                        result = false;
                        done = true;
                        break;
                    }
                    acc = acc * 10u + d;
                }
                if (!done)
                {
                    if (acc > UINT64_C(0x7fffffff))
                    {
                        result = false;
                        done = true;
                    }
                    else
                    {
                        u32 = (uint32_t)acc;
                    }
                }
            }
            else
            {
                result = false;
                done = true;
            }
            if (!done)
            {
                *out_val = (int64_t)(uint64_t)u32;
                result = true;
            }
        }
        else
        {
            // `1 + defined` has a value for no name (C17 6.10.1p1).
            result = !(len == 7u && memcmp(s + ns, "defined", 7u) == 0) && wf_pp_if_name_value(eng, s, ns, len, io_i, out_val);
        }
    }
    return result;
}

// The queries of a #if. The first BUSTER_WF_IF_QUERIES have an answer (wf_pp_eval_has_query_cold). clang or gcc answers the others in
// C, and this engine doesn't: `defined` says no, but a line that asks it first goes on to name the query, as in
// `defined(__has_c_attribute) && __has_c_attribute(nodiscard)`, and clang's own headers ask `__building_module(...)` behind
// `__has_feature(modules) &&`. The answer is 0.
#define BUSTER_WF_IF_QUERIES 6u
typedef struct WfIfQuery WfIfQuery;
struct WfIfQuery
{
    char name[32];
    uint32_t len;
};
#define BUSTER_WF_IF_QUERY(name) { name, (uint32_t)(sizeof(name) - 1u) }
static const WfIfQuery wf_if_query_names[] = {
    BUSTER_WF_IF_QUERY("__has_include"),
    BUSTER_WF_IF_QUERY("__has_include_next"),
    BUSTER_WF_IF_QUERY("__has_feature"),
    BUSTER_WF_IF_QUERY("__has_extension"),
    BUSTER_WF_IF_QUERY("__has_attribute"),
    BUSTER_WF_IF_QUERY("__has_builtin"),
    BUSTER_WF_IF_QUERY("__has_c_attribute"),
    BUSTER_WF_IF_QUERY("__has_cpp_attribute"),
    BUSTER_WF_IF_QUERY("__has_embed"),
    BUSTER_WF_IF_QUERY("__has_warning"),
    BUSTER_WF_IF_QUERY("__has_declspec_attribute"),
    BUSTER_WF_IF_QUERY("__has_constexpr_builtin"),
    BUSTER_WF_IF_QUERY("__is_identifier"),
    BUSTER_WF_IF_QUERY("__building_module"),
    BUSTER_WF_IF_QUERY("__is_target_arch"),
    BUSTER_WF_IF_QUERY("__is_target_vendor"),
    BUSTER_WF_IF_QUERY("__is_target_os"),
    BUSTER_WF_IF_QUERY("__is_target_environment"),
    BUSTER_WF_IF_QUERY("__is_target_variant_os"),
    BUSTER_WF_IF_QUERY("__is_target_variant_environment"),
};
#undef BUSTER_WF_IF_QUERY

// The place of the len bytes at name in wf_if_query_names, or UINT32_MAX. Each of those names has a place of its own in the table, by a product of
// its length and its bytes 4 to 11.
BUSTER_WF_WARM_FE
static uint32_t wf_if_query(const uint8_t* name, uint32_t len)
{
    static const uint8_t places[32] = { 5, 0, 4, 11, 10, 0, 2, 0, 18, 0, 19, 0, 7, 3, 1, 0, 16, 0, 15, 13, 14, 17, 12, 0, 8, 0, 0, 0, 20, 0, 9, 6 };
    uint32_t result = UINT32_MAX;
    if (len >= 11u && len < sizeof(wf_if_query_names[0].name))
    {
        uint64_t word = 0u;
        memcpy(&word, name + 4u, sizeof(word));
        const uint32_t place = places[((_bzhi_u64(word, (len - 4u) * 8u) + len) * UINT64_C(0xf42fe1b42626fb93)) >> 59];
        const WfIfQuery* const query = &wf_if_query_names[place != 0u ? place - 1u : 0u];
        const __m256i given = _mm256_maskz_loadu_epi8(_bzhi_u32(UINT32_MAX, len), name);
        const bool same = _mm256_cmpneq_epi8_mask(given, _mm256_loadu_si256((const __m256i*)query->name)) == 0u;
        result = place != 0u && same ? place - 1u : UINT32_MAX;
    }
    return result;
}

// The text behind the operand, in parentheses, that starts at s[p] or behind blanks there, if it is one that the query can have: a name
// without a macro, or <header> or "header". Otherwise 0, and wf_pp_eval_if_cold has to read the line, as it does for a header if the
// unit writes a depfile, which lists what the search finds whether or not the answer counts (#5301).
BUSTER_WF_END_OZ
static uint32_t wf_if_query_end(WfEngine* eng, const uint8_t* s, uint32_t p, uint32_t n, uint32_t query)
{
    p = wf_if_skip_ws(s, p, n);
    bool ok = !(eng->dep_track && query < 2u) && p < n && s[p] == '(';
    p = ok ? wf_if_skip_ws(s, p + 1u, n) : n;
    const uint32_t operand = p;
    if (ok && query < 2u)
    {
        const uint8_t close = p < n && s[p] == '<' ? '>' : '"';
        ok = p < n && (s[p] == '<' || s[p] == '"');
        p += ok ? 1u : 0u;
        while (ok && p < n && s[p] != close)
        {
            ok = s[p] != '\\' && s[p] != '\n';
            p += 1u;
        }
        p += 1u;
    }
    else if (ok)
    {
        p = wf_name_end_padded(s, p, n);
        ok = p != operand && !wf_num_digit(s[operand]) && !wf_pp_if_name_is_macro(eng, s + operand, p - operand);
    }
    p = ok ? wf_if_skip_ws(s, p, n) : n;
    return p < n && s[p] == ')' ? p + 1u : 0u;
}

// The text behind the query at s[i], whose answer doesn't count, or 0. clang's <stddef.h> has
// `defined(__MVS__) && __has_include_next(<stddef.h>)`, and the search for the header costs more than the rest of the line.
BUSTER_WF_END_OZ
static uint32_t wf_if_dead_query_cold(WfEngine* eng, const uint8_t* s, uint32_t i, uint32_t n)
{
    const uint32_t end = wf_name_end_padded(s, i, n);
    const uint32_t query = wf_if_query(s + i, end - i);
    return query != UINT32_MAX && wf_pp_if_dead_query_ok(eng, s + i, end - i, query) ? wf_if_query_end(eng, s, end, n, query) : 0u;
}

// Where a name or a decimal number without a point ends that starts at i, or 0 if it isn't a plain operand: another number, or a
// macro that isn't an integer. A name that isn't a macro is 0 (C17 6.10.1p4).
static inline uint32_t wf_if_plain_operand(WfEngine* eng, const uint8_t* s, uint32_t i, uint32_t n)
{
    const uint32_t end = wf_name_end_padded(s, i, n);
    bool ok = end != i;
    if (ok && wf_num_digit(s[i]))
    {
        const uint8_t suffix = (uint8_t)(s[end - 1u] | 0x20u);
        const uint32_t digits = end - i - (suffix == 'l' || suffix == 'u' ? 1u : 0u);
        ok = digits == 1u || (digits <= 18u && s[i] != '0');
        for (uint32_t k = 0u; k < digits && ok; k += 1u)
        {
            ok = wf_num_digit(s[i + k]);
        }
        ok = ok && !(end < n && (s[end] == '.' || s[end] == '\''));
    }
    else if (ok)
    {
        int64_t value = 0;
        ok = wf_try_get_macro_int_exact(eng, s + i, end - i, &value) || wf_pp_if_name_is_operand(eng, s + i, end - i);
    }
    return ok ? end : 0u;
}

// Where the call at i ends whose `(` is at open, or 0. Its arguments are plain operands, or it is a query (wf_if_dead_query_cold).
BUSTER_WF_END_OZ
static uint32_t wf_if_dead_call_end(WfEngine* eng, const uint8_t* s, uint32_t i, uint32_t name_end, uint32_t open, uint32_t n)
{
    // `__has_include_next(<stddef.h>)` is the most frequent of these: a name that starts as the queries do is looked up as one first.
    const bool query = name_end - i > 8u && s[i] == '_' && s[i + 2u] == 'h' && s[i + 5u] == '_';
    uint32_t end = query ? wf_if_dead_query_cold(eng, s, i, n) : 0u;
    uint32_t args = 0u;
    uint32_t at = open;
    uint32_t arg = 0u;
    uint32_t arg_end = 0u;
    bool more = end == 0u;
    while (more)
    {
        arg = wf_if_skip_ws(s, at + 1u, n);
        arg_end = arg < n ? wf_if_plain_operand(eng, s, arg, n) : 0u;
        at = arg_end != 0u ? wf_if_skip_ws(s, arg_end, n) : n;
        args += 1u;
        more = at < n && s[at] == ',';
    }
    if (end != 0u)
    {
    }
    else if (at < n && s[at] == ')' && wf_pp_if_call_has_form(eng, s + i, name_end - i, args, s + arg, arg_end - arg))
    {
        end = at + 1u;
    }
    else if (!query)
    {
        end = wf_if_dead_query_cold(eng, s, i, n);
    }
    return end;
}

static inline bool wf_if_is_blank(uint8_t c)
{
    return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

#define BUSTER_WF_IF_SHORT 512u
// A condition's words and operator characters without its blanks: a word is 'a', and at[] has the low eight bits of where each stands.
// Zeros end it.
typedef struct WfIfWords
{
    uint8_t text[BUSTER_WF_IF_SHORT + 64u + 8u];
    uint8_t at[BUSTER_WF_IF_SHORT + 64u];
    uint32_t far; // the first that stands behind byte 255
} WfIfWords;

static inline __attribute__((always_inline)) uint32_t wf_if_at(const WfIfWords* w, uint32_t p)
{
    return w->at[p] + (p >= w->far ? 256u : 0u);
}

// Takes the comments that start at the bits SLASH of the block at s[base] out of a condition of n bytes: returns the bits that belong to one, and
// where the last of them ends in *io_end. A division has no comment's second character. False in *ok for a comment without an end.
BUSTER_WF_WARM_FE
static uint64_t wf_if_comments(const uint8_t* s, uint32_t n, uint32_t base, uint64_t slash, uint32_t* io_end, bool* ok)
{
    uint64_t hidden = *io_end > base ? _bzhi_u64(UINT64_MAX, *io_end - base < 64u ? *io_end - base : 64u) : 0u;
    slash &= ~hidden;
    while (slash != 0u)
    {
        const uint32_t from = base + (uint32_t)_tzcnt_u64(slash);
        const uint8_t second = s[from + 1u];
        uint32_t close = second == '/' ? n : from;
        if (second == '*')
        {
            close = from + 2u;
            while (close + 1u < n && !(s[close] == '*' && s[close + 1u] == '/'))
            {
                close += 1u;
            }
            *ok = *ok && close + 1u < n;
            close += 2u;
        }
        if (close != from)
        {
            *io_end = close;
            hidden |= _bzhi_u64(UINT64_MAX, close - base < 64u ? close - base : 64u) & ~_bzhi_u64(UINT64_MAX, from - base);
        }
        slash = _blsr_u64(slash) & ~hidden;
    }
    return hidden;
}

// Packs the n bytes at s, at most BUSTER_WF_IF_SHORT. Comments are blanks. False for a splice that joins what stands beside it, and for a comment in
// a line that has a header's name, which could hold the comment's first characters.
static inline __attribute__((always_inline)) bool wf_if_pack(const uint8_t* s, uint32_t n, WfIfWords* to)
{
    static const uint8_t iota[64] __attribute__((aligned(64))) = {
        0,  1,  2,  3,  4,  5,  6,  7,  8,  9,  10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31,
        32, 33, 34, 35, 36, 37, 38, 39, 40, 41, 42, 43, 44, 45, 46, 47, 48, 49, 50, 51, 52, 53, 54, 55, 56, 57, 58, 59, 60, 61, 62, 63,
    };
    const __m512i blanks = _mm512_broadcast_i32x4(_mm_setr_epi8(' ', 0, 0, 0, 0, 0, 0, 0, 0, '\t', '\n', 0, 0, '\r', 0, 0));
    __m512i places = _mm512_load_si512((const void*)iota);
    uint32_t count = 0u;
    uint32_t comment = 0u; // where the last comment ends
    uint64_t before = 0u;  // whether the byte before this block belongs to a word
    bool ok = true;
    to->far = UINT32_MAX;
    for (uint32_t base = 0u; base < n; base += 64u)
    {
        to->far = base == 256u ? count : to->far;
        const __m512i v = _mm512_loadu_si512((const void*)(s + base));
        uint64_t line = _bzhi_u64(UINT64_MAX, n - base < 64u ? n - base : 64u);
        const uint64_t slash = (uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('/')) & line;
        if (BUSTER_UNLIKELY(slash != 0u || comment > base))
        {
            line &= ~wf_if_comments(s, n, base, slash, &comment, &ok);
        }
        // A backslash is a splice, or it stands in a character constant, right behind the quote.
        const uint64_t backslash = (uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('\\')) & line;
        uint64_t blank = (uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_shuffle_epi8(blanks, v));
        if (BUSTER_UNLIKELY(backslash != 0u))
        {
            uint64_t splices = backslash & ~((uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('\'')) << 1);
            blank |= splices;
            for (; splices != 0u; splices = _blsr_u64(splices))
            {
                const uint32_t at = base + (uint32_t)_tzcnt_u64(splices);
                const uint32_t next = at + 1u + (s[at + 1u] == '\r');
                ok = ok && s[next] == '\n' && next < n && ((at != 0u && wf_if_is_blank(s[at - 1u])) || wf_if_is_blank(s[next + 1u]));
            }
        }
        const uint64_t word = (uint64_t)wf_name_mask(v) & line;
        const uint64_t starts = (word & ~((word << 1) | before)) | (line & ~word & ~blank);
        const __m512i packed = _mm512_maskz_compress_epi8((__mmask64)starts, _mm512_mask_mov_epi8(v, (__mmask64)word, _mm512_set1_epi8('a')));
        _mm512_storeu_si512((void*)(to->text + count), packed);
        _mm512_storeu_si512((void*)(to->at + count), _mm512_maskz_compress_epi8((__mmask64)starts, places));
        count += (uint32_t)__builtin_popcountll(starts);
        before = word >> 63;
        places = _mm512_add_epi8(places, _mm512_set1_epi8(64));
    }
    memset(to->text + count, 0, 8u);
    for (uint32_t i = 0u; i < count && comment != 0u && ok; i += 1u)
    {
        ok = to->text[i] != '"' && !(to->text[i] == '(' && to->text[i + 1u] == '<');
    }
    return ok;
}

// The value of the operand that starts at text[*io_p], a word: a number, a name or a call. COUNTS is whether the value matters. For
// another only its form is looked at.
static inline __attribute__((always_inline)) bool wf_if_operand(WfEngine* eng, const uint8_t* s, uint32_t n, const WfIfWords* w, uint32_t* io_p, bool counts, int64_t* out)
{
    uint32_t p = *io_p;
    const uint32_t at = wf_if_at(w, p);
    uint32_t end = wf_name_end_padded(s, at, n);
    const uint32_t len = end - at;
    bool ok = w->text[p] == 'a';
    *io_p = p + 1u;
    if (ok && (uint8_t)(s[at] - '0') <= 9u)
    {
        end = at;
        *out = s[at] - '0';
        ok = len == 1u || (wf_if_parse_atom_val(eng, s, &end, n, out) && end == at + len);
    }
    else if (ok && w->text[p + 1u] != '(')
    {
        ok = !(len == 7u && memcmp(s + at, "defined", 7u) == 0) && (wf_try_get_macro_int_exact(eng, s + at, len, out) || wf_pp_if_name_value(eng, s, at, len, &end, out));
    }
    else if (ok)
    {
        ok = wf_pp_if_call(eng, s, at, len, wf_if_at(w, p + 1u), n, counts, &end, out);
        while (ok && w->text[p] != 0u && wf_if_at(w, p) < end)
        {
            p += 1u;
        }
        *io_p = p;
    }
    return ok;
}

// Where the character constant ends whose first quote is at s[at], or 0 if it isn't one character, `\0` or `\xff`. A wide one has an L in front.
static uint32_t wf_if_character(const uint8_t* s, uint32_t at, bool wide, int64_t* out)
{
    uint32_t p = at + 1u;
    uint32_t value = s[p];
    bool ok = value >= ' ' && value < 0x7fu && value != '\'';
    if (value == '\\')
    {
        const bool hex = s[p + 1u] == 'x';
        const uint32_t first = p + (hex ? 2u : 1u);
        const uint32_t base = hex ? 16u : 8u;
        p = first;
        value = 0u;
        uint32_t digit = (uint32_t)wf_hex_lut[s[p]] - 1u; // the largest number where there is none
        while (digit < base && p < first + (hex ? 2u : 3u))
        {
            value = value * base + digit;
            p += 1u;
            digit = (uint32_t)wf_hex_lut[s[p]] - 1u;
        }
        ok = p != first && value <= 0xffu;
    }
    else
    {
        p += 1u;
    }
    *out = wide ? (int64_t)value : (int64_t)(int8_t)value;
    return ok && s[p] == '\'' ? p + 1u : 0u;
}

// Evaluates `defined X` or `defined(X)`, with or without a '!' in front, if the n bytes at s have nothing else: a quarter of all conditions. False
// for anything else.
static inline __attribute__((always_inline)) bool wf_if_one_defined(WfEngine* eng, const uint8_t* s, uint32_t n, bool* out_true)
{
    const uint32_t negated = s[0] == '!' ? 1u : 0u;
    uint64_t key = 0u;
    memcpy(&key, s + negated, sizeof(key));
    bool ok = _bzhi_u64(key, 56u) == UINT64_C(0x64656e69666564);
    if (ok)
    {
        uint32_t p = negated + 7u;
        p += s[p] == ' ' ? 1u : 0u;
        const uint32_t closes = s[p] == '(' ? 1u : 0u;
        p += closes;
        const uint32_t len = (uint32_t)_tzcnt_u64(~(uint64_t)wf_name_mask(_mm512_loadu_si512((const void*)(s + p))));
        const uint32_t end = p + len + closes;
        ok = p != negated + 7u && len - 1u < 63u && (closes == 0u || s[end - 1u] == ')') && end + (s[end] == '\r' ? 1u : 0u) == n && !wf_num_digit(s[p]);
        if (ok)
        {
            *out_true = wf_is_macro_defined_src(eng, s + p, len) != (negated != 0u);
        }
    }
    return ok;
}

// Evaluates a #if's condition, the n bytes at s: operands with ! before them, comparisons of two of them or of a sum of two with a third,
// && and ||, groups in parentheses, and one ?:. An operand is `defined X`, `defined(X)`, a name, a number or a call. Nearly all conditions
// of our corpora's headers have no more than that. The words and operators are packed to one string first. False if the condition has
// anything else, or is wrong.
BUSTER_WF_WARM_FE
static bool wf_if_short(WfEngine* eng, const uint8_t* s, uint32_t n, bool* out_true)
{
    WfIfWords w;
    bool ok = wf_if_pack(s, n, &w);
    const uint8_t* const text = w.text;
    uint32_t p = 0u;
    uint32_t depth = 0u; // the open parentheses; the next four have a bit for each, and bit 0 for the whole
    uint32_t any = 0u;   // an operand of || so far is true
    uint32_t all = 1u;   // every operand of && so far is true
    uint32_t inverted = 0u;
    uint32_t idle = 0u; // the value doesn't matter
    uint32_t choice = 0u; // 1 behind a '?', 2 behind its ':'
    bool chosen = false;
    bool left = false;
    bool more = ok;
    // The `defined` that the condition starts with, up to another operand: most conditions have nothing else.
    bool plain = ok;
    while (plain)
    {
        const uint32_t negated = text[p] == '!' ? 1u : 0u;
        const uint32_t word = p + negated;
        uint64_t key = 0u;
        memcpy(&key, s + wf_if_at(&w, word), sizeof(key));
        plain = _bzhi_u64(key, 56u) == UINT64_C(0x64656e69666564) && wf_ident_char_lut[key >> 56] == 0u && text[word] == 'a';
        if (plain)
        {
            const uint32_t closes = text[word + 1u] == '(' ? 1u : 0u;
            const uint32_t name = wf_if_at(&w, word + 1u + closes);
            const uint32_t behind = word + 2u + 2u * closes;
            const uint8_t c = text[behind];
            const bool joined = (c == '&' || c == '|') && text[behind + 1u] == c && w.at[behind + 1u] == w.at[behind] + 1u;
            plain = text[word + 1u + closes] == 'a' && (closes == 0u || text[word + 3u] == ')') && !wf_num_digit(s[name]) && (joined || c == 0u);
            if (plain)
            {
                const bool counts = (all & ~any) != 0u;
                const bool truth = counts && wf_is_macro_defined_src(eng, s + name, wf_name_end_padded(s, name, n) - name);
                all &= (uint32_t)(truth != (negated != 0u));
                any |= c == '|' ? all : 0u;
                all |= c == '|' ? 1u : 0u;
                p = behind + 2u;
                more = joined;
                plain = joined;
            }
        }
    }
    while (more)
    {
        uint32_t negated = 0u;
        const uint32_t first = p;
        while (text[p] == '!')
        {
            negated ^= 1u;
            p += 1u;
        }
        const bool bare = p == first; // `!a - b` is (!a) - b, and `!!a == b` is (!!a) == b
        const bool counts = ((((all & ~any) & ~idle) >> depth) & 1u) != 0u;
        const uint32_t open = text[p] == '(' ? 1u : 0u;
        const uint8_t third = text[p + 2u];
        const bool sum = open != 0u && text[p + 1u] == 'a' && (third == '+' || third == '-') && text[p + 3u] == 'a' && text[p + 4u] == ')';
        if (open != 0u && !sum)
        {
            depth += 1u;
            p += 1u;
            ok = depth < 32u;
            any &= ~(1u << (depth & 31u));
            all |= 1u << (depth & 31u);
            inverted = (inverted & ~(1u << (depth & 31u))) | negated << (depth & 31u);
            idle = (idle & ~(1u << (depth & 31u))) | (uint32_t)!counts << (depth & 31u);
            more = ok;
        }
        else
        {
            p += open;
            const uint32_t at = wf_if_at(&w, p);
            uint64_t key = 0u;
            memcpy(&key, s + at, sizeof(key));
            bool truth = false;
            if (text[p] == 'a' && _bzhi_u64(key, 56u) == UINT64_C(0x64656e69666564) && wf_ident_char_lut[key >> 56] == 0u)
            {
                const uint32_t inner = text[p + 1u] == '(' ? 1u : 0u;
                const uint32_t name = wf_if_at(&w, p + 1u + inner);
                const uint32_t len = wf_name_end_padded(s, name, n) - name;
                ok = !sum && text[p + 1u + inner] == 'a' && (inner == 0u || text[p + 3u] == ')') && (uint8_t)(s[name] - '0') > 9u;
                truth = ok && counts && wf_is_macro_defined_src(eng, s + name, len);
                p += 2u + 2u * inner;
            }
            else
            {
                int64_t value = 0;
                ok = wf_if_operand(eng, s, n, &w, &p, counts, &value);
                if (ok && (text[p] == '+' || text[p] == '-'))
                {
                    ok = open != 0u || bare;
                    const bool minus = text[p] == '-';
                    int64_t other = 0;
                    p += 1u;
                    ok = ok && wf_if_operand(eng, s, n, &w, &p, counts, &other);
                    value = minus ? value - other : value + other;
                }
                ok = ok && (open == 0u || text[p] == ')');
                p += open;
                const uint8_t c = text[p];
                truth = value != 0;
                if (ok && (c == '=' || c == '!' || c == '<' || c == '>'))
                {
                    const bool equal = text[p + 1u] == '=' && w.at[p + 1u] == w.at[p] + 1u;
                    p += equal ? 2u : 1u;
                    const bool minus = text[p] == '-';
                    p += minus;
                    int64_t right = 0;
                    ok = bare && (equal || c == '<' || c == '>') && wf_if_operand(eng, s, n, &w, &p, counts, &right);
                    right = minus ? -right : right;
                    truth = c == '=' ? value == right : (c == '!' ? value != right : (c == '<' ? (value < right || (equal && value == right)) : (value > right || (equal && value == right))));
                }
            }
            all &= ~((uint32_t)(truth == (negated != 0u)) << depth);
            while (ok && text[p] == ')')
            {
                const uint32_t group = (((any | all) ^ inverted) >> depth) & 1u;
                ok = depth != 0u;
                depth -= ok ? 1u : 0u;
                all &= ~((group ^ 1u) << depth);
                p += 1u;
            }
            const uint8_t c = text[p];
            more = ok && c != 0u;
            if (more)
            {
                const bool twice = text[p + 1u] == c && w.at[p + 1u] == w.at[p] + 1u;
                if (twice && (c == '&' || c == '|'))
                {
                    const uint32_t bit = 1u << depth;
                    any |= c == '|' ? all & bit : 0u;
                    all |= c == '|' ? bit : 0u;
                    p += 2u;
                }
                else if (depth == 0u && c == (choice == 0u ? '?' : ':') && choice < 2u)
                {
                    const bool value = ((any | all) & 1u) != 0u;
                    chosen = choice == 0u ? value : chosen;
                    left = value;
                    idle = (uint32_t)(choice == 0u ? !chosen : chosen);
                    choice += 1u;
                    any = 0u;
                    all = 1u;
                    p += 1u;
                }
                else
                {
                    ok = false;
                    more = false;
                }
            }
        }
    }
    const bool value = ((any | all) & 1u) != 0u;
    *out_true = choice == 2u && chosen ? left : value;
    return ok && depth == 0u && choice != 1u;
}

// The precedence of `#if`'s binary operators, 0 for any other token. `?:` is 2, the comma 1 and a prefix operator 13.
#define BUSTER_WF_PP_PREC_PREFIX 13u
static const uint8_t wf_pp_prec[WF_TOK_PERCENT + 1] = {
    [WF_TOK_LOR] = 3u,
    [WF_TOK_LAND] = 4u,
    [WF_TOK_BITOR] = 5u,
    [WF_TOK_BITXOR] = 6u,
    [WF_TOK_AMP] = 7u,
    [WF_TOK_EQ] = 8u,
    [WF_TOK_NE] = 8u,
    [WF_TOK_LT] = 9u,
    [WF_TOK_LE] = 9u,
    [WF_TOK_GT] = 9u,
    [WF_TOK_GE] = 9u,
    [WF_TOK_SHL] = 10u,
    [WF_TOK_SHR] = 10u,
    [WF_TOK_PLUS] = 11u,
    [WF_TOK_MINUS] = 11u,
    [WF_TOK_STAR] = 12u,
    [WF_TOK_SLASH] = 12u,
    [WF_TOK_PERCENT] = 12u,
};

static inline uint32_t wf_pp_binop_prec(uint8_t tok)
{
    return tok <= WF_TOK_PERCENT ? wf_pp_prec[tok] : 0u;
}

// An operator of a condition that waits for the operand behind it, or an open parenthesis.
typedef struct WfIfPending WfIfPending;
struct WfIfPending
{
    int64_t left;  // the value in front of it, of a ':' the one between '?' and it
    uint8_t op;    // its token
    uint8_t level; // how strongly it binds: 0 a parenthesis, 1 a '?' without its ':', 2 a ':', 3 to 12 as in wf_pp_prec, 13 in front of its operand
    bool idle;     // nobody asks for its value
    bool chosen;   // of a '?' and its ':', whether the condition holds
};

// The binary operator at text[p], and how many characters it has. WF_TOK_EOF for anything else, such as `+=` or `->`.
static inline __attribute__((always_inline)) uint8_t wf_if_binary(const WfIfWords* w, uint32_t p, uint32_t* size)
{
    // What a character is alone, twice in a row, and with a '=' behind it.
    static const uint8_t operators[128][3] __attribute__((aligned(64))) = {
        ['!'] = { WF_TOK_EOF, WF_TOK_EOF, WF_TOK_NE },
        ['%'] = { WF_TOK_PERCENT, WF_TOK_EOF, WF_TOK_EOF },
        ['&'] = { WF_TOK_AMP, WF_TOK_LAND, WF_TOK_EOF },
        ['*'] = { WF_TOK_STAR, WF_TOK_EOF, WF_TOK_EOF },
        ['+'] = { WF_TOK_PLUS, WF_TOK_EOF, WF_TOK_EOF },
        ['-'] = { WF_TOK_MINUS, WF_TOK_EOF, WF_TOK_EOF },
        ['/'] = { WF_TOK_SLASH, WF_TOK_EOF, WF_TOK_EOF },
        ['<'] = { WF_TOK_LT, WF_TOK_SHL, WF_TOK_LE },
        ['='] = { WF_TOK_EOF, WF_TOK_EQ, WF_TOK_EOF },
        ['>'] = { WF_TOK_GT, WF_TOK_SHR, WF_TOK_GE },
        ['^'] = { WF_TOK_BITXOR, WF_TOK_EOF, WF_TOK_EOF },
        ['|'] = { WF_TOK_BITOR, WF_TOK_LOR, WF_TOK_EOF },
    };
    const uint8_t c = w->text[p];
    const uint8_t next = wf_if_at(w, p + 1u) == wf_if_at(w, p) + 1u ? w->text[p + 1u] : (uint8_t)0u;
    const uint8_t third = next != 0u && wf_if_at(w, p + 2u) == wf_if_at(w, p) + 2u ? w->text[p + 2u] : (uint8_t)0u;
    const uint32_t form = next == c ? 1u : (next == '=' ? 2u : 0u);
    // `<<=`, `<=>`, `->` and the digraphs `<:`, `<%`, `%:` and `%>` are tokens of their own.
    const bool longer = form != 0u ? third == (form == 1u ? '=' : '>') : (c == '<' && (next == ':' || next == '%')) || (c == '%' && (next == ':' || next == '>')) || (c == '-' && next == '>');
    *size = form != 0u ? 2u : 1u;
    return c < 128u && !longer ? operators[c][form] : (uint8_t)WF_TOK_EOF;
}

// Gives the value of a pending operator whose right side is *value. False for what the general evaluator has to say something about.
static inline bool wf_if_apply(const WfIfPending* o, int64_t* value)
{
    const int64_t a = o->left;
    const int64_t b = *value;
    int64_t r = 0;
    bool ok = true;
    if (o->idle)
    {
    }
    else if (o->level == BUSTER_WF_PP_PREC_PREFIX)
    {
        ok = o->op != WF_TOK_MINUS || b != INT64_MIN;
        r = o->op == WF_TOK_LNOT ? b == 0 : (o->op == WF_TOK_BITNOT ? ~b : (o->op == WF_TOK_MINUS && ok ? -b : b));
    }
    else if (o->op == WF_TOK_COLON)
    {
        r = o->chosen ? a : b;
    }
    else if (o->op == WF_TOK_LOR || o->op == WF_TOK_LAND)
    {
        r = o->op == WF_TOK_LOR ? a != 0 || b != 0 : a != 0 && b != 0;
    }
    else
    {
        ok = wf_int_signed64(o->op, a, b, &r);
    }
    *value = r;
    return ok;
}

// Evaluates a condition that wf_if_short leaves: operators of every level, a `?:` anywhere, and the values of groups. Those that wait for their right
// side are on a stack, and what doesn't count is only looked at for its form. False if the condition has anything else, is wrong, or needs unsigned
// numbers: wf_pp_eval_if_cold evaluates it, or says what is wrong with it.
#define BUSTER_WF_IF_PENDING 32u
BUSTER_WF_WARM_FE
static bool wf_if_tree(WfEngine* eng, const uint8_t* s, uint32_t n, bool* out_true)
{
    WfIfWords w;
    WfIfPending stack[BUSTER_WF_IF_PENDING];
    uint32_t count = 0u;
    uint32_t p = 0u;
    int64_t value = 0;
    bool idle = false; // the value doesn't matter here
    bool ok = n <= BUSTER_WF_IF_SHORT && wf_if_pack(s, n, &w);
    bool more = ok;
    while (more)
    {
        const uint8_t c = w.text[p];
        const uint32_t prefix = c == '!' ? WF_TOK_LNOT : (c == '~' ? WF_TOK_BITNOT : (c == '-' ? WF_TOK_MINUS : (c == '+' ? WF_TOK_PLUS : WF_TOK_EOF)));
        if (c == '(' || prefix != WF_TOK_EOF)
        {
            // `--` and `++` are tokens of their own.
            const bool twice = (c == '-' || c == '+') && w.text[p + 1u] == c && wf_if_at(&w, p + 1u) == wf_if_at(&w, p) + 1u;
            stack[count] = (WfIfPending){ .op = (uint8_t)prefix, .level = c == '(' ? 0u : BUSTER_WF_PP_PREC_PREFIX, .idle = idle };
            ok = count + 1u < BUSTER_WF_IF_PENDING && !twice;
            count += 1u;
            p += 1u;
            more = ok;
        }
        else
        {
            const uint32_t at = wf_if_at(&w, p);
            uint64_t key = 0u;
            memcpy(&key, s + at, sizeof(key));
            if (c == 'a' && _bzhi_u64(key, 56u) == UINT64_C(0x64656e69666564) && wf_ident_char_lut[key >> 56] == 0u)
            {
                const uint32_t inner = w.text[p + 1u] == '(' ? 1u : 0u;
                const uint32_t name = wf_if_at(&w, p + 1u + inner);
                ok = w.text[p + 1u + inner] == 'a' && (inner == 0u || w.text[p + 3u] == ')') && (uint8_t)(s[name] - '0') > 9u;
                value = ok && !idle && wf_is_macro_defined_src(eng, s + name, wf_name_end_padded(s, name, n) - name);
                p += 2u + 2u * inner;
            }
            else if (c == '\'' || (c == 'a' && s[at] == 'L' && s[at + 1u] == '\''))
            {
                const uint32_t end = wf_if_character(s, at + (c == 'a' ? 1u : 0u), c == 'a', &value);
                ok = end != 0u;
                while (ok && w.text[p] != 0u && wf_if_at(&w, p) < end)
                {
                    p += 1u;
                }
            }
            else
            {
                ok = wf_if_operand(eng, s, n, &w, &p, !idle, &value);
            }
            // The operators that this operand ends, up to one that wants another operand.
            bool wants = false;
            while (ok && !wants && more)
            {
                const uint8_t next = w.text[p];
                uint32_t size = 1u;
                const uint8_t op = next == '?' ? WF_TOK_QUESTION : (next == 0u || next == ')' || next == ':' ? WF_TOK_EOF : wf_if_binary(&w, p, &size));
                const uint32_t level = next == '?' ? 1u : wf_pp_binop_prec(op);
                const uint32_t floor = next == '?' ? 3u : (level != 0u ? level : 2u);
                ok = level != 0u || next == 0u || next == ')' || next == ':';
                while (ok && count != 0u && stack[count - 1u].level >= floor)
                {
                    count -= 1u;
                    ok = wf_if_apply(stack + count, &value);
                    idle = stack[count].idle;
                }
                WfIfPending* const top = count != 0u ? stack + count - 1u : NULL;
                p += size;
                if (next == 0u)
                {
                    ok = ok && count == 0u;
                    more = false;
                }
                else if (next == ')')
                {
                    ok = ok && top != NULL && top->level == 0u;
                    idle = ok && top->idle;
                    count -= ok ? 1u : 0u;
                }
                else if (next == ':')
                {
                    ok = ok && top != NULL && top->level == 1u;
                    if (ok)
                    {
                        top->left = value;
                        top->op = WF_TOK_COLON;
                        top->level = 2u;
                        idle = top->idle || top->chosen;
                    }
                    wants = true;
                }
                else if (ok)
                {
                    ok = count + 1u < BUSTER_WF_IF_PENDING;
                    stack[count] = (WfIfPending){ .left = value, .op = op, .level = (uint8_t)level, .idle = idle, .chosen = value != 0 };
                    count += 1u;
                    idle = idle || (op == WF_TOK_LOR ? value != 0 : ((op == WF_TOK_LAND || op == WF_TOK_QUESTION) && value == 0));
                    wants = true;
                }
            }
            more = more && ok;
        }
    }
    *out_true = value != 0;
    return ok;
}

// The value of a #if's or an #elif's condition, the n bytes at s, if one of the readers above takes it. A header that is being recorded
// notes the names that they look up.
BUSTER_WF_WARM_FE
static bool wf_try_eval_if_flat(WfEngine* eng, const uint8_t* s, uint32_t n, bool* out_true)
{
    bool ok = false;
    ok = wf_if_one_defined(eng, s, n, out_true) || (BUSTER_LIKELY(n <= BUSTER_WF_IF_SHORT) && wf_if_short(eng, s, n, out_true));
    return ok || wf_if_tree(eng, s, n, out_true);
}

#if BUSTER_WF_ENABLE_TRACE
BUSTER_WF_PRESERVE_COLD
static void wf_census_dir_line_cold(WfEngine* eng, const uint8_t* src, uint64_t hp, uint64_t len)
{
    bool done = false;
    uint64_t q = hp;
    while (q < len && wf_ident_char_lut[src[q]] != 0u)
    {
        q += 1u;
    }
    const uint32_t dlen = (uint32_t)(q - hp);
    const bool will_stop = eng->tile->count > eng->lex_start_count;
    uint32_t kind = WF_CDIR_OTHER;
    if (dlen == 6u && memcmp(src + hp, "define", 6u) == 0)
    {
        if (will_stop)
        {
            done = true;
        }
        else
        {
            kind = WF_CDIR_DEFINE;
        }
    }
    else if (dlen == 5u && memcmp(src + hp, "undef", 5u) == 0)
    {
        if (will_stop)
        {
            done = true;
        }
        else
        {
            kind = WF_CDIR_UNDEF;
        }
    }
    else if (dlen == 7u && memcmp(src + hp, "include", 7u) == 0)
    {
        if (will_stop)
        {
            done = true;
        }
        else
        {
            kind = WF_CDIR_INCLUDE;
        }
    }
    else if (dlen == 12u && memcmp(src + hp, "include_next", 12u) == 0)
    {
        if (will_stop)
        {
            done = true;
        }
        else
        {
            kind = WF_CDIR_INCLUDE_NEXT;
        }
    }
    else if (dlen == 6u && memcmp(src + hp, "pragma", 6u) == 0)
    {
        if (will_stop)
        {
            done = true;
        }
        else
        {
            kind = WF_CDIR_PRAGMA;
        }
    }
    else if (dlen == 4u && memcmp(src + hp, "line", 4u) == 0)
    {
        if (will_stop)
        {
            done = true;
        }
        else
        {
            kind = WF_CDIR_OTHER;
        }
    }
    else if (dlen == 2u && memcmp(src + hp, "if", 2u) == 0)
    {
        kind = WF_CDIR_IF;
    }
    else if (dlen == 5u && memcmp(src + hp, "ifdef", 5u) == 0)
    {
        kind = WF_CDIR_IFDEF;
    }
    else if (dlen == 6u && memcmp(src + hp, "ifndef", 6u) == 0)
    {
        kind = WF_CDIR_IFNDEF;
    }
    else if (dlen == 4u && memcmp(src + hp, "elif", 4u) == 0)
    {
        kind = WF_CDIR_ELIF;
    }
    else if (dlen == 4u && memcmp(src + hp, "else", 4u) == 0)
    {
        kind = WF_CDIR_ELSE;
    }
    else if (dlen == 5u && memcmp(src + hp, "endif", 5u) == 0)
    {
        kind = WF_CDIR_ENDIF;
    }
    if (!done)
    {
        wf_census_dir(eng, kind);
    }
}
#endif

BUSTER_WF_WARM_FE
static bool wf_line_has_unclosed_bc_slow(__m512i v, uint64_t m_nl, uint64_t m_sl)
{
    bool result;
    const uint64_t before_nl = (m_nl & (0u - m_nl)) - 1u;
    const uint64_t m_st = (uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('*'));
    const uint64_t m_op = (m_sl & (m_st >> 1)) & before_nl;
    if (BUSTER_LIKELY(m_op == 0u))
    {
        result = false;
    }
    else
    {
        const uint64_t m_lc = (m_sl & (m_sl >> 1)) & before_nl;
        if (m_lc != 0u && (m_lc & (0u - m_lc)) < (m_op & (0u - m_op)))
        {
            // A `//` ends the line, unless a string holds it: `#define A "//" /* the comment goes on`.
            const uint64_t quotes = (uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('"')) | (uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('\''));
            result = (quotes & (_blsi_u64(m_lc) - 1u)) != 0u;
        }
        else
        {
            const uint64_t m_cl = ((m_st << 1) & m_sl) & before_nl;
            const uint32_t lo = (uint32_t)(64u - _lzcnt_u64(m_op));
            const uint32_t lc = (uint32_t)(64u - _lzcnt_u64(m_cl));
            result = !(lc >= lo + 3u && (m_op & (m_cl | (m_cl >> 2))) == 0u);
        }
    }
    return result;
}

static inline __attribute__((always_inline)) bool wf_line_has_unclosed_bc(__m512i v, uint64_t m_nl, uint64_t m_sl)
{
    bool result;
    const uint64_t before_nl = (m_nl & (0u - m_nl)) - 1u;
    if (BUSTER_LIKELY((m_sl & before_nl) == 0u))
    {
        result = false;
    }
    else
    {
        result = wf_line_has_unclosed_bc_slow(v, m_nl, m_sl);
    }
    return result;
}

// Out-of-line slash-comment tail validator for <=64B directive lines (#5490 M1/M3): keeps hot inline tail check tiny.
BUSTER_WF_WARM_FE __attribute__((noinline))
static bool wf_tail_mask_slash_slow(
    const uint8_t* p, __m512i v, uint64_t m_ws, uint64_t m_sl, uint32_t first_nw, uint32_t nl_off)
{
    bool result = false;
    if (first_nw + 1u < nl_off)
    {
        if (p[first_nw + 1u] == '/')
        {
            result = true;
        }
        else if (p[first_nw + 1u] == '*')
        {
            const uint64_t m_st = (uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('*'));
            const uint64_t cl_after = ((m_st << 1) & m_sl) & ((first_nw <= 60u) ? (~UINT64_C(0) << (first_nw + 3u)) : 0u);
            if (cl_after != 0u)
            {
                const uint32_t eb = (uint32_t)__builtin_ctzll(cl_after) + 1u;
                if (eb <= nl_off && (eb >= nl_off || (eb + (uint32_t)_tzcnt_u64((~m_ws) >> eb)) >= nl_off))
                {
                    result = true;
                }
            }
            if (!result)
            {
                result = wf_pp_tail_is_ws_or_comment(p, first_nw, nl_off);
            }
        }
    }
    return result;
}

// Branchless bitmask check: are bytes [off .. nl_off) in loaded 64B chunk `v` only horizontal ws / comment?
static inline __attribute__((always_inline)) bool wf_tail_mask_ws_or_cmt(
    const uint8_t* p, __m512i v, uint64_t m_ws, uint64_t m_sl, uint32_t off, uint32_t nl_off)
{
    bool result;
    if (BUSTER_LIKELY(off >= nl_off))
    {
        result = true;
    }
    else
    {
        const uint32_t first_nw = off + (uint32_t)_tzcnt_u64((~m_ws) >> off);
        if (BUSTER_LIKELY(first_nw >= nl_off))
        {
            result = true;
        }
        else if (BUSTER_LIKELY(p[first_nw] != '/'))
        {
            result = false;
        }
        else
        {
            result = wf_tail_mask_slash_slow(p, v, m_ws, m_sl, first_nw, nl_off);
        }
    }
    return result;
}

// Branchless 16B SSE2 skip over 1..16 horizontal spaces/tabs (#5490 M1): out-of-line, called only when src[p] <= ' '.
BUSTER_WF_WARM_FE __attribute__((noinline))
static uint64_t wf_skip_htab_simd16(const uint8_t* src, uint64_t p, uint64_t len)
{
    const __m128i vsp = _mm_set1_epi8(' ');
    const __m128i vtb = _mm_set1_epi8('\t');
    while (p < len)
    {
        const __m128i vw = _mm_loadu_si128((const __m128i*)(src + p));
        const uint32_t m = (uint32_t)_mm_movemask_epi8(
            _mm_or_si128(_mm_cmpeq_epi8(vw, vsp), _mm_cmpeq_epi8(vw, vtb)));
        const uint32_t non_ws = (~m) & 0xffffu;
        if (BUSTER_LIKELY(non_ws != 0u))
        {
            p += (uint64_t)_tzcnt_u32(non_ws);
            break;
        }
        p += 16u;
    }
    return p < len ? p : len;
}

// Out-of-line classifier for non-HAS_INT >=3-char numeric literals (U/u suffix, >10 core digits, etc.) (#5490 M3a).
BUSTER_WF_WARM_FE __attribute__((noinline))
static bool wf_num_is_lazy_non_int_slow(const uint8_t* vp, uint32_t vlen)
{
    uint32_t dlen = vlen;
    while (dlen > 1u && (vp[dlen - 1u] == 'L' || vp[dlen - 1u] == 'l'))
    {
        dlen -= 1u;
    }
    const bool has_u = (dlen > 1u && (vp[dlen - 1u] == 'U' || vp[dlen - 1u] == 'u'));
    return has_u || dlen > 10u || (dlen == vlen && !(vlen >= 9u && vlen <= 10u && vp[0] != '0'));
}

// Fast classifier for <=64B clean #define lines (#5490 M3a/M3b): classifies empty, plain 31-bit int,
// 1-token ident alias (!= __LINE__), and 1-token U/wide numeric literal (proven not HAS_INT) directly from ZMM `v`.
static inline __attribute__((always_inline)) bool wf_classify_define_le64(
    const uint8_t* line, __m512i v, uint64_t stop, uint64_t m_sl, uint64_t is_ident_start,
    uint32_t nlen, uint32_t nl_off, uint64_t q, uint32_t* out_kind, uint32_t* out_a, uint32_t* out_b)
{
    bool ok = false;
    if (nlen == nl_off)
    {
        *out_kind = BUSTER_WF_DEF_KIND_EMPTY;
        *out_a = 0u;
        *out_b = 0u;
        ok = true;
    }
    else if (line[nlen] == ' ' || line[nlen] == '\t')
    {
        const uint64_t m_ws = (uint64_t)(_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8(' ')) |
                                         _mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('\t')) |
                                         _mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('\r')));
        const uint32_t vp_off = nlen + (uint32_t)_tzcnt_u64((~m_ws) >> nlen);
        if (vp_off >= nl_off || (line[vp_off] == '/' && wf_tail_mask_ws_or_cmt(line, v, m_ws, m_sl, vp_off, nl_off)))
        {
            *out_kind = BUSTER_WF_DEF_KIND_EMPTY;
            *out_a = 0u;
            *out_b = 0u;
            ok = true;
        }
        else if ((uint8_t)(line[vp_off] - '0') <= 9u)
        {
            const uint32_t vlen = (uint32_t)_tzcnt_u64(stop >> vp_off);
            if (wf_tail_mask_ws_or_cmt(line, v, m_ws, m_sl, vp_off + vlen, nl_off))
            {
                const uint8_t* const vp = line + vp_off;
                if (vlen == 1u)
                {
                    *out_kind = BUSTER_WF_DEF_KIND_INT;
                    *out_a = (uint32_t)(vp[0] - '0');
                    *out_b = 0u;
                    ok = true;
                }
                else if (vp[0] == '0')
                {
                    // A multi-byte number starting with 0 keeps its spelling through the lazy parser (#5448).
                    *out_kind = BUSTER_WF_DEF_KIND_LAZY;
                    *out_a = (uint32_t)(q + nlen);
                    *out_b = nl_off + 1u - nlen;
                    ok = true;
                }
                else if (vlen == 2u)
                {
                    if (vp[0] != '0' && (uint8_t)(vp[1] - '0') <= 9u)
                    {
                        *out_kind = BUSTER_WF_DEF_KIND_INT;
                        *out_a = (uint32_t)(vp[0] - '0') * 10u + (uint32_t)(vp[1] - '0');
                        *out_b = 0u;
                        ok = true;
                    }
                    else if (vp[1] == 'U' || vp[1] == 'u')
                    {
                        *out_kind = BUSTER_WF_DEF_KIND_LAZY;
                        *out_a = (uint32_t)(q + nlen);
                        *out_b = nl_off + 1u - nlen;
                        ok = true;
                    }
                }
                else
                {
                    uint32_t val = 0u;
                    if (wf_parse_int_3p_fast(vp, vlen, &val))
                    {
                        *out_kind = BUSTER_WF_DEF_KIND_INT;
                        *out_a = val;
                        *out_b = 0u;
                        ok = true;
                    }
                    else if (wf_num_is_lazy_non_int_slow(vp, vlen))
                    {
                        *out_kind = BUSTER_WF_DEF_KIND_LAZY;
                        *out_a = (uint32_t)(q + nlen);
                        *out_b = nl_off + 1u - nlen;
                        ok = true;
                    }
                }
            }
        }
        else if (((is_ident_start >> vp_off) & 1u) != 0u)
        {
            const uint32_t vlen = (uint32_t)_tzcnt_u64(stop >> vp_off);
            if (wf_tail_mask_ws_or_cmt(line, v, m_ws, m_sl, vp_off + vlen, nl_off) &&
                (vlen != 8u || memcmp(line + vp_off, "__LINE__", 8u) != 0) &&
                (vlen != 11u || memcmp(line + vp_off, "__VA_ARGS__", 11u) != 0))
            {
                *out_kind = BUSTER_WF_DEF_KIND_LAZY;
                *out_a = (uint32_t)(q + nlen);
                *out_b = nl_off + 1u - nlen;
                ok = true;
            }
        }
    }
    return ok;
}

// Registers a #define of a plain number whose line has more than 64 bytes, as a comment behind the number makes it. v holds the 64
// bytes from the name on and stop the places in them that no name goes over. Returns whether it did. *next is the place behind the
// line if it was looked for, and else 0.
static inline __attribute__((always_inline)) bool wf_define_long_int(
    WfEngine* eng, uint64_t q, uint32_t nlen, __m512i v, uint64_t stop, uint64_t len, uint64_t* next)
{
    const uint8_t* const src = eng->src;
    bool done = false;
    if (src[q + nlen] == ' ' || src[q + nlen] == '\t')
    {
        const uint64_t m_ws = (uint64_t)(_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8(' ')) |
                                         _mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('\t')) |
                                         _mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('\r')));
        const uint32_t vp_off = nlen + (uint32_t)_tzcnt_u64((~m_ws) >> nlen);
        if (vp_off < 62u && (uint8_t)(src[q + vp_off] - '0') <= 9u)
        {
            const uint32_t vlen = (uint32_t)_tzcnt_u64(stop >> vp_off);
            if (vp_off + vlen < 64u)
            {
                bool tail_ok = false;
                *next = wf_warp_directive_line_tail(eng, q + vp_off + vlen, len, &tail_ok);
                if (tail_ok)
                {
                    const uint8_t* const vp = src + q + vp_off;
                    uint32_t val = 0u;
                    bool fast_ok = false;
                    if (vlen == 1u)
                    {
                        val = (uint32_t)(vp[0] - '0');
                        fast_ok = true;
                    }
                    else if (vlen == 2u && vp[0] != '0' && (uint8_t)(vp[1] - '0') <= 9u)
                    {
                        val = (uint32_t)(vp[0] - '0') * 10u + (uint32_t)(vp[1] - '0');
                        fast_ok = true;
                    }
                    else if (vlen >= 3u)
                    {
                        fast_ok = wf_parse_int_3p_fast(vp, vlen, &val);
                    }
                    // A leading-zero literal keeps its spelling in the lazy body (#5448).
                    if (fast_ok && (vlen == 1u || vp[0] != '0'))
                    {
                        wf_register_define(eng, src + q, nlen, WF_TOK_INT, val);
                        done = true;
                    }
                }
            }
        }
    }
    return done;
}

// The first byte from pos on that is no blank and no newline, or len.
static inline __attribute__((always_inline)) uint64_t wf_dir_skip_blank(const uint8_t* src, uint64_t pos, uint64_t len)
{
    const __m512i blanks = _mm512_broadcast_i32x4(_mm_setr_epi8(' ', 0, 0, 0, 0, 0, 0, 0, 0, '\t', '\n', 0, 0, '\r', 0, 0));
    bool more = pos < len;
    while (more)
    {
        const __m512i v = _mm512_loadu_si512((const void*)(src + pos));
        const uint64_t text = ~(uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_shuffle_epi8(blanks, v));
        pos += (uint64_t)_tzcnt_u64(text);
        more = text == 0u && pos < len;
    }
    return pos < len ? pos : len;
}

// The place behind the block comment whose text starts at pos, or 0 if it isn't closed.
static inline __attribute__((always_inline)) uint64_t wf_dir_comment_end(WfEngine* eng, const uint8_t* src, uint64_t pos, uint64_t len)
{
    const __m512i vslash = _mm512_set1_epi8('/');
    uint64_t result = 0u;
    uint64_t p = pos;
    while (result == 0u && p < len)
    {
        const __mmask64 star = wf_star_or_newline(_mm512_loadu_si512((const void*)(src + p)));
        const uint64_t close = (uint64_t)_mm512_mask_cmpeq_epi8_mask(star, _mm512_loadu_si512((const void*)(src + p + 1u)), vslash);
        if (close != 0u)
        {
            const uint64_t slash = p + (uint64_t)_tzcnt_u64(close) + 1u;
            // A line of the comment that starts with a slash: a splice may cut a `*/` there (#5969).
            result = BUSTER_LIKELY(src[slash - 1u] == '*') ? slash + 1u : wf_comment_spliced_close_cold(eng, pos, slash);
            p = slash + 1u;
        }
        else
        {
            p += 64u;
        }
    }
    return result <= len ? result : 0u;
}

BUSTER_WF_PRESERVE_WARM_FE
static uint64_t wf_handle_directive(WfEngine* eng, uint64_t pos)
{
    eng->lex_in_raw_init = false;
    eng->lex_raw_need_comma = false;
    if (BUSTER_UNLIKELY(eng->pp_baked_lazy))
    {
        wf_materialize_baked_pp_cold(eng);
    }
    const uint8_t* const src = eng->src;
    bool running = true;
    // A directive breaks the lookahead for a function-like macro (#5717). Even a conditional that changes
    // no definitions must separate F from a later '('. The last name can come from an expansion ending
    // at a word (an alias) or a ')' (a call, including a paste). Only these ends need a PP step here.
    const uint32_t count = eng->tile->count;
    if (count > eng->lex_start_count)
    {
        const uint8_t last = eng->tile->kind[count - 1u];
        if (BUSTER_UNLIKELY(last == WF_TOK_IDENT || last == WF_TOK_RPAREN))
        {
            eng->lex_stopped_at_dir = true;
            running = false;
        }
    }
    else if (BUSTER_UNLIKELY(eng->pp_deferred_macro))
    {
        wf_pp_end_name_cold(eng);
    }
    uint32_t def_streak = 0u;
    while (running)
    {
        // The directives of a run, with the comments between them, are all read here, and one behind a long comment comes from its loop.
        pos = wf_cr_checked_at(eng, pos);
        bool handled = false;
        bool stop_lex = false;
        uint32_t next_def_streak = 0u;
        const uint64_t len = (uint64_t)eng->cur_src_end;
        uint64_t hp = pos + 1u;
        if (BUSTER_UNLIKELY(hp < len && src[hp] <= ' '))
        {
            hp = wf_skip_htab_simd16(src, hp, len);
        }
#if BUSTER_WF_ENABLE_TRACE
        if (BUSTER_UNLIKELY(eng->census != NULL))
        {
            wf_census_dir_line_cold(eng, src, hp, len);
        }
#endif
        if (BUSTER_LIKELY(hp + 7u <= len))
        {
            uint16_t d2;
            memcpy(&d2, src + hp, 2u);
            switch (d2)
            {
                case (uint16_t)('e' | ('n' << 8)):
                    if (BUSTER_LIKELY(memcmp(src + hp + 2u, "dif", 3u) == 0 && !wf_ident_char_lut[src[hp + 5u]]))
                    {
                        pos = (BUSTER_LIKELY(src[hp + 5u] == '\n')) ? (hp + 6u) : wf_skip_dir_line_end_fast(eng, hp + 5u, len);
                        if (BUSTER_LIKELY(eng->inc_depth > 0u))
                        {
                            const uint32_t ib = eng->inc_stack[eng->inc_depth].if_depth_base;
                            if (BUSTER_UNLIKELY(eng->pp_if_depth <= ib + 1u))
                            {
                                wf_hdr_guard_note_cold(eng, pos, false, eng->pp_if_depth <= ib);
                                if (eng->pp_if_depth <= ib)
                                {
                                    wf_cond_misplaced_cold(eng, BUSTER_WF_COND_ENDIF, false);
                                }
                            }
                        }
                        wf_cond_pop_endif_fast(eng, 'n');
                        handled = true;
                    }
                    break;

                case (uint16_t)('e' | ('l' << 8)):
                    if (BUSTER_LIKELY(!wf_ident_char_lut[src[hp + 4u]] &&
                                         (memcmp(src + hp + 2u, "se", 2u) == 0 || memcmp(src + hp + 2u, "if", 2u) == 0)))
                    {
                        if (BUSTER_LIKELY(eng->inc_depth > 0u))
                        {
                            const uint32_t ib = eng->inc_stack[eng->inc_depth].if_depth_base;
                            if (BUSTER_UNLIKELY(eng->pp_if_depth <= ib + 1u))
                            {
                                wf_hdr_guard_note_cold(eng, 0u, true, eng->pp_if_depth <= ib);
                                if (eng->pp_if_depth <= ib)
                                {
                                    wf_cond_else_misplaced_cold(eng, src[hp + 2u], false);
                                }
                            }
                        }
                        // An #else or #elif after the level's #else is caught by the skip, which reads the level
                        // this pop leaves behind (#5294).
                        wf_cond_pop_endif_fast(eng, src[hp + 2u]);
                        const uint64_t after_line = (src[hp + 2u] == 's' && src[hp + 4u] == '\n')
                                                        ? (hp + 5u)
                                                        : wf_skip_dir_line_end_fast(eng, hp + 4u, len);
                        pos = wf_warp_inactive_if(eng, after_line, len, src[hp + 2u]);
                        handled = true;
                    }
                    break;

                case (uint16_t)('d' | ('e' << 8)):
                    if (BUSTER_LIKELY(memcmp(src + hp + 2u, "fine", 4u) == 0 && (src[hp + 6u] == ' ' || src[hp + 6u] == '\t')))
                    {
                        if (eng->tile->count > eng->lex_start_count)
                        {
                            eng->lex_stopped_at_dir = true;
                            stop_lex = true;
                            handled = true;
                        }
                        else
                        {
                            // #5490 M3b: fused 8-wide batched #define streak (fixes #5271 batch_ident_persist bypass).
                            const uint64_t late = eng->late_on ? wf_late_define(eng, pos, hp) : pos;
                            bool batched = late != pos;
                            if (batched)
                            {
                                pos = late;
                                stop_lex = eng->failed;
                                handled = true;
                            }
                            else if (BUSTER_UNLIKELY(def_streak >= 3u) && !eng->late_on)
                            {
#if BUSTER_WF_ENABLE_TRACE
                                if (eng->census == NULL)
#endif
                                {
                                    const uint64_t new_pos = wf_define_streak_batch(eng, pos, hp);
                                    if (new_pos != pos)
                                    {
                                        pos = new_pos;
                                        next_def_streak = 0u;
                                        stop_lex = eng->failed;
                                        handled = true;
                                        batched = true;
                                    }
                                }
                            }
                            if (!batched)
                            {
                                uint64_t q = hp + 7u;
                                if (BUSTER_UNLIKELY(q < len && (src[q] == ' ' || src[q] == '\t')))
                                {
                                    while (q < len && (src[q] == ' ' || src[q] == '\t'))
                                    {
                                        q += 1u;
                                    }
                                }
                                const __m512i v = _mm512_loadu_si512((const void*)(src + q));
                                const uint64_t m_nl = (uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('\n'));
                                const __mmask64 m_bs = _mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('\\'));
                                const uint64_t m_cr = wf_lone_returns(eng, v);
                                const uint64_t is_id_start = (uint64_t)wf_name_start_mask(v);
                                const uint64_t stop = ~(uint64_t)wf_name_mask(v);
                                const uint32_t nlen = (uint32_t)_tzcnt_u64(stop);
                                if (BUSTER_LIKELY(wf_newline_before_backslash(m_nl, (uint64_t)m_bs | m_cr)))
                                {
                                    const uint32_t nl_off = (uint32_t)__builtin_ctzll(m_nl);
                                    if (BUSTER_LIKELY(q + nl_off < len && (is_id_start & 1u) != 0u))
                                    {
                                        const uint64_t next = q + nl_off + 1u;
                                        const uint64_t m_sl = (uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('/'));
                                        const bool line_ok = !wf_line_has_unclosed_bc(v, m_nl, m_sl);
                                        uint32_t dkind = 0u;
                                        uint32_t dva = 0u;
                                        uint32_t dvb = 0u;
                                        if (BUSTER_LIKELY(line_ok) &&
                                            wf_classify_define_le64(src + q, v, stop, m_sl, is_id_start, nlen, nl_off, q, &dkind, &dva, &dvb))
                                        {
                                            if (dkind == BUSTER_WF_DEF_KIND_INT)
                                            {
                                                wf_register_define(eng, src + q, nlen, WF_TOK_INT, dva);
                                            }
                                            else if (dkind == BUSTER_WF_DEF_KIND_EMPTY)
                                            {
                                                wf_register_define_empty(eng, src + q, nlen);
                                            }
                                            else
                                            {
                                                wf_register_define_lazy(eng, src + q, nlen, dva, dvb);
                                            }
                                            pos = next;
                                            next_def_streak = def_streak + 1u;
                                            handled = true;
                                        }
                                        else if (BUSTER_LIKELY(line_ok))
                                        {
                                            wf_pp_define_full_cold(eng, q, nlen, q + nlen, next);
                                            pos = next;
                                            next_def_streak = def_streak + 1u;
                                            handled = true;
                                        }
                                    }
                                }
                                else if (BUSTER_LIKELY((is_id_start & 1u) != 0u && nlen < 63u && m_cr == 0u))
                                {
                                    // >64B #define (e.g. trailing comment or multi-line): single-pass tail scan avoids double /* */ scan (#5490 M2)!
                                    handled = src[q + nlen] == '\\' && wf_splice_line_cold(eng, pos, true);
                                    if (!handled)
                                    {
                                        uint64_t next = 0u;
                                        handled = wf_define_long_int(eng, q, nlen, v, stop, len, &next);
                                        if (handled)
                                        {
                                            pos = next;
                                        }
                                        else
                                        {
                                            if (next == 0u)
                                            {
                                                next = wf_warp_directive_line(eng, q + nlen, len);
                                            }
                                            wf_pp_define_full_cold(eng, q, nlen, q + nlen, next);
                                            pos = next;
                                            handled = true;
                                        }
                                    }
                                }
                                if (!handled)
                                {
                                    pos = wf_handle_directive_slow_cold(eng, pos, q, 0u, 1u);
                                    stop_lex = eng->lex_stopped_at_dir || eng->failed;
                                    handled = true;
                                }
                            }
                        }
                    }
                    break;

                case (uint16_t)('i' | ('f' << 8)):
                {
                    const uint8_t c2 = src[hp + 2u];
                    if (c2 == 'd' || c2 == 'n')
                    {
                        uint32_t is_ndef = 0u;
                        uint64_t q = 0u;
                        if (c2 == 'd' && memcmp(src + hp + 3u, "ef", 2u) == 0 && (src[hp + 5u] == ' ' || src[hp + 5u] == '\t'))
                        {
                            q = hp + 6u;
                        }
                        else if (c2 == 'n' && memcmp(src + hp + 3u, "def", 3u) == 0 && (src[hp + 6u] == ' ' || src[hp + 6u] == '\t'))
                        {
                            q = hp + 7u;
                            is_ndef = 1u;
                        }
                        if (BUSTER_LIKELY(q != 0u))
                        {
                            if (BUSTER_UNLIKELY(q < len && (src[q] == ' ' || src[q] == '\t')))
                            {
                                while (q < len && (src[q] == ' ' || src[q] == '\t'))
                                {
                                    q += 1u;
                                }
                            }
                            const __m512i v = _mm512_loadu_si512((const void*)(src + q));
                            const uint64_t m_nl = (uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('\n'));
                            const __mmask64 m_bs = _mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('\\'));
                            const uint64_t m_cr = wf_lone_returns(eng, v);
                            if (BUSTER_LIKELY(wf_newline_before_backslash(m_nl, (uint64_t)m_bs | m_cr)))
                            {
                                const uint32_t nl_off = (uint32_t)__builtin_ctzll(m_nl);
                                if (BUSTER_LIKELY(q + nl_off < len))
                                {
                                    const uint32_t nlen = (uint32_t)_tzcnt_u64(~(uint64_t)wf_name_mask(v));
                                    bool tail_ok = (nlen == nl_off);
                                    if (!tail_ok && nlen > 0u)
                                    {
                                        const uint64_t m_ws = (uint64_t)(_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8(' ')) |
                                                                         _mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('\t')) |
                                                                         _mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('\r')));
                                        const uint64_t m_sl = (uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('/'));
                                        tail_ok = wf_tail_mask_ws_or_cmt(src + q, v, m_ws, m_sl, nlen, nl_off);
                                    }
                                    if (BUSTER_LIKELY((wf_name_start_mask(v) & 1u) != 0u && tail_ok))
                                    {
                                        const uint64_t next = q + nl_off + 1u;
                                        const bool def = wf_is_macro_defined_src(eng, src + q, nlen);
                                        if (is_ndef ? !def : def)
                                        {
                                            if (eng->pp_if_depth < 64u)
                                            {
                                                eng->pp_if_stack[eng->pp_if_depth++] = 1u;
                                            }
                                            pos = next;
                                        }
                                        else
                                        {
                                            pos = wf_warp_inactive_if(eng, next, len, 1u);
                                            stop_lex = eng->lex_stopped_at_dir; // an #elif in the skip can stop the lex (#5317)
                                        }
                                        handled = true;
                                    }
                                }
                            }
                            if (!handled)
                            {
                                pos = wf_handle_directive_slow_cold(eng, pos, q, 0u, 2u + is_ndef);
                                stop_lex = eng->lex_stopped_at_dir || eng->failed;
                                handled = true;
                            }
                        }
                    }
                    else if (!wf_ident_char_lut[c2] && c2 != '\\')
                    {
                        if (memcmp(src + hp + 2u, " 0\n", 3u) == 0)
                        {
                            pos = wf_warp_inactive_if(eng, hp + 5u, len, 1u);
                            stop_lex = eng->lex_stopped_at_dir; // an #elif in the skip can stop the lex (#5317)
                        }
                        else if (memcmp(src + hp + 2u, " 1\n", 3u) == 0)
                        {
                            if (eng->pp_if_depth < 64u)
                            {
                                eng->pp_if_stack[eng->pp_if_depth++] = 1u;
                            }
                            pos = hp + 5u;
                        }
                        else
                        {
                            uint64_t q = hp + 2u;
                            while (q < len && (src[q] == ' ' || src[q] == '\t'))
                            {
                                q += 1u;
                            }
                            const uint64_t next = wf_skip_dir_line_end_fast(eng, q, len);
                            const uint32_t elen = (next > q) ? (uint32_t)(next - q - (src[next - 1u] == '\n' ? 1u : 0u)) : 0u;
                            bool ftrue = false;
                            const bool cond_ok = (elen > 0u && wf_try_eval_if_flat(eng, src + q, elen, &ftrue))
                                                     ? ftrue
                                                     : (wf_pp_eval_if_cold(eng, q, next) != 0);
                            if (BUSTER_UNLIKELY(eng->pp_if_counter_stop))
                            {
                                // It read __COUNTER__ while text waits (#5317): stop at its '#', as #define does.
                                eng->pp_if_counter_stop = false;
                                eng->lex_stopped_at_dir = true;
                                stop_lex = true;
                            }
                            else if (cond_ok)
                            {
                                if (eng->pp_if_depth < 64u)
                                {
                                    eng->pp_if_stack[eng->pp_if_depth++] = 1u;
                                }
                                pos = next;
                            }
                            else
                            {
                                pos = wf_warp_inactive_if(eng, next, len, 1u);
                                stop_lex = eng->lex_stopped_at_dir; // an #elif in the skip can stop the lex (#5317)
                            }
                        }
                        handled = true;
                    }
                    break;
                }

                case (uint16_t)('u' | ('n' << 8)):
                    if (BUSTER_LIKELY(memcmp(src + hp + 2u, "def", 3u) == 0 && (src[hp + 5u] == ' ' || src[hp + 5u] == '\t')))
                    {
                        if (eng->tile->count > eng->lex_start_count)
                        {
                            eng->lex_stopped_at_dir = true;
                            stop_lex = true;
                            handled = true;
                        }
                        else
                        {
                            uint64_t q = hp + 6u;
                            while (q < len && (src[q] == ' ' || src[q] == '\t'))
                            {
                                q += 1u;
                            }
                            const __m512i v = _mm512_loadu_si512((const void*)(src + q));
                            const uint64_t m_nl = (uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('\n'));
                            const __mmask64 m_bs = _mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('\\'));
                            const uint64_t m_cr = wf_lone_returns(eng, v);
                            if (BUSTER_LIKELY(wf_newline_before_backslash(m_nl, (uint64_t)m_bs | m_cr)))
                            {
                                const uint32_t nl_off = (uint32_t)__builtin_ctzll(m_nl);
                                if (BUSTER_LIKELY(q + nl_off < len))
                                {
                                    const uint32_t nlen = (uint32_t)_tzcnt_u64(~(uint64_t)wf_name_mask(v));
                                    bool tail_ok = (nlen == nl_off);
                                    if (!tail_ok && nlen > 0u)
                                    {
                                        const uint64_t m_ws = (uint64_t)(_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8(' ')) |
                                                                         _mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('\t')) |
                                                                         _mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('\r')));
                                        const uint64_t m_sl = (uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('/'));
                                        tail_ok = wf_tail_mask_ws_or_cmt(src + q, v, m_ws, m_sl, nlen, nl_off);
                                    }
                                    if (BUSTER_LIKELY((wf_name_start_mask(v) & 1u) != 0u && tail_ok))
                                    {
                                        wf_unregister_define(eng, src + q, nlen);
                                        pos = q + nl_off + 1u;
                                        handled = true;
                                    }
                                }
                            }
                        }
                    }
                    break;

                default:
                    break;
            }
        }
        if (!handled)
        {
            pos = wf_handle_directive_slow_cold(eng, pos, 0u, 0u, 0u);
            stop_lex = eng->lex_stopped_at_dir || eng->failed;
        }
        const uint64_t clen = (uint64_t)eng->cur_src_end;
        if (BUSTER_UNLIKELY(stop_lex || pos >= clen))
        {
            running = false;
        }
        else if (BUSTER_LIKELY(src[pos] == '#'))
        {
            running = true;
        }
        else if (src[pos] == '\n' && pos + 1u < clen && src[pos + 1u] == '#')
        {
            pos += 1u;
            running = true;
        }
        else if (src[pos] <= ' ')
        {
            // #5490 M1: single unified 64B ws-skip for '\n#', '\n\n#', '  #', and trailing ws before code.
            const __m512i vsp = _mm512_set1_epi8(' ');
            const __m512i vtb = _mm512_set1_epi8('\t');
            const __m512i vnl = _mm512_set1_epi8('\n');
            const __m512i vcr = _mm512_set1_epi8('\r');
            uint64_t p2 = pos;
            while (p2 < clen)
            {
                const __m512i wv = _mm512_loadu_si512((const void*)(src + p2));
                const uint64_t m_cr = (uint64_t)_mm512_cmpeq_epi8_mask(wv, vcr);
                if (BUSTER_UNLIKELY(wf_cr_unchecked(eng, m_cr, p2 + 64u)))
                {
                    wf_on_cr_cold(eng, p2);
                    continue;
                }
                const uint64_t non_ws = ~(uint64_t)(
                    _mm512_cmpeq_epi8_mask(wv, vsp) | _mm512_cmpeq_epi8_mask(wv, vtb) |
                    _mm512_cmpeq_epi8_mask(wv, vnl) | m_cr);
                if (BUSTER_LIKELY(non_ws != 0u))
                {
                    p2 += (uint64_t)__builtin_ctzll(non_ws);
                    break;
                }
                p2 += 64u;
            }
            pos = p2 < clen ? p2 : clen;
            running = (pos < clen && src[pos] == '#');
        }
        else
        {
            running = false;
        }
        // Comments between directives: the lexer would only come back here.
        while (!running && !stop_lex && pos < clen && src[pos] == '/' && src[pos + 1u] == '*')
        {
            const uint64_t end = wf_dir_comment_end(eng, src, pos + 2u, clen);
            pos = end != 0u ? wf_dir_skip_blank(src, end, clen) : pos;
            running = pos < clen && src[pos] == '#';
            stop_lex = end == 0u; // the lexer says that it isn't closed
        }
        def_streak = next_def_streak;
    }
    if (eng->lex_run_count > 0u && eng->lex_runs[eng->lex_run_count - 1u].token == eng->tile->count)
    {
        eng->lex_runs[eng->lex_run_count - 1u].place = (uint32_t)pos;
    }
    else if (eng->lex_run_count < BUSTER_WF_MAX_LEX_RUNS)
    {
        eng->lex_runs[eng->lex_run_count] = (WfLexRun){ .token = eng->tile->count, .place = (uint32_t)pos };
        eng->lex_run_count += 1u;
    }
    return pos;
}

// The offset past the closing quote of the string literal whose opening quote is at src[pos], or len. For source whose
// splices are still in it, *out_nl says whether a newline stands before that quote: a splice, which may cut an escape
// (#5775), or a string left open (#5894; both wf_lex_string_line_cold).
static inline uint64_t wf_scan_string_src(const uint8_t* src, uint64_t pos, uint64_t len, bool* out_nl)
{
    const __m512i vq = _mm512_set1_epi8('"');
    const __m512i vbs = _mm512_set1_epi8('\\');
    const __m512i vnl = _mm512_set1_epi8('\n');
    const __m512i vcr = _mm512_set1_epi8('\r');
    uint64_t p = pos + 1u;
    uint64_t prev_esc = 0u;
    uint64_t newlines = 0u;
    uint64_t result = len;
    bool open = true;
    while (open && p < len)
    {
        const __m512i v = _mm512_loadu_si512((const void*)(src + p));
        const uint64_t bm = (uint64_t)_mm512_cmpeq_epi8_mask(v, vbs);
        uint64_t quotes = (uint64_t)_mm512_cmpeq_epi8_mask(v, vq);
        uint64_t nl = (uint64_t)(_mm512_cmpeq_epi8_mask(v, vnl) | _mm512_cmpeq_epi8_mask(v, vcr));
        if ((bm | prev_esc) != 0u)
        {
            const uint64_t esc = wf_escaped_mask_fast(bm, &prev_esc);
            quotes &= ~esc;
        }
        if (quotes != 0u)
        {
            const uint64_t end = p + (uint64_t)_tzcnt_u64(quotes) + 1u;
            result = end < len ? end : len;
            nl &= _blsi_u64(quotes) - 1u;
            open = false;
        }
        newlines |= nl;
        p += 64u;
    }
#if BUSTER_WF_CXX
    result += open ? 0u : cxx_literal_suffix(src, result, len, true);
#endif
    *out_nl = newlines != 0u;
    return result;
}

static inline uint64_t wf_scan_string(const uint8_t* src, uint64_t pos, uint64_t len)
{
    bool newline = false;
    return wf_scan_string_src(src, pos, len, &newline);
}

static inline uint32_t wf_punct_tok_len(uint8_t k)
{
    static const uint8_t lut[64] = {
        [WF_TOK_LPAREN] = 1u, [WF_TOK_RPAREN] = 1u, [WF_TOK_LBRACE] = 1u, [WF_TOK_RBRACE] = 1u,
        [WF_TOK_LBRACKET] = 1u, [WF_TOK_RBRACKET] = 1u, [WF_TOK_SEMI] = 1u, [WF_TOK_COMMA] = 1u,
        [WF_TOK_COLON] = 1u, [WF_TOK_QUESTION] = 1u, [WF_TOK_DOT] = 1u, [WF_TOK_ARROW] = 2u,
        [WF_TOK_BITNOT] = 1u, [WF_TOK_ASSIGN] = 1u, [WF_TOK_ADD_ASSIGN] = 2u, [WF_TOK_SUB_ASSIGN] = 2u,
        [WF_TOK_MUL_ASSIGN] = 2u, [WF_TOK_DIV_ASSIGN] = 2u, [WF_TOK_MOD_ASSIGN] = 2u, [WF_TOK_AND_ASSIGN] = 2u,
        [WF_TOK_OR_ASSIGN] = 2u, [WF_TOK_XOR_ASSIGN] = 2u, [WF_TOK_SHL_ASSIGN] = 3u, [WF_TOK_SHR_ASSIGN] = 3u,
        [WF_TOK_LOR] = 2u, [WF_TOK_LAND] = 2u, [WF_TOK_BITOR] = 1u, [WF_TOK_BITXOR] = 1u,
        [WF_TOK_AMP] = 1u, [WF_TOK_EQ] = 2u, [WF_TOK_NE] = 2u, [WF_TOK_LT] = 1u,
        [WF_TOK_LE] = 2u, [WF_TOK_GT] = 1u, [WF_TOK_GE] = 2u, [WF_TOK_SHL] = 2u,
        [WF_TOK_SHR] = 2u, [WF_TOK_PLUS] = 1u, [WF_TOK_MINUS] = 1u, [WF_TOK_STAR] = 1u,
        [WF_TOK_SLASH] = 1u, [WF_TOK_PERCENT] = 1u, [WF_TOK_LNOT] = 1u, [WF_TOK_DEC] = 2u, [WF_TOK_INC] = 2u,
    };
    return k < 64u ? (uint32_t)lut[k] : 0u;
}

// A character constant as clang decodes it (#5419): the offset past its closing quote, its value's 32 bits and its
// type, 0 for int (a plain or L constant), the type of char16_t (u) or char32_t (U), or BUSTER_WF_CHAR_BAD for a
// constant that clang refuses and wf_char_const_cold was asked to keep (#5895).
typedef struct
{
    uint64_t end;
    uint32_t value;
    uint32_t ty;
} WfCharConst;
#define BUSTER_WF_CHAR_BAD UINT32_MAX
// The value wf_scan_char gives for such a constant. It is negative, and a caller decodes a negative one again on its
// cold path, so a kept constant costs the others no test.
#define BUSTER_WF_CHAR_BAD_VALUE UINT32_C(0x80000000)

// The encoding prefix ending just before the quote at src[pos]: 'L', 'u', 'U', '8' for u8, or 0. The lexer drops the
// prefix token, so it is read back from the source, where it ends an identifier only when nothing joins it on the left.
static uint8_t wf_char_src_prefix(const WfEngine* eng, const uint8_t* src, uint64_t pos)
{
    uint8_t result = 0u;
    const bool digit_seps = wf_pp_digit_seps_enabled(eng);
    const uint64_t floor = (src == eng->src && pos >= eng->cur_src_start && pos <= eng->cur_src_end) ? eng->cur_src_start : 0u;
    const uint8_t c1 = pos >= 1u ? src[pos - 1u] : 0u;
    if ((c1 == 'L' || c1 == 'u' || c1 == 'U') && (pos < 2u || wf_ident_char_lut[src[pos - 2u]] == 0u))
    {
        result = wf_num_covers_cold(src, floor, pos - 1u, digit_seps) ? 0u : c1;
    }
    else if (c1 == '8' && pos >= 2u && src[pos - 2u] == 'u' && (pos < 3u || wf_ident_char_lut[src[pos - 3u]] == 0u))
    {
        result = wf_num_covers_cold(src, floor, pos - 2u, digit_seps) ? 0u : (uint8_t)'8';
    }
    return result;
}

// The well-formed UTF-8 sequence at src[p, len) as a code point, its length in *n_out, or 0 in *n_out when the bytes
// there are not one (a stray continuation byte, an overlong form, a surrogate, past U+10FFFF or cut short).
static uint32_t wf_char_utf8_decode(const uint8_t* src, uint64_t p, uint64_t len, uint32_t* n_out)
{
    const uint32_t b0 = src[p];
    const uint32_t n = b0 >= 0xf0u ? 4u : (b0 >= 0xe0u ? 3u : (b0 >= 0xc2u ? 2u : 0u));
    uint32_t cp = n == 4u ? (b0 & 0x07u) : (n == 3u ? (b0 & 0x0fu) : (b0 & 0x1fu));
    bool ok = n != 0u && b0 < 0xf5u && p + n <= len;
    for (uint32_t i = 1u; ok && i < n; i += 1u)
    {
        const uint32_t b = src[p + i];
        ok = (b & 0xc0u) == 0x80u;
        cp = (cp << 6) | (b & 0x3fu);
    }
    ok = ok && !(n == 3u && cp < 0x800u) && !(n == 4u && (cp < 0x10000u || cp > 0x10ffffu)) && !(cp >= 0xd800u && cp <= 0xdfffu);
    *n_out = ok ? n : 0u;
    return ok ? cp : 0u;
}

// Why a \u or \U escape of a character constant or a string literal is refused (C17 6.4.3p2), or NULL. It names code point
// cp; whole is whether it has its 4 or 8 digits.
static const char* wf_ucn_error(uint32_t cp, bool whole)
{
    const char* err = NULL;
    if (!whole)
    {
        err = "incomplete universal character name";
    }
    else if (cp > 0x10ffffu || (cp >= 0xd800u && cp <= 0xdfffu))
    {
        err = "invalid universal character";
    }
    else if (cp < 0xa0u && cp != 0x24u && cp != 0x40u && cp != 0x60u)
    {
        err = "a character below U+00A0 other than $, @ and ` cannot be specified by a universal character name";
    }
    return err;
}

#define BUSTER_WF_NO_HEX_DIGITS "\\x used with no following hex digits"

// Decodes the character constant whose opening quote is at src[pos] as clang does (#5419), with the prefix before it in
// the source. A \x or octal escape is one code unit of the prefix's width (8, 16 or 32 bits); \u, \U and a UTF-8
// source character are their code point; an unknown escape is its character. A plain constant of one character is
// that char (signed) as an int, of more its bytes, the last four of them, in an int. Where clang refuses the constant
// (an escape or a character too large for its type, a bad universal character name, an empty constant, several
// characters in a prefixed one, u8 before C23, or one cut short by a newline or the end), the unit fails with
// clang's reason. But a constant needs a value only if it survives macro expansion or stands in a #if: `keep` is for
// the callers that make a token before that is known, and gives a closed constant as BUSTER_WF_CHAR_BAD, without
// failing (#5895). Its token is a WF_TOK_SPELL, which `#` spells, an unused argument drops, and
// wf_pp_spell_lit_value_cold decodes again, without `keep`, where its value is read.
BUSTER_WF_PRESERVE_COLD
static WfCharConst wf_char_const_cold(WfEngine* eng, const uint8_t* src, uint64_t pos, uint64_t len, bool keep)
{
    const uint8_t prefix = wf_char_src_prefix(eng, src, pos);
    const bool narrow = prefix == 0u || prefix == '8';
    const uint64_t max_unit = narrow ? 0xffu : (prefix == 'u' ? 0xffffu : 0xffffffffu);
    const uint32_t max_cp = narrow ? 0x7fu : (prefix == 'u' ? 0xffffu : 0x10ffffu);
    const char* err = NULL;
    uint32_t units = 0u;
    uint32_t first = 0u;
    uint32_t acc = 0u;
    uint64_t first_end = pos + 1u;
    // A splice (#5312) may cut the constant anywhere, an escape's digits included; each read skips them.
    uint64_t p = wf_spl_skip(src, pos + 1u, len);
    while (p < len && src[p] != '\'' && src[p] != '\n' && src[p] != '\r')
    {
        const uint32_t c = src[p];
        uint32_t unit = c;
        p += 1u;
        // A `\` that a splice leaves before a raw line end escapes nothing: the constant is cut short there.
        if (c == '\\' && (p = wf_spl_skip(src, p, len)) < len && src[p] != '\n' && src[p] != '\r')
        {
            const uint8_t e = src[p];
            p += 1u;
            if (e == 'x')
            {
                uint64_t v = 0u;
                uint32_t digits = 0u;
                while ((p = wf_spl_skip(src, p, len)) < len && wf_hex_lut[src[p]] != 0u)
                {
                    v = v > max_unit ? v : (v << 4) | (uint64_t)(wf_hex_lut[src[p]] - 1u);
                    p += 1u;
                    digits += 1u;
                }
                err = digits == 0u ? BUSTER_WF_NO_HEX_DIGITS : (v > max_unit ? "hex escape sequence out of range" : err);
                unit = (uint32_t)v;
            }
            else if (e >= '0' && e <= '7')
            {
                uint32_t v = (uint32_t)(e - '0');
                for (uint32_t k = 0u; k < 2u && (p = wf_spl_skip(src, p, len)) < len && src[p] >= '0' && src[p] <= '7'; k += 1u)
                {
                    v = (v << 3) | (uint32_t)(src[p++] - '0');
                }
                err = v > max_unit ? "octal escape sequence out of range" : err;
                unit = v;
            }
            else if (e == 'u' || e == 'U')
            {
                const uint32_t need = e == 'u' ? 4u : 8u;
                uint32_t cp = 0u;
                uint32_t got = 0u;
                while (got < need && (p = wf_spl_skip(src, p, len)) < len && wf_hex_lut[src[p]] != 0u)
                {
                    cp = (cp << 4) | (uint32_t)(wf_hex_lut[src[p]] - 1u);
                    p += 1u;
                    got += 1u;
                }
                const char* const refused = wf_ucn_error(cp, got == need);
                if (refused != NULL)
                {
                    err = refused;
                }
                else if (cp > max_cp)
                {
                    err = "character too large for enclosing character literal type";
                }
                unit = cp;
            }
            else
            {
                static const uint8_t simple[128] = {
                    ['n'] = '\n', ['t'] = '\t', ['r'] = '\r', ['a'] = '\a', ['b'] = '\b',
                    ['f'] = '\f', ['v'] = '\v', ['e'] = 27u,  ['E'] = 27u,
                };
                unit = e < 128u && simple[e] != 0u ? simple[e] : e;
            }
        }
        else if (c >= 0x80u)
        {
            uint32_t n = 0u;
            const uint32_t cp = wf_char_utf8_decode(src, p - 1u, len, &n);
            if (n == 0u)
            {
                // Not UTF-8: a plain constant takes the byte, as clang does with a warning.
                err = narrow ? err : "illegal character encoding in character literal";
            }
            else
            {
                err = cp > max_cp ? "character too large for enclosing character literal type" : err;
                unit = cp;
                p += n - 1u;
            }
        }
        first = units == 0u ? unit : first;
        first_end = units == 0u ? p : first_end;
        acc = (acc << 8) | (unit & 0xffu);
        units += 1u;
        p = wf_spl_skip(src, p, len);
    }
    WfCharConst result = { .end = p + 1u, .value = 0u, .ty = 0u };
#if BUSTER_WF_CXX
    result.end += p < len && src[p] == '\'' ? cxx_literal_suffix(src, p + 1u, len, false) : 0u;
#endif
    if (p >= len || src[p] != '\'')
    {
        // Cut short by a newline or the end: refuse it, while keeping a safe end and value for callers that go on.
        wf_fail_cold(eng, "missing terminating ' character");
        uint64_t q = first_end;
        while (q < len && src[q] != '\'')
        {
            q += 1u;
        }
        result.end = q < len ? q + 1u : len;
        result.value = first & 0xffu;
    }
    else
    {
#if BUSTER_WF_CXX
        if (prefix == '8' && eng->cxx.dialect < CXX_DIALECT_17)
        {
            err = "a u8 character constant needs C++17";
        }
#else
        if (prefix == '8')
        {
            err = "a u8 character constant needs C23";
        }
#endif
        else if (units == 0u)
        {
            err = "empty character constant";
        }
        else if (units > 1u && (prefix == 'u' || prefix == 'U'))
        {
            err = "Unicode character literals may not contain multiple characters";
        }
        else if (units > 1u && prefix == 'L')
        {
            err = "wide character literals may not contain multiple characters";
        }
        if (err != NULL && keep)
        {
            result.ty = BUSTER_WF_CHAR_BAD;
        }
        else if (err != NULL)
        {
            wf_fail_cold(eng, err);
        }
        else if (narrow)
        {
            result.value = units == 1u ? (uint32_t)(int32_t)(int8_t)first : acc;
        }
        else
        {
            result.value = first;
            result.ty = prefix == 'u' ? wf_ty_scalar(1u, true) : (prefix == 'U' ? wf_ty_scalar(2u, true) : 0u);
        }
    }
    return result;
}

// The token for a decoded character constant: WF_TOK_INT64 naming the value's pool entry and type for a u or U
// constant, whose type is unsigned and not int, and for a negative int, since an INT token's value is below 2^31
// ('\377' and L'\xffffffff' are -1, #5419); a nonnegative plain or L constant is WF_TOK_SPELL at src_off, so `#`
// keeps its exact source spelling at every macro level with no pool entry (#5448), and so is a kept bad constant
// (#5895), whose src_off is never UINT32_MAX. src_off is where the constant, prefix included, is spelled in eng->src,
// or UINT32_MAX (#5448).
BUSTER_WF_PRESERVE_COLD
static uint32_t wf_char_const_tok_src_cold(WfEngine* eng, WfCharConst cc, uint8_t plain, uint8_t* out_kind, uint32_t src_off)
{
    uint32_t data = cc.value;
#if BUSTER_WF_CXX
    if (cc.ty == BUSTER_WF_CHAR_BAD || src_off != UINT32_MAX) // C++'s characters have types of their own: the tape reads them
#else
    if (cc.ty == BUSTER_WF_CHAR_BAD)
#endif
    {
        *out_kind = WF_TOK_SPELL;
        data = src_off;
    }
    else if (cc.ty != 0u || (int32_t)cc.value < 0)
    {
        *out_kind = plain;
        if (BUSTER_LIKELY(eng->i64_count < BUSTER_WF_MAX_I64_POOL))
        {
            data = wf_literal_slot(eng, &eng->i64_count);
            eng->i64_pool[data] = cc.ty != 0u ? (uint64_t)cc.value : (uint64_t)(int64_t)(int32_t)cc.value;
            eng->i64_type[data] = cc.ty != 0u ? cc.ty : wf_ty_scalar(2u, false);
            eng->i64_is_ll[data] = 0u;
            eng->i64_src[data] = 0u;
            if (src_off != UINT32_MAX)
            {
                wf_lit_src_put(eng, eng->i64_src, data, src_off);
            }
            *out_kind = WF_TOK_INT64;
        }
        else
        {
            wf_fail_cold(eng, "64-bit integer literal pool exhausted");
        }
    }
    else if (plain == WF_TOK_CHAR && src_off != UINT32_MAX)
    {
        *out_kind = WF_TOK_SPELL;
        data = src_off;
    }
    else
    {
        *out_kind = plain;
    }
    return data;
}

// wf_scan_char's reading of the constants it does not read itself: stores the value, or BUSTER_WF_CHAR_BAD_VALUE for
// one that clang refuses (#5895), to *out_val and returns the offset past the closing quote.
BUSTER_WF_PRESERVE_COLD
static uint64_t wf_scan_char_cold(WfEngine* eng, const uint8_t* src, uint64_t pos, uint64_t len, uint32_t* out_val)
{
    if (src == eng->src)
    {
        uint64_t k = pos + 1u;
        bool esc = false;
        while (k < len && src[k] != '\n' && src[k] != '\r' && !(src[k] == '\'' && !esc))
        {
            esc = !esc && src[k] == '\\';
            k += 1u;
        }
        if (k < len && wf_cr_unchecked(eng, src[k] == '\r', k + 1u))
        {
            wf_on_cr_cold(eng, k);
        }
    }
    const WfCharConst cc = wf_char_const_cold(eng, src, pos, len, true);
    *out_val = cc.ty == BUSTER_WF_CHAR_BAD ? BUSTER_WF_CHAR_BAD_VALUE : cc.value;
    return cc.end;
}

// The value of simple escape \e plus one, or 0: n t r a b f v, GNU's e and E, and the escapes of \ ' " ?.
static const uint8_t wf_char_esc_lut[256] = {
    ['n'] = '\n' + 1u, ['t'] = '\t' + 1u, ['r'] = '\r' + 1u, ['a'] = '\a' + 1u, ['b'] = '\b' + 1u, ['f'] = '\f' + 1u,
    ['v'] = '\v' + 1u, ['e'] = 28u,       ['E'] = 28u,       ['\\'] = '\\' + 1u, ['\''] = '\'' + 1u, ['"'] = '"' + 1u,
    ['?'] = '?' + 1u,
};

// The character constant whose opening quote is at src[pos]: returns the offset past its closing quote and stores its
// value. One character (a lone byte above 0x7f as a signed char, #5451), a simple escape and a \x escape of one or
// two digits or an octal one, below 0x80, are read here; the rest go to wf_char_const_cold (#5419): a prefixed
// constant, which may change their reading, takes this path only when its value is the same.
static inline uint64_t wf_scan_char(WfEngine* eng, const uint8_t* src, uint64_t pos, uint64_t len, uint32_t* out_val)
{
    uint64_t p = pos + 1u;
    uint32_t val = 0u;
    uint64_t result;
    if (p < len && src[p] == '\\' && p + 1u < len)
    {
        const uint8_t e = src[p + 1u];
        const uint32_t simple = wf_char_esc_lut[e];
        p += 2u;
        if (simple != 0u)
        {
            val = simple - 1u;
        }
        else if (e == 'x')
        {
            while (p < len && wf_hex_lut[src[p]] != 0u)
            {
                val = (val << 4) | (uint32_t)(wf_hex_lut[src[p]] - 1u);
                p += 1u;
            }
            p = val < 0x80u && p - (pos + 4u) < 2u ? p : len;
        }
        else if (e >= '0' && e <= '7')
        {
            val = (uint32_t)(e - '0');
            for (uint32_t k = 0u; k < 2u && p < len && src[p] >= '0' && src[p] <= '7'; k += 1u)
            {
                val = (val << 3) | (uint32_t)(src[p++] - '0');
            }
            p = val < 0x80u ? p : len;
        }
        else
        {
            p = len;
        }
    }
    else if (p < len && wf_char3_mid_lut[src[p]] != 0u)
    {
        // A lone byte above 0x7f, a quote or a raw line end is not a plain 3-byte constant: the cold path decodes it.
        val = (uint32_t)(int32_t)(int8_t)src[p];
        p += 1u;
    }
    // A quote in the opening position is an empty constant or the first quote of '''; the cold path refuses it.
    if (BUSTER_LIKELY(p < len && src[p] == '\'' && src[pos + 1u] != '\''))
    {
        *out_val = val;
        result = p + 1u;
#if BUSTER_WF_CXX
        result += cxx_literal_suffix(src, result, len, false);
#endif
    }
    else
    {
        result = wf_scan_char_cold(eng, src, pos, len, out_val);
    }
    return result;
}

static inline __attribute__((always_inline)) uint32_t wf_strip_lit_prefix(
    const WfEngine* eng, const uint8_t* src, const uint8_t* kinds, const uint8_t* lens, const uint32_t* datas, uint32_t count, uint32_t lit_pos)
{
    uint32_t result;
    bool done = false;
    if (BUSTER_UNLIKELY(count > 0u && kinds[count - 1u] == WF_TOK_IDENT))
    {
        const uint32_t pl = lens[count - 1u];
        const uint32_t po = datas[count - 1u];
        if (po + pl == lit_pos &&
            ((pl == 1u && (src[po] == 'L' || src[po] == 'u' || src[po] == 'U')) ||
             (pl == 2u && src[po] == 'u' && src[po + 1u] == '8')))
        {
            // In `1.L"a"` and `1e+L"a"` the letter belongs to the number.
            const bool number = po != 0u && (src[po - 1u] == '.' || wf_num_is_sign(src[po - 1u])) &&
                                wf_num_covers_cold(src, eng->cur_src_start, po, wf_pp_digit_seps_enabled(eng));
            result = count - (number ? 0u : 1u);
            done = true;
        }
    }
    if (!done)
    {
        result = count;
    }
    return result;
}

// A character constant at lit_pos after an identifier, which may be its prefix (L, u, U, u8): emits it after the tile's
// first count tokens, in place of the prefix, and returns the new count. A prefix makes the constant decoded again
// with it (#5419), which gives u and U their types; an untyped nonnegative constant keeps its source spelling as
// WF_TOK_SPELL (#5448); otherwise the token is val's, as wf_lex_char_tok emits it.
BUSTER_WF_PRESERVE_COLD
static uint32_t wf_lex_char_after_ident_cold(WfEngine* eng, uint32_t count, uint32_t lit_pos, uint32_t tok_len, uint32_t val)
{
    WfTile* const tile = eng->tile;
    const uint32_t idx = wf_strip_lit_prefix(eng, eng->src, tile->kind, tile->tok_len, tile->data, count, lit_pos);
    uint8_t kind = WF_TOK_CHAR;
    uint32_t data = val;
    if (idx != count)
    {
        const uint32_t src_off = tile->data[idx];
        const WfCharConst cc = wf_char_const_cold(eng, eng->src, lit_pos, (uint64_t)eng->cur_src_end, true);
        data = wf_char_const_tok_src_cold(eng, cc, WF_TOK_CHAR, &kind, src_off);
    }
    else if ((int32_t)val >= 0)
    {
        kind = WF_TOK_SPELL;
        data = lit_pos;
    }
    tile->kind[idx] = kind;
    tile->tok_len[idx] = (uint8_t)tok_len;
    tile->data[idx] = data;
    return idx + 1u;
}

// Emits the character constant at lit_pos, tok_len bytes long and of value val, after the tile's first count tokens;
// returns the new count. One after an identifier, which may be its prefix, goes to wf_lex_char_after_ident_cold.
static inline __attribute__((always_inline)) uint32_t wf_lex_char_tok(
    WfEngine* eng, uint8_t* kinds, uint8_t* lens, uint32_t* datas, uint32_t count, uint32_t lit_pos, uint32_t tok_len, uint32_t val)
{
    uint32_t result;
    if (BUSTER_UNLIKELY(count > 0u && kinds[count - 1u] == WF_TOK_IDENT))
    {
        result = wf_lex_char_after_ident_cold(eng, count, lit_pos, tok_len, val);
    }
    else if ((int32_t)val >= 0)
    {
        kinds[count] = WF_TOK_SPELL;
        lens[count] = (uint8_t)tok_len;
        datas[count] = lit_pos;
        result = count + 1u;
    }
    else
    {
        kinds[count] = WF_TOK_CHAR;
        lens[count] = (uint8_t)tok_len;
        datas[count] = val;
        result = count + 1u;
    }
    return result;
}

// Whether token t, lexed from the source, ends at pos.
static inline bool wf_spl_tok_ends_at(const uint8_t* kinds, const uint8_t* lens, const uint32_t* datas, uint32_t t, uint64_t pos)
{
    const uint8_t k = kinds[t];
    const bool from_src = k == WF_TOK_IDENT || k == WF_TOK_INT || wf_punct_tok_len(k) != 0u;
    return from_src && (uint64_t)datas[t] + (uint64_t)lens[t] == pos;
}

// A splice at pos, between two lexed tokens (#5312). If it may join them, the rewrite starts at the token before it,
// or at the first of the pp-number pieces (`1e` `+`, wf_lex_piece_joins) glued to it, all still in this lexing round;
// if a splice moved, those tokens are taken back and the lexer reads the line again from there. Returns where to lex:
// there, or `next`. Out of line, so that the lexer's paths that reach it keep their registers.
BUSTER_WF_PRESERVE_FE_COLD
static uint64_t wf_splice_join_tokens_cold(WfEngine* eng, uint64_t pos, uint64_t next)
{
    const uint8_t* const src = eng->src;
    const uint64_t len = (uint64_t)eng->cur_src_end;
    const uint64_t after = wf_spl_skip(src, pos, len);
    const bool may_join = after > pos && pos > eng->cur_src_start && wf_splice_joins(src[pos - 1u], after < len ? src[after] : 0u);
    WfTile* const tile = eng->tile;
    uint32_t t = tile->count;
    uint64_t start = pos;
    bool glued = may_join;
    while (glued && t > eng->lex_start_count && t + 8u > tile->count && wf_spl_tok_ends_at(tile->kind, tile->tok_len, tile->data, t - 1u, start))
    {
        const uint8_t k = tile->kind[t - 1u];
        t -= 1u;
        start = tile->data[t];
        glued = k == WF_TOK_INT || k == WF_TOK_IDENT || k == WF_TOK_DOT || k == WF_TOK_PLUS || k == WF_TOK_MINUS;
    }
#if BUSTER_WF_CXX
    // A literal whose suffix goes on behind the splice: its datum is its place, or its quote's.
    if (may_join && start == pos && t > eng->lex_start_count && (tile->kind[t - 1u] == WF_TOK_STR || tile->kind[t - 1u] == WF_TOK_SPELL))
    {
        t -= 1u;
        start = tile->data[t];
    }
#endif
    uint64_t result = next;
    if (start < pos && wf_splice_rewrite_cold(eng, start, false))
    {
        tile->count = t;
        result = start;
    }
    return result;
}

// An escaped character constant [pos, end) longer than 4 bytes: whether it held a splice (#5312), which the rewrite
// moved past its closing quote.
BUSTER_WF_PRESERVE_FE_COLD
static bool wf_splice_char_cold(WfEngine* eng, uint64_t pos, uint64_t end)
{
    return memchr(eng->src + pos, '\n', end - pos) != NULL && wf_splice_rewrite_cold(eng, pos, false);
}

// A string literal at pos with a newline in it, or that reaches the end of the file (wf_scan_string_src, which ended it
// at `end`): returns the position after its closing quote, or 0 if its logical line leaves it open (#5894). If a splice
// cut one of its escapes (#5775), the rewrite moves its splices past its closing quote, so that every later stage, which
// reads the literal's text from the source, decodes its escapes as phase 5 does.
BUSTER_WF_PRESERVE_FE_COLD
static uint64_t wf_lex_string_line_cold(WfEngine* eng, uint64_t pos, uint64_t end)
{
    if (BUSTER_UNLIKELY(eng->cur_cr_end == 0u && end > pos && memchr(eng->src + pos, '\r', end - pos) != NULL))
    {
        wf_on_cr_cold(eng, end);
    }
    wf_cr_check_line_cold(eng, pos);
    const uint64_t len = (uint64_t)eng->cur_src_end;
    const WfSplLiteral lit = wf_spl_literal(eng->src, pos, len);
    uint64_t result = lit.open ? 0u : end;
    if (!lit.open && lit.cut && wf_splice_rewrite_cold(eng, pos, false))
    {
        result = wf_scan_string(eng->src, pos, len);
    }
    return result;
}

// The character constant just emitted as the tile's last token, of a negative value ('\377', #5419): a plain one
// becomes an int WF_TOK_INT64, since an INT token's value is below 2^31, and one that clang refuses a WF_TOK_SPELL
// (#5895).
BUSTER_WF_PRESERVE_FE_COLD
static void wf_lex_char_neg_cold(WfEngine* eng, uint32_t pos)
{
    WfTile* const tile = eng->tile;
    const uint32_t last = tile->count - 1u;
    if (tile->kind[last] == WF_TOK_CHAR && (int32_t)tile->data[last] < 0)
    {
        const WfCharConst cc = wf_char_const_cold(eng, eng->src, pos, (uint64_t)eng->cur_src_end, true);
        uint8_t kind = WF_TOK_CHAR;
        tile->data[last] = wf_char_const_tok_src_cold(eng, cc, WF_TOK_CHAR, &kind, pos);
        tile->kind[last] = kind;
    }
}

// Handles an apostrophe at pos in C23 mode when it continues a pp-number emitted in the current tile (#6766).
// Rewinds the preceding pp-number pieces in the tile, rewrites any joining splice inside the pp-number, and emits
// one token for the entire pp-number. Returns true when handled and sets *out_next to where lexing resumes.
BUSTER_WF_PRESERVE_FE_COLD
static bool wf_lex_digit_sep_cold(WfEngine* eng, uint64_t pos, uint64_t* out_next)
{
    bool handled = false;
    const uint8_t* const src = eng->src;
    const uint64_t len = (uint64_t)eng->cur_src_end;
    const uint64_t after_q = wf_spl_skip(src, pos + 1u, len);
    if (after_q < len && wf_num_is_digit_sep_next(src[after_q]))
    {
        WfTile* const tile = eng->tile;
        uint32_t run_tok = tile->count;
        uint64_t run_start = pos;
        bool walk = true;
        while (walk && run_tok > eng->lex_start_count)
        {
            const uint32_t prev = run_tok - 1u;
            const uint8_t pk = tile->kind[prev];
            const bool piece = pk == WF_TOK_INT || pk == WF_TOK_IDENT || pk == WF_TOK_DOT || pk == WF_TOK_PLUS || pk == WF_TOK_MINUS;
            const uint64_t pend = piece ? ((pk == WF_TOK_INT || pk == WF_TOK_IDENT)
                                               ? (uint64_t)wf_tile_word_end(eng, tile, prev)
                                               : (uint64_t)tile->data[prev] + (uint64_t)tile->tok_len[prev])
                                        : 0u;
            if (piece && pend == run_start)
            {
                run_tok = prev;
                run_start = tile->data[prev];
            }
            else
            {
                walk = false;
            }
        }
        uint64_t num_start = UINT64_MAX;
        uint64_t p = run_start;
        while (p < pos && num_start == UINT64_MAX)
        {
            if (wf_num_digit(src[p]) || (src[p] == '.' && p + 1u < pos && wf_num_digit(src[p + 1u])))
            {
                const uint64_t candidate = p;
                const uint64_t end = wf_num_end(src, p + 1u, true);
                if (end >= pos)
                {
                    num_start = candidate;
                }
                p = end;
            }
            else if (src[p] == '.')
            {
                p += (p + 2u < pos && src[p + 1u] == '.' && src[p + 2u] == '.') ? 3u : 1u;
            }
            else
            {
                p += 1u;
                while (p < pos && wf_ident_char_lut[src[p - 1u]] != 0u && wf_ident_char_lut[src[p]] != 0u)
                {
                    p += 1u;
                }
            }
        }
        uint32_t start_tok = tile->count;
        if (num_start != UINT64_MAX)
        {
            for (uint32_t t = run_tok; t < tile->count && start_tok == tile->count; t += 1u)
            {
                if ((uint64_t)tile->data[t] == num_start)
                {
                    start_tok = t;
                }
            }
        }
        if (start_tok < tile->count)
        {
            bool needs_splice = after_q > pos + 1u;
            uint64_t num_end = needs_splice ? pos : wf_num_end(src, pos, true);
            if (!needs_splice && num_end < len && src[num_end] == '\\')
            {
                const uint64_t after_s = wf_spl_skip(src, num_end, len);
                if (after_s > num_end && after_s < len)
                {
                    const uint8_t d = src[after_s];
                    const uint8_t prev_b = (uint8_t)(src[num_end - 1u] | 0x20u);
                    const uint64_t after_sep = d == '\'' ? wf_spl_skip(src, after_s + 1u, len) : len;
                    const bool sep_cont = d == '\'' && after_sep < len && wf_num_is_digit_sep_next(src[after_sep]);
                    needs_splice = sep_cont || wf_ident_char_lut[d] != 0u || d == '.' ||
                                   (wf_num_is_sign(d) && (prev_b == 'e' || prev_b == 'p'));
                }
            }
            if (!needs_splice && num_end + 1u < len && src[num_end] == '\'' && src[num_end + 1u] == '\\')
            {
                const uint64_t after_s = wf_spl_skip(src, num_end + 1u, len);
                needs_splice = after_s > num_end + 1u && after_s < len && wf_num_is_digit_sep_next(src[after_s]);
            }
            if (needs_splice && wf_splice_rewrite_cold(eng, num_start, false))
            {
                tile->count = start_tok;
                *out_next = num_start;
                handled = true;
            }
            else
            {
                const uint64_t before = wf_spl_skip_back(src, num_start, eng->cur_src_start);
                const bool dot_touches = src[num_start] == '.' && before > eng->cur_src_start &&
                                         wf_ident_char_lut[src[before - 1u]] != 0u;
                uint8_t tk = WF_TOK_PP_NUMBER;
                uint8_t tl = 0u;
                uint32_t td = 0u;
                wf_pp_parse_c23_num_cold(eng, src + num_start, (uint32_t)(num_end - num_start), (uint32_t)num_start,
                                         dot_touches, &tk, &tl, &td);
                if (tk == WF_TOK_PP_NUMBER)
                {
                    td = wf_intern_one(eng, src + num_start, (uint32_t)(num_end - num_start), NULL);
                }
                tile->kind[start_tok] = tk;
                tile->tok_len[start_tok] = tl;
                tile->data[start_tok] = td;
                tile->count = start_tok + 1u;
                if (tk == WF_TOK_FLOAT)
                {
                    tile->saw_float = true;
                }
                *out_next = num_end;
                handled = true;
            }
        }
    }
    return handled;
}

// A character constant at pos that wf_lex_tile_core leaves to wf_consume_special_rare (an escape, or more than one
// character): emits it and returns where lexing goes on. An escape is 4 bytes long ('\n'); a longer constant, or an
// empty one, which clang refuses (#5895), may hold a splice (#5312), which the rewrite moves past the closing quote
// before the constant is lexed again. Out of line, so that wf_consume_special_rare keeps its registers.
BUSTER_WF_PRESERVE_WARM_FE
static uint64_t wf_lex_char_warm(WfEngine* eng, uint64_t pos)
{
    uint64_t next = pos;
    if (BUSTER_UNLIKELY(wf_pp_digit_seps_enabled(eng)) && wf_lex_digit_sep_cold(eng, pos, &next))
    {
    }
    else
    {
        const uint8_t* const src = eng->src;
        WfTile* const tile = eng->tile;
        uint32_t cval = 0u;
        const uint64_t end = wf_scan_char(eng, src, pos, (uint64_t)eng->cur_src_end, &cval);
        if (BUSTER_LIKELY(end - pos == 4u && (int32_t)cval >= 0) || !wf_splice_char_cold(eng, pos, end))
        {
            tile->count = wf_lex_char_tok(eng, tile->kind, tile->tok_len, tile->data, tile->count, (uint32_t)pos, (uint32_t)(end - pos), cval);
            if (BUSTER_UNLIKELY((int32_t)cval < 0))
            {
                wf_lex_char_neg_cold(eng, (uint32_t)pos);
            }
            next = end;
        }
    }
    return next;
}

// Whether an unescaped newline is right before the '#' at pos, as it is for nearly every directive. One test of the two
// bytes before it: a `\` or CR before the newline (a splice, or a CR LF line end) and the six rare bytes that the mask
// takes with them, as in wf_skip_hash_class, say no and leave it to wf_hash_starts_line_cold.
static inline __attribute__((always_inline)) bool wf_hash_after_newline(const uint8_t* src, uint64_t pos)
{
    return pos > 1u && src[pos - 1u] == '\n' && (src[pos - 2u] & 0xaeu) != 0x0cu;
}

// wf_hash_starts_line for a '#' (or '%:') that has more than an unescaped newline before it: white space, a comment, a
// splice or a token. After the end of a comment or of a spliced line the text from the last place known to be outside
// comments decides: the last tokens of this round name one, and so does the last '#' checked here, without which many
// such lines after one token would each lex all of them again.
BUSTER_WF_PRESERVE_COLD
static bool wf_hash_starts_line_cold(WfEngine* eng, uint64_t pos)
{
    const uint8_t* const src = eng->src;
    const uint64_t floor = eng->cur_src_start;
    uint64_t line = pos;
    while (line > floor && src[line - 1u] <= ' ' && src[line - 1u] != '\n' && src[line - 1u] != '\r' && !wf_is_control_stray(src[line - 1u]))
    {
        line -= 1u;
    }
    const uint8_t before = line > floor ? src[line - 1u] : (uint8_t)'\n';
    // A lone CR ends a line to clang.
    bool result = before == '\r' || (before == '\n' && !wf_newline_escaped(src, floor, line));
    if (!result && (before == '\n' || before == '/'))
    {
        const WfTile* const tile = eng->tile;
        uint64_t p = eng->lex_hash_pos >= floor && eng->lex_hash_pos < pos ? eng->lex_hash_pos : floor;
        bool found = false;
        for (uint32_t t = tile->count; t > eng->lex_start_count && t + 16u > tile->count && !found; t -= 1u)
        {
            const uint8_t k = tile->kind[t - 1u];
            const uint64_t at = tile->data[t - 1u];
            const bool from_src = k == WF_TOK_IDENT || k == WF_TOK_STR || k == WF_TOK_SPELL || k == WF_TOK_STRAY || wf_punct_tok_len(k) != 0u;
            found = from_src && at > p && at < pos;
            p = found ? at : p;
        }
        bool token = false;
        const bool hidden = wf_lex_to_hash_cold(src, pos, &p, &token, wf_pp_digit_seps_enabled(eng));
        result = hidden || !token;
        eng->lex_hash_pos = (uint32_t)pos;
    }
    return result;
}

// Whether the '#' (or '%:') at pos, which the lexer meets outside comments and literals, is the first token of its
// logical line, so that it starts a directive (C17 6.10p2, #5912). Any other '#' is a punctuator that no C syntax takes:
// a WF_TOK_STRAY, which a macro's argument may spell or drop.
static inline __attribute__((always_inline)) bool wf_hash_starts_line(WfEngine* eng, uint64_t pos)
{
    return BUSTER_LIKELY(wf_hash_after_newline(eng->src, pos)) || wf_hash_starts_line_cold(eng, pos);
}

// '%' takes the rare path (#5303), so its digraphs cost the vector loop nothing: '%:' is '#' and starts a directive
// as '#' does; its two bytes become "# " in place (a read-only mapped source is made writable first, as a splice rewrite
// does), so every directive handler and a lex that stops at the directive and resumes there see an ordinary '#'. '%>'
// is '}', '%=' and '%' are themselves, and a '%' right after a '<' token turns it into '<%', '{'. A '%:' that isn't first
// on its line keeps its bytes, for `#` to spell: a WF_TOK_STRAY '%' and the ':' behind it (#5912).
BUSTER_WF_COLD
static uint64_t wf_lex_percent_cold(WfEngine* eng, uint64_t pos)
{
    uint8_t* const src = eng->src;
    WfTile* const tile = eng->tile;
    const uint8_t c1 = src[pos + 1u];
    uint64_t next = pos + 1u;
    const uint32_t n = tile->count;
    if (c1 == ':' && wf_hash_starts_line(eng, pos))
    {
        next = pos + 2u;
        if (wf_src_make_writable_cold(eng, pos))
        {
            src[pos] = '#';
            src[pos + 1u] = ' ';
            next = wf_handle_directive(eng, pos);
        }
    }
    else if (n > 0u && tile->kind[n - 1u] == WF_TOK_LT && (uint64_t)tile->data[n - 1u] + 1u == pos && tile->tok_len[n - 1u] == 1u)
    {
        tile->kind[n - 1u] = WF_TOK_LBRACE;
        tile->tok_len[n - 1u] = 2u;
    }
    else
    {
        const bool two = c1 == '>' || c1 == '=';
        const bool hash = c1 == ':';
        eng->saw_stray = eng->saw_stray || hash;
        tile->kind[n] = c1 == '>' ? WF_TOK_RBRACE : (c1 == '=' ? WF_TOK_MOD_ASSIGN : (hash ? WF_TOK_STRAY : WF_TOK_PERCENT));
        tile->tok_len[n] = two ? 2u : 1u;
        tile->data[n] = (uint32_t)pos;
        tile->count = n + 1u;
        next = pos + (two ? 2u : 1u);
    }
    return next;
}

// A byte that begins no C token in active code (#5450): '@', '`', a '\' that splices nothing, a non-ASCII byte, a control
// byte (#5914), or a '#' that starts no directive (#5912), one of two in '##'.
// A '\' followed by blanks and a newline is a splice to clang. A stray byte is kept as a WF_TOK_STRAY token, so that
// the preprocessor can discard it, spell it in '#', or let it reach the cold rejection. Whether it stands in a macro's
// arguments is the expander's to say: in `C(D)(@)` it may, after C's expansion ends in D (#5895).
BUSTER_WF_PRESERVE_COLD
static uint64_t wf_lex_stray_cold(WfEngine* eng, uint64_t pos)
{
    WfTile* const tile = eng->tile;
    const uint8_t* const src = eng->src;
    const uint64_t len = (uint64_t)eng->cur_src_end;
    if (BUSTER_UNLIKELY(src[pos] == '\\'))
    {
        uint64_t k = pos + 1u;
        while (k < len && wf_nl_tail_lut[src[k]] != 0u && src[k] != '\\')
        {
            k += 1u;
        }
        if (k < len && wf_cr_unchecked(eng, src[k] == '\r', k + 1u))
        {
            wf_on_cr_cold(eng, k);
        }
    }
    const bool splice = wf_spl_len(src, pos, len) != 0u;
    if (splice)
    {
        // A splice with blanks (#5980): without them the lexer reads it as any other. Where they can't be moved, the compile has failed.
        (void)wf_blank_splices_move_cold(eng, pos);
    }
    else
    {
        const uint32_t idx = tile->count;
        tile->kind[idx] = WF_TOK_STRAY;
        tile->tok_len[idx] = 1u;
        tile->data[idx] = (uint32_t)pos;
        tile->count = idx + 1u;
        eng->saw_stray = true;
    }
    return splice ? pos : pos + 1u;
}

// A string literal at pos that its logical line leaves open (#5894). To clang the rest of the line is one invalid token
// with its prefix: harmless in a macro argument that is discarded, spelled by '#', and an error anywhere else. So it is
// a WF_TOK_STRAY token at its quote, as a stray byte is (#5450), and refused where it survives. Returns the line's end.
BUSTER_WF_PRESERVE_COLD
static uint64_t wf_lex_open_string_cold(WfEngine* eng, uint64_t pos)
{
    WfTile* const tile = eng->tile;
    const uint32_t idx = wf_strip_lit_prefix(eng, eng->src, tile->kind, tile->tok_len, tile->data, tile->count, (uint32_t)pos);
    tile->kind[idx] = WF_TOK_STRAY;
    tile->tok_len[idx] = 1u;
    tile->data[idx] = (uint32_t)pos;
    tile->count = idx + 1u;
    eng->saw_stray = true;
    return wf_spl_literal(eng->src, pos, (uint64_t)eng->cur_src_end).end;
}

// The '#' at pos, which the vector loop or the rare path met: a directive, or a stray token. Returns where to go on. The
// test is here, not in its callers, and the calling convention is wf_handle_directive's, so that wf_lex_tile_core's code
// and the places of the hot functions behind it stay as they were (#5912).
BUSTER_WF_PRESERVE_WARM_FE
static uint64_t wf_lex_hash_warm(WfEngine* eng, uint64_t pos)
{
    uint64_t next = pos + 1u;
    if (BUSTER_LIKELY(wf_hash_starts_line(eng, pos)))
    {
        next = wf_handle_directive(eng, pos);
    }
    else
    {
        wf_lex_stray_cold(eng, pos);
    }
    return next;
}

static inline __attribute__((always_inline)) uint64_t wf_consume_special_rare(WfEngine* eng, uint64_t pos)
{
    const uint8_t* const src = eng->src;
    const uint64_t len = (uint64_t)eng->cur_src_end;
    WfTile* const tile = eng->tile;
    const uint8_t c0 = src[pos];
    uint64_t next;
    if (BUSTER_LIKELY(c0 == '#'))
    {
        next = wf_lex_hash_warm(eng, pos);
    }
    else if (c0 == '"')
    {
        bool newline = false;
        uint64_t end = wf_scan_string_src(src, pos, len, &newline);
        // Or it goes on behind the part of the text that is checked.
        if (BUSTER_UNLIKELY(newline || end == len || end > (uint64_t)(eng->cur_cr_end - 1u)))
        {
            end = wf_lex_string_line_cold(eng, pos, end);
        }
        if (BUSTER_LIKELY(end != 0u))
        {
            const uint32_t idx = wf_strip_lit_prefix(eng, src, tile->kind, tile->tok_len, tile->data, tile->count, (uint32_t)pos);
            tile->kind[idx] = WF_TOK_STR;
            const uint64_t slen = end - pos;
            tile->tok_len[idx] = slen < 255u ? (uint8_t)slen : 255u;
            tile->data[idx] = (uint32_t)pos;
            tile->count = idx + 1u;
            next = end;
        }
        else
        {
            next = wf_lex_open_string_cold(eng, pos);
        }
    }
    else if (c0 == '\'')
    {
        next = wf_lex_char_warm(eng, pos);
    }
    else if (c0 == '%')
    {
        next = wf_lex_percent_cold(eng, pos);
    }
    else if (c0 == '/' && src[pos + 1u] == '/')
    {
        next = wf_warp_line(eng, pos + 2u, len);
    }
    else if (c0 == '/')
    {
        const bool is_eq = (src[pos + 1u] == '=');
        const uint32_t idx = tile->count;
        tile->kind[idx] = is_eq ? WF_TOK_DIV_ASSIGN : WF_TOK_SLASH;
        tile->tok_len[idx] = is_eq ? 2u : 1u;
        tile->data[idx] = (uint32_t)pos;
        tile->count = idx + 1u;
        next = pos + (is_eq ? 2u : 1u);
    }
    else if (c0 == '\r')
    {
        if (BUSTER_UNLIKELY(wf_cr_unchecked(eng, 1u, pos + 1u)))
        {
            wf_on_cr_cold(eng, pos);
        }
        next = pos + 1u;
    }
    else if (c0 == '\\')
    {
        if (BUSTER_UNLIKELY(wf_cr_unchecked(eng, src[pos + 1u] == '\r', pos + 2u)))
        {
            wf_on_cr_cold(eng, pos + 1u);
        }
        if (src[pos + 1u] == '\n' || (src[pos + 1u] == '\r' && src[pos + 2u] == '\n'))
        {
            next = wf_splice_join_tokens_cold(eng, pos, pos + (src[pos + 1u] == '\r' ? 3u : 2u));
        }
        else
        {
            next = wf_lex_stray_cold(eng, pos);
        }
    }
    else
    {
        next = wf_lex_stray_cold(eng, pos);
    }
    return next;
}

// Recognize an initializer before compacting comma-terminated byte values.
// A run can continue across a tile or start part way through a list.
BUSTER_WF_WARM_FE
static bool wf_lex_raw_context(const WfEngine* eng, const uint8_t* k, uint32_t n, bool* need_comma)
{
    bool ok = false;
    *need_comma = false;
    if (n == 0u)
    {
        ok = eng->lex_in_raw_init;
        *need_comma = ok && eng->lex_raw_need_comma;
    }
    else if (k[n - 1u] == WF_TOK_RAW_BYTES)
    {
        ok = true;
    }
    else if (n >= 2u && k[n - 1u] == WF_TOK_LBRACE && k[n - 2u] == WF_TOK_ASSIGN &&
             (n < 3u || k[n - 3u] == WF_TOK_RBRACKET || k[n - 3u] == WF_TOK_IDENT))
    {
        ok = true;
    }
    else if ((n >= 2u && ((k[n - 1u] == WF_TOK_COMMA && k[n - 2u] == WF_TOK_INT) ||
                          (k[n - 1u] == WF_TOK_INT && k[n - 2u] == WF_TOK_COMMA))) ||
             (n == 1u && eng->lex_in_raw_init &&
              ((eng->lex_raw_need_comma && k[0] == WF_TOK_COMMA) ||
               (!eng->lex_raw_need_comma && k[0] == WF_TOK_INT))))
    {
        const bool trailing_int = (k[n - 1u] == WF_TOK_INT);
        uint32_t j = trailing_int ? (n - 1u) : n;
        const __m128i pairs = _mm_set1_epi16((short)(WF_TOK_INT | (WF_TOK_COMMA << 8)));
        while (j >= 16u && _mm_cmpeq_epi8_mask(_mm_loadu_si128((const __m128i*)(k + j - 16u)), pairs) == 0xffffu)
        {
            j -= 16u;
        }
        while (j >= 2u && k[j - 1u] == WF_TOK_COMMA && k[j - 2u] == WF_TOK_INT)
        {
            j -= 2u;
        }
        if (j == 0u)
        {
            ok = eng->lex_in_raw_init && !eng->lex_raw_need_comma;
        }
        else if (j == 1u && k[0] == WF_TOK_COMMA)
        {
            ok = eng->lex_in_raw_init && eng->lex_raw_need_comma;
        }
        else
        {
            ok = (j >= 1u && k[j - 1u] == WF_TOK_RAW_BYTES) ||
                 (j >= 2u && k[j - 1u] == WF_TOK_LBRACE && k[j - 2u] == WF_TOK_ASSIGN &&
                  (j < 3u || k[j - 3u] == WF_TOK_RBRACKET || k[j - 3u] == WF_TOK_IDENT));
        }
        *need_comma = ok && trailing_int;
    }
    return ok;
}

// Consume 60 input bytes per step with four bytes of lookahead. Each start
// must cover a whole decimal byte and its comma. A malformed or wider token
// leaves its first byte uncovered, so the ordinary lexer resumes there.
BUSTER_WF_WARM_FE
static uint32_t wf_lex_decimal_bytes(const uint8_t** cursor, const uint8_t* end, uint8_t* out, uint32_t limit)
{
    static const uint8_t tens[64] __attribute__((aligned(64))) = { 0, 10, 20, 30, 40, 50, 60, 70, 80, 90 };
    static const uint8_t hundreds[64] __attribute__((aligned(64))) = { 0, 100, 200 };
    const __m512i next = _mm512_load_si512(wf_shift1_64);
    const uint64_t step = (UINT64_C(1) << 60) - 1u;
    const uint8_t* p = *cursor;
    uint32_t total = 0u;
    uint64_t carry = 0u;
    while ((size_t)(end - p) >= 64u && total + 32u <= limit)
    {
        const __m512i v = _mm512_loadu_si512(p);
        const __m512i d = _mm512_sub_epi8(v, _mm512_set1_epi8('0'));
        const uint64_t digits = _mm512_cmple_epu8_mask(d, _mm512_set1_epi8(9));
        const uint64_t commas = _mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8(','));
        const uint64_t spaces = _mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8(' ')) |
            _mm512_cmple_epu8_mask(_mm512_sub_epi8(v, _mm512_set1_epi8('\t')), _mm512_set1_epi8(4));
        const uint64_t starts = step & digits & ~((digits << 1) | carry);
        const uint64_t one = starts & (commas >> 1);
        // A leading zero on a multi-digit literal requires octal parsing.
        const uint64_t multi = starts & (digits >> 1) & _mm512_test_epi8_mask(d, d);
        const uint64_t two = multi & (commas >> 2);
        const __m512i pair = _mm512_add_epi8(_mm512_permutexvar_epi8(d, _mm512_load_si512(tens)),
                                             _mm512_permutexvar_epi8(next, d));
        const __m512i suffix = _mm512_permutexvar_epi8(next, pair);
        const __m512i triple = _mm512_add_epi8(_mm512_permutexvar_epi8(d, _mm512_load_si512(hundreds)), suffix);
        const uint64_t fits = _mm512_mask_cmpge_epu8_mask(_mm512_cmple_epu8_mask(d, _mm512_set1_epi8(2)), triple, suffix);
        const uint64_t three = multi & (digits >> 2) & (commas >> 3) & fits;

        // Accepted spans are disjoint. A step can start at most 30 numbers.
        const uint64_t covered = (one * 3u) | (two * 7u) | (three * 15u);
        const uint64_t bad = step & ~(covered | spaces | carry);
        const uint64_t keep = (one | two | three) & (_blsi_u64(bad) - 1u);
        const __m512i values = _mm512_mask_mov_epi8(_mm512_mask_mov_epi8(d, two, pair), three, triple);
        const __m512i packed = _mm512_maskz_compress_epi8(keep, values);
        _mm256_storeu_si256((__m256i*)(out + total), _mm512_castsi512_si256(packed));
        total += (uint32_t)__builtin_popcountll(keep);
        if (BUSTER_UNLIKELY(bad != 0u))
        {
            p += __builtin_ctzll(bad);
            carry = 0u;
            break;
        }
        carry = covered >> 60;
        p += 60u;
    }
    *cursor = p + __builtin_popcountll(carry);
    return total;
}

BUSTER_WF_WARM_FE
static uint32_t wf_lex_hex_bytes(const uint8_t** cursor, const uint8_t* end, uint8_t* out_ptr, uint32_t out_limit)
{
    const uint8_t* p = *cursor;
    // Single 128-byte LUT encodes hex nibbles (0..15) plus class bits for 'x'/'X' (0x90), ',' (0xA0), ws (0xC0).
    static const uint8_t hex_low_bytes[64] __attribute__((aligned(64))) = {
        0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0xC0, 0xC0, 0x80, 0x80, 0xC0, 0x80, 0x80,
        0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80,
        0xC0, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0xA0, 0x80, 0x80, 0x80,
        0,    1,    2,    3,    4,    5,    6,    7,    8,    9,    0x80, 0x80, 0x80, 0x80, 0x80, 0x80,
    };
    static const uint8_t hex_high_bytes[64] __attribute__((aligned(64))) = {
        0x80, 10,   11,   12,   13,   14,   15,   0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80,
        0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x90, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80,
        0x80, 10,   11,   12,   13,   14,   15,   0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80,
        0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x90, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80,
    };
    const __m512i hex_low = _mm512_load_si512((const void*)hex_low_bytes);
    const __m512i hex_high = _mm512_load_si512((const void*)hex_high_bytes);
    const __m512i v_zero = _mm512_set1_epi8('0');
    const __m512i v_10 = _mm512_set1_epi8(0x10);
    const __m512i v_20 = _mm512_set1_epi8(0x20);
    const __m512i v_40 = _mm512_set1_epi8(0x40);
    const __m256i weights = _mm256_set1_epi16(0x0110);
    const uint64_t mask60 = (UINT64_C(1) << 60) - 1u;
    uint32_t total = 0u;
    uint64_t carry = 0u;

    // Fast packed 5-byte-stride ("0xHH,") AVX-512 decoder: 320B full-line (64B out) + 160B + 80B loops
    // using 3-uop vpermi2b LUT nibble decode + validation and single-check newline folding (#5279).
    if (p + 10u <= end && p[5] == '0' && (p[6] | 32u) == 'x' && p[9] == ',')
    {
        static const uint8_t tmpl40[64] __attribute__((aligned(64))) = {
            '0', 'x', 0, 0, ',', '0', 'x', 0, 0, ',', '0', 'x', 0, 0, ',', '0', 'x', 0, 0, ',',
            '0', 'x', 0, 0, ',', '0', 'x', 0, 0, ',', '0', 'x', 0, 0, ',', '0', 'x', 0, 0, ',',
        };
        static const uint8_t x20_40[64] __attribute__((aligned(64))) = {
            0, 0x20, 0, 0, 0, 0, 0x20, 0, 0, 0, 0, 0x20, 0, 0, 0, 0, 0x20, 0, 0, 0,
            0, 0x20, 0, 0, 0, 0, 0x20, 0, 0, 0, 0, 0x20, 0, 0, 0, 0, 0x20, 0, 0, 0,
        };
        static const uint8_t dig_idx[64] __attribute__((aligned(64))) = {
            2, 3, 7, 8, 12, 13, 17, 18, 22, 23, 27, 28, 32, 33, 37, 38,
            66, 67, 71, 72, 76, 77, 81, 82, 86, 87, 91, 92, 96, 97, 101, 102,
        };
        const __m512i v_tmpl = _mm512_load_si512((const void*)tmpl40);
        const __m512i v_x20 = _mm512_load_si512((const void*)x20_40);
        const __m512i v_didx = _mm512_load_si512((const void*)dig_idx);
        const __m512i v_w64 = _mm512_set1_epi16(0x0110);
        const __mmask64 k_sep = (__mmask64)(
            (UINT64_C(0x13) << 0)  | (UINT64_C(0x13) << 5)  | (UINT64_C(0x13) << 10) | (UINT64_C(0x13) << 15) |
            (UINT64_C(0x13) << 20) | (UINT64_C(0x13) << 25) | (UINT64_C(0x13) << 30) | (UINT64_C(0x13) << 35));

        // Finish the initial partial line (wf_lex_tile_core may have lexed prefix entries on line 1)
        // so the 320B/160B/80B packed loops align cleanly to line starts (e.g. 64-entry / 320B lines).
        bool line_aligned = false;
        while ((size_t)(end - p) >= 104u && total + 16u <= out_limit)
        {
            const __m512i a0 = _mm512_loadu_si512(p);
            const __m512i a1 = _mm512_loadu_si512(p + 40u);
            const __mmask64 bad_sep = _kor_mask64(
                _mm512_mask_cmpneq_epi8_mask(k_sep, _mm512_or_si512(a0, v_x20), v_tmpl),
                _mm512_mask_cmpneq_epi8_mask(k_sep, _mm512_or_si512(a1, v_x20), v_tmpl));
            const __m512i dig = _mm512_permutex2var_epi8(a0, v_didx, a1);
            const __m512i nib = _mm512_permutex2var_epi8(hex_low, dig, hex_high);
            const __mmask64 bad_dig = (__mmask64)(uint32_t)_mm512_movepi8_mask(_mm512_or_si512(nib, dig));
            if (BUSTER_UNLIKELY(!_kortestz_mask64_u8(bad_sep, bad_dig)))
            {
                break;
            }
            _mm_storeu_si128((__m128i*)(out_ptr + total), _mm256_cvtepi16_epi8(_mm256_maddubs_epi16(_mm512_castsi512_si256(nib), weights)));
            total += 16u;
            p += 80u;
            if (p < end && (*p == '\n' || *p == '\r' || *p == ' ' || *p == '\t'))
            {
                while (p < end && (*p == '\n' || *p == '\r' || *p == ' ' || *p == '\t'))
                {
                    p += 1;
                }
                line_aligned = true;
                break;
            }
        }
        while (!line_aligned && (size_t)(end - p) >= 5u && total < out_limit && p[0] == '0' && (p[1] | 32u) == 'x' && p[4] == ',')
        {
            const uint32_t h0 = wf_hex_lut[p[2]];
            const uint32_t h1 = wf_hex_lut[p[3]];
            if (h0 == 0u || h1 == 0u)
            {
                break;
            }
            out_ptr[total++] = (uint8_t)(((h0 - 1u) << 4) | (h1 - 1u));
            p += 5u;
            if (p < end && (*p == '\n' || *p == '\r' || *p == ' ' || *p == '\t'))
            {
                while (p < end && (*p == '\n' || *p == '\r' || *p == ' ' || *p == '\t'))
                {
                    p += 1;
                }
                break;
            }
        }

        while ((size_t)(end - p) >= 344u && total + 64u <= out_limit)
        {
            const __m512i a0 = _mm512_loadu_si512(p);
            const __m512i a1 = _mm512_loadu_si512(p + 40u);
            const __m512i a2 = _mm512_loadu_si512(p + 80u);
            const __m512i a3 = _mm512_loadu_si512(p + 120u);
            const __mmask64 bs0 = _mm512_mask_cmpneq_epi8_mask(k_sep, _mm512_or_si512(a0, v_x20), v_tmpl);
            const __mmask64 bs1 = _mm512_mask_cmpneq_epi8_mask(k_sep, _mm512_or_si512(a1, v_x20), v_tmpl);
            const __mmask64 bs2 = _mm512_mask_cmpneq_epi8_mask(k_sep, _mm512_or_si512(a2, v_x20), v_tmpl);
            const __mmask64 bs3 = _mm512_mask_cmpneq_epi8_mask(k_sep, _mm512_or_si512(a3, v_x20), v_tmpl);
            const __m512i d01 = _mm512_permutex2var_epi8(a0, v_didx, a1);
            const __m512i d23 = _mm512_permutex2var_epi8(a2, v_didx, a3);
            const __m512i dig0 = _mm512_inserti64x4(d01, _mm512_castsi512_si256(d23), 1);
            const __m512i nib0 = _mm512_permutex2var_epi8(hex_low, dig0, hex_high);
            const __mmask64 bd0 = _mm512_movepi8_mask(_mm512_or_si512(nib0, dig0));

            const __m512i b0 = _mm512_loadu_si512(p + 160u);
            const __m512i b1 = _mm512_loadu_si512(p + 200u);
            const __m512i b2 = _mm512_loadu_si512(p + 240u);
            const __m512i b3 = _mm512_loadu_si512(p + 280u);
            const __mmask64 bs4 = _mm512_mask_cmpneq_epi8_mask(k_sep, _mm512_or_si512(b0, v_x20), v_tmpl);
            const __mmask64 bs5 = _mm512_mask_cmpneq_epi8_mask(k_sep, _mm512_or_si512(b1, v_x20), v_tmpl);
            const __mmask64 bs6 = _mm512_mask_cmpneq_epi8_mask(k_sep, _mm512_or_si512(b2, v_x20), v_tmpl);
            const __mmask64 bs7 = _mm512_mask_cmpneq_epi8_mask(k_sep, _mm512_or_si512(b3, v_x20), v_tmpl);
            const __m512i d45 = _mm512_permutex2var_epi8(b0, v_didx, b1);
            const __m512i d67 = _mm512_permutex2var_epi8(b2, v_didx, b3);
            const __m512i dig1 = _mm512_inserti64x4(d45, _mm512_castsi512_si256(d67), 1);
            const __m512i nib1 = _mm512_permutex2var_epi8(hex_low, dig1, hex_high);
            const __mmask64 bd1 = _mm512_movepi8_mask(_mm512_or_si512(nib1, dig1));

            const __mmask64 bad_sep = _kor_mask64(
                _kor_mask64(_kor_mask64(bs0, bs1), _kor_mask64(bs2, bs3)),
                _kor_mask64(_kor_mask64(bs4, bs5), _kor_mask64(bs6, bs7)));
            const __mmask64 bad_dig = _kor_mask64(bd0, bd1);
            if (BUSTER_UNLIKELY(!_kortestz_mask64_u8(bad_sep, bad_dig)))
            {
                break;
            }
            const __m256i pk0 = _mm512_cvtepi16_epi8(_mm512_maddubs_epi16(nib0, v_w64));
            const __m256i pk1 = _mm512_cvtepi16_epi8(_mm512_maddubs_epi16(nib1, v_w64));
            _mm256_storeu_si256((__m256i*)(out_ptr + total), pk0);
            _mm256_storeu_si256((__m256i*)(out_ptr + total + 32u), pk1);
            total += 64u;
            p += 320u;
            if (BUSTER_LIKELY(*p == '\n'))
            {
                p += 1;
            }
            else if (*p != '0')
            {
                while (p < end && (*p == '\n' || *p == '\r' || *p == ' ' || *p == '\t'))
                {
                    p += 1;
                }
            }
        }
        while ((size_t)(end - p) >= 184u && total + 32u <= out_limit)
        {
            const __m512i a0 = _mm512_loadu_si512(p);
            const __m512i a1 = _mm512_loadu_si512(p + 40u);
            const __m512i a2 = _mm512_loadu_si512(p + 80u);
            const __m512i a3 = _mm512_loadu_si512(p + 120u);
            const __mmask64 bs0 = _mm512_mask_cmpneq_epi8_mask(k_sep, _mm512_or_si512(a0, v_x20), v_tmpl);
            const __mmask64 bs1 = _mm512_mask_cmpneq_epi8_mask(k_sep, _mm512_or_si512(a1, v_x20), v_tmpl);
            const __mmask64 bs2 = _mm512_mask_cmpneq_epi8_mask(k_sep, _mm512_or_si512(a2, v_x20), v_tmpl);
            const __mmask64 bs3 = _mm512_mask_cmpneq_epi8_mask(k_sep, _mm512_or_si512(a3, v_x20), v_tmpl);
            const __mmask64 bad_sep = _kor_mask64(_kor_mask64(bs0, bs1), _kor_mask64(bs2, bs3));
            const __m512i d01 = _mm512_permutex2var_epi8(a0, v_didx, a1);
            const __m512i d23 = _mm512_permutex2var_epi8(a2, v_didx, a3);
            const __m512i dig = _mm512_inserti64x4(d01, _mm512_castsi512_si256(d23), 1);
            const __m512i nib = _mm512_permutex2var_epi8(hex_low, dig, hex_high);
            const __mmask64 bad_dig = _mm512_movepi8_mask(_mm512_or_si512(nib, dig));
            if (BUSTER_UNLIKELY(!_kortestz_mask64_u8(bad_sep, bad_dig)))
            {
                break;
            }
            const __m256i packed32 = _mm512_cvtepi16_epi8(_mm512_maddubs_epi16(nib, v_w64));
            _mm256_storeu_si256((__m256i*)(out_ptr + total), packed32);
            total += 32u;
            p += 160u;
            while (p < end && (*p == '\n' || *p == '\r' || *p == ' ' || *p == '\t'))
            {
                p += 1;
            }
        }
        while ((size_t)(end - p) >= 104u && total + 16u <= out_limit)
        {
            const __m512i a0 = _mm512_loadu_si512(p);
            const __m512i a1 = _mm512_loadu_si512(p + 40u);
            const __mmask64 bad_sep = _kor_mask64(
                _mm512_mask_cmpneq_epi8_mask(k_sep, _mm512_or_si512(a0, v_x20), v_tmpl),
                _mm512_mask_cmpneq_epi8_mask(k_sep, _mm512_or_si512(a1, v_x20), v_tmpl));
            const __m512i dig = _mm512_permutex2var_epi8(a0, v_didx, a1);
            const __m512i nib = _mm512_permutex2var_epi8(hex_low, dig, hex_high);
            const __mmask64 bad_dig = (__mmask64)(uint32_t)_mm512_movepi8_mask(_mm512_or_si512(nib, dig));
            if (BUSTER_UNLIKELY(!_kortestz_mask64_u8(bad_sep, bad_dig)))
            {
                break;
            }
            const __m128i packed16 = _mm256_cvtepi16_epi8(_mm256_maddubs_epi16(_mm512_castsi512_si256(nib), weights));
            _mm_storeu_si128((__m128i*)(out_ptr + total), packed16);
            total += 16u;
            p += 80u;
            while (p < end && (*p == '\n' || *p == '\r' || *p == ' ' || *p == '\t'))
            {
                p += 1;
            }
        }
    }
    else if (p + 11u <= end && p[5] == ' ' && p[6] == '0' && (p[7] | 32u) == 'x' && p[10] == ',')
    {
        // Fast packed 6-byte-stride ("0xHH, ") AVX-512 decoder: 95B (+ trailing space/newline) -> 16B out (#5279).
        static const uint8_t tmpl48[64] __attribute__((aligned(64))) = {
            '0', 'x', 0, 0, ',', ' ', '0', 'x', 0, 0, ',', ' ', '0', 'x', 0, 0, ',', ' ', '0', 'x', 0, 0, ',', ' ',
            '0', 'x', 0, 0, ',', ' ', '0', 'x', 0, 0, ',', ' ', '0', 'x', 0, 0, ',', ' ', '0', 'x', 0, 0, ',', ' ',
        };
        static const uint8_t x20_48[64] __attribute__((aligned(64))) = {
            0, 0x20, 0, 0, 0, 0, 0, 0x20, 0, 0, 0, 0, 0, 0x20, 0, 0, 0, 0, 0, 0x20, 0, 0, 0, 0,
            0, 0x20, 0, 0, 0, 0, 0, 0x20, 0, 0, 0, 0, 0, 0x20, 0, 0, 0, 0, 0, 0x20, 0, 0, 0, 0,
        };
        static const uint8_t dig_idx6[64] __attribute__((aligned(64))) = {
            2, 3, 8, 9, 14, 15, 20, 21, 26, 27, 32, 33, 38, 39, 44, 45,
            66, 67, 72, 73, 78, 79, 84, 85, 90, 91, 96, 97, 102, 103, 108, 109,
        };
        const __m512i v_tmpl6 = _mm512_load_si512((const void*)tmpl48);
        const __m512i v_x206 = _mm512_load_si512((const void*)x20_48);
        const __m512i v_didx6 = _mm512_load_si512((const void*)dig_idx6);
        const __mmask64 k_sep6_full = (__mmask64)(
            (UINT64_C(0x33) << 0)  | (UINT64_C(0x33) << 6)  | (UINT64_C(0x33) << 12) | (UINT64_C(0x33) << 18) |
            (UINT64_C(0x33) << 24) | (UINT64_C(0x33) << 30) | (UINT64_C(0x33) << 36) | (UINT64_C(0x33) << 42));
        const __mmask64 k_sep6_end = (__mmask64)(
            (UINT64_C(0x33) << 0)  | (UINT64_C(0x33) << 6)  | (UINT64_C(0x33) << 12) | (UINT64_C(0x33) << 18) |
            (UINT64_C(0x33) << 24) | (UINT64_C(0x33) << 30) | (UINT64_C(0x33) << 36) | (UINT64_C(0x13) << 42));

        bool line_aligned6 = false;
        while ((size_t)(end - p) >= 112u && total + 16u <= out_limit)
        {
            const __m512i a0 = _mm512_loadu_si512(p);
            const __m512i a1 = _mm512_loadu_si512(p + 48u);
            const __mmask64 bad_sep = _kor_mask64(
                _mm512_mask_cmpneq_epi8_mask(k_sep6_full, _mm512_or_si512(a0, v_x206), v_tmpl6),
                _mm512_mask_cmpneq_epi8_mask(k_sep6_end, _mm512_or_si512(a1, v_x206), v_tmpl6));
            const __m512i dig = _mm512_permutex2var_epi8(a0, v_didx6, a1);
            const __m512i nib = _mm512_permutex2var_epi8(hex_low, dig, hex_high);
            const __mmask64 bad_dig = (__mmask64)(uint32_t)_mm512_movepi8_mask(_mm512_or_si512(nib, dig));
            if (BUSTER_UNLIKELY(!_kortestz_mask64_u8(bad_sep, bad_dig)))
            {
                break;
            }
            const __m128i packed16 = _mm256_cvtepi16_epi8(_mm256_maddubs_epi16(_mm512_castsi512_si256(nib), weights));
            _mm_storeu_si128((__m128i*)(out_ptr + total), packed16);
            total += 16u;
            p += 95u;
            if (p < end && *p == ' ' && p + 1u < end && p[1] == '0')
            {
                p += 1;
            }
            else if (p < end && (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t'))
            {
                while (p < end && (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t'))
                {
                    p += 1;
                }
                line_aligned6 = true;
                break;
            }
        }
        while (!line_aligned6 && (size_t)(end - p) >= 5u && total < out_limit && p[0] == '0' && (p[1] | 32u) == 'x' && p[4] == ',')
        {
            const uint32_t h0 = wf_hex_lut[p[2]];
            const uint32_t h1 = wf_hex_lut[p[3]];
            if (h0 == 0u || h1 == 0u)
            {
                break;
            }
            out_ptr[total++] = (uint8_t)(((h0 - 1u) << 4) | (h1 - 1u));
            p += 5u;
            if (p < end && *p == ' ' && p + 1u < end && p[1] == '0')
            {
                p += 1;
            }
            else if (p < end && (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t'))
            {
                while (p < end && (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t'))
                {
                    p += 1;
                }
                break;
            }
        }
        while ((size_t)(end - p) >= 112u && total + 16u <= out_limit)
        {
            const __m512i a0 = _mm512_loadu_si512(p);
            const __m512i a1 = _mm512_loadu_si512(p + 48u);
            const __mmask64 bad_sep = _kor_mask64(
                _mm512_mask_cmpneq_epi8_mask(k_sep6_full, _mm512_or_si512(a0, v_x206), v_tmpl6),
                _mm512_mask_cmpneq_epi8_mask(k_sep6_end, _mm512_or_si512(a1, v_x206), v_tmpl6));
            const __m512i dig = _mm512_permutex2var_epi8(a0, v_didx6, a1);
            const __m512i nib = _mm512_permutex2var_epi8(hex_low, dig, hex_high);
            const __mmask64 bad_dig = (__mmask64)(uint32_t)_mm512_movepi8_mask(_mm512_or_si512(nib, dig));
            if (BUSTER_UNLIKELY(!_kortestz_mask64_u8(bad_sep, bad_dig)))
            {
                break;
            }
            const __m128i packed16 = _mm256_cvtepi16_epi8(_mm256_maddubs_epi16(_mm512_castsi512_si256(nib), weights));
            _mm_storeu_si128((__m128i*)(out_ptr + total), packed16);
            total += 16u;
            p += 95u;
            while (p < end && (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t'))
            {
                p += 1;
            }
        }
    }

    // 2x-unrolled 120B/iter loop: decouples compress/pack/store from carry->bad so iterations execute OoO!
    while ((size_t)(end - p) >= 124u && total + 32u <= out_limit)
    {
        _mm_prefetch((const char*)(p + 1024u), _MM_HINT_T0);
        const __m512i v0 = _mm512_loadu_si512(p);
        const __m512i v1 = _mm512_loadu_si512(p + 60u);
        const __m512i d0 = _mm512_permutex2var_epi8(hex_low, v0, hex_high);
        const __m512i d1 = _mm512_permutex2var_epi8(hex_low, v1, hex_high);
        const __mmask64 asc0 = ~_mm512_movepi8_mask(v0);
        const __mmask64 asc1 = ~_mm512_movepi8_mask(v1);
        const uint64_t val0 = ~(uint64_t)_mm512_movepi8_mask(_mm512_or_si512(d0, v0));
        const uint64_t val1 = ~(uint64_t)_mm512_movepi8_mask(_mm512_or_si512(d1, v1));
        const uint64_t z0 = (uint64_t)_mm512_cmpeq_epi8_mask(v0, v_zero);
        const uint64_t z1 = (uint64_t)_mm512_cmpeq_epi8_mask(v1, v_zero);
        const uint64_t x0 = (uint64_t)_mm512_mask_test_epi8_mask(asc0, d0, v_10);
        const uint64_t x1 = (uint64_t)_mm512_mask_test_epi8_mask(asc1, d1, v_10);
        const uint64_t c0 = (uint64_t)_mm512_mask_test_epi8_mask(asc0, d0, v_20);
        const uint64_t c1 = (uint64_t)_mm512_mask_test_epi8_mask(asc1, d1, v_20);
        const uint64_t w0 = (uint64_t)_mm512_mask_test_epi8_mask(asc0, d0, v_40);
        const uint64_t w1 = (uint64_t)_mm512_mask_test_epi8_mask(asc1, d1, v_40);
        const uint64_t st0 = z0 & (x0 >> 1) & (val0 >> 2) & (val0 >> 3) & (c0 >> 4);
        const uint64_t st1 = z1 & (x1 >> 1) & (val1 >> 2) & (val1 >> 3) & (c1 >> 4);
        const uint64_t cov0 = st0 * 31u;
        const uint64_t cov1 = st1 * 31u;
        const uint64_t bad0 = ~(w0 | cov0 | carry) & mask60;
        const uint64_t bad1 = ~(w1 | cov1 | (cov0 >> 60)) & mask60;
        if (BUSTER_UNLIKELY((bad0 | bad1) != 0u))
        {
            break;
        }
        const __m512i pk0 = _mm512_maskz_compress_epi8((__mmask64)(st0 * 12u), d0);
        const __m512i pk1 = _mm512_maskz_compress_epi8((__mmask64)(st1 * 12u), d1);
        const uint32_t n0 = (uint32_t)__builtin_popcountll(st0);
        const uint32_t n1 = (uint32_t)__builtin_popcountll(st1);
        const __m256i bv0 = _mm256_maddubs_epi16(_mm512_castsi512_si256(pk0), weights);
        const __m256i bv1 = _mm256_maddubs_epi16(_mm512_castsi512_si256(pk1), weights);
        _mm_storeu_si128((__m128i*)(out_ptr + total), _mm256_cvtepi16_epi8(bv0));
        _mm_storeu_si128((__m128i*)(out_ptr + total + n0), _mm256_cvtepi16_epi8(bv1));
        total += n0 + n1;
        carry = cov1 >> 60;
        p += 120u;
    }

    // Single-chunk 60B tail / boundary termination loop.
    while ((size_t)(end - p) >= 64u && total + 16u <= out_limit)
    {
        const __m512i v = _mm512_loadu_si512(p);
        const __m512i digits = _mm512_permutex2var_epi8(hex_low, v, hex_high);
        const __mmask64 asc = ~_mm512_movepi8_mask(v);
        const uint64_t valid = ~(uint64_t)_mm512_movepi8_mask(_mm512_or_si512(digits, v));
        const uint64_t zero = (uint64_t)_mm512_cmpeq_epi8_mask(v, v_zero);
        const uint64_t x = (uint64_t)_mm512_mask_test_epi8_mask(asc, digits, v_10);
        const uint64_t comma = (uint64_t)_mm512_mask_test_epi8_mask(asc, digits, v_20);
        const uint64_t ws = (uint64_t)_mm512_mask_test_epi8_mask(asc, digits, v_40);
        const uint64_t starts = zero & (x >> 1) & (valid >> 2) & (valid >> 3) & (comma >> 4);
        const uint64_t covered = starts * 31u;
        const uint64_t bad = ~(ws | covered | carry) & mask60;
        const uint64_t keep = starts & (_blsi_u64(bad) - 1u);
        const __m512i packed = _mm512_maskz_compress_epi8((__mmask64)(keep * 12u), digits);
        const __m256i values = _mm256_maddubs_epi16(_mm512_castsi512_si256(packed), weights);
        _mm_storeu_si128((__m128i*)(out_ptr + total), _mm256_cvtepi16_epi8(values));
        total += (uint32_t)__builtin_popcountll(keep);
        if (BUSTER_UNLIKELY(bad != 0u))
        {
            p += __builtin_ctzll(bad);
            carry = 0u;
            break;
        }
        carry = covered >> 60;
        p += 60u;
    }
    p += __builtin_popcountll(carry);
    *cursor = p;
    return total;
}

BUSTER_WF_PRESERVE_WARM_FE
static bool wf_lex_try_raw_bytes_cold(WfEngine* eng, uint32_t checked, uint32_t limit)
{
    bool result;
    if (eng->hdr_rec_active || eng->pp_deferred_macro || eng->raw_bytes_count >= eng->raw_bytes_cap)
    {
        result = false;
    }
    else
    {
        WfTile* const tile = eng->tile;
        uint8_t* const out_kind = tile->kind;
        uint8_t* const out_len = tile->tok_len;
        uint32_t* const out_data = tile->data;
        uint32_t count = tile->count;
        if (count + 2u >= limit)
        {
            result = false;
        }
        else
        {
            const uint8_t* const src = eng->src;
            const uint8_t* const raw_start = src + eng->lex_pos;
            const uint8_t* p = raw_start;
            const uint8_t* const end = src + eng->cur_src_end;
            while (p < end && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r'))
            {
                p += 1;
            }

            const uint8_t* comma_at = NULL;
            if (p < end && *p == ',')
            {
                comma_at = p++;
                while (p < end && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r'))
                {
                    p += 1;
                }
            }
            const bool hex = end - p >= 64 && p[0] == '0' && (p[1] | 32u) == 'x' && p[4] == ',';
            const bool decimal = end - p >= 64 && (uint32_t)(p[0] - '0') <= 9u &&
                                 (p[1] == ',' || p[2] == ',' || p[3] == ',');
            if (!(hex || decimal))
            {
                result = false;
            }
            else
            {
                bool need_comma = false;
                if (!wf_lex_raw_context(eng, out_kind, count, &need_comma) || need_comma != (comma_at != NULL))
                {
                    result = false;
                }
                else
                {
                    // A macro argument can require the original commas. Only inspect
                    // parentheses since the last confirmed top-level run in this slice.
                    uint32_t depth = 0u;
                    for (uint32_t i = checked; i < count; i += 64u)
                    {
                        const __m512i k = _mm512_loadu_si512(out_kind + i);
                        const __mmask64 m = count - i >= 64u ? UINT64_MAX : (UINT64_C(1) << (count - i)) - 1u;
                        depth += (uint32_t)__builtin_popcountll(_mm512_mask_cmpeq_epi8_mask(m, k, _mm512_set1_epi8(WF_TOK_LPAREN)));
                        depth -= (uint32_t)__builtin_popcountll(_mm512_mask_cmpeq_epi8_mask(m, k, _mm512_set1_epi8(WF_TOK_RPAREN)));
                    }
                    if (depth != 0u)
                    {
                        result = false;
                    }
                    else
                    {
                        const uint32_t out_base = eng->raw_byte_buf_used;
                        const uint32_t out_limit = (eng->raw_byte_buf_cap > out_base + 32u) ? (eng->raw_byte_buf_cap - out_base - 32u) : 0u;
                        if (out_limit < 32u)
                        {
                            result = false;
                        }
                        else
                        {
                            if (BUSTER_UNLIKELY(!eng->raw_byte_thp_done && (uint64_t)(end - p) >= (UINT64_C(256) << 10)))
                            {
                                // A small initializer near the top of a large unit should
                                // not fault in two huge pages. Sample distant cache lines
                                // to distinguish a long table from scattered short runs.
                                const __m512i comma = _mm512_set1_epi8(',');
                                const uint64_t a = _mm512_cmpeq_epi8_mask(_mm512_loadu_si512(p + 65536u), comma);
                                const uint64_t b = _mm512_cmpeq_epi8_mask(_mm512_loadu_si512(p + 131072u), comma);
                                if (__builtin_popcountll(a) >= 8 && __builtin_popcountll(b) >= 8)
                                {
                                    eng->raw_byte_thp_done = true;
                                    (void)madvise(eng->raw_byte_buf, eng->raw_byte_buf_cap, MADV_HUGEPAGE);
                                    (void)madvise(eng->data_sec, eng->data_cap, MADV_HUGEPAGE);
                                }
                            }

                            uint8_t* const dst = eng->raw_byte_buf + out_base;
                            const uint32_t total = hex ? wf_lex_hex_bytes(&p, end, dst, out_limit)
                                                       : wf_lex_decimal_bytes(&p, end, dst, out_limit);
                            if (BUSTER_UNLIKELY(total >= 16u && (uint64_t)(p - src) + BUSTER_WF_CR_AHEAD > (uint64_t)eng->cur_cr_end &&
                                                wf_cr_unchecked(eng, memchr(raw_start, '\r', (size_t)(p - raw_start)) != NULL, (uint64_t)(p - src))))
                            {
                                wf_on_cr_cold(eng, (uint64_t)(p - src));
                            }
                            if (total < 16u)
                            {
                                result = false;
                            }
                            else
                            {
                                const uint32_t rb_idx = eng->raw_bytes_count;
                                eng->raw_bytes[rb_idx] = (WfRawBytes){ .offset = out_base, .length = total };
                                eng->raw_bytes_count = rb_idx + 1u;
                                eng->raw_byte_buf_used = out_base + total;
                                if (comma_at != NULL)
                                {
                                    out_kind[count] = WF_TOK_COMMA;
                                    out_len[count] = 1u;
                                    out_data[count] = (uint32_t)(comma_at - src);
                                    count += 1u;
                                }
                                out_kind[count] = WF_TOK_RAW_BYTES;
                                out_len[count] = 0u;
                                out_data[count] = rb_idx;
                                count += 1u;
                                tile->count = count;
                                eng->lex_pos = (uint64_t)(p - src);
                                result = true;
                            }
                        }
                    }
                }
            }
        }
    }
    return result;
}

// Whether token `t` and the bytes at `next`, where it must end, are pieces of one pp-number (C17/C23 6.4.8) or dots that may be one
// token: `.` before a word or `.`, and a word, a dot or a sign that goes on a number which started some pieces before (#5913).
BUSTER_WF_COLD
static bool wf_lex_piece_joins(const WfEngine* eng, const uint8_t* src, const uint8_t* kinds, const uint8_t* lens, const uint32_t* datas,
                               uint32_t start_count, uint32_t t, uint64_t next)
{
    BUSTER_UNUSED(start_count);
    const uint8_t k = kinds[t];
    const bool digit_seps = wf_pp_digit_seps_enabled(eng);
    const bool piece = k == WF_TOK_INT || k == WF_TOK_IDENT || k == WF_TOK_DOT || k == WF_TOK_PLUS || k == WF_TOK_MINUS;
    const bool dots = k == WF_TOK_DOT && (wf_ident_char_lut[src[next]] != 0u || src[next] == '.');
    return piece && (uint64_t)datas[t] + (uint64_t)lens[t] == next &&
           (dots || wf_num_covers_cold(src, eng->cur_src_start, next, digit_seps));
}

#if BUSTER_WF_CXX
// The `<:` pairs at the bits of `pairs`, which start tokens of the 64 bytes at src: each is the digraph for `[`, but in `<::`
// without a `:` or a `>` behind it, whose `<` stands alone ([lex.pptoken]/3.2).
BUSTER_WF_PRESERVE_FE_COLD
static __m512i cxx_lex_lt_colon_cold(const uint8_t* src, __m512i cls, uint64_t pairs, uint64_t* io_starts, uint64_t* io_ends)
{
    uint64_t alone = 0u;
    for (uint64_t m = pairs; m != 0u; m &= m - 1u)
    {
        const uint32_t i = (uint32_t)_tzcnt_u64(m);
        alone |= cxx_lt_stands_alone(src + i) ? UINT64_C(1) << i : 0u;
    }
    *io_starts |= alone << 1;
    *io_ends |= alone;
    cls = _mm512_mask_mov_epi8(cls, (__mmask64)pairs, _mm512_set1_epi8(WF_TOK_LBRACKET));
    return _mm512_mask_mov_epi8(cls, (__mmask64)alone, _mm512_set1_epi8(WF_TOK_LT));
}
#endif

// A block comment that its file leaves open (#6185); the lexer's position is the file's end then, where its loop stops. Its
// convention spares wf_lex_tile_core's registers.
BUSTER_WF_PRESERVE_TAIL_COLD
static void wf_lex_unclosed_comment_cold(WfEngine* eng)
{
    wf_fail_cold(eng, "unterminated comment");
}

// Pairs of operator characters that overlap, cut from the left with the longest token first (C17 6.4p4): m_all starts a pair that is
// an operator, m_sh_eq also `<<=` or `>>=`. `<<=` is one, `<<==` is `<<=` `=`, and `<<<=` is `<<` `<=` (#6198).
typedef struct WfLexOperators WfLexOperators;
struct WfLexOperators
{
    uint64_t pairs;
    uint64_t triples;
};

BUSTER_WF_PRESERVE_END_COLD
static WfLexOperators wf_lex_operators_cold(uint64_t m_all, uint64_t m_sh_eq)
{
    WfLexOperators cut = { 0u, 0u };
    while (m_all != 0u)
    {
        const uint64_t bit = _blsi_u64(m_all);
        const uint64_t triple = bit & m_sh_eq;
        cut.triples |= triple;
        cut.pairs |= bit ^ triple;
        m_all &= ~(bit | (bit << 1) | (triple << 2));
    }
    return cut;
}

// The classes of the bytes below 64 in the text that is being read. A directive or an event can change it.
static inline __attribute__((always_inline)) __m512i wf_ascii_low(const WfEngine* eng)
{
    return _mm512_load_si512((const void*)wf_ascii_lut_lo[eng->cur_cr_end != 0u]);
}

// The first position whose 64 bytes the lexer may not read yet. Where a '\r' is white space it has to be a checked one.
static inline __attribute__((always_inline)) uint64_t wf_lex_checked(const WfEngine* eng)
{
    const uint64_t len = (uint64_t)eng->cur_src_end;
    const uint64_t checked = (uint64_t)eng->cur_cr_end - (BUSTER_WF_CR_AHEAD + 63u);
    return checked < len ? checked : len; // from 0 it is behind every text
}

// Whether the text goes on at pos, which *checked doesn't allow yet.
static inline __attribute__((always_inline)) bool wf_lex_check_more(WfEngine* eng, uint64_t pos, uint64_t* checked)
{
    const bool more = pos < (uint64_t)eng->cur_src_end;
    if (more)
    {
        wf_cr_check_to(eng, pos);
        *checked = wf_lex_checked(eng);
    }
    return more;
}

// Emit the complete token prefix of each 64-byte window. Resume at the first event or unfinished word.
BUSTER_WF_HOT_FE
static __attribute__((noinline)) uint32_t wf_lex_tile_core(WfEngine* eng, uint32_t start_count, uint32_t limit, bool* saw_char_io)
{
    const uint8_t* const src = eng->src;
    WfTile* const tile = eng->tile;
    uint8_t* const out_kind = tile->kind;
    uint8_t* const out_len = tile->tok_len;
    uint32_t* const out_data = tile->data;

    __m512i lut_lo = wf_ascii_low(eng);
    uint64_t checked = wf_lex_checked(eng); // The end of the text is read from eng where it is needed: the loop has no register for both.
    const __m512i lut_hi = _mm512_load_si512((const void*)wf_ascii_lut_hi);
    const __m512i v_iota = _mm512_load_si512((const void*)wf_iota64);
    const __m512i v_sh1 = _mm512_load_si512((const void*)wf_shift1_64);
    const __m512i v_merge_lo = _mm512_load_si512((const void*)wf_op_merge_lo);
    const __m512i v_merge_hi = _mm512_load_si512((const void*)wf_op_merge_hi);
    const __m512i v2 = _mm512_set1_epi8(2);
    const __m512i v_80 = _mm512_set1_epi8((char)0x80);
    const __m512i v_40 = _mm512_set1_epi8(0x40);
    const __m512i first_lo = _mm512_load_si512(wf_op_first);
    const __m512i first_hi = _mm512_load_si512(wf_op_first + 64u);
    const __m512i second_lo = _mm512_load_si512(wf_op_second);
    const __m512i second_hi = _mm512_load_si512(wf_op_second + 64u);
    const __m512i v_char_eq = _mm512_set1_epi8('=');
    const __m512i v_char_gt = _mm512_set1_epi8('>');
#if BUSTER_WF_CXX
    const __m512i v_lt_colon = _mm512_set1_epi8(BUSTER_WF_CLS_LT_COLON);
#endif

    uint64_t pos = eng->lex_pos;
    uint32_t count = start_count;
    bool saw_char = *saw_char_io;
    uint32_t prev_len = 0u; // 0 if no trailing word, 1..191 if lane 63 of prev chunk was a word char
    bool lex_done = false;

    while ((BUSTER_LIKELY(pos < checked) || BUSTER_UNLIKELY(wf_lex_check_more(eng, pos, &checked))) && count < limit)
    {
        // Note: eng->src has BUSTER_WF_SRC_PAD (256) zero bytes after len; 0x00 maps to cls=0 (ws=1, special=0).
        _mm_prefetch((const char*)(src + pos + 1024u), _MM_HINT_T0);
        __m512i v = _mm512_loadu_si512((const void*)(src + pos));
        __m512i cls = _mm512_or_si512(_mm512_permutex2var_epi8(lut_lo, v, lut_hi), _mm512_and_si512(v, v_80));

        uint64_t ws = (uint64_t)_mm512_testn_epi8_mask(cls, cls);
        uint64_t word = (uint64_t)_mm512_mask_cmple_epu8_mask((__mmask64)~ws, cls, v2);
        uint64_t hi_mask = (uint64_t)_mm512_movepi8_mask(cls);

        uint64_t skip_m = ~UINT64_C(0);
        uint64_t bc_pos = 0u;
        uint64_t bc_from = 0u;

        if (BUSTER_UNLIKELY(word == ~UINT64_C(0)))
        {
            if (prev_len != 0u)
            {
                uint32_t nl = prev_len + 64u;
                if (BUSTER_UNLIKELY(nl >= 192u))
                {
                    pos += 64u;
                    while (pos < (uint64_t)eng->cur_src_end && wf_is_word_byte(src[pos]))
                    {
                        pos += 1u;
                        nl += 1u;
                    }
                    out_len[count - 1u] = nl < 255u ? (uint8_t)nl : 255u;
                    prev_len = 0u;
                    continue;
                }
                out_len[count - 1u] = (uint8_t)nl;
                prev_len = nl;
            }
            else
            {
                out_kind[count] = (src[pos] >= '0' && src[pos] <= '9') ? WF_TOK_INT : WF_TOK_IDENT;
                out_len[count] = 64u;
                out_data[count] = (uint32_t)pos;
                count += 1u;
                prev_len = 64u;
            }
            pos += 64u;
            continue;
        }
        else
        {
            // Pure 1-byte store (ZERO load -> eliminates 64B ZMM store-to-load forwarding stall on out_len!).
            const int64_t prev_w = -(int64_t)(prev_len != 0u);
            const uint32_t ext = (uint32_t)__builtin_ctzll(~(word & (uint64_t)prev_w));
            out_len[count + (uint32_t)prev_w] = (uint8_t)(prev_len + ext);
            skip_m = ~UINT64_C(0) << ext;
        }

        // Every source word produces one prefix, ending just before the first
        // event. The empty event mask puts the cut beyond lane 63.
        const uint64_t emit_op_mask = _blsi_u64(hi_mask) - 1u;
        const uint64_t active = (~ws) & emit_op_mask & skip_m;
        uint64_t starts = active & ~(word & (word << 1));
        uint64_t ends = active & ~(word & (word >> 1));

        const __m512i v_next = _mm512_loadu_si512((const void*)(src + pos + 1u));
        const __m512i first = _mm512_permutex2var_epi8(first_lo, v, first_hi);
        // Lane 63 can see a non-ASCII byte beyond the current classification mask.
        const __m512i idx = _mm512_min_epu8(v_next, _mm512_set1_epi8(127));
        const __m512i second = _mm512_permutex2var_epi8(second_lo, idx, second_hi);
        const uint64_t m_all_raw = (uint64_t)_mm512_mask_test_epi8_mask((__mmask64)emit_op_mask, first, second);
        uint64_t m_all = m_all_raw;
        const __m512i cls_clean = _mm512_andnot_si512(v_40, cls);
        const __m512i merged = _mm512_permutex2var_epi8(v_merge_lo, _mm512_add_epi8(cls, v_next), v_merge_hi);

        if (BUSTER_LIKELY((m_all & (m_all << 1)) == 0u))
        {
            cls = _mm512_mask_mov_epi8(cls_clean, (__mmask64)m_all, merged);
            starts &= ~(m_all << 1);
            ends &= ~m_all;
        }
        else
        {
            const uint64_t m_eq = (uint64_t)_mm512_mask_cmpeq_epi8_mask((__mmask64)m_all, v_next, v_char_eq);
            const uint64_t m_dup = (uint64_t)_mm512_mask_cmpeq_epi8_mask((__mmask64)m_all, v_next, v);
            uint64_t m_sh_eq = m_dup & (m_eq >> 1) & (uint64_t)_kor_mask64(
                _mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('<')), _mm512_cmpeq_epi8_mask(v, v_char_gt));
            const WfLexOperators cut = wf_lex_operators_cold(m_all, m_sh_eq);
            m_all = cut.pairs;
            m_sh_eq = cut.triples;
            cls = _mm512_mask_mov_epi8(cls_clean, (__mmask64)m_all, merged);
            starts &= ~(m_all << 1);
            ends &= ~m_all;
            if (m_sh_eq != 0u)
            {
                const __mmask64 m_shl_eq = (__mmask64)(m_sh_eq & (uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('<')));
                cls = _mm512_mask_mov_epi8(cls, m_shl_eq, _mm512_set1_epi8(WF_TOK_SHL_ASSIGN));
                cls = _mm512_mask_mov_epi8(cls, (__mmask64)m_sh_eq & ~m_shl_eq, _mm512_set1_epi8(WF_TOK_SHR_ASSIGN));
                starts &= ~((m_sh_eq << 1) | (m_sh_eq << 2));
                ends &= ~(m_sh_eq | (m_sh_eq << 1));
            }
        }

#if BUSTER_WF_CXX
        const uint64_t lt_colon = (uint64_t)_mm512_mask_cmpeq_epi8_mask((__mmask64)starts, cls, v_lt_colon);
        if (BUSTER_UNLIKELY(lt_colon != 0u))
        {
            cls = cxx_lex_lt_colon_cold(src + pos, cls, lt_colon, &starts, &ends);
        }
#endif
        const uint32_t ntok = (uint32_t)__builtin_popcountll(starts);
        const __m512i sp_v = _mm512_maskz_compress_epi8((__mmask64)starts, v_iota);
        const __m512i ep_v = _mm512_maskz_compress_epi8((__mmask64)ends, v_sh1);
        const __m512i pk = _mm512_permutexvar_epi8(sp_v, cls);
        const __m512i pl = _mm512_sub_epi8(ep_v, sp_v);

        const __m512i vbase = _mm512_set1_epi32((int)pos);
        _mm512_storeu_si512((void*)(out_kind + count), pk);
        _mm512_storeu_si512((void*)(out_len + count), pl);
        _mm512_storeu_si512((void*)(out_data + count), _mm512_add_epi32(vbase, _mm512_cvtepu8_epi32(_mm512_castsi512_si128(sp_v))));
        _mm512_storeu_si512((void*)(out_data + count + 16u), _mm512_add_epi32(vbase, _mm512_cvtepu8_epi32(_mm512_extracti32x4_epi32(sp_v, 1))));
        if (BUSTER_UNLIKELY(ntok > 32u))
        {
            _mm512_storeu_si512((void*)(out_data + count + 32u), _mm512_add_epi32(vbase, _mm512_cvtepu8_epi32(_mm512_extracti32x4_epi32(sp_v, 2))));
            if (ntok > 48u)
            {
                _mm512_storeu_si512((void*)(out_data + count + 48u), _mm512_add_epi32(vbase, _mm512_cvtepu8_epi32(_mm512_extracti32x4_epi32(sp_v, 3))));
            }
        }
        count += ntok;

        if (BUSTER_LIKELY(hi_mask == 0u))
        {
            if (BUSTER_UNLIKELY((int64_t)m_all_raw < 0))
            {
                count -= 1u;
                pos = out_data[count];
                prev_len = 0u;
                continue;
            }
            prev_len = (uint32_t)__builtin_clzll(~word);
            pos += 64u;
            continue;
        }
        prev_len = 0u;
        pos += (uint64_t)_tzcnt_u64(hi_mask);
        if (src[pos] == '/' && src[pos + 1u] == '*')
        {
            bc_from = pos + 2u;
            bc_pos = bc_from;
            // Search both 64-byte halves in parallel. The extra byte lets
            // the mask name the star even when the slash is in the next
            // window. The source tail has 256 bytes of zero padding.
            const __m512i vslash = _mm512_set1_epi8('/');
            uint64_t len = (uint64_t)eng->cur_src_end;
            pos = len;
            while (bc_pos < len)
            {
                const uint8_t* const b = src + bc_pos;
                const __mmask64 s0 = wf_star_or_newline(_mm512_loadu_si512(b));
                const __mmask64 s1 = wf_star_or_newline(_mm512_loadu_si512(b + 64u));
                const uint64_t lo = _mm512_mask_cmpeq_epi8_mask(s0, _mm512_loadu_si512(b + 1u), vslash);
                const uint64_t hi = _mm512_mask_cmpeq_epi8_mask(s1, _mm512_loadu_si512(b + 65u), vslash);
                if ((lo | hi) == 0u)
                {
                    bc_pos += 128u;
                    continue;
                }
                const uint32_t off = lo != 0u ? (uint32_t)_tzcnt_u64(lo) : 64u + (uint32_t)_tzcnt_u64(hi);
                pos = bc_pos + off + 2u;
                if (BUSTER_UNLIKELY(src[pos - 2u] != '*'))
                {
                    // A line of the comment that starts with a slash: a splice may cut a `*/` there (#5969).
                    const uint64_t end = wf_comment_spliced_close_cold(eng, bc_from, pos - 1u);
                    if (end == 0u)
                    {
                        bc_pos = pos;
                        pos = len;
                        continue;
                    }
                    pos = end;
                }
                if (src[pos] != '\n')
                {
                    break;
                }
                pos += 1u;
                if (src[pos] == '/' && src[pos + 1u] == '*')
                {
                    bc_pos = pos + 2u;
                    bc_from = bc_pos;
                    pos = len;
                    continue;
                }
                bc_pos = 0u; // the comment is closed
                if (src[pos] == '#')
                {
                    tile->count = count;
                    pos = wf_handle_directive(eng, pos);
                    count = tile->count;
                    len = (uint64_t)eng->cur_src_end;
                    lut_lo = wf_ascii_low(eng);
                    checked = wf_lex_checked(eng);
                    if (BUSTER_UNLIKELY(eng->lex_stopped_at_dir || eng->failed))
                    {
                        lex_done = true;
                        break;
                    }
                }
                break;
            }
            // The directive may leave an empty text behind (a header that is taken by its conditions), and bc_pos is 0 for a closed comment.
            if (BUSTER_UNLIKELY(bc_pos != 0u && bc_pos >= len))
            {
                wf_lex_unclosed_comment_cold(eng);
            }
            if (lex_done)
            {
                break;
            }
            continue;
        }
        if (pos < (uint64_t)eng->cur_src_end && count < limit)
        {
            saw_char |= src[pos] == '\'';
            tile->count = count;
            pos = wf_consume_special_rare(eng, pos);
            count = tile->count;
            lut_lo = wf_ascii_low(eng);
            checked = wf_lex_checked(eng);
            if (BUSTER_UNLIKELY(eng->lex_stopped_at_dir || eng->failed))
            {
                break;
            }
        }
    }

    const uint64_t len = (uint64_t)eng->cur_src_end;
    if (!eng->lex_stopped_at_dir)
    {
        if (prev_len != 0u && pos < len && count > start_count)
        {
            count -= 1u;
            pos = out_data[count];
        }
        if (pos < len)
        {
            uint32_t rw = 0u;
            while (rw < 4u && count > start_count)
            {
                const uint8_t lk = out_kind[count - 1u];
                if (lk != WF_TOK_INT && lk != WF_TOK_DOT && lk != WF_TOK_PLUS && lk != WF_TOK_MINUS)
                {
                    break;
                }
                count -= 1u;
                pos = out_data[count];
                rw += 1u;
            }
            // That rewind can stop inside a literal (`x*1.5e-3f+` gives back `+`, `3f`, `-`, `5e` and keeps `1.`;
            // `1.e-3` stops at the word `e`), and intern joins a literal's pieces only within one tile: give back the
            // rest of the pieces too.
            while (rw < 64u && count > start_count && wf_lex_piece_joins(eng, src, out_kind, out_len, out_data, start_count, count - 1u, pos))
            {
                count -= 1u;
                pos = out_data[count];
                rw += 1u;
            }
        }
    }

    eng->lex_pos = pos < len ? pos : len;
    tile->count = count;
    *saw_char_io = saw_char;
    return count;
}

// An #elif met while skipping stopped the last lex at its '#' (#5317). The text before it is expanded now, so evaluate
// it as the skip would have: a true arm is entered, a false one skipped to the group's next arm or its #endif.
BUSTER_WF_COLD
static uint64_t wf_lex_resume_elif_cold(WfEngine* eng, uint64_t pos)
{
    const uint8_t* const src = eng->src;
    const uint64_t len = (uint64_t)eng->cur_src_end;
    uint64_t q = pos + (src[pos] == '%' ? 2u : 1u); // '%:' (#5303)
    while (q < len && (src[q] == ' ' || src[q] == '\t'))
    {
        q += 1u;
    }
    uint64_t el_end = len;
    const bool cond_ok = wf_warp_eval_elif_cold(eng, q, len, &el_end);
    return cond_ok ? el_end : wf_warp_inactive_if(eng, el_end, len, 1u);
}

// A tile that filled up right after a literal's prefix (`L`, `u`, `U` or `u8` with `"` or `'` next, #5452): the prefix
// IDENT is the tile's last token, and the next tile would lex the literal without it (wf_strip_lit_prefix folds a
// prefix only within one call). Takes the prefix back so that the next tile lexes it with its literal; if it is the
// call's only token, the tile stops, as at a directive, so that the next one starts with room. Returns the count.
// wf_lex_tile_end_cold calls it only when a quote comes next. Its section is laid out after the hot sections, so that
// it moves none of them.
BUSTER_WF_PRESERVE_TAIL_COLD
static uint32_t wf_lex_tile_end_prefix_cold(WfEngine* eng, uint32_t count)
{
    WfTile* const tile = eng->tile;
    const uint8_t* const src = eng->src;
    const uint64_t pos = eng->lex_pos;
    uint32_t result = count;
    if (count > eng->lex_start_count && pos < (uint64_t)eng->cur_src_end)
    {
        const uint32_t pi = wf_strip_lit_prefix(eng, src, tile->kind, tile->tok_len, tile->data, count, (uint32_t)pos);
        if (pi != count)
        {
            eng->lex_pos = tile->data[pi];
            eng->lex_stopped_at_dir = pi == eng->lex_start_count;
            tile->count = pi;
            result = pi;
        }
    }
    return result;
}

// wf_lex_tile's round that filled the tile or made no progress (it ended at round_pos), with `count` tokens: returns
// the count to keep. A tile that fills up at a splice reads it now if it joins the token before it, while that token
// is still in this tile (wf_splice_join_tokens_cold); any other splice waits for the next tile, and a round that stops
// at its step leaves a splice to the next round, which wf_consume_special_rare reads with this tile's tokens. A round
// that gave back all it lexed (a lone `7` before `/` with one slot left: the rewinds keep a literal's pieces for the
// next tile) would do so again forever: it stops, as at a directive, so that the tile is processed and the next one
// starts with room. Out of line, so that wf_lex_tile keeps its 64-byte slots and the hot front end after it keeps its
// place in the page.
BUSTER_WF_PRESERVE_FE_COLD
static uint32_t wf_lex_tile_end_cold(WfEngine* eng, uint32_t count, uint64_t round_pos)
{
    WfTile* const tile = eng->tile;
    uint32_t result = count;
    if (eng->lex_pos == round_pos)
    {
        eng->lex_stopped_at_dir = true;
    }
    else
    {
        tile->count = count;
        eng->lex_pos = wf_splice_join_tokens_cold(eng, eng->lex_pos, eng->lex_pos);
        result = tile->count;
        // lex_pos is still below cur_src_end, where wf_lex_tile reads ahead.
        const uint64_t lp = eng->lex_pos;
        const uint8_t next = eng->src[lp];
        if (BUSTER_UNLIKELY(next == '"' || next == '\''))
        {
            result = wf_lex_tile_end_prefix_cold(eng, result);
        }
        else if (next == '%' && result > 0u && tile->kind[result - 1u] == WF_TOK_LT && tile->tok_len[result - 1u] == 1u &&
            (uint64_t)tile->data[result - 1u] + 1u == lp)
        {
            // A full tile that ends between the two bytes of '<%' (#5303): the '%' joins the '<' it follows, which
            // becomes the digraph's '{', as the rare path's '%' does.
            tile->kind[result - 1u] = WF_TOK_LBRACE;
            tile->tok_len[result - 1u] = 2u;
            eng->lex_pos = lp + 1u;
        }
    }
    return result;
}

BUSTER_WF_HOT_FE
static uint32_t wf_lex_tile(WfEngine* eng, uint32_t start_count, uint32_t max_tokens)
{
    WfTile* const tile = eng->tile;
    eng->lex_start_count = start_count;
    eng->lex_stopped_at_dir = false;
    if (BUSTER_UNLIKELY(eng->pp_elif_resume))
    {
        // Nothing waits before the #elif now: its read of __COUNTER__ stands.
        const uint32_t held = tile->count;
        eng->pp_elif_resume = false;
        tile->count = start_count;
        eng->lex_pos = wf_lex_resume_elif_cold(eng, eng->lex_pos);
        tile->count = held;
    }
    const WfIncFrame* const file = &eng->inc_stack[eng->inc_depth];
    if (file->line_off != file->src_start && eng->lex_pos - (uint64_t)file->line_off < BUSTER_WF_COUNT_ON)
    {
        wf_pp_count_on(eng);
    }
    eng->lex_runs[0] = (WfLexRun){ .token = start_count, .place = (uint32_t)eng->lex_pos };
    eng->lex_run_count = 1u;
    const uint32_t hard_cap = BUSTER_WF_TILE_MAX - 2048u;
    const uint32_t limit = max_tokens < hard_cap ? max_tokens : hard_cap;
    uint32_t count = start_count;
    bool saw_char = false;
    bool probe = true;
    uint32_t checked = start_count;

    if (BUSTER_UNLIKELY(eng->lex_in_raw_init && eng->lex_pos < (uint64_t)eng->cur_src_end && count < limit))
    {
        tile->count = count;
        if (wf_lex_try_raw_bytes_cold(eng, checked, limit))
        {
            count = tile->count;
        }
    }

    while (eng->lex_pos < (uint64_t)eng->cur_src_end && count < limit)
    {
        const uint64_t round_pos = eng->lex_pos;
        // Long steps on regular code. Near dense byte lists, revisit the
        // raw decoder after entering the array, before the next declaration.
        const uint8_t* const look = eng->src + eng->lex_pos + 128u;
        const __m512i v = _mm512_loadu_si512(look);
        const __m512i next = _mm512_loadu_si512(look + 1u);
        const __mmask64 zero = _mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('0'));
        const __m512i folded = _mm512_or_si512(next, _mm512_set1_epi8(32));
        const uint64_t hex = _mm512_mask_cmpeq_epi8_mask(zero, folded, _mm512_set1_epi8('x'));
        // Throttle failed probes, e.g. a long list of wider integers.
        const __mmask64 digits = _mm512_cmple_epu8_mask(_mm512_sub_epi8(v, _mm512_set1_epi8('0')), _mm512_set1_epi8(9));
        const uint64_t decimal = _mm512_mask_cmpeq_epi8_mask(digits, next, _mm512_set1_epi8(','));
        const bool short_step = probe && (__builtin_popcountll(hex) >= 7 || __builtin_popcountll(decimal) >= 10);
        const uint32_t step = short_step ? 32u : 4096u;
        probe = !short_step;
        uint32_t step_lim = (count + step < limit) ? (count + step) : limit;
        if (BUSTER_UNLIKELY(step_lim > tile->cap || step_lim > tile->raw_cap))
        {
            step_lim = wf_tile_lex_room_cold(eng, count, step_lim);
        }
        count = wf_lex_tile_core(eng, count, step_lim, &saw_char);
        if (eng->lex_stopped_at_dir || eng->failed)
        {
            break;
        }
        if (eng->lex_pos >= (uint64_t)eng->cur_src_end)
        {
            // Where a header ends and no token waits, the text that includes it goes on. A batch records and replays headers, so there
            // each ends in the unit's loop.
            const bool goes_on = count == start_count && !BUSTER_WF_CXX && eng->hdr_pool == NULL && eng->inc_depth > 0u;
            if (goes_on)
            {
                (void)wf_pp_pop_include_cold(eng);
            }
            if (!goes_on || eng->failed)
            {
                break;
            }
            continue;
        }
        if (BUSTER_UNLIKELY(count >= limit || eng->lex_pos == round_pos))
        {
            count = wf_lex_tile_end_cold(eng, count, round_pos);
            break;
        }
        if (count > start_count)
        {
            const uint8_t lk = tile->kind[count - 1u];
            if (BUSTER_UNLIKELY(lk == WF_TOK_COMMA || lk == WF_TOK_INT || lk == WF_TOK_LBRACE || lk == WF_TOK_RAW_BYTES))
            {
                if (wf_lex_try_raw_bytes_cold(eng, checked, limit))
                {
                    probe = true;
                    count = tile->count;
                    checked = count;
                }
            }
        }
    }

    if (!eng->lex_stopped_at_dir && eng->lex_pos < (uint64_t)eng->cur_src_end && count > 0u)
    {
        const uint8_t lk = tile->kind[count - 1u];
        if (BUSTER_UNLIKELY(lk == WF_TOK_RAW_BYTES || lk == WF_TOK_LBRACE || lk == WF_TOK_COMMA || lk == WF_TOK_INT))
        {
            bool nc = false;
            eng->lex_in_raw_init = wf_lex_raw_context(eng, tile->kind, count, &nc);
            eng->lex_raw_need_comma = nc;
        }
        else
        {
            eng->lex_in_raw_init = false;
            eng->lex_raw_need_comma = false;
        }
    }
    else
    {
        eng->lex_in_raw_init = false;
        eng->lex_raw_need_comma = false;
    }

    tile->count = count;
    tile->saw_char = saw_char;
    memset(tile->kind + count, 0, BUSTER_WF_TILE_PAD);
    eng->stats.total_tokens += (count - start_count);
    return count;
}

