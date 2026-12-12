// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Wavefront Stage 1 V3: Adaptive 128 B Comment/#if Warp + In-Register VPERMB Op Merge + Branch-Free VPCOMPRESSB Lexer.
#ifndef BUSTER_C_WAVEFRONT_LEX_C
#define BUSTER_C_WAVEFRONT_LEX_C

#include "buster/compiler/c_wavefront_base.h"

#define BUSTER_WF_CLS_STR 0x81u
#define BUSTER_WF_CLS_CHAR 0x82u
#define BUSTER_WF_CLS_HASH 0x83u
#define BUSTER_WF_CLS_BSLASH 0x84u
#define BUSTER_WF_CLS_RARE 0x85u
#define BUSTER_WF_CLS_SLASH 0x86u

#define BUSTER_WF_CLS_DUP 0x40u

static const uint8_t wf_ascii_lut_lo[64] __attribute__((aligned(64))) = {
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, WF_TOK_LNOT, BUSTER_WF_CLS_STR, BUSTER_WF_CLS_HASH,
    WF_TOK_IDENT, WF_TOK_PERCENT, WF_TOK_AMP | BUSTER_WF_CLS_DUP, BUSTER_WF_CLS_CHAR,
    WF_TOK_LPAREN, WF_TOK_RPAREN, WF_TOK_STAR, WF_TOK_PLUS | BUSTER_WF_CLS_DUP,
    WF_TOK_COMMA, WF_TOK_MINUS | BUSTER_WF_CLS_DUP, WF_TOK_DOT, BUSTER_WF_CLS_SLASH,
    WF_TOK_INT, WF_TOK_INT, WF_TOK_INT, WF_TOK_INT,
    WF_TOK_INT, WF_TOK_INT, WF_TOK_INT, WF_TOK_INT,
    WF_TOK_INT, WF_TOK_INT, WF_TOK_COLON, WF_TOK_SEMI,
    WF_TOK_LT | BUSTER_WF_CLS_DUP, WF_TOK_ASSIGN, WF_TOK_GT | BUSTER_WF_CLS_DUP, WF_TOK_QUESTION,
};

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
    WF_TOK_BITOR | BUSTER_WF_CLS_DUP, WF_TOK_RBRACE, WF_TOK_BITNOT, 0,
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

// Single collision-free 128-byte 2-char operator merge LUT indexed by (cls + v_next) & 127 (0 dups across all 19 C ops!).
// Enables VPMINUB + 1x VPTESTNMB (-2 PIPE 256 uops/64B!) and zero-mask VPERMI2B in parallel with diff computation!
#define BUSTER_WF_M_LO(c, ch) ((((uint32_t)(c) + (uint32_t)(ch)) & 127u))
#define BUSTER_WF_M_HI(c, ch) ((((uint32_t)(c) + (uint32_t)(ch)) & 127u) - 64u)
static const uint8_t wf_op_merge_lo[64] __attribute__((aligned(64))) = {
    [BUSTER_WF_M_LO(WF_TOK_AMP | BUSTER_WF_CLS_DUP, '&')]   = WF_TOK_LAND,
    [BUSTER_WF_M_LO(WF_TOK_PLUS | BUSTER_WF_CLS_DUP, '+')]  = WF_TOK_INC,
    [BUSTER_WF_M_LO(WF_TOK_MINUS | BUSTER_WF_CLS_DUP, '-')] = WF_TOK_DEC,
    [BUSTER_WF_M_LO(WF_TOK_BITOR | BUSTER_WF_CLS_DUP, '=')] = WF_TOK_OR_ASSIGN,
    [BUSTER_WF_M_LO(WF_TOK_AMP | BUSTER_WF_CLS_DUP, '=')]   = WF_TOK_AND_ASSIGN,
    [BUSTER_WF_M_LO(WF_TOK_LT | BUSTER_WF_CLS_DUP, '<')]    = WF_TOK_SHL,
    [BUSTER_WF_M_LO(WF_TOK_LT | BUSTER_WF_CLS_DUP, '=')]    = WF_TOK_LE,
    [BUSTER_WF_M_LO(WF_TOK_GT | BUSTER_WF_CLS_DUP, '=')]    = WF_TOK_GE,
    [BUSTER_WF_M_LO(WF_TOK_GT | BUSTER_WF_CLS_DUP, '>')]    = WF_TOK_SHR,
    [BUSTER_WF_M_LO(WF_TOK_PLUS | BUSTER_WF_CLS_DUP, '=')]  = WF_TOK_ADD_ASSIGN,
    [BUSTER_WF_M_LO(WF_TOK_MINUS | BUSTER_WF_CLS_DUP, '=')] = WF_TOK_SUB_ASSIGN,
    [BUSTER_WF_M_LO(WF_TOK_MINUS | BUSTER_WF_CLS_DUP, '>')] = WF_TOK_ARROW,
};

static const uint8_t wf_op_merge_hi[64] __attribute__((aligned(64))) = {
    [BUSTER_WF_M_HI(WF_TOK_ASSIGN, '=')]                    = WF_TOK_EQ,
    [BUSTER_WF_M_HI(WF_TOK_BITOR | BUSTER_WF_CLS_DUP, '|')] = WF_TOK_LOR,
    [BUSTER_WF_M_HI(WF_TOK_BITXOR, '=')]                    = WF_TOK_XOR_ASSIGN,
    [BUSTER_WF_M_HI(WF_TOK_STAR, '=')]                      = WF_TOK_MUL_ASSIGN,
    [BUSTER_WF_M_HI(WF_TOK_SLASH, '=')]                     = WF_TOK_DIV_ASSIGN,
    [BUSTER_WF_M_HI(WF_TOK_PERCENT, '=')]                   = WF_TOK_MOD_ASSIGN,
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
};



static inline __attribute__((always_inline)) uint64_t wf_warp_line(const uint8_t* src, uint64_t pos, uint64_t len)
{
    const __m512i vnl = _mm512_set1_epi8('\n');
    uint64_t result = len;
    while (pos < len)
    {
        const __m512i v = _mm512_loadu_si512((const void*)(src + pos));
        const uint64_t nl = (uint64_t)_mm512_cmpeq_epi8_mask(v, vnl);
        if (nl != 0)
        {
            const uint64_t end = pos + (uint64_t)__builtin_ctzll(nl) + 1u;
            result = end < len ? end : len;
            break;
        }
        pos += 64u;
    }
    return result;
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
    if (__builtin_expect(len >= 2u && p[0] == '0' && (p[1] == 'x' || p[1] == 'X'), 1))
    {
        for (uint32_t i = 2u; i < len; i += 1u)
        {
            const uint32_t d = wf_hex_lut[p[i]];
            if (d == 0u) break;
            val = (val << 4) | (uint64_t)(d - 1u);
        }
    }
    else if (len >= 2u && p[0] == '0' && (p[1] == 'b' || p[1] == 'B'))
    {
        for (uint32_t i = 2u; i < len; i += 1u)
        {
            if (p[i] == '0' || p[i] == '1') val = (val << 1) | (uint64_t)(p[i] - '0');
            else break;
        }
    }
    else if (len >= 2u && p[0] == '0' && p[1] >= '0' && p[1] <= '7')
    {
        for (uint32_t i = 1u; i < len; i += 1u)
        {
            const uint8_t c = p[i];
            if (c >= '0' && c <= '7') val = (val << 3) | (uint64_t)(c - '0');
            else break;
        }
    }
    else
    {
        for (uint32_t i = 0u; i < len; i += 1u)
        {
            const uint8_t c = p[i];
            if (c >= '0' && c <= '9') val = val * 10u + (uint64_t)(c - '0');
            else break;
        }
    }
    return (uint32_t)val;
}

// Full C17 integer / scientific-float literal parser (cold/warm path for U/L/LL/ULL, >INT32_MAX, 0x80000000+, 1e10).
BUSTER_WF_PRESERVE_WARM_FE
static void wf_parse_int_slow_ext(WfEngine* eng, WfTile* tile, uint32_t idx, const uint8_t* p, uint32_t len)
{
    uint64_t val = 0u;
    uint32_t i = 0u;
    bool is_hex = false;
    bool is_oct_bin = false;
    if (len >= 2u && p[0] == '0' && (p[1] == 'x' || p[1] == 'X'))
    {
        is_hex = true;
        for (i = 2u; i < len; i += 1u)
        {
            const uint32_t d = wf_hex_lut[p[i]];
            if (d == 0u) break;
            val = (val << 4) | (uint64_t)(d - 1u);
        }
    }
    else if (len >= 2u && p[0] == '0' && (p[1] == 'b' || p[1] == 'B'))
    {
        is_oct_bin = true;
        for (i = 2u; i < len; i += 1u)
        {
            if (p[i] == '0' || p[i] == '1') val = (val << 1) | (uint64_t)(p[i] - '0');
            else break;
        }
    }
    else if (len >= 2u && p[0] == '0' && p[1] >= '0' && p[1] <= '7')
    {
        is_oct_bin = true;
        for (i = 1u; i < len; i += 1u)
        {
            const uint8_t c = p[i];
            if (c >= '0' && c <= '7') val = (val << 3) | (uint64_t)(c - '0');
            else break;
        }
    }
    else
    {
        for (i = 0u; i < len; i += 1u)
        {
            const uint8_t c = p[i];
            if (c >= '0' && c <= '9') val = val * 10u + (uint64_t)(c - '0');
            else break;
        }
    }

    // Scientific float literal without decimal point (e.g. 1e10, 1e-5, 1e5f, 0x1p3, 0x1p-3):
    const bool is_exp_ch = (i < len) && ((!is_hex && (p[i] == 'e' || p[i] == 'E')) || (is_hex && (p[i] == 'p' || p[i] == 'P')));
    const bool exp_has_digit = is_exp_ch && ((i + 1u < len && p[i + 1u] >= '0' && p[i + 1u] <= '9') ||
                                             (i + 1u == len && (p[len] == '+' || p[len] == '-') && idx + 2u < tile->count &&
                                              (tile->kind[idx + 1u] == WF_TOK_PLUS || tile->kind[idx + 1u] == WF_TOK_MINUS) &&
                                              tile->kind[idx + 2u] == WF_TOK_INT));
    if (exp_has_digit)
    {
        uint32_t flen = len;
        if (i + 1u == len && (p[len] == '+' || p[len] == '-') && idx + 2u < tile->count &&
            (tile->kind[idx + 1u] == WF_TOK_PLUS || tile->kind[idx + 1u] == WF_TOK_MINUS) &&
            tile->kind[idx + 2u] == WF_TOK_INT)
        {
            const uint32_t elen = tile->tok_len[idx + 2u];
            flen = len + 1u + elen;
            tile->kind[idx + 1u] = WF_TOK_OTHER;
            tile->kind[idx + 2u] = WF_TOK_OTHER;
            tile->saw_float = true;
        }
        char buf[64];
        const uint32_t bl = flen < 60u ? flen : 60u;
        memcpy(buf, p, bl);
        buf[bl] = '\0';
        const bool is_f32 = (bl > 0u && (buf[bl - 1u] == 'f' || buf[bl - 1u] == 'F'));
        char* endp = NULL;
        const double dv = strtod(buf, &endp);
        uint64_t bits = 0u;
        if (is_f32)
        {
            const float fv = (float)dv;
            uint32_t fb = 0u;
            memcpy(&fb, &fv, 4u);
            bits = (uint64_t)fb;
        }
        else
        {
            memcpy(&bits, &dv, 8u);
        }
        if (__builtin_expect(eng->f64_count < BUSTER_WF_MAX_F64_POOL, 1))
        {
            const uint32_t fid = eng->f64_count++;
            eng->f64_pool[fid] = bits;
            eng->f64_is_f32[fid] = is_f32 ? 1u : 0u;
            tile->kind[idx] = WF_TOK_FLOAT;
            tile->data[idx] = fid;
            return;
        }
        wf_fail_cold(eng, "floating-point literal pool exhausted");
        return;
    }

    bool has_u = false;
    uint32_t l_cnt = 0u;
    bool has_non_suffix = false;
    for (; i < len; i += 1u)
    {
        const uint8_t c = p[i];
        if (c == 'u' || c == 'U') has_u = true;
        else if (c == 'l' || c == 'L') l_cnt += 1u;
        else has_non_suffix = true;
    }
    if (has_non_suffix)
    {
        tile->kind[idx] = WF_TOK_PP_NUMBER;
        tile->data[idx] = (uint32_t)(p - eng->src);
        return;
    }
    const bool has_l = (l_cnt != 0u);

    if (!has_u && !has_l && val <= UINT64_C(0x7fffffff))
    {
        tile->data[idx] = (uint32_t)val;
        return;
    }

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

    if (__builtin_expect(eng->i64_count < BUSTER_WF_MAX_I64_POOL, 1))
    {
        const uint32_t iid = eng->i64_count++;
        eng->i64_pool[iid] = val;
        eng->i64_type[iid] = ty;
        eng->i64_is_ll[iid] = (l_cnt >= 2u) ? 1u : 0u;
        tile->kind[idx] = WF_TOK_INT64;
        tile->data[idx] = iid;
    }
    else
    {
        wf_fail_cold(eng, "64-bit integer literal pool exhausted");
        tile->data[idx] = (uint32_t)val;
    }
}

// Fast >=3-digit parser: branchless 3..8-digit decimal SWAR64 + branchless 1..8-digit hex SWAR64/PEXT!
static inline __attribute__((always_inline)) bool wf_parse_int_3p_fast(const uint8_t* p, uint32_t len, uint32_t* out_val)
{
    if (__builtin_expect(p[0] != '0' && len <= 8u, 1))
    {
        uint64_t raw;
        memcpy(&raw, p, 8u);
        uint64_t d = (raw - UINT64_C(0x3030303030303030)) << ((8u - len) << 3);
        if (__builtin_expect(((d | (d + UINT64_C(0x7676767676767676))) & UINT64_C(0x8080808080808080)) == 0u, 1))
        {
            d = ((d * UINT64_C(2561)) >> 8) & UINT64_C(0x00ff00ff00ff00ff);
            d = ((d * UINT64_C(6553601)) >> 16) & UINT64_C(0x0000ffff0000ffff);
            *out_val = (uint32_t)d * 10000u + (uint32_t)(d >> 32);
            return true;
        }
    }
    else if (__builtin_expect(p[0] == '0' && len >= 3u && (p[1] | 0x20u) == 'x' && len <= 10u, 1))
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
        if (__builtin_expect((t & UINT64_C(0x8080808080808080)) == 0u &&
                             ((is_d | is_a) & UINT64_C(0x8080808080808080)) == UINT64_C(0x8080808080808080), 1))
        {
            const uint64_t s = __builtin_bswap64(rsh);
            const uint64_t nib = (s & UINT64_C(0x0f0f0f0f0f0f0f0f)) +
                                 (((s & UINT64_C(0x4040404040404040)) >> 6) * 9u);
            const uint32_t v = (uint32_t)_pext_u64(nib, UINT64_C(0x0f0f0f0f0f0f0f0f));
            if (__builtin_expect((v & UINT32_C(0x80000000)) == 0u, 1))
            {
                *out_val = v;
                return true;
            }
        }
    }
    return false;
}

// Fast >=2-digit decimal parser: 2/3-digit fast paths + 4..8-digit SWAR64!
static inline __attribute__((always_inline)) uint32_t wf_parse_int_2p(const uint8_t* p, uint32_t len)
{
    if (__builtin_expect(p[0] != '0', 1))
    {
        if (len == 2u && (uint8_t)(p[1] - '0') <= 9u)
        {
            return (uint32_t)(p[0] - '0') * 10u + (uint32_t)(p[1] - '0');
        }
        if (len == 3u && (uint8_t)(p[1] - '0') <= 9u && (uint8_t)(p[2] - '0') <= 9u)
        {
            return (uint32_t)(p[0] - '0') * 100u + (uint32_t)(p[1] - '0') * 10u + (uint32_t)(p[2] - '0');
        }
        if (__builtin_expect(len <= 8u, 1))
        {
            uint64_t raw;
            memcpy(&raw, p, 8u);
            uint64_t d = (raw - UINT64_C(0x3030303030303030)) << ((8u - len) << 3);
            if (__builtin_expect(((d | (d + UINT64_C(0x7676767676767676))) & UINT64_C(0x8080808080808080)) == 0u, 1))
            {
                d = ((d * UINT64_C(2561)) >> 8) & UINT64_C(0x00ff00ff00ff00ff);
                d = ((d * UINT64_C(6553601)) >> 16) & UINT64_C(0x0000ffff0000ffff);
                return (uint32_t)d * 10000u + (uint32_t)(d >> 32);
            }
        }
    }
    return wf_parse_int_slow(p, len);
}

// Fast decimal parser for #define integer constants.
static inline __attribute__((always_inline)) uint32_t wf_parse_int_fast(const uint8_t* p, uint32_t len)
{
    if (__builtin_expect(len == 1u, 1))
    {
        return (uint32_t)(p[0] - '0');
    }
    return wf_parse_int_2p(p, len);
}

static inline __attribute__((always_inline)) bool wf_is_line_start_hash(const uint8_t* src, uint64_t hash_pos)
{
    if (__builtin_expect(hash_pos == 0u || src[hash_pos - 1u] == '\n' || src[hash_pos - 1u] == '\0', 1)) return true;
    uint64_t q = hash_pos;
    while (q > 0u && (src[q - 1u] == ' ' || src[q - 1u] == '\t'))
    {
        q -= 1u;
    }
    return q == 0u || src[q - 1u] == '\n' || src[q - 1u] == '\0';
}

static bool wf_is_macro_defined(WfEngine* eng, const uint8_t* name, uint32_t name_len);
static bool wf_try_get_macro_int_exact(WfEngine* eng, const uint8_t* name, uint32_t name_len, int64_t* out_val);
static void wf_register_define(WfEngine* eng, const uint8_t* name, uint32_t name_len, uint8_t val_kind, uint32_t val_data);
static void wf_register_define_empty(WfEngine* eng, const uint8_t* name, uint32_t name_len);
static void wf_unregister_define(WfEngine* eng, const uint8_t* name, uint32_t name_len);
BUSTER_WF_WARM_FE static void wf_pp_define_full_cold(WfEngine* eng, uint64_t name_start, uint32_t name_len, uint64_t after_name, uint64_t line_end);
BUSTER_WF_WARM_FE static int64_t wf_pp_eval_if_cold(WfEngine* eng, uint64_t p, uint64_t end);
BUSTER_WF_WARM_FE static uint64_t wf_pp_handle_include_cold(WfEngine* eng, uint64_t q, uint64_t next, bool is_next);
BUSTER_WF_WARM_FE static void wf_pp_handle_pragma_cold(WfEngine* eng, uint64_t q, uint64_t next);
BUSTER_WF_WARM_FE static void wf_pp_handle_line_cold(WfEngine* eng, uint64_t q, uint64_t next);
BUSTER_WF_WARM_FE static bool wf_pp_pop_include_cold(WfEngine* eng);

BUSTER_WF_WARM_FE
static uint64_t wf_warp_directive_line(const uint8_t* src, uint64_t pos, uint64_t len)
{
    const __m512i vnl = _mm512_set1_epi8('\n');
    const __m512i vbs = _mm512_set1_epi8('\\');
    const __m512i vsl = _mm512_set1_epi8('/');
    const __m512i vdq = _mm512_set1_epi8('"');
    const __m512i vsq = _mm512_set1_epi8('\'');
    const __m512i vst = _mm512_set1_epi8('*');
    uint64_t result = len;
    while (pos < len)
    {
        const __m512i v = _mm512_loadu_si512((const void*)(src + pos));
        const uint64_t m_nl = (uint64_t)_mm512_cmpeq_epi8_mask(v, vnl);
        const uint64_t m_sp = (uint64_t)_mm512_cmpeq_epi8_mask(v, vbs) |
                              (uint64_t)_mm512_cmpeq_epi8_mask(v, vsl) |
                              (uint64_t)_mm512_cmpeq_epi8_mask(v, vdq) |
                              (uint64_t)_mm512_cmpeq_epi8_mask(v, vsq);
        const uint64_t ev = m_nl | m_sp;
        if (ev == 0u)
        {
            pos += 64u;
            continue;
        }
        const uint64_t p = pos + (uint64_t)__builtin_ctzll(ev);
        if (p >= len) break;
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
            continue;
        }
        if (c == '/')
        {
            if (p + 1u < len && src[p + 1u] == '*')
            {
                uint64_t q = p + 2u;
                bool closed = false;
                while (q < len)
                {
                    const __m512i cv = _mm512_loadu_si512((const void*)(src + q));
                    const uint64_t ms = (uint64_t)_mm512_cmpeq_epi8_mask(cv, vst);
                    const uint64_t ml = (uint64_t)_mm512_cmpeq_epi8_mask(cv, vsl);
                    const uint64_t endm = ms & ((ml >> 1) | ((uint64_t)(q + 64u < len && src[q + 64u] == '/') << 63));
                    if (endm != 0u)
                    {
                        const uint64_t ep = q + (uint64_t)__builtin_ctzll(endm) + 2u;
                        pos = ep < len ? ep : len;
                        closed = true;
                        break;
                    }
                    q += 64u;
                }
                if (!closed) break;
                continue;
            }
            if (p + 1u < len && src[p + 1u] == '/')
            {
                // Single-line comment on directive line: scan to un-spliced newline.
                uint64_t q = p + 2u;
                while (q < len)
                {
                    const __m512i cv = _mm512_loadu_si512((const void*)(src + q));
                    const uint64_t cnl = (uint64_t)_mm512_cmpeq_epi8_mask(cv, vnl);
                    if (cnl != 0u)
                    {
                        const uint64_t np = q + (uint64_t)__builtin_ctzll(cnl);
                        if (np >= len) { result = len; break; }
                        if (np > 0u && (src[np - 1u] == '\\' || (np > 1u && src[np - 1u] == '\r' && src[np - 2u] == '\\')))
                        {
                            q = np + 1u;
                            continue;
                        }
                        result = np + 1u < len ? np + 1u : len;
                        break;
                    }
                    q += 64u;
                }
                break;
            }
            pos = p + 1u;
            continue;
        }
        // String or char literal on directive line (stop at unescaped newline so apostrophes in #error/#warning never bleed):
        uint64_t q = p + 1u;
        while (q < len)
        {
            const uint8_t qc = src[q];
            if (qc == '\\' && q + 1u < len)
            {
                q += (src[q + 1u] == '\r' && q + 2u < len && src[q + 2u] == '\n') ? 3u : 2u;
                continue;
            }
            if (qc == c)
            {
                q += 1u;
                break;
            }
            if (qc == '\n')
            {
                break;
            }
            q += 1u;
        }
        pos = q;
    }
    return result;
}

static inline __attribute__((always_inline)) uint64_t wf_pp_skip_ws(const uint8_t* src, uint64_t p, uint64_t end)
{
    while (p < end)
    {
        while (p < end && (src[p] == ' ' || src[p] == '\t')) p += 1u;
        if (p >= end) break;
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
                while (p + 1u < end && !(src[p] == '*' && src[p + 1u] == '/')) p += 1u;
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

// 64 B/cycle 256-byte AVX-512 inactive #if/#ifdef/#ifndef/#elif/#else/#endif block warp (comment-aware).
BUSTER_WF_WARM_FE
static uint64_t wf_warp_inactive_if(WfEngine* eng, uint64_t pos, uint64_t len, bool allow_elif_else)
{
    const uint8_t* const src = eng->src;
    const uint64_t start_pos = pos;
    uint32_t nest = 0u;
    bool done = false;
    const __m512i vhash = _mm512_set1_epi8('#');
    const __m512i vslash = _mm512_set1_epi8('/');
    const __m512i vstar = _mm512_set1_epi8('*');
    while (pos < len && !done)
    {
        uint64_t bc = 0u;
        uint64_t ev = 0u;
        // Adaptive zero-over-read warp: chunk-0 handles short #ifdef/#if blocks in ONE 64B vector,
        // escalating to 256B/iter `#`-and-`/*` scan (never stopping on `//`, `*/`, `/`, or in-chunk `/*...*/`)!
        {
            const __m512i v0 = _mm512_loadu_si512((const void*)(src + pos));
            const uint64_t hm0 = (uint64_t)_mm512_cmpeq_epi8_mask(v0, vhash);
            const uint64_t sl0 = (uint64_t)_mm512_cmpeq_epi8_mask(v0, vslash);
            if (__builtin_expect(sl0 != 0u, 0))
            {
                const uint64_t st0 = (uint64_t)_mm512_cmpeq_epi8_mask(v0, vstar);
                bc = sl0 & ((st0 >> 1) | ((uint64_t)(pos + 64u < len && src[pos + 64u] == '*') << 63));
                if (hm0 == 0u && bc != 0u)
                {
                    const uint64_t cl0 = (st0 << 1) & sl0;
                    if (cl0 != 0u && (63u - (uint32_t)__builtin_clzll(cl0)) >= (63u - (uint32_t)__builtin_clzll(bc)) + 3u)
                    {
                        bc = 0u;
                    }
                }
            }
            ev = hm0 | bc;
        }
        if (ev == 0u)
        {
            pos += 64u;
            while (pos + 256u <= len)
            {
                const __m512i a0 = _mm512_loadu_si512((const void*)(src + pos));
                const __m512i a1 = _mm512_loadu_si512((const void*)(src + pos + 64u));
                const __m512i a2 = _mm512_loadu_si512((const void*)(src + pos + 128u));
                const __m512i a3 = _mm512_loadu_si512((const void*)(src + pos + 192u));
                const __mmask64 h0 = _mm512_cmpeq_epi8_mask(a0, vhash);
                const __mmask64 s0 = _mm512_cmpeq_epi8_mask(a0, vslash);
                const __mmask64 h1 = _mm512_cmpeq_epi8_mask(a1, vhash);
                const __mmask64 s1 = _mm512_cmpeq_epi8_mask(a1, vslash);
                const __mmask64 h2 = _mm512_cmpeq_epi8_mask(a2, vhash);
                const __mmask64 s2 = _mm512_cmpeq_epi8_mask(a2, vslash);
                const __mmask64 h3 = _mm512_cmpeq_epi8_mask(a3, vhash);
                const __mmask64 s3 = _mm512_cmpeq_epi8_mask(a3, vslash);
                const __mmask64 any_h = _kor_mask64(_kor_mask64(h0, h1), _kor_mask64(h2, h3));
                const __mmask64 any_s = _kor_mask64(_kor_mask64(s0, s1), _kor_mask64(s2, s3));
                if (__builtin_expect(!_kortestz_mask64_u8(any_h, any_s), 0))
                {
                    uint64_t bc0 = 0u;
                    uint64_t bc1 = 0u;
                    uint64_t bc2 = 0u;
                    uint64_t bc3 = 0u;
                    if (!_kortestz_mask64_u8(s0, s0))
                    {
                        const uint64_t st = (uint64_t)_mm512_cmpeq_epi8_mask(a0, vstar);
                        bc0 = (uint64_t)s0 & ((st >> 1) | ((uint64_t)(src[pos + 64u] == '*') << 63));
                        if ((uint64_t)h0 == 0u && bc0 != 0u)
                        {
                            const uint64_t cl = (st << 1) & (uint64_t)s0;
                            if (cl != 0u && (63u - (uint32_t)__builtin_clzll(cl)) >= (63u - (uint32_t)__builtin_clzll(bc0)) + 3u) bc0 = 0u;
                        }
                    }
                    const uint64_t ev0 = (uint64_t)h0 | bc0;
                    if (ev0 != 0u) { bc = bc0; ev = ev0; break; }
                    if (!_kortestz_mask64_u8(s1, s1))
                    {
                        const uint64_t st = (uint64_t)_mm512_cmpeq_epi8_mask(a1, vstar);
                        bc1 = (uint64_t)s1 & ((st >> 1) | ((uint64_t)(src[pos + 128u] == '*') << 63));
                        if ((uint64_t)h1 == 0u && bc1 != 0u)
                        {
                            const uint64_t cl = (st << 1) & (uint64_t)s1;
                            if (cl != 0u && (63u - (uint32_t)__builtin_clzll(cl)) >= (63u - (uint32_t)__builtin_clzll(bc1)) + 3u) bc1 = 0u;
                        }
                    }
                    const uint64_t ev1 = (uint64_t)h1 | bc1;
                    if (ev1 != 0u) { pos += 64u; bc = bc1; ev = ev1; break; }
                    if (!_kortestz_mask64_u8(s2, s2))
                    {
                        const uint64_t st = (uint64_t)_mm512_cmpeq_epi8_mask(a2, vstar);
                        bc2 = (uint64_t)s2 & ((st >> 1) | ((uint64_t)(src[pos + 192u] == '*') << 63));
                        if ((uint64_t)h2 == 0u && bc2 != 0u)
                        {
                            const uint64_t cl = (st << 1) & (uint64_t)s2;
                            if (cl != 0u && (63u - (uint32_t)__builtin_clzll(cl)) >= (63u - (uint32_t)__builtin_clzll(bc2)) + 3u) bc2 = 0u;
                        }
                    }
                    const uint64_t ev2 = (uint64_t)h2 | bc2;
                    if (ev2 != 0u) { pos += 128u; bc = bc2; ev = ev2; break; }
                    if (!_kortestz_mask64_u8(s3, s3))
                    {
                        const uint64_t st = (uint64_t)_mm512_cmpeq_epi8_mask(a3, vstar);
                        bc3 = (uint64_t)s3 & ((st >> 1) | ((uint64_t)(pos + 256u < len && src[pos + 256u] == '*') << 63));
                        if ((uint64_t)h3 == 0u && bc3 != 0u)
                        {
                            const uint64_t cl = (st << 1) & (uint64_t)s3;
                            if (cl != 0u && (63u - (uint32_t)__builtin_clzll(cl)) >= (63u - (uint32_t)__builtin_clzll(bc3)) + 3u) bc3 = 0u;
                        }
                    }
                    const uint64_t ev3 = (uint64_t)h3 | bc3;
                    if (ev3 != 0u) { pos += 192u; bc = bc3; ev = ev3; break; }
                }
                pos += 256u;
            }
            if (ev == 0u) continue;
        }
        bool jumped = false;
        while (ev != 0u && !done)
        {
            const uint32_t b = (uint32_t)__builtin_ctzll(ev);
            ev &= ev - 1u;
            const uint64_t hpos = pos + b;
            if (hpos >= len) break;
            if (((bc >> b) & 1u) != 0u)
            {
                // Skip block comment /* ... */ with adaptive 64B -> 256B/iter slash-only warp!
                uint64_t cp = hpos + 2u;
                uint64_t bc_prev = 0u;
                while (cp < len)
                {
                    const __m512i cv = _mm512_loadu_si512((const void*)(src + cp));
                    const uint64_t cs = (uint64_t)_mm512_cmpeq_epi8_mask(cv, vstar);
                    const uint64_t cl = (uint64_t)_mm512_cmpeq_epi8_mask(cv, vslash);
                    const uint64_t cm = ((cs << 1) | bc_prev) & cl;
                    if (cm != 0u)
                    {
                        cp = cp + (uint64_t)__builtin_ctzll(cm) + 1u;
                        break;
                    }
                    cp += 64u;
                    while (cp + 256u <= len)
                    {
                        const __mmask64 k0 = _mm512_cmpeq_epi8_mask(_mm512_loadu_si512((const void*)(src + cp)), vslash);
                        const __mmask64 k1 = _mm512_cmpeq_epi8_mask(_mm512_loadu_si512((const void*)(src + cp + 64u)), vslash);
                        const __mmask64 k2 = _mm512_cmpeq_epi8_mask(_mm512_loadu_si512((const void*)(src + cp + 128u)), vslash);
                        const __mmask64 k3 = _mm512_cmpeq_epi8_mask(_mm512_loadu_si512((const void*)(src + cp + 192u)), vslash);
                        const __mmask64 any_k = _kor_mask64(_kor_mask64(k0, k1), _kor_mask64(k2, k3));
                        if (!_kortestz_mask64_u8(any_k, any_k))
                        {
                            if (!_kortestz_mask64_u8(k0, k0)) break;
                            if (!_kortestz_mask64_u8(k1, k1)) { cp += 64u; break; }
                            if (!_kortestz_mask64_u8(k2, k2)) { cp += 128u; break; }
                            cp += 192u;
                            break;
                        }
                        cp += 256u;
                    }
                    while (cp < len)
                    {
                        const __mmask64 ks = _mm512_cmpeq_epi8_mask(_mm512_loadu_si512((const void*)(src + cp)), vslash);
                        if (!_kortestz_mask64_u8(ks, ks)) break;
                        cp += 64u;
                    }
                    bc_prev = (cp > 0u && cp <= len && src[cp - 1u] == '*') ? 1u : 0u;
                }
                pos = cp < len ? cp : len;
                jumped = true;
                break;
            }
            if (!wf_is_line_start_hash(src, hpos)) continue;
            if (__builtin_expect(nest == 0u && hpos + 7u <= len && memcmp(src + hpos, "#endif", 6u) == 0, 1))
            {
                const uint8_t ec = src[hpos + 6u];
                if (ec == '\n')
                {
                    pos = hpos + 7u;
                    done = true;
                    break;
                }
                if (ec == ' ' || ec == '\t' || ec == '\r' || ec == '/')
                {
                    pos = wf_warp_directive_line(src, hpos + 6u, len);
                    done = true;
                    break;
                }
            }

            uint64_t q = hpos + 1u;
            while (q < len && (src[q] == ' ' || src[q] == '\t')) q += 1u;
            const uint8_t d0 = q < len ? src[q] : 0u;
            if (d0 != 'i' && d0 != 'e') continue;
            const uint64_t ds = q;
            while (q < len && wf_ident_char_lut[src[q]] != 0u) q += 1u;
            const uint32_t dlen = (uint32_t)(q - ds);

            if (d0 == 'i')
            {
                if ((dlen == 2u && src[ds + 1u] == 'f') ||
                    (dlen == 5u && memcmp(src + ds, "ifdef", 5u) == 0) ||
                    (dlen == 6u && memcmp(src + ds, "ifndef", 6u) == 0))
                {
                    nest += 1u;
                }
            }
            else if (dlen == 5u && memcmp(src + ds, "endif", 5u) == 0)
            {
                if (nest > 0u)
                {
                    nest -= 1u;
                }
                else
                {
                    pos = (__builtin_expect(q < len && src[q] == '\n', 1)) ? (q + 1u) : wf_warp_directive_line(src, q, len);
                    done = true;
                }
            }
            else if (nest == 0u && allow_elif_else && dlen == 4u)
            {
                if (memcmp(src + ds, "else", 4u) == 0)
                {
                    if (eng->pp_if_depth < 64u) eng->pp_if_stack[eng->pp_if_depth++] = 1u;
                    else wf_fail_cold(eng, "preprocessor #if nesting depth exceeded");
                    wf_census_dir(eng, WF_CDIR_ELSE);
                    pos = (__builtin_expect(q < len && src[q] == '\n', 1)) ? (q + 1u) : wf_warp_directive_line(src, q, len);
                    done = true;
                }
                else if (memcmp(src + ds, "elif", 4u) == 0)
                {
                    wf_census_dir(eng, WF_CDIR_ELIF);
                    const uint64_t el_end = wf_warp_directive_line(src, q, len);
                    if (wf_pp_eval_if_cold(eng, q, el_end) != 0)
                    {
                        if (eng->pp_if_depth < 64u) eng->pp_if_stack[eng->pp_if_depth++] = 1u;
                        else wf_fail_cold(eng, "preprocessor #if nesting depth exceeded");
                        pos = el_end;
                        done = true;
                    }
                    else
                    {
                        pos = el_end;
                        jumped = true;
                        break;
                    }
                }
            }
        }
        if (!done && !jumped)
        {
            pos += 64u;
        }
    }
    const uint64_t out_pos = pos < len ? pos : len;
#if BUSTER_WF_ENABLE_TRACE
    if (__builtin_expect(eng->census != NULL, 0))
    {
        if (out_pos > start_pos)
        {
            eng->census->skip_group_bytes += out_pos - start_pos;
            uint64_t nl = 0u;
            for (uint64_t si = start_pos; si < out_pos; si += 1u)
            {
                if (src[si] == '\n') nl += 1u;
            }
            eng->census->skip_group_lines += nl;
        }
    }
#else
    (void)start_pos;
#endif
    return out_pos;
}

BUSTER_WF_WARM_FE
static uint64_t wf_scan_ident_end(const uint8_t* src, uint64_t p, uint64_t limit)
{
    const __m512i v20 = _mm512_set1_epi8(0x20);
    const __m512i va = _mm512_set1_epi8('a');
    const __m512i v26 = _mm512_set1_epi8(26);
    const __m512i v0 = _mm512_set1_epi8('0');
    const __m512i v10 = _mm512_set1_epi8(10);
    const __m512i vu = _mm512_set1_epi8('_');
    while (p < limit)
    {
        const __m512i v = _mm512_loadu_si512((const void*)(src + p));
        const __mmask64 is_a = _mm512_cmplt_epu8_mask(_mm512_sub_epi8(_mm512_or_si512(v, v20), va), v26);
        const __mmask64 is_d = _mm512_cmplt_epu8_mask(_mm512_sub_epi8(v, v0), v10);
        const __mmask64 is_u = _mm512_cmpeq_epi8_mask(v, vu);
        const uint64_t stop = ~(uint64_t)(is_a | is_d | is_u);
        if (__builtin_expect(stop != 0u, 1))
        {
            const uint64_t end = p + (uint64_t)__builtin_ctzll(stop);
            return end < limit ? end : limit;
        }
        p += 64u;
    }
    return limit;
}

BUSTER_WF_PRESERVE_WARM_FE
static uint64_t wf_handle_directive_slow_cold(WfEngine* eng, uint64_t pos, uint64_t q, uint64_t next, uint32_t fkind)
{
    const uint8_t* const src = eng->src;
    const uint64_t len = (uint64_t)eng->cur_src_end;
    if (fkind != 0u)
    {
        if (next == 0u) next = wf_warp_directive_line(src, q, len);
        if (fkind == 1u) goto wf_dir_define;
        if (fkind == 2u) goto wf_dir_ifdef;
        if (fkind == 3u) goto wf_dir_ifndef;
        goto wf_dir_if;
    }

    q = pos + 1u;
    while (q < len && (src[q] == ' ' || src[q] == '\t')) q += 1u;
    next = wf_warp_directive_line(src, q, len);
    const uint64_t ds = q;
    while (q < next && wf_ident_char_lut[src[q]] != 0u) q += 1u;
    const uint32_t dlen = (uint32_t)(q - ds);
    if (dlen < 2u) return next;

    switch (src[ds])
    {
        case 'e':
            if (dlen == 5u && memcmp(src + ds, "endif", 5u) == 0)
            {
                if (eng->pp_if_depth > 0u) eng->pp_if_depth -= 1u;
            }
            else if (dlen == 4u && (memcmp(src + ds, "else", 4u) == 0 || memcmp(src + ds, "elif", 4u) == 0))
            {
                if (eng->pp_if_depth > 0u) eng->pp_if_depth -= 1u;
                next = wf_warp_inactive_if(eng, next, len, false);
            }
            else if (dlen == 5u && memcmp(src + ds, "error", 5u) == 0)
            {
                eng->failed = true;
                eng->fail_reason = "#error directive";
            }
            break;
        case 'd':
            if (dlen == 6u && memcmp(src + ds, "define", 6u) == 0)
            {
            wf_dir_define:;
                if (eng->tile->count > eng->lex_start_count)
                {
                    eng->lex_stopped_at_dir = true;
                    return pos;
                }
                uint64_t p = q;
                while (p < next && (src[p] == ' ' || src[p] == '\t')) p += 1u;
                const uint64_t ns = p;
                p = wf_scan_ident_end(src, p, next);
                const uint32_t nlen = (uint32_t)(p - ns);
                if (nlen > 0u)
                {
                    wf_pp_define_full_cold(eng, ns, nlen, p, next);
                }
            }
            break;
        case 'i':
            if (dlen == 5u && memcmp(src + ds, "ifdef", 5u) == 0)
            {
            wf_dir_ifdef:;
                uint64_t p = wf_pp_skip_ws(src, q, next);
                const uint64_t ns = p;
                p = wf_scan_ident_end(src, p, next);
                if (wf_is_macro_defined(eng, src + ns, (uint32_t)(p - ns)))
                {
                    if (eng->pp_if_depth < 64u) eng->pp_if_stack[eng->pp_if_depth++] = 1u;
                }
                else
                {
                    next = wf_warp_inactive_if(eng, next, len, true);
                }
            }
            else if (dlen == 6u && memcmp(src + ds, "ifndef", 6u) == 0)
            {
            wf_dir_ifndef:;
                uint64_t p = wf_pp_skip_ws(src, q, next);
                const uint64_t ns = p;
                p = wf_scan_ident_end(src, p, next);
                if (!wf_is_macro_defined(eng, src + ns, (uint32_t)(p - ns)))
                {
                    if (eng->pp_if_depth < 64u) eng->pp_if_stack[eng->pp_if_depth++] = 1u;
                }
                else
                {
                    next = wf_warp_inactive_if(eng, next, len, true);
                }
            }
            else if (dlen == 2u && src[ds + 1u] == 'f')
            {
            wf_dir_if:;
                uint64_t p = wf_pp_skip_ws(src, q, next);
                int64_t cond = 0;
                if (p < next && (src[p] == '0' || src[p] == '1') &&
                    (p + 1u == next || src[p + 1u] == ' ' || src[p + 1u] == '\t' || src[p + 1u] == '\r' || src[p + 1u] == '\n'))
                {
                    const uint64_t tail = wf_pp_skip_ws(src, p + 1u, next);
                    cond = (tail == next) ? (int64_t)(src[p] - '0') : wf_pp_eval_if_cold(eng, q, next);
                }
                else
                {
                    cond = wf_pp_eval_if_cold(eng, q, next);
                }
                if (cond != 0)
                {
                    if (eng->pp_if_depth < 64u) eng->pp_if_stack[eng->pp_if_depth++] = 1u;
                }
                else
                {
                    next = wf_warp_inactive_if(eng, next, len, true);
                }
            }
            else if ((dlen == 7u && memcmp(src + ds, "include", 7u) == 0) ||
                     (dlen == 12u && memcmp(src + ds, "include_next", 12u) == 0))
            {
                if (eng->tile->count > eng->lex_start_count)
                {
                    eng->lex_stopped_at_dir = true;
                    return pos;
                }
                next = wf_pp_handle_include_cold(eng, q, next, dlen == 12u);
            }
            break;
        case 'u':
            if (dlen == 5u && memcmp(src + ds, "undef", 5u) == 0)
            {
                if (eng->tile->count > eng->lex_start_count)
                {
                    eng->lex_stopped_at_dir = true;
                    return pos;
                }
                uint64_t p = wf_pp_skip_ws(src, q, next);
                const uint64_t ns = p;
                while (p < next && wf_ident_char_lut[src[p]] != 0u) p += 1u;
                if (p > ns) wf_unregister_define(eng, src + ns, (uint32_t)(p - ns));
            }
            break;
        case 'p':
            if (dlen == 6u && memcmp(src + ds, "pragma", 6u) == 0)
            {
                if (eng->tile->count > eng->lex_start_count)
                {
                    eng->lex_stopped_at_dir = true;
                    return pos;
                }
                wf_pp_handle_pragma_cold(eng, q, next);
            }
            break;
        case 'l':
            if (dlen == 4u && memcmp(src + ds, "line", 4u) == 0)
            {
                if (eng->tile->count > eng->lex_start_count)
                {
                    eng->lex_stopped_at_dir = true;
                    return pos;
                }
                wf_pp_handle_line_cold(eng, q, next);
            }
            break;
        default:
            break;
    }
    return next;
}

static inline bool wf_pp_tail_is_ws_or_comment(const uint8_t* src, uint64_t p, uint64_t line_end)
{
    while (p < line_end)
    {
        const uint8_t c = src[p];
        if (c == ' ' || c == '\t' || c == '\r') { p += 1u; continue; }
        if (c == '/' && p + 1u < line_end)
        {
            if (src[p + 1u] == '/') return true;
            if (src[p + 1u] == '*')
            {
                p += 2u;
                while (p + 1u < line_end && !(src[p] == '*' && src[p + 1u] == '/')) p += 1u;
                if (p + 1u >= line_end) return false;
                p += 2u;
                continue;
            }
        }
        return false;
    }
    return true;
}

// Flat, zero-allocation #if evaluator for single-line chains of [!]defined(X), [!]X, and X cmp INT joined by && or ||.
BUSTER_WF_WARM_FE
static bool wf_try_eval_if_flat(WfEngine* eng, const uint8_t* s, uint32_t n, bool* out_true)
{
    uint32_t i = 0u;
    uint32_t join_op = 0u; // 0=none, 1=&&, 2=||
    bool acc = false;
    bool have_any = false;
    while (i < n)
    {
        while (i < n && (s[i] == ' ' || s[i] == '\t' || s[i] == '\r')) i += 1u;
        if (i >= n) break;
        bool neg = false;
        bool inner_neg = false;
        if (s[i] == '!')
        {
            neg = true;
            i += 1u;
            while (i < n && (s[i] == ' ' || s[i] == '\t')) i += 1u;
        }
        bool outer_paren = false;
        if (i < n && s[i] == '(')
        {
            outer_paren = true;
            i += 1u;
            while (i < n && (s[i] == ' ' || s[i] == '\t')) i += 1u;
            if (i < n && s[i] == '!')
            {
                inner_neg = true;
                neg = !neg;
                i += 1u;
                while (i < n && (s[i] == ' ' || s[i] == '\t')) i += 1u;
            }
        }
        if (i >= n) return false;
        bool atom_val = false;
        if (i + 7u <= n && memcmp(s + i, "defined", 7u) == 0 && (i + 7u == n || !wf_ident_char_lut[s[i + 7u]]))
        {
            i += 7u;
            while (i < n && (s[i] == ' ' || s[i] == '\t')) i += 1u;
            bool dp = false;
            if (i < n && s[i] == '(')
            {
                dp = true;
                i += 1u;
                while (i < n && (s[i] == ' ' || s[i] == '\t')) i += 1u;
            }
            const uint32_t is = i;
            if (i >= n || !wf_ident_char_lut[s[i]] || (uint8_t)(s[i] - '0') <= 9u) return false;
            while (i < n && wf_ident_char_lut[s[i]] != 0u) i += 1u;
            const uint32_t ilen = i - is;
            if (dp)
            {
                while (i < n && (s[i] == ' ' || s[i] == '\t')) i += 1u;
                if (i >= n || s[i] != ')') return false;
                i += 1u;
            }
            atom_val = wf_is_macro_defined(eng, s + is, ilen);
        }
        else if (wf_ident_char_lut[s[i]] != 0u)
        {
            int64_t lhs = 0;
            if ((uint8_t)(s[i] - '0') <= 9u)
            {
                const uint32_t ns = i;
                while (i < n && wf_ident_char_lut[s[i]] != 0u) i += 1u;
                const uint32_t nlen = i - ns;
                uint32_t u32 = 0u;
                if (nlen == 1u) u32 = (uint32_t)(s[ns] - '0');
                else if (nlen == 2u && s[ns] != '0' && (uint8_t)(s[ns + 1u] - '0') <= 9u) u32 = (uint32_t)(s[ns] - '0') * 10u + (uint32_t)(s[ns + 1u] - '0');
                else if (nlen >= 3u && wf_parse_int_3p_fast(s + ns, nlen, &u32)) { }
                else return false;
                lhs = (int64_t)(uint64_t)u32;
            }
            else
            {
                const uint32_t is = i;
                while (i < n && wf_ident_char_lut[s[i]] != 0u) i += 1u;
                if (!wf_try_get_macro_int_exact(eng, s + is, i - is, &lhs)) return false;
            }
            while (i < n && (s[i] == ' ' || s[i] == '\t')) i += 1u;
            uint32_t cmp_op = 0u; // 1:== 2:!= 3:< 4:<= 5:> 6:>=
            if (i + 1u < n && s[i] == '=' && s[i + 1u] == '=') { cmp_op = 1u; i += 2u; }
            else if (i + 1u < n && s[i] == '!' && s[i + 1u] == '=') { cmp_op = 2u; i += 2u; }
            else if (i < n && s[i] == '<')
            {
                if (i + 1u < n && s[i + 1u] == '<') return false;
                if (i + 1u < n && s[i + 1u] == '=') { cmp_op = 4u; i += 2u; }
                else { cmp_op = 3u; i += 1u; }
            }
            else if (i < n && s[i] == '>')
            {
                if (i + 1u < n && s[i + 1u] == '>') return false;
                if (i + 1u < n && s[i + 1u] == '=') { cmp_op = 6u; i += 2u; }
                else { cmp_op = 5u; i += 1u; }
            }
            if (cmp_op != 0u)
            {
                if (inner_neg || (neg && !outer_paren)) return false; // `!A == B` or `(!A == B)` binds `!` tighter than `==`
                while (i < n && (s[i] == ' ' || s[i] == '\t')) i += 1u;
                bool rneg = false;
                if (i < n && s[i] == '-') { rneg = true; i += 1u; while (i < n && (s[i] == ' ' || s[i] == '\t')) i += 1u; }
                if (i >= n || !wf_ident_char_lut[s[i]]) return false;
                int64_t rhs = 0;
                if ((uint8_t)(s[i] - '0') <= 9u)
                {
                    const uint32_t rs = i;
                    while (i < n && wf_ident_char_lut[s[i]] != 0u) i += 1u;
                    const uint32_t rlen = i - rs;
                    uint32_t u32 = 0u;
                    if (rlen == 1u) u32 = (uint32_t)(s[rs] - '0');
                    else if (rlen == 2u && s[rs] != '0' && (uint8_t)(s[rs + 1u] - '0') <= 9u) u32 = (uint32_t)(s[rs] - '0') * 10u + (uint32_t)(s[rs + 1u] - '0');
                    else if (rlen >= 3u && wf_parse_int_3p_fast(s + rs, rlen, &u32)) { }
                    else return false;
                    rhs = (int64_t)(uint64_t)u32;
                }
                else
                {
                    const uint32_t rs = i;
                    while (i < n && wf_ident_char_lut[s[i]] != 0u) i += 1u;
                    if (!wf_try_get_macro_int_exact(eng, s + rs, i - rs, &rhs)) return false;
                }
                if (rneg) rhs = -rhs;
                if (cmp_op == 1u) atom_val = (lhs == rhs);
                else if (cmp_op == 2u) atom_val = (lhs != rhs);
                else if (cmp_op == 3u) atom_val = (lhs < rhs);
                else if (cmp_op == 4u) atom_val = (lhs <= rhs);
                else if (cmp_op == 5u) atom_val = (lhs > rhs);
                else atom_val = (lhs >= rhs);
            }
            else
            {
                atom_val = (lhs != 0);
            }
        }
        else
        {
            return false;
        }
        if (neg) atom_val = !atom_val;
        if (outer_paren)
        {
            while (i < n && (s[i] == ' ' || s[i] == '\t')) i += 1u;
            if (i >= n || s[i] != ')') return false;
            i += 1u;
        }
        if (!have_any) { acc = atom_val; have_any = true; }
        else if (join_op == 1u) acc = acc && atom_val;
        else acc = acc || atom_val;

        while (i < n && (s[i] == ' ' || s[i] == '\t' || s[i] == '\r')) i += 1u;
        if (i >= n) break;
        if (i + 1u < n && s[i] == '&' && s[i + 1u] == '&')
        {
            if (join_op == 2u) return false;
            join_op = 1u;
            i += 2u;
            continue;
        }
        if (i + 1u < n && s[i] == '|' && s[i + 1u] == '|')
        {
            if (join_op == 1u) return false;
            join_op = 2u;
            i += 2u;
            continue;
        }
        return false;
    }
    if (!have_any) return false;
    *out_true = acc;
    return true;
}

#if BUSTER_WF_ENABLE_TRACE
BUSTER_WF_PRESERVE_COLD
static void wf_census_dir_line_cold(WfEngine* eng, const uint8_t* src, uint64_t hp, uint64_t len)
{
    uint64_t q = hp;
    while (q < len && wf_ident_char_lut[src[q]] != 0u) q += 1u;
    const uint32_t dlen = (uint32_t)(q - hp);
    const bool will_stop = eng->tile->count > eng->lex_start_count;
    uint32_t kind = WF_CDIR_OTHER;
    if (dlen == 6u && memcmp(src + hp, "define", 6u) == 0) { if (will_stop) return; kind = WF_CDIR_DEFINE; }
    else if (dlen == 5u && memcmp(src + hp, "undef", 5u) == 0) { if (will_stop) return; kind = WF_CDIR_UNDEF; }
    else if (dlen == 7u && memcmp(src + hp, "include", 7u) == 0) { if (will_stop) return; kind = WF_CDIR_INCLUDE; }
    else if (dlen == 12u && memcmp(src + hp, "include_next", 12u) == 0) { if (will_stop) return; kind = WF_CDIR_INCLUDE_NEXT; }
    else if (dlen == 6u && memcmp(src + hp, "pragma", 6u) == 0) { if (will_stop) return; kind = WF_CDIR_PRAGMA; }
    else if (dlen == 4u && memcmp(src + hp, "line", 4u) == 0) { if (will_stop) return; kind = WF_CDIR_OTHER; }
    else if (dlen == 2u && memcmp(src + hp, "if", 2u) == 0) kind = WF_CDIR_IF;
    else if (dlen == 5u && memcmp(src + hp, "ifdef", 5u) == 0) kind = WF_CDIR_IFDEF;
    else if (dlen == 6u && memcmp(src + hp, "ifndef", 6u) == 0) kind = WF_CDIR_IFNDEF;
    else if (dlen == 4u && memcmp(src + hp, "elif", 4u) == 0) kind = WF_CDIR_ELIF;
    else if (dlen == 4u && memcmp(src + hp, "else", 4u) == 0) kind = WF_CDIR_ELSE;
    else if (dlen == 5u && memcmp(src + hp, "endif", 5u) == 0) kind = WF_CDIR_ENDIF;
    wf_census_dir(eng, kind);
}
#endif

BUSTER_WF_PRESERVE_WARM_FE
static uint64_t wf_handle_directive(WfEngine* eng, uint64_t pos)
{
    if (__builtin_expect(eng->pp_baked_lazy, 0)) wf_materialize_baked_pp_cold(eng);
    const uint8_t* const src = eng->src;
    for (;;)
    {
        const uint64_t len = (uint64_t)eng->cur_src_end;
        uint64_t q = 0u;
        uint32_t fkind = 0u;
        uint64_t hp = pos + 1u;
        while (hp < len && (src[hp] == ' ' || src[hp] == '\t')) hp += 1u;
#if BUSTER_WF_ENABLE_TRACE
        if (__builtin_expect(eng->census != NULL, 0))
        {
            wf_census_dir_line_cold(eng, src, hp, len);
        }
#endif
        if (__builtin_expect(hp + 7u <= len, 1))
        {
            if (memcmp(src + hp, "endif", 5u) == 0 && !wf_ident_char_lut[src[hp + 5u]])
            {
                if (src[hp + 5u] == '\n')
                {
                    if (eng->pp_if_depth > 0u) eng->pp_if_depth -= 1u;
                    pos = hp + 6u;
                    if (pos < len && src[pos] == '#') continue;
                    return pos;
                }
                const __m512i v = _mm512_loadu_si512((const void*)(src + hp + 5u));
                const uint64_t m_nl = (uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('\n'));
                const uint64_t m_bs = (uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('\\'));
                if (m_nl != 0u && (m_bs == 0u || (m_nl & (0u - m_nl)) < (m_bs & (0u - m_bs))))
                {
                    const uint64_t le = hp + 5u + (uint64_t)__builtin_ctzll(m_nl);
                    if (le < len && wf_pp_tail_is_ws_or_comment(src, hp + 5u, le))
                    {
                        if (eng->pp_if_depth > 0u) eng->pp_if_depth -= 1u;
                        pos = le + 1u;
                        if (pos < len && src[pos] == '#') continue;
                        return pos;
                    }
                }
            }
            if (memcmp(src + hp, "define ", 7u) == 0 || memcmp(src + hp, "define\t", 7u) == 0)
            {
                if (eng->tile->count > eng->lex_start_count)
                {
                    eng->lex_stopped_at_dir = true;
                    return pos;
                }
                q = hp + 7u;
                while (q < len && (src[q] == ' ' || src[q] == '\t')) q += 1u;
                fkind = 1u;
            }
            else if (memcmp(src + hp, "ifdef ", 6u) == 0 || memcmp(src + hp, "ifdef\t", 6u) == 0)
            {
                q = hp + 6u;
                while (q < len && (src[q] == ' ' || src[q] == '\t')) q += 1u;
                fkind = 2u;
            }
            else if (memcmp(src + hp, "ifndef ", 7u) == 0 || memcmp(src + hp, "ifndef\t", 7u) == 0)
            {
                q = hp + 7u;
                while (q < len && (src[q] == ' ' || src[q] == '\t')) q += 1u;
                fkind = 3u;
            }
            else if (memcmp(src + hp, "else", 4u) == 0 && !wf_ident_char_lut[src[hp + 4u]])
            {
                if (src[hp + 4u] == '\n')
                {
                    if (eng->pp_if_depth > 0u) eng->pp_if_depth -= 1u;
                    pos = wf_warp_inactive_if(eng, hp + 5u, len, false);
                    if (pos < len && src[pos] == '#') continue;
                    return pos;
                }
                const __m512i v = _mm512_loadu_si512((const void*)(src + hp + 4u));
                const uint64_t m_nl = (uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('\n'));
                const uint64_t m_bs = (uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('\\'));
                if (m_nl != 0u && (m_bs == 0u || (m_nl & (0u - m_nl)) < (m_bs & (0u - m_bs))))
                {
                    const uint64_t le = hp + 4u + (uint64_t)__builtin_ctzll(m_nl);
                    if (le < len && wf_pp_tail_is_ws_or_comment(src, hp + 4u, le))
                    {
                        if (eng->pp_if_depth > 0u) eng->pp_if_depth -= 1u;
                        pos = wf_warp_inactive_if(eng, le + 1u, len, false);
                        if (pos < len && src[pos] == '#') continue;
                        return pos;
                    }
                }
            }
            else if (memcmp(src + hp, "if 0\n", 5u) == 0)
            {
                pos = wf_warp_inactive_if(eng, hp + 5u, len, true);
                if (pos < len && src[pos] == '#') continue;
                return pos;
            }
            else if (memcmp(src + hp, "if ", 3u) == 0 || memcmp(src + hp, "if\t", 3u) == 0)
            {
                q = hp + 3u;
                while (q < len && (src[q] == ' ' || src[q] == '\t')) q += 1u;
                fkind = 4u;
            }

            if (fkind != 0u)
            {
                const __m512i v = _mm512_loadu_si512((const void*)(src + q));
                const uint64_t m_nl = (uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('\n'));
                const uint64_t m_bs = (uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('\\'));
                if (__builtin_expect(m_nl != 0u && (m_bs == 0u || (m_nl & (0u - m_nl)) < (m_bs & (0u - m_bs))), 1))
                {
                    const uint32_t nl_off = (uint32_t)__builtin_ctzll(m_nl);
                    if (__builtin_expect(q + nl_off < len, 1))
                    {
                        const uint64_t m_sl = (uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('/'));
                        const uint64_t next = q + nl_off + 1u;
                        const uint64_t slow_next = (m_sl != 0u && (m_sl & (0u - m_sl)) < (m_nl & (0u - m_nl))) ? 0u : next;
                        const __mmask64 is_a = _mm512_cmplt_epu8_mask(
                            _mm512_sub_epi8(_mm512_or_si512(v, _mm512_set1_epi8(0x20)), _mm512_set1_epi8('a')),
                            _mm512_set1_epi8(26));
                        const __mmask64 is_d = _mm512_cmplt_epu8_mask(_mm512_sub_epi8(v, _mm512_set1_epi8('0')), _mm512_set1_epi8(10));
                        const __mmask64 is_u = _mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('_'));
                        const uint64_t stop = ~(uint64_t)(is_a | is_d | is_u);
                        const uint32_t nlen = (uint32_t)__builtin_ctzll(stop);
                        if (__builtin_expect(nlen > 0u, 1))
                        {
                            if (fkind == 1u)
                            {
                                if (nlen == nl_off)
                                {
                                    wf_register_define_empty(eng, src + q, nlen);
                                    pos = next;
                                    if (pos < len && src[pos] == '#') continue;
                                    return pos;
                                }
                                if (src[q + nlen] == ' ' || src[q + nlen] == '\t')
                                {
                                    uint32_t vp_off = nlen + 1u;
                                    while (vp_off < nl_off && (src[q + vp_off] == ' ' || src[q + vp_off] == '\t')) vp_off += 1u;
                                    if (vp_off == nl_off || wf_pp_tail_is_ws_or_comment(src, q + vp_off, q + nl_off))
                                    {
                                        wf_register_define_empty(eng, src + q, nlen);
                                        pos = next;
                                        if (pos < len && src[pos] == '#') continue;
                                        return pos;
                                    }
                                    if ((uint8_t)(src[q + vp_off] - '0') <= 9u)
                                    {
                                        const uint32_t vlen = (uint32_t)__builtin_ctzll(stop >> vp_off);
                                        if (wf_pp_tail_is_ws_or_comment(src, q + vp_off + vlen, q + nl_off))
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
                                            if (fast_ok)
                                            {
                                                wf_register_define(eng, src + q, nlen, WF_TOK_INT, val);
                                                pos = next;
                                                if (pos < len && src[pos] == '#') continue;
                                                return pos;
                                            }
                                        }
                                    }
                                }
                                if (__builtin_expect(slow_next != 0u, 1))
                                {
                                    wf_pp_define_full_cold(eng, q, nlen, q + nlen, next);
                                    pos = next;
                                    if (pos < (uint64_t)eng->cur_src_end && src[pos] == '#') continue;
                                    return pos;
                                }
                                pos = wf_handle_directive_slow_cold(eng, pos, q, 0u, 1u);
                                if (eng->lex_stopped_at_dir || eng->failed) return pos;
                                if (pos < (uint64_t)eng->cur_src_end && src[pos] == '#') continue;
                                return pos;
                            }
                            if (fkind <= 3u)
                            {
                                if (wf_pp_tail_is_ws_or_comment(src, q + nlen, q + nl_off))
                                {
                                    const bool def = wf_is_macro_defined(eng, src + q, nlen);
                                    const bool take = (fkind == 2u) ? def : !def;
                                    if (take)
                                    {
                                        if (eng->pp_if_depth < 64u) eng->pp_if_stack[eng->pp_if_depth++] = 1u;
                                        pos = next;
                                    }
                                    else
                                    {
                                        pos = wf_warp_inactive_if(eng, next, len, true);
                                    }
                                    if (pos < len && src[pos] == '#') continue;
                                    return pos;
                                }
                            }
                            if (fkind == 4u)
                            {
                                if (nlen == 7u && memcmp(src + q, "defined", 7u) == 0)
                                {
                                    uint32_t dp = 7u;
                                    while (dp < nl_off && (src[q + dp] == ' ' || src[q + dp] == '\t')) dp += 1u;
                                    bool has_lp = false;
                                    if (dp < nl_off && src[q + dp] == '(')
                                    {
                                        has_lp = true;
                                        dp += 1u;
                                        while (dp < nl_off && (src[q + dp] == ' ' || src[q + dp] == '\t')) dp += 1u;
                                    }
                                    const uint32_t id_s = dp;
                                    while (dp < nl_off && wf_ident_char_lut[src[q + dp]] != 0u) dp += 1u;
                                    const uint32_t id_len = dp - id_s;
                                    if (id_len > 0u)
                                    {
                                        while (dp < nl_off && (src[q + dp] == ' ' || src[q + dp] == '\t')) dp += 1u;
                                        if (!has_lp || (dp < nl_off && src[q + dp] == ')'))
                                        {
                                            if (has_lp) dp += 1u;
                                            if (wf_pp_tail_is_ws_or_comment(src, q + dp, q + nl_off))
                                            {
                                                if (wf_is_macro_defined(eng, src + q + id_s, id_len))
                                                {
                                                    if (eng->pp_if_depth < 64u) eng->pp_if_stack[eng->pp_if_depth++] = 1u;
                                                    pos = next;
                                                }
                                                else
                                                {
                                                    pos = wf_warp_inactive_if(eng, next, len, true);
                                                }
                                                if (pos < len && src[pos] == '#') continue;
                                                return pos;
                                            }
                                        }
                                    }
                                }
                                else if (wf_pp_tail_is_ws_or_comment(src, q + nlen, q + nl_off))
                                {
                                    if (nlen == 1u && (src[q] == '0' || src[q] == '1'))
                                    {
                                        if (src[q] == '1')
                                        {
                                            if (eng->pp_if_depth < 64u) eng->pp_if_stack[eng->pp_if_depth++] = 1u;
                                            pos = next;
                                        }
                                        else
                                        {
                                            pos = wf_warp_inactive_if(eng, next, len, true);
                                        }
                                        if (pos < len && src[pos] == '#') continue;
                                        return pos;
                                    }
                                    if ((uint8_t)(src[q] - '0') > 9u)
                                    {
                                        int64_t iv = 0;
                                        if (wf_try_get_macro_int_exact(eng, src + q, nlen, &iv))
                                        {
                                            if (iv != 0)
                                            {
                                                if (eng->pp_if_depth < 64u) eng->pp_if_stack[eng->pp_if_depth++] = 1u;
                                                pos = next;
                                            }
                                            else
                                            {
                                                pos = wf_warp_inactive_if(eng, next, len, true);
                                            }
                                            if (pos < len && src[pos] == '#') continue;
                                            return pos;
                                        }
                                    }
                                }
                                if (slow_next != 0u)
                                {
                                    bool ftrue = false;
                                    if (wf_try_eval_if_flat(eng, src + q, nl_off, &ftrue))
                                    {
                                        if (ftrue)
                                        {
                                            if (eng->pp_if_depth < 64u) eng->pp_if_stack[eng->pp_if_depth++] = 1u;
                                            pos = next;
                                        }
                                        else
                                        {
                                            pos = wf_warp_inactive_if(eng, next, len, true);
                                        }
                                        if (pos < len && src[pos] == '#') continue;
                                        return pos;
                                    }
                                }
                            }
                            pos = wf_handle_directive_slow_cold(eng, pos, q, slow_next, fkind);
                            if (eng->lex_stopped_at_dir || eng->failed) return pos;
                            if (pos < (uint64_t)eng->cur_src_end && src[pos] == '#') continue;
                            return pos;
                        }
                        if (fkind == 4u && slow_next != 0u)
                        {
                            bool ftrue = false;
                            if (wf_try_eval_if_flat(eng, src + q, nl_off, &ftrue))
                            {
                                if (ftrue)
                                {
                                    if (eng->pp_if_depth < 64u) eng->pp_if_stack[eng->pp_if_depth++] = 1u;
                                    pos = next;
                                }
                                else
                                {
                                    pos = wf_warp_inactive_if(eng, next, len, true);
                                }
                                if (pos < len && src[pos] == '#') continue;
                                return pos;
                            }
                        }
                        pos = wf_handle_directive_slow_cold(eng, pos, q, slow_next, fkind);
                        if (eng->lex_stopped_at_dir || eng->failed) return pos;
                        if (pos < (uint64_t)eng->cur_src_end && src[pos] == '#') continue;
                        return pos;
                    }
                }
                pos = wf_handle_directive_slow_cold(eng, pos, q, 0u, fkind);
                if (eng->lex_stopped_at_dir || eng->failed) return pos;
                if (pos < (uint64_t)eng->cur_src_end && src[pos] == '#') continue;
                return pos;
            }
        }
        pos = wf_handle_directive_slow_cold(eng, pos, 0u, 0u, 0u);
        if (eng->lex_stopped_at_dir || eng->failed) return pos;
        if (__builtin_expect(pos < (uint64_t)eng->cur_src_end && src[pos] == '#', 0)) continue;
        return pos;
    }
}

static inline uint64_t wf_scan_string(const uint8_t* src, uint64_t pos, uint64_t len)
{
    const __m512i vq = _mm512_set1_epi8('"');
    const __m512i vbs = _mm512_set1_epi8('\\');
    uint64_t p = pos + 1u;
    uint64_t result = len;
    while (p < len)
    {
        const __m512i v = _mm512_loadu_si512((const void*)(src + p));
        const uint64_t qm = (uint64_t)_mm512_cmpeq_epi8_mask(v, vq);
        const uint64_t bm = (uint64_t)_mm512_cmpeq_epi8_mask(v, vbs);
        if (qm != 0u && (bm == 0u || (qm & (0u - qm)) < (bm & (0u - bm))))
        {
            const uint64_t end = p + (uint64_t)__builtin_ctzll(qm) + 1u;
            result = end < len ? end : len;
            break;
        }
        if (bm == 0u)
        {
            p += 64u;
        }
        else
        {
            while (p < len)
            {
                if (src[p] == '\\' && p + 1u < len) p += 2u;
                else if (src[p] == '"') { result = p + 1u; p = len; break; }
                else p += 1u;
            }
            break;
        }
    }
    return result;
}

static inline uint64_t wf_scan_char(const uint8_t* src, uint64_t pos, uint64_t len, uint32_t* out_val)
{
    uint64_t p = pos + 1u;
    uint32_t val = 0u;
    if (p < len && src[p] == '\\' && p + 1u < len)
    {
        const uint8_t e = src[p + 1u];
        p += 2u;
        if (e == 'n') val = '\n';
        else if (e == 't') val = '\t';
        else if (e == 'r') val = '\r';
        else if (e == 'a') val = '\a';
        else if (e == 'b') val = '\b';
        else if (e == 'f') val = '\f';
        else if (e == 'v') val = '\v';
        else if (e == 'x' || e == 'X')
        {
            while (p < len && wf_hex_lut[src[p]] != 0u)
            {
                val = (val << 4) | (uint32_t)(wf_hex_lut[src[p]] - 1u);
                p += 1u;
            }
            val &= 0xffu;
        }
        else if (e >= '0' && e <= '7')
        {
            val = (uint32_t)(e - '0');
            for (uint32_t k = 0u; k < 2u && p < len && src[p] >= '0' && src[p] <= '7'; k += 1u)
            {
                val = (val << 3) | (uint32_t)(src[p++] - '0');
            }
            val &= 0xffu;
        }
        else val = e;
    }
    else if (p < len)
    {
        val = src[p];
        p += 1u;
    }
    while (p < len && src[p] != '\'') p += 1u;
    *out_val = val;
    return p < len ? p + 1u : len;
}

static inline __attribute__((always_inline)) uint32_t wf_strip_lit_prefix(
    const uint8_t* src, const uint8_t* kinds, const uint8_t* lens, const uint32_t* datas, uint32_t count, uint32_t lit_pos)
{
    if (__builtin_expect(count > 0u && kinds[count - 1u] == WF_TOK_IDENT, 0))
    {
        const uint32_t pl = lens[count - 1u];
        const uint32_t po = datas[count - 1u];
        if (po + pl == lit_pos &&
            ((pl == 1u && (src[po] == 'L' || src[po] == 'u' || src[po] == 'U')) ||
             (pl == 2u && src[po] == 'u' && src[po + 1u] == '8')))
        {
            return count - 1u;
        }
    }
    return count;
}

// Single preserve_most full-O3 warm handler for #, multi-chunk ", escaped ', \, // (outside hot .text!).
BUSTER_WF_PRESERVE_WARM_FE
static uint64_t wf_consume_special_rare(WfEngine* eng, uint64_t pos)
{
    const uint8_t* const src = eng->src;
    const uint64_t len = (uint64_t)eng->cur_src_end;
    WfTile* const tile = eng->tile;
    const uint8_t c0 = src[pos];
    uint64_t next = pos + 1u;
    if (__builtin_expect(c0 == '#', 1))
    {
        next = wf_handle_directive(eng, pos);
    }
    else if (c0 == '"')
    {
        const uint64_t end = wf_scan_string(src, pos, len);
        const uint32_t idx = wf_strip_lit_prefix(src, tile->kind, tile->tok_len, tile->data, tile->count, (uint32_t)pos);
        tile->kind[idx] = WF_TOK_STR;
        const uint64_t slen = end - pos;
        tile->tok_len[idx] = slen < 255u ? (uint8_t)slen : 255u;
        tile->data[idx] = (uint32_t)pos;
        tile->count = idx + 1u;
        next = end;
    }
    else if (c0 == '\'')
    {
        uint32_t cval = 0u;
        const uint64_t end = wf_scan_char(src, pos, len, &cval);
        const uint32_t idx = wf_strip_lit_prefix(src, tile->kind, tile->tok_len, tile->data, tile->count, (uint32_t)pos);
        tile->kind[idx] = WF_TOK_CHAR;
        tile->tok_len[idx] = (uint8_t)(end - pos);
        tile->data[idx] = cval;
        tile->count = idx + 1u;
        next = end;
    }
    else if (c0 == '/' && src[pos + 1u] == '/')
    {
        next = wf_warp_line(src, pos + 2u, len);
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
    else if (c0 == '\\' && (src[pos + 1u] == '\n' || (src[pos + 1u] == '\r' && src[pos + 2u] == '\n')))
    {
        next = pos + (src[pos + 1u] == '\r' ? 3u : 2u);
    }
    return next;
}

// Stage 1 V12V57C: Fixed-stride 64B AVX-512 lexer + 128B escalated dual-load comment warp.
BUSTER_WF_HOT_FE
static uint32_t wf_lex_tile(WfEngine* eng, uint32_t start_count, uint32_t max_tokens)
{
    const uint8_t* const src = eng->src;
    uint64_t len = (uint64_t)eng->cur_src_end;
    WfTile* const tile = eng->tile;
    uint8_t* const out_kind = tile->kind;
    uint8_t* const out_len = tile->tok_len;
    uint32_t* const out_data = tile->data;
    eng->lex_start_count = start_count;
    eng->lex_stopped_at_dir = false;

    const __m512i lut_lo = _mm512_load_si512((const void*)wf_ascii_lut_lo);
    const __m512i lut_hi = _mm512_load_si512((const void*)wf_ascii_lut_hi);
    const __m512i v_iota = _mm512_load_si512((const void*)wf_iota64);
    const __m512i v_sh1 = _mm512_load_si512((const void*)wf_shift1_64);
    const __m512i v_merge_lo = _mm512_load_si512((const void*)wf_op_merge_lo);
    const __m512i v_merge_hi = _mm512_load_si512((const void*)wf_op_merge_hi);
    const __m512i v2 = _mm512_set1_epi8(2);
    const __m512i v_80 = _mm512_set1_epi8((char)0x80);
    const __m512i v_40 = _mm512_set1_epi8(0x40);
    const __m512i v_20 = _mm512_set1_epi8(0x20);
    const __m512i v_char_eq = _mm512_set1_epi8('=');
    const __m512i v_char_minus = _mm512_set1_epi8('-');
    const __m512i v_char_gt = _mm512_set1_epi8('>');

    uint64_t pos = eng->lex_pos;
    uint32_t count = start_count;
    bool saw_char = false;
    uint32_t prev_len = 0u; // 0 if no trailing word, 1..191 if lane 63 of prev chunk was a word char
    const uint32_t hard_cap = BUSTER_WF_TILE_MAX - 2048u;
    const uint32_t limit = max_tokens < hard_cap ? max_tokens : hard_cap;

    while (pos < len && count < limit)
    {
        // Note: eng->src has BUSTER_WF_SRC_PAD (256) zero bytes after len; 0x00 maps to cls=0 (ws=1, special=0).
        const __m512i v = _mm512_loadu_si512((const void*)(src + pos));
        __m512i cls = _mm512_or_si512(_mm512_permutex2var_epi8(lut_lo, v, lut_hi), _mm512_and_si512(v, v_80));

        const uint64_t ws = (uint64_t)_mm512_testn_epi8_mask(cls, cls);
        const uint64_t word = (uint64_t)_mm512_mask_cmple_epu8_mask((__mmask64)~ws, cls, v2);
        const __mmask64 k_hi = _mm512_movepi8_mask(cls);

        uint64_t skip_m = ~UINT64_C(0);
        uint64_t bc_pos = 0u;
        uint64_t bc_prev = 0u;

        if (__builtin_expect(word == ~UINT64_C(0), 0))
        {
            if (prev_len != 0u)
            {
                uint32_t nl = prev_len + 64u;
                if (__builtin_expect(nl >= 192u, 0))
                {
                    pos += 64u;
                    while (pos < len && wf_ident_char_lut[src[pos]] != 0u)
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

        // '/' has bit 7 set in wf_ascii_lut_lo -> ONE vpmovb2m catches #, ", ', \, >=0x80, /*, //, and /!
        if (__builtin_expect(!_kortestz_mask64_u8(k_hi, k_hi), 0))
        {
            goto wf_lex_special;
        }

        // Pure full64 hot path: paired 512-bit ZMM stores (zero 256b/512b TSO retirement bubbles on Zen 5!).
        const uint64_t active = (~ws) & skip_m;
        if (__builtin_expect(active != 0u, 1))
        {
            const uint64_t cword = word & skip_m;
            const uint64_t punct = active & ~cword;
            uint64_t starts = (cword & ~(cword << 1)) | punct;
            uint64_t ends = (cword & ~(cword >> 1)) | punct;

            const __m512i v_next = _mm512_loadu_si512((const void*)(src + pos + 1u));
            const __m512i eq_diff = _mm512_ternarylogic_epi64(_mm512_xor_si512(v_next, v_char_eq), cls, v_20, 0xF2);
            const __m512i dup_diff = _mm512_ternarylogic_epi64(_mm512_xor_si512(v, v_next), cls, v_40, 0xF2);
            const __m512i arrow_diff = _mm512_ternarylogic_epi64(_mm512_xor_si512(v_next, v_char_gt), v, v_char_minus, 0xF6);
            const __m512i any_diff = _mm512_min_epu8(_mm512_min_epu8(eq_diff, dup_diff), arrow_diff);
            const uint64_t m_all_raw = (uint64_t)_mm512_testn_epi8_mask(any_diff, any_diff);
            uint64_t m_all = m_all_raw;
            const __m512i cls_clean = _mm512_andnot_si512(v_40, cls);
            const __m512i merged = _mm512_permutex2var_epi8(v_merge_lo, _mm512_add_epi8(cls, v_next), v_merge_hi);

            if (__builtin_expect((m_all & (m_all << 1)) == 0u, 1))
            {
                cls = _mm512_mask_mov_epi8(cls_clean, (__mmask64)m_all, merged);
                starts &= ~(m_all << 1);
                ends &= ~m_all;
            }
            else
            {
                const uint64_t m_eq = (uint64_t)_mm512_testn_epi8_mask(eq_diff, eq_diff);
                const uint64_t m_dup = (uint64_t)_mm512_testn_epi8_mask(dup_diff, dup_diff);
                const uint64_t m_sh_eq = m_dup & (m_eq >> 1) & (uint64_t)_kor_mask64(
                    _mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('<')), _mm512_cmpeq_epi8_mask(v, v_char_gt));
                m_all &= ~(m_sh_eq | (m_sh_eq << 1));
                if ((m_all & (m_all << 1)) != 0u)
                {
                    uint64_t keep = 0;
                    uint64_t rem_m = m_all;
                    while (rem_m != 0)
                    {
                        const uint32_t bit = (uint32_t)__builtin_ctzll(rem_m);
                        keep |= UINT64_C(1) << bit;
                        rem_m &= ~(UINT64_C(3) << bit);
                    }
                    m_all = keep;
                }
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

            // Paired 512-bit ZMM stores (zero 256b/512b mixed-store TSO retirement bubbles on Zen 5!).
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
            if (__builtin_expect(ntok > 32u, 0))
            {
                _mm512_storeu_si512((void*)(out_data + count + 32u), _mm512_add_epi32(vbase, _mm512_cvtepu8_epi32(_mm512_extracti32x4_epi32(sp_v, 2))));
                if (ntok > 48u)
                {
                    _mm512_storeu_si512((void*)(out_data + count + 48u), _mm512_add_epi32(vbase, _mm512_cvtepu8_epi32(_mm512_extracti32x4_epi32(sp_v, 3))));
                }
            }
            count += ntok;

            // <0.1% boundary-straddling 2/3-char op rewind: bit 63 of m_all_raw ALREADY tested src[pos+63..pos+64] (0 loads!).
            if (__builtin_expect((int64_t)m_all_raw < 0, 0))
            {
                count -= 1u;
                pos = out_data[count];
                prev_len = 0u;
                continue;
            }
        }
        prev_len = (uint32_t)__builtin_clzll(~word);
        pos += 64u;
        continue;

    wf_lex_special:;
        {
            uint64_t next_pos;
            uint32_t post_special = 0u;
            uint32_t lit_off = 0u;
            uint32_t lit_aux = 0u;
            prev_len = 0u;
            const uint64_t hi_mask = (uint64_t)k_hi;
            const uint32_t sp = (uint32_t)__builtin_ctzll(hi_mask);
            const uint64_t cmask = ((UINT64_C(1) << sp) - 1u) & skip_m;
            const uint8_t sc = src[pos + sp];
            if (sc == '/' && src[pos + sp + 1u] == '*')
            {
                const __m512i vslash = _mm512_set1_epi8('/');
                const __m512i vstar = _mm512_set1_epi8('*');
                const uint64_t slash = (uint64_t)_mm512_cmpeq_epi8_mask(v, vslash);
                const uint64_t star = (uint64_t)_mm512_cmpeq_epi8_mask(v, vstar);
                const uint64_t close_m = (sp <= 60u) ? (((star << 1) & slash) & (~UINT64_C(0) << (sp + 3u))) : 0u;
                if (((~ws) & cmask) == 0u)
                {
                    if (close_m != 0u)
                    {
                        const uint64_t endp = pos + (uint64_t)__builtin_ctzll(close_m) + 1u;
                        uint32_t next3;
                        memcpy(&next3, src + endp, 4u);
                        if ((next3 & 0x00ffffffu) == 0x002a2f0au)
                        {
                            bc_pos = endp + 3u;
                            bc_prev = 0u;
                            goto wf_bc_warp;
                        }
                        if ((next3 & 0x0000ffffu) == 0x0000230au)
                        {
                            tile->count = count;
                            pos = wf_handle_directive(eng, endp + 1u);
                            count = tile->count;
                            len = (uint64_t)eng->cur_src_end;
                            if (__builtin_expect(eng->lex_stopped_at_dir || eng->failed, 0)) break;
                            continue;
                        }
                        pos = endp;
                        continue;
                    }
                    bc_pos = (sp == 63u) ? (pos + 65u) : (pos + 64u);
                    bc_prev = (sp < 62u) ? (star >> 63) : 0u;
                    goto wf_bc_warp;
                }
                if (close_m != 0u)
                {
                    next_pos = pos + (uint64_t)__builtin_ctzll(close_m) + 1u;
                }
                else
                {
                    next_pos = (sp == 63u) ? (pos + 65u) : (pos + 64u);
                    post_special = 2u + (uint32_t)((sp < 62u) ? (star >> 63) : 0u);
                }
            }
            else
            {
                if (sc == '#' && ((~ws) & cmask) == 0u)
                {
                    tile->count = count;
                    pos = wf_handle_directive(eng, pos + sp);
                    count = tile->count;
                    len = (uint64_t)eng->cur_src_end;
                    if (__builtin_expect(eng->lex_stopped_at_dir || eng->failed, 0)) break;
                    continue;
                }
                next_pos = 0u;
                if (sc == '/' && src[pos + sp + 1u] == '/' && sp <= 61u)
                {
                    const uint64_t nl_m = (uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('\n')) & (~UINT64_C(0) << (sp + 2u));
                    if (nl_m != 0u)
                    {
                        const uint32_t nl_b = (uint32_t)__builtin_ctzll(nl_m);
                        if (src[pos + nl_b - 1u] != '\\' && !(nl_b >= 2u && src[pos + nl_b - 1u] == '\r' && src[pos + nl_b - 2u] == '\\'))
                        {
                            const uint64_t endp = pos + (uint64_t)nl_b + 1u;
                            if (((~ws) & cmask) == 0u)
                            {
                                pos = endp < len ? endp : len;
                                continue;
                            }
                            next_pos = endp < len ? endp : len;
                        }
                    }
                }
                else if (sc == '"' && sp < 63u)
                {
                    const uint64_t rem_hi = hi_mask & (~UINT64_C(0) << (sp + 1u));
                    if (rem_hi != 0u)
                    {
                        const uint32_t qe = (uint32_t)__builtin_ctzll(rem_hi);
                        if (src[pos + qe] == '"' && pos + qe < len)
                        {
                            lit_off = (uint32_t)(pos + sp);
                            lit_aux = qe - sp + 1u;
                            next_pos = pos + qe + 1u;
                            post_special = 4u;
                        }
                    }
                }
                else if (sc == '\'' && sp + 2u < 64u && pos + sp + 2u < len &&
                         src[pos + sp + 1u] != '\\' && src[pos + sp + 2u] == '\'')
                {
                    lit_off = (uint32_t)(pos + sp);
                    lit_aux = (uint32_t)src[pos + sp + 1u];
                    next_pos = pos + sp + 3u;
                    post_special = 5u;
                }
                if (next_pos == 0u && post_special == 0u)
                {
                    next_pos = pos + sp;
                    post_special = 1u;
                }
            }

            const uint64_t pre_active = (~ws) & cmask;
            if (pre_active != 0u)
            {
                const uint64_t cword = word & cmask;
                const uint64_t punct = pre_active & ~cword;
                uint64_t starts = (cword & ~(cword << 1)) | punct;
                uint64_t ends = (cword & ~(cword >> 1)) | punct;

                // Mask v_next checks to cmask & (cmask >> 1) so bytes inside comments (===, ---, ***) NEVER trigger op-merge!
                const __mmask64 k_cmask = (__mmask64)(cmask & (cmask >> 1));
                const __m512i v_next = _mm512_loadu_si512((const void*)(src + pos + 1u));
                const __m512i eq_diff = _mm512_ternarylogic_epi64(_mm512_xor_si512(v_next, v_char_eq), cls, v_20, 0xF2);
                const __m512i dup_diff = _mm512_ternarylogic_epi64(_mm512_xor_si512(v, v_next), cls, v_40, 0xF2);
                const __m512i arrow_diff = _mm512_ternarylogic_epi64(_mm512_xor_si512(v_next, v_char_gt), v, v_char_minus, 0xF6);
                const __m512i any_diff = _mm512_min_epu8(_mm512_min_epu8(eq_diff, dup_diff), arrow_diff);
                uint64_t m_all = (uint64_t)_mm512_mask_testn_epi8_mask(k_cmask, any_diff, any_diff);
                const __m512i cls_clean = _mm512_andnot_si512(v_40, cls);
                const __m512i merged = _mm512_permutex2var_epi8(v_merge_lo, _mm512_add_epi8(cls, v_next), v_merge_hi);

                if (__builtin_expect((m_all & (m_all << 1)) == 0u, 1))
                {
                    cls = _mm512_mask_mov_epi8(cls_clean, (__mmask64)m_all, merged);
                    starts &= ~(m_all << 1);
                    ends &= ~m_all;
                }
                else
                {
                    const uint64_t m_eq = (uint64_t)_mm512_mask_testn_epi8_mask(k_cmask, eq_diff, eq_diff);
                    const uint64_t m_dup = (uint64_t)_mm512_mask_testn_epi8_mask(k_cmask, dup_diff, dup_diff);
                    const uint64_t m_sh_eq = m_dup & (m_eq >> 1) & (uint64_t)_kor_mask64(
                        _mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8('<')), _mm512_cmpeq_epi8_mask(v, v_char_gt));
                    m_all &= ~(m_sh_eq | (m_sh_eq << 1));
                    if ((m_all & (m_all << 1)) != 0u)
                    {
                        uint64_t keep = 0;
                        uint64_t rem_m = m_all;
                        while (rem_m != 0)
                        {
                            const uint32_t bit = (uint32_t)__builtin_ctzll(rem_m);
                            keep |= UINT64_C(1) << bit;
                            rem_m &= ~(UINT64_C(3) << bit);
                        }
                        m_all = keep;
                    }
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
                if (__builtin_expect(ntok > 32u, 0))
                {
                    _mm512_storeu_si512((void*)(out_data + count + 32u), _mm512_add_epi32(vbase, _mm512_cvtepu8_epi32(_mm512_extracti32x4_epi32(sp_v, 2))));
                    if (ntok > 48u)
                    {
                        _mm512_storeu_si512((void*)(out_data + count + 48u), _mm512_add_epi32(vbase, _mm512_cvtepu8_epi32(_mm512_extracti32x4_epi32(sp_v, 3))));
                    }
                }
                count += ntok;
            }

            pos = next_pos;
            if (__builtin_expect(post_special != 0u, 0))
            {
                if (post_special == 2u || post_special == 3u)
                {
                    bc_pos = pos;
                    bc_prev = (uint64_t)(post_special - 2u);
                wf_bc_warp:;
                    // Adaptive zero-over-read comment warp: chunk-0 handles short comments directly,
                    // escalating to a 256B/iter 4x-unrolled slash-only AVX-512 scan on multi-chunk comments!
                    const __m512i vslash = _mm512_set1_epi8('/');
                    const __m512i vstar = _mm512_set1_epi8('*');
                    uint64_t bc_end = len;
                    while (bc_pos < len)
                    {
                        const __m512i v0 = _mm512_loadu_si512((const void*)(src + bc_pos));
                        const uint64_t s0 = (uint64_t)_mm512_cmpeq_epi8_mask(v0, vstar);
                        const uint64_t sl0 = (uint64_t)_mm512_cmpeq_epi8_mask(v0, vslash);
                        uint64_t close0 = ((s0 << 1) | bc_prev) & sl0;
                        if (close0 == 0u)
                        {
                            bc_pos += 64u;
                            while (bc_pos + 256u <= len)
                            {
                                const __mmask64 k0 = _mm512_cmpeq_epi8_mask(_mm512_loadu_si512((const void*)(src + bc_pos)), vslash);
                                const __mmask64 k1 = _mm512_cmpeq_epi8_mask(_mm512_loadu_si512((const void*)(src + bc_pos + 64u)), vslash);
                                const __mmask64 k2 = _mm512_cmpeq_epi8_mask(_mm512_loadu_si512((const void*)(src + bc_pos + 128u)), vslash);
                                const __mmask64 k3 = _mm512_cmpeq_epi8_mask(_mm512_loadu_si512((const void*)(src + bc_pos + 192u)), vslash);
                                const __mmask64 any = _kor_mask64(_kor_mask64(k0, k1), _kor_mask64(k2, k3));
                                if (!_kortestz_mask64_u8(any, any))
                                {
                                    if (!_kortestz_mask64_u8(k0, k0)) goto wf_bc_slash_hit;
                                    if (!_kortestz_mask64_u8(k1, k1)) { bc_pos += 64u; goto wf_bc_slash_hit; }
                                    if (!_kortestz_mask64_u8(k2, k2)) { bc_pos += 128u; goto wf_bc_slash_hit; }
                                    bc_pos += 192u;
                                    goto wf_bc_slash_hit;
                                }
                                bc_pos += 256u;
                            }
                            while (bc_pos < len)
                            {
                                const __mmask64 ks = _mm512_cmpeq_epi8_mask(_mm512_loadu_si512((const void*)(src + bc_pos)), vslash);
                                if (!_kortestz_mask64_u8(ks, ks)) break;
                                bc_pos += 64u;
                            }
                        wf_bc_slash_hit:
                            bc_prev = (uint64_t)(src[bc_pos - 1u] == '*');
                            continue;
                        }
                        bool resumed = false;
                        for (;;)
                        {
                            const uint32_t b = (uint32_t)__builtin_ctzll(close0);
                            const uint64_t endp = bc_pos + (uint64_t)b + 1u;
                            uint32_t next3;
                            memcpy(&next3, src + endp, 4u);
                            if ((next3 & 0x00ffffffu) == 0x002a2f0au)
                            {
                                if (__builtin_expect(b <= 58u, 1))
                                {
                                    close0 &= ~UINT64_C(0) << (b + 5u);
                                    if (__builtin_expect(close0 != 0u, 0)) continue;
                                    bc_prev = s0 >> 63;
                                    bc_pos += 64u;
                                }
                                else
                                {
                                    bc_prev = (b == 59u) ? (s0 >> 63) : 0u;
                                    bc_pos = (b <= 60u) ? (bc_pos + 64u) : (endp + 3u);
                                }
                                resumed = true;
                                break;
                            }
                            if ((next3 & 0x0000ffffu) == 0x0000230au)
                            {
                                tile->count = count;
                                pos = wf_handle_directive(eng, endp + 1u);
                                count = tile->count;
                                len = (uint64_t)eng->cur_src_end;
                                if (__builtin_expect(eng->lex_stopped_at_dir || eng->failed, 0)) goto wf_lex_done;
                                goto wf_lex_continue;
                            }
                            if ((next3 & 0xffu) == '\n')
                            {
                                uint64_t sp2 = endp + 1u;
                                while (sp2 < len && (src[sp2] == ' ' || src[sp2] == '\t')) sp2 += 1u;
                                if (sp2 + 1u < len && src[sp2] == '/' && src[sp2 + 1u] == '*')
                                {
                                    bc_pos = sp2 + 2u;
                                    bc_prev = 0u;
                                    resumed = true;
                                    break;
                                }
                            }
                            bc_end = endp < len ? endp : len;
                            break;
                        }
                        if (!resumed) break;
                    }
                    pos = bc_end;
                    continue;
                }
                else if (post_special == 1u)
                {
                    if (pos < len && count < limit)
                    {
                        if (__builtin_expect(src[pos] == '\'', 0)) saw_char = true;
                        tile->count = count;
                        pos = wf_consume_special_rare(eng, pos);
                        count = tile->count;
                        len = (uint64_t)eng->cur_src_end;
                        if (__builtin_expect(eng->lex_stopped_at_dir || eng->failed, 0)) break;
                    }
                }
                else if (post_special == 4u)
                {
                    count = wf_strip_lit_prefix(src, out_kind, out_len, out_data, count, lit_off);
                    out_kind[count] = WF_TOK_STR;
                    out_len[count] = (uint8_t)lit_aux;
                    out_data[count] = lit_off;
                    count += 1u;
                }
                else
                {
                    count = wf_strip_lit_prefix(src, out_kind, out_len, out_data, count, lit_off);
                    out_kind[count] = WF_TOK_CHAR;
                    out_len[count] = 3u;
                    out_data[count] = lit_aux;
                    count += 1u;
                    saw_char = true;
                }
            }
        wf_lex_continue:;
        }
    }

wf_lex_done:;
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
                if (lk != WF_TOK_INT && lk != WF_TOK_DOT && lk != WF_TOK_PLUS && lk != WF_TOK_MINUS) break;
                count -= 1u;
                pos = out_data[count];
                rw += 1u;
            }
        }
    }

    eng->lex_pos = pos < len ? pos : len;
    tile->count = count;
    tile->saw_char = saw_char;
    memset(out_kind + count, 0, BUSTER_WF_TILE_PAD);
    eng->stats.total_tokens += (count - start_count);
    return count;
}

#endif

