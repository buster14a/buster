// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The declarations of system headers that wait for their names, in a process that compiles one file.
//
// A unit names few of the declarations that its headers hold: 88 of the 5,173 functions that <immintrin.h> gives radbin, 139 of the
// 2,205 prototypes of its other system headers. So the tokens of a header are split into declarations right behind the lexer, before one
// of their names is interned (wf_hx_stretch). A prototype, an inline function, a typedef or an `extern` object leaves the stream there. A
// note in the table of waiting #defines (intern.c) says which name it declares, and an item where its text stands. The first use of the
// name asks for an identifier that isn't there yet, which finds the note (wf_hx_claim_cold). Before a tile is lowered, the declarations
// that were named are read from their text, with those that they name in turn, and join the tile where the header had them (wf_hx_fill_cold).
// So the lowering sees the tokens that it always saw, less the declarations whose names occur nowhere.
//
// What the reading of a header would have refused has to be refused still:
// - A declaration waits only in a form that surely compiles. The tokens in front of its name are read strictly (wf_hx_head). Those behind
//   it, which nothing reads until the name is used, have to pass the check of neighbours (lower_token_pairs.c), as in wf_structure_tile.
// - Its type's name has to be a typedef where the declaration stands. The first use of each such name puts a token into the stream that
//   checks this when the lowering comes to it.
// - A unit that fails is compiled again with every declaration, so its messages are those that it always had.
//
// Macros can change behind a declaration. A name that was no macro there and is one when the text is read is known by the macro's number,
// which is higher than the item's. A macro that a waiting declaration uses, like __THROW, is expanded once to see that it stands for
// attributes or for one token (wf_hx_class_cold). If one of the names in it is defined or undefined later, the unit is compiled again.
//
// A place in the stream is a token of the kind of `#pragma pack`, which can stand between any two declarations. BUSTER_WF_HX_* are its codes.
#pragma once

#include <buster/compiler/engine.h>


static const WfHxWord wf_hx_words[512u] __attribute__((aligned(64))) = {
    [8] = { UINT64_C(0x676e6f6c), UINT64_C(0x676e6f6c) }, // long
    [9] = { UINT64_C(0x746375727473), UINT64_C(0x746375727473) }, // struct
    [10] = { UINT64_C(0x74736e6f635f5f), UINT64_C(0x74736e6f635f5f) }, // __const
    [20] = { UINT64_C(0x69746c6975625f5f), UINT64_C(0x323370617773625f) }, // __builtin_bswap32
    [21] = { UINT64_C(0x656c62756f64), UINT64_C(0x656c62756f64) }, // double
    [38] = { UINT64_C(0x64656e6769735f5f), UINT64_C(0x64656e6769735f5f) }, // __signed
    [44] = { UINT64_C(0x726f66), UINT64_C(0x726f66) }, // for
    [51] = { UINT64_C(0x6e7275746572), UINT64_C(0x6e7275746572) }, // return
    [76] = { UINT64_C(0x5f74736e6f635f5f), UINT64_C(0x5f5f74736e6f635f) }, // __const__
    [77] = { UINT64_C(0x636974617473), UINT64_C(0x636974617473) }, // static
    [78] = { UINT64_C(0x6b61657262), UINT64_C(0x6b61657262) }, // break
    [80] = { UINT64_C(0x69746c6975625f5f), UINT64_C(0x666e695f6e69746c) }, // __builtin_inf
    [86] = { UINT64_C(0x63696d6f74615f5f), UINT64_C(0x68637465665f6464) }, // __atomic_add_fetch
    [88] = { UINT64_C(0x656e696c6e695f5f), UINT64_C(0x5f5f656e696c6e69) }, // __inline__
    [89] = { UINT64_C(0x66656465707974), UINT64_C(0x66656465707974) }, // typedef
    [92] = { UINT64_C(0x69746c6975625f5f), UINT64_C(0x7a6c635f6e69746c) }, // __builtin_clz
    [93] = { UINT64_C(0x69746c6975625f5f), UINT64_C(0x6c6c7a6c635f6e69) }, // __builtin_clzll
    [107] = { UINT64_C(0x69746c6975625f5f), UINT64_C(0x363170617773625f) }, // __builtin_bswap16
    [112] = { UINT64_C(0x736e657478655f5f), UINT64_C(0x5f5f6e6f69736e65) }, // __extension__
    [114] = { UINT64_C(0x69746c6975625f5f), UINT64_C(0x646e655f61765f6e) }, // __builtin_va_end
    [115] = { UINT64_C(0x63696d6f74615f5f), UINT64_C(0x6e5f65726f74735f) }, // __atomic_store_n
    [116] = { UINT64_C(0x69746c6975625f5f), UINT64_C(0x7463657078655f6e) }, // __builtin_expect
    [123] = { UINT64_C(0x666f657079745f5f), UINT64_C(0x5f5f666f65707974) }, // __typeof__
    [128] = { UINT64_C(0x6d756e65), UINT64_C(0x6d756e65) }, // enum
    [135] = { UINT64_C(0x69746c6975625f5f), UINT64_C(0x79706f635f61765f) }, // __builtin_va_copy
    [143] = { UINT64_C(0x656e696c6e69), UINT64_C(0x656e696c6e69) }, // inline
    [144] = { UINT64_C(0x72757465726f4e5f), UINT64_C(0x6e72757465726f4e) }, // _Noreturn
    [147] = { UINT64_C(0x69746c6975625f5f), UINT64_C(0x74726174735f6176) }, // __builtin_va_start
    [150] = { UINT64_C(0x656e696c6e695f5f), UINT64_C(0x656e696c6e695f5f) }, // __inline
    [153] = { UINT64_C(0x63696d6f74615f5f), UINT64_C(0x68637465665f6275) }, // __atomic_sub_fetch
    [154] = { UINT64_C(0x78656c706d6f435f), UINT64_C(0x78656c706d6f435f) }, // _Complex
    [159] = { UINT64_C(0x666f657079745f5f), UINT64_C(0x666f657079745f5f) }, // __typeof
    [160] = { UINT64_C(0x666f657a6973), UINT64_C(0x666f657a6973) }, // sizeof
    [177] = { UINT64_C(0x63696d6f74615f5f), UINT64_C(0x6e5f65676e616863) }, // __atomic_exchange_n
    [179] = { UINT64_C(0x7265747369676572), UINT64_C(0x7265747369676572) }, // register
    [195] = { UINT64_C(0x69746c6975625f5f), UINT64_C(0x66666e695f6e6974) }, // __builtin_inff
    [196] = { UINT64_C(0x6e6f696e75), UINT64_C(0x6e6f696e75) }, // union
    [206] = { UINT64_C(0x69746c6975625f5f), UINT64_C(0x6c61765f65677568) }, // __builtin_huge_val
    [226] = { UINT64_C(0x69746c6975625f5f), UINT64_C(0x666e616e5f6e6974) }, // __builtin_nanf
    [227] = { UINT64_C(0x63696d6f74615f5f), UINT64_C(0x726f785f68637465) }, // __atomic_fetch_xor
    [234] = { UINT64_C(0x69746c6975625f5f), UINT64_C(0x726f6f6c665f6e69) }, // __builtin_floor
    [238] = { UINT64_C(0x63696d6f74615f5f), UINT64_C(0x726f5f6863746566) }, // __atomic_fetch_or
    [239] = { UINT64_C(0x65756e69746e6f63), UINT64_C(0x65756e69746e6f63) }, // continue
    [241] = { UINT64_C(0x74736e6f63), UINT64_C(0x74736e6f63) }, // const
    [245] = { UINT64_C(0x6c6f6f425f), UINT64_C(0x6c6f6f425f) }, // _Bool
    [248] = { UINT64_C(0x65736c65), UINT64_C(0x65736c65) }, // else
    [255] = { UINT64_C(0x6f746f67), UINT64_C(0x6f746f67) }, // goto
    [256] = { UINT64_C(0x686374697773), UINT64_C(0x686374697773) }, // switch
    [263] = { UINT64_C(0x65736163), UINT64_C(0x65736163) }, // case
    [265] = { UINT64_C(0x63696d6f74615f5f), UINT64_C(0x6e5f64616f6c5f63) }, // __atomic_load_n
    [279] = { UINT64_C(0x6f64), UINT64_C(0x6f64) }, // do
    [280] = { UINT64_C(0x63696d6f74615f5f), UINT64_C(0x6e5f65676e616863) }, // __atomic_compare_exchange_n
    [283] = { UINT64_C(0x69746c6975625f5f), UINT64_C(0x7a74635f6e69746c) }, // __builtin_ctz
    [284] = { UINT64_C(0x64656e6769736e75), UINT64_C(0x64656e6769736e75) }, // unsigned
    [303] = { UINT64_C(0x383231746e695f5f), UINT64_C(0x383231746e695f5f) }, // __int128
    [304] = { UINT64_C(0x666f6e67696c415f), UINT64_C(0x666f6e67696c415f) }, // _Alignof
    [317] = { UINT64_C(0x6f747561), UINT64_C(0x6f747561) }, // auto
    [319] = { UINT64_C(0x73616e67696c415f), UINT64_C(0x73616e67696c415f) }, // _Alignas
    [322] = { UINT64_C(0x6669), UINT64_C(0x6669) }, // if
    [329] = { UINT64_C(0x74616f6c66), UINT64_C(0x74616f6c66) }, // float
    [332] = { UINT64_C(0x6974616c6f765f5f), UINT64_C(0x656c6974616c6f76) }, // __volatile
    [341] = { UINT64_C(0x69746c6975625f5f), UINT64_C(0x343670617773625f) }, // __builtin_bswap64
    [355] = { UINT64_C(0x6269727474615f5f), UINT64_C(0x5f5f657475626972) }, // __attribute__
    [361] = { UINT64_C(0x6461657268745f5f), UINT64_C(0x6461657268745f5f) }, // __thread
    [369] = { UINT64_C(0x63696d6f74615f5f), UINT64_C(0x6275735f68637465) }, // __atomic_fetch_sub
    [370] = { UINT64_C(0x5f6461657268545f), UINT64_C(0x6c61636f6c5f6461) }, // _Thread_local
    [387] = { UINT64_C(0x5f5f6d73615f5f), UINT64_C(0x5f5f6d73615f5f) }, // __asm__
    [388] = { UINT64_C(0x69746c6975625f5f), UINT64_C(0x666f74657366666f) }, // __builtin_offsetof
    [393] = { UINT64_C(0x64656e676973), UINT64_C(0x64656e676973) }, // signed
    [404] = { UINT64_C(0x735f636e79735f5f), UINT64_C(0x657a696e6f726863) }, // __sync_synchronize
    [409] = { UINT64_C(0x6f6e67696c615f5f), UINT64_C(0x5f5f666f6e67696c) }, // __alignof__
    [419] = { UINT64_C(0x64696f76), UINT64_C(0x64696f76) }, // void
    [428] = { UINT64_C(0x5f6369746174535f), UINT64_C(0x7472657373615f63) }, // _Static_assert
    [430] = { UINT64_C(0x656c696877), UINT64_C(0x656c696877) }, // while
    [431] = { UINT64_C(0x746c7561666564), UINT64_C(0x746c7561666564) }, // default
    [437] = { UINT64_C(0x69746c6975625f5f), UINT64_C(0x6c6c7a74635f6e69) }, // __builtin_ctzll
    [447] = { UINT64_C(0x6d73615f5f), UINT64_C(0x6d73615f5f) }, // __asm
    [455] = { UINT64_C(0x69746c6975625f5f), UINT64_C(0x6772615f61765f6e) }, // __builtin_va_arg
    [459] = { UINT64_C(0x69746c6975625f5f), UINT64_C(0x6c6965635f6e6974) }, // __builtin_ceil
    [460] = { UINT64_C(0x746e69), UINT64_C(0x746e69) }, // int
    [465] = { UINT64_C(0x64656e6769735f5f), UINT64_C(0x5f5f64656e676973) }, // __signed__
    [466] = { UINT64_C(0x636972656e65475f), UINT64_C(0x636972656e65475f) }, // _Generic
    [474] = { UINT64_C(0x6974616c6f765f5f), UINT64_C(0x5f5f656c6974616c) }, // __volatile__
    [477] = { UINT64_C(0x6972747365725f5f), UINT64_C(0x7463697274736572) }, // __restrict
    [478] = { UINT64_C(0x72616863), UINT64_C(0x72616863) }, // char
    [484] = { UINT64_C(0x63696d6f74615f5f), UINT64_C(0x646e615f68637465) }, // __atomic_fetch_and
    [487] = { UINT64_C(0x6e7265747865), UINT64_C(0x6e7265747865) }, // extern
    [498] = { UINT64_C(0x6269727474615f5f), UINT64_C(0x6574756269727474) }, // __attribute
    [499] = { UINT64_C(0x74726f6873), UINT64_C(0x74726f6873) }, // short
    [501] = { UINT64_C(0x63696d6f74615f5f), UINT64_C(0x6464615f68637465) }, // __atomic_fetch_add
    [505] = { UINT64_C(0x6972747365725f5f), UINT64_C(0x5f5f746369727473) }, // __restrict__
    [507] = { UINT64_C(0x7463697274736572), UINT64_C(0x7463697274736572) }, // restrict
    [508] = { UINT64_C(0x656c6974616c6f76), UINT64_C(0x656c6974616c6f76) }, // volatile
};

static const uint8_t wf_hx_word_len[512u] __attribute__((aligned(64))) = {
    [8] = 4u, [9] = 6u, [10] = 7u, [20] = 17u, [21] = 6u, [38] = 8u, [44] = 3u, [51] = 6u, [76] = 9u, [77] = 6u, [78] = 5u, [80] = 13u,
    [86] = 18u, [88] = 10u, [89] = 7u, [92] = 13u, [93] = 15u, [107] = 17u, [112] = 13u, [114] = 16u, [115] = 16u, [116] = 16u, [123] = 10u,
    [128] = 4u, [135] = 17u, [143] = 6u, [144] = 9u, [147] = 18u, [150] = 8u, [153] = 18u, [154] = 8u, [159] = 8u, [160] = 6u, [177] = 19u,
    [179] = 8u, [195] = 14u, [196] = 5u, [206] = 18u, [226] = 14u, [227] = 18u, [234] = 15u, [238] = 17u, [239] = 8u, [241] = 5u, [245] = 5u,
    [248] = 4u, [255] = 4u, [256] = 6u, [263] = 4u, [265] = 15u, [279] = 2u, [280] = 27u, [283] = 13u, [284] = 8u, [303] = 8u, [304] = 8u,
    [317] = 4u, [319] = 8u, [322] = 2u, [329] = 5u, [332] = 10u, [341] = 17u, [355] = 13u, [361] = 8u, [369] = 18u, [370] = 13u, [387] = 7u,
    [388] = 18u, [393] = 6u, [404] = 18u, [409] = 11u, [419] = 4u, [428] = 14u, [430] = 5u, [431] = 7u, [437] = 15u, [447] = 5u, [455] = 16u,
    [459] = 14u, [460] = 3u, [465] = 10u, [466] = 8u, [474] = 12u, [477] = 10u, [478] = 4u, [484] = 18u, [487] = 6u, [498] = 11u, [499] = 5u,
    [501] = 18u, [505] = 12u, [507] = 8u, [508] = 8u,
};

static const uint8_t wf_hx_word_kind[512u] __attribute__((aligned(64))) = {
    [8] = WF_TOK_KW_LONG, [9] = WF_TOK_KW_STRUCT, [10] = WF_TOK_KW_CONST, [20] = WF_TOK_KW_BUILTIN_BSWAP32, [21] = WF_TOK_KW_DOUBLE,
    [38] = WF_TOK_KW_SIGNED, [44] = WF_TOK_KW_FOR, [51] = WF_TOK_KW_RETURN, [76] = WF_TOK_KW_CONST, [77] = WF_TOK_KW_STATIC,
    [78] = WF_TOK_KW_BREAK, [80] = WF_TOK_KW_BUILTIN_INF, [86] = WF_TOK_KW_ATOMIC_ADD_FETCH, [88] = WF_TOK_KW_INLINE, [89] = WF_TOK_KW_TYPEDEF,
    [92] = WF_TOK_KW_BUILTIN_CLZ, [93] = WF_TOK_KW_BUILTIN_CLZLL, [107] = WF_TOK_KW_BUILTIN_BSWAP16, [112] = WF_TOK_KW_EXTENSION,
    [114] = WF_TOK_KW_BUILTIN_VA_END, [115] = WF_TOK_KW_ATOMIC_STORE_N, [116] = WF_TOK_KW_BUILTIN_EXPECT, [123] = WF_TOK_KW_TYPEOF,
    [128] = WF_TOK_KW_ENUM, [135] = WF_TOK_KW_BUILTIN_VA_COPY, [143] = WF_TOK_KW_INLINE, [144] = WF_TOK_KW_NORETURN,
    [147] = WF_TOK_KW_BUILTIN_VA_START, [150] = WF_TOK_KW_INLINE, [153] = WF_TOK_KW_ATOMIC_SUB_FETCH, [154] = WF_TOK_KW_COMPLEX,
    [159] = WF_TOK_KW_TYPEOF, [160] = WF_TOK_KW_SIZEOF, [177] = WF_TOK_KW_ATOMIC_EXCHANGE_N, [179] = WF_TOK_KW_REGISTER,
    [195] = WF_TOK_KW_BUILTIN_INFF, [196] = WF_TOK_KW_UNION, [206] = WF_TOK_KW_BUILTIN_INF, [226] = WF_TOK_KW_BUILTIN_NANF,
    [227] = WF_TOK_KW_ATOMIC_FETCH_XOR, [234] = WF_TOK_KW_BUILTIN_FLOOR, [238] = WF_TOK_KW_ATOMIC_FETCH_OR, [239] = WF_TOK_KW_CONTINUE,
    [241] = WF_TOK_KW_CONST, [245] = WF_TOK_KW_BOOL, [248] = WF_TOK_KW_ELSE, [255] = WF_TOK_KW_GOTO, [256] = WF_TOK_KW_SWITCH,
    [263] = WF_TOK_KW_CASE, [265] = WF_TOK_KW_ATOMIC_LOAD_N, [279] = WF_TOK_KW_DO, [280] = WF_TOK_KW_ATOMIC_CMPXCHG_N,
    [283] = WF_TOK_KW_BUILTIN_CTZ, [284] = WF_TOK_KW_UNSIGNED, [303] = WF_TOK_KW_INT128, [304] = WF_TOK_KW_ALIGNOF, [317] = WF_TOK_KW_AUTO,
    [319] = WF_TOK_KW_ALIGNAS, [322] = WF_TOK_KW_IF, [329] = WF_TOK_KW_FLOAT, [332] = WF_TOK_KW_VOLATILE, [341] = WF_TOK_KW_BUILTIN_BSWAP64,
    [355] = WF_TOK_KW_ATTRIBUTE, [361] = WF_TOK_KW_THREAD_LOCAL, [369] = WF_TOK_KW_ATOMIC_FETCH_SUB, [370] = WF_TOK_KW_THREAD_LOCAL,
    [387] = WF_TOK_KW_ASM, [388] = WF_TOK_KW_BUILTIN_OFFSETOF, [393] = WF_TOK_KW_SIGNED, [404] = WF_TOK_KW_SYNC_SYNCHRONIZE,
    [409] = WF_TOK_KW_ALIGNOF, [419] = WF_TOK_KW_VOID, [428] = WF_TOK_KW_STATIC_ASSERT, [430] = WF_TOK_KW_WHILE, [431] = WF_TOK_KW_DEFAULT,
    [437] = WF_TOK_KW_BUILTIN_CTZLL, [447] = WF_TOK_KW_ASM, [455] = WF_TOK_KW_BUILTIN_VA_ARG, [459] = WF_TOK_KW_BUILTIN_CEIL,
    [460] = WF_TOK_KW_INT, [465] = WF_TOK_KW_SIGNED, [466] = WF_TOK_KW_GENERIC, [474] = WF_TOK_KW_VOLATILE, [477] = WF_TOK_KW_RESTRICT,
    [478] = WF_TOK_KW_CHAR, [484] = WF_TOK_KW_ATOMIC_FETCH_AND, [487] = WF_TOK_KW_EXTERN, [498] = WF_TOK_KW_ATTRIBUTE, [499] = WF_TOK_KW_SHORT,
    [501] = WF_TOK_KW_ATOMIC_FETCH_ADD, [505] = WF_TOK_KW_RESTRICT, [507] = WF_TOK_KW_RESTRICT, [508] = WF_TOK_KW_VOLATILE,
};

static bool wf_hx_debug;

// Names that mean more than the token table says, or that the reader refuses. A declaration with one of them doesn't wait.
static const char* const wf_hx_stop_words[] = {
    "asm", "typeof", "_Atomic", "__auto_type", "_BitInt", "_Float16", "_Float128", "__float128", "_Decimal32", "_Decimal64", "_Decimal128",
    "__complex__", "__complex", "__real__", "__real", "__imag__", "__imag", "_Pragma", "__builtin_signbit", "__builtin_signbitf", "__builtin_signbitl",
};

BUSTER_WF_WARM_FE
static void wf_hx_filter_all_cold(WfEngine* eng)
{
    WfHx* const hx = eng->hx;
    if (eng->pp_baked_lazy)
    {
        wf_materialize_baked_pp_cold(eng);
    }
    for (uint32_t mid = 1u; mid <= eng->macro_count; mid += 1u)
    {
        const uint32_t id = eng->macro_ident_id[mid];
        wf_hx_filter_add(hx, wf_ident_ptr(eng, id), eng->ident_str_len[id]);
    }
    for (uint32_t number = 1u; number <= eng->late_count; number += 1u)
    {
        const WfLateDef* const def = &eng->late_defs[number];
        if (def->len != 0u && (def->len & BUSTER_WF_HX_NOTE) == 0u)
        {
            wf_hx_filter_add(hx, eng->src + def->name, def->len);
        }
    }
    for (uint32_t i = 0u; i < sizeof(wf_hx_stop_words) / sizeof(wf_hx_stop_words[0]); i += 1u)
    {
        uint8_t word[32] = { 0 };
        const uint32_t len = (uint32_t)strlen(wf_hx_stop_words[i]);
        memcpy(word, wf_hx_stop_words[i], len);
        wf_hx_filter_add(hx, word, len);
    }
    hx->filtered = true;
}

// Writes the kinds of the names among the tokens at DATA and LENS that NAMES has the bits of. Returns those that may be macros.
static inline __attribute__((always_inline)) uint64_t wf_hx_names(const WfHx* restrict hx, const uint8_t* restrict src, const uint32_t* restrict data,
                                                                 const uint8_t* restrict lens, uint64_t names, uint8_t* restrict kinds)
{
    uint64_t maybe = 0u;
    while (names != 0u)
    {
        const uint32_t t = (uint32_t)_tzcnt_u64(names);
        names &= names - 1u;
        const uint32_t len = lens[t];
        const WfHxKey key = wf_hx_key(src + data[t], len);
        const uint32_t slot = (uint32_t)(key.hash >> 55);
        const WfHxWord* const word = &wf_hx_words[slot];
        const bool same = (word->first == key.word.first) & (word->last == key.word.last) & (wf_hx_word_len[slot] == len);
        const uint64_t bits = hx->filter[(key.hash >> 44) & (BUSTER_WF_HX_FILTER_WORDS - 1u)];
        kinds[t] = same ? wf_hx_word_kind[slot] : (uint8_t)WF_TOK_IDENT;
        maybe |= ((bits >> ((key.hash >> 38) & 63u)) & (bits >> ((key.hash >> 32) & 63u)) & 1u) << t;
    }
    return maybe;
}

// ---------------------------------------------------------------------------
// Macros
// ---------------------------------------------------------------------------

// Collects the identifiers that macro MID has or stands for, itself among them: when one of them changes, so may what it means. Returns their
// number, or 0 when that isn't known.
BUSTER_WF_WARM_FE
static uint32_t wf_hx_depends_cold(WfEngine* eng, uint32_t mid, uint32_t* ids)
{
    uint32_t left[BUSTER_WF_HX_DEPENDS];
    uint32_t n = 1u;
    uint32_t count = 1u;
    bool ok = true;
    left[0] = mid;
    ids[0] = eng->macros[mid].ident_id;
    while (ok && n != 0u)
    {
        n -= 1u;
        const WfMacro* const m = &eng->macros[left[n]];
        ok = m->mac_kind != WF_MAC_LAZY && m->mac_kind != WF_MAC_DYNAMIC && m->mac_kind != WF_MAC_NONE && (m->flags & BUSTER_WF_MAC_HAS_PASTE) == 0u;
        const bool single = m->mac_kind == WF_MAC_SINGLE;
        const uint32_t tokens = single ? 1u : (m->mac_kind == WF_MAC_EMPTY ? 0u : m->tok_count);
        for (uint32_t i = 0u; i < tokens && ok; i += 1u)
        {
            const uint8_t kind = single ? m->single_kind : eng->pp_tok_kind[m->tok_start + i];
            const uint32_t data = single ? m->single_data : eng->pp_tok_data[m->tok_start + i];
            bool name = kind == WF_TOK_IDENT || kind == WF_TOK_MACRO_IDENT;
            ok = kind < 128u || name || kind == WF_TOK_PP_PARAM;
            for (uint32_t k = 0u; k < count && name; k += 1u)
            {
                name = ids[k] != data;
            }
            if (name && ok)
            {
                const uint32_t inner = ((eng->is_macro_bits[data >> 6] >> (data & 63u)) & 1u) != 0u ? wf_mid_of(eng, data) : 0u;
                ok = count < BUSTER_WF_HX_DEPENDS;
                if (ok)
                {
                    ids[count] = data;
                    count += 1u;
                    left[n] = inner;
                    n += inner != 0u ? 1u : 0u;
                }
            }
        }
    }
    return ok ? count : 0u;
}

// Whether the N tokens are attributes that only advise, and nothing else. ARGUMENT is an identifier that stands for a macro's argument, which
// has to be inside of their parentheses.
BUSTER_WF_WARM_FE
static bool wf_hx_only_attributes_cold(const WfEngine* eng, const WfPpTok* toks, uint32_t n, uint32_t argument)
{
    bool ok = true;
    uint32_t depth = 0u;
    for (uint32_t i = 0u; i < n && ok; i += 1u)
    {
        const uint8_t kind = toks[i].kind;
        if (depth == 0u)
        {
            ok = kind == WF_TOK_KW_ATTRIBUTE && i + 2u < n && toks[i + 1u].kind == WF_TOK_LPAREN && toks[i + 2u].kind == WF_TOK_LPAREN;
            depth = 2u;
            i += 2u;
        }
        else if (kind == WF_TOK_LPAREN)
        {
            depth += 1u;
        }
        else if (kind == WF_TOK_RPAREN)
        {
            depth -= 1u;
        }
        else if (kind == WF_TOK_IDENT)
        {
            const uint32_t id = toks[i].data;
            const uint32_t acts = id == argument ? (uint32_t)WF_ATTR_NONE : wf_attr_kind(wf_ident_ptr(eng, id), eng->ident_str_len[id]);
            ok = acts == WF_ATTR_NONE || acts == WF_ATTR_ALWAYS_INLINE || acts == WF_ATTR_NORETURN;
        }
        else
        {
            ok = kind == WF_TOK_COMMA || kind == WF_TOK_INT || kind == WF_TOK_STR || kind == WF_TOK_KW_CONST;
        }
    }
    return ok && depth == 0u;
}

// What NAME, which may be a macro, means for a declaration that has it.
BUSTER_WF_WARM_FE __attribute__((noinline))
static const WfHxClass* wf_hx_class_cold(WfEngine* eng, const uint8_t* name, uint32_t len, const WfHxKey* key)
{
    WfHx* const hx = eng->hx;
    WfHxClass c = { .word = key->word, .len = len, .at = (uint32_t)(name - eng->src), .kind = WF_HX_NAME };
    for (uint32_t i = 0u; i < sizeof(wf_hx_stop_words) / sizeof(wf_hx_stop_words[0]); i += 1u)
    {
        c.kind = strlen(wf_hx_stop_words[i]) == len && memcmp(wf_hx_stop_words[i], name, len) == 0 ? WF_HX_STOP : c.kind;
    }
    uint32_t hash = 0u;
    const uint32_t id = c.kind == WF_HX_NAME ? wf_lookup_ident_claim_src(eng, name, len, &hash) : 0u;
    const uint32_t mid = id != 0u && ((eng->is_macro_bits[id >> 6] >> (id & 63u)) & 1u) != 0u ? wf_mid_of(eng, id) : 0u;
    if (mid != 0u)
    {
        c.kind = WF_HX_STOP;
        if (eng->macros[mid].mac_kind != WF_MAC_DYNAMIC && !eng->failed)
        {
            if (eng->macros[mid].mac_kind == WF_MAC_LAZY)
            {
                wf_pp_parse_macro_body_cold(eng, mid, false);
            }
            const WfMacro* const m = &eng->macros[mid];
            const bool call = m->mac_kind == WF_MAC_FUNC;
            c.call = call;
            const uint32_t args = call ? m->param_count : 0u;
            WfPpTok in[24];
            WfPpTok out[96];
            if (args <= 8u && !eng->failed)
            {
                if (hx->stand_in == 0u)
                {
                    hx->stand_in = wf_intern_one(eng, (const uint8_t*)" ", 1u, NULL); // no name of C
                }
                uint32_t n = 0u;
                in[n++] = (WfPpTok){ .kind = WF_TOK_MACRO_IDENT, .data = id };
                if (call)
                {
                    in[n++] = (WfPpTok){ .kind = WF_TOK_LPAREN, .len = 1u };
                    for (uint32_t a = 0u; a < args; a += 1u)
                    {
                        in[n] = (WfPpTok){ .kind = WF_TOK_COMMA, .len = 1u };
                        n += a != 0u ? 1u : 0u;
                        in[n++] = (WfPpTok){ .kind = WF_TOK_IDENT, .data = hx->stand_in };
                    }
                    in[n++] = (WfPpTok){ .kind = WF_TOK_RPAREN, .len = 1u };
                }
                bool cut = false;
                const uint32_t count = wf_pp_expand_stream_cold(eng, in, n, out, 96u, false, NULL, &cut);
                uint32_t ids[BUSTER_WF_HX_DEPENDS];
                const uint32_t depends = !cut && !eng->failed ? wf_hx_depends_cold(eng, mid, ids) : 0u;
                if (depends != 0u)
                {
                    if (wf_hx_only_attributes_cold(eng, out, count, hx->stand_in))
                    {
                        c.kind = call ? WF_HX_CALL : (count == 0u ? WF_HX_EMPTY : WF_HX_GONE);
                        c.commas = (uint8_t)(args != 0u ? args - 1u : 0u);
                        c.more = (eng->macros[mid].flags & (BUSTER_WF_MAC_VARIADIC | BUSTER_WF_MAC_GNU_VA)) != 0u;
                    }
                    else if (count == 1u && !call && out[0].kind < 128u)
                    {
                        c.kind = WF_HX_ONE;
                        c.token = out[0].kind;
                    }
                    else if (count == 2u || count == 3u)
                    {
                        // `unsigned int`, `unsigned long int`: a whole type, like `_Bool`, next to which no other word may stand.
                        const uint8_t a = out[0].kind;
                        const uint8_t b = out[1].kind;
                        const bool sign = a == WF_TOK_KW_UNSIGNED || a == WF_TOK_KW_SIGNED;
                        const bool two = (sign && b >= WF_TOK_KW_CHAR && b <= WF_TOK_KW_LONG) || (a == WF_TOK_KW_LONG && b == WF_TOK_KW_INT);
                        const bool three = sign && (b == WF_TOK_KW_LONG || b == WF_TOK_KW_SHORT) && out[2].kind == WF_TOK_KW_INT;
                        c.kind = !call && (count == 2u ? two : three) ? WF_HX_ONE : c.kind;
                        c.token = WF_TOK_KW_BOOL;
                    }
                    // Of a name that only stands for itself, that it has parameters is all that matters.
                    const uint32_t matter = c.kind != WF_HX_STOP ? depends : (call ? 1u : 0u);
                    for (uint32_t i = 0u; i < matter; i += 1u)
                    {
                        hx->watch[ids[i] >> 6] |= UINT64_C(1) << (ids[i] & 63u);
                    }
                }
            }
        }
    }
    WfHxClass* const slot = wf_hx_class_slot(hx, key->hash);
    *slot = c;
    return slot;
}

static inline const WfHxClass* wf_hx_class(WfEngine* eng, const uint8_t* name, uint32_t len)
{
    const WfHxKey key = wf_hx_key(name, len);
    const WfHxClass* const slot = wf_hx_class_slot(eng->hx, key.hash);
    const bool same = slot->word.first == key.word.first && slot->word.last == key.word.last && slot->len == len && (len <= 16u || wf_eq_bytes(eng->src + slot->at, name, len));
    return BUSTER_LIKELY(same) ? slot : wf_hx_class_cold(eng, name, len, &key);
}

// ---------------------------------------------------------------------------
// The form of a declaration
// ---------------------------------------------------------------------------

// What a token can be in front of a declared name, a bit each.
#define BUSTER_WF_HX_WORD 1u
#define BUSTER_WF_HX_QUALIFIER 2u
#define BUSTER_WF_HX_STORAGE 4u
#define BUSTER_WF_HX_IDENT 8u
#define BUSTER_WF_HX_STAR 16u
#define BUSTER_WF_HX_TAG 32u
#define BUSTER_WF_HX_SIZE 64u
static const uint8_t wf_hx_head_class[128] __attribute__((aligned(64))) = {
    [WF_TOK_IDENT] = BUSTER_WF_HX_IDENT,
    [WF_TOK_INT] = BUSTER_WF_HX_SIZE,
    [WF_TOK_STAR] = BUSTER_WF_HX_STAR,
    [WF_TOK_KW_VOID ... WF_TOK_KW_SIGNED] = BUSTER_WF_HX_WORD,
    [WF_TOK_KW_BOOL] = BUSTER_WF_HX_WORD,
    [WF_TOK_KW_FLOAT] = BUSTER_WF_HX_WORD,
    [WF_TOK_KW_DOUBLE] = BUSTER_WF_HX_WORD,
    [WF_TOK_KW_INT128] = BUSTER_WF_HX_WORD,
    [WF_TOK_KW_CONST] = BUSTER_WF_HX_QUALIFIER,
    [WF_TOK_KW_VOLATILE] = BUSTER_WF_HX_QUALIFIER,
    [WF_TOK_KW_STRUCT] = BUSTER_WF_HX_TAG,
    [WF_TOK_KW_UNION] = BUSTER_WF_HX_TAG,
    [WF_TOK_KW_ENUM] = BUSTER_WF_HX_TAG,
    [WF_TOK_KW_TYPEDEF] = BUSTER_WF_HX_STORAGE,
    [WF_TOK_KW_STATIC] = BUSTER_WF_HX_STORAGE,
    [WF_TOK_KW_EXTERN] = BUSTER_WF_HX_STORAGE,
    [WF_TOK_KW_INLINE] = BUSTER_WF_HX_STORAGE,
    [WF_TOK_KW_NORETURN] = BUSTER_WF_HX_STORAGE,
    [WF_TOK_KW_EXTENSION] = BUSTER_WF_HX_STORAGE,
};

typedef struct WfHxHead WfHxHead;
struct WfHxHead
{
    uint32_t name;    // the declared name's place among the tokens, or 64 when the form isn't a known one
    uint32_t type;    // that of an identifier that names its type, or 64
    bool typedefs;
    bool externs;
    bool statics;
    bool inlines;
};

// The first N tokens of V, less those of the macros that stand for attributes, are what a declaration has in front of its parameters, its `[` or
// its `;`: storage classes and qualifiers, one type and its `*`s, and the declared name. `[3]` may follow the name.
static inline __attribute__((always_inline)) WfHxHead wf_hx_head(__m512i v, uint32_t n)
{
    const uint64_t in = _bzhi_u64(~UINT64_C(0), n);
    const __m512i cls = _mm512_permutex2var_epi8(_mm512_load_si512((const void*)wf_hx_head_class), v, _mm512_load_si512((const void*)(wf_hx_head_class + 64u)));
    const uint64_t word = (uint64_t)_mm512_test_epi8_mask(cls, _mm512_set1_epi8((char)BUSTER_WF_HX_WORD)) & in;
    const uint64_t qualifier = (uint64_t)_mm512_test_epi8_mask(cls, _mm512_set1_epi8((char)BUSTER_WF_HX_QUALIFIER)) & in;
    const uint64_t storage = (uint64_t)_mm512_test_epi8_mask(cls, _mm512_set1_epi8((char)BUSTER_WF_HX_STORAGE)) & in;
    const uint64_t ident = (uint64_t)_mm512_test_epi8_mask(cls, _mm512_set1_epi8((char)BUSTER_WF_HX_IDENT)) & in;
    const uint64_t star = (uint64_t)_mm512_test_epi8_mask(cls, _mm512_set1_epi8((char)BUSTER_WF_HX_STAR)) & in;
    const uint64_t tag = (uint64_t)_mm512_test_epi8_mask(cls, _mm512_set1_epi8((char)BUSTER_WF_HX_TAG)) & in;
    const uint64_t size = (uint64_t)_mm512_test_epi8_mask(cls, _mm512_set1_epi8((char)BUSTER_WF_HX_SIZE)) & in;
    const uint64_t open = (uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8((char)WF_TOK_LBRACKET)) & in;
    const uint64_t close = (uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8((char)WF_TOK_RBRACKET)) & in;
    // The type is the first word, tag or identifier with the words or the tag's name behind it.
    const uint64_t first = _blsi_u64(word | tag | ident);
    const uint64_t typed = in & ~_blsmsk_u64(word | tag | ident); // the tokens behind the first of the type
    const uint64_t tag_name = (tag << 1) & ident;
    const uint64_t name = ident & typed & ~tag_name;
    // Words follow each other: `unsigned long int`, never `long long long` or anything with a name before it.
    const uint64_t apart = word & typed & ~(word << 1);
    const uint64_t three = word & (word << 1) & (word << 2);
    const uint64_t bad = (in & ~(word | qualifier | storage | ident | star | tag | size | open | close)) | (first == 0u ? 1u : 0u) | (tag & ~first) |
                         ((tag << 1) & ~ident) | apart | (star & ~typed) | (storage & typed) | (name & (name - 1u)) | (name == 0u ? 1u : 0u) |
                         ((name << 1) & in & ~open) | ((open << 1) & ~size) | (size & ~(open << 1)) | ((size << 1) & ~close) | (close & ~(size << 1)) |
                         (open & ~((name | close) << 1)) | ((close << 1) & in & ~open);
    bool ok = bad == 0u;
    if (BUSTER_UNLIKELY(three != 0u) && ok)
    {
        // The words that three in a row can be: `unsigned long int` and `long long int`, `unsigned long long`, `long unsigned int`.
        const uint32_t at = (uint32_t)_tzcnt_u64(three) - 2u;
        const uint64_t text = _pext_u64(~UINT64_C(0), UINT64_C(0xffffff)) & ((uint64_t)_mm_cvtsi128_si64(_mm512_castsi512_si128(_mm512_maskz_compress_epi8((__mmask64)(UINT64_C(7) << at), v))));
        const uint32_t a = (uint32_t)(text & 0xffu);
        const uint32_t b = (uint32_t)((text >> 8) & 0xffu);
        const uint32_t c = (uint32_t)((text >> 16) & 0xffu);
        const bool sign = a == WF_TOK_KW_UNSIGNED || a == WF_TOK_KW_SIGNED;
        ok = (three & (three - 1u)) == 0u &&
             ((sign && (b == WF_TOK_KW_LONG || b == WF_TOK_KW_SHORT) && c == WF_TOK_KW_INT) || (sign && b == WF_TOK_KW_LONG && c == WF_TOK_KW_LONG) ||
              (a == WF_TOK_KW_LONG && b == WF_TOK_KW_LONG && c == WF_TOK_KW_INT) || (a == WF_TOK_KW_LONG && b == WF_TOK_KW_UNSIGNED && c == WF_TOK_KW_INT));
    }
    WfHxHead head;
    head.name = ok ? (uint32_t)_tzcnt_u64(name) : 64u;
    head.type = (first & ident) != 0u ? (uint32_t)_tzcnt_u64(first) : 64u;
    head.typedefs = ((uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8((char)WF_TOK_KW_TYPEDEF)) & in) != 0u;
    head.externs = ((uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8((char)WF_TOK_KW_EXTERN)) & in) != 0u;
    head.statics = ((uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8((char)WF_TOK_KW_STATIC)) & in) != 0u;
    head.inlines = ((uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8((char)WF_TOK_KW_INLINE)) & in) != 0u;
    return head;
}

// The place behind the bracket that closes the one at P, with the masks of the opening and the closing ones, or 64.
static inline __attribute__((always_inline)) uint32_t wf_hx_group_end(uint64_t open, uint64_t close, uint32_t p)
{
    const uint64_t behind = ~_bzhi_u64(~UINT64_C(0), p + 1u);
    uint64_t closes = close & behind;
    const uint64_t opens = open & behind;
    // The close that has as many closes before it as opens. Mostly it is the first one.
    while (closes != 0u && __builtin_popcountll(opens & (_blsi_u64(closes) - 1u)) != __builtin_popcountll(close & behind & (_blsi_u64(closes) - 1u)))
    {
        closes &= closes - 1u;
    }
    return closes != 0u ? (uint32_t)_tzcnt_u64(closes) + 1u : 64u;
}

// ---------------------------------------------------------------------------
// Behind the lexer
// ---------------------------------------------------------------------------

typedef struct WfHxMasks WfHxMasks;
struct WfHxMasks
{
    uint64_t names;
    uint64_t lparen;
    uint64_t rparen;
    uint64_t lbrace;
    uint64_t rbrace;
    uint64_t semi;
};

static inline __attribute__((always_inline)) WfHxMasks wf_hx_masks(const uint8_t* kinds, uint32_t n)
{
    const uint64_t in = n < 64u ? _bzhi_u64(~UINT64_C(0), n) : ~UINT64_C(0);
    const __m512i v = _mm512_loadu_si512((const void*)kinds);
    WfHxMasks m;
    m.names = (uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8((char)WF_TOK_IDENT)) & in;
    m.lparen = (uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8((char)WF_TOK_LPAREN)) & in;
    m.rparen = (uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8((char)WF_TOK_RPAREN)) & in;
    m.lbrace = (uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8((char)WF_TOK_LBRACE)) & in;
    m.rbrace = (uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8((char)WF_TOK_RBRACE)) & in;
    m.semi = (uint64_t)_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8((char)WF_TOK_SEMI)) & in;
    return m;
}

enum WfHxVerdict : uint32_t
{
    WF_HX_WAITS,
    WF_HX_STAYS,   // it stays in the stream, and its brackets are its own
    WF_HX_UNKNOWN, // nothing is known of the tokens from here on
    WF_HX_PARTLY,  // its end isn't among the tokens
};

// A declaration as the splitter found it.
typedef struct WfHxFound WfHxFound;
struct WfHxFound
{
    uint32_t end;    // the first token behind it
    uint32_t name;   // the token of its name
    uint32_t type;   // that of its type's name, or UINT32_MAX
    uint32_t flags;  // BUSTER_WF_HX_IS_FUNCTION, BUSTER_WF_HX_IS_TYPE
};

// Whether the tokens [at, end) behind a declarator stand for attributes that only advise, or for an assembler name. kinds has their kinds with the
// keywords', and MAYBE those that may be macros.
BUSTER_WF_WARM_FE
static bool wf_hx_tail(WfEngine* eng, const uint8_t* kinds, const uint32_t* data, const uint8_t* lens, const WfHxMasks* m, uint64_t maybe, uint32_t at, uint32_t end, bool* renamed)
{
    const uint8_t* const src = eng->src;
    bool ok = true;
    while (at < end && ok)
    {
        const uint8_t kind = kinds[at];
        const WfHxClass* const c = ((maybe >> at) & 1u) != 0u ? wf_hx_class(eng, src + data[at], lens[at]) : NULL;
        const bool call = c != NULL && c->kind == WF_HX_CALL;
        if (c != NULL && (c->kind == WF_HX_GONE || c->kind == WF_HX_EMPTY))
        {
            at += 1u;
        }
        else if ((call || kind == WF_TOK_KW_ATTRIBUTE || kind == WF_TOK_KW_ASM) && kinds[at + 1u] == WF_TOK_LPAREN && (c == NULL || call))
        {
            const uint32_t e = wf_hx_group_end(m->lparen, m->rparen, at + 1u);
            ok = e <= end;
            uint32_t commas = 0u;
            uint32_t depth = 0u;
            for (uint32_t i = at + 1u; i < e && ok; i += 1u)
            {
                const uint8_t k = kinds[i];
                depth += k == WF_TOK_LPAREN ? 1u : (k == WF_TOK_RPAREN ? UINT32_MAX : 0u);
                commas += k == WF_TOK_COMMA && depth == 1u ? 1u : 0u;
                ok = k == WF_TOK_LPAREN || k == WF_TOK_RPAREN || k == WF_TOK_COMMA || k == WF_TOK_INT || k == WF_TOK_STR || k == WF_TOK_IDENT || k == WF_TOK_KW_CONST;
                if (k == WF_TOK_IDENT && ok)
                {
                    const uint32_t acts = call ? (uint32_t)WF_ATTR_NONE : wf_attr_kind(src + data[i], lens[i]);
                    ok = (((maybe >> i) & 1u) == 0u || wf_hx_class(eng, src + data[i], lens[i])->kind == WF_HX_NAME) &&
                         (acts == WF_ATTR_NONE || acts == WF_ATTR_ALWAYS_INLINE || acts == WF_ATTR_NORETURN) && kind != WF_TOK_KW_ASM;
                }
            }
            if (call && ok)
            {
                // The arguments go where the stand-in went. Only their number has to be right.
                ok = commas == c->commas || (c->more && commas > c->commas);
            }
            else if (kind == WF_TOK_KW_ATTRIBUTE)
            {
                ok = ok && kinds[at + 2u] == WF_TOK_LPAREN && kinds[e - 2u] == WF_TOK_RPAREN;
            }
            *renamed = *renamed || kind == WF_TOK_KW_ASM;
            at = e;
        }
        else
        {
            ok = false;
        }
    }
    return ok;
}

// The kinds of the names [at, n) go to KINDS. False when one of them is a macro that isn't one plain token. Those that are nothing get the kind 0.
static inline __attribute__((always_inline)) bool wf_hx_plain_names(WfEngine* eng, const uint8_t* raw, const uint32_t* data, const uint8_t* lens, uint64_t maybe, uint8_t* kinds, uint64_t* gone)
{
    bool ok = true;
    while (BUSTER_UNLIKELY(maybe != 0u) && ok)
    {
        const uint32_t t = (uint32_t)_tzcnt_u64(maybe);
        maybe &= maybe - 1u;
        const WfHxClass* const c = wf_hx_class(eng, eng->src + data[t], lens[t]);
        ok = c->kind <= WF_HX_ONE || (c->call && raw[t + 1u] != WF_TOK_LPAREN);
        kinds[t] = c->kind == WF_HX_ONE ? c->token : kinds[t];
        *gone |= c->kind == WF_HX_GONE || c->kind == WF_HX_EMPTY ? UINT64_C(1) << t : 0u;
    }
    return ok;
}

// Whether no neighbours among the N tokens of V are a pair that no program holds. *before is wf_pair_scan's.
static inline __attribute__((always_inline)) bool wf_hx_pairs(__m512i v, __m512i next, uint32_t n, uint64_t* before)
{
    return (wf_pair_scan(v, next, before) & _bzhi_u64(~UINT64_C(0), n)) == 0u;
}

// Reads the declaration that starts at token I of COUNT: a prototype, an inline function, a typedef or an `extern` object.
BUSTER_WF_WARM_FE __attribute__((noinline))
static enum WfHxVerdict wf_hx_declaration(WfEngine* eng, const uint8_t* all_kinds, const uint32_t* all_data, const uint8_t* all_lens, uint32_t i, uint32_t count, WfHxFound* found)
{
    const WfHx* const hx = eng->hx;
    const uint8_t* const src = eng->src;
    const uint8_t* const raw = all_kinds + i;
    const uint32_t* const data = all_data + i;
    const uint8_t* const lens = all_lens + i;
    const uint32_t left = count - i;
    const WfHxMasks m = wf_hx_masks(raw, left);
    enum WfHxVerdict verdict = WF_HX_UNKNOWN;
    uint8_t kinds[BUSTER_WF_HX_ITEM_TOKENS + 64u] __attribute__((aligned(64)));
    _mm512_store_si512((void*)kinds, _mm512_loadu_si512((const void*)raw));
    const uint64_t turn = m.lparen | m.lbrace | m.semi;
    const uint32_t first = (uint32_t)_tzcnt_u64(turn);
    const bool call = ((m.lparen >> (first & 63u)) & 1u) != 0u && first < 64u;
    const bool object = ((m.semi >> (first & 63u)) & 1u) != 0u && first < 64u;
    if (raw[0] != WF_TOK_IDENT)
    {
        // `;` alone, or something that no declaration starts with.
    }
    else if (first == 64u)
    {
        verdict = left < 64u ? WF_HX_PARTLY : WF_HX_UNKNOWN;
    }
    else if (call || object)
    {
        // `(name)(` is how a name is kept from being a macro's.
        const bool wrapped = call && first + 3u < left && first < 60u && raw[first + 1u] == WF_TOK_IDENT && raw[first + 2u] == WF_TOK_RPAREN && raw[first + 3u] == WF_TOK_LPAREN;
        const uint32_t open = wrapped ? first + 3u : first;
        const uint32_t close = call ? wf_hx_group_end(m.lparen, m.rparen, open) : first;
        const uint64_t ends = close < 64u ? (m.semi | m.lbrace) & ~_bzhi_u64(~UINT64_C(0), close) : 0u;
        const uint32_t stop = (uint32_t)_tzcnt_u64(ends);
        const bool body = stop < 64u && raw[stop] == WF_TOK_LBRACE;
        // What stands in front of the name, first: most functions are no inline ones, and end the search here.
        uint64_t maybe = wf_hx_names(hx, src, data, lens, _bzhi_u64(m.names, stop < 64u ? (body ? open : stop) : 0u), kinds);
        uint64_t gone = wrapped ? (UINT64_C(1) << first) | (UINT64_C(1) << (first + 2u)) : 0u;
        const uint32_t name = wrapped ? first + 1u : first - 1u; // a call's
        bool ok = stop < 64u;
        if (!ok)
        {
            verdict = left < 64u ? WF_HX_PARTLY : WF_HX_UNKNOWN;
        }
        // The declared name itself must be none that is replaced. In parentheses a function-like macro's isn't.
        ok = ok && first != 0u && (!call || wrapped || ((maybe >> name) & 1u) == 0u || wf_hx_class(eng, src + data[name], lens[name])->kind == WF_HX_NAME);
        ok = ok && wf_hx_plain_names(eng, raw, data, lens, _bzhi_u64(maybe, open) & ~(call ? UINT64_C(1) << name : 0u), kinds, &gone);
        if (ok)
        {
            const uint64_t keep = _bzhi_u64(~gone, wrapped ? first + 3u : first);
            const __m512i v = _mm512_maskz_compress_epi8((__mmask64)keep, _mm512_load_si512((const void*)kinds));
            const WfHxHead head = wf_hx_head(v, (uint32_t)__builtin_popcountll(keep));
            uint32_t end = stop + 1u;
            bool renamed = false;
            uint64_t before = 0u;
            const uint32_t at = head.name < 64u ? (uint32_t)_tzcnt_u64(_pdep_u64(UINT64_C(1) << head.name, keep)) : 64u;
            ok = head.name < 64u && (call ? at == name && !head.typedefs : head.typedefs) && (!body || (head.statics && head.inlines && eng->hx_pack == 0u));
            ok = ok && wf_hx_pairs(v, _mm512_maskz_permutexvar_epi8((__mmask64)(~UINT64_C(0) >> 1), _mm512_load_si512((const void*)wf_shift1_64), v), (uint32_t)__builtin_popcountll(keep), &before);
            if (ok && body)
            {
                maybe = wf_hx_names(hx, src, data, lens, _bzhi_u64(m.names, stop) & ~_bzhi_u64(~UINT64_C(0), open), kinds);
            }
            if (ok && call)
            {
                // The parameters, up to the `)`.
                uint64_t none = 0u;
                ok = wf_hx_plain_names(eng, raw, data, lens, _bzhi_u64(maybe, close) & ~_bzhi_u64(~UINT64_C(0), open), kinds, &none) &&
                     wf_hx_tail(eng, kinds, data, lens, &m, maybe, close, stop, &renamed);
                gone |= none;
                const uint64_t inside = _bzhi_u64(~none, close) & ~_bzhi_u64(~UINT64_C(0), open);
                const __m512i p = _mm512_maskz_compress_epi8((__mmask64)inside, _mm512_load_si512((const void*)kinds));
                const uint32_t n = (uint32_t)__builtin_popcountll(inside);
                before = 0u;
                ok = ok && wf_hx_pairs(p, _mm512_maskz_permutexvar_epi8((__mmask64)(~UINT64_C(0) >> 1), _mm512_load_si512((const void*)wf_shift1_64), p), n - 1u, &before);
                // `static inline` functions in an assembler name's list aren't looked for.
                ok = ok && !(renamed && body);
            }
            if (ok && body)
            {
                // The body, with as many tokens as the buffer has room for.
                uint32_t depth = 0u;
                uint32_t t = stop;
                uint32_t e = 0u;
                const uint32_t most = left < BUSTER_WF_HX_ITEM_TOKENS ? left : BUSTER_WF_HX_ITEM_TOKENS;
                while (t < most && e == 0u)
                {
                    const WfHxMasks b = wf_hx_masks(raw + t, most - t);
                    uint64_t braces = b.lbrace | b.rbrace;
                    while (braces != 0u && e == 0u)
                    {
                        const uint32_t p = (uint32_t)_tzcnt_u64(braces);
                        depth += ((b.lbrace >> p) & 1u) != 0u ? 1u : UINT32_MAX;
                        e = depth == 0u ? t + p + 1u : 0u;
                        braces &= braces - 1u;
                    }
                    t += 64u;
                }
                verdict = e == 0u && left < BUSTER_WF_HX_ITEM_TOKENS ? WF_HX_PARTLY : verdict;
                ok = e != 0u;
                int32_t parens = 0;
                int32_t squares = 0;
                before = 0u;
                for (uint32_t c = stop; c < e && ok; c += 64u)
                {
                    const uint32_t n = e - c < 64u ? e - c : 64u;
                    const WfHxMasks b = wf_hx_masks(raw + c, n);
                    uint64_t none = 0u;
                    _mm512_storeu_si512((void*)(kinds + c), _mm512_loadu_si512((const void*)(raw + c)));
                    ok = wf_hx_plain_names(eng, raw + c, data + c, lens + c, wf_hx_names(hx, src, data + c, lens + c, b.names, kinds + c), kinds + c, &none) && none == 0u;
                }
                for (uint32_t c = stop; c < e && ok; c += 64u)
                {
                    const uint32_t n = e - c < 64u ? e - c : 64u;
                    const uint64_t in = _bzhi_u64(~UINT64_C(0), n);
                    const __m512i v0 = _mm512_maskz_loadu_epi8((__mmask64)in, (const void*)(kinds + c));
                    const uint32_t after = e - c - 1u;
                    const __m512i v1 = _mm512_maskz_loadu_epi8((__mmask64)(after < 64u ? _bzhi_u64(~UINT64_C(0), after) : ~UINT64_C(0)), (const void*)(kinds + c + 1u));
                    const __m512i v2 = _mm512_loadu_si512((const void*)(kinds + c + 2u)); // behind the body's `}` nothing matters
                    const uint64_t numbers = (uint64_t)_mm512_cmpeq_epi8_mask(v0, _mm512_set1_epi8((char)WF_TOK_INT));
                    const uint64_t dots = (uint64_t)_mm512_cmpeq_epi8_mask(v1, _mm512_set1_epi8((char)WF_TOK_DOT));
                    const uint64_t tails = (uint64_t)_mm512_cmpeq_epi8_mask(v2, _mm512_set1_epi8((char)WF_TOK_INT));
                    const uint64_t signs = (uint64_t)(_mm512_cmpeq_epi8_mask(v1, _mm512_set1_epi8((char)WF_TOK_PLUS)) | _mm512_cmpeq_epi8_mask(v1, _mm512_set1_epi8((char)WF_TOK_MINUS)));
                    // The pieces of `1.5` are put together later. A number with a point waits when it has digits on both sides, and one with a sign in
                    // it doesn't. Characters and strings have checks of their own, and so has what has a kind that a name can't have here.
                    uint64_t odd = (uint64_t)_mm512_cmpge_epu8_mask(v0, _mm512_set1_epi8((char)0x80)) | (uint64_t)_mm512_cmpeq_epi8_mask(v0, _mm512_set1_epi8((char)WF_TOK_STR)) |
                                   (uint64_t)_mm512_cmpeq_epi8_mask(v0, _mm512_set1_epi8((char)WF_TOK_CHAR)) | (uint64_t)_mm512_cmpeq_epi8_mask(v0, _mm512_set1_epi8((char)WF_TOK_SPELL)) |
                                   (uint64_t)_mm512_cmpeq_epi8_mask(v0, _mm512_set1_epi8((char)WF_TOK_KW_ASM)) | ((numbers ^ tails) & dots);
                    for (uint64_t m1 = numbers & signs; m1 != 0u; m1 &= m1 - 1u)
                    {
                        const uint32_t t = c + (uint32_t)_tzcnt_u64(m1);
                        const uint8_t letter = src[data[t] + lens[t] - 1u] | 0x20u;
                        odd |= letter == 'e' || letter == 'p' ? 1u : 0u;
                    }
                    ok = odd == 0u && wf_hx_pairs(v0, v1, after < 64u ? after : 64u, &before);
                    uint64_t brackets = (uint64_t)_mm512_cmplt_epu8_mask(_mm512_sub_epi8(v0, _mm512_set1_epi8((char)WF_TOK_LPAREN)), _mm512_set1_epi8(6)) & in;
                    while (brackets != 0u && ok)
                    {
                        const uint8_t k = kinds[c + (uint32_t)_tzcnt_u64(brackets)];
                        brackets &= brackets - 1u;
                        parens += k == WF_TOK_LPAREN ? 1 : (k == WF_TOK_RPAREN ? -1 : 0);
                        squares += k == WF_TOK_LBRACKET ? 1 : (k == WF_TOK_RBRACKET ? -1 : 0);
                        ok = parens >= 0 && squares >= 0;
                    }
                }
                ok = ok && parens == 0 && squares == 0;
                end = e;
            }
            if (ok)
            {
                const uint32_t type = head.type < 64u ? (uint32_t)_tzcnt_u64(_pdep_u64(UINT64_C(1) << head.type, keep)) : UINT32_MAX;
                found->end = i + end;
                found->name = i + at;
                found->type = type != UINT32_MAX ? i + type : UINT32_MAX;
                found->flags = (body ? BUSTER_WF_HX_IS_FUNCTION : 0u) | (head.typedefs ? BUSTER_WF_HX_IS_TYPE : 0u);
                verdict = WF_HX_WAITS;
                if (renamed && wf_library_function_find_cold((const char*)src + data[at], lens[at]) != NULL)
                {
                    verdict = WF_HX_STAYS; // the compiler calls some of these without their names in the unit
                }
            }
        }
    }
    return verdict;
}

// A declaration of another form stays. It ends at a `;` outside of its brackets, or with a function's body. What its macros stand for isn't known
// here. They are taken to have as many opening brackets as closing ones, which wf_hx_check_places_cold sees to once they were expanded. *depth: how
// many brackets are open before token I, and before COUNT when there is no end.
BUSTER_WF_WARM_FE __attribute__((noinline))
static uint32_t wf_hx_other(const uint8_t* kinds, uint32_t i, uint32_t count, uint32_t* depth)
{
    uint32_t end = 0u;
    uint32_t open = *depth;
    bool body = false;
    for (uint32_t c = i; c < count && end == 0u; c += 64u)
    {
        const uint32_t n = count - c < 64u ? count - c : 64u;
        const __m512i v = _mm512_loadu_si512((const void*)(kinds + c));
        // The six brackets have the kinds 16 to 21, the opening ones even, and `;` comes next.
        uint64_t stops = (uint64_t)_mm512_cmplt_epu8_mask(_mm512_sub_epi8(v, _mm512_set1_epi8((char)WF_TOK_LPAREN)), _mm512_set1_epi8(7)) & _bzhi_u64(~UINT64_C(0), n);
        while (stops != 0u && end == 0u)
        {
            const uint32_t p = c + (uint32_t)_tzcnt_u64(stops);
            const uint8_t k = kinds[p];
            stops &= stops - 1u;
            if (k == WF_TOK_SEMI)
            {
                end = open == 0u ? p + 1u : 0u;
            }
            else if ((k & 1u) == 0u)
            {
                body = open == 0u ? k == WF_TOK_LBRACE && p > i && kinds[p - 1u] == WF_TOK_RPAREN : body;
                open += 1u;
            }
            else
            {
                open -= open != 0u ? 1u : 0u;
                end = open == 0u && k == WF_TOK_RBRACE && body ? p + 1u : 0u;
            }
        }
    }
    *depth = open;
    return end;
}

// Whether the `}` before END closes a function's body, behind which a new declaration starts.
BUSTER_WF_WARM_FE
static bool wf_hx_ends_body_cold(const uint8_t* kinds, uint32_t end)
{
    uint32_t depth = 0u;
    uint32_t p = end;
    bool found = false;
    while (p != 0u && !found)
    {
        p -= 1u;
        depth += kinds[p] == WF_TOK_RBRACE ? 1u : (kinds[p] == WF_TOK_LBRACE ? UINT32_MAX : 0u);
        found = depth == 0u;
    }
    bool body = found && p != 0u && kinds[p - 1u] == WF_TOK_RPAREN;
    bool more = body;
    while (more)
    {
        // Behind the parameters attributes may stand. `struct __attribute__((packed)) {` has nothing but those.
        uint32_t parens = 0u;
        do
        {
            p -= 1u;
            parens += kinds[p] == WF_TOK_RPAREN ? 1u : (kinds[p] == WF_TOK_LPAREN ? UINT32_MAX : 0u);
        }
        while (p != 0u && parens != 0u);
        more = p != 0u && kinds[p - 1u] == WF_TOK_KW_ATTRIBUTE;
        p -= more ? 1u : 0u;
        body = !more || (p != 0u && kinds[p - 1u] == WF_TOK_RPAREN);
        more = more && body;
    }
    return body;
}

// Where the lexer's round starts: 1 between two declarations, 2 inside of one, 3 where that isn't known. The brackets of the tile's tokens that were seen
// are counted once.
BUSTER_WF_WARM_FE
static uint8_t wf_hx_start(WfEngine* eng)
{
    const uint8_t* const k = eng->tile->kind_buf0;
    uint32_t end = eng->hx_fill;
    int32_t depth = eng->hx_depth;
    for (uint32_t i = eng->hx_seen; i < end; i += 64u)
    {
        const uint32_t n = end - i < 64u ? end - i : 64u;
        const __m512i v = _mm512_sub_epi8(_mm512_loadu_si512((const void*)(k + i)), _mm512_set1_epi8((char)WF_TOK_LPAREN));
        const uint64_t brackets = (uint64_t)_mm512_cmplt_epu8_mask(v, _mm512_set1_epi8(6)) & _bzhi_u64(~UINT64_C(0), n);
        const uint64_t closes = (uint64_t)_mm512_test_epi8_mask(v, _mm512_set1_epi8(1));
        depth += (int32_t)__builtin_popcountll(brackets & ~closes) - (int32_t)__builtin_popcountll(brackets & closes);
    }
    eng->hx_seen = end;
    eng->hx_depth = depth;
    while (end != 0u && k[end - 1u] == WF_TOK_PRAGMA_PACK)
    {
        end -= 1u;
    }
    const bool known = depth >= 0 && !eng->pp_deferred_macro && eng->pp_spill_head == eng->pp_spill_tail;
    const bool between = depth == 0 && (end == 0u || k[end - 1u] == WF_TOK_SEMI || (k[end - 1u] == WF_TOK_RBRACE && wf_hx_ends_body_cold(k, end)));
    eng->hx_open = known && !between ? (uint32_t)depth : 0u;
    return known ? (between ? 1u : 2u) : 3u;
}

// Whether the text that the lexer reads is a system header's.
static inline __attribute__((always_inline)) bool wf_hx_here(const WfEngine* eng)
{
    return eng->hx_on && eng->inc_depth != 0u && wf_dep_dir_is_sys(eng, eng->inc_stack[eng->inc_depth].dir_idx) && eng->tile->kind == eng->tile->alt_kind;
}

// Puts a code into the stream: behind the lexer's tokens [start, OUT), or behind the tile's when there are none. Returns where the next token goes.
static inline uint32_t wf_hx_put(WfEngine* eng, uint32_t out, uint32_t code)
{
    WfTile* const tile = eng->tile;
    eng->hx->places += 1u;
    if (out == eng->lex_start_count)
    {
        tile->kind_buf0[eng->hx_fill] = WF_TOK_PRAGMA_PACK;
        tile->base_data[eng->hx_fill] = code;
        eng->hx_fill += 1u;
    }
    else
    {
        tile->kind[out] = WF_TOK_PRAGMA_PACK;
        tile->tok_len[out] = 0u;
        tile->data[out] = code;
        out += 1u;
    }
    return out;
}

// The item of a waiting typedef of a name, or 0.
BUSTER_WF_WARM_FE
static uint32_t wf_hx_find_type(const WfEngine* eng, const uint8_t* name, uint32_t len, uint32_t hash)
{
    const __m512i tag = _mm512_set1_epi32((int)(hash & 0xffff0000u));
    uint32_t row = hash & eng->late_row_mask;
    uint32_t found = 0u;
    bool more = true;
    while (more)
    {
        const uint32_t* const words = eng->late_rows + (size_t)row * 16u;
        const __m512i v = _mm512_load_si512((const void*)words);
        const __mmask16 used = _mm512_test_epi32_mask(v, v);
        uint32_t same = _mm512_mask_cmpeq_epi32_mask(used, _mm512_and_si512(v, _mm512_set1_epi32((int)0xffff0000)), tag);
        while (same != 0u && found == 0u)
        {
            const WfLateDef* const def = &eng->late_defs[words[_tzcnt_u32(same)] & 0xffffu];
            found = def->hash == hash && def->len == (len | BUSTER_WF_HX_NOTE) && wf_eq_bytes(eng->src + def->name, name, len) &&
                            (eng->hx->items[def->end].macros & BUSTER_WF_HX_IS_TYPE) != 0u
                        ? def->end : 0u;
            same &= same - 1u;
        }
        more = used == 0xffffu && found == 0u;
        row = (row + 1u) & eng->late_row_mask;
    }
    return found;
}

// NAME stands for the type of a declaration that waits. The first time, unless it is known to be a typedef's, a code goes into the stream that
// checks it there.
static inline uint32_t wf_hx_type(WfEngine* eng, uint32_t out, uint32_t at, uint32_t len)
{
    WfHx* const hx = eng->hx;
    const uint8_t* const name = eng->src + at;
    const WfHxKey key = wf_hx_key(name, len);
    WfHxClass* const slot = &hx->types[(key.hash >> 24) & (BUSTER_WF_HX_TYPES - 1u)];
    if (BUSTER_UNLIKELY(slot->word.first != key.word.first || slot->word.last != key.word.last || slot->len != len || (len > 16u && !wf_eq_bytes(eng->src + slot->at, name, len))))
    {
        uint32_t hash = 0u;
        *slot = (WfHxClass){ .word = key.word, .len = len, .at = at };
        if (!wf_name_is_new(eng, name, len, &hash) || wf_hx_find_type(eng, name, len, hash) == 0u)
        {
            const uint32_t id = wf_intern_one(eng, name, len, NULL);
            if (wf_bind_sym_kind(eng->binds[id]) != WF_SYM_TYPEDEF)
            {
                out = wf_hx_put(eng, out, BUSTER_WF_HX_TYPE | id);
                hx->open = false;
            }
        }
    }
    return out;
}


// Takes the declarations that can wait out of the lexer's COUNT tokens, those behind eng->hx_from. PARTS: the last one may go on in the text that
// follows, which the lexer then reads again from its start. Returns how many tokens are left.
BUSTER_WF_WARM_FE __attribute__((noinline))
static uint32_t wf_hx_stretch(WfEngine* eng, uint32_t count, bool parts)
{
    WfHx* const hx = eng->hx;
    WfTile* const tile = eng->tile;
    uint8_t* const kinds = tile->kind;
    uint32_t* const data = tile->data;
    uint8_t* const lens = tile->tok_len;
    if (BUSTER_UNLIKELY(!hx->filtered))
    {
        wf_hx_filter_all_cold(eng);
    }
    if (eng->hx_state == 0u)
    {
        eng->hx_state = wf_hx_start(eng);
    }
    const uint32_t from = eng->hx_from;
    uint32_t i = from;
    uint32_t out = from;
    bool more = eng->hx_state != 3u;
    while (i < count && more)
    {
        WfHxFound f = { .end = 0u };
        enum WfHxVerdict verdict = WF_HX_UNKNOWN;
        if (eng->hx_state == 1u)
        {
            // A macro that stands for nothing, like __BEGIN_DECLS, goes where it stands before a declaration.
            const uint32_t len = lens[i];
            while (i < count && kinds[i] == WF_TOK_IDENT && data[i] + len <= eng->cur_src_end && wf_hx_may_be_macro(hx, eng->src + data[i], lens[i]) &&
                   wf_hx_class(eng, eng->src + data[i], lens[i])->kind == WF_HX_EMPTY)
            {
                i += 1u;
            }
            verdict = i < count ? wf_hx_declaration(eng, kinds, data, lens, i, count, &f) : WF_HX_WAITS;
            f.end = i < count ? f.end : count;
        }
        if (verdict == WF_HX_WAITS && i < count)
        {
            uint32_t hash = 0u;
            const uint32_t name = data[f.name];
            const uint32_t len = lens[f.name];
            const uint32_t start = data[i];
            const uint32_t end = data[f.end - 1u] + 1u;
            const uint32_t number = hx->count + 1u;
            const bool fits = len <= 56u && start >= eng->cur_src_start && start < end && end <= eng->cur_src_end && number < BUSTER_WF_HX_MAX_ITEMS;
            verdict = WF_HX_STAYS;
            if (fits && wf_name_is_new(eng, eng->src + name, len, &hash))
            {
                out = f.type != UINT32_MAX ? wf_hx_type(eng, out, data[f.type], lens[f.type]) : out;
                if (wf_late_note(eng, name, len | BUSTER_WF_HX_NOTE, hash, number))
                {
                    if (!hx->open)
                    {
                        out = wf_hx_put(eng, out, BUSTER_WF_HX_PLACE | number);
                        hx->open = true;
                    }
                    hx->items[number] = (WfHxItem){ .start = start, .end = end, .macros = eng->macro_count | f.flags, .functions = hx->functions };
                    hx->functions += (f.flags & BUSTER_WF_HX_IS_FUNCTION) != 0u ? 1u : 0u;
                    hx->count = number;
                    verdict = WF_HX_WAITS;
                }
            }
        }
        if (verdict != WF_HX_WAITS)
        {
            // With its form known, its end is too. Else it is looked for, and may lie behind the lexer's tokens.
            uint32_t end = verdict == WF_HX_STAYS ? f.end : wf_hx_other(kinds, i, count, &eng->hx_open);
            const bool again = end == 0u && parts && i > from;
            hx->stat_stays += verdict == WF_HX_STAYS ? 1u : 0u;
            hx->stat_unknown += verdict != WF_HX_STAYS ? 1u : 0u;
            if (wf_hx_debug && !again)
            {
                const uint32_t last = i + 24u < count ? i + 24u : count;
                fprintf(stderr, "HXU %u %u %.*s\n", (unsigned)verdict, eng->hx_state, (int)(data[last - 1u] + lens[last - 1u] - data[i]), (const char*)eng->src + data[i]);
            }
            if (BUSTER_UNLIKELY(again))
            {
                eng->lex_pos = data[i];
                eng->hx_open = 0u;
                eng->hx_state = 1u;
                more = false;
            }
            else
            {
                eng->hx_state = end != 0u ? 1u : 2u;
                end = end != 0u ? end : count;
                const uint32_t n = end - i;
                if (out != i)
                {
                    memmove(kinds + out, kinds + i, n);
                    memmove(lens + out, lens + i, n);
                    memmove(data + out, data + i, (size_t)n * sizeof(uint32_t));
                }
                out += n;
                hx->open = false;
                f.end = end;
            }
        }
        i = f.end;
        more = more && !eng->failed;
    }
    if (i < count && eng->hx_state == 3u)
    {
        out = count;
        hx->open = false;
    }
    eng->hx_from = out;
    tile->count = out;
    return out;
}

// A name that is no identifier yet is used: the declarations that wait under it are needed.
BUSTER_WF_WARM_FE
static void wf_hx_claim_cold(WfEngine* eng, const uint8_t* name, uint32_t len, uint32_t hash)
{
    WfHx* const hx = eng->hx;
    const __m512i tag = _mm512_set1_epi32((int)(hash & 0xffff0000u));
    uint32_t row = hash & eng->late_row_mask;
    bool more = true;
    while (more)
    {
        const uint32_t* const words = eng->late_rows + (size_t)row * 16u;
        const __m512i v = _mm512_load_si512((const void*)words);
        const __mmask16 used = _mm512_test_epi32_mask(v, v);
        uint32_t same = _mm512_mask_cmpeq_epi32_mask(used, _mm512_and_si512(v, _mm512_set1_epi32((int)0xffff0000)), tag);
        while (same != 0u)
        {
            WfLateDef* const def = &eng->late_defs[words[_tzcnt_u32(same)] & 0xffffu];
            if (def->hash == hash && def->len == (len | BUSTER_WF_HX_NOTE) && wf_eq_bytes(eng->src + def->name, name, len))
            {
                def->len = 0u;
                eng->late_live -= 1u;
                if (hx->need_count < BUSTER_WF_HX_MAX_NEED)
                {
                    hx->need[hx->need_count] = def->end;
                    hx->need_count += 1u;
                }
                else
                {
                    wf_fail_cold(eng, "too many waiting declarations are named");
                }
            }
            same &= same - 1u;
        }
        more = used == 0xffffu;
        row = (row + 1u) & eng->late_row_mask;
    }
}

// ---------------------------------------------------------------------------
// Before a tile is lowered
// ---------------------------------------------------------------------------

// `__builtin_f` stands for f, too.
BUSTER_WF_WARM_FE
static void wf_hx_builtins_cold(WfEngine* eng)
{
    WfHx* const hx = eng->hx;
    const uint32_t end = eng->ident_count;
    for (uint32_t id = hx->named + 1u; id <= end; id += 1u)
    {
        const uint8_t* const name = wf_ident_ptr(eng, id);
        const uint32_t len = eng->ident_str_len[id];
        if (BUSTER_UNLIKELY(len > 10u && len <= 66u && memcmp(name, "__builtin_", 10u) == 0))
        {
            uint32_t hash = 0u;
            if (wf_name_is_new(eng, name + 10u, len - 10u, &hash) && wf_bloom_has(eng, hash))
            {
                wf_hx_claim_cold(eng, name + 10u, len - 10u, hash);
            }
        }
    }
    hx->named = end;
}

// Whether the declarations with MACROS macros before them saw one that was undefined since.
static inline bool wf_hx_saw(const WfHxPast* p, uint32_t macros)
{
    return p->mid <= macros && macros <= p->until;
}

// Which macros item NUMBER saw that were undefined since: 0 for none, and the same number for the same ones.
static inline uint64_t wf_hx_past_of(const WfHx* hx, uint32_t number)
{
    const uint32_t macros = hx->items[number].macros & BUSTER_WF_HX_MACROS;
    uint64_t result = 0u;
    for (uint32_t i = 0u; i < hx->past_count; i += 1u)
    {
        result += wf_hx_saw(&hx->past[i], macros) ? (uint64_t)(i + 1u) * UINT64_C(0x9e3779b97f4a7c15) : 0u;
    }
    return result;
}

// Gives the identifiers their macros back that the declarations with MACROS macros before them saw, or takes them away again (BACK).
BUSTER_WF_WARM_FE
static void wf_hx_swap_past_cold(WfEngine* eng, uint32_t macros, bool back)
{
    WfHx* const hx = eng->hx;
    for (uint32_t i = 0u; i < hx->past_count; i += 1u)
    {
        WfHxPast* const p = &hx->past[i];
        if (wf_hx_saw(p, macros))
        {
            const uint32_t id = p->id;
            const uint64_t bit = UINT64_C(1) << (id & 63u);
            const uint32_t mid = back ? p->now : p->mid;
            p->now = back ? 0u : eng->macro_of_ident[id];
            eng->macro_of_ident[id] = (uint16_t)mid;
            eng->is_macro_bits[id >> 6] = mid != 0u ? eng->is_macro_bits[id >> 6] | bit : eng->is_macro_bits[id >> 6] & ~bit;
            if (mid != 0u)
            {
                wf_pp_sync_mac_fast(eng, mid, &eng->macros[mid]);
            }
            else
            {
                wf_pp_mac_fast_id_clear_slot(eng, id);
            }
            wf_pp_bump_macro_ver(eng, id);
        }
    }
}

// Reads the text of the declarations in need, and of those that they name in turn, into hx->kinds and hx->data, with the macros that there were
// where each stands. Each item then has its tokens' place there and their number.
BUSTER_WF_WARM_FE
static void wf_hx_read_cold(WfEngine* eng)
{
    WfHx* const hx = eng->hx;
    WfTile* const tile = eng->tile;
    const uint64_t lex_pos = eng->lex_pos;
    const uint32_t src_start = eng->cur_src_start;
    const uint32_t src_end = eng->cur_src_end;
    const uint32_t lex_start = eng->lex_start_count;
    const uint32_t spill = eng->pp_spill_tail;
    const bool stopped = eng->lex_stopped_at_dir;
    const bool raw_init = eng->lex_in_raw_init;
    const bool raw_comma = eng->lex_raw_need_comma;
    const bool saw_char = tile->saw_char;
    const uint32_t cap = tile->cap;
    uint8_t* const own_kind = tile->kind;
    uint32_t* const own_data = tile->data;
    const uint32_t own_count = tile->count;
    const uint32_t room = (tile->raw_cap < cap ? tile->raw_cap : cap) - 128u;
    uint32_t done = 0u;
    uint32_t total = 0u;
    while (done < hx->need_count && !eng->failed)
    {
        bool chars = false;
        uint32_t n = 0u;
        bool more = true;
        const uint32_t before = done;
        tile->kind = tile->alt_kind;
        tile->data = tile->alt_data;
        eng->lex_start_count = 0u;
        eng->lex_in_raw_init = false;
        eng->lex_raw_need_comma = false;
        const uint64_t past = wf_hx_past_of(hx, hx->need[done]);
        const uint32_t saw = hx->items[hx->need[done]].macros & BUSTER_WF_HX_MACROS;
        while (more)
        {
            const WfHxItem* const item = &hx->items[hx->need[done]];
            const uint32_t len = item->end - item->start;
            more = n + len / 2u + 32u < room && (hx->past_count == 0u || wf_hx_past_of(hx, hx->need[done]) == past);
            if (more)
            {
                // The lexer reads on behind the end, where zeros have to be. The next text goes over them.
                const uint32_t at = wf_src_arena_alloc_cold(eng, len + 384u);
                if (!eng->failed)
                {
                    memcpy(eng->src_arena + at, eng->src + item->start, len);
                    memset(eng->src_arena + at + len, 0, 384u);
                    eng->src_arena_used = at + len;
                    eng->cur_src_start = at;
                    eng->cur_src_end = at + len;
                    eng->lex_pos = at;
                    eng->lex_stopped_at_dir = false;
                    tile->count = n;
                    n = wf_lex_tile_core(eng, n, room, &chars);
                    if (eng->lex_pos < eng->cur_src_end)
                    {
                        wf_fail_cold(eng, "a waiting declaration has too many tokens");
                    }
                    tile->kind[n] = WF_TOK_PRAGMA_PACK;
                    tile->tok_len[n] = 0u;
                    tile->data[n] = BUSTER_WF_HX_PLACE | hx->need[done];
                    n += 1u;
                }
                done += 1u;
                more = done < hx->need_count && !eng->failed;
            }
        }
        if (done == before && !eng->failed)
        {
            wf_fail_cold(eng, "a waiting declaration is too long");
        }
        if (!eng->failed)
        {
            tile->count = n;
            tile->saw_char = chars;
            memset(tile->kind + n, 0, BUSTER_WF_TILE_PAD);
            wf_intern_tile(eng, 0u);
            n = tile->count;
            if (BUSTER_UNLIKELY(past != 0u))
            {
                // The names of the macros that were undefined since are identifiers now.
                wf_hx_swap_past_cold(eng, saw, false);
                for (uint32_t i = 0u; i < n; i += 1u)
                {
                    const uint32_t id = tile->data[i];
                    tile->kind[i] = tile->kind[i] == WF_TOK_IDENT && ((eng->is_macro_bits[id >> 6] >> (id & 63u)) & 1u) != 0u ? (uint8_t)WF_TOK_MACRO_IDENT : tile->kind[i];
                }
            }
            // A macro with a higher number than the item's came behind it.
            uint32_t macros = UINT32_MAX;
            for (uint32_t w = (n + 63u) >> 6; w > 0u;)
            {
                w -= 1u;
                const uint32_t base = w << 6;
                const uint32_t in = n - base < 64u ? n - base : 64u;
                const __m512i v = _mm512_loadu_si512((const void*)(tile->kind + base));
                uint64_t m = (uint64_t)(_mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8((char)WF_TOK_MACRO_IDENT)) | _mm512_cmpeq_epi8_mask(v, _mm512_set1_epi8((char)WF_TOK_PRAGMA_PACK))) & _bzhi_u64(~UINT64_C(0), in);
                while (m != 0u)
                {
                    const uint32_t t = base + 63u - (uint32_t)__builtin_clzll(m);
                    m &= ~(UINT64_C(1) << (t - base));
                    if (tile->kind[t] == WF_TOK_PRAGMA_PACK)
                    {
                        macros = hx->items[tile->data[t] & BUSTER_WF_HX_NUMBER].macros & BUSTER_WF_HX_MACROS;
                    }
                    else if (wf_mid_of(eng, tile->data[t]) > macros)
                    {
                        tile->kind[t] = wf_kw_kind_for_eng(eng, tile->data[t]);
                    }
                }
            }
            uint8_t* const raw_kind = tile->kind;
            uint32_t* const raw_data = tile->data;
            tile->kind = hx->kinds;
            tile->data = hx->data;
            tile->cap = BUSTER_WF_HX_TOKENS;
            total = wf_pp_expand_raw_to_tile(eng, raw_kind, raw_data, n, 0u, total, total, true);
            tile->cap = cap;
            if (BUSTER_UNLIKELY(past != 0u))
            {
                wf_hx_swap_past_cold(eng, saw, true);
            }
            if (eng->pp_spill_tail != spill || eng->pp_deferred_macro)
            {
                wf_fail_cold(eng, "waiting declarations have too many tokens");
            }
        }
    }
    hx->tokens = total;
    uint32_t start = 0u;
    for (uint32_t i = 0u; i < total && !eng->failed; i += 64u)
    {
        const uint32_t in = total - i < 64u ? total - i : 64u;
        for (uint64_t m = (uint64_t)_mm512_cmpeq_epi8_mask(_mm512_load_si512((const void*)(hx->kinds + i)), _mm512_set1_epi8((char)WF_TOK_PRAGMA_PACK)) & _bzhi_u64(~UINT64_C(0), in); m != 0u;
             m &= m - 1u)
        {
            const uint32_t t = i + (uint32_t)_tzcnt_u64(m);
            const uint32_t number = hx->data[t] & BUSTER_WF_HX_NUMBER;
            hx->items[number].start = start;
            hx->items[number].end = t - start;
            hx->needed[number >> 6] |= UINT64_C(1) << (number & 63u);
            hx->stat_taken += 1u;
            start = t + 1u;
        }
    }
    tile->kind = own_kind;
    tile->data = own_data;
    tile->count = own_count;
    tile->saw_char = saw_char;
    eng->lex_pos = lex_pos;
    eng->cur_src_start = src_start;
    eng->cur_src_end = src_end;
    eng->lex_start_count = lex_start;
    eng->lex_stopped_at_dir = stopped;
    eng->lex_in_raw_init = raw_init;
    eng->lex_raw_need_comma = raw_comma;
}

// The next needed item from FROM on and before END, or END.
static inline uint32_t wf_hx_next_needed(const WfHx* hx, uint32_t from, uint32_t end)
{
    uint32_t w = from >> 6;
    uint64_t m = from < end ? hx->needed[w] & (~UINT64_C(0) << (from & 63u)) : 0u;
    while (m == 0u && (w + 1u) << 6 < end)
    {
        w += 1u;
        m = hx->needed[w];
    }
    const uint32_t r = m != 0u ? (w << 6) + (uint32_t)_tzcnt_u64(m) : end;
    return r < end ? r : end;
}

// The splitter took each place for one between two declarations, whatever the macros before it stand for. Now they are expanded.
BUSTER_WF_WARM_FE
static void wf_hx_check_places_cold(WfEngine* eng, uint32_t n)
{
    const WfHx* const hx = eng->hx;
    const uint8_t* const k = eng->tile->kind;
    int32_t depth = 0;
    uint32_t at = 0u;
    bool ok = true;
    for (uint32_t j = 0u; j < n && ok; j += 1u)
    {
        uint32_t place = hx->place_at[j];
        while (at < place)
        {
            const uint32_t in = place - at < 64u ? place - at : 64u;
            const __m512i v = _mm512_sub_epi8(_mm512_loadu_si512((const void*)(k + at)), _mm512_set1_epi8((char)WF_TOK_LPAREN));
            const uint64_t brackets = (uint64_t)_mm512_cmplt_epu8_mask(v, _mm512_set1_epi8(6)) & _bzhi_u64(~UINT64_C(0), in);
            const uint64_t closes = (uint64_t)_mm512_test_epi8_mask(v, _mm512_set1_epi8(1));
            depth += (int32_t)__builtin_popcountll(brackets & ~closes) - (int32_t)__builtin_popcountll(brackets & closes);
            at += in;
        }
        while (place != 0u && k[place - 1u] == WF_TOK_PRAGMA_PACK)
        {
            place -= 1u;
        }
        ok = depth == 0 && (place == 0u || k[place - 1u] == WF_TOK_SEMI || (k[place - 1u] == WF_TOK_RBRACE && wf_hx_ends_body_cold(k, place)));
    }
    if (!ok)
    {
        wf_fail_cold(eng, "a declaration waits inside of another one");
    }
}


BUSTER_WF_WARM_FE static void wf_hx_apply_cold(WfEngine* eng, uint32_t code);

// Writes the needed items of [FIRST, LAST) behind each other. NUMBERED: a function gets the place among the kept ones that its header gave it.
static uint32_t wf_hx_write_items(const WfHx* hx, uint8_t* kinds, uint32_t* data, uint32_t at, uint32_t first, uint32_t last, bool numbered)
{
    for (uint32_t k = wf_hx_next_needed(hx, first, last); k < last; k = wf_hx_next_needed(hx, k + 1u, last))
    {
        const WfHxItem* const item = &hx->items[k];
        const bool function = numbered && (item->macros & BUSTER_WF_HX_IS_FUNCTION) != 0u;
        if (function)
        {
            kinds[at] = WF_TOK_PRAGMA_PACK;
            data[at] = BUSTER_WF_HX_FUNCTION | k;
            at += 1u;
        }
        memcpy(kinds + at, hx->kinds + item->start, item->end);
        memcpy(data + at, hx->data + item->start, (size_t)item->end * sizeof(uint32_t));
        at += item->end;
        if (function)
        {
            kinds[at] = WF_TOK_PRAGMA_PACK;
            data[at] = BUSTER_WF_HX_BEHIND;
            at += 1u;
        }
    }
    return at;
}

// How many tokens wf_hx_write_items writes.
static uint32_t wf_hx_count_items(const WfHx* hx, uint32_t first, uint32_t last, bool numbered)
{
    uint32_t n = 0u;
    for (uint32_t k = wf_hx_next_needed(hx, first, last); k < last; k = wf_hx_next_needed(hx, k + 1u, last))
    {
        n += hx->items[k].end + (numbered && (hx->items[k].macros & BUSTER_WF_HX_IS_FUNCTION) != 0u ? 2u : 0u);
    }
    return n;
}

// Lowers the needed items before LAST, whose places were in the tiles before this one, as a tile of their own. The tile itself may start in the
// middle of an initializer.
BUSTER_WF_WARM_FE
static void wf_hx_lower_earlier_cold(WfEngine* eng, uint32_t last)
{
    WfHx* const hx = eng->hx;
    WfTile* const tile = eng->tile;
    const uint32_t n = wf_hx_count_items(hx, 1u, last, true);
    if (n != 0u)
    {
        const uint32_t at = (hx->tokens + BUSTER_WF_TILE_PAD + 63u) & ~63u;
        if (at + n + 256u > BUSTER_WF_HX_TOKENS)
        {
            wf_fail_cold(eng, "waiting declarations have too many tokens");
        }
        else
        {
            uint8_t* const own_kind = tile->kind;
            uint32_t* const own_data = tile->data;
            const uint32_t own_count = tile->count;
            const bool in_initializer = eng->stream_init.active;
            const uint32_t end = wf_hx_write_items(hx, hx->kinds, hx->data, at, 1u, last, true);
            memset(hx->kinds + end, 0, BUSTER_WF_TILE_PAD);
            tile->kind = hx->kinds + at;
            tile->data = hx->data + at;
            tile->count = end - at;
            eng->stream_init.active = false;
            eng->carry_brace = 0u;
            eng->carry_paren = 0u;
            wf_structure_tile(eng);
            // They are whole, as the last ones of a unit are.
            if (wf_lower_tile(eng, true) != tile->count)
            {
                wf_fail_cold(eng, "a waiting declaration isn't whole");
            }
            eng->stream_init.active = in_initializer;
            tile->kind = own_kind;
            tile->data = own_data;
            tile->count = own_count;
        }
    }
}

// Puts the declarations that the tile's tokens [0, END) name where the headers had them, and takes the places' codes out. In a unit that goes on
// behind this tile the functions that wait get their numbers among the kept ones, which are emitted in that order. Returns the new end.
BUSTER_WF_WARM_FE __attribute__((noinline))
static uint32_t wf_hx_fill_cold(WfEngine* eng, uint32_t end, bool goes_on)
{
    WfHx* const hx = eng->hx;
    wf_hx_builtins_cold(eng);
    if (hx->need_count != 0u)
    {
        wf_hx_read_cold(eng);
    }
    uint32_t result = end;
    if (!eng->failed && (hx->need_count != 0u || hx->places != 0u))
    {
        WfTile* const tile = eng->tile;
        const uint32_t items = hx->count + 1u;
        uint32_t n = 0u;
        for (uint32_t i = 0u; i < end && hx->places != 0u; i += 64u)
        {
            const uint32_t in = end - i < 64u ? end - i : 64u;
            for (uint64_t m = (uint64_t)_mm512_cmpeq_epi8_mask(_mm512_loadu_si512((const void*)(tile->kind + i)), _mm512_set1_epi8((char)WF_TOK_PRAGMA_PACK)) & _bzhi_u64(~UINT64_C(0), in);
                 m != 0u; m &= m - 1u)
            {
                const uint32_t t = i + (uint32_t)_tzcnt_u64(m);
                if ((tile->data[t] & (BUSTER_WF_HX_CODE_KIND | 0xc0000000u)) == BUSTER_WF_HX_PLACE)
                {
                    if (n < BUSTER_WF_HX_MAX_RUNS)
                    {
                        hx->place_at[n] = t;
                        n += 1u;
                    }
                    else
                    {
                        wf_fail_cold(eng, "too many places of waiting declarations");
                    }
                }
            }
        }
        wf_hx_check_places_cold(eng, n);
        // The codes that the tile before left over, and the items whose places it and those before it had.
        uint32_t lead = 0u;
        while (lead < end && !eng->failed && tile->kind[lead] == WF_TOK_PRAGMA_PACK && (tile->data[lead] & 0xe0000000u) == BUSTER_WF_HX_CODE &&
               (tile->data[lead] & BUSTER_WF_HX_CODE_KIND) != BUSTER_WF_HX_PLACE)
        {
            wf_hx_apply_cold(eng, tile->data[lead]);
            lead += 1u;
        }
        if (!eng->failed && hx->need_count != 0u)
        {
            wf_hx_lower_earlier_cold(eng, n != 0u ? tile->data[hx->place_at[0]] & BUSTER_WF_HX_NUMBER : items);
        }
        // Where the tokens behind each place go. Those that move down move at once, from the front.
        uint32_t to = lead != 0u ? 0u : (n != 0u ? hx->place_at[0] : end);
        uint32_t plans = 0u;
        if (lead != 0u)
        {
            hx->plans[0] = (WfHxPlan){ .first = 1u, .last = 1u, .from = lead, .n = (n != 0u ? hx->place_at[0] : end) - lead, .to = 0u, .more = 0u, .run = UINT32_MAX };
            to = hx->plans[0].n;
            plans = 1u;
        }
        for (uint32_t j = 0u; j < n && !eng->failed; j += 1u)
        {
            const uint32_t place = hx->place_at[j];
            const uint32_t first = tile->data[place] & BUSTER_WF_HX_NUMBER;
            const uint32_t last = j + 1u < n ? tile->data[hx->place_at[j + 1u]] & BUSTER_WF_HX_NUMBER : items;
            const uint32_t functions = (last < items ? hx->items[last].functions : hx->functions) - hx->items[first].functions;
            const bool numbered = goes_on && functions != 0u;
            WfHxPlan* const plan = &hx->plans[plans];
            plans += 1u;
            *plan = (WfHxPlan){
                .first = first,
                .last = last,
                .from = place + 1u,
                .n = (j + 1u < n ? hx->place_at[j + 1u] : end) - place - 1u,
                .to = to,
                .more = wf_hx_count_items(hx, first, last, goes_on) + (numbered ? 1u : 0u),
                .run = UINT32_MAX,
            };
            if (numbered)
            {
                plan->run = hx->run_count;
                hx->runs[hx->run_count] = (WfHxRun){ .item = first, .items = last, .function = hx->items[first].functions, .functions = functions };
                hx->run_count += 1u;
                if (hx->run_count == BUSTER_WF_HX_MAX_RUNS)
                {
                    wf_fail_cold(eng, "too many runs of waiting functions");
                }
            }
            to += plan->more + plan->n;
        }
        result = to;
        if (result + 4096u > BUSTER_WF_TILE_MAX)
        {
            wf_fail_cold(eng, "waiting declarations exceed the tile's capacity");
        }
        if (!eng->failed)
        {
            wf_tile_need(eng, result + 128u);
            uint8_t* const tk = tile->kind;
            uint32_t* const td = tile->data;
            for (uint32_t j = 0u; j < plans; j += 1u)
            {
                const WfHxPlan* const p = &hx->plans[j];
                if (p->to + p->more < p->from)
                {
                    memmove(tk + p->to + p->more, tk + p->from, p->n);
                    memmove(td + p->to + p->more, td + p->from, (size_t)p->n * sizeof(uint32_t));
                }
            }
            for (uint32_t j = plans; j > 0u;)
            {
                j -= 1u;
                const WfHxPlan* const p = &hx->plans[j];
                if (p->to + p->more > p->from)
                {
                    memmove(tk + p->to + p->more, tk + p->from, p->n);
                    memmove(td + p->to + p->more, td + p->from, (size_t)p->n * sizeof(uint32_t));
                }
                uint32_t t = p->to;
                if (p->run != UINT32_MAX)
                {
                    tk[t] = WF_TOK_PRAGMA_PACK;
                    td[t] = BUSTER_WF_HX_RUN | p->run;
                    t += 1u;
                }
                (void)wf_hx_write_items(hx, tk, td, t, p->first, p->last, goes_on);
            }
        }
        if (hx->need_count != 0u)
        {
            memset(hx->needed, 0, (size_t)((items >> 6) + 1u) * sizeof(uint64_t));
        }
        hx->need_count = 0u;
        hx->places = 0u;
    }
    hx->open = false;
    return result;
}

// The lowering comes to one of this file's codes.
BUSTER_WF_WARM_FE
static void wf_hx_apply_cold(WfEngine* eng, uint32_t code)
{
    WfHx* const hx = eng->hx;
    const uint32_t number = code & BUSTER_WF_HX_NUMBER;
    const uint32_t kind = code & BUSTER_WF_HX_CODE_KIND;
    if (kind == BUSTER_WF_HX_RUN)
    {
        WfHxRun* const run = &hx->runs[number];
        run->base = eng->inl_def_count;
        if (eng->inl_def_count + run->functions >= eng->inl_def_cap)
        {
            (void)wf_grow_cold(eng, WF_TABLE_INL_DEF, eng->inl_def_count + run->functions + 1u);
        }
        if (eng->inl_def_count + run->functions >= eng->inl_def_cap)
        {
            wf_fail_cold(eng, "too many waiting functions");
        }
        else
        {
            eng->inl_def_count += run->functions;
        }
    }
    else if (kind == BUSTER_WF_HX_FUNCTION)
    {
        // The last run that starts at the item or before it.
        uint32_t low = 0u;
        uint32_t high = hx->run_count;
        while (high - low > 1u)
        {
            const uint32_t middle = (low + high) / 2u;
            low = hx->runs[middle].item <= number ? middle : low;
            high = hx->runs[middle].item <= number ? high : middle;
        }
        hx->kept = eng->inl_def_count;
        hx->pack = eng->pragma_pack;
        eng->pragma_pack = 0u;
        eng->inl_def_count = hx->runs[low].base + hx->items[number].functions - hx->runs[low].function;
    }
    else if (kind == BUSTER_WF_HX_BEHIND)
    {
        eng->inl_def_count = hx->kept;
        eng->pragma_pack = hx->pack;
    }
    else if (kind == BUSTER_WF_HX_TYPE && wf_bind_sym_kind(eng->binds[number]) != WF_SYM_TYPEDEF)
    {
        hx->change = number;
        wf_fail_cold(eng, "the type of a waiting declaration isn't known");
    }
}

// Whether a unit that failed has to be compiled again, with every declaration.
static inline bool wf_hx_waited(const WfEngine* eng)
{
    return eng->hx_on && eng->hx->count != 0u;
}

// The unit starts.
static inline void wf_hx_begin_unit(WfEngine* eng, bool on)
{
    eng->hx_on = false;
    if (on)
    {
        if (eng->hx == NULL)
        {
            void* const p = mmap(NULL, sizeof(WfHx), PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
            if (p != MAP_FAILED)
            {
                (void)madvise(p, sizeof(WfHx), MADV_NOHUGEPAGE);
                eng->hx = (WfHx*)p;
            }
        }
        else if (eng->hx->filtered)
        {
            (void)madvise(eng->hx, sizeof(WfHx), MADV_DONTNEED);
        }
        eng->hx_on = eng->hx != NULL;
        eng->hx_seen = 0u;
        eng->hx_depth = 0;
        eng->hx_pack = 0u;
        eng->hx_pack_n = 0u;
    }
}
